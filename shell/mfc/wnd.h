/*
 * wnd.h
 * -----
 * Purpose: Window, dialog and control classes of the MFC replacement.
 * Notes  : Everything goes through the window functions of Windows. In the Qt build these functions
 *          are replaced by the ones in shell/qt (see Win32Remap.h), so this file knows nothing about Qt.
 * Authors: OpenFMT
 */

#pragma once

// Подсказка, которая не гаснет при нажатии кнопки, и подсказка без текста в строке состояния
#define TTF_NOTBUTTON 0x80000000L
#define TTF_ALWAYSTIP 0x40000000L

struct CCreateContext
{
	CRuntimeClass *m_pNewViewClass = nullptr;
	CDocument *m_pCurrentDoc = nullptr;
	CDocTemplate *m_pNewDocTemplate = nullptr;
	CView *m_pLastView = nullptr;
	CFrameWnd *m_pCurrentFrame = nullptr;
};

class CGestureConfig;
class COleDropTarget;
class CMFCDynamicLayout;
struct ShellDialogLayout;

LRESULT AFXAPI AfxCallWndProc(CWnd *wnd, HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam);

class CWnd : public CCmdTarget
{
	DECLARE_DYNCREATE(CWnd)
public:
	HWND m_hWnd = nullptr;

	CWnd();
	~CWnd() override;
	static const CWnd wndTop, wndBottom, wndTopMost, wndNoTopMost;

	operator HWND() const { return this ? m_hWnd : nullptr; }
	HWND GetSafeHwnd() const { return this ? m_hWnd : nullptr; }
	BOOL operator==(const CWnd &other) const { return m_hWnd == other.m_hWnd; }

	static CWnd *PASCAL FromHandle(HWND hWnd);
	static CWnd *PASCAL FromHandlePermanent(HWND hWnd);
	BOOL Attach(HWND hWnd);
	HWND Detach();
	BOOL SubclassWindow(HWND hWnd);
	BOOL SubclassDlgItem(UINT id, CWnd *parent) { return SubclassWindow(::GetDlgItem(parent->GetSafeHwnd(), id)); }
	HWND UnsubclassWindow();
	virtual void PreSubclassWindow() {}

	virtual BOOL Create(LPCTSTR className, LPCTSTR windowName, DWORD style, const RECT &rect, CWnd *parent, UINT id, CCreateContext *context = nullptr);
	BOOL CreateEx(DWORD exStyle, LPCTSTR className, LPCTSTR windowName, DWORD style, int x, int y, int width, int height, HWND parent, HMENU idOrMenu, LPVOID param = nullptr);
	BOOL CreateEx(DWORD exStyle, LPCTSTR className, LPCTSTR windowName, DWORD style, const RECT &rect, CWnd *parent, UINT id, LPVOID param = nullptr);
	virtual BOOL DestroyWindow();
	virtual BOOL PreCreateWindow(CREATESTRUCT &cs);

	// Стиль и свойства
	DWORD GetStyle() const { return static_cast<DWORD>(::GetWindowLongPtr(m_hWnd, GWL_STYLE)); }
	DWORD GetExStyle() const { return static_cast<DWORD>(::GetWindowLongPtr(m_hWnd, GWL_EXSTYLE)); }
	BOOL ModifyStyle(DWORD remove, DWORD add, UINT flags = 0) { return ModifyStyle(m_hWnd, GWL_STYLE, remove, add, flags); }
	BOOL ModifyStyleEx(DWORD remove, DWORD add, UINT flags = 0) { return ModifyStyle(m_hWnd, GWL_EXSTYLE, remove, add, flags); }
	int GetDlgCtrlID() const { return ::GetDlgCtrlID(m_hWnd); }
	int SetDlgCtrlID(int id) { return static_cast<int>(::SetWindowLongPtr(m_hWnd, GWLP_ID, id)); }
	CWnd *GetOwner() const { return m_hWndOwner ? FromHandle(m_hWndOwner) : GetParent(); }
	void SetOwner(CWnd *owner) { m_hWndOwner = owner ? owner->m_hWnd : nullptr; }
	HICON SetIcon(HICON icon, BOOL big) { return reinterpret_cast<HICON>(SendMessage(WM_SETICON, big, reinterpret_cast<LPARAM>(icon))); }
	HICON GetIcon(BOOL big) const { return reinterpret_cast<HICON>(::SendMessage(m_hWnd, WM_GETICON, big, 0)); }

