/*
 * ctl_bars.cpp
 * ------------
 * Purpose: Scroll bars, tool bars, status bars, sliders, spin buttons, progress bars, tabs and links.
 * Authors: OpenFMT
 */

#include "controls.h"

#include <algorithm>
#include <optional>
#include <cmath>
#include <limits>

namespace qs
{

/////////////////////////////////////////////////////////////////////////////
// Scroll bar

ScrollBar::ScrollBar(Win &win, int bar, QWidget *parent) : QWidget(parent), m_wnd(win.hwnd), m_bar(bar)
{
	setMouseTracking(true);
	setFocusPolicy(Qt::NoFocus);
	setCursor(Qt::ArrowCursor);
	setAttribute(Qt::WA_OpaquePaintEvent);
}

QRect ScrollBar::Thumb(const QRect &rect, const ScrollState &state, bool vertical)
{
	const int length = vertical ? rect.height() : rect.width(), thickness = vertical ? rect.width() : rect.height();
	const int arrow = std::min(thickness, length / 2), space = length - 2 * arrow, limit = state.Limit();
	if(!state.enabled || limit <= state.low || space < Scale(8))
		return {};
	const qint64 range = static_cast<qint64>(state.high) - state.low + 1;
	const int least = std::min(space, Scale(16));
	const int size = state.page > 0 ? std::clamp(static_cast<int>(static_cast<qint64>(space) * state.page / range), least, space) : least;
	const int pos = std::clamp(state.tracking ? state.track : state.pos, state.low, limit);
	const int offset = static_cast<int>((static_cast<qint64>(space) - size) * (static_cast<qint64>(pos) - state.low) / (static_cast<qint64>(limit) - state.low));
	return vertical ? QRect(rect.x(), rect.y() + arrow + offset, rect.width(), size) : QRect(rect.x() + arrow + offset, rect.y(), size, rect.height());
}

int ScrollBar::Part(const QRect &rect, const ScrollState &state, bool vertical, QPoint point)
{
	const int length = vertical ? rect.height() : rect.width(), thickness = vertical ? rect.width() : rect.height();
	const int arrow = std::min(thickness, length / 2), at = vertical ? point.y() - rect.y() : point.x() - rect.x();
	if(at < arrow)
		return SB_LINEUP;
	if(at >= length - arrow)
		return SB_LINEDOWN;
	const QRect thumb = Thumb(rect, state, vertical);
	if(thumb.isNull())
		return SB_ENDSCROLL;
	const int start = vertical ? thumb.y() - rect.y() : thumb.x() - rect.x(), end = start + (vertical ? thumb.height() : thumb.width());
	return at < start ? SB_PAGEUP : at >= end ? SB_PAGEDOWN : SB_THUMBTRACK;
}

// hot и pressed — часть полосы плюс один, ноль — никакая
void ScrollBar::Paint(QPainter &p, const QRect &rect, const ScrollState &state, bool vertical, int hot, int pressed)
{
	const Palette &c = Colors();
	p.fillRect(rect, c.dark ? QColor(27, 29, 33) : QColor(240, 240, 240));
	const int length = vertical ? rect.height() : rect.width(), thickness = vertical ? rect.width() : rect.height();
	const int arrow = std::min(thickness, length / 2);
	const QRect thumb = Thumb(rect, state, vertical);
	if(!hot && !pressed)
	{
		// В покое — тонкая линия, целиком полоса видна только под указателем
		const int line = std::max(2, Scale(2)), side = (thickness - line) / 2;
		if(!thumb.isNull())
			p.fillRect(vertical ? QRect(thumb.x() + side, thumb.y(), line, thumb.height()) : QRect(thumb.x(), thumb.y() + side, thumb.width(), line), c.dark ? QColor(118, 124, 134) : QColor(134, 134, 134));
		return;
	}
	const bool live = state.enabled && state.Limit() > state.low;
	const QColor idle = c.dark ? QColor(132, 138, 148) : QColor(96, 96, 96), off = c.dark ? QColor(62, 66, 73) : QColor(190, 190, 190);
	const auto button = [&](const QRect &place, int part, int direction)
	{
		if(live && (hot == part + 1 || pressed == part + 1))
			p.fillRect(place.adjusted(1, 1, -1, -1), pressed == part + 1 ? c.buttonBorder : c.buttonHot);
		PaintChevron(p, place, direction, live ? idle : off, Scale(7));
	};
	if(vertical)
	{
		button(QRect(rect.x(), rect.y(), rect.width(), arrow), SB_LINEUP, 1);
		button(QRect(rect.x(), rect.y() + length - arrow, rect.width(), arrow), SB_LINEDOWN, 0);
	} else
	{
		button(QRect(rect.x(), rect.y(), arrow, rect.height()), SB_LINEUP, 2);
		button(QRect(rect.x() + length - arrow, rect.y(), arrow, rect.height()), SB_LINEDOWN, 3);
	}
	if(thumb.isNull())
		return;
	const int inset = std::max(2, thickness / 5);
	const QRect shape = vertical ? thumb.adjusted(inset, 0, -inset, 0) : thumb.adjusted(0, inset, 0, -inset);
	const bool down = pressed == SB_THUMBTRACK + 1, over = hot == SB_THUMBTRACK + 1;
	const QColor color = c.dark ? (down ? QColor(120, 144, 174) : over ? QColor(98, 120, 146) : QColor(80, 98, 120)) : (down ? QColor(96, 96, 96) : over ? QColor(166, 166, 166) : QColor(205, 205, 205));
	FillPanel(p, shape, color, QColor(), 0);
}

void ScrollBar::paintEvent(QPaintEvent *)
{
	const Win *win = W(m_wnd);
	if(!win)
		return;
	QPainter p(this);
	ScrollState state = win->scroll[m_bar];
	state.enabled &= win->Enabled();
	Paint(p, rect(), state, m_bar == SB_VERT, m_hot, m_pressed);
}

void ScrollBar::Fire(int code)
{
	Win *win = W(m_wnd);
	if(!win)
		return;
	const ScrollState &state = win->scroll[m_bar];
	const int pos = code == SB_THUMBTRACK || code == SB_THUMBPOSITION ? state.track : 0;
	const UINT message = m_bar == SB_VERT ? WM_VSCROLL : WM_HSCROLL;
	const WPARAM wParam = MAKEWPARAM(code, static_cast<WORD>(pos));
	const Depth depth;
	std::optional<InputScope> scope;
	if(code != SB_THUMBTRACK && code != SB_THUMBPOSITION)
		scope.emplace();
	if(ClassIs(win, WC_SCROLLBARW))
		Send(win->parent, message, wParam, reinterpret_cast<LPARAM>(win->hwnd));
	else
		Send(win, message, wParam, 0);
}

bool ScrollBar::event(QEvent *event)
{
	Win *win = W(m_wnd);
	if(!win)
		return QWidget::event(event);
	switch(event->type())
	{
	case QEvent::MouseButtonPress: case QEvent::MouseButtonDblClick:
		if(static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton && win->Enabled() && win->scroll[m_bar].enabled)
			Press(static_cast<QMouseEvent *>(event)->position().toPoint());
		return true;
	case QEvent::MouseMove:
	{
		const QPoint point = static_cast<QMouseEvent *>(event)->position().toPoint();
		m_last = point;
		if(m_pressed)
		{
			if(m_pressed == SB_THUMBTRACK + 1)
				Drag(point);
			return true;
		}
		const int hot = rect().contains(point) ? Part(rect(), win->scroll[m_bar], m_bar == SB_VERT, point) + 1 : 0;
		if(hot != m_hot)
		{
			m_hot = hot;
			update();
		}
		return true;
	}
	case QEvent::Leave:
		if(!m_pressed && m_hot)
		{
			m_hot = 0;
			update();
		}
		return true;
	case QEvent::MouseButtonRelease:
		if(static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton)
			Release();
		return true;
	case QEvent::Hide: case QEvent::UngrabMouse:
		if(m_pressed)
			Release();
		break;
	case QEvent::ContextMenu: return true;
	default: break;
	}
	return QWidget::event(event);
}

void ScrollBar::Press(QPoint point)
{
	Win *win = W(m_wnd);
	ScrollState &state = win->scroll[m_bar];
	int part = Part(rect(), state, m_bar == SB_VERT, point);
	if(part == SB_ENDSCROLL)
		return;
	const QRect thumb = Thumb(rect(), state, m_bar == SB_VERT);
	// С Shift бегунок сразу прыгает под указатель
	const bool jump = (part == SB_PAGEUP || part == SB_PAGEDOWN) && QS_GetKeyState(VK_SHIFT) < 0;
	if(jump)
		part = SB_THUMBTRACK;
	m_last = point;
	m_pressed = m_hot = part + 1;
	update();
	if(part == SB_THUMBTRACK)
	{
		state.tracking = true;
		state.track = state.pos;
		const int at = m_bar == SB_VERT ? point.y() - thumb.y() : point.x() - thumb.x();
		m_grab = jump ? (m_bar == SB_VERT ? thumb.height() : thumb.width()) / 2 : at;
		if(jump)
			Drag(point);
		return;
	}
	m_repeating = false;
	m_repeat.start(350, this);
	Fire(part);
}

void ScrollBar::Drag(QPoint point)
{
	Win *win = W(m_wnd);
	ScrollState &state = win->scroll[m_bar];
	const bool vertical = m_bar == SB_VERT;
	const QRect thumb = Thumb(rect(), state, vertical);
	if(thumb.isNull())
		return;
	const int length = vertical ? height() : width(), arrow = std::min(vertical ? width() : height(), length / 2);
	const int space = length - 2 * arrow - (vertical ? thumb.height() : thumb.width()), limit = state.Limit();
	const int at = std::clamp((vertical ? point.y() : point.x()) - m_grab - arrow, 0, std::max(space, 0));
	const int track = space > 0 ? state.low + static_cast<int>((static_cast<qint64>(limit) - state.low) * at / space + ((static_cast<qint64>(limit) - state.low) * at % space * 2 >= space ? 1 : 0)) : state.low;
	if(track == state.track)
		return;
	state.track = track;
	update();
	Fire(SB_THUMBTRACK);
}

void ScrollBar::Release()
{
	if(!m_pressed)
		return;
	m_repeat.stop();
	const int part = std::exchange(m_pressed, 0) - 1;
	const QPointer<ScrollBar> self(this);
	if(part == SB_THUMBTRACK)
	{
		Fire(SB_THUMBPOSITION);
		if(Win *win = W(m_wnd); self && win)
			win->scroll[m_bar].tracking = false;
	}
	if(!self)
		return;
	Fire(SB_ENDSCROLL);
	if(!self)
		return;
	m_hot = 0;
	update();
}

void ScrollBar::timerEvent(QTimerEvent *event)
{
	if(event->timerId() != m_repeat.timerId())
		return;
	const Win *win = W(m_wnd);
	if(!m_pressed || !win)
	{
		m_repeat.stop();
		return;
	}
	if(!m_repeating)
	{
		m_repeating = true;
		m_repeat.start(45, this);
	}
	// Страницы листаются, пока бегунок не дойдёт до указателя
	if(rect().contains(m_last) && Part(rect(), win->scroll[m_bar], m_bar == SB_VERT, m_last) == m_pressed - 1)
		Fire(m_pressed - 1);
}

namespace
{

// Поле панели вокруг клиентской части: программа просит закрасить его тем же сообщением
void FillFace(HDC dc)
{
	RECT rect{};
	if(QS_GetClipBox(dc, &rect) != ERROR)
		QS_FillRect(dc, &rect, qsGetSysColorBrush(COLOR_BTNFACE));
}

class ScrollControl : public Control
{
public:
	using Control::Control;

