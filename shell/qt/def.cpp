/*
 * def.cpp
 * -------
 * Purpose: What a window does with a message nobody else handled; frames of child windows.
 * Authors: OpenFMT
 */

#include "qs.h"
#include "theme.h"
#include "widgets.h"

#include <algorithm>
#include <vssym32.h>

namespace qs
{

namespace
{

constexpr UINT NoClientSize = 0x0800, NoClientMove = 0x1000;

HBRUSH BrushOf(HBRUSH brush)
{
	const UINT_PTR value = reinterpret_cast<UINT_PTR>(brush);
	return (value > 0 && value <= COLOR_MENUBAR + 1) ? ::GetSysColorBrush(static_cast<int>(value) - 1) : brush;
}

QMargins FrameMargins(const Win &win)
{
	RECT rect{};
	AddFrame(rect, win.style & ~(WS_HSCROLL | WS_VSCROLL | WS_POPUP), false, win.exStyle);
	return QMargins(-rect.left, -rect.top, rect.right, rect.bottom);
}

bool IsCaptioned(const Win &win) { return win.Child() && (win.style & WS_CAPTION) == WS_CAPTION; }

// Кнопки заголовка дочернего окна: справа налево закрыть, развернуть, свернуть
QRect CaptionButton(const Win &win, int index)
{
	const QMargins frame = FrameMargins(win);
	const int height = Metric((win.exStyle & WS_EX_TOOLWINDOW) ? SM_CYSMCAPTION : SM_CYCAPTION);
	const int width = Scale(30), top = frame.top() - height;
	return QRect(win.rect.width() - frame.right() - width * (index + 1), top, width, height - 1);
}

int captionHot = HTNOWHERE;
HWND captionHotWnd = nullptr;

struct FrameDrag
{
	HWND wnd = nullptr;
	WPARAM hit = 0;
	QPoint start;
	QRect rect;
	bool moved = false;
} drag;

Qt::CursorShape EdgeCursor(WPARAM hit)
{
	switch(hit)
	{
	case HTLEFT: case HTRIGHT: return Qt::SizeHorCursor;
	case HTTOP: case HTBOTTOM: return Qt::SizeVerCursor;
	case HTTOPLEFT: case HTBOTTOMRIGHT: return Qt::SizeFDiagCursor;
	case HTTOPRIGHT: case HTBOTTOMLEFT: return Qt::SizeBDiagCursor;
	default: return Qt::ArrowCursor;
	}
}

}  // namespace

void ShowIcon(Win &win)
{
	if(win.Child() || !win.outer)
		return;
	QIcon icon;
	// Свой значок окна важнее значка класса
	const bool own = win.icon[0] || win.icon[1];
	// У диалога без своего значка заголовок начинается сразу с имени
	const HWND native = win.Native();
	if(const LONG_PTR style = native ? ::GetWindowLongPtrW(native, GWL_EXSTYLE) : 0; native && (win.exStyle & WS_EX_DLGMODALFRAME) && !(style & WS_EX_DLGMODALFRAME))
		::SetWindowLongPtrW(native, GWL_EXSTYLE, style | WS_EX_DLGMODALFRAME);
	if(!own && (win.exStyle & WS_EX_DLGMODALFRAME))
	{
		// Qt сам берёт значок у окна-владельца, а без него — общий значок своего класса окон
		for(const WPARAM size : {ICON_SMALL, ICON_BIG})
			::SendMessageW(native, WM_SETICON, size, 0);
		for(const int size : {GCLP_HICON, GCLP_HICONSM})
			::SetClassLongPtrW(native, size, 0);
		return;
	}
	for(const HICON source : {own ? win.icon[0] : win.cls->smallIcon, own ? win.icon[1] : win.cls->icon})
	{
		if(source)
			icon.addPixmap(QPixmap::fromImage(ImageOf(source)));
	}
	win.outer->setWindowIcon(icon);
}

void SetTitle(Win &win)
{
	if(!win.Child() && win.outer)
		win.outer->setWindowTitle(S(win.text));
	else if(IsCaptioned(win))
		RefreshFrame(win);
}

/////////////////////////////////////////////////////////////////////////////
// Frame of a child window

int HitTestFrame(Win &win, QPoint screen)
{
	const QPoint inside = screen - win.OuterOrigin();
	if(win.client.contains(inside))
		return HTCLIENT;
	if(!win.Child())
		return (win.menuBar && inside.y() < win.client.y()) ? HTMENU : HTBORDER;
	const QSize size = win.rect.size();
	if(!QRect(QPoint(), size).contains(inside))
		return HTNOWHERE;
	if(!IsCaptioned(win))
	{
		if((win.style & WS_THICKFRAME) && !(win.style & WS_MAXIMIZE))
		{
			const int edge = std::max(1, win.client.x());
			const bool left = inside.x() < edge, right = inside.x() >= size.width() - edge, top = inside.y() < edge, bottom = inside.y() >= size.height() - edge;
			if(left || right || top || bottom)
				return top ? (left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP) : bottom ? (left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM) : left ? HTLEFT : HTRIGHT;
		}
		return HTBORDER;
	}
	const QMargins frame = FrameMargins(win);
	if(win.style & WS_SYSMENU)
	{
		if(CaptionButton(win, 0).contains(inside))
			return HTCLOSE;
		if((win.style & WS_MAXIMIZEBOX) && CaptionButton(win, 1).contains(inside))
			return HTMAXBUTTON;
		if((win.style & WS_MINIMIZEBOX) && CaptionButton(win, 2).contains(inside))
			return HTMINBUTTON;
	}
	if((win.style & WS_THICKFRAME) && !(win.style & (WS_MAXIMIZE | WS_MINIMIZE)))
	{
		const int edge = frame.left(), corner = edge + Scale(10);
		const int x = inside.x(), y = inside.y(), w = size.width(), h = size.height();
		if(x < edge || x >= w - edge || y < edge || y >= h - edge)
		{
			const bool left = x < corner, right = x >= w - corner, top = y < corner, bottom = y >= h - corner;
			if(top && left) return HTTOPLEFT;
			if(top && right) return HTTOPRIGHT;
			if(bottom && left) return HTBOTTOMLEFT;
			if(bottom && right) return HTBOTTOMRIGHT;
			return x < edge ? HTLEFT : x >= w - edge ? HTRIGHT : y < edge ? HTTOP : HTBOTTOM;
		}
	}
	return inside.y() < win.client.y() ? HTCAPTION : HTBORDER;
}

int FreeCorners(const Win &win)
{
	int corners = 15;
	if(!win.Child() || !win.parent)
		return corners;
	const QRect &own = win.rect;
	for(const Win *other : win.parent->children)
	{
		if(other == &win || !(other->style & WS_VISIBLE) || !other->control)
			continue;
		const QRect &beside = other->rect;
		if(std::min(own.bottom(), beside.bottom()) - std::max(own.top(), beside.top()) < own.height() / 2)
			continue;
		const bool spin = ClassIs(other, UPDOWN_CLASSW), framed = other->client.x() > 0;
		if(!spin && !framed)
			continue;
		// Счётчик заходит на поле, соседние рамки стоят вплотную
		const int slack = spin ? 3 : 1;
		if(std::abs(beside.left() - own.right() - 1) <= slack)
			corners &= ~6;
		else if(std::abs(own.left() - beside.right() - 1) <= slack)
			corners &= ~9;
	}
	return corners;
}

void PaintFrame(Win &win, QPainter &p)
{
	const Palette &c = Colors();
	const QRect all(QPoint(), win.Child() ? win.rect.size() : (win.outer ? win.outer->size() : win.rect.size()));
	const QColor inside = (win.control || (win.exStyle & WS_EX_CLIENTEDGE)) && !ClassIs(&win, WC_STATICW) ? c.field : c.face;
	if(IsCaptioned(win))
	{
		const QMargins frame = FrameMargins(win);
		p.fillRect(all, c.face);
		const QRect caption(1, 1, all.width() - 2, frame.top() - 1);
		p.fillRect(caption, win.captionActive ? (c.dark ? QColor(44, 50, 60) : SysColor(COLOR_GRADIENTACTIVECAPTION)) : c.face);
		int left = frame.left() + Scale(2);
		if(win.icon[0] || win.icon[1] || win.cls->smallIcon || win.cls->icon)
		{
			const HICON icon = win.icon[0] ? win.icon[0] : win.icon[1] ? win.icon[1] : win.cls->smallIcon ? win.cls->smallIcon : win.cls->icon;
			const int size = Scale(16);
			const QImage image = ImageOf(icon);
			if(!image.isNull())
			{
				p.setRenderHint(QPainter::SmoothPixmapTransform);
				p.drawImage(QRect(left, caption.center().y() - size / 2 + 1, size, size), image);
			}
			left += size + Scale(6);
		}
		int buttons = 0;
		if(win.style & WS_SYSMENU)
			buttons = 1 + ((win.style & (WS_MAXIMIZEBOX | WS_MINIMIZEBOX)) ? ((win.style & WS_MINIMIZEBOX) ? 2 : 1) : 0);
		p.setFont(QApplication::font());
		DrawLabel(p, QRect(left, caption.y(), all.width() - left - frame.right() - buttons * Scale(30) - Scale(4), caption.height()), win.text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS, win.captionActive ? c.text : c.muted);
		for(int i = 0; i < buttons; i++)
		{
			const QRect button = CaptionButton(win, i);
			const int code = i == 0 ? HTCLOSE : i == 1 ? HTMAXBUTTON : HTMINBUTTON;
			const bool hot = captionHotWnd == win.hwnd && captionHot == code;
			if(hot)
				p.fillRect(button, code == HTCLOSE ? QColor(196, 43, 28) : c.buttonHot);
			p.setPen(QPen(hot && code == HTCLOSE ? QColor(Qt::white) : win.captionActive ? c.text : c.muted, 1));
			const QPoint center = button.center();
			const int half = Scale(4);
			if(code == HTCLOSE)
			{
				p.save();
				p.setRenderHint(QPainter::Antialiasing);
				p.drawLine(center + QPoint(-half, -half), center + QPoint(half, half));
				p.drawLine(center + QPoint(half, -half), center + QPoint(-half, half));
				p.restore();
			} else if(code == HTMINBUTTON)
			{
				p.drawLine(center + QPoint(-half, half / 2), center + QPoint(half, half / 2));
			} else
			{
				p.setBrush(Qt::NoBrush);
				p.drawRect(QRect(center + QPoint(-half, -half), QSize(half * 2, half * 2)));
			}
		}
		p.setPen(win.captionActive ? c.accent : c.border);
		p.setBrush(Qt::NoBrush);
		p.drawRect(all.adjusted(0, 0, -1, -1));
		return;
	}
	const int thickness = std::min(win.client.x(), win.client.y());
	const QRect view(win.client.topLeft(), QSize(all.width() - 2 * win.client.x(), all.height() - 2 * win.client.y()));
	if(thickness > 0)
	{
		const bool field = win.control && !ClassIs(&win, WC_STATICW);
		if(field)
		{
			p.fillRect(all, c.face);
			const bool focused = win.control->Focused();
			const QColor own = win.control->Backdrop();
			FillPanel(p, all, own.isValid() ? own : win.Enabled() ? inside : c.off, focused ? c.accent : win.Enabled() ? c.border : c.offBorder, win.Child() ? 3 : 0, FreeCorners(win));
		} else
		{
			p.fillRect(all, win.control ? c.face : inside);
			FillPanel(p, all, inside, c.border, win.control && win.Child() ? 3 : 0, win.control ? FreeCorners(win) : 0);
		}
	}
	// Угол между полосами прокрутки
	if((win.style & (WS_HSCROLL | WS_VSCROLL)) == (WS_HSCROLL | WS_VSCROLL))
		p.fillRect(QRect(win.client.bottomRight() + QPoint(1, 1), view.bottomRight()), c.face);
}

bool TrackFrame(Win &win, UINT message, WPARAM hit, LPARAM pos)
{
	const QPoint screen = Unpack(pos);
	const HWND wnd = win.hwnd;
	if(message == WM_NCLBUTTONDOWN)
	{
		if(hit < HTCAPTION || hit > HTBOTTOMRIGHT || hit == HTSYSMENU)
			return false;
		QS_SetWindowPos(wnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		if((win.style & WS_MAXIMIZE) && hit != HTCLOSE)
			return true;
		drag = {wnd, hit, screen, win.rect, false};
		QS_SetCapture(wnd);
		return true;
	}
	if(drag.wnd != wnd)
		return false;
	const QPoint delta = screen - drag.start;
	if(message == WM_MOUSEMOVE)
	{
		if(drag.hit == HTCLOSE || drag.hit == HTMINBUTTON || drag.hit == HTMAXBUTTON)
			return true;
		if(!drag.moved && delta.manhattanLength() < 3)
			return true;
		drag.moved = true;
		QRect rect = drag.rect;
		if(drag.hit == HTCAPTION)
		{
			rect.translate(delta);
			rect.moveTop(std::max(rect.top(), 0));
		} else
		{
			const int minWidth = Metric(SM_CXMINTRACK), minHeight = Metric(SM_CYMINTRACK);
			if(drag.hit == HTLEFT || drag.hit == HTTOPLEFT || drag.hit == HTBOTTOMLEFT)
				rect.setLeft(std::min(rect.left() + delta.x(), rect.right() - minWidth));
			if(drag.hit == HTRIGHT || drag.hit == HTTOPRIGHT || drag.hit == HTBOTTOMRIGHT)
				rect.setRight(std::max(rect.right() + delta.x(), rect.left() + minWidth));
			if(drag.hit == HTTOP || drag.hit == HTTOPLEFT || drag.hit == HTTOPRIGHT)
				rect.setTop(std::clamp(rect.top() + delta.y(), 0, rect.bottom() - minHeight));
			if(drag.hit == HTBOTTOM || drag.hit == HTBOTTOMLEFT || drag.hit == HTBOTTOMRIGHT)
				rect.setBottom(std::max(rect.bottom() + delta.y(), rect.top() + minHeight));
		}
		QS_SetWindowPos(wnd, nullptr, rect.x(), rect.y(), rect.width(), rect.height(), SWP_NOZORDER | SWP_NOACTIVATE);
		return true;
	}
	if(message == WM_LBUTTONUP || message == WM_CAPTURECHANGED)
	{
		const WPARAM pressed = drag.hit;
		drag = {};
		if(message == WM_LBUTTONUP)
		{
			QS_ReleaseCapture();
			if((pressed == HTCLOSE || pressed == HTMINBUTTON || pressed == HTMAXBUTTON) && HitTestFrame(win, screen) == static_cast<int>(pressed))
				QS_PostMessage(wnd, WM_SYSCOMMAND, pressed == HTCLOSE ? SC_CLOSE : pressed == HTMINBUTTON ? SC_MINIMIZE : ((win.style & WS_MAXIMIZE) ? SC_RESTORE : SC_MAXIMIZE), 0);
		}
		return true;
	}
	return message >= WM_MOUSEFIRST && message <= WM_MOUSELAST;
}

void Beep(UINT type)
{
	static const bool silent = ::GetEnvironmentVariableW(L"OPENFMT_PERF_SILENT", nullptr, 0) != 0;
	if(!silent)
		::MessageBeep(type);
}

/////////////////////////////////////////////////////////////////////////////
// System commands

LRESULT SysCommand(Win &win, WPARAM command, LPARAM lParam)
{
	const HWND wnd = win.hwnd;
	switch(command & 0xFFF0)
	{
	case SC_CLOSE: return Send(&win, WM_CLOSE);
	case SC_MINIMIZE: QS_ShowWindow(wnd, SW_MINIMIZE); return 0;
	case SC_MAXIMIZE: QS_ShowWindow(wnd, SW_SHOWMAXIMIZED); return 0;
	case SC_RESTORE: QS_ShowWindow(wnd, SW_RESTORE); return 0;
	case SC_KEYMENU:
	{
		Win *top = win.Top();
		if(!MenuBarKey(*top, static_cast<wchar_t>(lParam)) && lParam && lParam != L' ')
			Beep();
		return 0;
	}
	case SC_MOVE: case SC_SIZE:
		if(HWND native = win.Native())
			::PostMessageW(native, WM_SYSCOMMAND, command, lParam);
		return 0;
	case SC_NEXTWINDOW: case SC_PREVWINDOW:
		if(win.Child() && win.parent)
			Send(win.parent, WM_MDINEXT, reinterpret_cast<WPARAM>(wnd), (command & 0xFFF0) == SC_PREVWINDOW);
		return 0;
	default: return 0;
	}
}

}  // namespace qs

using namespace qs;

namespace
{

bool altAlone = false;

LRESULT CopyText(const std::wstring &text, WPARAM size, LPARAM buffer)
{
	if(!size || !buffer)
		return 0;
	const size_t length = std::min<size_t>(text.size(), size - 1);
	auto *out = reinterpret_cast<wchar_t *>(buffer);
	std::copy_n(text.data(), length, out);
	out[length] = 0;
	return static_cast<LRESULT>(length);
}

}  // namespace

LRESULT WINAPI QS_DefWindowProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::DefWindowProcW(wnd, message, wParam, lParam);
	const DpiScope scope(win);
	switch(message)
	{
	case WM_NCCREATE:
	{
		const auto &cs = *reinterpret_cast<const CREATESTRUCTW *>(lParam);
		if(cs.lpszName && !IS_INTRESOURCE(cs.lpszName))
			win->text = cs.lpszName;
		return TRUE;
	}
	case WM_NCCALCSIZE:
	{
		RECT &rect = wParam ? reinterpret_cast<NCCALCSIZE_PARAMS *>(lParam)->rgrc[0] : *reinterpret_cast<RECT *>(lParam);
		if(!win->Child())
		{
			if(!win->control && (win->style & WS_CAPTION) != WS_CAPTION)
			{
				// Окну без заголовка рамку рисует слой
				const QMargins frame = FrameMargins(*win);
				if(rect.right - rect.left > frame.left() + frame.right() && rect.bottom - rect.top > frame.top() + frame.bottom())
					rect = {rect.left + frame.left(), rect.top + frame.top(), rect.right - frame.right(), rect.bottom - frame.bottom()};
			}
			rect.top += MenuBarHeight(*win, rect.right - rect.left);
			rect.top = std::min(rect.top, rect.bottom);
			if(!win->outer || (win->style & (WS_HSCROLL | WS_VSCROLL)) == 0)
				return 0;
		} else
		{
			const QMargins frame = FrameMargins(*win);
			rect.left += frame.left();
			rect.top += frame.top();
			rect.right -= frame.right();
			rect.bottom -= frame.bottom();
		}
		if(!ClassIs(win, WC_COMBOBOXW) && !ClassIs(win, WC_SCROLLBARW))
		{
			if((win->style & WS_VSCROLL) && rect.right - rect.left >= win->ScrollWidth(SB_VERT))
				rect.right -= win->ScrollWidth(SB_VERT);
			if((win->style & WS_HSCROLL) && rect.bottom - rect.top > win->ScrollWidth(SB_HORZ))
				rect.bottom -= win->ScrollWidth(SB_HORZ);
		}
		rect.right = std::max(rect.right, rect.left);
		rect.bottom = std::max(rect.bottom, rect.top);
		return 0;
	}
	case WM_NCHITTEST: return HitTestFrame(*win, Unpack(lParam));
	case WM_NCPAINT:
		if(win->painter)
			PaintFrame(*win, *win->painter);
		return 0;
	case WM_NCACTIVATE:
		win->captionActive = wParam != FALSE;
		if(IsCaptioned(*win))
			RefreshFrame(*win);
		return TRUE;
	case WM_ERASEBKGND: case WM_ICONERASEBKGND:
	{
		const HBRUSH brush = BrushOf(win->cls->brush);
		if(!brush)
			return 0;
		RECT clip{};
		::GetClipBox(reinterpret_cast<HDC>(wParam), &clip);
		::FillRect(reinterpret_cast<HDC>(wParam), &clip, brush);
		return 1;
	}
	case WM_PAINT:
	{
		PAINTSTRUCT paint{};
		QS_BeginPaint(wnd, &paint);
		QS_EndPaint(wnd, &paint);
		return 0;
	}
	case WM_SYNCPAINT: return 0;
	case WM_SETREDRAW:
	{
		const bool redraw = wParam != FALSE;
		if(win->redraw == redraw)
			return 0;
		win->redraw = redraw;
		if(win->area)
			win->area->setUpdatesEnabled(redraw);
		return 0;
	}
	case WM_SETTEXT:
		win->text = lParam ? reinterpret_cast<LPCWSTR>(lParam) : L"";
		SetTitle(*win);
		if(win->control)
			win->control->Refresh();
		return TRUE;
	case WM_GETTEXT: return CopyText(win->text, wParam, lParam);
	case WM_GETTEXTLENGTH: return static_cast<LRESULT>(win->text.size());
	case WM_SETICON:
	{
		const int which = wParam == ICON_BIG ? 1 : 0;
		const HICON old = std::exchange(win->icon[which], reinterpret_cast<HICON>(lParam));
		ShowIcon(*win);
		return reinterpret_cast<LRESULT>(old);
	}
	case WM_GETICON: return reinterpret_cast<LRESULT>(win->icon[wParam == ICON_BIG ? 1 : 0]);
	case WM_WINDOWPOSCHANGING:
	{
		auto &pos = *reinterpret_cast<WINDOWPOS *>(lParam);
		if(!(pos.flags & SWP_NOSIZE) && ((win->style & WS_THICKFRAME) || (win->style & (WS_POPUP | WS_CHILD)) == 0) && !(win->style & WS_MINIMIZE))
		{
			MINMAXINFO info{};
			info.ptMinTrackSize = {Metric(SM_CXMINTRACK), Metric(SM_CYMINTRACK)};
			info.ptMaxTrackSize = {Metric(SM_CXMAXTRACK), Metric(SM_CYMAXTRACK)};
			info.ptMaxSize = info.ptMaxTrackSize;
			Send(win, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&info));
			pos.cx = std::max<int>(std::min<int>(pos.cx, info.ptMaxTrackSize.x), info.ptMinTrackSize.x);
			pos.cy = std::max<int>(std::min<int>(pos.cy, info.ptMaxTrackSize.y), info.ptMinTrackSize.y);
		}
		return 0;
	}
	case WM_WINDOWPOSCHANGED:
	{
		const auto &pos = *reinterpret_cast<const WINDOWPOS *>(lParam);
		if(!(pos.flags & NoClientMove))
			Send(win, WM_MOVE, 0, Pack(win->Child() ? win->rect.topLeft() + win->client.topLeft() : win->Origin()));
		if((!(pos.flags & NoClientSize) || (pos.flags & 0x8000)) && W(wnd))
		{
			const QSize size = win->ClientSize();
			Send(win, WM_SIZE, (win->style & WS_MINIMIZE) ? SIZE_MINIMIZED : (win->style & WS_MAXIMIZE) ? SIZE_MAXIMIZED : SIZE_RESTORED, Pack(QPoint(size.width(), size.height())));
		}
		return 0;
	}
	case WM_CLOSE: QS_DestroyWindow(wnd); return 0;
	case WM_SYSCOMMAND: return SysCommand(*win, wParam, lParam);
	case WM_ACTIVATE:
		if(LOWORD(wParam) != WA_INACTIVE && !HIWORD(wParam))
			QS_SetFocus(wnd);
		return 0;
	case WM_MOUSEACTIVATE:
		if(win->Child() && win->parent)
		{
			if(const LRESULT result = Send(win->parent, WM_MOUSEACTIVATE, wParam, lParam))
				return result;
		}
		return LOWORD(lParam) == HTCAPTION ? MA_NOACTIVATE : MA_ACTIVATE;
	case WM_SETCURSOR:
	{
		if(win->Child() && win->parent && LOWORD(lParam) == HTCLIENT)
		{
			if(Send(win->parent, WM_SETCURSOR, wParam, lParam))
				return TRUE;
			if(!W(wnd))
				return FALSE;
		}
		const int hit = static_cast<short>(LOWORD(lParam));
		if(hit == HTERROR)
		{
			const UINT mouse = HIWORD(lParam);
			if(mouse == WM_LBUTTONDOWN || mouse == WM_RBUTTONDOWN || mouse == WM_MBUTTONDOWN)
			{
				const HWND popup = QS_GetLastActivePopup(win->Top()->hwnd);
				if(popup != win->Top()->hwnd)
					QS_SetForegroundWindow(popup);
				Beep();
			}
			return FALSE;
		}
		if(hit >= HTLEFT && hit <= HTBOTTOMRIGHT && win->hwnd == reinterpret_cast<HWND>(wParam))
		{
			if(G().cursorTarget)
				G().cursorTarget->setCursor(EdgeCursor(hit));
			return TRUE;
		}
		if(hit != HTCLIENT)
		{
			QS_SetCursor(::LoadCursorW(nullptr, IDC_ARROW));
			return FALSE;
		}
		const Win *target = W(reinterpret_cast<HWND>(wParam));
		if(target && target != win && win->Child())
			return FALSE;
		if(target && target->cls->cursor)
		{
			// Курсор ставит само окно, а не его родитель
			if(target == win)
				QS_SetCursor(target->cls->cursor);
		}
		return FALSE;
	}
	case WM_NCMOUSEMOVE:
		if(IsCaptioned(*win))
		{
			if(captionHot != static_cast<int>(wParam) || captionHotWnd != wnd)
			{
				captionHot = static_cast<int>(wParam);
				captionHotWnd = wnd;
				win->trackLeave = true;
				RefreshFrame(*win);
			}
		}
		return 0;
	case WM_MOUSELEAVE:
		if(captionHotWnd == wnd)
		{
			captionHotWnd = nullptr;
			RefreshFrame(*win);
		}
		return 0;
	case WM_NCLBUTTONDOWN:
		if(win->Child())
			TrackFrame(*win, WM_NCLBUTTONDOWN, wParam, lParam);
		return 0;
	case WM_NCLBUTTONDBLCLK:
		if(IsCaptioned(*win) && wParam == HTCAPTION && (win->style & WS_MAXIMIZEBOX))
			QS_PostMessage(wnd, WM_SYSCOMMAND, (win->style & (WS_MAXIMIZE | WS_MINIMIZE)) ? SC_RESTORE : SC_MAXIMIZE, 0);
		return 0;
	case WM_RBUTTONUP:
	{
		POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
		QS_ClientToScreen(wnd, &point);
		Send(win, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(wnd), Pack(Q(point)));
		return 0;
	}
	case WM_NCRBUTTONUP:
		Send(win, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(wnd), lParam);
		return 0;
	case WM_XBUTTONUP: case WM_NCXBUTTONUP:
		if(HIWORD(wParam) == XBUTTON1 || HIWORD(wParam) == XBUTTON2)
			Send(win, WM_APPCOMMAND, reinterpret_cast<WPARAM>(wnd), MAKELPARAM(0, (HIWORD(wParam) == XBUTTON1 ? APPCOMMAND_BROWSER_BACKWARD : APPCOMMAND_BROWSER_FORWARD) | FAPPCOMMAND_MOUSE));
		return 0;
	case WM_CONTEXTMENU: case WM_APPCOMMAND: case WM_HELP: case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
		if(win->Child() && win->parent)
			return Send(win->parent, message, wParam, lParam);
		return 0;
	case WM_KEYDOWN:
		altAlone = wParam == VK_F10;
		if(wParam == VK_APPS)
			Send(win, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(wnd), -1);
		return 0;
	case WM_SYSKEYDOWN:
		altAlone = (wParam == VK_MENU || (wParam == VK_F10 && QS_GetKeyState(VK_SHIFT) >= 0)) && !(HIWORD(lParam) & KF_REPEAT);
		if(wParam == VK_F4 && QS_GetKeyState(VK_MENU) < 0)
			QS_PostMessage(win->Top()->hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
		else if(wParam == VK_F10 && QS_GetKeyState(VK_SHIFT) < 0)
			Send(win, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(wnd), -1);
		else if(wParam == VK_ESCAPE || wParam == VK_TAB)
			altAlone = false;
		return 0;
	case WM_KEYUP: case WM_SYSKEYUP:
		if((wParam == VK_MENU || wParam == VK_F10) && std::exchange(altAlone, false))
			Send(win->Top(), WM_SYSCOMMAND, SC_KEYMENU, 0);
		return 0;
	case WM_SYSCHAR:
		altAlone = false;
		if(wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == VK_TAB)
			return 0;
		Send(win->Top(), WM_SYSCOMMAND, SC_KEYMENU, static_cast<LPARAM>(wParam));
		return 0;
	case WM_CTLCOLORMSGBOX: case WM_CTLCOLORDLG: case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN:
		if(win->page && Colors().page != Colors().face)
		{
			static const HBRUSH brush = ::CreateSolidBrush(RGB(Colors().page.red(), Colors().page.green(), Colors().page.blue()));
			::SetTextColor(reinterpret_cast<HDC>(wParam), ::GetSysColor(COLOR_WINDOWTEXT));
			::SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
			return reinterpret_cast<LRESULT>(brush);
		}
		::SetTextColor(reinterpret_cast<HDC>(wParam), ::GetSysColor(COLOR_WINDOWTEXT));
		::SetBkColor(reinterpret_cast<HDC>(wParam), ::GetSysColor(COLOR_3DFACE));
		return reinterpret_cast<LRESULT>(::GetSysColorBrush(COLOR_3DFACE));
	case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX:
		::SetTextColor(reinterpret_cast<HDC>(wParam), ::GetSysColor(COLOR_WINDOWTEXT));
		::SetBkColor(reinterpret_cast<HDC>(wParam), ::GetSysColor(COLOR_WINDOW));
		return reinterpret_cast<LRESULT>(::GetSysColorBrush(COLOR_WINDOW));
	case WM_CTLCOLORSCROLLBAR: return reinterpret_cast<LRESULT>(::GetSysColorBrush(COLOR_SCROLLBAR));
	case WM_SHOWWINDOW:
		return 0;
	case WM_CANCELMODE:
		if(G().capture == win)
			DropCapture(nullptr);
		return 0;
	case WM_PRINT: case WM_PRINTCLIENT:
		if(win->canvas.Valid())
		{
			const QSize size = win->ClientSize();
			::BitBlt(reinterpret_cast<HDC>(wParam), 0, 0, size.width(), size.height(), win->canvas.Handle(), 0, 0, SRCCOPY);
		}
		return 0;
	case WM_QUERYOPEN: case WM_QUERYENDSESSION: return TRUE;
	case WM_NOTIFYFORMAT: return NFR_UNICODE;
	case WM_QUERYUISTATE: return ShowCues() ? 0 : (UISF_HIDEACCEL | UISF_HIDEFOCUS);
	case WM_CHANGEUISTATE: case WM_UPDATEUISTATE:
		if(LOWORD(wParam) == UIS_CLEAR)
			SetCues(true);
		return 0;
	case WM_VKEYTOITEM: case WM_CHARTOITEM: return -1;
	default: return 0;
	}
}