	// Текст и шрифт
	void SetWindowText(LPCTSTR text) { ::SetWindowText(m_hWnd, text); }
	int GetWindowText(LPTSTR text, int count) const { return ::GetWindowText(m_hWnd, text, count); }
	void GetWindowText(CString &text) const;
	int GetWindowTextLength() const { return ::GetWindowTextLength(m_hWnd); }
	void SetFont(CFont *font, BOOL redraw = TRUE) { ::SendMessage(m_hWnd, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font->GetSafeHandle() : nullptr), redraw); }
	CFont *GetFont() const { return CFont::FromHandle(reinterpret_cast<HFONT>(::SendMessage(m_hWnd, WM_GETFONT, 0, 0))); }

	// Меню
	CMenu *GetMenu() const { return CMenu::FromHandle(::GetMenu(m_hWnd)); }
	BOOL SetMenu(CMenu *menu) { return ::SetMenu(m_hWnd, menu ? menu->m_hMenu : nullptr); }
	void DrawMenuBar() { ::DrawMenuBar(m_hWnd); }

	// Место и размер
	BOOL IsIconic() const { return ::IsIconic(m_hWnd); }
	BOOL IsZoomed() const { return ::IsZoomed(m_hWnd); }
	void MoveWindow(int x, int y, int width, int height, BOOL repaint = TRUE) { ::MoveWindow(m_hWnd, x, y, width, height, repaint); }
	void MoveWindow(LPCRECT r, BOOL repaint = TRUE) { MoveWindow(r->left, r->top, r->right - r->left, r->bottom - r->top, repaint); }
	BOOL SetWindowPos(const CWnd *after, int x, int y, int cx, int cy, UINT flags) { return ::SetWindowPos(m_hWnd, after ? after->m_hWnd : nullptr, x, y, cx, cy, flags); }
	int SetWindowRgn(HRGN rgn, BOOL redraw) { return ::SetWindowRgn(m_hWnd, rgn, redraw); }
	void BringWindowToTop() { ::BringWindowToTop(m_hWnd); }
	void GetWindowRect(LPRECT rect) const { ::GetWindowRect(m_hWnd, rect); }
	void GetClientRect(LPRECT rect) const { ::GetClientRect(m_hWnd, rect); }
	BOOL GetWindowPlacement(WINDOWPLACEMENT *place) const { place->length = sizeof(*place); return ::GetWindowPlacement(m_hWnd, place); }
	BOOL SetWindowPlacement(const WINDOWPLACEMENT *place) { const_cast<WINDOWPLACEMENT *>(place)->length = sizeof(*place); return ::SetWindowPlacement(m_hWnd, place); }
	void ClientToScreen(LPPOINT p) const { ::ClientToScreen(m_hWnd, p); }
	void ClientToScreen(LPRECT r) const { ::ClientToScreen(m_hWnd, reinterpret_cast<LPPOINT>(r)); ::ClientToScreen(m_hWnd, reinterpret_cast<LPPOINT>(r) + 1); }
	void ScreenToClient(LPPOINT p) const { ::ScreenToClient(m_hWnd, p); }
	void ScreenToClient(LPRECT r) const { ::ScreenToClient(m_hWnd, reinterpret_cast<LPPOINT>(r)); ::ScreenToClient(m_hWnd, reinterpret_cast<LPPOINT>(r) + 1); }
	void MapWindowPoints(CWnd *to, LPPOINT points, UINT count) const { ::MapWindowPoints(m_hWnd, to ? to->m_hWnd : nullptr, points, count); }
	void MapWindowPoints(CWnd *to, LPRECT rect) const { ::MapWindowPoints(m_hWnd, to ? to->m_hWnd : nullptr, reinterpret_cast<LPPOINT>(rect), 2); }
	void CenterWindow(CWnd *alternate = nullptr);

	// Рисование
	CDC *BeginPaint(LPPAINTSTRUCT ps) { return CDC::FromHandle(::BeginPaint(m_hWnd, ps)); }
	void EndPaint(LPPAINTSTRUCT ps) { ::EndPaint(m_hWnd, ps); }
	CDC *GetDC() { return CDC::FromHandle(::GetDC(m_hWnd)); }
	CDC *GetWindowDC() { return CDC::FromHandle(::GetWindowDC(m_hWnd)); }
	int ReleaseDC(CDC *dc) { return ::ReleaseDC(m_hWnd, dc->m_hDC); }
	void UpdateWindow() { ::UpdateWindow(m_hWnd); }
	void SetRedraw(BOOL redraw = TRUE) { ::SendMessage(m_hWnd, WM_SETREDRAW, redraw, 0); }
	BOOL GetUpdateRect(LPRECT rect, BOOL erase = FALSE) { return ::GetUpdateRect(m_hWnd, rect, erase); }
	int GetUpdateRgn(CRgn *rgn, BOOL erase = FALSE) { return ::GetUpdateRgn(m_hWnd, *rgn, erase); }
	void Invalidate(BOOL erase = TRUE) { ::InvalidateRect(m_hWnd, nullptr, erase); }
	void InvalidateRect(LPCRECT rect, BOOL erase = TRUE) { ::InvalidateRect(m_hWnd, rect, erase); }
	void InvalidateRgn(CRgn *rgn, BOOL erase = TRUE) { ::InvalidateRgn(m_hWnd, *rgn, erase); }
	void ValidateRect(LPCRECT rect) { ::ValidateRect(m_hWnd, rect); }
	BOOL ShowWindow(int command) { return ::ShowWindow(m_hWnd, command); }
	BOOL IsWindowVisible() const { return ::IsWindowVisible(m_hWnd); }
	BOOL LockWindowUpdate() { return ::LockWindowUpdate(m_hWnd); }
	void UnlockWindowUpdate() { ::LockWindowUpdate(nullptr); }
	BOOL RedrawWindow(LPCRECT rect = nullptr, CRgn *rgn = nullptr, UINT flags = RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE) { return ::RedrawWindow(m_hWnd, rect, rgn ? static_cast<HRGN>(*rgn) : nullptr, flags); }
	void ScrollWindow(int dx, int dy, LPCRECT rect = nullptr, LPCRECT clip = nullptr) { ::ScrollWindow(m_hWnd, dx, dy, rect, clip); }
	int ScrollWindowEx(int dx, int dy, LPCRECT rect, LPCRECT clip, CRgn *update, LPRECT updateRect, UINT flags) { return ::ScrollWindowEx(m_hWnd, dx, dy, rect, clip, update ? static_cast<HRGN>(*update) : nullptr, updateRect, flags); }

	// Таймер, ввод, фокус
	UINT_PTR SetTimer(UINT_PTR id, UINT elapse, TIMERPROC proc = nullptr) { return ::SetTimer(m_hWnd, id, elapse, proc); }
	BOOL KillTimer(UINT_PTR id) { return ::KillTimer(m_hWnd, id); }
	BOOL IsWindowEnabled() const { return ::IsWindowEnabled(m_hWnd); }
	BOOL EnableWindow(BOOL enable = TRUE) { return ::EnableWindow(m_hWnd, enable); }
	static CWnd *PASCAL GetActiveWindow() { return FromHandle(::GetActiveWindow()); }
	CWnd *SetActiveWindow() { return FromHandle(::SetActiveWindow(m_hWnd)); }
	BOOL SetForegroundWindow() { return ::SetForegroundWindow(m_hWnd); }
	static CWnd *PASCAL GetForegroundWindow() { return FromHandle(::GetForegroundWindow()); }
	static CWnd *PASCAL GetCapture() { return FromHandle(::GetCapture()); }
	CWnd *SetCapture() { return FromHandle(::SetCapture(m_hWnd)); }
	static CWnd *PASCAL GetFocus() { return FromHandle(::GetFocus()); }
	CWnd *SetFocus() { return FromHandle(::SetFocus(m_hWnd)); }
	static CWnd *PASCAL GetDesktopWindow() { return FromHandle(::GetDesktopWindow()); }

	// Окна вокруг
	CWnd *GetDlgItem(int id) const { return FromHandle(::GetDlgItem(m_hWnd, id)); }
	void GetDlgItem(int id, HWND *wnd) const { *wnd = ::GetDlgItem(m_hWnd, id); }
	CWnd *GetDescendantWindow(int id, BOOL onlyPermanent = FALSE) const;
	CWnd *GetNextDlgTabItem(CWnd *ctrl, BOOL previous = FALSE) const { return FromHandle(::GetNextDlgTabItem(m_hWnd, ctrl ? ctrl->m_hWnd : nullptr, previous)); }
	CWnd *GetNextDlgGroupItem(CWnd *ctrl, BOOL previous = FALSE) const { return FromHandle(::GetNextDlgGroupItem(m_hWnd, ctrl ? ctrl->m_hWnd : nullptr, previous)); }
	CWnd *GetParent() const { return FromHandle(::GetParent(m_hWnd)); }
	CWnd *SetParent(CWnd *parent) { return FromHandle(::SetParent(m_hWnd, parent ? parent->m_hWnd : nullptr)); }
	CWnd *GetAncestor(UINT flags) const { return FromHandle(::GetAncestor(m_hWnd, flags)); }
	CWnd *GetTopWindow() const { return FromHandle(::GetTopWindow(m_hWnd)); }
	CWnd *GetWindow(UINT command) const { return FromHandle(::GetWindow(m_hWnd, command)); }
	CWnd *GetNextWindow(UINT command = GW_HWNDNEXT) const { return FromHandle(::GetWindow(m_hWnd, command)); }
	CWnd *GetLastActivePopup() const { return FromHandle(::GetLastActivePopup(m_hWnd)); }
	BOOL IsChild(const CWnd *wnd) const { return ::IsChild(m_hWnd, wnd->GetSafeHwnd()); }
	CWnd *ChildWindowFromPoint(POINT p) const { return FromHandle(::ChildWindowFromPoint(m_hWnd, p)); }
	CWnd *ChildWindowFromPoint(POINT p, UINT flags) const { return FromHandle(::ChildWindowFromPointEx(m_hWnd, p, flags)); }
	static CWnd *PASCAL WindowFromPoint(POINT p) { return FromHandle(::WindowFromPoint(p)); }
	static CWnd *PASCAL FindWindow(LPCTSTR className, LPCTSTR windowName) { return FromHandle(::FindWindow(className, windowName)); }
	CFrameWnd *GetParentFrame() const;
	CFrameWnd *GetTopLevelFrame() const;
	CWnd *GetTopLevelParent() const;
	CWnd *GetParentOwner() const;
	CWnd *GetTopLevelOwner() const { return FromHandle(::GetAncestor(m_hWnd, GA_ROOTOWNER)); }
	BOOL IsTopParentActive() const { return GetForegroundWindow() == GetTopLevelParent(); }
	virtual BOOL IsFrameWnd() const { return FALSE; }

	// Сообщения
	LRESULT SendMessage(UINT message, WPARAM wParam = 0, LPARAM lParam = 0) const { return ::SendMessage(m_hWnd, message, wParam, lParam); }
	BOOL PostMessage(UINT message, WPARAM wParam = 0, LPARAM lParam = 0) const { return ::PostMessage(m_hWnd, message, wParam, lParam); }
	BOOL SendNotifyMessage(UINT message, WPARAM wParam, LPARAM lParam) { return ::SendNotifyMessage(m_hWnd, message, wParam, lParam); }
	void SendMessageToDescendants(UINT message, WPARAM wParam = 0, LPARAM lParam = 0, BOOL deep = TRUE, BOOL onlyPermanent = FALSE) { SendMessageToDescendants(m_hWnd, message, wParam, lParam, deep, onlyPermanent); }
	static void PASCAL SendMessageToDescendants(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam, BOOL deep, BOOL onlyPermanent);
	BOOL ExecuteDlgInit(LPCTSTR templateName);
	int MessageBox(LPCTSTR text, LPCTSTR caption = nullptr, UINT type = MB_OK);
	static const MSG *PASCAL GetCurrentMessage();
	LRESULT Default();
	virtual BOOL PreTranslateMessage(MSG *msg);
	static BOOL PASCAL WalkPreTranslateTree(HWND stop, MSG *msg);
	BOOL PreTranslateInput(LPMSG msg);
	virtual LRESULT WindowProc(UINT message, WPARAM wParam, LPARAM lParam);
	virtual LRESULT DefWindowProc(UINT message, WPARAM wParam, LPARAM lParam);
	BOOL OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo) override { return CCmdTarget::OnCmdMsg(nID, nCode, pExtra, pHandlerInfo); }

	// Прокрутка
	int GetScrollPos(int bar) const;
	void GetScrollRange(int bar, LPINT minPos, LPINT maxPos) const;
	int GetScrollLimit(int bar);
	int SetScrollPos(int bar, int pos, BOOL redraw = TRUE);
	void SetScrollRange(int bar, int minPos, int maxPos, BOOL redraw = TRUE);
	BOOL SetScrollInfo(int bar, LPSCROLLINFO info, BOOL redraw = TRUE);
	BOOL GetScrollInfo(int bar, LPSCROLLINFO info, UINT mask = SIF_ALL);
	void ShowScrollBar(UINT bar, BOOL show = TRUE) { ::ShowScrollBar(m_hWnd, bar, show); }
	void EnableScrollBarCtrl(int bar, BOOL enable = TRUE);
	virtual CScrollBar *GetScrollBarCtrl(int) const { return nullptr; }

	// Элементы диалога
	void CheckDlgButton(int id, UINT check) { ::CheckDlgButton(m_hWnd, id, check); }
	void CheckRadioButton(int first, int last, int check) { ::CheckRadioButton(m_hWnd, first, last, check); }
	int GetCheckedRadioButton(int first, int last) const;
	UINT IsDlgButtonChecked(int id) const { return ::IsDlgButtonChecked(m_hWnd, id); }
	UINT GetDlgItemInt(int id, BOOL *translated = nullptr, BOOL isSigned = TRUE) const { return ::GetDlgItemInt(m_hWnd, id, translated, isSigned); }
	void SetDlgItemInt(int id, UINT value, BOOL isSigned = TRUE) { ::SetDlgItemInt(m_hWnd, id, value, isSigned); }
	int GetDlgItemText(int id, LPTSTR text, int count) const { return ::GetDlgItemText(m_hWnd, id, text, count); }
	int GetDlgItemText(int id, CString &text) const;
	void SetDlgItemText(int id, LPCTSTR text) { ::SetDlgItemText(m_hWnd, id, text); }
	LRESULT SendDlgItemMessage(int id, UINT message, WPARAM wParam = 0, LPARAM lParam = 0) { return ::SendDlgItemMessage(m_hWnd, id, message, wParam, lParam); }
	BOOL UpdateData(BOOL saveAndValidate = TRUE);
	virtual void DoDataExchange(CDataExchange *) {}
	void UpdateDialogControls(CCmdTarget *target, BOOL disableIfNoHandler);

	// Подсказки
	BOOL EnableToolTips(BOOL enable = TRUE, UINT type = 0);
	virtual INT_PTR OnToolHitTest(CPoint point, TOOLINFO *info) const;
	void FilterToolTipMessage(MSG *msg);
	static void PASCAL CancelToolTips(BOOL keys = FALSE);

	// Прочее
	void DragAcceptFiles(BOOL accept = TRUE) { ::DragAcceptFiles(m_hWnd, accept); }
	BOOL OpenClipboard() { return ::OpenClipboard(m_hWnd); }
	void EnableActiveAccessibility() {}
	void NotifyWinEvent(DWORD event, LONG object, LONG child) { ::NotifyWinEvent(event, m_hWnd, object, child); }
	BOOL EnableDynamicLayout(BOOL enable = TRUE);
	virtual void ResizeDynamicLayout();
	virtual HRESULT get_accName(VARIANT varChild, BSTR *name);
	virtual HRESULT get_accValue(VARIANT varChild, BSTR *value);
	virtual HRESULT get_accDescription(VARIANT varChild, BSTR *description);
	virtual HRESULT get_accRole(VARIANT varChild, VARIANT *role);
	void HtmlHelp(DWORD_PTR data, UINT command = HH_HELP_CONTEXT);

	int RunModalLoop(DWORD flags = 0);
	virtual BOOL ContinueModal() { return (m_nFlags & WF_CONTINUEMODAL) != 0; }
	virtual void EndModalLoop(int result);

	static BOOL PASCAL ModifyStyle(HWND wnd, int offset, DWORD remove, DWORD add, UINT flags);