	QWidget *MakeArea(QWidget *parent) override
	{
		const int bar = (win.style & SBS_VERT) ? SB_VERT : SB_HORZ;
		win.scroll[bar].high = 0;  // у отдельной прокрутки, в отличие от прокрутки окна, начальный диапазон пустой
		return new ScrollBar(win, bar, parent);
	}

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case SBM_SETPOS: return QS_SetScrollPos(win.hwnd, SB_CTL, static_cast<int>(wParam), static_cast<BOOL>(lParam));
		case SBM_GETPOS: return QS_GetScrollPos(win.hwnd, SB_CTL);
		case SBM_SETRANGE: case SBM_SETRANGEREDRAW: return QS_SetScrollRange(win.hwnd, SB_CTL, static_cast<int>(wParam), static_cast<int>(lParam), TRUE);
		case SBM_GETRANGE: return QS_GetScrollRange(win.hwnd, SB_CTL, reinterpret_cast<LPINT>(wParam), reinterpret_cast<LPINT>(lParam));
		case SBM_SETSCROLLINFO: return QS_SetScrollInfo(win.hwnd, SB_CTL, reinterpret_cast<const SCROLLINFO *>(lParam), static_cast<BOOL>(wParam));
		case SBM_GETSCROLLINFO: return QS_GetScrollInfo(win.hwnd, SB_CTL, reinterpret_cast<SCROLLINFO *>(lParam));
		case WM_GETDLGCODE: return DLGC_WANTARROWS;
		case WM_PAINT: return 0;
		}
		return Control::Proc(message, wParam, lParam);
	}
};

/////////////////////////////////////////////////////////////////////////////
// Tool bar

class ToolBar : public Control
{
public:
	using Control::Control;

	void Rescaled(int from, int to) override
	{
		Layout();
		Control::Rescaled(from, to);
	}

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		const int index = static_cast<int>(wParam), count = static_cast<int>(m_buttons.size());
		switch(message)
		{
		case WM_CREATE: font = FontFor(SystemFont::Views); return 0;
		case WM_ERASEBKGND: FillFace(reinterpret_cast<HDC>(wParam)); return 1;
		case TB_BUTTONSTRUCTSIZE: case TB_SETPARENT: case TB_SETMAXTEXTROWS: return 0;
		case TB_ADDBUTTONSW:
			for(WPARAM i = 0; i < wParam; i++)
				m_buttons.push_back(reinterpret_cast<const TBBUTTON *>(lParam)[i]);
			Layout();
			return TRUE;
		case TB_INSERTBUTTONW:
			m_buttons.insert(m_buttons.begin() + (index < 0 || index > count ? count : index), *reinterpret_cast<const TBBUTTON *>(lParam));
			Layout();
			return TRUE;
		case TB_DELETEBUTTON:
			if(index < 0 || index >= count)
				return FALSE;
			m_buttons.erase(m_buttons.begin() + index);
			SetHot(-1);
			Layout();
			return TRUE;
		case TB_GETBUTTON:
			if(index < 0 || index >= count)
				return FALSE;
			*reinterpret_cast<TBBUTTON *>(lParam) = m_buttons[index];
			return TRUE;
		case TB_BUTTONCOUNT: return count;
		case TB_COMMANDTOINDEX: return IndexOf(index);
		case TB_SETCMDID:
			if(index < 0 || index >= count)
				return FALSE;
			m_buttons[index].idCommand = static_cast<int>(lParam);
			return TRUE;
		case TB_GETSTATE: return IndexOf(index) >= 0 ? m_buttons[IndexOf(index)].fsState : -1;
		case TB_SETSTATE: return SetState(IndexOf(index), static_cast<BYTE>(LOWORD(lParam)));
		case TB_ENABLEBUTTON: return SetBit(index, TBSTATE_ENABLED, LOWORD(lParam) != 0);
		case TB_PRESSBUTTON: return SetBit(index, TBSTATE_PRESSED, LOWORD(lParam) != 0);
		case TB_HIDEBUTTON: return SetBit(index, TBSTATE_HIDDEN, LOWORD(lParam) != 0);
		case TB_INDETERMINATE: return SetBit(index, TBSTATE_INDETERMINATE, LOWORD(lParam) != 0);
		case TB_CHECKBUTTON:
			if(IndexOf(index) < 0)
				return FALSE;
			Check(IndexOf(index), LOWORD(lParam) != 0);
			return TRUE;
		case TB_ISBUTTONENABLED: return HasBit(index, TBSTATE_ENABLED);
		case TB_ISBUTTONCHECKED: return HasBit(index, TBSTATE_CHECKED);
		case TB_ISBUTTONPRESSED: return HasBit(index, TBSTATE_PRESSED);
		case TB_ISBUTTONHIDDEN: return HasBit(index, TBSTATE_HIDDEN);
		case TB_ISBUTTONINDETERMINATE: return HasBit(index, TBSTATE_INDETERMINATE);
		case TB_CHANGEBITMAP:
			if(IndexOf(index) < 0)
				return FALSE;
			m_buttons[IndexOf(index)].iBitmap = LOWORD(lParam);
			Refresh();
			return TRUE;
		case TB_GETBUTTONINFOW: return GetInfo(index, *reinterpret_cast<TBBUTTONINFOW *>(lParam));
		case TB_SETBUTTONINFOW: return SetInfo(index, *reinterpret_cast<const TBBUTTONINFOW *>(lParam));
		case TB_GETITEMRECT:
			if(index < 0 || index >= count || (m_buttons[index].fsState & TBSTATE_HIDDEN))
				return FALSE;
			*reinterpret_cast<RECT *>(lParam) = R(m_rects[index]);
			return TRUE;
		case TB_GETRECT:
			if(IndexOf(index) < 0)
				return FALSE;
			*reinterpret_cast<RECT *>(lParam) = R(m_rects[IndexOf(index)]);
			return TRUE;
		case TB_GETMAXSIZE:
		{
			auto &size = *reinterpret_cast<SIZE *>(lParam);
			size = {0, 0};
			for(int i = 0; i < count; i++)
			{
				if(m_buttons[i].fsState & TBSTATE_HIDDEN)
					continue;
				size.cx = std::max<LONG>(size.cx, m_rects[i].x() + m_rects[i].width());
				size.cy = std::max<LONG>(size.cy, m_rects[i].y() + m_rects[i].height());
			}
			return TRUE;
		}
		case TB_HITTEST:
		{
			const QPoint point = Q(*reinterpret_cast<const POINT *>(lParam));
			for(int i = 0; i < count; i++)
			{
				if(!(m_buttons[i].fsState & TBSTATE_HIDDEN) && m_rects[i].contains(point))
					return (m_buttons[i].fsStyle & BTNS_SEP) ? -i : i;
			}
			return -count - 1;
		}
		case TB_SETBITMAPSIZE: m_image = QSize(LOWORD(lParam), HIWORD(lParam)); return TRUE;
		case TB_SETBUTTONSIZE:
			m_size = QSize(LOWORD(lParam) ? LOWORD(lParam) : m_size.width(), HIWORD(lParam) ? HIWORD(lParam) : m_size.height());
			Layout();
			return TRUE;
		case TB_GETBUTTONSIZE: return MAKELRESULT(m_size.width(), m_size.height());
		case TB_SETBUTTONWIDTH: return TRUE;
		case TB_SETINDENT: m_indent = index; Layout(); return TRUE;
		case TB_SETIMAGELIST: return SetList(0, lParam);
		case TB_SETHOTIMAGELIST: return SetList(1, lParam);
		case TB_SETDISABLEDIMAGELIST: return SetList(2, lParam);
		case TB_GETIMAGELIST: return reinterpret_cast<LRESULT>(m_lists[0]);
		case TB_GETHOTIMAGELIST: return reinterpret_cast<LRESULT>(m_lists[1]);
		case TB_GETDISABLEDIMAGELIST: return reinterpret_cast<LRESULT>(m_lists[2]);
		case TB_SETSTYLE: QS_SetWindowLongPtr(win.hwnd, GWL_STYLE, (win.style & 0xFFFF0000) | LOWORD(lParam)); return 0;
		case TB_GETSTYLE: return LOWORD(win.style);
		case TB_SETEXTENDEDSTYLE:
		{
			const DWORD old = m_extended;
			m_extended = wParam ? ((old & ~static_cast<DWORD>(wParam)) | static_cast<DWORD>(lParam & wParam)) : static_cast<DWORD>(lParam);
			if(m_extended != old)
				Layout();
			return old;
		}
		case TB_GETEXTENDEDSTYLE: return m_extended;
		case TB_AUTOSIZE: Layout(); return 0;
		case TB_GETROWS: return 1;
		case TB_GETTOOLTIPS: return reinterpret_cast<LRESULT>(m_tip);
		case TB_SETHOTITEM: return -1;
		case TB_GETHOTITEM: return m_hot;

		case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: Press(Unpack(lParam)); return 0;
		case WM_MOUSEMOVE: Move(Unpack(lParam), lParam); return 0;
		case WM_MOUSELEAVE: SetHot(-1); return 0;
		case WM_LBUTTONUP: Release(Unpack(lParam)); return 0;
		case WM_CAPTURECHANGED:
			if(m_pressed >= 0)
			{
				m_pressed = -1;
				Refresh();
			}
			return 0;
		case WM_RBUTTONUP:
		{
			NMMOUSE info{};
			info.dwItemSpec = static_cast<DWORD_PTR>(-1);
			const int at = At(Unpack(lParam));
			if(at >= 0)
				info.dwItemSpec = m_buttons[at].idCommand;
			info.pt = {Unpack(lParam).x(), Unpack(lParam).y()};
			if(Notify(info.hdr, NM_RCLICK))
				return 0;
			break;
		}
		case WM_NOTIFY:
			// Подсказка спрашивает текст у владельца панели
			if(win.parent && reinterpret_cast<const NMHDR *>(lParam)->hwndFrom == m_tip && m_tip)
				return Send(win.parent, message, wParam, lParam);
			return 0;
		case WM_DESTROY:
			if(m_tip)
				QS_DestroyWindow(std::exchange(m_tip, nullptr));
			break;
		}
		return Control::Proc(message, wParam, lParam);
	}

	bool Transparent() const override { return true; }
	void StyleChanged(DWORD) override { Refresh(); }

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		p.fillRect(Rect(), c.face);
		for(int i = 0; i < static_cast<int>(m_buttons.size()); i++)
		{
			const TBBUTTON &button = m_buttons[i];
			const QRect &rect = m_rects[i];
			if(button.fsState & TBSTATE_HIDDEN)
				continue;
			if(button.fsStyle & BTNS_SEP)
			{
				// Широкий промежуток — место под вложенное поле, черта там не нужна
				if(!c.dark && button.idCommand == 0 && rect.width() <= Scale(14))
					p.fillRect(QRect(rect.x() + rect.width() / 2, rect.y() + 3, 1, rect.height() - 6), c.buttonBorder);
				continue;
			}
			const bool enabled = (button.fsState & TBSTATE_ENABLED) && win.Enabled(), checked = (button.fsState & TBSTATE_CHECKED) != 0;
			const bool pressed = (button.fsState & TBSTATE_PRESSED) || (i == m_pressed && m_inside), hot = enabled && i == m_hot;
			const QRect face = rect.adjusted(1, 1, -1, -1);
			const int arrow = ArrowWidth(button);
			if(hot || pressed || checked || (button.fsState & TBSTATE_INDETERMINATE))
				PaintButtonFace(p, face, enabled, hot, (pressed && !m_onArrow) || checked, checked);
			if(arrow)
			{
				const QRect place(rect.x() + rect.width() - arrow, rect.y(), arrow, rect.height());
				if(hot || pressed)
					p.fillRect(QRect(place.x(), face.y() + 3, 1, face.height() - 6), c.border);
				PaintChevron(p, place.adjusted(0, 0, -1, 0), 0, enabled ? c.text : c.muted, Scale(6));
			}
			if(button.iBitmap >= 0 && m_lists[0])
			{
				const HIMAGELIST list = !enabled && m_lists[2] ? m_lists[2] : hot && m_lists[1] ? m_lists[1] : m_lists[0];
				const QImage image = ListImage(list, button.iBitmap);
				const QRect place(rect.x(), rect.y(), rect.width() - arrow, rect.height());
				if(!enabled && !m_lists[2])
					p.setOpacity(0.4);
				p.drawImage(QPoint(place.x() + (place.width() - image.width()) / 2, place.y() + (place.height() - image.height()) / 2), image);
				p.setOpacity(1.0);
			}
		}
	}

