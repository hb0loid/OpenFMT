/*
 * place.cpp
 * ---------
 * Purpose: Place of a window on Qt: position, size, order, visibility, frame, focus, activity, scroll bars.
 * Authors: OpenFMT
 */

#include "qs.h"
#include <QTimer>
#include "widgets.h"

#include <algorithm>

namespace qs
{

/////////////////////////////////////////////////////////////////////////////
// Frame and layout

namespace
{

constexpr UINT NoClientSize = 0x0800, NoClientMove = 0x1000, StateChanged = 0x8000;

QSize OuterSize(const Win &win) { return win.Child() ? win.rect.size() : (win.outer ? win.outer->size() : win.rect.size()); }

// Что стало видно после смены размера, рисуется заново; остальное остаётся на полотне
void InvalidateForSize(Win &win, QSize old, UINT flags)
{
	const QSize now = win.client.size();
	if(old == now)
		return;
	if(win.control || (flags & SWP_NOCOPYBITS) || ((win.cls->style & CS_HREDRAW) && old.width() != now.width()) || ((win.cls->style & CS_VREDRAW) && old.height() != now.height()))
		Invalidate(win, QRect(QPoint(), now), true);
	else
		Invalidate(win, QRegion(QRect(QPoint(), now)) - QRect(QPoint(), old), true);
}

void LimitTrackSize(Win &win)
{
	if(win.Child() || !(win.style & WS_THICKFRAME) || !win.outer || !win.outer->windowHandle())
		return;
	MINMAXINFO info{};
	info.ptMinTrackSize = {Metric(SM_CXMINTRACK), Metric(SM_CYMINTRACK)};
	info.ptMaxTrackSize = {Metric(SM_CXMAXTRACK), Metric(SM_CYMAXTRACK)};
	info.ptMaxSize = info.ptMaxTrackSize;
	Send(&win, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&info));
	if(!win.outer)
		return;
	const QMargins frame = NativeFrame(win);
	const QSize lowest = QSize(info.ptMinTrackSize.x, info.ptMinTrackSize.y).shrunkBy(frame).expandedTo(QSize(1, 1));
	const QSize highest = QSize(info.ptMaxTrackSize.x, info.ptMaxTrackSize.y).shrunkBy(frame).expandedTo(lowest);
	if(win.outer->minimumSize() != lowest)
		win.outer->setMinimumSize(lowest);
	if(win.outer->maximumSize() != highest && highest.width() < 16000)
		win.outer->setMaximumSize(highest.boundedTo(QSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX)));
}

}  // namespace

QMargins NativeFrame(const Win &win)
{
	const HWND native = win.Native();
	if(!native)
		return {};
#ifndef _WIN32
	// Рамку рисует рабочий стол, и заранее её толщина неизвестна. Размеры считаются с такой же, какую обещает AdjustWindowRect
	if((win.style & WS_CAPTION) != WS_CAPTION)
		return {};
	RECT frame{};
	QS_AdjustWindowRectEx(&frame, win.style, FALSE, win.exStyle);
	return QMargins(-frame.left, -frame.top, frame.right, frame.bottom);
#else
	RECT rect{};
	::AdjustWindowRectExForDpi(&rect, static_cast<DWORD>(::GetWindowLongPtrW(native, GWL_STYLE)), FALSE, static_cast<DWORD>(::GetWindowLongPtrW(native, GWL_EXSTYLE)), ::GetDpiForWindow(native));
	return QMargins(-rect.left, -rect.top, rect.right, rect.bottom);
#endif
}

void EnsureFrame(Win &win)
{
	if(!win.outer || win.outer != win.area)
		return;
	QWidget *area = win.area;
	QWidget *outer = MakeOuter(win, area->parentWidget(), {});
	outer->setGeometry(win.rect);
	outer->stackUnder(area);
	win.outer = outer;
	const bool visible = win.Visible();
	area->setParent(outer);
	area->show();
	outer->setVisible(visible);
}

void CalcFrame(Win &win, bool messages)
{
	const QSize size = OuterSize(win);
	const QPoint origin = win.Child() ? win.rect.topLeft() : (win.outer ? win.OuterOrigin() : win.rect.topLeft());
	NCCALCSIZE_PARAMS params{};
	params.rgrc[0] = R(QRect(origin, size));
	if(messages)
	{
		WINDOWPOS pos{win.hwnd, nullptr, origin.x(), origin.y(), size.width(), size.height(), SWP_NOZORDER | SWP_NOACTIVATE};
		params.rgrc[1] = params.rgrc[2] = params.rgrc[0];
		params.lppos = &pos;
		Send(&win, WM_NCCALCSIZE, TRUE, reinterpret_cast<LPARAM>(&params));
	} else
	{
		QS_DefWindowProc(win.hwnd, WM_NCCALCSIZE, FALSE, reinterpret_cast<LPARAM>(&params));
	}
	QRect client = Q(params.rgrc[0]).translated(-origin);
	client.setWidth(std::max(client.width(), 0));
	client.setHeight(std::max(client.height(), 0));
	win.client = client;
	if(win.outer && win.outer == win.area && client != QRect(QPoint(), size))
		EnsureFrame(win);
}

// Настоящие окна внутри нарисованных (видеокарта, редакторы плагинов). Qt двигает такое окно
// только вместе с ним самим, а сдвиг любого из родителей до него не доходит.
static std::vector<HWND> nativeAreas;

static void PlaceNative(const Win &win)
{
	QWindow *window = win.area ? win.area->windowHandle() : nullptr;
	const QWidget *parent = window ? win.area->nativeParentWidget() : nullptr;
	if(!parent)
		return;
	const QRect wanted(win.area->mapTo(parent, QPoint()), win.area->size());
	if(!wanted.isEmpty() && window->geometry() != wanted)
		window->setGeometry(wanted);
}

