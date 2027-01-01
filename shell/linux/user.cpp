/*
 * user.cpp
 * --------
 * Purpose: Rectangles, screens, sizes and fonts of the system, clipboard, and what the program asks about real windows.
 * Notes  : A real window of Linux is known by its number in Qt. Windows of other programs answer nothing.
 * Authors: OpenFMT
 */

#include "events.h"
#include "system.h"

#include <shlobj.h>
#include <uxtheme.h>
#include <dwmapi.h>

#include <QtCore/QMimeData>
#include <QtCore/QThread>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QCursor>
#include <QtGui/QScreen>
#include <QtGui/QStyleHints>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>

#include <atomic>
#include <map>
#include <time.h>

namespace
{

QWidget *Real(HWND wnd) { return wnd && qApp && qApp->thread() == QThread::currentThread() ? QWidget::find(reinterpret_cast<WId>(wnd)) : nullptr; }
HWND Handle(const QWidget *widget) { return widget ? reinterpret_cast<HWND>(widget->window()->internalWinId()) : nullptr; }
RECT FromQt(const QRect &rect) { return {rect.x(), rect.y(), rect.x() + rect.width(), rect.y() + rect.height()}; }

}  // namespace

extern "C"
{

/////////////////////////////////////////////////////////////////////////////
// Rectangles

BOOL WINAPI SetRect(LPRECT rect, INT left, INT top, INT right, INT bottom)
{
	*rect = {left, top, right, bottom};
	return TRUE;
}

BOOL WINAPI SetRectEmpty(LPRECT rect) { return SetRect(rect, 0, 0, 0, 0); }
BOOL WINAPI CopyRect(RECT *to, const RECT *from) { return *to = *from, TRUE; }
BOOL WINAPI IsRectEmpty(const RECT *rect) { return rect->left >= rect->right || rect->top >= rect->bottom; }
BOOL WINAPI PtInRect(const RECT *rect, POINT point) { return point.x >= rect->left && point.x < rect->right && point.y >= rect->top && point.y < rect->bottom; }
BOOL WINAPI EqualRect(const RECT *a, const RECT *b) { return a->left == b->left && a->top == b->top && a->right == b->right && a->bottom == b->bottom; }
BOOL WINAPI InflateRect(LPRECT rect, INT x, INT y) { return SetRect(rect, rect->left - x, rect->top - y, rect->right + x, rect->bottom + y); }
BOOL WINAPI OffsetRect(LPRECT rect, INT x, INT y) { return SetRect(rect, rect->left + x, rect->top + y, rect->right + x, rect->bottom + y); }

BOOL WINAPI IntersectRect(LPRECT out, const RECT *a, const RECT *b)
{
	const RECT both{std::max(a->left, b->left), std::max(a->top, b->top), std::min(a->right, b->right), std::min(a->bottom, b->bottom)};
	if(IsRectEmpty(a) || IsRectEmpty(b) || IsRectEmpty(&both))
		return SetRectEmpty(out), FALSE;
	*out = both;
	return TRUE;
}

BOOL WINAPI UnionRect(LPRECT out, const RECT *a, const RECT *b)
{
	const bool noA = IsRectEmpty(a) != FALSE, noB = IsRectEmpty(b) != FALSE;
	if(noA && noB)
		return SetRectEmpty(out), FALSE;
	if(noA || noB)
		*out = noA ? *b : *a;
	else
		*out = {std::min(a->left, b->left), std::min(a->top, b->top), std::max(a->right, b->right), std::max(a->bottom, b->bottom)};
	return TRUE;
}

BOOL WINAPI SubtractRect(LPRECT out, const RECT *from, const RECT *what)
{
	RECT rect = *from, both{};
	if(IntersectRect(&both, from, what))
	{
		if(EqualRect(&both, from))
			return SetRectEmpty(out), FALSE;
		if(both.top == rect.top && both.bottom == rect.bottom)
		{
			if(both.left == rect.left)
				rect.left = both.right;
			else if(both.right == rect.right)
				rect.right = both.left;
		} else if(both.left == rect.left && both.right == rect.right)
		{
			if(both.top == rect.top)
				rect.top = both.bottom;
			else if(both.bottom == rect.bottom)
				rect.bottom = both.top;
		}
	}
	*out = rect;
	return !IsRectEmpty(out);
}

/////////////////////////////////////////////////////////////////////////////
// Screens

BOOL WINAPI GetMonitorInfoW(HMONITOR monitor, LPMONITORINFO info)
{
	const QList<QScreen *> screens = QGuiApplication::screens();
	const qsizetype index = reinterpret_cast<INT_PTR>(monitor) - 1;
	if(index < 0 || index >= screens.size())
		return FALSE;
	const QScreen *screen = screens[index];
	info->rcMonitor = FromQt(screen->geometry());
	info->rcWork = FromQt(screen->availableGeometry());
	info->dwFlags = screen == QGuiApplication::primaryScreen() ? MONITORINFOF_PRIMARY : 0;
	if(info->cbSize >= sizeof(MONITORINFOEXW))
		lstrcpynW(reinterpret_cast<MONITORINFOEXW *>(info)->szDevice, screen->name().toStdWString().c_str(), CCHDEVICENAME);
	return TRUE;
}

HMONITOR WINAPI MonitorFromRect(const RECT *rect, DWORD flags)
{
	const QList<QScreen *> screens = QGuiApplication::screens();
	const QRect wanted(rect->left, rect->top, std::max<int>(rect->right - rect->left, 1), std::max<int>(rect->bottom - rect->top, 1));
	qint64 best = 0, nearest = -1;
	qsizetype found = -1, close = -1;
	for(qsizetype i = 0; i < screens.size(); i++)
	{
		const QRect own = screens[i]->geometry(), both = own & wanted;
		if(const qint64 area = both.isEmpty() ? 0 : qint64(both.width()) * both.height(); area > best)
		{
			best = area;
			found = i;
		}
		const QPoint away = wanted.center() - QPoint(std::clamp(wanted.center().x(), own.left(), own.right()), std::clamp(wanted.center().y(), own.top(), own.bottom()));
		if(const qint64 distance = qint64(away.x()) * away.x() + qint64(away.y()) * away.y(); nearest < 0 || distance < nearest)
		{
			nearest = distance;
			close = i;
		}
	}
	if(found < 0 && flags == MONITOR_DEFAULTTONEAREST)
		found = close;
	else if(found < 0 && flags == MONITOR_DEFAULTTOPRIMARY)
		found = screens.indexOf(QGuiApplication::primaryScreen());
	return reinterpret_cast<HMONITOR>(static_cast<INT_PTR>(found + 1));
}

HMONITOR WINAPI MonitorFromPoint(POINT point, DWORD flags)
{
	const RECT rect{point.x, point.y, point.x + 1, point.y + 1};
	return MonitorFromRect(&rect, flags);
}

HMONITOR WINAPI MonitorFromWindow(HWND wnd, DWORD flags)
{
	const QWidget *widget = Real(wnd);
	if(!widget)
		return MonitorFromPoint({0, 0}, flags ? MONITOR_DEFAULTTOPRIMARY : 0);
	return reinterpret_cast<HMONITOR>(static_cast<INT_PTR>(QGuiApplication::screens().indexOf(widget->screen()) + 1));
}

BOOL WINAPI EnumDisplayMonitors(HDC, LPRECT, MONITORENUMPROC proc, LPARAM lParam)
{
	const qsizetype count = QGuiApplication::screens().size();
	for(qsizetype i = 0; i < count; i++)
	{
		RECT rect = FromQt(QGuiApplication::screens()[i]->geometry());
		if(!proc(reinterpret_cast<HMONITOR>(static_cast<INT_PTR>(i + 1)), nullptr, &rect, lParam))
			return FALSE;
	}
	return TRUE;
}

BOOL WINAPI EnumDisplaySettingsW(LPCWSTR device, DWORD, LPDEVMODEW mode)
{
	const QScreen *screen = QGuiApplication::primaryScreen();
	for(const QScreen *other : QGuiApplication::screens())
	{
		if(device && other->name() == QString::fromWCharArray(device))
			screen = other;
	}
	if(!screen)
		return FALSE;
	mode->dmPelsWidth = static_cast<DWORD>(screen->geometry().width());
	mode->dmPelsHeight = static_cast<DWORD>(screen->geometry().height());
	mode->dmDisplayFrequency = static_cast<DWORD>(qRound(screen->refreshRate()));
	mode->dmBitsPerPel = 32;
	return TRUE;
}

// Кадры отсчитываются по часам: о показе кадра Linux рассказывает не каждому окну
HRESULT WINAPI DwmFlush(void)
{
	static const int64_t period = []
	{
		const QScreen *screen = QGuiApplication::primaryScreen();
		const double rate = screen ? screen->refreshRate() : 60.0;
		return static_cast<int64_t>(1e9 / std::clamp(rate, 24.0, 360.0));
	}();
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	const int64_t next = ((now.tv_sec * 1000000000ll + now.tv_nsec) / period + 1) * period;
	const timespec until{static_cast<time_t>(next / 1000000000), static_cast<long>(next % 1000000000)};
	while(clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, nullptr) == EINTR)
		;
	return S_OK;
}