protected:
	BOOL LoadDynamicLayoutResource(LPCTSTR templateName);
	virtual BOOL OnWndMsg(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result);
	virtual BOOL OnCommand(WPARAM wParam, LPARAM lParam);
	virtual BOOL OnNotify(WPARAM wParam, LPARAM lParam, LRESULT *result);
	virtual BOOL OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result);
	BOOL ReflectChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result);
	BOOL ReflectLastMsg(HWND child, LRESULT *result = nullptr);
	virtual void PostNcDestroy() {}
	virtual void CalcWindowRect(LPRECT rect, UINT adjustType = 0);

	afx_msg int OnCreate(LPCREATESTRUCT) { return static_cast<int>(Default()); }
	afx_msg void OnDestroy() { Default(); }
	afx_msg void OnNcDestroy();
	afx_msg void OnMove(int, int) { Default(); }
	afx_msg void OnSize(UINT, int, int) { Default(); }
	afx_msg void OnSizing(UINT, LPRECT) { Default(); }
	afx_msg void OnActivate(UINT, CWnd *, BOOL) { Default(); }
	afx_msg void OnActivateApp(BOOL, DWORD) { Default(); }
	afx_msg void OnSetFocus(CWnd *) { Default(); }
	afx_msg void OnKillFocus(CWnd *) { Default(); }
	afx_msg void OnPaint() { Default(); }
	afx_msg void OnClose() { Default(); }
	afx_msg BOOL OnQueryEndSession() { return static_cast<BOOL>(Default()); }
	afx_msg BOOL OnEraseBkgnd(CDC *) { return static_cast<BOOL>(Default()); }
	afx_msg void OnShowWindow(BOOL, UINT) { Default(); }
	afx_msg HBRUSH OnCtlColor(CDC *dc, CWnd *wnd, UINT ctlColor);
	afx_msg BOOL OnSetCursor(CWnd *, UINT, UINT) { return static_cast<BOOL>(Default()); }
	afx_msg void OnGetMinMaxInfo(MINMAXINFO *) { Default(); }
	afx_msg void OnDrawItem(int id, LPDRAWITEMSTRUCT dis);
	afx_msg void OnMeasureItem(int id, LPMEASUREITEMSTRUCT mis);
	afx_msg void OnNcCalcSize(BOOL, NCCALCSIZE_PARAMS *) { Default(); }
	afx_msg LRESULT OnNcHitTest(CPoint) { return Default(); }
	afx_msg void OnNcPaint() { Default(); }
	afx_msg BOOL OnNcActivate(BOOL) { return static_cast<BOOL>(Default()); }
	afx_msg UINT OnGetDlgCode() { return static_cast<UINT>(Default()); }
	afx_msg void OnNcMouseMove(UINT, CPoint) { Default(); }
	afx_msg void OnNcLButtonDown(UINT, CPoint) { Default(); }
	afx_msg void OnNcLButtonUp(UINT, CPoint) { Default(); }
	afx_msg void OnNcLButtonDblClk(UINT, CPoint) { Default(); }
	afx_msg void OnNcRButtonDown(UINT, CPoint) { Default(); }
	afx_msg void OnKeyDown(UINT, UINT, UINT) { Default(); }
	afx_msg void OnKeyUp(UINT, UINT, UINT) { Default(); }
	afx_msg void OnChar(UINT, UINT, UINT) { Default(); }
	afx_msg void OnSysCommand(UINT, LPARAM) { Default(); }
	afx_msg void OnTimer(UINT_PTR) { Default(); }
	afx_msg void OnHScroll(UINT code, UINT pos, CScrollBar *bar);
	afx_msg void OnVScroll(UINT code, UINT pos, CScrollBar *bar);
	afx_msg LRESULT OnSysColorChangeMsg(WPARAM, LPARAM);
	afx_msg void OnInitMenu(CMenu *) { Default(); }
	afx_msg void OnInitMenuPopup(CMenu *, UINT, BOOL) { Default(); }
	afx_msg void OnMenuSelect(UINT, UINT, HMENU) { Default(); }
	afx_msg void OnMouseMove(UINT, CPoint) { Default(); }
	afx_msg BOOL OnMouseWheel(UINT, short, CPoint) { return static_cast<BOOL>(Default()); }
	afx_msg void OnMouseHWheel(UINT, short, CPoint) { Default(); }
	afx_msg void OnMouseLeave() { Default(); }
	afx_msg void OnMouseHover(UINT, CPoint) { Default(); }
	afx_msg void OnLButtonDown(UINT, CPoint) { Default(); }
	afx_msg void OnLButtonUp(UINT, CPoint) { Default(); }
	afx_msg void OnLButtonDblClk(UINT, CPoint) { Default(); }
	afx_msg void OnRButtonDown(UINT, CPoint) { Default(); }
	afx_msg void OnRButtonUp(UINT, CPoint) { Default(); }
	afx_msg void OnRButtonDblClk(UINT, CPoint) { Default(); }
	afx_msg void OnMButtonDown(UINT, CPoint) { Default(); }
	afx_msg void OnMButtonUp(UINT, CPoint) { Default(); }
	afx_msg void OnXButtonDown(UINT, UINT, CPoint) { Default(); }
	afx_msg void OnXButtonUp(UINT, UINT, CPoint) { Default(); }
	afx_msg void OnCaptureChanged(CWnd *) { Default(); }
	afx_msg void OnDropFiles(HDROP) { Default(); }
	afx_msg BOOL OnDeviceChange(UINT, DWORD_PTR) { return static_cast<BOOL>(Default()); }
	afx_msg void OnMDIActivate(BOOL, CWnd *, CWnd *) { Default(); }
	afx_msg void OnSettingChange(UINT, LPCTSTR) { Default(); }

	virtual BOOL OnGesturePan(CPoint, CPoint) { return FALSE; }
	virtual BOOL OnGestureZoom(CPoint, long) { return FALSE; }
	virtual BOOL OnGestureTwoFingerTap(CPoint) { return FALSE; }

public:
	enum Flags : UINT
	{
		WF_TOOLTIPS = 0x0001,
		WF_TEMPHIDE = 0x0002,
		WF_STAYDISABLED = 0x0004,
		WF_MODALLOOP = 0x0008,
		WF_CONTINUEMODAL = 0x0010,
		WF_TRACKINGTOOLTIPS = 0x0400,
		WF_NOPOPMSG = 0x0800,
		WF_PERMANENT = 0x8000,
	};
	UINT m_nFlags = 0;
	int m_nModalResult = 0;
	WNDPROC m_pfnSuper = nullptr;
	HWND m_hWndOwner = nullptr;
	std::shared_ptr<ShellDialogLayout> m_layout;  // как элементы следуют за размером окна
	COleDropTarget *m_dropTarget = nullptr;
	bool m_temporary = false;

	friend LRESULT AFXAPI AfxCallWndProc(CWnd *, HWND, UINT, WPARAM, LPARAM);
	friend class CMenu;
	friend struct ShellWndAccess;
	DECLARE_MESSAGE_MAP()

private:
	explicit CWnd(HWND special) : m_hWnd(special), m_temporary(true) {}
};

namespace shell::msg
{
	inline CWnd *Target(AFX_MSGARGS &a) { return static_cast<CWnd *>(a.target); }
	inline CWnd *Wnd(WPARAM w) { return CWnd::FromHandle(reinterpret_cast<HWND>(w)); }
	inline CWnd *Wnd(LPARAM l) { return CWnd::FromHandle(reinterpret_cast<HWND>(l)); }
	inline CDC *Dc(WPARAM w) { return CDC::FromHandle(reinterpret_cast<HDC>(w)); }
	inline CMenu *Menu(WPARAM w) { return CMenu::FromHandle(reinterpret_cast<HMENU>(w)); }
}

/////////////////////////////////////////////////////////////////////////////
// Dialogs

class CDataExchange
{
public:
	CDataExchange(CWnd *dlg, BOOL save) : m_bSaveAndValidate(save), m_pDlgWnd(dlg) {}
	BOOL m_bSaveAndValidate;
	CWnd *m_pDlgWnd;
	HWND PrepareCtrl(int id);
	HWND PrepareEditCtrl(int id) { HWND ctrl = PrepareCtrl(id); m_idLastControl = id; return ctrl; }
	void Fail();
	int m_idLastControl = 0;
};

void AFXAPI DDX_Control(CDataExchange *dx, int id, CWnd &control);
void AFXAPI DDX_Text(CDataExchange *dx, int id, CString &value);
void AFXAPI DDX_Text(CDataExchange *dx, int id, int &value);
void AFXAPI DDX_Text(CDataExchange *dx, int id, UINT &value);
void AFXAPI DDX_Check(CDataExchange *dx, int id, int &value);
void AFXAPI DDX_Radio(CDataExchange *dx, int id, int &value);
void AFXAPI DDX_CBIndex(CDataExchange *dx, int id, int &index);

class CDialog : public CWnd
{
	DECLARE_DYNAMIC(CDialog)
public:
	CDialog() = default;
	explicit CDialog(LPCTSTR templateName, CWnd *parent = nullptr);
	explicit CDialog(UINT templateID, CWnd *parent = nullptr);
	~CDialog() override;

	virtual BOOL Create(LPCTSTR templateName, CWnd *parent = nullptr);
	virtual BOOL Create(UINT templateID, CWnd *parent = nullptr) { return Create(MAKEINTRESOURCE(templateID), parent); }
	BOOL CreateIndirect(LPCDLGTEMPLATE dialogTemplate, CWnd *parent = nullptr, void *init = nullptr);
	BOOL InitModalIndirect(LPCDLGTEMPLATE dialogTemplate, CWnd *parent = nullptr) { m_indirect = dialogTemplate; if(parent) m_pParentWnd = parent; return TRUE; }
	virtual INT_PTR DoModal();
	void EndDialog(int result);
	void MapDialogRect(LPRECT rect) const { ::MapDialogRect(m_hWnd, rect); }
	void NextDlgCtrl() const { ::SendMessage(m_hWnd, WM_NEXTDLGCTL, 0, 0); }
	void PrevDlgCtrl() const { ::SendMessage(m_hWnd, WM_NEXTDLGCTL, 1, 0); }
	void GotoDlgCtrl(CWnd *ctrl) { ::SendMessage(m_hWnd, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(ctrl->GetSafeHwnd()), TRUE); }
	DWORD GetDefID() const { return static_cast<DWORD>(::SendMessage(m_hWnd, DM_GETDEFID, 0, 0)); }
	void SetDefID(UINT id) { ::SendMessage(m_hWnd, DM_SETDEFID, id, 0); }

	virtual BOOL OnInitDialog();
	virtual void OnSetFont(CFont *) {}
	bool ShellAutoCenter() const;
	BOOL PreTranslateMessage(MSG *msg) override;
	BOOL OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo) override;

protected:
	virtual void OnOK();
	virtual void OnCancel();
	LRESULT HandleInitDialog(WPARAM wParam, LPARAM lParam);
	LRESULT HandleSetFont(WPARAM wParam, LPARAM lParam);
	BOOL ShellCreate(LPCDLGTEMPLATE dialogTemplate, HWND parent);
	BOOL PreCreateWindow(CREATESTRUCT &cs) override { return CWnd::PreCreateWindow(cs); }

public:
	LPCTSTR m_lpszTemplateName = nullptr;
	UINT m_nIDHelp = 0;
	CWnd *m_pParentWnd = nullptr;
protected:
	LPCDLGTEMPLATE m_indirect = nullptr;
	DECLARE_MESSAGE_MAP()
};

/////////////////////////////////////////////////////////////////////////////
// Controls

class CStatic : public CWnd
{
	DECLARE_DYNAMIC(CStatic)
public:
	using CWnd::Create;
	virtual BOOL Create(LPCTSTR text, DWORD style, const RECT &rect, CWnd *parent, UINT id = 0xFFFF) { return CWnd::Create(_T("STATIC"), text, style, rect, parent, id); }
	HICON SetIcon(HICON icon) { return reinterpret_cast<HICON>(SendMessage(STM_SETICON, reinterpret_cast<WPARAM>(icon))); }
	HICON GetIcon() const { return reinterpret_cast<HICON>(SendMessage(STM_GETICON)); }
	HBITMAP SetBitmap(HBITMAP bitmap) { return reinterpret_cast<HBITMAP>(SendMessage(STM_SETIMAGE, IMAGE_BITMAP, reinterpret_cast<LPARAM>(bitmap))); }
	virtual void DrawItem(LPDRAWITEMSTRUCT) {}
protected:
	BOOL OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result) override;
};

class CButton : public CWnd
{
	DECLARE_DYNAMIC(CButton)
public:
	using CWnd::Create;
	virtual BOOL Create(LPCTSTR text, DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::Create(_T("BUTTON"), text, style, rect, parent, id); }
	UINT GetState() const { return static_cast<UINT>(SendMessage(BM_GETSTATE)); }
	void SetState(BOOL highlight) { SendMessage(BM_SETSTATE, highlight); }
	int GetCheck() const { return static_cast<int>(SendMessage(BM_GETCHECK)); }
	void SetCheck(int check) { SendMessage(BM_SETCHECK, check); }
	UINT GetButtonStyle() const { return static_cast<UINT>(::GetWindowLongPtr(m_hWnd, GWL_STYLE)) & BS_TYPEMASK; }
	void SetButtonStyle(UINT style, BOOL redraw = TRUE) { SendMessage(BM_SETSTYLE, style, redraw); }
	HICON SetIcon(HICON icon) { return reinterpret_cast<HICON>(SendMessage(BM_SETIMAGE, IMAGE_ICON, reinterpret_cast<LPARAM>(icon))); }
	HICON GetIcon() const { return reinterpret_cast<HICON>(SendMessage(BM_GETIMAGE, IMAGE_ICON)); }
	HBITMAP SetBitmap(HBITMAP bitmap) { return reinterpret_cast<HBITMAP>(SendMessage(BM_SETIMAGE, IMAGE_BITMAP, reinterpret_cast<LPARAM>(bitmap))); }
	virtual void DrawItem(LPDRAWITEMSTRUCT) {}
protected:
	BOOL OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result) override;
};

