/*
 * ctl_list.cpp
 * ------------
 * Purpose: List boxes and drop-down lists.
 * Authors: OpenFMT
 */

#include "controls.h"

#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>

#include <algorithm>

namespace qs
{

namespace
{

struct Row
{
	std::wstring text;
	LPARAM data = 0;
	bool selected = false;
	int height = 0;
	int image = -1, indent = 0;
};

int FindRow(const std::vector<Row> &rows, int after, const std::wstring &text, bool exact)
{
	const int count = static_cast<int>(rows.size());
	for(int step = 1; step <= count; step++)
	{
		const int i = (std::max(after, -1) + step) % count;
		if(exact ? !::lstrcmpiW(rows[i].text.c_str(), text.c_str()) : PrefixMatch(rows[i].text, text))
			return i;
	}
	return -1;
}

int SortedPlace(const std::vector<Row> &rows, const std::wstring &text)
{
	const auto place = std::upper_bound(rows.begin(), rows.end(), text, [](const std::wstring &value, const Row &row) { return ::lstrcmpiW(value.c_str(), row.text.c_str()) < 0; });
	return static_cast<int>(place - rows.begin());
}

/////////////////////////////////////////////////////////////////////////////
// List box

class ListBox : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		const int count = static_cast<int>(m_rows.size()), index = static_cast<int>(wParam);
		const bool valid = index >= 0 && index < count;
		switch(message)
		{
		case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
		case WM_SETFONT:
			Control::Proc(message, wParam, lParam);
			if(!OwnerDraw())
				m_height = TextHeight();
			if(Whole() && win.outer && WholeHeight(win.rect.height()) != win.rect.height())
				QS_SetWindowPos(win.hwnd, nullptr, 0, 0, win.rect.width(), win.rect.height(), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			UpdateScroll();
			return 0;
		case WM_WINDOWPOSCHANGING:
		{
			auto &pos = *reinterpret_cast<WINDOWPOS *>(lParam);
			if(!(pos.flags & SWP_NOSIZE) && Whole())
				pos.cy = WholeHeight(pos.cy);
			return 0;
		}
		case WM_CREATE:
			if(Whole() && WholeHeight(win.rect.height()) != win.rect.height())
				QS_SetWindowPos(win.hwnd, nullptr, 0, 0, win.rect.width(), win.rect.height(), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			return 0;
		case WM_NCCREATE:
			m_height = 16;  // до назначения шрифта строки меряются системным
			if(win.style & LBS_OWNERDRAWFIXED)
			{
				MEASUREITEMSTRUCT measure{ODT_LISTBOX, static_cast<UINT>(win.id), 0, 0, static_cast<UINT>(m_height), 0};
				Send(win.parent, WM_MEASUREITEM, win.id, reinterpret_cast<LPARAM>(&measure));
				m_height = std::max<int>(1, measure.itemHeight);
			}
			break;
		case LB_ADDSTRING:
			return Insert((win.style & LBS_SORT) ? SortedPlace(m_rows, TextOf(lParam)) : count, lParam);
		case LB_INSERTSTRING: return Insert(index < 0 ? count : std::min(index, count), lParam);
		case LB_DELETESTRING:
			if(!valid)
				return LB_ERR;
			Deleted(index);
			m_rows.erase(m_rows.begin() + index);
			if(m_current == index && !Multi())
				m_current = -1;
			else if(m_current > index || m_current >= count - 1)
				m_current--;
			UpdateScroll();
			return count - 1;
		case LB_RESETCONTENT:
			for(int i = 0; i < count; i++)
				Deleted(i);
			m_rows.clear();
			m_current = m_anchor = -1;
			UpdateScroll();
			return 0;
		case LB_GETCOUNT: return count;
		case LB_GETCURSEL: return (Multi() ? m_current : (m_current >= 0 && m_rows[m_current].selected ? m_current : -1));
		case LB_SETCURSEL:
			if(Multi())
				return LB_ERR;
			if(index >= count)
				return LB_ERR;
			SelectOnly(index < 0 ? -1 : index);
			if(index >= 0)
				Reveal(index);
			return index < 0 ? LB_ERR : index;
		case LB_GETSEL: return valid ? m_rows[index].selected : LB_ERR;
		case LB_SETSEL:
			if(!Multi())
				return LB_ERR;
			if(static_cast<int>(lParam) == -1)
			{
				for(Row &row : m_rows)
					row.selected = wParam != 0;
			} else if(static_cast<int>(lParam) >= 0 && static_cast<int>(lParam) < count)
			{
				m_rows[lParam].selected = wParam != 0;
				m_current = m_anchor = static_cast<int>(lParam);
				if(wParam)
					Reveal(m_current);
			} else
			{
				return LB_ERR;
			}
			Refresh();
			return 0;
		case LB_SELITEMRANGE: case LB_SELITEMRANGEEX:
		{
			int first = message == LB_SELITEMRANGE ? LOWORD(lParam) : static_cast<int>(wParam), last = message == LB_SELITEMRANGE ? HIWORD(lParam) : static_cast<int>(lParam);
			bool on = message == LB_SELITEMRANGE ? wParam != 0 : first <= last;
			if(first > last)
				std::swap(first, last);
			for(int i = std::max(0, first); i <= last && i < count; i++)
				m_rows[i].selected = on;
			Refresh();
			return 0;
		}
		case LB_GETSELCOUNT:
			return Multi() ? static_cast<LRESULT>(std::count_if(m_rows.begin(), m_rows.end(), [](const Row &row) { return row.selected; })) : LB_ERR;
		case LB_GETSELITEMS:
		{
			int found = 0;
			for(int i = 0; i < count && found < index; i++)
			{
				if(m_rows[i].selected)
					reinterpret_cast<int *>(lParam)[found++] = i;
			}
			return Multi() ? found : LB_ERR;
		}
		case LB_GETTEXT:
			if(!valid)
				return LB_ERR;
			if(!HasStrings())
			{
				*reinterpret_cast<LPARAM *>(lParam) = m_rows[index].data;
				return sizeof(LPARAM);
			}
			::lstrcpyW(reinterpret_cast<LPWSTR>(lParam), m_rows[index].text.c_str());
			return static_cast<LRESULT>(m_rows[index].text.size());
		case LB_GETTEXTLEN: return valid ? static_cast<LRESULT>(HasStrings() ? m_rows[index].text.size() : sizeof(LPARAM)) : LB_ERR;
		case LB_GETITEMDATA: return valid ? m_rows[index].data : LB_ERR;
		case LB_SETITEMDATA:
			if(!valid)
				return LB_ERR;
			m_rows[index].data = lParam;
			return 0;
		case LB_GETTOPINDEX: return Top();
		case LB_SETTOPINDEX: ScrollTo(index); return 0;
		case LB_GETITEMHEIGHT: return HeightOf(valid ? index : 0);
		case LB_SETITEMHEIGHT:
			if(!LOWORD(lParam) || LOWORD(lParam) > 255)
				return LB_ERR;
			if(win.style & LBS_OWNERDRAWVARIABLE)
			{
				if(valid)
					m_rows[index].height = LOWORD(lParam);
			} else
			{
				m_height = std::max<int>(1, LOWORD(lParam));
			}
			UpdateScroll();
			return 0;
		case LB_GETITEMRECT:
		{
			if(!valid && index != 0)
				return LB_ERR;
			*reinterpret_cast<RECT *>(lParam) = R(RowRect(index));
			return 1;
		}
		case LB_ITEMFROMPOINT:
		{
			const QPoint point = Unpack(lParam);
			const int row = RowAt(point.y());
			return MAKELRESULT(row < 0 ? std::max(0, count - 1) : row, row < 0 || !Rect().contains(point));
		}
		case LB_FINDSTRING: return count ? FindRow(m_rows, index, TextOf(lParam), false) : LB_ERR;
		case LB_FINDSTRINGEXACT: return count ? FindRow(m_rows, index, TextOf(lParam), true) : LB_ERR;
		case LB_SELECTSTRING:
		{
			const int found = count ? FindRow(m_rows, index, TextOf(lParam), false) : -1;
			if(found >= 0)
			{
				SelectOnly(found);
				Reveal(found);
			}
			return found;
		}
		case LB_SETCARETINDEX:
			if(!valid)
				return LB_ERR;
			m_current = index;
			Reveal(index);
			Refresh();
			return 0;
		case LB_GETCARETINDEX: return m_current;
		case LB_SETANCHORINDEX: m_anchor = index; return 0;
		case LB_GETANCHORINDEX: return m_anchor;
		case LB_SETHORIZONTALEXTENT: m_extent = index; UpdateScroll(); return 0;
		case LB_GETHORIZONTALEXTENT: return m_extent;
		case LB_SETTABSTOPS: case LB_INITSTORAGE: case LB_SETCOLUMNWIDTH: return TRUE;
		case WM_VSCROLL:
			if(!lParam)
				ScrollTo(ScrollBy(win, SB_VERT, wParam, 1, std::max(1, PageRows() - 1)));
			return 0;
		case WM_HSCROLL:
			if(!lParam)
			{
				const int pos = ScrollBy(win, SB_HORZ, wParam, 8, Size().width());
				QS_SetScrollPos(win.hwnd, SB_HORZ, pos, TRUE);
				Refresh();
			}
			return 0;
		case WM_MOUSEWHEEL:
			ScrollTo(Top() + WheelRows(win, wParam, 1));
			return 0;
		case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
			Press(Unpack(lParam), message == WM_LBUTTONDBLCLK);
			return 0;
		case WM_MOUSEMOVE:
			if(m_drag && G().capture == &win)
				DragTo(Unpack(lParam));
			return 0;
		case WM_LBUTTONUP:
			if(std::exchange(m_drag, false))
			{
				if(G().capture == &win)
					QS_ReleaseCapture();
				if(std::exchange(m_changed, false))
					Selected();
			}
			return 0;
		case WM_KEYDOWN: Key(wParam); return 0;
		case WM_CHAR:
			if(wParam > L' ' && !m_rows.empty() && HasStrings())
			{
				const int found = FindRow(m_rows, m_current, std::wstring(1, static_cast<wchar_t>(wParam)), false);
				if(found >= 0)
					MoveTo(found, false);
			}
			return 0;
		case WM_SETFOCUS: case WM_KILLFOCUS:
			Control::Proc(message, wParam, lParam);
			if(win.style & LBS_NOTIFY)
				Command(message == WM_SETFOCUS ? LBN_SETFOCUS : LBN_KILLFOCUS);
			return 0;
		}
		return Control::Proc(message, wParam, lParam);
	}

	void Resized() override { UpdateScroll(); }

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const GivenColors given = AskColors(win, WM_CTLCOLORLISTBOX);
		p.fillRect(Rect(), win.Enabled() ? given.back : c.face);
		const bool focused = Focused();
		const int shift = (win.style & WS_HSCROLL) ? win.scroll[SB_HORZ].pos : 0;
		for(int i = Top(), y = 0; i < static_cast<int>(m_rows.size()) && y < Size().height(); i++)
		{
			const Row &row = m_rows[i];
			const int height = HeightOf(i);
			const QRect rect(0, y, Size().width(), height);
			y += height;
			const bool selected = row.selected && !(win.style & LBS_NOSEL);
			if(OwnerDraw())
			{
				DRAWITEMSTRUCT item{};
				item.CtlType = ODT_LISTBOX;
				item.itemID = i;
				item.itemAction = ODA_DRAWENTIRE;
				item.itemState = (selected ? ODS_SELECTED : 0) | (win.Enabled() ? 0 : ODS_DISABLED) | ((focused && i == m_current) ? ODS_FOCUS : 0);
				item.itemData = row.data;
				DrawByOwner(win, p, rect, item);
				continue;
			}
			if(selected)
				p.fillRect(rect, c.selection);
			// В высоких строках и сбоку больше воздуха
			DrawLabel(p, rect.adjusted((height > TextHeight() * 3 / 2 ? Scale(8) : 3) - shift, 0, 0, 0), row.text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_EXPANDTABS | DT_NOCLIP, !win.Enabled() ? c.muted : selected ? c.selectionText : given.text);
			if(focused && i == m_current && ShowCues())
				PaintFocus(p, rect);
		}
	}

private:
	bool Multi() const { return (win.style & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL)) != 0; }
	bool Extended() const { return (win.style & LBS_EXTENDEDSEL) != 0; }
	bool OwnerDraw() const { return (win.style & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE)) != 0; }
	bool HasStrings() const { return !OwnerDraw() || (win.style & LBS_HASSTRINGS); }
	std::wstring TextOf(LPARAM lParam) const { return HasStrings() && lParam ? reinterpret_cast<LPCWSTR>(lParam) : L""; }
	int HeightOf(int index) const
	{
		if((win.style & LBS_OWNERDRAWVARIABLE) && index >= 0 && index < static_cast<int>(m_rows.size()) && m_rows[index].height > 0)
			return m_rows[index].height;
		return std::max(1, m_height);
	}
	int Top() const { return m_top; }
	int PageRows() const { return std::max(1, Size().height() / HeightOf(0)); }

	bool Whole() const { return !(win.style & (LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWVARIABLE)); }
	int WholeHeight(int height) const
	{
		const int frame = win.rect.height() - win.client.height(), rows = (height - frame) / std::max(1, m_height);
		return height > frame && rows > 0 ? frame + rows * m_height : height;
	}

	LRESULT Insert(int place, LPARAM lParam)
	{
		Row row;
		if(HasStrings())
			row.text = TextOf(lParam);
		else
			row.data = lParam;
		if(win.style & LBS_OWNERDRAWVARIABLE)
		{
			MEASUREITEMSTRUCT measure{ODT_LISTBOX, static_cast<UINT>(win.id), static_cast<UINT>(place), static_cast<UINT>(Size().width()), static_cast<UINT>(m_height), static_cast<ULONG_PTR>(row.data)};
			Send(win.parent, WM_MEASUREITEM, win.id, reinterpret_cast<LPARAM>(&measure));
			row.height = static_cast<int>(measure.itemHeight);
		}
		m_rows.insert(m_rows.begin() + place, std::move(row));
		if(m_current >= place)
			m_current++;
		UpdateScroll();
		return place;
	}

	void Deleted(int index)
	{
		if(!OwnerDraw() || !m_rows[index].data)
			return;
		DELETEITEMSTRUCT item{ODT_LISTBOX, static_cast<UINT>(win.id), static_cast<UINT>(index), win.hwnd, static_cast<ULONG_PTR>(m_rows[index].data)};
		Send(win.parent, WM_DELETEITEM, win.id, reinterpret_cast<LPARAM>(&item));
	}

	void UpdateScroll()
	{
		if(!win.area)
			return;
		const int count = static_cast<int>(m_rows.size());
		m_top = std::clamp(m_top, 0, std::max(0, count - PageRows()));
		if(m_wantVertical < 0)
			m_wantVertical = (win.style & WS_VSCROLL) != 0;
		if(m_wantHorizontal < 0)
			m_wantHorizontal = (win.style & WS_HSCROLL) != 0;
		if(m_wantVertical)
			SetScroll(win, SB_VERT, count, PageRows(), m_top);
		if(m_wantHorizontal && win.alive)
			SetScroll(win, SB_HORZ, m_extent, Size().width(), win.scroll[SB_HORZ].pos);
		Refresh();
	}

	void ScrollTo(int row)
	{
		row = std::clamp(row, 0, std::max(0, static_cast<int>(m_rows.size()) - PageRows()));
		if(row == m_top)
			return;
		Glide glide(win, Rect());
		const int shift = RowRect(row).y();
		m_top = row;
		glide.Go(0, shift);
		if(m_wantVertical > 0)
			QS_SetScrollPos(win.hwnd, SB_VERT, row, TRUE);
		Refresh();
	}

	void Reveal(int row)
	{
		if(row < m_top)
			ScrollTo(row);
		else if(row >= m_top + PageRows())
			ScrollTo(row - PageRows() + 1);
	}

	QRect RowRect(int index) const
	{
		int y = 0;
		if(index >= m_top)
		{
			for(int i = m_top; i < index; i++)
				y += HeightOf(i);
		} else
		{
			for(int i = index; i < m_top; i++)
				y -= HeightOf(i);
		}
		return QRect(0, y, Size().width(), HeightOf(index));
	}

	int RowAt(int y) const
	{
		if(y < 0)
			return m_rows.empty() ? -1 : std::max(0, m_top - 1);
		for(int i = m_top, top = 0; i < static_cast<int>(m_rows.size()); i++)
		{
			top += HeightOf(i);
			if(y < top)
				return i;
		}
		return -1;
	}

	void SelectOnly(int index)
	{
		for(int i = 0; i < static_cast<int>(m_rows.size()); i++)
			m_rows[i].selected = i == index;
		m_current = m_anchor = index;
		Refresh();
	}

	void SelectRange(int from, int to)
	{
		if(from < 0)
			from = to;
		for(int i = 0; i < static_cast<int>(m_rows.size()); i++)
			m_rows[i].selected = i >= std::min(from, to) && i <= std::max(from, to);
		m_current = to;
		Refresh();
	}

	void Selected()
	{
		if(win.style & LBS_NOTIFY)
			Command(LBN_SELCHANGE);
	}

	void Press(QPoint point, bool twice)
	{
		if(G().focus != &win)
			QS_SetFocus(win.hwnd);
		if(!win.alive)
			return;
		const int row = RowAt(point.y());
		if(row < 0)
			return;
		if(twice)
		{
			if(win.style & LBS_NOTIFY)
				Command(LBN_DBLCLK);
			return;
		}
		m_drag = true;
		QS_SetCapture(win.hwnd);
		const bool shift = QS_GetKeyState(VK_SHIFT) < 0, ctrl = QS_GetKeyState(VK_CONTROL) < 0;
		if(Extended())
		{
			if(shift)
			{
				SelectRange(m_anchor, row);
			} else if(ctrl)
			{
				m_rows[row].selected = !m_rows[row].selected;
				m_current = m_anchor = row;
				Refresh();
			} else
			{
				SelectOnly(row);
			}
		} else if(win.style & LBS_MULTIPLESEL)
		{
			m_rows[row].selected = !m_rows[row].selected;
			m_current = m_anchor = row;
			Refresh();
		} else
		{
			SelectOnly(row);
		}
		Reveal(row);
		m_changed = true;
	}

	void DragTo(QPoint point)
	{
		if(point.y() < 0)
			ScrollTo(m_top - 1);
		else if(point.y() >= Size().height())
			ScrollTo(m_top + 1);
		const int row = RowAt(std::clamp(point.y(), 0, std::max(0, Size().height() - 1)));
		if(row < 0 || row == m_current)
			return;
		if(Extended())
			SelectRange(m_anchor, row);
		else if(!(win.style & LBS_MULTIPLESEL))
			SelectOnly(row);
		m_changed = true;
	}

	void MoveTo(int row, bool extend)
	{
		if(m_rows.empty())
			return;
		row = std::clamp(row, 0, static_cast<int>(m_rows.size()) - 1);
		if(Extended() && extend)
		{
			SelectRange(m_anchor, row);
		} else if((win.style & LBS_MULTIPLESEL) && !Extended())
		{
			m_current = row;
			Refresh();
			Reveal(row);
			return;
		} else
		{
			SelectOnly(row);
		}
		Reveal(row);
		Selected();
	}

	void Key(WPARAM key)
	{
		if(win.style & LBS_WANTKEYBOARDINPUT)
		{
			const LRESULT answer = Send(win.parent, WM_VKEYTOITEM, MAKEWPARAM(key, m_current), reinterpret_cast<LPARAM>(win.hwnd));
			if(answer == -2 || !win.alive)
				return;
			if(answer >= 0)
			{
				MoveTo(static_cast<int>(answer), false);
				return;
			}
		}
		const bool shift = QS_GetKeyState(VK_SHIFT) < 0;
		const int current = std::max(0, m_current);
		switch(key)
		{
		case VK_UP: case VK_LEFT: MoveTo(current - 1, shift); break;
		case VK_DOWN: case VK_RIGHT: MoveTo(m_current < 0 ? 0 : current + 1, shift); break;
		case VK_PRIOR: MoveTo(current - std::max(1, PageRows() - 1), shift); break;
		case VK_NEXT: MoveTo(current + std::max(1, PageRows() - 1), shift); break;
		case VK_HOME: MoveTo(0, shift); break;
		case VK_END: MoveTo(static_cast<int>(m_rows.size()) - 1, shift); break;
		case VK_SPACE:
			if(Multi() && m_current >= 0 && m_current < static_cast<int>(m_rows.size()))
			{
				m_rows[m_current].selected = !m_rows[m_current].selected;
				Refresh();
				Selected();
			}
			break;
		}
	}

	std::vector<Row> m_rows;
	int m_current = -1, m_anchor = -1, m_top = 0, m_height = 13, m_extent = 0;
	int m_wantVertical = -1, m_wantHorizontal = -1;
	bool m_drag = false, m_changed = false;
};