// Часть рабочей области, которую не загородили окна, стоящие выше (например другая песня)
static QRegion Uncovered(const Win &win)
{
	QRect own(QPoint(), win.client.size());
	QRegion region(own);
	QPoint origin;  // начало own в рабочей области уровня
	for(const Win *level = &win; level->Child() && level->parent && !region.isEmpty(); level = level->parent)
	{
		const Win *parent = level->parent;
		origin += level->rect.topLeft() + level->client.topLeft();
		region &= QRect(-origin, parent->client.size());
		for(const Win *above : parent->children)
		{
			if(above == level)
				break;
			// Элементы управления стоят рядом или обводят область рамкой
			if(!above->Visible() || above->control || (above->exStyle & WS_EX_TRANSPARENT))
				continue;
			region -= above->rect.translated(-origin);
		}
	}
	return region;
}

// Настоящее окно всегда поверх нарисованных, поэтому загороженную часть приходится вырезать самим
static void ClipNatives()
{
	for(const HWND wnd : std::vector<HWND>(nativeAreas))
	{
		Win *win = W(wnd);
		QWindow *window = win && win->area ? win->area->windowHandle() : nullptr;
		if(!window || !win->Shown() || !win->area->isVisible())
			continue;
#ifdef _WIN32
		const HWND native = reinterpret_cast<HWND>(window->winId());
#endif
		const QRect whole(QPoint(), win->client.size());
		const QRegion region = Uncovered(*win);
		const bool wanted = !region.isEmpty(),
#ifdef _WIN32
			visible = (::GetWindowLongPtrW(native, GWL_STYLE) & WS_VISIBLE) != 0;
#else
			visible = window->isVisible();
#endif
		if(wanted)
		{
			const QRegion mask = region == QRegion(whole) ? QRegion() : region;
			if(window->mask() != mask)
				window->setMask(mask);
		}
		if(wanted != visible)
#ifdef _WIN32
			::ShowWindow(native, wanted ? SW_SHOWNA : SW_HIDE);
#else
			window->setVisible(wanted);
#endif
	}
}

// Окна переставляются по нескольку сразу; смотрим, когда всё встало на место
static void ScheduleClip()
{
	static bool waiting = false;
	if(nativeAreas.empty() || std::exchange(waiting, true))
		return;
	QTimer::singleShot(0, qApp, []
	{
		waiting = false;
		ClipNatives();
	});
}

void AddNativeArea(Win &win)
{
	if(std::find(nativeAreas.begin(), nativeAreas.end(), win.hwnd) == nativeAreas.end())
		nativeAreas.push_back(win.hwnd);
	PlaceNative(win);
	ScheduleClip();
}

static void SyncNative(const Win &moved)
{
	for(size_t i = nativeAreas.size(); i-- > 0;)
	{
		const Win *win = W(nativeAreas[i]);
		if(!win)
		{
			nativeAreas.erase(nativeAreas.begin() + i);
			continue;
		}
		const Win *up = win;
		while(up && up != &moved)
			up = up->Child() ? up->parent : nullptr;
		if(up)
			PlaceNative(*win);
	}
	if(!moved.control)
		ScheduleClip();
}

// Содержимое поля с тонкой рамкой закрыло бы её скруглённые углы: эти точки у него вырезаны
static void RoundArea(Win &win)
{
	const int edge = std::min(win.client.x(), win.client.y());
	const int corner = win.control && win.Child() && edge > 0 ? static_cast<int>(std::ceil(Scale(3.0))) - edge : 0;
	if(corner <= 0 || win.client.width() <= corner * 2 || win.client.height() <= corner * 2)
	{
		if(!win.area->mask().isEmpty())
			win.area->clearMask();
		return;
	}
	const qreal center = Scale(3.0) + 0.5, inner = Scale(3.0) - 1;
	const QSize size = win.client.size();
	QRegion region(QRect(QPoint(), size));
	for(int y = 0; y < corner; y++)
	{
		int width = 0;
		for(int x = 0; x < corner; x++)
		{
			const qreal dx = center - (x + edge + 0.5), dy = center - (y + edge + 0.5);
			if(dx > 0 && dy > 0 && dx * dx + dy * dy > inner * inner)
				width = x + 1;
		}
		for(const int row : {y, size.height() - 1 - y})
			region -= QRegion(0, row, width, 1) + QRegion(size.width() - width, row, width, 1);
	}
	if(win.area->mask() != region)
		win.area->setMask(region);
}

void Arrange(Win &win)
{
	if(!win.outer)
		return;
	if(win.Child() && win.outer->geometry() != win.rect)
		win.outer->setGeometry(win.rect);
	if(win.area && win.area != win.outer && win.area->geometry() != win.client)
		win.area->setGeometry(win.client);
	if(win.area && win.area != win.outer)
		RoundArea(win);
	if(win.canvas.Valid())
		win.canvas.Fit(win.client.size());
	for(const int bar : {SB_HORZ, SB_VERT})
	{
		ScrollState &state = win.scroll[bar];
		const bool wanted = (win.style & (bar == SB_VERT ? WS_VSCROLL : WS_HSCROLL)) != 0 && win.area != win.outer && !ClassIs(&win, WC_COMBOBOXW);
		if(!wanted)
		{
			if(state.bar)
				state.bar->hide();
			continue;
		}
		if(!state.bar)
			state.bar = new ScrollBar(win, bar, win.outer);
		const int width = win.ScrollWidth(bar);
		if(bar == SB_VERT)
			state.bar->setGeometry(win.client.x() + win.client.width(), win.client.y(), width, win.client.height());
		else
			state.bar->setGeometry(win.client.x(), win.client.y() + win.client.height(), win.client.width(), width);
		state.bar->show();
		state.bar->raise();
	}
	LayoutMenuBar(win);
	if(!nativeAreas.empty())
		SyncNative(win);
	if(win.control)
		win.control->Resized();
}

void SyncVisible(Win &win)
{
	if(!win.outer)
		return;
	const bool visible = win.Visible();
	if(!win.control)
		ScheduleClip();
	if(!visible || win.Child())
	{
		win.outer->setVisible(visible);
		return;
	}
	win.outer->show();
}

