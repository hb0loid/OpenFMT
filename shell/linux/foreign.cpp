/*
 * foreign.cpp
 * -----------
 * Purpose: What shell/qt asks about windows of other programs, dialogs that Windows runs itself, and parts of Windows that Linux does not have.
 * Notes  : There are no such windows here, so every answer is "nothing".
 * Authors: OpenFMT
 */

#include "system.h"

#include <commctrl.h>
#include <htmlhelp.h>
#include <shlwapi.h>
#include <uxtheme.h>

extern "C"
{

BOOL WINAPI CheckRadioButton(HWND, int, int, int) { return FALSE; }
BOOL WINAPI DestroyWindow(HWND) { return FALSE; }
BOOL WINAPI DeviceIoControl(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED) { return FALSE; }
BOOL WINAPI DrawMenuBar(HWND) { return FALSE; }
BOOL WINAPI DuplicateHandle(HANDLE, HANDLE, HANDLE, HANDLE*, DWORD, BOOL, DWORD) { return FALSE; }
BOOL WINAPI EnableWindow(HWND, BOOL) { return FALSE; }
BOOL WINAPI EndPaint(HWND, const PAINTSTRUCT*) { return FALSE; }
BOOL WINAPI EnumChildWindows(HWND, WNDENUMPROC, LPARAM) { return FALSE; }
BOOL WINAPI GetClassInfoExW(HINSTANCE, LPCWSTR, WNDCLASSEXW *) { return FALSE; }
BOOL WINAPI GetClientRect(HWND, LPRECT) { return FALSE; }
BOOL WINAPI GetComboBoxInfo(HWND, PCOMBOBOXINFO) { return FALSE; }
BOOL WINAPI GetFileVersionInfoW(LPCWSTR, DWORD, DWORD, LPVOID) { return FALSE; }
BOOL WINAPI GetMenuBarInfo(HWND, LONG, LONG, PMENUBARINFO) { return FALSE; }
BOOL WINAPI GetMenuItemRect(HWND, HMENU, UINT, LPRECT) { return FALSE; }
BOOL WINAPI GetMessageW(LPMSG, HWND, UINT, UINT) { return FALSE; }
BOOL WINAPI GetScrollInfo(HWND, INT, LPSCROLLINFO) { return FALSE; }
BOOL WINAPI GetScrollRange(HWND, INT, LPINT, LPINT) { return FALSE; }
BOOL WINAPI GetUpdateRect(HWND, LPRECT, BOOL) { return FALSE; }
BOOL WINAPI GetWindowPlacement(HWND, LPWINDOWPLACEMENT) { return FALSE; }
BOOL WINAPI InvalidateRect(HWND, const RECT*, BOOL) { return FALSE; }
BOOL WINAPI IsChild(HWND, HWND) { return FALSE; }
BOOL WINAPI IsDialogMessageW(HWND, LPMSG) { return FALSE; }
BOOL WINAPI IsIconic(HWND) { return FALSE; }
BOOL WINAPI IsWindowEnabled(HWND) { return FALSE; }
BOOL WINAPI IsZoomed(HWND) { return FALSE; }
BOOL WINAPI KillTimer(HWND, UINT_PTR) { return FALSE; }
BOOL WINAPI MapDialogRect(HWND, LPRECT) { return FALSE; }
BOOL WINAPI MoveWindow(HWND, INT, INT, INT, INT, BOOL) { return FALSE; }
BOOL WINAPI PeekMessageW(LPMSG, HWND, UINT, UINT, UINT) { return FALSE; }
BOOL WINAPI PostMessageW(HWND, UINT, WPARAM, LPARAM) { return FALSE; }
BOOL WINAPI RedrawWindow(HWND, const RECT*, HRGN, UINT) { return FALSE; }
BOOL WINAPI ReleaseCapture(void) { return FALSE; }
BOOL WINAPI RemoveWindowSubclass(HWND, SUBCLASSPROC, UINT_PTR) { return FALSE; }
BOOL WINAPI ScreenToClient(HWND, LPPOINT) { return FALSE; }
BOOL WINAPI SendNotifyMessageW(HWND, UINT, WPARAM, LPARAM) { return FALSE; }
BOOL WINAPI SetForegroundWindow(HWND) { return FALSE; }
BOOL WINAPI SetMenu(HWND, HMENU) { return FALSE; }
BOOL WINAPI SetPropW(HWND, LPCWSTR, HANDLE) { return FALSE; }
BOOL WINAPI SetScrollRange(HWND, INT, INT, INT, BOOL) { return FALSE; }
BOOL WINAPI SetWindowPlacement(HWND, const WINDOWPLACEMENT*) { return FALSE; }
BOOL WINAPI SetWindowSubclass(HWND, SUBCLASSPROC, UINT_PTR, DWORD_PTR) { return FALSE; }
BOOL WINAPI SetWindowTextW(HWND, LPCWSTR) { return FALSE; }
BOOL WINAPI ShowOwnedPopups(HWND, BOOL) { return FALSE; }
BOOL WINAPI ShowScrollBar(HWND, INT, BOOL) { return FALSE; }
BOOL WINAPI TrackMouseEvent(LPTRACKMOUSEEVENT) { return FALSE; }
BOOL WINAPI TrackPopupMenu(HMENU, UINT, INT, INT, INT, HWND, const RECT*) { return FALSE; }
BOOL WINAPI TrackPopupMenuEx(HMENU, UINT, INT, INT, HWND, LPTPMPARAMS) { return FALSE; }
BOOL WINAPI TranslateMessage(const MSG*) { return FALSE; }
BOOL WINAPI UiaClientsAreListening(void) { return FALSE; }
BOOL WINAPI UnhookWindowsHookEx(HHOOK) { return FALSE; }
BOOL WINAPI UnmapViewOfFile(LPCVOID) { return FALSE; }
BOOL WINAPI UpdateWindow(HWND) { return FALSE; }
BOOL WINAPI ValidateRect(HWND, const RECT*) { return FALSE; }
BOOL WINAPI VerQueryValueW(LPCVOID, LPCWSTR, LPVOID*, PUINT) { return FALSE; }
BOOL WINAPI VirtualProtect(LPVOID, SIZE_T, DWORD, LPDWORD) { return FALSE; }
DWORD WINAPI GetFileVersionInfoSizeW(LPCWSTR, LPDWORD) { return 0; }
DWORD WINAPI GetMessagePos(void) { return 0; }
DWORD WINAPI GetWindowThreadProcessId(HWND, LPDWORD) { return 0; }
HANDLE WINAPI CreateFileMappingW(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCWSTR) { return nullptr; }
HANDLE WINAPI GetPropW(HWND, LPCWSTR) { return nullptr; }
HANDLE WINAPI OpenFileMappingW(DWORD, BOOL, LPCWSTR) { return nullptr; }
HANDLE WINAPI RemovePropW(HWND, LPCWSTR) { return nullptr; }
HDC WINAPI BeginPaint(HWND, LPPAINTSTRUCT) { return nullptr; }
HDC WINAPI GetDC(HWND) { return nullptr; }
HDC WINAPI GetWindowDC(HWND) { return nullptr; }
HHOOK WINAPI SetWindowsHookExW(INT, HOOKPROC, HINSTANCE, DWORD) { return nullptr; }
HMENU WINAPI GetMenu(HWND) { return nullptr; }
HWND WINAPI ChildWindowFromPointEx(HWND, POINT, UINT) { return nullptr; }
HWND WINAPI GetAncestor(HWND, UINT) { return nullptr; }
HWND WINAPI GetCapture(void) { return nullptr; }
HWND WINAPI GetDlgItem(HWND, INT) { return nullptr; }
HWND WINAPI GetFocus(void) { return nullptr; }
HWND WINAPI GetLastActivePopup(HWND) { return nullptr; }
HWND WINAPI GetNextDlgGroupItem(HWND, HWND, BOOL) { return nullptr; }
HWND WINAPI GetNextDlgTabItem(HWND, HWND, BOOL) { return nullptr; }
HWND WINAPI GetParent(HWND) { return nullptr; }
HWND WINAPI GetWindow(HWND, UINT) { return nullptr; }
HWND WINAPI HtmlHelpW(HWND, LPCWSTR, UINT, DWORD_PTR) { return nullptr; }
HWND WINAPI SetActiveWindow(HWND) { return nullptr; }
HWND WINAPI SetCapture(HWND) { return nullptr; }
HWND WINAPI SetFocus(HWND) { return nullptr; }
HWND WINAPI SetParent(HWND, HWND) { return nullptr; }
INT WINAPI GetClassNameW(HWND, LPWSTR, INT) { return 0; }
INT WINAPI GetDlgCtrlID(HWND) { return 0; }
INT WINAPI GetScrollPos(HWND, INT) { return 0; }
INT WINAPI GetUpdateRgn(HWND, HRGN, BOOL) { return 0; }
INT WINAPI GetWindowTextA(HWND, LPSTR, INT) { return 0; }
INT WINAPI GetWindowTextLengthA(HWND) { return 0; }
INT WINAPI GetWindowTextLengthW(HWND) { return 0; }
INT WINAPI GetWindowTextW(HWND, LPWSTR, INT) { return 0; }
INT WINAPI MessageBoxW(HWND, LPCWSTR, LPCWSTR, UINT) { return 0; }
INT WINAPI ReleaseDC(HWND, HDC) { return 0; }
INT WINAPI ScrollWindowEx(HWND, INT, INT, const RECT*, const RECT*, HRGN, LPRECT, UINT) { return 0; }
INT WINAPI SetScrollInfo(HWND, INT, const SCROLLINFO*, BOOL) { return 0; }
INT WINAPI SetScrollPos(HWND, INT, INT, BOOL) { return 0; }
INT WINAPI TranslateAcceleratorW(HWND, HACCEL, LPMSG) { return 0; }
LONG WINAPI GetWindowLongW(HWND, INT) { return 0; }
LONG WINAPI SetWindowLongW(HWND, INT, LONG) { return 0; }
LONG_PTR WINAPI SetWindowLongPtrW(HWND, INT, LONG_PTR) { return 0; }
LPARAM WINAPI GetMessageExtraInfo(void) { return 0; }
LPARAM WINAPI SetMessageExtraInfo(LPARAM) { return 0; }
LPVOID WINAPI MapViewOfFile(HANDLE, DWORD, DWORD, DWORD, SIZE_T) { return nullptr; }
LRESULT WINAPI CallNextHookEx(HHOOK, INT, WPARAM, LPARAM) { return 0; }
LRESULT WINAPI CallWindowProcW(WNDPROC, HWND, UINT, WPARAM, LPARAM) { return 0; }
LRESULT WINAPI DefDlgProcW(HWND, UINT, WPARAM, LPARAM) { return 0; }
LRESULT WINAPI DefSubclassProc(HWND, UINT, WPARAM, LPARAM) { return 0; }
LRESULT WINAPI DefWindowProcW(HWND, UINT, WPARAM, LPARAM) { return 0; }
LRESULT WINAPI DispatchMessageW(const MSG*) { return 0; }
UINT_PTR WINAPI SetTimer(HWND, UINT_PTR, UINT, TIMERPROC) { return 0; }
ULONG_PTR WINAPI SetClassLongPtrW(HWND, INT, LONG_PTR) { return 0; }
VOID WINAPI NotifyWinEvent(DWORD, HWND, LONG, LONG) {}
ATOM WINAPI RegisterClassExW(const WNDCLASSEXW *) { return 0; }
ATOM WINAPI RegisterClassW(const WNDCLASSW *) { return 0; }
HWND WINAPI CreateWindowExW(DWORD, LPCWSTR, LPCWSTR, DWORD, INT, INT, INT, INT, HWND, HMENU, HINSTANCE, LPVOID) { return nullptr; }
HWND WINAPI GetDesktopWindow(void) { return nullptr; }
ATOM WINAPI GlobalAddAtomW(LPCWSTR) { return 0; }
void WINAPI InitCommonControls(void) {}
DWORD_PTR WINAPI SHGetFileInfoW(LPCWSTR, DWORD, SHFILEINFOW *, UINT, UINT) { return 0; }
int WINAPI GetRandomRgn(HDC, HRGN, INT) { return 0; }
HTHEME WINAPI OpenThemeData(HWND, LPCWSTR) { return nullptr; }
HRESULT WINAPI CloseThemeData(HTHEME) { return S_OK; }
HRESULT WINAPI SetWindowTheme(HWND, LPCWSTR, LPCWSTR) { return S_OK; }
HRESULT WINAPI EnableThemeDialogTexture(HWND, DWORD) { return S_OK; }
HRESULT WINAPI GetThemePartSize(HTHEME, HDC, int, int, RECT *, THEMESIZE, SIZE *) { return E_NOTIMPL; }

// Цвет, яркость и насыщенность — каждая от 0 до 240
void WINAPI ColorRGBToHLS(COLORREF color, LPWORD hue, LPWORD luminance, LPWORD saturation)
{
	const int r = GetRValue(color), g = GetGValue(color), b = GetBValue(color), high = std::max({r, g, b}), low = std::min({r, g, b}), sum = high + low, range = high - low;
	*luminance = static_cast<WORD>((sum * 240 + 255) / 510);
	*saturation = 0;
	*hue = 160;
	if(!range)
		return;
	*saturation = static_cast<WORD>(*luminance <= 120 ? (range * 240 + sum / 2) / sum : (range * 240 + (510 - sum) / 2) / (510 - sum));
	const auto part = [&](int value) { return ((high - value) * 40 + range / 2) / range; };
	int result = r == high ? part(b) - part(g) : g == high ? 80 + part(r) - part(b) : 160 + part(g) - part(r);
	if(result < 0)
		result += 240;
	*hue = static_cast<WORD>(result >= 240 ? result - 240 : result);
}

COLORREF WINAPI ColorHLSToRGB(WORD hue, WORD luminance, WORD saturation)
{
	if(!saturation)
	{
		const int grey = luminance * 255 / 240;
		return RGB(grey, grey, grey);
	}
	const int second = luminance <= 120 ? (luminance * (240 + saturation) + 120) / 240 : luminance + saturation - (luminance * saturation + 120) / 240, first = 2 * luminance - second;
	const auto channel = [&](int at)
	{
		at = at > 240 ? at - 240 : at < 0 ? at + 240 : at;
		const int value = at < 40 ? first + ((second - first) * at + 20) / 40 : at < 120 ? second : at < 160 ? first + ((second - first) * (160 - at) + 20) / 40 : first;
		return (value * 255 + 120) / 240;
	};
	return RGB(channel(hue + 80), channel(hue), channel(hue - 80));
}

}  // extern "C"