private:
	int IndexOf(int id) const
	{
		for(int i = 0; i < static_cast<int>(m_buttons.size()); i++)
		{
			if(m_buttons[i].idCommand == id)
				return i;
		}
		return -1;
	}

	bool HasBit(int id, BYTE bit) const
	{
		const int index = IndexOf(id);
		return index >= 0 && (m_buttons[index].fsState & bit) != 0;
	}

	BOOL SetState(int index, BYTE state)
	{
		if(index < 0)
			return FALSE;
		const BYTE old = std::exchange(m_buttons[index].fsState, state);
		if((old ^ state) & (TBSTATE_HIDDEN | TBSTATE_WRAP))
			Layout();
		else if(old != state)
			Refresh(m_rects[index]);
		return TRUE;
	}

	BOOL SetBit(int id, BYTE bit, bool on)
	{
		const int index = IndexOf(id);
		return index >= 0 && SetState(index, on ? (m_buttons[index].fsState | bit) : (m_buttons[index].fsState & ~bit));
	}

	void Check(int index, bool on)
	{
		if((m_buttons[index].fsStyle & BTNS_GROUP) && on)
		{
			// В группе нажата только одна
			const auto same = [this](int i) { return i >= 0 && i < static_cast<int>(m_buttons.size()) && (m_buttons[i].fsStyle & BTNS_GROUP) && !(m_buttons[i].fsStyle & BTNS_SEP); };
			for(int i = index - 1; same(i); i--)
				SetState(i, m_buttons[i].fsState & ~TBSTATE_CHECKED);
			for(int i = index + 1; same(i); i++)
				SetState(i, m_buttons[i].fsState & ~TBSTATE_CHECKED);
		}
		SetState(index, on ? (m_buttons[index].fsState | TBSTATE_CHECKED) : (m_buttons[index].fsState & ~TBSTATE_CHECKED));
	}

	BOOL GetInfo(int id, TBBUTTONINFOW &info) const
	{
		const int index = (info.dwMask & TBIF_BYINDEX) ? id : IndexOf(id);
		if(index < 0 || index >= static_cast<int>(m_buttons.size()))
			return -1;
		const TBBUTTON &button = m_buttons[index];
		if(info.dwMask & TBIF_COMMAND) info.idCommand = button.idCommand;
		if(info.dwMask & TBIF_IMAGE) info.iImage = button.iBitmap;
		if(info.dwMask & TBIF_LPARAM) info.lParam = button.dwData;
		if(info.dwMask & TBIF_SIZE) info.cx = static_cast<WORD>(m_rects[index].width());
		if(info.dwMask & TBIF_STATE) info.fsState = button.fsState;
		if(info.dwMask & TBIF_STYLE) info.fsStyle = button.fsStyle;
		if((info.dwMask & TBIF_TEXT) && info.pszText && info.cchText > 0) info.pszText[0] = 0;
		return index;
	}

	BOOL SetInfo(int id, const TBBUTTONINFOW &info)
	{
		const int index = (info.dwMask & TBIF_BYINDEX) ? id : IndexOf(id);
		if(index < 0 || index >= static_cast<int>(m_buttons.size()))
			return FALSE;
		TBBUTTON &button = m_buttons[index];
		if(info.dwMask & TBIF_COMMAND) button.idCommand = info.idCommand;
		if(info.dwMask & TBIF_IMAGE) button.iBitmap = info.iImage;
		if(info.dwMask & TBIF_LPARAM) button.dwData = info.lParam;
		if(info.dwMask & TBIF_STATE) button.fsState = info.fsState;
		if(info.dwMask & TBIF_STYLE) button.fsStyle = info.fsStyle;
		if((info.dwMask & TBIF_SIZE) && (button.fsStyle & BTNS_SEP)) button.iBitmap = info.cx;
		Layout();
		return TRUE;
	}

	LRESULT SetList(int which, LPARAM lParam)
	{
		const HIMAGELIST old = std::exchange(m_lists[which], reinterpret_cast<HIMAGELIST>(lParam));
		Refresh();
		return reinterpret_cast<LRESULT>(old);
	}

	// Ширина стрелки — как у значка подменю из системного шрифта: так же её считает панель программы
	static int DropWidth()
	{
		static int width = 0, known = 0;
		if(const int size = Metric(SM_CYMENUCHECK); size != known)
		{
			known = size;
			const HDC dc = MeasureDC();
			const HFONT font = QS_CreateFont(size, 0, 0, 0, FW_NORMAL, 0, 0, 0, SYMBOL_CHARSET, 0, 0, 0, 0, L"Marlett");
			const HGDIOBJ old = QS_SelectObject(dc, font);
			QS_GetCharWidth32(dc, '6', '6', &width);
			QS_SelectObject(dc, old);
			QS_DeleteObject(font);
			width = std::max(width, 8);
		}
		return width;
	}

	int ArrowWidth(const TBBUTTON &button) const { return (button.fsStyle & BTNS_DROPDOWN) && (m_extended & TBSTYLE_EX_DRAWDDARROWS) ? DropWidth() : 0; }

	void Layout()
	{
		m_rects.resize(m_buttons.size());
		int x = m_indent, y = 0;
		for(size_t i = 0; i < m_buttons.size(); i++)
		{
			const TBBUTTON &button = m_buttons[i];
			const bool separator = (button.fsStyle & BTNS_SEP) != 0;
			if(button.fsState & TBSTATE_HIDDEN)
			{
				m_rects[i] = QRect(x, y, 0, 0);
				continue;
			}
			const int width = separator ? (button.iBitmap > 0 ? button.iBitmap : 8) : m_size.width() + ArrowWidth(button);
			m_rects[i] = QRect(x, y, width, m_size.height());
			x += width;
			if(button.fsState & TBSTATE_WRAP)
			{
				x = m_indent;
				y += m_size.height() + (separator ? ((win.style & TBSTYLE_FLAT) ? width : width * 2 / 3) : 0);
			}
		}
		Refresh();
	}

	int At(QPoint point) const
	{
		for(int i = 0; i < static_cast<int>(m_buttons.size()); i++)
		{
			if(!(m_buttons[i].fsState & TBSTATE_HIDDEN) && !(m_buttons[i].fsStyle & BTNS_SEP) && m_rects[i].contains(point))
				return i;
		}
		return -1;
	}

	void SetHot(int index)
	{
		if(m_hot == index)
			return;
		m_hot = index;
		Refresh();
		if((win.style & TBSTYLE_TOOLTIPS) && win.alive && (m_tip || index >= 0))
			UpdateTip();
	}

	void UpdateTip()
	{
		if(!m_tip)
			m_tip = QS_CreateWindowEx(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, win.hwnd, nullptr, win.instance, nullptr);
		if(!m_tip)
			return;
		TOOLINFOW tool{};
		tool.cbSize = TTTOOLINFOW_V1_SIZE;
		tool.hwnd = win.hwnd;
		if(m_tipId)
		{
			tool.uId = m_tipId;
			QS_SendMessage(m_tip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
			m_tipId = 0;
		}
		if(m_hot >= 0)
		{
			tool.uId = m_tipId = m_buttons[m_hot].idCommand;
			tool.rect = R(m_rects[m_hot]);
			tool.lpszText = LPSTR_TEXTCALLBACKW;
			QS_SendMessage(m_tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
		}
	}

	void Relay(UINT message, LPARAM lParam)
	{
		if(!m_tip)
			return;
		MSG msg{};
		msg.hwnd = win.hwnd;
		msg.message = message;
		msg.lParam = lParam;
		QS_SendMessage(m_tip, TTM_RELAYEVENT, 0, reinterpret_cast<LPARAM>(&msg));
	}

	void Press(QPoint point)
	{
		Relay(WM_LBUTTONDOWN, Pack(point));
		const int index = At(point);
		if(index < 0)
		{
			Default(WM_LBUTTONDOWN, MK_LBUTTON, Pack(point));
			return;
		}
		const TBBUTTON button = m_buttons[index];
		if(!(button.fsState & TBSTATE_ENABLED))
			return;
		const int arrow = ArrowWidth(button);
		m_onArrow = arrow > 0 && point.x() >= m_rects[index].x() + m_rects[index].width() - arrow;
		if(((button.fsStyle & BTNS_DROPDOWN) && (m_onArrow || !arrow)) || (button.fsStyle & BTNS_WHOLEDROPDOWN))
		{
			const HWND wnd = win.hwnd;
			m_pressed = index;
			m_inside = true;
			Refresh();
			NMTOOLBARW info{};
			info.iItem = button.idCommand;
			info.tbButton = button;
			info.rcButton = R(m_rects[index]);
			Notify(info.hdr, TBN_DROPDOWN);
			if(!W(wnd))
				return;
			m_pressed = -1;
			m_onArrow = false;
			Refresh();
			return;
		}
		m_pressed = index;
		m_inside = true;
		QS_SetCapture(win.hwnd);
		Refresh();
	}

	void Move(QPoint point, LPARAM lParam)
	{
		if(m_pressed >= 0)
		{
			const bool inside = m_pressed < static_cast<int>(m_rects.size()) && m_rects[m_pressed].contains(point);
			if(inside != m_inside)
			{
				m_inside = inside;
				Refresh();
			}
			return;
		}
		SetHot(At(point));
		TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, win.hwnd, 0};
		QS_TrackMouseEvent(&track);
		Relay(WM_MOUSEMOVE, lParam);
	}

	void Release(QPoint point)
	{
		const int index = std::exchange(m_pressed, -1);
		if(G().capture == &win)
			QS_ReleaseCapture();
		if(index < 0 || index >= static_cast<int>(m_buttons.size()) || !win.alive)
			return;
		Refresh();
		if(!m_rects[index].contains(point))
			return;
		const TBBUTTON button = m_buttons[index];
		if(button.fsStyle & BTNS_CHECK)
		{
			if(!(button.fsStyle & BTNS_GROUP))
				Check(index, !(button.fsState & TBSTATE_CHECKED));
			else if(!(button.fsState & TBSTATE_CHECKED))
				Check(index, true);
		}
		const HWND wnd = win.hwnd;
		if(win.parent)
			Send(win.parent, WM_COMMAND, MAKEWPARAM(button.idCommand, BN_CLICKED), reinterpret_cast<LPARAM>(wnd));
		if(!W(wnd))
			return;
		NMMOUSE info{};
		info.dwItemSpec = button.idCommand;
		info.dwItemData = button.dwData;
		Notify(info.hdr, NM_CLICK);
	}

	std::vector<TBBUTTON> m_buttons;
	std::vector<QRect> m_rects;
	QSize m_size{23, 22}, m_image{16, 15};
	HIMAGELIST m_lists[3] = {};
	DWORD m_extended = 0;
	HWND m_tip = nullptr;
	UINT_PTR m_tipId = 0;
	int m_indent = 0, m_hot = -1, m_pressed = -1;
	bool m_inside = false, m_onArrow = false;
};

/////////////////////////////////////////////////////////////////////////////
// Status bar

