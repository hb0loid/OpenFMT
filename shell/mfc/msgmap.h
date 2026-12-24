/*
 * msgmap.h
 * --------
 * Purpose: Message map macros and the functions unpacking the parameters of every message.
 * Notes  : Included by mfc.h after the window classes are known.
 * Authors: OpenFMT
 */

#pragma once

namespace shell::msg
{

using Pt = CPoint;
inline CPoint LParamPoint(LPARAM l) { return CPoint(GET_X_LPARAM(l), GET_Y_LPARAM(l)); }
inline CWnd *Target(AFX_MSGARGS &a);
CWnd *Wnd(WPARAM w);
CWnd *Wnd(LPARAM l);
CDC *Dc(WPARAM w);
CMenu *Menu(WPARAM w);

template <class F>
inline F As(AFX_PMSG handler) { return reinterpret_cast<F>(handler); }

// Имя функции — вид обработчика: результат и параметры.
inline BOOL lwl(AFX_PMSG h, AFX_MSGARGS &a) { a.result = (Target(a)->*As<LRESULT (CWnd::*)(WPARAM, LPARAM)>(h))(a.wParam, a.lParam); return TRUE; }
inline BOOL v(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)()>(h))(); a.result = 0; return TRUE; }
inline BOOL b(AFX_PMSG h, AFX_MSGARGS &a) { a.result = (Target(a)->*As<BOOL (CWnd::*)()>(h))(); return TRUE; }
inline BOOL u(AFX_PMSG h, AFX_MSGARGS &a) { a.result = (Target(a)->*As<UINT (CWnd::*)()>(h))(); return TRUE; }
inline BOOL Sizing(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, LPRECT)>(h))(static_cast<UINT>(a.wParam), reinterpret_cast<LPRECT>(a.lParam)); a.result = TRUE; return TRUE; }
inline BOOL Create(AFX_PMSG h, AFX_MSGARGS &a) { a.result = (Target(a)->*As<int (CWnd::*)(LPCREATESTRUCT)>(h))(reinterpret_cast<LPCREATESTRUCT>(a.lParam)); return TRUE; }
inline BOOL vwii(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, int, int)>(h))(static_cast<UINT>(a.wParam), GET_X_LPARAM(a.lParam), GET_Y_LPARAM(a.lParam)); return TRUE; }
inline BOOL Size(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, int, int)>(h))(static_cast<UINT>(a.wParam), LOWORD(a.lParam), HIWORD(a.lParam)); return TRUE; }
inline BOOL vii(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(int, int)>(h))(GET_X_LPARAM(a.lParam), GET_Y_LPARAM(a.lParam)); return TRUE; }
inline BOOL Erase(AFX_PMSG h, AFX_MSGARGS &a) { a.result = (Target(a)->*As<BOOL (CWnd::*)(CDC *)>(h))(Dc(a.wParam)); return TRUE; }
inline BOOL Mouse(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, CPoint)>(h))(static_cast<UINT>(a.wParam), LParamPoint(a.lParam)); return TRUE; }
inline BOOL Wheel(AFX_PMSG h, AFX_MSGARGS &a)
{
	const BOOL handled = (Target(a)->*As<BOOL (CWnd::*)(UINT, short, CPoint)>(h))(LOWORD(a.wParam), static_cast<short>(HIWORD(a.wParam)), LParamPoint(a.lParam));
	a.result = 0;
	return handled;
}
inline BOOL HWheel(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, short, CPoint)>(h))(LOWORD(a.wParam), static_cast<short>(HIWORD(a.wParam)), LParamPoint(a.lParam)); return TRUE; }
inline BOOL XButton(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, UINT, CPoint)>(h))(LOWORD(a.wParam), HIWORD(a.wParam), LParamPoint(a.lParam)); a.result = TRUE; return TRUE; }
inline BOOL Key(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, UINT, UINT)>(h))(static_cast<UINT>(a.wParam), LOWORD(a.lParam), HIWORD(a.lParam)); return TRUE; }
inline BOOL Scroll(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, UINT, CScrollBar *)>(h))(LOWORD(a.wParam), HIWORD(a.wParam), reinterpret_cast<CScrollBar *>(Wnd(a.lParam))); return TRUE; }
inline BOOL FocusWnd(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(CWnd *)>(h))(Wnd(a.wParam)); return TRUE; }
inline BOOL Capture(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(CWnd *)>(h))(Wnd(a.lParam)); return TRUE; }
inline BOOL Timer(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT_PTR)>(h))(a.wParam); return TRUE; }
inline BOOL SetCursor(AFX_PMSG h, AFX_MSGARGS &a)
{
	a.result = (Target(a)->*As<BOOL (CWnd::*)(CWnd *, UINT, UINT)>(h))(Wnd(a.wParam), LOWORD(a.lParam), HIWORD(a.lParam));
	return TRUE;
}
inline BOOL Drop(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(HDROP)>(h))(reinterpret_cast<HDROP>(a.wParam)); return TRUE; }
inline BOOL Activate(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, CWnd *, BOOL)>(h))(LOWORD(a.wParam), Wnd(a.lParam), HIWORD(a.wParam)); return TRUE; }
inline BOOL ActivateApp(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(BOOL, DWORD)>(h))(static_cast<BOOL>(a.wParam), static_cast<DWORD>(a.lParam)); return TRUE; }
inline BOOL HitTest(AFX_PMSG h, AFX_MSGARGS &a) { a.result = (Target(a)->*As<LRESULT (CWnd::*)(CPoint)>(h))(LParamPoint(a.lParam)); return TRUE; }
inline BOOL CalcSize(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(BOOL, NCCALCSIZE_PARAMS *)>(h))(static_cast<BOOL>(a.wParam), reinterpret_cast<NCCALCSIZE_PARAMS *>(a.lParam)); return TRUE; }
inline BOOL DrawItem(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(int, LPDRAWITEMSTRUCT)>(h))(static_cast<int>(a.wParam), reinterpret_cast<LPDRAWITEMSTRUCT>(a.lParam)); a.result = TRUE; return TRUE; }
inline BOOL MeasureItem(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(int, LPMEASUREITEMSTRUCT)>(h))(static_cast<int>(a.wParam), reinterpret_cast<LPMEASUREITEMSTRUCT>(a.lParam)); a.result = TRUE; return TRUE; }
inline BOOL SysCommand(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, LPARAM)>(h))(static_cast<UINT>(a.wParam), a.lParam); return TRUE; }
inline BOOL ShowWnd(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(BOOL, UINT)>(h))(static_cast<BOOL>(a.wParam), static_cast<UINT>(a.lParam)); return TRUE; }
inline BOOL NcActivate(AFX_PMSG h, AFX_MSGARGS &a) { a.result = (Target(a)->*As<BOOL (CWnd::*)(BOOL)>(h))(static_cast<BOOL>(a.wParam)); return TRUE; }
inline BOOL MenuSelect(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, UINT, HMENU)>(h))(LOWORD(a.wParam), HIWORD(a.wParam), reinterpret_cast<HMENU>(a.lParam)); return TRUE; }
inline BOOL InitMenu(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(CMenu *)>(h))(Menu(a.wParam)); return TRUE; }
inline BOOL InitMenuPopup(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(CMenu *, UINT, BOOL)>(h))(Menu(a.wParam), LOWORD(a.lParam), HIWORD(a.lParam)); return TRUE; }
inline BOOL MinMax(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(MINMAXINFO *)>(h))(reinterpret_cast<MINMAXINFO *>(a.lParam)); return TRUE; }
inline BOOL Device(AFX_PMSG h, AFX_MSGARGS &a) { a.result = (Target(a)->*As<BOOL (CWnd::*)(UINT, DWORD_PTR)>(h))(static_cast<UINT>(a.wParam), static_cast<DWORD_PTR>(a.lParam)); return TRUE; }
BOOL MDIActivate(AFX_PMSG h, AFX_MSGARGS &a);
BOOL CtlColor(AFX_PMSG h, AFX_MSGARGS &a);
BOOL CtlColorReflect(AFX_PMSG h, AFX_MSGARGS &a);
inline BOOL SettingChange(AFX_PMSG h, AFX_MSGARGS &a) { (Target(a)->*As<void (CWnd::*)(UINT, LPCTSTR)>(h))(static_cast<UINT>(a.wParam), reinterpret_cast<LPCTSTR>(a.lParam)); return TRUE; }
inline BOOL IdleUI(AFX_PMSG h, AFX_MSGARGS &a) { return v(h, a); }

