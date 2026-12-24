/*
 * widget.cpp
 * ----------
 * Purpose: From Qt events to window messages: input, painting, canvases for GDI.
 * Authors: OpenFMT
 */

#include "qs.h"
#include "theme.h"
#include "widgets.h"

#include <QtGui/QClipboard>
#include <QtGui/QDragEnterEvent>
#include <QtGui/QInputMethodEvent>
#include <QtGui/QKeyEvent>
#include <QtGui/QWheelEvent>

#include <algorithm>

namespace qs
{

NativeCall *currentCall = nullptr;

bool RunNative(Win &win, UINT message)
{
	for(NativeCall *call = currentCall; call; call = call->outer)
	{
		if(call->win == &win && call->msg.message == message && !call->used)
		{
			call->used = true;
			return call->base ? call->base(call->event) : false;
		}
	}
	return false;
}

/////////////////////////////////////////////////////////////////////////////
// Canvas

bool Canvas::Fit(QSize size)
{
	size = size.expandedTo(QSize(1, 1));
	if(m_dc && size == m_size)
		return true;
	// Запас, чтобы окно, которое тянут за край, не пересоздавало картинку на каждый пиксель
	const QSize have = m_image.size();
	if(m_dc && size.width() <= have.width() && size.height() <= have.height() && have.width() - size.width() < 512 && have.height() - size.height() < 512)
	{
		m_size = size;
		return true;
	}
	const QSize wanted = m_dc ? QSize((size.width() + 127) & ~127, (size.height() + 127) & ~127) : size;
	BITMAPINFO info{};
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = wanted.width();
	info.bmiHeader.biHeight = -wanted.height();
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	void *bits = nullptr;
	const HBITMAP bitmap = ::CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
	if(!bitmap)
		return m_dc != nullptr;
	if(!m_dc)
	{
		m_dc = ::CreateCompatibleDC(nullptr);
		m_old = ::SelectObject(m_dc, bitmap);
	} else
	{
		// Старое содержимое переезжает; контекст остаётся тем же, им может пользоваться программа
		const HDC from = ::CreateCompatibleDC(nullptr);
		::SelectObject(m_dc, bitmap);
		const HGDIOBJ old = ::SelectObject(from, m_bitmap);
		const int saved = ::SaveDC(m_dc);
		::SetViewportOrgEx(m_dc, 0, 0, nullptr);
		::SetWindowOrgEx(m_dc, 0, 0, nullptr);
		::SelectClipRgn(m_dc, nullptr);
		::BitBlt(m_dc, 0, 0, std::min(m_size.width(), wanted.width()), std::min(m_size.height(), wanted.height()), from, 0, 0, SRCCOPY);
		::RestoreDC(m_dc, saved);
		::SelectObject(from, old);
		::DeleteDC(from);
		::DeleteObject(m_bitmap);
	}
	m_bitmap = bitmap;
	m_image = QImage(static_cast<uchar *>(bits), wanted.width(), wanted.height(), wanted.width() * 4, QImage::Format_RGB32);
	m_size = size;
	::SetBoundsRect(m_dc, nullptr, DCB_ENABLE | DCB_RESET);
	return true;
}

HDC Canvas::Begin()
{
	if(!m_dc)
		return nullptr;
	m_saved.push_back(::SaveDC(m_dc));
	if(m_saved.size() > 1)
	{
		// Вложенный контекст начинает с чистого листа, как новый
		::SelectObject(m_dc, ::GetStockObject(SYSTEM_FONT));
		::SelectObject(m_dc, ::GetStockObject(BLACK_PEN));
		::SelectObject(m_dc, ::GetStockObject(WHITE_BRUSH));
		::SetTextColor(m_dc, 0);
		::SetBkColor(m_dc, RGB(255, 255, 255));
		::SetBkMode(m_dc, OPAQUE);
		::SetTextAlign(m_dc, 0);
		::SetROP2(m_dc, R2_COPYPEN);
		::SetStretchBltMode(m_dc, BLACKONWHITE);
		::SetPolyFillMode(m_dc, ALTERNATE);
		::SetMapMode(m_dc, MM_TEXT);
		::SetViewportOrgEx(m_dc, 0, 0, nullptr);
		::SetWindowOrgEx(m_dc, 0, 0, nullptr);
	}
	::SelectClipRgn(m_dc, nullptr);
	if(m_image.size() != m_size)
		::IntersectClipRect(m_dc, 0, 0, m_size.width(), m_size.height());
	return m_dc;
}

QRect Canvas::End()
{
	if(m_saved.empty())
		return {};
	::RestoreDC(m_dc, m_saved.back());
	m_saved.pop_back();
	::GdiFlush();
	RECT bounds{};
	const UINT flags = ::GetBoundsRect(m_dc, &bounds, DCB_RESET);
	return (flags & DCB_SET) == DCB_SET ? Q(bounds) : QRect();
}

void Canvas::Free()
{
	if(!m_dc)
		return;
	::SelectObject(m_dc, m_old);
	::DeleteDC(m_dc);
	m_image = QImage();
	::DeleteObject(m_bitmap);
	m_dc = nullptr;
	m_bitmap = nullptr;
	m_size = QSize();
	m_saved.clear();
}

ScratchDC::ScratchDC(QSize size)
{
	size = size.expandedTo(QSize(1, 1));
	BITMAPINFO info{};
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = size.width();
	info.bmiHeader.biHeight = -size.height();
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	void *bits = nullptr;
	m_bitmap = ::CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
	dc = ::CreateCompatibleDC(nullptr);
	m_old = ::SelectObject(dc, m_bitmap);
	image = QImage(static_cast<uchar *>(bits), size.width(), size.height(), size.width() * 4, QImage::Format_RGB32);
}

ScratchDC::~ScratchDC()
{
	image = QImage();
	::SelectObject(dc, m_old);
	::DeleteDC(dc);
	::DeleteObject(m_bitmap);
}

HDC MeasureDC()
{
	static ScratchDC *scratch = new ScratchDC(QSize(1, 1));
	return scratch->dc;
}

/////////////////////////////////////////////////////////////////////////////
// Widgets

Area::Area(Win &win, QWidget *parent) : QWidget(parent), m_wnd(win.hwnd)
{
	setMouseTracking(true);
	setFocusPolicy(Qt::NoFocus);
	setAttribute(Qt::WA_InputMethodEnabled);
	if(!win.control)
		setAttribute(Qt::WA_OpaquePaintEvent);
	else if(win.control->MouseTransparent())
		setAttribute(Qt::WA_TransparentForMouseEvents);
}

bool Area::event(QEvent *event)
{
	return HandleEvent(W(m_wnd), this, event, [this](QEvent *e) { return QWidget::event(e); });
}

Outer::Outer(Win &win, QWidget *parent, Qt::WindowFlags flags) : QWidget(parent, flags), m_wnd(win.hwnd)
{
	setMouseTracking(true);
	setFocusPolicy(Qt::NoFocus);
	if(win.control && win.control->MouseTransparent())
		setAttribute(Qt::WA_TransparentForMouseEvents);
}

bool Outer::event(QEvent *event)
{
	return HandleEvent(W(m_wnd), this, event, [this](QEvent *e) { return QWidget::event(e); });
}

void Outer::closeEvent(QCloseEvent *event)
{
	// Закрывать или нет, решает программа
	event->ignore();
	if(Win *win = W(m_wnd); win && !win->destroying)
	{
		MSG msg{m_wnd, WM_SYSCOMMAND, SC_CLOSE, 0};
		if(win->Enabled())
			QS_PostMessage(msg.hwnd, msg.message, msg.wParam, msg.lParam);
	}
}

QWidget *MakeOuter(Win &win, QWidget *parent, Qt::WindowFlags flags)
{
	auto *outer = new Outer(win, parent, flags);
	outer->setProperty("qsWin", static_cast<qulonglong>(reinterpret_cast<UINT_PTR>(win.hwnd)));
	if(!win.Child())
		outer->setAttribute(Qt::WA_OpaquePaintEvent);
	return outer;
}

QWidget *MakeArea(Win &win, QWidget *parent)
{
	QWidget *area = win.control ? win.control->MakeArea(parent) : nullptr;
	if(!area)
		area = new Area(win, parent);
	area->setProperty("qsWin", static_cast<qulonglong>(reinterpret_cast<UINT_PTR>(win.hwnd)));
	return area;
}

/////////////////////////////////////////////////////////////////////////////
// Painting

void Area::paintEvent(QPaintEvent *event)
{
	Win *win = W(m_wnd);
	if(!win || win->painting)
		return;
	const QRegion exposed = event->region();
	win->painting = true;
	const Depth depth;
	if(win->control)
	{
		// Элемент рисует Qt; если программа перехватила WM_PAINT, у него появится своё полотно
		QPainter p(this);
		win->painter = &p;
		win->update = {};
		Send(win, WM_PAINT);
		if(!W(m_wnd))
			return;
		win->painter = nullptr;
		if(win->canvas.Valid())
			p.drawImage(event->rect().topLeft(), win->canvas.Image(), event->rect());
		win->painting = false;
		return;
	}
	if(!win->update.isEmpty())
	{
		Send(win, WM_PAINT);
		if(!W(m_wnd))
			return;
		win->update = {};
	}
	QPainter p(this);
	if(win->canvas.Valid())
	{
		for(const QRect &rect : exposed)
			p.drawImage(rect.topLeft(), win->canvas.Image(), rect);
	} else
	{
		p.fillRect(event->rect(), SysColor(COLOR_BTNFACE));
	}
	win->painting = false;
}

void Outer::paintEvent(QPaintEvent *event)
{
	Win *win = W(m_wnd);
	if(!win || win->painting)
		return;
	const Depth depth;
	QPainter p(this);
	if(!win->Child())
	{
		// Рамку окна верхнего уровня рисует система, здесь — только полоса под меню
		p.fillRect(event->rect(), SysColor(COLOR_BTNFACE));
		return;
	}
	win->painting = true;
	win->painter = &p;
	Send(win, WM_NCPAINT, 1, 0);
	if(!W(m_wnd))
		return;
	win->painter = nullptr;
	if(win->frameCanvas.Valid())
	{
		QRegion frame(rect());
		frame -= win->client;
		for(const QRect &part : frame & event->region())
			p.drawImage(part.topLeft(), win->frameCanvas.Image(), part);
	}
	win->painting = false;
}

void Invalidate(Win &win, const QRegion &region, bool erase)
{
	if(!win.area)
		return;
	const QRegion part = region & QRect(QPoint(), win.client.size());
	if(part.isEmpty() || !win.redraw)
		return;
	win.update += part;
	if(erase)
		win.erase = true;
	win.area->update(part);
}

void InvalidateAll(Win &win, bool erase, bool deep)
{
	Invalidate(win, QRect(QPoint(), win.client.size()), erase);
	if(win.outer && win.outer != win.area)
		win.outer->update();
	if(!deep)
		return;
	for(Win *child : win.children)
	{
		if(child->Visible())
			InvalidateAll(*child, erase, true);
	}
}

void RefreshFrame(Win &win)
{
	if(win.outer && win.outer != win.area)
		win.outer->update();
	for(const ScrollState &state : win.scroll)
	{
		if(state.bar)
			state.bar->update();
	}
}

namespace
{

// Выданные контексты: чьи они и как их возвращать
struct Lent
{
	HWND wnd;
	HDC dc;
	bool frame, paint, measure;
	int saved;
};
std::vector<Lent> lent;

}  // namespace

}  // namespace qs

