/*
 * BuiltinEffectEditor.cpp
 * -----------------------
 * Purpose: Window of OpenFMT's built-in effects: a graph of what the effect does and knobs.
 * Notes  : Knobs: drag up or down (Shift for fine steps), mouse wheel, double click resets.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"

#include "BuiltinEffectEditor.h"
#include "../HighDPISupport.h"
#include "../resource.h"
#include <atlbase.h>
#include <gdiplus.h>

OPENMPT_NAMESPACE_BEGIN

namespace
{
constexpr UINT_PTR RefreshTimer = 1;

// Окно всегда тёмное, как у отдельных эффектов в других программах.
const COLORREF ColorBack = RGB(36, 38, 42);
const COLORREF ColorGroup = RGB(45, 48, 53);
const COLORREF ColorGroupEdge = RGB(60, 64, 70);
const COLORREF ColorGraph = RGB(23, 25, 28);
const COLORREF ColorGrid = RGB(50, 54, 60);
const COLORREF ColorText = RGB(205, 209, 215);
const COLORREF ColorDim = RGB(128, 134, 143);
const COLORREF ColorAccent = RGB(255, 166, 77);
const COLORREF ColorSecond = RGB(96, 170, 255);
const COLORREF ColorKnob = RGB(62, 66, 73);
const COLORREF ColorTrack = RGB(74, 79, 87);
const COLORREF ColorMeter = RGB(240, 96, 80);

Gdiplus::Color GdiColor(COLORREF c, BYTE alpha = 255)
{
	return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

// Подпись деления: 1000 и больше — с «k».
CString GridLabel(double v)
{
	CString s;
	if(std::abs(v) >= 1000.0)
		s.Format(_T("%gk"), v / 1000.0);
	else
		s.Format(_T("%g"), v);
	return s;
}
}


BEGIN_MESSAGE_MAP(BuiltinEffectPanel, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONUP()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSEWHEEL()
	ON_WM_CAPTURECHANGED()
	ON_WM_TIMER()
	ON_WM_DESTROY()
END_MESSAGE_MAP()


bool BuiltinEffectPanel::Create(CWnd *parent)
{
	const CString className = AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(nullptr, IDC_ARROW));
	if(!CWnd::Create(className, _T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 100, 100), parent, 1))
		return false;
	HighDPISupport::CreateGUIFont(m_font, m_hWnd);
	LOGFONT lf{};
	m_font.GetLogFont(&lf);
	lf.lfWeight = FW_BOLD;
	m_boldFont.CreateFontIndirect(&lf);
	m_font.GetLogFont(&lf);
	lf.lfHeight = lf.lfHeight * 7 / 8;
	m_smallFont.CreateFontIndirect(&lf);
	Layout();
	Refresh();
	SetTimer(RefreshTimer, 40, nullptr);
	return true;
}


int BuiltinEffectPanel::Px(int v) const
{
	return HighDPISupport::ScalePixels(v, m_hWnd);
}


void BuiltinEffectPanel::Layout()
{
	const int margin = Px(12), cellW = Px(68), header = Px(20), cellH = Px(80), pad = Px(6), gap = Px(10);
	const auto groups = m_view.EditorGroups();
	int groupsWidth = 0;
	for(const auto &g : groups)
		groupsWidth += static_cast<int>(g.params.size()) * cellW + 2 * pad;
	groupsWidth += gap * static_cast<int>(groups.size() - 1);
	const int width = std::max(groupsWidth, Px(520)) + 2 * margin;
	const int graphH = Px(180);

	const int meterW = m_view.HasMeter() ? Px(30) : 0;
	auto &main = m_plots[0].rect;
	main.SetRect(margin, margin, width - margin - (meterW ? meterW + gap : 0), margin + graphH);
	m_plots[1].rect.SetRectEmpty();
	if(m_view.HasControlGraph())
	{
		const int split = main.right - main.Width() * 2 / 5;
		m_plots[1].rect.SetRect(split + gap, main.top, main.right, main.bottom);
		main.right = split;
	}
	m_meterRect.SetRect(width - margin - meterW, margin, width - margin, margin + graphH);

	const int top = main.bottom + gap;
	int x = margin + (width - 2 * margin - groupsWidth) / 2;
	m_knobs.clear();
	m_groups.clear();
	for(const auto &g : groups)
	{
		const int w = static_cast<int>(g.params.size()) * cellW + 2 * pad;
		m_groups.push_back({mpt::ToCString(mpt::Charset::ASCII, g.name), CRect(x, top, x + w, top + header + cellH + pad)});
		int cx = x + pad;
		for(PlugParamIndex p : g.params)
		{
			Knob knob{p, CRect(cx, top + header, cx + cellW, top + header + cellH), {}};
			const int d = Px(42), mid = knob.cell.CenterPoint().x, dialTop = knob.cell.top + Px(17);
			knob.dial.SetRect(mid - d / 2, dialTop, mid + d / 2, dialTop + d);
			m_knobs.push_back(knob);
			cx += cellW;
		}
		x += w + gap;
	}
	m_size = CSize(width, top + header + cellH + pad + margin);
	SetWindowPos(nullptr, 0, 0, m_size.cx, m_size.cy, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
}


void BuiltinEffectPanel::Refresh(bool force)
{
	if(!m_hWnd)
		return;
	std::vector<float> values(m_plugin.GetNumParameters());
	for(PlugParamIndex i = 0; i < values.size(); i++)
		values[i] = m_plugin.GetParameter(i);
	// График считается заново при смене ручек, а зависящий от темпа — ещё и раз в секунду.
	bool changed = false;
	if(force || values != m_values || (m_view.FollowsTempo() && ++m_ticks >= 25))
	{
		m_ticks = 0;
		EffectView::GraphData graph;
		graph.lockedXMax = m_dragPlot == 0 ? m_lockedXMax : 0;
		m_view.FillGraph(graph);
		const auto &previous = m_plots[0].graph;
		changed = force || values != m_values || graph.curves[0] != previous.curves[0] || graph.curves[1] != previous.curves[1] || graph.caption != previous.caption;
		if(changed)
		{
			m_values = std::move(values);
			m_plots[0].graph = std::move(graph);
			if(m_view.HasControlGraph())
			{
				EffectView::GraphData controls;
				m_view.FillControlGraph(controls);
				m_plots[1].graph = std::move(controls);
			}
			Invalidate(FALSE);
		}
	}
	if(m_view.HasMeter())
	{
		const float meter = std::round(m_view.Meter() * 10.0f) / 10.0f;
		if(meter != m_meter)
		{
			m_meter = meter;
			if(!changed)
				InvalidateRect(m_meterRect, FALSE);
		}
	}
}


int BuiltinEffectPanel::KnobAt(CPoint pt) const
{
	for(size_t i = 0; i < m_knobs.size(); i++)
	{
		if(m_knobs[i].cell.PtInRect(pt))
			return static_cast<int>(i);
	}
	return -1;
}


CRect BuiltinEffectPanel::PlotArea(const Plot &plot) const
{
	CRect area = plot.rect;
	if(plot.graph.style == EffectView::GraphData::Stems)
	{
		area.left += Px(24);
		area.right -= Px(10);
		area.DeflateRect(0, Px(18));
	}
	return area;
}


float BuiltinEffectPanel::GraphY(const Plot &plot, double y) const
{
	const auto &g = plot.graph;
	const CRect area = PlotArea(plot);
	const double fraction = std::clamp((y - g.yMin) / (g.yMax - g.yMin), -0.05, 1.05);
	return static_cast<float>(area.bottom - 1 - fraction * (area.Height() - 1));
}


CPoint BuiltinEffectPanel::GraphPoint(const Plot &plot, const EffectView::GraphControl &control) const
{
	const auto &g = plot.graph;
	const CRect area = PlotArea(plot);
	const double x = control.x.position;
	const double fraction = g.xLog ? std::log(x / g.xMin) / std::log(g.xMax / g.xMin) : (x - g.xMin) / (g.xMax - g.xMin);
	const int px = area.left + mpt::saturate_round<int>(fraction * (area.Width() - 1));
	const int py = mpt::saturate_round<int>(GraphY(plot, control.y.position));
	return {std::clamp<LONG>(px, plot.rect.left + Px(8), plot.rect.right - Px(8)), std::clamp<LONG>(py, plot.rect.top + Px(8), plot.rect.bottom - Px(8))};
}


int BuiltinEffectPanel::PlotAt(CPoint pt) const
{
	for(size_t i = 0; i < m_plots.size(); i++)
		if(m_plots[i].rect.PtInRect(pt))
			return static_cast<int>(i);
	return -1;
}


int BuiltinEffectPanel::GraphPointAt(const Plot &plot, CPoint pt) const
{
	int closest = -1, best = Px(11) * Px(11);
	for(size_t i = 0; i < plot.graph.controls.size(); i++)
	{
		const CSize offset = pt - GraphPoint(plot, plot.graph.controls[i]);
		const int distance = offset.cx * offset.cx + offset.cy * offset.cy;
		if(distance < best)
		{
			closest = static_cast<int>(i);
			best = distance;
		}
	}
	return closest;
}


void BuiltinEffectPanel::MoveGraphPoint(CPoint pt)
{
	// Changing a parameter rebuilds the plot. Copy the control and resolve both coordinates first.
	const Plot &plot = m_plots[m_dragPlot];
	const auto &g = plot.graph;
	if(static_cast<size_t>(m_dragPoint) >= g.controls.size())
		return;
	const auto control = g.controls[m_dragPoint];
	const CRect area = PlotArea(plot);
	const CSize delta = pt - m_dragStart;
	const double fx = m_dragStartX + delta.cx / static_cast<double>(area.Width() - 1);
	const double x = g.xLog ? g.xMin * std::pow(g.xMax / g.xMin, std::clamp(fx, 0.0, 1.0)) : g.xMin + fx * (g.xMax - g.xMin);
	const double fy = m_dragStartGraphY - delta.cy / static_cast<double>(area.Height() - 1);
	const double y = g.yMin + fy * (g.yMax - g.yMin);
	if(control.x.valueAt && pt.x != m_dragLast.x)
		SetValue(control.x.param, delta.cx ? control.x.valueAt(x) : m_dragStartXValue);
	if(control.y.valueAt && pt.y != m_dragLast.y)
		SetValue(control.y.param, delta.cy ? control.y.valueAt(y) : m_dragStartYValue);
	m_dragLast = pt;
}


void BuiltinEffectPanel::SetValue(PlugParamIndex param, float value)
{
	value = std::clamp(value, 0.0f, 1.0f);
	if(const int steps = m_view.ParamSteps(param); steps > 0)
		value = std::round(value * steps) / steps;
	if(value == m_plugin.GetParameter(param))
		return;
	m_plugin.SetParameter(param, value);
	m_plugin.AutomateParameter(param);
	Refresh();
}


CString BuiltinEffectPanel::ValueText(PlugParamIndex param)
{
	CString value = m_plugin.GetParamDisplay(param), label = m_plugin.GetParamLabel(param);
	if(value == _T("off") || label.IsEmpty())
		return value;
	if(label == _T("%") || label == _T(":1"))
		return value + label;
	if(value.Right(2) == _T(" k"))
		return value + label;  // «1.26 k» + «Hz» = «1.26 kHz»
	return value + _T(" ") + label;
}


void BuiltinEffectPanel::OnPaint()
{
	CPaintDC paintDC(this);
	CRect client;
	GetClientRect(client);
	CDC dc;
	dc.CreateCompatibleDC(&paintDC);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&paintDC, client.Width(), client.Height());
	CBitmap *oldBitmap = dc.SelectObject(&bitmap);
	CFont *oldFont = dc.SelectObject(&m_font);
	dc.SetBkMode(TRANSPARENT);
	dc.FillSolidRect(client, ColorBack);

	{
		Gdiplus::Graphics gfx(dc.m_hDC);
		gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		gfx.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

		// Рамки групп с заголовками.
		for(const auto &g : m_groups)
		{
			Gdiplus::GraphicsPath path;
			const float r = static_cast<float>(Px(6));
			const Gdiplus::RectF rc(static_cast<float>(g.frame.left), static_cast<float>(g.frame.top), static_cast<float>(g.frame.Width()), static_cast<float>(g.frame.Height()));
			path.AddArc(rc.X, rc.Y, 2 * r, 2 * r, 180, 90);
			path.AddArc(rc.GetRight() - 2 * r, rc.Y, 2 * r, 2 * r, 270, 90);
			path.AddArc(rc.GetRight() - 2 * r, rc.GetBottom() - 2 * r, 2 * r, 2 * r, 0, 90);
			path.AddArc(rc.X, rc.GetBottom() - 2 * r, 2 * r, 2 * r, 90, 90);
			path.CloseFigure();
			Gdiplus::SolidBrush brush(GdiColor(ColorGroup));
			gfx.FillPath(&brush, &path);
			Gdiplus::Pen pen(GdiColor(ColorGroupEdge), 1.0f);
			gfx.DrawPath(&pen, &path);
		}
		gfx.Flush(Gdiplus::FlushIntentionSync);
		dc.SelectObject(&m_boldFont);
		dc.SetTextColor(ColorDim);
		for(const auto &g : m_groups)
		{
			CRect rc(g.frame.left, g.frame.top + Px(3), g.frame.right, g.frame.top + Px(19));
			dc.DrawText(g.name, rc, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
		}
		dc.SelectObject(&m_font);

		DrawGraph(dc, &gfx, 0);
		if(m_view.HasControlGraph())
			DrawGraph(dc, &gfx, 1);
		dc.SelectObject(&m_font);
		for(size_t i = 0; i < m_knobs.size(); i++)
			DrawKnob(dc, &gfx, m_knobs[i], static_cast<int>(i) == m_dragKnob);
	}
	if(m_view.HasMeter())
		DrawMeter(dc);

	paintDC.BitBlt(0, 0, client.Width(), client.Height(), &dc, 0, 0, SRCCOPY);
	dc.SelectObject(oldFont);
	dc.SelectObject(oldBitmap);
}


void BuiltinEffectPanel::DrawGraph(CDC &dc, void *graphics, int plotIndex)
{
	Gdiplus::Graphics &gfx = *static_cast<Gdiplus::Graphics *>(graphics);
	const Plot &plot = m_plots[plotIndex];
	const CRect &rc = plot.rect;
	dc.FillSolidRect(rc, ColorGraph);
	const auto &g = plot.graph;
	if(g.style == EffectView::GraphData::None)
		return;

	// У столбиков отступ по краям, чтобы крайние точки не обрезались.
	const bool stems = g.style == EffectView::GraphData::Stems;
	const CRect area = PlotArea(plot);
	const float left = static_cast<float>(area.left), span = static_cast<float>(area.Width() - 1);
	const auto mapX = [&](double x)
	{
		const double fraction = g.xLog ? std::log(x / g.xMin) / std::log(g.xMax / g.xMin) : (x - g.xMin) / (g.xMax - g.xMin);
		return static_cast<float>(left + fraction * span);
	};

	// Сетка с подписями.
	dc.SelectObject(&m_smallFont);
	dc.SetTextColor(ColorDim);
	for(double x : g.xGrid)
	{
		const int px = static_cast<int>(mapX(x));
		if(px < rc.left + Px(4) || px > rc.right - Px(30))
			continue;  // на краю подпись наезжает на единицы
		dc.FillSolidRect(px, rc.top, 1, rc.Height(), ColorGrid);
		CRect text(px + Px(3), rc.bottom - Px(15), px + Px(60), rc.bottom - Px(2));
		dc.DrawText(GridLabel(x), text, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
	}
	if(!stems)
	{
		for(double y : g.yGrid)
		{
			const int py = static_cast<int>(GraphY(plot, y));
			if(py < rc.top + Px(20) || py > rc.bottom - Px(4))
				continue;
			dc.FillSolidRect(rc.left, py, rc.Width(), 1, ColorGrid);
			CRect text(rc.left + Px(4), py - Px(14), rc.left + Px(60), py);
			dc.DrawText(GridLabel(y), text, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_BOTTOM);
		}
	}
	CRect corner(rc.left + Px(4), rc.top + Px(3), rc.right - Px(6), rc.top + Px(18));
	if(stems)
	{
		dc.SetTextColor(ColorAccent);
		dc.DrawText(_T("L"), corner, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
		dc.SetTextColor(ColorSecond);
		CRect bottom(corner.left, rc.bottom - Px(32), corner.right, rc.bottom - Px(17));
		dc.DrawText(_T("R"), bottom, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
	} else if(*g.yUnit)
	{
		CRect unit(corner.left, corner.top, corner.right, corner.bottom);
		dc.DrawText(mpt::ToCString(mpt::Charset::ASCII, g.yUnit), unit, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
	}
	if(*g.xUnit)
	{
		CRect unit(rc.left, rc.bottom - Px(15), rc.right - Px(6), rc.bottom - Px(2));
		dc.DrawText(mpt::ToCString(mpt::Charset::ASCII, g.xUnit), unit, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
	}
	dc.SetTextColor(ColorText);
	dc.SelectObject(&m_font);
	dc.DrawText(g.caption, corner, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);

	gfx.SetClip(Gdiplus::Rect(rc.left, rc.top, rc.Width(), rc.Height()));
	const auto pointsOf = [&](const std::vector<float> &curve)
	{
		std::vector<Gdiplus::PointF> pts(curve.size());
		for(size_t i = 0; i < curve.size(); i++)
		{
			const double f = curve.size() > 1 ? i / (curve.size() - 1.0) : 0.0;
			pts[i] = Gdiplus::PointF(static_cast<float>(left + f * span), GraphY(plot, curve[i]));
		}
		return pts;
	};
	if(stems)
	{
		const float mid = GraphY(plot, 0);
		Gdiplus::Pen axis(GdiColor(ColorGrid), 1.0f);
		gfx.DrawLine(&axis, static_cast<float>(rc.left), mid, static_cast<float>(rc.right), mid);
		for(int c = 0; c < 2; c++)
		{
			const auto &curve = g.curves[c];
			const COLORREF color = c ? ColorSecond : ColorAccent;
			Gdiplus::Pen pen(GdiColor(color), static_cast<float>(Px(2)));
			Gdiplus::SolidBrush dot(GdiColor(color));
			const float r = static_cast<float>(Px(3));
			for(size_t i = 0; i < curve.size(); i++)
			{
				if(curve[i] < 0.002f)
					continue;
				const float x = static_cast<float>(left + (curve.size() > 1 ? i / (curve.size() - 1.0) : 0.0) * span);
				const float y = GraphY(plot, (c ? -1.0f : 1.0f) * std::min(curve[i], 1.0f));
				gfx.DrawLine(&pen, x, mid, x, y);
				gfx.FillEllipse(&dot, x - r, y - r, 2 * r, 2 * r);
			}
		}
	} else
	{
		if(g.curves[1].size() > 1)
		{
			const auto pts = pointsOf(g.curves[1]);
			Gdiplus::Pen pen(GdiColor(ColorSecond, 200), static_cast<float>(Px(2)) * 0.75f);
			gfx.DrawLines(&pen, pts.data(), static_cast<INT>(pts.size()));
		}
		if(g.curves[0].size() > 1)
		{
			const auto pts = pointsOf(g.curves[0]);
			Gdiplus::Pen pen(GdiColor(ColorAccent), static_cast<float>(Px(2)));
			pen.SetLineJoin(Gdiplus::LineJoinRound);
			gfx.DrawLines(&pen, pts.data(), static_cast<INT>(pts.size()));
		}
	}
	for(size_t i = 0; i < g.controls.size(); i++)
	{
		const auto &control = g.controls[i];
		const CPoint center = GraphPoint(plot, control);
		const bool selected = m_dragPlot == plotIndex && m_dragPoint == static_cast<int>(i);
		const bool singleAxis = !control.x.valueAt || !control.y.valueAt;
		const int radius = Px(selected ? 7 : 6);
		const Gdiplus::Rect marker(center.x - radius, center.y - radius, radius * 2, radius * 2);
		const COLORREF color = selected ? ColorText : (singleAxis ? ColorSecond : ColorAccent);
		Gdiplus::SolidBrush fill(GdiColor(control.enabled ? color : ColorGraph));
		Gdiplus::Pen outline(GdiColor(color), static_cast<float>(Px(2)));
		if(singleAxis)
		{
			gfx.FillRectangle(&fill, marker);
			gfx.DrawRectangle(&outline, marker);
		} else
		{
			gfx.FillEllipse(&fill, marker);
			gfx.DrawEllipse(&outline, marker);
		}
	}
	gfx.ResetClip();
	gfx.Flush(Gdiplus::FlushIntentionSync);

	dc.SelectObject(&m_smallFont);
	dc.SetTextColor(ColorText);
	for(const auto &control : g.controls)
	{
		if(!*control.label)
			continue;
		const CPoint point = GraphPoint(plot, control);
		const CString label = mpt::ToCString(mpt::Charset::ASCII, control.label);
		const CSize size = dc.GetTextExtent(label);
		const int x = point.x + Px(10) + size.cx < rc.right ? point.x + Px(10) : point.x - Px(10) - size.cx;
		CRect text(x, point.y - size.cy / 2, x + size.cx, point.y - size.cy / 2 + size.cy);
		dc.DrawText(label, text, DT_SINGLELINE | DT_NOPREFIX);
	}
}


void BuiltinEffectPanel::DrawMeter(CDC &dc)
{
	// Ослабление компрессора: полоса растёт сверху вниз, шкала до -24 дБ.
	const CRect &rc = m_meterRect;
	dc.FillSolidRect(rc, ColorGraph);
	const CRect bar(rc.left + Px(8), rc.top + Px(20), rc.right - Px(8), rc.bottom - Px(20));
	dc.FillSolidRect(bar, ColorKnob);
	const int fill = static_cast<int>(std::clamp(-m_meter / 24.0f, 0.0f, 1.0f) * bar.Height());
	if(fill > 0)
		dc.FillSolidRect(bar.left, bar.top, bar.Width(), fill, ColorMeter);
	dc.SelectObject(&m_smallFont);
	dc.SetTextColor(ColorDim);
	for(int db : {6, 12, 18})
	{
		const int y = bar.top + bar.Height() * db / 24;
		dc.FillSolidRect(bar.left - Px(3), y, Px(3), 1, ColorDim);
	}
	CRect title(rc.left, rc.top + Px(3), rc.right, rc.top + Px(18));
	dc.DrawText(_T("GR"), title, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
	CString value;
	value.Format(_T("%.1f"), m_meter);
	dc.SetTextColor(ColorText);
	CRect text(rc.left, rc.bottom - Px(18), rc.right, rc.bottom - Px(3));
	dc.DrawText(value, text, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
	dc.SelectObject(&m_font);
}


void BuiltinEffectPanel::DrawKnob(CDC &dc, void *graphics, const Knob &knob, bool active)
{
	Gdiplus::Graphics &gfx = *static_cast<Gdiplus::Graphics *>(graphics);
	const float value = knob.param < m_values.size() ? m_values[knob.param] : 0.0f;

	dc.SetTextColor(ColorText);
	CRect name(knob.cell.left, knob.cell.top, knob.cell.right, knob.dial.top - Px(1));
	const char *shortName = m_view.ParamName(knob.param);
	dc.DrawText(shortName ? mpt::ToCString(mpt::Charset::ASCII, shortName) : m_plugin.GetParamName(knob.param), name, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
	dc.SetTextColor(active ? ColorAccent : ColorDim);
	CRect valueRect(knob.cell.left, knob.dial.bottom + Px(2), knob.cell.right, knob.dial.bottom + Px(18));
	dc.DrawText(ValueText(knob.param), valueRect, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

	// Дуга на 270 градусов: от 135 (низ слева) по часовой до 45 (низ справа).
	const float stroke = static_cast<float>(Px(4));
	const Gdiplus::RectF arc(knob.dial.left + stroke / 2, knob.dial.top + stroke / 2, knob.dial.Width() - stroke, knob.dial.Height() - stroke);
	Gdiplus::Pen track(GdiColor(ColorTrack), stroke);
	track.SetStartCap(Gdiplus::LineCapRound);
	track.SetEndCap(Gdiplus::LineCapRound);
	gfx.DrawArc(&track, arc, 135.0f, 270.0f);
	const float from = m_view.IsBipolar(knob.param) ? 0.5f : 0.0f;
	if(std::abs(value - from) > 0.002f)
	{
		Gdiplus::Pen pen(GdiColor(ColorAccent), stroke);
		pen.SetStartCap(Gdiplus::LineCapRound);
		pen.SetEndCap(Gdiplus::LineCapRound);
		gfx.DrawArc(&pen, arc, 135.0f + 270.0f * std::min(from, value), 270.0f * std::abs(value - from));
	}

	const float cx = knob.dial.left + knob.dial.Width() / 2.0f, cy = knob.dial.top + knob.dial.Height() / 2.0f;
	const float body = knob.dial.Width() / 2.0f - stroke * 2.0f;
	Gdiplus::SolidBrush brush(GdiColor(active ? ColorTrack : ColorKnob));
	gfx.FillEllipse(&brush, cx - body, cy - body, 2 * body, 2 * body);
	const double angle = (135.0 + 270.0 * value) * 3.14159265358979323846 / 180.0;
	Gdiplus::Pen pointer(GdiColor(ColorText), static_cast<float>(Px(2)));
	pointer.SetStartCap(Gdiplus::LineCapRound);
	pointer.SetEndCap(Gdiplus::LineCapRound);
	gfx.DrawLine(&pointer, cx + static_cast<float>(std::cos(angle)) * body * 0.3f, cy + static_cast<float>(std::sin(angle)) * body * 0.3f,
		cx + static_cast<float>(std::cos(angle)) * body * 0.9f, cy + static_cast<float>(std::sin(angle)) * body * 0.9f);
	gfx.Flush(Gdiplus::FlushIntentionSync);
}


void BuiltinEffectPanel::OnLButtonDown(UINT, CPoint pt)
{
	SetFocus();
	m_dragKnob = KnobAt(pt);
	const int plotIndex = PlotAt(pt);
	m_dragPoint = plotIndex >= 0 ? GraphPointAt(m_plots[plotIndex], pt) : -1;
	if(m_dragPoint >= 0)
	{
		m_dragPlot = plotIndex;
		const auto &g = m_plots[m_dragPlot].graph;
		const auto &control = g.controls[m_dragPoint];
		m_lockedXMax = g.xMax;
		m_dragStart = m_dragLast = pt;
		const double x = std::clamp(control.x.position, g.xMin, g.xMax);
		m_dragStartX = g.xLog ? std::log(x / g.xMin) / std::log(g.xMax / g.xMin) : (x - g.xMin) / (g.xMax - g.xMin);
		m_dragStartGraphY = (control.y.position - g.yMin) / (g.yMax - g.yMin);
		m_dragStartXValue = control.x.valueAt ? m_values[control.x.param] : 0;
		m_dragStartYValue = control.y.valueAt ? m_values[control.y.param] : 0;
	} else if(m_dragKnob >= 0)
	{
		m_dragStartY = pt.y;
		m_dragStartValue = m_plugin.GetParameter(m_knobs[m_dragKnob].param);
	} else
	{
		return;
	}
	SetCapture();
	Invalidate(FALSE);
}


void BuiltinEffectPanel::OnMouseMove(UINT flags, CPoint pt)
{
	if(m_dragPoint >= 0 && GetCapture() == this)
	{
		::SetCursor(::LoadCursor(nullptr, IDC_SIZEALL));
		MoveGraphPoint(pt);
		return;
	}
	if(m_dragKnob < 0 || GetCapture() != this)
	{
		if(const int plot = PlotAt(pt); plot >= 0 && GraphPointAt(m_plots[plot], pt) >= 0)
			::SetCursor(::LoadCursor(nullptr, IDC_SIZEALL));
		return;
	}
	// 200 точек на весь ход, с Shift — в десять раз точнее.
	const float range = static_cast<float>(Px(200)) * ((flags & MK_SHIFT) ? 10.0f : 1.0f);
	SetValue(m_knobs[m_dragKnob].param, m_dragStartValue + (m_dragStartY - pt.y) / range);
}


void BuiltinEffectPanel::OnLButtonUp(UINT, CPoint)
{
	if(GetCapture() == this)
		ReleaseCapture();
}


void BuiltinEffectPanel::OnCaptureChanged(CWnd *wnd)
{
	CWnd::OnCaptureChanged(wnd);
	if(m_dragKnob >= 0 || m_dragPoint >= 0)
	{
		const bool wasGraphDrag = m_dragPoint >= 0;
		m_dragKnob = m_dragPoint = m_dragPlot = -1;
		m_lockedXMax = 0;
		if(wasGraphDrag)
			Refresh(true);
		Invalidate(FALSE);
	}
}


void BuiltinEffectPanel::OnLButtonDblClk(UINT, CPoint pt)
{
	if(const int knob = KnobAt(pt); knob >= 0)
		SetValue(m_knobs[knob].param, m_view.DefaultValue(m_knobs[knob].param));
	else if(const int plot = PlotAt(pt); plot >= 0)
	{
		if(const int point = GraphPointAt(m_plots[plot], pt); point >= 0)
		{
			const auto control = m_plots[plot].graph.controls[point];
			for(PlugParamIndex param : {control.x.param, control.y.param, control.wheel})
				if(param < m_values.size())
					SetValue(param, m_view.DefaultValue(param));
		}
	}
}


BOOL BuiltinEffectPanel::OnMouseWheel(UINT flags, short delta, CPoint pt)
{
	ScreenToClient(&pt);
	const int knob = KnobAt(pt);
	PlugParamIndex param = EffectView::NoParameter;
	if(knob >= 0)
		param = m_knobs[knob].param;
	else if(const int plot = PlotAt(pt); plot >= 0)
	{
		if(const int point = GraphPointAt(m_plots[plot], pt); point >= 0)
			param = m_plots[plot].graph.controls[point].wheel;
	}
	if(param >= m_values.size())
		return FALSE;
	const int steps = m_view.ParamSteps(param);
	const float step = steps > 0 ? 1.0f / steps : ((flags & MK_SHIFT) ? 0.002f : 0.02f);
	SetValue(param, m_plugin.GetParameter(param) + step * delta / WHEEL_DELTA);
	return TRUE;
}


void BuiltinEffectPanel::OnTimer(UINT_PTR id)
{
	if(id == RefreshTimer)
		Refresh();
	else
		CWnd::OnTimer(id);
}


void BuiltinEffectPanel::OnDestroy()
{
	KillTimer(RefreshTimer);
	CWnd::OnDestroy();
}


//////////////////////////////////////////////////////////////////////////
// Окно

BuiltinEffectEditor::BuiltinEffectEditor(IMixPlugin &plugin, EffectView &view, std::unique_ptr<EffectView> ownedView)
	: CAbstractVstEditor(plugin)
	, m_ownedView(std::move(ownedView))
	, m_panel(plugin, view)
{
}


bool BuiltinEffectEditor::OpenEditor(CWnd *parent)
{
	Create(IDD_PLUGINEDITOR, parent);
	m_panel.Create(this);
	const CSize size = m_panel.ContentSize();
	SetSize(size.cx, size.cy);
	return CAbstractVstEditor::OpenEditor(parent);
}


bool BuiltinEffectEditor::SetSize(int contentWidth, int contentHeight)
{
	if(contentWidth < 0 || contentHeight < 0 || !m_hWnd)
		return false;
	CRect rcWnd, rcClient;
	GetWindowRect(&rcWnd);
	GetClientRect(&rcClient);
	WindowSizeAdjuster adjuster(*this);
	SetWindowPos(nullptr, 0, 0, rcWnd.Width() - rcClient.Width() + contentWidth, rcWnd.Height() - rcClient.Height() + contentHeight, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
	return true;
}


void BuiltinEffectEditor::UpdateParamDisplays()
{
	CAbstractVstEditor::UpdateParamDisplays();
	m_panel.Refresh();
}


void BuiltinEffectEditor::UpdateParam(int32 param)
{
	CAbstractVstEditor::UpdateParam(param);
	m_panel.Refresh();
}

OPENMPT_NAMESPACE_END