/////////////////////////////////////////////////////////////////////////////
// Drop-down list

class ComboBox;

class ComboPopup : public QWidget
{
public:
	explicit ComboPopup(ComboBox &combo, QWidget *parent);
	void Follow();

	int top = 0, hot = -1;

protected:
	void paintEvent(QPaintEvent *event) override;
	void PaintAll(QPainter &p) const;
	QImage Picture() const;
	QRect ListRect() const;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void hideEvent(QHideEvent *event) override;
	void timerEvent(QTimerEvent *event) override;

private:
	QRect Track() const;
	int RowAt(QPoint point) const;
	ComboBox &m_combo;
	bool m_drag = false, m_armed = false;
	int m_grab = 0;
	QBasicTimer m_scroll;
};

class ComboBox : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		const int count = static_cast<int>(rows.size()), index = static_cast<int>(wParam);
		const bool valid = index >= 0 && index < count;
		switch(message)
		{
		case WM_NCCREATE:
			m_dropHeight = win.rect.height();
			win.rect.setHeight(ClosedHeight());
			win.style &= ~WS_BORDER;
			win.exStyle &= ~WS_EX_CLIENTEDGE;
			return TRUE;
		case WM_CREATE:
			if(Editable())
			{
				const DWORD style = WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ((win.style & CBS_UPPERCASE) ? ES_UPPERCASE : 0) | ((win.style & CBS_LOWERCASE) ? ES_LOWERCASE : 0) | (win.style & WS_DISABLED);
				m_edit = QS_CreateWindowEx(WS_EX_NOPARENTNOTIFY, WC_EDITW, L"", style, 0, 0, 1, 1, win.hwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(1001)), win.instance, nullptr);
				PlaceEdit();
			}
			return 0;
		case WM_NCHITTEST: return HTCLIENT;
		case WM_NCCALCSIZE: return 0;
		case WM_GETDLGCODE:
		{
			LRESULT code = DLGC_WANTCHARS | DLGC_WANTARROWS;
			const auto *msg = reinterpret_cast<const MSG *>(lParam);
			if(msg && m_popup && msg->message == WM_KEYDOWN && (msg->wParam == VK_RETURN || msg->wParam == VK_ESCAPE))
				code |= DLGC_WANTMESSAGE;
			return code;
		}
		case WM_WINDOWPOSCHANGING:
		{
			auto &pos = *reinterpret_cast<WINDOWPOS *>(lParam);
			if(!(pos.flags & SWP_NOSIZE))
			{
				if(pos.cy > ClosedHeight() + 4)
					m_dropHeight = pos.cy;
				pos.cy = ClosedHeight();
			}
			return 0;
		}
		case WM_SETFONT:
			Control::Proc(message, wParam, lParam);
			if(m_edit)
				QS_SendMessage(m_edit, WM_SETFONT, wParam, lParam);
			if(win.outer && win.rect.height() != ClosedHeight())
				QS_SetWindowPos(win.hwnd, nullptr, 0, 0, win.rect.width(), ClosedHeight(), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			PlaceEdit();
			return 0;
		case WM_SIZE: PlaceEdit(); return 0;
		case WM_ENABLE:
			if(m_edit)
				QS_EnableWindow(m_edit, wParam != 0);
			Refresh();
			return 0;
		case CB_ADDSTRING: return Insert((win.style & CBS_SORT) ? SortedPlace(rows, TextOf(lParam)) : count, lParam);
		case CB_INSERTSTRING: return Insert(index < 0 ? count : std::min(index, count), lParam);
		case CB_DELETESTRING:
			if(!valid)
				return CB_ERR;
			rows.erase(rows.begin() + index);
			if(current == index)
				current = -1;
			else if(current > index)
				current--;
			Refresh();
			return count - 1;
		case CB_RESETCONTENT:
			rows.clear();
			current = -1;
			if(m_edit)
				SetEdit(L"");
			Refresh();
			return 0;
		case CB_GETCOUNT: return count;
		case CB_GETCURSEL: return current;
		case CB_SETCURSEL:
			SetCurrent(valid ? index : -1);
			return valid ? index : CB_ERR;
		case CB_GETLBTEXT:
			if(!valid)
				return CB_ERR;
			if(!HasStrings())
			{
				*reinterpret_cast<LPARAM *>(lParam) = rows[index].data;
				return sizeof(LPARAM);
			}
			::lstrcpyW(reinterpret_cast<LPWSTR>(lParam), rows[index].text.c_str());
			return static_cast<LRESULT>(rows[index].text.size());
		case CB_GETLBTEXTLEN: return valid ? static_cast<LRESULT>(HasStrings() ? rows[index].text.size() : sizeof(LPARAM)) : CB_ERR;
		case CB_GETITEMDATA: return valid ? rows[index].data : CB_ERR;
		case CB_SETITEMDATA:
			if(!valid)
				return CB_ERR;
			rows[index].data = lParam;
			return 0;
		case CB_FINDSTRING: return count ? FindRow(rows, index, TextOf(lParam), false) : CB_ERR;
		case CB_FINDSTRINGEXACT: return count ? FindRow(rows, index, TextOf(lParam), true) : CB_ERR;
		case CB_SELECTSTRING:
		{
			const int found = count ? FindRow(rows, index, TextOf(lParam), false) : -1;
			if(found >= 0)
				SetCurrent(found);
			return found;
		}
		case CB_SHOWDROPDOWN: wParam ? Open() : Close(false); return TRUE;
		case CB_GETDROPPEDSTATE: return m_popup != nullptr;
		case CB_SETDROPPEDWIDTH: m_dropWidth = index; return std::max(m_dropWidth, win.rect.width());
		case CB_GETDROPPEDWIDTH: return std::max(m_dropWidth, win.rect.width());
		case CB_GETDROPPEDCONTROLRECT: *reinterpret_cast<RECT *>(lParam) = R(QRect(win.OuterOrigin(), QSize(win.rect.width(), std::max(m_dropHeight, win.rect.height())))); return TRUE;
		case CB_SETITEMHEIGHT:
			if(index == -1)
				m_closed = static_cast<int>(lParam) + Scale(6);
			else
				m_row = static_cast<int>(lParam);
			if(win.outer && index == -1)
				QS_SetWindowPos(win.hwnd, nullptr, 0, 0, win.rect.width(), ClosedHeight(), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			return 0;
		case CB_GETITEMHEIGHT: return index == -1 ? ClosedHeight() - Scale(6) : RowHeight();
		case CB_LIMITTEXT:
			if(m_edit)
				QS_SendMessage(m_edit, EM_SETLIMITTEXT, wParam, 0);
			return TRUE;
		case CB_GETEDITSEL: return m_edit ? QS_SendMessage(m_edit, EM_GETSEL, wParam, lParam) : CB_ERR;
		case CB_SETEDITSEL: return m_edit ? QS_SendMessage(m_edit, EM_SETSEL, static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))) : CB_ERR;
		case CB_SETCUEBANNER:
			m_cue = lParam ? reinterpret_cast<LPCWSTR>(lParam) : L"";
			if(m_edit)
				QS_SendMessage(m_edit, EM_SETCUEBANNER, 0, lParam);
			Refresh();
			return TRUE;
		case CB_SETMINVISIBLE: m_visible = std::max(1, index); return TRUE;
		case CB_GETMINVISIBLE: return m_visible;
		case CB_GETTOPINDEX: return m_popup ? m_popup->top : m_top;
		case CB_SETTOPINDEX:
			m_top = index;
			if(m_popup)
			{
				m_popup->top = std::clamp(index, 0, std::max(0, count - PageRows()));
				m_popup->update();
			}
			return 0;
		case CB_INITSTORAGE: case CB_SETHORIZONTALEXTENT: case CB_SETEXTENDEDUI: return 0;
		case CB_GETEXTENDEDUI: return FALSE;
		case WM_SETTEXT:
			if(m_edit)
				return QS_SendMessage(m_edit, message, wParam, lParam);
			return CB_ERR;
		case WM_GETTEXT:
			if(m_edit)
				return QS_SendMessage(m_edit, message, wParam, lParam);
			return SendText(CurrentText(), wParam, lParam);
		case WM_GETTEXTLENGTH:
			if(m_edit)
				return QS_SendMessage(m_edit, message, wParam, lParam);
			return static_cast<LRESULT>(CurrentText().size());
		case WM_COMMAND:
			if(reinterpret_cast<HWND>(lParam) == m_edit && m_edit)
			{
				switch(HIWORD(wParam))
				{
				case EN_CHANGE:
					if(!m_silent)
					{
						current = -1;
						Command(CBN_EDITCHANGE);
					}
					break;
				case EN_UPDATE:
					if(!m_silent)
						Command(CBN_EDITUPDATE);
					break;
				case EN_SETFOCUS: GotFocus(true); break;
				case EN_KILLFOCUS: GotFocus(false); break;
				}
				return 0;
			}
			break;
		case WM_SETFOCUS:
			if(m_edit)
			{
				QS_SetFocus(m_edit);
				QS_SendMessage(m_edit, EM_SETSEL, 0, -1);
			} else
			{
				GotFocus(true);
			}
			Refresh();
			return 0;
		case WM_KILLFOCUS:
			if(!m_edit)
				GotFocus(false);
			Refresh();
			return 0;
		case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
			if(m_popup)
			{
				Close(false);
				return 0;
			}
			// То же самое нажатие, которым список только что закрыли
			if(dismissed.isValid() && dismissed.elapsed() < 20)
				return 0;
			if(!Focused())
				QS_SetFocus(win.hwnd);
			if(win.alive && (!m_edit || Unpack(lParam).x() >= ButtonRect().x()))
				Open();
			return 0;
		case WM_MOUSEWHEEL:
			if(m_popup)
				return 0;
			if(!WheelMayChange(Focused()))
				break;
			// Как и у чисел: достаточно навести мышь, фокус остаётся где был
			if(const int rows = WheelRows(win, wParam, 1))
				Step(rows > 0 ? 1 : -1);
			return 0;
		case WM_KEYDOWN: case WM_SYSKEYDOWN:
			if(Key(wParam, message == WM_SYSKEYDOWN))
				return 0;
			break;
		case WM_CHAR:
			if(!m_edit && wParam >= L' ')
			{
				Typed(static_cast<wchar_t>(wParam));
				return 0;
			}
			break;
		case WM_GETOBJECT: return 0;
		case WM_DESTROY: Close(false, true); break;
		}
		return Control::Proc(message, wParam, lParam);
	}

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const QRect rect = Rect();
		const bool enabled = win.Enabled(), hot = Hot(win) || m_popup;
		if(Editable())
		{
			const GivenColors given = AskColors(win, WM_CTLCOLOREDIT);
			FillPanel(p, rect, enabled ? given.back : c.off, Focused() ? c.accent : enabled ? c.border : c.offBorder, 3);
		} else
		{
			PaintButtonFace(p, rect, enabled, hot, false, Focused());
			const QRect inside = rect.adjusted(Scale(5), 1, -ButtonRect().width(), -1);
			if(OwnerDraw())
			{
				if(current >= 0)
				{
					DRAWITEMSTRUCT item{};
					item.CtlType = ODT_COMBOBOX;
					item.itemID = current;
					item.itemAction = ODA_DRAWENTIRE;
					item.itemState = ODS_COMBOBOXEDIT | (enabled ? 0 : ODS_DISABLED);
					item.itemData = rows[current].data;
					DrawByOwner(win, p, rect.adjusted(3, 3, -ButtonRect().width(), -3), item);
				}
			} else
			{
				const GivenColors given = AskColors(win, WM_CTLCOLORLISTBOX);
				QRect text = inside;
				if(current >= 0 && images)
				{
					const QImage image = ListImage(images, rows[current].image);
					p.drawImage(QPoint(text.x(), (rect.height() - image.height()) / 2), image);
					text.adjust(ListImageSize(images).width() + Scale(4), 0, 0, 0);
				}
				const bool empty = current < 0 && !m_cue.empty();
				DrawLabel(p, text, empty ? m_cue : CurrentText(), DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS, !enabled || empty ? c.muted : given.text);
			}
			if(Focused() && ShowCues() && !m_popup)
				PaintFocus(p, rect.adjusted(1, 1, -1, -1));
		}
		PaintChevron(p, ButtonRect(), 0, enabled ? (hot ? c.text : c.arrow) : c.arrowOff, Scale(7));
	}

	/////////////////////////////////////////////////////////////////////////
	// Для раскрытого списка

	int RowHeight() const { return m_row > 0 ? m_row : std::max(TextHeight(), images ? ListImageSize(images).height() : 0) + (OwnerDraw() ? 0 : Scale(4)); }
	int PageRows() const
	{
		const int count = static_cast<int>(rows.size());
		return std::clamp(count, 1, m_page);
	}
	bool OwnerDraw() const { return (win.style & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) != 0; }

	// Порядок как в Windows: строка уже текущая, когда программа слышит CBN_SELENDOK, а о самой смене —
	// последней. Щелчок сообщает о ней всегда, клавиша — только если строку навели мышью
	void Accept(int row, bool clicked)
	{
		const HWND wnd = win.hwnd;
		const bool valid = row >= 0 && row < static_cast<int>(rows.size()), changed = valid && row != current;
		if(changed || (valid && m_edit))
			SetCurrent(row);
		Close(valid);
		if(valid && (clicked || changed) && W(wnd))
			Command(CBN_SELCHANGE);
	}

	void PopupHidden()
	{
		if(!m_popup)
			return;
		ComboPopup *popup = std::exchange(m_popup, nullptr);
		m_top = popup->top;
		Bury(popup);
		if(!win.alive)
			return;
		Refresh();
		if(!m_dying)
		{
			Command(std::exchange(m_accept, false) ? CBN_SELENDOK : CBN_SELENDCANCEL);
			if(win.alive)
				Command(CBN_CLOSEUP);
		}
	}

	void Rescaled(int from, int to) override
	{
		m_dropHeight = ::MulDiv(m_dropHeight, to, from);
		Control::Rescaled(from, to);
	}

	bool ForwardKey(QKeyEvent *event)
	{
		HandleEvent(m_edit ? W(m_edit) : &win, win.area, event, [](QEvent *) { return true; });
		return true;
	}

	std::vector<Row> rows;
	QElapsedTimer dismissed;  // когда раскрытый список закрыли щелчком мимо него
	int current = -1;
	HIMAGELIST images = nullptr;

	std::wstring CurrentText() const { return current >= 0 && current < static_cast<int>(rows.size()) ? rows[current].text : std::wstring(); }

