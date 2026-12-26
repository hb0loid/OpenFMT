/*
 * bars.cpp
 * --------
 * Purpose: Toolbar, dialog bar and status bar of the MFC replacement.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"

#include <algorithm>

using shell::State;

IMPLEMENT_DYNAMIC(CControlBar, CWnd)
IMPLEMENT_DYNAMIC(CToolBar, CControlBar)
IMPLEMENT_DYNAMIC(CDialogBar, CControlBar)
IMPLEMENT_DYNAMIC(CStatusBarCtrl, CWnd)
IMPLEMENT_DYNAMIC(CStatusBar, CControlBar)

namespace
{

constexpr int BorderLine = 2;  // тёмная линия и рядом светлая
constexpr int Endless = 32767;
constexpr UINT_PTR HelpWaitTimer = 0xE000, HelpCheckTimer = 0xE001;

}  // namespace

/////////////////////////////////////////////////////////////////////////////
// BarFrame: окошко оторванной панели. Сверху полоска, за которую его берут, справа край, которым меняют ширину.

class BarFrame : public CWnd
{
public:
	BarFrame(CControlBar &bar, CFrameWnd &site) : m_bar(bar), m_site(site) {}

	bool Open(CPoint corner)
	{
		const CString name = AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(nullptr, IDC_ARROW));
		return CWnd::CreateEx(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, name, _T(""), WS_POPUP | WS_CLIPCHILDREN, CRect(corner, CSize(10, 10)), &m_site, 0) != FALSE;
	}

	int Scaled(int pixels) const { return ::MulDiv(pixels, ::GetDpiForWindow(m_hWnd), 96); }
	int Strip() const { return Scaled(14); }
	int Edge() const { return Scaled(5); }  // свободное место справа: за него меняют ширину

	void Layout(int width)
	{
		// Второй проход: поля ввода переезжают на новые строки только после первого
		CSize size = m_bar.CalcDynamicLayout(width, LM_HORZ | LM_COMMIT);
		size = m_bar.CalcDynamicLayout(width, LM_HORZ | LM_COMMIT);
		m_bar.SetWindowPos(nullptr, 1, Strip(), size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
		SetWindowPos(nullptr, 0, 0, size.cx + 1 + Edge(), size.cy + Strip() + 1, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
		Invalidate();
	}

private:
	CRect CloseRect() const
	{
		CRect rect;
		GetClientRect(rect);
		return CRect(rect.right - Scaled(20), 1, rect.right - 1, Strip());
	}

	bool OnEdge(CPoint point) const
	{
		CRect rect;
		GetClientRect(rect);
		return point.x >= rect.right - Edge() && point.y >= Strip();
	}

	void Paint()
	{
		CPaintDC dc(this);
		CRect rect;
		GetClientRect(rect);
		dc.FillSolidRect(rect, ::GetSysColor(COLOR_BTNFACE));
		const COLORREF line = ::GetSysColor(COLOR_BTNSHADOW), text = ::GetSysColor(COLOR_BTNTEXT);
		dc.FillSolidRect(0, 0, rect.right, 1, line);
		dc.FillSolidRect(0, rect.bottom - 1, rect.right, 1, line);
		dc.FillSolidRect(0, 0, 1, rect.bottom, line);
		dc.FillSolidRect(rect.right - 1, 0, 1, rect.bottom, line);
		const CRect close = CloseRect();
		// Точки, за которые берут
		const int dot = std::max(Scaled(2), 1), gap = Scaled(4), middle = Strip() / 2;
		for(int i = -4; i <= 4; i++)
		{
			for(int row = -1; row <= 0; row++)
			{
				dc.FillSolidRect(rect.right / 2 + i * gap, middle + row * gap + dot / 2, dot, dot, ::GetSysColor(COLOR_GRAYTEXT));
			}
		}
		if(m_closeHot)
			dc.FillSolidRect(close, line);
		CPen pen(PS_SOLID, std::max(Scaled(1), 1), text);
		CPen *old = dc.SelectObject(&pen);
		const CPoint center = close.CenterPoint();
		const int arm = Scaled(3);
		dc.MoveTo(center.x - arm, center.y - arm);
		dc.LineTo(center.x + arm + 1, center.y + arm + 1);
		dc.MoveTo(center.x - arm, center.y + arm);
		dc.LineTo(center.x + arm + 1, center.y - arm - 1);
		dc.SelectObject(old);
	}

	void Hot(bool hot)
	{
		if(m_closeHot == hot)
			return;
		m_closeHot = hot;
		InvalidateRect(CloseRect());
		if(hot)
		{
			TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, m_hWnd, 0};
			::TrackMouseEvent(&track);
		}
	}

	LRESULT WindowProc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		CPoint point(static_cast<DWORD>(lParam));
		switch(message)
		{
		case WM_PAINT: Paint(); return 0;
		case WM_ERASEBKGND: return 1;
		case WM_MOUSEACTIVATE: return MA_NOACTIVATE;  // ноты с клавиатуры идут туда же, куда и шли
		case WM_SETCURSOR:
		{
			::GetCursorPos(&point);
			ScreenToClient(&point);
			if(reinterpret_cast<HWND>(wParam) != m_hWnd || !(m_sizing || OnEdge(point)))
				break;
			::SetCursor(::LoadCursor(nullptr, IDC_SIZEWE));
		}
			return TRUE;
		case WM_LBUTTONDOWN:
			if(CloseRect().PtInRect(point))
				break;
			if(OnEdge(point))
			{
				CRect rect;
				GetClientRect(rect);
				m_edgeGrab = point.x - (rect.right - Edge());
				m_sizing = true;
				SetCapture();
			} else
			{
				ClientToScreen(&point);
				m_bar.StartMoving(point);
			}
			return 0;
		case WM_MOUSEMOVE:
			if(m_sizing)
			{
				m_bar.m_floatWidth = std::max<int>(point.x - 1 - m_edgeGrab, Scaled(120));
				Layout(m_bar.m_floatWidth);
			} else
			{
				Hot(CloseRect().PtInRect(point) != FALSE);
			}
			return 0;
		case WM_MOUSELEAVE: Hot(false); return 0;
		case WM_LBUTTONUP:
			if(m_sizing)
				ReleaseCapture();
			else if(CloseRect().PtInRect(point))
				m_site.MoveControlBar(&m_bar, CBRS_ALIGN_TOP);
			return 0;
		case WM_LBUTTONDBLCLK:
			if(point.y < Strip() && !CloseRect().PtInRect(point))
				m_site.MoveControlBar(&m_bar, CBRS_ALIGN_TOP);
			return 0;
		case WM_CAPTURECHANGED: m_sizing = false; break;
		case WM_CLOSE: DestroyWindow(); return 0;
		case WM_COMMAND: case WM_NOTIFY: case WM_CONTEXTMENU:
		{
			LRESULT result = 0;
			if(OnWndMsg(message, wParam, lParam, &result))
				return result;
		}
			return m_site.SendMessage(message, wParam, lParam);
		}
		return CWnd::WindowProc(message, wParam, lParam);
	}

	void PostNcDestroy() override
	{
		if(m_bar.m_floating == this)
			m_bar.m_floating = nullptr;
		delete this;
	}

	CControlBar &m_bar;
	CFrameWnd &m_site;
	int m_edgeGrab = 0;
	bool m_sizing = false, m_closeHot = false;
};

/////////////////////////////////////////////////////////////////////////////
// CControlBar

BEGIN_MESSAGE_MAP(CControlBar, CWnd)
	ON_WM_CREATE()
	ON_WM_DESTROY()
	ON_WM_PAINT()
	ON_WM_CTLCOLOR()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_TIMER()
	ON_MESSAGE(WM_WINDOWPOSCHANGING, &CControlBar::OnWindowPosChanging)
	ON_MESSAGE(WM_IDLEUPDATECMDUI, &CControlBar::OnIdleUpdateCmdUI)
	ON_MESSAGE(WM_INITIALUPDATE, &CControlBar::OnInitialUpdate)
END_MESSAGE_MAP()

CControlBar::~CControlBar()
{
	DestroyWindow();
	if(m_pDockSite != nullptr)
		m_pDockSite->RemoveControlBar(this);
}

BOOL CControlBar::PreCreateWindow(CREATESTRUCT &cs)
{
	if(!CWnd::PreCreateWindow(cs))
		return FALSE;
	cs.style |= WS_CLIPSIBLINGS;
	if(m_dwStyle & CBRS_BORDER_3D)
		return TRUE;
	// Без указаний рамка у панели только с тех сторон, где она граничит с меню или с нижним краем окна
	DWORD border = 0;
	switch(m_dwStyle & (CBRS_BORDER_ANY | CBRS_ALIGN_ANY))
	{
	case CBRS_LEFT:
	case CBRS_RIGHT: border = CBRS_BORDER_TOP | CBRS_BORDER_BOTTOM; break;
	case CBRS_TOP: border = CBRS_BORDER_TOP; break;
	case CBRS_BOTTOM: border = CBRS_BORDER_BOTTOM; break;
	}
	if(border != 0)
		m_dwStyle = (m_dwStyle & ~CBRS_BORDER_ANY) | border | CBRS_BORDER_3D;
	return TRUE;
}

int CControlBar::OnCreate(LPCREATESTRUCT cs)
{
	if(CWnd::OnCreate(cs) == -1)
		return -1;
	if(m_dwStyle & CBRS_TOOLTIPS)
		EnableToolTips();
	if(CWnd *parent = GetParent(); parent != nullptr && parent->IsFrameWnd())
		static_cast<CFrameWnd *>(parent)->AddControlBar(this);
	return 0;
}

void CControlBar::OnDestroy()
{
	ShowHelpLine(-1);
	if(m_pDockSite != nullptr)
	{
		m_pDockSite->RemoveControlBar(this);
		m_pDockSite = nullptr;
	}
	CWnd::OnDestroy();
}

CFrameWnd *CControlBar::GetDockingFrame() const { return m_pDockSite; }
void CControlBar::EnableDocking(DWORD dockStyle) { m_dwDockStyle = dockStyle; }

void CControlBar::SetBarStyle(DWORD style)
{
	EnableToolTips((style & CBRS_TOOLTIPS) != 0);
	if(m_dwStyle != style)
		OnBarStyleChange(std::exchange(m_dwStyle, style), style);
}

void CControlBar::OnBarStyleChange(DWORD oldStyle, DWORD newStyle)
{
	if(m_hWnd != nullptr && ((oldStyle ^ newStyle) & CBRS_BORDER_ANY))
	{
		SetWindowPos(nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_DRAWFRAME);
		Invalidate();  // линии по краям нарисованы внутри окна
	}
}

// Панель, которой разрешено стоять у разных краёв, берут за пустое место и ведут к нужному краю:
// она встаёт туда сразу, пока кнопка ещё нажата
void CControlBar::OnLButtonDown(UINT flags, CPoint point)
{
	if(!CanMove(point))
	{
		CWnd::OnLButtonDown(flags, point);
		return;
	}
	ClientToScreen(&point);
	StartMoving(point);
}

void CControlBar::StartMoving(CPoint screen)
{
	if(m_floating != nullptr)
	{
		CRect rect;
		m_floating->GetWindowRect(rect);
		m_grab = screen - rect.TopLeft();
	}
	m_moving = true;
	SetCapture();
}

// Двойной щелчок по пустому месту отрывает панель и возвращает её обратно
void CControlBar::OnLButtonDblClk(UINT flags, CPoint point)
{
	if(!CanMove(point))
	{
		CWnd::OnLButtonDblClk(flags, point);
		return;
	}
	if(m_floating != nullptr)
	{
		m_pDockSite->MoveControlBar(this, CBRS_ALIGN_TOP);
		return;
	}
	CRect rect;
	GetWindowRect(rect);
	Float(CPoint(rect.left + rect.Height(), rect.bottom + rect.Height()));
}

void CControlBar::Float(CPoint corner)
{
	if(m_floating != nullptr || m_pDockSite == nullptr)
		return;
	auto *frame = new BarFrame(*this, *m_pDockSite);
	if(!frame->Open(corner))
		return;
	m_floating = frame;
	m_docked = false;
	SetBarStyle((m_dwStyle & ~CBRS_ALIGN_ANY) | CBRS_ALIGN_TOP);
	SetOwner(m_pDockSite);
	SetParent(frame);
	CRect site;
	m_pDockSite->GetClientRect(site);
	frame->Layout(m_floatWidth > 0 ? m_floatWidth : site.Width() * 2 / 3);
	ShowFloating();
	m_pDockSite->RecalcLayout();
}

void CControlBar::Unfloat()
{
	BarFrame *frame = std::exchange(m_floating, nullptr);
	if(frame == nullptr)
		return;
	SetParent(m_pDockSite);
	m_docked = true;
	// Щелчок, который вернул панель, мог прийти в само окошко
	frame->ShowWindow(SW_HIDE);
	frame->PostMessage(WM_CLOSE);
}

void CControlBar::ShowFloating()
{
	if(m_floating == nullptr)
		return;
	const bool show = IsVisible() != FALSE;
	if(show != (m_floating->IsWindowVisible() != FALSE) && !m_pDockSite->IsIconic())
		m_floating->SetWindowPos(nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
}

// У какого края окна сейчас мышь
DWORD CControlBar::SideAt(CPoint screen) const
{
	CRect frame;
	m_pDockSite->GetClientRect(frame);
	m_pDockSite->ScreenToClient(&screen);
	if(!frame.PtInRect(screen))
		return 0;
	int distance = 2 * ::GetSystemMetrics(SM_CYCAPTION);
	DWORD best = 0;
	const std::pair<DWORD, int> sides[] = {{CBRS_ALIGN_TOP, screen.y - frame.top}, {CBRS_ALIGN_BOTTOM, frame.bottom - screen.y}, {CBRS_ALIGN_LEFT, screen.x - frame.left}, {CBRS_ALIGN_RIGHT, frame.right - screen.x}};
	for(const auto &[side, away] : sides)
	{
		if((m_dwDockStyle & side) && away < distance)
		{
			best = side;
			distance = away;
		}
	}
	return best;
}

void CControlBar::MoveBar(CPoint screen)
{
	if(m_floating != nullptr)
	{
		if(const DWORD side = SideAt(screen); side != 0)
			m_pDockSite->MoveControlBar(this, side);
		else
			m_floating->SetWindowPos(nullptr, screen.x - m_grab.x, screen.y - m_grab.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
		return;
	}
	CRect frame;
	m_pDockSite->GetClientRect(frame);
	CPoint point = screen;
	m_pDockSite->ScreenToClient(&point);
	// Полоса у края, в которой панель переходит к нему. Посреди окна и снаружи панель отрывается от края.
	const int near_ = 3 * ::GetSystemMetrics(SM_CYCAPTION);
	const std::pair<DWORD, int> sides[] = {{CBRS_ALIGN_TOP, point.y - frame.top}, {CBRS_ALIGN_BOTTOM, frame.bottom - point.y}, {CBRS_ALIGN_LEFT, point.x - frame.left}, {CBRS_ALIGN_RIGHT, frame.right - point.x}};
	const DWORD now = m_dwStyle & CBRS_ALIGN_ANY;
	DWORD best = 0;
	int distance = near_;
	for(const auto &[side, away] : sides)
	{
		// Пока мышь у своего края, панель не перескакивает в углах
		if(side == now && away < near_ && away > -near_)
			return;
		if((m_dwDockStyle & side) && away < distance && away >= 0)
		{
			best = side;
			distance = away;
		}
	}
	if(best != 0)
	{
		m_pDockSite->MoveControlBar(this, best);
		return;
	}
	Float(screen);
	if(m_floating == nullptr)
		return;
	CRect rect;
	m_floating->GetWindowRect(rect);
	m_grab = CPoint(std::min(rect.Width() / 2, m_floating->Scaled(200)), m_floating->Strip() / 2);
	m_floating->SetWindowPos(nullptr, screen.x - m_grab.x, screen.y - m_grab.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// Размер и показ

CSize CControlBar::CalcFixedLayout(BOOL stretch, BOOL horz) { return CSize(stretch && horz ? Endless : 0, stretch && !horz ? Endless : 0); }
CSize CControlBar::CalcDynamicLayout(int, DWORD mode) { return CalcFixedLayout(mode & LM_STRETCH, mode & LM_HORZ); }

BOOL CControlBar::IsVisible() const
{
	if(m_nStateFlags & delayHide)
		return FALSE;
	return (m_nStateFlags & delayShow) || (GetStyle() & WS_VISIBLE);
}

void CControlBar::DelayShow(BOOL show)
{
	m_nStateFlags &= ~(delayHide | delayShow);
	const bool visible = (GetStyle() & WS_VISIBLE) != 0;
	if(show && !visible)
		m_nStateFlags |= delayShow;
	else if(!show && visible)
		m_nStateFlags |= delayHide;
}

void CControlBar::RecalcDelayShow(HDWP &defer)
{
	const UINT flags = std::exchange(m_nStateFlags, m_nStateFlags & ~(delayHide | delayShow));
	const bool visible = (GetStyle() & WS_VISIBLE) != 0;
	UINT command = 0;
	if((flags & delayHide) && visible)
		command = SWP_HIDEWINDOW;
	else if((flags & delayShow) && !visible)
		command = SWP_SHOWWINDOW;
	if(command == 0)
		return;
	command |= SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE;
	if(defer != nullptr)
		defer = ::DeferWindowPos(defer, m_hWnd, nullptr, 0, 0, 0, 0, command);
	else
		::SetWindowPos(m_hWnd, nullptr, 0, 0, 0, 0, command);
}

LRESULT CControlBar::OnIdleUpdateCmdUI(WPARAM wParam, LPARAM)
{
	HDWP none = nullptr;
	RecalcDelayShow(none);
	if(GetStyle() & WS_VISIBLE)
	{
		CWnd *owner = GetOwner();
		CFrameWnd *target = (owner != nullptr && owner->IsFrameWnd()) ? static_cast<CFrameWnd *>(owner) : GetParentFrame();
		if(target != nullptr)
			OnUpdateCmdUI(target, static_cast<BOOL>(wParam));
	}
	return 0;
}

LRESULT CControlBar::OnInitialUpdate(WPARAM, LPARAM) { return OnIdleUpdateCmdUI(TRUE, 0); }

// Рисование

void CControlBar::CalcInsideRect(CRect &rect, BOOL horz) const
{
	const DWORD style = m_dwStyle;
	rect.DeflateRect((style & CBRS_BORDER_LEFT) ? BorderLine : 0, (style & CBRS_BORDER_TOP) ? BorderLine : 0, (style & CBRS_BORDER_RIGHT) ? BorderLine : 0, (style & CBRS_BORDER_BOTTOM) ? BorderLine : 0);
	if(horz)
		rect.DeflateRect(m_cxLeftBorder, m_cyTopBorder, m_cxRightBorder, m_cyBottomBorder);
	else
		rect.DeflateRect(m_cyTopBorder, m_cxLeftBorder, m_cyBottomBorder, m_cxRightBorder);
}

void CControlBar::DrawBorders(CDC *dc, const CRect &rect)
{
	const DWORD style = m_dwStyle;
	if(!(style & CBRS_BORDER_ANY))
		return;
	const bool light = (style & CBRS_BORDER_3D) != 0;
	const int top = (style & CBRS_BORDER_TOP) ? BorderLine : 0;
	const int height = rect.Height() - top - ((style & CBRS_BORDER_BOTTOM) ? BorderLine : 0);
	const int far_ = light ? 2 : 1;  // светлая линия — самая крайняя
	const auto lines = [&](COLORREF color, int near_, int farther)
	{
		if(style & CBRS_BORDER_LEFT)
			dc->FillSolidRect(near_, top, 1, height, color);
		if(style & CBRS_BORDER_TOP)
			dc->FillSolidRect(0, near_, rect.right, 1, color);
		if(style & CBRS_BORDER_RIGHT)
			dc->FillSolidRect(rect.right - farther, top, 1, height, color);
		if(style & CBRS_BORDER_BOTTOM)
			dc->FillSolidRect(0, rect.bottom - farther, rect.right, 1, color);
	};
	lines(::GetSysColor(COLOR_BTNSHADOW), 0, far_);
	if(light)
		lines(::GetSysColor(COLOR_BTNHIGHLIGHT), 1, 1);
}

void CControlBar::DoPaint(CDC *dc)
{
	CRect rect;
	GetClientRect(rect);
	DrawBorders(dc, rect);
}

void CControlBar::OnPaint()
{
	CPaintDC dc(this);
	if(IsVisible())
		DoPaint(&dc);
}

void CControlBar::EraseNonClient()
{
	CWindowDC dc(this);
	CRect client, window;
	GetClientRect(client);
	GetWindowRect(window);
	ScreenToClient(window);
	client.OffsetRect(-window.left, -window.top);
	window.OffsetRect(-window.left, -window.top);
	dc.ExcludeClipRect(client);
	SendMessage(WM_ERASEBKGND, reinterpret_cast<WPARAM>(dc.m_hDC));
	DrawBorders(&dc, window);
}

LRESULT CControlBar::OnWindowPosChanging(WPARAM wParam, LPARAM lParam)
{
	// Мимо собственной функции системного элемента: из-за неё панель перерисовывалась не вся
	::DefWindowProc(m_hWnd, WM_WINDOWPOSCHANGING, wParam, lParam);
	const auto *pos = reinterpret_cast<const WINDOWPOS *>(lParam);
	if(pos->flags & SWP_NOSIZE)
		return 0;
	CRect old;
	GetWindowRect(old);
	const auto lines = [&](int width, int height)
	{
		if(pos->cx != old.Width() && (m_dwStyle & CBRS_BORDER_RIGHT))
			InvalidateRect(CRect(width - BorderLine, 0, width, height));
		if(pos->cy != old.Height() && (m_dwStyle & CBRS_BORDER_BOTTOM))
			InvalidateRect(CRect(0, height - BorderLine, width, height));
	};
	lines(old.Width(), old.Height());
	lines(pos->cx, pos->cy);
	return 0;
}

HBRUSH CControlBar::OnCtlColor(CDC *dc, CWnd *wnd, UINT ctlColor)
{
	LRESULT result = 0;
	if(ReflectLastMsg(wnd->m_hWnd, &result))
		return reinterpret_cast<HBRUSH>(result);
	if(ctlColor == CTLCOLOR_EDIT || ctlColor == CTLCOLOR_MSGBOX || ctlColor == CTLCOLOR_SCROLLBAR || ctlColor == CTLCOLOR_LISTBOX)
		return reinterpret_cast<HBRUSH>(Default());
	dc->SetBkColor(::GetSysColor(COLOR_BTNFACE));
	dc->SetTextColor(::GetSysColor(COLOR_BTNTEXT));
	return ::GetSysColorBrush(COLOR_BTNFACE);
}

// Сообщения

// Уведомления элементов, на которые панель не отвечает сама, обрабатывает её рамка
LRESULT CControlBar::WindowProc(UINT message, WPARAM wParam, LPARAM lParam)
{
	switch(message)
	{
	case WM_MOUSEMOVE:
		if(!m_moving)
			break;
	{
		CPoint point(static_cast<DWORD>(lParam));
		ClientToScreen(&point);
		MoveBar(point);
	}
		return 0;
	case WM_LBUTTONUP:
		if(!m_moving)
			break;
		ReleaseCapture();
		return 0;
	case WM_CAPTURECHANGED:
		m_moving = false;
		break;
	case WM_NOTIFY: case WM_COMMAND: case WM_DRAWITEM: case WM_MEASUREITEM: case WM_DELETEITEM: case WM_COMPAREITEM: case WM_VKEYTOITEM: case WM_CHARTOITEM:
	{
		LRESULT result = 0;
		if(OnWndMsg(message, wParam, lParam, &result))
			return result;
		result = GetOwner()->SendMessage(message, wParam, lParam);
		if(message == WM_NOTIFY && reinterpret_cast<const NMHDR *>(lParam)->code == TTN_NEEDTEXT)
		{
			const auto *text = reinterpret_cast<const TOOLTIPTEXT *>(lParam);
			if(text->hinst == nullptr && (text->lpszText == nullptr || *text->lpszText == 0))
				return CWnd::WindowProc(message, wParam, lParam);
		}
		return result;
	}
	}
	return CWnd::WindowProc(message, wParam, lParam);
}

BOOL CControlBar::PreTranslateMessage(MSG *msg)
{
	if(CWnd::PreTranslateMessage(msg))
		return TRUE;

	// Пояснение к кнопке под мышью — в строке состояния
	const UINT message = msg->message;
	const bool press = message == WM_LBUTTONDOWN || message == WM_LBUTTONUP;
	const bool mouse = (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) || (message >= WM_NCMOUSEMOVE && message <= WM_NCXBUTTONDBLCLK);
	if(mouse && (press || (m_dwStyle & CBRS_FLYBY)))
	{
		INT_PTR &last = State().module.m_nLastStatus;
		CPoint point(msg->pt);
		ScreenToClient(&point);
		TOOLINFO info{};
		info.cbSize = TTTOOLINFO_V1_SIZE;
		INT_PTR hit = OnToolHitTest(point, &info);
		if(info.lpszText != LPSTR_TEXTCALLBACK && info.lpszText != nullptr && !IS_INTRESOURCE(info.lpszText))
			free(info.lpszText);
		const bool held = ::GetKeyState(VK_LBUTTON) < 0;
		const bool notButton = message == WM_LBUTTONDOWN && (info.uFlags & TTF_NOTBUTTON);
		if(message != WM_LBUTTONDOWN && held)
			hit = last;
		if(hit < 0 || notButton)
		{
			if(!held || notButton)
			{
				ShowHelpLine(-1);
				KillTimer(HelpCheckTimer);
			}
		} else if(message == WM_LBUTTONUP)
		{
			ShowHelpLine(-1);
			ResetHelpTimer(HelpCheckTimer, 200);
		} else if((m_nStateFlags & statusSet) || held)
		{
			ShowHelpLine(hit);
		} else if(hit != last)
		{
			ResetHelpTimer(HelpWaitTimer, 300);
		}
		last = hit;
	}

	// IsDialogMessage забирает сочетания клавиш себе, поэтому сначала их видят рамки
	for(CWnd *owner = GetOwner(); owner != nullptr; owner = owner->GetParentFrame())
	{
		if(owner->PreTranslateMessage(msg))
			return TRUE;
	}
	return ::IsWindow(m_hWnd) ? PreTranslateInput(msg) : FALSE;
}

void CControlBar::ResetHelpTimer(UINT_PTR id, UINT time)
{
	KillTimer(HelpWaitTimer);
	KillTimer(HelpCheckTimer);
	SetTimer(id, time);
}

void CControlBar::ShowHelpLine(INT_PTR hit)
{
	CWnd *owner = GetOwner();
	if(hit < 0)
	{
		if(m_nStateFlags & statusSet)
		{
			m_nStateFlags &= ~statusSet;
			if(owner != nullptr)
				owner->SendMessage(WM_POPMESSAGESTRING, AFX_IDS_IDLEMESSAGE);
		} else if(m_dwStyle & CBRS_FLYBY)
		{
			KillTimer(HelpWaitTimer);
		}
	} else if(!(m_nStateFlags & statusSet) || State().module.m_nLastStatus != hit)
	{
		owner->SendMessage(WM_SETMESSAGESTRING, hit);
		m_nStateFlags |= statusSet;
		ResetHelpTimer(HelpCheckTimer, 200);
	}
}

void CControlBar::OnTimer(UINT_PTR id)
{
	if(id != HelpWaitTimer && id != HelpCheckTimer)
	{
		CWnd::OnTimer(id);
		return;
	}
	if(::GetKeyState(VK_LBUTTON) < 0)
		return;
	INT_PTR &last = State().module.m_nLastStatus;
	CPoint point;
	::GetCursorPos(&point);
	const HWND under = ::WindowFromPoint(point), tip = State().module.m_pToolTip->GetSafeHwnd(), capture = ::GetCapture();
	INT_PTR hit = -1;
	if(under != nullptr && (under == m_hWnd || ::IsChild(m_hWnd, under) || under == tip))
	{
		ScreenToClient(&point);
		hit = OnToolHitTest(point, nullptr);
	}
	if(hit < 0)
		last = -1;
	else if(!IsTopParentActive() || !GetTopLevelParent()->IsWindowEnabled() || (capture != nullptr && capture != m_hWnd && capture != tip))
		hit = -1;
	if(hit < 0)
	{
		if(last == -1)
			KillTimer(HelpCheckTimer);
		ShowHelpLine(-1);
	}
	if(id == HelpWaitTimer)
	{
		KillTimer(HelpWaitTimer);
		if(hit >= 0)
			ShowHelpLine(hit);
	}
}

/////////////////////////////////////////////////////////////////////////////
// CToolBar

BEGIN_MESSAGE_MAP(CToolBar, CControlBar)
	ON_WM_NCHITTEST()
	ON_WM_NCPAINT()
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_NCCALCSIZE()
	ON_MESSAGE(WM_WINDOWPOSCHANGING, &CToolBar::OnWindowPosChanging)
	ON_MESSAGE(TB_SETBITMAPSIZE, &CToolBar::OnSetBitmapSize)
	ON_MESSAGE(TB_SETBUTTONSIZE, &CToolBar::OnSetButtonSize)
	ON_MESSAGE(WM_SETTINGCHANGE, &CToolBar::OnPreserveZeroBorder)
	ON_MESSAGE(WM_SETFONT, &CToolBar::OnPreserveZeroBorder)
	ON_MESSAGE(TB_SETDISABLEDIMAGELIST, &CToolBar::OnSetImageList)
	ON_MESSAGE(TB_SETHOTIMAGELIST, &CToolBar::OnSetImageList)
	ON_MESSAGE(TB_SETIMAGELIST, &CToolBar::OnSetImageList)
END_MESSAGE_MAP()

CToolBar::CToolBar() : m_sizeButton(23, 22), m_sizeImage(16, 15)
{
	m_cyTopBorder = m_cyBottomBorder = 3;
}

CToolBar::~CToolBar()
{
	DestroyWindow();
	m_ctrl.m_hWnd = nullptr;
}

BOOL CToolBar::CreateEx(CWnd *parent, DWORD ctrlStyle, DWORD style, CRect borders, UINT id)
{
	SetBorders(borders);
	m_dwStyle = style & CBRS_ALL;
	style = (style & ~CBRS_ALL) | CCS_NOPARENTALIGN | CCS_NOMOVEY | CCS_NODIVIDER | CCS_NORESIZE | ctrlStyle;
	if(!CWnd::Create(TOOLBARCLASSNAME, nullptr, style, CRect(0, 0, 0, 0), parent, id))
		return FALSE;
	m_ctrl.m_hWnd = m_hWnd;
	DefWindowProc(TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
	SetSizes(m_sizeButton, m_sizeImage);
	return TRUE;
}

LRESULT CToolBar::WindowProc(UINT message, WPARAM wParam, LPARAM lParam)
{
	if(message == WM_NCDESTROY)
		m_ctrl.m_hWnd = nullptr;
	return CControlBar::WindowProc(message, wParam, lParam);
}

void CToolBar::SetSizes(SIZE button, SIZE image)
{
	m_sizeButton = button;
	m_sizeImage = image;
	if(m_hWnd == nullptr)
		return;
	SendMessage(TB_SETBITMAPSIZE, 0, MAKELPARAM(image.cx, image.cy));
	SendMessage(TB_SETBUTTONSIZE, 0, MAKELPARAM(button.cx, button.cy));
	const DWORD size = static_cast<DWORD>(SendMessage(TB_GETBUTTONSIZE));
	m_sizeButton = CSize(LOWORD(size), HIWORD(size));
	Invalidate();
}

namespace
{

// Плоская прозрачная панель без стрелок у кнопок: только в таком виде системный элемент
// принимает точные размеры кнопок, а не прибавляет к ним свои отступы.
class ExactSizes
{
public:
	explicit ExactSizes(CToolBarCtrl &bar) : m_bar(bar), m_style(::GetWindowLongPtr(bar.m_hWnd, GWL_STYLE)), m_extended(bar.GetExtendedStyle())
	{
		::SetWindowLongPtr(bar.m_hWnd, GWL_STYLE, m_style | TBSTYLE_TRANSPARENT | TBSTYLE_FLAT);
		if(m_extended & TBSTYLE_EX_DRAWDDARROWS)
			bar.SetExtendedStyle(m_extended & ~TBSTYLE_EX_DRAWDDARROWS);
	}
	~ExactSizes()
	{
		::SetWindowLongPtr(m_bar.m_hWnd, GWL_STYLE, m_style);
		if(m_extended & TBSTYLE_EX_DRAWDDARROWS)
			m_bar.SetExtendedStyle(m_extended);
	}

private:
	CToolBarCtrl &m_bar;
	const LONG_PTR m_style;
	const DWORD m_extended;
};

}  // namespace

LRESULT CToolBar::OnSetButtonSize(WPARAM, LPARAM lParam)
{
	ExactSizes exact(m_ctrl);
	const LRESULT result = Default();
	if(result)
		m_sizeButton = CSize(LOWORD(lParam), HIWORD(lParam));
	return result;
}

LRESULT CToolBar::OnSetBitmapSize(WPARAM, LPARAM lParam)
{
	ExactSizes exact(m_ctrl);
	const LRESULT result = Default();
	if(result)
		m_sizeImage = CSize(LOWORD(lParam), HIWORD(lParam));
	return result;
}

LRESULT CToolBar::OnPreserveZeroBorder(WPARAM, LPARAM)
{
	ExactSizes exact(m_ctrl);
	return Default();
}

// Кнопки со стрелкой при смене картинок делали бы шире все остальные
LRESULT CToolBar::OnSetImageList(WPARAM wParam, LPARAM lParam)
{
	const UINT message = State().lastSent.message;
	const int count = m_ctrl.GetButtonCount();
	std::vector<UINT> styles(count);
	for(int i = 0; i < count; i++)
	{
		styles[i] = GetButtonStyle(i);
		SetButtonStyle(i, styles[i] & ~TBSTYLE_DROPDOWN);
	}
	const LRESULT result = DefWindowProc(message, wParam, lParam);
	for(int i = 0; i < count; i++)
	{
		SetButtonStyle(i, styles[i]);
	}
	return result;
}

// Кнопки. Снаружи «выключена» — это поднятый бит, внутри системного элемента — опущенный.

TBBUTTON CToolBar::GetButton(int index) const
{
	TBBUTTON button{};
	::CallWindowProc(m_pfnSuper, m_hWnd, TB_GETBUTTON, index, reinterpret_cast<LPARAM>(&button));
	button.fsState ^= TBSTATE_ENABLED;
	return button;
}

void CToolBar::SetButton(int index, TBBUTTON button)
{
	TBBUTTON old{};
	DefWindowProc(TB_GETBUTTON, index, reinterpret_cast<LPARAM>(&old));
	button.fsState ^= TBSTATE_ENABLED;
	std::fill(std::begin(old.bReserved), std::end(old.bReserved), BYTE(0));
	std::fill(std::begin(button.bReserved), std::end(button.bReserved), BYTE(0));
	if(old.iBitmap == button.iBitmap && old.idCommand == button.idCommand && old.fsState == button.fsState && old.fsStyle == button.fsStyle && old.dwData == button.dwData && old.iString == button.iString)
		return;

	const DWORD style = GetStyle();
	ModifyStyle(WS_VISIBLE, 0);
	DefWindowProc(TB_DELETEBUTTON, index, 0);
	DefWindowProc(TB_INSERTBUTTON, index, reinterpret_cast<LPARAM>(&button));
	ModifyStyle(0, style & WS_VISIBLE);

	CRect rect;
	if(((button.fsStyle ^ old.fsStyle) & TBSTYLE_SEP) || ((button.fsStyle & TBSTYLE_SEP) && button.iBitmap != old.iBitmap))
		Invalidate();
	else if(DefWindowProc(TB_GETITEMRECT, index, reinterpret_cast<LPARAM>(&rect)))
		InvalidateRect(rect);
}

BOOL CToolBar::SetButtons(const UINT *ids, int count)
{
	while(DefWindowProc(TB_BUTTONCOUNT, 0, 0) > 0)
	{
		DefWindowProc(TB_DELETEBUTTON, 0, 0);
	}
	int image = 0;
	for(int i = 0; i < count; i++)
	{
		TBBUTTON button{};
		button.iString = -1;
		button.fsState = TBSTATE_ENABLED;
		button.idCommand = ids[i];
		button.fsStyle = ids[i] ? TBSTYLE_BUTTON : TBSTYLE_SEP;
		button.iBitmap = ids[i] ? image++ : ((GetStyle() & TBSTYLE_FLAT) ? 6 : 8);
		if(!DefWindowProc(TB_ADDBUTTONS, 1, reinterpret_cast<LPARAM>(&button)))
			return FALSE;
	}
	m_nCount = count;
	m_bDelayedButtonLayout = TRUE;
	return TRUE;
}

int CToolBar::CommandToIndex(UINT id) const { return m_ctrl.CommandToIndex(id); }
UINT CToolBar::GetItemID(int index) const { return GetButton(index).idCommand; }

void CToolBar::GetItemRect(int index, LPRECT rect) const
{
	auto *self = const_cast<CToolBar *>(this);
	if(m_bDelayedButtonLayout)
		self->Layout();
	if(!self->DefWindowProc(TB_GETITEMRECT, index, reinterpret_cast<LPARAM>(rect)))
		::SetRectEmpty(rect);
}

UINT CToolBar::GetButtonStyle(int index) const
{
	const TBBUTTON button = GetButton(index);
	return MAKELONG(button.fsStyle, button.fsState);
}

void CToolBar::SetButtonStyle(int index, UINT style)
{
	TBBUTTON button = GetButton(index);
	SetButtonInfo(index, button.idCommand, style, button.iBitmap);
}

void CToolBar::GetButtonInfo(int index, UINT &id, UINT &style, int &image) const
{
	const TBBUTTON button = GetButton(index);
	id = button.idCommand;
	style = MAKELONG(button.fsStyle, button.fsState);
	image = button.iBitmap;
}

void CToolBar::SetButtonInfo(int index, UINT id, UINT style, int image)
{
	TBBUTTON button = GetButton(index);
	if(button.idCommand == static_cast<int>(id) && button.iBitmap == image && button.fsStyle == static_cast<BYTE>(LOWORD(style)) && button.fsState == static_cast<BYTE>(HIWORD(style)))
		return;
	button.idCommand = id;
	button.iBitmap = image;
	button.fsStyle = static_cast<BYTE>(LOWORD(style));
	button.fsState = static_cast<BYTE>(HIWORD(style));
	SetButton(index, button);
	m_bDelayedButtonLayout = TRUE;
}

// Раскладка кнопок по строкам

CSize CToolBar::CalcSize(const Buttons &buttons)
{
	const bool flat = (GetStyle() & TBSTYLE_FLAT) != 0, arrows = (m_ctrl.GetExtendedStyle() & TBSTYLE_EX_DRAWDDARROWS) != 0;
	if(const int size = ::GetSystemMetrics(SM_CYMENUCHECK); size != m_dropDownSize)
	{
		m_dropDownSize = size;
		// Ширина стрелки — как у значка подменю из системного шрифта
		CClientDC dc(nullptr);
		CFont font;
		font.CreateFont(size, 0, 0, 0, FW_NORMAL, 0, 0, 0, SYMBOL_CHARSET, 0, 0, 0, 0, _T("Marlett"));
		CFont *old = dc.SelectObject(&font);
		::GetCharWidth32(dc, '6', '6', &m_dropDownWidth);
		dc.SelectObject(old);
	}
	CPoint cur;
	CSize size;
	for(const TBBUTTON &button : buttons)
	{
		if(button.fsState & TBSTATE_HIDDEN)
			continue;
		const bool separator = (button.fsStyle & TBSTYLE_SEP) != 0, wrap = (button.fsState & TBSTATE_WRAP) != 0;
		const int rowGap = flat ? button.iBitmap : button.iBitmap * 2 / 3;
		if(separator && wrap)
		{
			size.cy = std::max(cur.y + m_sizeButton.cy + rowGap, size.cy);
		} else if(separator)
		{
			cur.x += button.iBitmap;
			size.cx = std::max(cur.x, size.cx);
		} else
		{
			cur.x += m_sizeButton.cx + (((button.fsStyle & TBSTYLE_DROPDOWN) && arrows) ? m_dropDownWidth : 0);
			size.cx = std::max(cur.x, size.cx);
			size.cy = std::max(cur.y + m_sizeButton.cy, size.cy);
		}
		if(wrap)
		{
			cur.x = 0;
			cur.y += m_sizeButton.cy + (separator ? rowGap : 0);
		}
	}
	return size;
}

// Переносит кнопки так, чтобы строка была не шире width. Возвращает число строк.
int CToolBar::Wrap(Buttons &buttons, int width)
{
	int rows = 1, x = 0;
	const auto hidden = [&](int i) { return (buttons[i].fsState & TBSTATE_HIDDEN) != 0; };
	const auto separator = [&](int i) { return (buttons[i].fsStyle & TBSTYLE_SEP) != 0; };
	for(int i = 0; i < static_cast<int>(buttons.size()); i++)
	{
		buttons[i].fsState &= ~TBSTATE_WRAP;
		if(hidden(i))
			continue;
		const int step = separator(i) ? buttons[i].iBitmap : m_sizeButton.cx;
		if(x + step <= width)
		{
			x += step;
			continue;
		}
		// Лучше всего перенести на последнем промежутке, иначе — после последней обычной кнопки.
		// Разделитель с номером команды — это место под поле ввода, на нём не переносят.
		int split = -1;
		for(int j = i; j >= 0 && !(buttons[j].fsState & TBSTATE_WRAP) && split < 0; j--)
		{
			if(separator(j) && buttons[j].idCommand == 0 && !hidden(j))
				split = j;
		}
		for(int j = i - 1; j >= 0 && !(buttons[j].fsState & TBSTATE_WRAP) && split < 0; j--)
		{
			if(!hidden(j) && !(separator(j) && buttons[j].idCommand != 0))
				split = j;
		}
		if(split >= 0)
		{
			buttons[split].fsState |= TBSTATE_WRAP;
			i = split;
			x = 0;
			rows++;
		} else
		{
			x += step;
		}
	}
	return rows;
}

// То же число строк, но панель как можно уже
void CToolBar::Narrow(Buttons &buttons, int width)
{
	const int rows = Wrap(buttons, width);
	int low = 0, high = width;
	if(Wrap(buttons, low) != rows)
	{
		while(low < high)
		{
			const int middle = (low + high) / 2;
			if(Wrap(buttons, middle) == rows)
			{
				high = middle;
			} else if(low == middle)
			{
				Wrap(buttons, high);
				break;
			} else
			{
				low = middle;
			}
		}
	}
	Wrap(buttons, CalcSize(buttons).cx);
}

CSize CToolBar::CalcLayout(DWORD mode, int length)
{
	const BOOL horz = (mode & LM_HORZ) != 0;
	CRect borders;
	CalcInsideRect(borders, horz);  // пустой прямоугольник внутрь — выходит минус сумма полей

	CSize size;
	Buttons buttons(DefWindowProc(TB_BUTTONCOUNT, 0, 0));
	for(size_t i = 0; i < buttons.size(); i++)
	{
		buttons[i] = GetButton(static_cast<int>(i));
	}
	if(!buttons.empty())
	{
		if(!(m_dwStyle & CBRS_SIZE_FIXED))
		{
			int width = horz ? Endless : 0;
			if(m_dwStyle & CBRS_SIZE_DYNAMIC)
			{
				if(mode & (LM_MRUWIDTH | LM_HORZDOCK))
					width = Endless;
				else if(mode & LM_VERTDOCK)
					width = 0;
				else if(length != -1)
					width = length + borders.Width();
			}
			Narrow(buttons, width);
		}
		size = CalcSize(buttons);

		if(mode & LM_COMMIT)
		{
			const BOOL delayed = std::exchange(m_bDelayedButtonLayout, FALSE);
			// Поля ввода стоят над своими разделителями и переезжают вместе с ними
			struct Embedded { int index; HWND wnd; CPoint place; };
			std::vector<Embedded> embedded;
			for(size_t i = 0; i < buttons.size(); i++)
			{
				if(!(buttons[i].fsStyle & TBSTYLE_SEP) || buttons[i].idCommand == 0)
					continue;
				CRect place;
				GetItemRect(static_cast<int>(i), place);
				embedded.push_back({static_cast<int>(i), ::GetDlgItem(m_hWnd, buttons[i].idCommand), place.TopLeft()});
			}
			for(size_t i = 0; i < buttons.size(); i++)
			{
				SetButton(static_cast<int>(i), buttons[i]);
			}
			for(const Embedded &item : embedded)
			{
				if(item.wnd == nullptr)
					continue;
				CRect wnd, place;
				::GetWindowRect(item.wnd, wnd);
				ScreenToClient(wnd);
				GetItemRect(item.index, place);
				const CPoint point = wnd.TopLeft() + (place.TopLeft() - item.place);
				::SetWindowPos(item.wnd, nullptr, point.x, point.y, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOZORDER);
			}
			m_bDelayedButtonLayout = delayed;
		}
	}

	size -= borders.Size();
	const CSize least = CControlBar::CalcFixedLayout(mode & LM_STRETCH, horz);
	return CSize(std::max(size.cx, least.cx), std::max(size.cy, least.cy));
}

CSize CToolBar::CalcFixedLayout(BOOL stretch, BOOL horz) { return CalcLayout((stretch ? LM_STRETCH : 0) | (horz ? LM_HORZ : 0)); }

CSize CToolBar::CalcDynamicLayout(int length, DWORD mode)
{
	if(length == -1 && !(mode & (LM_MRUWIDTH | LM_COMMIT)) && (mode & (LM_HORZDOCK | LM_VERTDOCK)))
		return CalcFixedLayout(mode & LM_STRETCH, mode & LM_HORZDOCK);
	return CalcLayout(mode, length);
}

void CToolBar::Layout()
{
	m_bDelayedButtonLayout = FALSE;
	CalcDynamicLayout(0, LM_COMMIT | ((m_dwStyle & (CBRS_ALIGN_TOP | CBRS_ALIGN_BOTTOM)) ? (LM_HORZ | LM_HORZDOCK) : LM_VERTDOCK));
}

void CToolBar::OnBarStyleChange(DWORD oldStyle, DWORD newStyle)
{
	CControlBar::OnBarStyleChange(oldStyle, newStyle);
	m_bDelayedButtonLayout = TRUE;
}

// Рамка панели — вне клиентской части, внутри рисует сам системный элемент

void CToolBar::OnNcCalcSize(BOOL, NCCALCSIZE_PARAMS *params)
{
	CRect rect(params->rgrc[0]);
	CalcInsideRect(rect, (m_dwStyle & (CBRS_ALIGN_TOP | CBRS_ALIGN_BOTTOM)) != 0);
	params->rgrc[0] = rect;
}

void CToolBar::OnNcPaint() { EraseNonClient(); }

void CToolBar::OnPaint()
{
	if(m_bDelayedButtonLayout)
		Layout();
	Default();
}

LRESULT CToolBar::OnWindowPosChanging(WPARAM wParam, LPARAM lParam)
{
	::DefWindowProc(m_hWnd, WM_WINDOWPOSCHANGING, wParam, lParam);
	if((m_dwStyle & CBRS_SIZE_DYNAMIC) && !(reinterpret_cast<const WINDOWPOS *>(lParam)->flags & SWP_NOSIZE))
		Invalidate();
	return 0;
}

INT_PTR CToolBar::OnToolHitTest(CPoint point, TOOLINFO *info) const
{
	const INT_PTR child = CControlBar::OnToolHitTest(point, info);
	if(child != -1)
		return child;
	auto *self = const_cast<CToolBar *>(this);
	const int count = m_ctrl.GetButtonCount();
	for(int i = 0; i < count; i++)
	{
		CRect rect;
		if(!self->DefWindowProc(TB_GETITEMRECT, i, reinterpret_cast<LPARAM>(&rect)))
			continue;
		rect.right++;
		rect.bottom++;
		const TBBUTTON button = GetButton(i);
		if(!rect.PtInRect(point) || (button.fsStyle & TBSTYLE_SEP))
			continue;
		if(info != nullptr && info->cbSize >= TTTOOLINFO_V1_SIZE)
		{
			info->hwnd = m_hWnd;
			info->rect = rect;
			info->uId = button.idCommand;
			info->lpszText = LPSTR_TEXTCALLBACK;
		}
		return button.idCommand != 0 ? button.idCommand : -1;
	}
	return -1;
}

namespace
{

// Состояние кнопки, которое сообщает обработчик её команды
class ToolBarUI : public CCmdUI
{
public:
	void Enable(BOOL on) override
	{
		m_bEnableChanged = TRUE;
		Change(TBBS_DISABLED | (on ? 0 : TBBS_PRESSED), on ? 0 : TBBS_DISABLED);
	}
	void SetCheck(int check) override
	{
		Change(TBBS_CHECKED | TBBS_INDETERMINATE, TBBS_CHECKBOX | (check == 1 ? TBBS_CHECKED : check == 2 ? TBBS_INDETERMINATE : 0));
	}
	void SetText(LPCTSTR) override {}

private:
	void Change(UINT remove, UINT add)
	{
		auto *bar = static_cast<CToolBar *>(m_pOther);
		bar->SetButtonStyle(m_nIndex, (bar->GetButtonStyle(m_nIndex) & ~remove) | add);
	}
};

class StatusBarUI : public CCmdUI
{
public:
	void Enable(BOOL on) override
	{
		m_bEnableChanged = TRUE;
		Change(SBPS_DISABLED, on ? 0 : SBPS_DISABLED);
	}
	void SetCheck(int check) override { Change(SBPS_POPOUT, check ? SBPS_POPOUT : 0); }
	void SetText(LPCTSTR text) override { static_cast<CStatusBar *>(m_pOther)->SetPaneText(m_nIndex, text); }

private:
	void Change(UINT remove, UINT add)
	{
		auto *bar = static_cast<CStatusBar *>(m_pOther);
		bar->SetPaneStyle(m_nIndex, (bar->GetPaneStyle(m_nIndex) & ~remove) | add);
	}
};

}  // namespace

void CToolBar::OnUpdateCmdUI(CFrameWnd *target, BOOL disableIfNoHandler)
{
	ToolBarUI ui;
	ui.m_pOther = this;
	ui.m_nIndexMax = m_ctrl.GetButtonCount();
	for(ui.m_nIndex = 0; ui.m_nIndex < ui.m_nIndexMax; ui.m_nIndex++)
	{
		const TBBUTTON button = GetButton(ui.m_nIndex);
		if(button.fsStyle & TBSTYLE_SEP)
			continue;
		ui.m_nID = button.idCommand;
		ui.m_bEnableChanged = FALSE;
		if(!CWnd::OnCmdMsg(ui.m_nID, CN_UPDATE_COMMAND_UI, &ui, nullptr))
			ui.DoUpdate(target, disableIfNoHandler);
	}
	UpdateDialogControls(target, disableIfNoHandler);
}

/////////////////////////////////////////////////////////////////////////////
// CDialogBar

BEGIN_MESSAGE_MAP(CDialogBar, CControlBar)
	ON_MESSAGE(WM_INITDIALOG, &CDialogBar::HandleInitDialog)
END_MESSAGE_MAP()

BOOL CDialogBar::Create(CWnd *parent, LPCTSTR templateName, UINT style, UINT id)
{
	m_dwStyle = style & CBRS_ALL;
	CREATESTRUCT cs{};
	cs.lpszClass = shell::ControlBarClass();
	cs.style = style | WS_CHILD;
	cs.hMenu = reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id));
	cs.hInstance = AfxGetInstanceHandle();
	cs.hwndParent = parent->GetSafeHwnd();
	if(!PreCreateWindow(cs) || !shell::CreateDialogWindow(this, templateName, parent))
		return FALSE;
	SetDlgCtrlID(static_cast<int>(id));
	CRect rect;
	GetWindowRect(rect);
	m_sizeDefault = rect.Size();
	ModifyStyle(0, WS_CLIPSIBLINGS);
	if(!ExecuteDlgInit(templateName))
		return FALSE;
	SetWindowPos(nullptr, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);  // место назначит рамка
	return TRUE;
}

LRESULT CDialogBar::HandleInitDialog(WPARAM, LPARAM)
{
	Default();
	return FALSE;
}

CSize CDialogBar::CalcFixedLayout(BOOL stretch, BOOL horz)
{
	if(!stretch)
		return m_sizeDefault;
	return horz ? CSize(Endless, m_sizeDefault.cy) : CSize(m_sizeDefault.cx, Endless);
}

/////////////////////////////////////////////////////////////////////////////
// CStatusBar

BEGIN_MESSAGE_MAP(CStatusBar, CControlBar)
	ON_WM_NCHITTEST()
	ON_WM_NCPAINT()
	ON_WM_NCCALCSIZE()
	ON_WM_PAINT()
	ON_WM_SIZE()
	ON_MESSAGE(WM_WINDOWPOSCHANGING, &CStatusBar::OnWindowPosChanging)
	ON_MESSAGE(WM_SETTEXT, &CStatusBar::OnSetText)
	ON_MESSAGE(WM_GETTEXT, &CStatusBar::OnGetText)
	ON_MESSAGE(WM_GETTEXTLENGTH, &CStatusBar::OnGetTextLength)
	ON_MESSAGE(SB_SETMINHEIGHT, &CStatusBar::OnSetMinHeight)
END_MESSAGE_MAP()

namespace
{

constexpr int PanePadding = 6;  // по три точки с каждой стороны текста

}  // namespace

CStatusBar::CStatusBar()
{
	m_cyTopBorder = 2;
	m_cxLeftBorder = m_cxRightBorder = m_cyBottomBorder = 0;
}

BOOL CStatusBar::Create(CWnd *parent, DWORD style, UINT id)
{
	m_dwStyle = style & CBRS_ALL & ~(CBRS_BORDER_ANY | CBRS_BORDER_3D);
	style = (style & ~CBRS_ALL) | CCS_NOPARENTALIGN | CCS_NOMOVEY | CCS_NODIVIDER | CCS_NORESIZE;
	if(parent->GetStyle() & WS_THICKFRAME)
		style |= SBARS_SIZEGRIP;
	if(!CWnd::Create(STATUSCLASSNAME, nullptr, style, CRect(0, 0, 0, 0), parent, id))
		return FALSE;
	m_dwStyle &= ~(CBRS_BORDER_ANY | CBRS_BORDER_3D);
	return TRUE;
}

BOOL CStatusBar::SetIndicators(const UINT *ids, int count)
{
	m_panes.assign(count, Pane{});
	m_nCount = count;
	CClientDC dc(nullptr);
	CFont *font = GetFont();
	CFont *old = font != nullptr ? dc.SelectObject(font) : nullptr;
	BOOL result = TRUE;
	for(int i = 0; i < count; i++)
	{
		Pane &pane = m_panes[i];
		pane.id = ids[i];
		pane.dirty = true;
		if(pane.id == 0)
		{
			pane.width = ::GetSystemMetrics(SM_CXSCREEN) / 4;
			if(i == 0)
				pane.style = SBPS_STRETCH | SBPS_NOBORDERS;
			continue;
		}
		if(!pane.text.LoadString(pane.id))
		{
			result = FALSE;
			break;
		}
		pane.width = dc.GetTextExtent(pane.text).cx;
	}
	if(old != nullptr)
		dc.SelectObject(old);
	UpdateAllPanes(TRUE, TRUE);
	return result;
}

int CStatusBar::CommandToIndex(UINT id) const
{
	for(size_t i = 0; i < m_panes.size(); i++)
	{
		if(m_panes[i].id == id)
			return static_cast<int>(i);
	}
	return -1;
}

void CStatusBar::GetItemRect(int index, LPRECT rect) const
{
	if(!const_cast<CStatusBar *>(this)->DefWindowProc(SB_GETRECT, index, reinterpret_cast<LPARAM>(rect)))
		::SetRectEmpty(rect);
}

BOOL CStatusBar::SetPaneText(int index, LPCTSTR text, BOOL update)
{
	if(index < 0 || index >= static_cast<int>(m_panes.size()))
		return FALSE;
	Pane &pane = m_panes[index];
	const CString value(text ? text : _T(""));
	if(!pane.dirty && pane.text == value)
		return TRUE;
	pane.text = value;
	pane.dirty = !update;
	if(update)
		DefWindowProc(SB_SETTEXT, static_cast<WORD>(pane.style) | index, (pane.style & SBPS_DISABLED) ? 0 : reinterpret_cast<LPARAM>(static_cast<LPCTSTR>(pane.text)));
	return TRUE;
}

void CStatusBar::GetPaneInfo(int index, UINT &id, UINT &style, int &width) const
{
	id = m_panes[index].id;
	style = m_panes[index].style;
	width = m_panes[index].width;
}

void CStatusBar::SetPaneInfo(int index, UINT id, UINT style, int width)
{
	Pane &pane = m_panes[index];
	pane.id = id;
	SetPaneStyle(index, style);
	if(pane.width != width)
	{
		pane.width = width;
		UpdateAllPanes(TRUE, FALSE);
	}
}

void CStatusBar::SetPaneStyle(int index, UINT style)
{
	Pane &pane = m_panes[index];
	const UINT old = std::exchange(pane.style, style);
	if(old == style)
		return;
	if((old ^ style) & SBPS_STRETCH)
		UpdateAllPanes(TRUE, FALSE);
	pane.dirty = true;
	SetPaneText(index, CString(pane.text));
}

// Место для текста: без полей и без уголка, за который тянут размер окна
void CStatusBar::CalcStatusRect(CRect &rect) const
{
	CalcInsideRect(rect, TRUE);
	if((GetStyle() & SBARS_SIZEGRIP) && !::IsZoomed(::GetParent(m_hWnd)))
	{
		int borders[3]{};
		const_cast<CStatusBar *>(this)->DefWindowProc(SB_GETBORDERS, 0, reinterpret_cast<LPARAM>(borders));
		rect.right -= borders[0] + ::GetSystemMetrics(SM_CXVSCROLL) + ::GetSystemMetrics(SM_CXBORDER) * 2;
	}
}

void CStatusBar::UpdateAllPanes(BOOL updateRects, BOOL updateText)
{
	if(updateRects && !m_panes.empty())
	{
		CRect rect;
		GetWindowRect(rect);
		rect.OffsetRect(-rect.left, -rect.top);
		CalcStatusRect(rect);
		int borders[3]{};
		DefWindowProc(SB_GETBORDERS, 0, reinterpret_cast<LPARAM>(borders));
		int extra = rect.Width() + borders[2], stretchy = 0;
		for(const Pane &pane : m_panes)
		{
			extra -= pane.width + PanePadding + borders[2];
			stretchy += (pane.style & SBPS_STRETCH) ? 1 : 0;
		}
		std::vector<int> edges;
		int right = borders[0];
		for(const Pane &pane : m_panes)
		{
			right += pane.width + PanePadding;
			if((pane.style & SBPS_STRETCH) && extra > 0)
			{
				const int share = extra / stretchy--;
				right += share;
				extra -= share;
			}
			edges.push_back(right);
			right += borders[2];
		}
		DefWindowProc(SB_SETPARTS, edges.size(), reinterpret_cast<LPARAM>(edges.data()));
	}
	for(size_t i = 0; updateText && i < m_panes.size(); i++)
	{
		if(m_panes[i].dirty)
			SetPaneText(static_cast<int>(i), CString(m_panes[i].text));
	}
}

CSize CStatusBar::CalcFixedLayout(BOOL, BOOL)
{
	TEXTMETRIC metrics;
	{
		CClientDC dc(nullptr);
		CFont *font = GetFont();
		CFont *old = font != nullptr ? dc.SelectObject(font) : nullptr;
		dc.GetTextMetrics(&metrics);
		if(old != nullptr)
			dc.SelectObject(old);
	}
	CRect rect;
	CalcStatusRect(rect);
	int borders[3]{};
	DefWindowProc(SB_GETBORDERS, 0, reinterpret_cast<LPARAM>(borders));
	const int height = metrics.tmHeight - metrics.tmInternalLeading - 1 + borders[1] * 2 + ::GetSystemMetrics(SM_CYBORDER) * 2 - rect.Height();
	return CSize(Endless, std::max(height, m_nMinHeight));
}

LRESULT CStatusBar::OnNcHitTest(CPoint) { return Default() == HTBOTTOMRIGHT ? HTBOTTOMRIGHT : HTCLIENT; }

void CStatusBar::OnPaint()
{
	UpdateAllPanes(FALSE, TRUE);
	Default();
}

void CStatusBar::OnSize(UINT type, int cx, int cy)
{
	CControlBar::OnSize(type, cx, cy);
	UpdateAllPanes(TRUE, FALSE);
}

LRESULT CStatusBar::OnWindowPosChanging(WPARAM wParam, LPARAM lParam) { return ::DefWindowProc(m_hWnd, WM_WINDOWPOSCHANGING, wParam, lParam); }

// Текст окна — это текст панели без номера

LRESULT CStatusBar::OnSetText(WPARAM, LPARAM lParam) { return SetPaneText(CommandToIndex(0), reinterpret_cast<LPCTSTR>(lParam)) ? 0 : -1; }

LRESULT CStatusBar::OnGetText(WPARAM wParam, LPARAM lParam)
{
	if(wParam == 0)
		return 0;
	const CString text = GetPaneText(CommandToIndex(0));
	const size_t length = std::min(static_cast<size_t>(text.GetLength()), static_cast<size_t>(wParam - 1));
	auto *target = reinterpret_cast<LPTSTR>(lParam);
	std::copy_n(static_cast<LPCTSTR>(text), length, target);
	target[length] = 0;
	return length;
}

LRESULT CStatusBar::OnGetTextLength(WPARAM, LPARAM) { return GetPaneText(CommandToIndex(0)).GetLength(); }

LRESULT CStatusBar::OnSetMinHeight(WPARAM wParam, LPARAM)
{
	m_nMinHeight = static_cast<int>(wParam);
	return Default();
}

void CStatusBar::OnUpdateCmdUI(CFrameWnd *target, BOOL disableIfNoHandler)
{
	StatusBarUI ui;
	ui.m_pOther = this;
	ui.m_nIndexMax = static_cast<UINT>(m_panes.size());
	for(ui.m_nIndex = 0; ui.m_nIndex < ui.m_nIndexMax; ui.m_nIndex++)
	{
		ui.m_nID = m_panes[ui.m_nIndex].id;
		ui.m_bEnableChanged = FALSE;
		if(!CWnd::OnCmdMsg(ui.m_nID, CN_UPDATE_COMMAND_UI, &ui, nullptr))
			ui.DoUpdate(target, FALSE);
	}
	UpdateDialogControls(target, disableIfNoHandler);
}
