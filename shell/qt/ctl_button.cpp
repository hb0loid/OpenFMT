/*
 * ctl_button.cpp
 * --------------
 * Purpose: Buttons, check boxes, radio buttons, group boxes, labels and pictures.
 * Authors: OpenFMT
 */

#include "controls.h"

#include <algorithm>

namespace qs
{

namespace
{

class Button : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case WM_GETDLGCODE:
			switch(Type())
			{
			case BS_PUSHBUTTON: case BS_SPLITBUTTON: return DLGC_BUTTON | DLGC_UNDEFPUSHBUTTON;
			case BS_DEFPUSHBUTTON: case BS_DEFSPLITBUTTON: return DLGC_BUTTON | DLGC_DEFPUSHBUTTON;
			case BS_RADIOBUTTON: case BS_AUTORADIOBUTTON: return DLGC_BUTTON | DLGC_RADIOBUTTON;
			case BS_GROUPBOX: return DLGC_STATIC;
			default: return DLGC_BUTTON;
			}
		case WM_NCHITTEST:
			if(Type() == BS_GROUPBOX)
				return HTTRANSPARENT;
			break;
		case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
			if(message == WM_LBUTTONDBLCLK && ((win.style & BS_NOTIFY) || Type() == BS_RADIOBUTTON || Type() == BS_AUTORADIOBUTTON || Type() == BS_OWNERDRAW))
			{
				Command(BN_DOUBLECLICKED);
				return 0;
			}
			if(Type() == BS_GROUPBOX)
				return 0;
			if(G().focus != &win)
				QS_SetFocus(win.hwnd);
			if(!win.alive)
				return 0;
			if(IsSplit() && ArrowRect().contains(Unpack(lParam)))
			{
				DropDown();
				return 0;
			}
			QS_SetCapture(win.hwnd);
			m_down = true;
			Push(true);
			return 0;
		case WM_MOUSEMOVE:
			if(m_down && G().capture == &win)
				Push(Rect().contains(Unpack(lParam)));
			return 0;
		case WM_LBUTTONUP:
		{
			if(!std::exchange(m_down, false))
				return 0;
			const bool click = m_pushed;
			Push(false);
			if(G().capture == &win)
				QS_ReleaseCapture();
			if(click && win.alive)
				Click();
			return 0;
		}
		case WM_CAPTURECHANGED:
			if(std::exchange(m_down, false))
				Push(false);
			return 0;
		case WM_KEYDOWN:
			if(wParam == VK_SPACE && !(HIWORD(lParam) & KF_REPEAT))
			{
				m_key = true;
				Push(true);
				return 0;
			}
			if(wParam == VK_DOWN && IsSplit())
			{
				DropDown();
				return 0;
			}
			if(wParam == VK_ESCAPE && std::exchange(m_key, false))
				Push(false);
			break;
		case WM_KEYUP:
			if(wParam == VK_SPACE && std::exchange(m_key, false))
			{
				Push(false);
				Click();
				return 0;
			}
			break;
		case WM_KILLFOCUS:
			if(std::exchange(m_key, false))
				Push(false);
			if(win.style & BS_NOTIFY)
				Command(BN_KILLFOCUS);
			break;
		case WM_SETFOCUS:
			if(win.style & BS_NOTIFY)
				Command(BN_SETFOCUS);
			break;
		case BM_CLICK:
			if(win.Enabled())
				Click();
			return 0;
		case BM_GETCHECK: return m_check;
		case BM_SETCHECK:
		{
			const int check = static_cast<int>(std::min<WPARAM>(wParam, IsThree() ? 2 : 1));
			if(IsRadio())
			{
				// По Tab фокус должен попадать на отмеченный вариант
				if(check)
					win.style |= WS_TABSTOP;
				else
					win.style &= ~WS_TABSTOP;
			}
			if(IsCheck() || IsRadio())
				SetCheck(check);
			return 0;
		}
		case BM_GETSTATE: return m_check | (m_pushed ? BST_PUSHED : 0) | (Focused() ? BST_FOCUS : 0) | (Hot(win) ? BST_HOT : 0);
		case BM_SETSTATE: Push(wParam != 0); return 0;
		case BM_SETSTYLE:
		{
			DWORD type = static_cast<DWORD>(wParam) & BS_TYPEMASK;
			// Диалог только обводит кнопку, стрелка при ней остаётся
			if(IsSplit() && (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON))
				type = type == BS_PUSHBUTTON ? BS_SPLITBUTTON : BS_DEFSPLITBUTTON;
			win.style = (win.style & ~static_cast<DWORD>(BS_TYPEMASK)) | type;
			Refresh();
			return 0;
		}
		case BM_GETIMAGE: return wParam == IMAGE_BITMAP ? reinterpret_cast<LRESULT>(m_bitmap) : reinterpret_cast<LRESULT>(m_icon);
		case BM_SETIMAGE:
		{
			const LRESULT old = Proc(BM_GETIMAGE, wParam, 0);
			if(wParam == IMAGE_BITMAP)
			{
				m_bitmap = reinterpret_cast<HBITMAP>(lParam);
				m_image = ImageOf(m_bitmap);
			} else
			{
				m_icon = reinterpret_cast<HICON>(lParam);
				m_image = ImageOf(m_icon);
			}
			Refresh();
			return old;
		}
		case BCM_GETIDEALSIZE:
		{
			const QSize text = LabelSize(font, win.text, DT_SINGLELINE);
			auto &size = *reinterpret_cast<SIZE *>(lParam);
			size = {text.width() + Scale(16) + (IsSplit() ? ArrowRect().width() : 0), text.height() + Scale(10)};
			return TRUE;
		}
		case WM_THEMECHANGED: case WM_SYSCOLORCHANGE: Refresh(); return 0;
		}
		return Control::Proc(message, wParam, lParam);
	}

	bool MouseTransparent() const override { return Type() == BS_GROUPBOX; }
	bool Transparent() const override { return Type() != BS_PUSHBUTTON && Type() != BS_DEFPUSHBUTTON; }
	int Layer() const override { return Type() == BS_GROUPBOX ? 0 : (IsCheck() || IsRadio()) && !(win.style & BS_PUSHLIKE) ? 1 : 2; }

	void StyleChanged(DWORD) override
	{
		if(win.area)
			win.area->setAttribute(Qt::WA_TransparentForMouseEvents, MouseTransparent());
		Refresh();
	}

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const bool enabled = win.Enabled();
		const QRect rect = Rect();
		if(Type() == BS_OWNERDRAW)
		{
			DRAWITEMSTRUCT item{};
			item.CtlType = ODT_BUTTON;
			item.itemAction = ODA_DRAWENTIRE;
			item.itemState = (enabled ? 0 : ODS_DISABLED) | (m_pushed ? ODS_SELECTED : 0) | (Focused() ? ODS_FOCUS : 0) | (ShowCues() ? 0 : (ODS_NOACCEL | ODS_NOFOCUSRECT)) | (Hot(win) ? ODS_HOTLIGHT : 0);
			DrawByOwner(win, p, rect, item);
			return;
		}
		if(Type() == BS_GROUPBOX)
		{
			PaintGroup(p);
			return;
		}
		const bool face = !(IsCheck() || IsRadio()) || (win.style & BS_PUSHLIKE);
		const bool focus = Focused() && ShowCues();
		if(!face)
		{
			const GivenColors given = AskColors(win, WM_CTLCOLORSTATIC);
			if(given.fill)
				p.fillRect(rect, given.back);
			const int box = CheckBoxSize(), gap = Scale(4);
			const bool right = (win.style & BS_LEFTTEXT) != 0;
			int top = (rect.height() - box) / 2;
			if((win.style & BS_VCENTER) == BS_TOP)
				top = 0;
			const QRect mark(right ? rect.width() - box : 0, top, box, box);
			PaintCheckMark(p, mark, m_check, IsRadio(), enabled, Hot(win) || m_pushed);
			if(win.style & (BS_BITMAP | BS_ICON))
			{
				p.drawImage(QPoint(right ? 0 : box + gap, (rect.height() - m_image.height()) / 2), m_image);
				return;
			}
			QRect text = right ? QRect(0, 0, rect.width() - box - gap, rect.height()) : QRect(box + gap, 0, rect.width() - box - gap, rect.height());
			UINT flags = right ? DT_RIGHT : DT_LEFT;
			if(win.style & BS_MULTILINE)
			{
				flags |= DT_WORDBREAK;
				const int height = LabelSize(font, win.text, flags, text.width()).height();
				text.setTop(std::max(0, (rect.height() - height) / 2));
			} else
			{
				flags |= DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
			}
			DrawLabel(p, text, win.text, flags, enabled ? given.text : c.muted);
			if(focus)
				PaintFocus(p, right ? text : QRect(text.x() - 2, 0, std::min(text.width(), LabelSize(font, win.text, DT_SINGLELINE).width() + 4), rect.height()));
			return;
		}
		const bool pressed = m_pushed || (IsCheck() || IsRadio() ? m_check != 0 : false);
		PaintButtonFace(p, rect, enabled, Hot(win), pressed, Type() == BS_DEFPUSHBUTTON || Type() == BS_DEFSPLITBUTTON || (Focused() && !focus));
		if(IsSplit())
		{
			const QRect arrow = ArrowRect();
			p.fillRect(QRect(arrow.x(), Scale(4), 1, rect.height() - 2 * Scale(4)), c.border);
			PaintChevron(p, arrow, 0, enabled ? c.text : c.muted, Scale(7));
		}
		if(focus)
			PaintFocus(p, rect.adjusted(1, 1, -1, -1));
		const QColor text = !enabled ? c.muted : pressed && c.dark ? c.selectionText : c.text;
		std::wstring label = (win.style & (BS_BITMAP | BS_ICON)) ? std::wstring() : win.text;
		// Подпись «<<» и «>>» — стрелка назад и вперёд.
		if(m_image.isNull() && (label == L"<<" || label == L">>"))
			return PaintChevron(p, rect, label == L"<<" ? 2 : 3, text, Scale(8));
		if(m_image.isNull())
		{
			UINT flags = (win.style & BS_CENTER) == BS_LEFT ? DT_LEFT : (win.style & BS_CENTER) == BS_RIGHT ? DT_RIGHT : DT_CENTER;
			QRect inside = rect.adjusted(Scale(3), 0, -Scale(3) - (IsSplit() ? ArrowRect().width() : 0), 0);
			if((win.style & BS_MULTILINE) && (label.find(L'\n') != std::wstring::npos || LabelSize(font, label, DT_SINGLELINE).width() > inside.width()))
			{
				flags |= DT_WORDBREAK;
				inside.setTop(std::max(0, (rect.height() - LabelSize(font, label, flags, inside.width()).height()) / 2));
			} else
			{
				flags |= DT_SINGLELINE | DT_VCENTER;
				if(LabelSize(font, label, DT_SINGLELINE).width() > inside.width() && !IsSplit())
					inside = rect.adjusted(1, 0, -1, 0);
			}
			DrawLabel(p, inside, label, flags, text);
			return;
		}
		// Картинка слева от подписи, вместе по центру. Пробелы в начале подписи раньше держали для картинки место.
		label.erase(0, label.find_first_not_of(L' ') == std::wstring::npos ? label.size() : label.find_first_not_of(L' '));
		const int gap = label.empty() ? 0 : Scale(8), width = label.empty() ? 0 : LabelSize(font, label, DT_SINGLELINE).width();
		const int x = (rect.width() - m_image.width() - gap - width) / 2;
		p.setOpacity(enabled ? 1.0 : 0.43);
		p.drawImage(QPoint(x, (rect.height() - m_image.height()) / 2), m_image);
		p.setOpacity(1.0);
		DrawLabel(p, QRect(x + m_image.width() + gap, 0, rect.width() - x - m_image.width() - gap - 2, rect.height()), label, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS, text);
	}