protected:
	bool Editable() const { return (win.style & 3) != CBS_DROPDOWNLIST; }
	bool HasStrings() const { return !OwnerDraw() || (win.style & CBS_HASSTRINGS); }
	std::wstring TextOf(LPARAM lParam) const { return HasStrings() && lParam ? reinterpret_cast<LPCWSTR>(lParam) : L""; }
	virtual int ClosedHeight() const { return m_closed > 0 ? m_closed : TextHeight() + Scale(8); }
	QRect ButtonRect() const { const int width = std::min(Scale(17), Size().width()); return QRect(Size().width() - width, 0, width, Size().height()); }

	LRESULT Insert(int place, LPARAM lParam)
	{
		Row row;
		if(HasStrings())
			row.text = TextOf(lParam);
		else
			row.data = lParam;
		rows.insert(rows.begin() + place, std::move(row));
		if(current >= place)
			current++;
		return place;
	}

	void SetEdit(const std::wstring &text)
	{
		m_silent = true;
		QS_SendMessage(m_edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
		if(Focused())
			QS_SendMessage(m_edit, EM_SETSEL, 0, -1);
		m_silent = false;
	}

	void SetCurrent(int index)
	{
		current = index;
		if(m_edit)
			SetEdit(CurrentText());
		if(m_popup)
		{
			m_popup->hot = index;
			m_popup->Follow();
		}
		Refresh();
	}

	void PlaceEdit()
	{
		if(!m_edit || !win.outer)
			return;
		const QRect rect = Rect().adjusted(3, 3, -Scale(20), -3);
		QS_SetWindowPos(m_edit, nullptr, rect.x(), rect.y(), rect.width(), rect.height(), SWP_NOZORDER | SWP_NOACTIVATE);
	}

	void GotFocus(bool on)
	{
		if(!on && m_popup)
			Close(false);
		Command(on ? CBN_SETFOCUS : CBN_KILLFOCUS);
		Refresh();
	}

	void Step(int by)
	{
		const int count = static_cast<int>(rows.size());
		if(!count)
			return;
		const int from = m_popup && m_popup->hot >= 0 ? std::min(m_popup->hot, count - 1) : current;
		const int next = std::clamp(from < 0 ? (by > 0 ? 0 : count - 1) : from + by, 0, count - 1);
		if(next != from)
			Choose(next);
	}

	// Клавиши меняют значение сразу, даже в раскрытом списке: Esc потом его не вернёт
	void Choose(int row)
	{
		SetCurrent(row);
		if(!m_popup)
			Command(CBN_SELENDOK);
		if(win.alive)
			Command(CBN_SELCHANGE);
	}

	bool Key(WPARAM key, bool alt)
	{
		switch(key)
		{
		case VK_F4: if(alt) return false; m_popup ? Accept(m_popup->hot, false) : Open(); return true;
		case VK_UP: case VK_DOWN:
			if(alt)
				m_popup ? Accept(m_popup->hot, false) : Open();
			else
				Step(key == VK_UP ? -1 : 1);
			return true;
		case VK_LEFT: case VK_RIGHT:
			if(m_edit)
				return false;
			Step(key == VK_LEFT ? -1 : 1);
			return true;
		case VK_PRIOR: Step(-std::max(1, PageRows() - 1)); return true;
		case VK_NEXT: Step(std::max(1, PageRows() - 1)); return true;
		case VK_HOME: case VK_END:
			if(m_edit)
				return false;
			Step(key == VK_HOME ? -1000000 : 1000000);
			return true;
		case VK_RETURN: if(m_popup) return Accept(m_popup->hot, false), true; return false;
		case VK_ESCAPE: if(m_popup) return Close(false), true; return false;
		}
		return false;
	}

	void Typed(wchar_t c)
	{
		if(rows.empty())
			return;
		// Набранное подряд — это слово, а не отдельные буквы
		if(!m_typing.isValid() || m_typing.elapsed() > 900)
			m_word.clear();
		m_typing.start();
		const bool same = !m_word.empty() && std::all_of(m_word.begin(), m_word.end(), [c](wchar_t x) { return x == c; });
		m_word += c;
		const int from = m_popup ? m_popup->hot : current;
		int found = same ? -1 : FindRow(rows, from - 1, m_word, false);
		if(found < 0 && (same || m_word.size() == 1))
			found = FindRow(rows, from, std::wstring(1, c), false);
		if(found >= 0 && !(m_popup && found == m_popup->hot))
			Choose(found);
	}

	void Open()
	{
		if(m_popup || !win.Enabled() || !win.Shown() || !win.area)
			return;
		const HWND wnd = win.hwnd;
		Command(CBN_DROPDOWN);  // список может заполняться прямо здесь
		if(!W(wnd) || m_popup)
			return;
		m_popup = new ComboPopup(*this, win.area);
		const int count = static_cast<int>(rows.size()), row = RowHeight();
		const QPoint origin = win.OuterOrigin();
		MONITORINFO monitor{};
		monitor.cbSize = sizeof(monitor);
		::GetMonitorInfoW(::MonitorFromPoint({origin.x(), origin.y()}, MONITOR_DEFAULTTONEAREST), &monitor);
		// Сколько строк: столько, сколько есть, но не больше заданного и не дальше края экрана
		const int below = monitor.rcWork.bottom - origin.y() - win.rect.height() - 2, above = origin.y() - monitor.rcWork.top - 2;
		m_page = std::max(1, m_visible);
		const int wanted = std::min(std::max(count, 1), m_page) * row + 2;
		const bool down = wanted <= below || below >= above;
		m_page = std::max(1, std::min(m_page, ((down ? below : above) - 2) / row));
		const int height = std::min(std::max(count, 1), m_page) * row + 2;
		int width = std::max(m_dropWidth, win.rect.width());
		width = std::min<int>(width, monitor.rcWork.right - monitor.rcWork.left);
		const int x = std::clamp<int>(origin.x(), monitor.rcWork.left, std::max<int>(monitor.rcWork.left, monitor.rcWork.right - width));
		m_popup->hot = current;
		m_popup->top = std::clamp(current - m_page / 2, 0, std::max(0, count - PageRows()));
		m_popup->setGeometry(x, down ? origin.y() + win.rect.height() : origin.y() - height, width, height);
		m_popup->show();
		Refresh();
	}

	void Close(bool accept, bool dying = false)
	{
		if(!m_popup)
			return;
		m_accept = accept;
		m_dying = dying;
		m_popup->hide();
		m_dying = false;
	}

	HWND m_edit = nullptr;
	QPointer<ComboPopup> m_popup;
	int m_dropHeight = 0, m_dropWidth = 0, m_row = 0, m_closed = 0, m_visible = 30, m_page = 30, m_top = 0;
	bool m_silent = false, m_accept = false, m_dying = false;
	std::wstring m_cue, m_word;
	QElapsedTimer m_typing;
};