HRESULT WINAPI DwmGetCompositionTimingInfo(HWND, DWM_TIMING_INFO *) { return E_NOTIMPL; }
HRESULT WINAPI DwmSetWindowAttribute(HWND window, DWORD attribute, LPCVOID value, DWORD)
{
	if(attribute == DWMWA_USE_IMMERSIVE_DARK_MODE)
		qs::DarkTitle(reinterpret_cast<uintptr_t>(window), *static_cast<const BOOL *>(value) != FALSE);
	return S_OK;
}

HRESULT WINAPI DwmExtendFrameIntoClientArea(HWND, const MARGINS *) { return S_OK; }

UINT WINAPI GetDpiForSystem(void)
{
	const QScreen *screen = qApp ? QGuiApplication::primaryScreen() : nullptr;
	return screen ? static_cast<UINT>(std::clamp(qRound(screen->logicalDotsPerInch()), 72, 480)) : USER_DEFAULT_SCREEN_DPI;
}

UINT WINAPI GetDpiForWindow(HWND) { return GetDpiForSystem(); }
DPI_AWARENESS_CONTEXT WINAPI GetThreadDpiAwarenessContext(void) { return DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2; }
DPI_AWARENESS_CONTEXT WINAPI SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT) { return DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2; }

/////////////////////////////////////////////////////////////////////////////
// Sizes and settings of the system. The same as in Windows, so windows from its resources fit.