private:
	DWORD Type() const { return win.style & BS_TYPEMASK; }
	bool IsRadio() const { return Type() == BS_RADIOBUTTON || Type() == BS_AUTORADIOBUTTON; }
	bool IsThree() const { return Type() == BS_3STATE || Type() == BS_AUTO3STATE; }
	bool IsCheck() const { return Type() == BS_CHECKBOX || Type() == BS_AUTOCHECKBOX || IsThree(); }
	bool IsSplit() const { return Type() == BS_SPLITBUTTON || Type() == BS_DEFSPLITBUTTON; }
	QRect ArrowRect() const { return QRect(Rect().right() + 1 - Scale(17), 0, Scale(17), Rect().height()); }

	// Стрелка при кнопке: меню открывает программа
	void DropDown()
	{
		const HWND wnd = win.hwnd;
		Push(true);
		NMBCDROPDOWN info{};
		info.rcButton = R(Rect());
		Notify(info.hdr, BCN_DROPDOWN);
		if(W(wnd))
			Push(false);
	}

	void SetCheck(int check)
	{
		if(m_check == check)
			return;
		m_check = check;
		Refresh();
	}

	void Push(bool pushed)
	{
		if(m_pushed == pushed)
			return;
		m_pushed = pushed;
		Refresh();
	}

	void Click()
	{
		const HWND wnd = win.hwnd;
		switch(Type())
		{
		case BS_AUTOCHECKBOX: SetCheck(m_check ? 0 : 1); break;
		case BS_AUTO3STATE: SetCheck((m_check + 1) % 3); break;
		case BS_AUTORADIOBUTTON:
			for(HWND other = QS_GetNextDlgGroupItem(win.parent->hwnd, wnd, FALSE), start = nullptr; other && other != wnd && other != start; other = QS_GetNextDlgGroupItem(win.parent->hwnd, other, FALSE))
			{
				if(!start)
					start = other;
				const Win *sibling = W(other);
				if(sibling && ClassIs(sibling, WC_BUTTONW) && (sibling->style & BS_TYPEMASK) == BS_AUTORADIOBUTTON)
					QS_SendMessage(other, BM_SETCHECK, BST_UNCHECKED, 0);
			}
			win.style |= WS_TABSTOP;
			SetCheck(1);
			break;
		}
		if(W(wnd))
			Command(BN_CLICKED);
	}

	void PaintGroup(QPainter &p)
	{
		const Palette &c = Colors();
		const QRect rect = Rect();
		const int top = TextHeight() / 2;
		const GivenColors given = AskColors(win, WM_CTLCOLORSTATIC);
		const int width = win.text.empty() ? 0 : std::min(LabelSize(font, win.text, DT_SINGLELINE).width(), std::max(0, rect.width() - Scale(16)));
		p.save();
		if(width)
			p.setClipRegion(QRegion(rect) - QRect(Scale(8), 0, width + Scale(6), TextHeight()));
		FillPanel(p, rect.adjusted(0, top, 0, 0), QColor(), c.group, 3);
		p.restore();
		if(width)
			DrawLabel(p, QRect(Scale(11), 0, width + 2, TextHeight()), win.text, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS, win.Enabled() ? given.text : c.muted);
	}

	int m_check = 0;
	bool m_pushed = false, m_down = false, m_key = false;
	HBITMAP m_bitmap = nullptr;
	HICON m_icon = nullptr;
	QImage m_image;
};