class CEdit : public CWnd
{
	DECLARE_DYNAMIC(CEdit)
public:
	using CWnd::Create;
	virtual BOOL Create(DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::Create(_T("EDIT"), nullptr, style, rect, parent, id); }
	BOOL CanUndo() const { return static_cast<BOOL>(SendMessage(EM_CANUNDO)); }
	int GetLineCount() const { return static_cast<int>(SendMessage(EM_GETLINECOUNT)); }
	BOOL GetModify() const { return static_cast<BOOL>(SendMessage(EM_GETMODIFY)); }
	void SetModify(BOOL modified = TRUE) { SendMessage(EM_SETMODIFY, modified); }
	void GetRect(LPRECT rect) const { SendMessage(EM_GETRECT, 0, reinterpret_cast<LPARAM>(rect)); }
	void SetRect(LPCRECT rect) { SendMessage(EM_SETRECT, 0, reinterpret_cast<LPARAM>(rect)); }
	DWORD GetSel() const { return static_cast<DWORD>(SendMessage(EM_GETSEL)); }
	void GetSel(int &start, int &end) const { SendMessage(EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end)); }
	void SetSel(DWORD selection, BOOL noScroll = FALSE) { SetSel(LOWORD(selection), HIWORD(selection), noScroll); }
	void SetSel(int start, int end, BOOL noScroll = FALSE) { SendMessage(EM_SETSEL, start, end); if(!noScroll) SendMessage(EM_SCROLLCARET); }
	void LimitText(int chars = 0) { SendMessage(EM_LIMITTEXT, chars); }
	void SetLimitText(UINT chars) { SendMessage(EM_SETLIMITTEXT, chars); }
	UINT GetLimitText() const { return static_cast<UINT>(SendMessage(EM_GETLIMITTEXT)); }
	int LineFromChar(int index = -1) const { return static_cast<int>(SendMessage(EM_LINEFROMCHAR, index)); }
	int LineIndex(int line = -1) const { return static_cast<int>(SendMessage(EM_LINEINDEX, line)); }
	int LineLength(int line = -1) const { return static_cast<int>(SendMessage(EM_LINELENGTH, line)); }
	int GetLine(int index, LPTSTR text, int maxLength) const { *reinterpret_cast<WORD *>(text) = static_cast<WORD>(maxLength); return static_cast<int>(SendMessage(EM_GETLINE, index, reinterpret_cast<LPARAM>(text))); }
	void LineScroll(int lines, int chars = 0) { SendMessage(EM_LINESCROLL, chars, lines); }
	int GetFirstVisibleLine() const { return static_cast<int>(SendMessage(EM_GETFIRSTVISIBLELINE)); }
	void ReplaceSel(LPCTSTR text, BOOL canUndo = FALSE) { SendMessage(EM_REPLACESEL, canUndo, reinterpret_cast<LPARAM>(text)); }
	void SetPasswordChar(TCHAR c) { SendMessage(EM_SETPASSWORDCHAR, c); }
	BOOL SetReadOnly(BOOL readOnly = TRUE) { return static_cast<BOOL>(SendMessage(EM_SETREADONLY, readOnly)); }
	void SetMargins(UINT left, UINT right) { SendMessage(EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(left, right)); }
	DWORD GetMargins() const { return static_cast<DWORD>(SendMessage(EM_GETMARGINS)); }
	BOOL FmtLines(BOOL addEOL) { return static_cast<BOOL>(SendMessage(EM_FMTLINES, addEOL)); }
	void SetTabStops() { SendMessage(EM_SETTABSTOPS); }
	BOOL SetTabStops(const int &stops) { return static_cast<BOOL>(SendMessage(EM_SETTABSTOPS, 1, reinterpret_cast<LPARAM>(&stops))); }
	BOOL Undo() { return static_cast<BOOL>(SendMessage(EM_UNDO)); }
	void EmptyUndoBuffer() { SendMessage(EM_EMPTYUNDOBUFFER); }
	void Clear() { SendMessage(WM_CLEAR); }
	void Copy() { SendMessage(WM_COPY); }
	void Cut() { SendMessage(WM_CUT); }
	void Paste() { SendMessage(WM_PASTE); }
	BOOL SetCueBanner(LPCWSTR text, BOOL drawIfFocused = FALSE) { return static_cast<BOOL>(SendMessage(EM_SETCUEBANNER, drawIfFocused, reinterpret_cast<LPARAM>(text))); }
	CPoint PosFromChar(UINT index) const { const DWORD p = static_cast<DWORD>(SendMessage(EM_POSFROMCHAR, index)); return CPoint(static_cast<short>(LOWORD(p)), static_cast<short>(HIWORD(p))); }
	int CharFromPos(CPoint p) const { return static_cast<int>(SendMessage(EM_CHARFROMPOS, 0, MAKELPARAM(p.x, p.y))); }
};

class CListBox : public CWnd
{
	DECLARE_DYNAMIC(CListBox)
public:
	using CWnd::Create;
	virtual BOOL Create(DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::Create(_T("LISTBOX"), nullptr, style, rect, parent, id); }
	int GetCount() const { return static_cast<int>(SendMessage(LB_GETCOUNT)); }
	int GetTopIndex() const { return static_cast<int>(SendMessage(LB_GETTOPINDEX)); }
	int SetTopIndex(int index) { return static_cast<int>(SendMessage(LB_SETTOPINDEX, index)); }
	int GetCurSel() const { return static_cast<int>(SendMessage(LB_GETCURSEL)); }
	int SetCurSel(int index) { return static_cast<int>(SendMessage(LB_SETCURSEL, index)); }
	int GetSel(int index) const { return static_cast<int>(SendMessage(LB_GETSEL, index)); }
	int SetSel(int index, BOOL select = TRUE) { return static_cast<int>(SendMessage(LB_SETSEL, select, index)); }
	int GetSelCount() const { return static_cast<int>(SendMessage(LB_GETSELCOUNT)); }
	int GetSelItems(int maxItems, LPINT items) const { return static_cast<int>(SendMessage(LB_GETSELITEMS, maxItems, reinterpret_cast<LPARAM>(items))); }
	int SelItemRange(BOOL select, int first, int last) { return select ? static_cast<int>(SendMessage(LB_SELITEMRANGEEX, first, last)) : static_cast<int>(SendMessage(LB_SELITEMRANGEEX, last, first)); }
	int GetCaretIndex() const { return static_cast<int>(SendMessage(LB_GETCARETINDEX)); }
	int SetCaretIndex(int index, BOOL scroll = TRUE) { return static_cast<int>(SendMessage(LB_SETCARETINDEX, index, MAKELONG(scroll, 0))); }
	DWORD_PTR GetItemData(int index) const { return SendMessage(LB_GETITEMDATA, index); }
	int SetItemData(int index, DWORD_PTR data) { return static_cast<int>(SendMessage(LB_SETITEMDATA, index, data)); }
	void *GetItemDataPtr(int index) const { return reinterpret_cast<void *>(SendMessage(LB_GETITEMDATA, index)); }
	int SetItemDataPtr(int index, void *data) { return SetItemData(index, reinterpret_cast<DWORD_PTR>(data)); }
	int GetItemRect(int index, LPRECT rect) const { return static_cast<int>(SendMessage(LB_GETITEMRECT, index, reinterpret_cast<LPARAM>(rect))); }
	int GetText(int index, LPTSTR text) const { return static_cast<int>(SendMessage(LB_GETTEXT, index, reinterpret_cast<LPARAM>(text))); }
	void GetText(int index, CString &text) const;
	int GetTextLen(int index) const { return static_cast<int>(SendMessage(LB_GETTEXTLEN, index)); }
	void SetColumnWidth(int width) { SendMessage(LB_SETCOLUMNWIDTH, width); }
	int SetItemHeight(int index, UINT height) { return static_cast<int>(SendMessage(LB_SETITEMHEIGHT, index, MAKELONG(height, 0))); }
	int GetItemHeight(int index) const { return static_cast<int>(SendMessage(LB_GETITEMHEIGHT, index)); }
	void SetHorizontalExtent(int extent) { SendMessage(LB_SETHORIZONTALEXTENT, extent); }
	int InitStorage(int items, UINT bytes) { return static_cast<int>(SendMessage(LB_INITSTORAGE, items, bytes)); }
	UINT ItemFromPoint(CPoint p, BOOL &outside) const { const DWORD r = static_cast<DWORD>(SendMessage(LB_ITEMFROMPOINT, 0, MAKELPARAM(p.x, p.y))); outside = HIWORD(r) != 0; return LOWORD(r); }
	int AddString(LPCTSTR text) { return static_cast<int>(SendMessage(LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text))); }
	int DeleteString(UINT index) { return static_cast<int>(SendMessage(LB_DELETESTRING, index)); }
	int InsertString(int index, LPCTSTR text) { return static_cast<int>(SendMessage(LB_INSERTSTRING, index, reinterpret_cast<LPARAM>(text))); }
	void ResetContent() { SendMessage(LB_RESETCONTENT); }
	int FindString(int start, LPCTSTR text) const { return static_cast<int>(SendMessage(LB_FINDSTRING, start, reinterpret_cast<LPARAM>(text))); }
	int FindStringExact(int start, LPCTSTR text) const { return static_cast<int>(SendMessage(LB_FINDSTRINGEXACT, start, reinterpret_cast<LPARAM>(text))); }
	int SelectString(int start, LPCTSTR text) { return static_cast<int>(SendMessage(LB_SELECTSTRING, start, reinterpret_cast<LPARAM>(text))); }
	virtual void DrawItem(LPDRAWITEMSTRUCT) {}
	virtual void MeasureItem(LPMEASUREITEMSTRUCT) {}
protected:
	BOOL OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result) override;
};

#define CLBN_CHKCHANGE 40

// Список с галочками: сам рисует строки, галочки хранит у себя.
class CCheckListBox : public CListBox
{
	DECLARE_DYNAMIC(CCheckListBox)
public:
	CCheckListBox() = default;
	void SetCheckStyle(UINT style) { m_checkStyle = style; }
	UINT GetCheckStyle() const { return m_checkStyle; }
	void SetCheck(int index, int check);
	int GetCheck(int index) const;
	void Enable(int index, BOOL enabled = TRUE);
	BOOL IsEnabled(int index) const;
	void DrawItem(LPDRAWITEMSTRUCT dis) override;
	void MeasureItem(LPMEASUREITEMSTRUCT mis) override;
	void PreSubclassWindow() override;
protected:
	struct Item { int check = 0; bool enabled = true; };
	LRESULT WindowProc(UINT message, WPARAM wParam, LPARAM lParam) override;
	BOOL OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result) override;
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint point) { OnLButtonDown(flags, point); }
	afx_msg void OnKeyDown(UINT key, UINT repeat, UINT flags);
	CRect CheckRect(const CRect &item) const;
	int BoxSize() const;
	int TextHeight() const;
	int RowHeight() const;
	void Toggle(int index);
	std::vector<Item> m_items;
	UINT m_checkStyle = BS_AUTOCHECKBOX;
	DECLARE_MESSAGE_MAP()
};