INT WINAPI GetSystemMetricsForDpi(INT index, UINT dpi)
{
	const auto scaled = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI); };
	const QScreen *screen = qApp ? QGuiApplication::primaryScreen() : nullptr;
	const QRect own = screen ? screen->geometry() : QRect(0, 0, 1024, 768), all = screen ? screen->virtualGeometry() : own;
	switch(index)
	{
	case SM_CXSCREEN: case SM_CXFULLSCREEN: return own.width();
	case SM_CYSCREEN: case SM_CYFULLSCREEN: return own.height();
	case SM_XVIRTUALSCREEN: return all.x();
	case SM_YVIRTUALSCREEN: return all.y();
	case SM_CXVIRTUALSCREEN: return all.width();
	case SM_CYVIRTUALSCREEN: return all.height();
	case SM_CXMAXIMIZED: return own.width();
	case SM_CYMAXIMIZED: return own.height();
	case SM_CXMAXTRACK: return all.width() + 20;
	case SM_CYMAXTRACK: return all.height() + 20;
	case SM_CMONITORS: return static_cast<int>(QGuiApplication::screens().size());
	case SM_CXVSCROLL: case SM_CYHSCROLL: case SM_CYVSCROLL: case SM_CXHSCROLL: case SM_CYVTHUMB: case SM_CXHTHUMB: return scaled(17);
	case SM_CYCAPTION: case SM_CYSMCAPTION: return scaled(23);
	case SM_CXSIZE: case SM_CYSIZE: case SM_CXSMSIZE: case SM_CYSMSIZE: return scaled(22);
	case SM_CXBORDER: case SM_CYBORDER: case SM_CXFOCUSBORDER: case SM_CYFOCUSBORDER: return 1;
	case SM_CXDLGFRAME: case SM_CYDLGFRAME: return 3;
	case SM_CXFRAME: case SM_CYFRAME: return 4;
	case SM_CXPADDEDBORDER: return scaled(4);
	case SM_CXEDGE: case SM_CYEDGE: return 2;
	case SM_CXICON: case SM_CYICON: case SM_CXCURSOR: case SM_CYCURSOR: return scaled(32);
	case SM_CXSMICON: case SM_CYSMICON: return scaled(16);
	case SM_CXICONSPACING: case SM_CYICONSPACING: return scaled(75);
	case SM_CYMENU: return scaled(20);
	case SM_CXMENUSIZE: case SM_CYMENUSIZE: return scaled(19);
	case SM_CXMENUCHECK: case SM_CYMENUCHECK: return scaled(15);
	case SM_CXMIN: case SM_CXMINTRACK: return scaled(136);
	case SM_CYMIN: case SM_CYMINTRACK: return scaled(39);
	case SM_CXMINIMIZED: return scaled(160);
	case SM_CYMINIMIZED: return scaled(28);
	case SM_CXDRAG: case SM_CYDRAG: case SM_CXDOUBLECLK: case SM_CYDOUBLECLK: return 4;
	case SM_MOUSEPRESENT: case SM_MOUSEWHEELPRESENT: return 1;
	case SM_CMOUSEBUTTONS: return 5;
	default: return 0;
	}
}

