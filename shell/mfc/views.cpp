/*
 * views.cpp
 * ---------
 * Purpose: Views, scrolling, dialog-based views and the splitter of the MFC replacement.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"

#include <algorithm>
#include <climits>

using shell::State;

IMPLEMENT_DYNAMIC(CView, CWnd)
IMPLEMENT_DYNAMIC(CScrollView, CView)
IMPLEMENT_DYNAMIC(CFormView, CScrollView)
IMPLEMENT_DYNAMIC(CSplitterWnd, CWnd)

/////////////////////////////////////////////////////////////////////////////
// CView

BEGIN_MESSAGE_MAP(CView, CWnd)
	ON_WM_CREATE()
	ON_WM_DESTROY()
	ON_WM_PAINT()
	ON_MESSAGE(WM_MOUSEACTIVATE, &CView::OnMouseActivate)
	ON_MESSAGE(WM_INITIALUPDATE, &CView::OnMsgInitialUpdate)
END_MESSAGE_MAP()

CView::~CView()
{
	if(m_pDocument != nullptr)
		m_pDocument->RemoveView(this);
}

BOOL CView::PreCreateWindow(CREATESTRUCT &cs)
{
	if(cs.lpszClass == nullptr)
		cs.lpszClass = shell::FrameOrViewClass();
	if(cs.style & WS_BORDER)
	{
		cs.dwExStyle |= WS_EX_CLIENTEDGE;
		cs.style &= ~WS_BORDER;
	}
	return TRUE;
}

int CView::OnCreate(LPCREATESTRUCT cs)
{
	if(CWnd::OnCreate(cs) == -1)
		return -1;
	const auto *context = static_cast<const CCreateContext *>(cs->lpCreateParams);
	if(context != nullptr && context->m_pCurrentDoc != nullptr)
		context->m_pCurrentDoc->AddView(this);
	return 0;
}

void CView::OnDestroy()
{
	CFrameWnd *frame = GetParentFrame();
	if(frame != nullptr && frame->GetActiveView() == this)
		frame->SetActiveView(nullptr);
	CWnd::OnDestroy();
}

void CView::OnPaint()
{
	CPaintDC dc(this);
	OnPrepareDC(&dc);
	OnDraw(&dc);
}

BOOL CView::OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo)
{
	return CWnd::OnCmdMsg(nID, nCode, pExtra, pHandlerInfo) || (m_pDocument != nullptr && m_pDocument->OnCmdMsg(nID, nCode, pExtra, pHandlerInfo));
}

void CView::OnActivateView(BOOL activate, CView *, CView *)
{
	if(activate && IsTopParentActive())
		SetFocus();
}

LRESULT CView::OnMouseActivate(WPARAM, LPARAM)
{
	const LRESULT result = Default();
	if(result == MA_NOACTIVATE || result == MA_NOACTIVATEANDEAT)
		return result;
	if(CFrameWnd *frame = GetParentFrame())
	{
		const HWND focus = ::GetFocus();
		if(frame->GetActiveView() == this && focus != m_hWnd && !::IsChild(m_hWnd, focus))
			OnActivateView(TRUE, this, this);
		else
			frame->SetActiveView(this);
	}
	return result;
}

void CView::CalcWindowRect(LPRECT rect, UINT adjustType)
{
	if(adjustType == 0)
	{
		CWnd::CalcWindowRect(rect, adjustType);
		return;
	}
	::AdjustWindowRectEx(rect, 0, FALSE, GetExStyle());
	const DWORD style = GetStyle();
	if(style & WS_VSCROLL)
		rect->right += ::GetSystemMetrics(SM_CXVSCROLL);
	if(style & WS_HSCROLL)
		rect->bottom += ::GetSystemMetrics(SM_CYHSCROLL);
}

CScrollBar *CView::GetScrollBarCtrl(int) const { return nullptr; }

BOOL CView::OnScroll(UINT, UINT, BOOL) { return FALSE; }
BOOL CView::OnScrollBy(CSize, BOOL) { return FALSE; }

/////////////////////////////////////////////////////////////////////////////
// CScrollView

BEGIN_MESSAGE_MAP(CScrollView, CView)
	ON_WM_SIZE()
	ON_WM_HSCROLL()
	ON_WM_VSCROLL()
	ON_WM_MOUSEWHEEL()
END_MESSAGE_MAP()

const SIZE CScrollView::sizeDefault = {0, 0};

CScrollView::CScrollView() = default;

void CScrollView::SetScrollSizes(int mapMode, SIZE total, const SIZE &page, const SIZE &line)
{
	// Трекер работает только в пикселях (MM_TEXT)
	const int oldMode = std::exchange(m_nMapMode, mapMode);
	m_totalLog = m_totalDev = total;
	m_pageDev = page;
	m_lineDev = line;
	if(m_pageDev.cx == 0)
		m_pageDev.cx = m_totalDev.cx / 10;
	if(m_pageDev.cy == 0)
		m_pageDev.cy = m_totalDev.cy / 10;
	if(m_lineDev.cx == 0)
		m_lineDev.cx = m_pageDev.cx / 10;
	if(m_lineDev.cy == 0)
		m_lineDev.cy = m_pageDev.cy / 10;
	if(m_hWnd != nullptr)
	{
		UpdateBars();
		if(oldMode != mapMode)
			Invalidate(TRUE);
	}
}

CPoint CScrollView::GetDeviceScrollPosition() const { return CPoint(GetScrollPos(SB_HORZ), GetScrollPos(SB_VERT)); }

void CScrollView::ScrollToPosition(POINT point)
{
	point.x = std::clamp<LONG>(point.x, 0, std::max(0, GetScrollLimit(SB_HORZ)));
	point.y = std::clamp<LONG>(point.y, 0, std::max(0, GetScrollLimit(SB_VERT)));
	ScrollToDevicePosition(point);
}

void CScrollView::ScrollToDevicePosition(POINT point)
{
	const int x = GetScrollPos(SB_HORZ);
	SetScrollPos(SB_HORZ, point.x);
	const int y = GetScrollPos(SB_VERT);
	SetScrollPos(SB_VERT, point.y);
	ScrollWindow(x - point.x, y - point.y);
}

void CScrollView::GetScrollBarSizes(CSize &sizeSB)
{
	const int border = (GetStyle() & WS_BORDER) ? 1 : 0;
	sizeSB.cx = ::GetSystemMetrics(SM_CXVSCROLL) - border;
	sizeSB.cy = ::GetSystemMetrics(SM_CYHSCROLL) - border;
}

// Размер окна, как если бы полос прокрутки не было. FALSE: полосы в такое окно не помещаются.
BOOL CScrollView::GetTrueClientSize(CSize &size, CSize &sizeSB)
{
	CRect rect;
	GetClientRect(rect);
	size = rect.Size();
	GetScrollBarSizes(sizeSB);
	const DWORD style = GetStyle();
	if(style & WS_VSCROLL)
		size.cx += sizeSB.cx;
	if(style & WS_HSCROLL)
		size.cy += sizeSB.cy;
	return size.cx > sizeSB.cx && size.cy > sizeSB.cy;
}

void CScrollView::GetScrollBarState(CSize sizeClient, CSize &needSB, CSize &sizeRange, CPoint &move, BOOL insideClient)
{
	CSize bars;
	GetScrollBarSizes(bars);
	if(!insideClient)
		bars = CSize(0, 0);
	sizeRange = m_totalDev - sizeClient;
	move = GetDeviceScrollPosition();

	// Полоса сама отнимает место, поэтому из-за одной может понадобиться и вторая
	bool horz = sizeRange.cx > 0;
	if(horz)
		sizeRange.cy += bars.cy;
	else
		move.x = 0;
	const bool vert = sizeRange.cy > 0;
	if(vert)
		sizeRange.cx += bars.cx;
	else
		move.y = 0;
	if(vert && !horz && sizeRange.cx > 0)
	{
		horz = true;
		sizeRange.cy += bars.cy;
	}
	if(sizeRange.cx > 0)
		move.x = std::min(move.x, sizeRange.cx);
	if(sizeRange.cy > 0)
		move.y = std::min(move.y, sizeRange.cy);
	needSB = CSize(horz, vert);
}

void CScrollView::UpdateBars()
{
	if(m_bInsideUpdate)
		return;  // включение полосы меняет размер окна и приводит сюда же
	m_bInsideUpdate = TRUE;

	CSize client, bars;
	if(!GetTrueClientSize(client, bars))
	{
		CRect rect;
		GetClientRect(rect);
		if(rect.right > 0 && rect.bottom > 0)
			EnableScrollBarCtrl(SB_BOTH, FALSE);
		m_bInsideUpdate = FALSE;
		return;
	}
	CSize need, range;
	CPoint move;
	GetScrollBarState(client, need, range, move, TRUE);
	if(need.cx)
		client.cy -= bars.cy;
	if(need.cy)
		client.cx -= bars.cx;
	ScrollToDevicePosition(move);

	SCROLLINFO info{};
	info.cbSize = sizeof(info);
	info.fMask = SIF_PAGE | SIF_RANGE;
	EnableScrollBarCtrl(SB_HORZ, need.cx);
	if(need.cx)
	{
		info.nPage = client.cx;
		info.nMax = m_totalDev.cx - 1;
		SetScrollInfo(SB_HORZ, &info, TRUE);
	}
	EnableScrollBarCtrl(SB_VERT, need.cy);
	if(need.cy)
	{
		info.nPage = client.cy;
		info.nMax = m_totalDev.cy - 1;
		SetScrollInfo(SB_VERT, &info, TRUE);
	}
	m_bInsideUpdate = FALSE;
}

void CScrollView::CalcWindowRect(LPRECT rect, UINT adjustType)
{
	if(adjustType == 0)
	{
		CWnd::CalcWindowRect(rect, adjustType);
		return;
	}
	::AdjustWindowRectEx(rect, 0, FALSE, GetExStyle());
	const CSize range = m_totalDev - CSize(rect->right - rect->left, rect->bottom - rect->top);
	CSize bars;
	GetScrollBarSizes(bars);
	if(range.cy > 0)
		rect->right += bars.cx;
	if(range.cx > 0)
		rect->bottom += bars.cy;
}

void CScrollView::OnSize(UINT type, int cx, int cy)
{
	CView::OnSize(type, cx, cy);
	UpdateBars();
}

void CScrollView::OnHScroll(UINT code, UINT pos, CScrollBar *bar)
{
	if(bar == nullptr)
		OnScroll(MAKEWORD(code, 0xFF), pos);
	else
		ReflectLastMsg(bar->m_hWnd);
}

void CScrollView::OnVScroll(UINT code, UINT pos, CScrollBar *bar)
{
	if(bar == nullptr)
		OnScroll(MAKEWORD(0xFF, code), pos);
	else
		ReflectLastMsg(bar->m_hWnd);
}

BOOL CScrollView::OnMouseWheel(UINT flags, short delta, CPoint point)
{
	if((flags & (MK_SHIFT | MK_CONTROL)) || GetParent()->IsKindOf(RUNTIME_CLASS(CSplitterWnd)))
		return FALSE;
	return DoMouseWheel(flags, delta, point);
}

BOOL CScrollView::DoMouseWheel(UINT, short delta, CPoint)
{
	const DWORD style = GetStyle();
	if(!(style & (WS_VSCROLL | WS_HSCROLL)))
		return FALSE;
	UINT lines = 3;
	::SystemParametersInfo(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
	const auto distance = [&](int line, int page) -> int
	{
		if(lines == WHEEL_PAGESCROLL)
			return delta > 0 ? -page : page;
		return std::min(::MulDiv(-delta, static_cast<int>(lines), WHEEL_DELTA) * line, page);
	};
	const CSize move = (style & WS_VSCROLL) ? CSize(0, distance(m_lineDev.cy, m_pageDev.cy)) : CSize(distance(m_lineDev.cx, m_pageDev.cx), 0);
	const BOOL moved = OnScrollBy(move, TRUE);
	if(moved)
		UpdateWindow();
	return moved;
}

BOOL CScrollView::OnScroll(UINT scrollCode, UINT pos, BOOL doScroll)
{
	const auto distance = [pos](int code, int current, int line, int page) -> int
	{
		switch(code)
		{
		case SB_TOP: return -current;
		case SB_BOTTOM: return INT_MAX - current;
		case SB_LINEUP: return -line;
		case SB_LINEDOWN: return line;
		case SB_PAGEUP: return -page;
		case SB_PAGEDOWN: return page;
		case SB_THUMBTRACK: return static_cast<int>(pos) - current;
		default: return 0;
		}
	};
	const CSize move(distance(LOBYTE(scrollCode), GetScrollPos(SB_HORZ), m_lineDev.cx, m_pageDev.cx), distance(HIBYTE(scrollCode), GetScrollPos(SB_VERT), m_lineDev.cy, m_pageDev.cy));
	const BOOL moved = OnScrollBy(move, doScroll);
	if(moved && doScroll)
		UpdateWindow();
	return moved;
}

BOOL CScrollView::OnScrollBy(CSize sizeScroll, BOOL doScroll)
{
	const DWORD style = GetStyle();
	const auto target = [&](int bar, DWORD barStyle, int distance)
	{
		const int current = GetScrollPos(bar);
		const long long wanted = static_cast<long long>(current) + ((style & barStyle) ? distance : 0);
		return static_cast<int>(std::max(0ll, std::min<long long>(wanted, GetScrollLimit(bar))));
	};
	const CPoint old = GetDeviceScrollPosition();
	const CPoint now(target(SB_HORZ, WS_HSCROLL, sizeScroll.cx), target(SB_VERT, WS_VSCROLL, sizeScroll.cy));
	if(now == old)
		return FALSE;
	if(doScroll)
	{
		ScrollWindow(old.x - now.x, old.y - now.y);
		if(now.x != old.x)
			SetScrollPos(SB_HORZ, now.x);
		if(now.y != old.y)
			SetScrollPos(SB_VERT, now.y);
	}
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// CFormView

BEGIN_MESSAGE_MAP(CFormView, CScrollView)
	ON_WM_CREATE()
	ON_WM_SETFOCUS()
	ON_MESSAGE(WM_INITDIALOG, &CFormView::HandleInitDialog)
END_MESSAGE_MAP()

CFormView::CFormView(LPCTSTR templateName) : m_lpszTemplateName(templateName) {}
CFormView::CFormView(UINT templateID) : m_lpszTemplateName(MAKEINTRESOURCE(templateID)) {}

BOOL CFormView::Create(LPCTSTR, LPCTSTR, DWORD style, const RECT &rect, CWnd *parent, UINT id, CCreateContext *context)
{
	m_pCreateContext = context;  // CreateDialog не умеет передавать свой параметр в WM_CREATE
	CREATESTRUCT cs{};
	cs.style = style ? style : (WS_CHILD | WS_VISIBLE | WS_BORDER);
	if(!PreCreateWindow(cs) || !shell::CreateDialogWindow(this, m_lpszTemplateName, parent))
		return FALSE;
	m_pCreateContext = nullptr;

	CWnd::ModifyStyle(WS_BORDER | WS_CAPTION, cs.style & (WS_BORDER | WS_CAPTION));
	ModifyStyleEx(WS_EX_CLIENTEDGE, cs.dwExStyle & WS_EX_CLIENTEDGE);
	SetDlgCtrlID(static_cast<int>(id));
	CRect rectTemplate;
	GetWindowRect(rectTemplate);
	SetScrollSizes(MM_TEXT, rectTemplate.Size());
	if(!ExecuteDlgInit(m_lpszTemplateName))
		return FALSE;
	SetWindowPos(nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
	if(style & WS_VISIBLE)
		ShowWindow(SW_NORMAL);
	return TRUE;
}

int CFormView::OnCreate(LPCREATESTRUCT cs)
{
	cs->lpCreateParams = m_pCreateContext;
	return CScrollView::OnCreate(cs);
}

LRESULT CFormView::HandleInitDialog(WPARAM, LPARAM)
{
	Default();
	return FALSE;
}

void CFormView::OnInitialUpdate()
{
	UpdateData(FALSE);
	CScrollView::OnInitialUpdate();
}

void CFormView::OnActivateView(BOOL activate, CView *activateView, CView *deactivateView)
{
	if(!SaveFocusControl())
		CView::OnActivateView(activate, activateView, deactivateView);
}

void CFormView::OnActivateFrame(UINT state, CFrameWnd *)
{
	if(state == WA_INACTIVE)
		SaveFocusControl();
}

BOOL CFormView::SaveFocusControl()
{
	const HWND focus = ::GetFocus();
	if(focus == nullptr || !::IsChild(m_hWnd, focus))
		return FALSE;
	m_hWndFocus = focus;
	return TRUE;
}

void CFormView::OnSetFocus(CWnd *)
{
	if(::IsWindow(m_hWndFocus) && ::IsChild(m_hWnd, m_hWndFocus))
	{
		::SetFocus(m_hWndFocus);
		return;
	}
	m_hWndFocus = nullptr;
	Default();
}

BOOL CFormView::PreTranslateMessage(MSG *msg)
{
	if(CView::PreTranslateMessage(msg))
		return TRUE;
	// IsDialogMessage забирает сочетания клавиш себе, поэтому сначала их видят рамки
	for(CFrameWnd *frame = GetParentFrame(); frame != nullptr; frame = frame->GetParentFrame())
	{
		if(frame->PreTranslateMessage(msg))
			return TRUE;
	}
	return ::GetWindow(m_hWnd, GW_CHILD) != nullptr && PreTranslateInput(msg);
}

/////////////////////////////////////////////////////////////////////////////
// CSplitterWnd

BEGIN_MESSAGE_MAP(CSplitterWnd, CWnd)
	ON_WM_PAINT()
	ON_WM_SETCURSOR()
	ON_WM_MOUSEMOVE()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_LBUTTONUP()
	ON_WM_KEYDOWN()
	ON_WM_SIZE()
	ON_WM_CAPTURECHANGED()
	ON_WM_MOUSEWHEEL()
	ON_MESSAGE(WM_NCCREATE, &CSplitterWnd::OnNcCreate)
	ON_MESSAGE(WM_CANCELMODE, &CSplitterWnd::OnCancelMode)
	ON_MESSAGE(WM_DISPLAYCHANGE, &CSplitterWnd::OnDisplayChange)
	ON_MESSAGE(WM_SETTINGCHANGE, &CSplitterWnd::OnDisplayChange)
END_MESSAGE_MAP()

namespace
{

// Что под мышью: полоса между строками (RowBar + номер) или столбцами
enum SplitterHit { NoHit = 0, RowBar = 101, ColumnBar = 201 };

// Делит size между частями: каждая просит своё, последняя получает остаток.
template <class Cross>
void ShareSpace(std::vector<Cross> &parts, int size, int gap)
{
	const int border = ::GetSystemMetrics(SM_CXBORDER) * 2;
	size = std::max(size, 0);
	for(auto &part : parts)
	{
		if(part.ideal < part.minimum && &part != &parts.back())
			part.ideal = 0;
		part.current = part.ideal;
	}
	parts.back().current = INT_MAX;
	for(size_t i = 0; i < parts.size(); i++)
	{
		auto &part = parts[i];
		if(size == 0)
		{
			part.current = 0;
			continue;
		}
		if(size < part.minimum && i != 0)
		{
			// Меньше допустимого: место уходит соседу
			part.current = 0;
			parts[i - 1].current += size + border;
			size = 0;
		} else if(part.current != 0)
		{
			part.current = std::min(part.current, size);
			size -= part.current;
		}
		if(i + 1 == parts.size())
			break;
		if(size > gap)
		{
			size -= gap;
		} else
		{
			part.current += size;
			if(part.current > gap - border)
				part.current -= gap - border;
			size = 0;
		}
	}
}

}  // namespace

CSplitterWnd::CSplitterWnd() = default;

BOOL CSplitterWnd::CreateStatic(CWnd *parent, int rows, int cols, DWORD style, UINT id)
{
	m_nRows = rows;
	m_nCols = cols;
	style &= ~(WS_HSCROLL | WS_VSCROLL | WS_BORDER);
	if(!CreateEx(0, shell::MDIFrameClass(), nullptr, style, 0, 0, 0, 0, parent->m_hWnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), nullptr))
		return FALSE;
	m_rows.assign(rows, Cross{0, 0, -1});
	m_cols.assign(cols, Cross{0, 0, -1});
	return TRUE;
}

LRESULT CSplitterWnd::OnNcCreate(WPARAM, LPARAM)
{
	if(!Default())
		return FALSE;
	GetParent()->ModifyStyleEx(WS_EX_CLIENTEDGE, 0, SWP_DRAWFRAME);  // рамку рисует сам разделитель
	return TRUE;
}

BOOL CSplitterWnd::CreateView(int row, int col, CRuntimeClass *viewClass, SIZE sizeInit, CCreateContext *context)
{
	m_cols[col].ideal = sizeInit.cx;
	m_rows[row].ideal = sizeInit.cy;

	// Без указаний новый вид относится к той же песне, что и соседний
	CCreateContext own;
	const bool initialUpdate = context == nullptr;
	if(context == nullptr)
	{
		CWnd *active = GetActivePane();
		// Активного вида может и не быть, например если он сейчас спрятан
		for(int i = 0; i < m_nRows * m_nCols && (active == nullptr || !active->IsKindOf(RUNTIME_CLASS(CView))); i++)
			active = GetPane(i / m_nCols, i % m_nCols);
		if(active != nullptr && active->IsKindOf(RUNTIME_CLASS(CView)))
		{
			own.m_pLastView = static_cast<CView *>(active);
			own.m_pCurrentDoc = own.m_pLastView->GetDocument();
			if(own.m_pCurrentDoc != nullptr)
				own.m_pNewDocTemplate = own.m_pCurrentDoc->GetDocTemplate();
		}
		context = &own;
	}
	CWnd *view = static_cast<CWnd *>(viewClass->CreateObject());
	if(view == nullptr || !view->Create(nullptr, nullptr, WS_CHILD | WS_VISIBLE, CRect(CPoint(0, 0), sizeInit), this, IdFromRowCol(row, col), context))
		return FALSE;
	if(initialUpdate)
		view->SendMessage(WM_INITIALUPDATE);
	return TRUE;
}

void CSplitterWnd::DeleteView(int row, int col)
{
	CWnd *pane = GetPane(row, col);
	if(pane == nullptr)
		return;
	// Фокус не должен пропасть вместе с видом
	if(GetActivePane() == pane)
		ActivateNext(FALSE);
	pane->DestroyWindow();
}

BOOL CSplitterWnd::IsChildPane(CWnd *wnd, int *row, int *col)
{
	const int id = shell::ControlID(wnd->GetSafeHwnd()) - AFX_IDW_PANE_FIRST;
	if(wnd->GetSafeHwnd() == nullptr || !::IsChild(m_hWnd, wnd->m_hWnd) || id < 0 || id > 255)
		return FALSE;
	const int r = id / 16, c = id % 16;
	if(row != nullptr)
		*row = r;
	if(col != nullptr)
		*col = c;
	return r < m_nRows && c < m_nCols;
}

CWnd *CSplitterWnd::GetActivePane(int *row, int *col)
{
	CFrameWnd *frame = GetParentFrame();
	CWnd *view = frame->GetActiveView();
	if(view == nullptr)
		view = GetFocus();
	return (view != nullptr && IsChildPane(view, row, col)) ? view : nullptr;
}

void CSplitterWnd::SetActivePane(int row, int col, CWnd *wnd)
{
	CWnd *pane = wnd ? wnd : GetPane(row, col);
	if(pane == nullptr)
		return;
	if(pane->IsKindOf(RUNTIME_CLASS(CView)))
		GetParentFrame()->SetActiveView(static_cast<CView *>(pane));
	else
		pane->SetFocus();
}

void CSplitterWnd::ActivateNext(BOOL previous)
{
	int row = 0, col = 0;
	if(GetActivePane(&row, &col) == nullptr)
		return;
	const int count = m_nRows * m_nCols;
	const int index = (row * m_nCols + col + (previous ? count - 1 : 1)) % count;
	SetActivePane(index / m_nCols, index % m_nCols);
}

void CSplitterWnd::GetInsideRect(CRect &rect) const
{
	GetClientRect(rect);
	rect.DeflateRect(m_cxBorder, m_cyBorder);
}

void CSplitterWnd::RecalcLayout()
{
	if(m_rows.empty() || m_cols.empty())
		return;
	CRect inside;
	GetInsideRect(inside);
	ShareSpace(m_cols, inside.Width(), m_cxSplitterGap);
	ShareSpace(m_rows, inside.Height(), m_cySplitterGap);

	HDWP defer = ::BeginDeferWindowPos(m_nRows * m_nCols);
	const CSize edge(::GetSystemMetrics(SM_CXBORDER) * 2, ::GetSystemMetrics(SM_CYBORDER) * 2);
	int x = inside.left;
	for(int col = 0; col < m_nCols; col++)
	{
		int y = inside.top;
		for(int row = 0; row < m_nRows; row++)
		{
			if(CWnd *pane = GetPane(row, col); pane != nullptr && defer != nullptr)
			{
				CRect rect(CPoint(x, y), CSize(m_cols[col].current, m_rows[row].current)), old;
				if((pane->GetExStyle() & WS_EX_CLIENTEDGE) || pane->IsKindOf(RUNTIME_CLASS(CSplitterWnd)))
					rect.InflateRect(edge);
				pane->GetWindowRect(old);
				ScreenToClient(old);
				if(rect != old)
					defer = ::DeferWindowPos(defer, pane->m_hWnd, nullptr, rect.left, rect.top, rect.Width(), rect.Height(), SWP_NOACTIVATE | SWP_NOZORDER);
			}
			y += m_rows[row].current + m_cySplitterGap;
		}
		x += m_cols[col].current + m_cxSplitterGap;
	}
	if(defer != nullptr)
		::EndDeferWindowPos(defer);
	DrawAllSplitBars(nullptr, inside.right, inside.bottom);
}

void CSplitterWnd::DrawAllSplitBars(CDC *dc, int cxInside, int cyInside)
{
	CRect client, rect;
	GetClientRect(client);
	rect = client;
	rect.left += m_cxBorder;
	for(int col = 0; col < m_nCols - 1; col++)
	{
		rect.left += m_cols[col].current + m_cxBorderShare;
		rect.right = rect.left + m_cxSplitter;
		if(rect.left > cxInside)
			break;
		OnDrawSplitter(dc, splitBar, rect);
		rect.left = rect.right + m_cxBorderShare;
	}
	rect = client;
	rect.top += m_cyBorder;
	for(int row = 0; row < m_nRows - 1; row++)
	{
		rect.top += m_rows[row].current + m_cyBorderShare;
		rect.bottom = rect.top + m_cySplitter;
		if(rect.top > cyInside)
			break;
		OnDrawSplitter(dc, splitBar, rect);
		rect.top = rect.bottom + m_cyBorderShare;
	}
	int x = client.left;
	for(int col = 0; col < m_nCols; col++)
	{
		const int cx = m_cols[col].current + 2 * m_cxBorder;
		int y = client.top;
		for(int row = 0; row < m_nRows; row++)
		{
			const int cy = m_rows[row].current + 2 * m_cyBorder;
			OnDrawSplitter(dc, splitBorder, CRect(x, y, x + cx, y + cy));
			y += cy + m_cySplitterGap - 2 * m_cyBorder;
		}
		x += cx + m_cxSplitterGap - 2 * m_cxBorder;
	}
}

// Без контекста — просто просьба перерисовать это место
void CSplitterWnd::OnDrawSplitter(CDC *dc, ESplitType type, const CRect &rect)
{
	if(dc == nullptr)
	{
		RedrawWindow(rect, nullptr, RDW_INVALIDATE | RDW_NOCHILDREN);
		return;
	}
	CRect r = rect;
	const auto sys = [](int color) { return ::GetSysColor(color); };
	if(type == splitBorder)
	{
		dc->Draw3dRect(r, sys(COLOR_BTNSHADOW), sys(COLOR_BTNHIGHLIGHT));
		r.DeflateRect(::GetSystemMetrics(SM_CXBORDER), ::GetSystemMetrics(SM_CYBORDER));
		dc->Draw3dRect(r, sys(COLOR_WINDOWFRAME), sys(COLOR_BTNFACE));
		return;
	}
	if(type == splitBox)
	{
		dc->Draw3dRect(r, sys(COLOR_BTNFACE), sys(COLOR_WINDOWFRAME));
		r.DeflateRect(::GetSystemMetrics(SM_CXBORDER), ::GetSystemMetrics(SM_CYBORDER));
		dc->Draw3dRect(r, sys(COLOR_BTNHIGHLIGHT), sys(COLOR_BTNSHADOW));
		r.DeflateRect(::GetSystemMetrics(SM_CXBORDER), ::GetSystemMetrics(SM_CYBORDER));
	}
	dc->FillSolidRect(r, sys(COLOR_BTNFACE));
}

void CSplitterWnd::OnPaint()
{
	CPaintDC dc(this);
	CRect inside;
	GetInsideRect(inside);
	DrawAllSplitBars(&dc, inside.right, inside.bottom);
}

void CSplitterWnd::OnSize(UINT type, int cx, int cy)
{
	if(type != SIZE_MINIMIZED && cx > 0 && cy > 0)
		RecalcLayout();
	CWnd::OnSize(type, cx, cy);
}

LRESULT CSplitterWnd::OnDisplayChange(WPARAM, LPARAM)
{
	if(!IsIconic() && IsWindowVisible())
		RecalcLayout();
	return 0;
}

// Перетаскивание полосы

int CSplitterWnd::HitTest(CPoint point) const
{
	CRect inside;
	GetInsideRect(inside);
	int start = inside.left;
	for(int col = 0; col < m_nCols - 1; col++)
	{
		start += m_cols[col].current;
		if(point.x >= start && point.x < start + m_cxSplitterGap && point.y >= inside.top && point.y < inside.bottom)
			return ColumnBar + col;
		start += m_cxSplitterGap;
	}
	start = inside.top;
	for(int row = 0; row < m_nRows - 1; row++)
	{
		start += m_rows[row].current;
		if(point.y >= start && point.y < start + m_cySplitterGap && point.x >= inside.left && point.x < inside.right)
			return RowBar + row;
		start += m_cySplitterGap;
	}
	return NoHit;
}

BOOL CSplitterWnd::OnSetCursor(CWnd *wnd, UINT hitTest, UINT message)
{
	if(hitTest == HTCLIENT && wnd == this && !m_bTracking)
		return TRUE;  // курсор ставится при движении мыши
	return CWnd::OnSetCursor(wnd, hitTest, message);
}

void CSplitterWnd::SetSplitCursor(int ht)
{
	if(ht == NoHit)
	{
		::SetCursor(::LoadCursor(nullptr, IDC_ARROW));
		return;
	}
	const bool row = ht < ColumnBar;
	HCURSOR cursor = ::LoadCursor(AfxGetResourceHandle(), MAKEINTRESOURCE(row ? AFX_IDC_VSPLITBAR : AFX_IDC_HSPLITBAR));
	if(cursor == nullptr)
		cursor = ::LoadCursor(nullptr, row ? IDC_SIZENS : IDC_SIZEWE);
	::SetCursor(cursor);
}

void CSplitterWnd::StartTracking(int ht)
{
	if(ht == NoHit)
		return;
	CRect inside;
	GetInsideRect(inside);
	m_rectLimit = m_rectTracker = inside;
	m_ptTrackOffset = CPoint(0, 0);
	if(ht >= ColumnBar)
	{
		const int width = m_cxSplitter - (2 * m_cxBorder - 1), index = ht - ColumnBar;
		m_ptTrackOffset.x = -(width / 2);
		for(int col = 0; col < index; col++)
			m_rectLimit.left += m_cols[col].current + m_cxSplitterGap;
		m_rectLimit.right -= width;
		m_rectTracker.left = m_rectLimit.left + m_cols[index].current + m_cxBorderShare + 1;
		m_rectTracker.right = m_rectTracker.left + width;
	} else
	{
		const int height = m_cySplitter - (2 * m_cyBorder - 1), index = ht - RowBar;
		m_ptTrackOffset.y = -(height / 2);
		for(int row = 0; row < index; row++)
			m_rectLimit.top += m_rows[row].current + m_cySplitterGap;
		m_rectLimit.bottom -= height;
		m_rectTracker.top = m_rectLimit.top + m_rows[index].current + m_cyBorderShare + 1;
		m_rectTracker.bottom = m_rectTracker.top + height;
	}

	CWnd *active = GetActivePane();
	if(active != nullptr && active->IsKindOf(RUNTIME_CLASS(CView)))
		static_cast<CView *>(active)->OnActivateFrame(WA_INACTIVE, GetParentFrame());  // вид запоминает фокус
	SetCapture();
	SetFocus();
	RedrawWindow(nullptr, nullptr, RDW_ALLCHILDREN | RDW_UPDATENOW);
	m_bTracking = TRUE;
	m_htTrack = ht;
	OnInvertTracker(m_rectTracker);
	SetSplitCursor(ht);
}

void CSplitterWnd::OnMouseMove(UINT, CPoint point)
{
	if(::GetCapture() != m_hWnd)
		StopTracking(FALSE);
	if(!m_bTracking)
	{
		SetSplitCursor(HitTest(point));
		return;
	}
	point.Offset(m_ptTrackOffset);
	CRect moved = m_rectTracker;
	if(m_htTrack >= ColumnBar)
		moved.MoveToX(std::clamp(point.x, m_rectLimit.left, std::max(m_rectLimit.left, m_rectLimit.right)));
	else
		moved.MoveToY(std::clamp(point.y, m_rectLimit.top, std::max(m_rectLimit.top, m_rectLimit.bottom)));
	if(moved == m_rectTracker)
		return;
	OnInvertTracker(m_rectTracker);
	m_rectTracker = moved;
	OnInvertTracker(m_rectTracker);
}

void CSplitterWnd::StopTracking(BOOL accept)
{
	if(!m_bTracking)
		return;
	m_bTracking = FALSE;
	::ReleaseCapture();
	OnInvertTracker(m_rectTracker);
	CWnd *active = GetActivePane();
	if(accept)
	{
		if(m_htTrack >= ColumnBar)
			TrackColumnSize(m_rectTracker.left - 1, m_htTrack - ColumnBar);
		else
			TrackRowSize(m_rectTracker.top - 1, m_htTrack - RowBar);
		RecalcLayout();
	}
	if(active != nullptr && active == GetActivePane())
	{
		SetActivePane(-1, -1, active);
		active->SetFocus();
	}
}

void CSplitterWnd::TrackRowSize(int y, int row)
{
	CPoint point(0, y);
	ClientToScreen(&point);
	GetPane(row, 0)->ScreenToClient(&point);
	m_rows[row].ideal = point.y < m_rows[row].minimum ? 0 : point.y;
}

void CSplitterWnd::TrackColumnSize(int x, int col)
{
	CPoint point(x, 0);
	ClientToScreen(&point);
	GetPane(0, col)->ScreenToClient(&point);
	m_cols[col].ideal = point.x < m_cols[col].minimum ? 0 : point.x;
}

// Полутон поверх окна, как при растягивании рамки. Второй раз на том же месте — стирает.
void CSplitterWnd::OnInvertTracker(const CRect &rect)
{
	static CBrush brush;
	if(brush.GetSafeHandle() == nullptr)
	{
		WORD pattern[8];
		for(int i = 0; i < 8; i++)
			pattern[i] = static_cast<WORD>(0x5555 << (i & 1));
		CBitmap bitmap;
		bitmap.CreateBitmap(8, 8, 1, 1, pattern);
		brush.CreatePatternBrush(&bitmap);
	}
	CDC *dc = GetDC();
	CBrush *old = dc->SelectObject(&brush);
	dc->PatBlt(rect.left, rect.top, rect.Width(), rect.Height(), PATINVERT);
	dc->SelectObject(old);
	ReleaseDC(dc);
}

void CSplitterWnd::OnLButtonDown(UINT, CPoint point)
{
	if(!m_bTracking)
		StartTracking(HitTest(point));
}

void CSplitterWnd::OnLButtonDblClk(UINT, CPoint) { StopTracking(FALSE); }
void CSplitterWnd::OnLButtonUp(UINT, CPoint) { StopTracking(TRUE); }

void CSplitterWnd::OnCaptureChanged(CWnd *wnd)
{
	if(wnd != this)
		StopTracking(FALSE);
	CWnd::OnCaptureChanged(wnd);
}

void CSplitterWnd::OnKeyDown(UINT key, UINT repeat, UINT flags)
{
	if(m_bTracking && (key == VK_ESCAPE || key == VK_RETURN))
		StopTracking(key == VK_RETURN);
	else
		CWnd::OnKeyDown(key, repeat, flags);
}

BOOL CSplitterWnd::OnMouseWheel(UINT, short, CPoint) { return TRUE; }  // колесо, от которого отказался вид, дальше не идёт

BOOL CSplitterWnd::OnCommand(WPARAM wParam, LPARAM lParam)
{
	return CWnd::OnCommand(wParam, lParam) || !GetParentFrame()->SendMessage(WM_COMMAND, wParam, lParam);
}

BOOL CSplitterWnd::OnNotify(WPARAM wParam, LPARAM lParam, LRESULT *result)
{
	if(!CWnd::OnNotify(wParam, lParam, result))
		*result = GetParentFrame()->SendMessage(WM_NOTIFY, wParam, lParam);
	return TRUE;
}
