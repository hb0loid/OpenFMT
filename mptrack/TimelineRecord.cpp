/*
 * TimelineRecord.cpp
 * ------------------
 * Purpose: Timeline window: recording knob movements into graphs, takes of a segment.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "Lang.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "TrackerSettings.h"
#include "../soundlib/plugins/PlugInterface.h"

#include <algorithm>
#include <cmath>

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;
using Timeline::TargetType;

////////////////////////////////////////////////////////////////////////////////
// Запись ручек: движение во время записи ложится в граф

static constexpr ULONGLONG KnobStep = 150;  // чаще — это ступеньки движения, а не остановка, мс
static constexpr ULONGLONG KnobRest = 500;  // столько ручка стоит, прежде чем считается отпущенной, мс


bool CTimelineWnd::RecordsKnobs() const
{
	return m_recording && TrackerSettings::Instance().timelineRecordKnobs;
}


// Где ручки стояли до записи: этим значением граф начинается.
void CTimelineWnd::StartKnobs()
{
	m_knobStart.clear();
	m_doc.CollectTouched(true);
	const auto &sndFile = m_doc.GetSoundFile();
	const ULONGLONG start = ::GetTickCount64();
	for(PLUGINDEX slot = 0; slot < MAX_MIXPLUGINS; slot++)
	{
		IMixPlugin *plugin = sndFile.m_MixPlugins[slot].pMixPlugin;
		if(!plugin)
			continue;
		// Плагин в другом процессе отвечает небыстро: на всё не больше четверти секунды.
		const uint32 count = static_cast<uint32>(plugin->GetNumParameters());
		for(uint32 param = 0; param < count && (param % 16 || ::GetTickCount64() - start < 250); param++)
			m_knobStart[{slot, param}] = std::clamp(static_cast<float>(plugin->GetParameter(param)), 0.0f, 1.0f);
	}
}


float CTimelineWnd::KnobValue(const Timeline::Target &target) const
{
	if(!target.IsTrack())
		return TargetValue(target);
	if(target.index >= Data().tracks.size())
		return target.type == TargetType::TrackPan ? 0.0f : 1.0f;
	const auto &track = Data().tracks[target.index];
	return target.type == TargetType::TrackPan ? track.pan : track.volume;
}


CTimelineWnd::Knob &CTimelineWnd::TouchKnob(const Timeline::Target &target, float before)
{
	auto it = std::find_if(m_knobs.begin(), m_knobs.end(), [&](const auto &k) { return k.target == target; });
	if(it == m_knobs.end())
	{
		Knob knob;
		knob.target = target;
		knob.before = knob.last = before;
		knob.passes.emplace_back();
		m_knobs.push_back(knob);
		it = m_knobs.end() - 1;
		CriticalSection cs;
		m_doc.GetSoundFile().HoldTimelineTarget(target, true);
	}
	it->moved = ::GetTickCount64();
	return *it;
}


// Плагин мог сам сообщить о том, что сделал с ним граф: это не рука.
bool CTimelineWnd::MovedByGraph(const Timeline::Target &target, float value) const
{
	CriticalSection cs;
	return m_doc.GetSoundFile().IsTimelineGraphValue(target, value);
}


// Раз в кадр. m_cursor здесь — ещё прежнее место.
void CTimelineWnd::RecordKnobs(double cursor)
{
	const auto touched = m_doc.TakeTouched();
	if(RecordsKnobs() && cursor >= 0)
	{
		for(const auto &[slot, param] : touched)
		{
			const Timeline::Target target{TargetType::PluginParam, static_cast<uint16>(slot), param};
			if(!TargetExists(target))
				continue;
			const bool known = std::any_of(m_knobs.begin(), m_knobs.end(), [&](const auto &k) { return k.target == target; });
			const float value = KnobValue(target);
			if(!known && MovedByGraph(target, value))
				continue;
			const auto before = m_knobStart.find({slot, param});
			TouchKnob(target, before != m_knobStart.end() ? before->second : value);
		}
		const bool jump = m_cursor >= 0 && cursor < m_cursor - 0.25;
		const int32 now = Round(cursor * Beat, 1);
		const bool pressed = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
		for(auto &knob : m_knobs)
		{
			if(jump && !knob.passes.back().empty())
			{
				if(knob.steady.time > knob.passes.back().back().time)
					knob.passes.back().push_back(knob.steady);
				knob.passes.emplace_back();
			}
			auto &pass = knob.passes.back();
			const float value = KnobValue(knob.target);
			// Удержанная на месте ручка тоже пишется.
			if(value != knob.last || knob.target.IsTrack() || pressed)
				knob.moved = ::GetTickCount64();
			knob.last = value;
			Timeline::Point point;
			point.time = now;
			point.value = value;
			// Между ступеньками линия идёт наклонно, а где ручка постояла — ровно.
			if(pass.empty())
			{
				pass.push_back(point);
				knob.changed = ::GetTickCount64();
			} else if(value != pass.back().value)
			{
				if(::GetTickCount64() - knob.changed >= KnobStep && knob.steady.time > pass.back().time)
					pass.push_back(knob.steady);
				if(pass.back().time >= now)
					pass.back().value = value;
				else
					pass.push_back(point);
				knob.changed = ::GetTickCount64();
			}
			knob.steady = point;
			if(knob.moved != knob.rest)
			{
				knob.rest = knob.moved;
				knob.restPass = knob.passes.size();
				knob.restTime = now;
			}
		}
	}
	if(m_drag == Drag::None && !m_knobs.empty())
		FinishKnobs(!RecordsKnobs() || cursor < 0);
}


// Отпущенные ручки уходят в графы, каждая — отдельным шагом отмены.
void CTimelineWnd::FinishKnobs(bool all)
{
	const bool pressed = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
	for(size_t i = 0; i < m_knobs.size();)
	{
		if(!all && (pressed || ::GetTickCount64() - m_knobs[i].moved < KnobRest))
		{
			i++;
			continue;
		}
		Knob knob = m_knobs[i];
		knob.End();
		m_knobs.erase(m_knobs.begin() + i);
		Change([&](Timeline::Data &data) { ApplyKnob(data, knob); });
		ReleaseKnob(knob);
	}
}


// Ползунок дорожки отпустили: правка идёт одним шагом вместе с его перетаскиванием.
void CTimelineWnd::FinishTrackKnob()
{
	const auto it = std::find_if(m_knobs.begin(), m_knobs.end(), [](const auto &k) { return k.target.IsTrack(); });
	if(it == m_knobs.end())
		return;
	Knob knob = *it;
	knob.End();
	m_knobs.erase(it);
	Live([&](Timeline::Data &data) { ApplyKnob(data, knob); });
	ReleaseKnob(knob);
}


void CTimelineWnd::ReleaseKnob(const Knob &knob)
{
	if(knob.target.type == TargetType::PluginParam)
		m_knobStart[{static_cast<PLUGINDEX>(knob.target.index), knob.target.param}] = knob.last;
	CriticalSection cs;
	m_doc.GetSoundFile().HoldTimelineTarget(knob.target, false);
}


void CTimelineWnd::ApplyKnob(Timeline::Data &data, const Knob &knob) const
{
	auto passes = knob.passes;
	// Пока ждали, не двинут ли ещё, ручка стояла: это уже не запись.
	if(knob.restPass && knob.restPass <= passes.size() && !passes[knob.restPass - 1].empty() && knob.restTime > passes[knob.restPass - 1].front().time && !knob.target.IsTrack())
	{
		passes.resize(std::min(passes.size(), knob.restPass));
		std::erase_if(passes.back(), [&](const auto &p) { return p.time > knob.restTime; });
	}
	std::erase_if(passes, [](const auto &p) { return p.empty(); });
	if(passes.empty())
		return;
	float before = knob.before;
	if(knob.target.IsTrack())
	{
		// Граф дорожки действует поверх её ползунка. Ползунок встаёт на самое громкое место (панорама — в центр),
		// а прежние графы пересчитываются, чтобы звучали как раньше.
		EnsureTracks(data, knob.target.index + 1);
		auto &track = data.tracks[knob.target.index];
		const bool pan = knob.target.type == TargetType::TrackPan;
		const float was = before;
		float top = std::max(was, 0.0f);
		for(const auto &pass : passes)
			for(const auto &p : pass)
				top = std::max(top, p.value);
		if(top <= 0.0f)
			top = 1.0f;
		const auto convert = [&](float v) { return std::clamp(pan ? v / 2 + 0.5f : v / top, 0.0f, 1.0f); };
		const bool moved = pan ? was != 0.0f : was != top;
		(pan ? track.pan : track.volume) = pan ? 0.0f : top;
		before = convert(was);
		for(auto &pass : passes)
			for(auto &p : pass)
				p.value = convert(p.value);
		if(moved)
		{
			for(auto &part : data.parts)
				if(part.target == knob.target)
					for(auto &p : part.points)
					{
						p.value = std::clamp(pan ? p.value + was / 2 : p.value * was / top, 0.0f, 1.0f);
						p.pen.Scale(1, pan ? 1.0 : was / top);
					}
			data.CoverStart(knob.target, before);
		}
	}
	for(const auto &pass : passes)
		data.RecordGraph(knob.target, before, pass, Round(BeatsPerBar() * Beat, 1));
}


////////////////////////////////////////////////////////////////////////////////
// Дубли: несколько вариантов одного сегмента, звучит выбранный

bool CTimelineWnd::CanTake(size_t clip) const
{
	return clip < Data().clips.size() && Data().parts[Data().clips[clip].part].target.type == TargetType::Notes;
}


// Новый дубль становится выбранным. Без копии он пуст, но инструмент и строки барабанов те же.
bool CTimelineWnd::AddTake(Timeline::Data &data, size_t index, bool copy)
{
	auto &clip = data.clips[index];
	if(data.parts.size() >= Timeline::MaxParts || clip.takes.size() >= Timeline::MaxTakes)
		return false;
	Timeline::Part part = data.parts[clip.part];
	if(!copy)
		part.notes.clear();
	if(clip.takes.empty())
	{
		clip.takes.push_back(clip.part);
		clip.take = 0;
	}
	clip.part = static_cast<uint16>(data.parts.size());
	clip.take = static_cast<uint8>(clip.takes.size());
	clip.takes.push_back(clip.part);
	data.parts.push_back(std::move(part));
	return true;
}


void CTimelineWnd::NewTake(bool copy)
{
	const auto clips = m_clips;
	ClearSelection();
	Change([&](Timeline::Data &data)
	{
		for(size_t i : clips)
			if(CanTake(i))
				AddTake(data, i, copy);
	});
}


void CTimelineWnd::SelectTake(int take, int step)
{
	std::set<size_t> clips = m_clips;
	if(clips.empty() && m_current >= 0)
		clips.insert(m_current);
	std::erase_if(clips, [&](size_t i) { return i >= Data().clips.size() || Data().clips[i].takes.size() < 2; });
	if(clips.empty())
		return;
	m_notes.clear();
	Change([&](Timeline::Data &data)
	{
		for(size_t i : clips)
		{
			auto &clip = data.clips[i];
			const int count = static_cast<int>(clip.takes.size()), to = step ? (clip.take + step + count) % count : take;
			if(to >= count)
				continue;
			clip.take = static_cast<uint8>(to);
			clip.part = clip.takes[to];
		}
	});
}


// Остаётся один выбранный, или, наоборот, выбранный уходит.
void CTimelineWnd::DropTakes(bool others)
{
	const auto clips = m_clips;
	ClearSelection();
	Change([&](Timeline::Data &data)
	{
		for(size_t i : clips)
		{
			auto &clip = data.clips[i];
			if(clip.takes.size() < 2)
				continue;
			if(others)
			{
				clip.takes.clear();
				clip.take = 0;
				continue;
			}
			clip.takes.erase(clip.takes.begin() + clip.take);
			clip.take = static_cast<uint8>(std::min<size_t>(clip.take, clip.takes.size() - 1));
			clip.part = clip.takes[clip.take];
		}
	});
}


void CTimelineWnd::AppendTakes(CMenu &menu, const Timeline::Clip &clip) const
{
	for(size_t i = 0; i < clip.takes.size(); i++)
		menu.AppendMenu(MF_STRING | (i == clip.take ? MF_CHECKED : 0), TakeItems + i, MPT_CFORMAT("Take {}")(i + 1) + (i == clip.take ? _T("") : i == (clip.take + 1u) % clip.takes.size() ? _T("\tT") : _T("")));
	if(!clip.takes.empty())
		menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, 41, _T("New &Empty Take"));
	menu.AppendMenu(MF_STRING, 42, _T("New Take from a &Copy"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (clip.takes.empty() ? MF_GRAYED : 0), 43, _T("&Delete This Take"));
	menu.AppendMenu(MF_STRING | (clip.takes.empty() ? MF_GRAYED : 0), 44, _T("&Keep Only This Take"));
}


OPENMPT_NAMESPACE_END