class StatusBar : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		const int index = LOBYTE(LOWORD(wParam));
		switch(message)
		{
		case WM_CREATE: font = FontFor(SystemFont::Status); m_parts = {-1}; m_texts.resize(1); m_styles.resize(1); return 0;
		case WM_ERASEBKGND: FillFace(reinterpret_cast<HDC>(wParam)); return 1;
		case SB_SETPARTS:
			m_parts.assign(reinterpret_cast<const int *>(lParam), reinterpret_cast<const int *>(lParam) + wParam);
			m_texts.resize(m_parts.size());
			m_styles.resize(m_parts.size());
			m_data.resize(m_parts.size());
			Refresh();
			return TRUE;
		case SB_GETPARTS:
			for(size_t i = 0; lParam && i < std::min<size_t>(wParam, m_parts.size()); i++)
				reinterpret_cast<int *>(lParam)[i] = m_parts[i];
			return static_cast<LRESULT>(m_parts.size());
		case SB_SETTEXTW: return SetText(index, HIBYTE(LOWORD(wParam)) << 8, (wParam & SBT_OWNERDRAW) || !lParam ? L"" : reinterpret_cast<LPCWSTR>(lParam), lParam);
		case SB_SETTEXTA:
		{
			std::wstring text;
			if(lParam && !(wParam & SBT_OWNERDRAW))
			{
				text.resize(static_cast<size_t>(std::max(1, ::MultiByteToWideChar(CP_ACP, 0, reinterpret_cast<LPCSTR>(lParam), -1, nullptr, 0))));
				::MultiByteToWideChar(CP_ACP, 0, reinterpret_cast<LPCSTR>(lParam), -1, text.data(), static_cast<int>(text.size()));
				text.pop_back();
			}
			return SetText(index, HIBYTE(LOWORD(wParam)) << 8, text.c_str(), lParam);
		}
		case SB_GETTEXTW:
			if(index >= static_cast<int>(m_texts.size()))
				return 0;
			::lstrcpyW(reinterpret_cast<LPWSTR>(lParam), m_texts[index].c_str());
			return MAKELRESULT(m_texts[index].size(), m_styles[index]);
		case SB_GETTEXTLENGTHW: return index < static_cast<int>(m_texts.size()) ? MAKELRESULT(m_texts[index].size(), m_styles[index]) : 0;
		case SB_GETRECT:
			if(static_cast<int>(wParam) < 0 || wParam >= m_parts.size())
				return FALSE;
			*reinterpret_cast<RECT *>(lParam) = R(PartRect(static_cast<int>(wParam)));
			return TRUE;
		case SB_GETBORDERS:
			reinterpret_cast<int *>(lParam)[0] = 0;
			reinterpret_cast<int *>(lParam)[1] = 2;
			reinterpret_cast<int *>(lParam)[2] = 2;
			return TRUE;
		case SB_SETMINHEIGHT: m_least = static_cast<int>(wParam); return 0;
		case SB_SIMPLE: return FALSE;
		case SB_ISSIMPLE: return FALSE;
		case WM_SETTEXT: return SetText(0, 0, lParam ? reinterpret_cast<LPCWSTR>(lParam) : L"", 0);
		case WM_GETTEXT: return SendText(m_texts.empty() ? std::wstring() : m_texts[0], wParam, lParam);
		case WM_GETTEXTLENGTH: return m_texts.empty() ? 0 : static_cast<LRESULT>(m_texts[0].size());
		case WM_NCHITTEST:
			if(Grip() && GripRect().contains(Unpack(lParam) - win.Origin()))
				return HTBOTTOMRIGHT;
			return Default(message, wParam, lParam);
		case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONUP:
		{
			NMMOUSE info{};
			info.dwItemSpec = static_cast<DWORD_PTR>(-1);
			info.pt = {Unpack(lParam).x(), Unpack(lParam).y()};
			for(int i = 0; i < static_cast<int>(m_parts.size()); i++)
			{
				if(PartRect(i).contains(Unpack(lParam)))
					info.dwItemSpec = i;
			}
			if(message == WM_RBUTTONDOWN)
				return 0;
			Notify(info.hdr, message == WM_LBUTTONDOWN ? NM_CLICK : message == WM_LBUTTONDBLCLK ? NM_DBLCLK : NM_RCLICK);
			return 0;
		}
		}
		return Control::Proc(message, wParam, lParam);
	}

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		p.fillRect(Rect(), c.face);
		p.fillRect(QRect(0, 0, Size().width(), 1), c.dark ? c.border : c.track);
		for(int i = 0; i < static_cast<int>(m_parts.size()); i++)
		{
			QRect rect = PartRect(i);
			if(rect.width() <= 0)
				continue;
			// Длинная подсказка слева занимает и пустые ячейки правее
			const int first = i;
			while(first == 0 && !m_texts[0].empty() && !(m_styles[0] & SBT_OWNERDRAW) && i + 1 < static_cast<int>(m_parts.size()) && m_texts[i + 1].empty() && !(m_styles[i + 1] & SBT_OWNERDRAW))
				rect.setRight(std::max(rect.right(), PartRect(++i).right()));
			if(m_styles[first] & SBT_OWNERDRAW)
			{
				DRAWITEMSTRUCT item{};
				item.itemID = i;
				item.itemData = m_data[i];
				DrawByOwner(win, p, rect, item);
			} else
			{
				std::wstring text = m_texts[first];
				UINT align = DT_LEFT;
				if(!text.empty() && text[0] == L'\t')
				{
					align = text.size() > 1 && text[1] == L'\t' ? DT_RIGHT : DT_CENTER;
					text.erase(0, align == DT_RIGHT ? 2 : 1);
				}
				DrawLabel(p, rect.adjusted(Scale(5), 0, -Scale(3), 0), text, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, c.text);
			}
			if(!c.dark && i + 1 < static_cast<int>(m_parts.size()))
				p.fillRect(QRect(rect.x() + rect.width(), 4, 1, Size().height() - 7), c.track);
		}
		if(Grip())
		{
			const QRect grip = GripRect();
			p.setPen(Qt::NoPen);
			for(int row = 0; row < 3; row++)
			{
				for(int column = 0; column <= row; column++)
					p.fillRect(QRect(grip.right() - 3 - 4 * column, grip.bottom() - 3 - 4 * (2 - row), 2, 2), c.dark ? QColor(92, 98, 108) : c.tick);
			}
		}
	}

private:
	bool Grip() const { return (win.style & SBARS_SIZEGRIP) && !(win.Child() && win.parent && (win.parent->style & WS_MAXIMIZE)) && !QS_IsZoomed(QS_GetAncestor(win.hwnd, GA_ROOT)); }
	QRect GripRect() const { const int size = Scale(16); return QRect(Size().width() - size, Size().height() - size, size, size); }

	QRect PartRect(int index) const
	{
		const int left = index > 0 ? std::max(0, m_parts[index - 1]) + 2 : 0, right = m_parts[index] < 0 ? Size().width() : m_parts[index];
		return QRect(left, 2, std::max(0, right - left), std::max(0, Size().height() - 2));
	}

	BOOL SetText(int index, UINT style, const wchar_t *text, LPARAM data)
	{
		if(index == SB_SIMPLEID)
			index = 0;
		if(index >= static_cast<int>(m_parts.size()))
			return FALSE;
		m_data.resize(m_parts.size());
		const bool same = m_texts[index] == text && m_styles[index] == style && !(style & SBT_OWNERDRAW);
		// Подсказка слева заходит на пустые ячейки: меняется больше, чем своя
		const bool wide = !index || m_texts[index].empty() || !*text;
		m_texts[index] = text;
		m_styles[index] = style;
		m_data[index] = data;
		if(!same)
			Refresh(wide ? Rect() : PartRect(index));
		return TRUE;
	}

	std::vector<int> m_parts;
	std::vector<std::wstring> m_texts;
	std::vector<UINT> m_styles;
	std::vector<LPARAM> m_data;
	int m_least = 0;
};

/////////////////////////////////////////////////////////////////////////////
// Slider

class TrackBar : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case TBM_GETPOS: return m_pos;
		case TBM_SETPOS:
		case TBM_SETPOSNOTIFY:
			m_pos = Bound(static_cast<int>(lParam));
			Refresh();
			return 0;
		case TBM_GETRANGEMIN: return m_low;
		case TBM_GETRANGEMAX: return m_high;
		case TBM_SETRANGE: SetRange(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))); return 0;
		case TBM_SETRANGEMIN: SetRange(static_cast<int>(lParam), std::max(static_cast<int>(lParam), m_high)); return 0;
		case TBM_SETRANGEMAX: SetRange(std::min(m_low, static_cast<int>(lParam)), static_cast<int>(lParam)); return 0;
		case TBM_SETPAGESIZE: return std::exchange(m_page, static_cast<int>(lParam));
		case TBM_GETPAGESIZE: return Page();
		case TBM_SETLINESIZE: return std::exchange(m_line, static_cast<int>(lParam));
		case TBM_GETLINESIZE: return m_line;
		case TBM_SETTICFREQ: m_every = std::max(1, static_cast<int>(wParam)); m_auto = true; Refresh(); return 0;
		case TBM_SETTIC:
			if(static_cast<int>(lParam) < m_low || static_cast<int>(lParam) > m_high)
				return FALSE;
			m_ticks.push_back(static_cast<int>(lParam));
			Refresh();
			return TRUE;
		case TBM_CLEARTICS: m_ticks.clear(); m_auto = false; Refresh(); return 0;
		case TBM_GETNUMTICS: return (win.style & TBS_NOTICKS) ? 0 : static_cast<LRESULT>(Ticks().size()) + 2;
		case TBM_GETTIC: { const auto ticks = Ticks(); return wParam < ticks.size() ? ticks[wParam] : -1; }
		case TBM_GETTICPOS: { const auto ticks = Ticks(); return wParam < ticks.size() ? PointOf(ticks[wParam]) : -1; }
		case TBM_SETSEL: m_selection[0] = static_cast<short>(LOWORD(lParam)); m_selection[1] = static_cast<short>(HIWORD(lParam)); Refresh(); return 0;
		case TBM_SETSELSTART: m_selection[0] = static_cast<int>(lParam); Refresh(); return 0;
		case TBM_SETSELEND: m_selection[1] = static_cast<int>(lParam); Refresh(); return 0;
		case TBM_GETSELSTART: return m_selection[0];
		case TBM_GETSELEND: return m_selection[1];
		case TBM_CLEARSEL: m_selection[0] = m_selection[1] = -1; Refresh(); return 0;
		case TBM_GETTHUMBRECT: *reinterpret_cast<RECT *>(lParam) = R(ThumbRect()); return 0;
		case TBM_GETCHANNELRECT:
		{
			// Для вертикального системный элемент отдаёт прямоугольник, как если бы он лежал на боку
			const QRect channel = ChannelRect();
			*reinterpret_cast<RECT *>(lParam) = R(Vertical() ? QRect(channel.y(), channel.x(), channel.height(), channel.width()) : channel);
			return 0;
		}
		case TBM_GETTHUMBLENGTH: return ThumbLength();
		case TBM_SETTHUMBLENGTH: return 0;
		case TBM_SETBUDDY: case TBM_GETBUDDY: return 0;
		case TBM_SETTOOLTIPS: case TBM_GETTOOLTIPS: return 0;

		case WM_GETDLGCODE: return DLGC_WANTARROWS;
		case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: Press(Unpack(lParam)); return 0;
		case WM_MOUSEMOVE:
			m_last = Unpack(lParam);
			if(m_drag)
				DragTo(m_last);
			else
				Refresh();
			return 0;
		case WM_MOUSELEAVE: Refresh(); return 0;
		case WM_LBUTTONUP: Release(); return 0;
		case WM_CAPTURECHANGED:
			if(m_drag || m_paging)
			{
				m_drag = false;
				m_paging = 0;
				QS_KillTimer(win.hwnd, 1);
				Refresh();
			}
			return 0;
		case WM_TIMER:
			if(m_paging)
			{
				QS_SetTimer(win.hwnd, 1, 60, nullptr);
				PageStep();
				return 0;
			}
			break;
		case WM_MOUSEWHEEL:
		{
			if(!WheelMayChange(Focused()))
				break;
			static int rest = 0;
			rest += GET_WHEEL_DELTA_WPARAM(wParam);
			const int notches = rest / WHEEL_DELTA;
			rest -= notches * WHEEL_DELTA;
			if(!notches)
				return 0;
			// От себя — больше: вертикальный ползунок вверх, горизонтальный вправо
			const int side = Vertical() || Reversed() ? -1 : 1;
			const int next = Bound(m_pos + side * notches * std::max(1, (m_high - m_low) / 50));
			if(next != m_pos)
			{
				m_pos = next;
				Refresh();
				Tell(TB_THUMBPOSITION, m_pos);
			}
			return 0;
		}
		case WM_KEYDOWN: Key(wParam); return 0;
		case WM_KEYUP:
			if(IsKey(wParam))
				Tell(TB_ENDTRACK, 0);
			return 0;
		}
		return Control::Proc(message, wParam, lParam);
	}

	bool Transparent() const override { return true; }
	void StyleChanged(DWORD) override { Refresh(); }

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const bool enabled = win.Enabled(), vertical = Vertical();
		const GivenColors given = AskColors(win, WM_CTLCOLORSTATIC);
		p.fillRect(Rect(), given.back);
		const QRect channel = ChannelRect(), thumb = ThumbRect();
		// Дорожка тоньше системной, но по той же середине
		const QRect line = vertical ? QRect(channel.x() + channel.width() / 2 - 1, channel.y(), 3, channel.height()) : QRect(channel.x(), channel.y() + channel.height() / 2 - 1, channel.width(), 3);
		p.fillRect(line, enabled ? c.track : (c.dark ? QColor(44, 47, 53) : c.track));
		if((win.style & TBS_ENABLESELRANGE) && m_selection[1] > m_selection[0])
		{
			const int from = PointOf(m_selection[0]), to = PointOf(m_selection[1]);
			p.fillRect(vertical ? QRect(line.x(), from, line.width(), to - from) : QRect(from, line.y(), to - from, line.height()), c.accent);
		}
		if(!(win.style & TBS_NOTICKS))
		{
			std::vector<int> ticks = Ticks();
			ticks.push_back(m_low);
			ticks.push_back(m_high);
			const bool first = (win.style & (TBS_BOTH | TBS_TOP)) != 0, second = (win.style & TBS_BOTH) || !(win.style & TBS_TOP);
			for(const int tick : ticks)
			{
				const int at = PointOf(tick);
				if(first)
					p.fillRect(vertical ? QRect(thumb.x() - 5, at, 3, 1) : QRect(at, thumb.y() - 5, 1, 3), c.tick);
				if(second)
					p.fillRect(vertical ? QRect(thumb.x() + thumb.width() + 2, at, 3, 1) : QRect(at, thumb.y() + thumb.height() + 2, 1, 3), c.tick);
			}
		}
		const bool hot = Hot(win) && thumb.contains(m_last);
		const QColor fill = !enabled ? (c.dark ? QColor(58, 62, 70) : QColor(204, 204, 204)) : m_drag ? c.accentHot : hot ? (c.dark ? QColor(98, 120, 146) : c.accentHot) : (c.dark ? QColor(80, 98, 120) : c.accent);
		FillPanel(p, thumb, fill, QColor(), 2);
		if(Focused() && ShowCues())
			PaintFocus(p, Rect());
	}