/////////////////////////////////////////////////////////////////////////////
// Labels, pictures and lines

class Static : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case WM_GETDLGCODE: return DLGC_STATIC;
		case WM_NCHITTEST: return (win.style & SS_NOTIFY) ? HTCLIENT : HTTRANSPARENT;
		case WM_NCCREATE:
		{
			const auto &cs = *reinterpret_cast<const CREATESTRUCTW *>(lParam);
			if(cs.lpszName && IS_INTRESOURCE(cs.lpszName))
				LoadPicture(cs.lpszName, cs.hInstance);
			if(win.style & SS_SUNKEN)
				win.exStyle |= WS_EX_STATICEDGE;
			// Разделитель Windows сама делает толщиной в две точки и на две точки короче
			if((win.style & SS_TYPEMASK) == SS_ETCHEDHORZ)
				win.rect.setSize(QSize(std::max(win.rect.width() - 2, 0), 2));
			else if((win.style & SS_TYPEMASK) == SS_ETCHEDVERT)
				win.rect.setSize(QSize(2, std::max(win.rect.height() - 2, 0)));
			break;
		}
		case WM_LBUTTONDOWN:
			if(win.style & SS_NOTIFY)
				Command(STN_CLICKED);
			return 0;
		case WM_LBUTTONDBLCLK:
			if(win.style & SS_NOTIFY)
				Command(STN_DBLCLK);
			return 0;
		case STM_SETICON: return Proc(STM_SETIMAGE, IMAGE_ICON, static_cast<LPARAM>(wParam));
		case STM_GETICON: return Proc(STM_GETIMAGE, IMAGE_ICON, 0);
		case STM_GETIMAGE: return reinterpret_cast<LRESULT>(wParam == IMAGE_BITMAP ? static_cast<HGDIOBJ>(m_bitmap) : static_cast<HGDIOBJ>(m_icon));
		case STM_SETIMAGE:
		{
			const LRESULT old = Proc(STM_GETIMAGE, wParam, 0);
			if(wParam == IMAGE_BITMAP)
				SetPicture(reinterpret_cast<HBITMAP>(lParam), nullptr);
			else
				SetPicture(nullptr, reinterpret_cast<HICON>(lParam));
			return old;
		}
		case WM_ENABLE:
			if(win.style & SS_NOTIFY)
				Command(wParam ? STN_ENABLE : STN_DISABLE);
			Refresh();
			return 0;
		}
		return Control::Proc(message, wParam, lParam);
	}

	bool MouseTransparent() const override { return !(win.style & SS_NOTIFY); }
	bool Transparent() const override { return true; }
	int Layer() const override { return 1; }

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const QRect rect = Rect();
		const DWORD type = win.style & SS_TYPEMASK;
		switch(type)
		{
		case SS_BLACKRECT: p.fillRect(rect, ColorOf(qsGetSysColor(COLOR_3DDKSHADOW))); return;
		case SS_GRAYRECT: p.fillRect(rect, c.border); return;
		case SS_WHITERECT: p.fillRect(rect, c.field); return;
		case SS_BLACKFRAME: case SS_GRAYFRAME: case SS_WHITEFRAME: case SS_ETCHEDFRAME: FillPanel(p, rect, QColor(), c.border, type == SS_ETCHEDFRAME ? 3 : 0); return;
		case SS_ETCHEDHORZ: p.fillRect(QRect(0, 0, rect.width(), 1), c.border); return;
		case SS_ETCHEDVERT: p.fillRect(QRect(0, 0, 1, rect.height()), c.border); return;
		case SS_OWNERDRAW:
		{
			DRAWITEMSTRUCT item{};
			item.CtlType = ODT_STATIC;
			item.itemAction = ODA_DRAWENTIRE;
			item.itemState = win.Enabled() ? 0 : ODS_DISABLED;
			DrawByOwner(win, p, rect, item);
			return;
		}
		}
		const GivenColors given = AskColors(win, WM_CTLCOLORSTATIC);
		if(given.fill)
			p.fillRect(rect, given.back);
		if(type == SS_ICON || type == SS_BITMAP)
		{
			if(!m_image.isNull())
				p.drawImage((win.style & SS_CENTERIMAGE) ? QPoint((rect.width() - m_image.width()) / 2, (rect.height() - m_image.height()) / 2) : QPoint(), m_image);
			return;
		}
		UINT flags = DT_EXPANDTABS;
		switch(type)
		{
		case SS_CENTER: flags |= DT_CENTER | DT_WORDBREAK; break;
		case SS_RIGHT: flags |= DT_RIGHT | DT_WORDBREAK; break;
		case SS_LEFTNOWORDWRAP: break;
		case SS_SIMPLE: flags = DT_SINGLELINE; break;
		default: flags |= DT_WORDBREAK; break;
		}
		if(win.style & SS_NOPREFIX)
			flags |= DT_NOPREFIX;
		if(const DWORD ellipsis = win.style & SS_ELLIPSISMASK)
			flags = (flags & ~(DT_WORDBREAK | DT_EXPANDTABS)) | DT_SINGLELINE | (ellipsis == SS_ENDELLIPSIS ? DT_END_ELLIPSIS : ellipsis == SS_PATHELLIPSIS ? DT_PATH_ELLIPSIS : DT_WORD_ELLIPSIS);
		// По середине высоты — всегда одной строкой
		if((win.style & SS_CENTERIMAGE) && type != SS_SIMPLE)
			flags = (flags & ~DT_WORDBREAK) | DT_SINGLELINE | DT_VCENTER;
		DrawLabel(p, rect, win.text, flags, win.Enabled() ? given.text : c.muted);
	}