using namespace qs;

HDC WINAPI QS_GetDC(HWND wnd)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? nullptr : ::GetDC(wnd);
	if(win->control && !win->canvas.Valid())
	{
		// На элементах, которые рисует Qt, программа только измеряет текст
		const HDC dc = MeasureDC();
		lent.push_back({wnd, dc, false, false, true, ::SaveDC(dc)});
		return dc;
	}
	win->canvas.Fit(win->client.size());
	const HDC dc = win->canvas.Begin();
	lent.push_back({wnd, dc, false, false, false, 0});
	return dc;
}

HDC WINAPI QS_GetWindowDC(HWND wnd)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? nullptr : ::GetWindowDC(wnd);
	const bool fresh = !win->frameCanvas.Valid();
	win->frameCanvas.Fit(win->Child() ? win->rect.size() : win->outer->size());
	if(fresh)
	{
		QImage image = win->frameCanvas.Image();
		QPainter p(&image);
		PaintFrame(*win, p);
	}
	const HDC dc = win->frameCanvas.Begin();
	lent.push_back({wnd, dc, true, false, false, 0});
	return dc;
}

int WINAPI QS_ReleaseDC(HWND wnd, HDC dc)
{
	for(size_t i = lent.size(); i-- > 0;)
	{
		const Lent entry = lent[i];
		if(entry.dc != dc || entry.paint)
			continue;
		lent.erase(lent.begin() + i);
		if(entry.measure)
		{
			::RestoreDC(dc, entry.saved);
			return 1;
		}
		Win *win = W(entry.wnd);
		if(!win)
			return 1;
		const QRect drawn = (entry.frame ? win->frameCanvas : win->canvas).End();
		QWidget *widget = entry.frame ? win->outer : win->area;
		if(!drawn.isEmpty() && widget && !win->painting)
			widget->update(drawn);
		return 1;
	}
	return IsFake(wnd) ? 0 : ::ReleaseDC(wnd, dc);
}