ComboPopup::ComboPopup(ComboBox &combo, QWidget *parent) : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint), m_combo(combo)
{
	setMouseTracking(true);
	setAttribute(Qt::WA_OpaquePaintEvent);
	// Щелчок, который закрыл список, больше ничего не нажимает
	setAttribute(Qt::WA_NoMouseReplay);
	setFont(combo.Font());
}

QRect ComboPopup::Track() const
{
	if(static_cast<int>(m_combo.rows.size()) <= m_combo.PageRows())
		return {};
	const int bar = Metric(SM_CXVSCROLL);
	return QRect(width() - 1 - bar, 1, bar, height() - 2);
}

int ComboPopup::RowAt(QPoint point) const
{
	const QRect list = rect().adjusted(1, 1, -1 - Track().width(), -1);
	if(!list.contains(point))
		return -1;
	const int row = top + (point.y() - 1) / m_combo.RowHeight();
	return row < static_cast<int>(m_combo.rows.size()) ? row : -1;
}

void ComboPopup::Follow()
{
	const int page = m_combo.PageRows();
	if(hot >= 0 && hot < top)
		top = hot;
	else if(hot >= top + page)
		top = hot - page + 1;
	update();
}

QRect ComboPopup::ListRect() const { return rect().adjusted(1, 1, -1 - Track().width(), -1); }