INT WINAPI GetSystemMetrics(INT index) { return GetSystemMetricsForDpi(index, GetDpiForSystem()); }

BOOL WINAPI SystemParametersInfoForDpi(UINT action, UINT param, PVOID data, UINT flags, UINT dpi)
{
	LOGFONTW font{};
	font.lfHeight = -MulDiv(12, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI);
	font.lfWeight = FW_NORMAL;
	font.lfCharSet = DEFAULT_CHARSET;
	font.lfQuality = CLEARTYPE_QUALITY;
	wcscpy(font.lfFaceName, L"Segoe UI");
	switch(action)
	{
	case SPI_GETICONTITLELOGFONT:
		*static_cast<LOGFONTW *>(data) = font;
		return TRUE;
	case SPI_GETNONCLIENTMETRICS:
	{
		auto &metrics = *static_cast<NONCLIENTMETRICSW *>(data);
		const UINT size = metrics.cbSize;
		metrics = {};
		metrics.cbSize = size;
		metrics.iBorderWidth = 1;
		metrics.iScrollWidth = metrics.iScrollHeight = GetSystemMetricsForDpi(SM_CXVSCROLL, dpi);
		metrics.iCaptionWidth = metrics.iCaptionHeight = metrics.iSmCaptionWidth = metrics.iSmCaptionHeight = GetSystemMetricsForDpi(SM_CYSIZE, dpi);
		metrics.iMenuWidth = metrics.iMenuHeight = GetSystemMetricsForDpi(SM_CYMENUSIZE, dpi);
		metrics.lfCaptionFont = metrics.lfSmCaptionFont = metrics.lfMenuFont = metrics.lfStatusFont = metrics.lfMessageFont = font;
		return TRUE;
	}
	default: return SystemParametersInfoW(action, param, data, flags);
	}
}

BOOL WINAPI SystemParametersInfoW(UINT action, UINT param, PVOID data, UINT flags)
{
	switch(action)
	{
	case SPI_GETICONTITLELOGFONT: case SPI_GETNONCLIENTMETRICS: return SystemParametersInfoForDpi(action, param, data, flags, GetDpiForSystem());
	case SPI_GETWORKAREA:
		*static_cast<RECT *>(data) = FromQt(QGuiApplication::primaryScreen()->availableGeometry());
		return TRUE;
	case SPI_GETWHEELSCROLLLINES: case SPI_GETWHEELSCROLLCHARS: *static_cast<UINT *>(data) = static_cast<UINT>(QApplication::wheelScrollLines()); return TRUE;
	case SPI_GETMENUSHOWDELAY: *static_cast<DWORD *>(data) = 250; return TRUE;
	case SPI_GETKEYBOARDCUES: *static_cast<BOOL *>(data) = FALSE; return TRUE;
	case SPI_GETHIGHCONTRAST: static_cast<HIGHCONTRASTW *>(data)->dwFlags = 0; return TRUE;
	case SPI_GETCLIENTAREAANIMATION: case SPI_GETDRAGFULLWINDOWS: *static_cast<BOOL *>(data) = TRUE; return TRUE;
	default: return FALSE;
	}
}