private:
	bool Vertical() const { return (win.style & TBS_VERT) != 0; }
	bool Reversed() const { return (win.style & TBS_REVERSED) != 0; }
	int Page() const { return m_page > 0 ? m_page : (m_high - m_low) / 5; }
	int Bound(int pos) const { return std::clamp(pos, m_low, std::max(m_low, m_high)); }

	void SetRange(int low, int high)
	{
		m_low = low;
		m_high = high;
		m_pos = Bound(m_pos);
		Refresh();
	}

	// Размеры сняты с системного элемента: от них зависит, где под указателем какое значение
	int Across() const { return Vertical() ? Size().width() : Size().height(); }
	int Along() const { return Vertical() ? Size().height() : Size().width(); }
	int ThumbLength() const
	{
		const int across = Across();
		if(win.style & TBS_BOTH)
			return across < Scale(23) ? std::max(4, across - 6) : Scale(22);
		return std::clamp(across - ((win.style & TBS_NOTICKS) ? 4 : 7), 4, Scale(19));
	}
	int ThumbWidth() const
	{
		const int length = ThumbLength();
		return (win.style & TBS_BOTH) ? ((length / 2) | 1) : std::max(2, 11 * length / 19);
	}
	int ThumbOffset() const { return ((win.style & (TBS_BOTH | TBS_TOP)) && !(win.style & TBS_NOTICKS)) ? Scale(10) : 2; }

	QRect ChannelRect() const
	{
		const int width = ThumbWidth(), start = (width + 1) / 2 + 2, end = Along() - width / 2 - 3;
		const int side = ThumbOffset() + ThumbLength() / 2 - ((win.style & TBS_BOTH) ? 2 : 3);
		return Vertical() ? QRect(side, start, 4, std::max(0, end - start)) : QRect(start, side, std::max(0, end - start), 4);
	}

	QRect ThumbRect() const
	{
		const QRect channel = ChannelRect();
		const int width = ThumbWidth(), length = ThumbLength(), offset = ThumbOffset();
		const int start = Vertical() ? channel.y() : channel.x(), travel = std::max(0, (Vertical() ? channel.height() : channel.width()) - width);
		int at = m_high > m_low ? ::MulDiv(m_pos - m_low, travel, m_high - m_low) : 0;
		if(Reversed())
			at = travel - at;
		return Vertical() ? QRect(offset, start + at, length, width) : QRect(start + at, offset, width, length);
	}

	// Середина бегунка при таком значении
	int PointOf(int pos) const
	{
		const QRect channel = ChannelRect();
		const int width = ThumbWidth(), start = Vertical() ? channel.y() : channel.x(), travel = std::max(0, (Vertical() ? channel.height() : channel.width()) - width);
		int at = m_high > m_low ? ::MulDiv(pos - m_low, travel, m_high - m_low) : 0;
		if(Reversed())
			at = travel - at;
		return start + width / 2 + at;
	}

	int ValueAt(int point) const
	{
		const QRect channel = ChannelRect();
		const int width = ThumbWidth(), start = Vertical() ? channel.y() : channel.x(), travel = std::max(1, (Vertical() ? channel.height() : channel.width()) - width);
		int at = std::clamp(point - start, 0, travel);
		if(Reversed())
			at = travel - at;
		return Bound(m_low + ::MulDiv(at, m_high - m_low, travel));
	}

	std::vector<int> Ticks() const
	{
		std::vector<int> ticks = m_ticks;
		if((win.style & TBS_AUTOTICKS) && m_auto)
		{
			// Чаще, чем через точку, рисовать незачем
			const int step = std::max(m_every, (m_high - m_low) / std::max(1, Along()));
			for(int tick = m_low + step; tick < m_high; tick += step)
				ticks.push_back(tick);
		}
		return ticks;
	}

	void Tell(UINT code, int pos) const
	{
		if(win.parent)
			Send(win.parent, Vertical() ? WM_VSCROLL : WM_HSCROLL, MAKEWPARAM(code, static_cast<WORD>(pos)), reinterpret_cast<LPARAM>(win.hwnd));
	}

	void MoveBy(int by, UINT code)
	{
		m_pos = Bound(m_pos + by);
		Refresh();
		Tell(code, 0);
	}

	static bool IsKey(WPARAM key) { return key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN || key == VK_PRIOR || key == VK_NEXT || key == VK_HOME || key == VK_END; }

	void Key(WPARAM key)
	{
		const int side = (win.style & TBS_DOWNISLEFT) ? -1 : 1;
		switch(key)
		{
		case VK_LEFT: MoveBy(-m_line, TB_LINEUP); break;
		case VK_RIGHT: MoveBy(m_line, TB_LINEDOWN); break;
		case VK_UP: MoveBy(-m_line * side, side > 0 ? TB_LINEUP : TB_LINEDOWN); break;
		case VK_DOWN: MoveBy(m_line * side, side > 0 ? TB_LINEDOWN : TB_LINEUP); break;
		case VK_PRIOR: MoveBy(-Page(), TB_PAGEUP); break;
		case VK_NEXT: MoveBy(Page(), TB_PAGEDOWN); break;
		case VK_HOME: MoveBy(m_low - m_pos, TB_TOP); break;
		case VK_END: MoveBy(m_high - m_pos, TB_BOTTOM); break;
		}
	}

	void Press(QPoint point)
	{
		const HWND wnd = win.hwnd;
		m_last = point;
		if(G().focus != &win)
			QS_SetFocus(wnd);
		if(!W(wnd))
			return;
		QS_SetCapture(wnd);
		const QRect thumb = ThumbRect();
		if(thumb.contains(point))
		{
			m_drag = true;
			m_grab = Vertical() ? point.y() - thumb.y() : point.x() - thumb.x();
			Refresh();
			return;
		}
		const int value = ValueAt((Vertical() ? point.y() : point.x()) - ThumbWidth() / 2);
		m_paging = value < m_pos ? -1 : 1;
		QS_SetTimer(wnd, 1, 400, nullptr);
		PageStep();
	}

	void PageStep()
	{
		const int value = ValueAt((Vertical() ? m_last.y() : m_last.x()) - ThumbWidth() / 2);
		if(ThumbRect().contains(m_last) || (m_paging < 0 ? value >= m_pos : value <= m_pos))
			return;
		MoveBy(m_paging * Page(), m_paging < 0 ? TB_PAGEUP : TB_PAGEDOWN);
	}

	void DragTo(QPoint point)
	{
		const int value = ValueAt((Vertical() ? point.y() : point.x()) - m_grab);
		if(value == m_pos)
			return;
		m_pos = value;
		m_moved = true;
		Refresh();
		Tell(TB_THUMBTRACK, m_pos);
	}

	void Release()
	{
		const HWND wnd = win.hwnd;
		const bool drag = std::exchange(m_drag, false), paging = std::exchange(m_paging, 0) != 0;
		QS_KillTimer(wnd, 1);
		if(G().capture == &win)
			QS_ReleaseCapture();
		if(!W(wnd))
			return;
		Refresh();
		if(drag && std::exchange(m_moved, false))
			Tell(TB_THUMBPOSITION, m_pos);
		if(W(wnd) && (drag || paging))
			Tell(TB_ENDTRACK, 0);
	}

	int m_low = 0, m_high = 100, m_pos = 0, m_page = 0, m_line = 1, m_every = 1, m_grab = 0, m_paging = 0;
	int m_selection[2] = {-1, -1};
	bool m_auto = true, m_drag = false, m_moved = false;
	std::vector<int> m_ticks;
	QPoint m_last{-1, -1};
};

/////////////////////////////////////////////////////////////////////////////
// Spin buttons