class CComboBox : public CWnd
{
	DECLARE_DYNAMIC(CComboBox)
public:
	using CWnd::Create;
	virtual BOOL Create(DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::Create(_T("COMBOBOX"), nullptr, style, rect, parent, id); }
	int GetCount() const { return static_cast<int>(SendMessage(CB_GETCOUNT)); }
	int GetCurSel() const { return static_cast<int>(SendMessage(CB_GETCURSEL)); }
	int SetCurSel(int index) { return static_cast<int>(SendMessage(CB_SETCURSEL, index)); }
	DWORD GetEditSel() const { return static_cast<DWORD>(SendMessage(CB_GETEDITSEL)); }
	BOOL SetEditSel(int start, int end) { return static_cast<BOOL>(SendMessage(CB_SETEDITSEL, 0, MAKELPARAM(start, end))); }
	BOOL LimitText(int chars) { return static_cast<BOOL>(SendMessage(CB_LIMITTEXT, chars)); }
	DWORD_PTR GetItemData(int index) const { return SendMessage(CB_GETITEMDATA, index); }
	int SetItemData(int index, DWORD_PTR data) { return static_cast<int>(SendMessage(CB_SETITEMDATA, index, data)); }
	void *GetItemDataPtr(int index) const { return reinterpret_cast<void *>(SendMessage(CB_GETITEMDATA, index)); }
	int SetItemDataPtr(int index, void *data) { return SetItemData(index, reinterpret_cast<DWORD_PTR>(data)); }
	int GetLBText(int index, LPTSTR text) const { return static_cast<int>(SendMessage(CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(text))); }
	void GetLBText(int index, CString &text) const;
	int GetLBTextLen(int index) const { return static_cast<int>(SendMessage(CB_GETLBTEXTLEN, index)); }
	int SetItemHeight(int index, UINT height) { return static_cast<int>(SendMessage(CB_SETITEMHEIGHT, index, MAKELONG(height, 0))); }
	int GetItemHeight(int index) const { return static_cast<int>(SendMessage(CB_GETITEMHEIGHT, index)); }
	void ShowDropDown(BOOL show = TRUE) { SendMessage(CB_SHOWDROPDOWN, show); }
	BOOL GetDroppedState() const { return static_cast<BOOL>(SendMessage(CB_GETDROPPEDSTATE)); }
	void GetDroppedControlRect(LPRECT rect) const { SendMessage(CB_GETDROPPEDCONTROLRECT, 0, reinterpret_cast<LPARAM>(rect)); }
	int GetDroppedWidth() const { return static_cast<int>(SendMessage(CB_GETDROPPEDWIDTH)); }
	int SetDroppedWidth(UINT width) { return static_cast<int>(SendMessage(CB_SETDROPPEDWIDTH, width)); }
	int SetMinVisibleItems(int items) { return static_cast<int>(SendMessage(CB_SETMINVISIBLE, items)); }
	int GetTopIndex() const { return static_cast<int>(SendMessage(CB_GETTOPINDEX)); }
	int SetTopIndex(int index) { return static_cast<int>(SendMessage(CB_SETTOPINDEX, index)); }
	int InitStorage(int items, UINT bytes) { return static_cast<int>(SendMessage(CB_INITSTORAGE, items, bytes)); }
	void SetHorizontalExtent(UINT extent) { SendMessage(CB_SETHORIZONTALEXTENT, extent); }
	BOOL GetComboBoxInfo(PCOMBOBOXINFO info) const { return ::GetComboBoxInfo(m_hWnd, info); }
	BOOL SetCueBanner(LPCWSTR text) { return static_cast<BOOL>(SendMessage(CB_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(text))); }
	int AddString(LPCTSTR text) { return static_cast<int>(SendMessage(CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text))); }
	int DeleteString(UINT index) { return static_cast<int>(SendMessage(CB_DELETESTRING, index)); }
	int InsertString(int index, LPCTSTR text) { return static_cast<int>(SendMessage(CB_INSERTSTRING, index, reinterpret_cast<LPARAM>(text))); }
	void ResetContent() { SendMessage(CB_RESETCONTENT); }
	int FindString(int start, LPCTSTR text) const { return static_cast<int>(SendMessage(CB_FINDSTRING, start, reinterpret_cast<LPARAM>(text))); }
	int FindStringExact(int start, LPCTSTR text) const { return static_cast<int>(SendMessage(CB_FINDSTRINGEXACT, start, reinterpret_cast<LPARAM>(text))); }
	int SelectString(int start, LPCTSTR text) { return static_cast<int>(SendMessage(CB_SELECTSTRING, start, reinterpret_cast<LPARAM>(text))); }
	void Clear() { SendMessage(WM_CLEAR); }
	void Copy() { SendMessage(WM_COPY); }
	void Cut() { SendMessage(WM_CUT); }
	void Paste() { SendMessage(WM_PASTE); }
	virtual void DrawItem(LPDRAWITEMSTRUCT) {}
	virtual void MeasureItem(LPMEASUREITEMSTRUCT) {}
protected:
	BOOL OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result) override;
};

// Список с картинками: окно класса ComboBoxEx32, настоящий ComboBox лежит внутри него.
class CComboBoxEx : public CComboBox
{
	DECLARE_DYNAMIC(CComboBoxEx)
public:
	int InsertItem(const COMBOBOXEXITEM *item) { return static_cast<int>(SendMessage(CBEM_INSERTITEM, 0, reinterpret_cast<LPARAM>(item))); }
	BOOL GetItem(COMBOBOXEXITEM *item) { return static_cast<BOOL>(SendMessage(CBEM_GETITEM, 0, reinterpret_cast<LPARAM>(item))); }
	BOOL SetItem(const COMBOBOXEXITEM *item) { return static_cast<BOOL>(SendMessage(CBEM_SETITEM, 0, reinterpret_cast<LPARAM>(item))); }
	int DeleteItem(int index) { return static_cast<int>(SendMessage(CBEM_DELETEITEM, index)); }
	CImageList *SetImageList(CImageList *list) { return CImageList::FromHandle(reinterpret_cast<HIMAGELIST>(SendMessage(CBEM_SETIMAGELIST, 0, reinterpret_cast<LPARAM>(list->GetSafeHandle())))); }
};

class CScrollBar : public CWnd
{
	DECLARE_DYNAMIC(CScrollBar)
public:
	using CWnd::Create;
	virtual BOOL Create(DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::Create(_T("SCROLLBAR"), nullptr, style, rect, parent, id); }
	int GetScrollPos() const { return ::GetScrollPos(m_hWnd, SB_CTL); }
	int SetScrollPos(int pos, BOOL redraw = TRUE) { return ::SetScrollPos(m_hWnd, SB_CTL, pos, redraw); }
	void GetScrollRange(LPINT minPos, LPINT maxPos) const { ::GetScrollRange(m_hWnd, SB_CTL, minPos, maxPos); }
	void SetScrollRange(int minPos, int maxPos, BOOL redraw = TRUE) { ::SetScrollRange(m_hWnd, SB_CTL, minPos, maxPos, redraw); }
	BOOL SetScrollInfo(LPSCROLLINFO info, BOOL redraw = TRUE) { info->cbSize = sizeof(*info); ::SetScrollInfo(m_hWnd, SB_CTL, info, redraw); return TRUE; }
	BOOL GetScrollInfo(LPSCROLLINFO info, UINT mask = SIF_ALL) { info->cbSize = sizeof(*info); info->fMask = mask; return ::GetScrollInfo(m_hWnd, SB_CTL, info); }
	int GetScrollLimit();
	BOOL EnableScrollBar(UINT flags = ESB_ENABLE_BOTH) { return ::EnableScrollBar(m_hWnd, SB_CTL, flags); }
};

class CSliderCtrl : public CWnd
{
	DECLARE_DYNAMIC(CSliderCtrl)
public:
	using CWnd::Create;
	virtual BOOL Create(DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::Create(TRACKBAR_CLASS, nullptr, style, rect, parent, id); }
	using CWnd::CreateEx;
	BOOL CreateEx(DWORD exStyle, DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::CreateEx(exStyle, TRACKBAR_CLASS, nullptr, style, rect, parent, id); }
	int GetLineSize() const { return static_cast<int>(SendMessage(TBM_GETLINESIZE)); }
	int SetLineSize(int size) { return static_cast<int>(SendMessage(TBM_SETLINESIZE, 0, size)); }
	int GetPageSize() const { return static_cast<int>(SendMessage(TBM_GETPAGESIZE)); }
	int SetPageSize(int size) { return static_cast<int>(SendMessage(TBM_SETPAGESIZE, 0, size)); }
	int GetRangeMin() const { return static_cast<int>(SendMessage(TBM_GETRANGEMIN)); }
	int GetRangeMax() const { return static_cast<int>(SendMessage(TBM_GETRANGEMAX)); }
	void GetRange(int &minPos, int &maxPos) const { minPos = GetRangeMin(); maxPos = GetRangeMax(); }
	void SetRangeMin(int pos, BOOL redraw = FALSE) { SendMessage(TBM_SETRANGEMIN, redraw, pos); }
	void SetRangeMax(int pos, BOOL redraw = FALSE) { SendMessage(TBM_SETRANGEMAX, redraw, pos); }
	void SetRange(int minPos, int maxPos, BOOL redraw = FALSE) { SetRangeMin(minPos, redraw); SetRangeMax(maxPos, redraw); }
	int GetPos() const { return static_cast<int>(SendMessage(TBM_GETPOS)); }
	void SetPos(int pos) { SendMessage(TBM_SETPOS, TRUE, pos); }
	void GetSelection(int &start, int &end) const { start = static_cast<int>(SendMessage(TBM_GETSELSTART)); end = static_cast<int>(SendMessage(TBM_GETSELEND)); }
	void SetSelection(int start, int end) { SendMessage(TBM_SETSELSTART, 0, start); SendMessage(TBM_SETSELEND, 0, end); }
	void ClearSel(BOOL redraw = FALSE) { SendMessage(TBM_CLEARSEL, redraw); }
	void GetChannelRect(LPRECT rect) const { SendMessage(TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(rect)); }
	void GetThumbRect(LPRECT rect) const { SendMessage(TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(rect)); }
	UINT GetNumTics() const { return static_cast<UINT>(SendMessage(TBM_GETNUMTICS)); }
	BOOL SetTic(int tic) { return static_cast<BOOL>(SendMessage(TBM_SETTIC, 0, tic)); }
	void SetTicFreq(int freq) { SendMessage(TBM_SETTICFREQ, freq); }
	void ClearTics(BOOL redraw = FALSE) { SendMessage(TBM_CLEARTICS, redraw); }
	CWnd *SetBuddy(CWnd *buddy, BOOL left = TRUE) { return FromHandle(reinterpret_cast<HWND>(SendMessage(TBM_SETBUDDY, left, reinterpret_cast<LPARAM>(buddy ? buddy->m_hWnd : nullptr)))); }
};

class CSpinButtonCtrl : public CWnd
{
	DECLARE_DYNAMIC(CSpinButtonCtrl)
public:
	using CWnd::Create;
	virtual BOOL Create(DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::Create(UPDOWN_CLASS, nullptr, style, rect, parent, id); }
	using CWnd::CreateEx;
	BOOL CreateEx(DWORD exStyle, DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::CreateEx(exStyle, UPDOWN_CLASS, nullptr, style, rect, parent, id); }
	BOOL SetAccel(int count, UDACCEL *accel) { return static_cast<BOOL>(SendMessage(UDM_SETACCEL, count, reinterpret_cast<LPARAM>(accel))); }
	int SetBase(int base) { return static_cast<int>(SendMessage(UDM_SETBASE, base)); }
	CWnd *SetBuddy(CWnd *buddy) { return FromHandle(reinterpret_cast<HWND>(SendMessage(UDM_SETBUDDY, reinterpret_cast<WPARAM>(buddy ? buddy->m_hWnd : nullptr)))); }
	CWnd *GetBuddy() const { return FromHandle(reinterpret_cast<HWND>(SendMessage(UDM_GETBUDDY))); }
	int SetPos(int pos) { return static_cast<short>(LOWORD(SendMessage(UDM_SETPOS, 0, MAKELPARAM(pos, 0)))); }
	int GetPos() const { return static_cast<short>(LOWORD(SendMessage(UDM_GETPOS))); }
	int SetPos32(int pos) { return static_cast<int>(SendMessage(UDM_SETPOS32, 0, pos)); }
	int GetPos32(LPBOOL error = nullptr) const { return static_cast<int>(SendMessage(UDM_GETPOS32, 0, reinterpret_cast<LPARAM>(error))); }
	void SetRange(short lower, short upper) { SendMessage(UDM_SETRANGE, 0, MAKELPARAM(upper, lower)); }
	void SetRange32(int lower, int upper) { SendMessage(UDM_SETRANGE32, lower, upper); }
	void GetRange32(int &lower, int &upper) const { SendMessage(UDM_GETRANGE32, reinterpret_cast<WPARAM>(&lower), reinterpret_cast<LPARAM>(&upper)); }
	void GetRange(int &lower, int &upper) const { const DWORD r = static_cast<DWORD>(SendMessage(UDM_GETRANGE)); lower = static_cast<short>(HIWORD(r)); upper = static_cast<short>(LOWORD(r)); }
};