BOOL WINAPI AdjustWindowRectExForDpi(LPRECT rect, DWORD style, BOOL menu, DWORD exStyle, UINT dpi)
{
	int edge = 0;
	if((exStyle & WS_EX_STATICEDGE) && !(exStyle & WS_EX_DLGMODALFRAME))
		edge = 1;
	if(exStyle & WS_EX_CLIENTEDGE)
		edge += 2;
	if(style & WS_THICKFRAME)
		edge += 4;
	else if((style & (WS_BORDER | WS_DLGFRAME)) == WS_DLGFRAME || (exStyle & WS_EX_DLGMODALFRAME) || (style & WS_CAPTION) == WS_CAPTION)
		edge += 3;
	else if(style & WS_BORDER)
		edge += 1;
	InflateRect(rect, edge, edge);
	if((style & WS_CAPTION) == WS_CAPTION)
		rect->top -= GetSystemMetricsForDpi((exStyle & WS_EX_TOOLWINDOW) ? SM_CYSMCAPTION : SM_CYCAPTION, dpi);
	if(menu)
		rect->top -= GetSystemMetricsForDpi(SM_CYMENU, dpi);
	return TRUE;
}

UINT WINAPI GetDoubleClickTime(void) { return static_cast<UINT>(QGuiApplication::styleHints()->mouseDoubleClickInterval()); }
UINT WINAPI GetCaretBlinkTime(void) { return 530; }
DWORD WINAPI GetGuiResources(HANDLE, DWORD) { return 0; }
HWINSTA WINAPI GetProcessWindowStation(void) { return nullptr; }

BOOL WINAPI GetUserObjectInformationW(HANDLE, INT, LPVOID out, DWORD size, LPDWORD)
{
	// Проверки идут на своём экране, и буфер обмена у него свой
	lstrcpynW(static_cast<wchar_t *>(out), L"X11", static_cast<int>(size / sizeof(wchar_t)));
	return TRUE;
}

// Звуки системы только пугают
BOOL WINAPI MessageBeep(UINT) { return TRUE; }

/////////////////////////////////////////////////////////////////////////////
// Mouse

BOOL WINAPI GetCursorPos(POINT *point)
{
	const QPoint at = QCursor::pos();
	*point = {at.x(), at.y()};
	return TRUE;
}

BOOL WINAPI SetCursorPos(INT x, INT y)
{
	QCursor::setPos(x, y);
	return TRUE;
}

HCURSOR WINAPI SetCursor(HCURSOR cursor) { return cursor; }
HCURSOR WINAPI LoadCursorW(HINSTANCE, LPCWSTR) { return nullptr; }

INT WINAPI ShowCursor(BOOL show)
{
	static int count = 0;
	count += show ? 1 : -1;
	return count;
}

BOOL WINAPI DragDetect(HWND, POINT) { return FALSE; }

/////////////////////////////////////////////////////////////////////////////
// Clipboard. Own kinds of data go under names made from the names of the formats.

namespace
{

std::map<UINT, HGLOBAL> given;    // что положила эта программа
std::map<UINT, HGLOBAL> taken;    // прочитанное из чужого буфера; живёт до следующего открытия
bool changed = false;

std::vector<std::wstring> &FormatNames()
{
	static std::vector<std::wstring> names;
	return names;
}

QString MimeOf(UINT format)
{
	const auto &names = FormatNames();
	return format >= 0xC000 && format - 0xC000 < names.size() ? QStringLiteral("application/x-openfmt-") + QString::fromStdWString(names[format - 0xC000]).toLower().replace(QLatin1Char(' '), QLatin1Char('-')) : QString();
}

HGLOBAL Copy(const void *data, size_t size)
{
	const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
	memcpy(GlobalLock(memory), data, size);
	return memory;
}

void Clear(std::map<UINT, HGLOBAL> &list)
{
	for(const auto &[format, data] : list)
		GlobalFree(data);
	list.clear();
}

}  // namespace

