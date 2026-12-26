/*
 * frames.cpp
 * ----------
 * Purpose: Frame windows of the MFC replacement: main window, MDI children, layout of bars, menus and titles.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"

#include <algorithm>

using shell::State;

IMPLEMENT_DYNCREATE(CFrameWnd, CWnd)
IMPLEMENT_DYNCREATE(CMDIFrameWnd, CFrameWnd)
IMPLEMENT_DYNCREATE(CMDIChildWnd, CFrameWnd)

const CRect CFrameWnd::rectDefault(CW_USEDEFAULT, CW_USEDEFAULT, 0, 0);

namespace
{

LPCTSTR RegisterStandard(LPCTSTR name, UINT style, HBRUSH background)
{
	WNDCLASS wc{};
	wc.style = style;
	wc.lpfnWndProc = ::DefWindowProc;
	wc.hInstance = AfxGetInstanceHandle();
	wc.hCursor = ::LoadCursor(nullptr, IDC_ARROW);
	wc.hbrBackground = background;
	wc.lpszClassName = name;
	if(!AfxRegisterClass(&wc))
		AfxThrowResourceException();
	return name;
}

HBRUSH SystemBrush(int color) { return reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(color) + 1); }

// Номер строки с описанием пункта системного меню
UINT SystemCommandString(UINT command) { return ((command - 0xF000) >> 4) + AFX_IDS_SCFIRST; }

}  // namespace

LPCTSTR shell::FrameOrViewClass()
{
	static const LPCTSTR name = RegisterStandard(_T("AfxFrameOrView140su"), CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW, SystemBrush(COLOR_WINDOW));
	return name;
}

LPCTSTR shell::MDIFrameClass()
{
	static const LPCTSTR name = RegisterStandard(_T("AfxMDIFrame140su"), CS_DBLCLKS, nullptr);
	return name;
}

LPCTSTR shell::ControlBarClass()
{
	static const LPCTSTR name = RegisterStandard(_T("AfxControlBar140su"), 0, SystemBrush(COLOR_BTNFACE));
	return name;
}

void shell::CancelCombo(HWND receiver)
{
	HWND wnd = ::GetFocus();
	if(wnd == nullptr || wnd == receiver)
		return;
	const auto comboStyle = [](HWND combo) -> LONG_PTR { return shell::IsClass(combo, WC_COMBOBOX) ? (::GetWindowLongPtr(combo, GWL_STYLE) & 0x0F) : 0; };
	if(comboStyle(wnd) != CBS_DROPDOWNLIST)
	{
		wnd = ::GetParent(wnd);  // фокус в поле ввода внутри списка
		if(wnd == nullptr || wnd == receiver || comboStyle(wnd) != CBS_DROPDOWN)
			return;
	}
	if(receiver != nullptr && (::GetWindowLongPtr(receiver, GWL_STYLE) & WS_CHILD) && ::GetParent(receiver) == ::GetDesktopWindow())
		return;  // щелчок по самой выпавшей части
	::SendMessage(wnd, CB_SHOWDROPDOWN, FALSE, 0);
}

/////////////////////////////////////////////////////////////////////////////
// CFrameWnd

BEGIN_MESSAGE_MAP(CFrameWnd, CWnd)
	ON_WM_CREATE()
	ON_WM_DESTROY()
	ON_WM_CLOSE()
	ON_WM_INITMENUPOPUP()
	ON_WM_MENUSELECT()
	ON_MESSAGE(WM_ENTERIDLE, &CFrameWnd::OnEnterIdle)
	ON_MESSAGE(WM_POPMESSAGESTRING, &CFrameWnd::OnPopMessageString)
	ON_MESSAGE(WM_SETMESSAGESTRING, &CFrameWnd::OnSetMessageString)
	ON_MESSAGE(WM_IDLEUPDATECMDUI, &CFrameWnd::OnIdleUpdateCmdUI)
	ON_MESSAGE(WM_ENABLE, &CFrameWnd::OnEnabled)
	ON_WM_SIZE()
	ON_WM_SETFOCUS()
	ON_WM_ACTIVATE()
	ON_WM_NCACTIVATE()
	ON_MESSAGE(WM_ACTIVATETOPLEVEL, &CFrameWnd::OnActivateTopLevel)
	ON_WM_QUERYENDSESSION()
	ON_MESSAGE(WM_ENDSESSION, &CFrameWnd::OnEndSession)
	ON_WM_DROPFILES()
	ON_WM_ERASEBKGND()
	ON_COMMAND_EX(ID_VIEW_STATUS_BAR, &CFrameWnd::OnBarCheck)
	ON_COMMAND_EX(ID_VIEW_TOOLBAR, &CFrameWnd::OnBarCheck)
	ON_UPDATE_COMMAND_UI(ID_VIEW_STATUS_BAR, &CFrameWnd::OnUpdateControlBarMenu)
	ON_UPDATE_COMMAND_UI(ID_VIEW_TOOLBAR, &CFrameWnd::OnUpdateControlBarMenu)
	ON_NOTIFY_EX_RANGE(TTN_NEEDTEXTW, 0, 0xFFFF, &CFrameWnd::OnToolTipText)
	ON_NOTIFY_EX_RANGE(TTN_NEEDTEXTA, 0, 0xFFFF, &CFrameWnd::OnToolTipText)
END_MESSAGE_MAP()

CFrameWnd::CFrameWnd() { AddFrameWnd(); }
CFrameWnd::~CFrameWnd() { RemoveFrameWnd(); }
void CFrameWnd::AddFrameWnd() { State().module.m_frameList.AddHead(this); }
void CFrameWnd::RemoveFrameWnd() { State().module.m_frameList.Remove(this); }
void CFrameWnd::PostNcDestroy() { delete this; }

BOOL CFrameWnd::PreCreateWindow(CREATESTRUCT &cs)
{
	if(cs.lpszClass == nullptr)
		cs.lpszClass = shell::FrameOrViewClass();
	if(cs.style & FWS_ADDTOTITLE)
		cs.style |= FWS_PREFIXTITLE;
	cs.dwExStyle |= WS_EX_CLIENTEDGE;
	return TRUE;
}

BOOL CFrameWnd::Create(LPCTSTR className, LPCTSTR windowName, DWORD style, const RECT &rect, CWnd *parent, LPCTSTR menuName, DWORD exStyle, CCreateContext *context)
{
	HMENU menu = nullptr;
	if(menuName != nullptr)
	{
		menu = ::LoadMenu(AfxGetResourceHandle(), menuName);
		if(menu == nullptr)
		{
			PostNcDestroy();
			return FALSE;
		}
	}
	m_strTitle = windowName;
	if(!CreateEx(exStyle, className, windowName, style, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, parent->GetSafeHwnd(), menu, context))
	{
		if(menu != nullptr)
			::DestroyMenu(menu);
		return FALSE;
	}
	return TRUE;
}

LPCTSTR CFrameWnd::GetIconWndClass(DWORD style, UINT resourceID)
{
	const HICON icon = ::LoadIcon(AfxGetResourceHandle(), MAKEINTRESOURCE(resourceID));
	if(icon == nullptr)
		return nullptr;
	CREATESTRUCT cs{};
	cs.style = style;
	PreCreateWindow(cs);
	WNDCLASS wc;
	if(cs.lpszClass == nullptr || !::GetClassInfo(AfxGetInstanceHandle(), cs.lpszClass, &wc) || wc.hIcon == icon)
		return nullptr;
	return AfxRegisterWndClass(wc.style, wc.hCursor, wc.hbrBackground, icon);
}

BOOL CFrameWnd::LoadFrame(UINT resourceID, DWORD style, CWnd *parent, CCreateContext *context)
{
	m_nIDHelp = resourceID;
	CString strings;
	if(strings.LoadString(resourceID))
		AfxExtractSubString(m_strTitle, strings, 0);
	const LPCTSTR className = GetIconWndClass(style, resourceID);
	const CString title = m_strTitle;
	if(!Create(className, title, style, rectDefault, parent, MAKEINTRESOURCE(resourceID), 0, context))
		return FALSE;
	m_hMenuDefault = ::GetMenu(m_hWnd);
	m_hAccelTable = ::LoadAccelerators(AfxGetResourceHandle(), MAKEINTRESOURCE(resourceID));
	if(context == nullptr)
		SendMessageToDescendants(WM_INITIALUPDATE, 0, 0, TRUE, TRUE);
	return TRUE;
}

int CFrameWnd::OnCreate(LPCREATESTRUCT cs) { return OnCreateHelper(cs, static_cast<CCreateContext *>(cs->lpCreateParams)); }

int CFrameWnd::OnCreateHelper(LPCREATESTRUCT cs, CCreateContext *context)
{
	if(CWnd::OnCreate(cs) == -1 || !OnCreateClient(cs, context))
		return -1;
	PostMessage(WM_SETMESSAGESTRING, AFX_IDS_IDLEMESSAGE);
	RecalcLayout();
	return 0;
}

BOOL CFrameWnd::OnCreateClient(LPCREATESTRUCT, CCreateContext *context)
{
	return context == nullptr || context->m_pNewViewClass == nullptr || CreateView(context, AFX_IDW_PANE_FIRST) != nullptr;
}

CWnd *CFrameWnd::CreateView(CCreateContext *context, UINT id)
{
	CWnd *view = static_cast<CWnd *>(context->m_pNewViewClass->CreateObject());
	if(view == nullptr || !view->Create(nullptr, nullptr, WS_CHILD | WS_VISIBLE | WS_BORDER, CRect(0, 0, 0, 0), this, id, context))
		return nullptr;
	if(view->GetExStyle() & WS_EX_CLIENTEDGE)
		ModifyStyleEx(WS_EX_CLIENTEDGE, 0, SWP_FRAMECHANGED);  // объёмная рамка уже есть у вида
	return view;
}

void CFrameWnd::InitialUpdateFrame(CDocument *doc, BOOL makeVisible)
{
	CView *view = nullptr;
	if(GetActiveView() == nullptr)
	{
		CWnd *pane = GetDescendantWindow(AFX_IDW_PANE_FIRST, TRUE);
		if(pane != nullptr && pane->IsKindOf(RUNTIME_CLASS(CView)))
		{
			view = static_cast<CView *>(pane);
			SetActiveView(view, FALSE);
		}
	}
	if(makeVisible)
	{
		SendMessageToDescendants(WM_INITIALUPDATE, 0, 0, TRUE, TRUE);
		if(view != nullptr)
			view->OnActivateFrame(WA_INACTIVE, this);  // формы запоминают здесь свой фокус
		int show = -1;
		CWinApp *app = AfxGetApp();
		if(app->m_pMainWnd == this)
			show = std::exchange(app->m_nCmdShow, -1);
		ActivateFrame(show);
		if(view != nullptr)
			view->OnActivateView(TRUE, view, view);
	}
	if(doc != nullptr)
		doc->UpdateFrameCounts();
	OnUpdateFrameTitle(TRUE);
}

void CFrameWnd::ActivateFrame(int cmdShow)
{
	if(cmdShow == -1)
	{
		if(!IsWindowVisible())
			cmdShow = SW_SHOWNORMAL;
		else if(IsIconic())
			cmdShow = SW_RESTORE;
	}
	BringToTop(cmdShow);
	if(cmdShow != -1)
	{
		ShowWindow(cmdShow);
		BringToTop(cmdShow);
	}
}

void CFrameWnd::BringToTop(int cmdShow)
{
	switch(cmdShow)
	{
	case SW_HIDE: case SW_MINIMIZE: case SW_SHOWMINNOACTIVE: case SW_SHOWNA: case SW_SHOWNOACTIVATE:
		return;
	default:
		::BringWindowToTop(::GetLastActivePopup(m_hWnd));
	}
}

// Закрытие

void CFrameWnd::OnClose()
{
	CDocument *doc = GetActiveDocument();
	if(doc != nullptr && !doc->CanCloseFrame(this))
		return;
	CWinApp *app = AfxGetApp();
	if(app->m_pMainWnd == this)
	{
		CDataRecoveryHandler *handler = app->GetDataRecoveryHandler();
		if(handler != nullptr && handler->m_shutdownByRestartManager)
		{
			handler->UpdateDocumentList();
			handler->SaveOpenDocumentList();
		}
		if(doc == nullptr && !app->SaveAllModified())
			return;
		app->HideApplication();
		app->CloseAllDocuments(FALSE);
		doc = nullptr;
		if(app->m_pMainWnd == nullptr)
		{
			AfxPostQuitMessage(0);
			return;
		}
	}
	if(doc != nullptr && doc->m_bAutoDelete)
	{
		bool otherFrame = false;
		for(POSITION pos = doc->GetFirstViewPosition(); pos != nullptr && !otherFrame;)
			otherFrame = doc->GetNextView(pos)->GetParentFrame() != this;
		if(!otherFrame)
		{
			doc->OnCloseDocument();
			return;
		}
		doc->PreCloseFrame(this);
	}
	DestroyWindow();
}

void CFrameWnd::OnDestroy()
{
	if(m_hMenuDefault != nullptr && ::GetMenu(m_hWnd) != m_hMenuDefault)
		::SetMenu(m_hWnd, m_hMenuDefault);
	CWnd::OnDestroy();
}

BOOL CFrameWnd::OnQueryEndSession()
{
	CWinApp *app = AfxGetApp();
	if(app->m_pMainWnd != this)
		return TRUE;
	if(State().lastSent.lParam & ENDSESSION_CLOSEAPP)
		return app->SupportsRestartManager();
	return app->SaveAllModified();
}

LRESULT CFrameWnd::OnEndSession(WPARAM wParam, LPARAM lParam)
{
	CWinApp *app = AfxGetApp();
	if(!wParam || app->m_pMainWnd != this)
		return 0;
	CDataRecoveryHandler *handler = app->GetDataRecoveryHandler();
	if((lParam & ENDSESSION_CLOSEAPP) && handler != nullptr)
	{
		handler->m_shutdownByRestartManager = true;  // дальше придёт WM_CLOSE, на него Windows даёт больше времени
		return 0;
	}
	app->CloseAllDocuments(TRUE);
	app->ExitInstance();
	// Всё записано, а продолжать работу без песен и настроек программа не умеет
	::TerminateProcess(::GetCurrentProcess(), 0);
	return 0;
}

// Активность и фокус

LRESULT CFrameWnd::OnActivateTopLevel(WPARAM, LPARAM)
{
	if(AfxGetThread()->m_pMainWnd == this)
	{
		CView *view = GetActiveView();
		if(view == nullptr)
			view = GetActiveFrame()->GetActiveView();
		if(view != nullptr)
			view->OnActivateView(FALSE, view, view);
	}
	PostMessage(WM_KICKIDLE);
	return 0;
}

void CFrameWnd::OnActivate(UINT state, CWnd *other, BOOL minimized)
{
	CWnd::OnActivate(state, other, minimized);
	CView *view = GetActiveView();
	if(view == nullptr)
		view = GetActiveFrame()->GetActiveView();
	if(view == nullptr)
		return;
	if(state != WA_INACTIVE && !minimized)
		view->OnActivateView(TRUE, view, view);
	view->OnActivateFrame(state, this);
}

BOOL CFrameWnd::OnNcActivate(BOOL active) { return static_cast<BOOL>(DefWindowProc(WM_NCACTIVATE, active && IsWindowEnabled(), 0)); }

void CFrameWnd::OnSetFocus(CWnd *old)
{
	if(m_pViewActive != nullptr)
		m_pViewActive->SetFocus();
	else
		CWnd::OnSetFocus(old);
}

void CFrameWnd::SetActiveView(CView *view, BOOL notify)
{
	CView *old = m_pViewActive;
	if(view == old)
		return;
	m_pViewActive = nullptr;
	if(old != nullptr)
		old->OnActivateView(FALSE, view, old);
	if(m_pViewActive != nullptr)
		return;  // обработчик успел выбрать другой вид сам
	m_pViewActive = view;
	if(view != nullptr && notify)
		view->OnActivateView(TRUE, view, old);
}

CDocument *CFrameWnd::GetActiveDocument()
{
	CView *view = GetActiveView();
	return view ? view->GetDocument() : nullptr;
}

// Команды

BOOL CFrameWnd::PreTranslateMessage(MSG *msg)
{
	if(msg->message == WM_LBUTTONDOWN || msg->message == WM_NCLBUTTONDOWN)
		shell::CancelCombo(msg->hwnd);
	if(CWnd::PreTranslateMessage(msg))
		return TRUE;
	if(msg->message < WM_KEYFIRST || msg->message > WM_KEYLAST)
		return FALSE;
	const HACCEL accel = GetDefaultAccelerator();
	return accel != nullptr && ::TranslateAccelerator(m_hWnd, accel, msg);
}

BOOL CFrameWnd::OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo)
{
	CView *view = GetActiveView();
	return (view != nullptr && view->OnCmdMsg(nID, nCode, pExtra, pHandlerInfo))
		|| CWnd::OnCmdMsg(nID, nCode, pExtra, pHandlerInfo)
		|| AfxGetApp()->OnCmdMsg(nID, nCode, pExtra, pHandlerInfo);
}

void CFrameWnd::OnInitMenuPopup(CMenu *menu, UINT, BOOL sysMenu)
{
	shell::CancelCombo(m_hWnd);
	if(sysMenu)
		return;

	CCmdUI state;
	state.m_pMenu = menu;
	if(State().trackingMenu == menu->m_hMenu)
	{
		state.m_pParentMenu = menu;
	} else if(CWnd *top = GetTopLevelParent())
	{
		if(const HMENU bar = ::GetMenu(top->m_hWnd))
		{
			for(int i = ::GetMenuItemCount(bar) - 1; i >= 0; i--)
			{
				if(::GetSubMenu(bar, i) == menu->m_hMenu)
					state.m_pParentMenu = CMenu::FromHandle(bar);
			}
		}
	}

	state.m_nIndexMax = menu->GetMenuItemCount();
	for(state.m_nIndex = 0; state.m_nIndex < state.m_nIndexMax; state.m_nIndex++)
	{
		state.m_nID = menu->GetMenuItemID(state.m_nIndex);
		if(state.m_nID == 0)
			continue;
		if(state.m_nID == static_cast<UINT>(-1))
		{
			// Подменю: о его доступности спрашивают по первому пункту, сам он не гаснет без обработчика
			state.m_pSubMenu = menu->GetSubMenu(state.m_nIndex);
			if(state.m_pSubMenu == nullptr)
				continue;
			state.m_nID = state.m_pSubMenu->GetMenuItemID(0);
			if(state.m_nID == 0 || state.m_nID == static_cast<UINT>(-1))
				continue;
			state.DoUpdate(this, FALSE);
		} else
		{
			state.m_pSubMenu = nullptr;
			state.DoUpdate(this, m_bAutoMenuEnable && state.m_nID < 0xF000);
		}
		// Обработчик мог добавить или убрать пункты
		const UINT count = menu->GetMenuItemCount();
		if(count < state.m_nIndexMax)
		{
			state.m_nIndex -= state.m_nIndexMax - count;
			while(state.m_nIndex < count && menu->GetMenuItemID(state.m_nIndex) == state.m_nID)
				state.m_nIndex++;
		}
		state.m_nIndexMax = count;
	}
}

// Строка состояния: описание пункта меню или кнопки

void CFrameWnd::OnMenuSelect(UINT id, UINT flags, HMENU)
{
	CFrameWnd *top = GetTopLevelFrame();
	if(flags == 0xFFFF)
	{
		m_nFlags &= ~WF_NOPOPMSG;
		m_nIDTracking = AFX_IDS_IDLEMESSAGE;
		SendMessage(WM_SETMESSAGESTRING, m_nIDTracking);
		if(CWnd *bar = GetMessageBar())
			bar->UpdateWindow();
	} else
	{
		if(id == 0 || (flags & (MF_SEPARATOR | MF_POPUP)))
			m_nIDTracking = 0;
		else if(id >= 0xF000 && id < 0xF1F0)
			m_nIDTracking = SystemCommandString(id);
		else if(id >= AFX_IDM_FIRST_MDICHILD)
			m_nIDTracking = AFX_IDS_MDICHILD;
		else
			m_nIDTracking = id;
		top->m_nFlags |= WF_NOPOPMSG;
	}
	if(m_nIDTracking != m_nIDLastMessage && ::GetParent(m_hWnd) != nullptr)
		PostMessage(WM_KICKIDLE);
}

LRESULT CFrameWnd::OnEnterIdle(WPARAM wParam, LPARAM)
{
	Default();
	if(wParam == MSGF_MENU && m_nIDTracking != m_nIDLastMessage)
		SetMessageText(m_nIDTracking);
	return 0;
}

void CFrameWnd::GetMessageString(UINT id, CString &text) const
{
	if(text.LoadString(id))
	{
		const int end = text.Find(_T('\n'));
		if(end >= 0)
			text.Truncate(end);
	} else
	{
		text.Empty();
	}
}

LRESULT CFrameWnd::OnPopMessageString(WPARAM wParam, LPARAM lParam)
{
	return (m_nFlags & WF_NOPOPMSG) ? 0 : SendMessage(WM_SETMESSAGESTRING, wParam, lParam);
}

LRESULT CFrameWnd::OnSetMessageString(WPARAM wParam, LPARAM lParam)
{
	const UINT last = m_nIDLastMessage;
	m_nFlags &= ~WF_NOPOPMSG;
	if(CWnd *bar = GetMessageBar())
	{
		CString text;
		if(lParam != 0)
			text = reinterpret_cast<LPCTSTR>(lParam);
		else if(wParam != 0)
			GetMessageString(static_cast<UINT>(wParam), text);
		bar->SetWindowText(text);
		if(CFrameWnd *owner = bar->GetParentFrame())
			owner->m_nIDLastMessage = owner->m_nIDTracking = static_cast<UINT>(wParam);
	}
	m_nIDLastMessage = m_nIDTracking = static_cast<UINT>(wParam);
	return last;
}

CWnd *CFrameWnd::GetMessageBar() { return GetDescendantWindow(AFX_IDW_STATUS_BAR, TRUE); }
void CFrameWnd::SetMessageText(LPCTSTR text) { SendMessage(WM_SETMESSAGESTRING, 0, reinterpret_cast<LPARAM>(text)); }
void CFrameWnd::SetMessageText(UINT id) { SendMessage(WM_SETMESSAGESTRING, id); }

BOOL CFrameWnd::OnToolTipText(UINT, NMHDR *header, LRESULT *result)
{
	// У вида ANSI и вида Unicode одинаковое расположение полей до текста
	auto *wide = reinterpret_cast<TOOLTIPTEXTW *>(header);
	auto *ansi = reinterpret_cast<TOOLTIPTEXTA *>(header);
	const bool unicode = header->code == TTN_NEEDTEXTW;
	UINT_PTR id = header->idFrom;
	if((unicode ? wide->uFlags : ansi->uFlags) & TTF_IDISHWND)
		id = static_cast<UINT>(shell::ControlID(reinterpret_cast<HWND>(id)));
	CString tip;
	if(id != 0)
	{
		CString strings;
		if(!strings.LoadString(static_cast<UINT>(id)))
			return FALSE;
		AfxExtractSubString(tip, strings, 1);
	}
	if(unicode)
		wcsncpy_s(wide->szText, CStringW(tip), _TRUNCATE);
	else
		strncpy_s(ansi->szText, CW2A(CStringW(tip)), _TRUNCATE);
	*result = 0;
	::SetWindowPos(header->hwndFrom, HWND_TOP, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE | SWP_NOOWNERZORDER);
	return TRUE;
}

// Заголовок и меню

void CFrameWnd::OnUpdateFrameTitle(BOOL addToTitle)
{
	if(!(GetStyle() & FWS_ADDTOTITLE))
		return;
	CDocument *doc = GetActiveDocument();
	UpdateFrameTitleForDocument(addToTitle && doc != nullptr ? doc->GetTitle().GetString() : nullptr);
}

void CFrameWnd::UpdateFrameTitleForDocument(LPCTSTR docName)
{
	CString name = docName;
	if(docName != nullptr && m_nWindow > 0)
		name.AppendFormat(_T(":%d"), m_nWindow);
	CString title = m_strTitle;
	if(docName != nullptr)
		title = (GetStyle() & FWS_PREFIXTITLE) ? name + _T(" - ") + m_strTitle : m_strTitle + _T(" - ") + name;
	AfxSetWindowText(m_hWnd, title);
}

void CFrameWnd::OnUpdateFrameMenu(HMENU menu) { ::SetMenu(m_hWnd, menu ? menu : m_hMenuDefault); }

// Оторванные панели этому окну не дети: доступность кнопок и блокировку под диалогом передаём им сами
void CFrameWnd::UpdateFloatingBars()
{
	for(CControlBar *bar : std::vector<CControlBar *>(m_bars))
	{
		if(!bar->IsFloating())
			continue;
		bar->ShowFloating();
		if(CWnd *parent = bar->GetParent(); parent != nullptr && parent->IsWindowEnabled() != IsWindowEnabled())
			parent->EnableWindow(IsWindowEnabled());
		AfxCallWndProc(bar, bar->m_hWnd, WM_IDLEUPDATECMDUI, TRUE, 0);
	}
}

LRESULT CFrameWnd::OnEnabled(WPARAM, LPARAM)
{
	const LRESULT result = Default();
	UpdateFloatingBars();
	return result;
}

LRESULT CFrameWnd::OnIdleUpdateCmdUI(WPARAM, LPARAM)
{
	UpdateFloatingBars();
	if(m_nIdleFlags & idleMenu)
		OnUpdateFrameMenu(static_cast<HMENU>(nullptr));
	if(m_nIdleFlags & idleTitle)
		OnUpdateFrameTitle(TRUE);
	if(m_nIdleFlags & idleLayout)
	{
		RecalcLayout((m_nIdleFlags & idleNotify) != 0);
		UpdateWindow();
	}
	if(m_nIDTracking != m_nIDLastMessage)
		SetMessageText(m_nIDTracking);
	m_nIdleFlags = 0;
	return 0;
}

// Панели и раскладка

void CFrameWnd::EnableDocking(DWORD) {}

void CFrameWnd::AddControlBar(CControlBar *bar)
{
	if(std::find(m_bars.begin(), m_bars.end(), bar) == m_bars.end())
		m_bars.push_back(bar);
	bar->m_pDockSite = this;
}

void CFrameWnd::RemoveControlBar(CControlBar *bar) { m_bars.erase(std::remove(m_bars.begin(), m_bars.end(), bar), m_bars.end()); }

void CFrameWnd::DockControlBar(CControlBar *bar, UINT, LPCRECT)
{
	AddControlBar(bar);
	bar->Unfloat();
	// Панель во всю ширину окна: свои линии ей не нужны, от меню её отделяет рамка окна
	bar->m_docked = true;
	bar->SetBarStyle(bar->GetBarStyle() & ~(CBRS_BORDER_ANY | CBRS_BORDER_3D));
	RecalcLayout();
}

void CFrameWnd::MoveControlBar(CControlBar *bar, DWORD side)
{
	const DWORD style = bar->GetBarStyle();
	if((style & CBRS_ALIGN_ANY) == side && !bar->IsFloating())
		return;
	bar->Unfloat();
	bar->SetBarStyle((style & ~CBRS_ALIGN_ANY) | side);
	bar->SetWindowPos(nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_FRAMECHANGED);
	RecalcLayout();
	// Поля ввода переезжают вместе с кнопками, после этого размер панели может стать другим
	bar->Invalidate();
	bar->UpdateWindow();
	RecalcLayout();
}

CControlBar *CFrameWnd::GetControlBar(UINT id)
{
	if(id == 0)
		return nullptr;
	for(CControlBar *bar : m_bars)
	{
		if(static_cast<UINT>(shell::ControlID(bar->m_hWnd)) == id)
			return bar;
	}
	return nullptr;
}

void CFrameWnd::ShowControlBar(CControlBar *bar, BOOL show, BOOL delay)
{
	CFrameWnd *frame = bar->GetDockingFrame();
	if(delay)
	{
		bar->DelayShow(show);
		frame->DelayRecalcLayout();
		return;
	}
	bar->SetWindowPos(nullptr, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
	bar->DelayShow(show);
	bar->ShowFloating();
	frame->RecalcLayout(FALSE);
}

void CFrameWnd::OnUpdateControlBarMenu(CCmdUI *ui)
{
	if(CControlBar *bar = GetControlBar(ui->m_nID))
		ui->SetCheck((bar->GetStyle() & WS_VISIBLE) != 0);
	else
		ui->ContinueRouting();
}

BOOL CFrameWnd::OnBarCheck(UINT id)
{
	CControlBar *bar = GetControlBar(id);
	if(bar == nullptr)
		return FALSE;
	ShowControlBar(bar, !(bar->GetStyle() & WS_VISIBLE), FALSE);
	return TRUE;
}

// Запись в настройках — в том же виде, что и у старой оболочки: видимость панелей общая для обеих
void CFrameWnd::LoadBarState(LPCTSTR profileName)
{
	CWinApp *app = AfxGetApp();
	CString section;
	section.Format(_T("%s-Summary"), profileName);
	const int count = app->GetProfileInt(section, _T("Bars"), 0);
	for(int i = 0; i < count; i++)
	{
		section.Format(_T("%s-Bar%d"), profileName, i);
		CControlBar *bar = GetControlBar(app->GetProfileInt(section, _T("BarID"), 0));
		if(bar == nullptr)
			continue;
		const BOOL visible = app->GetProfileInt(section, _T("Visible"), TRUE);
		if(const DWORD side = app->GetProfileInt(section, _T("Side"), 0); side != 0 && (side & bar->m_dwDockStyle) == side && (side & (side - 1)) == 0)
			MoveControlBar(bar, side);
		if(const int width = app->GetProfileInt(section, _T("FloatWidth"), 0); width > 0 && (bar->m_dwDockStyle & CBRS_ALIGN_ANY))
		{
			bar->m_floatWidth = width;
			const CPoint corner(app->GetProfileInt(section, _T("FloatX"), 0), app->GetProfileInt(section, _T("FloatY"), 0));
			// Монитора, на котором стояла панель, может уже не быть
			if(app->GetProfileInt(section, _T("Floating"), 0) && ::MonitorFromRect(CRect(corner, CSize(100, 20)), MONITOR_DEFAULTTONULL) != nullptr)
				bar->Float(corner);
		}
		bar->SetWindowPos(nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER | (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
	}
	DelayRecalcLayout();
}

void CFrameWnd::SaveBarState(LPCTSTR profileName) const
{
	CWinApp *app = AfxGetApp();
	CString summary, section;
	summary.Format(_T("%s-Summary"), profileName);
	int count = app->GetProfileInt(summary, _T("Bars"), 0);
	for(CControlBar *bar : m_bars)
	{
		const int id = shell::ControlID(bar->m_hWnd);
		int index = 0;
		for(; index < count; index++)
		{
			section.Format(_T("%s-Bar%d"), profileName, index);
			if(static_cast<int>(app->GetProfileInt(section, _T("BarID"), 0)) == id)
				break;
		}
		section.Format(_T("%s-Bar%d"), profileName, index);
		if(index == count)
		{
			count++;
			app->WriteProfileInt(section, _T("BarID"), id);
		}
		if(bar->GetStyle() & WS_VISIBLE)
			app->WriteProfileString(section, _T("Visible"), nullptr);
		else
			app->WriteProfileInt(section, _T("Visible"), 0);
		if(const DWORD side = bar->GetBarStyle() & CBRS_ALIGN_ANY; bar->m_docked && side != CBRS_ALIGN_TOP)
			app->WriteProfileInt(section, _T("Side"), side);
		else if(app->GetProfileInt(section, _T("Side"), 0) != 0)
			app->WriteProfileString(section, _T("Side"), nullptr);
		if(bar->IsFloating())
		{
			CRect rect;
			bar->GetWindowRect(rect);
			const int width = rect.Width();
			bar->GetParent()->GetWindowRect(rect);
			app->WriteProfileInt(section, _T("Floating"), 1);
			app->WriteProfileInt(section, _T("FloatX"), rect.left);
			app->WriteProfileInt(section, _T("FloatY"), rect.top);
			app->WriteProfileInt(section, _T("FloatWidth"), width);
		} else if(app->GetProfileInt(section, _T("Floating"), 0) != 0)
		{
			app->WriteProfileString(section, _T("Floating"), nullptr);
		}
	}
	app->WriteProfileInt(summary, _T("Bars"), count);
	app->WriteProfileInt(summary, _T("ScreenCX"), ::GetSystemMetrics(SM_CXSCREEN));
	app->WriteProfileInt(summary, _T("ScreenCY"), ::GetSystemMetrics(SM_CYSCREEN));
}

void CFrameWnd::DelayRecalcLayout(BOOL notify)
{
	m_nIdleFlags |= idleLayout | (notify ? idleNotify : 0);
	PostMessage(WM_KICKIDLE);
}

void CFrameWnd::PlaceChild(HWND child, const CRect &rect, HDWP &defer)
{
	CRect old;
	::GetWindowRect(child, old);
	::MapWindowPoints(nullptr, m_hWnd, reinterpret_cast<LPPOINT>(&old), 2);
	if(old != rect && defer != nullptr)
		defer = ::DeferWindowPos(defer, child, nullptr, rect.left, rect.top, rect.Width(), rect.Height(), SWP_NOACTIVATE | SWP_NOZORDER);
}

// Сначала панели сверху, затем снизу, затем по бокам. Что осталось, занимает рабочая область.
void CFrameWnd::LayoutBars(CRect &rect, HDWP &defer)
{
	CRect line;
	for(const DWORD side : {CBRS_ALIGN_TOP, CBRS_ALIGN_BOTTOM, CBRS_ALIGN_LEFT, CBRS_ALIGN_RIGHT})
	{
		const bool horz = side == CBRS_ALIGN_TOP || side == CBRS_ALIGN_BOTTOM;
		// Снизу у самого края остаётся строка состояния, с боков — панель инструментов
		std::vector<CControlBar *> bars = m_bars;
		std::stable_partition(bars.begin(), bars.end(), [side](const CControlBar *bar) { return bar->m_docked != (side == CBRS_ALIGN_BOTTOM); });
		for(CControlBar *bar : bars)
		{
			if(bar->m_hWnd == nullptr || bar->IsFloating() || (bar->GetBarStyle() & CBRS_ALIGN_ANY) != side)
				continue;
			bar->RecalcDelayShow(defer);
			if(!bar->IsVisible())
				continue;
			const CSize size = bar->CalcDynamicLayout(-1, LM_STRETCH | (horz ? (LM_HORZ | LM_HORZDOCK) : LM_VERTDOCK));
			if(bar->m_docked && side == CBRS_ALIGN_TOP && line.IsRectEmpty())
			{
				line = CRect(rect.left, rect.top, rect.right, rect.top + 2);
				rect.top = line.bottom;
			}
			CRect place = rect;
			switch(side)
			{
			case CBRS_ALIGN_TOP: place.bottom = place.top + std::min(static_cast<int>(size.cy), rect.Height()); rect.top = place.bottom; break;
			case CBRS_ALIGN_BOTTOM: place.top = place.bottom - std::min(static_cast<int>(size.cy), rect.Height()); rect.bottom = place.top; break;
			case CBRS_ALIGN_LEFT: place.right = place.left + std::min(static_cast<int>(size.cx), rect.Width()); rect.left = place.right; break;
			default: place.left = place.right - std::min(static_cast<int>(size.cx), rect.Width()); rect.right = place.left; break;
			}
			PlaceChild(bar->m_hWnd, place, defer);
		}
	}
	if(line != m_dockLine)
	{
		InvalidateRect(m_dockLine);
		m_dockLine = line;
		InvalidateRect(m_dockLine);
	}
}

void CFrameWnd::RecalcLayout(BOOL)
{
	if(m_bInRecalcLayout)
		return;
	m_bInRecalcLayout = TRUE;
	m_nIdleFlags &= ~(idleLayout | idleNotify);
	CRect rect;
	GetClientRect(rect);
	HDWP defer = ::BeginDeferWindowPos(8);
	LayoutBars(rect, defer);
	if(const HWND pane = ::GetDlgItem(m_hWnd, AFX_IDW_PANE_FIRST))
	{
		ShellWndAccess::CalcRect(CWnd::FromHandle(pane), rect);
		PlaceChild(pane, rect, defer);
	}
	if(defer != nullptr)
		::EndDeferWindowPos(defer);
	m_bInRecalcLayout = FALSE;
}

void CFrameWnd::OnSize(UINT type, int cx, int cy)
{
	CWnd::OnSize(type, cx, cy);
	if(type != SIZE_MINIMIZED)
		RecalcLayout();
}

BOOL CFrameWnd::OnEraseBkgnd(CDC *dc)
{
	if(m_pViewActive == nullptr)
		CWnd::OnEraseBkgnd(dc);
	if(!m_dockLine.IsRectEmpty())
	{
		dc->FillSolidRect(m_dockLine.left, m_dockLine.top, m_dockLine.Width(), 1, ::GetSysColor(COLOR_BTNSHADOW));
		dc->FillSolidRect(m_dockLine.left, m_dockLine.top + 1, m_dockLine.Width(), 1, ::GetSysColor(COLOR_BTNHIGHLIGHT));
	}
	return TRUE;
}

void CFrameWnd::OnDropFiles(HDROP drop)
{
	SetActiveWindow();
	const UINT count = ::DragQueryFile(drop, UINT_MAX, nullptr, 0);
	for(UINT i = 0; i < count; i++)
	{
		CString name;
		const UINT length = ::DragQueryFile(drop, i, nullptr, 0);
		::DragQueryFile(drop, i, name.GetBuffer(length + 1), length + 1);
		name.ReleaseBuffer();
		AfxGetApp()->OpenDocumentFile(name);
	}
	::DragFinish(drop);
}

/////////////////////////////////////////////////////////////////////////////
// CMDIFrameWnd

BEGIN_MESSAGE_MAP(CMDIFrameWnd, CFrameWnd)
	ON_WM_DESTROY()
	ON_WM_SIZE()
	ON_MESSAGE(WM_IDLEUPDATECMDUI, &CMDIFrameWnd::OnIdleUpdateCmdUI)
	ON_UPDATE_COMMAND_UI(ID_WINDOW_ARRANGE, &CMDIFrameWnd::OnUpdateMDIWindowCmd)
	ON_UPDATE_COMMAND_UI(ID_WINDOW_CASCADE, &CMDIFrameWnd::OnUpdateMDIWindowCmd)
	ON_UPDATE_COMMAND_UI(ID_WINDOW_TILE_HORZ, &CMDIFrameWnd::OnUpdateMDIWindowCmd)
	ON_UPDATE_COMMAND_UI(ID_WINDOW_TILE_VERT, &CMDIFrameWnd::OnUpdateMDIWindowCmd)
	ON_UPDATE_COMMAND_UI(ID_WINDOW_NEW, &CMDIFrameWnd::OnUpdateMDIWindowCmd)
	ON_COMMAND_EX(ID_WINDOW_ARRANGE, &CMDIFrameWnd::OnMDIWindowCmd)
	ON_COMMAND_EX(ID_WINDOW_CASCADE, &CMDIFrameWnd::OnMDIWindowCmd)
	ON_COMMAND_EX(ID_WINDOW_TILE_HORZ, &CMDIFrameWnd::OnMDIWindowCmd)
	ON_COMMAND_EX(ID_WINDOW_TILE_VERT, &CMDIFrameWnd::OnMDIWindowCmd)
	ON_COMMAND(ID_WINDOW_NEW, &CMDIFrameWnd::OnWindowNew)
END_MESSAGE_MAP()

LRESULT CMDIFrameWnd::DefWindowProc(UINT message, WPARAM wParam, LPARAM lParam) { return ::DefFrameProc(m_hWnd, m_hWndMDIClient, message, wParam, lParam); }

BOOL CMDIFrameWnd::PreCreateWindow(CREATESTRUCT &cs)
{
	if(cs.lpszClass == nullptr)
		cs.lpszClass = shell::MDIFrameClass();
	return TRUE;
}

BOOL CMDIFrameWnd::LoadFrame(UINT resourceID, DWORD style, CWnd *parent, CCreateContext *context)
{
	if(!CFrameWnd::LoadFrame(resourceID, style, parent, context))
		return FALSE;
	m_hMenuDefault = ::GetMenu(m_hWnd);
	return TRUE;
}

BOOL CMDIFrameWnd::OnCreateClient(LPCREATESTRUCT cs, CCreateContext *)
{
	// Список окон — в предпоследнем меню
	CMenu *windowMenu = nullptr;
	if(m_hMenuDefault == nullptr && ::GetMenu(m_hWnd) != nullptr)
		windowMenu = GetMenu()->GetSubMenu(static_cast<int>(GetMenu()->GetMenuItemCount()) - 2);
	return CreateClient(cs, windowMenu);
}

BOOL CMDIFrameWnd::CreateClient(LPCREATESTRUCT cs, CMenu *windowMenu)
{
	DWORD style = WS_VISIBLE | WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | MDIS_ALLCHILDSTYLES;
	if(const DWORD scroll = cs->style & (WS_HSCROLL | WS_VSCROLL))
	{
		style |= scroll;
		CWnd::ModifyStyle(WS_HSCROLL | WS_VSCROLL, 0, SWP_NOREDRAW | SWP_FRAMECHANGED);
	}
	CLIENTCREATESTRUCT client{};
	client.hWindowMenu = windowMenu->GetSafeHmenu();
	client.idFirstChild = AFX_IDM_FIRST_MDICHILD;
	m_hWndMDIClient = ::CreateWindowEx(WS_EX_CLIENTEDGE, _T("mdiclient"), nullptr, style, 0, 0, 0, 0, m_hWnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(AFX_IDW_PANE_FIRST)), AfxGetInstanceHandle(), &client);
	if(m_hWndMDIClient == nullptr)
		return FALSE;
	::BringWindowToTop(m_hWndMDIClient);
	return TRUE;
}

HMENU CMDIFrameWnd::GetWindowMenuPopup(HMENU menuBar)
{
	if(menuBar == nullptr)
		return nullptr;
	for(int i = ::GetMenuItemCount(menuBar) - 1; i >= 0; i--)
	{
		const HMENU popup = ::GetSubMenu(menuBar, i);
		for(int item = popup ? ::GetMenuItemCount(popup) - 1 : -1; item >= 0; item--)
		{
			const UINT id = ::GetMenuItemID(popup, item);
			if(id >= AFX_IDM_WINDOW_FIRST && id <= AFX_IDM_WINDOW_LAST)
				return popup;
		}
	}
	return nullptr;
}

CMDIChildWnd *CMDIFrameWnd::MDIGetActive(BOOL *maximized) const
{
	if(maximized != nullptr)
		*maximized = FALSE;
	if(m_hWndMDIClient == nullptr)
		return nullptr;
	auto *child = static_cast<CMDIChildWnd *>(CWnd::FromHandlePermanent(reinterpret_cast<HWND>(::SendMessage(m_hWndMDIClient, WM_MDIGETACTIVE, 0, reinterpret_cast<LPARAM>(maximized)))));
	if(child != nullptr && child->m_bPseudoInactive && !(child->GetStyle() & WS_VISIBLE))
	{
		child = nullptr;
		if(maximized != nullptr)
			*maximized = FALSE;
	}
	return child;
}

CFrameWnd *CMDIFrameWnd::GetActiveFrame()
{
	CFrameWnd *child = MDIGetActive();
	return child ? child : this;
}

BOOL CMDIFrameWnd::OnCommand(WPARAM wParam, LPARAM lParam)
{
	CMDIChildWnd *child = MDIGetActive();
	if(child != nullptr && AfxCallWndProc(child, child->m_hWnd, WM_COMMAND, wParam, lParam) != 0)
		return TRUE;
	if(CFrameWnd::OnCommand(wParam, lParam))
		return TRUE;
	if(lParam == 0 && (LOWORD(wParam) & 0xF000) == 0xF000)
	{
		DefWindowProc(WM_COMMAND, wParam, lParam);  // выбор окна в меню
		return TRUE;
	}
	return FALSE;
}

BOOL CMDIFrameWnd::OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo)
{
	CMDIChildWnd *child = MDIGetActive();
	return (child != nullptr && child->OnCmdMsg(nID, nCode, pExtra, pHandlerInfo)) || CFrameWnd::OnCmdMsg(nID, nCode, pExtra, pHandlerInfo);
}

BOOL CMDIFrameWnd::PreTranslateMessage(MSG *msg)
{
	if(msg->message == WM_LBUTTONDOWN || msg->message == WM_NCLBUTTONDOWN)
		shell::CancelCombo(msg->hwnd);
	if(CWnd::PreTranslateMessage(msg))
		return TRUE;
	CMDIChildWnd *child = MDIGetActive();
	if(child != nullptr && child->PreTranslateMessage(msg))
		return TRUE;
	if(msg->message < WM_KEYFIRST || msg->message > WM_KEYLAST)
		return FALSE;
	if(m_hAccelTable != nullptr && ::TranslateAccelerator(m_hWnd, m_hAccelTable, msg))
		return TRUE;
	return GetActiveView() == nullptr && (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN) && ::TranslateMDISysAccel(m_hWndMDIClient, msg);
}

void CMDIFrameWnd::OnDestroy()
{
	if(m_hMenuDefault != nullptr && ::GetMenu(m_hWnd) != m_hMenuDefault)
		::SendMessage(m_hWndMDIClient, WM_MDISETMENU, reinterpret_cast<WPARAM>(m_hMenuDefault), 0);  // иначе в меню останутся кнопки развёрнутого окна
	CFrameWnd::OnDestroy();
}

void CMDIFrameWnd::OnSize(UINT type, int, int)
{
	if(type != SIZE_MINIMIZED)
		RecalcLayout();
}

LRESULT CMDIFrameWnd::OnIdleUpdateCmdUI(WPARAM wParam, LPARAM lParam)
{
	if(m_nIdleFlags & idleMenu)
	{
		DrawMenuBar();
		m_nIdleFlags &= ~idleMenu;
	}
	return CFrameWnd::OnIdleUpdateCmdUI(wParam, lParam);
}

void CMDIFrameWnd::DelayUpdateFrameMenu(HMENU menu)
{
	OnUpdateFrameMenu(menu);
	m_nIdleFlags |= idleMenu;
}

void CMDIFrameWnd::OnUpdateFrameMenu(HMENU menu)
{
	if(CMDIChildWnd *child = MDIGetActive())
		child->OnUpdateFrameMenu(TRUE, child, menu);
	else
		::SendMessage(m_hWndMDIClient, WM_MDISETMENU, reinterpret_cast<WPARAM>(menu ? menu : m_hMenuDefault), 0);
}

void CMDIFrameWnd::OnUpdateFrameTitle(BOOL addToTitle)
{
	if(!(GetStyle() & FWS_ADDTOTITLE))
		return;
	// Имя развёрнутого окна в заголовок добавляет сама Windows
	CMDIChildWnd *child = addToTitle ? MDIGetActive() : nullptr;
	if(child != nullptr && (child->GetStyle() & WS_MAXIMIZE))
		child = nullptr;
	CDocument *doc = GetActiveDocument();
	if(child != nullptr && doc == nullptr)
		doc = child->GetActiveDocument();
	CString name;
	if(child != nullptr)
		name = doc ? doc->GetTitle() : child->GetTitle();
	UpdateFrameTitleForDocument(name.IsEmpty() ? nullptr : name.GetString());
}

void CMDIFrameWnd::OnUpdateMDIWindowCmd(CCmdUI *ui) { ui->Enable(MDIGetActive() != nullptr); }

BOOL CMDIFrameWnd::OnMDIWindowCmd(UINT id)
{
	switch(id)
	{
	case ID_WINDOW_ARRANGE: MDIIconArrange(); return TRUE;
	case ID_WINDOW_CASCADE: MDICascade(); return TRUE;
	case ID_WINDOW_TILE_HORZ: MDITile(MDITILE_HORIZONTAL); return TRUE;
	case ID_WINDOW_TILE_VERT: MDITile(MDITILE_VERTICAL); return TRUE;
	default: return FALSE;
	}
}

void CMDIFrameWnd::OnWindowNew()
{
	CMDIChildWnd *child = MDIGetActive();
	CDocument *doc = child ? child->GetActiveDocument() : nullptr;
	if(doc == nullptr)
	{
		AfxMessageBox(AFX_IDP_COMMAND_FAILURE);
		return;
	}
	CDocTemplate *docTemplate = doc->GetDocTemplate();
	if(CFrameWnd *frame = docTemplate->CreateNewFrame(doc, child))
		docTemplate->InitialUpdateFrame(frame, doc);
}

/////////////////////////////////////////////////////////////////////////////
// CMDIChildWnd

BEGIN_MESSAGE_MAP(CMDIChildWnd, CFrameWnd)
	ON_WM_CREATE()
	ON_WM_DESTROY()
	ON_WM_SIZE()
	ON_WM_NCACTIVATE()
	ON_WM_MDIACTIVATE()
	ON_MESSAGE(WM_NCCREATE, &CMDIChildWnd::OnNcCreate)
	ON_MESSAGE(WM_MOUSEACTIVATE, &CMDIChildWnd::OnMouseActivate)
	ON_MESSAGE(WM_WINDOWPOSCHANGING, &CMDIChildWnd::OnWindowPosChanging)
	ON_NOTIFY_EX_RANGE(TTN_NEEDTEXTW, 0, 0xFFFF, &CMDIChildWnd::OnToolTipText)
	ON_NOTIFY_EX_RANGE(TTN_NEEDTEXTA, 0, 0xFFFF, &CMDIChildWnd::OnToolTipText)
END_MESSAGE_MAP()

LRESULT CMDIChildWnd::DefWindowProc(UINT message, WPARAM wParam, LPARAM lParam) { return ::DefMDIChildProc(m_hWnd, message, wParam, lParam); }
BOOL CMDIChildWnd::PreCreateWindow(CREATESTRUCT &cs) { return CFrameWnd::PreCreateWindow(cs); }
CMDIFrameWnd *CMDIChildWnd::GetMDIFrame() { return static_cast<CMDIFrameWnd *>(CWnd::FromHandle(::GetParent(::GetParent(m_hWnd)))); }
CWnd *CMDIChildWnd::GetMessageBar() { return GetMDIFrame()->GetMessageBar(); }
BOOL CMDIChildWnd::OnNcActivate(BOOL active) { return CWnd::OnNcActivate(active); }

BOOL CMDIChildWnd::Create(LPCTSTR className, LPCTSTR windowName, DWORD style, const RECT &rect, CMDIFrameWnd *parent, CCreateContext *context)
{
	if(parent == nullptr)
		parent = static_cast<CMDIFrameWnd *>(AfxGetThread()->m_pMainWnd);
	parent->RecalcLayout();

	CREATESTRUCT cs{};
	cs.lpszClass = className;
	cs.lpszName = windowName;
	cs.style = style;
	cs.x = rect.left;
	cs.y = rect.top;
	cs.cx = rect.right - rect.left;
	cs.cy = rect.bottom - rect.top;
	cs.hwndParent = parent->m_hWnd;
	cs.hInstance = AfxGetInstanceHandle();
	cs.lpCreateParams = context;
	if(!PreCreateWindow(cs))
	{
		PostNcDestroy();
		return FALSE;
	}

	MDICREATESTRUCT mdi{};
	mdi.szClass = cs.lpszClass;
	mdi.szTitle = cs.lpszName;
	mdi.hOwner = cs.hInstance;
	mdi.x = cs.x;
	mdi.y = cs.y;
	mdi.cx = cs.cx;
	mdi.cy = cs.cy;
	mdi.style = cs.style & ~(WS_MAXIMIZE | WS_VISIBLE);
	mdi.lParam = reinterpret_cast<LPARAM>(cs.lpCreateParams);
	shell::HookCreate(this);
	const HWND wnd = reinterpret_cast<HWND>(::SendMessage(parent->m_hWndMDIClient, WM_MDICREATE, 0, reinterpret_cast<LPARAM>(&mdi)));
	if(!shell::UnhookCreate())
		PostNcDestroy();
	if(wnd == nullptr)
		return FALSE;

	if(cs.style & WS_VISIBLE)
	{
		::BringWindowToTop(wnd);
		ShowWindow((cs.style & WS_MINIMIZE) ? SW_SHOWMINIMIZED : (cs.style & WS_MAXIMIZE) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
		parent->MDIActivate(this);
		::SendMessage(parent->m_hWndMDIClient, WM_MDIREFRESHMENU, 0, 0);
	}
	return TRUE;
}

BOOL CMDIChildWnd::LoadFrame(UINT resourceID, DWORD style, CWnd *parent, CCreateContext *context)
{
	m_nIDHelp = resourceID;
	style |= WS_CHILD;
	if(context != nullptr && context->m_pNewDocTemplate != nullptr)
	{
		m_hMenuShared = context->m_pNewDocTemplate->m_hMenuShared;
		m_hAccelTable = context->m_pNewDocTemplate->m_hAccelTable;
	}
	CString strings, title;
	if(strings.LoadString(resourceID))
		AfxExtractSubString(title, strings, 0);
	return Create(GetIconWndClass(style, resourceID), title, style, rectDefault, static_cast<CMDIFrameWnd *>(parent), context);
}

LRESULT CMDIChildWnd::OnNcCreate(WPARAM, LPARAM lParam)
{
	if(!Default())
		return FALSE;
	auto *cs = reinterpret_cast<LPCREATESTRUCT>(lParam);
	PreCreateWindow(*cs);  // WM_MDICREATE не передаёт расширенный стиль
	::SetWindowLongPtr(m_hWnd, GWL_EXSTYLE, cs->dwExStyle);
	return TRUE;
}

int CMDIChildWnd::OnCreate(LPCREATESTRUCT cs)
{
	return OnCreateHelper(cs, reinterpret_cast<CCreateContext *>(static_cast<MDICREATESTRUCT *>(cs->lpCreateParams)->lParam));
}

BOOL CMDIChildWnd::DestroyWindow()
{
	if(m_hWnd == nullptr)
		return FALSE;
	// Пока окно закрывается, заголовок главного окна не дёргаем
	CMDIFrameWnd *frame = GetMDIFrame();
	const HWND frameWnd = frame->m_hWnd;
	const LONG_PTR style = ::SetWindowLongPtr(frameWnd, GWL_STYLE, ::GetWindowLongPtr(frameWnd, GWL_STYLE) & ~static_cast<LONG_PTR>(FWS_ADDTOTITLE));
	MDIDestroy();
	if(::IsWindow(frameWnd))
	{
		::SetWindowLongPtr(frameWnd, GWL_STYLE, style);
		frame->OnUpdateFrameTitle(TRUE);
	}
	return TRUE;
}

BOOL CMDIChildWnd::PreTranslateMessage(MSG *msg)
{
	if(msg->message == WM_LBUTTONDOWN || msg->message == WM_NCLBUTTONDOWN)
		shell::CancelCombo(msg->hwnd);
	if(CWnd::PreTranslateMessage(msg))
		return TRUE;
	if(msg->message < WM_KEYFIRST || msg->message > WM_KEYLAST)
		return FALSE;
	const HACCEL accel = GetDefaultAccelerator();
	return accel != nullptr && ::TranslateAccelerator(GetMDIFrame()->m_hWnd, accel, msg);
}

void CMDIChildWnd::OnSize(UINT type, int cx, int cy)
{
	CFrameWnd::OnSize(type, cx, cy);
	GetMDIFrame()->OnUpdateFrameTitle(TRUE);
}

void CMDIChildWnd::OnDestroy()
{
	UpdateClientEdge();
	CFrameWnd::OnDestroy();
}

// Рамка вокруг рабочей области видна, только пока окно песни не развёрнуто
BOOL CMDIChildWnd::UpdateClientEdge(LPRECT rect)
{
	CMDIFrameWnd *frame = GetMDIFrame();
	CMDIChildWnd *active = frame->MDIGetActive();
	if(active != nullptr && active != this)
		return FALSE;
	const HWND client = frame->m_hWndMDIClient;
	const LONG_PTR style = ::GetWindowLongPtr(client, GWL_EXSTYLE);
	const bool flat = active != nullptr && !(GetExStyle() & WS_EX_CLIENTEDGE) && (GetStyle() & WS_MAXIMIZE);
	const LONG_PTR wanted = flat ? (style & ~static_cast<LONG_PTR>(WS_EX_CLIENTEDGE)) : (style | WS_EX_CLIENTEDGE);
	if(wanted == style)
		return FALSE;
	::RedrawWindow(client, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
	::SetWindowLongPtr(client, GWL_EXSTYLE, wanted);
	::SetWindowPos(client, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOCOPYBITS);
	if(rect != nullptr)
		::GetClientRect(client, rect);
	return TRUE;
}

LRESULT CMDIChildWnd::OnWindowPosChanging(WPARAM, LPARAM lParam)
{
	auto *pos = reinterpret_cast<WINDOWPOS *>(lParam);
	CRect rect;
	if(!(pos->flags & SWP_NOSIZE) && UpdateClientEdge(rect) && (GetStyle() & WS_MAXIMIZE))
	{
		::AdjustWindowRectEx(rect, GetStyle(), FALSE, GetExStyle());
		pos->x = rect.left;
		pos->y = rect.top;
		pos->cx = rect.Width();
		pos->cy = rect.Height();
	}
	return Default();
}

LRESULT CMDIChildWnd::OnMouseActivate(WPARAM, LPARAM)
{
	const LRESULT result = Default();
	if(result != MA_NOACTIVATE && result != MA_NOACTIVATEANDEAT && GetMDIFrame()->MDIGetActive() != this)
		MDIActivate();
	return result;
}

BOOL CMDIChildWnd::OnToolTipText(UINT id, NMHDR *header, LRESULT *result)
{
	// Подсказки из глубины достаются главному окну
	return GetCurrentMessage()->hwnd == m_hWnd ? CFrameWnd::OnToolTipText(id, header, result) : FALSE;
}

void CMDIChildWnd::ActivateFrame(int cmdShow)
{
	const bool wasVisible = (GetStyle() & WS_VISIBLE) != 0;
	CMDIFrameWnd *frame = GetMDIFrame();
	const HWND client = frame->m_hWndMDIClient;
	if(cmdShow == -1)
	{
		// Новое окно открывается развёрнутым, если развёрнуто предыдущее
		BOOL maximized = FALSE;
		frame->MDIGetActive(&maximized);
		const DWORD style = GetStyle();
		if(maximized || (style & WS_MAXIMIZE))
			cmdShow = SW_SHOWMAXIMIZED;
		else if(style & WS_MINIMIZE)
			cmdShow = SW_SHOWMINIMIZED;
	}
	CFrameWnd::ActivateFrame(cmdShow);
	::SendMessage(client, WM_MDIREFRESHMENU, 0, 0);

	const bool visible = (GetStyle() & WS_VISIBLE) != 0;
	if(visible == wasVisible)
		return;
	const auto active = [client]() { return reinterpret_cast<HWND>(::SendMessage(client, WM_MDIGETACTIVE, 0, 0)); };
	if(!visible)
	{
		// Последнее окно Windows не умеет сделать неактивным, поэтому помечаем это сами
		if(active() != m_hWnd)
			return;
		frame->MDINext();
		if(active() == m_hWnd)
		{
			::SendMessage(m_hWnd, WM_MDIACTIVATE, reinterpret_cast<WPARAM>(m_hWnd), 0);
			m_bPseudoInactive = TRUE;
		}
	} else if(m_bPseudoInactive)
	{
		::SendMessage(m_hWnd, WM_MDIACTIVATE, 0, reinterpret_cast<LPARAM>(m_hWnd));
	}
}

void CMDIChildWnd::OnMDIActivate(BOOL activate, CWnd *activateWnd, CWnd *)
{
	m_bPseudoInactive = FALSE;
	UpdateClientEdge();
	CView *view = GetActiveView();
	if(!activate && view != nullptr)
		view->OnActivateView(FALSE, view, view);
	OnUpdateFrameTitle(activate || activateWnd != nullptr);
	if(activate && view != nullptr && GetMDIFrame() == GetActiveWindow())
		view->OnActivateView(TRUE, view, view);
	OnUpdateFrameMenu(activate, activateWnd, nullptr);
	GetMDIFrame()->DrawMenuBar();
}

void CMDIChildWnd::OnUpdateFrameMenu(BOOL activate, CWnd *activateWnd, HMENU menu)
{
	CMDIFrameWnd *frame = GetMDIFrame();
	if(menu == nullptr)
		menu = m_hMenuShared;
	if(menu != nullptr && activate)
		::SendMessage(frame->m_hWndMDIClient, WM_MDISETMENU, reinterpret_cast<WPARAM>(menu), reinterpret_cast<LPARAM>(frame->GetWindowMenuPopup(menu)));
	else if(menu != nullptr && activateWnd == nullptr)
		::SendMessage(frame->m_hWndMDIClient, WM_MDISETMENU, reinterpret_cast<WPARAM>(frame->m_hMenuDefault), 0);
	else
		::SendMessage(frame->m_hWndMDIClient, WM_MDIREFRESHMENU, 0, 0);
}

void CMDIChildWnd::OnUpdateFrameTitle(BOOL addToTitle)
{
	GetMDIFrame()->OnUpdateFrameTitle(addToTitle);
	if(!addToTitle || !(GetStyle() & FWS_ADDTOTITLE))
		return;
	CDocument *doc = GetActiveDocument();
	CString text = doc ? doc->GetTitle() : m_strTitle;
	if(m_nWindow > 0)
		text.AppendFormat(_T(":%d"), m_nWindow);
	AfxSetWindowText(m_hWnd, text);
}