class CProgressCtrl : public CWnd
{
	DECLARE_DYNAMIC(CProgressCtrl)
public:
	void SetRange32(int lower, int upper) { SendMessage(PBM_SETRANGE32, lower, upper); }
	int SetPos(int pos) { return static_cast<int>(SendMessage(PBM_SETPOS, pos)); }
	int GetPos() const { return static_cast<int>(SendMessage(PBM_GETPOS)); }
};

class CHotKeyCtrl : public CWnd
{
	DECLARE_DYNAMIC(CHotKeyCtrl)
public:
	static CString GetKeyName(UINT vk, BOOL extended);
};

class CToolTipCtrl : public CWnd
{
	DECLARE_DYNAMIC(CToolTipCtrl)
public:
	using CWnd::Create;
	virtual BOOL Create(CWnd *parent, DWORD style = 0);
	void Activate(BOOL activate) { SendMessage(TTM_ACTIVATE, activate); }
	BOOL AddTool(CWnd *wnd, LPCTSTR text = LPSTR_TEXTCALLBACK, LPCRECT rect = nullptr, UINT_PTR id = 0);
	BOOL AddTool(CWnd *wnd, UINT textID, LPCRECT rect = nullptr, UINT_PTR id = 0) { return AddTool(wnd, MAKEINTRESOURCE(textID), rect, id); }
	void DelTool(CWnd *wnd, UINT_PTR id = 0);
	void UpdateTipText(LPCTSTR text, CWnd *wnd, UINT_PTR id = 0);
	int GetToolCount() const { return static_cast<int>(SendMessage(TTM_GETTOOLCOUNT)); }
	int SetMaxTipWidth(int width) { return static_cast<int>(SendMessage(TTM_SETMAXTIPWIDTH, 0, width)); }
	void SetDelayTime(UINT delay) { SendMessage(TTM_SETDELAYTIME, 0, delay); }
	void SetDelayTime(DWORD type, int time) { SendMessage(TTM_SETDELAYTIME, type, MAKELPARAM(time, 0)); }
	void SetTipBkColor(COLORREF color) { SendMessage(TTM_SETTIPBKCOLOR, color); }
	void SetTipTextColor(COLORREF color) { SendMessage(TTM_SETTIPTEXTCOLOR, color); }
	BOOL SetTitle(UINT icon, LPCTSTR title) { return static_cast<BOOL>(SendMessage(TTM_SETTITLE, icon, reinterpret_cast<LPARAM>(title))); }
	void Pop() { SendMessage(TTM_POP); }
	void Update() { SendMessage(TTM_UPDATE); }
	void RelayEvent(LPMSG msg) { SendMessage(TTM_RELAYEVENT, 0, reinterpret_cast<LPARAM>(msg)); }
};

class CTabCtrl : public CWnd
{
	DECLARE_DYNAMIC(CTabCtrl)
public:
	using CWnd::Create;
	virtual BOOL Create(DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::Create(WC_TABCONTROL, nullptr, style, rect, parent, id); }
	CImageList *SetImageList(CImageList *list) { return CImageList::FromHandle(reinterpret_cast<HIMAGELIST>(SendMessage(TCM_SETIMAGELIST, 0, reinterpret_cast<LPARAM>(list->GetSafeHandle())))); }
	CImageList *GetImageList() const { return CImageList::FromHandle(reinterpret_cast<HIMAGELIST>(SendMessage(TCM_GETIMAGELIST))); }
	int GetItemCount() const { return static_cast<int>(SendMessage(TCM_GETITEMCOUNT)); }
	BOOL GetItem(int index, TCITEM *item) const { return static_cast<BOOL>(SendMessage(TCM_GETITEM, index, reinterpret_cast<LPARAM>(item))); }
	BOOL SetItem(int index, TCITEM *item) { return static_cast<BOOL>(SendMessage(TCM_SETITEM, index, reinterpret_cast<LPARAM>(item))); }
	BOOL GetItemRect(int index, LPRECT rect) const { return static_cast<BOOL>(SendMessage(TCM_GETITEMRECT, index, reinterpret_cast<LPARAM>(rect))); }
	int GetCurSel() const { return static_cast<int>(SendMessage(TCM_GETCURSEL)); }
	int SetCurSel(int index) { return static_cast<int>(SendMessage(TCM_SETCURSEL, index)); }
	int HitTest(TCHITTESTINFO *info) const { return static_cast<int>(SendMessage(TCM_HITTEST, 0, reinterpret_cast<LPARAM>(info))); }
	LONG InsertItem(int index, TCITEM *item) { return static_cast<LONG>(SendMessage(TCM_INSERTITEM, index, reinterpret_cast<LPARAM>(item))); }
	LONG InsertItem(int index, LPCTSTR text) { return InsertItem(TCIF_TEXT, index, text, 0, 0); }
	LONG InsertItem(int index, LPCTSTR text, int image) { return InsertItem(TCIF_TEXT | TCIF_IMAGE, index, text, image, 0); }
	LONG InsertItem(UINT mask, int index, LPCTSTR text, int image, LPARAM param, DWORD state = 0, DWORD stateMask = 0);
	BOOL DeleteItem(int index) { return static_cast<BOOL>(SendMessage(TCM_DELETEITEM, index)); }
	BOOL DeleteAllItems() { return static_cast<BOOL>(SendMessage(TCM_DELETEALLITEMS)); }
	void AdjustRect(BOOL larger, LPRECT rect) { SendMessage(TCM_ADJUSTRECT, larger, reinterpret_cast<LPARAM>(rect)); }
	CSize SetItemSize(CSize size) { const DWORD r = static_cast<DWORD>(SendMessage(TCM_SETITEMSIZE, 0, MAKELPARAM(size.cx, size.cy))); return CSize(LOWORD(r), HIWORD(r)); }
	void SetPadding(CSize size) { SendMessage(TCM_SETPADDING, 0, MAKELPARAM(size.cx, size.cy)); }
};

class CListCtrl : public CWnd
{
	DECLARE_DYNAMIC(CListCtrl)
public:
	using CWnd::Create;
	virtual BOOL Create(DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::Create(WC_LISTVIEW, nullptr, style, rect, parent, id); }
	COLORREF GetBkColor() const { return static_cast<COLORREF>(SendMessage(LVM_GETBKCOLOR)); }
	COLORREF GetTextColor() const { return static_cast<COLORREF>(SendMessage(LVM_GETTEXTCOLOR)); }
	BOOL SetBkColor(COLORREF color) { return static_cast<BOOL>(SendMessage(LVM_SETBKCOLOR, 0, color)); }
	BOOL SetTextColor(COLORREF color) { return static_cast<BOOL>(SendMessage(LVM_SETTEXTCOLOR, 0, color)); }
	BOOL SetTextBkColor(COLORREF color) { return static_cast<BOOL>(SendMessage(LVM_SETTEXTBKCOLOR, 0, color)); }
	CImageList *SetImageList(CImageList *list, int type) { return CImageList::FromHandle(reinterpret_cast<HIMAGELIST>(SendMessage(LVM_SETIMAGELIST, type, reinterpret_cast<LPARAM>(list->GetSafeHandle())))); }
	int GetItemCount() const { return static_cast<int>(SendMessage(LVM_GETITEMCOUNT)); }
	void SetItemCount(int count) { SendMessage(LVM_SETITEMCOUNT, count); }
	void SetItemCountEx(int count, DWORD flags = LVSICF_NOINVALIDATEALL) { SendMessage(LVM_SETITEMCOUNT, count, flags); }
	BOOL GetItem(LVITEM *item) const { return static_cast<BOOL>(SendMessage(LVM_GETITEM, 0, reinterpret_cast<LPARAM>(item))); }
	BOOL SetItem(const LVITEM *item) { return static_cast<BOOL>(SendMessage(LVM_SETITEM, 0, reinterpret_cast<LPARAM>(item))); }
	BOOL SetItem(int row, int column, UINT mask, LPCTSTR text, int image, UINT state, UINT stateMask, LPARAM param);
	UINT GetItemState(int row, UINT mask) const { return static_cast<UINT>(SendMessage(LVM_GETITEMSTATE, row, mask)); }
	BOOL SetItemState(int row, UINT state, UINT mask);
	CString GetItemText(int row, int column) const;
	int GetItemText(int row, int column, LPTSTR text, int length) const;
	BOOL SetItemText(int row, int column, LPCTSTR text);
	DWORD_PTR GetItemData(int row) const;
	BOOL SetItemData(int row, DWORD_PTR data);
	int GetNextItem(int row, int flags) const { return static_cast<int>(SendMessage(LVM_GETNEXTITEM, row, MAKELPARAM(flags, 0))); }
	POSITION GetFirstSelectedItemPosition() const { return reinterpret_cast<POSITION>(static_cast<INT_PTR>(1 + GetNextItem(-1, LVNI_SELECTED))); }
	int GetNextSelectedItem(POSITION &pos) const { const int row = static_cast<int>(reinterpret_cast<INT_PTR>(pos)) - 1; pos = reinterpret_cast<POSITION>(static_cast<INT_PTR>(1 + GetNextItem(row, LVNI_SELECTED))); return row; }
	BOOL GetItemRect(int row, LPRECT rect, UINT code) const { rect->left = code; return static_cast<BOOL>(SendMessage(LVM_GETITEMRECT, row, reinterpret_cast<LPARAM>(rect))); }
	BOOL GetSubItemRect(int row, int column, int area, CRect &rect) const { rect.top = column; rect.left = area; return static_cast<BOOL>(SendMessage(LVM_GETSUBITEMRECT, row, reinterpret_cast<LPARAM>(&rect))); }
	BOOL GetViewRect(LPRECT rect) const { return static_cast<BOOL>(SendMessage(LVM_GETVIEWRECT, 0, reinterpret_cast<LPARAM>(rect))); }
	int HitTest(LVHITTESTINFO *info) const { return static_cast<int>(SendMessage(LVM_HITTEST, 0, reinterpret_cast<LPARAM>(info))); }
	int SubItemHitTest(LVHITTESTINFO *info) { return static_cast<int>(SendMessage(LVM_SUBITEMHITTEST, 0, reinterpret_cast<LPARAM>(info))); }
	BOOL EnsureVisible(int row, BOOL partialOK) { return static_cast<BOOL>(SendMessage(LVM_ENSUREVISIBLE, row, partialOK)); }
	BOOL Scroll(CSize size) { return static_cast<BOOL>(SendMessage(LVM_SCROLL, size.cx, size.cy)); }
	int GetTopIndex() const { return static_cast<int>(SendMessage(LVM_GETTOPINDEX)); }
	int GetCountPerPage() const { return static_cast<int>(SendMessage(LVM_GETCOUNTPERPAGE)); }
	BOOL RedrawItems(int first, int last) { return static_cast<BOOL>(SendMessage(LVM_REDRAWITEMS, first, last)); }
	BOOL Update(int row) { return static_cast<BOOL>(SendMessage(LVM_UPDATE, row)); }
	BOOL Arrange(UINT code) { return static_cast<BOOL>(SendMessage(LVM_ARRANGE, code)); }
	CEdit *EditLabel(int row) { return reinterpret_cast<CEdit *>(FromHandle(reinterpret_cast<HWND>(SendMessage(LVM_EDITLABEL, row)))); }
	CEdit *GetEditControl() const { return reinterpret_cast<CEdit *>(FromHandle(reinterpret_cast<HWND>(SendMessage(LVM_GETEDITCONTROL)))); }
	BOOL GetColumn(int column, LVCOLUMN *info) const { return static_cast<BOOL>(SendMessage(LVM_GETCOLUMN, column, reinterpret_cast<LPARAM>(info))); }
	BOOL SetColumn(int column, const LVCOLUMN *info) { return static_cast<BOOL>(SendMessage(LVM_SETCOLUMN, column, reinterpret_cast<LPARAM>(info))); }
	int InsertColumn(int column, const LVCOLUMN *info) { return static_cast<int>(SendMessage(LVM_INSERTCOLUMN, column, reinterpret_cast<LPARAM>(info))); }
	int InsertColumn(int column, LPCTSTR heading, int format = LVCFMT_LEFT, int width = -1, int subItem = -1);
	BOOL DeleteColumn(int column) { return static_cast<BOOL>(SendMessage(LVM_DELETECOLUMN, column)); }
	int GetColumnWidth(int column) const { return static_cast<int>(SendMessage(LVM_GETCOLUMNWIDTH, column)); }
	BOOL SetColumnWidth(int column, int width) { return static_cast<BOOL>(SendMessage(LVM_SETCOLUMNWIDTH, column, MAKELPARAM(width, 0))); }
	int InsertItem(const LVITEM *item) { return static_cast<int>(SendMessage(LVM_INSERTITEM, 0, reinterpret_cast<LPARAM>(item))); }
	int InsertItem(int row, LPCTSTR text) { return InsertItem(LVIF_TEXT, row, text, 0, 0, 0, 0); }
	int InsertItem(int row, LPCTSTR text, int image) { return InsertItem(LVIF_TEXT | LVIF_IMAGE, row, text, 0, 0, image, 0); }
	int InsertItem(UINT mask, int row, LPCTSTR text, UINT state, UINT stateMask, int image, LPARAM param);
	BOOL DeleteItem(int row) { return static_cast<BOOL>(SendMessage(LVM_DELETEITEM, row)); }
	BOOL DeleteAllItems() { return static_cast<BOOL>(SendMessage(LVM_DELETEALLITEMS)); }
	UINT GetSelectedCount() const { return static_cast<UINT>(SendMessage(LVM_GETSELECTEDCOUNT)); }
	int GetSelectionMark() { return static_cast<int>(SendMessage(LVM_GETSELECTIONMARK)); }
	int SetSelectionMark(int row) { return static_cast<int>(SendMessage(LVM_SETSELECTIONMARK, 0, row)); }
	DWORD GetExtendedStyle() { return static_cast<DWORD>(SendMessage(LVM_GETEXTENDEDLISTVIEWSTYLE)); }
	DWORD SetExtendedStyle(DWORD style) { return static_cast<DWORD>(SendMessage(LVM_SETEXTENDEDLISTVIEWSTYLE, 0, style)); }
	BOOL GetCheck(int row) const { return ((GetItemState(row, LVIS_STATEIMAGEMASK) >> 12) - 1) == 1; }
	BOOL SetCheck(int row, BOOL check = TRUE) { return SetItemState(row, INDEXTOSTATEIMAGEMASK(check ? 2 : 1), LVIS_STATEIMAGEMASK); }
	BOOL SortItems(PFNLVCOMPARE compare, DWORD_PTR data) { return static_cast<BOOL>(SendMessage(LVM_SORTITEMS, data, reinterpret_cast<LPARAM>(compare))); }
	LRESULT EnableGroupView(BOOL enable) { return SendMessage(LVM_ENABLEGROUPVIEW, enable); }
	LRESULT InsertGroup(int index, LVGROUP *group) { return SendMessage(LVM_INSERTGROUP, index, reinterpret_cast<LPARAM>(group)); }
	int SetGroupInfo(int groupID, LVGROUP *group) { return static_cast<int>(SendMessage(LVM_SETGROUPINFO, groupID, reinterpret_cast<LPARAM>(group))); }
	void RemoveAllGroups() { SendMessage(LVM_REMOVEALLGROUPS); }
	HWND GetHeaderCtrl() const { return reinterpret_cast<HWND>(SendMessage(LVM_GETHEADER)); }
	virtual void DrawItem(LPDRAWITEMSTRUCT) {}
protected:
	BOOL OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result) override;
};