BOOL WINAPI QS_ShutdownBlockReasonCreate(HWND wnd, LPCWSTR reason)
{
	const Win *win = W(wnd);
	return win ? ::ShutdownBlockReasonCreate(win->Native(), reason) : ::ShutdownBlockReasonCreate(wnd, reason);
}

BOOL WINAPI QS_ShutdownBlockReasonDestroy(HWND wnd)
{
	const Win *win = W(wnd);
	return win ? ::ShutdownBlockReasonDestroy(win->Native()) : ::ShutdownBlockReasonDestroy(wnd);
}

void WINAPI QS_NotifyWinEvent(DWORD event, HWND wnd, LONG object, LONG child)
{
	if(!IsFake(wnd))
		::NotifyWinEvent(event, wnd, object, child);
	else if(event == EVENT_OBJECT_NAMECHANGE)
		Renamed(wnd);
}

HRESULT WINAPI QS_SetWindowTheme(HWND wnd, LPCWSTR app, LPCWSTR ids) { return IsFake(wnd) ? S_OK : ::SetWindowTheme(wnd, app, ids); }

HRESULT WINAPI QS_EnableThemeDialogTexture(HWND wnd, DWORD flags)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? E_HANDLE : ::EnableThemeDialogTexture(wnd, flags);
	win->page = (flags & ETDT_ENABLETAB) == ETDT_ENABLETAB;
	InvalidateAll(*win, true, true);
	return S_OK;
}