// Команды и уведомления
inline BOOL Cmd(AFX_PMSG h, AFX_MSGARGS &a) { (a.target->*h)(); return TRUE; }
inline BOOL CmdRange(AFX_PMSG h, AFX_MSGARGS &a) { (a.target->*As<void (CCmdTarget::*)(UINT)>(h))(a.id); return TRUE; }
inline BOOL CmdEx(AFX_PMSG h, AFX_MSGARGS &a) { return (a.target->*As<BOOL (CCmdTarget::*)(UINT)>(h))(a.id); }
inline BOOL UpdateUI(AFX_PMSG h, AFX_MSGARGS &a)
{
	CCmdUI *ui = static_cast<CCmdUI *>(a.extra);
	ui->m_bContinueRouting = FALSE;
	(a.target->*As<void (CCmdTarget::*)(CCmdUI *)>(h))(ui);
	const BOOL done = !ui->m_bContinueRouting;
	ui->m_bContinueRouting = FALSE;
	return done;
}
inline BOOL Notify(AFX_PMSG h, AFX_MSGARGS &a)
{
	AFX_NOTIFY *n = static_cast<AFX_NOTIFY *>(a.extra);
	(a.target->*As<void (CCmdTarget::*)(NMHDR *, LRESULT *)>(h))(n->pNMHDR, n->pResult);
	return TRUE;
}
inline BOOL NotifyRange(AFX_PMSG h, AFX_MSGARGS &a)
{
	AFX_NOTIFY *n = static_cast<AFX_NOTIFY *>(a.extra);
	(a.target->*As<void (CCmdTarget::*)(UINT, NMHDR *, LRESULT *)>(h))(a.id, n->pNMHDR, n->pResult);
	return TRUE;
}
inline BOOL NotifyEx(AFX_PMSG h, AFX_MSGARGS &a)
{
	AFX_NOTIFY *n = static_cast<AFX_NOTIFY *>(a.extra);
	return (a.target->*As<BOOL (CCmdTarget::*)(UINT, NMHDR *, LRESULT *)>(h))(a.id, n->pNMHDR, n->pResult);
}

}  // namespace shell::msg

