/*
 * OPLInstrDlg.cpp
 * ---------------
 * Purpose: Editor for OPL-based synth instruments
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include <random>
#include "OPLInstrDlg.h"
#include "Mainfrm.h"
#include "resource.h"
#include "UpdateHints.h"
#include "WindowMessages.h"
#include "../soundlib/OPL.h"
#include "../soundlib/FMVoice.h"
#include "../soundlib/Sndfile.h"

// GDI+
#include <atlbase.h>
#if MPT_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4458)  // declaration of 'x' hides class member
#endif
#include <gdiplus.h>
#if MPT_COMPILER_MSVC
#pragma warning(pop)
#endif

OPENMPT_NAMESPACE_BEGIN

namespace
{
// Положение операторов (столбец, ряд) и связи «кто кого модулирует».
struct Pos { double col, row; };
struct Algo { Pos pos[4]; uint8 edges[4][2]; int numEdges; int cols; double rows; };
constexpr Algo algos[8] =
{
	{{{0, 0}, {1, 0}, {2, 0}, {3, 0}}, {{0, 1}, {1, 2}, {2, 3}}, 3, 4, 1},
	{{{0, 0}, {0, 1}, {1, 0.5}, {2, 0.5}}, {{0, 2}, {1, 2}, {2, 3}}, 3, 3, 2},
	{{{1, 0}, {0, 1}, {1, 1}, {2, 0.5}}, {{0, 3}, {1, 2}, {2, 3}}, 3, 3, 2},
	{{{0, 0}, {1, 0}, {1, 1}, {2, 0.5}}, {{0, 1}, {1, 3}, {2, 3}}, 3, 3, 2},
	{{{0, 0}, {1, 0}, {0, 1}, {1, 1}}, {{0, 1}, {2, 3}}, 2, 2, 2},
	{{{0, 1}, {1, 0}, {1, 1}, {1, 2}}, {{0, 1}, {0, 2}, {0, 3}}, 3, 2, 3},
	{{{0, 0}, {1, 0}, {1, 1}, {1, 2}}, {{0, 1}}, 1, 2, 3},
	{{{0, 0}, {1, 0}, {2, 0}, {3, 0}}, {}, 0, 4, 1},
};
constexpr uint8 carriersYM[8] = {0x08, 0x08, 0x08, 0x08, 0x0A, 0x0E, 0x0E, 0x0F};
// OPL: 0 — модулятор -> несущая, 1 — сложение (оба звучат).
constexpr Algo oplAlgos[2] =
{
	{{{0, 0}, {1, 0}, {0, 0}, {0, 0}}, {{0, 1}}, 1, 2, 1},
	{{{0, 0}, {0, 1}, {0, 0}, {0, 0}}, {}, 0, 1, 2},
};
constexpr uint8 carriersOPL[2] = {0x02, 0x03};
// OPL3, четыре оператора: номер — биты соединения двух половин голоса.
constexpr Algo opl4Algos[4] =
{
	{{{0, 0}, {1, 0}, {2, 0}, {3, 0}}, {{0, 1}, {1, 2}, {2, 3}}, 3, 4, 1},
	{{{0, 0}, {0, 1}, {1, 1}, {2, 1}}, {{1, 2}, {2, 3}}, 2, 3, 2},
	{{{0, 0}, {1, 0}, {0, 1}, {1, 1}}, {{0, 1}, {2, 3}}, 2, 2, 2},
	{{{0, 0}, {0, 1}, {1, 1}, {0, 2}}, {{1, 2}}, 1, 2, 3},
};
constexpr uint8 carriersOPL4[4] = {0x08, 0x09, 0x0A, 0x0D};

Gdiplus::Color GdipColor(COLORREF c, int alpha = 255)
{
	return Gdiplus::Color(static_cast<BYTE>(alpha), GetRValue(c), GetGValue(c), GetBValue(c));
}

// Цвет выделения; в тёмной теме он темнее, чем нужно тонкой линии.
COLORREF AccentColor()
{
	const COLORREF c = ::GetSysColor(COLOR_HIGHLIGHT), back = ::GetSysColor(COLOR_WINDOW);
	if(GetRValue(back) + GetGValue(back) + GetBValue(back) >= 384)
		return c;
	const int red = GetRValue(c), green = GetGValue(c), blue = GetBValue(c), top = std::max({red, green, blue, 1});
	return top < 220 ? RGB(red * 220 / top, green * 220 / top, blue * 220 / top) : c;
}

// Формы волны OPL3 (фаза 0..1).
double OPLWaveValue(int wave, double phase)
{
	const double sine = std::sin(phase * 2.0 * 3.14159265358979), doubled = std::sin(phase * 4.0 * 3.14159265358979);
	switch(wave)
	{
	case 1: return std::max(sine, 0.0);
	case 2: return std::abs(sine);
	case 3: return std::fmod(phase, 0.5) < 0.25 ? std::abs(sine) : 0.0;
	case 4: return phase < 0.5 ? doubled : 0.0;
	case 5: return phase < 0.5 ? std::abs(doubled) : 0.0;
	case 6: return phase < 0.5 ? 1.0 : -1.0;
	case 7: return phase < 0.5 ? std::exp2(-phase * 32.0) : -std::exp2(-(1.0 - phase) * 32.0);
	default: return sine;
	}
}

void DrawOPLWave(Gdiplus::Graphics &g, int wave, float x, float y, float width, float height, COLORREF color, float lineWidth)
{
	std::array<Gdiplus::PointF, 65> pts;
	for(int i = 0; i <= 64; i++)
		pts[i] = Gdiplus::PointF(x + width * i / 64.0f, y - static_cast<float>(OPLWaveValue(wave, std::min(i / 64.0, 0.9999))) * height);
	Gdiplus::Pen pen(GdipColor(color), lineWidth);
	pen.SetLineJoin(Gdiplus::LineJoinRound);
	g.DrawLines(&pen, pts.data(), static_cast<INT>(pts.size()));
}

int GUITextHeight(CDC &dc)
{
	auto *oldFont = dc.SelectObject(CMainFrame::GetGUIFont());
	const int height = dc.GetTextExtent(_T("Ag")).cy;
	dc.SelectObject(oldFont);
	return height;
}

constexpr const TCHAR *OPLWaveNames[8] =
{
	_T("Sine"), _T("Half Sine"), _T("Absolute Sine"), _T("Pulse Sine"),
	_T("Sine (Even Periods)"), _T("Absolute Sine (Even Periods)"), _T("Square"), _T("Derived Square")
};
}  // namespace


BEGIN_MESSAGE_MAP(FMAlgorithmView, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_MOUSEMOVE()
	ON_WM_LBUTTONUP()
	ON_WM_CAPTURECHANGED()
	ON_WM_SETCURSOR()
END_MESSAGE_MAP()


void FMAlgorithmView::Create(CWnd *parent, UINT id)
{
	CWnd::Create(AfxRegisterWndClass(0, ::LoadCursor(nullptr, IDC_ARROW)), _T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 10, 10), parent, id);
}


void FMAlgorithmView::SetOPL(bool additive, int feedback)
{
	const int algorithm = additive ? 1 : 0;
	feedback &= 7;
	if(m_opl && !m_fourOp && algorithm == m_algorithm && feedback == m_feedback)
		return;
	m_opl = true;
	m_fourOp = false;
	m_algorithm = algorithm;
	m_feedback = feedback;
	if(m_hWnd)
		Invalidate(FALSE);
}


void FMAlgorithmView::SetOPL4(int connections, int feedback)
{
	connections &= 3;
	feedback &= 7;
	if(m_fourOp && connections == m_algorithm && feedback == m_feedback)
		return;
	m_opl = m_fourOp = true;
	m_algorithm = connections;
	m_feedback = feedback;
	if(m_hWnd)
		Invalidate(FALSE);
}


uint8 FMAlgorithmView::OPL4Carriers(int connections)
{
	return carriersOPL4[connections & 3];
}


void FMAlgorithmView::SetAlgorithm(int algorithm, int feedback)
{
	algorithm &= 7;
	feedback &= 7;
	if(!m_opl && algorithm == m_algorithm && feedback == m_feedback && m_hWnd)
		return;
	m_opl = false;
	m_algorithm = algorithm;
	m_feedback = feedback;
	if(m_hWnd)
		Invalidate(FALSE);
}


void FMAlgorithmView::SetSelection(int op, const std::array<uint8, 4> &waves)
{
	if(op == m_selected && waves == m_waves)
		return;
	m_selected = op;
	m_waves = waves;
	if(m_hWnd)
		Invalidate(FALSE);
}


// Большая схема: слева операторы со стрелками, справа — картинки всех
// возможных соединений. Нижняя строка — подсказка.
struct FMAlgorithmView::Geometry
{
	int textHeight = 13, numOps = 0, options = 0;
	const Algo *algo = nullptr;
	uint8 carriers = 0;
	double nodeW = 0, nodeH = 0;
	Gdiplus::PointF node[4];  // середины
	Gdiplus::RectF out;
	CRect option[4];
};


FMAlgorithmView::Geometry FMAlgorithmView::GetGeometry() const
{
	Geometry g;
	CRect rect;
	GetClientRect(rect);
	{
		CClientDC dc(const_cast<FMAlgorithmView *>(this));
		g.textHeight = GUITextHeight(dc);
	}
	g.numOps = m_fourOp ? 4 : 2;
	g.options = m_fourOp ? 4 : 2;
	g.algo = m_fourOp ? &opl4Algos[m_algorithm & 3] : &oplAlgos[m_algorithm & 1];
	g.carriers = m_fourOp ? carriersOPL4[m_algorithm & 3] : carriersOPL[m_algorithm & 1];

	const int margin = g.textHeight / 2, gap = 4;
	const int bottom = rect.Height() - g.textHeight - margin;
	const int cellW = std::clamp(rect.Width() / 10, g.textHeight * 4, g.textHeight * 8), cellH = std::min((bottom - margin - gap) / 2, g.textHeight * 5);
	const int columns = (g.options + 1) / 2;
	const int optionsLeft = rect.Width() - margin - columns * cellW - (columns - 1) * gap;
	const int optionsTop = margin + (bottom - margin - cellH * 2 - gap) / 2;
	for(int i = 0; i < g.options; i++)
		g.option[i] = CRect(CPoint(optionsLeft + (i / 2) * (cellW + gap), optionsTop + (i % 2) * (cellH + gap)), CSize(cellW, cellH));

	// Шаги одинаковы для всех схем, чтобы операторы не меняли размер при выборе другой.
	const double outW = g.textHeight * 3.0, left = margin, right = optionsLeft - g.textHeight * 2.0;
	const double rows = std::max(g.algo->rows, 1.0), maxRows = m_fourOp ? 3 : 2, maxCols = m_fourOp ? 4 : 2;
	const double colStep = std::min((right - left - outW) / maxCols, g.textHeight * 9.0);
	const double loop = g.textHeight * 1.2;  // место для петли обратной связи
	const double rowStep = std::min((bottom - margin - loop) / maxRows, g.textHeight * 4.0);
	g.nodeW = std::min(colStep * 0.62, g.textHeight * 6.0);
	g.nodeH = std::min(rowStep * 0.7, g.textHeight * 2.4);
	const double total = colStep * maxCols + outW;
	const double x0 = left + std::max(0.0, (right - left - total) / 2.0), midY = margin + loop + (bottom - margin - loop) / 2.0;
	const double shift = maxCols - g.algo->cols;  // схема прижата к выходу
	for(int op = 0; op < g.numOps; op++)
	{
		g.node[op].X = static_cast<float>(x0 + (g.algo->pos[op].col + shift) * colStep + g.nodeW / 2);
		g.node[op].Y = static_cast<float>(midY + (g.algo->pos[op].row - (rows - 1) / 2.0) * rowStep);
	}
	g.out = Gdiplus::RectF(static_cast<float>(x0 + maxCols * colStep), static_cast<float>(midY - g.textHeight), static_cast<float>(outW), g.textHeight * 2.0f);
	return g;
}


int FMAlgorithmView::NodeAt(const Geometry &g, CPoint point) const
{
	for(int op = 0; op < g.numOps; op++)
	{
		if(std::abs(point.x - g.node[op].X) <= g.nodeW / 2 && std::abs(point.y - g.node[op].Y) <= g.nodeH / 2)
			return op;
	}
	return -1;
}


// Соединение, в котором есть связь from -> to (to < 0 — на выход) и которое меньше
// всего отличается от нынешнего. Чип умеет не все соединения: тогда -1.
int FMAlgorithmView::FindConnection(int from, int to) const
{
	const auto links = [&](int index)
	{
		const Algo &a = m_fourOp ? opl4Algos[index] : oplAlgos[index];
		uint32 mask = static_cast<uint32>(m_fourOp ? carriersOPL4[index] : carriersOPL[index]) << 16;
		for(int e = 0; e < a.numEdges; e++)
			mask |= 1u << (a.edges[e][0] * 4 + a.edges[e][1]);
		return mask;
	};
	const uint32 wanted = to < 0 ? (1u << (16 + from)) : (1u << (from * 4 + to));
	const uint32 current = links(m_algorithm);
	int best = -1, bestDistance = INT_MAX;
	for(int i = 0; i < (m_fourOp ? 4 : 2); i++)
	{
		if(!(links(i) & wanted))
			continue;
		int distance = 0;
		for(uint32 diff = links(i) ^ current; diff; diff &= diff - 1)
			distance++;
		if(distance < bestDistance)
		{
			bestDistance = distance;
			best = i;
		}
	}
	return best;
}


void FMAlgorithmView::OnLButtonDown(UINT, CPoint point)
{
	if(!m_selectOperator)
		return;
	const Geometry g = GetGeometry();
	m_dragFrom = NodeAt(g, point);
	if(m_dragFrom >= 0)
	{
		m_dragPoint = point;
		m_dragging = false;
		SetCapture();
		return;
	}
	for(int i = 0; i < g.options; i++)
	{
		if(g.option[i].PtInRect(point) && i != m_algorithm && m_connect)
		{
			m_connect(i);
			return;
		}
	}
}


void FMAlgorithmView::OnMouseMove(UINT, CPoint point)
{
	if(m_dragFrom < 0)
		return;
	m_dragPoint = point;
	if(NodeAt(GetGeometry(), point) != m_dragFrom)
		m_dragging = true;
	if(m_dragging)
		Invalidate(FALSE);
}


void FMAlgorithmView::OnLButtonUp(UINT, CPoint point)
{
	if(m_dragFrom < 0)
		return;
	const int from = m_dragFrom;
	const bool dragging = m_dragging;
	ReleaseCapture();
	if(!dragging)
	{
		m_selectOperator(from);
		return;
	}
	const Geometry g = GetGeometry();
	const int to = NodeAt(g, point);
	const bool toOut = point.x >= g.out.X && point.x < g.option[0].left - g.textHeight / 2;
	if((to >= 0 && to != from) || toOut)
	{
		const int connection = FindConnection(from, to);
		if(connection >= 0 && connection != m_algorithm && m_connect)
			m_connect(connection);
	}
}


void FMAlgorithmView::OnCaptureChanged(CWnd *)
{
	m_dragFrom = -1;
	m_dragging = false;
	Invalidate(FALSE);
}


BOOL FMAlgorithmView::OnSetCursor(CWnd *wnd, UINT hitTest, UINT message)
{
	if(m_selectOperator)
	{
		CPoint point;
		::GetCursorPos(&point);
		ScreenToClient(&point);
		const Geometry g = GetGeometry();
		bool hand = m_dragFrom >= 0 || NodeAt(g, point) >= 0;
		for(int i = 0; i < g.options; i++)
			hand |= g.option[i].PtInRect(point) != FALSE;
		if(hand)
		{
			::SetCursor(::LoadCursor(nullptr, IDC_HAND));
			return TRUE;
		}
	}
	return CWnd::OnSetCursor(wnd, hitTest, message);
}


void FMAlgorithmView::PaintInteractive(CDC &dc)
{
	CRect rect;
	GetClientRect(rect);
	CDC mem;
	mem.CreateCompatibleDC(&dc);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&dc, rect.Width(), rect.Height());
	CBitmap *oldBitmap = mem.SelectObject(&bitmap);
	const COLORREF back = ::GetSysColor(COLOR_WINDOW), text = ::GetSysColor(COLOR_WINDOWTEXT), dim = ::GetSysColor(COLOR_GRAYTEXT),
		frame = ::GetSysColor(COLOR_BTNSHADOW), accent = AccentColor();
	mem.FillSolidRect(rect, back);
	const Geometry geo = GetGeometry();
	const float unit = static_cast<float>(std::max(geo.textHeight / 11.0, 1.0));
	{
		Gdiplus::Graphics g(mem.m_hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
		Gdiplus::Pen accentPen(GdipColor(accent), unit * 1.5f), arrowPen(GdipColor(dim), unit * 1.5f);
		Gdiplus::AdjustableArrowCap cap(4.0f, 4.0f);
		arrowPen.SetCustomEndCap(&cap);
		const float halfW = static_cast<float>(geo.nodeW / 2), halfH = static_cast<float>(geo.nodeH / 2);
		const float outY = geo.out.Y + geo.out.Height / 2;
		// Слышные операторы — к выходу.
		for(int op = 0; op < geo.numOps; op++)
		{
			if(!((geo.carriers >> op) & 1))
				continue;
			const float x = geo.node[op].X + halfW, bend = (geo.out.X - x) / 2;
			g.DrawBezier(&accentPen, x, geo.node[op].Y, x + bend, geo.node[op].Y, geo.out.X - bend, outY, geo.out.X, outY);
		}
		for(int e = 0; e < geo.algo->numEdges; e++)
		{
			const auto &from = geo.node[geo.algo->edges[e][0]], &to = geo.node[geo.algo->edges[e][1]];
			g.DrawLine(&arrowPen, from.X + halfW, from.Y, to.X - halfW - unit, to.Y);
		}
		if(m_feedback)
		{
			const float x = geo.node[0].X, y = geo.node[0].Y - halfH, w = halfW * 0.5f, h = geo.textHeight * 1.0f, head = unit * 3.5f;
			// Наконечник отдельно: у пера он длиннее такого короткого отрезка и заваливается.
			const float tip = y - unit * 1.5f;
			const Gdiplus::PointF loop[4] = {{x + w, y}, {x + w, y - h}, {x - w, y - h}, {x - w, tip - head}};
			Gdiplus::Pen loopPen(GdipColor(dim), unit * 1.5f);
			loopPen.SetLineJoin(Gdiplus::LineJoinRound);
			g.DrawLines(&loopPen, loop, 4);
			const Gdiplus::PointF arrow[3] = {{x - w, tip}, {x - w - head, tip - head * 1.4f}, {x - w + head, tip - head * 1.4f}};
			Gdiplus::SolidBrush arrowBrush(GdipColor(dim));
			g.FillPolygon(&arrowBrush, arrow, 3);
		}
		Gdiplus::SolidBrush backBrush(GdipColor(back)), accentFill(GdipColor(accent, 50)), plainFill(GdipColor(text, 14));
		for(int op = 0; op < geo.numOps; op++)
		{
			const bool heard = (geo.carriers >> op) & 1, selected = op == m_selected;
			const Gdiplus::RectF box(geo.node[op].X - halfW, geo.node[op].Y - halfH, halfW * 2, halfH * 2);
			g.FillRectangle(&backBrush, box);
			g.FillRectangle(heard ? &accentFill : &plainFill, box);
			Gdiplus::Pen border(GdipColor(selected ? text : heard ? accent : dim), selected ? unit * 2.5f : unit);
			g.DrawRectangle(&border, box);
			DrawOPLWave(g, m_waves[op], box.X + box.Width * 0.4f, geo.node[op].Y, box.Width * 0.48f, halfH * 0.55f, heard ? accent : text, unit * 1.4f);
		}
		g.FillRectangle(&accentFill, geo.out);
		g.DrawRectangle(&accentPen, geo.out);
		if(m_dragging && m_dragFrom >= 0)
		{
			Gdiplus::Pen dash(GdipColor(accent), unit * 2.0f);
			dash.SetDashStyle(Gdiplus::DashStyleDash);
			g.DrawLine(&dash, geo.node[m_dragFrom].X, geo.node[m_dragFrom].Y, static_cast<float>(m_dragPoint.x), static_cast<float>(m_dragPoint.y));
		}
		// Картинки соединений.
		for(int i = 0; i < geo.options; i++)
		{
			const Algo &a = m_fourOp ? opl4Algos[i] : oplAlgos[i];
			const uint8 carriers = m_fourOp ? carriersOPL4[i] : carriersOPL[i];
			const CRect &cell = geo.option[i];
			const bool current = i == m_algorithm;
			const Gdiplus::RectF box(static_cast<float>(cell.left), static_cast<float>(cell.top), static_cast<float>(cell.Width()), static_cast<float>(cell.Height()));
			if(current)
				g.FillRectangle(&accentFill, box);
			Gdiplus::Pen border(GdipColor(current ? accent : frame), unit);
			g.DrawRectangle(&border, box);
			const float stepX = box.Width / (a.cols + 1.0f), stepY = box.Height / (static_cast<float>(a.rows) + 0.6f), radius = std::min(box.Height, box.Width) * 0.07f + unit;
			const auto at = [&](int op)
			{
				return Gdiplus::PointF(box.X + stepX * (static_cast<float>(a.pos[op].col) + 0.6f), box.Y + box.Height / 2 + stepY * static_cast<float>(a.pos[op].row - (a.rows - 1) / 2));
			};
			const Gdiplus::PointF end(box.X + box.Width - radius * 2, box.Y + box.Height / 2);
			Gdiplus::Pen thin(GdipColor(dim), unit), thinAccent(GdipColor(accent), unit);
			for(int e = 0; e < a.numEdges; e++)
				g.DrawLine(&thin, at(a.edges[e][0]), at(a.edges[e][1]));
			Gdiplus::SolidBrush dot(GdipColor(dim)), dotAccent(GdipColor(accent));
			for(int op = 0; op < geo.numOps; op++)
			{
				const bool heard = (carriers >> op) & 1;
				const auto c = at(op);
				if(heard)
					g.DrawLine(&thinAccent, c, end);
				g.FillEllipse(heard ? &dotAccent : &dot, c.X - radius, c.Y - radius, radius * 2, radius * 2);
			}
		}
	}
	mem.Draw3dRect(rect, frame, frame);
	auto *oldFont = mem.SelectObject(CMainFrame::GetGUIFont());
	mem.SetBkMode(TRANSPARENT);
	for(int op = 0; op < geo.numOps; op++)
	{
		CString num;
		num.Format(_T("%d"), op + 1);
		CRect r(static_cast<int>(geo.node[op].X - geo.nodeW / 2), static_cast<int>(geo.node[op].Y - geo.nodeH / 2), static_cast<int>(geo.node[op].X - geo.nodeW * 0.14), static_cast<int>(geo.node[op].Y + geo.nodeH / 2));
		mem.SetTextColor(((geo.carriers >> op) & 1) ? accent : text);
		mem.DrawText(num, r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	}
	mem.SetTextColor(accent);
	CRect out(static_cast<int>(geo.out.X), static_cast<int>(geo.out.Y), static_cast<int>(geo.out.GetRight()), static_cast<int>(geo.out.GetBottom()));
	mem.DrawText(_T("Out"), out, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	mem.SetTextColor(dim);
	CRect hint(geo.textHeight / 2, rect.bottom - geo.textHeight - 3, rect.right - 4, rect.bottom - 1);
	mem.DrawText(_T("Blue operators are heard, grey ones change the tone. Click one to edit it, drag to connect, or pick a scheme on the right."), hint, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	mem.SelectObject(oldFont);
	dc.BitBlt(0, 0, rect.Width(), rect.Height(), &mem, 0, 0, SRCCOPY);
	mem.SelectObject(oldBitmap);
}


BEGIN_MESSAGE_MAP(FMWaveView, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_MOUSEMOVE()
END_MESSAGE_MAP()


void FMWaveView::Create(CWnd *parent, UINT id)
{
	CWnd::Create(AfxRegisterWndClass(0, ::LoadCursor(nullptr, IDC_HAND)), _T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 10, 10), parent, id);
}


void FMWaveView::SetWave(int wave, int count)
{
	if(wave == m_wave && count == m_count)
		return;
	m_wave = wave;
	m_count = count;
	if(m_hWnd)
		Invalidate(FALSE);
}


CString FMWaveView::Describe() const
{
	return OPLWaveNames[(m_hover >= 0 ? m_hover : m_wave) & 7];
}


CRect FMWaveView::Cell(int index) const
{
	CRect rect;
	GetClientRect(rect);
	return CRect(rect.Width() * index / 8, 0, rect.Width() * (index + 1) / 8 - 3, rect.Height());
}


void FMWaveView::OnLButtonDown(UINT, CPoint point)
{
	for(int i = 0; i < m_count; i++)
	{
		if(Cell(i).PtInRect(point) && i != m_wave && m_changed)
		{
			m_changed(i);
			return;
		}
	}
}


void FMWaveView::OnMouseMove(UINT, CPoint point)
{
	m_hover = -1;
	for(int i = 0; i < m_count; i++)
	{
		if(Cell(i).PtInRect(point))
			m_hover = i;
	}
}


void FMWaveView::OnPaint()
{
	CPaintDC dc(this);
	CRect rect;
	GetClientRect(rect);
	CDC mem;
	mem.CreateCompatibleDC(&dc);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&dc, rect.Width(), rect.Height());
	CBitmap *oldBitmap = mem.SelectObject(&bitmap);
	mem.FillSolidRect(rect, ::GetSysColor(COLOR_BTNFACE));
	const COLORREF back = ::GetSysColor(COLOR_WINDOW), frame = ::GetSysColor(COLOR_BTNSHADOW), accent = AccentColor();
	{
		Gdiplus::Graphics g(mem.m_hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
		const float unit = std::max(rect.Height() / 26.0f, 1.0f);
		for(int i = 0; i < m_count; i++)
		{
			const CRect cell = Cell(i);
			const bool current = i == m_wave;
			const Gdiplus::RectF box(cell.left + 0.5f, cell.top + 0.5f, cell.Width() - 1.0f, cell.Height() - 1.0f);
			Gdiplus::SolidBrush fill(GdipColor(back)), accentFill(GdipColor(accent, 50));
			g.FillRectangle(&fill, box);
			if(current)
				g.FillRectangle(&accentFill, box);
			Gdiplus::Pen border(GdipColor(current ? accent : frame), unit);
			g.DrawRectangle(&border, box);
			DrawOPLWave(g, i, box.X + box.Width * 0.15f, box.Y + box.Height / 2, box.Width * 0.7f, box.Height * 0.3f, current ? accent : ::GetSysColor(COLOR_WINDOWTEXT), unit * 1.2f);
		}
	}
	dc.BitBlt(0, 0, rect.Width(), rect.Height(), &mem, 0, 0, SRCCOPY);
	mem.SelectObject(oldBitmap);
}


void FMAlgorithmView::OnPaint()
{
	CPaintDC dc(this);
	if(m_selectOperator && m_opl)
	{
		PaintInteractive(dc);
		return;
	}
	CRect rect;
	GetClientRect(rect);
	CDC mem;
	mem.CreateCompatibleDC(&dc);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&dc, rect.Width(), rect.Height());
	CBitmap *oldBitmap = mem.SelectObject(&bitmap);
	const COLORREF back = ::GetSysColor(COLOR_BTNFACE), text = ::GetSysColor(COLOR_BTNTEXT),
		line = ::GetSysColor(COLOR_BTNTEXT), carrier = ::GetSysColor(COLOR_HIGHLIGHT), carrierText = ::GetSysColor(COLOR_HIGHLIGHTTEXT),
		frame = ::GetSysColor(COLOR_BTNSHADOW), dim = ::GetSysColor(COLOR_GRAYTEXT);
	mem.FillSolidRect(rect, back);

	// Положение операторов (столбец, ряд) и связи "кто кого модулирует" для
	// восьми алгоритмов YM2612 / YM2151. Сигнал идёт слева направо, несущие
	// справа соединены с выходом.
	const Algo &a = m_fourOp ? opl4Algos[m_algorithm & 3] : m_opl ? oplAlgos[m_algorithm & 1] : algos[m_algorithm];
	const uint8 carrierMask = m_fourOp ? OPL4Carriers(m_algorithm) : m_opl ? carriersOPL[m_algorithm & 1] : carriersYM[m_algorithm];
	const int numOps = (m_opl && !m_fourOp) ? 2 : 4;

	auto *oldFont = mem.SelectObject(CMainFrame::GetGUIFont());
	mem.SetBkMode(TRANSPARENT);
	CString title;
	if(m_fourOp)
		title = _T("Four operators");
	else if(m_opl)
		title = (m_algorithm & 1) ? _T("Additive: modulator and carrier both heard") : _T("FM: modulator shapes the carrier");
	else
		title.Format(_T("Algorithm %d"), m_algorithm);
	if(m_feedback)
	{
		CString fb;
		fb.Format(_T(", feedback %d"), m_feedback);
		title += fb;
	}
	CRect titleRect(rect.left + 4, rect.top + 2, rect.right - 4, rect.top + 16);
	mem.SetTextColor(dim);
	mem.DrawText(title, titleRect, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);

	const int top = rect.top + 22, bottom = rect.bottom - 2;
	// Квадратные блоки одного размера и короткие стрелки: схема занимает
	// столько места, сколько ей нужно, а не растягивается на всю ширину.
	const double rowsUsed = std::max(a.rows, 1.0);
	const int rowStep = std::min((bottom - top) / static_cast<int>(rowsUsed + 0.5), 30);
	const int box = std::clamp(rowStep - 6, 14, 22);
	const int cellW = box * 2 + 6;
	const int left = rect.left + 22;
	const int right = left + a.cols * cellW - (cellW - box) / 2;
	const int diagramH = rowStep * static_cast<int>(rowsUsed + 0.5);
	const int top0 = top + std::max(0, ((bottom - top) - diagramH) / 2);
	const auto boxRect = [&](int op)
	{
		const int cx = left + static_cast<int>(a.pos[op].col * cellW) + box / 2;
		const int cy = top0 + static_cast<int>((a.pos[op].row + 0.5) * rowStep);
		return CRect(cx - box / 2, cy - box / 2, cx + box / 2, cy + box / 2);
	};

	CPen pen(PS_SOLID, 1, line);
	CPen *oldPen = mem.SelectObject(&pen);
	CBrush lineBrush(line);
	const auto arrowHead = [&](CPoint tip, int dx)
	{
		const POINT pts[3] = {{tip.x, tip.y}, {tip.x - 5 * dx, tip.y - 3}, {tip.x - 5 * dx, tip.y + 3}};
		CBrush *ob = mem.SelectObject(&lineBrush);
		mem.Polygon(pts, 3);
		mem.SelectObject(ob);
	};
	// Связи модуляции.
	for(int e = 0; e < a.numEdges; e++)
	{
		const CRect from = boxRect(a.edges[e][0]), to = boxRect(a.edges[e][1]);
		const CPoint p0(from.right, from.CenterPoint().y), p1(to.left - 1, to.CenterPoint().y);
		const int midX = (p0.x + p1.x) / 2;
		mem.MoveTo(p0);
		mem.LineTo(midX, p0.y);
		mem.LineTo(midX, p1.y);
		mem.LineTo(p1);
		arrowHead(p1, 1);
	}
	// Выход: от несущих к общей шине справа.
	const int busX = right + 10;
	int busTop = INT_MAX, busBottom = INT_MIN;
	for(int op = 0; op < numOps; op++)
	{
		if(!(carrierMask & (1 << op)))
			continue;
		const CRect r = boxRect(op);
		const int y = r.CenterPoint().y;
		mem.MoveTo(r.right, y);
		mem.LineTo(busX, y);
		busTop = std::min(busTop, y);
		busBottom = std::max(busBottom, y);
	}
	const int outY = (busTop + busBottom) / 2;
	mem.MoveTo(busX, busTop);
	mem.LineTo(busX, busBottom + 1);
	mem.MoveTo(busX, outY);
	mem.LineTo(busX + 12, outY);
	arrowHead(CPoint(busX + 12, outY), 1);
	CRect outRect(busX + 14, outY - 8, rect.right, outY + 8);
	mem.SetTextColor(text);
	mem.DrawText(_T("Out"), outRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

	// Обратная связь оператора 1: петля над ним.
	{
		const CRect r = boxRect(0);
		CPen fbPen(PS_SOLID, 1, m_feedback ? line : frame);
		CPen *op = mem.SelectObject(&fbPen);
		const int y = r.top - 4;
		mem.MoveTo(r.right - 4, r.top);
		mem.LineTo(r.right - 4, y);
		mem.LineTo(r.left - 8, y);
		mem.LineTo(r.left - 8, r.CenterPoint().y);
		mem.LineTo(r.left, r.CenterPoint().y);
		mem.SelectObject(op);
	}

	// Операторы: несущие закрашены.
	for(int op = 0; op < numOps; op++)
	{
		const CRect r = boxRect(op);
		const bool isCarrier = (carrierMask >> op) & 1;
		mem.FillSolidRect(r, isCarrier ? carrier : back);
		mem.Draw3dRect(r, isCarrier ? carrier : line, isCarrier ? carrier : line);
		CString num;
		if(m_opl && !m_fourOp)
			num = op ? _T("C") : _T("M");
		else
			num.Format(_T("%d"), op + 1);
		mem.SetTextColor(isCarrier ? carrierText : text);
		CRect tr = r;
		mem.DrawText(num, tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	}
	mem.SelectObject(oldPen);
	mem.SelectObject(oldFont);
	dc.BitBlt(0, 0, rect.Width(), rect.Height(), &mem, 0, 0, SRCCOPY);
	mem.SelectObject(oldBitmap);
}


BEGIN_MESSAGE_MAP(FMEnvelopeView, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_MOUSEMOVE()
	ON_WM_LBUTTONUP()
	ON_WM_CAPTURECHANGED()
	ON_WM_MOUSELEAVE()
	ON_WM_SETCURSOR()
END_MESSAGE_MAP()


void FMEnvelopeView::Create(CWnd *parent, UINT id)
{
	CWnd::Create(AfxRegisterWndClass(0, ::LoadCursor(nullptr, IDC_ARROW)), _T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 10, 10), parent, id);
}


void FMEnvelopeView::SetOPLEnvelope(int ar, int dr, int sl, int rr, bool sustainOn)
{
	if(m_opl && ar == m_ar && dr == m_d1r && sl == m_d1l && rr == m_rr && sustainOn == m_sustainOn)
		return;
	m_opl = true;
	m_ar = ar; m_d1r = dr; m_d1l = sl; m_d2r = 0; m_rr = rr; m_sustainOn = sustainOn;
	if(m_hWnd)
		Invalidate(FALSE);
}


void FMEnvelopeView::SetEnvelope(int ar, int d1r, int d1l, int d2r, int rr, bool opm)
{
	if(!m_opl && ar == m_ar && d1r == m_d1r && d1l == m_d1l && d2r == m_d2r && rr == m_rr && opm == m_opm)
		return;
	m_opl = false;
	m_ar = ar; m_d1r = d1r; m_d1l = d1l; m_d2r = d2r; m_rr = rr; m_opm = opm;
	if(m_hWnd)
		Invalidate(FALSE);
}


namespace
{
CString FormatTime(double seconds)
{
	CString s;
	if(std::isinf(seconds))
		s = _T("never");
	else if(seconds < 0.0015)
		s = _T("0 ms");
	else if(seconds < 1.0)
		s.Format(_T("%d ms"), static_cast<int>(seconds * 1000.0 + 0.5));
	else
		s.Format(_T("%.1f s"), seconds);
	return s;
}

struct EnvelopeTimes { double attack, decay, sustainDb, sustainDbs, release; };
EnvelopeTimes CalcEnvelope(int ar, int d1r, int d1l, int d2r, int rr, bool opm, bool opl = false, bool sustainOn = true)
{
	const auto chip = opl ? FMVoice::ChipOPL : (opm ? FMVoice::ChipOPM : FMVoice::ChipOPN2);
	EnvelopeTimes t;
	if(opl)
	{
		// OPL: без флага удержания звук после уровня удержания гаснет со
		// скоростью отпускания.
		t.attack = FMVoice::AttackTime(chip, ar);
		t.sustainDb = d1l >= 15 ? 93.0 : d1l * 3.0;
		const double decaySpeed = FMVoice::DecaySpeed(chip, d1r);
		t.decay = t.sustainDb <= 0 ? 0.0 : (decaySpeed > 0 ? t.sustainDb / decaySpeed : FMVoice::Infinite);
		const double releaseSpeed = FMVoice::ReleaseSpeed(chip, rr);
		t.sustainDbs = sustainOn ? 0.0 : releaseSpeed;
		t.release = releaseSpeed > 0 ? (96.0 - t.sustainDb) / releaseSpeed : FMVoice::Infinite;
		return t;
	}
	t.attack = FMVoice::AttackTime(chip, ar);
	t.sustainDb = d1l >= 15 ? 93.0 : d1l * 3.0;
	const double decaySpeed = FMVoice::DecaySpeed(chip, d1r);
	t.decay = t.sustainDb <= 0 ? 0.0 : (decaySpeed > 0 ? t.sustainDb / decaySpeed : FMVoice::Infinite);
	t.sustainDbs = FMVoice::DecaySpeed(chip, d2r);
	// Отпускание: от уровня удержания до тишины (96 дБ).
	t.release = (96.0 - t.sustainDb) / FMVoice::ReleaseSpeed(chip, rr);
	return t;
}
}  // namespace


CString FMEnvelopeView::Describe() const
{
	const EnvelopeTimes t = CalcEnvelope(m_ar, m_d1r, m_d1l, m_d2r, m_rr, m_opm, m_opl, m_sustainOn);
	CString s;
	s.Format(_T("Attack %s, decay to -%d dB in %s, then %s, release %s"),
		FormatTime(t.attack).GetString(), static_cast<int>(t.sustainDb), FormatTime(t.decay).GetString(),
		t.sustainDbs > 0 ? (_T("fades ") + FormatTime(96.0 / t.sustainDbs) + _T(" to silence")).GetString() : _T("holds while the key is down"),
		FormatTime(t.release).GetString());
	return s;
}


// Раскладка графика. Участки идут друг за другом: конец атаки — начало спада.
// Ширина участка — скорость регистра: один шаг регистра — один и тот же сдвиг
// точки, а так как скорости чипов идут по октавам, это и есть логарифм времени.
// Высота — уровень удержания, тоже по шагам регистра. Поэтому каждая точка
// меняет только свои параметры, и любое их значение достижимо мышью.
struct FMEnvelopeView::Layout
{
	double x0, y0, y1, segment, gap, hold, handle;
	int textHeight;
};


FMEnvelopeView::Layout FMEnvelopeView::GetLayout() const
{
	CRect rect;
	GetClientRect(rect);
	Layout l;
	{
		CClientDC dc(const_cast<FMEnvelopeView *>(this));
		auto *oldFont = dc.SelectObject(CMainFrame::GetGUIFont());
		l.textHeight = dc.GetTextExtent(_T("Ag")).cy;
		dc.SelectObject(oldFont);
	}
	l.handle = std::clamp(l.textHeight * 0.36, 3.0, rect.Height() / 10.0 + 1.0);
	l.x0 = l.handle + 3;
	const double x1 = std::max(rect.Width() - l.handle - 3, l.x0 + 20);
	l.y0 = l.handle + 3;
	l.y1 = std::max(rect.Height() - l.textHeight - l.handle - 3, l.y0 + 4);
	l.hold = (x1 - l.x0) * 0.15;
	l.gap = l.handle * 2;
	l.segment = std::max((x1 - l.x0 - l.hold - l.gap * 2) / 3.0, 4.0);
	return l;
}


void FMEnvelopeView::Points(const Layout &l, double (&x)[5], double (&y)[5]) const
{
	const double maxRate = m_opl ? 15 : 31;
	const double sustain = std::clamp(m_d1l, 0, 15) / 15.0;
	// Удержание: у OPN и OPM — второй спад, у OPL без флага удержания звук гаснет
	// со скоростью отпускания.
	const double fade = m_opl ? (m_sustainOn ? 0.0 : m_rr / 15.0) : m_d2r / maxRate;
	const double ySustain = l.y0 + (l.y1 - l.y0) * sustain;
	x[0] = l.x0;
	y[0] = l.y1;
	x[1] = x[0] + l.segment * (maxRate - m_ar) / maxRate;
	y[1] = l.y0;
	x[2] = x[1] + l.gap + l.segment * (maxRate - m_d1r) / maxRate;
	y[2] = m_d1r > 0 ? ySustain : l.y0;
	x[3] = x[2] + l.hold;
	y[3] = y[2] + (l.y1 - y[2]) * fade;
	x[4] = x[3] + l.gap + l.segment * (15 - m_rr) / 15.0;
	// Отпускание 0 у OPL: звук не гаснет.
	y[4] = (m_opl && m_rr <= 0) ? y[3] : l.y1;
}


int FMEnvelopeView::HandleAt(CPoint point) const
{
	if(!m_changed)
		return -1;
	const Layout l = GetLayout();
	double x[5], y[5];
	Points(l, x, y);
	int best = -1;
	double bestDistance = l.handle * l.handle * 6.0;
	for(int h = 0; h < 4; h++)
	{
		if(h == 2 && m_opl)
			continue;  // у OPL нет отдельной скорости на удержании
		const double dx = x[h + 1] - point.x, dy = y[h + 1] - point.y, d = dx * dx + dy * dy;
		if(d <= bestDistance)
		{
			bestDistance = d;
			best = h;
		}
	}
	return best;
}


void FMEnvelopeView::DragTo(CPoint point)
{
	const Layout l = GetLayout();
	double x[5], y[5];
	Points(l, x, y);
	const int maxRate = m_opl ? 15 : 31;
	const double px = point.x - m_grab.x, py = point.y - m_grab.y;
	const auto rate = [&](double start, int lo, int hi)
	{
		return std::clamp(hi - static_cast<int>(std::lround((px - start) / l.segment * hi)), lo, hi);
	};
	int ar = m_ar, d1r = m_d1r, d1l = m_d1l, d2r = m_d2r, rr = m_rr;
	switch(m_drag)
	{
	case 0:
		ar = rate(x[0], 1, maxRate);
		break;
	case 1:
		d1r = rate(x[1] + l.gap, 0, maxRate);
		// При скорости 0 спада нет и точка стоит наверху: уровень не трогаем.
		if(d1r > 0)
			d1l = std::clamp(static_cast<int>(std::lround((py - l.y0) / (l.y1 - l.y0) * 15.0)), 0, 15);
		break;
	case 2:
		if(l.y1 - y[2] >= 1.0)
			d2r = std::clamp(static_cast<int>(std::lround((py - y[2]) / (l.y1 - y[2]) * maxRate)), 0, maxRate);
		break;
	case 3:
		rr = rate(x[3] + l.gap, m_opl ? 1 : 0, 15);
		break;
	default:
		return;
	}
	if(ar != m_ar || d1r != m_d1r || d1l != m_d1l || d2r != m_d2r || rr != m_rr)
	{
		m_changed(ar, d1r, d1l, d2r, rr);
		m_dragChanged = true;
	}
}


void FMEnvelopeView::OnLButtonDown(UINT, CPoint point)
{
	m_drag = HandleAt(point);
	if(m_drag < 0)
		return;
	// Точка остаётся на месте: мышь держит её там, где взяла.
	double x[5], y[5];
	Points(GetLayout(), x, y);
	m_grab = CPoint(static_cast<int>(std::lround(point.x - x[m_drag + 1])), static_cast<int>(std::lround(point.y - y[m_drag + 1])));
	m_dragChanged = false;
	SetCapture();
	Invalidate(FALSE);
}


void FMEnvelopeView::OnMouseMove(UINT, CPoint point)
{
	if(m_drag >= 0)
	{
		DragTo(point);
		return;
	}
	SetHover(HandleAt(point));
	TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, m_hWnd, 0};
	::TrackMouseEvent(&track);
}


void FMEnvelopeView::OnMouseLeave()
{
	SetHover(-1);
}


void FMEnvelopeView::SetHover(int handle)
{
	if(handle == m_hover)
		return;
	m_hover = handle;
	Invalidate(FALSE);
}


void FMEnvelopeView::OnLButtonUp(UINT, CPoint)
{
	if(m_drag >= 0)
		ReleaseCapture();
}


// Захват могли отнять (другое окно, Alt+Tab): перетаскивание на этом кончается.
void FMEnvelopeView::OnCaptureChanged(CWnd *)
{
	m_drag = -1;
	m_dragChanged = false;
	Invalidate(FALSE);
}


BOOL FMEnvelopeView::OnSetCursor(CWnd *wnd, UINT hitTest, UINT message)
{
	CPoint point;
	::GetCursorPos(&point);
	ScreenToClient(&point);
	const int handle = m_drag >= 0 ? m_drag : HandleAt(point);
	if(handle >= 0)
	{
		// Атака и отпускание ходят вбок, второй спад — вверх и вниз.
		::SetCursor(::LoadCursor(nullptr, handle == 1 ? IDC_SIZEALL : handle == 2 ? IDC_SIZENS : IDC_SIZEWE));
		return TRUE;
	}
	return CWnd::OnSetCursor(wnd, hitTest, message);
}


void FMEnvelopeView::OnPaint()
{
	CPaintDC dc(this);
	CRect rect;
	GetClientRect(rect);
	CDC mem;
	mem.CreateCompatibleDC(&dc);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&dc, rect.Width(), rect.Height());
	CBitmap *oldBitmap = mem.SelectObject(&bitmap);
	const COLORREF back = ::GetSysColor(COLOR_WINDOW), frame = ::GetSysColor(COLOR_BTNSHADOW),
		text = ::GetSysColor(COLOR_GRAYTEXT);
	const Layout l = GetLayout();
	// Без атаки звука нет: кривая серая.
	const bool silent = m_ar <= 0;
	const COLORREF curve = silent ? text : AccentColor();
	mem.FillSolidRect(rect, back);

	double x[5], y[5];
	Points(l, x, y);
	{
		const auto color = [](COLORREF c, int alpha = 255) { return Gdiplus::Color(static_cast<BYTE>(alpha), GetRValue(c), GetGValue(c), GetBValue(c)); };
		Gdiplus::Graphics g(mem.m_hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
		Gdiplus::PointF pts[6];
		for(int i = 0; i < 5; i++)
			pts[i] = Gdiplus::PointF(static_cast<float>(x[i]), static_cast<float>(y[i]));
		Gdiplus::SolidBrush fill(color(curve, 50)), solid(color(curve));
		pts[5] = Gdiplus::PointF(pts[4].X, pts[0].Y);
		g.FillPolygon(&fill, pts, 6);
		Gdiplus::Pen dash(color(frame), 1.0f);
		dash.SetDashStyle(Gdiplus::DashStyleDash);
		g.DrawLine(&dash, pts[3].X, 2.0f, pts[3].X, static_cast<float>(l.y1));
		Gdiplus::Pen pen(color(curve), static_cast<float>(std::max(l.textHeight / 7.0, 1.5)));
		pen.SetLineJoin(Gdiplus::LineJoinRound);
		g.DrawLines(&pen, pts, 5);
		for(int h = 0; m_changed && h < 4; h++)
		{
			if(h == 2 && m_opl)
				continue;
			const bool active = h == (m_drag >= 0 ? m_drag : m_hover);
			const float r = static_cast<float>(l.handle * (active ? 1.35 : 1.0));
			g.FillEllipse(&solid, pts[h + 1].X - r, pts[h + 1].Y - r, r * 2, r * 2);
		}
	}
	mem.Draw3dRect(rect, frame, frame);

	auto *oldFont = mem.SelectObject(CMainFrame::GetGUIFont());
	mem.SetBkMode(TRANSPARENT);
	mem.SetTextColor(text);
	// Слева от черты внизу: там под полкой удержания пусто.
	const int labelWidth = mem.GetTextExtent(_T("key off")).cx;
	if(labelWidth + 6 < l.hold && l.y1 - y[3] > l.textHeight + 3)
		mem.TextOut(static_cast<int>(x[3]) - labelWidth - 3, static_cast<int>(l.y1) - l.textHeight - 2, _T("key off"));

	// Подпись: самая подробная из тех, что помещаются.
	const EnvelopeTimes t = CalcEnvelope(m_ar, m_d1r, m_d1l, m_d2r, m_rr, m_opm, m_opl, m_sustainOn);
	const CString a = FormatTime(t.attack), d = FormatTime(m_d1r > 0 ? t.decay : FMVoice::Infinite), r = FormatTime(t.release);
	CString sustain;
	if(m_d1l <= 0)
		sustain = _T("full");
	else if(m_d1l >= 15)
		sustain = _T("silent");
	else
		sustain.Format(_T("-%d dB"), m_d1l * 3);
	CString labels[3];
	labels[0].Format(_T("Attack %s,  decay %s,  sustain %s,  release %s"), a.GetString(), d.GetString(), sustain.GetString(), r.GetString());
	labels[1].Format(_T("A %s  D %s  S %s  R %s"), a.GetString(), d.GetString(), sustain.GetString(), r.GetString());
	labels[2].Format(_T("A %s  D %s  R %s"), a.GetString(), d.GetString(), r.GetString());
	CRect textRect(rect.left + 4, rect.bottom - l.textHeight - 2, rect.right - 4, rect.bottom - 1);
	int best = 0;
	while(best < 2 && mem.GetTextExtent(labels[best]).cx > textRect.Width())
		best++;
	mem.DrawText(labels[best], textRect, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	mem.SelectObject(oldFont);
	dc.BitBlt(0, 0, rect.Width(), rect.Height(), &mem, 0, 0, SRCCOPY);
	mem.SelectObject(oldBitmap);
}


// Перетаскивание точки огибающей — одна отмена, а не по одной на каждый шаг.
void OPLInstrDlg::PrepareUndo()
{
	for(const auto &view : m_envelopeView)
	{
		if(view.DragContinues())
			return;
	}
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_PREPAREUNDO);
}


void OPLInstrDlg::OnOperatorListen(UINT id)
{
	// Мьют 2760-2763, соло 2764-2767 (OpMuteId / OpSoloId ниже по файлу).
	const int op = static_cast<int>(id - 2760) & 3;
	const bool solo = id >= 2764u;
	if(solo)
		m_soloBits = static_cast<uint8>((m_soloBits & ~(1 << op)) | (m_opSoloButton[op].GetCheck() != BST_UNCHECKED ? (1 << op) : 0));
	else
		m_muteBits = static_cast<uint8>((m_muteBits & ~(1 << op)) | (m_opMuteButton[op].GetCheck() != BST_UNCHECKED ? (1 << op) : 0));
	// Соло главнее: при нём молчат все, кто не в соло.
	const uint8 effective = m_soloBits ? static_cast<uint8>(~m_soloBits & 0x0F) : m_muteBits;
	if(m_opMute && *m_opMute != effective)
	{
		*m_opMute = effective;
		m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_UPDATEFM);
	}
}


static void SetTextIfChanged(HWND hwnd, const CString &text)
{
	TCHAR old[64]{};
	::GetWindowText(hwnd, old, 64);
	if(text != old)
		::SetWindowText(hwnd, text);
}


void OPLInstrDlg::UpdateOPLHelp(const OPLPatch &patch)
{
	// patch — показанная половина, вторая берётся из инструмента.
	const bool fourOp = m_oplPair && *m_oplPair && m_patch;
	const OPLPatch &first = (fourOp && m_secondPair) ? *m_patch : patch;
	const OPLPatch &second = !fourOp ? patch : m_secondPair ? patch : **m_oplPair;
	const std::array<uint8, 4> waves{first[8], first[9], second[8], second[9]};
	const int connections = (first[10] & OPL::CONNECTION_BIT) | (fourOp ? (second[10] & OPL::CONNECTION_BIT) << 1 : 0);
	const int feedback = (first[10] & OPL::FEEDBACK_MASK) >> 1;
	if(fourOp)
		m_algorithmView.SetOPL4(connections, feedback);
	else
		m_algorithmView.SetOPL(connections != 0, feedback);
	m_algorithmView.SetSelection(m_selectedOp, waves);
	const uint8 carriers = fourOp ? FMAlgorithmView::OPL4Carriers(connections) : static_cast<uint8>(connections ? 0x03 : 0x02);

	for(int op = 0; op < 2; op++)
	{
		const int number = op + (m_secondPair ? 2 : 0);
		const bool heard = (carriers >> number) & 1;
		CString caption;
		caption.Format(heard ? _T("Operator %d: heard") : _T("Operator %d: changes the tone"), number + 1);
		SetTextIfChanged(m_operatorFrame[op], caption);
		const int ar = patch[4 + op] >> 4, dr = patch[4 + op] & 0x0F, sl = patch[6 + op] >> 4, rr = patch[6 + op] & 0x0F;
		const bool sustained = (patch[op] & OPL::SUSTAIN_ON) != 0;
		m_envelopeView[op].SetOPLEnvelope(ar, dr, sl, rr, sustained);
		if(op != (m_selectedOp & 1))
			continue;
		const EnvelopeTimes t = CalcEnvelope(ar, dr, sl, 0, rr, false, true, sustained);
		CString v[OPLRowCount];
		const int level = patch[2 + op] & OPL::TOTAL_LEVEL_MASK, multiple = patch[op] & OPL::MULTIPLE_MASK;
		v[OPLRowLevel].Format(_T("%.4g dB"), level * -0.75 + 0.0);
		if(multiple)
			v[OPLRowFrequency].Format(_T("x%d"), multiple);
		else
			v[OPLRowFrequency] = _T("x0.5");
		if(feedback)
			v[OPLRowFeedback].Format(_T("%d"), feedback);
		else
			v[OPLRowFeedback] = _T("off");
		v[OPLRowAttack] = FormatTime(t.attack);
		v[OPLRowDecay] = FormatTime(dr ? t.decay : FMVoice::Infinite);
		if(sl)
			v[OPLRowSustain].Format(_T("%d dB"), sl >= 15 ? -93 : sl * -3);
		else
			v[OPLRowSustain] = _T("full");
		v[OPLRowRelease] = FormatTime(t.release);
		static constexpr const TCHAR *ksl[4] = {_T("off"), _T("3 dB/oct"), _T("1.5 dB/oct"), _T("6 dB/oct")};
		v[OPLRowKeyScale] = ksl[patch[2 + op] >> 6];
		SetTextIfChanged(m_oplLabel[OPLRowLevel], heard ? _T("Volume") : _T("Brightness"));
		for(int row = 0; row < OPLRowCount; row++)
			SetTextIfChanged(m_oplValue[row], v[row]);
		m_waveView.SetWave(patch[8 + op] & 7, m_waveform[op].GetCount());
	}
}


// Подстройка оператора YM2414, идущего за нотой, в 1/128 полутона.
static int OPZTrackPitch(const OPZTrack &track, int op)
{
	return static_cast<int16>(track[op * 4 + 2] | (track[op * 4 + 3] << 8));
}


static void SetOPZTrack(OPZTrack &track, int op, int note, int pitch)
{
	const auto value = static_cast<uint16>(static_cast<int16>(std::clamp(pitch, -32768, 32767)));
	track[op * 4 + 1] = static_cast<uint8>(static_cast<int8>(std::clamp(note, -128, 127)));
	track[op * 4 + 2] = static_cast<uint8>(value & 0xFF);
	track[op * 4 + 3] = static_cast<uint8>(value >> 8);
}


void OPLInstrDlg::UpdateOperatorHelp(const OPN2Patch &patch)
{
	const int algorithm = patch[0] & 7;
	if(m_algorithmView.m_hWnd)
		m_algorithmView.SetAlgorithm(algorithm, (patch[0] >> 3) & 7);
	for(int op = 0; op < 4; op++)
	{
		const bool carrier = (FMConvert::CarrierMask[algorithm] >> op) & 1;
		CString title;
		title.Format(carrier ? _T("Operator %d \x00B7 carrier (volume)") : _T("Operator %d \x00B7 modulator (tone)"), op + 1);
		SetDlgItemText(IDC_OPN2_GROUP1 + op, title);
		const uint8 *reg = &patch[1 + op * 7];
		if(m_valueText[op][0].m_hWnd)
		{
			static constexpr const TCHAR *detune[8] = {_T("0"), _T("+1"), _T("+2"), _T("+3"), _T("0"), _T("-1"), _T("-2"), _T("-3")};
			const int mul = reg[0] & 15;
			CString v[9];
			const uint8 fine = m_opzExtra ? ((*m_opzExtra)[op] & 15) : 0;
			const bool fixed = m_opzExtra && (reg[2] & 0x20);
			if(fixed)
			{
				// Фиксированная частота YM2414: (MUL·16 | тонкая) Гц, сдвинутая на диапазон (поле DT).
				const int hz = ((mul ? mul << 4 : 8) | fine) << ((reg[0] >> 4) & 7);
				v[0].Format(_T("%d Hz"), hz);
				v[1].Format(_T("x%d"), 1 << ((reg[0] >> 4) & 7));
				// Частоту задаёт нота (импорт макросов оператора Furnace).
				const uint8 track = m_opzTrack ? (*m_opzTrack)[op * 4] : 0;
				if(track)
				{
					const int note = static_cast<int8>((*m_opzTrack)[op * 4 + 1]);
					const double cents = OPZTrackPitch(*m_opzTrack, op) * 100.0 / 128.0;
					static constexpr const TCHAR *names[12] = {_T("C-"), _T("C#"), _T("D-"), _T("D#"), _T("E-"), _T("F-"), _T("F#"), _T("G-"), _T("G#"), _T("A-"), _T("A#"), _T("B-")};
					if(track == OPZTrackFixedNote && note >= 0)
						v[0].Format(_T("%s%d"), names[note % 12], note / 12);
					else
						v[0].Format(_T("%+d"), note);  // полутоны от ноты канала
					v[1].Format(_T("%+d c"), mpt::saturate_round<int>(cents));
				}
			} else
			{
				if(m_opzExtra && fine)
					v[0].Format(_T("x%.2f"), (mul ? mul : 0.5) * (1.0 + fine / 16.0));
				else if(mul)
					v[0].Format(_T("x%d"), mul);
				else
					v[0] = _T("x0.5");
				v[1] = detune[(reg[0] >> 4) & 7];
			}
			{
				const bool tracked = fixed && m_opzTrack && (*m_opzTrack)[op * 4];
				const bool ownNote = tracked && (*m_opzTrack)[op * 4] == OPZTrackFixedNote;
				const CString name0 = ownNote ? _T("Note") : tracked ? _T("Semitones") : fixed ? _T("Frequency") : _T("Multiplier"),
					name1 = tracked ? _T("Fine Tune") : fixed ? _T("Range") : _T("Detune");
				CString old;
				GetDlgItemText(IDC_OPN2_LABEL1 + op * 9, old);
				if(old != name0)
					SetDlgItemText(IDC_OPN2_LABEL1 + op * 9, name0);
				GetDlgItemText(IDC_OPN2_LABEL1 + op * 9 + 1, old);
				if(old != name1)
					SetDlgItemText(IDC_OPN2_LABEL1 + op * 9 + 1, name1);
			}
			{
				const int tl = reg[1] & 127;
				if(tl == 0)
					v[2] = _T("0 dB");
				else if(tl % 4 == 0)
					v[2].Format(_T("-%d dB"), tl * 3 / 4);
				else
					v[2].Format(_T("-%.1f dB"), tl * 0.75);
			}
			v[3].Format(_T("%d"), reg[2] >> 6);
			v[4].Format(_T("%d"), reg[2] & 31);
			v[5].Format(_T("%d"), reg[3] & 31);
			v[6].Format(_T("%d"), reg[4] & 31);
			if((reg[5] >> 4) == 0)
				v[7] = _T("0 dB");
			else
				v[7].Format(_T("-%d dB"), (reg[5] >> 4) >= 15 ? 93 : (reg[5] >> 4) * 3);
			v[8].Format(_T("%d"), reg[5] & 15);
			for(int row = 0; row < 9; row++)
			{
				CString old;
				m_valueText[op][row].GetWindowText(old);
				if(old != v[row])
					m_valueText[op][row].SetWindowText(v[row]);
			}
		}
		if(m_envelopeView[op].m_hWnd)
			m_envelopeView[op].SetEnvelope(reg[2] & 31, reg[3] & 31, reg[5] >> 4, reg[4] & 31, reg[5] & 15, m_isOPM);
	}
}


namespace
{
struct OPLPreset { const TCHAR *name; OPLPatch patch; };

struct OPLPresetOp { int multiple, flags, level, attack, decay, sustain, release; };

// level — ослабление в шагах по 0,75 дБ, sustain — в шагах по 3 дБ.
OPLPatch MakeOPLPreset(const OPLPresetOp &a, const OPLPresetOp &b, int feedback, bool additive = false)
{
	OPLPatch patch{{}};
	for(int i = 0; i < 2; i++)
	{
		const OPLPresetOp &op = i ? b : a;
		patch[i] = static_cast<uint8>(op.flags | op.multiple);
		patch[2 + i] = static_cast<uint8>(op.level);
		patch[4 + i] = static_cast<uint8>((op.attack << 4) | op.decay);
		patch[6 + i] = static_cast<uint8>((op.sustain << 4) | op.release);
	}
	patch[10] = static_cast<uint8>((feedback << 1) | (additive ? OPL::CONNECTION_BIT : 0));
	return patch;
}

constexpr int Held = OPL::SUSTAIN_ON, Vib = OPL::VIBRATO_ON, Keys = OPL::KSR;
const OPLPreset OPLPresets[] =
{
	{_T("Piano"), MakeOPLPreset({1, Keys, 22, 15, 4, 9, 5}, {1, Keys, 0, 15, 3, 6, 6}, 3)},
	{_T("Electric piano"), MakeOPLPreset({14, Keys, 38, 15, 6, 15, 6}, {1, Keys, 0, 15, 3, 7, 6}, 0)},
	{_T("Organ"), MakeOPLPreset({2, Held, 8, 13, 0, 0, 10}, {1, Held, 4, 13, 0, 0, 10}, 2, true)},
	{_T("Bass"), MakeOPLPreset({1, 0, 17, 15, 5, 6, 8}, {1, Held, 0, 15, 4, 2, 9}, 5)},
	{_T("Slap bass"), MakeOPLPreset({3, 0, 18, 15, 7, 8, 9}, {1, 0, 0, 15, 4, 8, 9}, 4)},
	{_T("Lead"), MakeOPLPreset({2, Held, 22, 15, 0, 0, 9}, {1, Held | Vib, 0, 14, 4, 1, 9}, 4)},
	{_T("Strings"), MakeOPLPreset({1, Held | Vib, 27, 6, 2, 2, 5}, {1, Held | Vib, 0, 6, 2, 1, 6}, 5)},
	{_T("Brass"), MakeOPLPreset({1, Held, 24, 8, 4, 3, 8}, {1, Held, 0, 10, 3, 1, 9}, 6)},
	{_T("Flute"), MakeOPLPreset({1, Held, 40, 9, 3, 3, 8}, {1, Held | Vib, 0, 9, 3, 1, 8}, 2)},
	{_T("Bell"), MakeOPLPreset({7, 0, 24, 15, 3, 15, 3}, {2, 0, 0, 15, 3, 15, 3}, 0)},
	{_T("Pluck"), MakeOPLPreset({3, Keys, 24, 15, 7, 15, 7}, {1, Keys, 0, 15, 5, 15, 6}, 5)},
	{_T("Drum"), MakeOPLPreset({0, 0, 10, 15, 8, 15, 8}, {0, 0, 0, 15, 7, 15, 8}, 0)},
};
}  // namespace

static constexpr int YMToOPLId = 2890, FourOpId = 2891, ToOFM8Id = 2893, ToOPZId = 2894, WaveViewId = 2895, PresetId = 2896, AdvancedId = 2897;

BEGIN_MESSAGE_MAP(OPLInstrDlg, DialogBase)
	ON_WM_HSCROLL()
	ON_WM_SIZE()
	ON_COMMAND(2720, &OPLInstrDlg::Randomize)
	ON_COMMAND(2721, &OPLInstrDlg::OnConvertChip)
	ON_COMMAND(2722, &OPLInstrDlg::OnOPLToOPN2)
	ON_CONTROL_RANGE(BN_CLICKED, 2760, 2767, &OPLInstrDlg::OnOperatorListen)
	ON_COMMAND(2723, &OPLInstrDlg::OnOPLToOPM)
	ON_COMMAND(ToOPZId, &OPLInstrDlg::OnOPLToOPZ)
	ON_COMMAND(YMToOPLId, &OPLInstrDlg::OnYMToOPL)
	ON_COMMAND(ToOFM8Id, &OPLInstrDlg::OnToOFM8)
	ON_COMMAND(FourOpId, &OPLInstrDlg::OnFourOperators)
	ON_COMMAND(AdvancedId, &OPLInstrDlg::OnAdvanced)
	ON_CBN_SELENDOK(PresetId, &OPLInstrDlg::OnPreset)
	ON_CONTROL_RANGE(BN_CLICKED, 2732, 2753, &OPLInstrDlg::OnExtraClicked)
	ON_CONTROL_RANGE(CBN_SELCHANGE, 2810, 2813, &OPLInstrDlg::OnExtraClicked)
	ON_CONTROL_RANGE(CBN_SELCHANGE, 2850, 2853, &OPLInstrDlg::OnExtraClicked)
	ON_MESSAGE(WM_MOD_DRAGONDROPPING, &OPLInstrDlg::OnDragonDropping)
	ON_COMMAND(IDC_CHECK1, &OPLInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_CHECK2, &OPLInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_CHECK3, &OPLInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_CHECK4, &OPLInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_CHECK5, &OPLInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_CHECK6, &OPLInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_CHECK7, &OPLInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_CHECK8, &OPLInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_CHECK9, &OPLInstrDlg::ParamsChanged)
	ON_CBN_SELCHANGE(IDC_COMBO1, &OPLInstrDlg::ParamsChanged)
	ON_CBN_SELCHANGE(IDC_COMBO2, &OPLInstrDlg::ParamsChanged)
END_MESSAGE_MAP()


void OPLInstrDlg::DoDataExchange(CDataExchange *pDX)
{
	DialogBase::DoDataExchange(pDX);
	if(m_isOPN2)
		return;
	DDX_Control(pDX, IDC_CHECK1, m_additive);
	DDX_Control(pDX, IDC_SLIDER1, m_feedback);

	for(int op = 0; op < 2; op++)
	{
		const int slider = op * 7;
		const int check = op * 4;
		DDX_Control(pDX, IDC_SLIDER2 + slider, m_attackRate[op]);
		DDX_Control(pDX, IDC_SLIDER3 + slider, m_decayRate[op]);
		DDX_Control(pDX, IDC_SLIDER4 + slider, m_sustainLevel[op]);
		DDX_Control(pDX, IDC_SLIDER5 + slider, m_releaseRate[op]);
		DDX_Control(pDX, IDC_CHECK2  + check,  m_sustain[op]);
		DDX_Control(pDX, IDC_SLIDER6 + slider, m_volume[op]);
		DDX_Control(pDX, IDC_CHECK3  + check,  m_scaleEnv[op]);
		DDX_Control(pDX, IDC_SLIDER7 + slider, m_levelScaling[op]);
		DDX_Control(pDX, IDC_SLIDER8 + slider, m_freqMultiplier[op]);
		DDX_Control(pDX, IDC_COMBO1  + op,     m_waveform[op]);
		DDX_Control(pDX, IDC_CHECK4  + check,  m_vibrato[op]);
		DDX_Control(pDX, IDC_CHECK5  + check,  m_tremolo[op]);
	}
}


OPLInstrDlg::OPLInstrDlg(CWnd &parent, const CSoundFile &sndFile, bool opn2)
	: m_parent(parent)
	, m_sndFile(sndFile)
	, m_isOPN2(opn2)
{
	Create(opn2 ? IDD_OPN2_PARAMS : IDD_OPL_PARAMS, &parent);
	CRect rect;
	GetClientRect(rect);
	m_windowSize = rect.BottomRight();
}


OPLInstrDlg::~OPLInstrDlg()
{
	DestroyWindow();
}


namespace
{
struct OPN2Param
{
	uint8 reg, shift, mask;
};

constexpr OPN2Param Algorithm{0, 0, 7}, Feedback{0, 3, 7};
constexpr int OPN2Rows = 9;   // параметров в операторе, нарисованных в ресурсах
constexpr int OPN2AmRows = 1;  // ряд флажка AM под операторами
constexpr int OPN2EnvRows = 3;  // график огибающей под флажком AM
constexpr int OPN2LayoutRows = OPN2Rows + 1 + OPN2AmRows + OPN2EnvRows;  // плюс SSG-EG / Detune 2, флажок AM и огибающая
constexpr int ExtraLabelId = 2700, ExtraSliderId = 2710, RandomButtonId = 2720, ConvertButtonId = 2721, AlgorithmViewId = 2724, EnvelopeViewId = 2725;
// Мьют 2760-2763, соло 2764-2767, значения ползунков 2770 + оператор * 9 + ряд.
constexpr int OpMuteId = 2760, OpSoloId = 2764, ValueTextId = 2770;
// Формы волны операторов YM2414 2810-2813.
constexpr int OpzWaveId = 2810;
// Поля YM2414: подписи 2820+, ползунки 2834+ (оператор * 3 + поле), списки способа задания частоты 2850-2853.
constexpr int OpzLabelId = 2820, OpzSliderId = 2834, OpzFreqModeId = 2850, OPZRows = 3;
constexpr int OpzRanges[OPZRows] = {15, 3, 7};
constexpr const TCHAR *OpzNames[OPZRows] = {_T("Fine Multiplier"), _T("EG Shift"), _T("Reverb")};
// Высота полосы со схемой алгоритма (в единицах диалога).
constexpr int AlgorithmRowDLU = 58;
// Строка LFO: подписи 2730+, ползунки 2740+ (по полю FMLfo), флажок «задать
// LFO чипа» 2732, флажки AM операторов 2750-2753.
constexpr int LfoLabelId = 2730, LfoSliderId = 2740, LfoSetChipId = 2732, AmCheckId = 2750;
// Какие поля FMLfo показываются ползунками и в каком порядке.
constexpr FMLfoField LfoSliders[] = {FMLfoAMS, FMLfoFMS, FMLfoRate, FMLfoAMD, FMLfoPMD, FMLfoWave};
constexpr int OPN2MinRow = 16;
// Выше этого ряды разъезжаются впустую: на развёрнутом окне между слайдерами
// получались пустые полосы в полсотни пикселей. Лишнюю высоту лучше оставить
// пустой под рамками.
constexpr int OPN2MaxRow = 36;
constexpr OPN2Param OperatorParams[] = {
	{0, 0, 15}, {0, 4, 7}, {1, 0, 127}, {2, 6, 3}, {2, 0, 31},
	{3, 0, 31}, {4, 0, 31}, {5, 4, 15}, {5, 0, 15},
};

template<typename Callback>
void ForEachOPN2Param(Callback callback)
{
	int id = IDC_OPN2_FIRST;
	callback(id++, Algorithm);
	callback(id++, Feedback);
	for(uint8 op = 0; op < 4; op++)
	{
		for(auto param : OperatorParams)
		{
			param.reg += 1 + op * 7;
			callback(id++, param);
		}
	}
}
} // namespace


BOOL OPLInstrDlg::OnInitDialog()
{
	DialogBase::OnInitDialog();
	if(m_isOPN2)
	{
		ForEachOPN2Param([&](int id, OPN2Param param)
		{
			GetDlgItem(id)->SendMessage(TBM_SETRANGEMAX, TRUE, param.mask);
		});

		CRect client;
		GetClientRect(client);
		m_designed = client.Size();
		const auto remember = [this](int id)
		{
			if(const CWnd *wnd = GetDlgItem(id))
			{
				CRect rect;
				wnd->GetWindowRect(rect);
				ScreenToClient(rect);
				m_designedRects[id] = rect;
			}
		};
		CreateExtraControls();
		remember(IDC_OPN2_ALGLABEL);
		remember(IDC_OPN2_FBLABEL);
		remember(IDC_OPN2_FIRST);
		remember(IDC_OPN2_FIRST + 1);
		for(int op = 0; op < 4; op++)
		{
			remember(IDC_OPN2_GROUP1 + op);
			for(int row = 0; row < OPN2Rows; row++)
			{
				remember(IDC_OPN2_LABEL1 + op * OPN2Rows + row);
				remember(IDC_OPN2_FIRST + 2 + op * OPN2Rows + row);
			}
		}
		// Минимум нарочно меньше нарисованного: вкладке сэмплов часто достаётся
		// полоса ниже диалога, и тогда нижние ряды уезжали бы за край.
		CRect algoRow(0, 0, 0, AlgorithmRowDLU);
		MapDialogRect(algoRow);
		m_minimumHeight = m_designedRects[IDC_OPN2_GROUP1].top + 24 + algoRow.Height() + OPN2LayoutRows * OPN2MinRow + 20;
		return TRUE;
	}
	CreateExtraControls();
	m_feedback.SetRange(0, 7);
	for(int op = 0; op < 2; op++)
	{
		m_attackRate[op].SetRange(0, 15);
		m_decayRate[op].SetRange(0, 15);
		m_sustainLevel[op].SetRange(0, 15);
		m_releaseRate[op].SetRange(0, 15);
		m_volume[op].SetRange(0, 63);
		m_volume[op].SetTicFreq(4);
		m_levelScaling[op].SetRange(0, 3);
		m_freqMultiplier[op].SetRange(0, 15);
	}

	return TRUE;
}


void OPLInstrDlg::OnSize(UINT type, int cx, int cy)
{
	DialogBase::OnSize(type, cx, cy);
	if(m_isOPN2)
		LayoutOPN2();
	else
		LayoutOPL();
}


CSize OPLInstrDlg::GetPreferredSize() const
{
	if(!m_isOPN2 || m_designedRects.empty())
		return m_windowSize;
	// YM2612 при 100%: ползунок ~110 диалоговых единиц, ряд ~12 — рядом с
	// редактором OPL он выглядит соразмерно, а Total Level ещё различим.
	CRect unit(0, 0, 110, 12);
	const_cast<OPLInstrDlg *>(this)->MapDialogRect(unit);
	const CRect &group = m_designedRects.at(IDC_OPN2_GROUP1);
	const CRect &label = m_designedRects.at(IDC_OPN2_LABEL1);
	const int column = 5 + label.Width() + unit.Width() + 9;
	const int rowTop = label.top - group.top;
	CRect lfoRow(0, 0, 0, 16);
	const_cast<OPLInstrDlg *>(this)->MapDialogRect(lfoRow);
	CRect algoRow(0, 0, 0, AlgorithmRowDLU);
	const_cast<OPLInstrDlg *>(this)->MapDialogRect(algoRow);
	return CSize(group.left * 2 + column * 4, group.top + lfoRow.Height() + algoRow.Height() + rowTop + OPN2LayoutRows * std::max<int>(unit.Height(), OPN2MinRow) + 20);
}


// Редактор OPL: сверху заготовки и переводы, под ними схема, ниже — один,
// выбранный на схеме оператор. Координаты заданы в единицах диалога и
// растягиваются вместе с окном; высота строк с текстом постоянная.
void OPLInstrDlg::LayoutOPL()
{
	if(!::IsWindow(m_hWnd) || m_windowSize.cx <= 0 || m_windowSize.cy <= 0 || !m_waveView.m_hWnd)
		return;
	CRect client;
	GetClientRect(client);
	const double sx = std::max(1.0, static_cast<double>(client.Width()) / m_windowSize.cx);
	const double sy = std::max(1.0, static_cast<double>(client.Height()) / m_windowSize.cy);
	HDWP batch = ::BeginDeferWindowPos(80);
	// stretch — тянуть и высоту (картинки и рамка), иначе по центру строки.
	const auto place = [&](HWND hwnd, int x, int y, int w, int h, bool show = true, bool stretch = false, int dropHeight = 0)
	{
		if(!hwnd)
			return;
		CRect r(x, y, x + w, y + h);
		MapDialogRect(r);
		int height = stretch ? mpt::saturate_round<int>(r.Height() * sy) : r.Height();
		const int top = stretch ? mpt::saturate_round<int>(r.top * sy) : mpt::saturate_round<int>((r.top + r.Height() / 2.0) * sy - height / 2.0);
		height += dropHeight;
		const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
		const int left = mpt::saturate_round<int>(r.left * sx), width = mpt::saturate_round<int>(r.Width() * sx);
		if(batch != nullptr)
			batch = ::DeferWindowPos(batch, hwnd, nullptr, left, top, width, height, flags);
		if(batch == nullptr)
			::SetWindowPos(hwnd, nullptr, left, top, width, height, flags);
	};

	place(m_preset, 6, 5, 76, 13, true, false, 250);
	place(m_randomButton, 85, 5, 36, 13);
	place(m_fourOpCheck, 126, 6, 84, 11);
	place(m_toOPN2Button, 214, 5, 46, 13);
	place(m_toOPMButton, 262, 5, 46, 13);
	place(m_toOPZButton, 310, 5, 46, 13);
	place(m_toOFM8Button, 358, 5, 46, 13);
	place(m_algorithmView, 6, 23, 398, 92, true, true);

	constexpr int panel = 119, left = 14, right = 208;
	const int shown = m_selectedOp & 1;
	const bool more = m_showAdvanced;
	const auto row = [&](int index, HWND slider, int x, int y, bool on, bool show = true)
	{
		place(slider, x + 50, y, 98, 12, on && show);
		// Подпись у строки одна на два набора ползунков.
		if(!on)
			return;
		place(m_oplLabel[index], x, y + 2, 50, 8, show);
		place(m_oplValue[index], x + 149, y + 2, 37, 8, show);
	};
	for(int op = 0; op < 2; op++)
	{
		const bool on = op == shown;
		place(m_operatorFrame[op], 6, panel, 398, more ? 179 : 107, on, true);
		row(OPLRowLevel, m_volume[op], left, panel + 34, on);
		row(OPLRowFrequency, m_freqMultiplier[op], left, panel + 49, on);
		place(m_envelopeView[op], right, panel + 12, 188, 74, on, true);
		place(m_sustain[op], right, panel + 90, 100, 10, on);
		row(OPLRowAttack, m_attackRate[op], left, panel + 108, on, more);
		row(OPLRowDecay, m_decayRate[op], left, panel + 124, on, more);
		row(OPLRowSustain, m_sustainLevel[op], left, panel + 140, on, more);
		row(OPLRowRelease, m_releaseRate[op], left, panel + 156, on, more);
		row(OPLRowKeyScale, m_levelScaling[op], right, panel + 108, on, more);
		place(m_scaleEnv[op], right, panel + 126, 180, 10, on && more);
		place(m_vibrato[op], right, panel + 141, 180, 10, on && more);
		place(m_tremolo[op], right, panel + 156, 180, 10, on && more);
		place(m_waveform[op], 0, 0, 10, 10, false);
	}
	place(m_waveView, left, panel + 12, 187, 18, true, true);
	// Обратная связь у голоса одна, у первого оператора.
	row(OPLRowFeedback, m_feedback, left, panel + 64, true, m_selectedOp == 0);
	place(m_advancedButton, left, panel + 88, 60, 13);
	place(m_additive, 0, 0, 10, 10, false);
	if(batch != nullptr)
		::EndDeferWindowPos(batch);
	Invalidate(TRUE);
}


// Крутилки нарисованы под фиксированный размер и не пользовались свободным
// местом: на широкой вкладке слайдер в 55 единиц это полсотни пикселей на
// 127 шагов Total Level. Теперь колонки операторов делят всю ширину, а ряды
// всю высоту.
void OPLInstrDlg::LayoutOPN2()
{
	if(!::IsWindow(m_hWnd) || m_designedRects.empty())
		return;
	CRect client;
	GetClientRect(client);
	if(client.Width() < 240 || client.Height() < 80)
		return;
	const bool isOPZ = m_opzExtra != nullptr;
	if(client.Size() == m_layoutSize && m_isOPM == m_layoutOPM && isOPZ == m_layoutOPZ)
		return;
	m_layoutSize = client.Size();
	m_layoutOPM = m_isOPM;
	m_layoutOPZ = isOPZ;

	// Все окна двигаются одним пакетом: по одному каждое перемещение — отдельный
	// проход через систему и перерисовка (на ~150 окнах это сотни миллисекунд).
	HDWP batch = ::BeginDeferWindowPos(160);
	const auto move = [&](HWND hwnd, int x, int y, int width, int height)
	{
		constexpr UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
		if(batch != nullptr)
			batch = ::DeferWindowPos(batch, hwnd, nullptr, x, y, width, height, flags);
		if(batch == nullptr)
			::SetWindowPos(hwnd, nullptr, x, y, width, height, flags);
	};
	const auto place = [&](int id, int x, int y, int width, int height)
	{
		if(HWND hwnd = ::GetDlgItem(m_hWnd, id))
			move(hwnd, x, y, width, height);
	};
	const CRect &group = m_designedRects[IDC_OPN2_GROUP1];
	const CRect &label = m_designedRects[IDC_OPN2_LABEL1];
	const int margin = group.left;
	const int labelWidth = label.Width();
	// Редактор заполняет своё окно, а размер окна задаёт вид сэмпла по
	// масштабу (лупы на панели): так и на полном экране размер выбирается.
	const int columnWidth = (client.Width() - margin * 2) / 4;
	const int usedWidth = columnWidth * 4;
	// Под строкой алгоритма — строка LFO, рамки операторов опускаются на неё.
	CRect lfoRow(0, 0, 0, 16);
	MapDialogRect(lfoRow);
	CRect algoRow(0, 0, 0, AlgorithmRowDLU);
	MapDialogRect(algoRow);
	const int groupTop = group.top + lfoRow.Height() + algoRow.Height();
	if(m_algorithmView.m_hWnd)
		move(m_algorithmView.m_hWnd, margin, group.top + lfoRow.Height(), std::min(usedWidth, algoRow.Height() * 6), algoRow.Height() - 4);
	const int rowTop = label.top - group.top;
	const int available = client.Height() - groupTop - 6 - rowTop - 8;
	const int opzRows = isOPZ ? OPZRows : 0;
	const int layoutRows = OPN2LayoutRows + opzRows;
	const int amRow = OPN2Rows + 1 + opzRows;
	const int rowHeight = std::max(available / layoutRows, OPN2MinRow);
	// Рамка кончается сразу под последним рядом, а не тянется до низа окна.
	const int groupHeight = rowTop + layoutRows * rowHeight + 8;

	// Верхний ряд: алгоритм и обратная связь делят ширину пополам.
	// Ползунок алгоритма начинается после своей подписи и кончается перед
	// подписью обратной связи. Раньше его ширина считалась от края окна, и он
	// наезжал на подпись Feedback, так что её не было видно.
	const CRect &algSlider = m_designedRects[IDC_OPN2_FIRST];
	CRect buttonSize(0, 0, 44, 13);
	MapDialogRect(buttonSize);
	const int buttonLeft = margin + usedWidth - buttonSize.Width();
	const int algStart = m_designedRects[IDC_OPN2_ALGLABEL].right + 6;
	const int fbLabel = std::max(margin + usedWidth / 2 + 6, algStart + 46);
	place(IDC_OPN2_FIRST, algStart, algSlider.top, std::max(fbLabel - 12 - algStart, 40), algSlider.Height());
	place(IDC_OPN2_FBLABEL, fbLabel, m_designedRects[IDC_OPN2_FBLABEL].top,
		m_designedRects[IDC_OPN2_FBLABEL].Width(), m_designedRects[IDC_OPN2_FBLABEL].Height());
	const int fbStart = fbLabel + m_designedRects[IDC_OPN2_FBLABEL].Width() + 6;
	CRect convertSize(0, 0, 50, 13);
	MapDialogRect(convertSize);
	const int convertLeft = buttonLeft - convertSize.Width() - 4;
	const int toOPLLeft = convertLeft - buttonSize.Width() - 4;
	const int toOFM8Left = toOPLLeft - buttonSize.Width() - 4;
	place(ToOFM8Id, toOFM8Left, algSlider.top - 1, buttonSize.Width(), buttonSize.Height());
	place(YMToOPLId, toOPLLeft, algSlider.top - 1, buttonSize.Width(), buttonSize.Height());
	place(IDC_OPN2_FIRST + 1, fbStart, algSlider.top, std::max(toOFM8Left - 10 - fbStart, 40), algSlider.Height());
	place(ConvertButtonId, convertLeft, algSlider.top - 1, convertSize.Width(), convertSize.Height());
	place(RandomButtonId, buttonLeft, algSlider.top - 1, buttonSize.Width(), buttonSize.Height());

	// Строка LFO: подпись, ползунок, подпись, ползунок… и флажок перед
	// общими параметрами чипа. У YM2612 общих параметров только скорость.
	{
		const int y = algSlider.top + lfoRow.Height();
		const int sliders = m_isOPM ? 6 : 3;
		CRect checkSize(0, 0, 62, 10);
		MapDialogRect(checkSize);
		int labelsWidth = 0;
		for(int i = 0; i < sliders; i++)
			labelsWidth += 34;
		CRect labelUnit(0, 0, 34, 9);
		MapDialogRect(labelUnit);
		labelsWidth = labelUnit.Width() * sliders;
		const int sliderWidth = std::max((usedWidth - labelsWidth - checkSize.Width() - 8 * sliders - 12) / sliders, 30);
		int x = margin;
		for(int i = 0; i < 6; i++)
		{
			const FMLfoField field = LfoSliders[i];
			const bool shown = i < sliders;
			if(CWnd *w = GetDlgItem(LfoLabelId + field)) w->ShowWindow(shown ? SW_SHOW : SW_HIDE);
			if(CWnd *w = GetDlgItem(LfoSliderId + field)) w->ShowWindow(shown ? SW_SHOW : SW_HIDE);
			if(!shown)
				continue;
			if(field == FMLfoRate)
			{
				place(LfoSetChipId, x, y, checkSize.Width(), checkSize.Height());
				x += checkSize.Width() + 6;
			}
			place(LfoLabelId + field, x, y + 1, labelUnit.Width(), labelUnit.Height());
			x += labelUnit.Width();
			place(LfoSliderId + field, x, y - 1, sliderWidth, algSlider.Height());
			x += sliderWidth + 8;
		}
	}

	for(int op = 0; op < 4; op++)
	{
		const int left = margin + op * columnWidth;
		place(IDC_OPN2_GROUP1 + op, left, groupTop, columnWidth - 3, groupHeight);
		{
			CRect btn(0, 0, 11, 10);
			MapDialogRect(btn);
			const int bx = left + columnWidth - 3 - 6 - btn.Width() * 2 - 2;
			place(OpSoloId + op, bx, groupTop - 1, btn.Width(), btn.Height());
			place(OpMuteId + op, bx + btn.Width() + 2, groupTop - 1, btn.Width(), btn.Height());
		}
		for(int k = 0; k < OPZRows; k++)
		{
			if(!m_opzSlider[op][k].m_hWnd)
				continue;
			m_opzLabel[op][k].ShowWindow(isOPZ ? SW_SHOW : SW_HIDE);
			m_opzSlider[op][k].ShowWindow(isOPZ ? SW_SHOW : SW_HIDE);
		}
		if(m_opzFreqMode[op].m_hWnd)
			m_opzFreqMode[op].ShowWindow(isOPZ ? SW_SHOW : SW_HIDE);
		for(int row = 0; row < layoutRows; row++)
		{
			const int y = groupTop + rowTop + row * rowHeight;
			const int sliderLeft = left + 5 + labelWidth;
			if(row > OPN2Rows && row < amRow)
			{
				// Ряды YM2414: подпись и ползунок, как у Detune 2.
				const int k = row - OPN2Rows - 1;
				place(OpzLabelId + op * OPZRows + k, left + 5, y, labelWidth, label.Height());
				place(OpzSliderId + op * OPZRows + k, sliderLeft, y - 2, std::max(left + columnWidth - 9 - sliderLeft, 30), rowHeight - 4);
				continue;
			}
			if(row == amRow)
			{
				// Флажок AM занимает весь ряд; у YM2414 ряд делят флажок AM
				// и списки: чем задана частота и форма волны.
				const int full = columnWidth - 14;
				CRect amSize(0, 0, 24, 10);
				MapDialogRect(amSize);
				const int checkW = isOPZ ? amSize.Width() : full;
				const int comboW = (full - checkW - 4) / 2;
				place(AmCheckId + op, left + 5, y - 1, checkW, label.Height() + 2);
				if(isOPZ)
					place(OpzFreqModeId + op, left + 5 + checkW, y - 3, comboW, label.Height() * 8);
				if(m_opzWave[op].m_hWnd)
				{
					place(OpzWaveId + op, left + 5 + checkW + comboW + 4, y - 3, comboW, label.Height() * 12);
					m_opzWave[op].ShowWindow(isOPZ ? SW_SHOW : SW_HIDE);
				}
				continue;
			}
			if(row > amRow)
			{
				if(row == amRow + 1)
					place(EnvelopeViewId + op, left + 5, y, columnWidth - 14, rowHeight * OPN2EnvRows - 4);
				continue;
			}
			const bool extra = row == OPN2Rows;
			CRect valueSize(0, 0, 32, 8);
			MapDialogRect(valueSize);
			const int valueW = extra ? 0 : valueSize.Width();
			place(extra ? ExtraLabelId + op : IDC_OPN2_LABEL1 + op * OPN2Rows + row, left + 5, y, labelWidth, label.Height());
			const int sliderW = std::max(left + columnWidth - 9 - sliderLeft - valueW, 30);
			place(extra ? ExtraSliderId + op : IDC_OPN2_FIRST + 2 + op * OPN2Rows + row, sliderLeft, y - 2, sliderW, rowHeight - 4);
			if(!extra)
				place(ValueTextId + op * 9 + row, sliderLeft + sliderW, y, valueW, label.Height());
		}
	}
	if(batch != nullptr)
		::EndDeferWindowPos(batch);
	Invalidate(TRUE);
}


void OPLInstrDlg::CreateExtraControls()
{
	CFont *font = GetFont();
	const CRect placeholder(0, 0, 10, 10);
	if(m_isOPN2)
	{
		for(int op = 0; op < 4; op++)
		{
			m_extraLabel[op].Create(_T("SSG-EG"), WS_CHILD | WS_VISIBLE | SS_LEFT, placeholder, this, ExtraLabelId + op);
			m_extraLabel[op].SetFont(font);
			m_extraSlider[op].Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_TOOLTIPS, placeholder, this, ExtraSliderId + op);
			m_extraSlider[op].SetRange(0, 8);
			m_amCheck[op].Create(_T("AM (LFO tremolo)"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, placeholder, this, AmCheckId + op);
			m_amCheck[op].SetFont(font);
			m_opzWave[op].Create(WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, placeholder, this, OpzWaveId + op);
			m_opzWave[op].SetFont(font);
			// Формы волны YM2414 по номерам регистра.
			for(const TCHAR *name : {_T("Sine"), _T("Sine\u00B2"), _T("Half sine"), _T("Half sine\u00B2"),
				_T("Alternating"), _T("Alternating\u00B2"), _T("Camel"), _T("Camel\u00B2")})
				m_opzWave[op].AddString(name);
			for(int k = 0; k < OPZRows; k++)
			{
				m_opzLabel[op][k].Create(OpzNames[k], WS_CHILD | SS_LEFT, placeholder, this, OpzLabelId + op * OPZRows + k);
				m_opzLabel[op][k].SetFont(font);
				m_opzSlider[op][k].Create(WS_CHILD | WS_TABSTOP | TBS_HORZ | TBS_TOOLTIPS, placeholder, this, OpzSliderId + op * OPZRows + k);
				m_opzSlider[op][k].SetRange(0, OpzRanges[k]);
			}
			m_opzFreqMode[op].Create(WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, placeholder, this, OpzFreqModeId + op);
			m_opzFreqMode[op].SetFont(font);
			for(const TCHAR *name : {_T("Ratio"), _T("Fixed Hz"), _T("Follow note"), _T("Fixed note")})
				m_opzFreqMode[op].AddString(name);
		}
		static constexpr const TCHAR *lfoNames[] = {_T("AMS"), _T("FMS"), _T(""), _T("Rate"), _T("AM Depth"), _T("PM Depth"), _T("Wave")};
		for(const FMLfoField field : LfoSliders)
		{
			m_lfoLabel[field].Create(lfoNames[field], WS_CHILD | WS_VISIBLE | SS_LEFT, placeholder, this, LfoLabelId + field);
			m_lfoLabel[field].SetFont(font);
			m_lfoSlider[field].Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_TOOLTIPS, placeholder, this, LfoSliderId + field);
		}
		m_lfoSetChip.Create(_T("Set chip LFO"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, placeholder, this, LfoSetChipId);
		m_lfoSetChip.SetFont(font);
		m_algorithmView.Create(this, AlgorithmViewId);
		for(int op = 0; op < 4; op++)
		{
			m_envelopeView[op].Create(this, EnvelopeViewId + op);
			// Перетаскивание графика двигает ползунки и правит патч как обычно.
			m_envelopeView[op].m_changed = [this, op](int ar, int d1r, int d1l, int d2r, int rr)
			{
				const auto set = [&](int row, int value) { GetDlgItem(IDC_OPN2_FIRST + 2 + op * OPN2Rows + row)->SendMessage(TBM_SETPOS, TRUE, value); };
				set(4, ar);
				set(5, d1r);
				set(6, d2r);
				set(7, d1l);
				set(8, rr);
				OPN2ParamsChanged();
			};
			m_opMuteButton[op].Create(_T("M"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, placeholder, this, OpMuteId + op);
			m_opMuteButton[op].SetFont(font);
			m_opSoloButton[op].Create(_T("S"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, placeholder, this, OpSoloId + op);
			m_opSoloButton[op].SetFont(font);
			for(int row = 0; row < 9; row++)
			{
				m_valueText[op][row].Create(_T(""), WS_CHILD | WS_VISIBLE | SS_RIGHT, placeholder, this, ValueTextId + op * 9 + row);
				m_valueText[op][row].SetFont(font);
			}
		}
	}
	// Кнопка случайного патча, место ей даёт раскладка.
	CRect button(182, 5, 182 + 32, 5 + 13);
	MapDialogRect(button);
	m_randomButton.Create(_T("Random"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, button, this, RandomButtonId);
	m_randomButton.SetFont(font);
	if(m_isOPN2)
	{
		m_convertButton.Create(_T("To YM2151"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, button, this, ConvertButtonId);
		m_convertButton.SetFont(font);
		m_toOPLButton.Create(_T("To OPL3"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | ((m_sndFile.GetType() == MOD_TYPE_MPT) ? 0 : WS_DISABLED), button, this, YMToOPLId);
		m_toOPLButton.SetFont(font);
		m_toOFM8Button.Create(_T("To OFM8"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | ((m_sndFile.GetType() == MOD_TYPE_MPT) ? 0 : WS_DISABLED), button, this, ToOFM8Id);
		m_toOFM8Button.SetFont(font);
	} else
	{
		// Перевод на чипы YM — только в MPTM: другие форматы этих чипов не знают.
		const DWORD enabled = (m_sndFile.GetType() == MOD_TYPE_MPT) ? 0 : WS_DISABLED;
		m_toOPN2Button.Create(_T("To YM2612"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | enabled, CRect(), this, 2722);
		m_toOPN2Button.SetFont(font);
		m_toOPMButton.Create(_T("To YM2151"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | enabled, CRect(), this, 2723);
		m_toOPMButton.SetFont(font);
		m_toOPZButton.Create(_T("To YM2414"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | enabled, CRect(), this, ToOPZId);
		m_toOPZButton.SetFont(font);
		m_toOFM8Button.Create(_T("To OFM8"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | enabled, CRect(), this, ToOFM8Id);
		m_toOFM8Button.SetFont(font);
		for(int op = 0; op < 2; op++)
		{
			m_envelopeView[op].m_changed = [this, op](int ar, int dr, int sl, int, int rr)
			{
				// Ползунки OPL перевёрнуты: вверху быстрее / громче.
				m_attackRate[op].SetPos(15 - ar);
				m_decayRate[op].SetPos(15 - dr);
				m_sustainLevel[op].SetPos(15 - sl);
				m_releaseRate[op].SetPos(15 - rr);
				ParamsChanged();
			};
		}
		m_envelopeView[1].Create(this, EnvelopeViewId + 1);
		m_envelopeView[0].Create(this, EnvelopeViewId);
		m_algorithmView.Create(this, AlgorithmViewId);
		m_algorithmView.m_selectOperator = [this](int op)
		{
			m_selectedOp = op;
			ShowOPLPatch();
		};
		m_algorithmView.m_connect = [this](int connections) { SetOPLConnections(connections); };
		m_waveView.Create(this, WaveViewId);
		m_waveView.m_changed = [this](int wave)
		{
			m_waveform[m_selectedOp & 1].SetCurSel(wave);
			ParamsChanged();
		};
		static constexpr const TCHAR *rowNames[OPLRowCount] = {_T("Volume"), _T("Frequency"), _T("Feedback"), _T("Attack"), _T("Decay"), _T("Sustain level"), _T("Release"), _T("Key scaling")};
		for(int row = 0; row < OPLRowCount; row++)
		{
			m_oplLabel[row].Create(rowNames[row], WS_CHILD | WS_VISIBLE | SS_LEFT, placeholder, this);
			m_oplLabel[row].SetFont(font);
			m_oplValue[row].Create(_T(""), WS_CHILD | WS_VISIBLE | SS_RIGHT, placeholder, this);
			m_oplValue[row].SetFont(font);
		}
		m_fourOpCheck.Create(_T("Four operators (OPL3)"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_CHECKBOX | enabled, placeholder, this, FourOpId);
		m_fourOpCheck.SetFont(font);
		m_advancedButton.Create(_T("Advanced"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, placeholder, this, AdvancedId);
		m_advancedButton.SetFont(font);
		m_preset.Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, CRect(0, 0, 100, 250), this, PresetId);
		m_preset.SetFont(font);
		m_preset.AddString(_T("Presets"));
		for(const auto &preset : OPLPresets)
			m_preset.AddString(preset.name);
		m_preset.SetCurSel(0);
		for(CWnd *child = GetWindow(GW_CHILD); child != nullptr; child = child->GetWindow(GW_HWNDNEXT))
		{
			CString caption;
			child->GetWindowText(caption);
			if(caption == _T("Modulator"))
				m_operatorFrame[0] = child->m_hWnd;
			else if(caption == _T("Carrier"))
				m_operatorFrame[1] = child->m_hWnd;
		}
	}
}


// Перевод пересоздаёт редактор (у FM-чипов он другой), поэтому сообщение
// посылается, а не отправляется: иначе диалог удалился бы посреди своего же
// обработчика нажатия.
void OPLInstrDlg::OnConvertChip()
{
	m_parent.PostMessage(WM_MOD_VIEWMSG, VIEWMSG_CONVERTFM, 0);
}


void OPLInstrDlg::OnOPLToOPN2()
{
	m_parent.PostMessage(WM_MOD_VIEWMSG, VIEWMSG_CONVERTFM, 1);
}


void OPLInstrDlg::OnOPLToOPM()
{
	m_parent.PostMessage(WM_MOD_VIEWMSG, VIEWMSG_CONVERTFM, 2);
}


void OPLInstrDlg::OnOPLToOPZ()
{
	m_parent.PostMessage(WM_MOD_VIEWMSG, VIEWMSG_CONVERTFM, 3);
}


void OPLInstrDlg::OnYMToOPL()
{
	m_parent.PostMessage(WM_MOD_VIEWMSG, VIEWMSG_CONVERTFM, 4);
}


void OPLInstrDlg::OnToOFM8()
{
	m_parent.PostMessage(WM_MOD_VIEWMSG, VIEWMSG_CONVERTFM, 5);
}


// Соединение операторов: бит 0 — первая половина голоса, бит 1 — вторая.
void OPLInstrDlg::SetOPLConnections(int connections)
{
	if(!m_patch)
		return;
	PrepareUndo();
	const auto set = [](OPLPatch &patch, bool additive)
	{
		patch[10] = static_cast<uint8>((patch[10] & ~OPL::CONNECTION_BIT) | (additive ? OPL::CONNECTION_BIT : 0));
	};
	{
		CriticalSection cs;
		set(*m_patch, (connections & 1) != 0);
		if(m_oplPair && *m_oplPair)
		{
			OPLPatch pair = **m_oplPair;
			set(pair, (connections & 2) != 0);
			*m_oplPair = std::make_shared<OPLPatch>(pair);
		}
	}
	ShowOPLPatch();
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
}


void OPLInstrDlg::OnAdvanced()
{
	m_showAdvanced = m_advancedButton.GetCheck() != BST_UNCHECKED;
	m_layoutAdvanced = m_showAdvanced;
	LayoutOPL();
}


void OPLInstrDlg::OnPreset()
{
	const int index = m_preset.GetCurSel() - 1;
	m_preset.SetCurSel(0);
	if(!m_patch || index < 0 || index >= static_cast<int>(std::size(OPLPresets)))
		return;
	PrepareUndo();
	{
		CriticalSection cs;
		const uint8 reserved = (*m_patch)[11];
		*m_patch = OPLPresets[index].patch;
		(*m_patch)[11] = reserved;
		if(m_oplPair)
			m_oplPair->reset();
		if(m_oplExtra)
			*m_oplExtra = NoOPLVoiceExtra;
	}
	m_selectedOp = 1;
	ShowOPLPatch();
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
}


const OPLPatch &OPLInstrDlg::ShownPatch() const
{
	return (m_secondPair && m_oplPair && *m_oplPair) ? **m_oplPair : *m_patch;
}


// Записать показанную половину голоса. Скорость отпускания, которую задал
// перевод с YM, уступает ползунку, как только его двинули.
void OPLInstrDlg::StorePatch(const OPLPatch &patch)
{
	const OPLPatch old = ShownPatch();
	PrepareUndo();
	{
		CriticalSection cs;
		if(m_secondPair && m_oplPair && *m_oplPair)
			*m_oplPair = std::make_shared<OPLPatch>(patch);
		else
			*m_patch = patch;
		for(int op = 0; op < 2 && m_oplExtra; op++)
		{
			if((patch[6 + op] ^ old[6 + op]) & OPL::RELEASE_MASK)
				(*m_oplExtra)[op + (m_secondPair ? 2 : 0)] = OPLReleaseKeep;
		}
	}
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
}


void OPLInstrDlg::OnFourOperators()
{
	if(!m_patch || !m_oplPair)
		return;
	PrepareUndo();
	{
		CriticalSection cs;
		if(*m_oplPair)
		{
			m_oplPair->reset();
		} else
		{
			// Новая пара — копия первой, складывается с ней и пока молчит:
			// звук меняется только с первым движением ползунка.
			OPLPatch pair = *m_patch;
			pair[10] = OPL::CONNECTION_BIT;
			pair[3] |= OPL::TOTAL_LEVEL_MASK;
			*m_oplPair = std::make_shared<OPLPatch>(pair);
		}
		if(m_oplExtra)
			(*m_oplExtra)[2] = (*m_oplExtra)[3] = OPLReleaseKeep;
	}
	ShowOPLPatch();
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
}


// Случайный, но почти всегда звучащий патч: несущие операторы громкие,
// модуляторы тише, атака быстрая, множители чаще маленькие.
void OPLInstrDlg::Randomize()
{
	static std::mt19937 rng{std::random_device{}()};
	const auto rnd = [](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
	const auto multiplier = [&]() { return rnd(0, 3) < 3 ? rnd(0, 4) : rnd(0, 15); };

	if(m_isOPN2 && m_opn2Patch)
	{
		// Операторы, которые идут на выход при каждом из восьми алгоритмов (бит 0 — оператор 1).
		static constexpr uint8 carriers[] = {0x08, 0x08, 0x08, 0x08, 0x0A, 0x0E, 0x0E, 0x0F};
		OPN2Patch patch = *m_opn2Patch;
		const int algorithm = rnd(0, 7);
		patch[0] = static_cast<uint8>(algorithm | (rnd(0, 6) << 3));
		for(int op = 0; op < 4; op++)
		{
			const int base = 1 + op * 7;
			const bool carrier = (carriers[algorithm] >> op) & 1;
			patch[base + 0] = static_cast<uint8>((rnd(0, 7) << 4) | multiplier());
			patch[base + 1] = static_cast<uint8>(carrier ? rnd(0, 18) : rnd(12, 60));
			patch[base + 2] = static_cast<uint8>((rnd(0, 3) << 6) | rnd(20, 31));
			patch[base + 3] = static_cast<uint8>(rnd(0, 20));
			patch[base + 4] = static_cast<uint8>(rnd(0, 12) | (m_isOPM && rnd(0, 3) == 0 ? rnd(1, 3) << 6 : 0));
			patch[base + 5] = static_cast<uint8>((rnd(0, 15) << 4) | rnd(3, 15));
			patch[base + 6] = static_cast<uint8>(!m_isOPM && rnd(0, 7) == 0 ? (8 | rnd(0, 7)) : 0);
		}
		PrepareUndo();
		*m_opn2Patch = patch;
		if(m_opzTrack)
			*m_opzTrack = {};
		if(m_fmLfo)
		{
			// Случайный патч чаще без LFO, иногда с лёгким вибрато.
			(*m_fmLfo)[FMLfoAMS] = 0;
			(*m_fmLfo)[FMLfoFMS] = static_cast<uint8>(rnd(0, 4) == 0 ? rnd(1, 3) : 0);
			SetPatch(*m_opn2Patch, m_isOPM, *m_fmLfo, m_opMute, m_opzExtra, m_opzTrack);
		}
		m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
	} else if(!m_isOPN2 && m_patch)
	{
		OPLPatch patch{{}};
		patch[11] = ShownPatch()[11];
		const bool additive = rnd(0, 3) == 0;
		patch[10] = static_cast<uint8>((rnd(0, 6) << 1) | (additive ? OPL::CONNECTION_BIT : 0));
		for(int op = 0; op < 2; op++)
		{
			// Байт 0 — модулятор, 1 — несущий; в аддитивном режиме звучат оба.
			const bool audible = additive || op == 1;
			uint8 flags = static_cast<uint8>(multiplier());
			if(rnd(0, 1)) flags |= OPL::SUSTAIN_ON;
			if(rnd(0, 3) == 0) flags |= OPL::KSR;
			if(rnd(0, 5) == 0) flags |= OPL::VIBRATO_ON;
			if(rnd(0, 7) == 0) flags |= OPL::TREMOLO_ON;
			patch[op] = flags;
			patch[2 + op] = static_cast<uint8>((audible ? rnd(0, 10) : rnd(5, 45)) | (rnd(0, 3) << 6));
			patch[4 + op] = static_cast<uint8>((rnd(9, 15) << 4) | rnd(1, 15));
			patch[6 + op] = static_cast<uint8>((rnd(0, 15) << 4) | rnd(2, 12));
			patch[8 + op] = static_cast<uint8>(rnd(0, 3) == 0 ? rnd(1, 7) : 0);
		}
		StorePatch(patch);
		ShowOPLPatch();
	}
}


BOOL OPLInstrDlg::PreTranslateMessage(MSG *pMsg)
{
	if(pMsg)
	{
		// Forward key presses and drag&drop support to parent editor
		if(pMsg->message == WM_SYSKEYUP || pMsg->message == WM_KEYUP ||
			pMsg->message == WM_SYSKEYDOWN || pMsg->message == WM_KEYDOWN ||
			pMsg->message == WM_DROPFILES || pMsg->message == WM_XBUTTONUP)
		{
			if(pMsg->hwnd == m_hWnd)
			{
				pMsg->hwnd = m_parent.m_hWnd;
			}
			if(m_parent.PreTranslateMessage(pMsg))
			{
				return TRUE;
			}
		} else if(pMsg->message == WM_CHAR)
		{
			// Avoid Windows sounds on note key repeats
			if(HIWORD(pMsg->lParam) & 0x4000)
				return TRUE;
		}
	}
	return DialogBase::PreTranslateMessage(pMsg);
}


LRESULT OPLInstrDlg::OnDragonDropping(WPARAM wParam, LPARAM lParam)
{
	return m_parent.SendMessage(WM_MOD_DRAGONDROPPING, wParam, lParam);
}


// Swap OPL Key Scale Level bits for a "human-readable" value.
static uint8 KeyScaleLevel(uint8 kslVolume)
{
	static constexpr uint8 KSLFix[4] = { 0x00, 0x80, 0x40, 0xC0 };
	return KSLFix[kslVolume >> 6];
}


void OPLInstrDlg::SetEnabled(bool enabled)
{
	// Прежде здесь каждому контролу делалось EnableWindow: на ~150 окнах это 100+ мс
	// при каждом показе и скрытии, и заодно включались контролы, выключенные нарочно
	// (общий LFO без флажка, перевод чипа вне MPTM). Скрытого окна и так не достать
	// ни мышью, ни Tab; фокус из него уводим сами.
	const bool shown = (GetStyle() & WS_VISIBLE) != 0;
	if(!enabled)
	{
		if(const HWND focus = ::GetFocus(); focus != nullptr && ::IsChild(m_hWnd, focus))
		{
			m_lastFocusItem = focus;
			GetParent()->SetFocus();
		}
		if(shown)
			ShowWindow(SW_HIDE);
		return;
	}
	if(!shown)
		ShowWindow(SW_SHOW);

	if(enabled && !IsChild(GetFocus()))
	{
		if(::IsChild(m_hWnd, m_lastFocusItem))
			::SetFocus(m_lastFocusItem);
		else
			NextDlgCtrl();
	}
}


void OPLInstrDlg::SetPatch(OPLPatch &patch, std::shared_ptr<const OPLPatch> *pair, OPLVoiceExtra *release)
{
	// Другой инструмент: выбран последний оператор, он слышен всегда.
	if(m_patch != &patch)
		m_selectedOp = (pair && *pair) ? 3 : 1;
	m_patch = &patch;
	m_oplPair = pair;
	m_oplExtra = release;
	ShowOPLPatch();
}


void OPLInstrDlg::ShowOPLPatch()
{
	const bool fourOp = m_oplPair && *m_oplPair;
	if(!fourOp)
		m_selectedOp &= 1;
	m_secondPair = m_selectedOp >= 2;
	const OPLPatch &patch = ShownPatch();
	SetRedraw(FALSE);

	m_fourOpCheck.SetCheck(fourOp ? BST_CHECKED : BST_UNCHECKED);
	m_additive.SetCheck((patch[10] & OPL::CONNECTION_BIT) ? BST_CHECKED : BST_UNCHECKED);
	m_feedback.SetPos((patch[10] & OPL::FEEDBACK_MASK) >> 1);
	for(int op = 0; op < 2; op++)
	{
		m_attackRate[op].SetPos(15 - (patch[4 + op] >> 4));
		m_decayRate[op].SetPos(15 - (patch[4 + op] & 0x0F));
		m_sustainLevel[op].SetPos(15 - (patch[6 + op] >> 4));
		m_releaseRate[op].SetPos(15 - (patch[6 + op] & 0x0F));
		m_volume[op].SetPos(63 - (patch[2 + op] & OPL::TOTAL_LEVEL_MASK));
		m_levelScaling[op].SetPos(KeyScaleLevel(patch[2 + op]) >> 6);
		m_freqMultiplier[op].SetPos(patch[0 + op] & OPL::MULTIPLE_MASK);

		m_sustain[op].SetCheck((patch[0 + op] & OPL::SUSTAIN_ON) ? BST_CHECKED : BST_UNCHECKED);
		m_scaleEnv[op].SetCheck((patch[0 + op] & OPL::KSR) ? BST_CHECKED : BST_UNCHECKED);
		m_vibrato[op].SetCheck((patch[0 + op] & OPL::VIBRATO_ON) ? BST_CHECKED : BST_UNCHECKED);
		m_tremolo[op].SetCheck((patch[0 + op] & OPL::TREMOLO_ON) ? BST_CHECKED : BST_UNCHECKED);

		const auto waveform = patch[8 + op];
		const int numWaveforms = (m_sndFile.GetType() == MOD_TYPE_S3M && waveform < 4) ? 4 : 8;
		if(numWaveforms != m_waveform[op].GetCount())
		{
			m_waveform[op].ResetContent();
			for(int i = 0; i < numWaveforms; i++)
			{
				m_waveform[op].AddString(OPLWaveNames[i]);
			}
		}
		m_waveform[op].SetCurSel(waveform);
	}
	UpdateOPLHelp(patch);
	if(m_layoutOp != m_selectedOp || m_layoutAdvanced != m_showAdvanced)
	{
		m_layoutOp = m_selectedOp;
		m_layoutAdvanced = m_showAdvanced;
		m_advancedButton.SetCheck(m_showAdvanced ? BST_CHECKED : BST_UNCHECKED);
		LayoutOPL();
	}
	SetRedraw(TRUE);
	RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}


void OPLInstrDlg::SetPatch(OPN2Patch &patch, bool opm, FMLfo &lfo, uint8 *opMute, OPZExtra *opz, OPZTrack *opzTrack)
{
	m_opzExtra = opz;
	m_opzTrack = opz ? opzTrack : nullptr;
	if(opMute != m_opMute)
	{
		// Другой инструмент: соло сбрасывается, мьют берётся из сэмпла.
		m_opMute = opMute;
		m_soloBits = 0;
		m_muteBits = opMute ? (*opMute & 0x0F) : 0;
		for(int op = 0; op < 4; op++)
		{
			if(m_opMuteButton[op].m_hWnd)
				m_opMuteButton[op].SetCheck((m_muteBits >> op) & 1 ? BST_CHECKED : BST_UNCHECKED);
			if(m_opSoloButton[op].m_hWnd)
				m_opSoloButton[op].SetCheck(BST_UNCHECKED);
		}
	}
	// Ползунки при TBM_SETPOS/SetRange рисуются сразу, каждый отдельно; рисуем один раз в конце.
	SetRedraw(FALSE);
	SetDlgItemText(2558, opz ? _T("YM2414 / OPZ") : opm ? _T("YM2151 / OPM") : _T("YM2612 / OPN2"));
	m_isOPM = opm;
	UpdateOperatorHelp(patch);
	if(m_convertButton.m_hWnd)
		m_convertButton.SetWindowText(opm ? _T("To YM2612") : _T("To YM2151"));
	m_isOPM = opm;
	ForEachOPN2Param([&](int id, OPN2Param param)
	{
		GetDlgItem(id)->SendMessage(TBM_SETPOS, TRUE, (patch[param.reg] >> param.shift) & param.mask);
	});
	UpdateFrequencySliders(patch);
	for(int op = 0; op < 4; op++)
	{
		if(!m_extraSlider[op].m_hWnd)
			continue;
		if(opm)
		{
			// YM2151: Detune 2, два старших бита регистра D2R.
			m_extraLabel[op].SetWindowText(_T("Detune 2"));
			m_extraSlider[op].SetRange(0, 3, TRUE);
			m_extraSlider[op].SetPos(patch[1 + op * 7 + 4] >> 6);
		} else
		{
			// YM2612: SSG-EG. 0 — выключен, 1–8 — режимы 0–7 (с битом включения).
			const uint8 ssg = patch[1 + op * 7 + 6];
			m_extraLabel[op].SetWindowText(_T("SSG-EG"));
			m_extraSlider[op].SetRange(0, 8, TRUE);
			m_extraSlider[op].SetPos((ssg & 8) ? (ssg & 7) + 1 : 0);
		}
	}
	for(int op = 0; op < 4; op++)
	{
		if(m_amCheck[op].m_hWnd)
			m_amCheck[op].SetCheck((patch[1 + op * 7 + 3] & 0x80) ? BST_CHECKED : BST_UNCHECKED);
		if(m_amCheck[op].m_hWnd)
			m_amCheck[op].SetWindowText(opz ? _T("AM") : _T("AM (LFO tremolo)"));
		if(m_opzWave[op].m_hWnd)
		{
			m_opzWave[op].SetCurSel(opz ? ((*opz)[op] >> 4) & 7 : 0);
			m_opzWave[op].ShowWindow(opz ? SW_SHOW : SW_HIDE);
		}
		if(m_opzFreqMode[op].m_hWnd)
		{
			m_opzFreqMode[op].SetCurSel(opz ? GetFrequencyMode(patch, m_opzTrack, op) : OPZRatio);
			const uint8 values[OPZRows] = {
				static_cast<uint8>(opz ? (*opz)[op] & 15 : 0),
				static_cast<uint8>(opz ? (*opz)[4 + op] >> 6 : 0),
				static_cast<uint8>(opz ? (*opz)[4 + op] & 7 : 0)};
			for(int k = 0; k < OPZRows; k++)
				m_opzSlider[op][k].SetPos(values[k]);
		}
	}
	if(m_lfoSlider[FMLfoAMS].m_hWnd)
	{
		m_lfoLabel[FMLfoFMS].SetWindowText(opm ? _T("PMS") : _T("FMS"));
		const int ranges[FMLfoFields] = {3, 7, 0, opm ? 255 : 7, 127, 127, 3};
		for(const FMLfoField field : LfoSliders)
		{
			m_lfoSlider[field].SetRange(0, ranges[field], TRUE);
			m_lfoSlider[field].SetPos(lfo[field]);
		}
		m_lfoSetChip.SetCheck((lfo[FMLfoFlags] & FMLfoSetChip) ? BST_CHECKED : BST_UNCHECKED);
	}
	m_fmLfo = &lfo;
	m_opn2Patch = &patch;
	UpdateLfoEnable();
	if(m_isOPN2)
		LayoutOPN2();
	SetRedraw(TRUE);
	RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}


OPLInstrDlg::OPZFrequencyMode OPLInstrDlg::GetFrequencyMode(const OPN2Patch &patch, const OPZTrack *track, int op)
{
	if(!track || !(patch[1 + op * 7 + 2] & 0x20))
		return OPZRatio;
	switch((*track)[op * 4])
	{
	case OPZTrackOff: return OPZFixedHz;
	case OPZTrackFixedNote: return OPZFixedNote;
	default: return OPZFollowNote;
	}
}


// Высота оператора при смене способа сохраняется, где это возможно.
void OPLInstrDlg::ChangeFrequencyMode(int op, OPZFrequencyMode from, OPZFrequencyMode to, OPN2Patch &patch, OPZExtra &opz, OPZTrack &track)
{
	uint8 *reg = &patch[1 + op * 7];
	const int mul = reg[0] & 15, fine = opz[op] & 15;
	const int oldNote = static_cast<int8>(track[op * 4 + 1]), oldPitch = OPZTrackPitch(track, op);
	const auto setSemitones = [&](double semitones, int low, int high)
	{
		const int note = std::clamp(mpt::saturate_round<int>(semitones), low, high);
		SetOPZTrack(track, op, note, std::clamp(mpt::saturate_round<int>((semitones - note) * 128.0), -128, 128));
	};
	reg[2] = static_cast<uint8>((reg[2] & ~0x20) | (to != OPZRatio ? 0x20 : 0));
	track[op * 4] = to == OPZFollowNote ? OPZTrackNote : to == OPZFixedNote ? OPZTrackFixedNote : OPZTrackOff;
	switch(to)
	{
	case OPZFollowNote:
		setSemitones(from == OPZRatio ? 12.0 * std::log2((mul ? mul : 0.5) * (1.0 + fine / 16.0)) : 0.0, -128, 127);
		break;
	case OPZFixedNote:
		// 57 — ля 440 Гц.
		if(from == OPZFixedHz)
			setSemitones(57.0 + 12.0 * std::log2((((mul ? mul << 4 : 8) | fine) << ((reg[0] >> 4) & 7)) / 440.0), 0, 119);
		else
			SetOPZTrack(track, op, 57, 0);
		break;
	case OPZFixedHz:
		if(from == OPZFixedNote)
		{
			int value = mpt::saturate_round<int>(440.0 * std::pow(2.0, (oldNote - 57) / 12.0 + oldPitch / 1536.0)), range = 0;
			value = std::clamp(value, 8, 0xFF << 7);
			while(value > 0xFF)
			{
				value >>= 1;
				range++;
			}
			reg[0] = static_cast<uint8>((range << 4) | (value >> 4));
			opz[op] = static_cast<uint8>((opz[op] & 0x70) | (value & 15));
		}
		SetOPZTrack(track, op, 0, 0);
		break;
	case OPZRatio:
		SetOPZTrack(track, op, 0, 0);
		break;
	}
}


void OPLInstrDlg::UpdateFrequencySliders(const OPN2Patch &patch)
{
	const auto set = [this](int op, int row, int low, int high, int value)
	{
		CWnd *slider = GetDlgItem(IDC_OPN2_FIRST + 2 + op * OPN2Rows + row);
		// Значение из файла может быть шире обычного хода: ползунок его не урезает.
		slider->SendMessage(TBM_SETRANGEMIN, FALSE, std::min(low, value));
		slider->SendMessage(TBM_SETRANGEMAX, FALSE, std::max(high, value));
		slider->SendMessage(TBM_SETPOS, TRUE, value);
	};
	for(int op = 0; op < 4; op++)
	{
		const auto mode = GetFrequencyMode(patch, m_opzTrack, op);
		const bool tracked = mode == OPZFollowNote || mode == OPZFixedNote;
		if(tracked)
		{
			const int note = static_cast<int8>((*m_opzTrack)[op * 4 + 1]);
			set(op, 0, mode == OPZFixedNote ? 0 : -48, mode == OPZFixedNote ? 119 : 48, note);
			set(op, 1, -128, 128, OPZTrackPitch(*m_opzTrack, op));
		} else
		{
			const uint8 reg = patch[1 + op * 7];
			set(op, 0, 0, 15, reg & 15);
			set(op, 1, 0, 7, (reg >> 4) & 7);
		}
		// Тонкий множитель у такого оператора занят частотой ноты.
		if(m_opzSlider[op][0].m_hWnd)
		{
			m_opzSlider[op][0].SetPos(m_opzExtra ? (*m_opzExtra)[op] & 15 : 0);
			m_opzSlider[op][0].EnableWindow(!tracked);
		}
	}
}


// Общие параметры LFO доступны, только когда инструмент их задаёт.
void OPLInstrDlg::UpdateLfoEnable()
{
	if(!m_lfoSetChip.m_hWnd)
		return;
	const bool setChip = m_lfoSetChip.GetCheck() != BST_UNCHECKED;
	for(const FMLfoField field : {FMLfoRate, FMLfoAMD, FMLfoPMD, FMLfoWave})
	{
		// Подписи не выключаем: выключенный текст тёмная тема рисует системным
		// «выдавленным» шрифтом; выключенный ползунок и так виден.
		m_lfoSlider[field].EnableWindow(setChip);
	}
}


void OPLInstrDlg::OnExtraClicked(UINT)
{
	UpdateLfoEnable();
	ParamsChanged();
}


void OPLInstrDlg::OPN2ParamsChanged()
{
	if(!m_opn2Patch)
		return;
	OPN2Patch patch = *m_opn2Patch;
	OPZTrack track = m_opzTrack ? *m_opzTrack : OPZTrack{};
	ForEachOPN2Param([&](int id, OPN2Param param)
	{
		if(const int index = id - IDC_OPN2_FIRST - 2; index >= 0 && index % OPN2Rows < 2)
		{
			const int op = index / OPN2Rows;
			if(const auto mode = GetFrequencyMode(*m_opn2Patch, m_opzTrack, op); mode == OPZFollowNote || mode == OPZFixedNote)
			{
				const int pos = static_cast<int>(GetDlgItem(id)->SendMessage(TBM_GETPOS));
				if(index % OPN2Rows == 0)
					SetOPZTrack(track, op, pos, OPZTrackPitch(track, op));
				else
					SetOPZTrack(track, op, static_cast<int8>(track[op * 4 + 1]), pos);
				return;
			}
		}
		const auto value = GetDlgItem(id)->SendMessage(TBM_GETPOS);
		patch[param.reg] = static_cast<uint8>((patch[param.reg] & ~(param.mask << param.shift)) | (value << param.shift));
	});
	for(int op = 0; op < 4; op++)
	{
		if(!m_extraSlider[op].m_hWnd)
			continue;
		const int value = m_extraSlider[op].GetPos();
		if(m_isOPM)
			patch[1 + op * 7 + 4] = static_cast<uint8>((patch[1 + op * 7 + 4] & 0x3F) | ((value & 3) << 6));
		else
			patch[1 + op * 7 + 6] = static_cast<uint8>(value > 0 ? (8 | ((value - 1) & 7)) : 0);
	}
	for(int op = 0; op < 4; op++)
	{
		if(!m_amCheck[op].m_hWnd)
			continue;
		uint8 &reg = patch[1 + op * 7 + 3];
		reg = static_cast<uint8>((reg & 0x7F) | (m_amCheck[op].GetCheck() != BST_UNCHECKED ? 0x80 : 0));
	}
	FMLfo lfo = m_fmLfo ? *m_fmLfo : DefaultFMLfo;
	if(m_lfoSlider[FMLfoAMS].m_hWnd)
	{
		for(const FMLfoField field : LfoSliders)
			lfo[field] = static_cast<uint8>(m_lfoSlider[field].GetPos());
		lfo[FMLfoFlags] = static_cast<uint8>((lfo[FMLfoFlags] & ~FMLfoSetChip) | (m_lfoSetChip.GetCheck() != BST_UNCHECKED ? FMLfoSetChip : 0));
	}
	OPZExtra opz = m_opzExtra ? *m_opzExtra : OPZExtra{};
	bool modeChanged = false;
	if(m_opzExtra)
	{
		for(int op = 0; op < 4; op++)
		{
			const int wave = m_opzWave[op].m_hWnd ? m_opzWave[op].GetCurSel() : -1;
			if(wave >= 0)
				opz[op] = static_cast<uint8>((opz[op] & 0x0F) | ((wave & 7) << 4));
			if(m_opzFreqMode[op].m_hWnd)
			{
				opz[op] = static_cast<uint8>((opz[op] & 0x70) | (m_opzSlider[op][0].GetPos() & 15));
				opz[4 + op] = static_cast<uint8>(((m_opzSlider[op][1].GetPos() & 3) << 6) | (m_opzSlider[op][2].GetPos() & 7));
				const auto oldMode = GetFrequencyMode(*m_opn2Patch, m_opzTrack, op);
				const auto newMode = static_cast<OPZFrequencyMode>(std::clamp(m_opzFreqMode[op].GetCurSel(), 0, 3));
				if(m_opzTrack && newMode != oldMode)
				{
					ChangeFrequencyMode(op, oldMode, newMode, patch, opz, track);
					modeChanged = true;
				}
			}
		}
	}
	if(patch != *m_opn2Patch || (m_fmLfo && lfo != *m_fmLfo) || (m_opzExtra && opz != *m_opzExtra) || (m_opzTrack && track != *m_opzTrack))
	{
		PrepareUndo();
		*m_opn2Patch = patch;
		if(m_fmLfo)
			*m_fmLfo = lfo;
		if(m_opzExtra)
			*m_opzExtra = opz;
		if(m_opzTrack)
			*m_opzTrack = track;
		m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
	}
	if(modeChanged)
		UpdateFrequencySliders(patch);
	// После записи: подписи YM2414 зависят от тонкого множителя.
	UpdateOperatorHelp(patch);
}


void OPLInstrDlg::ParamsChanged()
{
	if(m_isOPN2)
	{
		OPN2ParamsChanged();
		return;
	}
	if(!m_patch)
		return;
	OPLPatch patch{{}};
	patch[11] = ShownPatch()[11];
	if(m_additive.GetCheck() != BST_UNCHECKED) patch[10] |= OPL::CONNECTION_BIT;
	patch[10] |= static_cast<uint8>(m_feedback.GetPos() << 1);
	for(int op = 0; op < 2; op++)
	{
		patch[op] = static_cast<uint8>(m_freqMultiplier[op].GetPos());
		if(m_sustain[op].GetCheck() != BST_UNCHECKED) patch[op] |= OPL::SUSTAIN_ON;
		if(m_scaleEnv[op].GetCheck() != BST_UNCHECKED) patch[op] |= OPL::KSR;
		if(m_vibrato[op].GetCheck() != BST_UNCHECKED) patch[op] |= OPL::VIBRATO_ON;
		if(m_tremolo[op].GetCheck() != BST_UNCHECKED) patch[op] |= OPL::TREMOLO_ON;
		patch[2 + op] = static_cast<uint8>((63 - m_volume[op].GetPos()) | KeyScaleLevel(static_cast<uint8>(m_levelScaling[op].GetPos() << 6)));
		patch[4 + op] = static_cast<uint8>(((15 - m_attackRate[op].GetPos()) << 4) | (15 - m_decayRate[op].GetPos()));
		patch[6 + op] = static_cast<uint8>(((15 - m_sustainLevel[op].GetPos()) << 4) | (15 - m_releaseRate[op].GetPos()));
		patch[8 + op] = static_cast<uint8>(m_waveform[op].GetCurSel());
	}

	UpdateOPLHelp(patch);
	if(ShownPatch() != patch)
		StorePatch(patch);
}


CString OPLInstrDlg::GetToolTipText(UINT id, HWND) const
{
	static constexpr const char *feedback[] = {"disabled", "\xCF\x80/16", "\xCF\x80/8", "\xCF\x80/4", "\xCF\x80/2", "\xCF\x80", "2\xCF\x80", "4\xCF\x80"};
	static constexpr const TCHAR *ksl[] = {_T("disabled"), _T("1.5 dB / octave"), _T("3 dB / octave"), _T("6 dB / octave")};

	CString text;
	const CWnd *wnd = GetDlgItem(static_cast<int>(id));
	const CSliderCtrl *slider = static_cast<const CSliderCtrl *>(wnd);
	if(id >= ExtraSliderId && id < ExtraSliderId + 4 && slider != nullptr)
	{
		const int pos = slider->GetPos();
		if(m_isOPM)
			return _T("Detune 2: ") + mpt::cfmt::val(pos);
		// Форма огибающей SSG-EG по режимам 0-7.
		static constexpr const TCHAR *shapes[] = {_T("\\\\ repeat"), _T("\\___ once"), _T("\\/\\/ alternate"), _T("\\--- hold"),
			_T("//// repeat"), _T("/___ once, then silent"), _T("/\\/\\ alternate"), _T("/--- hold")};
		if(pos == 0)
			return _T("SSG-EG off");
		return _T("SSG-EG mode ") + mpt::cfmt::val(pos - 1) + _T(": ") + CString(shapes[(pos - 1) & 7]);
	}
	if(id >= OpzFreqModeId && id < OpzFreqModeId + 4)
	{
		static constexpr const TCHAR *modes[] = {
			_T("Ratio: the frequency is a multiple of the channel's note."),
			_T("Fixed Hz: the same frequency for every note."),
			_T("Follow note: the channel's note plus semitones, taken when the note starts. Slides do not move it."),
			_T("Fixed note: always plays this note.")};
		return modes[std::clamp(m_opzFreqMode[id - OpzFreqModeId].GetCurSel(), 0, 3)];
	}
	if(id == RandomButtonId)
		return _T("Random patch (undo with Ctrl+Z)");
	if(id == 2722)
		return _T("Move this OPL instrument to the YM2612 (undo with Ctrl+Z)");
	if(id == 2723)
		return _T("Move this OPL instrument to the YM2151 (undo with Ctrl+Z)");
	if(id == ToOPZId)
		return _T("Move this OPL instrument to the YM2414: it has some of the OPL waveforms (undo with Ctrl+Z)");
	if(id == YMToOPLId)
		return _T("Move this instrument to the OPL3 as a four-operator voice (undo with Ctrl+Z)");
	if(id == ToOFM8Id)
		return _T("Move this instrument to OFM8, the eight-operator synthesizer of OpenFMT (undo with Ctrl+Z)");
	if(id == FourOpId)
		return _T("Play this instrument with four operators. Each OPL3 chip has six such voices.");
	if(id == WaveViewId)
		return m_waveView.Describe();
	if(id == PresetId)
		return _T("Replace this instrument with a ready-made one (undo with Ctrl+Z)");
	if(id == AdvancedId)
		return _T("Envelope sliders, key scaling, vibrato and tremolo");
	if(id == AlgorithmViewId && m_algorithmView.IsFourOp())
	{
		static constexpr const TCHAR *help[4] =
		{
			_T("1 -> 2 -> 3 -> 4: a chain, only 4 is heard."),
			_T("1 is heard by itself, plus the chain 2 -> 3 -> 4."),
			_T("Two pairs: 1 -> 2 and 3 -> 4, both 2 and 4 are heard."),
			_T("1 and 4 are heard by themselves, plus the pair 2 -> 3."),
		};
		return help[m_algorithmView.GetAlgorithm() & 3];
	}
	if(id == AlgorithmViewId && m_algorithmView.IsOPL())
		return m_algorithmView.GetAlgorithm() ? _T("Additive: both operators are heard, added together.")
			: _T("FM: operator 1 is not heard, it changes the tone of operator 2.");
	if(id == AlgorithmViewId)
	{
		static constexpr const TCHAR *help[8] =
		{
			_T("1 -> 2 -> 3 -> 4: a chain, only 4 is heard. The brightest, harshest tones (bass, lead)."),
			_T("1 and 2 both modulate 3, which modulates 4; only 4 is heard."),
			_T("1 modulates 4 directly, 2 -> 3 also into 4; only 4 is heard."),
			_T("1 -> 2 into 4, and 3 also into 4; only 4 is heard."),
			_T("Two pairs: 1 -> 2 and 3 -> 4, both 2 and 4 are heard. Like two OPL voices at once."),
			_T("1 modulates 2, 3 and 4 together; 2, 3 and 4 are heard (organ-like, brass)."),
			_T("1 -> 2, plus plain 3 and 4; 2, 3 and 4 are heard."),
			_T("All four are heard as plain sines added together (organ, no modulation)."),
		};
		return help[m_algorithmView.GetAlgorithm()];
	}
	if(id >= OpMuteId && id < OpMuteId + 4)
		return _T("Mute this operator while listening (not saved). A muted modulator stops modulating.");
	if(id >= OpSoloId && id < OpSoloId + 4)
		return _T("Solo: hear only the soloed operators (not saved).");
	if(id >= EnvelopeViewId && id < EnvelopeViewId + 4)
		return m_envelopeView[id - EnvelopeViewId].Describe();
	if(id == ConvertButtonId)
		return m_isOPM ? _T("Move this instrument to the YM2612 (undo with Ctrl+Z)") : _T("Move this instrument to the YM2151 (undo with Ctrl+Z)");
	if(id >= LfoSliderId && id < LfoSliderId + FMLfoFields && slider != nullptr)
	{
		const int pos = slider->GetPos();
		switch(id - LfoSliderId)
		{
		case FMLfoAMS:
			{
				static constexpr const TCHAR *ams[] = {_T("0 dB"), _T("1.4 dB"), _T("5.9 dB"), _T("11.8 dB")};
				return CString(_T("Tremolo depth (AMS): ")) + (m_isOPM ? mpt::cfmt::val(pos) : CString(ams[pos & 3]));
			}
		case FMLfoFMS:
			{
				static constexpr const TCHAR *fms[] = {_T("0"), _T("±3.4 cents"), _T("±6.7 cents"), _T("±10 cents"), _T("±14 cents"), _T("±20 cents"), _T("±40 cents"), _T("±80 cents")};
				return CString(m_isOPM ? _T("Vibrato depth (PMS): ") : _T("Vibrato depth (FMS): ")) + (m_isOPM ? mpt::cfmt::val(pos) : CString(fms[pos & 7]));
			}
		case FMLfoRate:
			{
				if(m_isOPM)
					return _T("LFO frequency (LFRQ): ") + mpt::cfmt::val(pos);
				static constexpr const TCHAR *rates[] = {_T("3.98 Hz"), _T("5.56 Hz"), _T("6.02 Hz"), _T("6.37 Hz"), _T("6.88 Hz"), _T("9.63 Hz"), _T("48.1 Hz"), _T("72.2 Hz")};
				return CString(_T("LFO speed: ")) + rates[pos & 7];
			}
		case FMLfoAMD: return _T("LFO AM depth: ") + mpt::cfmt::val(pos);
		case FMLfoPMD: return _T("LFO PM depth: ") + mpt::cfmt::val(pos);
		case FMLfoWave:
			{
				static constexpr const TCHAR *waves[] = {_T("saw"), _T("square"), _T("triangle"), _T("noise")};
				return CString(_T("LFO waveform: ")) + waves[pos & 3];
			}
		}
	}
	if(id == LfoSetChipId)
		return _T("When this instrument plays, it sets the chip's shared LFO. Otherwise the LFO keeps its current setting (Furnace default after reset).");
	switch(id)
	{
	case IDC_SLIDER1:
		// Feedback
		text = mpt::ToCString(mpt::Charset::UTF8, feedback[slider->GetPos() & 7]);
		break;

	case IDC_SLIDER2:
	case IDC_SLIDER3:
	case IDC_SLIDER5:
	case IDC_SLIDER9:
	case IDC_SLIDER10:
	case IDC_SLIDER12:
		// Attack / Decay / Release
		text = _T("faster < ") + mpt::cfmt::val(slider->GetPos()) + _T(" > slower");
		break;
	case IDC_SLIDER4:
	case IDC_SLIDER11:
		// Sustain Level
		{
			const int pos = slider->GetPos();
			text = mpt::cfmt::val((pos == 0) ? -93 : ((-15 + pos) * 3)) + _T(" dB");
		}
		break;
	case IDC_SLIDER6:
	case IDC_SLIDER13:
		// Volume Level
		text = mpt::cfmt::fix((-63 + slider->GetPos()) * 0.75, 2) + _T(" dB");
		if(m_oplExtra && (*m_oplExtra)[4])
			text += _T(" (the whole instrument is another ") + mpt::cfmt::fix((*m_oplExtra)[4] * 0.75, 2) + _T(" dB quieter)");
		break;
	case IDC_SLIDER7:
	case IDC_SLIDER14:
		// Key Scale Level
		text = ksl[slider->GetPos() & 3];
		break;
	case IDC_SLIDER8:
	case IDC_SLIDER15:
		// Frequency Multiplier
		if(slider->GetPos() == 0)
			text = _T("0.5");
		else
			text = mpt::cfmt::val(slider->GetPos());
		break;
	}

	return text;
}

OPENMPT_NAMESPACE_END