// Список с цветными ячейками и сортировкой по заголовку.
class CMFCListCtrl : public CListCtrl
{
	DECLARE_DYNAMIC(CMFCListCtrl)
public:
	virtual void Sort(int column, BOOL ascending = TRUE, BOOL add = FALSE);
	void SetSortColumn(int column, BOOL ascending = TRUE, BOOL = FALSE) { m_sortColumn = column; m_sortAscending = ascending != FALSE; }
	void EnableMarkSortedColumn(BOOL = TRUE, BOOL = TRUE) {}
	virtual COLORREF OnGetCellTextColor(int, int) { return CLR_DEFAULT; }
	virtual COLORREF OnGetCellBkColor(int, int) { return CLR_DEFAULT; }
	virtual HFONT OnGetCellFont(int, int, DWORD = 0) { return nullptr; }
	virtual int OnCompareItems(LPARAM, LPARAM, int) { return 0; }
	int GetSortColumn() const { return m_sortColumn; }
	bool IsSortAscending() const { return m_sortAscending; }
protected:
	afx_msg void OnCustomDraw(NMHDR *header, LRESULT *result);
	afx_msg void OnColumnClick(NMHDR *header, LRESULT *result);
	int m_sortColumn = -1;
	bool m_sortAscending = true;
	DECLARE_MESSAGE_MAP()
};

class CTreeCtrl : public CWnd
{
	DECLARE_DYNAMIC(CTreeCtrl)
public:
	using CWnd::Create;
	virtual BOOL Create(DWORD style, const RECT &rect, CWnd *parent, UINT id) { return CWnd::Create(WC_TREEVIEW, nullptr, style, rect, parent, id); }
	UINT GetCount() const { return static_cast<UINT>(SendMessage(TVM_GETCOUNT)); }
	CImageList *SetImageList(CImageList *list, int type) { return CImageList::FromHandle(reinterpret_cast<HIMAGELIST>(SendMessage(TVM_SETIMAGELIST, type, reinterpret_cast<LPARAM>(list->GetSafeHandle())))); }
	HTREEITEM GetNextItem(HTREEITEM item, UINT code) const { return reinterpret_cast<HTREEITEM>(SendMessage(TVM_GETNEXTITEM, code, reinterpret_cast<LPARAM>(item))); }
	HTREEITEM GetChildItem(HTREEITEM item) const { return GetNextItem(item, TVGN_CHILD); }
	HTREEITEM GetNextSiblingItem(HTREEITEM item) const { return GetNextItem(item, TVGN_NEXT); }
	HTREEITEM GetPrevSiblingItem(HTREEITEM item) const { return GetNextItem(item, TVGN_PREVIOUS); }
	HTREEITEM GetParentItem(HTREEITEM item) const { return GetNextItem(item, TVGN_PARENT); }
	HTREEITEM GetFirstVisibleItem() const { return GetNextItem(nullptr, TVGN_FIRSTVISIBLE); }
	HTREEITEM GetNextVisibleItem(HTREEITEM item) const { return GetNextItem(item, TVGN_NEXTVISIBLE); }
	HTREEITEM GetPrevVisibleItem(HTREEITEM item) const { return GetNextItem(item, TVGN_PREVIOUSVISIBLE); }
	HTREEITEM GetSelectedItem() const { return GetNextItem(nullptr, TVGN_CARET); }
	HTREEITEM GetDropHilightItem() const { return GetNextItem(nullptr, TVGN_DROPHILITE); }
	HTREEITEM GetRootItem() const { return GetNextItem(nullptr, TVGN_ROOT); }
	BOOL GetItem(TVITEM *item) const { return static_cast<BOOL>(SendMessage(TVM_GETITEM, 0, reinterpret_cast<LPARAM>(item))); }
	BOOL SetItem(TVITEM *item) { return static_cast<BOOL>(SendMessage(TVM_SETITEM, 0, reinterpret_cast<LPARAM>(item))); }
	BOOL SetItem(HTREEITEM item, UINT mask, LPCTSTR text, int image, int selectedImage, UINT state, UINT stateMask, LPARAM param);
	UINT GetItemState(HTREEITEM item, UINT mask) const { return static_cast<UINT>(SendMessage(TVM_GETITEMSTATE, reinterpret_cast<WPARAM>(item), mask)); }
	BOOL SetItemState(HTREEITEM item, UINT state, UINT mask) { return SetItem(item, TVIF_STATE, nullptr, 0, 0, state, mask, 0); }
	BOOL GetItemImage(HTREEITEM item, int &image, int &selectedImage) const;
	BOOL SetItemImage(HTREEITEM item, int image, int selectedImage) { return SetItem(item, TVIF_IMAGE | TVIF_SELECTEDIMAGE, nullptr, image, selectedImage, 0, 0, 0); }
	CString GetItemText(HTREEITEM item) const;
	BOOL SetItemText(HTREEITEM item, LPCTSTR text) { return SetItem(item, TVIF_TEXT, text, 0, 0, 0, 0, 0); }
	DWORD_PTR GetItemData(HTREEITEM item) const;
	BOOL SetItemData(HTREEITEM item, DWORD_PTR data) { return SetItem(item, TVIF_PARAM, nullptr, 0, 0, 0, 0, static_cast<LPARAM>(data)); }
	BOOL ItemHasChildren(HTREEITEM item) const;
	BOOL GetItemRect(HTREEITEM item, LPRECT rect, BOOL textOnly) const { *reinterpret_cast<HTREEITEM *>(rect) = item; return static_cast<BOOL>(SendMessage(TVM_GETITEMRECT, textOnly, reinterpret_cast<LPARAM>(rect))); }
	CEdit *EditLabel(HTREEITEM item) { return reinterpret_cast<CEdit *>(FromHandle(reinterpret_cast<HWND>(SendMessage(TVM_EDITLABEL, 0, reinterpret_cast<LPARAM>(item))))); }
	CEdit *GetEditControl() const { return reinterpret_cast<CEdit *>(FromHandle(reinterpret_cast<HWND>(SendMessage(TVM_GETEDITCONTROL)))); }
	BOOL EndEditLabelNow(BOOL cancel) { return static_cast<BOOL>(SendMessage(TVM_ENDEDITLABELNOW, cancel)); }
	HTREEITEM InsertItem(LPTVINSERTSTRUCT insert) { return reinterpret_cast<HTREEITEM>(SendMessage(TVM_INSERTITEM, 0, reinterpret_cast<LPARAM>(insert))); }
	HTREEITEM InsertItem(UINT mask, LPCTSTR text, int image, int selectedImage, UINT state, UINT stateMask, LPARAM param, HTREEITEM parent, HTREEITEM after);
	HTREEITEM InsertItem(LPCTSTR text, HTREEITEM parent = TVI_ROOT, HTREEITEM after = TVI_LAST) { return InsertItem(TVIF_TEXT, text, 0, 0, 0, 0, 0, parent, after); }
	HTREEITEM InsertItem(LPCTSTR text, int image, int selectedImage, HTREEITEM parent = TVI_ROOT, HTREEITEM after = TVI_LAST) { return InsertItem(TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE, text, image, selectedImage, 0, 0, 0, parent, after); }
	BOOL DeleteItem(HTREEITEM item) { return static_cast<BOOL>(SendMessage(TVM_DELETEITEM, 0, reinterpret_cast<LPARAM>(item))); }
	BOOL DeleteAllItems() { return DeleteItem(TVI_ROOT); }
	BOOL Expand(HTREEITEM item, UINT code) { return static_cast<BOOL>(SendMessage(TVM_EXPAND, code, reinterpret_cast<LPARAM>(item))); }
	BOOL Select(HTREEITEM item, UINT code) { return static_cast<BOOL>(SendMessage(TVM_SELECTITEM, code, reinterpret_cast<LPARAM>(item))); }
	BOOL SelectItem(HTREEITEM item) { return Select(item, TVGN_CARET); }
	BOOL SelectDropTarget(HTREEITEM item) { return Select(item, TVGN_DROPHILITE); }
	BOOL SelectSetFirstVisible(HTREEITEM item) { return Select(item, TVGN_FIRSTVISIBLE); }
	BOOL EnsureVisible(HTREEITEM item) { return static_cast<BOOL>(SendMessage(TVM_ENSUREVISIBLE, 0, reinterpret_cast<LPARAM>(item))); }
	HTREEITEM HitTest(CPoint point, UINT *flags = nullptr) const;
	HTREEITEM HitTest(TVHITTESTINFO *info) const { return reinterpret_cast<HTREEITEM>(SendMessage(TVM_HITTEST, 0, reinterpret_cast<LPARAM>(info))); }
	BOOL SortChildren(HTREEITEM item) { return static_cast<BOOL>(SendMessage(TVM_SORTCHILDREN, 0, reinterpret_cast<LPARAM>(item))); }
	BOOL SortChildrenCB(LPTVSORTCB sort) { return static_cast<BOOL>(SendMessage(TVM_SORTCHILDRENCB, 0, reinterpret_cast<LPARAM>(sort))); }
	COLORREF SetBkColor(COLORREF color) { return static_cast<COLORREF>(SendMessage(TVM_SETBKCOLOR, 0, color)); }
	COLORREF SetTextColor(COLORREF color) { return static_cast<COLORREF>(SendMessage(TVM_SETTEXTCOLOR, 0, color)); }
	DWORD SetExtendedStyle(DWORD mask, DWORD style) { return static_cast<DWORD>(SendMessage(TVM_SETEXTENDEDSTYLE, mask, style)); }
	DWORD GetExtendedStyle() const { return static_cast<DWORD>(SendMessage(TVM_GETEXTENDEDSTYLE)); }
	SHORT SetItemHeight(SHORT height) { return static_cast<SHORT>(SendMessage(TVM_SETITEMHEIGHT, height)); }
	SHORT GetItemHeight() const { return static_cast<SHORT>(SendMessage(TVM_GETITEMHEIGHT)); }
	void SetIndent(UINT indent) { SendMessage(TVM_SETINDENT, indent); }
};

