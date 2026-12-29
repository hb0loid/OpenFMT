/*
 * control.cpp
 * -----------
 * Purpose: Common part of all controls and their registration.
 * Authors: OpenFMT
 */

#include "controls.h"

#include <algorithm>

namespace qs
{

LRESULT CALLBACK ControlProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	Win *win = W(wnd);
	if(!win || !win->control)
		return QS_DefWindowProc(wnd, message, wParam, lParam);
	return win->control->Proc(message, wParam, lParam);
}

bool Control::Focused() const
{
	const Win *focus = G().focus;
	return focus && G().active && (focus == &win || win.Contains(focus));
}

void Control::Refresh()
{
	if(win.area)
		Refresh(win.area->rect());
}

void Control::Refresh(const QRect &rect)
{
	if(!win.area || !win.redraw)
		return;
	win.update += rect;
	Repaint(win.area, rect);
}

LRESULT Control::Command(UINT code) const
{
	return win.parent ? Send(win.parent, WM_COMMAND, MAKEWPARAM(win.id, code), reinterpret_cast<LPARAM>(win.hwnd)) : 0;
}

LRESULT Control::Notify(NMHDR &header, UINT code) const
{
	header.hwndFrom = win.hwnd;
	header.idFrom = win.id;
	header.code = code;
	return win.parent ? Send(win.parent, WM_NOTIFY, win.id, reinterpret_cast<LPARAM>(&header)) : 0;
}

LRESULT Control::Notify(UINT code) const
{
	NMHDR header{};
	return Notify(header, code);
}

LRESULT Control::Default(UINT message, WPARAM wParam, LPARAM lParam) const { return QS_DefWindowProc(win.hwnd, message, wParam, lParam); }

QFont Control::Font() const { return FontOf(font); }
int Control::TextHeight() const { return FontHeight(font); }

void Control::EnabledChanged()
{
	Refresh();
	RefreshFrame(win);
}

LRESULT Control::Proc(UINT message, WPARAM wParam, LPARAM lParam)
{
	switch(message)
	{
	case WM_SETFONT:
		font = reinterpret_cast<HFONT>(wParam);
		Refresh();
		return 0;
	case WM_GETFONT: return reinterpret_cast<LRESULT>(font);
	case WM_PAINT:
		if(win.painter)
		{
			win.painter->setFont(Font());
			Paint(*win.painter);
		}
		return 0;
	case WM_PRINT: case WM_PRINTCLIENT:
	{
		ScratchDC scratch(Size());
		{
			QPainter p(&scratch.image);
			p.fillRect(Rect(), Colors().face);
			p.setFont(Font());
			Paint(p);
		}
		QS_BitBlt(reinterpret_cast<HDC>(wParam), 0, 0, Size().width(), Size().height(), scratch.dc, 0, 0, SRCCOPY);
		return 0;
	}
	case WM_ERASEBKGND: return 1;
	case WM_SETFOCUS: case WM_KILLFOCUS:
		Refresh();
		if(win.outer != win.area)
			RefreshFrame(win);
		return 0;
	default: return Default(message, wParam, lParam);
	}
}

GivenColors AskColors(const Win &win, UINT message)
{
	static ScratchDC *scratch = new ScratchDC(QSize(1, 1));
	const HDC dc = scratch->dc;
	const int saved = QS_SaveDC(dc);
	const bool field = message == WM_CTLCOLOREDIT || message == WM_CTLCOLORLISTBOX;
	QS_SetTextColor(dc, qsGetSysColor(COLOR_WINDOWTEXT));
	QS_SetBkColor(dc, qsGetSysColor(field ? COLOR_WINDOW : COLOR_3DFACE));
	QS_SetBkMode(dc, OPAQUE);
	// Тёмная тема своих цветов у окон не спрашивает: они подобраны под светлую
	const auto ask = [&] { return Colors().dark ? QS_DefWindowProc(win.parent->hwnd, message, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(win.hwnd)) : Send(win.parent, message, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(win.hwnd)); };
	const auto brush = win.parent ? reinterpret_cast<HBRUSH>(ask()) : nullptr;
	GivenColors colors;
	colors.text = ColorOf(QS_GetTextColor(dc));
	colors.back = ColorOf(QS_GetBkColor(dc));
	LOGBRUSH info{};
	if(brush && QS_GetObject(brush, sizeof(info), &info) && info.lbStyle == BS_SOLID)
	{
		const COLORREF color = brush == QS_GetStockObject(DC_BRUSH) ? QS_GetDCBrushColor(dc) : info.lbColor;
		colors.back = ColorOf(color);
		colors.fill = true;
	}
	QS_RestoreDC(dc, saved);
	return colors;
}

