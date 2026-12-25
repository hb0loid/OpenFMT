/*
 * TimelineClips.cpp
 * -----------------
 * Purpose: Timeline window: snapping, trimming, cutting and muting segments, reversed and normalized recordings, groups of segments.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "HighDPISupport.h"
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
// Прилипание

// На сколько сдвинуть edges (тики), чтобы первый встал на сетку или любой из них — на край другого
// сегмента, метку, курсор, петлю или конец песни, если до них рукой подать. own — кого тянут.
int32 CTimelineWnd::SnapShift(double moved, std::initializer_list<int32> edges, int32 step, const std::set<size_t> &own, bool loop)
{
	m_stuck = -1;
	const int32 grid = Round(*edges.begin() + moved, step) - *edges.begin();
	if(!m_magnet || Key(VK_MENU))
		return grid;
	double best = S(8) / m_pxPerBeat * Beat;
	int32 shift = 0;
	const auto consider = [&](int32 time)
	{
		for(const int32 edge : edges)
		{
			if(const double distance = std::abs(edge + moved - time); distance < best)
			{
				best = distance;
				shift = time - edge;
				m_stuck = time;
			}
		}
	};
	const auto &data = m_before;
	for(size_t i = 0; i < data.clips.size(); i++)
	{
		if(own.count(i))
			continue;
		consider(data.clips[i].start);
		consider(data.clips[i].start + data.clips[i].length);
	}
	for(const auto &marker : data.markers)
		consider(marker.time);
	if(m_cursor < 0)
		consider(Round(m_playFrom * Beat, 1));
	if(loop && Loop().Exists())
	{
		consider(Loop().from);
		consider(Loop().to);
	}
	// Когда сетка видна, побеждает то, что ближе.
	if(m_stuck < 0 || (step / Beat * m_pxPerBeat >= S(8) && std::abs(grid - moved) < best - 1))
	{
		m_stuck = -1;
		return grid;
	}
	return shift;
}


int32 CTimelineWnd::SnapTo(double ticks, bool loop) { return SnapShift(ticks, {0}, SnapClip(), {}, loop); }


////////////////////////////////////////////////////////////////////////////////
// Разрезы, удаление со сдвигом, вставка времени

// Правая часть становится новым последним сегментом.
bool CTimelineWnd::CutClip(Timeline::Data &data, size_t index, int32 at) const
{
	auto right = data.clips[index];
	if(data.clips.size() >= Timeline::MaxClips || at <= right.start || at >= right.start + right.length)
		return false;
	auto &left = data.clips[index];
	const int32 cut = at - right.start;
	left.length = cut;
	if(const auto &part = data.parts[right.part]; part.IsAudio())
	{
		right.source = static_cast<uint32>(std::llround(std::clamp(SourceAt(part, right, cut), 0.0, 4e9)));
		right.fadeIn = left.fadeOut = 0;
		right.inShape = left.outShape = Timeline::FadeShape::Auto;
	}
	right.start = at;
	right.length -= cut;
	right.offset = (right.offset + cut) % data.parts[right.part].length;
	data.clips.push_back(right);
	return true;
}


// Удаляет выделенное, а то, что стояло правее на тех же дорожках, встаёт на освободившееся место.
void CTimelineWnd::DeleteAndClose()
{
	if(m_clips.empty())
		return;
	const auto selected = std::exchange(m_clips, {});
	ClearSelection();
	if(selected.count(m_current))
		m_current = -1;
	else if(m_current >= 0)
		m_current -= static_cast<int>(std::distance(selected.begin(), selected.lower_bound(m_current)));
	Change([&](Timeline::Data &data)
	{
		const auto isGraph = [&](const Timeline::Clip &clip) { return data.parts[clip.part].IsGraph(); };
		// Графы лежат под сегментами во всю дорожку и освободить место не мешают — если удаляют не их самих.
		std::map<uint16, bool> graphs;
		for(size_t i : selected)
			graphs.emplace(data.clips[i].track, true).first->second &= isGraph(data.clips[i]);
		std::map<uint16, std::map<int32, std::pair<int, int>>> steps;  // дорожка, место: сколько удаляемых и остающихся началось или кончилось
		for(size_t i = 0; i < data.clips.size(); i++)
		{
			const auto &clip = data.clips[i];
			const auto track = graphs.find(clip.track);
			const bool removed = selected.count(i) != 0;
			if(track == graphs.end() || (!removed && isGraph(clip) != track->second))
				continue;
			auto &change = steps[clip.track];
			(removed ? change[clip.start].first : change[clip.start].second)++;
			(removed ? change[clip.start + clip.length].first : change[clip.start + clip.length].second)--;
		}
		for(auto &clip : data.clips)
		{
			const auto track = steps.find(clip.track);
			if(track == steps.end())
				continue;
			int removed = 0, kept = 0;
			int32 gap = 0, last = 0;
			for(const auto &[time, change] : track->second)
			{
				if(removed > 0 && kept <= 0)
					gap += std::min(time, clip.start) - last;
				if(time >= clip.start)
					break;
				removed += change.first;
				kept += change.second;
				last = time;
			}
			clip.start -= gap;
		}
		for(auto it = selected.rbegin(); it != selected.rend(); ++it)
			data.clips.erase(data.clips.begin() + *it);
	});
	Redraw();
}


// Вырезает время на всех дорожках: песня становится короче.
void CTimelineWnd::CutTime(int32 from, int32 to)
{
	if(to <= from || !Free())
		return;
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	Change([&](Timeline::Data &data)
	{
		const Timeline::Data was = data;
		for(const int32 at : {from, to})
		{
			for(size_t i = 0, count = data.clips.size(); i < count; i++)
			{
				if(at <= data.clips[i].start || at >= data.clips[i].start + data.clips[i].length || CutClip(data, i, at))
					continue;
				data = was;
				return;
			}
		}
		const auto inside = [&](int32 time) { return time >= from && time < to; };
		const auto move = [&](int32 &time) { time = time >= to ? time - (to - from) : std::min(time, from); };
		data.clips.erase(std::remove_if(data.clips.begin(), data.clips.end(), [&](const auto &c) { return inside(c.start); }), data.clips.end());
		data.markers.erase(std::remove_if(data.markers.begin(), data.markers.end(), [&](const auto &m) { return inside(m.time); }), data.markers.end());
		for(auto &clip : data.clips)
			move(clip.start);
		for(auto &marker : data.markers)
			move(marker.time);
		move(data.song.end);
		move(data.song.loop);
	});
	SetLoop(0, 0, false);
	SeekTo(from / Beat, false);
	UpdateScrollBar();
}


// Раздвигает все дорожки: на этом месте становится пусто.
void CTimelineWnd::InsertTime(int32 from, int32 length)
{
	if(length <= 0 || !Free())
		return;
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	Change([&](Timeline::Data &data)
	{
		const Timeline::Data was = data;
		for(size_t i = 0, count = data.clips.size(); i < count; i++)
		{
			if(from <= data.clips[i].start || from >= data.clips[i].start + data.clips[i].length || CutClip(data, i, from))
				continue;
			data = was;
			return;
		}
		for(auto &clip : data.clips)
			if(clip.start >= from)
				clip.start += length;
		for(auto &marker : data.markers)
			if(marker.time >= from)
				marker.time += length;
		if(data.song.end > from)
			data.song.end += length;
		if(data.song.loop > from)
			data.song.loop += length;
	});
	UpdateScrollBar();
}


////////////////////////////////////////////////////////////////////////////////
// Выключение, содержимое и громкость

void CTimelineWnd::MuteClips()
{
	if(m_clips.empty())
		return;
	const bool mute = std::any_of(m_clips.begin(), m_clips.end(), [&](size_t i) { return !Data().clips[i].mute; });
	Change([&](Timeline::Data &data)
	{
		for(size_t i : m_clips)
			data.clips[i].mute = mute;
	});
}


// Сегменты стоят на месте, а то, что в них, едет за мышью.
void CTimelineWnd::SlipClips(CPoint point)
{
	const double moved = std::abs(point.x - m_dragFrom.x) < S(3) ? 0.0 : (point.x - m_dragFrom.x) / m_pxPerBeat * Beat;
	Live([&](Timeline::Data &data)
	{
		for(size_t i : m_clipsBefore)
		{
			auto &clip = data.clips[i];
			const auto &part = data.parts[clip.part];
			if(const auto *sample = part.IsAudio() ? PartSample(part) : nullptr)
			{
				// Запись не кончается раньше сегмента, если до этого она в нём не кончалась.
				const double source = clip.source, span = SourceAt(part, clip, clip.length) - source;
				clip.source = static_cast<uint32>(std::llround(std::clamp(SourceAt(part, clip, -moved), 0.0, std::max(source, sample->nLength - span))));
			} else if(!part.IsAudio())
			{
				const int32 row = Timeline::TicksPerBeat / static_cast<int32>(std::max(m_doc.GetSoundFile().m_nDefaultRowsPerBeat, ROWINDEX(1)));
				const int32 shift = Round(moved, m_snap > 0 ? m_snap : std::max(row, int32(1)));
				clip.offset = ((clip.offset - shift) % part.length + part.length) % part.length;
			}
		}
	});
}


int CTimelineWnd::LevelY(const Timeline::Clip &clip) const
{
	const CRect r = ClipRect(clip);
	return r.bottom - S(3) - static_cast<int>(clip.volume * (r.Height() - S(18)));
}


CTimelineWnd::Drag CTimelineWnd::ClipLevelAt(size_t index, CPoint point) const
{
	const auto &clip = Data().clips[index];
	const CRect r = ClipRect(clip);
	if(!Data().parts[clip.part].IsAudio() || !m_clips.count(index) || r.Height() < S(30) || r.Width() < S(24) || std::abs(point.y - LevelY(clip)) > S(3))
		return Drag::None;
	return Drag::ClipLevel;
}


// Остальные выделенные меняются во столько же раз.
void CTimelineWnd::DragLevel(CPoint point)
{
	const auto &grabbed = m_before.clips[m_currentBefore];
	const float height = static_cast<float>(std::max(1, static_cast<int>(ClipRect(grabbed).Height()) - S(18)));
	const float level = std::clamp(grabbed.volume - (point.y - m_dragFrom.y) / height, 0.0f, 1.0f);
	Live([&](Timeline::Data &data)
	{
		for(size_t i : m_clipsBefore)
			if(auto &clip = data.clips[i]; data.parts[clip.part].IsAudio())
				clip.volume = i == static_cast<size_t>(m_currentBefore) || grabbed.volume <= 0 ? level : std::min(clip.volume * level / grabbed.volume, 1.0f);
	});
}


////////////////////////////////////////////////////////////////////////////////
// Переходы, масштаб, копия дорожки

// К ближайшему краю сегмента: на дорожках выделенных, а если выделенных нет — на любых.
void CTimelineWnd::JumpToEdge(bool forward)
{
	const auto &data = Data();
	std::set<uint16> tracks;
	for(size_t i : m_clips)
		tracks.insert(data.clips[i].track);
	const int32 now = Round(m_playFrom * Beat, 1);
	int32 found = forward ? int32_max : 0;
	for(const auto &clip : data.clips)
	{
		if(!tracks.empty() && !tracks.count(clip.track))
			continue;
		for(const int32 edge : {clip.start, clip.start + clip.length})
		{
			if(forward && edge > now)
				found = std::min(found, edge);
			else if(!forward && edge < now)
				found = std::max(found, edge);
		}
	}
	if(found == int32_max)
		return;
	m_playFrom = found / Beat;
	ShowCursor(m_playFrom);
}


// Выделенные сегменты во всю ширину; нет выделенных — участок петли, нет и его — вся песня.
void CTimelineWnd::ZoomToSelection()
{
	int32 from = int32_max, to = 0;
	for(size_t i : m_clips)
	{
		from = std::min(from, Data().clips[i].start);
		to = std::max(to, Data().clips[i].start + Data().clips[i].length);
	}
	if(from >= to && Loop().Exists())
	{
		from = Loop().from;
		to = Loop().to;
	}
	if(from >= to)
		return ZoomToFit(false);
	const int width = Ruler().Width(), margin = width / 40;
	m_pxPerBeat = std::clamp((width - 2 * margin) / ((to - from) / Beat), 0.25, 400.0);
	m_scrollX = std::max(0, static_cast<int>(from / Beat * m_pxPerBeat) - margin);
	UpdateScrollBar();
	Redraw();
}


// Копия — сразу под дорожкой, со связанными копиями сегментов. Эффекты живут в слотах плагинов и не копируются.
void CTimelineWnd::DuplicateTrack(int track)
{
	if(track >= static_cast<int>(Data().tracks.size()) || Data().tracks.size() >= Timeline::MaxTracks)
		return;
	CloseEffects();
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	Change([&](Timeline::Data &data)
	{
		auto copy = data.tracks[track];
		copy.plugin = 0;
		data.tracks.insert(data.tracks.begin() + track + 1, copy);
		data.RemapTargets(&Timeline::Target::IsTrack, [track](uint16 index) { return index > track ? index + 1 : static_cast<int>(index); });
		const size_t old = data.clips.size();
		std::map<uint16, uint16> graphs;
		for(size_t i = 0; i < old; i++)
		{
			if(data.clips[i].track > track)
				data.clips[i].track++;
			if(data.clips[i].track != track || data.clips.size() >= Timeline::MaxClips)
				continue;
			auto clip = data.clips[i];
			if(const auto &part = data.parts[clip.part]; part.IsGraph())
			{
				// Граф самой дорожки у копии свой, а остальные управляют тем же самым, что и были.
				if(!part.target.IsTrack() || part.target.index != track || data.parts.size() >= Timeline::MaxParts)
					continue;
				const auto [it, added] = graphs.emplace(clip.part, static_cast<uint16>(data.parts.size()));
				if(added)
				{
					data.parts.push_back(Timeline::Part(data.parts[clip.part]));
					data.parts.back().target.index = static_cast<uint16>(track + 1);
				}
				clip.part = it->second;
			}
			clip.track++;
			data.clips.push_back(clip);
		}
		data.Regroup(old);
	});
	UpdateScrollBar();
	Redraw();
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