HWND WINAPI QS_WindowFromDC(HDC dc)
{
	for(size_t i = lent.size(); i-- > 0;)
	{
		if(lent[i].dc == dc)
			return lent[i].wnd;
	}
	return ::WindowFromDC(dc);
}

HDC WINAPI QS_BeginPaint(HWND wnd, LPPAINTSTRUCT paint)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? nullptr : ::BeginPaint(wnd, paint);
	*paint = {};
	QRegion region = std::exchange(win->update, {});
	const bool erase = std::exchange(win->erase, false);
	const QRect all(QPoint(), win->client.size());
	if(win->control)
		region = all;  // элемент, который программа рисует сама
	win->canvas.Fit(win->client.size());
	paint->hdc = win->canvas.Begin();
	lent.push_back({wnd, paint->hdc, false, true, false, 0});
	if(region != QRegion(all))
	{
		const HRGN clip = MakeRgn(region);
		::SelectClipRgn(paint->hdc, clip);
		::DeleteObject(clip);
	}
	paint->rcPaint = R(region.boundingRect());
	if(region.isEmpty())
		paint->rcPaint = {};
	if(erase || win->control)
	{
		win->erasing = true;
		paint->fErase = !Send(win, WM_ERASEBKGND, reinterpret_cast<WPARAM>(paint->hdc), 0);
		win->erasing = false;
	}
	return paint->hdc;
}

BOOL WINAPI QS_EndPaint(HWND wnd, const PAINTSTRUCT *paint)
{
	if(!IsFake(wnd))
		return ::EndPaint(wnd, paint);
	for(size_t i = lent.size(); i-- > 0;)
	{
		if(lent[i].dc != paint->hdc || !lent[i].paint)
			continue;
		lent.erase(lent.begin() + i);
		if(Win *win = W(wnd))
		{
			const QRect drawn = win->canvas.End();
			if(!win->painting && win->area && !drawn.isEmpty())
				win->area->update(drawn);
		}
		return TRUE;
	}
	return TRUE;
}

BOOL WINAPI QS_InvalidateRect(HWND wnd, const RECT *rect, BOOL erase)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::InvalidateRect(wnd, rect, erase);
	Invalidate(*win, rect ? Q(*rect) : QRect(QPoint(), win->client.size()), erase != FALSE);
	return TRUE;
}

BOOL WINAPI QS_InvalidateRgn(HWND wnd, HRGN region, BOOL erase)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::InvalidateRgn(wnd, region, erase);
	Invalidate(*win, region ? RegionOf(region) : QRegion(QRect(QPoint(), win->client.size())), erase != FALSE);
	return TRUE;
}

BOOL WINAPI QS_ValidateRect(HWND wnd, const RECT *rect)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::ValidateRect(wnd, rect);
	if(rect)
		win->update -= Q(*rect);
	else
		win->update = {};
	if(win->update.isEmpty())
		win->erase = false;
	return TRUE;
}