UINT WINAPI RegisterClipboardFormatW(LPCWSTR name)
{
	auto &names = FormatNames();
	for(size_t i = 0; i < names.size(); i++)
	{
		if(!wcscasecmp(names[i].c_str(), name))
			return static_cast<UINT>(0xC000 + i);
	}
	names.push_back(name);
	return static_cast<UINT>(0xC000 + names.size() - 1);
}

INT WINAPI GetClipboardFormatNameW(UINT format, LPWSTR out, INT size)
{
	const auto &names = FormatNames();
	if(format < 0xC000 || format - 0xC000 >= names.size())
		return 0;
	lstrcpynW(out, names[format - 0xC000].c_str(), size);
	return lstrlenW(out);
}

DWORD WINAPI GetClipboardSequenceNumber(void)
{
	static DWORD sequence = 1;
	// Envelope points stay in the editor until the regular clipboard changes.
	[[maybe_unused]] static const auto connection = QObject::connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, [] { ++sequence; });
	return sequence;
}

BOOL WINAPI OpenClipboard(HWND)
{
	Clear(taken);
	changed = false;
	return TRUE;
}

BOOL WINAPI EmptyClipboard(void)
{
	Clear(given);
	changed = true;
	return TRUE;
}

HANDLE WINAPI SetClipboardData(UINT format, HANDLE data)
{
	if(const auto old = given.find(format); old != given.end() && old->second != data)
		GlobalFree(old->second);
	given[format] = data;
	changed = true;
	return data;
}

BOOL WINAPI CloseClipboard(void)
{
	if(!std::exchange(changed, false))
		return TRUE;
	auto *mime = new QMimeData;
	for(const auto &[format, data] : given)
	{
		const char *bytes = static_cast<const char *>(GlobalLock(data));
		const size_t size = GlobalSize(data);
		if(format == CF_UNICODETEXT)
			mime->setText(QString::fromWCharArray(reinterpret_cast<const wchar_t *>(bytes), static_cast<qsizetype>(wcsnlen(reinterpret_cast<const wchar_t *>(bytes), size / sizeof(wchar_t)))).remove(QLatin1Char('\r')));
		else if(format == CF_TEXT && !given.count(CF_UNICODETEXT))
			mime->setText(QString::fromUtf8(bytes, static_cast<qsizetype>(strnlen(bytes, size))).remove(QLatin1Char('\r')));
		else if(const QString name = MimeOf(format); !name.isEmpty())
			mime->setData(name, QByteArray(bytes, static_cast<qsizetype>(size)));
	}
	QGuiApplication::clipboard()->setMimeData(mime);
	return TRUE;
}

BOOL WINAPI IsClipboardFormatAvailable(UINT format)
{
	const QClipboard *clipboard = QGuiApplication::clipboard();
	const bool text = format == CF_TEXT || format == CF_UNICODETEXT;
	if(clipboard->ownsClipboard())
		return given.count(format) || (text && (given.count(CF_TEXT) || given.count(CF_UNICODETEXT)));
	const QMimeData *mime = clipboard->mimeData();
	if(!mime)
		return FALSE;
	if(text)
		return mime->hasText();
	const QString name = MimeOf(format);
	return !name.isEmpty() && mime->hasFormat(name);
}

