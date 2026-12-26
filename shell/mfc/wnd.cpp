/*
 * wnd.cpp
 * -------
 * Purpose: CWnd of the MFC replacement: creation, messages, command routing, tooltips, modal loop.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"
#include "../accessible.h"

using shell::Permanent;
using shell::State;

IMPLEMENT_DYNCREATE(CWnd, CCmdTarget)

const CWnd CWnd::wndTop(HWND_TOP);
const CWnd CWnd::wndBottom(HWND_BOTTOM);
const CWnd CWnd::wndTopMost(HWND_TOPMOST);
const CWnd CWnd::wndNoTopMost(HWND_NOTOPMOST);

namespace shell
{

CWnd *Permanent(HWND wnd)
{
	auto &map = State().windows;
	const auto it = map.find(wnd);
	return it != map.end() ? it->second : nullptr;
}

bool IsClass(HWND wnd, LPCTSTR name)
{
	TCHAR actual[64] = {};
	return ::GetClassName(wnd, actual, static_cast<int>(std::size(actual))) && !lstrcmpi(actual, name);
}

int ControlID(HWND wnd)
{
	// Номер -1 и ноль встречаются у подписей и окон без номера
	return ::GetDlgCtrlID(wnd);
}

/////////////////////////////////////////////////////////////////////////////
// Создание: объект должен получить своё окно раньше первого сообщения

static LRESULT CALLBACK CreateHook(int code, WPARAM wParam, LPARAM lParam)
{
	ThreadState &state = State();
	if(code == HCBT_CREATEWND && state.creating != nullptr)
	{
		CWnd *wnd = std::exchange(state.creating, nullptr);
		HWND handle = reinterpret_cast<HWND>(wParam);
		wnd->Attach(handle);
		wnd->PreSubclassWindow();
		const WNDPROC old = reinterpret_cast<WNDPROC>(::SetWindowLongPtr(handle, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&AfxWndProc)));
		if(old != &AfxWndProc)
			wnd->m_pfnSuper = old;
	}
	return ::CallNextHookEx(state.createHook, code, wParam, lParam);
}

void HookCreate(CWnd *wnd)
{
	ThreadState &state = State();
	state.creating = wnd;
	if(state.createHook == nullptr)
		state.createHook = ::SetWindowsHookEx(WH_CBT, CreateHook, nullptr, ::GetCurrentThreadId());
}

bool UnhookCreate()
{
	ThreadState &state = State();
	if(state.createHook != nullptr)
	{
		::UnhookWindowsHookEx(state.createHook);
		state.createHook = nullptr;
	}
	return std::exchange(state.creating, nullptr) == nullptr;
}

HWND NativeWindow(HWND wnd)
{
#ifdef OPENFMT_QT
	return QS_NativeWindow(wnd);
#else
	return wnd;
#endif
}

HWND SafeOwner(HWND parent, HWND *disabledTop)
{
	HWND wnd = parent ? parent : AfxGetMainWnd()->GetSafeHwnd();
	// Дочернее окно не может владеть всплывающим
	while(wnd != nullptr && (::GetWindowLongPtr(wnd, GWL_STYLE) & WS_CHILD))
		wnd = ::GetParent(wnd);
	HWND top = wnd;
	for(HWND next = wnd; next != nullptr; next = ::GetParent(next))
		top = next;
	if(parent == nullptr && wnd != nullptr)
		wnd = ::GetLastActivePopup(wnd);
	if(disabledTop != nullptr)
	{
		*disabledTop = nullptr;
		if(top != nullptr && top != wnd && ::IsWindowEnabled(top))
		{
			*disabledTop = top;
			::EnableWindow(top, FALSE);
		}
	}
	return wnd;
}

}  // namespace shell

CWnd::~CWnd()
{
	if(m_hWnd != nullptr && !m_temporary)
		DestroyWindow();
}

CWnd *PASCAL CWnd::FromHandle(HWND hWnd)
{
	if(hWnd == nullptr)
		return nullptr;
	if(CWnd *wnd = Permanent(hWnd))
		return wnd;
	CWnd *&wnd = State().tempWindows[hWnd];
	if(wnd == nullptr)
	{
		wnd = new CWnd;
		wnd->m_hWnd = hWnd;
		wnd->m_temporary = true;
	}
	return wnd;
}

CWnd *PASCAL CWnd::FromHandlePermanent(HWND hWnd) { return Permanent(hWnd); }

BOOL CWnd::Attach(HWND hWnd)
{
	if(hWnd == nullptr)
		return FALSE;
	auto &state = State();
	state.windows[hWnd] = this;
	if(const auto it = state.tempWindows.find(hWnd); it != state.tempWindows.end())
	{
		// Кто-то ещё может держать временную обёртку до простоя, поэтому она остаётся жить, но больше не находится
		it->second->m_hWnd = hWnd;
	}
	m_hWnd = hWnd;
	return TRUE;
}

HWND CWnd::Detach()
{
	HWND wnd = std::exchange(m_hWnd, nullptr);
	if(wnd != nullptr)
	{
		auto &map = State().windows;
		if(const auto it = map.find(wnd); it != map.end() && it->second == this)
			map.erase(it);
	}
	return wnd;
}

BOOL CWnd::SubclassWindow(HWND hWnd)
{
	if(!Attach(hWnd))
		return FALSE;
	PreSubclassWindow();
	const WNDPROC old = reinterpret_cast<WNDPROC>(::SetWindowLongPtr(hWnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&AfxWndProc)));
	if(old != &AfxWndProc)
		m_pfnSuper = old;
	return TRUE;
}

HWND CWnd::UnsubclassWindow()
{
	if(m_pfnSuper != nullptr)
		::SetWindowLongPtr(m_hWnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(std::exchange(m_pfnSuper, nullptr)));
	return Detach();
}

/////////////////////////////////////////////////////////////////////////////
// Creation

BOOL CWnd::PreCreateWindow(CREATESTRUCT &cs)
{
	if(cs.lpszClass == nullptr)
		cs.lpszClass = AfxRegisterWndClass(CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_ARROW));
	return TRUE;
}

BOOL CWnd::CreateEx(DWORD exStyle, LPCTSTR className, LPCTSTR windowName, DWORD style, int x, int y, int width, int height, HWND parent, HMENU idOrMenu, LPVOID param)
{
	CREATESTRUCT cs{};
	cs.dwExStyle = exStyle;
	cs.lpszClass = className;
	cs.lpszName = windowName;
	cs.style = style;
	cs.x = x;
	cs.y = y;
	cs.cx = width;
	cs.cy = height;
	cs.hwndParent = parent;
	cs.hMenu = idOrMenu;
	cs.hInstance = AfxGetInstanceHandle();
	cs.lpCreateParams = param;
	if(!PreCreateWindow(cs))
	{
		PostNcDestroy();
		return FALSE;
	}
	shell::HookCreate(this);
	const HWND wnd = ::CreateWindowEx(cs.dwExStyle, cs.lpszClass, cs.lpszName, cs.style, cs.x, cs.y, cs.cx, cs.cy, cs.hwndParent, cs.hMenu, cs.hInstance, cs.lpCreateParams);
	if(!shell::UnhookCreate())
		PostNcDestroy();  // до HCBT_CREATEWND дело не дошло, WM_NCDESTROY не будет
	return wnd != nullptr;
}

BOOL CWnd::CreateEx(DWORD exStyle, LPCTSTR className, LPCTSTR windowName, DWORD style, const RECT &rect, CWnd *parent, UINT id, LPVOID param)
{
	return CreateEx(exStyle, className, windowName, style, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, parent->GetSafeHwnd(), reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), param);
}

BOOL CWnd::Create(LPCTSTR className, LPCTSTR windowName, DWORD style, const RECT &rect, CWnd *parent, UINT id, CCreateContext *context)
{
	return CreateEx(0, className, windowName, style | WS_CHILD, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, parent->GetSafeHwnd(), reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), context);
}

BOOL CWnd::DestroyWindow()
{
	if(m_hWnd == nullptr)
		return FALSE;
	const bool permanent = Permanent(m_hWnd) == this;
	const BOOL result = ::DestroyWindow(m_hWnd);
	// Объекта с собственным окном после этого уже может не быть (PostNcDestroy)
	if(!permanent)
		Detach();
	return result;
}

void CWnd::CalcWindowRect(LPRECT rect, UINT adjustType)
{
	DWORD exStyle = GetExStyle();
	if(adjustType == 0)
		exStyle &= ~WS_EX_CLIENTEDGE;
	::AdjustWindowRectEx(rect, GetStyle(), FALSE, exStyle);
}

/////////////////////////////////////////////////////////////////////////////
// Messages

WNDPROC AFXAPI AfxGetAfxWndProc() { return &AfxWndProc; }

LRESULT CALLBACK AfxWndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if(message == WM_QUERYAFXWNDPROC)
		return 1;
	CWnd *wnd = Permanent(hWnd);
	if(wnd == nullptr)
		return ::DefWindowProc(hWnd, message, wParam, lParam);
	return AfxCallWndProc(wnd, hWnd, message, wParam, lParam);
}

namespace
{

// Диалог, которому в ресурсе не указали место и который не сдвинули в OnInitDialog, встаёт по центру владельца.
// Немодальных окон это не касается: у них владелец остаётся доступен.
struct DialogCentering
{
	explicit DialogCentering(CWnd *wnd) : wnd(wnd), handle(wnd->m_hWnd), style(wnd->GetStyle()) { wnd->GetWindowRect(rect); }

	void Finish()
	{
		if((style & WS_VISIBLE) || !::IsWindow(handle) || Permanent(handle) != wnd)
			return;
		if(wnd->GetStyle() & (WS_VISIBLE | WS_CHILD))
			return;
		CRect now;
		wnd->GetWindowRect(now);
		if(now.TopLeft() != rect.TopLeft())
			return;
		HWND owner = ::GetWindow(handle, GW_OWNER);
		if(owner != nullptr && ::IsWindowEnabled(owner))
			return;
		if(CDialog *dialog = dynamic_cast<CDialog *>(wnd); dialog != nullptr && !dialog->ShellAutoCenter())
			return;
		wnd->CenterWindow();
	}

	CWnd *wnd;
	HWND handle;
	DWORD style;
	CRect rect;
};

}  // namespace

LRESULT AFXAPI AfxCallWndProc(CWnd *wnd, HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	auto &state = State();
	const MSG outer = state.lastSent;
	state.lastSent.hwnd = hWnd;
	state.lastSent.message = message;
	state.lastSent.wParam = wParam;
	state.lastSent.lParam = lParam;
	LRESULT result = 0;
	try
	{
		if(message == WM_INITDIALOG)
		{
			DialogCentering centering(wnd);
			result = wnd->WindowProc(message, wParam, lParam);
			centering.Finish();
		} else
		{
			result = wnd->WindowProc(message, wParam, lParam);
		}
	} catch(CException *e)
	{
		MSG failed = state.lastSent;
		if(CWinThread *thread = AfxGetThread())
			result = thread->ProcessWndProcException(e, &failed);
		e->Delete();
	}
	state.lastSent = outer;
	return result;
}

LRESULT CWnd::WindowProc(UINT message, WPARAM wParam, LPARAM lParam)
{
	LRESULT result = 0;
	if(!OnWndMsg(message, wParam, lParam, &result))
		result = DefWindowProc(message, wParam, lParam);
	return result;
}

LRESULT CWnd::DefWindowProc(UINT message, WPARAM wParam, LPARAM lParam)
{
	if(m_pfnSuper != nullptr)
		return ::CallWindowProc(m_pfnSuper, m_hWnd, message, wParam, lParam);
	return ::DefWindowProc(m_hWnd, message, wParam, lParam);
}

LRESULT CWnd::Default()
{
	const MSG &msg = State().lastSent;
	return DefWindowProc(msg.message, msg.wParam, msg.lParam);
}

const MSG *PASCAL CWnd::GetCurrentMessage()
{
	auto &state = State();
	state.lastSent.time = state.current.time;
	state.lastSent.pt = state.current.pt;
	return &state.lastSent;
}

namespace
{

// Поиск обработчика обычного сообщения идёт по всей цепочке классов, а сообщений много: результат запоминается.
const AFX_MSGMAP_ENTRY *FindHandler(const AFX_MSGMAP *map, UINT message)
{
	struct Cached
	{
		const AFX_MSGMAP *map;
		UINT message;
		const AFX_MSGMAP_ENTRY *entry;
	};
	constexpr size_t CacheSize = 2048;
	thread_local Cached *cache = new Cached[CacheSize]();
	Cached &slot = cache[((reinterpret_cast<UINT_PTR>(map) >> 4) * 31 + message) % CacheSize];
	if(slot.map == map && slot.message == message)
		return slot.entry;
	const AFX_MSGMAP_ENTRY *entry = nullptr;
	for(const AFX_MSGMAP *m = map; m != nullptr && entry == nullptr; m = m->pfnGetBaseMap ? (*m->pfnGetBaseMap)() : nullptr)
		entry = AfxFindMessageEntry(m->lpEntries, message, 0, 0);
	slot = {map, message, entry};
	return entry;
}

// Щелчок по главному окну под модальным диалогом поднимает этот диалог.
bool RaiseModalPopup(CWnd *wnd, UINT hitTest, UINT message)
{
	if(static_cast<short>(hitTest) != HTERROR || (message != WM_LBUTTONDOWN && message != WM_MBUTTONDOWN && message != WM_RBUTTONDOWN))
		return false;
	HWND top = wnd->GetTopLevelParent()->GetSafeHwnd();
	HWND popup = top ? ::GetLastActivePopup(top) : nullptr;
	if(popup == nullptr || popup == ::GetForegroundWindow() || !::IsWindowEnabled(popup))
		return false;
	::SetForegroundWindow(popup);
	return true;
}

// Активность перешла между окнами верхнего уровня: их владелец узнаёт об этом отдельным сообщением
void NotifyTopLevel(CWnd *wnd, WPARAM state, HWND other)
{
	if(wnd->GetStyle() & WS_CHILD)
		return;
	CWnd *top = wnd->GetTopLevelParent();
	if(top == nullptr || (::IsWindow(other) && CWnd::FromHandle(other)->GetTopLevelParent() == top))
		return;
	if(LOWORD(state) == WA_INACTIVE)
		CWnd::CancelToolTips(TRUE);
	HWND windows[2] = {wnd->m_hWnd, other};
	top->SendMessage(WM_ACTIVATETOPLEVEL, state, reinterpret_cast<LPARAM>(windows));
}

}  // namespace

BOOL CWnd::OnWndMsg(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result)
{
	LRESULT dummy = 0;
	if(result == nullptr)
		result = &dummy;

	switch(message)
	{
	case WM_COMMAND:
		if(!OnCommand(wParam, lParam))
			return FALSE;
		*result = 1;
		return TRUE;
	case WM_NOTIFY:
		if(reinterpret_cast<NMHDR *>(lParam)->hwndFrom == nullptr)
			return FALSE;
		return OnNotify(wParam, lParam, result);
	case WM_GETOBJECT:
		if(lParam == OBJID_OPENFMT_TEXT && wParam != 0)
		{
			auto &text = *reinterpret_cast<AccessibleText *>(wParam);
			VARIANT self{};
			self.vt = VT_I4;
			self.lVal = CHILDID_SELF;
			get_accName(self, &text.name);
			get_accValue(self, &text.value);
			get_accDescription(self, &text.description);
			*result = TRUE;
			return TRUE;
		}
		break;
	case WM_ACTIVATE:
		NotifyTopLevel(this, wParam, reinterpret_cast<HWND>(lParam));
		break;
	case WM_SIZE:
		ResizeDynamicLayout();
		break;
	case WM_SETCURSOR:
		if(RaiseModalPopup(this, LOWORD(lParam), HIWORD(lParam)))
		{
			*result = 1;
			return TRUE;
		}
		break;
	case WM_CTLCOLORMSGBOX: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: case WM_CTLCOLORBTN: case WM_CTLCOLORDLG: case WM_CTLCOLORSCROLLBAR: case WM_CTLCOLORSTATIC:
	{
		shell::CtlColorInfo info{reinterpret_cast<HDC>(wParam), reinterpret_cast<HWND>(lParam), message - WM_CTLCOLORMSGBOX};
		LRESULT brush = 0;
		if(!OnWndMsg(WM_CTLCOLOR, 0, reinterpret_cast<LPARAM>(&info), &brush) || brush == 0)
			return FALSE;
		*result = brush;
		return TRUE;
	}
	}

	const AFX_MSGMAP_ENTRY *entry = FindHandler(GetMessageMap(), message);
	if(entry == nullptr)
		return FALSE;
	AFX_MSGARGS args;
	args.target = this;
	args.wParam = wParam;
	args.lParam = lParam;
	const BOOL handled = entry->dispatch(entry->pfn, args);  // объекта после этого может не быть
	if(handled)
		*result = args.result;
	return handled;
}

BOOL shell::msg::MDIActivate(AFX_PMSG h, AFX_MSGARGS &a)
{
	CWnd *target = Target(a);
	(target->*As<void (CWnd::*)(BOOL, CWnd *, CWnd *)>(h))(target->m_hWnd == reinterpret_cast<HWND>(a.lParam), Wnd(a.lParam), Wnd(a.wParam));
	return TRUE;
}

BOOL shell::msg::CtlColor(AFX_PMSG h, AFX_MSGARGS &a)
{
	const auto *info = reinterpret_cast<const shell::CtlColorInfo *>(a.lParam);
	a.result = reinterpret_cast<LRESULT>((Target(a)->*As<HBRUSH (CWnd::*)(CDC *, CWnd *, UINT)>(h))(CDC::FromHandle(info->dc), CWnd::FromHandle(info->wnd), info->type));
	return TRUE;
}

BOOL shell::msg::CtlColorReflect(AFX_PMSG h, AFX_MSGARGS &a)
{
	const auto *info = reinterpret_cast<const shell::CtlColorInfo *>(a.lParam);
	a.result = reinterpret_cast<LRESULT>((Target(a)->*As<HBRUSH (CWnd::*)(CDC *, UINT)>(h))(CDC::FromHandle(info->dc), info->type));
	return a.result != 0;
}

/////////////////////////////////////////////////////////////////////////////
// Commands and notifications

namespace
{

// Проверка, доступна ли команда, прежде чем её выполнить
class TestCmdUI : public CCmdUI
{
public:
	void Enable(BOOL on) override { enabled = on; m_bEnableChanged = TRUE; }
	void SetCheck(int) override {}
	void SetRadio(BOOL) override {}
	void SetText(LPCTSTR) override {}
	BOOL enabled = TRUE;
};

}  // namespace

BOOL CWnd::OnCommand(WPARAM wParam, LPARAM lParam)
{
	const UINT id = LOWORD(wParam);
	const HWND ctrl = reinterpret_cast<HWND>(lParam);
	int code = HIWORD(wParam);
	if(ctrl == nullptr)
	{
		// Меню или сочетание клавиш
		if(id == 0)
			return FALSE;
		TestCmdUI test;
		test.m_nID = id;
		OnCmdMsg(id, static_cast<int>(CN_UPDATE_COMMAND_UI), &test, nullptr);
		if(!test.enabled)
			return TRUE;
		code = CN_COMMAND;
	} else
	{
		if(State().lockoutNotify == m_hWnd)
			return TRUE;
		if(ReflectLastMsg(ctrl))
			return TRUE;
		if(id == 0)
			return FALSE;
	}
	return OnCmdMsg(id, code, nullptr, nullptr);
}

BOOL CWnd::OnNotify(WPARAM, LPARAM lParam, LRESULT *result)
{
	NMHDR *header = reinterpret_cast<NMHDR *>(lParam);
	const HWND ctrl = header->hwndFrom;
	const UINT id = static_cast<UINT>(shell::ControlID(ctrl));
	const int code = static_cast<int>(header->code);
	if(State().lockoutNotify == m_hWnd)
		return TRUE;
	if(ReflectLastMsg(ctrl, result))
		return TRUE;
	AFX_NOTIFY notify{result, header};
	return OnCmdMsg(id, MAKELONG(code, WM_NOTIFY), &notify, nullptr);
}

BOOL CWnd::ReflectLastMsg(HWND child, LRESULT *result)
{
	CWnd *wnd = Permanent(child);
	if(wnd == nullptr)
		return FALSE;
	LRESULT dummy = 0;
	const MSG msg = State().lastSent;
	return wnd->OnChildNotify(msg.message, msg.wParam, msg.lParam, result ? result : &dummy);
}

BOOL CWnd::OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result) { return ReflectChildNotify(message, wParam, lParam, result); }

BOOL CWnd::ReflectChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result)
{
	switch(message)
	{
	case WM_HSCROLL: case WM_VSCROLL: case WM_PARENTNOTIFY: case WM_DRAWITEM: case WM_MEASUREITEM: case WM_DELETEITEM: case WM_VKEYTOITEM: case WM_CHARTOITEM: case WM_COMPAREITEM:
		return CWnd::OnWndMsg(WM_REFLECT_BASE + message, wParam, lParam, result);
	case WM_COMMAND:
		if(!CWnd::OnCmdMsg(0, MAKELONG(HIWORD(wParam), WM_REFLECT_BASE + WM_COMMAND), nullptr, nullptr))
			return FALSE;
		*result = 1;
		return TRUE;
	case WM_NOTIFY:
	{
		NMHDR *header = reinterpret_cast<NMHDR *>(lParam);
		AFX_NOTIFY notify{result, header};
		return CWnd::OnCmdMsg(0, MAKELONG(static_cast<int>(header->code), WM_REFLECT_BASE + WM_NOTIFY), &notify, nullptr);
	}
	default:
		if(message >= WM_CTLCOLORMSGBOX && message <= WM_CTLCOLORSTATIC)
		{
			shell::CtlColorInfo info{reinterpret_cast<HDC>(wParam), reinterpret_cast<HWND>(lParam), message - WM_CTLCOLORMSGBOX};
			return CWnd::OnWndMsg(WM_REFLECT_BASE + WM_CTLCOLOR, 0, reinterpret_cast<LPARAM>(&info), result) && *result != 0;
		}
		return FALSE;
	}
}

/////////////////////////////////////////////////////////////////////////////
// Handlers of CWnd itself

BEGIN_MESSAGE_MAP(CWnd, CCmdTarget)
	ON_WM_NCDESTROY()
	ON_WM_DRAWITEM()
	ON_WM_MEASUREITEM()
	ON_WM_CTLCOLOR()
	ON_WM_HSCROLL()
	ON_WM_VSCROLL()
	ON_MESSAGE(WM_SYSCOLORCHANGE, &CWnd::OnSysColorChangeMsg)
END_MESSAGE_MAP()

void CWnd::OnNcDestroy()
{
	auto &state = State();
	if(CWinThread *thread = AfxGetThread())
	{
		if(thread->m_pMainWnd == this)
		{
			AfxPostQuitMessage(0);
			thread->m_pMainWnd = nullptr;
		}
		if(thread->m_pActiveWnd == this)
			thread->m_pActiveWnd = nullptr;
	}
	if(state.module.m_pLastHit == this)
	{
		state.module.m_pLastHit = nullptr;
		state.module.m_nLastHit = -1;
	}
	if((m_nFlags & WF_TOOLTIPS) && state.module.m_pToolTip->GetSafeHwnd() != nullptr)
	{
		TOOLINFO info{};
		info.cbSize = TTTOOLINFO_V1_SIZE;
		info.uFlags = TTF_IDISHWND;
		info.hwnd = m_hWnd;
		info.uId = reinterpret_cast<UINT_PTR>(m_hWnd);
		state.module.m_pToolTip->SendMessage(TTM_DELTOOL, 0, reinterpret_cast<LPARAM>(&info));
	}

	Default();
	if(m_hWnd != nullptr && ::IsWindow(m_hWnd) && m_pfnSuper != nullptr && reinterpret_cast<WNDPROC>(::GetWindowLongPtr(m_hWnd, GWLP_WNDPROC)) == &AfxWndProc)
		::SetWindowLongPtr(m_hWnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_pfnSuper));
	m_pfnSuper = nullptr;
	Detach();
	PostNcDestroy();
}

HBRUSH CWnd::OnCtlColor(CDC *, CWnd *wnd, UINT)
{
	LRESULT result = 0;
	if(wnd != nullptr && ReflectLastMsg(wnd->m_hWnd, &result))
		return reinterpret_cast<HBRUSH>(result);
	return reinterpret_cast<HBRUSH>(Default());
}

void CWnd::OnDrawItem(int, LPDRAWITEMSTRUCT dis)
{
	if(dis->CtlType != ODT_MENU && ReflectLastMsg(dis->hwndItem))
		return;
	Default();
}

void CWnd::OnMeasureItem(int, LPMEASUREITEMSTRUCT mis)
{
	if(mis->CtlType != ODT_MENU)
	{
		CWnd *child = GetDescendantWindow(static_cast<int>(mis->CtlID), TRUE);
		if(child != nullptr && ReflectLastMsg(child->m_hWnd))
			return;
	}
	Default();
}

void CWnd::OnHScroll(UINT, UINT, CScrollBar *bar)
{
	if(bar == nullptr || !ReflectLastMsg(bar->m_hWnd))
		Default();
}

void CWnd::OnVScroll(UINT, UINT, CScrollBar *bar)
{
	if(bar == nullptr || !ReflectLastMsg(bar->m_hWnd))
		Default();
}

LRESULT CWnd::OnSysColorChangeMsg(WPARAM, LPARAM)
{
	// Windows сообщает о смене цветов только окнам верхнего уровня, элементам говорят они сами
	if(!(GetStyle() & WS_CHILD))
		SendMessageToDescendants(WM_SYSCOLORCHANGE);
	return Default();
}

/////////////////////////////////////////////////////////////////////////////
// Translation of queued messages

BOOL CWnd::PreTranslateMessage(MSG *msg)
{
	if(State().module.m_pToolTip != nullptr)
		FilterToolTipMessage(msg);
	return FALSE;
}

BOOL PASCAL CWnd::WalkPreTranslateTree(HWND stop, MSG *msg)
{
	for(HWND wnd = msg->hwnd; wnd != nullptr; wnd = ::GetParent(wnd))
	{
		CWnd *object = Permanent(wnd);
		if(object != nullptr && object->PreTranslateMessage(msg))
			return TRUE;
		if(wnd == stop)
			break;
	}
	return FALSE;
}

BOOL CWnd::PreTranslateInput(LPMSG msg)
{
	const bool key = msg->message >= WM_KEYFIRST && msg->message <= WM_KEYLAST;
	const bool mouse = msg->message >= WM_MOUSEFIRST && msg->message <= WM_MOUSELAST;
	return (key || mouse) ? ::IsDialogMessage(m_hWnd, msg) : FALSE;
}

int CWnd::MessageBox(LPCTSTR text, LPCTSTR caption, UINT type) { return ::MessageBox(m_hWnd, text, caption ? caption : AfxGetAppName(), type); }

void PASCAL CWnd::SendMessageToDescendants(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam, BOOL deep, BOOL onlyPermanent)
{
	for(HWND child = ::GetTopWindow(wnd); child != nullptr;)
	{
		const HWND next = ::GetWindow(child, GW_HWNDNEXT);
		if(!onlyPermanent)
			::SendMessage(child, message, wParam, lParam);
		else if(CWnd *object = Permanent(child))
			AfxCallWndProc(object, child, message, wParam, lParam);
		if(deep && ::GetTopWindow(child) != nullptr)
			SendMessageToDescendants(child, message, wParam, lParam, deep, onlyPermanent);
		child = next;
	}
}

/////////////////////////////////////////////////////////////////////////////
// Window tree

CWnd *CWnd::GetDescendantWindow(int id, BOOL onlyPermanent) const
{
	if(HWND child = ::GetDlgItem(m_hWnd, id))
	{
		if(::GetTopWindow(child) != nullptr)
		{
			if(CWnd *deeper = FromHandle(child)->GetDescendantWindow(id, onlyPermanent))
				return deeper;
		}
		if(!onlyPermanent)
			return FromHandle(child);
		if(CWnd *wnd = Permanent(child))
			return wnd;
	}
	for(HWND child = ::GetTopWindow(m_hWnd); child != nullptr; child = ::GetWindow(child, GW_HWNDNEXT))
	{
		if(CWnd *wnd = FromHandle(child)->GetDescendantWindow(id, onlyPermanent))
			return wnd;
	}
	return nullptr;
}

CWnd *CWnd::GetParentOwner() const
{
	if(GetSafeHwnd() == nullptr)
		return nullptr;
	return FromHandle((GetStyle() & WS_CHILD) ? ::GetParent(m_hWnd) : ::GetWindow(m_hWnd, GW_OWNER));
}

CFrameWnd *CWnd::GetParentFrame() const
{
	if(GetSafeHwnd() == nullptr)
		return nullptr;
	for(CWnd *wnd = GetParentOwner(); wnd != nullptr; wnd = wnd->GetParentOwner())
	{
		if(wnd->IsFrameWnd())
			return static_cast<CFrameWnd *>(wnd);
	}
	return nullptr;
}

CWnd *CWnd::GetTopLevelParent() const
{
	if(GetSafeHwnd() == nullptr)
		return nullptr;
	HWND wnd = m_hWnd;
	for(;;)
	{
		const HWND parent = (::GetWindowLongPtr(wnd, GWL_STYLE) & WS_CHILD) ? ::GetParent(wnd) : ::GetWindow(wnd, GW_OWNER);
		if(parent == nullptr)
			return FromHandle(wnd);
		wnd = parent;
	}
}

CFrameWnd *CWnd::GetTopLevelFrame() const
{
	if(GetSafeHwnd() == nullptr)
		return nullptr;
	CFrameWnd *frame = IsFrameWnd() ? static_cast<CFrameWnd *>(const_cast<CWnd *>(this)) : GetParentFrame();
	while(frame != nullptr)
	{
		CFrameWnd *next = frame->GetParentFrame();
		if(next == nullptr)
			break;
		frame = next;
	}
	return frame;
}

/////////////////////////////////////////////////////////////////////////////
// Small helpers

BOOL PASCAL CWnd::ModifyStyle(HWND wnd, int offset, DWORD remove, DWORD add, UINT flags)
{
	const DWORD style = static_cast<DWORD>(::GetWindowLongPtr(wnd, offset));
	const DWORD changed = (style & ~remove) | add;
	if(style == changed)
		return FALSE;
	::SetWindowLongPtr(wnd, offset, changed);
	if(flags != 0)
		::SetWindowPos(wnd, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | flags);
	return TRUE;
}

void CWnd::GetWindowText(CString &text) const
{
	const int length = ::GetWindowTextLength(m_hWnd);
	::GetWindowText(m_hWnd, text.GetBufferSetLength(length), length + 1);
	text.ReleaseBuffer();
}

int CWnd::GetDlgItemText(int id, CString &text) const
{
	text.Empty();
	if(HWND ctrl = ::GetDlgItem(m_hWnd, id))
		FromHandle(ctrl)->GetWindowText(text);
	return text.GetLength();
}

int CWnd::GetCheckedRadioButton(int first, int last) const
{
	for(int id = first; id <= last; id++)
	{
		if(IsDlgButtonChecked(id))
			return id;
	}
	return 0;
}

void CWnd::CenterWindow(CWnd *alternate)
{
	const DWORD style = GetStyle();
	const bool child = (style & WS_CHILD) != 0;
	HWND center = alternate->GetSafeHwnd();
	if(alternate == nullptr)
		center = child ? ::GetParent(m_hWnd) : ::GetWindow(m_hWnd, GW_OWNER);

	CRect window, area, around;
	GetWindowRect(window);
	if(child)
	{
		HWND parent = ::GetParent(m_hWnd);
		::GetClientRect(parent, area);
		::GetClientRect(center, around);
		::MapWindowPoints(center, parent, reinterpret_cast<POINT *>(&around), 2);
	} else
	{
		if(center != nullptr)
		{
			const DWORD other = static_cast<DWORD>(::GetWindowLongPtr(center, GWL_STYLE));
			if(!(other & WS_VISIBLE) || (other & WS_MINIMIZE))
				center = nullptr;
		}
		MONITORINFO info{};
		info.cbSize = sizeof(info);
		::GetMonitorInfo(center ? ::MonitorFromWindow(center, MONITOR_DEFAULTTONEAREST) : ::MonitorFromWindow(AfxGetMainWnd()->GetSafeHwnd(), MONITOR_DEFAULTTOPRIMARY), &info);
		area = info.rcWork;
		around = area;
		if(center != nullptr)
			::GetWindowRect(center, around);
	}
	int x = (around.left + around.right) / 2 - window.Width() / 2;
	int y = (around.top + around.bottom) / 2 - window.Height() / 2;
	x = std::max<int>(std::min<int>(x, area.right - window.Width()), area.left);
	y = std::max<int>(std::min<int>(y, area.bottom - window.Height()), area.top);
	::SetWindowPos(m_hWnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void CWnd::HtmlHelp(DWORD_PTR data, UINT command)
{
	CWinApp *app = AfxGetApp();
	if(app->m_pszHelpFilePath)
		::HtmlHelp(GetTopLevelParent()->GetSafeHwnd(), app->m_pszHelpFilePath, command, data);
}

/////////////////////////////////////////////////////////////////////////////
// Scroll bars

int CWnd::GetScrollPos(int bar) const
{
	if(CScrollBar *ctrl = GetScrollBarCtrl(bar))
		return ctrl->GetScrollPos();
	return ::GetScrollPos(m_hWnd, bar);
}

void CWnd::GetScrollRange(int bar, LPINT minPos, LPINT maxPos) const
{
	if(CScrollBar *ctrl = GetScrollBarCtrl(bar))
		ctrl->GetScrollRange(minPos, maxPos);
	else
		::GetScrollRange(m_hWnd, bar, minPos, maxPos);
}

int CWnd::GetScrollLimit(int bar)
{
	int low = 0, high = 0;
	GetScrollRange(bar, &low, &high);
	SCROLLINFO info{};
	if(GetScrollInfo(bar, &info, SIF_PAGE))
		high -= std::max<int>(info.nPage - 1, 0);
	return high;
}

int CScrollBar::GetScrollLimit()
{
	int low = 0, high = 0;
	GetScrollRange(&low, &high);
	SCROLLINFO info{};
	if(GetScrollInfo(&info, SIF_PAGE))
		high -= std::max<int>(info.nPage - 1, 0);
	return high;
}

int CWnd::SetScrollPos(int bar, int pos, BOOL redraw)
{
	if(CScrollBar *ctrl = GetScrollBarCtrl(bar))
		return ctrl->SetScrollPos(pos, redraw);
	return ::SetScrollPos(m_hWnd, bar, pos, redraw);
}

void CWnd::SetScrollRange(int bar, int minPos, int maxPos, BOOL redraw)
{
	if(CScrollBar *ctrl = GetScrollBarCtrl(bar))
		ctrl->SetScrollRange(minPos, maxPos, redraw);
	else
		::SetScrollRange(m_hWnd, bar, minPos, maxPos, redraw);
}

BOOL CWnd::SetScrollInfo(int bar, LPSCROLLINFO info, BOOL redraw)
{
	info->cbSize = sizeof(*info);
	if(CScrollBar *ctrl = GetScrollBarCtrl(bar))
		return ctrl->SetScrollInfo(info, redraw);
	::SetScrollInfo(m_hWnd, bar, info, redraw);
	return TRUE;
}

BOOL CWnd::GetScrollInfo(int bar, LPSCROLLINFO info, UINT mask)
{
	if(CScrollBar *ctrl = GetScrollBarCtrl(bar))
		return ctrl->GetScrollInfo(info, mask);
	info->cbSize = sizeof(*info);
	info->fMask = mask;
	return ::GetScrollInfo(m_hWnd, bar, info);
}

void CWnd::EnableScrollBarCtrl(int bar, BOOL enable)
{
	if(bar == SB_BOTH)
	{
		EnableScrollBarCtrl(SB_HORZ, enable);
		EnableScrollBarCtrl(SB_VERT, enable);
		return;
	}
	if(CScrollBar *ctrl = GetScrollBarCtrl(bar))
	{
		ctrl->EnableWindow(enable);
		ctrl->ShowWindow(enable ? SW_SHOW : SW_HIDE);
	} else
	{
		ShowScrollBar(bar, enable);
	}
}

/////////////////////////////////////////////////////////////////////////////
// Data exchange and command updates

BOOL CWnd::UpdateData(BOOL saveAndValidate)
{
	CDataExchange dx(this, saveAndValidate);
	HWND &lockout = State().lockoutNotify;
	const HWND previous = std::exchange(lockout, m_hWnd);
	BOOL ok = FALSE;
	try
	{
		DoDataExchange(&dx);
		ok = TRUE;
	} catch(CUserException *e)
	{
		e->Delete();  // пользователю уже сказали, что не так
	} catch(CException *e)
	{
		e->ReportError(MB_ICONEXCLAMATION, AFX_IDP_INTERNAL_FAILURE);
		e->Delete();
	}
	lockout = previous;
	return ok;
}

void CWnd::UpdateDialogControls(CCmdTarget *target, BOOL disableIfNoHandler)
{
	CCmdUI state;
	CWnd ctrl;
	for(HWND child = ::GetTopWindow(m_hWnd); child != nullptr; child = ::GetWindow(child, GW_HWNDNEXT))
	{
		ctrl.m_hWnd = child;
		state.m_nID = LOWORD(shell::ControlID(child));
		state.m_pOther = &ctrl;
		if(CWnd *object = Permanent(child); object != nullptr && object->CWnd::OnCmdMsg(0, MAKELONG(0xFFFF, WM_REFLECT_BASE + WM_COMMAND), &state, nullptr))
			continue;
		if(CWnd::OnCmdMsg(state.m_nID, static_cast<int>(CN_UPDATE_COMMAND_UI), &state, nullptr))
			continue;
		BOOL disable = disableIfNoHandler;
		if(disable)
		{
			// Сами собой гаснут только обычные кнопки
			const UINT type = static_cast<UINT>(ctrl.GetStyle()) & 0x0F;
			if(!(ctrl.SendMessage(WM_GETDLGCODE) & DLGC_BUTTON) || type == BS_AUTOCHECKBOX || type == BS_AUTO3STATE || type == BS_AUTORADIOBUTTON || type == BS_GROUPBOX)
				disable = FALSE;
		}
		state.DoUpdate(target, disable);
	}
	ctrl.m_hWnd = nullptr;
}

/////////////////////////////////////////////////////////////////////////////
// Modal loop

int CWnd::RunModalLoop(DWORD flags)
{
	constexpr DWORD showOnIdle = 0x04;
	bool idle = true;
	LONG idleCount = 0;
	bool show = (flags & showOnIdle) && !(GetStyle() & WS_VISIBLE);
	const HWND parent = ::GetParent(m_hWnd);
	m_nFlags |= WF_MODALLOOP | WF_CONTINUEMODAL;
	MSG &msg = State().current;
	const auto reveal = [&]
	{
		ShowWindow(SW_SHOWNORMAL);
		UpdateWindow();
		show = false;
	};
	for(;;)
	{
		while(idle && !::PeekMessage(&msg, nullptr, 0, 0, PM_NOREMOVE))
		{
			if(show)
				reveal();
			if(parent != nullptr && idleCount == 0 && !(GetStyle() & DS_NOIDLEMSG))
				::SendMessage(parent, WM_ENTERIDLE, MSGF_DIALOGBOX, reinterpret_cast<LPARAM>(m_hWnd));
			if(!SendMessage(WM_KICKIDLE, MSGF_DIALOGBOX, idleCount++))
				idle = false;
		}
		do
		{
			if(!AfxGetThread()->PumpMessage())
			{
				AfxPostQuitMessage(0);
				return -1;
			}
			if(show && (msg.message == 0x118 || msg.message == WM_SYSKEYDOWN))
				reveal();
			if(!ContinueModal())
			{
				m_nFlags &= ~(WF_MODALLOOP | WF_CONTINUEMODAL);
				return m_nModalResult;
			}
			if(AfxGetThread()->IsIdleMessage(&msg))
			{
				idle = true;
				idleCount = 0;
			}
		} while(::PeekMessage(&msg, nullptr, 0, 0, PM_NOREMOVE));
	}
}

void CWnd::EndModalLoop(int result)
{
	m_nModalResult = result;
	if(m_nFlags & WF_CONTINUEMODAL)
	{
		m_nFlags &= ~WF_CONTINUEMODAL;
		PostMessage(WM_NULL);  // чтобы цикл проснулся
	}
}

/////////////////////////////////////////////////////////////////////////////
// Tooltips

BOOL CWnd::EnableToolTips(BOOL enable, UINT)
{
	const BOOL previous = (m_nFlags & WF_TOOLTIPS) != 0;
	if(enable)
	{
		CToolTipCtrl *&tip = State().module.m_pToolTip;
		if(tip == nullptr)
			tip = new CToolTipCtrl;  // само окно появится при первой подсказке
		m_nFlags |= WF_TOOLTIPS;
	} else
	{
		m_nFlags &= ~WF_TOOLTIPS;
	}
	return previous;
}

// Рамка группы лежит поверх того, что она окружает, но мышь её не замечает
static bool IsGroupBox(HWND wnd)
{
	wchar_t name[16]{};
	::GetClassNameW(wnd, name, static_cast<int>(std::size(name)));
	return !_wcsicmp(name, L"Button") && (::GetWindowLongPtr(wnd, GWL_STYLE) & BS_TYPEMASK) == BS_GROUPBOX;
}

INT_PTR CWnd::OnToolHitTest(CPoint point, TOOLINFO *info) const
{
	HWND child = ::ChildWindowFromPointEx(m_hWnd, point, CWP_SKIPINVISIBLE);
	if(child != nullptr && child != m_hWnd && IsGroupBox(child))
	{
		POINT screen = point;
		::ClientToScreen(m_hWnd, &screen);
		for(HWND other = ::GetWindow(child, GW_HWNDNEXT); other != nullptr; other = ::GetWindow(other, GW_HWNDNEXT))
		{
			RECT rect;
			if(::IsWindowVisible(other) && ::GetWindowRect(other, &rect) && ::PtInRect(&rect, screen) && !IsGroupBox(other))
			{
				child = other;
				break;
			}
		}
	}
	if(child == nullptr || child == m_hWnd)
		return -1;
	if(info != nullptr && info->cbSize >= TTTOOLINFO_V1_SIZE)
	{
		info->hwnd = m_hWnd;
		info->uId = reinterpret_cast<UINT_PTR>(child);
		info->uFlags |= TTF_IDISHWND;
		info->lpszText = LPSTR_TEXTCALLBACK;
		if(!(::SendMessage(child, WM_GETDLGCODE, 0, 0) & DLGC_BUTTON))
			info->uFlags |= TTF_NOTBUTTON;
	}
	const int id = shell::ControlID(child);
	return id == 0 ? -1 : id;
}

void CWnd::FilterToolTipMessage(MSG *msg)
{
	const UINT message = msg->message;
	const bool move = message == WM_MOUSEMOVE || message == WM_NCMOUSEMOVE;
	const bool press = message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN || message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP
		|| message == WM_NCLBUTTONDOWN || message == WM_NCRBUTTONDOWN || message == WM_NCMBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_MOUSEWHEEL || message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
	if(!(move && !(msg->wParam & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) && !press)
		return;
	if(!(m_nFlags & WF_TOOLTIPS) || (m_hWnd != msg->hwnd && !::IsChild(m_hWnd, msg->hwnd)))
		return;
	// Подсказку показывает ближайшее к мыши окно, у которого подсказки включены
	for(HWND wnd = msg->hwnd; wnd != nullptr && wnd != m_hWnd; wnd = ::GetParent(wnd))
	{
		if(CWnd *object = Permanent(wnd); object != nullptr && (object->m_nFlags & WF_TOOLTIPS))
			return;
	}

	auto &state = State().module;
	CToolTipCtrl *tip = state.m_pToolTip;
	if(press)
	{
		if(tip->GetSafeHwnd() != nullptr)
		{
			tip->RelayEvent(msg);
			if(message != WM_LBUTTONUP && message != WM_RBUTTONUP && message != WM_MBUTTONUP)
				CancelToolTips(message == WM_KEYDOWN || message == WM_SYSKEYDOWN);
		}
		return;
	}

	CWnd *owner = GetTopLevelParent();
	if(owner != nullptr && !owner->IsWindowEnabled())
		return;
	if(tip->GetSafeHwnd() != nullptr && ::GetWindow(tip->m_hWnd, GW_OWNER) != owner->GetSafeHwnd())
	{
		tip->DestroyWindow();
		state.m_pLastHit = nullptr;
	}
	if(tip->GetSafeHwnd() == nullptr)
	{
		if(!tip->Create(owner, TTS_ALWAYSTIP))
			return;
		tip->SendMessage(TTM_ACTIVATE, FALSE);
	}

	CPoint point(msg->pt);
	::ScreenToClient(m_hWnd, &point);
	TOOLINFO info{};
	info.cbSize = TTTOOLINFO_V1_SIZE;
	const INT_PTR hit = OnToolHitTest(point, &info);
	const bool changed = state.m_pLastHit != this || state.m_nLastHit != hit;
	if(hit != -1)
	{
		if(changed || (info.uFlags & TTF_TRACK))
		{
			TOOLINFO tool = info;
			tool.uFlags &= ~static_cast<UINT>(TTF_NOTBUTTON);
			if(changed && state.m_lastInfo.hwnd != nullptr)
				tip->SendMessage(TTM_DELTOOL, 0, reinterpret_cast<LPARAM>(&state.m_lastInfo));
			tip->SendMessage(TTM_DELTOOL, 0, reinterpret_cast<LPARAM>(&tool));
			tip->SendMessage(TTM_ADDTOOL, 0, reinterpret_cast<LPARAM>(&tool));
			tip->SendMessage(TTM_ACTIVATE, FALSE);
			tip->SendMessage(TTM_ACTIVATE, TRUE);
			::SetWindowPos(tip->m_hWnd, HWND_TOP, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE | SWP_NOOWNERZORDER);
			// Текст остаётся у того, кто его дал: подсказке он больше не понадобится, она взяла копию
			state.m_lastInfo = tool;
			state.m_lastInfo.lpszText = nullptr;
		}
		MSG relay = *msg;
		if(state.m_lastInfo.uFlags & TTF_IDISHWND)
			relay.hwnd = reinterpret_cast<HWND>(state.m_lastInfo.uId);
		else
			relay.hwnd = m_hWnd;
		if(relay.hwnd != msg->hwnd)
		{
			CPoint local(msg->pt);
			::ScreenToClient(relay.hwnd, &local);
			relay.lParam = MAKELPARAM(local.x, local.y);
		}
		tip->RelayEvent(&relay);
	} else if(state.m_pLastHit != nullptr)
	{
		tip->SendMessage(TTM_ACTIVATE, FALSE);
	}
	state.m_pLastHit = this;
	state.m_nLastHit = hit;
	if(info.lpszText != LPSTR_TEXTCALLBACK && info.lpszText != nullptr && !IS_INTRESOURCE(info.lpszText))
		free(info.lpszText);
}

void PASCAL CWnd::CancelToolTips(BOOL keys)
{
	CToolTipCtrl *tip = State().module.m_pToolTip;
	if(tip->GetSafeHwnd() != nullptr && (!keys || !(::GetKeyState(VK_CONTROL) < 0 || ::GetKeyState(VK_SHIFT) < 0 || ::GetKeyState(VK_MENU) < 0)))
		tip->SendMessage(TTM_ACTIVATE, FALSE);
}

/////////////////////////////////////////////////////////////////////////////
// Accessibility

HRESULT CWnd::get_accName(VARIANT, BSTR *name) { *name = nullptr; return S_FALSE; }
HRESULT CWnd::get_accValue(VARIANT, BSTR *value) { *value = nullptr; return S_FALSE; }
HRESULT CWnd::get_accDescription(VARIANT, BSTR *description) { *description = nullptr; return S_FALSE; }
HRESULT CWnd::get_accRole(VARIANT, VARIANT *role) { role->vt = VT_EMPTY; return S_FALSE; }