BOOL WINAPI QS_UpdateWindow(HWND wnd)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::UpdateWindow(wnd);
	if(!win->update.isEmpty() && win->area && !win->painting && win->Shown() && win->area->isVisible())
	{
		const Depth depth;
		win->area->repaint(win->update);
	}
	return TRUE;
}

BOOL WINAPI QS_RedrawWindow(HWND wnd, const RECT *rect, HRGN region, UINT flags)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::RedrawWindow(wnd, rect, region, flags);
	const QRegion part = region ? RegionOf(region) : QRegion(rect ? Q(*rect) : QRect(QPoint(), win->client.size()));
	const std::function<void(Win &, const QRegion &)> mark = [&](Win &target, const QRegion &area)
	{
		if(flags & RDW_INVALIDATE)
		{
			Invalidate(target, area, (flags & RDW_ERASE) != 0);
			if((flags & RDW_FRAME) || !(flags & RDW_NOFRAME))
				RefreshFrame(target);
		} else if(flags & RDW_VALIDATE)
		{
			target.update -= area;
		}
		if((flags & RDW_NOCHILDREN) || (!(flags & RDW_ALLCHILDREN) && (target.style & WS_CLIPCHILDREN)))
			return;
		for(Win *child : target.children)
		{
			if(child->Visible() && area.intersects(child->rect))
				mark(*child, area.translated(-child->rect.topLeft() - child->client.topLeft()));
		}
	};
	mark(*win, part);
	if(flags & (RDW_UPDATENOW | RDW_ERASENOW))
	{
		const std::function<void(HWND)> flush = [&](HWND target)
		{
			QS_UpdateWindow(target);
			const Win *current = W(target);
			if(!current || (flags & RDW_NOCHILDREN))
				return;
			std::vector<HWND> children;
			for(const Win *child : current->children)
				children.push_back(child->hwnd);
			for(const HWND child : children)
				flush(child);
		};
		flush(wnd);
	}
	return TRUE;
}

BOOL WINAPI QS_GetUpdateRect(HWND wnd, LPRECT rect, BOOL erase)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::GetUpdateRect(wnd, rect, erase);
	if(rect)
		*rect = win->update.isEmpty() ? RECT{} : R(win->update.boundingRect());
	return !win->update.isEmpty();
}

int WINAPI QS_GetUpdateRgn(HWND wnd, HRGN region, BOOL erase)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? ERROR : ::GetUpdateRgn(wnd, region, erase);
	const HRGN source = MakeRgn(win->update);
	const int result = ::CombineRgn(region, source, nullptr, RGN_COPY);
	::DeleteObject(source);
	return result;
}

int WINAPI QS_ScrollWindowEx(HWND wnd, int dx, int dy, const RECT *rect, const RECT *clip, HRGN updateRegion, LPRECT updateRect, UINT flags)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? ERROR : ::ScrollWindowEx(wnd, dx, dy, rect, clip, updateRegion, updateRect, flags);
	const QRect all(QPoint(), win->client.size());
	const QRect bounds = clip ? (Q(*clip) & all) : (rect ? (Q(*rect) & all) : all);
	const QRect source = (rect ? Q(*rect) : all) & bounds;
	const QRect target = source.translated(dx, dy) & bounds;
	const QRegion exposed = QRegion(source) - target;
	if(win->canvas.Valid() && !target.isEmpty())
	{
		const HDC dc = win->canvas.Begin();
		::BitBlt(dc, target.x(), target.y(), target.width(), target.height(), dc, target.x() - dx, target.y() - dy, SRCCOPY);
		win->canvas.End();
	}
	// Ещё не нарисованное едет вместе с картинкой
	if(const QRegion waiting = win->update & source; !waiting.isEmpty())
	{
		win->update -= source;
		win->update += waiting.translated(dx, dy) & bounds;
	}
	if(win->area)
		win->area->update(bounds);
	if(flags & SW_SCROLLCHILDREN)
	{
		const std::vector<Win *> children = win->children;
		for(Win *child : children)
		{
			if(!rect || child->rect.intersects(Q(*rect)))
				QS_SetWindowPos(child->hwnd, nullptr, child->rect.x() + dx, child->rect.y() + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
		}
	}
	if(!W(wnd))
		return NULLREGION;
	if(flags & SW_INVALIDATE)
		Invalidate(*win, win->canvas.Valid() ? exposed : QRegion(bounds), (flags & SW_ERASE) != 0);
	if(updateRect)
		*updateRect = exposed.isEmpty() ? RECT{} : R(exposed.boundingRect());
	if(updateRegion)
	{
		const HRGN region = MakeRgn(exposed);
		::CombineRgn(updateRegion, region, nullptr, RGN_COPY);
		::DeleteObject(region);
	}
	return exposed.isEmpty() ? NULLREGION : (exposed.rectCount() == 1 ? SIMPLEREGION : COMPLEXREGION);
}

BOOL WINAPI QS_ScrollWindow(HWND wnd, int dx, int dy, const RECT *rect, const RECT *clip)
{
	return QS_ScrollWindowEx(wnd, dx, dy, rect, clip, nullptr, nullptr, SW_ERASE | SW_INVALIDATE | (rect ? 0 : SW_SCROLLCHILDREN)) != ERROR;
}

