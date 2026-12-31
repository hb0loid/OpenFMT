/*
 * TimelineLane.cpp
 * ----------------
 * Purpose: Timeline window: the lane below the notes and the automation graphs shown in it.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "HighDPISupport.h"
#include "Lang.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "TrackerSettings.h"
#include "../soundlib/Sndfile.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;
using Timeline::TargetType;


CRect CTimelineWnd::LaneSplitter() const
{
	const CRect lane = VolumeArea();
	return CRect(EditorLeft(), lane.top - S(3), lane.right, lane.top + S(3));
}


CRect CTimelineWnd::LaneDrawButton() const
{
	const CRect lane = VolumeArea();
	if(!IsLaneGraph() || lane.Height() < S(44))
		return {};
	return CRect(EditorLeft() + S(2), lane.top + S(24), lane.left - S(2), lane.top + S(42));
}


int CTimelineWnd::LaneHeight() const { return MulDiv(VolumeArea().Height(), 100, std::max(1, S(100))); }


// Чьи параметры предлагает полоса: выделенной ноты, а без выделения — сегмента.
INSTRUMENTINDEX CTimelineWnd::LaneInstrument() const
{
	const auto *part = CurrentPart();
	return !part ? INSTRUMENTINDEX(0) : m_notes.empty() ? part->instrument : part->InstrumentOf(m_notes.front());
}


// Параметр дорожки или инструмента переходит к тому, чей сегмент открыт.
Timeline::Target CTimelineWnd::LaneTarget() const
{
	auto target = m_laneTarget;
	if(m_laneFollows && CurrentPart())
	{
		if(target.IsTrack())
			target.index = Data().clips[m_current].track;
		else if(target.IsInstrument())
			target.index = CurrentPart()->instrument;
	}
	return target;
}


void CTimelineWnd::LaneMenu()
{
	enum { Track = 100, Instrument = 200, Other = 300, Open, Reset };
	const auto now = LaneTarget();
	const bool graph = IsLaneGraph();
	CMenu menu, track, instrument;
	menu.CreatePopupMenu();
	track.CreatePopupMenu();
	instrument.CreatePopupMenu();
	for(int i = 0; i < static_cast<int>(Lane::Count); i++)
		menu.AppendMenu(MF_STRING | (!graph && i == static_cast<int>(m_lane) ? MF_CHECKED : 0), i + 1, LaneName(static_cast<Lane>(i)));
	menu.AppendMenu(MF_SEPARATOR);
	const uint16 row = Data().clips[m_current].track, ins = static_cast<uint16>(LaneInstrument());
	std::vector<Timeline::Target> targets;
	const auto add = [&](CMenu &sub, UINT first, const Timeline::Target &target)
	{
		if(!TargetExists(target))
			return;
		sub.AppendMenu(MF_STRING | (graph && target == now ? MF_CHECKED : 0), first + static_cast<UINT>(targets.size()), TargetParamName(target));
		targets.push_back(target);
	};
	add(track, Track, {TargetType::TrackVolume, row});
	add(track, Track, {TargetType::TrackPan, row});
	add(instrument, Instrument, {TargetType::InstrumentVolume, ins});
	add(instrument, Instrument, {TargetType::InstrumentPan, ins});
	if(const auto *sample = TargetSample(ins); sample && sample->HasSampleData() && !sample->uFlags[CHN_ADLIB])
	{
		add(instrument, Instrument, {TargetType::InstrumentCutoff, ins});
		add(instrument, Instrument, {TargetType::InstrumentResonance, ins});
	}
	for(const auto type : {TargetType::FMVibrato, TargetType::FMTremolo, TargetType::FMLfoSpeed})
		add(instrument, Instrument, {type, ins});
	for(uint32 op = 0; op < 8; op++)
		add(instrument, Instrument, {TargetType::FMLevel, ins, op});
	const auto escape = [](CString text) { text.Replace(_T("&"), _T("&&")); return text; };
	if(track.GetMenuItemCount())
		menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(track.Detach()), Lang::Tr(_T("Track")) + _T(": ") + escape(TrackName(row)));
	if(instrument.GetMenuItemCount())
		menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(instrument.Detach()), Lang::Tr(_T("Instrument")) + _T(": ") + escape(InstrumentName(ins)));
	menu.AppendMenu(MF_STRING, Other, _T("&Other Parameter..."));
	menu.AppendMenu(MF_SEPARATOR);
	const auto drawn = std::find_if(Data().clips.begin(), Data().clips.end(), [&](const auto &c) { return Data().parts[c.part].target == now; });
	menu.AppendMenu(MF_STRING | (graph && drawn != Data().clips.end() ? 0 : MF_GRAYED), Open, _T("Open the &Graph"));
	menu.AppendMenu(MF_STRING | (m_laneHeight == DefaultLaneHeight ? MF_GRAYED : 0), Reset, _T("&Default Height"));

	const CPoint at = ScreenPos(CPoint(EditorLeft(), VolumeArea().top));
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_BOTTOMALIGN, at.x, at.y, this);
	if(!id)
		return;
	const auto show = [&](const Timeline::Target &target, bool follows)
	{
		m_laneTarget = target;
		m_laneFollows = follows;
		m_lanePoints.clear();
		// Графу в низкой полосе тесно.
		if(m_laneHeight < 90 && target.type != TargetType::Notes)
			TrackerSettings::Instance().timelineLaneHeight = m_laneHeight = 120;
	};
	if(id == Reset)
	{
		TrackerSettings::Instance().timelineLaneHeight = m_laneHeight = DefaultLaneHeight;
	} else if(id == Open)
	{
		SelectClip(static_cast<int>(std::distance(Data().clips.begin(), drawn)));
	} else if(id == Other)
	{
		auto target = graph ? now : Timeline::Target{TargetType::TrackVolume, row};
		if(ChooseTarget(target, row))
			show(target, false);
	} else if(id >= Track)
	{
		const auto &target = targets[id - (id >= Instrument ? Instrument : Track)];
		show(target, target.IsTrack() || target.index == CurrentPart()->instrument);
	} else
	{
		show({}, false);
		m_lane = static_cast<Lane>(id - 1);
	}
	Redraw();
}


////////////////////////////////////////////////////////////////////////////////
// Граф в полосе

// Сегмент графа становится текущим, а прокрутка — такой, чтобы он стоял ровно под нотами. Второй раз —
// всё обратно.
void CTimelineWnd::SwapLane()
{
	if(!m_inLane)
	{
		const auto &clip = Data().clips[m_laneClip];
		const double start = static_cast<double>(clip.start) - clip.offset + static_cast<double>(m_lanePass) * Data().parts[clip.part].length;
		m_laneShift = static_cast<int>(std::lround((m_laneOrigin - start) / Beat * m_notePxPerBeat));
	}
	m_noteScrollX += m_inLane ? -m_laneShift : m_laneShift;
	std::swap(m_current, m_laneClip);
	std::swap(m_points, m_lanePoints);
	m_inLane = !m_inLane;
}


// Сегмент графа под мышью. Чуть мимо края — тоже он: там стоят его крайние точки.
bool CTimelineWnd::FindLane(int x)
{
	const auto target = LaneTarget();
	const auto &data = Data();
	const int was = m_laneClip;
	m_laneOrigin = PassStart(ShownPass());
	m_laneClip = -1;
	for(const int slack : {0, S(6), -S(6)})
	{
		const double time = m_laneOrigin + XNote(x + slack);
		for(size_t i = 0; i < data.clips.size(); i++)
		{
			const auto &clip = data.clips[i];
			const auto &part = data.parts[clip.part];
			if(part.target != target || part.points.empty() || clip.mute || data.IsMuted(clip.track) || time < clip.start || time >= static_cast<double>(clip.start) + clip.length)
				continue;
			if(m_laneClip >= 0 && data.clips[m_laneClip].start > clip.start)
				continue;
			m_laneClip = static_cast<int>(i);
			m_lanePass = static_cast<int64>(std::floor((time - clip.start + clip.offset) / std::max(part.length, int32(1))));
		}
		if(m_laneClip >= 0)
			break;
	}
	if(m_laneClip != was)
		m_lanePoints.clear();
	return m_laneClip >= 0;
}


// Графа здесь ещё нет: он появляется под всем открытым сегментом, но не заходит на соседние графы того же.
bool CTimelineWnd::CreateLane(int x)
{
	const auto target = LaneTarget();
	const double time = PassStart(ShownPass()) + XNote(x);
	const auto &notes = Data().clips[m_current];
	int32 from = notes.start, to = notes.start + notes.length;
	if(!TargetExists(target) || time < from || time >= to)
		return false;
	int track = -1;
	for(const auto &clip : Data().clips)
	{
		if(Data().parts[clip.part].target != target || clip.mute || Data().IsMuted(clip.track))
			continue;
		if(clip.start > time)
			to = std::min(to, clip.start);
		else
			from = std::max(from, clip.start + clip.length);
		track = clip.track;
	}
	if(from >= to)
		return false;
	auto part = NewGraph(target);
	if(const auto *before = Data().GraphAt(target, from))
	{
		part.low = Data().parts[before->part].low;
		part.high = Data().parts[before->part].high;
		part.points.front().value = Data().ClipValue(*before, from);
	}
	part.length = to - from;
	const auto free = [&](int row)
	{
		return !Data().IsMuted(row) && std::none_of(Data().clips.begin(), Data().clips.end(), [&](const auto &c)
			{ return c.track == row && (!Data().parts[c.part].IsGraph() || (c.start < to && c.start + c.length > from)); });
	};
	// На дорожке своих соседей, на другой дорожке с графами, а нет таких — на новой.
	if(track < 0 || !free(track))
	{
		std::set<int> graphs;
		int last = 0;
		for(const auto &clip : Data().clips)
		{
			last = std::max(last, clip.track + 1);
			if(Data().parts[clip.part].IsGraph())
				graphs.insert(clip.track);
		}
		const auto found = std::find_if(graphs.begin(), graphs.end(), free);
		const auto &tracks = Data().tracks;
		for(track = found != graphs.end() ? *found : last; found == graphs.end() && track < static_cast<int>(tracks.size()); track++)
			if(!tracks[track].plugin && !tracks[track].nested && !tracks[track].mute && tracks[track].name.empty())
				break;
	}
	if(track >= static_cast<int>(Timeline::MaxTracks))
		return false;
	Timeline::Clip clip;
	clip.track = static_cast<uint16>(track);
	clip.start = from;
	clip.length = part.length;
	const size_t count = Data().clips.size();
	Change([&](Timeline::Data &data)
	{
		if(data.parts.size() >= Timeline::MaxParts || data.clips.size() >= Timeline::MaxClips)
			return;
		EnsureTracks(data, track + 1);
		clip.part = static_cast<uint16>(data.parts.size());
		data.parts.push_back(part);
		data.clips.push_back(clip);
	});
	return Data().clips.size() > count && FindLane(x);
}


void CTimelineWnd::ClickLane(UINT flags, CPoint point, bool erase)
{
	m_notes.clear();
	m_laneUndo = 0;
	if(!FindLane(point.x))
	{
		if(erase || (flags & MK_CONTROL) || !EnsureFormat() || !CreateLane(point.x))
			return Redraw();
		m_laneUndo = m_undo.size();
	}
	{
		const LaneScope lane(*this, true);
		if(erase)
			StartDrag(Drag::PointErase, point);
		else
			ClickGraph(point, (flags & MK_CONTROL) != 0, (flags & MK_SHIFT) != 0);
	}
	m_laneDrag = m_drag != Drag::None;
	if(erase && m_laneDrag)
		OnMouseMove(flags, point);
}


void CTimelineWnd::FinishLane(Drag drag)
{
	{
		const LaneScope lane(*this, true);
		if(drag == Drag::PointDraw)
			FinishDrawing();
		// Последнюю точку стёрли: пустой граф ничего не значит.
		const auto *part = CurrentPart();
		const bool empty = m_inLane && part && part->points.empty();
		if(empty)
		{
			const int clip = m_current;
			Timeline::Data data = Data();
			data.clips.erase(data.clips.begin() + clip);
			data.Normalize();
			CriticalSection cs;
			m_doc.GetSoundFile().SwapTimeline(data);
		}
		if(empty)
		{
			// Номера сегментов после стёртого сдвинулись.
			if(m_laneClip > m_current)
				m_laneClip--;
			m_clips = m_laneClip >= 0 ? std::set<size_t>{static_cast<size_t>(m_laneClip)} : std::set<size_t>{};
			m_points.clear();
		} else
		{
			FinishEdit();
		}
	}
	m_laneDrag = false;
	if(Data() != m_before && !m_before.clips.empty())
	{
		m_lanePoints.clear();
		m_laneClip = -1;
		FinishEdit();
	}
	if(m_laneUndo && m_undo.size() > m_laneUndo)
		m_undo[m_laneUndo].joined = true;
	m_laneUndo = 0;
	Redraw();
}


// Двойной щелчок: точка — точное значение, ручка изгиба — снова прямая.
bool CTimelineWnd::EditLanePoint(CPoint point)
{
	if(!FindLane(point.x))
		return false;
	const LaneScope lane(*this, true);
	if(const int at = PointAt(point); at >= 0)
	{
		EditPoint(at);
		return true;
	}
	const int curve = m_drawMode ? -1 : CurveAt(point);
	if(curve < 0)
		return false;
	const uint16 index = Data().clips[m_current].part;
	Change([&](Timeline::Data &data) { data.parts[index].points[curve].curve = 0.0f; });
	return true;
}


// Клавиши выбранных точек полосы.
bool CTimelineWnd::LaneKey(UINT key, bool shift)
{
	if(!IsLaneGraph() || m_lanePoints.empty() || m_drag != Drag::None || m_laneClip < 0 || m_laneClip >= static_cast<int>(Data().clips.size()))
		return false;
	if(key == VK_ESCAPE)
	{
		m_lanePoints.clear();
		Redraw();
		return true;
	}
	if(key != VK_DELETE && key != VK_UP && key != VK_DOWN && key != VK_LEFT && key != VK_RIGHT)
		return false;
	// Все точки сразу — это весь граф: стирается, как правой кнопкой.
	if(key == VK_DELETE && m_lanePoints.size() >= Data().parts[Data().clips[m_laneClip].part].points.size())
	{
		m_before = Data();
		{
			CriticalSection cs;
			auto &data = m_doc.GetSoundFile().m_timeline;
			data.parts[data.clips[m_laneClip].part].points.clear();
		}
		FinishLane(Drag::None);
		return true;
	}
	const LaneScope lane(*this, true);
	if(key == VK_DELETE)
		DeleteSelection();
	else
		NudgePoints(key == VK_RIGHT ? Snap() : key == VK_LEFT ? -Snap() : 0, (key == VK_UP ? 0.01f : key == VK_DOWN ? -0.01f : 0.0f) * (shift ? 10 : 1));
	return true;
}


LPCTSTR CTimelineWnd::LaneCursor(CPoint point)
{
	if(m_drawMode)
		return IDC_CROSS;
	if(m_drag != Drag::None)
		return IDC_ARROW;
	const int was = m_laneClip;
	const auto points = m_lanePoints;
	LPCTSTR cursor = IDC_ARROW;
	if(FindLane(point.x))
	{
		const LaneScope lane(*this, true);
		cursor = PointAt(point) >= 0 ? IDC_SIZEALL : CurveAt(point) >= 0 ? IDC_SIZENS : IDC_ARROW;
	}
	m_laneClip = was;
	m_lanePoints = points;
	return cursor;
}


void CTimelineWnd::DrawLane(CDC &dc, const CRect &lane)
{
	const auto target = LaneTarget();
	const COLORREF back = RGB(26, 28, 33);
	const CRect title(lane.left + S(8), lane.top + S(4), lane.right - S(8), lane.top + S(20));
	if(!TargetExists(target))
	{
		DrawText(dc, _T("This instrument has no such parameter"), lane, Dim, DT_CENTER);
		return;
	}
	const auto &data = Data();
	const int clipWas = m_laneClip;
	const int64 passWas = m_lanePass;
	const double originWas = m_laneOrigin;
	const auto pointsWas = m_lanePoints;
	const Drag dragWas = m_drag;
	const double origin = m_laneDrag ? m_laneOrigin : PassStart(ShownPass()), left = origin + XNote(lane.left), right = origin + XNote(lane.right);
	const auto screenX = [&](double time) { return NoteX(time - origin); };
	{
		Clip clip(dc, lane);
		dc.FillSolidRect(lane.left, (lane.top + lane.bottom) / 2, lane.Width(), 1, Line);
	}
	std::vector<std::pair<int, int>> drawn;
	for(size_t i = 0; i < data.clips.size(); i++)
	{
		const auto &clip = data.clips[i];
		const auto &part = data.parts[clip.part];
		const double end = static_cast<double>(clip.start) + clip.length;
		if(part.target != target || part.points.empty() || clip.mute || data.IsMuted(clip.track) || clip.start >= right || end <= left)
			continue;
		const double base = static_cast<double>(clip.start) - clip.offset;
		const int64 last = static_cast<int64>(std::floor((std::min(end, right) - base - 1e-3) / part.length));
		for(int64 pass = static_cast<int64>(std::floor((std::max<double>(clip.start, left) - base) / part.length)); pass <= last; pass++)
		{
			const double start = base + static_cast<double>(pass) * part.length;
			const int from = screenX(std::max<double>(start, clip.start)), to = screenX(std::min(start + part.length, end));
			const bool active = static_cast<int>(i) == clipWas;
			m_laneClip = static_cast<int>(i);
			m_lanePass = pass;
			m_laneOrigin = origin;
			m_lanePoints = active ? pointsWas : std::set<size_t>{};
			m_drag = active && m_laneDrag ? dragWas : Drag::None;
			{
				const LaneScope scope(*this, true);
				DrawGraphLine(dc, lane, from, to, back);
			}
			drawn.push_back({from, to});
		}
	}
	m_laneClip = clipWas;
	m_lanePass = passWas;
	m_laneOrigin = originWas;
	m_lanePoints = pointsWas;
	m_drag = dragWas;
	// Где графа нет, параметр просто стоит.
	const float still = TargetValue(target);
	const int margin = S(9);
	for(int x = lane.left; x < lane.right; x += S(6))
	{
		if(std::any_of(drawn.begin(), drawn.end(), [&](const auto &r) { return x + S(3) > r.first && x < r.second; }))
			continue;
		const double time = origin + XNote(x);
		const auto *clip = data.GraphAt(target, time);
		const float value = clip ? data.ClipValue(*clip, time) : target.type == TargetType::Tempo ? 0.5f : still;
		dc.FillSolidRect(x, lane.top + margin + static_cast<int>(std::lround((1.0 - value) * std::max(1, static_cast<int>(lane.Height()) - 2 * margin))), S(3), 1, Dim);
	}
	DrawText(dc, TargetName(target), title, Dim, DT_RIGHT);
}


////////////////////////////////////////////////////////////////////////////////
// Строки под клавишами: чем сыграны ноты и отдельные удары

bool CTimelineWnd::StripPlus() const
{
	const int lines = (static_cast<int>(VolumeArea().top) - static_cast<int>(NoteRuler().bottom)) / 2 / StripRow();
	return static_cast<int>(m_strip.size()) < lines || lines >= 4;
}


int CTimelineWnd::StripHeight() const
{
	if(!IsNotes() || IsDrums() || !HasEditor())
		return 0;
	// Клавишам остаётся не меньше половины.
	const int lines = (static_cast<int>(VolumeArea().top) - static_cast<int>(NoteRuler().bottom)) / 2 / StripRow();
	const int shown = std::min(lines, static_cast<int>(m_strip.size()) + (StripPlus() ? 1 : 0));
	return shown > 0 ? shown * StripRow() + S(2) : 0;
}


CRect CTimelineWnd::StripArea() const
{
	CRect r = VolumeArea();
	r.bottom = r.top;
	r.top -= StripHeight();
	return r;
}


int CTimelineWnd::StripScrollMax() const
{
	return StripHeight() ? std::max(0, (static_cast<int>(m_strip.size()) + (StripPlus() ? 1 : 0)) * StripRow() + S(2) - StripHeight()) : 0;
}


int CTimelineWnd::StripRowAt(int y) const
{
	const CRect area = StripArea();
	if(y < area.top + S(2) || y >= area.bottom - (StripPlus() ? StripRow() : 0))
		return -1;
	const int row = (y - StripY(0)) / StripRow();
	return row < static_cast<int>(m_strip.size()) ? row : -1;
}


bool CTimelineWnd::OverStrip(CPoint point) const
{
	const CRect area = StripArea();
	return area.Height() > 0 && point.x >= EditorLeft() && point.x < area.right && point.y >= area.top && point.y < area.bottom;
}


void CTimelineWnd::UpdateStrip()
{
	m_strip = IsNotes() && !IsDrums() ? CurrentPart()->StripRows() : std::vector<Timeline::DrumRow>();
	m_stripScroll = std::clamp(m_stripScroll, 0, StripScrollMax());
}


// Какие строки — сэмплы, а какие — удары, решается по нотам один раз: после первой же правки это записано в партии,
// и новая нота не перекинет инструмент с клавиш в строку или обратно.
void CTimelineWnd::KeepStrip(Timeline::Data &data) const
{
	if(m_current < 0 || m_current >= static_cast<int>(m_before.clips.size()) || data.clips.size() != m_before.clips.size())
		return;
	const uint16 index = m_before.clips[m_current].part;
	if(data.clips[m_current].part != index || index >= data.parts.size())
		return;
	const auto &before = m_before.parts[index];
	auto &part = data.parts[index];
	if(before.target.type != TargetType::Notes || !part.strip.empty() || part.notes == before.notes)
		return;
	part.strip = before.StripRows();
	if(part.strip.empty() && part.instrument)
		part.strip.push_back({part.instrument, NOTE_NONE});
	part.CompleteStrip();
}


void CTimelineWnd::DrawStripRows(CDC &dc)
{
	const CRect area = StripArea();
	if(area.IsRectEmpty())
		return;
	dc.FillSolidRect(area, RGB(26, 28, 33));
	Clip clip(dc, CRect(area.left, area.top, area.right, area.bottom - (StripPlus() ? StripRow() : 0)));
	for(int i = 0; i < static_cast<int>(m_strip.size()); i++)
		dc.FillSolidRect(area.left, StripY(i), area.Width(), StripRow() - 1, i % 2 ? RGB(30, 32, 38) : RGB(35, 38, 44));
}


void CTimelineWnd::DrawStrip(CDC &dc)
{
	const CRect area = StripArea();
	if(area.IsRectEmpty())
		return;
	const auto &part = *CurrentPart();
	const int left = EditorLeft(), bottom = area.bottom - (StripPlus() ? StripRow() : 0);
	dc.FillSolidRect(CRect(left, area.top, area.left, area.bottom), Panel);
	{
		Clip clip(dc, CRect(area.left, area.top + S(2), area.right, bottom));
		for(const auto &note : part.notes)
		{
			CRect r = NoteRect(note);
			if(r.right < area.left || r.left > area.right)
				continue;
			if(!IsHit(note))
			{
				const auto it = std::find(m_strip.begin(), m_strip.end(), Timeline::DrumRow{part.InstrumentOf(note), NOTE_NONE});
				if(it == m_strip.end())
					continue;
				r.top = StripY(static_cast<int>(std::distance(m_strip.begin(), it)));
				r.bottom = r.top + StripRow();
			}
			const bool selected = NoteSelected(note);
			const COLORREF body = Mix(Color(part.InstrumentOf(note)), Back, 45 + 55 * note.volume / Timeline::MaxVolume);
			CRect shape(r.left, r.top + S(2), std::max<int>(r.left + 2, r.right - 1), r.bottom - S(3));
			if(selected || shape.Width() > S(5))
			{
				const COLORREF edge = selected ? White : Mix(body, RGB(0, 0, 0), 50);
				RoundBox(dc, shape, edge, Back, S(3));
				shape.DeflateRect(1, 1);
				RoundBox(dc, shape, body, edge, S(2));
			} else
			{
				dc.FillSolidRect(shape, body);
			}
		}
	}
	{
		Clip clip(dc, CRect(left, area.top + S(2), area.left, bottom));
		const INSTRUMENTINDEX pen = PenInstrument();
		for(int i = 0; i < static_cast<int>(m_strip.size()); i++)
		{
			const auto &row = m_strip[i];
			const CRect r(left, StripY(i), area.left, StripY(i + 1) - 1);
			const bool hit = row.note != NOTE_NONE, lit = m_heardNote != NOTE_NONE && row.instrument == m_heardInstr && (!hit || row.note == m_heardNote);
			dc.FillSolidRect(r, lit || (!hit && row.instrument == pen) ? ButtonOn : Button);
			dc.FillSolidRect(r.left, r.top, S(4), r.Height(), Color(row.instrument));
			DrawName(dc, DrumName(row), CRect(r.left + S(8), r.top, r.right - S(3), r.bottom), Text);
		}
	}
	if(StripPlus())
		DrawName(dc, Lang::Tr(_T("+ Add a sample")), CRect(left + S(8), bottom, area.left - S(3), area.bottom), Dim);
	dc.FillSolidRect(CRect(left, area.top, area.right, area.top + S(1)), Bar);
}


void CTimelineWnd::PlayStripRow(int row)
{
	const auto what = m_strip[row];
	// Этим же сэмплом дальше ставятся новые ноты.
	if(what.note == NOTE_NONE)
		m_pen = what.instrument;
	Preview(what.note == NOTE_NONE ? static_cast<uint8>(NOTE_MIDDLEC) : what.note, what.instrument);
	Redraw();
}


// Ноты над проведённым участком переходят на сэмпл строки. В аккорде с выделенными нотами — только они.
void CTimelineWnd::PaintStrip(CPoint point)
{
	const double from = XNote(std::min(m_dragFrom.x, point.x)), to = XNote(std::max(m_dragFrom.x, point.x));
	const uint16 index = m_before.clips[m_current].part;
	const auto &before = m_before.parts[index];
	const auto rows = before.StripRows();
	const auto hit = [&](const Timeline::Note &n) { return Timeline::Part::IsHit(rows, before.InstrumentOf(n)); };
	int32 first = -1;
	for(const auto &n : before.notes)
		if(!hit(n) && n.start <= from && static_cast<double>(n.start) + n.length > from)
			first = std::max(first, n.start);
	const auto under = [&](const Timeline::Note &n) { return !hit(n) && (n.start == first || (n.start > from && n.start <= to)); };
	const auto chosen = [&](const Timeline::Note &n) { return std::find(m_notesBefore.begin(), m_notesBefore.end(), n) != m_notesBefore.end(); };
	// Разные сэмплы в одно время — разные голоса: без выделения непонятно, какой из них менять, и они остаются как есть.
	std::set<int32> partial, layered;
	std::map<int32, INSTRUMENTINDEX> playing;
	for(const auto &n : before.notes)
	{
		if(!under(n))
			continue;
		if(chosen(n))
			partial.insert(n.start);
		if(playing.emplace(n.start, before.InstrumentOf(n)).first->second != before.InstrumentOf(n))
			layered.insert(n.start);
	}
	const auto same = [&](const Timeline::Note &n) { return std::any_of(before.notes.begin(), before.notes.end(), [&](const auto &o) { return o.start == n.start && o.note == n.note && before.InstrumentOf(o) == m_stripRow.instrument; }); };
	const auto change = [&](Timeline::Note &n)
	{
		if(under(n) && (partial.count(n.start) ? chosen(n) && !same(n) : !layered.count(n.start)))
			n.instrument = m_stripRow.instrument == before.instrument ? INSTRUMENTINDEX(0) : m_stripRow.instrument;
	};
	m_notes = m_notesBefore;
	for(auto &n : m_notes)
		change(n);
	if(m_heardNote == NOTE_NONE)
		if(const auto it = std::find_if(before.notes.begin(), before.notes.end(), under); it != before.notes.end())
			Preview(it->note, m_stripRow.instrument);
	Live([&](Timeline::Data &data)
	{
		for(auto &n : data.parts[index].notes)
			change(n);
	});
}


void CTimelineWnd::AddStrip(INSTRUMENTINDEX instrument, bool hits)
{
	if(!IsNotes() || IsDrums() || !instrument)
		return;
	UpdateStrip();
	auto rows = m_strip;
	if(rows.empty() && CurrentPart()->instrument)
		rows.push_back({CurrentPart()->instrument, NOTE_NONE});
	if(std::none_of(rows.begin(), rows.end(), [&](const auto &row) { return row.instrument == instrument; }))
	{
		if(hits)
		{
			const auto kit = KitRows(instrument);
			rows.insert(rows.end(), kit.begin(), kit.end());
		} else
		{
			rows.push_back({instrument, NOTE_NONE});
		}
		const uint16 index = Data().clips[m_current].part;
		Change([&](Timeline::Data &data) { data.parts[index].strip = rows; });
		m_stripScroll = StripScrollMax();
	}
	if(!hits)
		m_pen = instrument;
	Redraw();
}


void CTimelineWnd::StripAddMenu()
{
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING, 1, _T("&Sample for the Notes..."));
	menu.AppendMenu(MF_STRING, 2, _T("&Drum with Its Own Hits..."));
	const CPoint at = ScreenPos(CPoint(EditorLeft(), StripArea().bottom));
	if(const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this); id)
		if(const int instrument = ChooseInstrument(at, 0); instrument)
			AddStrip(static_cast<INSTRUMENTINDEX>(instrument), id == 2);
}


void CTimelineWnd::StripMenu(CPoint point)
{
	const int index = StripRowAt(point.y);
	const auto row = m_strip[index];
	const bool hit = row.note != NOTE_NONE;
	const uint16 p = Data().clips[m_current].part;
	const UINT pitch = hit ? 0 : MF_GRAYED;
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING, 1, _T("Change &Instrument..."));
	menu.AppendMenu(MF_STRING | (hit ? MF_CHECKED : 0), 10, _T("&Drum with Its Own Hits"));
	if(hit)
	{
		menu.AppendMenu(MF_STRING | (row.note < NOTE_MAX ? pitch : MF_GRAYED), 2, _T("Semitone Up"));
		menu.AppendMenu(MF_STRING | (row.note > NOTE_MIN ? pitch : MF_GRAYED), 3, _T("Semitone Down"));
		menu.AppendMenu(MF_STRING | (row.note + 12 <= NOTE_MAX ? pitch : MF_GRAYED), 4, _T("Octave Up"));
		menu.AppendMenu(MF_STRING | (row.note - 12 >= NOTE_MIN ? pitch : MF_GRAYED), 5, _T("Octave Down"));
	}
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (index > 0 ? 0 : MF_GRAYED), 6, _T("Move Up"));
	menu.AppendMenu(MF_STRING | (index + 1 < static_cast<int>(m_strip.size()) ? 0 : MF_GRAYED), 7, _T("Move Down"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, 8, _T("&Select Notes"));
	menu.AppendMenu(MF_STRING, 9, _T("&Delete the Row and Its Notes"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, 11, _T("+ Add a sample"));
	const CPoint at = ScreenPos(point);
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	auto rows = m_strip;
	auto to = row;
	const auto own = [row, hit](const Timeline::Part &part, const Timeline::Note &n) { return part.InstrumentOf(n) == row.instrument && (!hit || n.note == row.note); };
	switch(id)
	{
	case 0: return;
	case 1:
		if(const int instrument = ChooseInstrument(at, row.instrument); instrument)
			to.instrument = static_cast<INSTRUMENTINDEX>(instrument);
		break;
	case 2: to.note++; break;
	case 3: to.note--; break;
	case 4: to.note += 12; break;
	case 5: to.note -= 12; break;
	case 6:
	case 7:
		std::swap(rows[index], rows[index + (id == 6 ? -1 : 1)]);
		Change([&](Timeline::Data &data) { data.parts[p].strip = rows; });
		return;
	case 8:
		ClearSelection();
		for(const auto &note : CurrentPart()->notes)
			if(own(*CurrentPart(), note))
				m_notes.push_back(note);
		return Redraw();
	case 9:
		ClearSelection();
		rows.erase(rows.begin() + index);
		Change([&](Timeline::Data &data)
		{
			auto &part = data.parts[p];
			part.notes.erase(std::remove_if(part.notes.begin(), part.notes.end(), [&](const auto &n) { return own(part, n); }), part.notes.end());
			part.strip = rows;
		});
		return;
	case 10:
		{
			// Все строки этого инструмента меняются разом: он либо играет ноты, либо сам по себе.
			std::vector<Timeline::DrumRow> now;
			if(hit)
			{
				now.push_back({row.instrument, NOTE_NONE});
			} else
			{
				std::set<uint8> pitches;
				for(const auto &n : CurrentPart()->notes)
					if(own(*CurrentPart(), n))
						pitches.insert(n.note);
				for(auto it = pitches.rbegin(); it != pitches.rend(); ++it)
					now.push_back({row.instrument, *it});
				if(now.empty())
					now = KitRows(row.instrument);
			}
			const auto first = std::find_if(rows.begin(), rows.end(), [&](const auto &r) { return r.instrument == row.instrument; });
			const auto place = std::distance(rows.begin(), first);
			rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const auto &r) { return r.instrument == row.instrument; }), rows.end());
			rows.insert(rows.begin() + place, now.begin(), now.end());
			ClearSelection();
			Change([&](Timeline::Data &data) { data.parts[p].strip = rows; });
			return;
		}
	case 11: return StripAddMenu();
	}
	if(to == row)
		return;
	ClearSelection();
	rows[index] = to;
	Change([&](Timeline::Data &data)
	{
		auto &part = data.parts[p];
		for(auto &n : part.notes)
		{
			if(!own(part, n))
				continue;
			n.instrument = to.instrument == part.instrument ? INSTRUMENTINDEX(0) : to.instrument;
			if(hit)
				n.note = to.note;
		}
		part.strip = rows;
	});
	if(hit)
	{
		Preview(to.note, to.instrument);
		PreviewOff();
	}
}


OPENMPT_NAMESPACE_END
