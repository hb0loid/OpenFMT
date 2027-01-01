/*
 * TimelineClips.cpp
 * -----------------
 * Purpose: Timeline window: snapping, trimming, cutting and muting segments, reversed and normalized recordings, groups of segments.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TempoDetect.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "AudioCriticalSection.h"
#include "HighDPISupport.h"
#include "Lang.h"
#include "Moddoc.h"
#include "Reporting.h"
#include "UpdateHints.h"
#include "../soundlib/Sndfile.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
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


// Кто едет вслед за edited: сегменты тех же дорожек, что начались позже. Графы стоят.
std::set<size_t> CTimelineWnd::Followers(const std::set<size_t> &edited) const
{
	std::set<size_t> result;
	const auto &data = m_before;
	std::map<uint16, int32> first;
	for(size_t i : edited)
	{
		if(i >= data.clips.size())
			continue;
		const auto &clip = data.clips[i];
		auto [at, added] = first.emplace(clip.track, clip.start);
		at->second = std::min(at->second, clip.start);
	}
	for(size_t i = 0; i < data.clips.size(); i++)
	{
		const auto &clip = data.clips[i];
		if(const auto at = first.find(clip.track); !edited.count(i) && at != first.end() && clip.start > at->second && !data.parts[clip.part].IsGraph())
			result.insert(i);
	}
	return result;
}


// Сдвигает их на столько, на сколько сдвинулся ближайший правленый слева: его начало или конец.
void CTimelineWnd::Ripple(Timeline::Data &data, const std::set<size_t> &edited, bool byStart) const
{
	for(size_t i : Followers(edited))
	{
		const auto &clip = m_before.clips[i];
		size_t closest = i;
		for(size_t e : edited)
			if(e < m_before.clips.size() && m_before.clips[e].track == clip.track && m_before.clips[e].start < clip.start && (closest == i || m_before.clips[e].start > m_before.clips[closest].start))
				closest = e;
		if(closest == i)
			continue;
		const auto &was = m_before.clips[closest], &now = data.clips[closest];
		const int32 shift = byStart ? now.start - was.start : (now.start + now.length) - (was.start + was.length);
		data.clips[i].start = std::max(int32(0), clip.start + shift);
	}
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


// Разрезает в этих местах все дорожки; если сегментов стало бы слишком много, не меняет ничего.
bool CTimelineWnd::CutAll(Timeline::Data &data, std::initializer_list<int32> times) const
{
	const auto was = data.clips;
	for(const int32 at : times)
	{
		for(size_t i = 0, count = data.clips.size(); i < count; i++)
		{
			if(at <= data.clips[i].start || at >= data.clips[i].start + data.clips[i].length || CutClip(data, i, at))
				continue;
			data.clips = was;
			return false;
		}
	}
	return true;
}


// Ставит сразу за частью песни её копию, остальное отодвигается. Партии у копии общие с оригиналом.
void CTimelineWnd::RepeatPart(int32 from, int32 to)
{
	const int32 length = to - from;
	if(length <= 0 || !Free())
		return;
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	Change([&](Timeline::Data &data)
	{
		const Timeline::Data was = data;
		if(!CutAll(data, {from, to}))
			return;
		const auto inside = [&](int32 time) { return time >= from && time < to; };
		const size_t clips = data.clips.size(), markers = data.markers.size();
		const auto copies = std::count_if(data.clips.begin(), data.clips.end(), [&](const auto &c) { return inside(c.start); });
		const auto marks = std::count_if(data.markers.begin(), data.markers.end(), [&](const auto &m) { return inside(m.time); });
		if(clips + copies > Timeline::MaxClips || markers + marks > Timeline::MaxMarkers)
		{
			data = was;
			return;
		}
		for(size_t i = 0; i < clips; i++)
		{
			auto clip = data.clips[i];
			if(clip.start >= to)
				data.clips[i].start += length;
			if(!inside(clip.start))
				continue;
			clip.start += length;
			data.clips.push_back(std::move(clip));
		}
		data.Regroup(clips);
		for(size_t i = 0; i < markers; i++)
		{
			auto marker = data.markers[i];
			if(marker.time >= to)
				data.markers[i].time += length;
			if(!inside(marker.time))
				continue;
			marker.time += length;
			data.markers.push_back(std::move(marker));
		}
		if(data.song.end >= to)
			data.song.end += length;
		if(data.song.loop >= to)
			data.song.loop += length;
	});
	UpdateScrollBar();
	Redraw();
}


// Меняет местами две соседние части песни.
void CTimelineWnd::SwapParts(int32 from, int32 middle, int32 to)
{
	if(from >= middle || middle >= to || !Free())
		return;
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	const auto move = [&](int32 &time)
	{
		if(time >= from && time < middle)
			time += to - middle;
		else if(time >= middle && time < to)
			time -= middle - from;
	};
	bool moved = false;
	Change([&](Timeline::Data &data)
	{
		moved = CutAll(data, {from, middle, to});
		if(!moved)
			return;
		// Начало песни без метки после перестановки слилось бы с соседней частью.
		const auto marked = [&](int32 time) { return std::any_of(data.markers.begin(), data.markers.end(), [&](const auto &m) { return m.time == time; }); };
		if(!marked(from) && data.markers.size() < Timeline::MaxMarkers)
			data.markers.push_back({from, {}});
		for(auto &clip : data.clips)
			move(clip.start);
		for(auto &marker : data.markers)
			move(marker.time);
		move(data.song.loop);
	});
	// Петля вокруг одной из частей едет вместе с ней.
	auto loop = Loop();
	if(const bool first = loop.from >= from && loop.to <= middle, second = loop.from >= middle && loop.to <= to; moved && loop.Exists() && (first || second))
	{
		const int32 shift = first ? to - middle : from - middle;
		SetLoop(loop.from + shift, loop.to + shift, loop.on);
	}
	Redraw();
}


// Всё, что начинается в этой части песни.
void CTimelineWnd::SelectPart(int32 from, int32 to)
{
	m_clips.clear();
	ClearSelection();
	for(size_t i = 0; i < Data().clips.size(); i++)
		if(Data().clips[i].start >= from && Data().clips[i].start < to)
			m_clips.insert(i);
	if(!m_clips.empty())
		m_current = static_cast<int>(*m_clips.begin());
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
		if(!CutAll(data, {from, to}))
			return;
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
		if(!CutAll(data, {from}))
			return;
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

const CTimelineWnd::Block *CTimelineWnd::BlockAt(double beat) const
{
	for(const auto &b : m_blocks)
		if(beat >= b.start && (beat < b.end || &b == &m_blocks.back()))
			return &b;
	return nullptr;
}


bool CTimelineWnd::CanMuteBlocks() const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	return sndFile.GetType() == MOD_TYPE_MPT && !sndFile.m_famiTracker && !Free();
}


// Заглушается место в порядке, а не паттерн: его повторы звучат дальше.
void CTimelineWnd::MuteClips()
{
	// Мышь над полосой паттернов — речь о паттерне под ней.
	CPoint point;
	::GetCursorPos(&point);
	ScreenToClient(&point);
	if(PatternTrack().PtInRect(point))
	{
		if(const Block *block = BlockAt(XBeat(point.x)))
			MuteBlocks(m_orders.count(block->order) ? m_orders : std::set<ORDERINDEX>{block->order});
		return;
	}
	if(!m_orders.empty())
		return MuteBlocks(m_orders);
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
	auto [from, to] = BlockRange();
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


// Копия — сразу под дорожкой, со связанными копиями сегментов и своими копиями эффектов.
// Папка копируется вместе с содержимым.
void CTimelineWnd::DuplicateTrack(int track)
{
	const int count = static_cast<int>(Data().GroupEnd(track)) - track;
	if(track >= static_cast<int>(Data().tracks.size()) || Data().tracks.size() + count > Timeline::MaxTracks)
		return;
	CloseEffects();
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	Change([&](Timeline::Data &data)
	{
		std::vector<Timeline::Track> copies(data.tracks.begin() + track, data.tracks.begin() + track + count);
		for(auto &copy : copies)
		{
			copy.plugin = 0;
			copy.id = Timeline::Track::NewID();
		}
		data.InsertTracks(track + count, copies);
		const auto inside = [&](int t) { return t >= track && t < track + count; };
		const size_t old = data.clips.size();
		std::map<uint16, uint16> graphs;
		for(size_t i = 0; i < old && data.clips.size() < Timeline::MaxClips; i++)
		{
			if(!inside(data.clips[i].track))
				continue;
			auto clip = data.clips[i];
			if(const auto &part = data.parts[clip.part]; part.IsGraph())
			{
				// Граф самой дорожки у копии свой, а остальные управляют тем же самым, что и были.
				if(!part.target.IsTrack() || !inside(part.target.index) || data.parts.size() >= Timeline::MaxParts)
					continue;
				const auto [it, added] = graphs.emplace(clip.part, static_cast<uint16>(data.parts.size()));
				if(added)
				{
					data.parts.push_back(Timeline::Part(data.parts[clip.part]));
					data.parts.back().target.index = static_cast<uint16>(data.parts.back().target.index + count);
				}
				clip.part = it->second;
			}
			clip.track = static_cast<uint16>(clip.track + count);
			data.clips.push_back(clip);
		}
		data.Regroup(old);
	});
	for(int t = track; t < track + count; t++)
		PluginChain::CopyTrack(m_doc, t, t + count);
	OrderFolders();
	UpdateScrollBar();
	Redraw();
}


void CTimelineWnd::FoldTrack(int track)
{
	if(!Data().IsFolder(track))
		return;
	{
		CriticalSection cs;
		auto &folded = m_doc.GetSoundFile().m_timeline.tracks[track].folded;
		folded = !folded;
	}
	m_doc.SetModified();
	CloseEffects();
	ClampScroll();
	UpdateScrollBar();
	Redraw();
}


void CTimelineWnd::ChangeFolder(int track, int command)
{
	CloseEffects();
	Change([&](Timeline::Data &data)
	{
		auto &tracks = data.tracks;
		switch(command)
		{
		case 11:
			{
				Timeline::Track folder;
				folder.name = mpt::ToCharset(mpt::Charset::UTF8, CString(Lang::Tr(_T("New Folder"))));
				data.InsertTracks(track, {folder});
				tracks[track + 1].nested = true;
			}
			break;
		case 12:
			tracks[track].nested = true;
			tracks[data.Folder(track)].folded = false;
			break;
		case 13:
			{
				// Дорожка встаёт сразу за папкой, иначе она забрала бы себе остальные.
				std::vector<int> order;
				const int end = static_cast<int>(data.GroupEnd(data.Folder(track)));
				for(int t = 0; t < static_cast<int>(tracks.size()); t++)
				{
					if(t != track)
						order.push_back(t);
					if(t == end - 1)
						order.push_back(track);
				}
				tracks[track].nested = false;
				data.ReorderTracks(order);
			}
			break;
		case 15:
			for(size_t t = track + 1, end = data.GroupEnd(track); t < end; t++)
				tracks[t].nested = false;
			tracks[track].folded = false;
			break;
		}
	});
	OrderFolders();
	UpdateScrollBar();
}


// Эффекты папки должны стоять в слотах после эффектов её дорожек: звук идёт только из младшего слота в старший.
void CTimelineWnd::OrderFolders()
{
	for(uint32 track = 0; track < Data().tracks.size(); track++)
		if(Data().IsFolder(track))
			PluginChain::MoveAfterInstruments(m_doc, track);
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


// Начала выделенных встают на сетку, звук едет вместе с ними.
void CTimelineWnd::AlignClips()
{
	const int32 row = Timeline::TicksPerBeat / static_cast<int32>(std::max(m_doc.GetSoundFile().m_nDefaultRowsPerBeat, ROWINDEX(1)));
	const int32 step = SnapClip() > 1 ? SnapClip() : std::max(row, int32(1));
	Change([&](Timeline::Data &data)
	{
		for(size_t i : m_clips)
			data.clips[i].start = std::max(0, Round(data.clips[i].start, step));
	});
}


////////////////////////////////////////////////////////////////////////////////
// Разрезы по звуку

// Запись глазами сегмента: отсчёты по порядку игры, все каналы вместе.
template<typename Fn>
static void ScanSample(const ModSample &sample, bool reverse, size_t from, size_t to, const Fn &fn)
{
	const int channels = sample.GetNumChannels();
	const bool wide = sample.uFlags[CHN_16BIT];
	for(size_t i = from; i < to; i++)
	{
		const size_t at = (reverse ? sample.nLength - 1 - i : i) * channels;
		float value = 0;
		for(int c = 0; c < channels; c++)
			value += wide ? sample.sample16()[at + c] / 32768.0f : sample.sample8()[at + c] / 128.0f;
		fn(i, value / channels);
	}
}


std::vector<std::pair<double, bool>> CTimelineWnd::FindSilence(const Timeline::Part &part, const Timeline::Clip &clip) const
{
	const ModSample &sample = *PartSample(part);
	const size_t from = std::min<size_t>(clip.source, sample.nLength), to = static_cast<size_t>(std::clamp(SourceAt(part, clip, clip.length), static_cast<double>(from), static_cast<double>(sample.nLength)));
	const double rate = std::max(sample.nC5Speed, uint32(1));
	const size_t block = std::max<size_t>(1, static_cast<size_t>(rate * 0.005));
	std::vector<float> peaks((to - from) / block + 1, 0.0f);
	ScanSample(sample, part.IsReversed(), from, to, [&](size_t i, float value) { auto &peak = peaks[(i - from) / block]; peak = std::max(peak, std::abs(value)); });
	// Тихо — на 42 дБ ниже самого громкого места.
	const float limit = std::max(*std::max_element(peaks.begin(), peaks.end()) * 0.008f, 0.0005f);
	std::vector<std::pair<double, bool>> cuts;
	for(size_t i = 0; i < peaks.size();)
	{
		if(peaks[i] > limit)
		{
			i++;
			continue;
		}
		size_t end = i;
		while(end < peaks.size() && peaks[end] <= limit)
			end++;
		// Хвост и подход к следующему звуку остаются.
		const double first = i == 0 ? static_cast<double>(from) : from + static_cast<double>(i * block) + rate * 0.03, last = end == peaks.size() ? static_cast<double>(to) : from + static_cast<double>(end * block) - rate * 0.005;
		if(last - first >= rate * 0.1)
		{
			cuts.emplace_back(first, true);
			cuts.emplace_back(last, false);
		}
		i = end;
	}
	return cuts;
}


// Где в сегменте удары.
std::vector<std::pair<double, bool>> CTimelineWnd::FindAttacks(const Timeline::Part &part, const Timeline::Clip &clip, int sensitivity) const
{
	const ModSample &sample = *PartSample(part);
	const size_t from = std::min<size_t>(clip.source, sample.nLength), to = static_cast<size_t>(std::clamp(SourceAt(part, clip, clip.length), static_cast<double>(from), static_cast<double>(sample.nLength)));
	std::vector<std::pair<double, bool>> cuts;
	for(const size_t hit : FindHits(to - from, sample.nC5Speed, SampleReader(sample, from, part.IsReversed()), sensitivity))
		cuts.emplace_back(static_cast<double>(from + hit), false);
	return cuts;
}


// Запись разрезается по ударам на набор сэмплов одного инструмента, а сегмент становится нотами, которые играют её как прежде.
void CTimelineWnd::ClipToKit(int index, int sensitivity)
{
	if(index < 0 || index >= static_cast<int>(Data().clips.size()) || !PartSample(Data().parts[Data().clips[index].part]) || !EnsureFormat())
		return;
	auto &sndFile = m_doc.GetSoundFile();
	const auto clip = Data().clips[index];
	const auto part = Data().parts[clip.part];
	const ModSample &own = *PartSample(part);
	const bool plain = !part.FitsBeats() && !part.IsStretched() && part.pitch == 0;
	const uint32 rate = plain ? own.nC5Speed : std::clamp(own.nC5Speed, uint32(44100), uint32(192000));
	const int channels = own.GetNumChannels();
	const CString name = part.name.empty() ? PartName(part) : mpt::ToCString(mpt::Charset::UTF8, part.name);
	std::vector<SmpLength> cuts;
	std::vector<uint8> keys;
	INSTRUMENTINDEX instrument = INSTRUMENTINDEX_INVALID;
	{
		CWaitCursor wait;
		std::vector<float> mix;
		auto muteless = Data().clips[index].mute;
		if(muteless)
		{
			CriticalSection cs;
			sndFile.m_timeline.clips[index].mute = false;
		}
		const bool mixed = sndFile.MixTimelineAudio({static_cast<size_t>(index)}, m_rows, clip.start, clip.start + clip.length, rate, channels, mix);
		if(muteless)
		{
			CriticalSection cs;
			sndFile.m_timeline.clips[index].mute = true;
		}
		if(!mixed)
			return;
		ModSample whole;
		whole.Initialize(sndFile.GetType());
		whole.uFlags.set(CHN_16BIT);
		whole.uFlags.set(CHN_STEREO, channels == 2);
		whole.nLength = static_cast<SmpLength>(mix.size() / channels);
		whole.nC5Speed = rate;
		if(!whole.AllocateSample())
		{
			Reporting::Error(_T("Not enough memory."), _T("Timeline"), this);
			return;
		}
		for(size_t i = 0; i < mix.size(); i++)
			whole.sample16()[i] = mpt::saturate_round<int16>(mix[i] * 32768.0f);
		for(const size_t hit : FindHits(whole.nLength, rate, SampleReader(whole), sensitivity))
			cuts.push_back(static_cast<SmpLength>(hit));
		if(!cuts.empty())
			instrument = m_doc.CreateKit(whole, mpt::ToCharset(sndFile.GetCharsetInternal(), name), 0, whole.nLength, cuts, keys);
		whole.FreeSample();
	}
	if(cuts.empty())
		Reporting::Information(_T("There are no hits to split at."), _T("Timeline"), this);
	if(instrument == INSTRUMENTINDEX_INVALID)
		return;
	Timeline::Part notes;
	notes.name = mpt::ToCharset(mpt::Charset::UTF8, name);
	notes.instrument = instrument;
	notes.target.param = Timeline::NotesExact;
	notes.length = clip.length;
	const double begin = Timeline::BeatToTime(m_rows, clip.start / Beat);
	const auto ticks = [&](SmpLength frame) { return std::clamp(static_cast<int32>(std::lround(Timeline::TimeToBeat(m_rows, begin + frame / static_cast<double>(rate)) * Beat)) - clip.start, int32(0), clip.length); };
	for(size_t i = 0; i < keys.size(); i++)
	{
		Timeline::Note note;
		note.start = i ? ticks(cuts[i - 1]) : 0;
		note.length = (i < cuts.size() ? ticks(cuts[i]) : clip.length) - note.start;
		note.note = keys[i];
		note.volume = Timeline::MaxVolume;
		if(note.length > 0)
			notes.notes.push_back(std::move(note));
	}
	ClearSelection();
	Change([&](Timeline::Data &data)
	{
		if(data.parts.size() >= Timeline::MaxParts)
			return;
		Timeline::Clip to;
		to.part = static_cast<uint16>(data.parts.size());
		to.track = clip.track;
		to.start = clip.start;
		to.length = clip.length;
		to.group = clip.group;
		to.mute = clip.mute;
		data.parts.push_back(notes);
		data.clips[index] = to;
	});
	SelectClip(index);
	Redraw();
}


void CTimelineWnd::SplitBySound(int sensitivity)
{
	CWaitCursor wait;
	std::vector<std::pair<size_t, std::vector<std::pair<int32, bool>>>> all;
	for(size_t i : m_clips)
	{
		const auto &clip = Data().clips[i];
		const auto &part = Data().parts[clip.part];
		if(!PartSample(part))
			continue;
		std::vector<std::pair<int32, bool>> cuts;
		for(const auto &[source, silent] : sensitivity ? FindAttacks(part, clip, sensitivity) : FindSilence(part, clip))
			cuts.emplace_back(std::clamp(clip.start + static_cast<int32>(std::lround(TicksAt(part, clip, source))), clip.start, clip.start + clip.length), silent);
		if(!cuts.empty())
			all.emplace_back(i, std::move(cuts));
	}
	if(all.empty())
	{
		Reporting::Information(sensitivity ? _T("There are no hits to split at.") : _T("There is no silence to split at."), _T("Timeline"), this);
		return;
	}
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	std::set<size_t> pieces;
	Change([&](Timeline::Data &data)
	{
		pieces.clear();
		std::set<size_t> removed;
		for(const auto &[index, cuts] : all)
		{
			size_t now = index;
			pieces.insert(now);
			for(const auto &[at, silent] : cuts)
			{
				const auto clip = data.clips[now];
				if(at >= clip.start + clip.length - 1)
					break;
				if(at > clip.start)
				{
					if(!CutClip(data, now, at))
						break;
					now = data.clips.size() - 1;
					pieces.insert(now);
				}
				if(silent)
					removed.insert(now);
			}
		}
		// Номера оставшихся съезжают.
		std::set<size_t> kept;
		for(size_t i : pieces)
			if(!removed.count(i))
				kept.insert(i - std::distance(removed.begin(), removed.lower_bound(i)));
		pieces = std::move(kept);
		for(auto it = removed.rbegin(); it != removed.rend(); ++it)
			data.clips.erase(data.clips.begin() + *it);
	});
	m_clips = std::move(pieces);
	Redraw();
}


////////////////////////////////////////////////////////////////////////////////
// Склейка и обрезка сэмплов

bool CTimelineWnd::CanGlue() const
{
	return std::any_of(m_clips.begin(), m_clips.end(), [&](size_t i) { return !Data().clips[i].mute && PartSample(Data().parts[Data().clips[i].part]); });
}


// Выделенные записи каждой дорожки становятся одним сегментом с новым сэмплом: громкость, фейды, высота и растяжение уже в нём.
void CTimelineWnd::GlueClips()
{
	if(!CanGlue() || !EnsureFormat())
		return;
	CWaitCursor wait;
	auto &sndFile = m_doc.GetSoundFile();
	const auto &data = Data();
	std::map<uint16, std::vector<size_t>> tracks;
	for(size_t i : m_clips)
		if(!data.clips[i].mute && PartSample(data.parts[data.clips[i].part]))
			tracks[data.clips[i].track].push_back(i);
	struct Glued { Timeline::Part part; Timeline::Clip clip; };
	std::vector<Glued> glued;
	std::vector<std::shared_ptr<StoredSample>> stored;
	std::set<size_t> replaced;
	for(const auto &[track, clips] : tracks)
	{
		Glued g;
		g.clip.track = track;
		g.clip.start = int32_max;
		int32 end = 0;
		uint32 rate = 0;
		int channels = 1;
		bool sameRate = true;
		size_t first = clips.front();
		for(size_t i : clips)
		{
			const auto &clip = data.clips[i];
			const auto &part = data.parts[clip.part];
			const ModSample &sample = *PartSample(part);
			if(clip.start < data.clips[first].start)
				first = i;
			g.clip.start = std::min(g.clip.start, clip.start);
			end = std::max(end, clip.start + clip.length);
			channels = std::max<int>(channels, sample.GetNumChannels());
			const double own = part.FitsBeats() || part.IsStretched() || part.pitch != 0 ? 0.0 : sample.nC5Speed;
			sameRate &= own > 0 && (!rate || rate == sample.nC5Speed);
			rate = std::max(rate, sample.nC5Speed);
		}
		if(!sameRate)
			rate = std::clamp(rate, uint32(44100), uint32(192000));
		std::vector<float> mix;
		if(!sndFile.MixTimelineAudio(clips, m_rows, g.clip.start, end, rate, channels, mix))
			continue;
		float peak = 0;
		for(float value : mix)
			peak = std::max(peak, std::abs(value));
		// Громче шкалы сэмпл не бывает: остаток берёт на себя громкость сегмента.
		const float scale = peak > 1.0f ? 1.0f / peak : 1.0f;
		const SAMPLEINDEX index = m_doc.InsertSample();
		if(index == SAMPLEINDEX_INVALID)
			break;
		{
			CriticalSection cs;
			ModSample &sample = sndFile.GetSample(index);
			sample.uFlags.set(CHN_16BIT);
			sample.uFlags.set(CHN_STEREO, channels == 2);
			sample.nLength = static_cast<SmpLength>(mix.size() / channels);
			sample.nC5Speed = rate;
			if(!sample.AllocateSample())
			{
				sample.Initialize(sndFile.GetType());
				Reporting::Error(_T("Not enough memory."), _T("Timeline"), this);
				break;
			}
			for(size_t i = 0; i < mix.size(); i++)
				sample.sample16()[i] = mpt::saturate_round<int16>(mix[i] * scale * 32768.0f);
			sample.PrecomputeLoops(sndFile, false);
			const auto &source = data.parts[data.clips[first].part];
			const CString name = source.name.empty() ? PartName(source) : mpt::ToCString(mpt::Charset::UTF8, source.name);
			sndFile.m_szNames[index] = mpt::ToCharset(sndFile.GetCharsetInternal(), name);
			g.part.name = mpt::ToCharset(mpt::Charset::UTF8, name);
		}
		m_doc.UpdateAllViews(nullptr, SampleHint(index).Info().Data().Names());
		// Отмена убирает и сам сэмпл: в песне он больше не нужен.
		stored.push_back(std::make_shared<StoredSample>());
		stored.back()->index = index;
		stored.back()->sample.Initialize(sndFile.GetType());
		stored.back()->expected = sndFile.GetSample(index).samplev();
		g.part.target = {Timeline::TargetType::Audio, index};
		g.clip.length = g.part.length = end - g.clip.start;
		g.clip.boost = peak > 1.0f ? std::clamp(peak, 1.0001f, Timeline::MaxBoost) : 1.0f;
		g.clip.group = data.clips[first].group;
		glued.push_back(std::move(g));
		replaced.insert(clips.begin(), clips.end());
	}
	if(glued.empty())
		return;
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	Change([&](Timeline::Data &d)
	{
		if(d.parts.size() + glued.size() > Timeline::MaxParts)
			return;
		for(auto it = replaced.rbegin(); it != replaced.rend(); ++it)
			d.clips.erase(d.clips.begin() + *it);
		for(const auto &g : glued)
		{
			d.clips.push_back(g.clip);
			d.clips.back().part = static_cast<uint16>(d.parts.size());
			d.parts.push_back(g.part);
		}
	});
	if(!m_undo.empty())
		m_undo.back().samples = std::move(stored);
	for(size_t i = Data().clips.size() - glued.size(); i < Data().clips.size(); i++)
		m_clips.insert(i);
	if(glued.size() == 1)
		SelectClip(static_cast<int>(Data().clips.size()) - 1);
	Redraw();
}


// Сегменты с нотами из выделенных: хотя бы два.
bool CTimelineWnd::CanMerge() const
{
	return std::count_if(m_clips.begin(), m_clips.end(), [&](size_t i) { return !Data().clips[i].mute && Data().parts[Data().clips[i].part].target.type == Timeline::TargetType::Notes; }) > 1;
}


// Выделенные сегменты с нотами, на одной дорожке или на нескольких, становятся одним. Звучат ноты как раньше: громкость и панорама
// их дорожек переходят в сами ноты, повторы партии разворачиваются, а голоса, которые шли порознь, остаются порознь и внутри сегмента.
void CTimelineWnd::MergeClips()
{
	if(!CanMerge() || !EnsureFormat())
		return;
	const auto &data = Data();
	std::vector<size_t> sources;
	for(size_t i : m_clips)
		if(!data.clips[i].mute && data.parts[data.clips[i].part].target.type == Timeline::TargetType::Notes)
			sources.push_back(i);
	std::sort(sources.begin(), sources.end(), [&](size_t a, size_t b) { return std::pair{data.clips[a].start, data.clips[a].track} < std::pair{data.clips[b].start, data.clips[b].track}; });
	// Дорожка — самая громкая из них: ноты с остальных становятся тише, а сделать их громче было бы нечем. Среди равных — верхняя.
	uint16 track = data.clips[sources.front()].track;
	for(size_t i : sources)
	{
		const uint16 t = data.clips[i].track;
		if(const float a = data.Gain(t).first, b = data.Gain(track).first; a > b || (a == b && t < track))
			track = t;
	}
	const auto gain = data.Gain(track);

	// Между частями мог остаться невыделенный сегмент: через него не перешагиваем.
	std::vector<std::vector<size_t>> runs;
	int32 end = 0;
	for(size_t i : sources)
	{
		const auto &clip = data.clips[i];
		const bool blocked = !runs.empty() && std::any_of(data.clips.begin(), data.clips.end(), [&](const auto &c)
			{ return c.track == track && !m_clips.count(&c - data.clips.data()) && c.start >= end && c.start < clip.start; });
		if(runs.empty() || blocked)
		{
			runs.emplace_back();
			end = 0;
		}
		runs.back().push_back(i);
		end = std::max(end, clip.start + clip.length);
	}

	struct Merged { Timeline::Part part; Timeline::Clip clip; };
	std::vector<Merged> merged;
	std::set<size_t> replaced;
	for(const auto &run : runs)
	{
		if(run.size() < 2)
			continue;
		Merged m;
		const auto &first = data.clips[run.front()];
		m.clip.track = track;
		m.clip.start = first.start;
		m.part.name = data.parts[first.part].name;
		if(std::any_of(run.begin(), run.end(), [&](size_t i) { return data.parts[data.clips[i].part].IsExact(); }))
			m.part.target.param = Timeline::NotesExact;
		int32 last = 0;
		bool sameName = true, drums = true;
		std::vector<std::pair<Timeline::Note, INSTRUMENTINDEX>> notes;
		std::map<INSTRUMENTINDEX, size_t> uses;
		// Голос — это дорожка, её слой, если сегменты на ней наложены, и голос внутри партии.
		std::map<std::tuple<uint16, size_t, uint8>, size_t> lines;
		std::map<uint16, std::vector<int32>> layers;
		std::vector<size_t> lineOf;
		for(size_t i : run)
		{
			const auto &clip = data.clips[i];
			const auto &part = data.parts[clip.part];
			const int32 clipEnd = clip.start + clip.length;
			last = std::max(last, clipEnd);
			sameName &= part.name == m.part.name;
			drums &= !part.drums.empty();
			for(const auto &row : part.drums)
				if(std::find(m.part.drums.begin(), m.part.drums.end(), row) == m.part.drums.end())
					m.part.drums.push_back(row);
			m.part.strip.insert(m.part.strip.end(), part.strip.begin(), part.strip.end());
			auto &ends = layers[clip.track];
			size_t layer = 0;
			while(layer < ends.size() && ends[layer] > clip.start)
				layer++;
			if(layer == ends.size())
				ends.push_back(0);
			ends[layer] = clipEnd;
			const auto own = data.Gain(clip.track);
			const float level = gain.first > 0 ? own.first / gain.first : 1.0f, pan = own.second - gain.second;
			for(int64 base = static_cast<int64>(clip.start) - clip.offset; base < clipEnd; base += part.length)
			{
				for(size_t n = 0; n < part.notes.size() && part.notes[n].start < part.length; n++)
				{
					auto note = part.notes[n];
					const int64 start = base + note.start;
					if(start < clip.start || start >= clipEnd)
						continue;
					if(notes.size() >= Timeline::MaxNotes)
						return;
					// Раньше слайду ехать было не от чего, а теперь слева окажется нота соседнего сегмента.
					if(note.slide != Timeline::Slide::None)
						if(const int previous = part.Previous(n); previous < 0 || base + part.notes[previous].start < clip.start)
							note.slide = Timeline::Slide::None;
					note.length = static_cast<int32>(std::min<int64>(note.length, clipEnd - start));
					note.start = static_cast<int32>(start - m.clip.start);
					if(level != 1.0f)
						note.volume = static_cast<uint8>(std::clamp(static_cast<int>(std::lround(note.volume * level)), note.volume ? 1 : 0, static_cast<int>(Timeline::MaxVolume)));
					if(pan != 0.0f)
					{
						note.pan = static_cast<int8>(std::clamp(static_cast<int>(std::lround(note.pan + pan * 64)), -64, 64));
						for(auto &command : note.commands)
							if(command.command == CMD_PANNING8)
								command.param = static_cast<uint16>(std::clamp(static_cast<int>(std::lround(command.param + pan * 128)), 0, 255));
					}
					const auto instr = part.InstrumentOf(note);
					uses[instr]++;
					lineOf.push_back(lines.emplace(std::tuple{clip.track, layer, note.line}, lines.size()).first->second);
					notes.emplace_back(std::move(note), instr);
				}
			}
		}
		if(!sameName)
			m.part.name.clear();
		if(!drums)
			m.part.drums.clear();
		m.part.instrument = uses.empty() ? data.parts[first.part].instrument : std::max_element(uses.begin(), uses.end(), [](const auto &a, const auto &b) { return a.second < b.second; })->first;
		for(size_t n = 0; n < notes.size(); n++)
		{
			auto &[note, instr] = notes[n];
			note.instrument = instr == m.part.instrument ? INSTRUMENTINDEX(0) : instr;
			note.line = lines.size() > 1 ? static_cast<uint8>(1 + lineOf[n] % 255) : uint8(0);
			m.part.notes.push_back(std::move(note));
		}
		// Один из сегментов уже разложен по строкам: инструменты остальных встают к ним сами.
		if(!m.part.strip.empty())
		{
			std::stable_sort(m.part.notes.begin(), m.part.notes.end(), [](const auto &a, const auto &b) { return a.start < b.start; });
			const auto known = m.part.strip;
			for(const auto &row : m.part.AutoStrip())
				if(std::none_of(known.begin(), known.end(), [&](const auto &k) { return k.instrument == row.instrument; }))
					m.part.strip.push_back(row);
		}
		m.clip.length = m.part.length = last - m.clip.start;
		merged.push_back(std::move(m));
		replaced.insert(run.begin(), run.end());
	}
	if(merged.empty())
		return;
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	Change([&](Timeline::Data &d)
	{
		if(d.parts.size() + merged.size() > Timeline::MaxParts)
			return;
		for(auto it = replaced.rbegin(); it != replaced.rend(); ++it)
			d.clips.erase(d.clips.begin() + *it);
		for(auto &m : merged)
		{
			m.clip.part = static_cast<uint16>(d.parts.size());
			d.clips.push_back(m.clip);
			d.parts.push_back(std::move(m.part));
		}
	});
	for(size_t i = Data().clips.size() - merged.size(); i < Data().clips.size(); i++)
		m_clips.insert(i);
	if(merged.size() == 1)
		SelectClip(static_cast<int>(Data().clips.size()) - 1);
	Redraw();
}


// Играет ли сэмпл ещё где-нибудь, кроме записей на таймлайне: в паттернах или нотами.
bool CTimelineWnd::SampleUsedOutside(SAMPLEINDEX sample) const
{
	const auto &sndFile = m_doc.GetSoundFile();
	std::set<INSTRUMENTINDEX> instruments;
	if(!sndFile.GetNumInstruments())
		instruments.insert(static_cast<INSTRUMENTINDEX>(sample));
	for(INSTRUMENTINDEX i = 1; i <= sndFile.GetNumInstruments(); i++)
		if(const auto *instrument = sndFile.Instruments[i]; instrument && std::find(std::begin(instrument->Keyboard), std::end(instrument->Keyboard), sample) != std::end(instrument->Keyboard))
			instruments.insert(i);
	if(std::any_of(instruments.begin(), instruments.end(), [&](INSTRUMENTINDEX i) { return Data().UsesInstrument(i); }))
		return true;
	for(const auto &pattern : sndFile.Patterns)
		if(pattern.IsValid() && std::any_of(pattern.cbegin(), pattern.cend(), [&](const ModCommand &m) { return m.instr && instruments.count(m.instr); }))
			return true;
	return false;
}


// В сэмплах остаётся только то, что стоит на дорожках, с небольшим запасом по краям кусков.
void CTimelineWnd::TrimSamples()
{
	auto &sndFile = m_doc.GetSoundFile();
	struct Piece { size_t from, to, now = 0; };
	struct Trim { SAMPLEINDEX index; std::vector<Piece> pieces; size_t length = 0; };
	std::vector<Trim> trims;
	uint64 before = 0, after = 0;
	std::map<SAMPLEINDEX, std::vector<size_t>> uses;
	for(size_t i = 0; i < Data().clips.size(); i++)
		if(const auto &part = Data().parts[Data().clips[i].part]; PartSample(part))
			uses[part.target.index].push_back(i);
	for(const auto &[index, clips] : uses)
	{
		const ModSample &sample = sndFile.GetSample(index);
		if(sample.uFlags[SMP_KEEPONDISK] || sample.uFlags[CHN_ADLIB] || SampleUsedOutside(index))
			continue;
		const size_t margin = static_cast<size_t>(sample.nC5Speed * 0.1) + 64;
		Trim trim{index};
		for(size_t i : clips)
		{
			const auto &clip = Data().clips[i];
			const auto &part = Data().parts[clip.part];
			size_t from = std::min<size_t>(clip.source, sample.nLength), to = static_cast<size_t>(std::clamp(std::ceil(SourceAt(part, clip, clip.length)), static_cast<double>(from), static_cast<double>(sample.nLength)));
			if(part.IsReversed())
				from = sample.nLength - std::exchange(to, sample.nLength - from);
			trim.pieces.push_back({from > margin ? from - margin : 0, std::min<size_t>(to + margin, sample.nLength)});
		}
		std::sort(trim.pieces.begin(), trim.pieces.end(), [](const Piece &a, const Piece &b) { return a.from < b.from; });
		std::vector<Piece> joined;
		for(const auto &piece : trim.pieces)
		{
			if(!joined.empty() && piece.from <= joined.back().to)
				joined.back().to = std::max(joined.back().to, piece.to);
			else
				joined.push_back(piece);
		}
		for(auto &piece : joined)
		{
			piece.now = trim.length;
			trim.length += piece.to - piece.from;
		}
		trim.pieces = std::move(joined);
		if(trim.length < 64 || trim.length + sample.nC5Speed / 20 >= sample.nLength)
			continue;
		before += sample.GetSampleSizeInBytes();
		after += static_cast<uint64>(trim.length) * sample.GetBytesPerSample();
		trims.push_back(std::move(trim));
	}
	if(trims.empty())
	{
		Reporting::Information(_T("There is nothing to remove: the samples of the timeline are used in full or also play in patterns."), _T("Timeline"), this);
		return;
	}
	CString text;
	text.Format(static_cast<const TCHAR *>(Lang::Tr(_T("Only the parts of the samples that are on the timeline will stay in the song.\n\nSamples: %d\nSize: %.1f MB -> %.1f MB\n\nContinue?"))), static_cast<int>(trims.size()), before / 1048576.0, after / 1048576.0);
	if(Reporting::Confirm(text, _T("Timeline"), false, false, this) != cnfYes)
		return;
	CWaitCursor wait;
	std::vector<std::shared_ptr<StoredSample>> stored;
	for(const auto &trim : trims)
	{
		const ModSample &old = sndFile.GetSample(trim.index);
		auto item = std::make_shared<StoredSample>();
		item->index = trim.index;
		item->name = sndFile.m_szNames[trim.index];
		item->expected = old.samplev();
		item->sample = old;
		item->sample.pData.pSample = nullptr;
		item->sample.nLength = static_cast<SmpLength>(trim.length);
		if(!item->sample.AllocateSample())
		{
			Reporting::Error(_T("Not enough memory."), _T("Timeline"), this);
			return;
		}
		const size_t frame = old.GetBytesPerSample();
		for(const auto &piece : trim.pieces)
			std::memcpy(static_cast<std::byte *>(item->sample.samplev()) + piece.now * frame, static_cast<const std::byte *>(old.samplev()) + piece.from * frame, (piece.to - piece.from) * frame);
		// Петли и метки сэмпла были про всю запись.
		item->sample.nLoopStart = item->sample.nLoopEnd = item->sample.nSustainStart = item->sample.nSustainEnd = 0;
		item->sample.uFlags.reset(CHN_LOOP | CHN_SUSTAINLOOP | CHN_PINGPONGLOOP | CHN_PINGPONGSUSTAIN);
		item->sample.uFlags.set(SMP_MODIFIED);
		item->sample.RemoveAllCuePoints();
		item->sample.PrecomputeLoops(sndFile, false);
		stored.push_back(std::move(item));
	}
	const size_t undo = m_undo.size();
	const Timeline::Data was = Data();
	std::map<SAMPLEINDEX, const Trim *> byIndex;
	for(const auto &trim : trims)
		byIndex[trim.index] = &trim;
	const auto lengths = [&](SAMPLEINDEX index) { return static_cast<double>(sndFile.GetSample(index).nLength); };
	Change([&](Timeline::Data &data)
	{
		for(auto &clip : data.clips)
		{
			const auto &part = data.parts[clip.part];
			const auto trim = part.IsAudio() ? byIndex.find(part.target.index) : byIndex.end();
			if(trim == byIndex.end())
				continue;
			const size_t length = static_cast<size_t>(lengths(part.target.index));
			size_t place = std::min<size_t>(clip.source, length);
			if(part.IsReversed())
				place = length - place;
			for(const auto &piece : trim->second->pieces)
			{
				if(place < piece.from || place > piece.to)
					continue;
				place = place - piece.from + piece.now;
				break;
			}
			clip.source = static_cast<uint32>(part.IsReversed() ? trim->second->length - place : place);
		}
		// Запись, подогнанная под доли, занимает их теперь меньше.
		for(auto &part : data.parts)
			if(const auto trim = part.FitsBeats() ? byIndex.find(part.target.index) : byIndex.end(); trim != byIndex.end())
				part.length = std::max(1, static_cast<int32>(std::llround(part.length * (trim->second->length / lengths(part.target.index)))));
	});
	SwapSamples(stored);
	if(m_undo.size() > undo || (!m_undo.empty() && !m_undo.back().order && static_cast<const Timeline::Data &>(m_undo.back()) == was))
	{
		m_undo.back().samples = std::move(stored);
	} else
	{
		// Начала кусков не сдвинулись: обрезан только хвост.
		m_undo.push_back(was);
		m_undo.back().samples = std::move(stored);
		m_redo.clear();
		m_doc.SetModified();
	}
	m_peaks.clear();
	SongChanged();
	Redraw();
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