namespace qs
{

/////////////////////////////////////////////////////////////////////////////
// Input

namespace
{

WPARAM MouseKeys(Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers)
{
	WPARAM keys = 0;
	if(buttons & Qt::LeftButton) keys |= MK_LBUTTON;
	if(buttons & Qt::RightButton) keys |= MK_RBUTTON;
	if(buttons & Qt::MiddleButton) keys |= MK_MBUTTON;
	if(buttons & Qt::BackButton) keys |= MK_XBUTTON1;
	if(buttons & Qt::ForwardButton) keys |= MK_XBUTTON2;
	if(modifiers & Qt::ShiftModifier) keys |= MK_SHIFT;
	if(modifiers & Qt::ControlModifier) keys |= MK_CONTROL;
	return keys;
}

UINT ButtonMessage(Qt::MouseButton button, QEvent::Type type)
{
	const int step = type == QEvent::MouseButtonPress ? 0 : (type == QEvent::MouseButtonRelease ? 1 : 2);
	switch(button)
	{
	case Qt::LeftButton: return WM_LBUTTONDOWN + step;
	case Qt::RightButton: return WM_RBUTTONDOWN + step;
	case Qt::MiddleButton: return WM_MBUTTONDOWN + step;
	default: return WM_XBUTTONDOWN + step;
	}
}

void TrackMouse(Win *now)
{
	Shared &g = G();
	if(g.mouse == now)
		return;
	Win *old = std::exchange(g.mouse, now);
	if(old && old->trackLeave)
	{
		old->trackLeave = false;
		QS_PostMessage(old->hwnd, WM_MOUSELEAVE, 0, 0);
	}
}

bool MouseEvent(Win *win, QWidget *widget, QMouseEvent *event, const std::function<bool(QEvent *)> &base)
{
	Shared &g = G();
	const Depth depth;
	const QEvent::Type type = event->type();
	const bool press = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick;
	const QPoint screen = event->globalPosition().toPoint();
	Win *target = win;
	int hit = HTCLIENT;
	if(g.capture)
	{
		target = g.capture;
	} else
	{
		Win *top = win->Top();
		if(!top->Enabled())
		{
			// Окно закрыто диалогом: щелчок поднимает его
			if(press)
				Send(target, WM_SETCURSOR, reinterpret_cast<WPARAM>(target->hwnd), MAKELPARAM(static_cast<WORD>(HTERROR), ButtonMessage(event->button(), QEvent::MouseButtonPress)));
			return true;
		}
		if(widget != win->area && widget != win->outer && !win->area->isAncestorOf(widget))
			return false;
		// Щелчок по недоступному элементу достаётся его родителю
		for(Win *up = win; up; up = up->Child() ? up->parent : nullptr)
		{
			if(!up->Enabled())
				target = up->Child() ? up->parent : nullptr;
		}
		if(!target)
			return true;
		for(;;)
		{
			const HWND wnd = target->hwnd;
			hit = static_cast<int>(Send(target, WM_NCHITTEST, 0, Pack(screen)));
			if(!W(wnd))
				return true;
			if(hit != HTTRANSPARENT || !target->Child())
				break;
			target = target->parent;
		}
		TrackMouse(target);
	}
	const HWND wnd = target->hwnd;
	if(press && !g.capture)
	{
		// Родители узнают о щелчке раньше самого окна
		if(target->Child())
		{
			for(Win *child = target, *up = target->parent; up; child = up, up = up->Child() ? up->parent : nullptr)
			{
				if(child->exStyle & WS_EX_NOPARENTNOTIFY)
					break;
				Send(up, WM_PARENTNOTIFY, ButtonMessage(event->button(), QEvent::MouseButtonPress), Pack(screen - up->Origin()));
				if(!W(wnd))
					return true;
			}
		}
		Win *top = target->Top();
		const LRESULT activate = Send(target, WM_MOUSEACTIVATE, reinterpret_cast<WPARAM>(top->hwnd), MAKELPARAM(hit, ButtonMessage(event->button(), QEvent::MouseButtonPress)));
		if(!W(wnd))
			return true;
		if(activate != MA_NOACTIVATE && activate != MA_NOACTIVATEANDEAT && g.active != target->Top())
			Activate(target->Top(), true, false);
		if(!W(wnd) || activate == MA_ACTIVATEANDEAT || activate == MA_NOACTIVATEANDEAT)
			return true;
	}
	UINT message = type == QEvent::MouseMove ? WM_MOUSEMOVE : ButtonMessage(event->button(), type);
	if(type == QEvent::MouseButtonDblClick && !(target->cls->style & CS_DBLCLKS))
		message = ButtonMessage(event->button(), QEvent::MouseButtonPress);
	if(!g.capture && (type == QEvent::MouseMove || press))
	{
		g.cursorTarget = widget;
		Send(target, WM_SETCURSOR, reinterpret_cast<WPARAM>(target->hwnd), MAKELPARAM(hit, message));
		if(!W(wnd))
			return true;
	}
	MSG msg{};
	msg.hwnd = wnd;
	msg.time = static_cast<DWORD>(event->timestamp());
	msg.pt = {screen.x(), screen.y()};
	if(hit == HTCLIENT || g.capture)
	{
		msg.message = message;
		msg.wParam = MouseKeys(event->buttons(), event->modifiers());
		if(event->button() == Qt::BackButton || event->button() == Qt::ForwardButton)
			msg.wParam |= MAKEWPARAM(0, event->button() == Qt::BackButton ? XBUTTON1 : XBUTTON2);
		msg.lParam = Pack(screen - target->Origin());
	} else
	{
		msg.message = message - WM_MOUSEMOVE + WM_NCMOUSEMOVE;
		if(message >= WM_XBUTTONDOWN && message <= WM_XBUTTONDBLCLK)
			msg.message = message - WM_XBUTTONDOWN + WM_NCXBUTTONDOWN;
		msg.wParam = hit;
		msg.lParam = Pack(screen);
	}
	NativeCall call{target, event, target == win ? base : std::function<bool(QEvent *)>(), msg};
	call.outer = currentCall;
	currentCall = &call;
	Deliver(msg);
	currentCall = call.outer;
	return true;
}

bool WheelEvent(Win *win, QWheelEvent *event, const std::function<bool(QEvent *)> &base)
{
	Win *target = G().capture ? G().capture : win;
	if(!target->Top()->Enabled())
		return true;
	while(target && !target->Enabled())
		target = target->Child() ? target->parent : nullptr;
	if(!target)
		return true;
	const Depth depth;
	const QPoint screen = event->globalPosition().toPoint(), delta = event->angleDelta();
	for(const bool horizontal : {false, true})
	{
		const int amount = horizontal ? -delta.x() : delta.y();
		if(!amount || !W(target->hwnd))
			continue;
		MSG msg{};
		msg.hwnd = target->hwnd;
		msg.message = horizontal ? WM_MOUSEHWHEEL : WM_MOUSEWHEEL;
		// С Alt Qt считает прокрутку горизонтальной, Windows — нет
		if(horizontal && (event->modifiers() & Qt::AltModifier) && !delta.y())
			msg.message = WM_MOUSEWHEEL;
		msg.wParam = MAKEWPARAM(MouseKeys(event->buttons(), event->modifiers()), msg.message == WM_MOUSEWHEEL && horizontal ? -amount : amount);
		msg.lParam = Pack(screen);
		msg.pt = {screen.x(), screen.y()};
		NativeCall call{target, event, target == win ? base : std::function<bool(QEvent *)>(), msg};
		call.outer = currentCall;
		currentCall = &call;
		Deliver(msg);
		currentCall = call.outer;
	}
	event->accept();
	return true;
}

bool KeyEvent(Win *win, QKeyEvent *event, const std::function<bool(QEvent *)> &base)
{
	Shared &g = G();
	Win *target = g.focus ? g.focus : win->Top();
	if(!target->Top()->Enabled())
		return true;
	const Depth depth;
	const bool press = event->type() == QEvent::KeyPress;
	UINT key = event->nativeVirtualKey();
	if(key == 0)
	{
		// Событие без кода Windows (ввод собранного символа)
		if(press)
		{
			for(const QChar c : event->text())
				QS_PostMessage(target->hwnd, WM_CHAR, c.unicode(), 1);
		}
		return true;
	}
	const UINT scan = event->nativeScanCode();
	const bool alt = (event->modifiers() & Qt::AltModifier) || key == VK_MENU, ctrl = (event->modifiers() & Qt::ControlModifier) != 0;
	const bool system = (alt && !ctrl) || key == VK_F10;
	MSG msg{};
	msg.hwnd = target->hwnd;
	msg.message = press ? (system ? WM_SYSKEYDOWN : WM_KEYDOWN) : (system ? WM_SYSKEYUP : WM_KEYUP);
	msg.wParam = key;
	DWORD flags = 1 | ((scan & 0xFF) << 16) | ((scan & 0x100) ? KF_EXTENDED << 16 : 0);
	if(system && alt)
		flags |= KF_ALTDOWN << 16;
	if(!press)
		flags |= static_cast<DWORD>(KF_UP | KF_REPEAT) << 16;
	else if(event->isAutoRepeat())
		flags |= KF_REPEAT << 16;
	msg.lParam = static_cast<LPARAM>(flags);
	msg.time = static_cast<DWORD>(event->timestamp());
	::GetCursorPos(&msg.pt);
	NativeCall call{target, event, target == win ? base : std::function<bool(QEvent *)>(), msg};
	call.outer = currentCall;
	currentCall = &call;
	Deliver(msg);
	currentCall = call.outer;
	event->accept();
	return true;
}

/////////////////////////////////////////////////////////////////////////////
// Files dragged into a window

class DroppedData : public IDataObject
{
public:
	explicit DroppedData(const QMimeData *data)
	{
		QStringList files;
		for(const QUrl &url : data->urls())
		{
			if(url.isLocalFile())
				files.push_back(QDir::toNativeSeparators(url.toLocalFile()));
		}
		if(files.isEmpty())
			return;
		size_t length = 1;
		for(const QString &file : files)
			length += file.size() + 1;
		m_memory = ::GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + length * sizeof(wchar_t));
		auto *drop = static_cast<DROPFILES *>(::GlobalLock(m_memory));
		drop->pFiles = sizeof(DROPFILES);
		drop->fWide = TRUE;
		auto *text = reinterpret_cast<wchar_t *>(drop + 1);
		for(const QString &file : files)
			text += file.toWCharArray(text) + 1;
		::GlobalUnlock(m_memory);
	}
	HGLOBAL Copy(QPoint point) const
	{
		if(!m_memory)
			return nullptr;
		const SIZE_T size = ::GlobalSize(m_memory);
		const HGLOBAL copy = ::GlobalAlloc(GMEM_MOVEABLE, size);
		void *to = ::GlobalLock(copy);
		memcpy(to, ::GlobalLock(m_memory), size);
		static_cast<DROPFILES *>(to)->pt = {point.x(), point.y()};
		::GlobalUnlock(m_memory);
		::GlobalUnlock(copy);
		return copy;
	}
	bool HasFiles() const { return m_memory != nullptr; }