class UpDown : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case WM_CREATE:
			if(win.style & UDS_AUTOBUDDY)
			{
				SetBuddy(QS_GetWindow(win.hwnd, GW_HWNDPREV));
				ShowText();
			}
			return 0;
		case UDM_SETBUDDY: { const HWND old = m_buddy; SetBuddy(reinterpret_cast<HWND>(wParam)); return reinterpret_cast<LRESULT>(old); }
		case UDM_GETBUDDY: return reinterpret_cast<LRESULT>(m_buddy);
		case UDM_SETRANGE: m_high = static_cast<short>(LOWORD(lParam)); m_low = static_cast<short>(HIWORD(lParam)); return 0;
		case UDM_GETRANGE: return MAKELRESULT(m_high, m_low);
		case UDM_SETRANGE32: m_low = static_cast<int>(wParam); m_high = static_cast<int>(lParam); return 0;
		case UDM_GETRANGE32:
			if(wParam) *reinterpret_cast<int *>(wParam) = m_low;
			if(lParam) *reinterpret_cast<int *>(lParam) = m_high;
			return 0;
		case UDM_SETPOS: case UDM_SETPOS32:
		{
			ReadText();
			const int old = m_pos;
			m_pos = Bound(message == UDM_SETPOS ? static_cast<short>(LOWORD(lParam)) : static_cast<int>(lParam));
			ShowText();
			return old;
		}
		case UDM_GETPOS: { const bool good = ReadText(); return MAKELRESULT(static_cast<WORD>(m_pos), good ? 0 : 1); }
		case UDM_GETPOS32: { const bool good = ReadText(); if(lParam) *reinterpret_cast<BOOL *>(lParam) = !good; return m_pos; }
		case UDM_SETBASE: { const int old = m_base; if(wParam == 10 || wParam == 16) { m_base = static_cast<int>(wParam); ShowText(); return old; } return 0; }
		case UDM_GETBASE: return m_base;
		case UDM_SETACCEL:
			m_accel.assign(reinterpret_cast<const UDACCEL *>(lParam), reinterpret_cast<const UDACCEL *>(lParam) + wParam);
			return TRUE;
		case UDM_GETACCEL:
			for(size_t i = 0; i < std::min<size_t>(wParam, m_accel.size()); i++)
				reinterpret_cast<UDACCEL *>(lParam)[i] = m_accel[i];
			return static_cast<LRESULT>(m_accel.size());
		case UDM_SETUNICODEFORMAT: case UDM_GETUNICODEFORMAT: return TRUE;

		case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
		{
			const HWND wnd = win.hwnd;
			if(m_buddy && G().focus != W(m_buddy))
				QS_SetFocus(m_buddy);
			if(!W(wnd))
				return 0;
			m_pressed = PartAt(Unpack(lParam));
			m_time.start();
			QS_SetCapture(wnd);
			QS_SetTimer(wnd, 1, 500, nullptr);
			Refresh();
			Step(m_pressed, true);
			return 0;
		}
		case WM_MOUSEMOVE:
			if(!m_pressed)
				Refresh();
			return 0;
		case WM_TIMER:
			if(m_pressed)
			{
				QS_SetTimer(win.hwnd, 1, 50, nullptr);
				if(PartAt(CursorPos() - win.Origin()) == m_pressed || G().quiet)
					Step(m_pressed, true);
				return 0;
			}
			break;
		case WM_LBUTTONUP: case WM_CAPTURECHANGED:
			if(!std::exchange(m_pressed, 0))
				return 0;
			QS_KillTimer(win.hwnd, 1);
			if(message == WM_LBUTTONUP && G().capture == &win)
				QS_ReleaseCapture();
			Refresh();
			Tell(SB_ENDSCROLL);
			return 0;
		case WM_MOUSEWHEEL:
			if(!WheelMayChange(m_buddy && QS_GetFocus() == m_buddy))
				break;
			Wheel(wParam);
			return 0;
		case WM_KEYDOWN:
			if((win.style & UDS_ARROWKEYS) && (wParam == VK_UP || wParam == VK_DOWN))
			{
				Step(wParam == VK_UP ? 1 : -1, false);
				return 0;
			}
			break;
		case WM_ENABLE: Refresh(); return 0;
		case WM_DESTROY:
			if(W(m_buddy))
				QS_RemoveWindowSubclass(m_buddy, BuddyProc, reinterpret_cast<UINT_PTR>(this));
			break;
		}
		return Control::Proc(message, wParam, lParam);
	}

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const bool enabled = win.Enabled(), across = (win.style & UDS_HORZ) != 0;
		// Рядом с полем счётчик выглядит его продолжением: та же заливка, без отдельной рамки
		const Win *buddy = W(m_buddy);
		const QRect rect = Rect();
		const QPoint mouse = CursorPos() - win.Origin();
		const int hot = Hot(win) && enabled ? PartAt(mouse) : 0;
		if(buddy)
		{
			const bool live = enabled && buddy->Enabled(), focused = buddy->control && buddy->control->Focused();
			const QColor own = buddy->control ? buddy->control->Backdrop() : QColor();
			p.save();
			p.fillRect(rect, c.face);
			p.setClipRect(rect);
			FillPanel(p, rect.adjusted(-Scale(8), 0, 0, 0), own.isValid() ? own : live ? c.field : c.off, focused ? c.accent : buddy->Enabled() ? c.border : c.offBorder, 3, 6);
			p.restore();
		} else
		{
			FillPanel(p, rect, enabled ? c.button : c.off, enabled ? c.buttonBorder : c.offBorder, 2);
		}
		for(const int part : {1, -1})
		{
			const QRect half = PartRect(part);
			if(m_pressed == part || (!m_pressed && hot == part))
				p.fillRect(half.adjusted(1, 1, -1, -1), m_pressed == part ? c.buttonDown : c.buttonHot);
			PaintChevron(p, half, across ? (part > 0 ? 3 : 2) : (part > 0 ? 1 : 0), enabled ? (hot == part || m_pressed == part ? c.text : c.arrow) : (c.dark ? QColor(70, 74, 82) : c.arrowOff), Scale(6));
		}
	}

private:
	int Bound(int pos) const { return std::clamp(pos, std::min(m_low, m_high), std::max(m_low, m_high)); }

	QRect PartRect(int part) const
	{
		const QSize size = Size();
		if(win.style & UDS_HORZ)
			return part > 0 ? QRect(size.width() / 2, 0, size.width() - size.width() / 2, size.height()) : QRect(0, 0, size.width() / 2, size.height());
		return part > 0 ? QRect(0, 0, size.width(), size.height() / 2) : QRect(0, size.height() / 2, size.width(), size.height() - size.height() / 2);
	}
	int PartAt(QPoint point) const { return PartRect(1).contains(point) ? 1 : PartRect(-1).contains(point) ? -1 : 0; }

	void SetBuddy(HWND buddy)
	{
		if(W(m_buddy))
			QS_RemoveWindowSubclass(m_buddy, BuddyProc, reinterpret_cast<UINT_PTR>(this));
		m_buddy = W(buddy) ? buddy : nullptr;
		if(!m_buddy)
			return;
		QS_SetWindowSubclass(m_buddy, BuddyProc, reinterpret_cast<UINT_PTR>(this), 0);
		if(!(win.style & (UDS_ALIGNLEFT | UDS_ALIGNRIGHT)))
			return;
		// Поле уступает место, счётчик накрывает его рамку
		const Win &field = *W(m_buddy);
		QRect rect = field.rect;
		const int edge = (field.exStyle & WS_EX_CLIENTEDGE) ? 2 : (field.style & WS_BORDER) ? 1 : 0, width = Metric(SM_CXVSCROLL) - 1 + edge;
		const int left = rect.x(), right = rect.x() + rect.width();
		if(win.style & UDS_ALIGNLEFT)
		{
			QS_SetWindowPos(m_buddy, nullptr, left + width - edge, rect.y(), rect.width() - width + edge, rect.height(), SWP_NOZORDER | SWP_NOACTIVATE);
			QS_SetWindowPos(win.hwnd, nullptr, left, rect.y(), width, rect.height(), SWP_NOZORDER | SWP_NOACTIVATE);
		} else
		{
			QS_SetWindowPos(m_buddy, nullptr, left, rect.y(), rect.width() - width + edge, rect.height(), SWP_NOZORDER | SWP_NOACTIVATE);
			QS_SetWindowPos(win.hwnd, nullptr, right - width, rect.y(), width, rect.height(), SWP_NOZORDER | SWP_NOACTIVATE);
		}
	}

	void ShowText()
	{
		if(!(win.style & UDS_SETBUDDYINT) || !W(m_buddy))
			return;
		wchar_t text[32];
		if(m_base == 16)
		{
			::wsprintfW(text, L"0x%04X", m_pos);
		} else
		{
			::wsprintfW(text, L"%d", m_pos);
			if(!(win.style & UDS_NOTHOUSANDS) && std::abs(m_pos) >= 1000)
			{
				wchar_t separator[8]{};
				::GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_STHOUSAND, separator, static_cast<int>(std::size(separator)));
				std::wstring grouped = text;
				for(int i = static_cast<int>(grouped.size()) - 3; i > (m_pos < 0 ? 1 : 0); i -= 3)
					grouped.insert(static_cast<size_t>(i), separator);
				::lstrcpynW(text, grouped.c_str(), static_cast<int>(std::size(text)));
			}
		}
		wchar_t now[32]{};
		QS_GetWindowText(m_buddy, now, static_cast<int>(std::size(now)));
		if(::lstrcmpW(now, text))
			QS_SetWindowText(m_buddy, text);
	}

	// Положение берётся из поля: пустое поле — ноль, число вне пределов подтягивается к ближайшему краю,
	// а непонятный текст оставляет всё как было. Ответ — годилось ли то, что в поле.
	bool ReadText()
	{
		if(!(win.style & UDS_SETBUDDYINT) || !W(m_buddy))
			return false;
		wchar_t text[64]{}, separator[8]{};
		QS_GetWindowText(m_buddy, text, static_cast<int>(std::size(text)));
		::GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_STHOUSAND, separator, static_cast<int>(std::size(separator)));
		const wchar_t *c = text;
		const bool negative = m_base == 10 && *c == L'-';
		if(negative)
			c++;
		if(m_base == 16)
		{
			if(*c == L'0' && (c[1] == L'x' || c[1] == L'X'))
				c++;
			if(*c == L'x' || *c == L'X')
				c++;
		}
		long long value = 0;
		for(; *c; c++)
		{
			if(m_base == 10 && separator[0] && *c == separator[0])
				continue;
			const int digit = (*c >= L'0' && *c <= L'9') ? *c - L'0' : (m_base == 16 && *c >= L'a' && *c <= L'f') ? *c - L'a' + 10 : (m_base == 16 && *c >= L'A' && *c <= L'F') ? *c - L'A' + 10 : -1;
			if(digit < 0)
				return false;
			value = std::min<long long>(value * m_base + digit, std::numeric_limits<int>::max());
		}
		m_pos = Bound(static_cast<int>(negative ? -value : value));
		return m_pos == (negative ? -value : value);
	}

	void Tell(UINT code) const
	{
		if(win.parent)
			Send(win.parent, (win.style & UDS_HORZ) ? WM_HSCROLL : WM_VSCROLL, MAKEWPARAM(code, static_cast<WORD>(m_pos)), reinterpret_cast<LPARAM>(win.hwnd));
	}

	void Step(int direction, bool held)
	{
		if(!direction)
			return;
		const HWND wnd = win.hwnd;
		ReadText();
		int by = 1;
		if(held)
		{
			const int seconds = static_cast<int>(m_time.elapsed() / 1000);
			for(const UDACCEL &accel : m_accel)
			{
				if(seconds >= static_cast<int>(accel.nSec))
					by = static_cast<int>(accel.nInc);
			}
		} else if(!m_accel.empty())
		{
			by = static_cast<int>(m_accel[0].nInc);
		}
		NMUPDOWN info{};
		info.iPos = m_pos;
		info.iDelta = direction * by * (m_high >= m_low ? 1 : -1);
		if(Notify(info.hdr, UDN_DELTAPOS) || !W(wnd))
			return;
		int next = m_pos + info.iDelta;
		const int least = std::min(m_low, m_high), most = std::max(m_low, m_high);
		if(next < least)
			next = (win.style & UDS_WRAP) ? most : least;
		else if(next > most)
			next = (win.style & UDS_WRAP) ? least : most;
		m_pos = next;
		ShowText();
		if(W(wnd))
			Tell(SB_THUMBPOSITION);
	}

	void Wheel(WPARAM wParam)
	{
		m_wheel += GET_WHEEL_DELTA_WPARAM(wParam);
		const HWND wnd = win.hwnd;
		for(; m_wheel >= WHEEL_DELTA && W(wnd); m_wheel -= WHEEL_DELTA)
			Step(1, false);
		if(!W(wnd))
			return;
		for(; m_wheel <= -WHEEL_DELTA && W(wnd); m_wheel += WHEEL_DELTA)
			Step(-1, false);
	}

	static LRESULT CALLBACK BuddyProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
	{
		auto *self = reinterpret_cast<UpDown *>(id);
		switch(message)
		{
		case WM_KEYDOWN:
			if((self->win.style & UDS_ARROWKEYS) && (wParam == VK_UP || wParam == VK_DOWN) && self->win.Enabled())
			{
				self->Step(wParam == VK_UP ? 1 : -1, false);
				return 0;
			}
			break;
		case WM_MOUSEWHEEL:
			if((self->win.style & UDS_ARROWKEYS) && self->win.Enabled() && WheelMayChange(QS_GetFocus() == wnd))
			{
				// Фокус не нужен и не меняется: номер листают наведя мышь, а клавиатура тем временем играет
				self->Wheel(wParam);
				return 0;
			}
			break;
		case WM_ENABLE: case WM_SETFOCUS: case WM_KILLFOCUS: case EM_SETREADONLY:
			self->Refresh();  // рамка и заливка — как у поля
			break;
		case WM_NCDESTROY:
			self->m_buddy = nullptr;
			QS_RemoveWindowSubclass(wnd, BuddyProc, id);
			break;
		}
		return QS_DefSubclassProc(wnd, message, wParam, lParam);
	}

	HWND m_buddy = nullptr;
	int m_low = 100, m_high = 0, m_pos = 0, m_base = 10, m_pressed = 0, m_wheel = 0;
	std::vector<UDACCEL> m_accel{{0, 1}, {2, 5}, {5, 20}};
	QElapsedTimer m_time;
};