bool Hot(const Win &win) { return G().mouse == &win && win.Enabled(); }

LRESULT SendText(const std::wstring &text, WPARAM size, LPARAM buffer)
{
	if(!size || !buffer)
		return 0;
	const size_t length = std::min<size_t>(text.size(), size - 1);
	auto *out = reinterpret_cast<wchar_t *>(buffer);
	std::copy_n(text.data(), length, out);
	out[length] = 0;
	return static_cast<LRESULT>(length);
}

bool PrefixMatch(const std::wstring &text, const std::wstring &prefix)
{
	return text.size() >= prefix.size() && ::CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, text.c_str(), static_cast<int>(prefix.size()), prefix.c_str(), static_cast<int>(prefix.size())) == CSTR_EQUAL;
}

void DrawByOwner(const Win &win, QPainter &p, const QRect &rect, DRAWITEMSTRUCT &item)
{
	if(rect.isEmpty() || !win.parent)
		return;
	ScratchDC scratch(rect.size());
	{
		QPainter back(&scratch.image);
		back.fillRect(scratch.image.rect(), Colors().face);
	}
	// Координаты у владельца — от угла элемента, а не строки
	QS_SetViewportOrgEx(scratch.dc, -rect.x(), -rect.y(), nullptr);
	const HGDIOBJ old = win.control && win.control->font ? QS_SelectObject(scratch.dc, win.control->font) : nullptr;
	item.hwndItem = win.hwnd;
	item.CtlID = static_cast<UINT>(win.id);
	item.hDC = scratch.dc;
	item.rcItem = R(rect);
	Send(win.parent, WM_DRAWITEM, win.id, reinterpret_cast<LPARAM>(&item));
	if(old)
		QS_SelectObject(scratch.dc, old);
	QS_GdiFlush();
	Blit(p, rect.topLeft(), scratch.image, scratch.image.rect());
}

void SetScroll(Win &win, int bar, int high, int page, int pos)
{
	SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS};
	info.nMin = 0;
	info.nMax = std::max(high - 1, 0);
	info.nPage = static_cast<UINT>(std::max(page, 1));
	info.nPos = pos;
	if(high <= 0)
		info.nMax = 0, info.nPage = 2;
	QS_SetScrollInfo(win.hwnd, bar, &info, TRUE);
}

int ScrollBy(const Win &win, int bar, WPARAM wParam, int line, int page)
{
	const ScrollState &state = win.scroll[bar];
	int pos = state.pos;
	switch(LOWORD(wParam))
	{
	case SB_LINEUP: pos -= line; break;
	case SB_LINEDOWN: pos += line; break;
	case SB_PAGEUP: pos -= page; break;
	case SB_PAGEDOWN: pos += page; break;
	case SB_THUMBTRACK: case SB_THUMBPOSITION: pos = state.tracking ? state.track : static_cast<short>(HIWORD(wParam)); break;
	case SB_TOP: pos = state.low; break;
	case SB_BOTTOM: pos = state.high; break;
	}
	return std::clamp(pos, state.low, std::max(state.low, state.Limit()));
}

int WheelRows(Win &win, WPARAM wParam, int perNotch)
{
	static HWND last = nullptr;
	static int rest = 0;
	if(last != win.hwnd)
	{
		last = win.hwnd;
		rest = 0;
	}
	UINT lines = 3;
	QS_SystemParametersInfo(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
	if(lines == WHEEL_PAGESCROLL)
		lines = 10;
	rest += GET_WHEEL_DELTA_WPARAM(wParam) * static_cast<int>(lines) * perNotch;
	const int steps = rest / WHEEL_DELTA;
	rest -= steps * WHEEL_DELTA;
	return -steps;
}

void RegisterControls()
{
	// Окно диалога — обычный класс с памятью под данные диалога
	Class dialog;
	dialog.name = L"#32770";
	dialog.style = CS_DBLCLKS | CS_GLOBALCLASS;
	dialog.proc = [](HWND wnd, UINT message, WPARAM wParam, LPARAM lParam) { return QS_DefDlgProc(wnd, message, wParam, lParam); };
	dialog.wndExtra = 64;
	dialog.cursor = QS_LoadCursor(nullptr, IDC_ARROW);
	dialog.brush = reinterpret_cast<HBRUSH>(COLOR_3DFACE + 1);
	AddClass(dialog);
	RegisterButtons();
	RegisterEdits();
	RegisterLists();
	RegisterViews();
	RegisterBars();
	RegisterTips();
	RegisterMdi();
}

}  // namespace qs