	STDMETHOD(QueryInterface)(REFIID id, void **object) override
	{
		if(id != IID_IUnknown && id != IID_IDataObject)
			return *object = nullptr, E_NOINTERFACE;
		*object = this;
		AddRef();
		return S_OK;
	}
	STDMETHOD_(ULONG, AddRef)() override { return ++m_count; }
	STDMETHOD_(ULONG, Release)() override
	{
		const ULONG count = --m_count;
		if(!count)
			delete this;
		return count;
	}
	STDMETHOD(GetData)(FORMATETC *format, STGMEDIUM *medium) override
	{
		if(QueryGetData(format) != S_OK)
			return DV_E_FORMATETC;
		*medium = {};
		medium->tymed = TYMED_HGLOBAL;
		medium->hGlobal = Copy({});
		return S_OK;
	}
	STDMETHOD(GetDataHere)(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
	STDMETHOD(QueryGetData)(FORMATETC *format) override { return (m_memory && format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL)) ? S_OK : DV_E_FORMATETC; }
	STDMETHOD(GetCanonicalFormatEtc)(FORMATETC *, FORMATETC *out) override { return out->ptd = nullptr, E_NOTIMPL; }
	STDMETHOD(SetData)(FORMATETC *, STGMEDIUM *, BOOL) override { return E_NOTIMPL; }
	STDMETHOD(EnumFormatEtc)(DWORD direction, IEnumFORMATETC **list) override
	{
		if(direction != DATADIR_GET)
			return E_NOTIMPL;
		FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
		return ::SHCreateStdEnumFmtEtc(m_memory ? 1 : 0, &format, list);
	}
	STDMETHOD(DAdvise)(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override { return OLE_E_ADVISENOTSUPPORTED; }
	STDMETHOD(DUnadvise)(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
	STDMETHOD(EnumDAdvise)(IEnumSTATDATA **) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
	virtual ~DroppedData()
	{
		if(m_memory)
			::GlobalFree(m_memory);
	}
	HGLOBAL m_memory = nullptr;
	std::atomic<ULONG> m_count{1};
};

struct DragState
{
	DroppedData *data = nullptr;
	HWND over = nullptr;
} dragging;

void EndDrag()
{
	if(dragging.data)
		std::exchange(dragging.data, nullptr)->Release();
	dragging.over = nullptr;
}

bool DragEvent(Win *win, QEvent *event)
{
	const Depth depth;
	if(event->type() == QEvent::DragLeave)
	{
		if(Win *over = W(dragging.over); over && over->dropTarget)
			over->dropTarget->DragLeave();
		EndDrag();
		return true;
	}
	auto *drop = static_cast<QDropEvent *>(event);
	if(event->type() == QEvent::DragEnter)
	{
		EndDrag();
		dragging.data = new DroppedData(drop->mimeData());
	}
	if(!dragging.data)
		dragging.data = new DroppedData(drop->mimeData());
	const QPoint screen = static_cast<QWidget *>(win->Top()->outer)->mapToGlobal(QPoint()) + (win->Top()->outer->mapFromGlobal(QCursor::pos()));
	const POINTL point{screen.x(), screen.y()};
	// Ближайшее вверх окно, которое принимает перетаскиваемое
	Win *under = HitTest(win->Top(), screen, false);
	Win *target = under ? under : win;
	while(target && !target->dropTarget && !target->acceptFiles)
		target = target->Child() ? target->parent : target->owner;
	const HWND wnd = target ? target->hwnd : nullptr;
	if(dragging.over != wnd)
	{
		if(Win *old = W(dragging.over); old && old->dropTarget)
			old->dropTarget->DragLeave();
		dragging.over = wnd;
		if(target && target->dropTarget && event->type() != QEvent::Drop)
		{
			DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
			target->dropTarget->DragEnter(dragging.data, MK_LBUTTON, point, &effect);
		}
	}
	const DWORD keys = static_cast<DWORD>(MouseKeys(drop->buttons(), drop->modifiers()));
	DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
	if(!target || !W(wnd))
	{
		event->ignore();
		return true;
	}
	if(event->type() == QEvent::Drop)
	{
		if(target->dropTarget)
		{
			target->dropTarget->Drop(dragging.data, keys, point, &effect);
		} else if(dragging.data->HasFiles())
		{
			// Место, где отпустили, программа читает из этого же блока памяти
			QS_PostMessage(wnd, WM_DROPFILES, reinterpret_cast<WPARAM>(dragging.data->Copy(screen - target->Origin())), 0);
		}
		drop->acceptProposedAction();
		EndDrag();
		return true;
	}
	if(target->dropTarget)
		target->dropTarget->DragOver(keys, point, &effect);
	else
		effect = dragging.data->HasFiles() ? DROPEFFECT_COPY : DROPEFFECT_NONE;
	if(effect == DROPEFFECT_NONE)
	{
		// Вид курсора меняется, но события продолжают приходить
		drop->setDropAction(Qt::IgnoreAction);
		drop->ignore();
		if(event->type() == QEvent::DragEnter)
			drop->accept();
	} else
	{
		drop->setDropAction((effect & DROPEFFECT_COPY) ? Qt::CopyAction : (effect & DROPEFFECT_MOVE) ? Qt::MoveAction : Qt::LinkAction);
		drop->accept();
	}
	return true;
}

}  // namespace

bool HandleEvent(Win *win, QWidget *widget, QEvent *event, const std::function<bool(QEvent *)> &base)
{
	if(!win || !win->alive)
		return base(event);
	Shared &g = G();
	switch(event->type())
	{
	case QEvent::MouseButtonPress: case QEvent::MouseButtonRelease: case QEvent::MouseButtonDblClick:
		g.inputSeen = true;
		event->accept();
		return MouseEvent(win, widget, static_cast<QMouseEvent *>(event), base);
	case QEvent::MouseMove:
		g.inputSeen = true;
		event->accept();
		return MouseEvent(win, widget, static_cast<QMouseEvent *>(event), base);
	case QEvent::Wheel:
		g.inputSeen = true;
		return WheelEvent(win, static_cast<QWheelEvent *>(event), base);
	case QEvent::KeyPress: case QEvent::KeyRelease:
		g.inputSeen = true;
		return KeyEvent(win, static_cast<QKeyEvent *>(event), base);
	case QEvent::ShortcutOverride:
		event->accept();
		return true;
	case QEvent::InputMethod:
	{
		const auto *input = static_cast<QInputMethodEvent *>(event);
		if(win->control && base(event))
			return true;
		Win *target = g.focus ? g.focus : win;
		for(const QChar c : input->commitString())
			QS_PostMessage(target->hwnd, WM_CHAR, c.unicode(), 1);
		event->accept();
		return true;
	}
	case QEvent::Leave:
		if(g.mouse == win && !g.capture)
			TrackMouse(nullptr);
		if(g.cursorTarget == widget)
			g.cursorTarget = nullptr;
		return base(event);
	case QEvent::ContextMenu: case QEvent::ToolTip: case QEvent::StatusTip: case QEvent::WhatsThis:
		event->accept();
		return true;
	case QEvent::DragEnter: case QEvent::DragMove: case QEvent::DragLeave: case QEvent::Drop:
		return DragEvent(win, event);
	case QEvent::Resize: case QEvent::Move: case QEvent::WindowStateChange:
	{
		const bool result = base(event);
		if(widget == win->outer && !win->Child())
		{
			TopResized(*win);
			g.inputSeen = true;
		}
		return result;
	}
	case QEvent::UngrabMouse:
		if(g.capture == win && !(QGuiApplication::mouseButtons()))
			DropCapture(nullptr);
		return base(event);
	default:
		return base(event);
	}
}

}  // namespace qs

/////////////////////////////////////////////////////////////////////////////
// Mouse helpers

BOOL WINAPI QS_TrackMouseEvent(LPTRACKMOUSEEVENT track)
{
	Win *win = W(track->hwndTrack);
	if(!win)
		return IsFake(track->hwndTrack) ? FALSE : ::TrackMouseEvent(track);
	if(track->dwFlags & TME_LEAVE)
		win->trackLeave = !(track->dwFlags & TME_CANCEL);
	if((track->dwFlags & TME_HOVER) && !(track->dwFlags & TME_CANCEL))
	{
		const HWND wnd = win->hwnd;
		const QPoint start = QCursor::pos();
		const DWORD time = (track->dwHoverTime == HOVER_DEFAULT || !track->dwHoverTime) ? 400 : track->dwHoverTime;
		QTimer::singleShot(static_cast<int>(time), G().pump, [wnd, start]
		{
			Win *target = W(wnd);
			if(target && G().mouse == target && (QCursor::pos() - start).manhattanLength() <= 4)
				QS_PostMessage(wnd, WM_MOUSEHOVER, 0, Pack(QCursor::pos() - target->Origin()));
		});
	}
	return TRUE;
}

HCURSOR WINAPI QS_SetCursor(HCURSOR cursor)
{
	static HCURSOR current = nullptr;
	const HCURSOR previous = current;
	current = cursor;
	if(::GetCurrentThreadId() != G().thread)
		return ::SetCursor(cursor);
	if(QWidget *widget = G().cursorTarget)
	{
		const QCursor wanted = CursorOf(cursor);
		if(!widget->testAttribute(Qt::WA_SetCursor) || widget->cursor() != wanted)
			widget->setCursor(wanted);
	}
	::SetCursor(cursor);
	return previous;
}

HRESULT WINAPI QS_RegisterDragDrop(HWND wnd, LPDROPTARGET target)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? DRAGDROP_E_INVALIDHWND : ::RegisterDragDrop(wnd, target);
	if(win->dropTarget)
		return DRAGDROP_E_ALREADYREGISTERED;
	target->AddRef();
	win->dropTarget = target;
	if(win->Top()->outer)
		win->Top()->outer->setAcceptDrops(true);
	if(win->area)
		win->area->setAcceptDrops(true);
	return S_OK;
}

HRESULT WINAPI QS_RevokeDragDrop(HWND wnd)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? DRAGDROP_E_INVALIDHWND : ::RevokeDragDrop(wnd);
	if(!win->dropTarget)
		return DRAGDROP_E_NOTREGISTERED;
	std::exchange(win->dropTarget, nullptr)->Release();
	return S_OK;
}

void WINAPI QS_DragAcceptFiles(HWND wnd, BOOL accept)
{
	Win *win = W(wnd);
	if(!win)
	{
		if(!IsFake(wnd))
			::DragAcceptFiles(wnd, accept);
		return;
	}
	win->acceptFiles = accept != FALSE;
	if(win->Top()->outer)
		win->Top()->outer->setAcceptDrops(true);
}