QImage ComboPopup::Picture() const
{
	QImage image(size(), QImage::Format_RGB32);
	QPainter p(&image);
	PaintAll(p);
	return image;
}

void ComboPopup::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	PaintAll(p);
	if(IsMoving(this))
		ShowMoving(p, this, Picture());
}

void ComboPopup::PaintAll(QPainter &p) const
{
	const Palette &c = Colors();
	p.setFont(m_combo.Font());
	const GivenColors given = AskColors(m_combo.win, WM_CTLCOLORLISTBOX);
	p.fillRect(rect(), given.back);
	const QRect track = Track();
	const int row = m_combo.RowHeight(), count = static_cast<int>(m_combo.rows.size());
	for(int i = top, y = 1; i < count && y < height() - 1; i++, y += row)
	{
		const QRect line(1, y, width() - 2 - track.width(), row);
		const bool selected = i == hot;
		if(m_combo.OwnerDraw())
		{
			DRAWITEMSTRUCT item{};
			item.CtlType = ODT_COMBOBOX;
			item.itemID = i;
			item.itemAction = ODA_DRAWENTIRE;
			item.itemState = selected ? ODS_SELECTED : 0;
			item.itemData = m_combo.rows[i].data;
			DrawByOwner(m_combo.win, p, line, item);
			continue;
		}
		if(selected)
			p.fillRect(line, c.selection);
		QRect text = line.adjusted(Scale(4), 0, -2, 0);
		if(m_combo.images)
		{
			const QImage image = ListImage(m_combo.images, m_combo.rows[i].image);
			text.adjust(m_combo.rows[i].indent * Scale(10), 0, 0, 0);
			p.drawImage(QPoint(text.x(), y + (row - image.height()) / 2), image);
			text.adjust(ListImageSize(m_combo.images).width() + Scale(4), 0, 0, 0);
		}
		DrawLabel(p, text, m_combo.rows[i].text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS, selected ? c.selectionText : given.text);
	}
	if(!track.isEmpty())
	{
		ScrollState state;
		state.high = count - 1;
		state.page = static_cast<UINT>(m_combo.PageRows());
		state.pos = top;
		ScrollBar::Paint(p, track, state, true, track.contains(mapFromGlobal(CursorPos())) ? SB_THUMBTRACK + 1 : 0, m_drag ? SB_THUMBTRACK + 1 : 0);
	}
	p.setPen(c.border);
	p.setBrush(Qt::NoBrush);
	p.drawRect(rect().adjusted(0, 0, -1, -1));
}

