/*
 * dpi.cpp
 * -------
 * Purpose: Screens of different resolution: sizes, system fonts, windows moving from one such screen to another.
 * Authors: OpenFMT
 */

#include "qs.h"
#include "draw.h"
#include <QtGui/QScreen>
#include "theme.h"

#include <algorithm>
#include <map>

namespace qs
{

/////////////////////////////////////////////////////////////////////////////
// Which screen counts

int SystemDpi()
{
	// Настройки экрана принадлежат автору, поэтому на проверках разрешение задаётся снаружи
	static const int forced = []
	{
		wchar_t text[16]{};
		if(!::GetEnvironmentVariableW(L"OPENFMT_PERF_SILENT", nullptr, 0) || !::GetEnvironmentVariableW(L"OPENFMT_TEST_DPI", text, static_cast<DWORD>(std::size(text))))
			return 0;
		return std::clamp(::_wtoi(text), 0, 480);
	}();
	if(forced || G().systemDpi)
		return forced ? forced : G().systemDpi;
	const int dpi = static_cast<int>(::GetDpiForSystem());
	return dpi > 0 ? dpi : USER_DEFAULT_SCREEN_DPI;
}

int NativeDpi(HWND native)
{
	const int system = SystemDpi(), dpi = static_cast<int>(::GetDpiForWindow(native));
	return (dpi <= 0 || system != static_cast<int>(::GetDpiForSystem())) ? system : dpi;
}

int DpiOf(const Win *win)
{
	while(win && win->Child() && win->parent)
		win = win->parent;
	return (win && win->dpi) ? win->dpi : SystemDpi();
}

int Dpi()
{
	if(G().dpi)
		return G().dpi;
	// Вне сообщений программа занята тем окном, с которым работают
	return (G().mixedDpi && G().active) ? DpiOf(G().active) : SystemDpi();
}

DpiScope::DpiScope(const Win *win) : m_saved(G().dpi)
{
	if(G().mixedDpi && win)
		G().dpi = DpiOf(win);
}

static RECT Convert(const RECT &rect, bool toReal)
{
	MONITORINFO seen{sizeof(seen)}, real{sizeof(real)};
	HMONITOR monitor = toReal ? ::MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST) : nullptr;
	{
		const RealContext context;
		if(!toReal)
			monitor = ::MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
		if(!::GetMonitorInfoW(monitor, &real))
			return rect;
	}
	if(!::GetMonitorInfoW(monitor, &seen) || ::EqualRect(&seen.rcMonitor, &real.rcMonitor))
		return rect;
	const RECT &from = toReal ? seen.rcMonitor : real.rcMonitor, &to = toReal ? real.rcMonitor : seen.rcMonitor;
	const auto x = [&](LONG value) { return to.left + ::MulDiv(value - from.left, to.right - to.left, from.right - from.left); };
	const auto y = [&](LONG value) { return to.top + ::MulDiv(value - from.top, to.bottom - to.top, from.bottom - from.top); };
	return {x(rect.left), y(rect.top), x(rect.right), y(rect.bottom)};
}

RECT RealRect(const RECT &rect) { return Convert(rect, true); }
RECT SeenRect(const RECT &rect) { return Convert(rect, false); }

int Scale(int value) { return ::MulDiv(value, Dpi(), USER_DEFAULT_SCREEN_DPI); }
qreal Scale(qreal value) { return value * Dpi() / USER_DEFAULT_SCREEN_DPI; }

int Metric(int index)
{
	const int dpi = Dpi();
	return dpi == static_cast<int>(::GetDpiForSystem()) ? ::GetSystemMetrics(index) : ::GetSystemMetricsForDpi(index, dpi);
}

// Рамку окна верхнего уровня рисует Windows, а она о разрешении, заданном для проверок, не знает
BOOL AddFrame(RECT &rect, DWORD style, bool menu, DWORD exStyle)
{
	const UINT dpi = (style & WS_CHILD) || !G().quiet ? Dpi() : ::GetDpiForSystem();
	if(!(style & WS_CHILD))
		exStyle &= ~(WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);  // вдавленной рамки у наших окон верхнего уровня нет
	return ::AdjustWindowRectExForDpi(&rect, style, menu, exStyle, dpi);
}

/////////////////////////////////////////////////////////////////////////////
// Fonts of the system: one set for every resolution, never freed

namespace
{

std::map<std::pair<SystemFont, int>, HFONT> fonts;

// Системный шрифт, который элемент взял себе сам, на новом экране меняется на такой же нужного размера
void Refont(Win &win, int from)
{
	if(win.control)
	{
		for(const auto &[key, font] : fonts)
		{
			if(font != win.control->font || key.second != from)
				continue;
			win.control->font = FontFor(key.first);
			break;
		}
	}
	for(Win *child : win.children)
		Refont(*child, from);
}

}  // namespace