void TopResized(Win &win)
{
	if(win.Child() || !win.outer || !win.area || win.destroying || win.painting)
		return;
	const HWND wnd = win.hwnd;
	const DWORD oldState = win.style & (WS_MAXIMIZE | WS_MINIMIZE);
	const Qt::WindowStates state = win.outer->windowState();
	win.style &= ~(WS_MAXIMIZE | WS_MINIMIZE);
	if(state & Qt::WindowMinimized)
		win.style |= WS_MINIMIZE;
	if(state & Qt::WindowMaximized)
		win.style |= WS_MAXIMIZE;
	const bool newState = oldState != (win.style & (WS_MAXIMIZE | WS_MINIMIZE));
	const QSize oldSize = win.client.size();
	const QPoint oldOrigin = win.rect.topLeft();
	if(!(win.style & WS_MINIMIZE))
		CalcFrame(win, true);
	if(!W(wnd))
		return;
	Arrange(win);
	win.rect = QRect(win.OuterOrigin(), win.outer->size());
	const bool sized = oldSize != win.client.size(), moved = oldOrigin != win.rect.topLeft();
	if(!sized && !moved && !newState)
		return;
	InvalidateForSize(win, oldSize, 0);
	RECT rect{};
	QS_GetWindowRect(wnd, &rect);
	WINDOWPOS pos{wnd, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE};
	if(!sized && !newState)
		pos.flags |= SWP_NOSIZE | NoClientSize;
	if(!moved)
		pos.flags |= SWP_NOMOVE | NoClientMove;
	if(newState)
	{
		pos.flags |= StateChanged;
		// Уголок для мыши в строке состояния есть только у неразвёрнутого окна
		for(const Win *child : win.children)
		{
			if(child->control && ClassIs(child, STATUSCLASSNAMEW))
				child->control->Refresh();
		}
	}
	Send(&win, WM_WINDOWPOSCHANGED, 0, reinterpret_cast<LPARAM>(&pos));
}

/////////////////////////////////////////////////////////////////////////////
// Focus and activity

namespace
{
int mirroring = 0;
}

void ChangeFocus(Win *win)
{
	Shared &g = G();
	Win *old = g.focus;
	if(old == win)
		return;
	const HWND oldWnd = old ? old->hwnd : nullptr, newWnd = win ? win->hwnd : nullptr;
	g.focus = win;
	if(win && win->area)
	{
		mirroring++;
		QWidget *widget = win->area->focusProxy() ? win->area->focusProxy() : win->area;
		widget->setFocus(Qt::OtherFocusReason);
		mirroring--;
	}
	if(old)
		Send(old, WM_KILLFOCUS, reinterpret_cast<WPARAM>(newWnd));
	if(win && g.focus == win && W(newWnd))
		Send(win, WM_SETFOCUS, reinterpret_cast<WPARAM>(W(oldWnd) ? oldWnd : nullptr));
	// Рамка поля с фокусом другого цвета
	for(const HWND wnd : {oldWnd, newWnd})
	{
		if(Win *changed = W(wnd); changed && changed->control)
			RefreshFrame(*changed);
	}
}

void Activate(Win *top, bool mouse, bool native)
{
	Shared &g = G();
	if(top && (top->exStyle & WS_EX_NOACTIVATE))
		return;
	if(top && !g.tops.empty() && g.tops.front() != top)
	{
		// Принадлежащие ему окна остаются над ним, как и на экране
		const auto rank = [top](const Win *win)
		{
			if(win == top)
				return 1;
			for(; win != nullptr && win != top; win = win->owner ? win->owner->Top() : nullptr) {}
			return win == top ? 0 : 2;
		};
		std::stable_sort(g.tops.begin(), g.tops.end(), [&rank](const Win *a, const Win *b) { return rank(a) < rank(b); });
	}
	Win *old = g.active;
	const HWND oldWnd = old ? old->hwnd : nullptr, newWnd = top ? top->hwnd : nullptr;
	if(native && top && top->outer && !top->outer->isActiveWindow())
		top->outer->activateWindow();
	if(old == top)
		return;
	const Depth depth;
	LeaveMenuMode();
	g.active = top;
	if(old)
	{
		Send(old, WM_NCACTIVATE, FALSE, 0);
		if(W(oldWnd))
			Send(old, WM_ACTIVATE, MAKEWPARAM(WA_INACTIVE, (old->style & WS_MINIMIZE) != 0), reinterpret_cast<LPARAM>(newWnd));
	}
	if(!old != !top)
	{
		const auto tops = g.tops;
		for(Win *other : tops)
			Send(other, WM_ACTIVATEAPP, top != nullptr, 0);
	}
	if(top && W(newWnd) && g.active == top)
	{
		Send(top, WM_NCACTIVATE, TRUE, 0);
		if(W(newWnd) && g.active == top)
			Send(top, WM_ACTIVATE, MAKEWPARAM(mouse ? WA_CLICKACTIVE : WA_ACTIVE, (top->style & WS_MINIMIZE) != 0), reinterpret_cast<LPARAM>(W(oldWnd) ? oldWnd : nullptr));
	} else if(!top)
	{
		DropCapture(nullptr);
		ChangeFocus(nullptr);
	}
}

void ActivateNext(Win *win)
{
	Win *next = win->owner && win->owner->Visible() && win->owner->Enabled() ? win->owner : nullptr;
	if(!next)
	{
		const auto &tops = G().tops;
		const auto found = std::find_if(tops.begin(), tops.end(), [win](const Win *top) { return top != win && top->Visible() && top->Enabled() && !(top->exStyle & (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)); });
		if(found != tops.end())
			next = *found;
	}
	Activate(next, false, next != nullptr);
}

void DropCapture(Win *next)
{
	Win *old = std::exchange(G().capture, next);
	if(old && old != next)
	{
		if(QWidget *grabber = QWidget::mouseGrabber(); grabber && FromWidget(grabber) == old)
			grabber->releaseMouse();
		TrackFrame(*old, WM_CAPTURECHANGED, 0, 0);
		Send(old, WM_CAPTURECHANGED, 0, reinterpret_cast<LPARAM>(next ? next->hwnd : nullptr));
	}
}

}  // namespace qs