BOOL WINAPI QS_MessageBeep(UINT type) { Beep(type); return TRUE; }

// Галочки и переключатели, которые программа рисует сама, выглядят как у остальных элементов
static const HTHEME ButtonTheme = reinterpret_cast<HTHEME>(static_cast<UINT_PTR>(0x51530B07));

HTHEME WINAPI QS_OpenThemeData(HWND wnd, LPCWSTR classes)
{
	if(IsFake(wnd) && classes && !::lstrcmpiW(classes, L"Button"))
		return ButtonTheme;
	return ::OpenThemeData(IsFake(wnd) ? nullptr : wnd, classes);
}

HRESULT WINAPI QS_CloseThemeData(HTHEME theme) { return theme == ButtonTheme ? S_OK : ::CloseThemeData(theme); }

HRESULT WINAPI QS_GetThemePartSize(HTHEME theme, HDC dc, int part, int state, LPCRECT rect, THEMESIZE kind, SIZE *size)
{
	if(theme != ButtonTheme)
		return ::GetThemePartSize(theme, dc, part, state, rect, kind, size);
	size->cx = size->cy = CheckBoxSize();
	return S_OK;
}

HRESULT WINAPI QS_DrawThemeBackground(HTHEME theme, HDC dc, int part, int state, LPCRECT rect, LPCRECT clip)
{
	if(theme != ButtonTheme)
		return ::DrawThemeBackground(theme, dc, part, state, rect, clip);
	if(part != BP_CHECKBOX && part != BP_RADIOBUTTON)
		return E_NOTIMPL;
	const QRect place = Q(*rect);
	if(place.isEmpty())
		return S_OK;
	ScratchDC picture(place.size());
	::BitBlt(picture.dc, 0, 0, place.width(), place.height(), dc, place.x(), place.y(), SRCCOPY);
	::GdiFlush();
	{
		// Состояния идут четвёрками: обычное, под указателем, нажатое, недоступное
		const int mode = (std::max(state, 1) - 1) % 4, value = (std::max(state, 1) - 1) / 4;
		QImage image(picture.image.bits(), place.width(), place.height(), picture.image.bytesPerLine(), QImage::Format_RGB32);
		QPainter p(&image);
		PaintCheckMark(p, image.rect(), value == 0 ? BST_UNCHECKED : value == 1 ? BST_CHECKED : BST_INDETERMINATE, part == BP_RADIOBUTTON, mode != 3, mode == 1 || mode == 2);
	}
	::BitBlt(dc, place.x(), place.y(), place.width(), place.height(), picture.dc, 0, 0, SRCCOPY);
	return S_OK;
}