HFONT FontFor(SystemFont which)
{
	const int dpi = Dpi();
	HFONT &font = fonts[{which, dpi}];
	if(font)
		return font;
	LOGFONTW log{};
	if(which == SystemFont::Views)
	{
		::SystemParametersInfoForDpi(SPI_GETICONTITLELOGFONT, sizeof(log), &log, 0, dpi);
	} else
	{
		NONCLIENTMETRICSW metrics{sizeof(metrics)};
		::SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi);
		log = which == SystemFont::Menu ? metrics.lfMenuFont : which == SystemFont::Status ? metrics.lfStatusFont : metrics.lfMessageFont;
	}
	font = QS_CreateFontIndirect(&log);
	return font;
}

/////////////////////////////////////////////////////////////////////////////
// A window has moved to another screen

namespace
{

// Сначала дети: до того, как что-нибудь сдвинется; потом, сверху вниз, когда родитель уже на новых местах
void Tell(const Win &win, UINT message, bool deepFirst)
{
	std::vector<HWND> children;
	for(const Win *child : win.children)
		children.push_back(child->hwnd);
	for(const HWND wnd : children)
	{
		if(!deepFirst)
			Send(W(wnd), message);
		if(const Win *child = W(wnd))
			Tell(*child, message, deepFirst);
		if(deepFirst)
			Send(W(wnd), message);
	}
}

// Места, какими они были до переезда: на них опирается пересчёт
void Keep(Win &win)
{
	win.before = win.client.size();
	win.placesBefore.clear();
	for(Win *child : win.children)
	{
		win.placesBefore.emplace_back(child->hwnd, child->rect);
		Keep(*child);
	}
}

void Refit(Win &win, int from, int to)
{
	const HWND wnd = win.hwnd;
	std::vector<HWND> children;
	for(const Win *child : win.children)
		children.push_back(child->hwnd);
	const QSize old = win.client.size();
	CalcFrame(win, true);
	if(!W(wnd))
		return;
	Arrange(win);
	win.placesBefore.clear();
	if(win.control)
		win.control->Rescaled(from, to);
	if(old != win.client.size())
		Send(&win, WM_SIZE, SIZE_RESTORED, Pack(QPoint(win.client.width(), win.client.height())));
	for(const HWND item : children)
	{
		if(Win *child = W(item))
			Refit(*child, from, to);
	}
}

}  // namespace

void DpiChanging(Win &win)
{
	const Depth depth;
	Keep(win);
	Tell(win, WM_DPICHANGED_BEFOREPARENT, true);
}

void DpiChanged(Win &win, int dpi, const RECT &place)
{
	const int old = DpiOf(&win);
	if(win.Child() || win.destroying || !win.area || dpi <= 0 || dpi == old)
		return;
	const HWND wnd = win.hwnd;
	const Depth depth;
	win.dpi = dpi;
	G().mixedDpi = true;
	const DpiScope scope(&win);
	Refont(win, old);
	if(win.menu)
		ShowMenuBar(win);
	RECT suggested = place;
	Send(&win, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), reinterpret_cast<LPARAM>(&suggested));
	if(!W(wnd))
		return;
	Tell(win, WM_DPICHANGED_AFTERPARENT, false);
	if(!W(wnd))
		return;
	Refit(win, old, dpi);
	if(W(wnd))
		InvalidateAll(win, true, true);
}

}  // namespace qs

using namespace qs;

UINT WINAPI QS_GetDpiForWindow(HWND wnd) { return IsFake(wnd) ? (W(wnd) ? static_cast<UINT>(DpiOf(W(wnd))) : 0) : ::GetDpiForWindow(wnd); }

int WINAPI QS_GetSystemMetrics(int index) { return Metric(index); }

namespace qs
{
static UINT wheelLines = 0;
static bool wheelChanges = true;
bool WheelMayChange(bool focused) { return wheelChanges || focused; }
}

void WINAPI QS_SetWheel(UINT lines, bool changesValues)
{
	wheelLines = lines;
	wheelChanges = changesValues;
}

BOOL WINAPI QS_SystemParametersInfo(UINT action, UINT param, PVOID data, UINT flags)
{
	if(action == SPI_GETNONCLIENTMETRICS || action == SPI_GETICONMETRICS || action == SPI_GETICONTITLELOGFONT)
		return ::SystemParametersInfoForDpi(action, param, data, flags, Dpi());
	if(action == SPI_GETWHEELSCROLLLINES && wheelLines && data)
	{
		*static_cast<UINT *>(data) = wheelLines;
		return TRUE;
	}
	return ::SystemParametersInfoW(action, param, data, flags);
}

BOOL WINAPI QS_AdjustWindowRectEx(LPRECT rect, DWORD style, BOOL menu, DWORD exStyle) { return AddFrame(*rect, style, menu != FALSE, exStyle); }

int WINAPI QS_GetDeviceCaps(HDC, int index)
{
	const QScreen *screen = QGuiApplication::primaryScreen();
	switch(index)
	{
	case LOGPIXELSX: case LOGPIXELSY: return Dpi();
	case BITSPIXEL: return 32;
	case PLANES: return 1;
	case NUMCOLORS: return -1;
	case TECHNOLOGY: return DT_RASDISPLAY;
	case HORZRES: return screen ? screen->geometry().width() : 0;
	case VERTRES: return screen ? screen->geometry().height() : 0;
	default: return 0;
	}
}
