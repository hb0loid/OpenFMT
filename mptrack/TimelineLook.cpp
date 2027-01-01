/*
 * TimelineLook.cpp
 * ----------------
 * Purpose: Timeline window: faders, button icons, the zoom slider and hints.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TrackerSettings.h"
#include "TimelineDraw.h"
#include "Lang.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "MouseConfigDlg.h"
#include "dlg_misc.h"

#include <algorithm>
#include <cmath>

#include <atlbase.h>
#if MPT_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4458)  // declaration of 'x' hides class member
#endif
#ifdef OPENFMT_QT
#include "../shell/qt/vector.h"
#else
#include <gdiplus.h>
#endif
#if MPT_COMPILER_MSVC
#pragma warning(pop)
#endif

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;
using Slide = Timeline::Slide;

namespace
{
constexpr COLORREF Groove = RGB(18, 20, 24), Thumb = RGB(206, 212, 224), ThumbDim = RGB(92, 98, 112);
constexpr COLORREF VolumeFill = RGB(74, 128, 188), PanFill = RGB(96, 160, 150);

// 0 дБ — на трёх четвертях хода: ниже остаётся место для тихих уровней.
const double Taper = std::log(1.0 / Timeline::MaxTrackVolume) / std::log(0.75);

Gdiplus::Color Plus(COLORREF c, BYTE alpha = 255) { return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c)); }

CString Decibels(double volume)
{
	CString text;
	if(volume < 0.0005)
		return _T("-\x221E");
	const double level = std::round(200 * std::log10(volume)) / 10;
	text.Format(std::abs(level) < 0.05 ? _T("0.0") : _T("%+.1f"), level);
	return text;
}
}


////////////////////////////////////////////////////////////////////////////////
// Ползунки дорожек

double CTimelineWnd::FaderPos(double value, bool pan)
{
	return pan ? (value + 1) / 2 : std::pow(std::clamp(value / Timeline::MaxTrackVolume, 0.0, 1.0), 1 / Taper);
}


double CTimelineWnd::FaderValue(double pos, bool pan)
{
	pos = std::clamp(pos, 0.0, 1.0);
	return pan ? std::round((pos * 2 - 1) * 100) / 100 : std::round(std::pow(pos, Taper) * Timeline::MaxTrackVolume * 1000) / 1000;
}


int CTimelineWnd::FaderX(const CRect &r, double pos) const
{
	const int half = S(4);
	return r.left + half + static_cast<int>(std::lround(pos * std::max(1, static_cast<int>(r.Width()) - 2 * half)));
}


// Дорожка ползунка, заливка от нуля и сам ползунок.
void CTimelineWnd::DrawFader(CDC &dc, const CRect &r, double pos, double zero, double tick, COLORREF color, COLORREF back, bool exists, bool hot) const
{
	const int y = r.CenterPoint().y, half = S(2), x = FaderX(r, pos), from = FaderX(r, zero);
	if(tick >= 0)
	{
		const int at = FaderX(r, tick);
		dc.FillSolidRect(at, r.top + S(1), 1, r.Height() - S(2), RGB(88, 95, 110));
	}
	RoundBox(dc, CRect(r.left + S(2), y - half, r.right - S(2), y + half), Groove, back, half);
	if(exists && x != from)
		RoundBox(dc, CRect(std::min(x, from), y - half, std::max(x, from), y + half), color, back, half);
	const CRect thumb(x - S(4), r.top, x - S(4) + 2 * S(4), r.bottom);
	RoundBox(dc, thumb, !exists ? ThumbDim : hot ? White : Thumb, back, S(3));
	dc.FillSolidRect(x, thumb.top + S(3), 1, thumb.Height() - S(6), RGB(60, 66, 78));
}


void CTimelineWnd::DrawTrackFaders(CDC &dc, int track, COLORREF back)
{
	const CRect volume = TrackRect(track, TrackPart::Volume), pan = TrackRect(track, TrackPart::Pan);
	if(volume.IsRectEmpty())
		return;
	const auto &tracks = Data().tracks;
	const bool exists = track < static_cast<int>(tracks.size());
	const Timeline::Track values = exists ? tracks[track] : Timeline::Track{};
	const bool dragged = (m_drag == Drag::TrackVolume || m_drag == Drag::TrackPan) && m_dragFromTrack == track;
	const auto hot = [&](int tool, Drag drag) { return dragged ? m_drag == drag : m_drag == Drag::None && m_hover == tool && m_hoverTrack == track; };
	DrawFader(dc, volume, FaderPos(values.volume, false), 0, FaderPos(1, false), VolumeFill, back, exists, hot(ToolVolume, Drag::TrackVolume));
	DrawFader(dc, pan, FaderPos(values.pan, true), 0.5, 0.5, PanFill, back, exists, hot(ToolPan, Drag::TrackPan));
	if(exists)
		DrawName(dc, Decibels(values.volume), TrackRect(track, TrackPart::Level), hot(ToolVolume, Drag::TrackVolume) ? White : values.volume == 1.0f ? Dim : Text, DT_CENTER);
}


// Взяли за ползунок — он не прыгает; щелчок по дорожке ползунка ставит его под мышь.
void CTimelineWnd::GrabFader(CPoint point, bool pan, bool jump)
{
	const CRect r = TrackRect(m_dragFromTrack, pan ? TrackPart::Pan : TrackPart::Volume);
	const auto &tracks = Data().tracks;
	const Timeline::Track track = m_dragFromTrack < static_cast<int>(tracks.size()) ? tracks[m_dragFromTrack] : Timeline::Track{};
	m_fader = FaderPos(pan ? track.pan : track.volume, pan);
	m_faderX = point.x;
	StartDrag(pan ? Drag::TrackPan : Drag::TrackVolume, point);
	if(!jump || std::abs(FaderX(r, m_fader) - static_cast<int>(point.x)) <= S(5))
		return Redraw();
	m_fader = (point.x - r.left - S(4)) / static_cast<double>(std::max(1, static_cast<int>(r.Width()) - 2 * S(4)));
	SetFader();
}


void CTimelineWnd::DragTrackValue(CPoint point)
{
	if(point.x == m_faderX)
		return;
	const CRect r = TrackRect(m_dragFromTrack, m_drag == Drag::TrackPan ? TrackPart::Pan : TrackPart::Volume);
	// С Shift — вдесятеро точнее.
	m_fader += (point.x - m_faderX) * (Key(VK_SHIFT) ? 0.1 : 1.0) / std::max(1, static_cast<int>(r.Width()) - 2 * S(4));
	m_faderX = point.x;
	SetFader();
}


void CTimelineWnd::SetFader()
{
	const bool pan = m_drag == Drag::TrackPan;
	const CRect r = TrackRect(m_dragFromTrack, pan ? TrackPart::Pan : TrackPart::Volume);
	const double rest = FaderPos(pan ? 0 : 1, pan);
	// Ноль цепляется, если не держать Alt или Shift.
	const bool stuck = !Key(VK_MENU) && !Key(VK_SHIFT) && std::abs(m_fader - rest) * r.Width() < S(3);
	const float value = stuck ? (pan ? 0.0f : 1.0f) : static_cast<float>(FaderValue(m_fader, pan));
	Live([&](Timeline::Data &data)
	{
		EnsureTracks(data, m_dragFromTrack + 1);
		auto &track = data.tracks[m_dragFromTrack];
		(pan ? track.pan : track.volume) = value;
	});
	if(RecordsKnobs() && PlayBeat() >= 0)
	{
		const size_t track = m_dragFromTrack;
		const float volume = track < m_before.tracks.size() ? m_before.tracks[track].volume : 1.0f, side = track < m_before.tracks.size() ? m_before.tracks[track].pan : 0.0f;
		TouchKnob({pan ? Timeline::TargetType::TrackPan : Timeline::TargetType::TrackVolume, static_cast<uint16>(track)}, pan ? side : volume);
	}
}


CString CTimelineWnd::FaderText() const
{
	const auto &tracks = Data().tracks;
	if(m_dragFromTrack < 0 || m_dragFromTrack >= static_cast<int>(tracks.size()))
		return {};
	const auto &track = tracks[m_dragFromTrack];
	CString text;
	if(m_drag == Drag::TrackVolume)
	{
		text = Decibels(track.volume) + _T(" ") + Lang::Tr(_T("dB"));
		text.AppendFormat(_T("   %d%%"), static_cast<int>(std::lround(track.volume * 100)));
		return text;
	}
	const int side = static_cast<int>(std::lround(track.pan * 100));
	text.Format(side < 0 ? _T("L %d") : side > 0 ? _T("R %d") : _T("C"), std::abs(side));
	return text;
}


void CTimelineWnd::EditTrackLevel(int track)
{
	const float now = track < static_cast<int>(Data().tracks.size()) ? Data().tracks[track].volume : 1.0f;
	CInputDlg dlg(this, _T("Track volume, dB:"), -100.0, 20 * std::log10(static_cast<double>(Timeline::MaxTrackVolume)), std::round(200 * std::log10(std::max(static_cast<double>(now), 0.00001))) / 10);
	if(dlg.DoModal() != IDOK)
		return;
	const double level = dlg.resultAsDouble;
	Change([&](Timeline::Data &data)
	{
		EnsureTracks(data, track + 1);
		data.tracks[track].volume = level <= -66 ? 0.0f : static_cast<float>(std::pow(10.0, level / 20));
	});
}


// Колесо над ползунком. Несколько щелчков подряд отменяются вместе.
bool CTimelineWnd::WheelFader(CPoint point, UINT flags, short delta)
{
	int track;
	const TrackPart part = TrackHit(point, track);
	if(m_drag != Drag::None || (part != TrackPart::Volume && part != TrackPart::Level && part != TrackPart::Pan))
		return false;
	const uint64 now = ::GetTickCount64();
	// Без Ctrl ползунок, заехавший под мышь при прокрутке дорожек, её не перехватывает.
	if(!(flags & MK_CONTROL) && ((flags & MK_SHIFT) || Key(VK_MENU) || now - m_wheelScrolled < 400 || !TrackerSettings::Instance().wheelChangesValues))
		return false;
	const bool merge = m_faderWheeled && now - m_faderWheeled < 800 && !m_undo.empty();
	const double steps = delta / static_cast<double>(WHEEL_DELTA);
	const size_t undos = m_undo.size();
	Change([&](Timeline::Data &data)
	{
		EnsureTracks(data, track + 1);
		auto &t = data.tracks[track];
		if(part == TrackPart::Pan)
			t.pan = static_cast<float>(std::clamp(std::round((t.pan + steps * 0.05) * 100) / 100, -1.0, 1.0));
		else
			t.volume = static_cast<float>(std::clamp(std::pow(10.0, std::round(20 * std::log10(std::max(static_cast<double>(t.volume), 0.0005)) * 2 + steps) / 40), 0.0, static_cast<double>(Timeline::MaxTrackVolume)));
	});
	if(merge && m_undo.size() > undos && undos > 0)
		m_undo.pop_back();
	m_faderWheeled = now;
	return true;
}


////////////////////////////////////////////////////////////////////////////////
// Масштаб: ползунок под названиями дорожек

CRect CTimelineWnd::ZoomRect(int part) const
{
	CRect r = OverviewRow();
	if(r.IsRectEmpty() || Overview().left == r.left)
		return {};
	r.right = Overview().left - S(6);
	r.left += S(6);
	r.top += (r.Height() - S(18)) / 2;
	r.bottom = r.top + S(18);
	if(part < 0)
		r.right = r.left + S(20);
	else if(part > 0)
		r.left = r.right - S(20);
	else
		r.DeflateRect(S(24), S(2));
	return r;
}


std::pair<double, double> CTimelineWnd::ZoomRange() const
{
	if(Full())
		return {4.0, std::max(600.0, m_notePxPerBeat)};
	return {std::min(FarthestZoom(), m_pxPerBeat), std::max(600.0, m_pxPerBeat)};
}


// Ползунок покрывает обычные масштабы; колесом можно и ближе.
// Место, где курсор, остаётся на экране там же; если его не видно — середина.
void CTimelineWnd::SetZoom(double pos)
{
	const auto [low, high] = ZoomRange();
	const bool notes = Full();
	const double now = notes ? m_notePxPerBeat : m_pxPerBeat, zoom = low * std::pow(high / low, std::clamp(pos, 0.0, 1.0));
	const CRect area = notes ? NoteRuler() : Ruler();
	int x = area.CenterPoint().x;
	if(const int cursor = BeatX(m_cursor >= 0 ? m_cursor : m_playFrom); !notes && cursor >= area.left && cursor < area.right)
		x = cursor;
	(notes ? m_followNotes : m_follow) &= m_cursor < 0;
	ZoomTime(notes, x, std::log(zoom / now) / std::log(1.25));
}


double CTimelineWnd::ZoomPos() const
{
	const auto [low, high] = ZoomRange();
	return std::clamp(std::log((Full() ? m_notePxPerBeat : m_pxPerBeat) / low) / std::log(high / low), 0.0, 1.0);
}


bool CTimelineWnd::ClickZoom(CPoint point)
{
	for(const int part : {-1, 1})
		if(ZoomRect(part).PtInRect(point))
			return SetZoom(ZoomPos() + part * 0.05), true;
	const CRect r = ZoomRect(0);
	if(!r.PtInRect(point))
		return false;
	m_fader = ZoomPos();
	m_faderX = point.x;
	if(std::abs(FaderX(r, m_fader) - static_cast<int>(point.x)) > S(5))
		m_fader = (point.x - r.left - S(4)) / static_cast<double>(std::max(1, static_cast<int>(r.Width()) - 2 * S(4)));
	StartDrag(Drag::Zoom, point);
	SetZoom(m_fader);
	return true;
}


void CTimelineWnd::DragZoom(CPoint point)
{
	m_fader += (point.x - m_faderX) / static_cast<double>(std::max(1, static_cast<int>(ZoomRect(0).Width()) - 2 * S(4)));
	m_faderX = point.x;
	SetZoom(m_fader);
}


void CTimelineWnd::DrawZoom(CDC &dc)
{
	const CRect r = ZoomRect(0);
	if(r.IsRectEmpty())
		return;
	const bool hot = m_drag == Drag::Zoom || m_hover == ToolZoom;
	DrawFader(dc, r, ZoomPos(), 0, -1, RGB(84, 92, 110), Panel, true, hot);
	for(const int part : {-1, 1})
	{
		const CPoint c = ZoomRect(part).CenterPoint();
		const COLORREF color = hot ? Text : Dim;
		dc.FillSolidRect(c.x - S(4), c.y - S(1) / 2, 2 * S(4) + 1, S(1), color);
		if(part > 0)
			dc.FillSolidRect(c.x - S(1) / 2, c.y - S(4), S(1), 2 * S(4) + 1, color);
	}
}


////////////////////////////////////////////////////////////////////////////////
// Кнопки

bool CTimelineWnd::HasIcon(int tool)
{
	switch(tool)
	{
	case ToolPlay: case ToolStop: case ToolRecord: case ToolLoop: case ToolFull:
	case ToolFollow: case ToolRipple: case ToolInstruments: case ToolPatterns: case ToolKeys:
	case ToolSlide: case ToolPitch: case ToolNote: case ToolGhosts: case ToolDrums:
		return true;
	default:
		return false;
	}
}


void CTimelineWnd::DrawIcon(CDC &dc, const Tool &tool) const
{
	using Gdiplus::PointF, Gdiplus::Pen, Gdiplus::Brush, Gdiplus::SolidBrush;
	const COLORREF ink = !tool.enabled ? RGB(84, 90, 102) : tool.on ? White : Text;
	Gdiplus::Graphics g(dc.m_hDC);
	g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	const float u = S(16) / 16.0f, x = static_cast<float>(tool.rect.CenterPoint().x), y = static_cast<float>(tool.rect.CenterPoint().y);
	const auto at = [&](double dx, double dy) { return PointF(x + static_cast<float>(dx) * u, y + static_cast<float>(dy) * u); };
	const COLORREF own = tool.id == ToolRecord && !tool.on ? RGB(222, 90, 80) : tool.id == ToolPlay && !tool.on ? RGB(130, 210, 140) : ink;
	const Gdiplus::Color color = Plus(own), pale = Plus(own, tool.enabled ? 150 : 90);
	const SolidBrush brush(color), soft(pale);
	Pen pen(color, 1.6f * u), thin(color, 1.2f * u), faint(pale, 1.2f * u);
	for(Pen *p : {&pen, &thin, &faint})
	{
		p->SetStartCap(Gdiplus::LineCapRound);
		p->SetEndCap(Gdiplus::LineCapRound);
		p->SetLineJoin(Gdiplus::LineJoinRound);
	}
	const auto line = [&](const Pen &p, double x0, double y0, double x1, double y1) { g.DrawLine(&p, at(x0, y0), at(x1, y1)); };
	const auto box = [&](const Brush &b, double left, double top, double width, double height) { const PointF p = at(left, top); g.FillRectangle(&b, p.X, p.Y, static_cast<float>(width) * u, static_cast<float>(height) * u); };
	const auto frame = [&](const Pen &p, double left, double top, double width, double height) 
	{
		const PointF corners[]{at(left, top), at(left + width, top), at(left + width, top + height), at(left, top + height), at(left, top)};
		g.DrawLines(&p, corners, 5);
	};
	const auto dot = [&](const Brush &b, double cx, double cy, double radius) { const PointF p = at(cx - radius, cy - radius); g.FillEllipse(&b, p.X, p.Y, static_cast<float>(radius * 2) * u, static_cast<float>(radius * 2) * u); };
	const auto shape = [&](const Brush &b, std::initializer_list<PointF> points) { g.FillPolygon(&b, points.begin(), static_cast<int>(points.size())); };
	const auto curve = [&](std::initializer_list<PointF> points) { g.DrawBeziers(&pen, points.begin(), 4); };
	switch(tool.id)
	{
	case ToolPlay:
		if(tool.on)
		{
			box(brush, -5, -6, 3.5, 12);
			box(brush, 1.5, -6, 3.5, 12);
		} else
		{
			shape(brush, {at(-4, -6.5), at(7, 0), at(-4, 6.5)});
		}
		break;
	case ToolStop: box(brush, -5, -5, 10, 10); break;
	case ToolRecord: dot(brush, 0, 0, 6); break;
	case ToolLoop:
		{
			const PointF from = at(-6, -6);
			g.DrawArc(&pen, from.X, from.Y, 12 * u, 12 * u, -30.0f, 290.0f);
			shape(brush, {at(-1, -10), at(4, -6), at(-1, -2)});
		}
		break;
	case ToolFull:
		{
			// Развернуть вверх или вернуть вниз.
			const double way = tool.on ? 1 : -1;
			const PointF arrow[]{at(-5, -1.5 * way), at(0, 3 * way), at(5, -1.5 * way)};
			g.DrawLines(&pen, arrow, 3);
			line(pen, -5, 6 * way, 5, 6 * way);
		}
		break;
	case ToolFollow:
		// Курсор, который ведёт вид за собой.
		shape(brush, {at(-9, -7), at(-1, -7), at(-5, -2.5)});
		line(pen, -5, -4, -5, 7);
		line(pen, 0, 1.5, 7, 1.5);
		line(pen, 4.5, -1.5, 7.5, 1.5);
		line(pen, 4.5, 4.5, 7.5, 1.5);
		break;
	case ToolRipple:
		// Сегмент толкает следующий.
		box(brush, -9, -4, 6, 8);
		line(thin, -1, 0, 2.5, 0);
		line(thin, 0.8, -2, 2.8, 0);
		line(thin, 0.8, 2, 2.8, 0);
		frame(thin, 4.5, -3.5, 5, 7);
		break;
	case ToolInstruments:
		for(const double row : {-5.0, 0.0, 5.0})
		{
			dot(brush, -6, row, 1.6);
			line(pen, -2, row, 7, row);
		}
		break;
	case ToolPatterns:
		for(const double row : {-6.0, 1.0})
			for(const double column : {-8.0, -2.5, 3.0})
				box(row < 0 ? static_cast<const Brush &>(brush) : soft, column, row, 4.5, 5);
		break;
	case ToolKeys:
		frame(thin, -8, -5.5, 16, 11);
		for(const double key : {-4.0, 1.5})
			box(brush, key, -5.5, 2.8, 6.5);
		line(thin, -2.6, 1, -2.6, 5.5);
		line(thin, 2.9, 1, 2.9, 5.5);
		break;
	case ToolSlide:
		{
			// Две ноты и то, что между ними.
			const Slide slide = m_notes.empty() ? m_newSlide : m_notes.front().slide;
			box(brush, -9, 3, 6, 3);
			box(brush, 3, -5, 6, 3);
			if(slide == Slide::Glide)
				line(pen, -3, 3.5, 3, -2.5);
			else if(slide == Slide::Legato)
				curve({at(-6, -0.5), at(-4, -8), at(0, -9), at(5, -7.5)});
			else
				line(faint, 0, -5, 0, 6);
		}
		break;
	case ToolPitch:
		curve({at(-7, 5), at(0, 6), at(-1, -6), at(7, -5)});
		dot(brush, -7, 5, 2.4);
		dot(brush, 7, -5, 2.4);
		break;
	case ToolNote:
		// Свойства: три ползунка.
		for(const auto &[column, knob] : {std::pair{-6.0, 2.5}, {0.0, -3.0}, {6.0, 0.5}})
		{
			line(faint, column, -6.5, column, 6.5);
			box(brush, column - 2.5, knob - 1.5, 5, 3);
		}
		break;
	case ToolGhosts:
		frame(faint, -8, -6, 10, 7);
		box(brush, -3, -1.5, 11, 7);
		break;
	case ToolDrums:
		{
			const PointF top = at(-7, -5), low = at(-7, 0);
			g.DrawEllipse(&thin, top.X, top.Y, 14 * u, 5 * u);
			g.DrawArc(&thin, low.X, low.Y, 14 * u, 5 * u, 0.0f, 180.0f);
			line(thin, -7, -2.5, -7, 2.5);
			line(thin, 7, -2.5, 7, 2.5);
			line(thin, 1, -3, 7.5, -8);
		}
		break;
	}
}


void CTimelineWnd::DrawTools(CDC &dc)
{
	for(const auto &tool : m_tools)
	{
		if(tool.id == ToolTime)
			continue;
		const bool hot = tool.id == m_hover && tool.enabled && m_drag == Drag::None, icon = HasIcon(tool.id);
		const COLORREF lit = tool.id == ToolMute ? RGB(176, 74, 66) : tool.id == ToolSolo ? RGB(186, 152, 52) : ButtonOn;
		if(tool.on || hot || !icon)
			RoundBox(dc, tool.rect, tool.on ? (hot ? Mix(lit, White, 88) : lit) : hot ? ButtonHot : Button, Panel, S(4));
		if(icon)
		{
			DrawIcon(dc, tool);
			continue;
		}
		CRect text = tool.rect;
		if(tool.menu)
		{
			text.right -= S(10);
			DrawArrow(dc, CPoint(tool.rect.right - S(11), tool.rect.CenterPoint().y));
		}
		DrawName(dc, tool.text, text, tool.enabled ? Text : Dim, DT_CENTER);
	}
}


// Что открыто в редакторе: цвет, имя и стрелка — щелчок открывает список.
void CTimelineWnd::DrawEditorName(CDC &dc, const CString &name, COLORREF color, COLORREF ink)
{
	const CRect r = InstrumentButton();
	RoundBox(dc, r, Button, Panel, S(4));
	RoundBox(dc, CRect(r.left + S(6), r.CenterPoint().y - S(5), r.left + S(16), r.CenterPoint().y - S(5) + S(10)), color, Button, S(3));
	DrawName(dc, name, CRect(r.left + S(22), r.top, r.right - S(18), r.bottom), ink);
	DrawArrow(dc, CPoint(r.right - S(11), r.CenterPoint().y));
}


// Стрелка у кнопки, которая открывает список.
void CTimelineWnd::DrawArrow(CDC &dc, CPoint at) const
{
	const int size = S(3);
	for(int i = 0; i < size; i++)
		dc.FillSolidRect(at.x - (size - 1 - i), at.y - size / 2 + i, 2 * (size - 1 - i) + 1, 1, Dim);
}


////////////////////////////////////////////////////////////////////////////////
// Часы

// Часы стоят в углу над названиями дорожек, а у развёрнутого редактора — на панели.
CRect CTimelineWnd::ClockRect() const
{
	CRect r(0, Marks().top, HeaderWidth() - 1, Ruler().bottom);
	if(r.Height() < S(20))
		return {};
	r.DeflateRect(S(6), S(4));
	return r;
}


// Поверх слоя, на каждом кадре.
void CTimelineWnd::DrawTime(CDC &dc)
{
	const CRect r = ToolRect(ToolTime);
	if(r.IsRectEmpty())
		return;
	const double beat = m_cursor >= 0 ? m_cursor : m_playFrom;
	const double seconds = m_rows.empty() ? 0.0 : Timeline::BeatToTime(m_rows, beat);
	const int tenths = static_cast<int>(std::max(0.0, seconds) * 10);
	// Тот же счёт тактов, что на линейке.
	CString place = PositionText(std::floor(beat + 1e-6) * Beat), time;
	time.Format(_T("%d:%02d.%d"), tenths / 600, tenths / 10 % 60, tenths % 10);
	if(m_countShown > 0)
		place.Format(_T("- %d -"), m_countShown);
	const bool large = r.Height() >= S(28);
	if(large && (!m_clockFont.m_hObject || m_clockFontFor != S(1000)))
	{
		LOGFONT font{};
		::GetObject(CMainFrame::GetGUIFont(), sizeof(font), &font);
		font.lfHeight = MulDiv(font.lfHeight, 8, 5);
		m_clockFont.DeleteObject();
		m_clockFont.CreateFontIndirect(&font);
		m_clockFontFor = S(1000);
	}
	RoundBox(dc, r, RGB(20, 22, 26), Panel, S(4));
	auto *old = dc.SelectObject(large ? &m_clockFont : CFont::FromHandle(CMainFrame::GetGUIFont()));
	dc.SetBkMode(TRANSPARENT);
	const COLORREF color = m_recording ? RGB(240, 110, 100) : m_playing ? Accent : Text;
	const int middle = r.left + r.Width() * 2 / 5;
	DrawName(dc, place, CRect(r.left + S(4), r.top, middle, r.bottom), color, DT_CENTER);
	DrawName(dc, time, CRect(middle, r.top, r.right - S(4), r.bottom), Mix(color, RGB(20, 22, 26), 72), DT_CENTER);
	dc.SelectObject(old);
}


////////////////////////////////////////////////////////////////////////////////
// Подсказки: коротко — в строке состояния, у кнопок — рядом с мышью

CString CTimelineWnd::HintText() const
{
	for(const auto &tool : m_tools)
		if(tool.id == m_hover)
			return tool.hint;
	switch(m_hover)
	{
	case ToolRuler: return _T("Click or drag: move the cursor.  Drag the strip above: loop this part.  Right-click: menu.");
	case ToolNoteRuler: return _T("Click or drag: move the cursor.  Red line: end of the segment, drag it.  Double-click: the editor on the whole window and back.");
	case ToolMarks: return _T("Drag: loop this part.  M: marker at the cursor.  Double-click a marker: name.  Right-click: menu.");
	case ToolStrip: return _T("Drag patterns: move them, with Ctrl: copy, or drag them onto a track.  Shift+click, Ctrl+click: select several.  Double-click: open.");
	case ToolOverview: return _T("The whole song.  Drag: scroll.  Drag an edge of the frame: zoom.  Double-click: show everything.");
	case ToolZoom: return _T("Zoom");
	case ToolVolume: return _T("Track volume.  Shift: finer.  Wheel: by half a decibel.  Double-click: 0 dB, on the number: exact value.");
	case ToolPan: return _T("Track pan.  Shift: finer.  Wheel: by 5%.  Double-click: centre.");
	}
	if(int track; m_drag == Drag::None)
		if(const TrackPart part = TrackHit(m_mouse, track); part == TrackPart::Mute || part == TrackPart::Solo)
			return _T("M: mute, S: solo.  Drag up or down: several tracks.  Ctrl+click S: only this track.");
	if(const int ghost = m_drag == Drag::None ? GhostAt(m_mouse) : -1; ghost >= 0)
		return Lang::Tr(_T("Middle button: open this segment.")) + _T("  ") + TrackName(Data().clips[ghost].track);
	if(m_mouse.y >= Splitter().bottom && m_mouse.x >= EditorLeft() && CurrentPart())
	{
		if(IsPattern())
			return _T("Double-click: open in the pattern editor.  Tempo, speed and jumps come from the main pattern track.");
		if(IsAudio())
			return _T("Drag the line: volume.  Its ends: fades.  Ctrl+drag an edge of the segment: stretch.");
		if(IsGraph())
			return m_drawMode ? _T("Drag: draw.  Shift: straight line.  Right button: erase.  Ctrl+drag: select.") : _T("Click: add a point.  Middle of a line: bend.  Double-click: exact value.  Right button: erase, past the points: menu.  Drag past the line: select, Shift adds.  Ctrl+drag a point: curve handles.");
		if(PitchMode())
			return _T("Click over a note: add a point.  Drag: move.  Right button: erase, past the points: menu.  Alt: between semitones.  Drag past the line: select points, Shift adds.  Ctrl+drag: select notes.  Ctrl+drag a point: curve handles.");
		if(IsDrums())
			return _T("Click: add a hit.  Right button: erase.  Right-click a name: its instrument, pitch and place.");
		if(IsLaneBars() && (VolumeArea().PtInRect(m_mouse) || LaneBarsButton().PtInRect(m_mouse)))
			return _T("Drag: value of every note under the mouse.  Shift: straight line.  Double-click: exact value.  Right button: value of the instrument or track itself.");
		const CString text = Lang::Tr(_T("Click: add a note.  Right button: erase.  Shift+drag, Shift+click: select.  Ctrl+drag: copy.  Alt+click: chosen instrument.  Ctrl+right-click: menu."));
		return Full() ? Lang::Tr(_T("Esc: back to the tracks.")) + _T("  ") + text : text;
	}
	if(OverStrip(m_mouse))
	{
		return _T("Click: add a hit.  Right button: erase.  Right-click a name: its instrument, pitch and place.");
	}
	if(Tracks().PtInRect(m_mouse))
		return _T("Double-click a track: new segment.  Drag an instrument, a sample or an audio file onto a track.  Right-click: menu.");
	return {};
}


// Раз в кадр: показать, что пора, и убрать, что устарело.
void CTimelineWnd::UpdateHints()
{
	CPoint mouse;
	::GetCursorPos(&mouse);
	const bool here = ::WindowFromPoint(mouse) == m_hWnd;
	const CString hint = here ? HintText() : CString();
	if(hint != m_hintShown)
	{
		m_hintShown = hint;
		if(auto *main = CMainFrame::GetMainFrame())
			main->SetHelpText(hint);
	}
	const auto *tool = here && m_drag == Drag::None && m_hover ? FindTool(m_hover) : nullptr;
	const int tip = tool && !tool->hint.IsEmpty() && ::GetTickCount64() >= m_hoverSince + 500 && !Key(VK_LBUTTON) ? tool->id : 0;
	if(std::exchange(m_tip, tip) != tip)
		Invalidate(FALSE);
}


const CTimelineWnd::Tool *CTimelineWnd::FindTool(int id) const
{
	const auto it = std::find_if(m_tools.begin(), m_tools.end(), [id](const auto &tool) { return tool.id == id; });
	return it != m_tools.end() ? &*it : nullptr;
}


void CTimelineWnd::DrawTip(CDC &dc)
{
	const auto *tool = m_tip ? FindTool(m_tip) : nullptr;
	if(!tool)
		return;
	auto *old = dc.SelectObject(CMainFrame::GetGUIFont());
	dc.SetBkMode(TRANSPARENT);
	const CString text = Lang::Tr(tool->hint);
	CRect r(0, 0, S(300), 0);
	dc.DrawText(text, r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
	r.InflateRect(0, 0, S(16), S(10));
	const CRect client = Client();
	r.OffsetRect(std::clamp(static_cast<int>(tool->rect.left), S(4), std::max(S(4), static_cast<int>(client.right - r.right) - S(4))), tool->rect.bottom + S(6));
	if(r.bottom > client.bottom)
		r.OffsetRect(0, tool->rect.top - S(6) - r.bottom);
	CRect edge = r;
	edge.InflateRect(1, 1);
	Fill(dc, edge, Bar);
	Fill(dc, r, RGB(14, 15, 18));
	r.DeflateRect(S(8), S(5));
	dc.SetTextColor(Text);
	dc.DrawText(text, r, DT_WORDBREAK | DT_NOPREFIX);
	dc.SelectObject(old);
}


OPENMPT_NAMESPACE_END