using namespace qs;

HWND WINAPI QS_SetFocus(HWND wnd)
{
	Shared &g = G();
	const HWND previous = QS_GetFocus();
	Win *win = W(wnd);
	if(wnd && !win)
	{
		if(IsFake(wnd))
			return nullptr;
		::SetFocus(wnd);
		return previous;
	}
	if(!win)
	{
		ChangeFocus(nullptr);
		return previous;
	}
	if(g.focus == win)
		return previous;
	const Depth depth;
	for(const Win *up = win; up; up = up->Child() ? up->parent : nullptr)
	{
		if(up->style & (WS_DISABLED | WS_MINIMIZE))
			return nullptr;
	}
	if(HasHooks(WH_CBT) && CallHooks(WH_CBT, HCBT_SETFOCUS, reinterpret_cast<WPARAM>(wnd), reinterpret_cast<LPARAM>(previous)))
		return nullptr;
	if(!W(wnd))
		return nullptr;
	if(Win *top = win->Top(); g.active != top)
	{
		// Окно, которое ещё не показано, тоже становится активным: программа ставит в нём фокус заранее
		Activate(top, false, top->Visible());
		if(!W(wnd))
			return previous;
	}
	ChangeFocus(win);
	return previous;
}

HWND WINAPI QS_GetFocus()
{
	if(::GetCurrentThreadId() != G().thread)
		return nullptr;
	if(G().focus)
		return G().focus->hwnd;
	// Фокус мог забрать редактор плагина
	const HWND real = ::GetFocus();
	return (real && !QWidget::find(reinterpret_cast<WId>(real))) ? real : nullptr;
}

HWND WINAPI QS_GetActiveWindow()
{
	if(::GetCurrentThreadId() != G().thread)
		return nullptr;
	if(G().active)
		return G().active->hwnd;
	const HWND real = ::GetActiveWindow();
	return (real && !QWidget::find(reinterpret_cast<WId>(real))) ? real : nullptr;
}

HWND WINAPI QS_SetActiveWindow(HWND wnd)
{
	const HWND previous = QS_GetActiveWindow();
	if(Win *win = W(wnd))
	{
		Win *top = win->Top();
		if(top->Visible() && top->Enabled())
			Activate(top, false, true);
	} else if(wnd && !IsFake(wnd))
	{
		::SetActiveWindow(wnd);
	}
	return previous;
}

HWND WINAPI QS_GetForegroundWindow()
{
	const HWND real = ::GetForegroundWindow();
#ifdef _WIN32
	// На скрытом столе проверок активного окна у Windows нет: отвечает слой
	static const bool silent = ::GetEnvironmentVariableW(L"OPENFMT_PERF_SILENT", nullptr, 0) != 0;
	if(silent && !real)
		return G().active ? G().active->hwnd : nullptr;
#endif
	for(const Win *top : G().tops)
	{
		if(real && top->Native() == real)
			return top->hwnd;
	}
	return real;
}

BOOL WINAPI QS_SetForegroundWindow(HWND wnd)
{
	if(Win *win = W(wnd))
	{
		Activate(win->Top(), false, true);
		return TRUE;
	}
	return IsFake(wnd) ? FALSE : ::SetForegroundWindow(wnd);
}

HWND WINAPI QS_SetCapture(HWND wnd)
{
	Win *win = W(wnd);
	const HWND previous = QS_GetCapture();
	if(!win)
		return (wnd && !IsFake(wnd)) ? ::SetCapture(wnd) : previous;
	if(G().capture == win)
		return previous;
	DropCapture(win);
	if(win->area && QGuiApplication::mouseButtons() == Qt::NoButton && win->area->isVisible())
		win->area->grabMouse();
	return previous;
}

HWND WINAPI QS_GetCapture()
{
	if(::GetCurrentThreadId() != G().thread)
		return nullptr;
	if(G().capture)
		return G().capture->hwnd;
	const HWND real = ::GetCapture();
	return (real && !QWidget::find(reinterpret_cast<WId>(real))) ? real : nullptr;
}

