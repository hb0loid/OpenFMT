/*
 * TimelineMarks.cpp
 * -----------------
 * Purpose: Timeline window: the ruler and what lies on it - markers, the loop region, the end and the repeat of the song.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "DarkUI.h"
#include "Lang.h"
#include "Mainfrm.h"
#include "Moddoc.h"

#include <algorithm>
#include <cmath>

#include <uxtheme.h>

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;

namespace
{
constexpr COLORREF LoopOn = RGB(92, 158, 236), LoopOff = RGB(108, 116, 130), MarkColor = RGB(226, 146, 62);
}


////////////////////////////////////////////////////////////////////////////////
// Линейка

// Песни FamiTracker играет сам их драйвер: ни меток, ни петли у них нет.
bool CTimelineWnd::CanLoop() const { return !m_doc.GetSoundFile().m_famiTracker; }

// Полоса над линейкой: метки, а под ними участок, который играет по кругу.
CRect CTimelineWnd::Marks() const
{
	CRect r = Client();
	r.top = Toolbar().bottom;
	r.bottom = r.top + (CanLoop() && !Full() ? S(20) : 0);
	r.left += HeaderWidth();
	return r;
}


CRect CTimelineWnd::Ruler() const { CRect r = Marks(); r.top = r.bottom; r.bottom = r.top + (Full() ? 0 : S(22)); return r; }


// Паттерн играет строками, а в песне без паттернов начать можно с любого места.
double CTimelineWnd::CursorBeat(int x) const { return std::max(Round(XBeat(x) * Beat, Snap()), int32(0)) / Beat; }


void CTimelineWnd::ClickRuler(CPoint point)
{
	if(const Drag marker = MarkerAt(point); marker != Drag::None)
		return StartDrag(marker, point);
	if(m_mark = MarkAt(point); m_mark >= 0)
		return StartDrag(Drag::MarkMove, point);
	// Полоска над цифрами выбирает участок для повтора, а сама линейка только двигает курсор.
	const Drag edge = LoopAt(point);
	m_loopBefore = Loop();
	StartDrag(edge != Drag::None ? edge : Marks().PtInRect(point) ? Drag::LoopNew : Drag::Seek, point);
	if(edge == Drag::None)
		SeekTo(CursorBeat(point.x), false);
}


// Метки конца и повтора на линейке. Повтор двигается только у песни без паттернов.
CTimelineWnd::Drag CTimelineWnd::MarkerAt(CPoint point) const
{
	const CRect ruler = Ruler();
	if((!Free() && !CanSelectBlocks()) || !ruler.PtInRect(point))
		return Drag::None;
	// Метку можно брать и за подпись.
	if(point.x >= EndFlag().left - S(6) && point.x <= EndFlag().right)
		return Drag::SongEnd;
	if(Free() && point.y >= ruler.CenterPoint().y && m_loopTo >= 0 && point.x - BeatX(m_loopTo) >= -S(3) && point.x - BeatX(m_loopTo) <= S(9))
		return Drag::SongLoop;
	return Drag::None;
}


CString CTimelineWnd::EndText() const
{
	return Lang::Tr(m_loopTo >= 0 ? _T("Repeats") : _T("End"));
}


CRect CTimelineWnd::EndFlag() const
{
	const int x = BeatX(m_songEnd), top = Ruler().top + S(2);
	return CRect(x, top, x + TextWidth(EndText()) + S(8), top + S(15));
}


int CTimelineWnd::TextWidth(const CString &text) const
{
	// Спрашивают на каждое движение мыши; S(1000) меняется вместе с размером шрифта.
	if(m_textWidthsAt != S(1000) || m_textWidths.size() > 256)
	{
		m_textWidths.clear();
		m_textWidthsAt = S(1000);
	}
	const auto [found, added] = m_textWidths.try_emplace(text, 0);
	if(added)
	{
		CClientDC dc(const_cast<CTimelineWnd *>(this));
		auto *old = dc.SelectObject(CFont::FromHandle(CMainFrame::GetGUIFont()));
		found->second = dc.GetTextExtent(text).cx;
		dc.SelectObject(old);
	}
	return found->second;
}


void CTimelineWnd::DragMarker(CPoint point)
{
	if(std::abs(point.x - m_dragFrom.x) < S(3) && Data() == m_before)
		return;
	const int32 bar = Round(BeatsPerBar() * Beat, 1);
	const double at = XBeat(point.x) * Beat;
	Live([&](Timeline::Data &data)
	{
		if(m_drag == Drag::SongEnd)
			data.song.end = std::max(SnapClip(), SnapTo(at));
		else
			data.song.loop = std::clamp(Round(at, bar), int32(0), Round(std::max(0.0, m_songEnd * Beat - 1), 1) / bar * bar);
	});
	if(m_drag == Drag::SongEnd)
		m_songEnd = Data().song.end / Beat;
	else
		m_loopTo = Data().song.loop / Beat;
}


void CTimelineWnd::RulerMenu(CPoint point)
{
	const int32 bar = Round(BeatsPerBar() * Beat, 1), at = std::max(0, Round(XBeat(point.x) * Beat, SnapClip()));
	const auto loop = Loop();
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING, 1, _T("&Play from Here"));
	if(CanLoop())
	{
		menu.AppendMenu(MF_SEPARATOR);
		menu.AppendMenu(MF_STRING | (loop.Exists() && loop.on ? MF_CHECKED : 0), 5, _T("Loop Play&back\tQ"));
		menu.AppendMenu(MF_STRING | (m_clips.empty() ? MF_GRAYED : 0), 6, _T("Loop the &Selected Segments\tCtrl+L"));
		menu.AppendMenu(MF_STRING | (loop.Exists() ? 0 : MF_GRAYED), 7, _T("&Remove the Loop"));
		menu.AppendMenu(MF_SEPARATOR);
		menu.AppendMenu(MF_STRING, 8, _T("Add a &Marker Here\tM"));
		// Паттерны стоят по порядку песни и за сегментами не поедут.
		menu.AppendMenu(MF_SEPARATOR);
		menu.AppendMenu(MF_STRING | (loop.Exists() && Free() ? 0 : MF_GRAYED), 9, _T("&Cut Out the Loop Part"));
		menu.AppendMenu(MF_STRING | (loop.Exists() && Free() ? 0 : MF_GRAYED), 11, _T("Re&peat the Loop Part"));
		menu.AppendMenu(MF_STRING | (loop.Exists() && Free() ? 0 : MF_GRAYED), 10, _T("&Insert Empty Time There"));
	}
	menu.AppendMenu(MF_SEPARATOR);
	const bool longer = CanSelectBlocks() && !PatternsEmpty();  // паттерны с нотами отсюда только добавляются
	menu.AppendMenu(MF_STRING | (at > 0 && (longer ? at > Round(m_songEnd * Beat, 1) : Free() || CanSelectBlocks()) ? 0 : MF_GRAYED), 2, _T("Song &Ends Here"));
	menu.AppendMenu(MF_STRING | ((longer ? Data().LastEnd() > Round(m_songEnd * Beat, 1) : Free() || CanSelectBlocks()) ? 0 : MF_GRAYED) | (Free() && !Data().song.end ? MF_CHECKED : 0), 3, _T("End After the &Last Segment"));
	menu.AppendMenu(MF_STRING | (Free() ? 0 : MF_GRAYED), 4, _T("Song Repeats from This &Bar"));
	const CPoint pos = ScreenPos(point);
	switch(menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pos.x, pos.y, this))
	{
	case 1:
		SeekTo(CursorBeat(point.x), true);
		if(!m_playing)
			TogglePlay();
		break;
	case 2: SetSongEnd(at); break;
	case 3: SetSongEnd(0); break;
	case 4: Change([&](Timeline::Data &data) { data.song.loop = at / bar * bar; }); break;
	case 5: ToggleLoop(); break;
	case 6: LoopSelection(); break;
	case 7: SetLoop(0, 0, false); break;
	case 8: AddMark(at, true); break;
	case 9: CutTime(loop.from, loop.to); break;
	case 10: InsertTime(loop.from, loop.to - loop.from); break;
	case 11: RepeatPart(loop.from, loop.to); break;
	}
}


////////////////////////////////////////////////////////////////////////////////
// Участок, который играет по кругу

// Пока его тянут, движок играет прежний.
const Timeline::Region &CTimelineWnd::Loop() const { return m_loopDragged ? m_newLoop : m_doc.GetSoundFile().m_timelineLoop; }


CTimelineWnd::Drag CTimelineWnd::LoopAt(CPoint point) const
{
	const auto &loop = Loop();
	const CRect marks = Marks(), ruler = Ruler();
	const bool bar = point.y >= marks.bottom - S(8) && point.y < marks.bottom;
	if(!CanLoop() || !loop.Exists() || point.x < ruler.left || !marks.PtInRect(point))
		return Drag::None;
	const int left = BeatX(loop.from / Beat), right = BeatX(loop.to / Beat);
	// У короткого участка края не должны закрывать середину.
	const int outside = bar ? S(6) : S(3), inside = std::min(outside, std::max(1, (right - left) / 3));
	if(point.x >= right - inside && point.x <= right + outside)
		return Drag::LoopTo;
	if(point.x >= left - outside && point.x < left + inside)
		return Drag::LoopFrom;
	return bar && point.x >= left && point.x < right ? Drag::LoopMove : Drag::None;
}


void CTimelineWnd::DragLoop(CPoint point)
{
	if(!m_loopDragged && std::abs(point.x - m_dragFrom.x) < S(4))
		return;
	const int32 step = SnapClip();
	const auto at = [&](int x) { return std::max(SnapTo(XBeat(x) * Beat, false), int32(0)); };
	auto loop = m_loopBefore;
	switch(m_drag)
	{
	case Drag::LoopNew:
		loop = {};
		loop.from = at(m_dragFrom.x);
		loop.to = at(point.x);
		if(loop.from > loop.to)
			std::swap(loop.from, loop.to);
		loop.on = true;
		break;
	case Drag::LoopFrom: loop.from = std::min(at(point.x), std::max(loop.to - step, int32(0))); break;
	case Drag::LoopTo: loop.to = std::max(at(point.x), loop.from + step); break;
	default:
		{
			const int32 from = std::max(loop.from + SnapShift((point.x - m_dragFrom.x) / m_pxPerBeat * Beat, {loop.from, loop.to}, step, {}, false), int32(0));
			loop.to += from - loop.from;
			loop.from = from;
		}
		break;
	}
	m_newLoop = loop;
	m_loopDragged = true;
	Redraw();
}


// Кнопку отпустили: участок готов, а щелчок без движения просто ставит курсор.
void CTimelineWnd::FinishLoop(Drag drag, CPoint point)
{
	const auto loop = m_newLoop;
	if(!std::exchange(m_loopDragged, false) || !loop.Exists())
		return SeekTo(CursorBeat(point.x), true);
	SetLoop(loop.from, loop.to, loop.on);
	if(drag != Drag::LoopTo)
		GoToLoop();
}


void CTimelineWnd::SetLoop(int32 from, int32 to, bool on)
{
	if(!CanLoop())
		return;
	{
		CriticalSection cs;
		m_doc.GetSoundFile().SetTimelineLoop(from, to, on, m_rows);
	}
	Redraw();
}


// Курсор встаёт в начало участка, а песня, если она играет мимо него, переходит туда.
void CTimelineWnd::GoToLoop()
{
	const auto &loop = Loop();
	const double now = PlayBeat();
	if(now < 0 || (loop.IsPlayable() && (now < loop.start || now >= loop.end)))
		return SeekTo(loop.from / Beat, true);
	SeekTo(loop.from / Beat, false);
}


void CTimelineWnd::ToggleLoop()
{
	const auto loop = Loop();
	if(!loop.Exists())
		return LoopSelection();
	SetLoop(loop.from, loop.to, !loop.on);
}


// Вокруг выделенных сегментов, а если их нет — паттерн под курсором или четыре такта от него.
void CTimelineWnd::LoopSelection()
{
	if(!CanLoop())
		return;
	auto [from, to] = BlockRange();
	for(size_t i : m_clips)
	{
		from = std::min(from, Data().clips[i].start);
		to = std::max(to, Data().clips[i].start + Data().clips[i].length);
	}
	if(from >= to && !Free())
	{
		for(const auto &block : m_blocks)
		{
			if(m_playFrom < block.start - 1e-6 || m_playFrom >= block.end - 1e-6)
				continue;
			from = Round(block.start * Beat, 1);
			to = Round(block.end * Beat, 1);
		}
	}
	if(from >= to)
	{
		const int32 bar = Round(BeatsPerBar() * Beat, 1), end = Round(m_songEnd * Beat, 1);
		from = Round(m_playFrom * Beat, 1) / bar * bar;
		to = from + bar * 4;
		if(end > from)
			to = std::min(to, end);
	}
	SetLoop(from, to, true);
	GoToLoop();
}


// Начало или конец — там, где курсор, а у играющей песни — где она сейчас.
void CTimelineWnd::LoopEdge(bool start)
{
	const double playing = PlayBeat();
	const int32 at = std::max(Round((playing >= 0 ? playing : m_playFrom) * Beat, Snap()), int32(0)), four = Round(BeatsPerBar() * Beat, 1) * 4;
	auto loop = Loop();
	if(!CanLoop() || (!start && !at))
		return;
	if(start)
	{
		loop.from = at;
		if(loop.to <= at)
			loop.to = at + four;
	} else
	{
		if(!loop.Exists() || loop.from >= at)
			loop.from = std::max(at - four, int32(0));
		loop.to = at;
	}
	SetLoop(loop.from, loop.to, true);
}


// Пока песня ходит по участку, который виден целиком, окно стоит.
int CTimelineWnd::FollowScroll(double cursor) const
{
	const int width = Ruler().Width(), target = std::max(0, static_cast<int>(cursor * m_pxPerBeat) - width / 3);
	const auto &loop = Loop();
	if(!loop.IsPlayable() || cursor < loop.start || cursor >= loop.end || (loop.end - loop.start) * m_pxPerBeat > width)
		return target;
	const int from = static_cast<int>(loop.start * m_pxPerBeat), low = std::max(0, static_cast<int>(std::ceil(loop.end * m_pxPerBeat)) - width);
	return std::clamp(m_scrollX, std::min(low, from), from);
}


void CTimelineWnd::DrawLoop(CDC &dc, bool behind)
{
	const CRect marks = Marks(), ruler = Ruler(), patterns = PatternTrack();
	const int bottom = Tracks().bottom;
	if(behind)
	{
		dc.FillSolidRect(marks, Mix(Panel, Back, 45));
		// Под мышью видно, где тянуть участок повтора.
		if(CanLoop() && m_hover == ToolMarks)
			dc.FillSolidRect(marks.left, marks.bottom - S(6), marks.Width(), S(6), Bar);
	}
	const auto &loop = Loop();
	if(!CanLoop() || !loop.Exists())
		return;
	const int from = BeatX(loop.from / Beat), to = BeatX(loop.to / Beat);
	const int left = std::max(from, static_cast<int>(ruler.left)), width = std::min(to, static_cast<int>(ruler.right)) - left;
	if(width <= 0)
		return;
	const COLORREF color = loop.on ? LoopOn : LoopOff;
	if(behind)
	{
		dc.FillSolidRect(left, ruler.top, width, ruler.Height(), Mix(color, RulerBack, loop.on ? 32 : 18));
		dc.FillSolidRect(left, patterns.top, width, bottom - patterns.top, Mix(color, Back, loop.on ? 13 : 7));
		return;
	}
	const int top = marks.bottom - S(6);
	dc.FillSolidRect(left, top, width, S(6), color);
	for(const int x : {from, to - 1})
	{
		if(x < ruler.left || x >= ruler.right)
			continue;
		dc.FillSolidRect(x, top, 1, bottom - top, color);
		dc.FillSolidRect(x == from ? x : x - S(3) + 1, top, S(3), S(6), Mix(color, White, 45));
	}
}


////////////////////////////////////////////////////////////////////////////////
// Метки

// Флажок: номер и имя, сколько помещается до следующей метки.
CRect CTimelineWnd::MarkRect(size_t index) const
{
	const auto &markers = Data().markers;
	const CRect marks = Marks();
	CRect r(BeatX(markers[index].time / Beat), marks.top + S(1), 0, marks.top + S(14));
	r.right = r.left + std::min<int>(TextWidth(MarkText(index)) + S(8), S(220));
	if(index + 1 < markers.size())
		r.right = std::min<int>(r.right, std::max<int>(BeatX(markers[index + 1].time / Beat) - 1, r.left + S(4)));
	return r;
}


CString CTimelineWnd::MarkText(size_t index) const
{
	CString text;
	text.Format(_T("%d"), static_cast<int>(index) + 1);
	if(const auto &name = Data().markers[index].name; !name.empty())
		text += _T("  ") + mpt::ToCString(mpt::Charset::UTF8, name);
	return text;
}


int CTimelineWnd::MarkAt(CPoint point) const
{
	const CRect marks = Marks();
	if(!marks.PtInRect(point) || point.y >= marks.top + S(14))
		return -1;
	for(size_t i = Data().markers.size(); i--;)
		if(const CRect r = MarkRect(i); point.x >= r.left - S(1) && point.x < r.right)
			return static_cast<int>(i);
	return -1;
}


// Меньше нуля — там, где курсор, а у играющей песни — где она сейчас. Остановленная ждёт сразу и имя.
void CTimelineWnd::AddMark(int32 time, bool rename)
{
	if(!CanLoop())
		return;
	const double playing = PlayBeat();
	if(time < 0)
		time = playing >= 0 ? Round(playing * Beat, Snap()) : Round(m_playFrom * Beat, 1);
	const auto find = [&]
	{
		const auto &markers = Data().markers;
		const auto it = std::find_if(markers.begin(), markers.end(), [&](const auto &m) { return m.time == time; });
		return it == markers.end() ? -1 : static_cast<int>(std::distance(markers.begin(), it));
	};
	if(find() < 0)
		Change([&](Timeline::Data &data) { data.markers.push_back({time, {}}); });
	if(rename && playing < 0)
		RenameMark(find());
}


void CTimelineWnd::DragMark(CPoint point)
{
	if(std::abs(point.x - m_dragFrom.x) < S(4) && Data() == m_before)
		return;
	const int32 time = std::max(SnapTo(m_before.markers[m_mark].time + (point.x - m_dragFrom.x) / m_pxPerBeat * Beat), int32(0));
	Live([&](Timeline::Data &data) { data.markers[m_mark].time = time; });
}


void CTimelineWnd::GoToMark(int index)
{
	if(index < 0 || index >= static_cast<int>(Data().markers.size()))
		return;
	SeekTo(Data().markers[index].time / Beat, true);
	ShowCursor(m_playFrom);
}


// Соседняя метка; за последней — конец песни, перед первой — начало.
void CTimelineWnd::NextMark(bool forward)
{
	const double playing = PlayBeat(), now = playing >= 0 ? playing : m_playFrom;
	// У играющей песни «назад» первые полсекунды ведёт дальше, иначе с метки не уйти.
	const double gap = playing >= 0 && !forward ? m_doc.GetSoundFile().m_PlayState.m_nMusicTempo.ToDouble() / 120.0 : 1e-6;
	double to = forward ? m_songEnd : 0;
	for(const auto &marker : Data().markers)
	{
		const double beat = marker.time / Beat;
		if(forward && beat > now + gap)
		{
			to = beat;
			break;
		}
		if(!forward && beat < now - gap)
			to = beat;
	}
	if(forward && to <= now)
		return;
	SeekTo(to, true);
	ShowCursor(m_playFrom);
}


// Имя пишется прямо на линейке.
void CTimelineWnd::RenameMark(int index)
{
	FinishRename(true);
	if(index < 0 || index >= static_cast<int>(Data().markers.size()))
		return;
	if(!m_rename.m_hWnd)
	{
		m_rename.CreateEx(0, _T("EDIT"), nullptr, WS_CHILD | WS_BORDER | WS_CLIPSIBLINGS | ES_AUTOHSCROLL, CRect(0, 0, 10, 10), this, 0x52);
		m_rename.SetFont(CFont::FromHandle(CMainFrame::GetGUIFont()));
		m_rename.SetLimitText(200);
		if(DarkUI::Enabled())
			SetWindowTheme(m_rename, L"DarkMode_Explorer", nullptr);
	}
	ShowCursor(Data().markers[index].time / Beat);
	m_rename.SetWindowText(mpt::ToCString(mpt::Charset::UTF8, Data().markers[index].name));
	m_renaming = index;
	PlaceRename();
	m_rename.ShowWindow(SW_SHOW);
	m_rename.SetFocus();
	m_rename.SetSel(0, -1);
}


void CTimelineWnd::PlaceRename()
{
	if(m_renaming < 0 || m_renaming >= static_cast<int>(Data().markers.size()))
		return;
	const CRect marks = Marks();
	const int width = S(160), left = std::clamp(BeatX(Data().markers[m_renaming].time / Beat), static_cast<int>(marks.left), std::max(static_cast<int>(marks.left), static_cast<int>(marks.right) - width));
	m_rename.SetWindowPos(nullptr, left, marks.top, width, marks.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
}


void CTimelineWnd::FinishRename(bool keep)
{
	const int index = std::exchange(m_renaming, -1);
	if(index < 0)
		return;
	CString text;
	m_rename.GetWindowText(text);
	const bool focused = ::GetFocus() == m_rename.m_hWnd;
	m_rename.ShowWindow(SW_HIDE);
	if(focused)
		SetFocus();
	const auto name = mpt::ToCharset(mpt::Charset::UTF8, text.Trim());
	if(keep && index < static_cast<int>(Data().markers.size()) && Data().markers[index].name != name)
		Change([&](Timeline::Data &data) { data.markers[index].name = name; });
}


void CTimelineWnd::MarkMenu(int index, CPoint point)
{
	const auto &markers = Data().markers;
	// Часть песни идёт от метки до следующей, последняя — до конца песни.
	const int32 end = Round(m_songEnd * Beat, 1), from = markers[index].time;
	const auto after = [&](int32 time)
	{
		for(const auto &marker : markers)
			if(marker.time > time)
				return marker.time;
		return end;
	};
	int32 before = 0;
	for(const auto &marker : markers)
		if(marker.time < from)
			before = marker.time;
	const int32 to = after(from), next = to < end ? after(to) : to;
	const bool whole = to > from && Free();  // паттерны стоят по порядку песни и за сегментами не поедут
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING, 1, _T("&Rename..."));
	menu.AppendMenu(MF_STRING | (to > from ? 0 : MF_GRAYED), 2, _T("&Loop to the Next Marker"));
	menu.AppendMenu(MF_STRING | (to > from ? 0 : MF_GRAYED), 5, _T("&Select This Part"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (whole ? 0 : MF_GRAYED), 6, _T("Re&peat This Part"));
	menu.AppendMenu(MF_STRING | (whole && from > 0 ? 0 : MF_GRAYED), 7, _T("Move This Part &Earlier"));
	menu.AppendMenu(MF_STRING | (whole && next > to ? 0 : MF_GRAYED), 8, _T("Move This Part La&ter"));
	menu.AppendMenu(MF_STRING | (whole ? 0 : MF_GRAYED), 9, _T("&Cut Out This Part"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, 3, _T("&Delete Marker"));
	menu.AppendMenu(MF_STRING, 4, _T("Delete &All Markers"));
	const CPoint at = ScreenPos(point);
	switch(menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this))
	{
	case 1: RenameMark(index); break;
	case 2:
		SetLoop(from, to, true);
		GoToLoop();
		break;
	case 3: Change([&](Timeline::Data &data) { data.markers.erase(data.markers.begin() + index); }); break;
	case 4: Change([&](Timeline::Data &data) { data.markers.clear(); }); break;
	case 5: SelectPart(from, to); break;
	case 6: RepeatPart(from, to); break;
	case 7: SwapParts(before, from, to); break;
	case 8: SwapParts(from, to, next); break;
	case 9: CutTime(from, to); break;
	}
}


void CTimelineWnd::DrawMarks(CDC &dc)
{
	const CRect ruler = Ruler(), patterns = PatternTrack();
	const int bottom = Tracks().bottom;
	for(size_t i = 0; i < Data().markers.size(); i++)
	{
		const CRect r = MarkRect(i);
		if(r.right <= ruler.left || r.left >= ruler.right)
			continue;
		dc.FillSolidRect(r.left, r.bottom, 1, patterns.top - r.bottom, MarkColor);
		dc.FillSolidRect(r.left, patterns.top, 1, bottom - patterns.top, Mix(MarkColor, Back, 55));
		dc.FillSolidRect(r, MarkColor);
		if(r.Width() > S(9))
			DrawName(dc, MarkText(i), CRect(r.left + S(4), r.top, r.right, r.bottom), RGB(24, 16, 8));
	}
	PlaceRename();
}


OPENMPT_NAMESPACE_END