/////////////////////////////////////////////////////////////////////////////
// Progress bar

class Progress : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case PBM_SETRANGE: m_low = LOWORD(lParam); m_high = HIWORD(lParam); Refresh(); return 0;
		case PBM_SETRANGE32: m_low = static_cast<int>(wParam); m_high = static_cast<int>(lParam); m_pos = std::clamp(m_pos, m_low, std::max(m_low, m_high)); Refresh(); return 0;
		case PBM_GETRANGE:
			if(lParam)
				*reinterpret_cast<PBRANGE *>(lParam) = {m_low, m_high};
			return wParam ? m_low : m_high;
		case PBM_SETPOS: return SetPos(static_cast<int>(wParam));
		case PBM_DELTAPOS: return SetPos(m_pos + static_cast<int>(wParam));
		case PBM_GETPOS: return m_pos;
		case PBM_SETSTEP: return std::exchange(m_step, static_cast<int>(wParam));
		case PBM_STEPIT: return SetPos(m_pos + m_step);
		case PBM_SETMARQUEE:
			m_running = wParam != 0;
			if(m_running)
				QS_SetTimer(win.hwnd, 1, 30, nullptr);
			else
				QS_KillTimer(win.hwnd, 1);
			Refresh();
			return TRUE;
		case WM_TIMER: m_phase += 4; Refresh(); return 0;
		case PBM_SETSTATE: case PBM_GETSTATE: return PBST_NORMAL;
		case PBM_SETBARCOLOR: case PBM_SETBKCOLOR: return CLR_DEFAULT;
		}
		return Control::Proc(message, wParam, lParam);
	}

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const QRect rect = Rect(), inside = rect.adjusted(1, 1, -1, -1);
		FillPanel(p, rect, c.track, c.dark ? c.border : c.track, 2);
		QRect bar;
		if((win.style & PBS_MARQUEE) || m_running)
		{
			const int width = std::max(Scale(30), inside.width() / 4);
			bar = QRect(inside.x() - width + m_phase % (inside.width() + width), inside.y(), width, inside.height()).intersected(inside);
		} else if(m_high > m_low)
		{
			bar = inside;
			bar.setWidth(::MulDiv(inside.width(), m_pos - m_low, m_high - m_low));
		}
		if(bar.width() > 0)
			p.fillRect(bar, c.accent);
	}

private:
	int SetPos(int pos)
	{
		pos = std::clamp(pos, m_low, std::max(m_low, m_high));
		const int old = std::exchange(m_pos, pos);
		if(old != pos)
			Refresh();
		return old;
	}

	int m_low = 0, m_high = 100, m_pos = 0, m_step = 10, m_phase = 0;
	bool m_running = false;
};

/////////////////////////////////////////////////////////////////////////////
// Tabs

class Tabs : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		const int index = static_cast<int>(wParam), count = static_cast<int>(m_items.size());
		const bool valid = index >= 0 && index < count;
		switch(message)
		{
		case TCM_INSERTITEMW:
		{
			const int place = std::clamp(index, 0, count);
			m_items.insert(m_items.begin() + place, Item{});
			Assign(m_items[place], *reinterpret_cast<const TCITEMW *>(lParam));
			if(m_current < 0)
				m_current = 0;
			else if(m_current >= place)
				m_current++;
			Layout();
			return place;
		}
		case TCM_SETITEMW:
			if(!valid)
				return FALSE;
			Assign(m_items[index], *reinterpret_cast<const TCITEMW *>(lParam));
			Layout();
			return TRUE;
		case TCM_GETITEMW:
		{
			if(!valid)
				return FALSE;
			auto &item = *reinterpret_cast<TCITEMW *>(lParam);
			if((item.mask & TCIF_TEXT) && item.pszText) SendText(m_items[index].text, item.cchTextMax, reinterpret_cast<LPARAM>(item.pszText));
			if(item.mask & TCIF_IMAGE) item.iImage = m_items[index].image;
			if(item.mask & TCIF_PARAM) item.lParam = m_items[index].data;
			if(item.mask & TCIF_STATE) item.dwState = index == m_current ? TCIS_BUTTONPRESSED : 0;
			return TRUE;
		}
		case TCM_DELETEITEM:
			if(!valid)
				return FALSE;
			m_items.erase(m_items.begin() + index);
			if(m_current == index)
				m_current = -1;
			else if(m_current > index)
				m_current--;
			Layout();
			return TRUE;
		case TCM_DELETEALLITEMS: m_items.clear(); m_current = -1; Layout(); return TRUE;
		case TCM_GETITEMCOUNT: return count;
		case TCM_GETCURSEL: return m_current;
		case TCM_GETCURFOCUS: return m_current;
		case TCM_SETCURSEL:
		{
			if(index < -1 || index >= count)
				return -1;
			const int old = std::exchange(m_current, index);
			if(old != index)
				Layout();
			return old;
		}
		case TCM_SETCURFOCUS: Choose(index); return 0;
		case TCM_GETITEMRECT:
			if(!valid)
				return FALSE;
			*reinterpret_cast<RECT *>(lParam) = R(m_items[index].rect);
			return TRUE;
		case TCM_HITTEST:
		{
			auto &info = *reinterpret_cast<TCHITTESTINFO *>(lParam);
			const int at = At(Q(info.pt));
			info.flags = at < 0 ? TCHT_NOWHERE : TCHT_ONITEM;
			return at;
		}
		case TCM_ADJUSTRECT:
		{
			auto &rect = *reinterpret_cast<RECT *>(lParam);
			const int top = 2 + m_rows * RowHeight() + 2;
			if(wParam)
				rect.left -= 4, rect.right += 4, rect.top -= top, rect.bottom += 4;
			else
				rect.left += 4, rect.right -= 4, rect.top += top, rect.bottom -= 4;
			return 0;
		}
		case TCM_GETROWCOUNT: return m_rows;
		case TCM_SETPADDING: m_padding = QSize(LOWORD(lParam), HIWORD(lParam)); Layout(); return 0;
		case TCM_SETITEMSIZE:
		{
			const LRESULT old = MAKELRESULT(m_fixed.width(), RowHeight());
			m_fixed = QSize(LOWORD(lParam), HIWORD(lParam));
			Layout();
			return old;
		}
		case TCM_SETMINTABWIDTH: m_least = static_cast<int>(lParam); Layout(); return 0;
		case TCM_SETIMAGELIST:
		{
			const HIMAGELIST old = std::exchange(m_images, reinterpret_cast<HIMAGELIST>(lParam));
			Layout();
			return reinterpret_cast<LRESULT>(old);
		}
		case TCM_GETIMAGELIST: return reinterpret_cast<LRESULT>(m_images);
		case TCM_SETEXTENDEDSTYLE: case TCM_GETEXTENDEDSTYLE: case TCM_GETTOOLTIPS: case TCM_SETTOOLTIPS: return 0;

		case WM_SETFONT: Control::Proc(message, wParam, lParam); Layout(); return 0;
		case WM_SIZE: Layout(); return 0;
		case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
		case WM_NCHITTEST: return (win.parent && At(Unpack(lParam) - win.Origin()) < 0 && Rect().contains(Unpack(lParam) - win.Origin())) ? HTTRANSPARENT : HTCLIENT;
		case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
		{
			const int at = At(Unpack(lParam));
			const HWND wnd = win.hwnd;
			if(at >= 0)
			{
				if(at == m_current)
				{
					if(!(win.style & TCS_FOCUSNEVER))
						QS_SetFocus(wnd);
				} else
				{
					Choose(at);
				}
			}
			if(W(wnd))
				Notify(NM_CLICK);
			return 0;
		}
		case WM_RBUTTONUP:
			if(!Notify(NM_RCLICK))
				return Default(message, wParam, lParam);
			return 0;
		case WM_MOUSEMOVE:
		{
			const int at = At(Unpack(lParam));
			if(at != m_hot)
			{
				m_hot = at;
				Refresh();
			}
			TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, win.hwnd, 0};
			QS_TrackMouseEvent(&track);
			return 0;
		}
		case WM_MOUSELEAVE:
			m_hot = -1;
			Refresh();
			return 0;
		case WM_KEYDOWN:
			if(wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_HOME || wParam == VK_END)
			{
				const int next = wParam == VK_HOME ? 0 : wParam == VK_END ? count - 1 : m_current + (wParam == VK_LEFT ? -1 : 1);
				if(next >= 0 && next < count)
					Choose(next);
				return 0;
			}
			break;
		}
		return Control::Proc(message, wParam, lParam);
	}

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		p.fillRect(Rect(), c.face);
		const int top = 2 + m_rows * RowHeight();
		// Рамка страницы: выбранная вкладка в ней разрывает верхнюю черту
		const QRect page(0, top, Size().width(), Size().height() - top);
		const QColor line = c.dark ? c.border : QColor(217, 217, 217), body = c.page;
		if(page.height() > 4)
		{
			p.fillRect(page, line);
			p.fillRect(page.adjusted(1, 1, -1, -1), body);
		} else
		{
			p.fillRect(QRect(0, top, Size().width(), 1), line);
		}
		for(int pass = 0; pass < 2; pass++)
		{
			for(int i = 0; i < static_cast<int>(m_items.size()); i++)
			{
				const bool selected = i == m_current;
				if(selected != (pass == 1))
					continue;
				const Item &item = m_items[i];
				QRect rect = item.rect;
				if(selected)
				{
					rect.adjust(i ? -1 : 0, -2, 0, 1);
					p.fillRect(rect, line);
					p.fillRect(rect.adjusted(1, 0, -1, 0), c.dark ? QColor(46, 52, 61) : body);
					p.fillRect(QRect(rect.x(), rect.y(), rect.width(), 2), c.accent);
				} else
				{
					p.fillRect(rect, line);
					p.fillRect(rect.adjusted(i ? 0 : 1, 1, -1, 0), i == m_hot ? c.buttonHot : (c.dark ? QColor(38, 41, 47) : QColor(240, 240, 240)));
				}
				QRect text = item.rect;
				const int imageWidth = m_images && item.image >= 0 ? ListImageSize(m_images).width() : 0;
				if(imageWidth)
				{
					const QImage image = ListImage(m_images, item.image);
					const int gap = Scale(4), need = imageWidth + (item.text.empty() ? 0 : gap + item.width), left = text.x() + (text.width() - need) / 2;
					p.drawImage(QPoint(left, text.y() + (text.height() - image.height()) / 2), image);
					text.setLeft(left + imageWidth + gap);
				}
				DrawLabel(p, text, item.text, (imageWidth ? DT_LEFT : DT_CENTER) | DT_SINGLELINE | DT_VCENTER | DT_NOCLIP, selected ? c.text : (c.dark ? QColor(170, 176, 186) : c.text));
				if(selected && Focused() && ShowCues())
					PaintFocus(p, item.rect.adjusted(2, 2, -2, -1));
			}
		}
	}