BOOL WINAPI QS_ReleaseCapture()
{
	if(G().capture)
		DropCapture(nullptr);
	else if(const HWND real = ::GetCapture(); real && !QWidget::find(reinterpret_cast<WId>(real)))
		return ::ReleaseCapture();
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// SetWindowPos

namespace
{

void Reorder(Win *win, HWND after)
{
	if(win->Child())
	{
		if(!win->parent)
			return;
		auto &list = win->parent->children;
		const auto old = std::find(list.begin(), list.end(), win) - list.begin();
		list.erase(list.begin() + old);
		size_t place = 0;
		if(after == HWND_BOTTOM)
		{
			place = list.size();
		} else if(Win *other = W(after); other && other->parent == win->parent)
		{
			place = std::find(list.begin(), list.end(), other) - list.begin() + 1;
		}
		place = std::min(place, list.size());
		list.insert(list.begin() + place, win);
		const bool raised = std::exchange(win->raised, after == HWND_TOP);
		if((static_cast<size_t>(old) == place && raised == win->raised) || !win->outer)
			return;
		Restack(*win);
		ScheduleClip();
		return;
	}
	auto &tops = G().tops;
	HWND native = win->Native(), realAfter = after;
	if(Win *other = W(after))
		realAfter = other->Native();
	if(after == HWND_TOPMOST)
		win->exStyle |= WS_EX_TOPMOST;
	else if(after == HWND_NOTOPMOST)
		win->exStyle &= ~WS_EX_TOPMOST;
	if(native)
		::SetWindowPos(native, realAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	tops.erase(std::remove(tops.begin(), tops.end(), win), tops.end());
	if(Win *other = W(after); other && !other->Child())
		tops.insert(std::find(tops.begin(), tops.end(), other) + 1, win);
	else if(after == HWND_BOTTOM)
		tops.push_back(win);
	else
		tops.insert(tops.begin(), win);
}

}  // namespace

BOOL WINAPI QS_SetWindowPos(HWND wnd, HWND after, int x, int y, int cx, int cy, UINT flags)
{
	Win *win = W(wnd);
	if(!win)
	{
		if(IsFake(wnd))
			return FALSE;
		if(Win *other = W(after))
			after = other->Native() ? other->Native() : HWND_TOP;
		return ::SetWindowPos(wnd, after, x, y, cx, cy, flags);
	}
	const Depth depth;
	const auto current = [win]() -> QRect
	{
		if(win->Child())
			return win->rect;
		RECT rect{};
		QS_GetWindowRect(win->hwnd, &rect);
		return Q(rect);
	};
	const QRect old = current();
	WINDOWPOS pos{wnd, after, (flags & SWP_NOMOVE) ? old.x() : x, (flags & SWP_NOMOVE) ? old.y() : y, (flags & SWP_NOSIZE) ? old.width() : cx, (flags & SWP_NOSIZE) ? old.height() : cy, flags};
	if(!(flags & SWP_NOSENDCHANGING))
	{
		Send(win, WM_WINDOWPOSCHANGING, 0, reinterpret_cast<LPARAM>(&pos));
		if(!W(wnd))
			return FALSE;
	}
	pos.cx = std::clamp(pos.cx, 0, 32767);
	pos.cy = std::clamp(pos.cy, 0, 32767);
	if(!(pos.flags & SWP_NOMOVE) && pos.x == old.x() && pos.y == old.y())
		pos.flags |= SWP_NOMOVE;
	if(!(pos.flags & SWP_NOSIZE) && pos.cx == old.width() && pos.cy == old.height())
		pos.flags |= SWP_NOSIZE;
	if(win->Visible())
		pos.flags &= ~SWP_SHOWWINDOW;
	else
		pos.flags &= ~SWP_HIDEWINDOW;

	const QSize oldClient = win->client.size();
	const QPoint oldOrigin = win->client.topLeft();
	const bool move = !(pos.flags & SWP_NOMOVE), size = !(pos.flags & SWP_NOSIZE);
	if(!(pos.flags & SWP_NOZORDER))
		Reorder(win, pos.hwndInsertAfter);
	if(pos.flags & SWP_HIDEWINDOW)
	{
		if(G().focus && win->Contains(G().focus))
		{
			Win *next = win->Child() ? win->parent : nullptr;
			win->style &= ~WS_VISIBLE;
			ChangeFocus(next);
			if(!W(wnd))
				return TRUE;
		}
		win->style &= ~WS_VISIBLE;
		if(!win->Child() && G().active == win)
		{
			if(!(pos.flags & SWP_NOACTIVATE))
			{
				ActivateNext(win);
				if(!W(wnd))
					return TRUE;
			} else if(win->Native())
			{
				// Окно прячется, оставаясь активным: программа сейчас сама включит владельца и передаст активность ему.
				// Обычное скрытие отдало бы её соседу, а пока владелец выключен, это окно чужой программы
				::SetWindowPos(win->Native(), nullptr, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
			}
		}
		SyncVisible(*win);
		ForgetPictures(*win);
	}
	if(move || size)
	{
		if(win->Child())
		{
			win->rect = QRect(pos.x, pos.y, pos.cx, pos.cy);
		} else if(win->outer)
		{
			const QMargins frame = NativeFrame(*win);
			win->painting = true;  // своё изменение, сообщения уйдут ниже
			win->outer->setMinimumSize(0, 0);
			win->outer->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
			win->outer->setGeometry(QRect(pos.x, pos.y, pos.cx, pos.cy).marginsRemoved(frame));
			if(!(win->style & WS_THICKFRAME) && (win->style & WS_CAPTION) == WS_CAPTION)
				win->outer->setFixedSize(win->outer->size());
			win->painting = false;
		} else
		{
			win->rect = QRect(pos.x, pos.y, pos.cx, pos.cy);
		}
	}
	if(size || (pos.flags & SWP_FRAMECHANGED))
	{
		CalcFrame(*win, true);
		if(!W(wnd))
			return TRUE;
	}
	Arrange(*win);
	if(!win->Child())
		win->rect = QRect(win->OuterOrigin(), win->outer ? win->outer->size() : win->rect.size());
	if(size || (pos.flags & SWP_FRAMECHANGED))
	{
		InvalidateForSize(*win, oldClient, pos.flags);
		RefreshFrame(*win);
	}
	if(pos.flags & SWP_SHOWWINDOW)
	{
		win->style |= WS_VISIBLE;
		if(!win->Child() && win->outer)
		{
			LimitTrackSize(*win);
			win->outer->setAttribute(Qt::WA_ShowWithoutActivating, (pos.flags & SWP_NOACTIVATE) != 0);
		}
		SyncVisible(*win);
		InvalidateAll(*win, true, true);
		if(!win->Child())
			TopResized(*win);
		if(!W(wnd))
			return TRUE;
	}
	if(oldClient == win->client.size())
		pos.flags |= NoClientSize;
	if(!move && oldOrigin == win->client.topLeft())
		pos.flags |= NoClientMove;
	if(!(pos.flags & SWP_NOACTIVATE) && !win->Child() && win->Visible())
	{
		Activate(win, false, true);
		if(!W(wnd))
			return TRUE;
	}
	constexpr UINT nothing = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER;
	if((pos.flags & nothing) != nothing || (pos.flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW | SWP_FRAMECHANGED)))
		Send(win, WM_WINDOWPOSCHANGED, 0, reinterpret_cast<LPARAM>(&pos));
	return TRUE;
}

BOOL WINAPI QS_MoveWindow(HWND wnd, int x, int y, int cx, int cy, BOOL repaint)
{
	return IsFake(wnd) ? QS_SetWindowPos(wnd, nullptr, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE | (repaint ? 0 : SWP_NOREDRAW)) : ::MoveWindow(wnd, x, y, cx, cy, repaint);
}

BOOL WINAPI QS_BringWindowToTop(HWND wnd) { return QS_SetWindowPos(wnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | (W(wnd) && W(wnd)->Child() ? SWP_NOACTIVATE : 0)); }

HDWP WINAPI QS_BeginDeferWindowPos(int count)
{
	auto *list = new std::vector<WINDOWPOS>;
	list->reserve(count);
	return reinterpret_cast<HDWP>(list);
}

HDWP WINAPI QS_DeferWindowPos(HDWP info, HWND wnd, HWND after, int x, int y, int cx, int cy, UINT flags)
{
	if(info)
		reinterpret_cast<std::vector<WINDOWPOS> *>(info)->push_back({wnd, after, x, y, cx, cy, flags});
	return info;
}

BOOL WINAPI QS_EndDeferWindowPos(HDWP info)
{
	const std::unique_ptr<std::vector<WINDOWPOS>> list(reinterpret_cast<std::vector<WINDOWPOS> *>(info));
	if(!list)
		return FALSE;
	for(const WINDOWPOS &pos : *list)
		QS_SetWindowPos(pos.hwnd, pos.hwndInsertAfter, pos.x, pos.y, pos.cx, pos.cy, pos.flags);
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// ShowWindow

namespace
{

// Развёрнутость дочернего окна (песня внутри рабочей области)
void ChildState(Win *win, int command)
{
	const HWND wnd = win->hwnd;
	const DWORD oldState = win->style & (WS_MAXIMIZE | WS_MINIMIZE);
	DWORD state = 0;
	if(command == SW_SHOWMAXIMIZED)
		state = WS_MAXIMIZE;
	else if(command == SW_SHOWMINIMIZED || command == SW_MINIMIZE || command == SW_SHOWMINNOACTIVE || command == SW_FORCEMINIMIZE)
		state = WS_MINIMIZE;
	if(state == oldState && !(state & WS_MAXIMIZE))
		return;
	if(!oldState)
		win->placement.rcNormalPosition = R(win->rect);
	win->style = (win->style & ~(WS_MAXIMIZE | WS_MINIMIZE)) | state;
	QRect rect = Q(win->placement.rcNormalPosition);
	if(state & WS_MAXIMIZE)
	{
		MINMAXINFO info{};
		RECT area = R(QRect(QPoint(), win->parent->client.size()));
		AddFrame(area, win->style, false, win->exStyle);
		info.ptMaxPosition = {area.left, area.top};
		info.ptMaxSize = {area.right - area.left, area.bottom - area.top};
		info.ptMinTrackSize = {Metric(SM_CXMINTRACK), Metric(SM_CYMINTRACK)};
		info.ptMaxTrackSize = {Metric(SM_CXMAXTRACK), Metric(SM_CYMAXTRACK)};
		Send(win, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&info));
		if(!W(wnd))
			return;
		rect = QRect(info.ptMaxPosition.x, info.ptMaxPosition.y, info.ptMaxSize.x, info.ptMaxSize.y);
	} else if(state & WS_MINIMIZE)
	{
		const QSize parent = win->parent->client.size();
		rect = QRect(0, parent.height() - Metric(SM_CYMINIMIZED), Metric(SM_CXMINIMIZED), Metric(SM_CYMINIMIZED));
	}
	QS_SetWindowPos(wnd, nullptr, rect.x(), rect.y(), rect.width(), rect.height(), SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | StateChanged);
	if(!W(wnd))
		return;
	const QSize client = win->ClientSize();
	Send(win, WM_SIZE, (state & WS_MAXIMIZE) ? SIZE_MAXIMIZED : (state & WS_MINIMIZE) ? SIZE_MINIMIZED : SIZE_RESTORED, Pack(QPoint(client.width(), client.height())));
}

void TopState(Win *win, int command)
{
	Qt::WindowStates state = win->outer->windowState();
	switch(command)
	{
	case SW_SHOWMAXIMIZED: state = (state & ~Qt::WindowMinimized) | Qt::WindowMaximized; break;
	case SW_SHOWMINIMIZED: case SW_MINIMIZE: case SW_SHOWMINNOACTIVE: case SW_FORCEMINIMIZE: state |= Qt::WindowMinimized; break;
	case SW_RESTORE: state = (state & Qt::WindowMinimized) ? (state & ~Qt::WindowMinimized) : (state & ~Qt::WindowMaximized); break;
	case SW_SHOWNORMAL: state &= ~(Qt::WindowMinimized | Qt::WindowMaximized); break;
	default: return;
	}
	if(state == win->outer->windowState())
		return;
	if(state & Qt::WindowMaximized)
	{
		win->outer->setMinimumSize(0, 0);
		win->outer->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
	}
	win->outer->setWindowState(state);
	if(win->Visible())
		TopResized(*win);
}

}  // namespace

BOOL WINAPI QS_ShowWindow(HWND wnd, int command)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::ShowWindow(wnd, command);
	const Depth depth;
	const BOOL was = win->Visible();
	if(command == SW_HIDE)
	{
		if(!was)
			return FALSE;
		Send(win, WM_SHOWWINDOW, FALSE, 0);
		if(W(wnd))
			QS_SetWindowPos(wnd, nullptr, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | (win->Child() ? SWP_NOACTIVATE : 0));
		return TRUE;
	}
	if(command == SW_SHOWDEFAULT)
		command = SW_SHOWNORMAL;
	const bool quiet = command == SW_SHOWNA || command == SW_SHOWNOACTIVATE || command == SW_SHOWMINNOACTIVE;
	const bool state = command != SW_SHOW && command != SW_SHOWNA && command != SW_SHOWNOACTIVATE;
	if(state && win->outer)
	{
		if(win->Child())
		{
			if((win->style & WS_CAPTION) == WS_CAPTION)
				ChildState(win, command);
		} else
		{
			TopState(win, command);
		}
		if(!W(wnd))
			return was;
	}
	if(!was)
	{
		Send(win, WM_SHOWWINDOW, TRUE, 0);
		if(!W(wnd))
			return was;
		QS_SetWindowPos(wnd, nullptr, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | ((quiet || win->Child()) ? SWP_NOACTIVATE : 0));
	} else if(!quiet && !win->Child())
	{
		Activate(win, false, true);
	}
	return was;
}

BOOL WINAPI QS_ShowOwnedPopups(HWND wnd, BOOL show)
{
	Win *win = W(wnd);
	if(!win)
		return ::ShowOwnedPopups(wnd, show);
	const auto tops = G().tops;
	for(Win *top : tops)
	{
		if(top->owner == win)
			QS_ShowWindow(top->hwnd, show ? SW_SHOWNOACTIVATE : SW_HIDE);
	}
	return TRUE;
}

BOOL WINAPI QS_GetWindowPlacement(HWND wnd, WINDOWPLACEMENT *placement)
{
	const Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::GetWindowPlacement(wnd, placement);
	placement->length = sizeof(*placement);
	placement->flags = 0;
	placement->ptMinPosition = placement->ptMaxPosition = {-1, -1};
	placement->showCmd = (win->style & WS_MINIMIZE) ? SW_SHOWMINIMIZED : (win->style & WS_MAXIMIZE) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
	if(win->Child())
	{
		placement->rcNormalPosition = (win->style & (WS_MAXIMIZE | WS_MINIMIZE)) ? win->placement.rcNormalPosition : R(win->rect);
		return TRUE;
	}
#ifndef _WIN32
	// Развёрнутое и свёрнутое окно помнит обычное место само
	const QRect normal = win->outer ? win->outer->normalGeometry() : QRect();
	if((win->style & (WS_MAXIMIZE | WS_MINIMIZE)) && normal.isValid())
		placement->rcNormalPosition = R(normal.marginsAdded(NativeFrame(*win)));
	else
		QS_GetWindowRect(wnd, &placement->rcNormalPosition);
#else
	if(HWND native = win->Native())
	{
		const UINT command = placement->showCmd;
		::GetWindowPlacement(native, placement);
		if(!win->Visible())
		{
			placement->showCmd = command;
			// Настоящее окно до первого показа ещё не знает своих места и размера
			if(RECT place{}; command == SW_SHOWNORMAL && QS_GetWindowRect(wnd, &place))
			{
				MONITORINFO info{sizeof(info)};
				place = SeenRect(place);
				if(!(win->exStyle & WS_EX_TOOLWINDOW) && ::GetMonitorInfoW(::MonitorFromRect(&place, MONITOR_DEFAULTTONEAREST), &info))
					::OffsetRect(&place, info.rcMonitor.left - info.rcWork.left, info.rcMonitor.top - info.rcWork.top);
				placement->rcNormalPosition = place;
			}
		}
		return TRUE;
	}
	placement->rcNormalPosition = R(win->rect);
#endif
	return TRUE;
}

BOOL WINAPI QS_SetWindowPlacement(HWND wnd, const WINDOWPLACEMENT *placement)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::SetWindowPlacement(wnd, placement);
	const RECT place = win->Child() ? placement->rcNormalPosition : RealRect(placement->rcNormalPosition);
	const QRect rect = Q(place);
	const RealContext context;
	if(win->Child())
	{
		if((win->style & (WS_MAXIMIZE | WS_MINIMIZE)) && placement->showCmd == SW_SHOWMAXIMIZED)
			win->placement.rcNormalPosition = placement->rcNormalPosition;
		else
			QS_SetWindowPos(wnd, nullptr, rect.x(), rect.y(), rect.width(), rect.height(), SWP_NOZORDER | SWP_NOACTIVATE);
	} else if(!(win->style & WS_MAXIMIZE))
	{
		// Координаты считаются от рабочей области экрана, а не от его угла
		MONITORINFO info{};
		info.cbSize = sizeof(info);
		::GetMonitorInfoW(::MonitorFromRect(&place, MONITOR_DEFAULTTOPRIMARY), &info);
		QRect target = rect;
		if(!(win->exStyle & WS_EX_TOOLWINDOW))
		{
			const QRect work = Q(info.rcWork);
			target.translate(work.topLeft() - Q(info.rcMonitor).topLeft());
			// Монитор могли отключить: окно, которого нигде не видно, возвращается на экран
			if(!target.adjusted(0, 0, 1, 1).intersects(work))
			{
				target.moveLeft(std::max(std::min(target.x(), work.x() + work.width() - target.width()), work.x()));
				target.moveTop(std::max(std::min(target.y(), work.y() + work.height() - target.height()), work.y()));
			}
		}
		QS_SetWindowPos(wnd, nullptr, target.x(), target.y(), target.width(), target.height(), SWP_NOZORDER | SWP_NOACTIVATE);
	}
	if(W(wnd))
		QS_ShowWindow(wnd, placement->showCmd);
	return TRUE;
}