void ComboPopup::mouseMoveEvent(QMouseEvent *event)
{
	const QPoint point = event->position().toPoint();
	const int count = static_cast<int>(m_combo.rows.size()), page = m_combo.PageRows();
	if(m_drag)
	{
		const QRect track = Track();
		ScrollState state;
		state.high = count - 1;
		state.page = static_cast<UINT>(page);
		state.pos = top;
		const QRect thumb = ScrollBar::Thumb(track, state, true);
		const int arrow = thumb.isNull() ? 0 : std::min(track.width(), track.height() / 2);
		const int space = track.height() - 2 * arrow - thumb.height();
		if(space > 0)
			top = std::clamp(::MulDiv(point.y() - m_grab - track.y() - arrow, count - page, space), 0, count - page);
		update();
		return;
	}
	const int row = RowAt(point);
	if(row >= 0)
		m_armed = true;
	if(row >= 0 && row != hot)
	{
		hot = row;
		update();
	}
	// Протянули с нажатой кнопкой за край: список едет сам
	if((event->buttons() & Qt::LeftButton) && !rect().contains(point) && m_armed)
	{
		if(!m_scroll.isActive())
			m_scroll.start(60, this);
	} else
	{
		m_scroll.stop();
	}
}

void ComboPopup::timerEvent(QTimerEvent *)
{
	const QPoint point = mapFromGlobal(CursorPos());
	const int count = static_cast<int>(m_combo.rows.size());
	if(point.y() < 0)
		hot = std::max(0, hot - 1);
	else if(point.y() >= height())
		hot = std::min(count - 1, hot + 1);
	Follow();
}