private:
	void LoadPicture(LPCWSTR name, HINSTANCE instance)
	{
		const DWORD type = win.style & SS_TYPEMASK;
		if(type == SS_ICON)
			SetPicture(nullptr, QS_LoadIcon(instance, name));
		else if(type == SS_BITMAP)
			SetPicture(QS_LoadBitmap(instance, name), nullptr);
	}

	void SetPicture(HBITMAP bitmap, HICON icon)
	{
		m_bitmap = bitmap;
		m_icon = icon;
		m_image = bitmap ? ImageOf(bitmap) : ImageOf(icon);
		if(!m_image.isNull() && !(win.style & (SS_CENTERIMAGE | SS_REALSIZECONTROL)))
		{
			// Элемент принимает размер картинки
			const QSize extra = win.rect.size() - win.client.size(), wanted = m_image.size() + (win.outer ? extra : QSize());
			if(win.outer)
				QS_SetWindowPos(win.hwnd, nullptr, 0, 0, wanted.width(), wanted.height(), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			else
				win.rect.setSize(wanted);
		}
		Refresh();
	}

	HBITMAP m_bitmap = nullptr;
	HICON m_icon = nullptr;
	QImage m_image;
};

}  // namespace

void RegisterButtons()
{
	AddControl<Button>(WC_BUTTONW);
	AddControl<Static>(WC_STATICW);
}

}  // namespace qs