HANDLE WINAPI GetClipboardData(UINT format)
{
	const QClipboard *clipboard = QGuiApplication::clipboard();
	if(clipboard->ownsClipboard() || changed)
	{
		if(const auto found = given.find(format); found != given.end())
			return found->second;
	}
	if(const auto found = taken.find(format); found != taken.end())
		return found->second;
	const QMimeData *mime = clipboard->mimeData();
	if(!mime)
		return nullptr;
	if(format == CF_TEXT || format == CF_UNICODETEXT)
	{
		if(!mime->hasText())
			return nullptr;
		const QString text = mime->text().replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
		if(format == CF_TEXT)
		{
			const QByteArray bytes = text.toUtf8();
			return taken[format] = Copy(bytes.constData(), static_cast<size_t>(bytes.size()) + 1);
		}
		const std::wstring wide = text.toStdWString();
		return taken[format] = Copy(wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
	}
	const QString name = MimeOf(format);
	if(name.isEmpty() || !mime->hasFormat(name))
		return nullptr;
	const QByteArray bytes = mime->data(name);
	return taken[format] = Copy(bytes.constData(), static_cast<size_t>(bytes.size()));
}

/////////////////////////////////////////////////////////////////////////////
// Real windows

BOOL WINAPI IsWindow(HWND wnd) { return Real(wnd) != nullptr; }

BOOL WINAPI IsWindowVisible(HWND wnd)
{
	const QWidget *widget = Real(wnd);
	return widget && widget->isVisible();
}

BOOL WINAPI GetWindowRect(HWND wnd, LPRECT rect)
{
	const QWidget *widget = Real(wnd);
	if(!widget)
		return FALSE;
	*rect = FromQt(widget->isWindow() ? widget->frameGeometry() : QRect(widget->mapToGlobal(QPoint()), widget->size()));
	return TRUE;
}

BOOL WINAPI ClientToScreen(HWND wnd, LPPOINT point)
{
	const QWidget *widget = Real(wnd);
	if(!widget)
		return FALSE;
	const QPoint origin = widget->isWindow() ? widget->geometry().topLeft() : widget->mapToGlobal(QPoint());
	*point = {point->x + origin.x(), point->y + origin.y()};
	return TRUE;
}

HWND WINAPI GetForegroundWindow(void) { return Handle(QApplication::activeWindow()); }
HWND WINAPI GetActiveWindow(void) { return Handle(QApplication::activeWindow()); }

BOOL WINAPI SetWindowPos(HWND wnd, HWND after, INT, INT, INT, INT, UINT flags)
{
	QWidget *widget = Real(wnd);
	if(!widget)
		return FALSE;
	if(flags & SWP_HIDEWINDOW)
		widget->hide();
	else if(!(flags & SWP_NOZORDER) && (after == HWND_TOP || after == HWND_TOPMOST) && widget->isVisible())
		widget->raise();
	else if(!(flags & SWP_NOZORDER) && after == HWND_BOTTOM)
		widget->lower();
	return TRUE;
}

BOOL WINAPI ShowWindow(HWND wnd, INT command)
{
	const QWidget *widget = Real(wnd);
	QWindow *window = widget ? widget->windowHandle() : nullptr;
	if(!window)
		return FALSE;
	const BOOL before = window->isVisible();
	window->setVisible(command != SW_HIDE);
	return before;
}

LONG_PTR WINAPI GetWindowLongPtrW(HWND wnd, INT index)
{
	const QWidget *widget = Real(wnd);
	const QWindow *window = widget ? widget->windowHandle() : nullptr;
	return index == GWL_STYLE && window && window->isVisible() ? WS_VISIBLE : 0;
}

HWND WINAPI WindowFromPoint(POINT point) { return Handle(QApplication::topLevelAt(point.x, point.y)); }

LRESULT WINAPI SendMessageW(HWND wnd, UINT message, WPARAM, LPARAM lParam)
{
	// Окно выбора папки спрашивает программу, с чего начать (dialogs.cpp)
	if(!wnd && message == BFFM_SETSELECTIONW)
		BrowseStart() = reinterpret_cast<LPCWSTR>(lParam);
	return 0;
}

BOOL WINAPI GetGUIThreadInfo(DWORD, GUITHREADINFO *) { return TRUE; }

// Обычные потоки программы сообщений не ждут
BOOL WINAPI PostThreadMessageW(DWORD, UINT, WPARAM, LPARAM) { return FALSE; }

}  // extern "C"

std::wstring &BrowseStart()
{
	static std::wstring start;
	return start;
}