BOOL WINAPI QS_LockWindowUpdate(HWND wnd)
{
	Shared &g = G();
	if(wnd && g.lockedUpdate)
		return FALSE;
	if(Win *old = W(std::exchange(g.lockedUpdate, wnd)); old && old->outer)
		old->outer->setUpdatesEnabled(true);
	if(Win *win = W(wnd); win && win->outer)
		win->outer->setUpdatesEnabled(false);
	return TRUE;
}

HMONITOR WINAPI QS_MonitorFromWindow(HWND wnd, DWORD flags)
{
	if(!IsFake(wnd))
		return ::MonitorFromWindow(wnd, flags);
	RECT rect{};
	Win *win = W(wnd);
	if(HWND native = win ? win->Top()->Native() : nullptr)
		return ::MonitorFromWindow(native, flags);
	QS_GetWindowRect(wnd, &rect);
	return ::MonitorFromRect(&rect, flags);
}

/////////////////////////////////////////////////////////////////////////////
// Scroll bars

namespace
{

// Полоса — либо часть окна, либо отдельный элемент
ScrollState *StateOf(Win *win, int bar)
{
	if(!win)
		return nullptr;
	if(bar == SB_CTL)
		return &win->scroll[(win->style & SBS_VERT) ? SB_VERT : SB_HORZ];
	return (bar == SB_HORZ || bar == SB_VERT) ? &win->scroll[bar] : nullptr;
}

void ShowBar(Win *win, int bar, bool show)
{
	const DWORD bit = bar == SB_VERT ? WS_VSCROLL : WS_HSCROLL;
	if(((win->style & bit) != 0) == show)
		return;
	win->style = show ? (win->style | bit) : (win->style & ~bit);
	QS_SetWindowPos(win->hwnd, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void RefreshBar(Win *win, int bar, const ScrollState &state)
{
	if(bar == SB_CTL)
	{
		if(win->control)
			win->control->Refresh();
	} else if(state.bar)
	{
		Repaint(state.bar, state.bar->rect());
	}
}

}  // namespace

int WINAPI QS_SetScrollInfo(HWND wnd, int bar, LPCSCROLLINFO info, BOOL redraw)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::SetScrollInfo(wnd, bar, info, redraw);
	ScrollState *state = StateOf(win, bar);
	if(!state)
		return 0;
	const ScrollState old = *state;
	if(info->fMask & SIF_RANGE)
	{
		state->low = info->nMin;
		state->high = std::max(info->nMin, info->nMax);
	}
	if(info->fMask & SIF_PAGE)
		state->page = info->nPage;
	state->page = std::min<UINT>(state->page, static_cast<UINT>(state->high - state->low + 1));
	if(info->fMask & SIF_POS)
		state->pos = info->nPos;
	state->pos = std::clamp(state->pos, state->low, std::max(state->low, state->Limit()));
	const int result = state->pos;
	if(info->fMask & (SIF_RANGE | SIF_PAGE | SIF_DISABLENOSCROLL))
	{
		const bool useful = state->low < state->Limit();
		if(useful)
		{
			state->enabled = true;
			if(bar != SB_CTL)
				ShowBar(win, bar, true);
		} else if(info->fMask & SIF_DISABLENOSCROLL)
		{
			state->enabled = false;
			if(bar != SB_CTL)
				ShowBar(win, bar, true);
		} else if(bar != SB_CTL)
		{
			ShowBar(win, bar, false);
		} else
		{
			state->enabled = false;
		}
	}
	if(!W(wnd))
		return result;
	if(old.low != state->low || old.high != state->high || old.page != state->page || old.pos != state->pos || old.enabled != state->enabled)
		RefreshBar(win, bar, *state);
	return result;
}

BOOL WINAPI QS_GetScrollInfo(HWND wnd, int bar, LPSCROLLINFO info)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::GetScrollInfo(wnd, bar, info);
	const ScrollState *state = StateOf(win, bar);
	if(!state)
		return FALSE;
	if(info->fMask & SIF_RANGE)
	{
		info->nMin = state->low;
		info->nMax = state->high;
	}
	if(info->fMask & SIF_PAGE)
		info->nPage = state->page;
	if(info->fMask & SIF_POS)
		info->nPos = state->pos;
	if(info->fMask & SIF_TRACKPOS)
		info->nTrackPos = state->tracking ? state->track : state->pos;
	return TRUE;
}

