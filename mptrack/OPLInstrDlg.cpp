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
#include "DarkUI.h"
#include "Lang.h"
#include "OFM8InstrDlg.h"
#include "RandomKind.h"
#include "Mainfrm.h"
#include "resource.h"
#include "UpdateHints.h"
#include "WindowMessages.h"
#include "../soundlib/OPL.h"
#include "../soundlib/FMVoice.h"
#include "../soundlib/RandomPick.h"
#include "../soundlib/Sndfile.h"

// GDI+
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
#include "FMNodePaint.h"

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
	{{{0, 0}, {0, 1}, {0, 2}, {0, 3}}, {}, 0, 1, 4},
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

using FMNodes::GdipColor;

}  // namespace


// Цвет выделения; в тёмной теме он темнее, чем нужно тонкой линии.
COLORREF FMAccentColor()
{
	const COLORREF c = ::GetSysColor(COLOR_HIGHLIGHT), back = ::GetSysColor(COLOR_WINDOW);
	if(GetRValue(back) + GetGValue(back) + GetBValue(back) >= 384)
		return c;
	const int red = GetRValue(c), green = GetGValue(c), blue = GetBValue(c), top = std::max({red, green, blue, 1});
	return top < 220 ? RGB(red * 220 / top, green * 220 / top, blue * 220 / top) : c;
}


namespace
{

// Формы волны OPL3 и YM2414 (фаза 0..1).
double OPLWaveValue(int wave, double phase)
{
	if(wave >= FMWaveView::OPZWaves)
	{
		// YM2414: четыре формы OPL, у нечётных — квадрат со знаком.
		static constexpr int shapes[4] = {0, 1, 4, 5};
		const double value = OPLWaveValue(shapes[(wave >> 1) & 3], phase);
		return (wave & 1) ? value * std::abs(value) : value;
	}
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

constexpr const TCHAR *OPLWaveNames[16] =
{
	_T("Sine"), _T("Half Sine"), _T("Absolute Sine"), _T("Pulse Sine"),
	_T("Sine (Even Periods)"), _T("Absolute Sine (Even Periods)"), _T("Square"), _T("Derived Square"),
	_T("Sine"), _T("Sine, squared"), _T("Half sine"), _T("Half sine, squared"),
	_T("Alternating"), _T("Alternating, squared"), _T("Camel"), _T("Camel, squared")
};
}  // namespace


BEGIN_MESSAGE_MAP(FMAlgorithmView, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_RBUTTONDOWN()
	ON_WM_RBUTTONUP()
	ON_WM_MOUSEMOVE()
	ON_WM_LBUTTONUP()
	ON_WM_CAPTURECHANGED()
	ON_WM_MOUSELEAVE()
	ON_WM_SETCURSOR()
END_MESSAGE_MAP()


void FMAlgorithmView::Create(CWnd *parent, UINT id)
{
	CWnd::Create(AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_ARROW)), _T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 10, 10), parent, id);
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


void FMAlgorithmView::SetMuted(uint8 mask)
{
	if(mask == m_muted)
		return;
	m_muted = mask;
	if(m_hWnd)
		Invalidate(FALSE);
}


void FMAlgorithmView::SetLocked(uint8 mask)
{
	if(mask == m_locked)
		return;
	m_locked = mask;
	if(m_hWnd)
		Invalidate(FALSE);
}


void FMAlgorithmView::SetTexts(std::array<NodeText, 4> texts)
{
	m_texts = std::move(texts);
	if(m_hWnd)
		Invalidate(FALSE);
}


int FMAlgorithmView::OptionCount() const
{
	return m_fourOp ? 4 : m_opl ? 2 : 8;
}


const void *FMAlgorithmView::OptionAlgo(int index) const
{
	return m_fourOp ? &opl4Algos[index & 3] : m_opl ? &oplAlgos[index & 1] : &algos[index & 7];
}


uint8 FMAlgorithmView::OptionCarriers(int index) const
{
	return m_fourOp ? carriersOPL4[index & 3] : m_opl ? carriersOPL[index & 1] : carriersYM[index & 7];
}


// Большая схема: слева операторы со стрелками, справа — картинки всех
// возможных соединений. Нижняя строка — подсказка.
struct FMAlgorithmView::Geometry
{
	int textHeight = 13, numOps = 0, options = 0;
	const Algo *algo = nullptr;
	uint8 carriers = 0;
	float nodeW = 0, nodeH = 0, port = 0, lock = 0, loop = 0, unit = 1;
	float lastColumn = 0;     // правый край последнего столбца
	Gdiplus::PointF node[4];  // середины
	Gdiplus::RectF out;
	CRect option[8];

	// Провод от оператора к оператору; to < 0 — на выход, to == from — обратная связь.
	std::vector<Gdiplus::PointF> Wire(int from, int to) const
	{
		if(to == from)
			return FMNodes::FeedbackLoop(node[from], nodeW, nodeH, loop);
		const Gdiplus::PointF start(node[from].X + nodeW / 2, node[from].Y);
		const Gdiplus::PointF end = to < 0 ? Gdiplus::PointF(out.X, out.Y + out.Height / 2) : Gdiplus::PointF(node[to].X - nodeW / 2, node[to].Y);
		// К выходу — сначала прямо, мимо следующих столбцов.
		const Gdiplus::PointF turn(to < 0 ? std::max(start.X, lastColumn) : start.X, start.Y);
		const float bend = (end.X - turn.X) / 2;
		std::vector<Gdiplus::PointF> curve{start};
		if(turn.X > start.X)
			curve.insert(curve.end(), {start, turn, turn});
		curve.insert(curve.end(), {Gdiplus::PointF(turn.X + bend, turn.Y), Gdiplus::PointF(end.X - bend, end.Y), end});
		return curve;
	}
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
	g.numOps = (m_opl && !m_fourOp) ? 2 : 4;
	g.options = OptionCount();
	g.algo = static_cast<const Algo *>(OptionAlgo(m_algorithm));
	g.carriers = OptionCarriers(m_algorithm);

	const int margin = g.textHeight / 2, gap = 4;
	const int bottom = rect.Height() - g.textHeight - margin;
	const int cellW = std::clamp(rect.Width() / 10, g.textHeight * 4, g.textHeight * 8), cellH = std::min((bottom - margin - gap) / 2, g.textHeight * 5);
	const int columns = (g.options + 1) / 2;
	const int optionsLeft = rect.Width() - margin - columns * cellW - (columns - 1) * gap;
	const int optionsTop = margin + (bottom - margin - cellH * 2 - gap) / 2;
	for(int i = 0; i < g.options; i++)
		g.option[i] = CRect(CPoint(optionsLeft + (i % columns) * (cellW + gap), optionsTop + (i / columns) * (cellH + gap)), CSize(cellW, cellH));

	// Шаги одинаковы для всех схем, чтобы операторы не меняли размер при выборе другой.
	// Слева — место для петли обратной связи у крайнего оператора.
	const double outW = g.textHeight * 3.0, left = margin + g.textHeight, right = optionsLeft - g.textHeight * 2.0;
	const double rows = std::max(g.algo->rows, 1.0), maxRows = g.numOps == 2 ? 2 : std::max(rows, 3.0), maxCols = g.numOps == 2 ? 2 : 4;
	const double colStep = std::min((right - left - outW) / maxCols, g.textHeight * 11.0);
	const double loop = g.textHeight * 1.2;  // место для петли обратной связи
	const double rowStep = std::min((bottom - margin - loop) / maxRows, g.textHeight * 4.0);
	g.unit = static_cast<float>(std::max(g.textHeight / 11.0, 1.0));
	g.nodeW = static_cast<float>(std::min(colStep * 0.72, g.textHeight * 8.0));
	g.nodeH = static_cast<float>(std::min(rowStep * 0.8, g.textHeight * 2.5));
	g.port = std::clamp(g.nodeH * 0.2f, g.unit * 2.2f, g.unit * 4.5f);
	g.lock = std::min(g.textHeight * 0.52f, g.nodeH * 0.42f);
	g.loop = g.textHeight * 0.75f;
	const double total = colStep * maxCols + outW;
	const double x0 = left + std::max(0.0, (right - left - total) / 2.0), midY = margin + loop + (bottom - margin - loop) / 2.0;
	const double shift = maxCols - g.algo->cols;  // схема прижата к выходу
	for(int op = 0; op < g.numOps; op++)
	{
		g.node[op].X = static_cast<float>(x0 + (g.algo->pos[op].col + shift) * colStep + g.nodeW / 2);
		g.node[op].Y = static_cast<float>(midY + (g.algo->pos[op].row - (rows - 1) / 2.0) * rowStep);
		g.lastColumn = std::max(g.lastColumn, g.node[op].X + g.nodeW / 2);
	}
	g.out = Gdiplus::RectF(static_cast<float>(x0 + maxCols * colStep), static_cast<float>(midY - g.textHeight), static_cast<float>(outW), g.textHeight * 2.0f);
	return g;
}


void FMAlgorithmView::SetStates(const FMOperatorStates &states)
{
	std::array<uint8, 4> activity;
	for(size_t op = 0; op < activity.size(); op++)
	{
		m_envelopes[op].Track(states[op]);
		activity[op] = states[op].loudness;
	}
	if(!m_hWnd)
		return;
	const Geometry g = GetGeometry();
	std::array<int, 4> positions;
	for(size_t op = 0; op < positions.size(); op++)
		positions[op] = static_cast<int>(m_envelopes[op].GetPicture().now * g.nodeW * 16.0f);
	const auto levels = FMNodes::DisplayLevels(activity, m_activity, m_lastActivity);
	if(levels == m_activity && positions == m_positions)
		return;
	m_activity = levels;
	m_positions = positions;
	CRect nodes;
	GetClientRect(nodes);
	nodes.right = g.option[0].left - 1;
	InvalidateRect(nodes, FALSE);
}


int FMAlgorithmView::NodeAt(const Geometry &g, CPoint point) const
{
	for(int op = 0; op < g.numOps; op++)
	{
		if(std::abs(point.x - g.node[op].X) <= g.nodeW / 2 + g.port * 1.6f && std::abs(point.y - g.node[op].Y) <= g.nodeH / 2)
			return op;
	}
	return -1;
}