void ComboPopup::mousePressEvent(QMouseEvent *event)
{
	const QPoint point = event->position().toPoint();
	if(!rect().contains(point))
	{
		// Щелчок мимо только закрывает список. Если закрыть его сразу, Qt отдаст нажатие ещё и
		// окну под мышью: поле откроет список снова, а вид захватит мышь и не дождётся
		// отпускания. Поэтому список остаётся, пока нажатие не разобрано.
		m_combo.dismissed.start();
		QMetaObject::invokeMethod(this, [this] { hide(); }, Qt::QueuedConnection);
		return;
	}
	const QRect track = Track();
	if(track.contains(point))
	{
		const int count = static_cast<int>(m_combo.rows.size()), page = m_combo.PageRows();
		ScrollState state;
		state.high = count - 1;
		state.page = static_cast<UINT>(page);
		state.pos = top;
		const QRect thumb = ScrollBar::Thumb(track, state, true);
		if(thumb.contains(point))
		{
			m_drag = true;
			m_grab = point.y() - thumb.y();
		} else
		{
			const int part = ScrollBar::Part(track, state, true, point);
			top = std::clamp(top + (part == SB_LINEUP ? -1 : part == SB_LINEDOWN ? 1 : part == SB_PAGEUP ? -page : page), 0, std::max(0, count - page));
		}
		update();
		return;
	}
	m_armed = true;
}