private:
	struct Item
	{
		std::wstring text;
		int image = -1, width = 0;
		LPARAM data = 0;
		QRect rect;
	};

	static void Assign(Item &item, const TCITEMW &source)
	{
		if((source.mask & TCIF_TEXT) && source.pszText) item.text = source.pszText;
		if(source.mask & TCIF_IMAGE) item.image = source.iImage;
		if(source.mask & TCIF_PARAM) item.data = source.lParam;
	}

	int RowHeight() const
	{
		if(m_fixed.height() > 0)
			return m_fixed.height();
		return std::max(TextHeight() + 2 * m_padding.height() - 1, m_images ? ListImageSize(m_images).height() + 3 : 0);
	}

	int WidthOf(Item &item) const
	{
		item.width = LabelSize(font, item.text, DT_SINGLELINE).width();
		if(win.style & TCS_FIXEDWIDTH)
			return m_fixed.width() > 0 ? m_fixed.width() : Scale(96);
		const int image = m_images && item.image >= 0 ? ListImageSize(m_images).width() + m_padding.width() : 0;
		const int least = m_least > 0 ? m_least : Scale(30) + 2 * m_padding.width();
		return std::max(least, item.width + image + 2 * m_padding.width());
	}

	void Layout()
	{
		const int count = static_cast<int>(m_items.size()), space = std::max(1, Size().width() - 4), height = RowHeight();
		std::vector<int> widths(count), row(count);
		for(int i = 0; i < count; i++)
			widths[i] = WidthOf(m_items[i]);
		m_rows = count ? 1 : 0;
		if(win.style & TCS_MULTILINE)
		{
			int used = 0;
			for(int i = 0; i < count; i++)
			{
				if(used && used + widths[i] > space)
				{
					m_rows++;
					used = 0;
				}
				used += widths[i];
				row[i] = m_rows - 1;
			}
			if(m_rows > 1)
				Balance(widths, row);
		} else
		{
			m_rows = std::max(m_rows, 1);
		}
		// Ряд с выбранной вкладкой — нижний, остальные сохраняют порядок
		if(static_cast<int>(m_order.size()) != m_rows)
		{
			m_order.resize(m_rows);
			for(int i = 0; i < m_rows; i++)
				m_order[i] = i;
		}
		if(m_current >= 0 && m_rows > 1)
		{
			m_order.erase(std::find(m_order.begin(), m_order.end(), row[m_current]));
			m_order.push_back(row[m_current]);
		}
		for(int line = 0; line < m_rows; line++)
		{
			const int y = 2 + static_cast<int>(std::find(m_order.begin(), m_order.end(), line) - m_order.begin()) * height;
			int total = 0, members = 0;
			for(int i = 0; i < count; i++)
			{
				if(row[i] == line)
					total += widths[i], members++;
			}
			// Несколько рядов растягиваются во всю ширину
			const int extra = m_rows > 1 && !(win.style & TCS_RAGGEDRIGHT) ? space - total : 0;
			int x = 2, done = 0;
			for(int i = 0; i < count; i++)
			{
				if(row[i] != line)
					continue;
				const int add = members ? (extra * (done + 1) + members - 1) / members - (extra * done + members - 1) / members : 0;
				m_items[i].rect = QRect(x, y, widths[i] + add, height);
				x += widths[i] + add;
				done++;
			}
		}
		Refresh();
	}

	// Последний ряд не должен остаться с одной вкладкой, пока соседний набит
	static void Balance(const std::vector<int> &widths, std::vector<int> &row)
	{
		const int count = static_cast<int>(row.size()), last = row[count - 1];
		for(;;)
		{
			int first = count, above = 0, below = 0;
			for(int i = 0; i < count; i++)
			{
				if(row[i] == last)
				{
					first = std::min(first, i);
					below += widths[i];
				} else if(row[i] == last - 1)
				{
					above += widths[i];
				}
			}
			const int moved = first > 0 ? widths[first - 1] : 0;
			if(first <= 1 || row[first - 2] != last - 1 || below + moved >= above)
				return;
			row[first - 1] = last;
		}
	}

	int At(QPoint point) const
	{
		for(int i = 0; i < static_cast<int>(m_items.size()); i++)
		{
			if(m_items[i].rect.contains(point))
				return i;
		}
		return -1;
	}

	void Choose(int index)
	{
		const HWND wnd = win.hwnd;
		if(index == m_current || Notify(TCN_SELCHANGING) || !W(wnd))
			return;
		m_current = index;
		Layout();
		Notify(TCN_SELCHANGE);
	}

	std::vector<Item> m_items;
	std::vector<int> m_order;
	HIMAGELIST m_images = nullptr;
	QSize m_padding{6, 3}, m_fixed;
	int m_current = -1, m_hot = -1, m_rows = 1, m_least = 0;
};

/////////////////////////////////////////////////////////////////////////////
// Text with links

class Links : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case WM_SETTEXT: { const LRESULT result = Default(message, wParam, lParam); Parse(); return result; }
		case WM_CREATE: Parse(); return 0;
		case WM_SETFONT: Control::Proc(message, wParam, lParam); Flow(); return 0;
		case WM_SIZE: Flow(); return 0;
		case WM_GETDLGCODE: return DLGC_WANTCHARS;
		case WM_SETCURSOR:
			QS_SetCursor(QS_LoadCursor(nullptr, At(CursorPos() - win.Origin()) >= 0 ? IDC_HAND : IDC_ARROW));
			return TRUE;
		case WM_LBUTTONDOWN: m_down = At(Unpack(lParam)); return 0;
		case WM_LBUTTONUP:
			if(const int down = std::exchange(m_down, -1); down >= 0 && down == At(Unpack(lParam)))
				Click(down, NM_CLICK);
			return 0;
		case WM_KEYDOWN:
			if((wParam == VK_RETURN || wParam == VK_SPACE) && !m_links.empty())
				Click(0, NM_RETURN);
			return 0;
		case LM_GETIDEALHEIGHT: return m_height;
		}
		return Control::Proc(message, wParam, lParam);
	}

	bool Transparent() const override { return true; }

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const GivenColors given = AskColors(win, WM_CTLCOLORSTATIC);
		p.fillRect(Rect(), given.back);
		QFont underlined = Font();
		underlined.setUnderline(true);
		for(const Piece &piece : m_pieces)
		{
			p.setFont(piece.link >= 0 ? underlined : Font());
			DrawLabel(p, piece.rect, piece.text, DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP, piece.link >= 0 ? c.link : win.Enabled() ? given.text : c.muted);
		}
		p.setFont(Font());
	}

private:
	struct Link
	{
		std::wstring url, id;
	};
	struct Piece
	{
		std::wstring text;
		int link = -1;
		bool line = false;    // перед куском новая строка
		QRect rect;
	};

	static std::wstring Attribute(const std::wstring &tag, const wchar_t *name)
	{
		std::wstring lower = tag;
		::CharLowerBuffW(lower.data(), static_cast<DWORD>(lower.size()));
		const size_t at = lower.find(std::wstring(name) + L"=\"");
		if(at == std::wstring::npos)
			return {};
		const size_t from = tag.find(L'"', at) + 1, to = tag.find(L'"', from);
		return to == std::wstring::npos ? std::wstring() : tag.substr(from, to - from);
	}

	void Parse()
	{
		m_pieces.clear();
		m_links.clear();
		const std::wstring &text = win.text;
		int link = -1;
		std::wstring word;
		bool line = false;
		const auto flush = [&]
		{
			if(!word.empty())
				m_pieces.push_back({word, link, std::exchange(line, false), {}});
			word.clear();
		};
		for(size_t i = 0; i < text.size(); i++)
		{
			if(text[i] == L'<')
			{
				const size_t end = text.find(L'>', i);
				if(end != std::wstring::npos && i + 1 < text.size() && (text[i + 1] == L'a' || text[i + 1] == L'A' || text[i + 1] == L'/'))
				{
					flush();
					const std::wstring tag = text.substr(i, end - i);
					if(text[i + 1] == L'/')
					{
						link = -1;
					} else
					{
						link = static_cast<int>(m_links.size());
						m_links.push_back({Attribute(tag, L"href"), Attribute(tag, L"id")});
					}
					i = end;
					continue;
				}
			}
			if(text[i] == L'\r')
				continue;
			if(text[i] == L'\n')
			{
				flush();
				if(line)
					m_pieces.push_back({L" ", -1, true, {}});
				line = true;
				continue;
			}
			word += text[i];
			if(text[i] == L' ')
				flush();
		}
		flush();
		Flow();
	}

	void Flow()
	{
		const QFontMetrics metrics(Font());
		const int height = TextHeight(), width = Size().width();
		int x = 0, y = 0;
		for(Piece &piece : m_pieces)
		{
			const int need = metrics.horizontalAdvance(S(piece.text));
			std::wstring bare = piece.text;
			while(!bare.empty() && bare.back() == L' ')
				bare.pop_back();
			if(piece.line || (x > 0 && x + metrics.horizontalAdvance(S(bare)) > width))
			{
				x = 0;
				y += height;
			}
			piece.rect = QRect(x, y, need, height);
			x += need;
		}
		m_height = y + height;
		Refresh();
	}

	int At(QPoint point) const
	{
		for(const Piece &piece : m_pieces)
		{
			if(piece.link >= 0 && piece.rect.contains(point))
				return piece.link;
		}
		return -1;
	}

	void Click(int link, UINT code)
	{
		NMLINK info{};
		info.item.mask = LIF_ITEMINDEX | LIF_URL | LIF_ITEMID;
		info.item.iLink = link;
		::lstrcpynW(info.item.szUrl, m_links[link].url.c_str(), L_MAX_URL_LENGTH);
		::lstrcpynW(info.item.szID, m_links[link].id.c_str(), MAX_LINKID_TEXT);
		Notify(info.hdr, code);
	}

	std::vector<Piece> m_pieces;
	std::vector<Link> m_links;
	int m_down = -1, m_height = 0;
};

}  // namespace

void RegisterBars()
{
	AddControl<ScrollControl>(WC_SCROLLBARW);
	AddControl<ToolBar>(TOOLBARCLASSNAMEW);
	AddControl<StatusBar>(STATUSCLASSNAMEW, CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW);
	AddControl<TrackBar>(TRACKBAR_CLASSW);
	AddControl<UpDown>(UPDOWN_CLASSW);
	AddControl<Progress>(PROGRESS_CLASSW);
	AddControl<Tabs>(WC_TABCONTROLW);
	AddControl<Links>(WC_LINK);
}

}  // namespace qs