// Замок на верхнем крае узла; виден у запертых и у того, кто под мышью.
int FMAlgorithmView::LockAt(const Geometry &g, CPoint point) const
{
	for(int op = 0; op < g.numOps && m_toggleLock; op++)
	{
		if((((m_locked >> op) & 1) || m_hover == op) && std::hypot(point.x - g.node[op].X, point.y - (g.node[op].Y - g.nodeH / 2)) <= g.lock)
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
		const Algo &a = *static_cast<const Algo *>(OptionAlgo(index));
		uint32 mask = static_cast<uint32>(OptionCarriers(index)) << 16;
		for(int e = 0; e < a.numEdges; e++)
			mask |= 1u << (a.edges[e][0] * 4 + a.edges[e][1]);
		return mask;
	};
	const uint32 wanted = to < 0 ? (1u << (16 + from)) : (1u << (from * 4 + to));
	const uint32 current = links(m_algorithm);
	int best = -1, bestDistance = INT_MAX;
	for(int i = 0; i < OptionCount(); i++)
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


void FMAlgorithmView::OnRButtonDown(UINT flags, CPoint point)
{
	m_rightVisited = 0;
	if(const int op = NodeAt(GetGeometry(), point); op >= 0 && m_dragFrom < 0 && m_toggleOperator)
	{
		m_rightMute = !(flags & MK_SHIFT);
		m_rightVisited = static_cast<uint8>(1u << op);
		m_toggleOperator(op, m_rightMute, true);
		SetCapture();
	}
}


void FMAlgorithmView::OnRButtonUp(UINT, CPoint)
{
	if(m_rightVisited)
	{
		m_rightVisited = 0;
		if(GetCapture() == this)
			ReleaseCapture();
	}
}


bool FMAlgorithmView::WheelStep(short delta, CPoint screenPoint, bool shift)
{
	if(!m_stepOperator || !delta || m_dragFrom >= 0 || m_rightVisited)
		return false;
	ScreenToClient(&screenPoint);
	CRect rect;
	GetClientRect(rect);
	if(!rect.PtInRect(screenPoint))
		return false;
	const int op = NodeAt(GetGeometry(), screenPoint);
	if(op < 0)
		return false;
	m_stepOperator(op, delta > 0 ? 1 : -1, shift);
	return true;
}


void FMAlgorithmView::OnLButtonDown(UINT flags, CPoint point)
{
	if(!m_selectOperator)
		return;
	const Geometry g = GetGeometry();
	if(const int lock = LockAt(g, point); lock >= 0)
	{
		m_toggleLock(lock);
		return;
	}
	m_dragFrom = NodeAt(g, point);
	if(m_dragFrom >= 0)
	{
		m_copying = m_copy && (flags & MK_CONTROL);
		m_swapping = m_copy && !m_copying && (flags & MK_SHIFT);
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


void FMAlgorithmView::OnMouseMove(UINT flags, CPoint point)
{
	if(m_rightVisited && (flags & MK_RBUTTON))
	{
		const int op = NodeAt(GetGeometry(), point);
		if(op >= 0 && !(m_rightVisited & (1u << op)))
		{
			m_rightVisited |= static_cast<uint8>(1u << op);
			m_toggleOperator(op, m_rightMute, false);
		}
	}
	else if(m_rightVisited)
	{
		m_rightVisited = 0;
		if(GetCapture() == this)
			ReleaseCapture();
	}
	if(!m_tracking)
	{
		TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, m_hWnd, 0};
		m_tracking = ::TrackMouseEvent(&track) != FALSE;
	}
	if(m_dragFrom < 0)
	{
		const Geometry g = GetGeometry();
		const int lock = LockAt(g, point), hover = lock >= 0 ? lock : NodeAt(g, point);
		if(hover != m_hover || (lock >= 0) != m_hoverLock)
		{
			m_hover = hover;
			m_hoverLock = lock >= 0;
			Invalidate(FALSE);
		}
		return;
	}
	m_dragPoint = point;
	if(NodeAt(GetGeometry(), point) != m_dragFrom)
		m_dragging = true;
	if(m_dragging)
		Invalidate(FALSE);
}


void FMAlgorithmView::OnMouseLeave()
{
	m_tracking = false;
	if(m_hover < 0)
		return;
	m_hover = -1;
	m_hoverLock = false;
	Invalidate(FALSE);
}


void FMAlgorithmView::OnLButtonUp(UINT, CPoint point)
{
	if(m_dragFrom < 0)
		return;
	const int from = m_dragFrom;
	const bool dragging = m_dragging, copying = m_copying, swapping = m_swapping;
	ReleaseCapture();
	if(!dragging)
	{
		m_selectOperator(from);
		return;
	}
	const Geometry g = GetGeometry();
	const int to = NodeAt(g, point);
	if(copying || swapping)
	{
		if(to >= 0 && to != from)
			m_copy(from, to, swapping);
		return;
	}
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
	m_rightVisited = 0;
	m_dragFrom = -1;
	m_dragging = m_copying = m_swapping = false;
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
		bool hand = m_dragFrom >= 0 || NodeAt(g, point) >= 0 || LockAt(g, point) >= 0;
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


void FMAlgorithmView::PaintInteractive(CPaintDC &dc)
{
	CRect rect;
	GetClientRect(rect);
	const HDC canvas = m_canvas.Prepare(rect.Width(), rect.Height());
	if(!canvas)
		return;
	CDC mem;
	mem.Attach(canvas);
	const COLORREF back = ::GetSysColor(COLOR_WINDOW), text = ::GetSysColor(COLOR_WINDOWTEXT), dim = ::GetSysColor(COLOR_GRAYTEXT),
		frame = ::GetSysColor(COLOR_BTNSHADOW), accent = FMAccentColor();
	mem.FillSolidRect(rect, back);
	const Geometry geo = GetGeometry();
	const float unit = geo.unit;
	// Пока играет музыка, меняются только узлы.
	const CRect part = dc.m_ps.rcPaint;
	const bool options = part.right >= geo.option[0].left;
	const bool copying = m_dragging && (m_copying || m_swapping);
	const int over = m_dragging ? NodeAt(geo, m_dragPoint) : -1, target = over != m_dragFrom ? over : -1;
	FMNodes::PaintGrid(mem, CRect(0, 0, geo.option[0].left - geo.textHeight / 2, rect.bottom - geo.textHeight), geo.textHeight, unit);
	auto *oldFont = mem.SelectObject(CMainFrame::GetGUIFont());
	mem.SetBkMode(TRANSPARENT);
	{
		Gdiplus::Graphics g(mem.m_hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
		Gdiplus::Pen accentPen(GdipColor(accent), unit * 1.5f);
		Gdiplus::SolidBrush accentFill(GdipColor(accent, 50));
		const auto wire = [&](int from, int to)
		{
			const bool silent = ((m_muted >> from) & 1) || m_texts[from].silent;
			FMNodes::PaintWire(g, geo.Wire(from, to), unit * 2.2f, unit, to < 0, silent, false, FMNodes::Light(m_activity[from]), accent);
		};
		uint8 inputs = 0, outputs = geo.carriers;
		if(m_feedback)
		{
			wire(0, 0);
			inputs |= 1;
			outputs |= 1;
		}
		for(int op = 0; op < geo.numOps; op++)
		{
			if((geo.carriers >> op) & 1)
				wire(op, -1);
		}
		for(int e = 0; e < geo.algo->numEdges; e++)
		{
			const auto *edge = geo.algo->edges[e];
			wire(edge[0], edge[1]);
			outputs |= static_cast<uint8>(1u << edge[0]);
			inputs |= static_cast<uint8>(1u << edge[1]);
		}
		if(m_dragging && !copying)
		{
			const Gdiplus::PointF from(geo.node[m_dragFrom].X + geo.nodeW / 2, geo.node[m_dragFrom].Y), to(static_cast<float>(m_dragPoint.x), static_cast<float>(m_dragPoint.y));
			const float bend = std::abs(to.X - from.X) / 2;
			Gdiplus::Pen dash(GdipColor(accent), unit * 2.2f);
			dash.SetDashStyle(Gdiplus::DashStyleDash);
			g.DrawBezier(&dash, from.X, from.Y, from.X + bend, from.Y, to.X - bend, to.Y, to.X, to.Y);
		}
		for(int op = 0; op < geo.numOps; op++)
		{
			FMNodes::Node node;
			node.number = op + 1;
			node.at = geo.node[op];
			node.width = geo.nodeW;
			node.height = geo.nodeH;
			node.port = geo.port;
			node.lock = geo.lock;
			node.unit = unit;
			node.textHeight = geo.textHeight;
			node.heard = (geo.carriers >> op) & 1;
			node.silent = m_texts[op].silent;
			node.muted = (m_muted >> op) & 1;
			node.selected = op == m_selected;
			node.locked = (m_locked >> op) & 1;
			node.showLock = m_toggleLock && m_dragFrom < 0 && m_hover == op;
			node.hotLock = m_hoverLock;
			node.inputWired = (inputs >> op) & 1;
			node.outputWired = (outputs >> op) & 1;
			node.hotInput = !copying && target == op;
			node.hotOutput = m_dragging && !copying && m_dragFrom == op;
			node.activity = m_activity[op];
			node.envelope = m_envelopes[op].GetPicture();
			node.level = m_texts[op].level;
			node.ratio = m_texts[op].ratio;
			node.loudness = m_texts[op].loudness;
			FMNodes::PaintNode(mem, g, node, accent, [wave = m_waves[op]](Gdiplus::Graphics &to, float x, float y, float w, float h, COLORREF color, float line) { DrawOPLWave(to, wave, x, y, w, h, color, line); });
		}
		FMNodes::PaintBox(g, geo.out, unit * 4, &accentFill, accentPen);
		FMNodes::PaintPort(g, Gdiplus::PointF(geo.out.X, geo.out.Y + geo.out.Height / 2), geo.port, unit, true, false, accent);
		// Картинки соединений.
		for(int i = 0; i < geo.options && options; i++)
		{
			const Algo &a = *static_cast<const Algo *>(OptionAlgo(i));
			const uint8 carriers = OptionCarriers(i);
			const CRect &cell = geo.option[i];
			const bool current = i == m_algorithm;
			const Gdiplus::RectF box(static_cast<float>(cell.left), static_cast<float>(cell.top), static_cast<float>(cell.Width()), static_cast<float>(cell.Height()));
			Gdiplus::Pen border(GdipColor(current ? accent : frame), unit);
			FMNodes::PaintBox(g, box, unit * 4, current ? &accentFill : nullptr, border);
			const float inset = m_opl ? 0.0f : geo.textHeight * 0.6f;  // слева сверху стоит номер алгоритма
			const float stepX = (box.Width - inset) / (a.cols + 1.0f), stepY = box.Height / (static_cast<float>(a.rows) + 0.6f), radius = std::min(box.Height, box.Width) * 0.07f + unit;
			const auto at = [&](int op)
			{
				return Gdiplus::PointF(box.X + inset + stepX * (static_cast<float>(a.pos[op].col) + 0.6f), box.Y + box.Height / 2 + stepY * static_cast<float>(a.pos[op].row - (a.rows - 1) / 2));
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
	DarkUI::Frame(mem, rect, ::GetSysColor(COLOR_BTNFACE), frame);
	// Номера алгоритмов YM: их знают по другим редакторам.
	for(int i = 0; i < geo.options && !m_opl && options; i++)
	{
		CString num;
		num.Format(_T("%d"), i);
		mem.SetTextColor(i == m_algorithm ? accent : dim);
		mem.TextOut(geo.option[i].left + 4, geo.option[i].top + 2, Lang::Tr(num));
	}
	mem.SetTextColor(accent);
	CRect out(static_cast<int>(geo.out.X), static_cast<int>(geo.out.Y), static_cast<int>(geo.out.GetRight()), static_cast<int>(geo.out.GetBottom()));
	mem.DrawText(Lang::Tr(_T("Out")), out, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	mem.SetTextColor(dim);
	CRect hint(geo.textHeight / 2, rect.bottom - geo.textHeight - 3, rect.right - 4, rect.bottom - 1);
	CString help = _T("Blue operators are heard, grey ones change the tone. Drag onto another or Out to connect.");
	if(copying)
		help = m_swapping ? _T("Release on another operator: the two swap their sounds") : _T("Release on another operator: it gets the sound of this one");
	else if(m_hover >= 0 && m_hoverLock)
		help.Format(((m_locked >> m_hover) & 1) ? _T("Operator %d is locked: Random leaves it and the scheme as they are. Click to unlock.") : _T("Lock operator %d: Random will leave it and the scheme as they are"), m_hover + 1);
	else if(m_hover >= 0)
		help.Format(_T("Operator %d: drag: connect, with Ctrl: copy, with Shift: swap. Right-click: mute, Shift: solo"), m_hover + 1);
	mem.DrawText(Lang::Tr(help), hint, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	if(copying)
	{
		CRect box;
		if(target >= 0)
			box.SetRect(static_cast<int>(geo.node[target].X - geo.nodeW / 2), static_cast<int>(geo.node[target].Y - geo.nodeH / 2), static_cast<int>(geo.node[target].X + geo.nodeW / 2), static_cast<int>(geo.node[target].Y + geo.nodeH / 2));
		FMNodes::PaintCopy(mem, rect, m_dragPoint, geo.textHeight, unit, accent, m_swapping, m_dragFrom, target, box);
	}
	mem.SelectObject(oldFont);
	dc.BitBlt(part.left, part.top, part.Width(), part.Height(), &mem, part.left, part.top, SRCCOPY);
	mem.Detach();
}


BEGIN_MESSAGE_MAP(FMWaveView, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_MOUSEMOVE()
END_MESSAGE_MAP()


void FMWaveView::Create(CWnd *parent, UINT id)
{
	CWnd::Create(AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_HAND)), _T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 10, 10), parent, id);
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
	return OPLWaveNames[((m_hover >= 0 ? m_hover : (m_wave & 7)) | (m_wave & OPZWaves)) & 15];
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
		if(Cell(i).PtInRect(point) && i != (m_wave & 7) && m_changed)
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
	const HDC canvas = m_canvas.Prepare(rect.Width(), rect.Height());
	if(!canvas)
		return;
	CDC mem;
	mem.Attach(canvas);
	mem.FillSolidRect(rect, ::GetSysColor(COLOR_BTNFACE));
	const COLORREF back = ::GetSysColor(COLOR_WINDOW), frame = ::GetSysColor(COLOR_BTNSHADOW), accent = FMAccentColor();
	// Рамки — до Graphics: он держит контекст у себя
	for(int i = 0; i < m_count; i++)
		DarkUI::Panel(mem, Cell(i), i == (m_wave & 7) ? FMNodes::Blend(back, accent, 50) : back, i == (m_wave & 7) ? accent : frame);
	{
		Gdiplus::Graphics g(mem.m_hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
		const float unit = std::max(rect.Height() / 26.0f, 1.0f);
		for(int i = 0; i < m_count; i++)
		{
			const CRect cell = Cell(i);
			const bool current = i == (m_wave & 7);
			const Gdiplus::RectF box(cell.left + 0.5f, cell.top + 0.5f, cell.Width() - 1.0f, cell.Height() - 1.0f);
			DrawOPLWave(g, i | (m_wave & OPZWaves), box.X + box.Width * 0.15f, box.Y + box.Height / 2, box.Width * 0.7f, box.Height * 0.3f, current ? accent : ::GetSysColor(COLOR_WINDOWTEXT), unit * 1.2f);
		}
	}
	dc.BitBlt(0, 0, rect.Width(), rect.Height(), &mem, 0, 0, SRCCOPY);
	mem.Detach();
}


void FMAlgorithmView::OnPaint()
{
	CPaintDC dc(this);
	PaintInteractive(dc);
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
	CWnd::Create(AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_ARROW)), _T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 10, 10), parent, id);
}


bool FMEnvelopeShape::SetOPLEnvelope(int ar, int dr, int sl, int rr, bool sustainOn)
{
	if(m_opl && ar == m_ar && dr == m_d1r && sl == m_d1l && rr == m_rr && sustainOn == m_sustainOn)
		return false;
	m_opl = true;
	m_ofm8 = false;
	m_ar = ar; m_d1r = dr; m_d1l = sl; m_d2r = 0; m_rr = rr; m_sustainOn = sustainOn;
	return true;
}


void FMEnvelopeView::SetOPLEnvelope(int ar, int dr, int sl, int rr, bool sustainOn)
{
	if(FMEnvelopeShape::SetOPLEnvelope(ar, dr, sl, rr, sustainOn) && m_hWnd)
		Invalidate(FALSE);
}


bool FMEnvelopeShape::SetEnvelope(int ar, int d1r, int d1l, int d2r, int rr, bool opm)
{
	if(!m_opl && !m_ofm8 && ar == m_ar && d1r == m_d1r && d1l == m_d1l && d2r == m_d2r && rr == m_rr && opm == m_opm)
		return false;
	m_opl = m_ofm8 = false;
	m_ar = ar; m_d1r = d1r; m_d1l = d1l; m_d2r = d2r; m_rr = rr; m_opm = opm;
	return true;
}


void FMEnvelopeView::SetEnvelope(int ar, int d1r, int d1l, int d2r, int rr, bool opm)
{
	if(FMEnvelopeShape::SetEnvelope(ar, d1r, d1l, d2r, rr, opm) && m_hWnd)
		Invalidate(FALSE);
}


bool FMEnvelopeShape::SetOFM8Envelope(int ar, int dr, int sl, int sr, int rr)
{
	if(m_ofm8 && ar == m_ar && dr == m_d1r && sl == m_d1l && sr == m_d2r && rr == m_rr)
		return false;
	m_opl = false;
	m_ofm8 = true;
	m_ar = ar; m_d1r = dr; m_d1l = sl; m_d2r = sr; m_rr = rr;
	return true;
}


void FMEnvelopeView::SetOFM8Envelope(int ar, int dr, int sl, int sr, int rr)
{
	if(FMEnvelopeShape::SetOFM8Envelope(ar, dr, sl, sr, rr) && m_hWnd)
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


struct FMEnvelopeShape::Times : EnvelopeTimes { };


FMEnvelopeShape::Times FMEnvelopeShape::GetTimes() const
{
	if(!m_ofm8)
		return {CalcEnvelope(m_ar, m_d1r, m_d1l, m_d2r, m_rr, m_opm, m_opl, m_sustainOn)};
	Times t;
	const double silence = 1023.0, level = m_d1l >= 127 ? silence : m_d1l * 8.0;
	t.attack = OFM8InstrDlg::AttackTime(static_cast<uint8>(m_ar));
	t.decay = m_d1l ? OFM8InstrDlg::RateTime(static_cast<uint8>(m_d1r), level) : 0.0;
	t.sustainDb = m_d1l * 0.75;
	t.sustainDbs = m_d2r ? 96.0 / OFM8InstrDlg::RateTime(static_cast<uint8>(m_d2r), silence) : 0.0;
	t.release = level < silence ? OFM8InstrDlg::RateTime(static_cast<uint8>(m_rr), silence - level) : 0.0;
	return t;
}


CString FMEnvelopeView::Describe() const
{
	const Times t = GetTimes();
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


void FMEnvelopeShape::Points(const Layout &l, double (&x)[5], double (&y)[5]) const
{
	const double maxRate = MaxRate(), maxRelease = MaxRelease();
	const double sustain = std::clamp(m_d1l, 0, MaxSustain()) / static_cast<double>(MaxSustain());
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
	x[4] = x[3] + l.gap + l.segment * (maxRelease - m_rr) / maxRelease;
	// Отпускание 0 у OPL: звук не гаснет.
	y[4] = ((m_opl || m_ofm8) && m_rr <= 0) ? y[3] : l.y1;
}


void FMEnvelopeShape::Track(const FMOperatorState &state)
{
	if(state.strike != m_state.strike || state.stage != m_state.stage)
	{
		m_stageTime = timeGetTime();
		m_stageStart = state.envelope;
	}
	m_state = state;
}


FMEnvelopeShape::Picture FMEnvelopeShape::GetPicture() const
{
	Layout l;
	l.y1 = 1.0;
	l.segment = 0.27;
	l.gap = 0.01;
	l.hold = 0.17;
	double x[5], y[5];
	Points(l, x, y);
	Picture picture;
	const double width = std::max(x[4], 0.01), now = PositionX(l);
	for(int i = 0; i < 5; i++)
	{
		picture.x[i] = static_cast<float>(x[i] / width);
		picture.y[i] = static_cast<float>(y[i]);
	}
	if(now >= 0.0)
		picture.now = static_cast<float>(std::clamp(now / width, 0.0, 1.0));
	return picture;
}


void FMEnvelopeView::SetState(const FMOperatorState &state)
{
	if(!m_hWnd)
		return;
	Track(state);
	const double x = PositionX(GetLayout());
	if(std::abs(x - m_positionX) < 0.5)
		return;
	m_positionX = x;
	Invalidate(FALSE);
}


// Место на графике — по пройденной доле громкости стадии, ведь ширина участков
// не время. Пока громкость стоит, черта медленно подходит к отпусканию и ждёт.
double FMEnvelopeShape::PositionX(const Layout &l) const
{
	if(m_state.stage == FMOperatorState::Idle)
		return -1.0;
	double x[5], y[5];
	Points(l, x, y);
	const Times t = GetTimes();
	const double level = m_state.envelope, silence = FMOperatorState::Silence, sustain = std::min(t.sustainDb / 0.09375, silence);
	const auto part = [](double from, double to, double at) { return to != from ? std::clamp((at - from) / (to - from), 0.0, 1.0) : 1.0; };
	const double waiting = 1.0 - std::exp(-static_cast<double>(timeGetTime() - m_stageTime) / 600.0);
	switch(m_state.stage)
	{
	case FMOperatorState::Attack: return x[0] + (x[1] - x[0]) * (1.0 - level / silence);
	case FMOperatorState::Decay: return m_d1r > 0 ? x[1] + (x[2] - x[1]) * part(0.0, sustain, level) : x[1] + (x[3] - x[1]) * waiting;
	case FMOperatorState::Sustain: return x[2] + (x[3] - x[2]) * (t.sustainDbs > 0 ? part(sustain, silence, level) : waiting);
	default: return x[3] + (x[4] - x[3]) * part(m_stageStart, silence, level);
	}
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
	const int maxRate = MaxRate(), maxSustain = MaxSustain();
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
			d1l = std::clamp(static_cast<int>(std::lround((py - l.y0) / (l.y1 - l.y0) * maxSustain)), 0, maxSustain);
		break;
	case 2:
		if(l.y1 - y[2] >= 1.0)
			d2r = std::clamp(static_cast<int>(std::lround((py - y[2]) / (l.y1 - y[2]) * maxRate)), 0, maxRate);
		break;
	case 3:
		rr = rate(x[3] + l.gap, m_opl ? 1 : 0, MaxRelease());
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
	const HDC canvas = m_canvas.Prepare(rect.Width(), rect.Height());
	if(!canvas)
		return;
	CDC mem;
	mem.Attach(canvas);
	const COLORREF back = ::GetSysColor(COLOR_WINDOW), frame = ::GetSysColor(COLOR_BTNSHADOW),
		text = ::GetSysColor(COLOR_GRAYTEXT);
	const Layout l = GetLayout();
	// Без атаки звука нет: кривая серая.
	const bool silent = m_ar <= 0;
	const COLORREF curve = silent ? text : FMAccentColor();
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
		if(m_positionX >= 0)
		{
			// Где сейчас нота.
			const COLORREF light = ::GetSysColor(COLOR_WINDOWTEXT);
			const float at = static_cast<float>(std::clamp(m_positionX, x[0], x[4])), width = static_cast<float>(std::max(l.textHeight / 8.0, 1.5));
			int i = 0;
			while(i < 3 && at > pts[i + 1].X)
				i++;
			const float length = pts[i + 1].X - pts[i].X, height = pts[i].Y + (length > 0 ? (pts[i + 1].Y - pts[i].Y) * (at - pts[i].X) / length : 0.0f);
			Gdiplus::Pen line(color(light, 150), width);
			g.DrawLine(&line, at, 2.0f, at, static_cast<float>(l.y1));
			Gdiplus::SolidBrush dot(color(light));
			const float r = static_cast<float>(l.handle * 0.75);
			g.FillEllipse(&dot, at - r, height - r, r * 2, r * 2);
		}
		for(int h = 0; m_changed && h < 4; h++)
		{
			if(h == 2 && m_opl)
				continue;
			const bool active = h == (m_drag >= 0 ? m_drag : m_hover);
			const float r = static_cast<float>(l.handle * (active ? 1.35 : 1.0));
			g.FillEllipse(&solid, pts[h + 1].X - r, pts[h + 1].Y - r, r * 2, r * 2);
		}
	}
	DarkUI::Frame(mem, rect, ::GetSysColor(COLOR_BTNFACE), frame);

	auto *oldFont = mem.SelectObject(CMainFrame::GetGUIFont());
	mem.SetBkMode(TRANSPARENT);
	mem.SetTextColor(text);
	// Слева от черты внизу: там под полкой удержания пусто.
	const int labelWidth = mem.GetTextExtent(Lang::Tr(_T("key off"))).cx;
	if(labelWidth + 6 < l.hold && l.y1 - y[3] > l.textHeight + 3)
		mem.TextOut(static_cast<int>(x[3]) - labelWidth - 3, static_cast<int>(l.y1) - l.textHeight - 2, Lang::Tr(_T("key off")));

	// Подпись: самая подробная из тех, что помещаются.
	const Times t = GetTimes();
	const CString a = Lang::Tr(FormatTime(t.attack)), d = Lang::Tr(FormatTime(m_d1r > 0 ? t.decay : FMVoice::Infinite)), r = Lang::Tr(FormatTime(t.release));
	CString sustain;
	if(m_d1l <= 0)
		sustain = Lang::Tr(_T("full"));
	else if(m_d1l >= MaxSustain())
		sustain = Lang::Tr(_T("silent"));
	else if(m_ofm8)
		sustain.Format(_T("-%.4g dB"), t.sustainDb);
	else
		sustain.Format(_T("-%d dB"), m_d1l * 3);
	CString labels[3];
	labels[0].Format(_T("Attack %s,  decay %s,  sustain %s,  release %s"), a.GetString(), d.GetString(), sustain.GetString(), r.GetString());
	labels[1].Format(_T("A %s  D %s  S %s  R %s"), a.GetString(), d.GetString(), sustain.GetString(), r.GetString());
	labels[2].Format(_T("A %s  D %s  R %s"), a.GetString(), d.GetString(), r.GetString());
	CRect textRect(rect.left + 4, rect.bottom - l.textHeight - 2, rect.right - 4, rect.bottom - 1);
	int best = 0;
	while(best < 2 && mem.GetTextExtent(Lang::Tr(labels[best])).cx > textRect.Width())
		best++;
	mem.DrawText(Lang::Tr(labels[best]), textRect, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	mem.SelectObject(oldFont);
	dc.BitBlt(0, 0, rect.Width(), rect.Height(), &mem, 0, 0, SRCCOPY);
	mem.Detach();
}


// Перетаскивание точки огибающей или ползунка — одна отмена, а не по одной на каждый шаг.
void OPLInstrDlg::PrepareUndo()
{
	for(const auto &view : m_envelopeView)
	{
		if(view.DragContinues())
			return;
	}
	if(m_sliderDragged && m_sliderUndone)
		return;
	m_sliderUndone = m_sliderDragged;
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_PREPAREUNDO);
}


// Кнопки Solo и Mute и такие же пункты меню схемы.
void OPLInstrDlg::OnOperatorListen(UINT id)
{
	// Мьют 2760-2763, соло 2764-2767 (OpMuteId / OpSoloId ниже по файлу).
	(id >= 2764u ? m_soloBits : m_muteBits) ^= static_cast<uint8>(1 << ((id - 2760) & 3));
	ApplyOperatorListen();
}


void OPLInstrDlg::ApplyOperatorListen()
{
	for(int op = 0; op < 4; op++)
	{
		m_opMuteButton[op].SetCheck(((m_muteBits >> op) & 1) ? BST_CHECKED : BST_UNCHECKED);
		m_opSoloButton[op].SetCheck(((m_soloBits >> op) & 1) ? BST_CHECKED : BST_UNCHECKED);
	}
	const uint8 effective = MutedOperators();
	m_algorithmView.SetMuted(effective);
	if(m_opMute && *m_opMute != effective)
	{
		*m_opMute = effective;
		m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_UPDATEFM);
	}
}


void OPLInstrDlg::SetOperatorStates(const FMOperatorStates &states)
{
	// Редактор OPL показывает одну половину голоса в четыре оператора.
	for(int i = 0; i < (m_isOPN2 ? 4 : 2); i++)
		m_envelopeView[i].SetState(states[i + (!m_isOPN2 && m_secondPair ? 2 : 0)]);
	m_algorithmView.SetStates(states);
}


// Соло главнее: при нём молчат все, кто не в соло.
uint8 OPLInstrDlg::MutedOperators() const
{
	const uint8 operators = (m_isOPN2 || (m_oplPair && *m_oplPair)) ? 0x0F : 0x03;
	return static_cast<uint8>((m_soloBits ? ~m_soloBits : m_muteBits) & operators);
}


// Другой инструмент: соло сбрасывается, мьют берётся из сэмпла.
void OPLInstrDlg::ShowOperatorListen(uint8 *opMute)
{
	if(opMute == m_opMute && (!opMute || *opMute == MutedOperators()))
		return;
	m_opMute = opMute;
	m_soloBits = 0;
	m_muteBits = opMute ? *opMute : 0;
	m_muteBits = MutedOperators();
	ApplyOperatorListen();
}


uint8 OPLInstrDlg::LockedOperators() const
{
	const uint8 operators = (m_isOPN2 || (m_oplPair && *m_oplPair)) ? 0x0F : 0x03;
	return m_opLock ? static_cast<uint8>(*m_opLock & operators) : uint8(0);
}


void OPLInstrDlg::ShowLocks()
{
	m_algorithmView.SetLocked(LockedOperators());
	m_lockButton.SetCheck(((LockedOperators() >> m_selectedOp) & 1) ? BST_CHECKED : BST_UNCHECKED);
	m_pasteButton.EnableWindow((m_isOPN2 ? m_copiedYM : m_copiedOPL) != nullptr);
}


void OPLInstrDlg::OnToggleLock(int op)
{
	if(!m_opLock)
		return;
	PrepareUndo();
	*m_opLock = static_cast<uint8>(LockedOperators() ^ (1u << op));
	ShowLocks();
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
}


// Звук оператора без соединений. Обратная связь — свойство голоса и не копируется.
OPLInstrDlg::OperatorSound OPLInstrDlg::GetSound(int op) const
{
	OperatorSound sound;
	if(m_isOPN2)
	{
		sound.chip = m_opzExtra ? OperatorSound::ChipOPZ : m_isOPM ? OperatorSound::ChipOPM : OperatorSound::ChipOPN2;
		std::copy_n(m_opn2Patch->begin() + 1 + op * 7, 7, sound.data.begin());
		if(m_opzExtra)
		{
			sound.data[7] = (*m_opzExtra)[op];
			sound.data[8] = (*m_opzExtra)[4 + op];
		}
		if(m_opzTrack)
			std::copy_n(m_opzTrack->begin() + op * 4, 4, sound.data.begin() + 9);
		return sound;
	}
	const OPLPatch &patch = op >= 2 ? **m_oplPair : *m_patch;
	for(int i = 0; i < 5; i++)
		sound.data[i] = patch[i * 2 + (op & 1)];
	sound.data[5] = m_oplExtra ? (*m_oplExtra)[op] : OPLReleaseKeep;
	return sound;
}


void OPLInstrDlg::SetSound(int op, const OperatorSound &sound)
{
	CriticalSection cs;
	if(m_isOPN2)
	{
		const auto chip = m_opzExtra ? OperatorSound::ChipOPZ : m_isOPM ? OperatorSound::ChipOPM : OperatorSound::ChipOPN2;
		auto data = sound.data;
		if(chip != sound.chip)
		{
			// Другой чип YM: остаётся то, что есть у обоих.
			if(sound.chip == OperatorSound::ChipOPZ && (data[2] & 0x20))
				data[0] = 1;  // вместо фиксированной частоты — частота ноты
			data[2] &= ~0x20;
			if(chip == OperatorSound::ChipOPN2 || sound.chip == OperatorSound::ChipOPN2)
			{
				data[4] &= 0x3F;  // Detune 2
				data[6] = 0;      // SSG-EG
			}
			std::fill(data.begin() + 7, data.end(), uint8(0));
		}
		std::copy_n(data.begin(), 7, m_opn2Patch->begin() + 1 + op * 7);
		if(m_opzExtra)
		{
			(*m_opzExtra)[op] = data[7];
			(*m_opzExtra)[4 + op] = data[8];
		}
		if(m_opzTrack)
			std::copy_n(data.begin() + 9, 4, m_opzTrack->begin() + op * 4);
		return;
	}
	OPLPatch patch = op >= 2 ? **m_oplPair : *m_patch;
	for(int i = 0; i < 5; i++)
		patch[i * 2 + (op & 1)] = sound.data[i];
	// Формы OPL3 в S3M не живут.
	if(m_sndFile.GetType() == MOD_TYPE_S3M)
		patch[8 + (op & 1)] &= 3;
	if(op >= 2)
		*m_oplPair = std::make_shared<OPLPatch>(patch);
	else
		*m_patch = patch;
	if(m_oplExtra)
		(*m_oplExtra)[op] = sound.data[5];
}


// Патч поменялся: показать и сказать документу.
void OPLInstrDlg::SoundChanged()
{
	if(m_isOPN2)
		SetPatch(*m_opn2Patch, m_isOPM, *m_fmLfo, m_opMute, m_opzExtra, m_opzTrack, m_opLock);
	else
		ShowOPLPatch();
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
}


void OPLInstrDlg::OnCopyOperator()
{
	if(m_isOPN2 ? !m_opn2Patch : !m_patch)
		return;
	(m_isOPN2 ? m_copiedYM : m_copiedOPL) = std::make_unique<const OperatorSound>(GetSound(m_selectedOp));
	ShowLocks();
}


void OPLInstrDlg::OnPasteOperator()
{
	const auto &copied = m_isOPN2 ? m_copiedYM : m_copiedOPL;
	if(!copied || (m_isOPN2 ? !m_opn2Patch : !m_patch) || *copied == GetSound(m_selectedOp))
		return;
	PrepareUndo();
	SetSound(m_selectedOp, *copied);
	SoundChanged();
}


void OPLInstrDlg::CopyOperator(int from, int to, bool swap)
{
	if(m_isOPN2 ? !m_opn2Patch : !m_patch)
		return;
	PrepareUndo();
	const OperatorSound first = GetSound(from), second = GetSound(to);
	SetSound(to, first);
	if(swap)
		SetSound(from, second);
	m_selectedOp = to;
	SoundChanged();
}


// Правая кнопка на схеме: оператор замолкает или звучит снова; соло при этом
// снимается, а остальные остаются такими, какими слышны сейчас. С Shift — соло
// вдобавок к тем, кто уже в соло, или снять его.
void OPLInstrDlg::OnToggleOperator(int op, bool mute, bool first)
{
	const uint8 bit = static_cast<uint8>(1u << op);
	if(first)
	{
		if(mute)
		{
			m_muteBits = static_cast<uint8>(MutedOperators() ^ bit);
			m_soloBits = 0;
			m_sweepOn = (m_muteBits & bit) != 0;
		} else
		{
			m_soloBits ^= bit;
			m_sweepOn = (m_soloBits & bit) != 0;
		}
	} else
	{
		uint8 &bits = mute ? m_muteBits : m_soloBits;
		bits = static_cast<uint8>(m_sweepOn ? bits | bit : bits & ~bit);
	}
	ApplyOperatorListen();
}


void OPLInstrDlg::StepOperator(int op, int step, bool shift)
{
	if(m_isOPN2 ? !m_opn2Patch : !m_patch)
		return;
	auto sound = GetSound(op);
	// Both chip families store the coarse frequency multiplier in the low nibble.
	// Total level is attenuation: positive wheel steps decrease it.
	const int index = shift ? 0 : 1;
	const int mask = shift ? 15 : m_isOPN2 ? 127 : OPL::TOTAL_LEVEL_MASK;
	const int old = sound.data[index] & mask;
	const int value = std::clamp(old + (shift ? step : -step), 0, mask);
	if(value == old)
		return;
	PrepareUndo();
	sound.data[index] = static_cast<uint8>((sound.data[index] & ~mask) | value);
	SetSound(op, sound);
	SoundChanged();
}


namespace
{
struct OPN2Param
{
	uint8 reg, shift, mask;
	// Ползунок перевёрнут: вправо — громче и дольше, а в регистрах наоборот.
	bool inverted = false;
	int ToSlider(int value) const { return inverted ? mask - value : value; }
};

constexpr OPN2Param Algorithm{0, 0, 7}, Feedback{0, 3, 7};
constexpr int OPN2Rows = 9;   // параметров в операторе, нарисованных в ресурсах
constexpr int ExtraSliderId = 2710, RandomButtonId = 2720, ConvertButtonId = 2721, AlgorithmViewId = 2724, EnvelopeViewId = 2725;
// Мьют 2760-2763, соло 2764-2767.
constexpr int OpMuteId = 2760, OpSoloId = 2764;
// Формы волны операторов YM2414 2810-2813.
constexpr int OpzWaveId = 2810;
// Поля YM2414: ползунки 2834+ (оператор * 3 + поле), списки способа задания частоты 2850-2853.
constexpr int OpzSliderId = 2834, OpzFreqModeId = 2850, OPZRows = 3;
constexpr int OpzRanges[OPZRows] = {15, 3, 7};
// LFO: ползунки 2740+ (по полю FMLfo), флажок «задать
// LFO чипа» 2732, флажки AM операторов 2750-2753.
constexpr int LfoSliderId = 2740, LfoSetChipId = 2732, AmCheckId = 2750;
// Какие поля FMLfo показываются ползунками и в каком порядке.
constexpr FMLfoField LfoSliders[] = {FMLfoAMS, FMLfoFMS, FMLfoRate, FMLfoAMD, FMLfoPMD, FMLfoWave};
constexpr OPN2Param OperatorParams[] = {
	{0, 0, 15}, {0, 4, 7}, {1, 0, 127, true}, {2, 6, 3}, {2, 0, 31, true},
	{3, 0, 31, true}, {4, 0, 31, true}, {5, 4, 15, true}, {5, 0, 15, true},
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


// Расстройка оператора YM: биты 4-6 — величина и знак.
static int YMDetune(uint8 reg)
{
	const int value = (reg >> 4) & 7;
	return value > 4 ? 4 - value : value & 3;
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
	std::array<FMAlgorithmView::NodeText, 4> texts;
	for(int op = 0; op < (fourOp ? 4 : 2); op++)
	{
		const OPLPatch &half = op >= 2 ? second : first;
		const int multiple = half[op & 1] & OPL::MULTIPLE_MASK, level = half[2 + (op & 1)] & OPL::TOTAL_LEVEL_MASK;
		m_algorithmView.Envelope(op).SetOPLEnvelope(half[4 + (op & 1)] >> 4, half[4 + (op & 1)] & 0x0F, half[6 + (op & 1)] >> 4, half[6 + (op & 1)] & 0x0F, (half[op & 1] & OPL::SUSTAIN_ON) != 0);
		texts[op].ratio.Format(_T("x%.4g"), multiple ? multiple : 0.5);
		texts[op].loudness.Format(_T("%.4g"), level * -0.75 + 0.0);
		texts[op].level = (63 - level) / 63.0f;
	}
	m_algorithmView.SetTexts(std::move(texts));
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
		SetTextIfChanged(m_rowLabel[OPLRowLevel], heard ? _T("Volume") : _T("Brightness"));
		for(int row = 0; row < OPLRowCount; row++)
			SetTextIfChanged(m_rowValue[row], v[row]);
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


CString OPLInstrDlg::LfoText(int field) const
{
	const int pos = m_lfoSlider[field].GetPos();
	static constexpr const TCHAR *ams[] = {_T("off"), _T("1.4 dB"), _T("5.9 dB"), _T("11.8 dB")};
	static constexpr const TCHAR *fms[] = {_T("off"), _T("3.4 c"), _T("6.7 c"), _T("10 c"), _T("14 c"), _T("20 c"), _T("40 c"), _T("80 c")};
	static constexpr const TCHAR *rates[] = {_T("3.98 Hz"), _T("5.56 Hz"), _T("6.02 Hz"), _T("6.37 Hz"), _T("6.88 Hz"), _T("9.63 Hz"), _T("48.1 Hz"), _T("72.2 Hz")};
	static constexpr const TCHAR *waves[] = {_T("saw"), _T("square"), _T("triangle"), _T("noise")};
	if(field == FMLfoWave)
		return waves[pos & 3];
	if(!m_isOPM && field == FMLfoAMS)
		return ams[pos & 3];
	if(!m_isOPM && field == FMLfoFMS)
		return fms[pos & 7];
	if(!m_isOPM && field == FMLfoRate)
		return rates[pos & 7];
	return mpt::cfmt::val(pos);
}


// Схема, подписи и значения показанного оператора.
// Частота оператора YM словами: множитель, герцы или нота.
CString OPLInstrDlg::YMFrequencyText(const OPN2Patch &patch, int op) const
{
	const uint8 *reg = &patch[1 + op * 7];
	const int mul = reg[0] & 15, fine = m_opzExtra ? ((*m_opzExtra)[op] & 15) : 0;
	const auto mode = GetFrequencyMode(patch, m_opzTrack, op);
	CString text;
	if(mode == OPZFollowNote || mode == OPZFixedNote)
	{
		// Частоту задаёт нота: полутоны от ноты канала или сама нота.
		const int note = static_cast<int8>((*m_opzTrack)[op * 4 + 1]);
		static constexpr const TCHAR *names[12] = {_T("C-"), _T("C#"), _T("D-"), _T("D#"), _T("E-"), _T("F-"), _T("F#"), _T("G-"), _T("G#"), _T("A-"), _T("A#"), _T("B-")};
		if(mode == OPZFixedNote && note >= 0)
			text.Format(_T("%s%d"), names[note % 12], note / 12);
		else
			text.Format(_T("%+d"), note);
	} else if(m_opzExtra && (reg[2] & 0x20))
	{
		// Фиксированная частота YM2414: (MUL·16 | тонкая) Гц, сдвинутая на диапазон (поле DT).
		text.Format(_T("%d Hz"), ((mul ? mul << 4 : 8) | fine) << ((reg[0] >> 4) & 7));
	} else
	{
		text.Format(_T("x%.4g"), (mul ? mul : 0.5) * (1.0 + fine / 16.0));
	}
	return text;
}


void OPLInstrDlg::UpdateOperatorHelp(const OPN2Patch &patch)
{
	const int algorithm = patch[0] & 7, feedback = (patch[0] >> 3) & 7;
	std::array<uint8, 4> waves{};
	for(int op = 0; op < 4; op++)
	{
		const uint8 *reg = &patch[1 + op * 7];
		waves[op] = static_cast<uint8>(m_opzExtra ? FMWaveView::OPZWaves + (((*m_opzExtra)[op] >> 4) & 7) : 0);
		m_algorithmView.Envelope(op).SetEnvelope(reg[2] & 31, reg[3] & 31, reg[5] >> 4, reg[4] & 31, reg[5] & 15, m_isOPM);
		m_envelopeView[op].SetEnvelope(reg[2] & 31, reg[3] & 31, reg[5] >> 4, reg[4] & 31, reg[5] & 15, m_isOPM);
	}
	m_algorithmView.SetAlgorithm(algorithm, feedback);
	m_algorithmView.SetSelection(m_selectedOp, waves);
	m_algorithmView.SetMuted(MutedOperators());
	std::array<FMAlgorithmView::NodeText, 4> texts;
	for(int i = 0; i < 4; i++)
	{
		const int level = patch[2 + i * 7] & 127;
		texts[i].ratio = YMFrequencyText(patch, i);
		if(level < 127)
			texts[i].loudness.Format(_T("%.4g"), level * -0.75 + 0.0);
		else
			texts[i].loudness = _T("Off");
		texts[i].level = (127 - level) / 127.0f;
		texts[i].silent = level >= 127;
	}
	m_algorithmView.SetTexts(std::move(texts));
	m_waveView.SetWave(waves[m_selectedOp], 8);

	const int op = m_selectedOp;
	const uint8 *reg = &patch[1 + op * 7];
	const bool heard = (FMConvert::CarrierMask[algorithm] >> op) & 1;
	CString caption;
	caption.Format(heard ? _T("Operator %d: heard") : _T("Operator %d: changes the tone"), op + 1);
	SetTextIfChanged(m_operatorFrame[0], caption);

	CString v[YMRowCount];
	const int fine = m_opzExtra ? ((*m_opzExtra)[op] & 15) : 0;
	const auto mode = GetFrequencyMode(patch, m_opzTrack, op);
	const bool fixed = m_opzExtra && (reg[2] & 0x20), tracked = mode == OPZFollowNote || mode == OPZFixedNote;
	v[YMRowFrequency] = YMFrequencyText(patch, op);
	if(tracked)
		v[YMRowDetune].Format(_T("%+d c"), mpt::saturate_round<int>(OPZTrackPitch(*m_opzTrack, op) * 100.0 / 128.0));
	else if(fixed)
		v[YMRowDetune].Format(_T("x%d"), 1 << ((reg[0] >> 4) & 7));
	else
		v[YMRowDetune].Format(_T("%d"), YMDetune(reg[0]));
	SetTextIfChanged(m_rowLabel[YMRowFrequency], mode == OPZFixedNote ? _T("Note") : tracked ? _T("Semitones") : _T("Frequency"));
	SetTextIfChanged(m_rowLabel[YMRowDetune], tracked ? _T("Fine tune") : fixed ? _T("Range") : _T("Detune"));
	SetTextIfChanged(m_rowLabel[YMRowLevel], heard ? _T("Volume") : _T("Brightness"));
	const auto number = [&](int row, int value) { v[row].Format(_T("%d"), value); };

	const EnvelopeTimes t = CalcEnvelope(reg[2] & 31, reg[3] & 31, reg[5] >> 4, reg[4] & 31, reg[5] & 15, m_isOPM);
	const int sl = reg[5] >> 4;
	v[YMRowLevel].Format(_T("%.4g dB"), (reg[1] & 127) * -0.75 + 0.0);
	if(feedback)
		number(YMRowFeedback, feedback);
	else
		v[YMRowFeedback] = _T("off");
	v[YMRowAttack] = FormatTime(t.attack);
	v[YMRowDecay] = FormatTime((reg[3] & 31) ? t.decay : FMVoice::Infinite);
	if(sl)
		v[YMRowSustainLevel].Format(_T("%d dB"), sl >= 15 ? -93 : sl * -3);
	else
		v[YMRowSustainLevel] = _T("full");
	v[YMRowSustainRate] = t.sustainDbs > 0 ? FormatTime(96.0 / t.sustainDbs) : CString(_T("holds"));
	v[YMRowRelease] = FormatTime(t.release);
	number(YMRowRateScale, reg[2] >> 6);
	if(m_isOPM)
		number(YMRowExtra, reg[4] >> 6);
	else if(reg[6] & 8)
		v[YMRowExtra].Format(_T("mode %d"), reg[6] & 7);
	else
		v[YMRowExtra] = _T("off");
	SetTextIfChanged(m_rowLabel[YMRowExtra], m_isOPM ? _T("Detune 2") : _T("SSG-EG"));
	if(m_opzExtra)
	{
		number(YMRowFine, fine);
		number(YMRowFine + 1, (*m_opzExtra)[4 + op] >> 6);
		number(YMRowFine + 2, (*m_opzExtra)[4 + op] & 7);
	}
	for(const FMLfoField field : LfoSliders)
		v[YMRowLfo + field] = LfoText(field);
	for(int row = 0; row < YMRowCount; row++)
	{
		if(m_rowValue[row].m_hWnd)
			SetTextIfChanged(m_rowValue[row], v[row]);
	}
}


static constexpr int YMToOPLId = 2890, FourOpId = 2891, ToOFM8Id = 2893, ToOPZId = 2894, WaveViewId = 2895, AdvancedId = 2897, RandomKindId = 2898, RandomMixId = 2899, LockId = 2892, CopyId = 2888, PasteId = 2889;

BEGIN_MESSAGE_MAP(OPLInstrDlg, DialogBase)
	ON_WM_HSCROLL()
	ON_WM_SIZE()
	ON_COMMAND(2720, &OPLInstrDlg::Randomize)
	ON_CBN_SELCHANGE(RandomKindId, &OPLInstrDlg::OnRandomKind)
	ON_COMMAND(RandomMixId, &OPLInstrDlg::OnRandomMix)
	ON_COMMAND(2721, &OPLInstrDlg::OnConvertChip)
	ON_COMMAND(2722, &OPLInstrDlg::OnOPLToOPN2)
	ON_CONTROL_RANGE(BN_CLICKED, 2760, 2767, &OPLInstrDlg::OnOperatorListen)
	ON_COMMAND(2723, &OPLInstrDlg::OnOPLToOPM)
	ON_COMMAND(ToOPZId, &OPLInstrDlg::OnOPLToOPZ)
	ON_COMMAND(YMToOPLId, &OPLInstrDlg::OnYMToOPL)
	ON_COMMAND(ToOFM8Id, &OPLInstrDlg::OnToOFM8)
	ON_COMMAND(FourOpId, &OPLInstrDlg::OnFourOperators)
	ON_COMMAND(AdvancedId, &OPLInstrDlg::OnAdvanced)
	ON_COMMAND(LockId, &OPLInstrDlg::OnLockButton)
	ON_COMMAND(CopyId, &OPLInstrDlg::OnCopyOperator)
	ON_COMMAND(PasteId, &OPLInstrDlg::OnPasteOperator)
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
	m_createdSize = m_windowSize;
	CRect units(0, 0, 400, 800);
	MapDialogRect(units);
	m_createdUnits = units.Size();
}


OPLInstrDlg::~OPLInstrDlg()
{
	DestroyWindow();
}


BOOL OPLInstrDlg::OnInitDialog()
{
	DialogBase::OnInitDialog();
	if(m_isOPN2)
	{
		ForEachOPN2Param([&](int id, OPN2Param param)
		{
			GetDlgItem(id)->SendMessage(TBM_SETRANGEMAX, TRUE, param.mask);
		});

		CreateExtraControls();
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


// Окно перешло на экран с другим масштабом: размер растёт вместе с диалогом.
void OPLInstrDlg::OnDPIChanged()
{
	CRect units(0, 0, 400, 800);
	MapDialogRect(units);
	if(m_createdUnits.cx > 0 && m_createdUnits.cy > 0 && units.Width() > 0 && units.Height() > 0)
		m_windowSize = CSize(MulDiv(m_createdSize.cx, units.Width(), m_createdUnits.cx), MulDiv(m_createdSize.cy, units.Height(), m_createdUnits.cy));
	DialogBase::OnDPIChanged();
	m_parent.PostMessage(WM_MOD_VIEWMSG, VIEWMSG_CHIPEDITORSIZE);
}


CSize OPLInstrDlg::GetPreferredSize() const
{
	return m_windowSize;
}


// Расстановка элементов одним пакетом: по одному каждое перемещение — отдельный
// проход через систему и перерисовка. Координаты в единицах диалога, вместе с
// окном они растягиваются; высота строк с текстом постоянная.
class OPLInstrDlg::Placer
{
public:
	Placer(OPLInstrDlg &dlg, int count)
		: m_dlg(dlg)
	{
		CRect client;
		dlg.GetClientRect(client);
		m_sx = std::max(1.0, static_cast<double>(client.Width()) / dlg.m_windowSize.cx);
		m_sy = std::max(1.0, static_cast<double>(client.Height()) / dlg.m_windowSize.cy);
		m_batch = ::BeginDeferWindowPos(count);
	}
	~Placer()
	{
		if(m_batch != nullptr)
			::EndDeferWindowPos(m_batch);
	}
	// stretch — тянуть и высоту (картинки и рамка), иначе по центру строки.
	void operator()(HWND hwnd, int x, int y, int w, int h, bool show = true, bool stretch = false, int dropHeight = 0)
	{
		if(!hwnd)
			return;
		CRect r(x, y, x + w, y + h);
		m_dlg.MapDialogRect(r);
		int height = stretch ? mpt::saturate_round<int>(r.Height() * m_sy) : r.Height();
		const int top = stretch ? mpt::saturate_round<int>(r.top * m_sy) : mpt::saturate_round<int>((r.top + r.Height() / 2.0) * m_sy - height / 2.0);
		height += dropHeight;
		const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
		const int left = mpt::saturate_round<int>(r.left * m_sx), width = mpt::saturate_round<int>(r.Width() * m_sx);
		if(m_batch != nullptr)
			m_batch = ::DeferWindowPos(m_batch, hwnd, nullptr, left, top, width, height, flags);
		if(m_batch == nullptr)
			::SetWindowPos(hwnd, nullptr, left, top, width, height, flags);
	}
	void Hide(HWND hwnd) { (*this)(hwnd, 0, 0, 10, 10, false); }

private:
	OPLInstrDlg &m_dlg;
	double m_sx, m_sy;
	HDWP m_batch;
};


// Редактор OPL: сверху переводы, под ними схема, ниже — один,
// выбранный на схеме оператор.
void OPLInstrDlg::LayoutOPL()
{
	if(!::IsWindow(m_hWnd) || m_windowSize.cx <= 0 || m_windowSize.cy <= 0 || !m_waveView.m_hWnd)
		return;
	{
		Placer place(*this, 90);
		place(m_randomButton, 6, 5, 36, 13);
		place(m_randomKind, 46, 5, 62, 13, true, false, 200);
		place(m_randomMix, 112, 5, 36, 13);
		place(m_fourOpCheck, 156, 5, 86, 13);
		place(m_toOPN2Button, 247, 5, 50, 13);
		place(m_toOPMButton, 300, 5, 50, 13);
		place(m_toOPZButton, 353, 5, 50, 13);
		place(m_toOFM8Button, 406, 5, 50, 13);
		place(m_algorithmView, 6, 23, 450, 88, true, true);

		constexpr int panel = 116, left = 14, right = 232;
		const int shown = m_selectedOp & 1;
		const bool more = m_showAdvanced;
		const auto row = [&](int index, HWND slider, int x, int y, bool on, bool show = true)
		{
			// Справа колонка чуть шире: до края графика.
			const int width = (x == right) ? 122 : 112;
			place(slider, x + 54, y, width, 12, on && show);
			// Подпись у строки одна на два набора ползунков.
			if(!on)
				return;
			place(m_rowLabel[index], x, y + 2, 54, 8, show);
			place(m_rowValue[index], x + 55 + width, y + 2, 39, 8, show);
		};
		for(int op = 0; op < 2; op++)
		{
			const bool on = op == shown;
			place(m_operatorFrame[op], 6, panel, 450, more ? 174 : 108, on, true);
			row(OPLRowLevel, m_volume[op], left, panel + 34, on);
			row(OPLRowFrequency, m_freqMultiplier[op], left, panel + 49, on);
			place(m_envelopeView[op], right, panel + 12, 216, 74, on, true);
			place(m_sustain[op], right + 108, panel + 90, 108, 13, on);
			row(OPLRowAttack, m_attackRate[op], left, panel + 109, on, more);
			row(OPLRowDecay, m_decayRate[op], left, panel + 124, on, more);
			row(OPLRowSustain, m_sustainLevel[op], left, panel + 139, on, more);
			row(OPLRowRelease, m_releaseRate[op], left, panel + 154, on, more);
			row(OPLRowKeyScale, m_levelScaling[op], right, panel + 109, on, more);
			place(m_scaleEnv[op], right, panel + 125, 216, 10, on && more);
			place(m_vibrato[op], right, panel + 140, 216, 10, on && more);
			place(m_tremolo[op], right, panel + 155, 216, 10, on && more);
			place(m_waveform[op], 0, 0, 10, 10, false);
		}
		for(int op = 0; op < 4; op++)
		{
			place(m_opSoloButton[op], right, panel + 90, 32, 13, op == m_selectedOp);
			place(m_opMuteButton[op], right + 35, panel + 90, 32, 13, op == m_selectedOp);
		}
		place(m_lockButton, right + 70, panel + 90, 32, 13);
		place(m_copyButton, left + 68, panel + 90, 42, 13);
		place(m_pasteButton, left + 113, panel + 90, 42, 13);
		place(m_waveView, left, panel + 12, 206, 18, true, true);
		// Обратная связь у голоса одна, у первого оператора.
		row(OPLRowFeedback, m_feedback, left, panel + 64, true, m_selectedOp == 0);
		place(m_advancedButton, left, panel + 90, 64, 13);
		place(m_additive, 0, 0, 10, 10, false);
	}
	Invalidate(TRUE);
}


// Редактор YM: те же места, что у OPL. Видны ползунки одного оператора,
// наборы остальных спрятаны и хранят их значения.
void OPLInstrDlg::LayoutOPN2()
{
	if(!::IsWindow(m_hWnd) || !m_waveView.m_hWnd || m_windowSize.cx <= 0)
		return;
	CRect client;
	GetClientRect(client);
	const bool isOPZ = m_opzExtra != nullptr, more = m_showAdvanced;
	if(client.Size() == m_layoutSize && m_isOPM == m_layoutOPM && isOPZ == m_layoutOPZ && m_selectedOp == m_layoutOp && more == m_layoutAdvanced)
		return;
	m_layoutSize = client.Size();
	m_layoutOPM = m_isOPM;
	m_layoutOPZ = isOPZ;
	m_layoutOp = m_selectedOp;
	m_layoutAdvanced = more;
	m_advancedButton.SetCheck(more ? BST_CHECKED : BST_UNCHECKED);
	{
		Placer place(*this, 160);
		const auto item = [this](int id) { return ::GetDlgItem(m_hWnd, id); };
		place(m_randomButton, 6, 5, 36, 13);
		place(m_randomKind, 46, 5, 62, 13, true, false, 200);
		place(m_randomMix, 112, 5, 36, 13);
		place(item(2558), 156, 7, 100, 9);
		place(m_convertButton, 300, 5, 50, 13);
		place(m_toOPLButton, 353, 5, 50, 13);
		place(m_toOFM8Button, 406, 5, 50, 13);
		place(m_algorithmView, 6, 23, 450, 88, true, true);
		place.Hide(item(IDC_OPN2_FIRST));

		constexpr int panel = 116, left = 14, right = 232;
		place(m_operatorFrame[0], 6, panel, 450, more ? (m_isOPM ? 204 : 191) : 108, true, true);
		place(m_waveView, left, panel + 12, 206, 18, isOPZ, true);
		place(m_advancedButton, left, panel + 90, 64, 13);
		place(m_copyButton, left + 68, panel + 90, 42, 13);
		place(m_pasteButton, left + 113, panel + 90, 42, 13);
		place(m_lockButton, right + 70, panel + 90, 32, 13);

		// Строка: подпись, ползунок, значение. Наверху крупно, в Advanced — три столбца.
		const auto wide = [&](int row, HWND slider, int y, bool show = true)
		{
			place(m_rowLabel[row], left, y + 2, 54, 8, show);
			place(slider, left + 54, y, 112, 12, show);
			place(m_rowValue[row], left + 167, y + 2, 39, 8, show);
		};
		const auto narrow = [&](int row, HWND slider, int column, int line, bool show = true)
		{
			show = show && more;
			const int x = left + column * 149, y = panel + 109 + line * 13;
			place(m_rowLabel[row], x, y + 2, 50, 8, show);
			place(slider, x + 50, y, 51, 12, show);
			place(m_rowValue[row], x + 101, y + 2, 35, 8, show);
		};

		for(int op = 0; op < 4; op++)
		{
			const int first = IDC_OPN2_FIRST + 2 + op * OPN2Rows;
			if(op == m_selectedOp)
			{
				const int top = panel + (isOPZ ? 33 : 14), step = isOPZ ? 13 : 17;
				wide(YMRowLevel, item(first + 2), top);
				wide(YMRowFrequency, item(first + 0), top + step);
				wide(YMRowDetune, item(first + 1), top + step * 2);
				narrow(YMRowAttack, item(first + 4), 0, 0);
				narrow(YMRowDecay, item(first + 5), 0, 1);
				narrow(YMRowSustainLevel, item(first + 7), 0, 2);
				narrow(YMRowSustainRate, item(first + 6), 0, 3);
				narrow(YMRowRelease, item(first + 8), 0, 4);
				narrow(YMRowRateScale, item(first + 3), 0, 5);
				narrow(YMRowExtra, m_extraSlider[op], 1, 0);
				for(int k = 0; k < OPZRows; k++)
					narrow(YMRowFine + k, m_opzSlider[op][k], 1, 1 + k, isOPZ);
				place(m_amCheck[op], left + 149, panel + 110 + (isOPZ ? 4 : 1) * 13, 136, 10, more);
				place(m_envelopeView[op], right, panel + 12, 216, 74, true, true);
				place(m_opSoloButton[op], right, panel + 90, 32, 13);
				place(m_opMuteButton[op], right + 35, panel + 90, 32, 13);
				place(m_opzFreqMode[op], right + 108, panel + 90, 108, 13, isOPZ, false, 100);
			} else
			{
				for(int row = 0; row < OPN2Rows; row++)
					place.Hide(item(first + row));
				place.Hide(m_extraSlider[op]);
				for(int k = 0; k < OPZRows; k++)
					place.Hide(m_opzSlider[op][k]);
				place.Hide(m_amCheck[op]);
				place.Hide(m_envelopeView[op]);
				place.Hide(m_opSoloButton[op]);
				place.Hide(m_opMuteButton[op]);
				place.Hide(m_opzFreqMode[op]);
			}
			if(op > 0)
				place.Hide(item(IDC_OPN2_GROUP1 + op));
			place.Hide(m_opzWave[op]);
		}
		// Обратная связь у голоса одна, у первого оператора.
		wide(YMRowFeedback, item(IDC_OPN2_FIRST + 1), panel + (isOPZ ? 33 + 39 : 14 + 51), m_selectedOp == 0);

		// LFO — общий для всего голоса.
		narrow(YMRowLfo + FMLfoAMS, m_lfoSlider[FMLfoAMS], 2, 0);
		narrow(YMRowLfo + FMLfoFMS, m_lfoSlider[FMLfoFMS], 2, 1);
		place(m_lfoSetChip, left + 298, panel + 110 + 26, 136, 10, more);
		narrow(YMRowLfo + FMLfoRate, m_lfoSlider[FMLfoRate], 2, 3);
		narrow(YMRowLfo + FMLfoAMD, m_lfoSlider[FMLfoAMD], 2, 4, m_isOPM);
		narrow(YMRowLfo + FMLfoPMD, m_lfoSlider[FMLfoPMD], 2, 5, m_isOPM);
		narrow(YMRowLfo + FMLfoWave, m_lfoSlider[FMLfoWave], 2, 6, m_isOPM);
	}
	Invalidate(TRUE);
}


void OPLInstrDlg::CreateRows(const TCHAR *const *names, int count)
{
	const CRect placeholder(0, 0, 10, 10);
	for(int row = 0; row < count; row++)
	{
		if(!names[row][0])
			continue;
		m_rowLabel[row].Create(names[row], WS_CHILD | WS_VISIBLE | SS_LEFT, placeholder, this);
		m_rowLabel[row].SetFont(GetFont());
		m_rowValue[row].Create(_T(""), WS_CHILD | WS_VISIBLE | SS_RIGHT, placeholder, this);
		m_rowValue[row].SetFont(GetFont());
	}
}


void OPLInstrDlg::CreateExtraControls()
{
	CFont *font = GetFont();
	const CRect placeholder(0, 0, 10, 10);
	m_waveView.Create(this, WaveViewId);
	m_advancedButton.Create(_T("Advanced"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, placeholder, this, AdvancedId);
	m_advancedButton.SetFont(font);
	for(int op = 0; op < 4; op++)
	{
		m_opMuteButton[op].Create(_T("Mute"), WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, placeholder, this, OpMuteId + op);
		m_opMuteButton[op].SetFont(font);
		m_opSoloButton[op].Create(_T("Solo"), WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, placeholder, this, OpSoloId + op);
		m_opSoloButton[op].SetFont(font);
	}
	m_lockButton.Create(_T("Lock"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, placeholder, this, LockId);
	m_lockButton.SetFont(font);
	m_copyButton.Create(_T("Copy"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, placeholder, this, CopyId);
	m_copyButton.SetFont(font);
	m_pasteButton.Create(_T("Paste"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, placeholder, this, PasteId);
	m_pasteButton.SetFont(font);
	m_algorithmView.m_toggleLock = [this](int op) { OnToggleLock(op); };
	m_algorithmView.m_copy = [this](int from, int to, bool swap) { CopyOperator(from, to, swap); };
	m_algorithmView.m_toggleOperator = [this](int op, bool mute, bool first) { OnToggleOperator(op, mute, first); };
	m_algorithmView.m_stepOperator = [this](int op, int step, bool shift) { StepOperator(op, step, shift); };
	if(m_isOPN2)
	{
		for(int op = 0; op < 4; op++)
		{
			m_extraSlider[op].Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_TOOLTIPS, placeholder, this, ExtraSliderId + op);
			m_extraSlider[op].SetRange(0, 8);
			m_amCheck[op].Create(_T("Tremolo (LFO)"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, placeholder, this, AmCheckId + op);
			m_amCheck[op].SetFont(font);
			m_opzWave[op].Create(WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, placeholder, this, OpzWaveId + op);
			m_opzWave[op].SetFont(font);
			for(int wave = 0; wave < 8; wave++)
				m_opzWave[op].AddString(OPLWaveNames[FMWaveView::OPZWaves + wave]);
			for(int k = 0; k < OPZRows; k++)
			{
				m_opzSlider[op][k].Create(WS_CHILD | WS_TABSTOP | TBS_HORZ | TBS_TOOLTIPS, placeholder, this, OpzSliderId + op * OPZRows + k);
				m_opzSlider[op][k].SetRange(0, OpzRanges[k]);
			}
			m_opzFreqMode[op].Create(WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, placeholder, this, OpzFreqModeId + op);
			m_opzFreqMode[op].SetFont(font);
			for(const TCHAR *name : {_T("Ratio"), _T("Fixed Hz"), _T("Follow note"), _T("Fixed note")})
				m_opzFreqMode[op].AddString(name);
		}
		for(const FMLfoField field : LfoSliders)
		{
			m_lfoSlider[field].Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_TOOLTIPS, placeholder, this, LfoSliderId + field);
		}
		m_lfoSetChip.Create(_T("Set chip LFO"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, placeholder, this, LfoSetChipId);
		m_lfoSetChip.SetFont(font);
		m_algorithmView.Create(this, AlgorithmViewId);
		m_algorithmView.m_selectOperator = [this](int op)
		{
			m_selectedOp = op;
			if(!m_opn2Patch)
				return;
			ShowLocks();
			SetRedraw(FALSE);
			UpdateOperatorHelp(*m_opn2Patch);
			LayoutOPN2();
			SetRedraw(TRUE);
			RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
		};
		m_algorithmView.m_connect = [this](int algorithm)
		{
			GetDlgItem(IDC_OPN2_FIRST)->SendMessage(TBM_SETPOS, TRUE, algorithm);
			OPN2ParamsChanged();
		};
		m_waveView.m_changed = [this](int wave)
		{
			m_opzWave[m_selectedOp].SetCurSel(wave);
			OPN2ParamsChanged();
		};
		static constexpr const TCHAR *rowNames[YMRowCount] = {_T("Volume"), _T("Frequency"), _T("Detune"), _T("Feedback"),
			_T("Attack"), _T("Decay"), _T("Sustain level"), _T("Fade"), _T("Release"), _T("Rate scale"), _T("SSG-EG"),
			_T("Fine ratio"), _T("EG shift"), _T("Reverb"),
			_T("Tremolo"), _T("Vibrato"), _T(""), _T("LFO rate"), _T("AM depth"), _T("PM depth"), _T("LFO wave")};
		static_assert(YMRowLfo + FMLfoAMS == 14 && FMLfoFMS == 1 && FMLfoRate == 3 && FMLfoWave == 6);
		CreateRows(rowNames, YMRowCount);
		m_operatorFrame[0] = GetDlgItem(IDC_OPN2_GROUP1)->m_hWnd;
		for(int op = 0; op < 4; op++)
		{
			m_envelopeView[op].Create(this, EnvelopeViewId + op);
			// Перетаскивание графика двигает ползунки и правит патч как обычно.
			m_envelopeView[op].m_changed = [this, op](int ar, int d1r, int d1l, int d2r, int rr)
			{
				const auto set = [&](int row, int value) { GetDlgItem(IDC_OPN2_FIRST + 2 + op * OPN2Rows + row)->SendMessage(TBM_SETPOS, TRUE, OperatorParams[row].ToSlider(value)); };
				set(4, ar);
				set(5, d1r);
				set(6, d2r);
				set(7, d1l);
				set(8, rr);
				OPN2ParamsChanged();
			};
		}
	}
	// Кнопка случайного патча, место ей даёт раскладка.
	CRect button(182, 5, 182 + 32, 5 + 13);
	MapDialogRect(button);
	m_randomButton.Create(_T("Random"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, button, this, RandomButtonId);
	m_randomButton.SetFont(font);
	m_randomKind.Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, button, this, RandomKindId);
	m_randomKind.SetFont(font);
	RandomSound::FillKinds(m_randomKind);
	m_randomMix.Create(_T("Options"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, button, this, RandomMixId);
	m_randomMix.SetFont(font);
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
		m_waveView.m_changed = [this](int wave)
		{
			m_waveform[m_selectedOp & 1].SetCurSel(wave);
			ParamsChanged();
		};
		static constexpr const TCHAR *rowNames[OPLRowCount] = {_T("Volume"), _T("Frequency"), _T("Feedback"), _T("Attack"), _T("Decay"), _T("Sustain level"), _T("Release"), _T("Key scaling")};
		CreateRows(rowNames, OPLRowCount);
		m_fourOpCheck.Create(_T("4 operators"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_CHECKBOX | enabled, placeholder, this, FourOpId);
		m_fourOpCheck.SetFont(font);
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
	if(m_isOPN2)
	{
		LayoutOPN2();
		return;
	}
	m_layoutAdvanced = m_showAdvanced;
	LayoutOPL();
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
	if(!*m_oplPair)
	{
		m_soloBits &= 3;
		m_muteBits &= 3;
	}
	ApplyOperatorListen();
	ShowOPLPatch();
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
}


void OPLInstrDlg::OnRandomKind()
{
	RandomSound::ChosenKind = m_randomKind.GetCurSel() - 1;
	RandomSound::SaveChoices();
}


void OPLInstrDlg::OnRandomMix()
{
	uint32 waves = 0;
	if(!m_isOPN2)
		waves = RandomSound::AllOPLWaves;
	else if(m_opzExtra)
		for(const uint8 wave : RandomSound::OPZWaves)
			waves |= (1u << wave) & RandomSound::AllWaves;
	CRect rect;
	m_randomMix.GetWindowRect(rect);
	ScreenToClient(rect);
	RandomSound::ShowOptions(*this, rect, RandomButtonId, waves, false, [this](bool save)
	{
		if(m_isOPN2 && m_opn2Patch)
		{
			auto &slot = RandomSound::YMDonors[m_opzExtra ? 2 : m_isOPM ? 1 : 0];
			if(save)
				slot = RandomSound::YMVoice{*m_opn2Patch, m_opzExtra ? *m_opzExtra : OPZExtra{}, static_cast<uint8>(m_fmLfo ? (*m_fmLfo)[FMLfoFMS] : 0)};
			return slot.has_value();
		}
		const bool pair = m_oplPair && *m_oplPair;
		auto &slot = RandomSound::OPLDonors[pair];
		if(save && m_patch)
			slot = RandomSound::OPLVoice{*m_patch, pair ? **m_oplPair : OPLPatch{}};
		return slot.has_value();
	}, RandomBrowser(), m_isOPN2 ? RandomSound::WaveMask : RandomSound::OPLWaveMask);
}


RandomSound::Browser OPLInstrDlg::RandomBrowser()
{
	using namespace RandomSound;
	const auto engine = m_isOPN2 ? (m_opzExtra ? Engine::OPZ : m_isOPM ? Engine::OPM : Engine::OPN)
		: (m_oplPair && *m_oplPair ? Engine::OPL4 : Engine::OPL2);
	return {engine, [this]()
	{
		Voice data;
		const auto append = [&](const auto &a) { data.insert(data.end(), a.begin(), a.end()); };
		if(m_isOPN2 && m_opn2Patch)
		{
			append(*m_opn2Patch);
			append(m_fmLfo ? *m_fmLfo : FMLfo{});
			if(m_opzExtra)
			{
				append(*m_opzExtra);
				append(m_opzTrack ? *m_opzTrack : OPZTrack{});
			}
		} else if(!m_isOPN2 && m_patch)
		{
			append(*m_patch);
			data.back() = 0;  // Preserve the destination's channel settings.
			if(m_oplPair && *m_oplPair)
			{
				append(**m_oplPair);
				data.back() = 0;
			}
			append(m_oplExtra ? *m_oplExtra : NoOPLVoiceExtra);
		}
		return data;
	}, [this](const Voice &data)
	{
		if(data.empty() || data.size() != RandomBrowser().current().size())
			return;
		auto pos = data.begin();
		const auto read = [&](auto &a) { std::copy_n(pos, a.size(), a.begin()); pos += a.size(); };
		const uint8 locked = LockedOperators();
		if(m_isOPN2)
		{
			OPN2Patch patch;
			FMLfo lfo;
			OPZExtra extra{};
			OPZTrack track{};
			read(patch);
			read(lfo);
			if(m_opzExtra)
			{
				read(extra);
				read(track);
			}
			if(locked)
				patch = MixUnlocked(*m_opn2Patch, patch, AllParts, m_opzExtra ? *m_opzExtra : OPZExtra{}, extra, locked);
			if(locked && m_fmLfo)
				lfo = *m_fmLfo;
			if(m_opzTrack)
				for(int op = 0; op < 4; op++)
					if(locked & (1 << op))
						std::copy_n(m_opzTrack->begin() + op * 4, 4, track.begin() + op * 4);
			ApplyYM(patch, extra, track, lfo);
		} else
		{
			const bool pair = m_oplPair && *m_oplPair;
			OPLPatch first, second{};
			OPLVoiceExtra extra;
			read(first);
			if(pair)
				read(second);
			read(extra);
			if(locked)
			{
				first = MixUnlocked(*m_patch, first, AllParts, pair, locked & 3, true);
				if(pair)
					second = MixUnlocked(**m_oplPair, second, AllParts, true, locked >> 2, true);
				if(m_oplExtra)
					for(int op = 0; op < 4; op++)
						if(locked & (1 << op))
							extra[op] = (*m_oplExtra)[op];
			}
			ApplyOPL(first, second, extra);
		}
	}};
}


// Случайный инструмент выбранного вида: числа — вокруг настоящих голосов.
void OPLInstrDlg::Randomize()
{
	const bool fourOps = m_isOPN2 || (m_oplPair && *m_oplPair);
	if(LockedOperators() == (fourOps ? 0x0F : 0x03))
		return;
	using namespace RandomSound;
	const auto &ym = YMDonors[m_opzExtra ? 2 : m_isOPM ? 1 : 0];
	const auto &opl = OPLDonors[fourOps];
	if(!Parts || !Ready(m_isOPN2 ? ym.has_value() : opl.has_value()))
		return;
	Generate(RandomBrowser(), [&]
	{
		if(CurrentMode == Mode::Hybrid)
		{
			if(m_isOPN2 && m_opn2Patch)
				StoreYMVoice(ym->patch, ym->extra, ym->vibrato);
			else if(!m_isOPN2 && m_patch)
				StoreOPLVoice((*opl)[0], (*opl)[1]);
			return;
		}
		if(CurrentMode == Mode::Mutation)
		{
			if(m_isOPN2 && m_opn2Patch)
			{
				auto next = *m_opn2Patch;
				VaryYM(next, false);
				StoreYMVoice(next, m_opzExtra ? *m_opzExtra : OPZExtra{}, static_cast<uint8>(m_fmLfo ? (*m_fmLfo)[FMLfoFMS] : 0));
			} else if(!m_isOPN2 && m_patch)
			{
				auto first = *m_patch, second = fourOps ? **m_oplPair : OPLPatch{};
				VaryOPL(first, false);
				if(fourOps)
					VaryOPL(second, false);
				StoreOPLVoice(first, second);
			}
			return;
		}
		if(ChosenKind == Wild && CurrentMode == Mode::Classic)
		{
			RandomizeWild();
			return;
		}
		auto &random = RandomSound::Random();
		const int kind = random.PickKind(RandomSound::ChosenKind);
		if(m_isOPN2 && m_opn2Patch)
		{
			const auto make = [&]
			{
				OPN2Patch patch = random.YM(kind, m_isOPM, ((RandomSound::Parts & RandomSound::PartScheme) && !LockedOperators()) ? -1 : (*m_opn2Patch)[0] & 7);
				OPZExtra extra{};
				if(m_opzExtra)
				{
					std::array<uint8, 4> waves;
					random.WavesOPZ(patch, waves, kind);
					for(size_t op = 0; op < waves.size(); op++)
						extra[op] = static_cast<uint8>(waves[op] << 4);
				}
				if(CurrentMode == Mode::Creative)
				{
					OPZExtra otherExtra = extra;
					patch = RandomSound::Mix(patch, random.YM(kind, m_isOPM), DrawParts(PartFrequencies | PartEnvelopes | PartLevels, 50, true), extra, otherExtra);
					extra = otherExtra;
				} else if(CurrentMode == Mode::Experimental)
					VaryYM(patch, true);
				return std::make_pair(patch, extra);
			};
			static Chooser choosers[3];
			const auto [patch, extra] = choosers[m_opzExtra ? 2 : m_isOPM ? 1 : 0].Pick(kind, make, [this](const auto &voice)
			{
				ModSample sample;
				sample.Initialize(MOD_TYPE_MPT);
				sample.uFlags.set(CHN_ADLIB);
				sample.isOPN2 = true;
				sample.isOPM = m_isOPM;
				sample.isOPZ = m_opzExtra != nullptr;
				sample.opn2 = voice.first;
				sample.opz = voice.second;
				return FMToOFM8::FromYM(sample);
			});
			StoreYMVoice(patch, extra, static_cast<uint8>(random.HasVibrato(kind) ? random.Int(1, 3) : 0));
		} else if(!m_isOPN2 && m_patch)
		{
			const auto make = [&]
			{
				auto voice = fourOps ? LayeredOPL(kind) : OPLVoice{random.OPL2(kind)};
				if(CurrentMode == Mode::Creative)
				{
					const auto other = fourOps ? LayeredOPL(kind) : OPLVoice{random.OPL2(kind)};
					const auto take = DrawParts(PartFrequencies | PartEnvelopes | PartLevels, 50, true);
					for(int i = 0; i < (fourOps ? 2 : 1); i++)
						voice[i] = RandomSound::Mix(voice[i], other[i], take, fourOps);
				} else if(CurrentMode == Mode::Experimental)
				{
					VaryOPL(voice[0], true);
					if(fourOps)
						VaryOPL(voice[1], true);
				}
				return voice;
			};
			static Chooser choosers[2];
			const auto voice = choosers[fourOps].Pick(kind, make, [fourOps](const OPLVoice &regs)
			{
				ModSample sample;
				sample.Initialize(MOD_TYPE_MPT);
				sample.uFlags.set(CHN_ADLIB);
				sample.adlib = regs[0];
				if(fourOps)
					sample.oplPair = std::make_shared<OPLPatch>(regs[1]);
				return FMToOFM8::FromOPL(sample);
			});
			StoreOPLVoice(voice[0], voice[1]);
		}
	});
}


// Записать новый голос YM: меняется только то, что выбрано в настройках кнопки Random.
void OPLInstrDlg::StoreYMVoice(const OPN2Patch &fresh, OPZExtra extra, uint8 vibrato)
{
	const uint32 parts = RandomSound::ActiveParts(RandomSound::Parts);
	if(!parts)
		return;
	const uint8 locked = LockedOperators();
	auto result = RandomSound::MixUnlocked(*m_opn2Patch, fresh, parts, m_opzExtra ? *m_opzExtra : OPZExtra{}, extra, locked);
	RandomSound::SmoothYM(*m_opn2Patch, result, parts);
	if(!RandomSound::AudibleYM(*m_opn2Patch, result))
		return;
	auto track = m_opzTrack ? *m_opzTrack : OPZTrack{};
	auto lfo = m_fmLfo ? *m_fmLfo : FMLfo{};
	if(RandomSound::CurrentMode != RandomSound::Mode::Mutation && m_opzTrack && (parts & RandomSound::PartFrequencies))
		for(int op = 0; op < 4; op++)
			if(!(locked & (1 << op)))
				std::fill_n(track.begin() + op * 4, 4, uint8(0));
	if((parts & RandomSound::PartVibrato) && !locked)
	{
		if(RandomSound::CurrentMode != RandomSound::Mode::Mutation)
			lfo[FMLfoAMS] = 0;
		lfo[FMLfoFMS] = vibrato;
	}
	ApplyYM(result, extra, track, lfo);
}


void OPLInstrDlg::ApplyYM(const OPN2Patch &patch, const OPZExtra &extra, const OPZTrack &track, const FMLfo &lfo)
{
	if(*m_opn2Patch == patch && (!m_opzExtra || *m_opzExtra == extra) && (!m_opzTrack || *m_opzTrack == track) && (!m_fmLfo || *m_fmLfo == lfo))
		return;
	PrepareUndo();
	*m_opn2Patch = patch;
	if(m_opzExtra)
		*m_opzExtra = extra;
	if(m_opzTrack)
		*m_opzTrack = track;
	if(m_fmLfo)
	{
		*m_fmLfo = lfo;
		SetPatch(*m_opn2Patch, m_isOPM, *m_fmLfo, m_opMute, m_opzExtra, m_opzTrack, m_opLock);
	}
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
}


// Записать голос OPL целиком; second нужен, когда операторов четыре.
void OPLInstrDlg::StoreOPLVoice(OPLPatch first, OPLPatch second)
{
	const uint32 parts = RandomSound::ActiveParts(RandomSound::Parts);
	if(!parts)
		return;
	const bool fourOp = m_oplPair && *m_oplPair;
	const uint8 locked = LockedOperators();
	first = RandomSound::MixUnlocked(*m_patch, first, parts, fourOp, locked & 3, locked != 0);
	if(fourOp)
		second = RandomSound::MixUnlocked(**m_oplPair, second, parts, true, locked >> 2, locked != 0);
	RandomSound::SmoothOPL(*m_patch, first, parts);
	if(fourOp)
		RandomSound::SmoothOPL(**m_oplPair, second, parts);
	const auto audible = [](const OPLPatch &p, int op) { return (p[2 + op] & 63) < 56 && (p[4 + op] >> 4); };
	const bool a = first[10] & 1, b = second[10] & 1;
	if(!(a && audible(first, 0)) && !((!fourOp || (!a && b)) && audible(first, 1))
		&& !(fourOp && (audible(second, 1) || (a && b && audible(second, 0)))))
		return;
	auto extra = m_oplExtra ? *m_oplExtra : NoOPLVoiceExtra;
	if(RandomSound::CurrentMode != RandomSound::Mode::Mutation && (parts & RandomSound::PartEnvelopes))
		for(int op = 0; op < (fourOp ? 4 : 2); op++)
			if(!(locked & (1 << op)))
				extra[op] = OPLReleaseKeep;
	ApplyOPL(first, second, extra);
}


void OPLInstrDlg::ApplyOPL(OPLPatch first, OPLPatch second, const OPLVoiceExtra &extra)
{
	const bool pair = m_oplPair && *m_oplPair;
	first[11] = (*m_patch)[11];
	if(pair)
		second[11] = (**m_oplPair)[11];
	if(*m_patch == first && (!pair || **m_oplPair == second) && (!m_oplExtra || *m_oplExtra == extra))
		return;
	PrepareUndo();
	{
		CriticalSection cs;
		*m_patch = first;
		if(pair)
			*m_oplPair = std::make_shared<OPLPatch>(second);
		if(m_oplExtra)
			*m_oplExtra = extra;
	}
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
	ShowOPLPatch();
}


// Всё случайно, но почти всегда слышно: несущие операторы громкие,
// модуляторы тише, атака быстрая, множители чаще маленькие.
void OPLInstrDlg::RandomizeWild()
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
		OPZExtra extra{};
		for(int op = 0; m_opzExtra && op < 4; op++)
		{
			const int wave = rnd(0, 2) ? 0 : rnd(1, 7);
			if((RandomSound::WaveMask >> RandomSound::OPZWaves[wave]) & 1)
				extra[op] = static_cast<uint8>(wave << 4);
		}
		// Случайный патч чаще без LFO, иногда с лёгким вибрато.
		StoreYMVoice(patch, extra, static_cast<uint8>(rnd(0, 4) == 0 ? rnd(1, 3) : 0));
	} else if(!m_isOPN2 && m_patch)
	{
		const auto make = [&]()
		{
			OPLPatch patch{{}};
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
				const int wave = rnd(0, 3) == 0 ? rnd(1, 7) : 0;
				patch[8 + op] = static_cast<uint8>(((RandomSound::OPLWaveMask >> wave) & 1) ? wave : 0);
			}
			return patch;
		};
		const OPLPatch first = make();
		StoreOPLVoice(first, make());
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

	// Берём фокус у вида и у рамок вокруг него (смена вкладки), но не у соседних полей:
	// номер сэмпла листают колесом, и поле не должно его терять.
	const HWND focus = ::GetFocus(), view = ::GetParent(m_hWnd);
	if(focus == nullptr || focus == view || ::IsChild(focus, view) || (::IsChild(view, focus) && !::IsChild(m_hWnd, focus)))
	{
		if(::IsChild(m_hWnd, m_lastFocusItem))
			::SetFocus(m_lastFocusItem);
		else
			NextDlgCtrl();
	}
}


void OPLInstrDlg::SetPatch(OPLPatch &patch, std::shared_ptr<const OPLPatch> *pair, OPLVoiceExtra *release, uint8 *opMute, uint8 *opLock)
{
	m_opLock = opLock;
	// Другой инструмент: выбран последний оператор, он слышен всегда.
	if(m_patch != &patch)
		m_selectedOp = (pair && *pair) ? 3 : 1;
	m_patch = &patch;
	m_oplPair = pair;
	m_oplExtra = release;
	ShowOperatorListen(opMute);
	ShowOPLPatch();
}


void OPLInstrDlg::ShowOPLPatch()
{
	m_randomKind.SetCurSel(RandomSound::ChosenKind + 1);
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
	ShowLocks();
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


void OPLInstrDlg::SetPatch(OPN2Patch &patch, bool opm, FMLfo &lfo, uint8 *opMute, OPZExtra *opz, OPZTrack *opzTrack, uint8 *opLock)
{
	m_opLock = opLock;
	m_opzExtra = opz;
	m_opzTrack = opz ? opzTrack : nullptr;
	ShowOperatorListen(opMute);
	m_randomKind.SetCurSel(RandomSound::ChosenKind + 1);
	// Ползунки при TBM_SETPOS/SetRange рисуются сразу, каждый отдельно; рисуем один раз в конце.
	SetRedraw(FALSE);
	SetDlgItemText(2558, opz ? _T("YM2414 / OPZ") : opm ? _T("YM2151 / OPM") : _T("YM2612 / OPN2"));
	m_isOPM = opm;
	if(m_convertButton.m_hWnd)
		m_convertButton.SetWindowText(opm ? _T("To YM2612") : _T("To YM2151"));
	m_isOPM = opm;
	ForEachOPN2Param([&](int id, OPN2Param param)
	{
		GetDlgItem(id)->SendMessage(TBM_SETPOS, TRUE, param.ToSlider((patch[param.reg] >> param.shift) & param.mask));
	});
	UpdateFrequencySliders(patch);
	for(int op = 0; op < 4; op++)
	{
		if(!m_extraSlider[op].m_hWnd)
			continue;
		if(opm)
		{
			// YM2151: Detune 2, два старших бита регистра D2R.
			m_extraSlider[op].SetRange(0, 3, TRUE);
			m_extraSlider[op].SetPos(patch[1 + op * 7 + 4] >> 6);
		} else
		{
			// YM2612: SSG-EG. 0 — выключен, 1–8 — режимы 0–7 (с битом включения).
			const uint8 ssg = patch[1 + op * 7 + 6];
			m_extraSlider[op].SetRange(0, 8, TRUE);
			m_extraSlider[op].SetPos((ssg & 8) ? (ssg & 7) + 1 : 0);
		}
	}
	for(int op = 0; op < 4; op++)
	{
		if(m_amCheck[op].m_hWnd)
			m_amCheck[op].SetCheck((patch[1 + op * 7 + 3] & 0x80) ? BST_CHECKED : BST_UNCHECKED);
		if(m_opzWave[op].m_hWnd)
		{
			m_opzWave[op].SetCurSel(opz ? ((*opz)[op] >> 4) & 7 : 0);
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
		const int ranges[FMLfoFields] = {3, 7, 0, opm ? 255 : 7, 127, 127, 3};
		for(const FMLfoField field : LfoSliders)
		{
			m_lfoSlider[field].SetRange(0, ranges[field], TRUE);
			m_lfoSlider[field].SetPos(lfo[field]);
		}
		m_lfoSetChip.SetCheck((lfo[FMLfoFlags] & FMLfoSetChip) ? BST_CHECKED : BST_UNCHECKED);
	}
	m_fmLfo = &lfo;
	// Другой инструмент: выбран последний оператор, он слышен всегда.
	if(m_opn2Patch != &patch)
		m_selectedOp = 3;
	m_opn2Patch = &patch;
	UpdateLfoEnable();
	UpdateOperatorHelp(patch);
	ShowLocks();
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
			if(mode == OPZFixedHz || (m_opzExtra && (patch[1 + op * 7 + 2] & 0x20)))
				set(op, 1, 0, 7, (reg >> 4) & 7);
			else
				set(op, 1, -3, 3, YMDetune(reg));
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
		int value = param.ToSlider(static_cast<int>(GetDlgItem(id)->SendMessage(TBM_GETPOS)));
		if(const int index = id - IDC_OPN2_FIRST - 2; index >= 0 && index % OPN2Rows == 1
			&& GetFrequencyMode(*m_opn2Patch, m_opzTrack, index / OPN2Rows) == OPZRatio && !(m_opzExtra && (patch[1 + index / OPN2Rows * 7 + 2] & 0x20)))
		{
			// Ползунок расстройки идёт от -3 до 3. «Минус ноль» из файла остаётся как был.
			const uint8 old = patch[param.reg];
			value = value == YMDetune(old) ? (old >> 4) & 7 : value >= 0 ? value : 4 - value;
		}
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


void OPLInstrDlg::OnHScroll(UINT code, UINT, CScrollBar *)
{
	m_sliderDragged = (code == TB_THUMBTRACK);
	if(!m_sliderDragged)
		m_sliderUndone = false;
	ParamsChanged();
	m_sliderDragged = false;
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
	if(id == RandomMixId)
		return RandomSound::OptionsTooltip;
	if(id == RandomKindId)
		return _T("What the Random button makes. The kinds are modelled on real instruments, \"Anything goes\" is pure chance.");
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
	if(id == LockId)
		return _T("Random leaves this operator and the scheme exactly as they are");
	if(id == CopyId)
		return _T("Copy the sound of this operator. Or drag an operator onto another with Ctrl");
	if(id == PasteId)
		return _T("Paste the copied sound into this operator. Works between instruments too");
	if(id == WaveViewId)
		return m_waveView.Describe();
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
	if(id >= LfoSliderId && id < LfoSliderId + FMLfoFields)
	{
		static constexpr const TCHAR *names[FMLfoFields] = {_T("Tremolo depth of this voice (AMS): "), _T("Vibrato depth of this voice (FMS / PMS): "), _T(""),
			_T("LFO speed: "), _T("LFO AM depth: "), _T("LFO PM depth: "), _T("LFO waveform: ")};
		return names[id - LfoSliderId] + LfoText(id - LfoSliderId);
	}
	if(m_isOPN2 && slider != nullptr && id >= IDC_OPN2_FIRST + 2u && id < IDC_OPN2_FIRST + 2u + 4 * OPN2Rows)
	{
		// Значение регистра: его знают по другим редакторам.
		static constexpr const TCHAR *names[OPN2Rows] = {_T("Multiplier"), _T("Detune"), _T("Total Level"), _T("Rate Scale"), _T("Attack Rate"), _T("Decay Rate"), _T("Sustain Rate"), _T("Sustain Level"), _T("Release Rate")};
		const int row = (id - IDC_OPN2_FIRST - 2) % OPN2Rows;
		text.Format(_T("%s: %d"), names[row], OperatorParams[row].ToSlider(slider->GetPos()));
		return text;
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