void ComboPopup::mouseReleaseEvent(QMouseEvent *event)
{
	m_scroll.stop();
	if(std::exchange(m_drag, false))
	{
		update();
		return;
	}
	const int row = RowAt(event->position().toPoint());
	if(row >= 0 && m_armed)
		m_combo.Accept(row, true);
}

void ComboPopup::wheelEvent(QWheelEvent *event)
{
	const int rows = event->angleDelta().y() / 40;
	Glide glide(this, [this] { return Picture(); }, ListRect(), true);
	const int was = top;
	top = std::clamp(top - rows, 0, std::max(0, static_cast<int>(m_combo.rows.size()) - m_combo.PageRows()));
	glide.Go(0, (top - was) * m_combo.RowHeight());
	const int row = RowAt(event->position().toPoint());
	if(row >= 0)
		hot = row;
	update();
}

void ComboPopup::keyPressEvent(QKeyEvent *event) { m_combo.ForwardKey(event); }
void ComboPopup::hideEvent(QHideEvent *) { m_combo.PopupHidden(); }

/////////////////////////////////////////////////////////////////////////////
// List with pictures

class ComboBoxEx : public ComboBox
{
public:
	using ComboBox::ComboBox;

	int ClosedHeight() const override { return std::max(TextHeight() + Scale(9), (images ? ListImageSize(images).height() : 0) + Scale(6)); }

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case CBEM_INSERTITEMW:
		{
			const auto &item = *reinterpret_cast<const COMBOBOXEXITEMW *>(lParam);
			const int place = item.iItem < 0 ? static_cast<int>(rows.size()) : std::min(static_cast<int>(item.iItem), static_cast<int>(rows.size()));
			rows.insert(rows.begin() + place, Row{});
			Assign(rows[place], item);
			if(current >= place)
				current++;
			return place;
		}
		case CBEM_SETITEMW:
		{
			const auto &item = *reinterpret_cast<const COMBOBOXEXITEMW *>(lParam);
			if(item.iItem < 0 || item.iItem >= static_cast<INT_PTR>(rows.size()))
				return FALSE;
			Assign(rows[item.iItem], item);
			Refresh();
			return TRUE;
		}
		case CBEM_GETITEMW:
		{
			auto &item = *reinterpret_cast<COMBOBOXEXITEMW *>(lParam);
			if(item.iItem < 0 || item.iItem >= static_cast<INT_PTR>(rows.size()))
				return FALSE;
			const Row &row = rows[item.iItem];
			if((item.mask & CBEIF_TEXT) && item.pszText)
				SendText(row.text, item.cchTextMax, reinterpret_cast<LPARAM>(item.pszText));
			if(item.mask & CBEIF_LPARAM)
				item.lParam = row.data;
			if(item.mask & CBEIF_IMAGE)
				item.iImage = row.image;
			if(item.mask & CBEIF_INDENT)
				item.iIndent = row.indent;
			return TRUE;
		}
		case CBEM_DELETEITEM: return ComboBox::Proc(CB_DELETESTRING, wParam, lParam);
		case CBEM_SETIMAGELIST:
		{
			const HIMAGELIST old = std::exchange(images, reinterpret_cast<HIMAGELIST>(lParam));
			if(win.outer)
				QS_SetWindowPos(win.hwnd, nullptr, 0, 0, win.rect.width(), ClosedHeight(), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			Refresh();
			return reinterpret_cast<LRESULT>(old);
		}
		case CBEM_GETIMAGELIST: return reinterpret_cast<LRESULT>(images);
		case CBEM_GETCOMBOCONTROL: return reinterpret_cast<LRESULT>(win.hwnd);
		case CBEM_GETEDITCONTROL: return reinterpret_cast<LRESULT>(m_edit);
		case CBEM_SETEXTENDEDSTYLE: case CBEM_GETEXTENDEDSTYLE: return 0;
		}
		return ComboBox::Proc(message, wParam, lParam);
	}

private:
	static void Assign(Row &row, const COMBOBOXEXITEMW &item)
	{
		if((item.mask & CBEIF_TEXT) && item.pszText && item.pszText != LPSTR_TEXTCALLBACKW)
			row.text = item.pszText;
		if(item.mask & CBEIF_LPARAM)
			row.data = item.lParam;
		if(item.mask & CBEIF_IMAGE)
			row.image = item.iImage;
		if(item.mask & CBEIF_INDENT)
			row.indent = item.iIndent;
	}
};

}  // namespace

void RegisterLists()
{
	AddControl<ListBox>(WC_LISTBOXW);
	AddControl<ComboBox>(WC_COMBOBOXW, CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW);
	AddControl<ComboBoxEx>(WC_COMBOBOXEXW, CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW);
}

}  // namespace qs

using namespace qs;

BOOL WINAPI QS_GetComboBoxInfo(HWND combo, PCOMBOBOXINFO info)
{
	const Win *win = W(combo);
	if(!win)
		return IsFake(combo) ? FALSE : ::GetComboBoxInfo(combo, info);
	const int button = std::min(Scale(17), win->client.width());
	info->rcItem = R(QRect(3, 3, win->client.width() - Scale(20) - 3, win->client.height() - 6));
	info->rcButton = R(QRect(win->client.width() - button, 0, button, win->client.height()));
	info->stateButton = 0;
	info->hwndCombo = combo;
	info->hwndItem = win->children.empty() ? nullptr : win->children.front()->hwnd;
	info->hwndList = nullptr;
	return TRUE;
}