class CToolBarCtrl : public CWnd
{
	DECLARE_DYNAMIC(CToolBarCtrl)
public:
	using CWnd::Create;
	virtual BOOL Create(DWORD style, const RECT &rect, CWnd *parent, UINT id);
	BOOL EnableButton(int id, BOOL enable = TRUE) { return static_cast<BOOL>(SendMessage(TB_ENABLEBUTTON, id, MAKELPARAM(enable, 0))); }
	BOOL CheckButton(int id, BOOL check = TRUE) { return static_cast<BOOL>(SendMessage(TB_CHECKBUTTON, id, MAKELPARAM(check, 0))); }
	BOOL PressButton(int id, BOOL press = TRUE) { return static_cast<BOOL>(SendMessage(TB_PRESSBUTTON, id, MAKELPARAM(press, 0))); }
	BOOL HideButton(int id, BOOL hide = TRUE) { return static_cast<BOOL>(SendMessage(TB_HIDEBUTTON, id, MAKELPARAM(hide, 0))); }
	BOOL IsButtonEnabled(int id) const { return static_cast<BOOL>(SendMessage(TB_ISBUTTONENABLED, id)); }
	BOOL IsButtonChecked(int id) const { return static_cast<BOOL>(SendMessage(TB_ISBUTTONCHECKED, id)); }
	int GetState(int id) const { return static_cast<int>(SendMessage(TB_GETSTATE, id)); }
	BOOL SetState(int id, UINT state) { return static_cast<BOOL>(SendMessage(TB_SETSTATE, id, MAKELPARAM(state, 0))); }
	BOOL AddButtons(int count, TBBUTTON *buttons) { return static_cast<BOOL>(SendMessage(TB_ADDBUTTONS, count, reinterpret_cast<LPARAM>(buttons))); }
	BOOL InsertButton(int index, TBBUTTON *button) { return static_cast<BOOL>(SendMessage(TB_INSERTBUTTON, index, reinterpret_cast<LPARAM>(button))); }
	BOOL DeleteButton(int index) { return static_cast<BOOL>(SendMessage(TB_DELETEBUTTON, index)); }
	BOOL GetButton(int index, TBBUTTON *button) const { return static_cast<BOOL>(SendMessage(TB_GETBUTTON, index, reinterpret_cast<LPARAM>(button))); }
	int GetButtonCount() const { return static_cast<int>(SendMessage(TB_BUTTONCOUNT)); }
	int CommandToIndex(UINT id) const { return static_cast<int>(SendMessage(TB_COMMANDTOINDEX, id)); }
	BOOL GetItemRect(int index, LPRECT rect) const { return static_cast<BOOL>(SendMessage(TB_GETITEMRECT, index, reinterpret_cast<LPARAM>(rect))); }
	BOOL GetRect(int id, LPRECT rect) const { return static_cast<BOOL>(SendMessage(TB_GETRECT, id, reinterpret_cast<LPARAM>(rect))); }
	void SetButtonStructSize(int size) { SendMessage(TB_BUTTONSTRUCTSIZE, size); }
	CSize GetButtonSize() const { const auto size = ::SendMessage(m_hWnd, TB_GETBUTTONSIZE, 0, 0); return CSize(LOWORD(size), HIWORD(size)); }
	BOOL SetButtonSize(CSize size) { return static_cast<BOOL>(SendMessage(TB_SETBUTTONSIZE, 0, MAKELPARAM(size.cx, size.cy))); }
	BOOL SetBitmapSize(CSize size) { return static_cast<BOOL>(SendMessage(TB_SETBITMAPSIZE, 0, MAKELPARAM(size.cx, size.cy))); }
	void AutoSize() { SendMessage(TB_AUTOSIZE); }
	BOOL SetIndent(int indent) { return static_cast<BOOL>(SendMessage(TB_SETINDENT, indent)); }
	BOOL ChangeBitmap(int id, int bitmap) { return static_cast<BOOL>(SendMessage(TB_CHANGEBITMAP, id, bitmap)); }
	CImageList *SetImageList(CImageList *list) { return CImageList::FromHandle(reinterpret_cast<HIMAGELIST>(SendMessage(TB_SETIMAGELIST, 0, reinterpret_cast<LPARAM>(list->GetSafeHandle())))); }
	CImageList *SetDisabledImageList(CImageList *list) { return CImageList::FromHandle(reinterpret_cast<HIMAGELIST>(SendMessage(TB_SETDISABLEDIMAGELIST, 0, reinterpret_cast<LPARAM>(list->GetSafeHandle())))); }
	DWORD GetExtendedStyle() const { return static_cast<DWORD>(SendMessage(TB_GETEXTENDEDSTYLE)); }
	DWORD SetExtendedStyle(DWORD style) { return static_cast<DWORD>(SendMessage(TB_SETEXTENDEDSTYLE, 0, style)); }
	DWORD GetStyle() const { return static_cast<DWORD>(SendMessage(TB_GETSTYLE)); }
	void SetStyle(DWORD style) { SendMessage(TB_SETSTYLE, 0, style); }
	int HitTest(LPPOINT point) const { return static_cast<int>(SendMessage(TB_HITTEST, 0, reinterpret_cast<LPARAM>(point))); }
	BOOL SetButtonInfo(int id, TBBUTTONINFO *info) { return static_cast<BOOL>(SendMessage(TB_SETBUTTONINFO, id, reinterpret_cast<LPARAM>(info))); }
	BOOL GetMaxSize(LPSIZE size) const { return static_cast<BOOL>(SendMessage(TB_GETMAXSIZE, 0, reinterpret_cast<LPARAM>(size))); }
};

/////////////////////////////////////////////////////////////////////////////
// Dynamic layout: only the resource data is needed (see ResizableDialog.cpp)

template <class T>
class CShellList
{
public:
	POSITION GetHeadPosition() const { return m_items.empty() ? nullptr : reinterpret_cast<POSITION>(1); }
	const T &GetNext(POSITION &pos) const
	{
		const size_t index = reinterpret_cast<size_t>(pos) - 1;
		pos = (index + 1 < m_items.size()) ? reinterpret_cast<POSITION>(index + 2) : nullptr;
		return m_items[index];
	}
	void AddTail(const T &item) { m_items.push_back(item); }
	BOOL IsEmpty() const { return m_items.empty(); }
private:
	std::vector<T> m_items;
};

class CMFCDynamicLayout : public CObject
{
public:
	struct MoveSettings
	{
		int m_nXRatio = 0, m_nYRatio = 0;
		BOOL IsHorizontal() const { return m_nXRatio != 0; }
		BOOL IsVertical() const { return m_nYRatio != 0; }
		BOOL IsNone() const { return !IsHorizontal() && !IsVertical(); }
	};
	struct SizeSettings
	{
		int m_nXRatio = 0, m_nYRatio = 0;
		BOOL IsHorizontal() const { return m_nXRatio != 0; }
		BOOL IsVertical() const { return m_nYRatio != 0; }
		BOOL IsNone() const { return !IsHorizontal() && !IsVertical(); }
	};
};

class CMFCDynamicLayoutData
{
public:
	BOOL ReadResource(LPVOID resource, UINT size);
protected:
	struct Item
	{
		CMFCDynamicLayout::MoveSettings m_moveSettings;
		CMFCDynamicLayout::SizeSettings m_sizeSettings;
	};
	CShellList<Item> m_listCtrls;
};

/////////////////////////////////////////////////////////////////////////////
// Drag & drop

class COleDataObject
{
public:
	IDataObject *m_lpDataObject = nullptr;
	BOOL IsDataAvailable(CLIPFORMAT format, LPFORMATETC etc = nullptr);
	HGLOBAL GetGlobalData(CLIPFORMAT format, LPFORMATETC etc = nullptr);
	BOOL GetData(CLIPFORMAT format, LPSTGMEDIUM medium, LPFORMATETC etc = nullptr);
};

class COleDropTarget : public CCmdTarget
{
public:
	COleDropTarget() = default;
	~COleDropTarget() override { Revoke(); }
	BOOL Register(CWnd *wnd);
	virtual void Revoke();
	virtual DWORD OnDragEnter(CWnd *, COleDataObject *, DWORD, CPoint) { return DROPEFFECT_NONE; }
	virtual DWORD OnDragOver(CWnd *, COleDataObject *, DWORD, CPoint) { return DROPEFFECT_NONE; }
	virtual BOOL OnDrop(CWnd *, COleDataObject *, DWORD, CPoint) { return FALSE; }
	virtual DWORD OnDropEx(CWnd *, COleDataObject *, DWORD, DWORD, CPoint) { return static_cast<DWORD>(-1); }
	virtual void OnDragLeave(CWnd *) {}
	HWND m_hWnd = nullptr;
private:
	class Interface;
	Interface *m_interface = nullptr;
};