#define SHELL_WM(message, dispatch, type, fn) {message, 0, 0, 0, &shell::msg::dispatch, reinterpret_cast<AFX_PMSG>(static_cast<type>(fn))},

#define ON_MESSAGE(message, fn) SHELL_WM(message, lwl, LRESULT (CWnd::*)(WPARAM, LPARAM), fn)
#define ON_WM_CREATE() SHELL_WM(WM_CREATE, Create, int (CWnd::*)(LPCREATESTRUCT), &ThisClass::OnCreate)
#define ON_WM_DESTROY() SHELL_WM(WM_DESTROY, v, void (CWnd::*)(), &ThisClass::OnDestroy)
#define ON_WM_NCDESTROY() SHELL_WM(WM_NCDESTROY, v, void (CWnd::*)(), &ThisClass::OnNcDestroy)
#define ON_WM_MOVE() SHELL_WM(WM_MOVE, vii, void (CWnd::*)(int, int), &ThisClass::OnMove)
#define ON_WM_SIZE() SHELL_WM(WM_SIZE, Size, void (CWnd::*)(UINT, int, int), &ThisClass::OnSize)
#define ON_WM_SIZING() SHELL_WM(WM_SIZING, Sizing, void (CWnd::*)(UINT, LPRECT), &ThisClass::OnSizing)
#define ON_WM_ACTIVATE() SHELL_WM(WM_ACTIVATE, Activate, void (CWnd::*)(UINT, CWnd *, BOOL), &ThisClass::OnActivate)
#define ON_WM_ACTIVATEAPP() SHELL_WM(WM_ACTIVATEAPP, ActivateApp, void (CWnd::*)(BOOL, DWORD), &ThisClass::OnActivateApp)
#define ON_WM_SETFOCUS() SHELL_WM(WM_SETFOCUS, FocusWnd, void (CWnd::*)(CWnd *), &ThisClass::OnSetFocus)
#define ON_WM_KILLFOCUS() SHELL_WM(WM_KILLFOCUS, FocusWnd, void (CWnd::*)(CWnd *), &ThisClass::OnKillFocus)
#define ON_WM_PAINT() SHELL_WM(WM_PAINT, v, void (CWnd::*)(), &ThisClass::OnPaint)
#define ON_WM_CLOSE() SHELL_WM(WM_CLOSE, v, void (CWnd::*)(), &ThisClass::OnClose)
#define ON_WM_QUERYENDSESSION() SHELL_WM(WM_QUERYENDSESSION, b, BOOL (CWnd::*)(), &ThisClass::OnQueryEndSession)
#define ON_WM_ERASEBKGND() SHELL_WM(WM_ERASEBKGND, Erase, BOOL (CWnd::*)(CDC *), &ThisClass::OnEraseBkgnd)
#define ON_WM_SHOWWINDOW() SHELL_WM(WM_SHOWWINDOW, ShowWnd, void (CWnd::*)(BOOL, UINT), &ThisClass::OnShowWindow)
#define ON_WM_CTLCOLOR() {WM_CTLCOLOR, 0, 0, 0, &shell::msg::CtlColor, reinterpret_cast<AFX_PMSG>(static_cast<HBRUSH (CWnd::*)(CDC *, CWnd *, UINT)>(&ThisClass::OnCtlColor))},
#define ON_WM_CTLCOLOR_REFLECT() {WM_CTLCOLOR + WM_REFLECT_BASE, 0, 0, 0, &shell::msg::CtlColorReflect, reinterpret_cast<AFX_PMSG>(static_cast<HBRUSH (CWnd::*)(CDC *, UINT)>(&ThisClass::CtlColor))},
#define ON_WM_SETCURSOR() SHELL_WM(WM_SETCURSOR, SetCursor, BOOL (CWnd::*)(CWnd *, UINT, UINT), &ThisClass::OnSetCursor)
#define ON_WM_GETMINMAXINFO() SHELL_WM(WM_GETMINMAXINFO, MinMax, void (CWnd::*)(MINMAXINFO *), &ThisClass::OnGetMinMaxInfo)
#define ON_WM_DRAWITEM() SHELL_WM(WM_DRAWITEM, DrawItem, void (CWnd::*)(int, LPDRAWITEMSTRUCT), &ThisClass::OnDrawItem)
#define ON_WM_MEASUREITEM() SHELL_WM(WM_MEASUREITEM, MeasureItem, void (CWnd::*)(int, LPMEASUREITEMSTRUCT), &ThisClass::OnMeasureItem)
#define ON_WM_NCCALCSIZE() SHELL_WM(WM_NCCALCSIZE, CalcSize, void (CWnd::*)(BOOL, NCCALCSIZE_PARAMS *), &ThisClass::OnNcCalcSize)
#define ON_WM_NCHITTEST() SHELL_WM(WM_NCHITTEST, HitTest, LRESULT (CWnd::*)(CPoint), &ThisClass::OnNcHitTest)
#define ON_WM_NCPAINT() SHELL_WM(WM_NCPAINT, v, void (CWnd::*)(), &ThisClass::OnNcPaint)
#define ON_WM_NCACTIVATE() SHELL_WM(WM_NCACTIVATE, NcActivate, BOOL (CWnd::*)(BOOL), &ThisClass::OnNcActivate)
#define ON_WM_GETDLGCODE() SHELL_WM(WM_GETDLGCODE, u, UINT (CWnd::*)(), &ThisClass::OnGetDlgCode)
#define ON_WM_NCMOUSEMOVE() SHELL_WM(WM_NCMOUSEMOVE, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnNcMouseMove)
#define ON_WM_NCLBUTTONDOWN() SHELL_WM(WM_NCLBUTTONDOWN, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnNcLButtonDown)
#define ON_WM_NCLBUTTONUP() SHELL_WM(WM_NCLBUTTONUP, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnNcLButtonUp)
#define ON_WM_NCLBUTTONDBLCLK() SHELL_WM(WM_NCLBUTTONDBLCLK, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnNcLButtonDblClk)
#define ON_WM_NCRBUTTONDOWN() SHELL_WM(WM_NCRBUTTONDOWN, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnNcRButtonDown)
#define ON_WM_KEYDOWN() SHELL_WM(WM_KEYDOWN, Key, void (CWnd::*)(UINT, UINT, UINT), &ThisClass::OnKeyDown)
#define ON_WM_KEYUP() SHELL_WM(WM_KEYUP, Key, void (CWnd::*)(UINT, UINT, UINT), &ThisClass::OnKeyUp)
#define ON_WM_CHAR() SHELL_WM(WM_CHAR, Key, void (CWnd::*)(UINT, UINT, UINT), &ThisClass::OnChar)
#define ON_WM_SYSCOMMAND() SHELL_WM(WM_SYSCOMMAND, SysCommand, void (CWnd::*)(UINT, LPARAM), &ThisClass::OnSysCommand)
#define ON_WM_TIMER() SHELL_WM(WM_TIMER, Timer, void (CWnd::*)(UINT_PTR), &ThisClass::OnTimer)
#define ON_WM_HSCROLL() SHELL_WM(WM_HSCROLL, Scroll, void (CWnd::*)(UINT, UINT, CScrollBar *), &ThisClass::OnHScroll)
#define ON_WM_VSCROLL() SHELL_WM(WM_VSCROLL, Scroll, void (CWnd::*)(UINT, UINT, CScrollBar *), &ThisClass::OnVScroll)
#define ON_WM_INITMENU() SHELL_WM(WM_INITMENU, InitMenu, void (CWnd::*)(CMenu *), &ThisClass::OnInitMenu)
#define ON_WM_INITMENUPOPUP() SHELL_WM(WM_INITMENUPOPUP, InitMenuPopup, void (CWnd::*)(CMenu *, UINT, BOOL), &ThisClass::OnInitMenuPopup)
#define ON_WM_MENUSELECT() SHELL_WM(WM_MENUSELECT, MenuSelect, void (CWnd::*)(UINT, UINT, HMENU), &ThisClass::OnMenuSelect)
#define ON_WM_MOUSEMOVE() SHELL_WM(WM_MOUSEMOVE, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnMouseMove)
#define ON_WM_MOUSEWHEEL() SHELL_WM(WM_MOUSEWHEEL, Wheel, BOOL (CWnd::*)(UINT, short, CPoint), &ThisClass::OnMouseWheel)
#define ON_WM_MOUSEHWHEEL() SHELL_WM(WM_MOUSEHWHEEL, HWheel, void (CWnd::*)(UINT, short, CPoint), &ThisClass::OnMouseHWheel)
#define ON_WM_MOUSELEAVE() SHELL_WM(WM_MOUSELEAVE, v, void (CWnd::*)(), &ThisClass::OnMouseLeave)
#define ON_WM_MOUSEHOVER() SHELL_WM(WM_MOUSEHOVER, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnMouseHover)
#define ON_WM_LBUTTONDOWN() SHELL_WM(WM_LBUTTONDOWN, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnLButtonDown)
#define ON_WM_LBUTTONUP() SHELL_WM(WM_LBUTTONUP, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnLButtonUp)
#define ON_WM_LBUTTONDBLCLK() SHELL_WM(WM_LBUTTONDBLCLK, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnLButtonDblClk)
#define ON_WM_RBUTTONDOWN() SHELL_WM(WM_RBUTTONDOWN, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnRButtonDown)
#define ON_WM_RBUTTONUP() SHELL_WM(WM_RBUTTONUP, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnRButtonUp)
#define ON_WM_RBUTTONDBLCLK() SHELL_WM(WM_RBUTTONDBLCLK, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnRButtonDblClk)
#define ON_WM_MBUTTONDOWN() SHELL_WM(WM_MBUTTONDOWN, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnMButtonDown)
#define ON_WM_MBUTTONUP() SHELL_WM(WM_MBUTTONUP, Mouse, void (CWnd::*)(UINT, CPoint), &ThisClass::OnMButtonUp)
#define ON_WM_XBUTTONUP() SHELL_WM(WM_XBUTTONUP, XButton, void (CWnd::*)(UINT, UINT, CPoint), &ThisClass::OnXButtonUp)
#define ON_WM_XBUTTONDOWN() SHELL_WM(WM_XBUTTONDOWN, XButton, void (CWnd::*)(UINT, UINT, CPoint), &ThisClass::OnXButtonDown)
#define ON_WM_CAPTURECHANGED() SHELL_WM(WM_CAPTURECHANGED, Capture, void (CWnd::*)(CWnd *), &ThisClass::OnCaptureChanged)
#define ON_WM_DROPFILES() SHELL_WM(WM_DROPFILES, Drop, void (CWnd::*)(HDROP), &ThisClass::OnDropFiles)
#define ON_WM_DEVICECHANGE() SHELL_WM(WM_DEVICECHANGE, Device, BOOL (CWnd::*)(UINT, DWORD_PTR), &ThisClass::OnDeviceChange)
#define ON_WM_MDIACTIVATE() SHELL_WM(WM_MDIACTIVATE, MDIActivate, void (CWnd::*)(BOOL, CWnd *, CWnd *), &ThisClass::OnMDIActivate)
#define ON_WM_SETTINGCHANGE() SHELL_WM(WM_SETTINGCHANGE, SettingChange, void (CWnd::*)(UINT, LPCTSTR), &ThisClass::OnSettingChange)

