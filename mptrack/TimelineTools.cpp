/*
 * TimelineTools.cpp
 * -----------------
 * Purpose: Timeline window: overview of the whole song, scrolling and numbers while dragging, tools for selected notes and segments.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "InputHandler.h"
#include "Lang.h"
#include "Mainfrm.h"
#include "MouseConfigDlg.h"
#include "Moddoc.h"
#include "TrackerSettings.h"
#include "dlg_misc.h"

#include <algorithm>
#include <iterator>
#include <cmath>
#include <map>
#include <random>

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;

namespace
{
struct Chord
{
	const TCHAR *name;
	std::initializer_list<int> notes;  // полутоны над основной нотой
};

const Chord Chords[] =
{
	{_T("Major"), {4, 7}}, {_T("Minor"), {3, 7}}, {_T("7"), {4, 7, 10}}, {_T("maj7"), {4, 7, 11}}, {_T("m7"), {3, 7, 10}},
	{_T("sus2"), {2, 7}}, {_T("sus4"), {5, 7}}, {_T("dim"), {3, 6}}, {_T("aug"), {4, 8}}, {_T("add9"), {4, 7, 14}},
	{_T("Fifth"), {7}}, {_T("Octave"), {12}},
};

constexpr COLORREF ViewFrame = RGB(142, 162, 200);

CString Beats(double ticks)
{
	CString text;
	text.Format(_T("%g"), std::round(ticks / Beat * 1000) / 1000);
	return text;
}
}


////////////////////////////////////////////////////////////////////////////////
// Вся песня в одной полосе под окном: заодно и прокрутка

CRect CTimelineWnd::OverviewRow() const
{
	CRect r;
	GetClientRect(r);
	r.top = std::max(r.top, r.bottom - (m_overviewShown ? S(30) : 0));
	return r;
}


// Слева, под названиями дорожек, — подпись.
CRect CTimelineWnd::Overview() const
{
	CRect r = OverviewRow();
	if(r.Width() > 3 * HeaderWidth())
		r.left += HeaderWidth();
	return r;
}


void CTimelineWnd::OverviewMenu(CPoint point)
{
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING, 1, _T("Show &Everything\tZ"));
	menu.AppendMenu(MF_STRING, 2, _T("&Hide This Strip"));
	const CPoint at = ScreenPos(point);
	switch(menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this))
	{
	case 1: ZoomToFit(false); break;
	case 2:
		TrackerSettings::Instance().timelineOverview = false;
		Invalidate(FALSE);
		break;
	}
}


// Докуда в песне что-то есть, доли.
double CTimelineWnd::ContentEnd() const
{
	double end = m_songEnd;
	for(const auto &clip : Data().clips)
		end = std::max(end, (static_cast<double>(clip.start) + clip.length) / Beat);
	if(!Data().markers.empty())
		end = std::max(end, Data().markers.back().time / Beat);
	return end;
}


double CTimelineWnd::OverviewEnd() const
{
	// Пока полосу тянут, её масштаб стоит на месте.
	if(m_drag == Drag::Overview || m_drag == Drag::OverviewFrom || m_drag == Drag::OverviewTo)
		return m_overviewEnd;
	return std::max(ContentEnd() + BeatsPerBar(), XBeat(Ruler().right));
}


int CTimelineWnd::OverviewX(double beat) const
{
	const CRect r = Overview();
	return r.left + S(4) + static_cast<int>(std::clamp(beat / OverviewEnd(), -1.0, 2.0) * std::max(1, static_cast<int>(r.Width()) - S(8)));
}


double CTimelineWnd::OverviewBeat(int x) const
{
	const CRect r = Overview();
	return (x - r.left - S(4)) * OverviewEnd() / std::max(1, static_cast<int>(r.Width()) - S(8));
}


CRect CTimelineWnd::OverviewView() const
{
	const CRect r = Overview(), ruler = Ruler();
	const int left = OverviewX(XBeat(ruler.left)), right = OverviewX(XBeat(ruler.right));
	return CRect(left, r.top + S(2), std::max(right, left + S(6)), r.bottom - S(2));
}


CTimelineWnd::Drag CTimelineWnd::OverviewAt(CPoint point) const
{
	if(!Overview().PtInRect(point))
		return Drag::None;
	const CRect view = OverviewView();
	const int inside = std::min(S(5), static_cast<int>(view.Width()) / 4), outside = S(4);
	if(point.x >= view.left - outside && point.x < view.left + inside)
		return Drag::OverviewFrom;
	if(point.x >= view.right - inside && point.x < view.right + outside)
		return Drag::OverviewTo;
	return Drag::Overview;
}


void CTimelineWnd::ClickOverview(CPoint point)
{
	const Drag drag = OverviewAt(point);
	m_overviewEnd = OverviewEnd();
	m_overviewFrom = XBeat(Ruler().left);
	m_overviewTo = XBeat(Ruler().right);
	m_follow = false;
	// Щелчок мимо видимого участка сначала ставит его серединой под мышь.
	if(drag == Drag::Overview && !OverviewView().PtInRect(point))
	{
		const double half = (m_overviewTo - m_overviewFrom) / 2, at = std::max(OverviewBeat(point.x), half);
		m_overviewFrom = at - half;
		m_overviewTo = at + half;
	}
	StartDrag(drag, point);
	DragOverview(point);
}


void CTimelineWnd::DragOverview(CPoint point)
{
	const double moved = OverviewBeat(point.x) - OverviewBeat(m_dragFrom.x);
	const int width = std::max(1, static_cast<int>(Ruler().Width()));
	double from = m_overviewFrom;
	if(m_drag != Drag::Overview)
	{
		double to = m_overviewTo;
		const double least = width / ClosestZoom, most = std::max(width / FarthestZoom(), to - from);
		if(m_drag == Drag::OverviewFrom)
			from = std::clamp(from + moved, std::max(0.0, to - most), to - least);
		else
			to = std::clamp(to + moved, from + least, from + most);
		m_pxPerBeat = width / (to - from);
	} else
	{
		// За конец полосы участок не уходит.
		from = std::min(from + moved, std::max(m_overviewEnd - (m_overviewTo - m_overviewFrom), 0.0));
	}
	m_scrollX = static_cast<int>(std::clamp(from * m_pxPerBeat, 0.0, 1e8));
	ClampScroll();
}


void CTimelineWnd::DrawOverview(CDC &dc)
{
	const CRect row = OverviewRow(), all = Overview();
	if(row.IsRectEmpty())
		return;
	Clip clip(dc, row);
	dc.FillSolidRect(row, Panel);
	dc.FillSolidRect(row.left, row.top, row.Width(), 1, Line);
	DrawZoom(dc);
	const auto &data = Data();
	const int first = Free() ? 0 : 1, rows = std::max(first + static_cast<int>(data.tracks.size()), 1);
	const int top = all.top + S(5), height = std::max(1, static_cast<int>(all.Height()) - S(10));
	// Масштаб один на всё: искать конец песни для каждого сегмента долго.
	const double scale = std::max(1, static_cast<int>(all.Width()) - S(8)) / OverviewEnd();
	const auto place = [scale, left = static_cast<int>(all.left) + S(4)](double beat) { return left + static_cast<int>(std::clamp(beat * scale, -1e6, 1e6)); };
	const auto bar = [&](int row, double from, double to, COLORREF color)
	{
		const int y = top + row * height / rows, x = place(from);
		const int tall = std::max((row + 1) * height / rows - row * height / rows - (height / rows >= 3 ? 1 : 0), 1);
		dc.FillSolidRect(x, y, std::max(place(to) - x - 1, 1), tall, color);
	};
	if(first)
		for(const auto &block : m_blocks)
			bar(0, block.start, block.end, Mix(PatternColor(m_doc.GetSoundFile().Order(0)[block.order]), Back, m_doc.GetSoundFile().Order(0).IsMuted(block.order) ? 24 : 60));
	for(size_t i = 0; i < data.clips.size(); i++)
	{
		const auto &c = data.clips[i];
		const bool audible = data.IsAudible(c.track) && !c.mute;
		const COLORREF color = ClipColor(c);
		bar(first + c.track, c.start / Beat, (static_cast<double>(c.start) + c.length) / Beat, m_clips.count(i) ? Mix(color, White, 55) : Mix(color, Back, audible ? 78 : 30));
	}
	for(const auto &marker : data.markers)
		dc.FillSolidRect(place(marker.time / Beat), all.top + 1, 1, all.Height(), RGB(226, 146, 62));
	if(const int end = OverviewX(m_songEnd); end < all.right)
	{
		Shade(dc, CRect(end, all.top + 1, all.right, all.bottom), 90);
		dc.FillSolidRect(end, all.top + 1, 1, all.Height(), RGB(214, 96, 84));
	}
}


// Видимый участок и курсор — поверх готового слоя.
void CTimelineWnd::DrawOverviewView(CDC &dc)
{
	const CRect all = Overview(), view = OverviewView();
	if(all.Height() < S(8))
		return;
	Clip clip(dc, all);
	Shade(dc, CRect(all.left, all.top + 1, view.left, all.bottom), 120);
	Shade(dc, CRect(view.right, all.top + 1, all.right, all.bottom), 120);
	CPen pen(PS_SOLID, S(1), m_hover == ToolOverview || m_drag == Drag::Overview || m_drag == Drag::OverviewFrom || m_drag == Drag::OverviewTo ? Mix(ViewFrame, White, 50) : ViewFrame);
	auto *oldPen = dc.SelectObject(&pen);
	auto *oldBrush = dc.SelectStockObject(NULL_BRUSH);
	dc.RoundRect(view, CPoint(S(6), S(6)));
	dc.SelectObject(oldPen);
	dc.SelectObject(oldBrush);
	dc.FillSolidRect(OverviewX(m_playFrom), all.top + 1, 1, all.Height(), m_cursor >= 0 ? RGB(120, 110, 70) : Accent);
	if(m_cursor >= 0)
		dc.FillSolidRect(OverviewX(m_cursor), all.top + 1, S(1), all.Height(), White);
}


////////////////////////////////////////////////////////////////////////////////
// Пока тянут: окно едет за мышью, вынесенной за край, рядом с мышью — числа

void CTimelineWnd::AutoScroll()
{
	const auto now = ::GetTickCount64();
	const double passed = std::min<double>(static_cast<double>(now - std::exchange(m_autoScrolled, now)), 100.0) / 1000.0;
	bool editor = false, sideways = true, upright = false;
	switch(m_drag)
	{
	case Drag::ClipMove:
	case Drag::ClipSelect:
		upright = true;
		break;
	case Drag::ClipRight:
	case Drag::ClipLeft:
	case Drag::ClipStretch:
	case Drag::Block:
	case Drag::LoopNew:
	case Drag::LoopFrom:
	case Drag::LoopTo:
	case Drag::LoopMove:
	case Drag::MarkMove:
	case Drag::SongEnd:
	case Drag::Seek:
		break;
	case Drag::NoteMove:
	case Drag::NoteSelect:
		upright = !m_stripDrag;
		editor = true;
		break;
	case Drag::NoteRight:
	case Drag::NoteScale:
	case Drag::PointMove:
	case Drag::PointSelect:
	case Drag::BendMove:
	case Drag::BendSelect:
	case Drag::PointDraw:
	case Drag::SeekNote:
	case Drag::PartEnd:
		editor = true;
		break;
	default:
		return;
	}
	// Щелчок у самого края ещё не перетаскивание.
	if(std::abs(m_dragTo.x - m_dragFrom.x) < S(4) && std::abs(m_dragTo.y - m_dragFrom.y) < S(4))
		return;
	const CRect area = editor ? NoteArea() : Tracks();
	const auto step = [&](int at, int low, int high) -> int
	{
		const int over = at < low ? at - low : at >= high ? at - high + 1 : 0;
		return static_cast<int>(over ? std::copysign(std::max((S(250) + std::abs(over) * 10.0) * passed, 1.0), over) : 0.0);
	};
	const int dx = sideways ? step(m_dragTo.x, area.left, area.right - S(3)) : 0, dy = upright ? step(m_dragTo.y, area.top, area.bottom) : 0;
	if(!dx && !dy)
		return;
	int &scrollX = editor ? m_noteScrollX : m_scrollX, &scrollY = editor ? m_noteScrollY : m_scrollY;
	const int oldX = scrollX, oldY = scrollY;
	scrollX = std::max(0, scrollX + dx);
	scrollY += dy;
	ClampScroll();
	if(scrollX == oldX && scrollY == oldY)
		return;
	// Место, за которое взялись, уезжает вместе с песней.
	m_dragFrom.Offset(oldX - scrollX, oldY - scrollY);
	OnMouseMove(0, m_dragTo);
}


// Такт, доля и её сотые; такты считаются от начала каждого паттерна, как на линейке.
CString CTimelineWnd::PositionText(double ticks) const
{
	const double beat = ticks / Beat, bar = BeatsPerBar();
	double from = m_songEnd;
	int number = 1;
	for(const auto &block : m_blocks)
	{
		if(beat < block.end - 1e-6)
		{
			from = block.start;
			break;
		}
		number += static_cast<int>(std::ceil((block.end - block.start) / bar - 1e-6));
	}
	const double inside = std::max(0.0, beat - from) + 1e-6, whole = std::floor(inside / bar), rest = inside - whole * bar;
	const int hundredths = static_cast<int>((rest - std::floor(rest)) * 100);
	CString text;
	text.Format(_T("%d.%d"), number + static_cast<int>(whole), static_cast<int>(rest) + 1);
	if(hundredths)
		text.AppendFormat(_T(".%02d"), hundredths);
	return text;
}


CString CTimelineWnd::DragText() const
{
	const auto &data = Data();
	const auto length = [](double ticks) { return _T("\x2194 ") + Beats(ticks); };
	const auto change = [](double ticks) { return (ticks > 0 ? _T("   +") : _T("   ")) + Beats(ticks); };
	const bool hasClip = m_currentBefore >= 0 && m_currentBefore < static_cast<int>(std::min(data.clips.size(), m_before.clips.size()));
	switch(m_drag)
	{
	case Drag::ClipMove:
	case Drag::ClipRight:
	case Drag::ClipLeft:
	case Drag::ClipStretch:
	case Drag::ClipFadeIn:
	case Drag::ClipFadeOut:
		{
			if(!hasClip || data == m_before)
				break;
			const auto &now = data.clips[m_currentBefore], &was = m_before.clips[m_currentBefore];
			if(m_drag == Drag::ClipMove)
				return PositionText(now.start) + (now.start != was.start ? change(static_cast<double>(now.start) - was.start) : CString());
			if(m_drag == Drag::ClipFadeIn)
				return length(now.fadeIn);
			if(m_drag == Drag::ClipFadeOut)
				return length(now.fadeOut);
			if(m_drag == Drag::ClipLeft)
				return PositionText(now.start) + _T("   ") + length(now.length);
			CString text = length(now.length);
			if(m_drag == Drag::ClipStretch)
				text.AppendFormat(_T("   \x00D7%.4g"), static_cast<double>(now.length) / std::max(was.length, int32(1)));
			else
				text += change(static_cast<double>(now.length) - was.length);
			return text;
		}
	case Drag::NoteMove:
	case Drag::NoteRight:
		{
			// Взятая нота стоит в выделении там же, где стояла.
			const auto grabbed = std::find(m_notesBefore.begin(), m_notesBefore.end(), m_dragNote);
			const size_t index = std::distance(m_notesBefore.begin(), grabbed);
			if(!hasClip || index >= m_notes.size() || (m_notes == m_notesBefore && !m_dragCopy))
				break;
			const auto &note = m_notes[index];
			if(m_drag == Drag::NoteRight)
				return length(note.length);
			const auto &clip = data.clips[m_currentBefore];
			const CString name = IsDrums() ? CString() : mpt::ToCString(m_doc.GetSoundFile().GetNoteName(note.note)) + _T("   ");
			return name + PositionText(static_cast<double>(clip.start) - clip.offset + note.start);
		}
	case Drag::NoteScale:
		{
			const auto span = [](const std::vector<Timeline::Note> &notes)
			{
				int32 from = int32_max, to = 0;
				for(const auto &n : notes)
				{
					from = std::min(from, n.start);
					to = std::max(to, n.start + n.length);
				}
				return static_cast<double>(to) - from;
			};
			if(m_notes.empty() || m_notesBefore.empty())
				break;
			CString text = length(span(m_notes));
			text.AppendFormat(_T("   \x00D7%.4g"), span(m_notes) / std::max(span(m_notesBefore), 1.0));
			return text;
		}
	case Drag::PartEnd:
		{
			if(!hasClip)
				break;
			const int32 now = data.parts[data.clips[m_currentBefore].part].length, was = m_before.parts[m_before.clips[m_currentBefore].part].length;
			return length(now) + (now != was ? change(static_cast<double>(now) - was) : CString());
		}
	case Drag::LoopNew:
	case Drag::LoopFrom:
	case Drag::LoopTo:
	case Drag::LoopMove:
		if(const auto &loop = m_loopDragged ? m_newLoop : Loop(); loop.to > loop.from)
			return PositionText(loop.from) + _T(" - ") + PositionText(loop.to) + _T("   ") + length(static_cast<double>(loop.to) - loop.from);
		break;
	case Drag::TrackVolume:
	case Drag::TrackPan:
		return FaderText();
	case Drag::Seek:
	case Drag::SeekNote:
		if(m_drag == Drag::SeekNote && CurrentPart() && PastEnd(m_playFrom * Beat))
			break;
		return PositionText(m_playFrom * Beat);
	case Drag::Block:
		if(const auto [at, beat] = BlockDrop(m_dragTo); at >= 0)
			return (Key(VK_CONTROL) ? CString(_T("+  ")) : CString()) + PositionText(beat * Beat);
		break;
	case Drag::MarkMove:
		if(m_mark >= 0 && m_mark < static_cast<int>(data.markers.size()) && data != m_before)
			return PositionText(data.markers[m_mark].time);
		break;
	default:
		break;
	}
	return {};
}


void CTimelineWnd::DrawDragText(CDC &dc)
{
	const CString text = DragText();
	if(text.IsEmpty())
		return;
	auto *oldFont = dc.SelectObject(CMainFrame::GetGUIFont());
	dc.SetBkMode(TRANSPARENT);
	const CRect client = Client();
	CRect label(CPoint(m_dragTo.x + S(14), m_dragTo.y + S(16)), CSize(dc.GetTextExtent(text).cx + S(14), S(20)));
	label.OffsetRect(std::min(0, static_cast<int>(client.right - label.right)), 0);
	if(label.bottom > client.bottom)
		label.OffsetRect(0, m_dragTo.y - S(8) - label.bottom);
	label.OffsetRect(std::max(0, static_cast<int>(client.left - label.left)), std::max(0, static_cast<int>(client.top - label.top)));
	Fill(dc, label, RGB(14, 15, 18));
	DrawName(dc, text, label, White, DT_CENTER);
	dc.SelectObject(oldFont);
}


////////////////////////////////////////////////////////////////////////////////
// Сегменты: повтор и выделение

void CTimelineWnd::RepeatClips()
{
	if(m_clips.empty() && m_orders.empty())
		return;
	CInputDlg dlg(this, _T("How many times to repeat:"), int32(1), int32(999), int32(4));
	if(dlg.DoModal() == IDOK)
		DuplicateClips(dlg.resultAsInt);
}


void CTimelineWnd::SelectLike(int index, int command)
{
	const auto &data = Data();
	if(index < 0 || index >= static_cast<int>(data.clips.size()))
		return;
	const auto &clip = data.clips[index];
	ClearSelection();
	m_clips.clear();
	for(size_t i = 0; i < data.clips.size(); i++)
	{
		const auto &c = data.clips[i];
		if(command == 30 ? c.track == clip.track : command == 31 ? c.track == clip.track && c.start >= clip.start : command == 32 ? c.start >= clip.start : c.part == clip.part)
			m_clips.insert(i);
	}
	Redraw();
}


////////////////////////////////////////////////////////////////////////////////
// Ноты: аккорды и правка выделенного

// Выделенные ноты заменяются этими, они же остаются выделенными.
// Тональность песни

namespace
{
struct ScaleKind
{
	const TCHAR *name;
	uint16 steps;
};

constexpr uint16 Steps(std::initializer_list<int> notes)
{
	uint16 result = 0;
	for(const int n : notes)
		result = static_cast<uint16>(result | (1 << n));
	return result;
}

constexpr ScaleKind ScaleKinds[] =
{
	{_T("Major"), Steps({0, 2, 4, 5, 7, 9, 11})},
	{_T("Minor"), Steps({0, 2, 3, 5, 7, 8, 10})},
	{_T("Harmonic Minor"), Steps({0, 2, 3, 5, 7, 8, 11})},
	{_T("Melodic Minor"), Steps({0, 2, 3, 5, 7, 9, 11})},
	{_T("Dorian"), Steps({0, 2, 3, 5, 7, 9, 10})},
	{_T("Phrygian"), Steps({0, 1, 3, 5, 7, 8, 10})},
	{_T("Lydian"), Steps({0, 2, 4, 6, 7, 9, 11})},
	{_T("Mixolydian"), Steps({0, 2, 4, 5, 7, 9, 10})},
	{_T("Locrian"), Steps({0, 1, 3, 5, 6, 8, 10})},
	{_T("Major Pentatonic"), Steps({0, 2, 4, 7, 9})},
	{_T("Minor Pentatonic"), Steps({0, 3, 5, 7, 10})},
	{_T("Blues"), Steps({0, 3, 5, 6, 7, 10})},
};

const TCHAR *const Tonics[] = {_T("C"), _T("C#"), _T("D"), _T("D#"), _T("E"), _T("F"), _T("F#"), _T("G"), _T("G#"), _T("A"), _T("A#"), _T("B")};
}


CString CTimelineWnd::ScaleText() const
{
	const uint16 scale = Data().song.scale;
	if(!scale)
		return Lang::Tr(_T("Scale"));
	CString text = Tonics[scale >> 12];
	for(const auto &kind : ScaleKinds)
		if(kind.steps == (scale & 0xFFF))
			text += _T(" ") + Lang::Tr(kind.name);
	return text;
}


bool CTimelineWnd::InScale(int note) const
{
	const uint16 scale = Data().song.scale;
	return !scale || ((scale >> ((note - NOTE_MIN + 12 - (scale >> 12)) % 12)) & 1);
}


int CTimelineWnd::FitScale(int note, int direction) const
{
	for(int away = 0; away < 12; away++)
		for(const int to : {note - away, note + away})
			if((to - note) * direction >= 0 && to >= NOTE_MIN && to <= NOTE_MAX && InScale(to))
				return to;
	return note;
}


bool CTimelineWnd::KeepsScale() const { return Data().song.scale && TrackerSettings::Instance().timelineKeepScale && !IsDrums() && !Key(VK_MENU); }


// Сколько какая нота звучит, сравнивается с обычным распределением нот в мажоре и миноре (Krumhansl, Kessler).
uint16 CTimelineWnd::FindScale() const
{
	static constexpr double profiles[2][12] =
	{
		{6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88},
		{6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17},
	};
	double sounding[12] = {}, all = 0;
	for(const auto &clip : Data().clips)
	{
		const auto &part = Data().parts[clip.part];
		if(part.target.type != Timeline::TargetType::Notes || !part.drums.empty() || clip.mute || Data().IsMuted(clip.track))
			continue;
		const auto hits = part.StripRows();
		for(const auto &n : part.notes)
		{
			if(Timeline::Part::IsHit(hits, part.InstrumentOf(n)))
				continue;
			// Один долгий гул не перевешивает мелодию.
			const double weight = std::min(n.length / Beat, 4.0);
			sounding[(n.note - NOTE_MIN) % 12] += weight;
			all += weight;
		}
	}
	if(all <= 0)
		return 0;
	double best = -2;
	uint16 found = 0;
	for(int kind = 0; kind < 2; kind++)
	{
		double mean = 0;
		for(const double v : profiles[kind])
			mean += v / 12;
		for(int tonic = 0; tonic < 12; tonic++)
		{
			double both = 0, mine = 0, its = 0;
			for(int i = 0; i < 12; i++)
			{
				const double a = sounding[(i + tonic) % 12] - all / 12, b = profiles[kind][i] - mean;
				both += a * b;
				mine += a * a;
				its += b * b;
			}
			if(const double match = mine > 0 ? both / std::sqrt(mine * its) : -1; match > best)
			{
				best = match;
				found = static_cast<uint16>(ScaleKinds[kind].steps | (tonic << 12));
			}
		}
	}
	return found;
}


void CTimelineWnd::ScaleMenu()
{
	enum { Off = 1, Find, Keep, Fit, Tonic = 100, Kind = 200 };
	const uint16 now = Data().song.scale;
	const bool keep = TrackerSettings::Instance().timelineKeepScale;
	CMenu menu, tonics;
	menu.CreatePopupMenu();
	tonics.CreatePopupMenu();
	for(int i = 0; i < 12; i++)
		tonics.AppendMenu(MF_STRING | (now && (now >> 12) == i ? MF_CHECKED : 0), Tonic + i, Tonics[i]);
	menu.AppendMenu(MF_STRING | (now ? 0 : MF_CHECKED), Off, _T("Off"));
	menu.AppendMenu(MF_STRING, Find, _T("Find from the Notes"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(tonics.Detach()), _T("Tonic"));
	for(size_t i = 0; i < std::size(ScaleKinds); i++)
		menu.AppendMenu(MF_STRING | ((now & 0xFFF) == ScaleKinds[i].steps ? MF_CHECKED : 0), Kind + i, ScaleKinds[i].name);
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (keep ? MF_CHECKED : 0), Keep, _T("Keep New and Moved Notes in the Scale"));
	menu.AppendMenu(MF_STRING | (now && !m_notes.empty() ? 0 : MF_GRAYED), Fit, _T("Move Selected Notes into the Scale"));
	const CRect button = ToolRect(ToolScale);
	const CPoint at = ScreenPos(CPoint(button.left, button.bottom));
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this);
	if(!id)
		return;
	uint16 scale = now;
	if(id == Keep)
	{
		TrackerSettings::Instance().timelineKeepScale = !keep;
		return;
	} else if(id == Fit)
	{
		return NoteTool(31);
	} else if(id == Off)
	{
		scale = 0;
	} else
	{
		// Вторую половину, если её ещё не выбирали, подсказывают ноты.
		const uint16 found = now && id != Find ? now : FindScale(), other = found ? found : ScaleKinds[0].steps;
		if(id == Find)
			scale = found ? found : now;
		else if(id >= Kind)
			scale = static_cast<uint16>((other & 0xF000) | ScaleKinds[id - Kind].steps);
		else
			scale = static_cast<uint16>((other & 0xFFF) | ((id - Tonic) << 12));
	}
	if(scale != now && EnsureFormat())
		Change([scale](Timeline::Data &data) { data.song.scale = scale; });
	Redraw();
}


// Выделенные ноты ещё раз, сразу следом.
void CTimelineWnd::DuplicateNotes()
{
	if(m_notes.empty() || !IsNotes() || !EnsureFormat())
		return;
	int32 first = int32_max, last = 0;
	for(const auto &n : m_notes)
	{
		first = std::min(first, n.start);
		last = std::max(last, n.start + n.length);
	}
	const int32 shift = PasteLength(last - first, Snap());
	auto added = m_notes;
	for(auto &n : added)
		n.start += shift;
	const uint16 index = Data().clips[m_current].part;
	Change([&](Timeline::Data &data)
	{
		auto &notes = data.parts[index].notes;
		std::erase_if(notes, [&](const auto &n) { return std::any_of(added.begin(), added.end(), [&](const auto &a) { return a.start == n.start && a.note == n.note && a.instrument == n.instrument; }); });
		notes.insert(notes.end(), added.begin(), added.end());
		GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
	});
	m_notes = std::move(added);
	Redraw();
}


// Все ноты одной строки: щелчок по клавише с Ctrl, с Shift — вдобавок к выделенным.
void CTimelineWnd::SelectRow(int row, bool add)
{
	const auto before = m_notes;
	ClearSelection();
	if(add)
		m_notes = before;
	for(const auto &n : CurrentPart()->notes)
		if(!IsHit(n) && RowOf(n) == row && !NoteSelected(n))
			m_notes.push_back(n);
	Redraw();
}


void CTimelineWnd::ReplaceNotes(std::vector<Timeline::Note> result)
{
	if(SwapNotes(m_notes, result))
	{
		m_notes = std::move(result);
		Redraw();
	}
}


// Ноты открытой партии: одни убрать, другие поставить. false — менять нечего.
bool CTimelineWnd::SwapNotes(const std::vector<Timeline::Note> &before, const std::vector<Timeline::Note> &after)
{
	if(before.empty() || !IsNotes() || after == before)
		return false;
	const uint16 p = Data().clips[m_current].part;
	Change([&](Timeline::Data &data)
	{
		auto &notes = data.parts[p].notes;
		for(const auto &n : before)
			if(const auto it = std::find(notes.begin(), notes.end(), n); it != notes.end())
				notes.erase(it);
		notes.insert(notes.end(), after.begin(), after.end());
		GrowPart(data, p, Round(BeatsPerBar() * Beat, 1));
	});
	return true;
}


// Клавиши S, [ и ] у нот — как у сегментов: выделенные под курсором, а если таких нет — все под ним.
void CTimelineWnd::CutNotes(NoteCut cut, bool all)
{
	const auto *part = CurrentPart();
	if(!part || !IsNotes())
		return;
	const double playing = PlayBeat();
	const int32 at = Round(EditorTicks((playing >= 0 ? playing : m_playFrom) * Beat), 1);
	if(at < 0)
		return;
	const auto inside = [at](const Timeline::Note &n) { return at > n.start && at < static_cast<double>(n.start) + n.length; };
	std::vector<Timeline::Note> before, after, selected = m_notes;
	for(const auto &n : m_notes)
	{
		// Выделенную можно и удлинить, если курсор снаружи с нужной стороны.
		if(cut == NoteCut::Split ? inside(n) : cut == NoteCut::Start ? at < static_cast<double>(n.start) + n.length : at > n.start)
			before.push_back(n);
	}
	if(cut == NoteCut::Split ? all || before.empty() : m_notes.empty())
	{
		before.clear();
		// Удар звучит сам по себе, его длины не видно: без выделения его не трогаем.
		std::copy_if(part->notes.begin(), part->notes.end(), std::back_inserter(before), [&](const auto &n) { return inside(n) && !IsHit(n); });
		// Под курсором пусто и дальше нот нет: сюда переезжает конец самой партии.
		const uint16 index = Data().clips[m_current].part;
		if(cut == NoteCut::End && before.empty() && at != part->length && at >= ShortestPart(Data(), index))
			return Change([&](Timeline::Data &data) { ResizePart(data, index, at); });
	}
	for(const auto &n : before)
	{
		const auto chosen = std::find(selected.begin(), selected.end(), n);
		const int32 from = at - n.start;
		if(cut == NoteCut::Split)
		{
			after.push_back(n.Piece(0, from));
			after.push_back(n.Piece(from, n.length));
			after.back().slide = Timeline::Slide::None;
		} else if(cut == NoteCut::End)
		{
			after.push_back(n);
			after.back().length = from;
		} else if(from > 0)
		{
			after.push_back(n.Piece(from, n.length));
		} else
		{
			// Кривая и команды остаются на своих местах.
			auto longer = n;
			longer.start = at;
			longer.length -= from;
			for(auto &b : longer.bend)
				b.time -= from;
			for(auto &c : longer.commands)
				if(c.time >= 0)
					c.time -= from;
			after.push_back(std::move(longer));
		}
		// Выделенной остаётся правая часть: по ней режут дальше.
		if(chosen != selected.end())
			*chosen = after.back();
	}
	if(!SwapNotes(before, after))
		return;
	m_notes = std::move(selected);
	Redraw();
}


void CTimelineWnd::AppendNoteTools(CMenu &menu)
{
	const UINT some = m_notes.empty() ? MF_GRAYED : 0;
	CMenu chords, change;
	chords.CreatePopupMenu();
	if(Data().song.scale)
	{
		chords.AppendMenu(MF_STRING, 32, _T("Triad in the Scale"));
		chords.AppendMenu(MF_STRING, 33, _T("Seventh Chord in the Scale"));
		chords.AppendMenu(MF_SEPARATOR);
	}
	for(size_t i = 0; i < std::size(Chords); i++)
		chords.AppendMenu(MF_STRING, 100 + i, Chords[i].name);
	change.CreatePopupMenu();
	change.AppendMenu(MF_STRING | (Data().song.scale && !IsDrums() ? 0 : MF_GRAYED), 31, _T("Move into the Scale"));
	change.AppendMenu(MF_STRING, 20, _T("&Humanize"));
	change.AppendMenu(MF_STRING | (Snap() >= 3 ? 0 : MF_GRAYED), 21, _T("&Swing"));
	change.AppendMenu(MF_STRING, 22, _T("Extend to the &Next Note"));
	change.AppendMenu(MF_STRING, 23, _T("&Reverse Order"));
	change.AppendMenu(MF_SEPARATOR);
	change.AppendMenu(MF_STRING, 24, _T("Strum &Up"));
	change.AppendMenu(MF_STRING, 25, _T("Strum &Down"));
	change.AppendMenu(MF_SEPARATOR);
	change.AppendMenu(MF_STRING, 26, _T("Split into &2"));
	change.AppendMenu(MF_STRING, 27, _T("Split into &3"));
	change.AppendMenu(MF_STRING, 28, _T("Split into &4"));
	change.AppendMenu(MF_SEPARATOR);
	// Из аккорда — его ноты по очереди, по шагу сетки.
	const UINT chord = !IsDrums() && std::any_of(m_notes.begin(), m_notes.end(), [&](const auto &n) { return std::any_of(m_notes.begin(), m_notes.end(), [&](const auto &o) { return o.start == n.start && o.note > n.note; }); }) ? 0 : MF_GRAYED;
	change.AppendMenu(MF_STRING | chord, 34, _T("Arpeggio Up"));
	change.AppendMenu(MF_STRING | chord, 35, _T("Arpeggio Down"));
	change.AppendMenu(MF_STRING | chord, 36, _T("Arpeggio Up and Down"));
	change.AppendMenu(MF_SEPARATOR);
	const UINT shifts = std::any_of(m_notes.begin(), m_notes.end(), [](const auto &n) { return n.HasShifts(); }) ? 0 : MF_GRAYED;
	change.AppendMenu(MF_STRING | shifts, 29, _T("Split at &Volume Changes"));
	change.AppendMenu(MF_STRING | shifts, 30, _T("&Clear Volume and Pan Changes"));
	menu.AppendMenu(MF_POPUP | (IsDrums() ? MF_GRAYED : some), reinterpret_cast<UINT_PTR>(chords.Detach()), _T("Add C&hord"));
	menu.AppendMenu(MF_POPUP | some, reinterpret_cast<UINT_PTR>(change.Detach()), _T("Ch&ange"));
}


// Одновременные ноты играют по очереди до конца самой длинной. way: 0 — вверх, 1 — вниз, 2 — туда и обратно.
static std::vector<Timeline::Note> Arpeggio(const std::vector<Timeline::Note> &notes, int32 step, int way)
{
	std::map<int32, std::vector<Timeline::Note>> chords;
	for(const auto &n : notes)
		chords[n.start].push_back(n);
	std::vector<Timeline::Note> result;
	for(auto &[start, chord] : chords)
	{
		if(chord.size() < 2)
		{
			result.push_back(chord.front());
			continue;
		}
		std::sort(chord.begin(), chord.end(), [](const auto &a, const auto &b) { return a.note < b.note; });
		int32 length = 0;
		for(const auto &n : chord)
			length = std::max(length, n.length);
		const int count = static_cast<int>(chord.size()), cycle = way == 2 ? 2 * count - 2 : count;
		if(length < count)
		{
			result.insert(result.end(), chord.begin(), chord.end());
			continue;
		}
		// Короткому аккорду шаг сетки велик: тогда он делится поровну, и каждая нота успевает прозвучать.
		const bool tight = static_cast<int64>(step) * count > length;
		const int32 steps = std::min(tight ? count : (length + step - 1) / step, int32(4000));
		for(int32 i = 0; i < steps; i++)
		{
			const int32 at = tight ? static_cast<int32>(static_cast<int64>(length) * i / count) : i * step;
			const int32 end = tight ? static_cast<int32>(static_cast<int64>(length) * (i + 1) / count) : std::min(at + step, length);
			const int place = i % cycle;
			const auto &n = chord[way == 1 ? count - 1 - place : place < count ? place : cycle - place];
			auto piece = n.Piece(0, std::min(end - at, n.length));
			piece.start = start + at;
			piece.length = end - at;
			if(at > 0)
				piece.slide = Timeline::Slide::None;
			result.push_back(std::move(piece));
		}
	}
	return result;
}


void CTimelineWnd::NoteTool(int command)
{
	if(m_notes.empty() || !IsNotes())
		return;
	auto result = m_notes;
	const auto &all = CurrentPart()->notes;
	const int32 snap = Snap();
	switch(command)
	{
	case 20:
		{
			// Немного мимо сетки и немного разной силы.
			static std::mt19937 random{std::random_device{}()};
			const int32 most = std::clamp(snap / 6, int32(4), Timeline::TicksPerBeat / 32);
			std::uniform_int_distribution<int32> time(-most, most);
			std::uniform_int_distribution<int> volume(-Timeline::MaxVolume / 12, Timeline::MaxVolume / 12);
			for(auto &n : result)
			{
				n.start = std::max(int32(0), n.start + time(random));
				n.volume = static_cast<uint8>(std::clamp(n.volume + volume(random), 1, static_cast<int>(Timeline::MaxVolume)));
			}
		}
		break;
	case 21:
		// Каждый второй шаг сетки опаздывает на треть шага; «Quantize» возвращает как было.
		for(auto &n : result)
		{
			const int32 step = Round(n.start, snap);
			if(step / snap % 2 == 0)
				continue;
			const int32 end = n.start + n.length;
			n.start = step + snap / 3;
			n.length = std::max(end - n.start, std::min(n.length, snap / 3));
		}
		break;
	case 22:
		for(auto &n : result)
		{
			int32 next = int32_max;
			for(const auto &other : all)
				if(other.start > n.start)
					next = std::min(next, other.start);
			if(next != int32_max)
				n.length = next - n.start;
		}
		break;
	case 23:
		{
			int32 first = int32_max, last = 0;
			for(const auto &n : result)
			{
				first = std::min(first, n.start);
				last = std::max(last, n.start + n.length);
			}
			for(auto &n : result)
				n.start = first + last - n.start - n.length;
		}
		break;
	case 24:
	case 25:
		for(auto &n : result)
		{
			const auto earlier = std::count_if(m_notes.begin(), m_notes.end(), [&](const auto &o) { return o.start == n.start && (command == 24 ? o.note < n.note : o.note > n.note); });
			const int32 shift = std::min(static_cast<int32>(earlier) * Timeline::TicksPerBeat / 24, n.length - 1);
			n.start += shift;
			n.length -= shift;
		}
		break;
	case 26:
	case 27:
	case 28:
	case 29:
		{
			const bool shifts = command == 29;
			std::vector<Timeline::Note> pieces;
			for(const auto &n : result)
			{
				std::vector<int32> cuts{0};
				if(shifts)
				{
					for(const auto &c : n.commands)
						if(c.IsShift() && c.time > cuts.back() && c.time < n.length)
							cuts.push_back(c.time);
				} else if(const int32 count = command - 24; n.length >= count)
				{
					for(int32 i = 1; i < count; i++)
						cuts.push_back(static_cast<int32>(static_cast<int64>(n.length) * i / count));
				}
				if(cuts.size() < 2)
				{
					pieces.push_back(n);
					continue;
				}
				cuts.push_back(n.length);
				for(size_t i = 0; i + 1 < cuts.size(); i++)
				{
					const int32 from = cuts[i], to = cuts[i + 1];
					auto piece = n.Piece(from, to);
					if(i > 0)
						piece.slide = Timeline::Slide::None;
					if(shifts)
					{
						// Громкость и панорама куска становятся его собственными.
						for(const auto &command : piece.commands)
						{
							if(command.command == CMD_VOLUME8)
								piece.volume = static_cast<uint8>((n.volume * std::min<int>(command.param, 256) + 128) / 256);
							else if(command.command == CMD_PANNING8 && !n.pan)
								piece.pan = static_cast<int8>(std::clamp((command.param + 1) / 2 - 64, -64, 64));
						}
						piece.commands.erase(std::remove_if(piece.commands.begin(), piece.commands.end(), [](const auto &c) { return c.command == CMD_VOLUME8; }), piece.commands.end());
					}
					if(shifts && i > 0)
					{
						// Звук не прерывается: куски связаны.
						piece.slide = Timeline::Slide::Legato;
						piece.glide = 0;
					}
					pieces.push_back(std::move(piece));
				}
			}
			result = std::move(pieces);
		}
		break;
	case 34:
	case 35:
	case 36:
		if(IsDrums())
			return;
		result = Arpeggio(m_notes, snap, command - 34);
		break;
	case 30:
		for(auto &n : result)
			n.commands.erase(std::remove_if(n.commands.begin(), n.commands.end(), [](const auto &c) { return c.IsShift(); }), n.commands.end());
		break;
	case 31:
		for(auto &n : result)
			if(!IsHit(n))
				n.note = static_cast<uint8>(FitScale(n.note));
		break;
	case 32:
	case 33:
		for(const auto &n : m_notes)
		{
			if(IsDrums() || IsHit(n))
				continue;
			// Через одну ступень вверх от каждой ноты.
			int pitch = n.note;
			for(int step = 1; step <= (command == 33 ? 6 : 4); step++)
			{
				const int next = pitch < NOTE_MAX ? FitScale(pitch + 1, 1) : pitch;
				if(next <= pitch || !InScale(next))
					break;
				pitch = next;
				if(step % 2)
					continue;
				auto note = n;
				note.note = static_cast<uint8>(pitch);
				const auto same = [&](const auto &o) { return o.start == note.start && o.note == note.note; };
				if(std::none_of(all.begin(), all.end(), same) && std::none_of(result.begin(), result.end(), same))
					result.push_back(std::move(note));
			}
		}
		break;
	default:
		if(command < 100 || command >= 100 + static_cast<int>(std::size(Chords)) || IsDrums())
			return;
		for(const auto &n : m_notes)
			for(const int interval : Chords[command - 100].notes)
			{
				auto note = n;
				if(n.note + interval > NOTE_MAX)
					continue;
				note.note = static_cast<uint8>(n.note + interval);
				const auto same = [&](const auto &o) { return o.start == note.start && o.note == note.note; };
				if(std::none_of(all.begin(), all.end(), same) && std::none_of(result.begin(), result.end(), same))
					result.push_back(std::move(note));
			}
		break;
	}
	ReplaceNotes(std::move(result));
}


////////////////////////////////////////////////////////////////////////////////
// Другие дорожки из редактора

// Ноты других сегментов, звучащие вместе с открытым: место и конец — в его тиках.
// Заглушённых дорожек и сегментов не слышно — их нот нет.
void CTimelineWnd::EachGhost(double left, double right, const std::function<void(int, const Timeline::Note &, double, double)> &fn) const
{
	const auto &data = Data();
	const auto &current = data.clips[m_current];
	for(size_t i = 0; i < data.clips.size(); i++)
	{
		const auto &c = data.clips[i];
		const auto &other = data.parts[c.part];
		if(c.part == current.part || c.mute || !data.IsAudible(c.track) || !other.drums.empty() || other.notes.empty() || other.target.type != Timeline::TargetType::Notes || c.start >= current.start + current.length || c.start + c.length <= current.start)
			continue;
		const auto hits = other.StripRows();
		const double own = static_cast<double>(c.start) - current.start + current.offset, shift = own - c.offset;
		const double from = std::max(left, own), to = std::min(right, own + c.length);
		for(int64 loop = std::max(int64(0), static_cast<int64>(std::floor((from - shift) / other.length)) - 1); shift + static_cast<double>(loop) * other.length < to; loop++)
		{
			for(const auto &n : other.notes)
			{
				const double start = shift + static_cast<double>(loop) * other.length + n.start;
				if(n.start < other.length && start >= from - n.length && start >= own && start < to && !Timeline::Part::IsHit(hits, other.InstrumentOf(n)))
					fn(static_cast<int>(i), n, start, std::min(start + n.length, to));
			}
		}
	}
}


int CTimelineWnd::GhostAt(CPoint point) const
{
	if(!m_ghosts || !IsNotes() || IsDrums() || !NoteArea().PtInRect(point) || NoteAt(point) >= 0)
		return -1;
	const int row = RowAt(point.y);
	const double at = XNote(point.x);
	int found = -1;  // верхняя — последняя
	EachGhost(at, XNote(point.x + 1), [&](int clip, const Timeline::Note &n, double start, double end)
	{
		if(NOTE_MAX - n.note == row && start <= at && end > at)
			found = clip;
	});
	return found;
}


std::pair<double, double> CTimelineWnd::SongInView() const
{
	if((IsAudio() || IsPattern()) && m_viewKeptFor == m_current)
		return m_viewKept;
	const double shift = PassStart(ShownPass());
	return {shift + XNote(NoteRuler().left), shift + XNote(NoteRuler().right)};
}


// Сегменты, которые попадают на показанное в редакторе место песни, по порядку дорожек.
std::vector<int> CTimelineWnd::ClipsInView() const
{
	std::vector<int> result;
	if(!CurrentPart())
		return result;
	const auto &clips = Data().clips;
	const auto [from, to] = SongInView();
	for(size_t i = 0; i < clips.size(); i++)
		if(static_cast<int>(i) == m_current || (clips[i].start < to && static_cast<double>(clips[i].start) + clips[i].length > from))
			result.push_back(static_cast<int>(i));
	std::sort(result.begin(), result.end(), [&](int a, int b) { return std::pair(clips[a].track, clips[a].start) < std::pair(clips[b].track, clips[b].start); });
	return result;
}


// Открывает другой сегмент, не сдвигая вид: то же место песни и, если его ноты там есть, те же клавиши.
void CTimelineWnd::OpenClip(int index)
{
	if(!CurrentPart() || index < 0 || index >= static_cast<int>(Data().clips.size()) || index == m_current)
		return;
	const bool notes = IsNotes() && !IsDrums(), followed = m_followNotes;
	const int scrollY = m_noteScrollY;
	const auto view = SongInView();
	m_gliding = false;
	SelectClip(index);
	m_viewKept = view;
	m_viewKeptFor = index;
	if(!IsAudio() && !IsPattern())
	{
		const auto &clip = Data().clips[index];
		const double song = std::clamp(view.first, static_cast<double>(clip.start), static_cast<double>(clip.start) + std::max(clip.length - 1, 0));
		m_noteScrollX = std::max(0, static_cast<int>(std::lround(EditorTicks(song) / Beat * m_notePxPerBeat)));
		m_followNotes = followed;
	}
	if(notes && IsNotes() && !IsDrums())
	{
		const int fitted = std::exchange(m_noteScrollY, scrollY);
		const CRect area = NoteArea();
		const double from = XNote(area.left), to = XNote(area.right);
		const int top = RowAt(area.top), bottom = RowAt(area.bottom - 1);
		const auto &own = CurrentPart()->notes;
		if(std::none_of(own.begin(), own.end(), [&](const auto &n) { return !IsHit(n) && n.start < to && n.start + n.length > from && NOTE_MAX - n.note >= top && NOTE_MAX - n.note <= bottom; }))
			m_noteScrollY = fitted;
	}
	ClampScroll();
	UpdateTab();
	Redraw();
}


void CTimelineWnd::StepClip(int step)
{
	const auto clips = ClipsInView();
	const auto at = std::find(clips.begin(), clips.end(), m_current);
	if(at == clips.end())
		return;
	if(const auto next = (at - clips.begin()) + step; next >= 0 && next < static_cast<std::ptrdiff_t>(clips.size()))
		OpenClip(clips[next]);
}


void CTimelineWnd::TrackListMenu()
{
	const auto clips = ClipsInView();
	const auto &data = Data();
	CMenu menu;
	menu.CreatePopupMenu();
	for(size_t i = 0; i < clips.size(); i++)
	{
		const auto &clip = data.clips[clips[i]];
		const auto &part = data.parts[clip.part];
		CString text = mpt::cfmt::val(clip.track + 1) + _T("  ") + TrackName(clip.track) + _T(":  ") + (part.name.empty() ? PartName(part) : mpt::ToCString(mpt::Charset::UTF8, part.name));
		text.Replace(_T("&"), _T("&&"));
		text.Replace(_T("\t"), _T(" "));
		menu.AppendMenu(MF_STRING | (clips[i] == m_current ? MF_CHECKED : 0), i + 1, text);
	}
	const CPoint at = ScreenPos(CPoint(ToolRect(ToolTrack).left, ToolRect(ToolTrack).bottom));
	if(const size_t id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this); id > 0 && id <= clips.size())
		OpenClip(clips[id - 1]);
}


////////////////////////////////////////////////////////////////////////////////
// M и S дорожек

void CTimelineWnd::ToggleFlag(int track, TrackPart part)
{
	Change([&](Timeline::Data &data)
	{
		EnsureTracks(data, track + 1);
		bool &flag = part == TrackPart::Solo ? data.tracks[track].solo : data.tracks[track].mute;
		flag = !flag;
	});
}


// Соло только у этой дорожки; если так уже и есть — ни у какой.
void CTimelineWnd::SoloOnly(int track)
{
	Change([&](Timeline::Data &data)
	{
		EnsureTracks(data, track + 1);
		bool alone = true;
		for(size_t i = 0; i < data.tracks.size(); i++)
			alone &= data.tracks[i].solo == (static_cast<int>(i) == track);
		for(size_t i = 0; i < data.tracks.size(); i++)
			data.tracks[i].solo = !alone && static_cast<int>(i) == track;
	});
}


// Кнопку нажали и ведут по дорожкам: все получают то же, что первая. Отмена — одна.
void CTimelineWnd::GrabFlag(CPoint point, int track, TrackPart part)
{
	if(!EnsureFormat())
		return;
	const auto &tracks = Data().tracks;
	m_flag = part;
	m_flagOn = track >= static_cast<int>(tracks.size()) || !(part == TrackPart::Solo ? tracks[track].solo : tracks[track].mute);
	m_flagged.clear();
	m_flagY = point.y;
	StartDrag(Drag::TrackFlag, point);
	DragFlag(point);
}


void CTimelineWnd::DragFlag(CPoint point)
{
	const CRect tracks = Tracks();
	const int to = std::clamp(static_cast<int>(point.y), static_cast<int>(tracks.top), static_cast<int>(tracks.bottom) - 1);
	const size_t had = m_flagged.size();
	// Быстрая мышь не должна перескакивать дорожки.
	for(int y = m_flagY, step = to < y ? -1 : 1;; y += step)
	{
		if(const int track = TrackAt(y); track >= 0 && track < TrackCount())
			m_flagged.insert(track);
		if(y == to)
			break;
	}
	m_flagY = to;
	if(m_flagged.size() == had)
		return;
	Live([&](Timeline::Data &data)
	{
		for(const size_t track : m_flagged)
		{
			EnsureTracks(data, static_cast<int>(track) + 1);
			(m_flag == TrackPart::Solo ? data.tracks[track].solo : data.tracks[track].mute) = m_flagOn;
		}
	});
}


OPENMPT_NAMESPACE_END