int WINAPI QS_SetScrollPos(HWND wnd, int bar, int pos, BOOL redraw)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::SetScrollPos(wnd, bar, pos, redraw);
	const ScrollState *state = StateOf(win, bar);
	if(!state)
		return 0;
	const int old = state->pos;
	SCROLLINFO info{sizeof(info), SIF_POS};
	info.nPos = pos;
	QS_SetScrollInfo(wnd, bar, &info, redraw);
	return old;
}

int WINAPI QS_GetScrollPos(HWND wnd, int bar)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::GetScrollPos(wnd, bar);
	const ScrollState *state = StateOf(win, bar);
	return state ? state->pos : 0;
}

BOOL WINAPI QS_SetScrollRange(HWND wnd, int bar, int minPos, int maxPos, BOOL redraw)
{
	if(!IsFake(wnd))
		return ::SetScrollRange(wnd, bar, minPos, maxPos, redraw);
	SCROLLINFO info{sizeof(info), SIF_RANGE};
	info.nMin = minPos;
	info.nMax = maxPos;
	QS_SetScrollInfo(wnd, bar, &info, redraw);
	return TRUE;
}

BOOL WINAPI QS_GetScrollRange(HWND wnd, int bar, LPINT minPos, LPINT maxPos)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::GetScrollRange(wnd, bar, minPos, maxPos);
	const ScrollState *state = StateOf(win, bar);
	*minPos = state ? state->low : 0;
	*maxPos = state ? state->high : 0;
	return TRUE;
}

BOOL WINAPI QS_ShowScrollBar(HWND wnd, int bar, BOOL show)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::ShowScrollBar(wnd, bar, show);
	if(bar == SB_CTL)
		return QS_ShowWindow(wnd, show ? SW_SHOW : SW_HIDE);
	if(bar == SB_HORZ || bar == SB_BOTH)
		ShowBar(win, SB_HORZ, show != FALSE);
	if((bar == SB_VERT || bar == SB_BOTH) && W(wnd))
		ShowBar(win, SB_VERT, show != FALSE);
	return TRUE;
}

BOOL WINAPI QS_EnableScrollBar(HWND wnd, UINT bar, UINT arrows)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::EnableScrollBar(wnd, bar, arrows);
	for(const int which : {SB_HORZ, SB_VERT})
	{
		if(bar != SB_BOTH && bar != SB_CTL && static_cast<int>(bar) != which)
			continue;
		win->scroll[which].enabled = arrows != ESB_DISABLE_BOTH;
		if(win->scroll[which].bar)
			Repaint(win->scroll[which].bar, win->scroll[which].bar->rect());
	}
	return TRUE;
}