#define SHELL_CMD(message, code, id, idLast, dispatch, type, fn) {message, static_cast<UINT>(code), static_cast<UINT>(static_cast<WORD>(id)), static_cast<UINT>(static_cast<WORD>(idLast)), &shell::msg::dispatch, reinterpret_cast<AFX_PMSG>(static_cast<type>(fn))},

#define ON_COMMAND(id, fn) SHELL_CMD(WM_COMMAND, CN_COMMAND, id, id, Cmd, void (CCmdTarget::*)(), fn)
#define ON_COMMAND_RANGE(id, idLast, fn) SHELL_CMD(WM_COMMAND, CN_COMMAND, id, idLast, CmdRange, void (CCmdTarget::*)(UINT), fn)
#define ON_COMMAND_EX(id, fn) SHELL_CMD(WM_COMMAND, CN_COMMAND, id, id, CmdEx, BOOL (CCmdTarget::*)(UINT), fn)
#define ON_COMMAND_EX_RANGE(id, idLast, fn) SHELL_CMD(WM_COMMAND, CN_COMMAND, id, idLast, CmdEx, BOOL (CCmdTarget::*)(UINT), fn)
#define ON_UPDATE_COMMAND_UI(id, fn) SHELL_CMD(WM_COMMAND, CN_UPDATE_COMMAND_UI, id, id, UpdateUI, void (CCmdTarget::*)(CCmdUI *), fn)
#define ON_UPDATE_COMMAND_UI_RANGE(id, idLast, fn) SHELL_CMD(WM_COMMAND, CN_UPDATE_COMMAND_UI, id, idLast, UpdateUI, void (CCmdTarget::*)(CCmdUI *), fn)
#define ON_CONTROL(code, id, fn) SHELL_CMD(WM_COMMAND, static_cast<WORD>(code), id, id, Cmd, void (CCmdTarget::*)(), fn)
#define ON_CONTROL_RANGE(code, id, idLast, fn) SHELL_CMD(WM_COMMAND, static_cast<WORD>(code), id, idLast, CmdRange, void (CCmdTarget::*)(UINT), fn)
#define ON_CONTROL_REFLECT(code, fn) SHELL_CMD(WM_COMMAND + WM_REFLECT_BASE, static_cast<WORD>(code), 0, 0, Cmd, void (CCmdTarget::*)(), fn)
#define ON_NOTIFY(code, id, fn) SHELL_CMD(WM_NOTIFY, static_cast<WORD>(static_cast<int>(code)), id, id, Notify, void (CCmdTarget::*)(NMHDR *, LRESULT *), fn)
#define ON_NOTIFY_RANGE(code, id, idLast, fn) SHELL_CMD(WM_NOTIFY, static_cast<WORD>(static_cast<int>(code)), id, idLast, NotifyRange, void (CCmdTarget::*)(UINT, NMHDR *, LRESULT *), fn)
#define ON_NOTIFY_EX(code, id, fn) SHELL_CMD(WM_NOTIFY, static_cast<WORD>(static_cast<int>(code)), id, id, NotifyEx, BOOL (CCmdTarget::*)(UINT, NMHDR *, LRESULT *), fn)
#define ON_NOTIFY_EX_RANGE(code, id, idLast, fn) SHELL_CMD(WM_NOTIFY, static_cast<WORD>(static_cast<int>(code)), id, idLast, NotifyEx, BOOL (CCmdTarget::*)(UINT, NMHDR *, LRESULT *), fn)
#define ON_NOTIFY_REFLECT(code, fn) SHELL_CMD(WM_NOTIFY + WM_REFLECT_BASE, static_cast<WORD>(static_cast<int>(code)), 0, 0, Notify, void (CCmdTarget::*)(NMHDR *, LRESULT *), fn)

