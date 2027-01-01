/*
 * Win32Remap.h
 * ------------
 * Purpose: Sends every window function of the tracker to its replacement on Qt.
 * Notes  : Same signatures as in the Windows SDK. Handles of the replacement never collide with real ones;
 *          a real window (a plugin editor, for example) passed to any of these functions goes on to Windows.
 *          Made by a script from one table: the declaration and the macro of a function always match.
 * Authors: OpenFMT
 */

#pragma once

#include <commctrl.h>
#include <shellapi.h>
#include <ole2.h>
#include <uxtheme.h>
#include <vector>

// окна
HWND WINAPI QS_CreateWindowEx(DWORD exStyle, LPCWSTR className, LPCWSTR text, DWORD style, int x, int y, int cx, int cy, HWND parent, HMENU menuOrID, HINSTANCE instance, LPVOID param);
BOOL WINAPI QS_DestroyWindow(HWND wnd);
LRESULT WINAPI QS_DefWindowProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT WINAPI QS_CallWindowProc(WNDPROC proc, HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT WINAPI QS_DefFrameProc(HWND frame, HWND mdiClient, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT WINAPI QS_DefMDIChildProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT WINAPI QS_DefDlgProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
ATOM WINAPI QS_RegisterClass(const WNDCLASSW *cls);
ATOM WINAPI QS_RegisterClassEx(const WNDCLASSEXW *cls);
BOOL WINAPI QS_UnregisterClass(LPCWSTR name, HINSTANCE instance);
BOOL WINAPI QS_GetClassInfo(HINSTANCE instance, LPCWSTR name, LPWNDCLASSW cls);
int WINAPI QS_GetClassName(HWND wnd, LPWSTR name, int size);
ULONG_PTR WINAPI QS_GetClassLongPtr(HWND wnd, int index);
ULONG_PTR WINAPI QS_SetClassLongPtr(HWND wnd, int index, LONG_PTR value);
LONG WINAPI QS_GetWindowLong(HWND wnd, int index);
LONG WINAPI QS_SetWindowLong(HWND wnd, int index, LONG value);
LONG_PTR WINAPI QS_GetWindowLongPtr(HWND wnd, int index);
LONG_PTR WINAPI QS_SetWindowLongPtr(HWND wnd, int index, LONG_PTR value);
BOOL WINAPI QS_IsWindow(HWND wnd);
BOOL WINAPI QS_IsChild(HWND parent, HWND wnd);
BOOL WINAPI QS_IsWindowVisible(HWND wnd);
BOOL WINAPI QS_IsWindowEnabled(HWND wnd);
BOOL WINAPI QS_IsIconic(HWND wnd);
BOOL WINAPI QS_IsZoomed(HWND wnd);
BOOL WINAPI QS_EnableWindow(HWND wnd, BOOL enable);
BOOL WINAPI QS_ShowWindow(HWND wnd, int command);
BOOL WINAPI QS_ShowOwnedPopups(HWND wnd, BOOL show);
BOOL WINAPI QS_SetWindowPos(HWND wnd, HWND after, int x, int y, int cx, int cy, UINT flags);
BOOL WINAPI QS_MoveWindow(HWND wnd, int x, int y, int cx, int cy, BOOL repaint);
BOOL WINAPI QS_BringWindowToTop(HWND wnd);
HDWP WINAPI QS_BeginDeferWindowPos(int count);
HDWP WINAPI QS_DeferWindowPos(HDWP info, HWND wnd, HWND after, int x, int y, int cx, int cy, UINT flags);
BOOL WINAPI QS_EndDeferWindowPos(HDWP info);
BOOL WINAPI QS_GetWindowPlacement(HWND wnd, WINDOWPLACEMENT *placement);
BOOL WINAPI QS_SetWindowPlacement(HWND wnd, const WINDOWPLACEMENT *placement);
BOOL WINAPI QS_GetWindowRect(HWND wnd, LPRECT rect);
BOOL WINAPI QS_GetClientRect(HWND wnd, LPRECT rect);
BOOL WINAPI QS_ClientToScreen(HWND wnd, LPPOINT point);
BOOL WINAPI QS_ScreenToClient(HWND wnd, LPPOINT point);
int WINAPI QS_MapWindowPoints(HWND from, HWND to, LPPOINT points, UINT count);
HWND WINAPI QS_GetParent(HWND wnd);
HWND WINAPI QS_SetParent(HWND wnd, HWND parent);
HWND WINAPI QS_GetWindow(HWND wnd, UINT command);
HWND WINAPI QS_GetTopWindow(HWND wnd);
HWND WINAPI QS_GetAncestor(HWND wnd, UINT flags);
HWND WINAPI QS_GetLastActivePopup(HWND wnd);
HWND WINAPI QS_ChildWindowFromPoint(HWND parent, POINT point);
HWND WINAPI QS_ChildWindowFromPointEx(HWND parent, POINT point, UINT flags);
HWND WINAPI QS_WindowFromPoint(POINT point);
HWND WINAPI QS_WindowFromDC(HDC dc);
BOOL WINAPI QS_EnumChildWindows(HWND parent, WNDENUMPROC proc, LPARAM lParam);
BOOL WINAPI QS_EnumThreadWindows(DWORD thread, WNDENUMPROC proc, LPARAM lParam);
BOOL WINAPI QS_SetWindowText(HWND wnd, LPCWSTR text);
int WINAPI QS_GetWindowText(HWND wnd, LPWSTR text, int size);
int WINAPI QS_GetWindowTextLength(HWND wnd);
int WINAPI QS_GetWindowTextA(HWND wnd, LPSTR text, int size);
int WINAPI QS_GetWindowTextLengthA(HWND wnd);
BOOL WINAPI QS_SetWindowTextA(HWND wnd, LPCSTR text);
BOOL WINAPI QS_SetProp(HWND wnd, LPCWSTR name, HANDLE data);
HANDLE WINAPI QS_GetProp(HWND wnd, LPCWSTR name);
HANDLE WINAPI QS_RemoveProp(HWND wnd, LPCWSTR name);
DWORD WINAPI QS_GetWindowThreadProcessId(HWND wnd, LPDWORD process);
BOOL WINAPI QS_SetWindowSubclass(HWND wnd, SUBCLASSPROC proc, UINT_PTR id, DWORD_PTR data);
LRESULT WINAPI QS_DefSubclassProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
BOOL WINAPI QS_RemoveWindowSubclass(HWND wnd, SUBCLASSPROC proc, UINT_PTR id);
BOOL WINAPI QS_LockWindowUpdate(HWND wnd);
BOOL WINAPI QS_SetForegroundWindow(HWND wnd);
HWND WINAPI QS_GetForegroundWindow(void);
HWND WINAPI QS_SetActiveWindow(HWND wnd);
HWND WINAPI QS_GetActiveWindow(void);
HWND WINAPI QS_SetFocus(HWND wnd);
HWND WINAPI QS_GetFocus(void);
HWND WINAPI QS_SetCapture(HWND wnd);
HWND WINAPI QS_GetCapture(void);
BOOL WINAPI QS_ReleaseCapture(void);
int WINAPI QS_SetWindowRgn(HWND wnd, HRGN region, BOOL redraw);
BOOL WINAPI QS_GetGUIThreadInfo(DWORD thread, PGUITHREADINFO info);

// сообщения
LRESULT WINAPI QS_SendMessage(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
BOOL WINAPI QS_PostMessage(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT WINAPI QS_SendMessageTimeout(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam, UINT flags, UINT timeout, PDWORD_PTR result);
BOOL WINAPI QS_SendNotifyMessage(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT WINAPI QS_SendDlgItemMessage(HWND dialog, int id, UINT message, WPARAM wParam, LPARAM lParam);
BOOL WINAPI QS_PeekMessage(LPMSG msg, HWND wnd, UINT first, UINT last, UINT remove);
BOOL WINAPI QS_GetMessage(LPMSG msg, HWND wnd, UINT first, UINT last);
LRESULT WINAPI QS_DispatchMessage(const MSG *msg);
BOOL WINAPI QS_TranslateMessage(const MSG *msg);
void WINAPI QS_PostQuitMessage(int code);
BOOL WINAPI QS_PostThreadMessage(DWORD thread, UINT message, WPARAM wParam, LPARAM lParam);
BOOL WINAPI QS_ReplyMessage(LRESULT result);
DWORD WINAPI QS_MsgWaitForMultipleObjects(DWORD count, const HANDLE *handles, BOOL waitAll, DWORD timeout, DWORD wakeMask);
UINT_PTR WINAPI QS_SetTimer(HWND wnd, UINT_PTR id, UINT elapse, TIMERPROC proc);
BOOL WINAPI QS_KillTimer(HWND wnd, UINT_PTR id);
BOOL WINAPI QS_IsDialogMessage(HWND dialog, LPMSG msg);
BOOL WINAPI QS_TranslateMDISysAccel(HWND mdiClient, LPMSG msg);
int WINAPI QS_TranslateAccelerator(HWND wnd, HACCEL table, LPMSG msg);
HHOOK WINAPI QS_SetWindowsHookEx(int kind, HOOKPROC proc, HINSTANCE module, DWORD thread);
BOOL WINAPI QS_UnhookWindowsHookEx(HHOOK hook);
LRESULT WINAPI QS_CallNextHookEx(HHOOK hook, int code, WPARAM wParam, LPARAM lParam);

// рисование
HDC WINAPI QS_BeginPaint(HWND wnd, LPPAINTSTRUCT paint);
BOOL WINAPI QS_EndPaint(HWND wnd, const PAINTSTRUCT *paint);
HDC WINAPI QS_GetDC(HWND wnd);
HDC WINAPI QS_GetWindowDC(HWND wnd);
int WINAPI QS_ReleaseDC(HWND wnd, HDC dc);
BOOL WINAPI QS_InvalidateRect(HWND wnd, const RECT *rect, BOOL erase);
BOOL WINAPI QS_InvalidateRgn(HWND wnd, HRGN region, BOOL erase);
BOOL WINAPI QS_ValidateRect(HWND wnd, const RECT *rect);
BOOL WINAPI QS_UpdateWindow(HWND wnd);
BOOL WINAPI QS_RedrawWindow(HWND wnd, const RECT *rect, HRGN region, UINT flags);
BOOL WINAPI QS_GetUpdateRect(HWND wnd, LPRECT rect, BOOL erase);
int WINAPI QS_GetUpdateRgn(HWND wnd, HRGN region, BOOL erase);
BOOL WINAPI QS_ScrollWindow(HWND wnd, int dx, int dy, const RECT *rect, const RECT *clip);
int WINAPI QS_ScrollWindowEx(HWND wnd, int dx, int dy, const RECT *rect, const RECT *clip, HRGN updateRegion, LPRECT updateRect, UINT flags);

// полосы прокрутки
int WINAPI QS_SetScrollInfo(HWND wnd, int bar, LPCSCROLLINFO info, BOOL redraw);
BOOL WINAPI QS_GetScrollInfo(HWND wnd, int bar, LPSCROLLINFO info);
int WINAPI QS_SetScrollPos(HWND wnd, int bar, int pos, BOOL redraw);
int WINAPI QS_GetScrollPos(HWND wnd, int bar);
BOOL WINAPI QS_SetScrollRange(HWND wnd, int bar, int minPos, int maxPos, BOOL redraw);
BOOL WINAPI QS_GetScrollRange(HWND wnd, int bar, LPINT minPos, LPINT maxPos);
BOOL WINAPI QS_ShowScrollBar(HWND wnd, int bar, BOOL show);
BOOL WINAPI QS_EnableScrollBar(HWND wnd, UINT bar, UINT arrows);

// диалоги
HWND WINAPI QS_CreateDialogIndirectParam(HINSTANCE instance, LPCDLGTEMPLATEW source, HWND parent, DLGPROC proc, LPARAM param);
BOOL WINAPI QS_EndDialog(HWND dialog, INT_PTR result);
HWND WINAPI QS_GetDlgItem(HWND dialog, int id);
int WINAPI QS_GetDlgCtrlID(HWND wnd);
UINT WINAPI QS_GetDlgItemInt(HWND dialog, int id, BOOL *translated, BOOL isSigned);
BOOL WINAPI QS_SetDlgItemInt(HWND dialog, int id, UINT value, BOOL isSigned);
UINT WINAPI QS_GetDlgItemText(HWND dialog, int id, LPWSTR text, int size);
BOOL WINAPI QS_SetDlgItemText(HWND dialog, int id, LPCWSTR text);
BOOL WINAPI QS_CheckDlgButton(HWND dialog, int id, UINT check);
UINT WINAPI QS_IsDlgButtonChecked(HWND dialog, int id);
BOOL WINAPI QS_CheckRadioButton(HWND dialog, int first, int last, int check);
HWND WINAPI QS_GetNextDlgTabItem(HWND dialog, HWND ctrl, BOOL previous);
HWND WINAPI QS_GetNextDlgGroupItem(HWND dialog, HWND ctrl, BOOL previous);
BOOL WINAPI QS_MapDialogRect(HWND dialog, LPRECT rect);
int WINAPI QS_MessageBox(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type);
BOOL WINAPI QS_GetComboBoxInfo(HWND combo, PCOMBOBOXINFO info);

// меню
HMENU WINAPI QS_GetMenu(HWND wnd);
BOOL WINAPI QS_SetMenu(HWND wnd, HMENU menu);
BOOL WINAPI QS_DrawMenuBar(HWND wnd);
BOOL WINAPI QS_TrackPopupMenu(HMENU menu, UINT flags, int x, int y, int reserved, HWND wnd, const RECT *rect);
BOOL WINAPI QS_TrackPopupMenuEx(HMENU menu, UINT flags, int x, int y, HWND wnd, LPTPMPARAMS params);
BOOL WINAPI QS_GetMenuBarInfo(HWND wnd, LONG object, LONG item, PMENUBARINFO info);
BOOL WINAPI QS_GetMenuItemRect(HWND wnd, HMENU menu, UINT item, LPRECT rect);
BOOL WINAPI QS_SetMenuItemInfo(HMENU menu, UINT item, BOOL byPosition, LPCMENUITEMINFOW info);

// мышь и прочее
BOOL WINAPI QS_TrackMouseEvent(LPTRACKMOUSEEVENT track);
HCURSOR WINAPI QS_SetCursor(HCURSOR cursor);
HINSTANCE WINAPI QS_ShellExecute(HWND wnd, LPCWSTR verb, LPCWSTR file, LPCWSTR parameters, LPCWSTR directory, int show);
int WINAPI QS_SHFileOperation(LPSHFILEOPSTRUCTW operation);
SHORT WINAPI QS_GetKeyState(int key);
SHORT WINAPI QS_GetAsyncKeyState(int key);
BOOL WINAPI QS_GetKeyboardState(PBYTE state);
BOOL WINAPI QS_GetCursorPos(LPPOINT point);
UINT WINAPI QS_SendInput(UINT count, LPINPUT input, int size);
BOOL WINAPI QS_OpenClipboard(HWND owner);
BOOL WINAPI QS_CloseClipboard();
BOOL WINAPI QS_EmptyClipboard();
HANDLE WINAPI QS_SetClipboardData(UINT format, HANDLE data);
HANDLE WINAPI QS_GetClipboardData(UINT format);
BOOL WINAPI QS_IsClipboardFormatAvailable(UINT format);
HRESULT WINAPI QS_RegisterDragDrop(HWND wnd, LPDROPTARGET target);
HRESULT WINAPI QS_RevokeDragDrop(HWND wnd);
void WINAPI QS_DragAcceptFiles(HWND wnd, BOOL accept);
HMONITOR WINAPI QS_MonitorFromWindow(HWND wnd, DWORD flags);
UINT WINAPI QS_GetDpiForWindow(HWND wnd);
int WINAPI QS_GetSystemMetrics(int index);
// Колесо мыши: строк на щелчок (0 — как в системе); меняют ли числа и списки под мышью значение без щелчка по ним
void WINAPI QS_SetWheel(UINT lines, bool changesValues);
// Плавный переезд картинки: запомнить, что видно, изменить вид, сказать, где точка p стояла раньше (p * scale + сдвиг). ScrollWindow делает это сам
void WINAPI QS_GlideFrom(HWND wnd, const RECT *rect);
void WINAPI QS_GlideTo(HWND wnd, double scaleX, double scaleY, double x, double y);
void WINAPI QS_SetSmooth(bool on);
BOOL WINAPI QS_SystemParametersInfo(UINT action, UINT param, PVOID data, UINT flags);
int WINAPI QS_GetDeviceCaps(HDC dc, int index);
BOOL WINAPI QS_AdjustWindowRectEx(LPRECT rect, DWORD style, BOOL menu, DWORD exStyle);
BOOL WINAPI QS_ShutdownBlockReasonCreate(HWND wnd, LPCWSTR reason);
BOOL WINAPI QS_ShutdownBlockReasonDestroy(HWND wnd);
void WINAPI QS_NotifyWinEvent(DWORD event, HWND wnd, LONG object, LONG child);
HRESULT WINAPI QS_SetWindowTheme(HWND wnd, LPCWSTR app, LPCWSTR ids);
HTHEME WINAPI QS_OpenThemeData(HWND wnd, LPCWSTR classes);
HRESULT WINAPI QS_CloseThemeData(HTHEME theme);
HRESULT WINAPI QS_DrawThemeBackground(HTHEME theme, HDC dc, int part, int state, LPCRECT rect, LPCRECT clip);
HRESULT WINAPI QS_GetThemePartSize(HTHEME theme, HDC dc, int part, int state, LPCRECT rect, THEMESIZE kind, SIZE *size);
BOOL WINAPI QS_MessageBeep(UINT type);
int WINAPI QS_GetRandomRgn(HDC dc, HRGN region, INT code);
HBITMAP WINAPI QS_CreateCompatibleBitmap(HDC dc, int width, int height);
HRESULT WINAPI QS_EnableThemeDialogTexture(HWND wnd, DWORD flags);

// точки, линии, текст
HDC WINAPI QS_CreateCompatibleDC(HDC dc);
BOOL WINAPI QS_DeleteDC(HDC dc);
int WINAPI QS_SaveDC(HDC dc);
BOOL WINAPI QS_RestoreDC(HDC dc, int index);
HGDIOBJ WINAPI QS_SelectObject(HDC dc, HGDIOBJ object);
BOOL WINAPI QS_DeleteObject(HGDIOBJ object);
int WINAPI QS_GetObject(HANDLE handle, int size, LPVOID data);
HGDIOBJ WINAPI QS_GetStockObject(int index);
HPEN WINAPI QS_CreatePen(int style, int width, COLORREF color);
HPEN WINAPI QS_ExtCreatePen(DWORD style, DWORD width, const LOGBRUSH *brush, DWORD count, const DWORD *dashes);
HBRUSH WINAPI QS_CreateSolidBrush(COLORREF color);
HBRUSH WINAPI QS_CreateHatchBrush(int hatch, COLORREF color);
HBRUSH WINAPI QS_CreatePatternBrush(HBITMAP bitmap);
HFONT WINAPI QS_CreateFontIndirect(const LOGFONTW *log);
HFONT WINAPI QS_CreateFont(int height, int width, int escapement, int orientation, int weight, DWORD italic, DWORD underline, DWORD strikeOut, DWORD charSet, DWORD outPrecision, DWORD clipPrecision, DWORD quality, DWORD pitch, LPCWSTR face);
DWORD WINAPI QS_GetSysColor(int index);
HBRUSH WINAPI QS_GetSysColorBrush(int index);
HRGN WINAPI QS_CreateRectRgn(int x1, int y1, int x2, int y2);
HRGN WINAPI QS_CreateRectRgnIndirect(const RECT *rect);
HRGN WINAPI QS_CreatePolygonRgn(const POINT *points, int count, int mode);
BOOL WINAPI QS_SetRectRgn(HRGN region, int x1, int y1, int x2, int y2);
int WINAPI QS_CombineRgn(HRGN target, HRGN a, HRGN b, int mode);
int WINAPI QS_OffsetRgn(HRGN region, int x, int y);
int WINAPI QS_GetRgnBox(HRGN region, LPRECT rect);
BOOL WINAPI QS_PtInRegion(HRGN region, int x, int y);
BOOL WINAPI QS_EqualRgn(HRGN a, HRGN b);
DWORD WINAPI QS_GetRegionData(HRGN region, DWORD size, LPRGNDATA data);
HBITMAP WINAPI QS_CreateBitmap(int width, int height, UINT planes, UINT depth, const void *data);
LONG WINAPI QS_GetBitmapBits(HBITMAP bitmap, LONG size, LPVOID data);
HBITMAP WINAPI QS_LoadBitmap(HINSTANCE instance, LPCWSTR name);
HICON WINAPI QS_LoadIcon(HINSTANCE instance, LPCWSTR name);
HCURSOR WINAPI QS_LoadCursor(HINSTANCE instance, LPCWSTR name);
HANDLE WINAPI QS_LoadImage(HINSTANCE instance, LPCWSTR name, UINT type, int width, int height, UINT flags);
BOOL WINAPI QS_DestroyIcon(HICON icon);
BOOL WINAPI QS_GetIconInfo(HICON icon, PICONINFO info);
HGDIOBJ WINAPI QS_GetCurrentObject(HDC dc, UINT type);
DWORD WINAPI QS_GetObjectType(HGDIOBJ object);
HBITMAP WINAPI QS_CreateDIBSection(HDC dc, const BITMAPINFO *info, UINT usage, void **bits, HANDLE section, DWORD offset);
int WINAPI QS_SetDIBits(HDC dc, HBITMAP bitmap, UINT start, UINT lines, const void *bits, const BITMAPINFO *info, UINT usage);
int WINAPI QS_GetDIBits(HDC dc, HBITMAP bitmap, UINT start, UINT lines, LPVOID bits, LPBITMAPINFO info, UINT usage);
BOOL WINAPI QS_GdiFlush();
COLORREF WINAPI QS_SetTextColor(HDC dc, COLORREF color);
COLORREF WINAPI QS_SetBkColor(HDC dc, COLORREF color);
COLORREF WINAPI QS_SetDCPenColor(HDC dc, COLORREF color);
COLORREF WINAPI QS_SetDCBrushColor(HDC dc, COLORREF color);
int WINAPI QS_SetBkMode(HDC dc, int mode);
int WINAPI QS_SetROP2(HDC dc, int mode);
int WINAPI QS_SetStretchBltMode(HDC dc, int mode);
int WINAPI QS_SetPolyFillMode(HDC dc, int mode);
UINT WINAPI QS_SetTextAlign(HDC dc, UINT align);
COLORREF WINAPI QS_GetTextColor(HDC dc);
COLORREF WINAPI QS_GetBkColor(HDC dc);
COLORREF WINAPI QS_GetDCPenColor(HDC dc);
COLORREF WINAPI QS_GetDCBrushColor(HDC dc);
int WINAPI QS_GetBkMode(HDC dc);
UINT WINAPI QS_GetTextAlign(HDC dc);
int WINAPI QS_SetMapMode(HDC dc, int mode);
int WINAPI QS_SetGraphicsMode(HDC dc, int mode);
DWORD WINAPI QS_GetLayout(HDC dc);
BOOL WINAPI QS_SetViewportOrgEx(HDC dc, int x, int y, LPPOINT old);
BOOL WINAPI QS_SetWindowOrgEx(HDC dc, int x, int y, LPPOINT old);
BOOL WINAPI QS_GetViewportOrgEx(HDC dc, LPPOINT point);
BOOL WINAPI QS_SetBrushOrgEx(HDC dc, int x, int y, LPPOINT old);
BOOL WINAPI QS_DPtoLP(HDC dc, LPPOINT points, int count);
BOOL WINAPI QS_LPtoDP(HDC dc, LPPOINT points, int count);
int WINAPI QS_GetClipBox(HDC dc, LPRECT rect);
int WINAPI QS_SelectClipRgn(HDC dc, HRGN region);
int WINAPI QS_ExtSelectClipRgn(HDC dc, HRGN region, int mode);
int WINAPI QS_ExcludeClipRect(HDC dc, int x1, int y1, int x2, int y2);
int WINAPI QS_IntersectClipRect(HDC dc, int x1, int y1, int x2, int y2);
BOOL WINAPI QS_RectVisible(HDC dc, const RECT *rect);
BOOL WINAPI QS_PtVisible(HDC dc, int x, int y);
int WINAPI QS_FillRect(HDC dc, const RECT *rect, HBRUSH brush);
int WINAPI QS_FrameRect(HDC dc, const RECT *rect, HBRUSH brush);
BOOL WINAPI QS_InvertRect(HDC dc, const RECT *rect);
BOOL WINAPI QS_DrawFocusRect(HDC dc, const RECT *rect);
BOOL WINAPI QS_DrawEdge(HDC dc, LPRECT rect, UINT edge, UINT flags);
BOOL WINAPI QS_DrawFrameControl(HDC dc, LPRECT rect, UINT type, UINT state);
BOOL WINAPI QS_GradientFill(HDC dc, PTRIVERTEX vertices, ULONG vertexCount, PVOID mesh, ULONG meshCount, ULONG mode);
BOOL WINAPI QS_MoveToEx(HDC dc, int x, int y, LPPOINT old);
BOOL WINAPI QS_LineTo(HDC dc, int x, int y);
BOOL WINAPI QS_Polyline(HDC dc, const POINT *points, int count);
BOOL WINAPI QS_PolyPolyline(HDC dc, const POINT *points, const DWORD *counts, DWORD count);
BOOL WINAPI QS_PolyBezier(HDC dc, const POINT *points, DWORD count);
BOOL WINAPI QS_Polygon(HDC dc, const POINT *points, int count);
BOOL WINAPI QS_PolyPolygon(HDC dc, const POINT *points, const INT *counts, int count);
BOOL WINAPI QS_Rectangle(HDC dc, int x1, int y1, int x2, int y2);
BOOL WINAPI QS_RoundRect(HDC dc, int x1, int y1, int x2, int y2, int width, int height);
BOOL WINAPI QS_Ellipse(HDC dc, int x1, int y1, int x2, int y2);
BOOL WINAPI QS_Arc(HDC dc, int x1, int y1, int x2, int y2, int x3, int y3, int x4, int y4);
COLORREF WINAPI QS_GetPixel(HDC dc, int x, int y);
COLORREF WINAPI QS_SetPixel(HDC dc, int x, int y, COLORREF color);
BOOL WINAPI QS_SetPixelV(HDC dc, int x, int y, COLORREF color);
BOOL WINAPI QS_PatBlt(HDC dc, int x, int y, int width, int height, DWORD rop);
BOOL WINAPI QS_BitBlt(HDC dc, int x, int y, int width, int height, HDC source, int sx, int sy, DWORD rop);
BOOL WINAPI QS_StretchBlt(HDC dc, int x, int y, int width, int height, HDC source, int sx, int sy, int swidth, int sheight, DWORD rop);
BOOL WINAPI QS_TransparentBlt(HDC dc, int x, int y, int width, int height, HDC source, int sx, int sy, int swidth, int sheight, UINT color);
BOOL WINAPI QS_AlphaBlend(HDC dc, int x, int y, int width, int height, HDC source, int sx, int sy, int swidth, int sheight, BLENDFUNCTION blend);
int WINAPI QS_SetDIBitsToDevice(HDC dc, int x, int y, DWORD width, DWORD height, int sx, int sy, UINT start, UINT lines, const void *bits, const BITMAPINFO *info, UINT usage);
int WINAPI QS_StretchDIBits(HDC dc, int x, int y, int width, int height, int sx, int sy, int swidth, int sheight, const void *bits, const BITMAPINFO *info, UINT usage, DWORD rop);
BOOL WINAPI QS_DrawIcon(HDC dc, int x, int y, HICON icon);
BOOL WINAPI QS_DrawIconEx(HDC dc, int x, int y, HICON icon, int width, int height, UINT frame, HBRUSH brush, UINT flags);
BOOL WINAPI QS_ImageList_Draw(HIMAGELIST list, int index, HDC dc, int x, int y, UINT style);
BOOL WINAPI QS_ImageList_DrawEx(HIMAGELIST list, int index, HDC dc, int x, int y, int width, int height, COLORREF back, COLORREF fore, UINT style);
BOOL WINAPI QS_ImageList_DrawIndirect(IMAGELISTDRAWPARAMS *params);
int WINAPI QS_DrawText(HDC dc, LPCWSTR text, int length, LPRECT rect, UINT flags);
BOOL WINAPI QS_ExtTextOut(HDC dc, int x, int y, UINT options, const RECT *rect, LPCWSTR text, UINT length, const INT *dx);
BOOL WINAPI QS_TextOut(HDC dc, int x, int y, LPCWSTR text, int length);
BOOL WINAPI QS_GetTextExtentPoint32(HDC dc, LPCWSTR text, int length, LPSIZE size);
BOOL WINAPI QS_GetTextMetrics(HDC dc, LPTEXTMETRICW metrics);
int WINAPI QS_GetTextFace(HDC dc, int size, LPWSTR name);
BOOL WINAPI QS_GetCharWidth32(HDC dc, UINT first, UINT last, LPINT widths);
int WINAPI QS_DrawTextA(HDC dc, LPCSTR text, int length, LPRECT rect, UINT flags);
BOOL WINAPI QS_ExtTextOutA(HDC dc, int x, int y, UINT options, const RECT *rect, LPCSTR text, UINT length, const INT *dx);
BOOL WINAPI QS_GetTextExtentPoint32A(HDC dc, LPCSTR text, int length, LPSIZE size);

// списки значков
HIMAGELIST WINAPI QS_ImageList_Create(int cx, int cy, UINT flags, int initial, int grow);
BOOL WINAPI QS_ImageList_Destroy(HIMAGELIST list);
int WINAPI QS_ImageList_Add(HIMAGELIST list, HBITMAP image, HBITMAP mask);
int WINAPI QS_ImageList_AddMasked(HIMAGELIST list, HBITMAP image, COLORREF mask);
BOOL WINAPI QS_ImageList_Replace(HIMAGELIST list, int index, HBITMAP image, HBITMAP mask);
int WINAPI QS_ImageList_ReplaceIcon(HIMAGELIST list, int index, HICON icon);
BOOL WINAPI QS_ImageList_Remove(HIMAGELIST list, int index);
BOOL WINAPI QS_ImageList_SetIconSize(HIMAGELIST list, int cx, int cy);
BOOL WINAPI QS_ImageList_SetImageCount(HIMAGELIST list, UINT count);
int WINAPI QS_ImageList_GetImageCount(HIMAGELIST list);
BOOL WINAPI QS_ImageList_GetIconSize(HIMAGELIST list, int *width, int *height);
COLORREF WINAPI QS_ImageList_SetBkColor(HIMAGELIST list, COLORREF color);
COLORREF WINAPI QS_ImageList_GetBkColor(HIMAGELIST list);
BOOL WINAPI QS_ImageList_SetOverlayImage(HIMAGELIST list, int image, int overlay);
HICON WINAPI QS_ImageList_GetIcon(HIMAGELIST list, int index, UINT flags);
BOOL WINAPI QS_ImageList_GetImageInfo(HIMAGELIST list, int index, IMAGEINFO *info);

// связь с настоящими окнами
HWND WINAPI QS_NativeWindow(HWND wnd);   // окно верхнего уровня, внутри которого лежит наше
HWND WINAPI QS_NativeArea(HWND wnd);     // настоящее дочернее окно на месте нашего
void WINAPI QS_SetPreTranslate(BOOL (*filter)(MSG *msg));   // кто первым видит сообщения

// Вызовы, которые программа перехватывает для перевода надписей, идут через указатели
extern decltype(&QS_CreateWindowEx) qsCreateWindowEx;
extern decltype(&QS_SetWindowText) qsSetWindowText;
extern decltype(&QS_SetDlgItemText) qsSetDlgItemText;
extern decltype(&QS_SendMessage) qsSendMessage;
extern decltype(&QS_MessageBox) qsMessageBox;
extern decltype(&QS_DrawText) qsDrawText;
extern decltype(&QS_GetSysColor) qsGetSysColor;
extern decltype(&QS_GetSysColorBrush) qsGetSysColorBrush;
bool WINAPI QS_HookFunction(const char *name, void *hook, void **original);
// Короткий вариант текста, который не поместился в список, шапку или ярлык; 0 — такого нет
void WINAPI QS_SetShortForm(int (*shorter)(const wchar_t *text, wchar_t *out, int size));
// Картинка PNG: points — B G R A сверху вниз. Мелкие картинки spriteWidth на spriteHeight (0 — нет таких) меняют размер порознь
bool WINAPI QS_ReadImage(const void *data, size_t size, double scaling, int spriteWidth, int spriteHeight, int &width, int &height, std::vector<DWORD> &points);
void WINAPI QS_DrawImage(HDC dc, const RECT *rect, const DWORD *points, int width, int height);
// Скруглённая рамка и кнопка панели в картинке программы — того же вида, что у элементов
void WINAPI QS_DrawPanel(HDC dc, const RECT *rect, COLORREF fill, COLORREF border);
void WINAPI QS_DrawFrame(HDC dc, const RECT *rect, COLORREF outside, COLORREF border);
// Волна со сглаженными краями: верх и низ каждого столбца, начиная с x; CLR_DEFAULT — цвет пера
void WINAPI QS_DrawWave(HDC dc, int x, const float *edges, int columns, float thickness, COLORREF color);
// Сглаженная ломаная: x и y каждой точки
void WINAPI QS_DrawCurve(HDC dc, const float *points, int count, float thickness, COLORREF color);
// Значки из фигур (описание — в VectorIcons.h) рядом друг с другом, каждый cx на cy; картинка B G R A
void WINAPI QS_DrawIcons(DWORD *pixels, int cx, int cy, const char *const *icons, int count, BOOL dark);
void WINAPI QS_DrawToolButton(HDC dc, const RECT *rect, BOOL enabled, BOOL hot, BOOL pressed, BOOL checked);

#undef CreateDialogIndirect
#undef CreateWindow
#ifndef OPENFMT_QT_LAYER

// окна
#undef CreateWindowEx
#define CreateWindowEx qsCreateWindowEx
#undef CreateWindowExW
#define CreateWindowExW qsCreateWindowEx
#undef DestroyWindow
#define DestroyWindow QS_DestroyWindow
#undef DefWindowProc
#define DefWindowProc QS_DefWindowProc
#undef DefWindowProcW
#define DefWindowProcW QS_DefWindowProc
#undef CallWindowProc
#define CallWindowProc QS_CallWindowProc
#undef CallWindowProcW
#define CallWindowProcW QS_CallWindowProc
#undef DefFrameProc
#define DefFrameProc QS_DefFrameProc
#undef DefFrameProcW
#define DefFrameProcW QS_DefFrameProc
#undef DefMDIChildProc
#define DefMDIChildProc QS_DefMDIChildProc
#undef DefMDIChildProcW
#define DefMDIChildProcW QS_DefMDIChildProc
#undef DefDlgProc
#define DefDlgProc QS_DefDlgProc
#undef DefDlgProcW
#define DefDlgProcW QS_DefDlgProc
#undef RegisterClass
#define RegisterClass QS_RegisterClass
#undef RegisterClassW
#define RegisterClassW QS_RegisterClass
#undef RegisterClassEx
#define RegisterClassEx QS_RegisterClassEx
#undef RegisterClassExW
#define RegisterClassExW QS_RegisterClassEx
#undef UnregisterClass
#define UnregisterClass QS_UnregisterClass
#undef UnregisterClassW
#define UnregisterClassW QS_UnregisterClass
#undef GetClassInfo
#define GetClassInfo QS_GetClassInfo
#undef GetClassInfoW
#define GetClassInfoW QS_GetClassInfo
#undef GetClassName
#define GetClassName QS_GetClassName
#undef GetClassNameW
#define GetClassNameW QS_GetClassName
#undef GetClassLongPtr
#define GetClassLongPtr QS_GetClassLongPtr
#undef GetClassLongPtrW
#define GetClassLongPtrW QS_GetClassLongPtr
#undef SetClassLongPtr
#define SetClassLongPtr QS_SetClassLongPtr
#undef SetClassLongPtrW
#define SetClassLongPtrW QS_SetClassLongPtr
#undef GetWindowLong
#define GetWindowLong QS_GetWindowLong
#undef GetWindowLongW
#define GetWindowLongW QS_GetWindowLong
#undef SetWindowLong
#define SetWindowLong QS_SetWindowLong
#undef SetWindowLongW
#define SetWindowLongW QS_SetWindowLong
#undef GetWindowLongPtr
#define GetWindowLongPtr QS_GetWindowLongPtr
#undef GetWindowLongPtrW
#define GetWindowLongPtrW QS_GetWindowLongPtr
#undef SetWindowLongPtr
#define SetWindowLongPtr QS_SetWindowLongPtr
#undef SetWindowLongPtrW
#define SetWindowLongPtrW QS_SetWindowLongPtr
#undef IsWindow
#define IsWindow QS_IsWindow
#undef IsChild
#define IsChild QS_IsChild
#undef IsWindowVisible
#define IsWindowVisible QS_IsWindowVisible
#undef IsWindowEnabled
#define IsWindowEnabled QS_IsWindowEnabled
#undef IsIconic
#define IsIconic QS_IsIconic
#undef IsZoomed
#define IsZoomed QS_IsZoomed
#undef EnableWindow
#define EnableWindow QS_EnableWindow
#undef ShowWindow
#define ShowWindow QS_ShowWindow
#undef ShowOwnedPopups
#define ShowOwnedPopups QS_ShowOwnedPopups
#undef SetWindowPos
#define SetWindowPos QS_SetWindowPos
#undef MoveWindow
#define MoveWindow QS_MoveWindow
#undef BringWindowToTop
#define BringWindowToTop QS_BringWindowToTop
#undef BeginDeferWindowPos
#define BeginDeferWindowPos QS_BeginDeferWindowPos
#undef DeferWindowPos
#define DeferWindowPos QS_DeferWindowPos
#undef EndDeferWindowPos
#define EndDeferWindowPos QS_EndDeferWindowPos
#undef GetWindowPlacement
#define GetWindowPlacement QS_GetWindowPlacement
#undef SetWindowPlacement
#define SetWindowPlacement QS_SetWindowPlacement
#undef GetWindowRect
#define GetWindowRect QS_GetWindowRect
#undef GetClientRect
#define GetClientRect QS_GetClientRect
#undef ClientToScreen
#define ClientToScreen QS_ClientToScreen
#undef ScreenToClient
#define ScreenToClient QS_ScreenToClient
#undef MapWindowPoints
#define MapWindowPoints QS_MapWindowPoints
#undef GetParent
#define GetParent QS_GetParent
#undef SetParent
#define SetParent QS_SetParent
#undef GetWindow
#define GetWindow QS_GetWindow
#undef GetTopWindow
#define GetTopWindow QS_GetTopWindow
#undef GetAncestor
#define GetAncestor QS_GetAncestor
#undef GetLastActivePopup
#define GetLastActivePopup QS_GetLastActivePopup
#undef ChildWindowFromPoint
#define ChildWindowFromPoint QS_ChildWindowFromPoint
#undef ChildWindowFromPointEx
#define ChildWindowFromPointEx QS_ChildWindowFromPointEx
#undef WindowFromPoint
#define WindowFromPoint QS_WindowFromPoint
#undef WindowFromDC
#define WindowFromDC QS_WindowFromDC
#undef EnumChildWindows
#define EnumChildWindows QS_EnumChildWindows
#undef EnumThreadWindows
#define EnumThreadWindows QS_EnumThreadWindows
#undef SetWindowText
#define SetWindowText qsSetWindowText
#undef SetWindowTextW
#define SetWindowTextW qsSetWindowText
#undef GetWindowText
#define GetWindowText QS_GetWindowText
#undef GetWindowTextW
#define GetWindowTextW QS_GetWindowText
#undef GetWindowTextLength
#define GetWindowTextLength QS_GetWindowTextLength
#undef GetWindowTextLengthW
#define GetWindowTextLengthW QS_GetWindowTextLength
#undef GetWindowTextA
#define GetWindowTextA QS_GetWindowTextA
#undef GetWindowTextLengthA
#define GetWindowTextLengthA QS_GetWindowTextLengthA
#undef SetWindowTextA
#define SetWindowTextA QS_SetWindowTextA
#undef SetProp
#define SetProp QS_SetProp
#undef SetPropW
#define SetPropW QS_SetProp
#undef GetProp
#define GetProp QS_GetProp
#undef GetPropW
#define GetPropW QS_GetProp
#undef RemoveProp
#define RemoveProp QS_RemoveProp
#undef RemovePropW
#define RemovePropW QS_RemoveProp
#undef GetWindowThreadProcessId
#define GetWindowThreadProcessId QS_GetWindowThreadProcessId
#undef SetWindowSubclass
#define SetWindowSubclass QS_SetWindowSubclass
#undef DefSubclassProc
#define DefSubclassProc QS_DefSubclassProc
#undef RemoveWindowSubclass
#define RemoveWindowSubclass QS_RemoveWindowSubclass
#undef LockWindowUpdate
#define LockWindowUpdate QS_LockWindowUpdate
#undef SetForegroundWindow
#define SetForegroundWindow QS_SetForegroundWindow
#undef GetForegroundWindow
#define GetForegroundWindow QS_GetForegroundWindow
#undef SetActiveWindow
#define SetActiveWindow QS_SetActiveWindow
#undef GetActiveWindow
#define GetActiveWindow QS_GetActiveWindow
#undef SetFocus
#define SetFocus QS_SetFocus
#undef GetFocus
#define GetFocus QS_GetFocus
#undef SetCapture
#define SetCapture QS_SetCapture
#undef GetCapture
#define GetCapture QS_GetCapture
#undef ReleaseCapture
#define ReleaseCapture QS_ReleaseCapture
#undef SetWindowRgn
#define SetWindowRgn QS_SetWindowRgn
#undef GetGUIThreadInfo
#define GetGUIThreadInfo QS_GetGUIThreadInfo

// сообщения
#undef SendMessage
#define SendMessage qsSendMessage
#undef SendMessageW
#define SendMessageW qsSendMessage
#undef PostMessage
#define PostMessage QS_PostMessage
#undef PostMessageW
#define PostMessageW QS_PostMessage
#undef SendMessageTimeout
#define SendMessageTimeout QS_SendMessageTimeout
#undef SendMessageTimeoutW
#define SendMessageTimeoutW QS_SendMessageTimeout
#undef SendNotifyMessage
#define SendNotifyMessage QS_SendNotifyMessage
#undef SendNotifyMessageW
#define SendNotifyMessageW QS_SendNotifyMessage
#undef SendDlgItemMessage
#define SendDlgItemMessage QS_SendDlgItemMessage
#undef SendDlgItemMessageW
#define SendDlgItemMessageW QS_SendDlgItemMessage
#undef PeekMessage
#define PeekMessage QS_PeekMessage
#undef PeekMessageW
#define PeekMessageW QS_PeekMessage
#undef GetMessage
#define GetMessage QS_GetMessage
#undef GetMessageW
#define GetMessageW QS_GetMessage
#undef DispatchMessage
#define DispatchMessage QS_DispatchMessage
#undef DispatchMessageW
#define DispatchMessageW QS_DispatchMessage
#undef TranslateMessage
#define TranslateMessage QS_TranslateMessage
#undef PostQuitMessage
#define PostQuitMessage QS_PostQuitMessage
#undef PostThreadMessage
#define PostThreadMessage QS_PostThreadMessage
#undef PostThreadMessageW
#define PostThreadMessageW QS_PostThreadMessage
#undef ReplyMessage
#define ReplyMessage QS_ReplyMessage
#undef MsgWaitForMultipleObjects
#define MsgWaitForMultipleObjects QS_MsgWaitForMultipleObjects
#undef SetTimer
#define SetTimer QS_SetTimer
#undef KillTimer
#define KillTimer QS_KillTimer
#undef IsDialogMessage
#define IsDialogMessage QS_IsDialogMessage
#undef IsDialogMessageW
#define IsDialogMessageW QS_IsDialogMessage
#undef TranslateMDISysAccel
#define TranslateMDISysAccel QS_TranslateMDISysAccel
#undef TranslateAccelerator
#define TranslateAccelerator QS_TranslateAccelerator
#undef TranslateAcceleratorW
#define TranslateAcceleratorW QS_TranslateAccelerator
#undef SetWindowsHookEx
#define SetWindowsHookEx QS_SetWindowsHookEx
#undef SetWindowsHookExW
#define SetWindowsHookExW QS_SetWindowsHookEx
#undef UnhookWindowsHookEx
#define UnhookWindowsHookEx QS_UnhookWindowsHookEx
#undef CallNextHookEx
#define CallNextHookEx QS_CallNextHookEx

// рисование
#undef BeginPaint
#define BeginPaint QS_BeginPaint
#undef EndPaint
#define EndPaint QS_EndPaint
#undef GetDC
#define GetDC QS_GetDC
#undef GetWindowDC
#define GetWindowDC QS_GetWindowDC
#undef ReleaseDC
#define ReleaseDC QS_ReleaseDC
#undef InvalidateRect
#define InvalidateRect QS_InvalidateRect
#undef InvalidateRgn
#define InvalidateRgn QS_InvalidateRgn
#undef ValidateRect
#define ValidateRect QS_ValidateRect
#undef UpdateWindow
#define UpdateWindow QS_UpdateWindow
#undef RedrawWindow
#define RedrawWindow QS_RedrawWindow
#undef GetUpdateRect
#define GetUpdateRect QS_GetUpdateRect
#undef GetUpdateRgn
#define GetUpdateRgn QS_GetUpdateRgn
#undef ScrollWindow
#define ScrollWindow QS_ScrollWindow
#undef ScrollWindowEx
#define ScrollWindowEx QS_ScrollWindowEx

// полосы прокрутки
#undef SetScrollInfo
#define SetScrollInfo QS_SetScrollInfo
#undef GetScrollInfo
#define GetScrollInfo QS_GetScrollInfo
#undef SetScrollPos
#define SetScrollPos QS_SetScrollPos
#undef GetScrollPos
#define GetScrollPos QS_GetScrollPos
#undef SetScrollRange
#define SetScrollRange QS_SetScrollRange
#undef GetScrollRange
#define GetScrollRange QS_GetScrollRange
#undef ShowScrollBar
#define ShowScrollBar QS_ShowScrollBar
#undef EnableScrollBar
#define EnableScrollBar QS_EnableScrollBar

// диалоги
#undef CreateDialogIndirectParam
#define CreateDialogIndirectParam QS_CreateDialogIndirectParam
#undef CreateDialogIndirectParamW
#define CreateDialogIndirectParamW QS_CreateDialogIndirectParam
#undef EndDialog
#define EndDialog QS_EndDialog
#undef GetDlgItem
#define GetDlgItem QS_GetDlgItem
#undef GetDlgCtrlID
#define GetDlgCtrlID QS_GetDlgCtrlID
#undef GetDlgItemInt
#define GetDlgItemInt QS_GetDlgItemInt
#undef SetDlgItemInt
#define SetDlgItemInt QS_SetDlgItemInt
#undef GetDlgItemText
#define GetDlgItemText QS_GetDlgItemText
#undef GetDlgItemTextW
#define GetDlgItemTextW QS_GetDlgItemText
#undef SetDlgItemText
#define SetDlgItemText qsSetDlgItemText
#undef SetDlgItemTextW
#define SetDlgItemTextW qsSetDlgItemText
#undef CheckDlgButton
#define CheckDlgButton QS_CheckDlgButton
#undef IsDlgButtonChecked
#define IsDlgButtonChecked QS_IsDlgButtonChecked
#undef CheckRadioButton
#define CheckRadioButton QS_CheckRadioButton
#undef GetNextDlgTabItem
#define GetNextDlgTabItem QS_GetNextDlgTabItem
#undef GetNextDlgGroupItem
#define GetNextDlgGroupItem QS_GetNextDlgGroupItem
#undef MapDialogRect
#define MapDialogRect QS_MapDialogRect
#undef MessageBox
#define MessageBox qsMessageBox
#undef MessageBoxW
#define MessageBoxW qsMessageBox
#undef GetComboBoxInfo
#define GetComboBoxInfo QS_GetComboBoxInfo

// меню
#undef GetMenu
#define GetMenu QS_GetMenu
#undef SetMenu
#define SetMenu QS_SetMenu
#undef DrawMenuBar
#define DrawMenuBar QS_DrawMenuBar
#undef TrackPopupMenu
#define TrackPopupMenu QS_TrackPopupMenu
#undef TrackPopupMenuEx
#define TrackPopupMenuEx QS_TrackPopupMenuEx
#undef GetMenuBarInfo
#define GetMenuBarInfo QS_GetMenuBarInfo
#undef GetMenuItemRect
#define GetMenuItemRect QS_GetMenuItemRect
#undef SetMenuItemInfo
#define SetMenuItemInfo QS_SetMenuItemInfo

// мышь и прочее
#undef TrackMouseEvent
#define TrackMouseEvent QS_TrackMouseEvent
#undef SetCursor
#define SetCursor QS_SetCursor
#undef ShellExecute
#define ShellExecute QS_ShellExecute
#undef ShellExecuteW
#define ShellExecuteW QS_ShellExecute
#undef SHFileOperation
#define SHFileOperation QS_SHFileOperation
#undef SHFileOperationW
#define SHFileOperationW QS_SHFileOperation
#undef GetKeyState
#define GetKeyState QS_GetKeyState
#undef GetAsyncKeyState
#define GetAsyncKeyState QS_GetAsyncKeyState
#undef GetKeyboardState
#define GetKeyboardState QS_GetKeyboardState
#undef GetCursorPos
#define GetCursorPos QS_GetCursorPos
#undef SendInput
#define SendInput QS_SendInput
#undef OpenClipboard
#define OpenClipboard QS_OpenClipboard
#undef CloseClipboard
#define CloseClipboard QS_CloseClipboard
#undef EmptyClipboard
#define EmptyClipboard QS_EmptyClipboard
#undef SetClipboardData
#define SetClipboardData QS_SetClipboardData
#undef GetClipboardData
#define GetClipboardData QS_GetClipboardData
#undef IsClipboardFormatAvailable
#define IsClipboardFormatAvailable QS_IsClipboardFormatAvailable
#undef RegisterDragDrop
#define RegisterDragDrop QS_RegisterDragDrop
#undef RevokeDragDrop
#define RevokeDragDrop QS_RevokeDragDrop
#undef DragAcceptFiles
#define DragAcceptFiles QS_DragAcceptFiles
#undef MonitorFromWindow
#define MonitorFromWindow QS_MonitorFromWindow
#undef GetDpiForWindow
#define GetDpiForWindow QS_GetDpiForWindow
#undef GetSystemMetrics
#define GetSystemMetrics QS_GetSystemMetrics
#undef SystemParametersInfo
#define SystemParametersInfo QS_SystemParametersInfo
#undef SystemParametersInfoW
#define SystemParametersInfoW QS_SystemParametersInfo
#undef GetDeviceCaps
#define GetDeviceCaps QS_GetDeviceCaps
#undef AdjustWindowRectEx
#define AdjustWindowRectEx QS_AdjustWindowRectEx
#undef ShutdownBlockReasonCreate
#define ShutdownBlockReasonCreate QS_ShutdownBlockReasonCreate
#undef ShutdownBlockReasonDestroy
#define ShutdownBlockReasonDestroy QS_ShutdownBlockReasonDestroy
#undef NotifyWinEvent
#define NotifyWinEvent QS_NotifyWinEvent
#undef SetWindowTheme
#define SetWindowTheme QS_SetWindowTheme
#undef OpenThemeData
#define OpenThemeData QS_OpenThemeData
#undef CloseThemeData
#define CloseThemeData QS_CloseThemeData
#undef DrawThemeBackground
#define DrawThemeBackground QS_DrawThemeBackground
#undef GetThemePartSize
#define GetThemePartSize QS_GetThemePartSize
#undef MessageBeep
#define MessageBeep QS_MessageBeep
#undef GetRandomRgn
#define GetRandomRgn QS_GetRandomRgn
#undef CreateCompatibleBitmap
#define CreateCompatibleBitmap QS_CreateCompatibleBitmap
#undef EnableThemeDialogTexture
#define EnableThemeDialogTexture QS_EnableThemeDialogTexture

// точки, линии, текст
#undef CreateCompatibleDC
#define CreateCompatibleDC QS_CreateCompatibleDC
#undef DeleteDC
#define DeleteDC QS_DeleteDC
#undef SaveDC
#define SaveDC QS_SaveDC
#undef RestoreDC
#define RestoreDC QS_RestoreDC
#undef SelectObject
#define SelectObject QS_SelectObject
#undef DeleteObject
#define DeleteObject QS_DeleteObject
#undef GetObject
#define GetObject QS_GetObject
#undef GetObjectW
#define GetObjectW QS_GetObject
#undef GetStockObject
#define GetStockObject QS_GetStockObject
#undef CreatePen
#define CreatePen QS_CreatePen
#undef ExtCreatePen
#define ExtCreatePen QS_ExtCreatePen
#undef CreateSolidBrush
#define CreateSolidBrush QS_CreateSolidBrush
#undef CreateHatchBrush
#define CreateHatchBrush QS_CreateHatchBrush
#undef CreatePatternBrush
#define CreatePatternBrush QS_CreatePatternBrush
#undef CreateFontIndirect
#define CreateFontIndirect QS_CreateFontIndirect
#undef CreateFontIndirectW
#define CreateFontIndirectW QS_CreateFontIndirect
#undef CreateFont
#define CreateFont QS_CreateFont
#undef CreateFontW
#define CreateFontW QS_CreateFont
#undef GetSysColor
#define GetSysColor qsGetSysColor
#undef GetSysColorBrush
#define GetSysColorBrush qsGetSysColorBrush
#undef CreateRectRgn
#define CreateRectRgn QS_CreateRectRgn
#undef CreateRectRgnIndirect
#define CreateRectRgnIndirect QS_CreateRectRgnIndirect
#undef CreatePolygonRgn
#define CreatePolygonRgn QS_CreatePolygonRgn
#undef SetRectRgn
#define SetRectRgn QS_SetRectRgn
#undef CombineRgn
#define CombineRgn QS_CombineRgn
#undef OffsetRgn
#define OffsetRgn QS_OffsetRgn
#undef GetRgnBox
#define GetRgnBox QS_GetRgnBox
#undef PtInRegion
#define PtInRegion QS_PtInRegion
#undef EqualRgn
#define EqualRgn QS_EqualRgn
#undef GetRegionData
#define GetRegionData QS_GetRegionData
#undef CreateBitmap
#define CreateBitmap QS_CreateBitmap
#undef GetBitmapBits
#define GetBitmapBits QS_GetBitmapBits
#undef LoadBitmap
#define LoadBitmap QS_LoadBitmap
#undef LoadBitmapW
#define LoadBitmapW QS_LoadBitmap
#undef LoadIcon
#define LoadIcon QS_LoadIcon
#undef LoadIconW
#define LoadIconW QS_LoadIcon
#undef LoadCursor
#define LoadCursor QS_LoadCursor
#undef LoadCursorW
#define LoadCursorW QS_LoadCursor
#undef LoadImage
#define LoadImage QS_LoadImage
#undef LoadImageW
#define LoadImageW QS_LoadImage
#undef DestroyIcon
#define DestroyIcon QS_DestroyIcon
#undef GetIconInfo
#define GetIconInfo QS_GetIconInfo
#undef GetCurrentObject
#define GetCurrentObject QS_GetCurrentObject
#undef GetObjectType
#define GetObjectType QS_GetObjectType
#undef CreateDIBSection
#define CreateDIBSection QS_CreateDIBSection
#undef SetDIBits
#define SetDIBits QS_SetDIBits
#undef GetDIBits
#define GetDIBits QS_GetDIBits
#undef GdiFlush
#define GdiFlush QS_GdiFlush
#undef SetTextColor
#define SetTextColor QS_SetTextColor
#undef SetBkColor
#define SetBkColor QS_SetBkColor
#undef SetDCPenColor
#define SetDCPenColor QS_SetDCPenColor
#undef SetDCBrushColor
#define SetDCBrushColor QS_SetDCBrushColor
#undef SetBkMode
#define SetBkMode QS_SetBkMode
#undef SetROP2
#define SetROP2 QS_SetROP2
#undef SetStretchBltMode
#define SetStretchBltMode QS_SetStretchBltMode
#undef SetPolyFillMode
#define SetPolyFillMode QS_SetPolyFillMode
#undef SetTextAlign
#define SetTextAlign QS_SetTextAlign
#undef GetTextColor
#define GetTextColor QS_GetTextColor
#undef GetBkColor
#define GetBkColor QS_GetBkColor
#undef GetDCPenColor
#define GetDCPenColor QS_GetDCPenColor
#undef GetDCBrushColor
#define GetDCBrushColor QS_GetDCBrushColor
#undef GetBkMode
#define GetBkMode QS_GetBkMode
#undef GetTextAlign
#define GetTextAlign QS_GetTextAlign
#undef SetMapMode
#define SetMapMode QS_SetMapMode
#undef SetGraphicsMode
#define SetGraphicsMode QS_SetGraphicsMode
#undef GetLayout
#define GetLayout QS_GetLayout
#undef SetViewportOrgEx
#define SetViewportOrgEx QS_SetViewportOrgEx
#undef SetWindowOrgEx
#define SetWindowOrgEx QS_SetWindowOrgEx
#undef GetViewportOrgEx
#define GetViewportOrgEx QS_GetViewportOrgEx
#undef SetBrushOrgEx
#define SetBrushOrgEx QS_SetBrushOrgEx
#undef DPtoLP
#define DPtoLP QS_DPtoLP
#undef LPtoDP
#define LPtoDP QS_LPtoDP
#undef GetClipBox
#define GetClipBox QS_GetClipBox
#undef SelectClipRgn
#define SelectClipRgn QS_SelectClipRgn
#undef ExtSelectClipRgn
#define ExtSelectClipRgn QS_ExtSelectClipRgn
#undef ExcludeClipRect
#define ExcludeClipRect QS_ExcludeClipRect
#undef IntersectClipRect
#define IntersectClipRect QS_IntersectClipRect
#undef RectVisible
#define RectVisible QS_RectVisible
#undef PtVisible
#define PtVisible QS_PtVisible
#undef FillRect
#define FillRect QS_FillRect
#undef FrameRect
#define FrameRect QS_FrameRect
#undef InvertRect
#define InvertRect QS_InvertRect
#undef DrawFocusRect
#define DrawFocusRect QS_DrawFocusRect
#undef DrawEdge
#define DrawEdge QS_DrawEdge
#undef DrawFrameControl
#define DrawFrameControl QS_DrawFrameControl
#undef GradientFill
#define GradientFill QS_GradientFill
#undef MoveToEx
#define MoveToEx QS_MoveToEx
#undef LineTo
#define LineTo QS_LineTo
#undef Polyline
#define Polyline QS_Polyline
#undef PolyPolyline
#define PolyPolyline QS_PolyPolyline
#undef PolyBezier
#define PolyBezier QS_PolyBezier
#undef Polygon
#define Polygon QS_Polygon
#undef PolyPolygon
#define PolyPolygon QS_PolyPolygon
#undef Rectangle
#define Rectangle QS_Rectangle
#undef RoundRect
#define RoundRect QS_RoundRect
#undef Ellipse
#define Ellipse QS_Ellipse
#undef Arc
#define Arc QS_Arc
#undef GetPixel
#define GetPixel QS_GetPixel
#undef SetPixel
#define SetPixel QS_SetPixel
#undef SetPixelV
#define SetPixelV QS_SetPixelV
#undef PatBlt
#define PatBlt QS_PatBlt
#undef BitBlt
#define BitBlt QS_BitBlt
#undef StretchBlt
#define StretchBlt QS_StretchBlt
#undef TransparentBlt
#define TransparentBlt QS_TransparentBlt
#undef AlphaBlend
#define AlphaBlend QS_AlphaBlend
#undef SetDIBitsToDevice
#define SetDIBitsToDevice QS_SetDIBitsToDevice
#undef StretchDIBits
#define StretchDIBits QS_StretchDIBits
#undef DrawIcon
#define DrawIcon QS_DrawIcon
#undef DrawIconEx
#define DrawIconEx QS_DrawIconEx
#undef ImageList_Draw
#define ImageList_Draw QS_ImageList_Draw
#undef ImageList_DrawEx
#define ImageList_DrawEx QS_ImageList_DrawEx
#undef ImageList_DrawIndirect
#define ImageList_DrawIndirect QS_ImageList_DrawIndirect
#undef DrawText
#define DrawText qsDrawText
#undef DrawTextW
#define DrawTextW qsDrawText
#undef ExtTextOut
#define ExtTextOut QS_ExtTextOut
#undef ExtTextOutW
#define ExtTextOutW QS_ExtTextOut
#undef TextOut
#define TextOut QS_TextOut
#undef TextOutW
#define TextOutW QS_TextOut
#undef GetTextExtentPoint32
#define GetTextExtentPoint32 QS_GetTextExtentPoint32
#undef GetTextExtentPoint32W
#define GetTextExtentPoint32W QS_GetTextExtentPoint32
#undef GetTextMetrics
#define GetTextMetrics QS_GetTextMetrics
#undef GetTextMetricsW
#define GetTextMetricsW QS_GetTextMetrics
#undef GetTextFace
#define GetTextFace QS_GetTextFace
#undef GetTextFaceW
#define GetTextFaceW QS_GetTextFace
#undef GetCharWidth32
#define GetCharWidth32 QS_GetCharWidth32
#undef GetCharWidth32W
#define GetCharWidth32W QS_GetCharWidth32
#undef DrawTextA
#define DrawTextA QS_DrawTextA
#undef ExtTextOutA
#define ExtTextOutA QS_ExtTextOutA
#undef GetTextExtentPoint32A
#define GetTextExtentPoint32A QS_GetTextExtentPoint32A

// списки значков
#undef ImageList_Create
#define ImageList_Create QS_ImageList_Create
#undef ImageList_Destroy
#define ImageList_Destroy QS_ImageList_Destroy
#undef ImageList_Add
#define ImageList_Add QS_ImageList_Add
#undef ImageList_AddMasked
#define ImageList_AddMasked QS_ImageList_AddMasked
#undef ImageList_Replace
#define ImageList_Replace QS_ImageList_Replace
#undef ImageList_ReplaceIcon
#define ImageList_ReplaceIcon QS_ImageList_ReplaceIcon
#undef ImageList_Remove
#define ImageList_Remove QS_ImageList_Remove
#undef ImageList_SetIconSize
#define ImageList_SetIconSize QS_ImageList_SetIconSize
#undef ImageList_SetImageCount
#define ImageList_SetImageCount QS_ImageList_SetImageCount
#undef ImageList_GetImageCount
#define ImageList_GetImageCount QS_ImageList_GetImageCount
#undef ImageList_GetIconSize
#define ImageList_GetIconSize QS_ImageList_GetIconSize
#undef ImageList_SetBkColor
#define ImageList_SetBkColor QS_ImageList_SetBkColor
#undef ImageList_GetBkColor
#define ImageList_GetBkColor QS_ImageList_GetBkColor
#undef ImageList_SetOverlayImage
#define ImageList_SetOverlayImage QS_ImageList_SetOverlayImage
#undef ImageList_GetIcon
#define ImageList_GetIcon QS_ImageList_GetIcon
#undef ImageList_GetImageInfo
#define ImageList_GetImageInfo QS_ImageList_GetImageInfo

#define CreateWindow(cls, text, style, x, y, cx, cy, parent, menu, instance, param) qsCreateWindowEx(0, cls, text, style, x, y, cx, cy, parent, menu, instance, param)
#define CreateDialogIndirect(instance, source, parent, proc) QS_CreateDialogIndirectParam(instance, source, parent, proc, 0)
#endif
