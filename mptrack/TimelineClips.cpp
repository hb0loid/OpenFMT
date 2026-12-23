/*
 * TimelineClips.cpp
 * -----------------
 * Purpose: Timeline window: trimming segments at the cursor, reversed and normalized recordings, groups of segments.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "Moddoc.h"
#include "../soundlib/Sndfile.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;


////////////////////////////////////////////////////////////////////////////////
// Края сегмента

// Начало уходит на delta тиков, а звук остаётся на своём месте. Раньше начала записи звука нет.
void CTimelineWnd::MoveStart(const Timeline::Part &part, Timeline::Clip &clip, int32 delta) const
{
	delta = std::max(delta, -clip.start);
	if(part.IsAudio())
	{
		delta = std::max(delta, std::min(int32(0), static_cast<int32>(std::ceil(TicksAt(part, clip, 0)))));
		clip.source = static_cast<uint32>(std::llround(std::clamp(SourceAt(part, clip, delta), 0.0, 4e9)));
	}
	clip.start += delta;
	clip.length -= delta;
	clip.offset = ((clip.offset + delta) % part.length + part.length) % part.length;
}


// Дальше конца записи тянуть незачем.
void CTimelineWnd::MoveEnd(const Timeline::Part &part, Timeline::Clip &clip, int32 length) const
{
	if(const auto *sample = part.IsAudio() ? PartSample(part) : nullptr; sample && length > clip.length)
		length = std::max(clip.length, static_cast<int32>(std::min<double>(length, std::ceil(TicksAt(part, clip, sample->nLength)))));
	clip.length = length;
}


// Начало или конец встаёт на курсор у выделенных сегментов, а если их нет — у тех, что под ним.
void CTimelineWnd::TrimToCursor(bool start)
{
	const double playing = PlayBeat();
	const int32 at = Round((playing >= 0 ? playing : m_playFrom) * Beat, 1);
	const auto &clips = Data().clips;
	std::set<size_t> selected;
	for(size_t i = 0; i < clips.size(); i++)
	{
		const int32 end = clips[i].start + clips[i].length;
		// Выделенный можно и удлинить, если курсор снаружи с нужной стороны.
		const bool possible = start ? at < end : at > clips[i].start;
		if(m_clips.empty() ? at > clips[i].start && at < end : m_clips.count(i) && possible)
			selected.insert(i);
	}
	if(selected.empty())
		return;
	Change([&](Timeline::Data &data)
	{
		for(size_t i : selected)
		{
			auto &clip = data.clips[i];
			if(start)
				MoveStart(data.parts[clip.part], clip, at - clip.start);
			else
				MoveEnd(data.parts[clip.part], clip, at - clip.start);
		}
	});
}


////////////////////////////////////////////////////////////////////////////////
// Записи

// Задом наперёд звучит тот же кусок записи. Сама она не меняется.
void CTimelineWnd::ReverseClips(bool reverse)
{
	Change([&](Timeline::Data &data)
	{
		std::map<uint16, std::vector<size_t>> parts;
		for(size_t i : m_clips)
			if(const auto &part = data.parts[data.clips[i].part]; PartSample(part) && part.IsReversed() != reverse)
				parts[data.clips[i].part].push_back(i);
		for(const auto &[index, clips] : parts)
		{
			uint16 own = index;
			if(static_cast<size_t>(std::count_if(data.clips.begin(), data.clips.end(), [part = index](const auto &c) { return c.part == part; })) > clips.size())
			{
				// Остальные сегменты этой партии звучат по-прежнему.
				if(data.parts.size() >= Timeline::MaxParts)
					continue;
				own = static_cast<uint16>(data.parts.size());
				data.parts.push_back(Timeline::Part(data.parts[index]));
			}
			auto &part = data.parts[own];
			const double length = PartSample(part)->nLength;
			for(size_t i : clips)
			{
				auto &clip = data.clips[i];
				clip.part = own;
				clip.source = static_cast<uint32>(std::max(length - std::round(SourceAt(part, clip, clip.length)), 0.0));
			}
			part.target.param ^= Timeline::AudioReverse;
		}
	});
}


// Самый громкий отсчёт того, что слышно в сегменте, 0..1.
float CTimelineWnd::ClipPeak(const Timeline::Part &part, const Timeline::Clip &clip) const
{
	const ModSample &sample = *PartSample(part);
	const double length = sample.nLength;
	size_t from = std::min(clip.source, sample.nLength), to = static_cast<size_t>(std::clamp(std::ceil(SourceAt(part, clip, clip.length)), static_cast<double>(from), length));
	if(part.IsReversed())
		from = sample.nLength - std::exchange(to, sample.nLength - from);
	int peak = 0;
	const auto scan = [&](const auto *data)
	{
		for(size_t i = from * sample.GetNumChannels(); i < to * sample.GetNumChannels(); i++)
			peak = std::max(peak, std::abs(static_cast<int>(data[i])));
	};
	if(sample.uFlags[CHN_16BIT])
		scan(sample.sample16());
	else
		scan(sample.sample8());
	return peak / (sample.uFlags[CHN_16BIT] ? 32768.0f : 128.0f);
}


// Самое громкое место каждого сегмента доводится до полной шкалы.
void CTimelineWnd::NormalizeClips(bool normalize)
{
	Change([&](Timeline::Data &data)
	{
		for(size_t i : m_clips)
		{
			auto &clip = data.clips[i];
			const auto &part = data.parts[clip.part];
			if(!PartSample(part))
				continue;
			const float peak = normalize ? ClipPeak(part, clip) : 0.0f;
			// Единица значила бы, что нормализации нет.
			clip.boost = peak > 0 ? std::clamp(1.0f / peak, 1.0001f, Timeline::MaxBoost) : 1.0f;
		}
	});
}


////////////////////////////////////////////////////////////////////////////////
// Группы

// Выделен один — выделена вся его группа.
void CTimelineWnd::SelectGroups()
{
	const auto &clips = Data().clips;
	std::set<uint16> groups;
	for(size_t i : m_clips)
		if(clips[i].group)
			groups.insert(clips[i].group);
	if(groups.empty())
		return;
	for(size_t i = 0; i < clips.size(); i++)
		if(groups.count(clips[i].group))
			m_clips.insert(i);
}


void CTimelineWnd::GroupClips(bool group)
{
	const bool grouped = std::any_of(m_clips.begin(), m_clips.end(), [&](size_t i) { return Data().clips[i].group != 0; });
	if(group ? m_clips.size() < 2 : !grouped)
		return;
	Change([&](Timeline::Data &data)
	{
		const uint16 id = group ? data.NewGroup() : uint16(0);
		for(size_t i : m_clips)
			data.clips[i].group = id;
	});
}


// Край группы тянет за собой только те сегменты, у которых он там же.
void CTimelineWnd::LimitToEdge(int index, bool left)
{
	const auto &clips = Data().clips;
	if(!clips[index].group)
		return;
	const auto edge = [&](const Timeline::Clip &clip) { return left ? clip.start : clip.start + clip.length; };
	for(auto it = m_clipsBefore.begin(); it != m_clipsBefore.end();)
	{
		if(clips[*it].group == clips[index].group && edge(clips[*it]) != edge(clips[index]))
			it = m_clipsBefore.erase(it);
		else
			++it;
	}
}


// Полоска понизу: у каждой группы свой цвет.
void CTimelineWnd::DrawGroup(CDC &dc, const CRect &r, uint16 group) const
{
	if(!group || r.Width() < S(6))
		return;
	const double h = std::fmod(group * 0.61803398875, 1.0) * 6;
	const auto channel = [h](double shift)
	{
		const double k = std::fmod(h + shift, 6.0);
		return static_cast<BYTE>(250 - 130 * std::clamp(std::min(k, 4 - k), 0.0, 1.0));
	};
	dc.FillSolidRect(r.left + S(3), r.bottom - S(4), r.Width() - S(6), S(2), RGB(channel(5), channel(3), channel(1)));
}


OPENMPT_NAMESPACE_END