#define ON_BN_CLICKED(id, fn) ON_CONTROL(BN_CLICKED, id, fn)
#define ON_BN_DOUBLECLICKED(id, fn) ON_CONTROL(BN_DOUBLECLICKED, id, fn)
#define ON_STN_CLICKED(id, fn) ON_CONTROL(STN_CLICKED, id, fn)
#define ON_STN_DBLCLK(id, fn) ON_CONTROL(STN_DBLCLK, id, fn)
#define ON_EN_CHANGE(id, fn) ON_CONTROL(EN_CHANGE, id, fn)
#define ON_EN_UPDATE(id, fn) ON_CONTROL(EN_UPDATE, id, fn)
#define ON_EN_SETFOCUS(id, fn) ON_CONTROL(EN_SETFOCUS, id, fn)
#define ON_EN_KILLFOCUS(id, fn) ON_CONTROL(EN_KILLFOCUS, id, fn)
#define ON_LBN_SELCHANGE(id, fn) ON_CONTROL(LBN_SELCHANGE, id, fn)
#define ON_LBN_DBLCLK(id, fn) ON_CONTROL(LBN_DBLCLK, id, fn)
#define ON_CLBN_CHKCHANGE(id, fn) ON_CONTROL(CLBN_CHKCHANGE, id, fn)
#define ON_CBN_SELCHANGE(id, fn) ON_CONTROL(CBN_SELCHANGE, id, fn)
#define ON_CBN_EDITCHANGE(id, fn) ON_CONTROL(CBN_EDITCHANGE, id, fn)
#define ON_CBN_DROPDOWN(id, fn) ON_CONTROL(CBN_DROPDOWN, id, fn)
#define ON_CBN_CLOSEUP(id, fn) ON_CONTROL(CBN_CLOSEUP, id, fn)
#define ON_CBN_SELENDOK(id, fn) ON_CONTROL(CBN_SELENDOK, id, fn)
#define ON_CBN_SELENDCANCEL(id, fn) ON_CONTROL(CBN_SELENDCANCEL, id, fn)
#define ON_CBN_SETFOCUS(id, fn) ON_CONTROL(CBN_SETFOCUS, id, fn)
#define ON_CBN_KILLFOCUS(id, fn) ON_CONTROL(CBN_KILLFOCUS, id, fn)
