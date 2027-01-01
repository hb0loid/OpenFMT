/*
 * ctl_view.cpp
 * ------------
 * Purpose: Tables with a header and trees.
 * Authors: OpenFMT
 */

#include "controls.h"
#include "../mfc/treelook.h"

#include <algorithm>

namespace qs
{

namespace
{

// Правка подписи прямо в строке: обычное поле ввода поверх неё
class LabelEdit
{
public:
	HWND edit = nullptr;

	void Begin(Win &win, const QRect &rect, const std::wstring &text, HFONT font, std::function<void(bool)> done)
	{
		m_done = std::move(done);
		edit = QS_CreateWindowEx(WS_EX_NOPARENTNOTIFY, WC_EDITW, text.c_str(), WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, rect.x(), rect.y(), rect.width(), rect.height(), win.hwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(1)), win.instance, nullptr);
		QS_SendMessage(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
		QS_SetWindowSubclass(edit, Hook, 1, reinterpret_cast<DWORD_PTR>(this));
		QS_SendMessage(edit, EM_SETSEL, 0, -1);
		QS_SetWindowPos(edit, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		QS_SetFocus(edit);
	}

	void Finish(bool accept)
	{
		if(!edit || m_busy)
			return;
		m_busy = true;
		const auto done = std::exchange(m_done, nullptr);
		if(done)
			done(accept);
		const HWND wnd = std::exchange(edit, nullptr);
		QS_DestroyWindow(wnd);
		m_busy = false;
	}

	std::wstring Text() const
	{
		std::wstring text(static_cast<size_t>(QS_GetWindowTextLength(edit)) + 1, 0);
		text.resize(static_cast<size_t>(QS_GetWindowText(edit, text.data(), static_cast<int>(text.size()))));
		return text;
	}

private:
	static LRESULT CALLBACK Hook(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data)
	{
		auto *self = reinterpret_cast<LabelEdit *>(data);
		switch(message)
		{
		case WM_GETDLGCODE: return DLGC_WANTALLKEYS | DLGC_HASSETSEL;
		case WM_KEYDOWN:
			if(wParam == VK_RETURN || wParam == VK_ESCAPE)
			{
				self->Finish(wParam == VK_RETURN);
				return 0;
			}
			break;
		case WM_CHAR:
			if(wParam == L'\r' || wParam == 27)
				return 0;
			break;
		case WM_KILLFOCUS:
		{
			const LRESULT result = QS_DefSubclassProc(wnd, message, wParam, lParam);
			self->Finish(true);
			return result;
		}
		}
		return QS_DefSubclassProc(wnd, message, wParam, lParam);
	}

	std::function<void(bool)> m_done;
	bool m_busy = false;
};

// Строка, которую ищут набором с клавиатуры
class TypedWord
{
public:
	const std::wstring &Add(wchar_t c)
	{
		if(!m_time.isValid() || m_time.elapsed() > 900)
			m_word.clear();
		m_time.start();
		m_word += c;
		return m_word;
	}
	bool Repeated() const { return std::all_of(m_word.begin(), m_word.end(), [this](wchar_t c) { return c == m_word[0]; }); }

private:
	std::wstring m_word;
	QElapsedTimer m_time;
};

/////////////////////////////////////////////////////////////////////////////
// Header

struct Column
{
	std::wstring text;
	int width = 10, format = 0, image = -1;
	LPARAM data = 0;
};

class Header : public Control
{
public:
	using Control::Control;
	std::vector<Column> columns;
	int shift = 0;                      // прокрутка таблицы
	std::function<void(int)> clicked;   // щелчок по столбцу
	std::function<void()> resized;
	std::function<int(int)> fit;        // нужная ширина столбца по двойному щелчку

	QRect ColumnRect(int index) const
	{
		int x = -shift;
		for(int i = 0; i < index; i++)
			x += columns[i].width;
		return QRect(x, 0, columns[index].width, Size().height());
	}

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		const int index = static_cast<int>(wParam), count = static_cast<int>(columns.size());
		switch(message)
		{
		case HDM_GETITEMCOUNT: return count;
		case HDM_GETITEMW:
		{
			if(index < 0 || index >= count)
				return FALSE;
			auto &item = *reinterpret_cast<HDITEMW *>(lParam);
			const Column &column = columns[index];
			if(item.mask & HDI_WIDTH) item.cxy = column.width;
			if((item.mask & HDI_TEXT) && item.pszText) SendText(column.text, item.cchTextMax, reinterpret_cast<LPARAM>(item.pszText));
			if(item.mask & HDI_FORMAT) item.fmt = column.format;
			if(item.mask & HDI_LPARAM) item.lParam = column.data;
			if(item.mask & HDI_IMAGE) item.iImage = column.image;
			if(item.mask & HDI_ORDER) item.iOrder = index;
			return TRUE;
		}
		case HDM_SETITEMW:
		{
			if(index < 0 || index >= count)
				return FALSE;
			const auto &item = *reinterpret_cast<const HDITEMW *>(lParam);
			Column &column = columns[index];
			if((item.mask & HDI_TEXT) && item.pszText) column.text = item.pszText;
			if(item.mask & HDI_FORMAT) column.format = item.fmt;
			if(item.mask & HDI_LPARAM) column.data = item.lParam;
			if(item.mask & HDI_IMAGE) column.image = item.iImage;
			if((item.mask & HDI_WIDTH) && column.width != item.cxy)
			{
				column.width = item.cxy;
				if(resized)
					resized();
			}
			Refresh();
			return TRUE;
		}
		case HDM_GETITEMRECT:
			if(index < 0 || index >= count)
				return FALSE;
			*reinterpret_cast<RECT *>(lParam) = R(ColumnRect(index));
			return TRUE;
		case HDM_HITTEST:
		{
			auto &info = *reinterpret_cast<HDHITTESTINFO *>(lParam);
			info.iItem = At(Q(info.pt));
			info.flags = info.iItem < 0 ? HHT_NOWHERE : HHT_ONHEADER;
			return info.iItem;
		}
		case HDM_LAYOUT: return TRUE;
		case WM_SETCURSOR:
			if(Divider(Unpack(static_cast<LPARAM>(::GetMessagePos()))) >= 0 || m_drag >= 0)
			{
				QS_SetCursor(QS_LoadCursor(nullptr, IDC_SIZEWE));
				return TRUE;
			}
			break;
		case WM_LBUTTONDOWN:
		{
			const QPoint point = Unpack(lParam);
			const int divider = Divider(point + win.Origin());
			if(divider >= 0)
			{
				m_drag = divider;
				m_grab = point.x() - columns[divider].width;
			} else
			{
				m_down = At(point);
			}
			QS_SetCapture(win.hwnd);
			Refresh();
			return 0;
		}
		case WM_LBUTTONDBLCLK:
		{
			const int divider = Divider(Unpack(lParam) + win.Origin());
			if(divider >= 0 && fit)
			{
				columns[divider].width = fit(divider);
				Refresh();
				if(resized)
					resized();
				return 0;
			}
			return Proc(WM_LBUTTONDOWN, wParam, lParam);
		}
		case WM_MOUSEMOVE:
			if(m_drag >= 0 && m_drag < count)
			{
				columns[m_drag].width = std::max(0, Unpack(lParam).x() - m_grab);
				Refresh();
				if(resized)
					resized();
			} else
			{
				Refresh();
			}
			return 0;
		case WM_LBUTTONUP:
		{
			const int down = std::exchange(m_down, -1);
			m_drag = -1;
			if(G().capture == &win)
				QS_ReleaseCapture();
			Refresh();
			if(down >= 0 && down == At(Unpack(lParam)) && clicked)
				clicked(down);
			return 0;
		}
		case WM_CAPTURECHANGED: m_drag = m_down = -1; Refresh(); return 0;
		case WM_NCHITTEST: return HTCLIENT;
		}
		return Control::Proc(message, wParam, lParam);
	}

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		p.fillRect(Rect(), c.face);
		const QPoint mouse = CursorPos() - win.Origin();
		for(int i = 0; i < static_cast<int>(columns.size()); i++)
		{
			const QRect rect = ColumnRect(i);
			const bool clickable = clicked != nullptr && (win.style & HDS_BUTTONS);
			if(clickable && (m_down == i || (Hot(win) && rect.contains(mouse))))
				p.fillRect(rect, m_down == i ? c.buttonDown : c.buttonHot);
			p.fillRect(QRect(rect.right(), rect.y() + 3, 1, rect.height() - 6), c.border);
			QRect text = rect.adjusted(Scale(6), 0, -Scale(5), 0);
			if(columns[i].format & (HDF_SORTUP | HDF_SORTDOWN))
			{
				PaintChevron(p, QRect(rect.right() - Scale(16), rect.y(), Scale(12), rect.height()), (columns[i].format & HDF_SORTUP) ? 1 : 0, c.text, Scale(7));
				text.adjust(0, 0, -Scale(14), 0);
			}
			const UINT align = (columns[i].format & HDF_JUSTIFYMASK) == HDF_CENTER ? DT_CENTER : (columns[i].format & HDF_JUSTIFYMASK) == HDF_RIGHT ? DT_RIGHT : DT_LEFT;
			DrawLabel(p, text, columns[i].text, align | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, c.text);
		}
		p.fillRect(QRect(0, Rect().bottom(), Rect().width(), 1), c.border);
	}

private:
	int At(QPoint point) const
	{
		for(int i = 0; i < static_cast<int>(columns.size()); i++)
		{
			if(ColumnRect(i).contains(point))
				return i;
		}
		return -1;
	}

	int Divider(QPoint screen) const
	{
		const QPoint point = screen - win.Origin();
		if(!Rect().contains(point))
			return -1;
		for(int i = static_cast<int>(columns.size()); i-- > 0;)
		{
			const int edge = ColumnRect(i).x() + columns[i].width;
			if(point.x() >= edge - 4 && point.x() <= edge + 3)
				return i;
		}
		return -1;
	}

	int m_drag = -1, m_down = -1, m_grab = 0;
};

/////////////////////////////////////////////////////////////////////////////
// Table

class ListView : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		const int index = static_cast<int>(wParam), count = static_cast<int>(m_items.size());
		const bool valid = index >= 0 && index < count;
		switch(message)
		{
		case WM_CREATE:
		{
			const DWORD style = WS_CHILD | HDS_HORZ | HDS_FULLDRAG | ((win.style & LVS_NOSORTHEADER) ? 0 : HDS_BUTTONS) | ((win.style & LVS_NOCOLUMNHEADER) ? 0 : WS_VISIBLE);
			m_header = QS_CreateWindowEx(WS_EX_NOPARENTNOTIFY, WC_HEADERW, nullptr, style, 0, 0, 0, 0, win.hwnd, nullptr, win.instance, nullptr);
			Header &header = *Head();
			font = header.font = FontFor(SystemFont::Views);
			header.clicked = [this](int column)
			{
				if(win.style & LVS_NOSORTHEADER)
					return;
				NMLISTVIEW info{};
				info.iItem = -1;
				info.iSubItem = column;
				Notify(info.hdr, LVN_COLUMNCLICK);
			};
			header.resized = [this] { UpdateScroll(); };
			header.fit = [this](int column) { return FitColumn(column, false); };
			Layout();
			return 0;
		}
		case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS | (m_edit.edit ? DLGC_WANTALLKEYS : 0);
		case WM_SETFONT:
			Control::Proc(message, wParam, lParam);
			if(m_header)
				QS_SendMessage(m_header, WM_SETFONT, wParam, lParam);
			Layout();
			return 0;
		case LVM_GETHEADER: return reinterpret_cast<LRESULT>(m_header);
		case LVM_SETEXTENDEDLISTVIEWSTYLE:
		{
			const DWORD old = m_extended;
			m_extended = wParam ? ((old & ~static_cast<DWORD>(wParam)) | (static_cast<DWORD>(lParam) & static_cast<DWORD>(wParam))) : static_cast<DWORD>(lParam);
			if((m_extended & LVS_EX_CHECKBOXES) && !(old & LVS_EX_CHECKBOXES))
			{
				for(Item &item : m_items)
					item.state = (item.state & ~LVIS_STATEIMAGEMASK) | INDEXTOSTATEIMAGEMASK(1);
			}
			Refresh();
			return old;
		}
		case LVM_GETEXTENDEDLISTVIEWSTYLE: return m_extended;

		case LVM_INSERTCOLUMNW:
		{
			auto &columns = Head()->columns;
			const int place = std::clamp(index, 0, static_cast<int>(columns.size()));
			columns.insert(columns.begin() + place, Column{});
			SetColumn(columns[place], *reinterpret_cast<const LVCOLUMNW *>(lParam));
			for(Item &item : m_items)
			{
				if(static_cast<int>(item.text.size()) > place)
					item.text.insert(item.text.begin() + place, std::wstring());
			}
			UpdateScroll();
			return place;
		}
		case LVM_SETCOLUMNW:
			if(index < 0 || index >= static_cast<int>(Head()->columns.size()))
				return FALSE;
			SetColumn(Head()->columns[index], *reinterpret_cast<const LVCOLUMNW *>(lParam));
			UpdateScroll();
			return TRUE;
		case LVM_GETCOLUMNW:
		{
			if(index < 0 || index >= static_cast<int>(Head()->columns.size()))
				return FALSE;
			auto &column = *reinterpret_cast<LVCOLUMNW *>(lParam);
			const Column &source = Head()->columns[index];
			if(column.mask & LVCF_WIDTH) column.cx = source.width;
			if((column.mask & LVCF_TEXT) && column.pszText) SendText(source.text, column.cchTextMax, reinterpret_cast<LPARAM>(column.pszText));
			if(column.mask & LVCF_FMT) column.fmt = source.format & HDF_JUSTIFYMASK;
			if(column.mask & LVCF_SUBITEM) column.iSubItem = index;
			return TRUE;
		}
		case LVM_DELETECOLUMN:
			if(index < 0 || index >= static_cast<int>(Head()->columns.size()))
				return FALSE;
			Head()->columns.erase(Head()->columns.begin() + index);
			for(Item &item : m_items)
			{
				if(static_cast<int>(item.text.size()) > index)
					item.text.erase(item.text.begin() + index);
			}
			UpdateScroll();
			return TRUE;
		case LVM_GETCOLUMNWIDTH: return index >= 0 && index < static_cast<int>(Head()->columns.size()) ? Head()->columns[index].width : 0;
		case LVM_SETCOLUMNWIDTH:
		{
			if(index < 0 || index >= static_cast<int>(Head()->columns.size()))
				return FALSE;
			const int width = static_cast<int>(static_cast<short>(LOWORD(lParam)));
			Head()->columns[index].width = width >= 0 ? width : FitColumn(index, width == LVSCW_AUTOSIZE_USEHEADER);
			UpdateScroll();
			return TRUE;
		}
		case LVM_GETSTRINGWIDTHW: return LabelSize(font, reinterpret_cast<LPCWSTR>(lParam), DT_SINGLELINE | DT_NOPREFIX).width();

		case LVM_INSERTITEMW: return Insert(*reinterpret_cast<const LVITEMW *>(lParam));
		case LVM_SETITEMW: return SetItem(*reinterpret_cast<const LVITEMW *>(lParam));
		case LVM_GETITEMW: return GetItem(*reinterpret_cast<LVITEMW *>(lParam));
		case LVM_SETITEMTEXTW:
		{
			LVITEMW item = *reinterpret_cast<const LVITEMW *>(lParam);
			item.iItem = index;
			item.mask = LVIF_TEXT;
			return SetItem(item);
		}
		case LVM_GETITEMTEXTW:
		{
			const auto &item = *reinterpret_cast<const LVITEMW *>(lParam);
			return valid ? SendText(TextAt(index, item.iSubItem), item.cchTextMax, reinterpret_cast<LPARAM>(item.pszText)) : 0;
		}
		case LVM_SETITEMSTATE:
		{
			const auto &item = *reinterpret_cast<const LVITEMW *>(lParam);
			if(index == -1)
			{
				for(int i = 0; i < static_cast<int>(m_items.size()); i++)
					SetState(i, item.state, item.stateMask);
				return TRUE;
			}
			if(!valid)
				return FALSE;
			SetState(index, item.state, item.stateMask);
			return TRUE;
		}
		case LVM_GETITEMSTATE: return valid ? (StateOf(index) & static_cast<UINT>(lParam)) : 0;
		case LVM_DELETEITEM:
		{
			if(!valid)
				return FALSE;
			Removed(index);
			m_items.erase(m_items.begin() + index);
			if(m_focus == index)
				m_focus = std::min(index, static_cast<int>(m_items.size()) - 1);
			else if(m_focus > index)
				m_focus--;
			if(m_mark >= static_cast<int>(m_items.size()))
				m_mark = m_focus;
			UpdateScroll();
			return TRUE;
		}
		case LVM_DELETEALLITEMS:
			m_edit.Finish(false);
			for(int i = 0; i < count; i++)
				Removed(i);
			m_items.clear();
			m_focus = m_mark = -1;
			UpdateScroll();
			return TRUE;
		case LVM_GETITEMCOUNT: return count;
		case LVM_SETITEMCOUNT: m_items.reserve(wParam); return TRUE;
		case LVM_GETSELECTEDCOUNT: return std::count_if(m_items.begin(), m_items.end(), [](const Item &item) { return (item.state & LVIS_SELECTED) != 0; });
		case LVM_GETSELECTIONMARK: return m_mark;
		case LVM_SETSELECTIONMARK: return std::exchange(m_mark, static_cast<int>(lParam));
		case LVM_GETNEXTITEM: return Next(index, static_cast<UINT>(lParam));
		case LVM_SORTITEMS:
		{
			const auto compare = reinterpret_cast<PFNLVCOMPARE>(lParam);
			Remember();
			std::stable_sort(m_items.begin(), m_items.end(), [&](const Item &a, const Item &b) { return compare(a.data, b.data, wParam) < 0; });
			Recall();
			Refresh();
			return TRUE;
		}
		case LVM_SORTITEMSEX: return FALSE;
		case LVM_FINDITEMW:
		{
			const auto &find = *reinterpret_cast<const LVFINDINFOW *>(lParam);
			for(int i = index + 1; i < count; i++)
			{
				if((find.flags & LVFI_PARAM) ? m_items[i].data == find.lParam : (find.psz && ((find.flags & LVFI_PARTIAL) ? PrefixMatch(TextAt(i, 0), find.psz) : !::lstrcmpiW(TextAt(i, 0).c_str(), find.psz))))
					return i;
			}
			return -1;
		}

		case LVM_SETIMAGELIST:
		{
			HIMAGELIST &list = wParam == LVSIL_STATE ? m_stateImages : m_images;
			const HIMAGELIST old = std::exchange(list, reinterpret_cast<HIMAGELIST>(lParam));
			UpdateScroll();
			return reinterpret_cast<LRESULT>(old);
		}
		case LVM_GETIMAGELIST: return reinterpret_cast<LRESULT>(wParam == LVSIL_STATE ? m_stateImages : m_images);
		case LVM_SETBKCOLOR: m_back = static_cast<COLORREF>(lParam); Refresh(); return TRUE;
		case LVM_GETBKCOLOR: return m_back == CLR_DEFAULT ? qsGetSysColor(COLOR_WINDOW) : m_back;
		case LVM_SETTEXTCOLOR: m_text = static_cast<COLORREF>(lParam); Refresh(); return TRUE;
		case LVM_GETTEXTCOLOR: return m_text == CLR_DEFAULT ? qsGetSysColor(COLOR_WINDOWTEXT) : m_text;
		case LVM_SETTEXTBKCOLOR: m_textBack = static_cast<COLORREF>(lParam); Refresh(); return TRUE;
		case LVM_GETTEXTBKCOLOR: return m_textBack == CLR_DEFAULT ? qsGetSysColor(COLOR_WINDOW) : m_textBack;

		case LVM_GETITEMRECT:
		{
			if(!valid)
				return FALSE;
			auto &rect = *reinterpret_cast<RECT *>(lParam);
			const int part = rect.left;
			const QRect row = RowRect(index);
			rect = R(part == LVIR_BOUNDS ? row : CellPart(index, 0, part));
			return TRUE;
		}
		case LVM_GETSUBITEMRECT:
		{
			if(!valid)
				return FALSE;
			auto &rect = *reinterpret_cast<RECT *>(lParam);
			const int column = rect.top, part = rect.left;
			if(column >= static_cast<int>(Head()->columns.size()))
				return FALSE;
			rect = R(part == LVIR_BOUNDS && column == 0 ? RowRect(index) : part == LVIR_BOUNDS ? CellRect(index, column) : CellPart(index, column, part));
			return TRUE;
		}
		case LVM_HITTEST: case LVM_SUBITEMHITTEST:
		{
			auto &info = *reinterpret_cast<LVHITTESTINFO *>(lParam);
			int column = 0;
			info.iItem = HitItem(Q(info.pt), info.flags, column);
			if(message == LVM_SUBITEMHITTEST)
				info.iSubItem = column;
			return info.iItem;
		}
		case LVM_GETVIEWRECT: *reinterpret_cast<RECT *>(lParam) = R(QRect(-ShiftX(), HeaderHeight(), TotalWidth(), ContentHeight())); return TRUE;
		case LVM_GETTOPINDEX: return TopIndex();
		case LVM_GETCOUNTPERPAGE: return std::max(1, ViewHeight() / RowHeight());
		case LVM_ENSUREVISIBLE:
			if(!valid)
				return FALSE;
			Reveal(index);
			return TRUE;
		case LVM_SCROLL:
			SetOffset(m_offset + static_cast<int>(lParam));
			if(index)
				SetShift(ShiftX() + index);
			return TRUE;
		case LVM_REDRAWITEMS: case LVM_UPDATE: Refresh(); return TRUE;
		case LVM_ARRANGE: case LVM_APPROXIMATEVIEWRECT: return TRUE;
		case LVM_GETEDITCONTROL: return reinterpret_cast<LRESULT>(m_edit.edit);
		case LVM_EDITLABELW: return valid ? reinterpret_cast<LRESULT>(EditLabel(index)) : 0;
		case LVM_CANCELEDITLABEL: m_edit.Finish(false); return 0;

		case LVM_ENABLEGROUPVIEW:
		{
			// Единица — вид изменился, ноль — таким и был: по этому программа узнаёт, умеет ли список группы
			const bool changed = std::exchange(m_grouped, wParam != 0) != (wParam != 0);
			UpdateScroll();
			return changed ? 1 : 0;
		}
		case LVM_ISGROUPVIEWENABLED: return m_grouped;
		case LVM_INSERTGROUP:
		{
			const auto &source = *reinterpret_cast<const LVGROUP *>(lParam);
			Group group;
			group.id = source.iGroupId;
			if((source.mask & LVGF_HEADER) && source.pszHeader)
				group.text = source.pszHeader;
			if(source.mask & LVGF_STATE)
				group.state = source.state;
			const int place = index < 0 ? static_cast<int>(m_groups.size()) : std::min(index, static_cast<int>(m_groups.size()));
			m_groups.insert(m_groups.begin() + place, group);
			UpdateScroll();
			return place;
		}
		case LVM_SETGROUPINFO:
		{
			const auto &source = *reinterpret_cast<const LVGROUP *>(lParam);
			for(Group &group : m_groups)
			{
				if(group.id != index)
					continue;
				if((source.mask & LVGF_HEADER) && source.pszHeader)
					group.text = source.pszHeader;
				if(source.mask & LVGF_STATE)
					group.state = (group.state & ~source.stateMask) | (source.state & source.stateMask);
				UpdateScroll();
				return index;
			}
			return -1;
		}
		case LVM_GETGROUPSTATE:
			for(const Group &group : m_groups)
			{
				if(group.id == index)
					return group.state & static_cast<UINT>(lParam);
			}
			return 0;
		case LVM_GETGROUPCOUNT: return static_cast<LRESULT>(m_groups.size());
		case LVM_REMOVEALLGROUPS: m_groups.clear(); UpdateScroll(); return 0;
		case LVM_HASGROUP: return std::any_of(m_groups.begin(), m_groups.end(), [index](const Group &group) { return group.id == index; });

		case WM_SIZE: Layout(); return 0;
		case WM_VSCROLL:
			if(!lParam)
				SetOffset(ScrollBy(win, SB_VERT, wParam, RowHeight(), std::max(RowHeight(), ViewHeight() - RowHeight())));
			return 0;
		case WM_HSCROLL:
			if(!lParam)
				SetShift(ScrollBy(win, SB_HORZ, wParam, 12, Size().width()));
			return 0;
		case WM_MOUSEWHEEL:
			SetOffset(m_offset + WheelRows(win, wParam, 1) * RowHeight());
			return 0;
		case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK:
			Press(message, Unpack(lParam));
			return 0;
		case WM_LBUTTONUP: return 0;
		case WM_RBUTTONUP:
			if(std::exchange(m_rightDown, false) && !SendClick(NM_RCLICK, Unpack(lParam)) && win.alive)
				Send(&win, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(win.hwnd), Pack(win.Origin() + Unpack(lParam)));
			return 0;
		case WM_KEYDOWN: Key(wParam); return 0;
		case WM_CHAR:
			if(wParam > L' ')
				Typed(static_cast<wchar_t>(wParam));
			return 0;
		case WM_SETFOCUS: case WM_KILLFOCUS:
			Control::Proc(message, wParam, lParam);
			Notify(message == WM_SETFOCUS ? NM_SETFOCUS : NM_KILLFOCUS);
			return 0;
		case WM_THEMECHANGED: case WM_SYSCOLORCHANGE: Refresh(); return 0;
		case WM_NOTIFY: return 0;
		case WM_DESTROY: m_edit.Finish(false); break;
		}
		return Control::Proc(message, wParam, lParam);
	}

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const QRect view = Rect().adjusted(0, HeaderHeight(), 0, 0);
		p.fillRect(Rect(), win.Enabled() ? ColorOf(static_cast<COLORREF>(Proc(LVM_GETBKCOLOR, 0, 0))) : c.face);
		p.setClipRect(view);
		const bool focused = Focused();
		const DWORD ask = CustomDraw(CDDS_PREPAINT, -1, -1, nullptr, nullptr, nullptr);
		const int top = view.y() - m_offset;
		const bool grid = (m_extended & LVS_EX_GRIDLINES) != 0;
		// Столбцы разделены тонкими чертами: в тёмной теме всегда, в светлой по просьбе программы
		const QColor line = c.dark ? QColor(44, 47, 53) : QColor(228, 228, 228);
		const std::vector<Line> lines = Lines();  // во время рисования программа может поменять список
		const auto columns = [&](int from, int to)
		{
			if(!grid && !c.dark)
				return;
			int edge = -ShiftX();
			for(const Column &column : Head()->columns)
			{
				edge += column.width;
				if(column.width > 0)
					p.fillRect(QRect(edge - 1, from, 1, to - from), line);
			}
		};
		for(const Line &place : lines)
		{
			const int y = top + place.y;
			if(y + place.height <= view.y() || y > view.bottom())
				continue;
			if(place.item < 0)
			{
				PaintGroup(p, m_groups[place.group], QRect(0, y, Size().width(), place.height));
				continue;
			}
			if(place.item >= static_cast<int>(m_items.size()))
				break;
			PaintRow(p, place.item, QRect(-ShiftX(), y, TotalWidth(), place.height), focused, (ask & CDRF_NOTIFYITEMDRAW) != 0);
			if(Groups())
				columns(y, y + place.height + 1);
			else if(grid)
				p.fillRect(QRect(0, y + place.height - 1, Size().width(), 1), line);
		}
		if(!Groups())
		{
			columns(view.y(), view.y() + view.height());
			const int row = RowHeight();
			for(int y = top + ContentHeight() + row; grid && y <= view.bottom(); y += row)
				p.fillRect(QRect(0, y - 1, Size().width(), 1), line);
		}
		p.setClipping(false);
	}

private:
	struct Item
	{
		std::vector<std::wstring> text;
		LPARAM data = 0;
		UINT state = 0;
		int image = -1, indent = 0, group = -1;
	};
	struct Group
	{
		int id = 0;
		std::wstring text;
		UINT state = 0;
	};
	struct Line
	{
		int item, group, y, height;  // место считается от начала содержимого
	};

	Header *Head() const { return static_cast<Header *>(W(m_header)->control.get()); }
	int HeaderHeight() const { return (win.style & LVS_NOCOLUMNHEADER) ? 0 : std::max(Scale(24), TextHeight() + Scale(4)); }
	int RowHeight() const { return std::max(TextHeight() + Scale(4), m_images ? ListImageSize(m_images).height() + 1 : 0); }
	bool Groups() const { return m_grouped && !m_groups.empty(); }
	int GroupHeight() const { return std::max(Scale(21), TextHeight() + Scale(4)); }
	int ViewHeight() const { return std::max(0, Size().height() - HeaderHeight()); }
	int ShiftX() const { return (win.style & WS_HSCROLL) ? m_shift : 0; }

	int TotalWidth() const
	{
		int width = 0;
		for(const Column &column : Head()->columns)
			width += column.width;
		return width;
	}

	// Что показано, по порядку: заголовки групп и их строки
	const std::vector<Line> &Lines() const
	{
		const int row = RowHeight();
		std::vector<Line> &lines = m_lines;
		if(m_laid && m_laidRow == row)
			return lines;
		m_laid = true;
		m_laidRow = row;
		lines.clear();
		lines.reserve(m_items.size());
		int y = 0;
		const auto add = [&](int item, int group, int height, int gap)
		{
			lines.push_back({item, group, y, height});
			y += height + gap;
		};
		if(!Groups())
		{
			for(int i = 0; i < static_cast<int>(m_items.size()); i++)
				add(i, -1, row, 0);
			m_content = y;
			return lines;
		}
		for(int g = 0; g < static_cast<int>(m_groups.size()); g++)
		{
			bool title = false;
			for(int i = 0; i < static_cast<int>(m_items.size()); i++)
			{
				if(m_items[i].group != m_groups[g].id)
					continue;
				if(!std::exchange(title, true))
					add(-1, g, GroupHeight(), 0);
				if(m_groups[g].state & LVGS_COLLAPSED)
					break;
				add(i, g, row, 1);  // между строками групп остаётся по точке
			}
			if(title)
				y += Scale(3);
		}
		m_content = y;
		return lines;
	}

	int ContentHeight() const
	{
		Lines();
		return m_content;
	}

	QRect RowRect(int item) const
	{
		const int top = HeaderHeight() - m_offset;
		if(!Groups())
			return QRect(-ShiftX(), top + item * RowHeight(), TotalWidth(), RowHeight());
		for(const Line &line : Lines())
		{
			if(line.item == item)
				return QRect(-ShiftX(), top + line.y, TotalWidth(), line.height);
		}
		return {};
	}

	QRect CellRect(int item, int column) const
	{
		const QRect row = RowRect(item);
		const auto &columns = Head()->columns;
		int x = row.x();
		for(int i = 0; i < column; i++)
			x += columns[i].width;
		return QRect(x, row.y(), columns.empty() ? row.width() : columns[column].width, row.height());
	}

	int BoxWidth() const { return (m_extended & LVS_EX_CHECKBOXES) ? Scale(16) : (m_stateImages ? ListImageSize(m_stateImages).width() : 0); }

	QRect CellPart(int item, int column, int part) const
	{
		QRect rect = CellRect(item, column);
		if(column == 0)
		{
			int left = 4 + BoxWidth() + m_items[item].indent * (m_images ? ListImageSize(m_images).width() : 0);
			const int image = m_images ? ListImageSize(m_images).width() + 2 : 0;
			if(part == LVIR_ICON)
				return QRect(rect.x() + left, rect.y(), image, rect.height());
			left += image;
			if(part == LVIR_SELECTBOUNDS)
				return (m_extended & LVS_EX_FULLROWSELECT) ? RowRect(item) : QRect(rect.x() + left - image, rect.y(), std::min(rect.width() - left + image, image + LabelSize(font, TextAt(item, 0), DT_SINGLELINE | DT_NOPREFIX).width() + Scale(8)), rect.height());
			rect.adjust(left, 0, 0, 0);
		}
		return rect;
	}

	const std::wstring &TextAt(int item, int column) const
	{
		static const std::wstring empty;
		const auto &text = m_items[item].text;
		return column >= 0 && column < static_cast<int>(text.size()) ? text[column] : empty;
	}

	UINT StateOf(int index) const { return m_items[index].state | (index == m_focus ? LVIS_FOCUSED : 0); }

	int FitColumn(int column, bool header) const
	{
		int width = 0;
		for(int i = 0; i < static_cast<int>(m_items.size()); i++)
			width = std::max(width, LabelSize(font, TextAt(i, column), DT_SINGLELINE | DT_NOPREFIX).width());
		width += Scale(column ? 12 : 8);
		if(column == 0)
			width += BoxWidth() + (m_images ? ListImageSize(m_images).width() + 2 : 0);
		if(header)
		{
			width = std::max(width, LabelSize(font, Head()->columns[column].text, DT_SINGLELINE | DT_NOPREFIX).width() + Scale(22));
			// Последний столбец занимает остаток
			if(column == static_cast<int>(Head()->columns.size()) - 1)
			{
				int used = 0;
				for(int i = 0; i < column; i++)
					used += Head()->columns[i].width;
				width = std::max(width, Size().width() - used);
			}
		}
		return width;
	}

	static void SetColumn(Column &column, const LVCOLUMNW &source)
	{
		if(source.mask & LVCF_WIDTH) column.width = source.cx;
		if((source.mask & LVCF_TEXT) && source.pszText) column.text = source.pszText;
		if(source.mask & LVCF_FMT) column.format = (column.format & ~HDF_JUSTIFYMASK) | (source.fmt & LVCFMT_JUSTIFYMASK);
	}

	int Insert(const LVITEMW &source)
	{
		int place = std::clamp(source.iItem, 0, static_cast<int>(m_items.size()));
		if((win.style & (LVS_SORTASCENDING | LVS_SORTDESCENDING)) && (source.mask & LVIF_TEXT) && source.pszText)
		{
			place = 0;
			const bool down = (win.style & LVS_SORTDESCENDING) != 0;
			while(place < static_cast<int>(m_items.size()) && (::lstrcmpiW(TextAt(place, 0).c_str(), source.pszText) <= 0) != down)
				place++;
		}
		m_items.insert(m_items.begin() + place, Item{});
		if(m_focus >= place)
			m_focus++;
		if(m_extended & LVS_EX_CHECKBOXES)
			m_items[place].state = INDEXTOSTATEIMAGEMASK(1);
		LVITEMW item = source;
		item.iItem = place;
		item.iSubItem = 0;
		m_silent = true;
		SetItem(item);
		m_silent = false;
		UpdateScroll();
		if((source.mask & LVIF_STATE) && (source.state & source.stateMask & (LVIS_SELECTED | LVIS_FOCUSED)))
			Changed(place, 0, source.state & source.stateMask);
		return place;
	}

	BOOL SetItem(const LVITEMW &source)
	{
		if(source.iItem < 0 || source.iItem >= static_cast<int>(m_items.size()))
			return FALSE;
		Item &item = m_items[source.iItem];
		if((source.mask & LVIF_TEXT) && source.pszText != LPSTR_TEXTCALLBACKW)
		{
			if(static_cast<int>(item.text.size()) <= source.iSubItem)
				item.text.resize(source.iSubItem + 1);
			item.text[source.iSubItem] = source.pszText ? source.pszText : L"";
		}
		if(source.iSubItem == 0)
		{
			if(source.mask & LVIF_PARAM) item.data = source.lParam;
			if(source.mask & LVIF_IMAGE) item.image = source.iImage;
			if(source.mask & LVIF_INDENT) item.indent = source.iIndent;
			if((source.mask & LVIF_GROUPID) && item.group != source.iGroupId)
			{
				item.group = source.iGroupId;
				m_laid = false;
			}
			if(source.mask & LVIF_STATE) SetState(source.iItem, source.state, source.stateMask);
		}
		Refresh();
		return TRUE;
	}

	BOOL GetItem(LVITEMW &out) const
	{
		if(out.iItem < 0 || out.iItem >= static_cast<int>(m_items.size()))
			return FALSE;
		const Item &item = m_items[out.iItem];
		if((out.mask & LVIF_TEXT) && out.pszText) SendText(TextAt(out.iItem, out.iSubItem), out.cchTextMax, reinterpret_cast<LPARAM>(out.pszText));
		if(out.mask & LVIF_PARAM) out.lParam = item.data;
		if(out.mask & LVIF_IMAGE) out.iImage = item.image;
		if(out.mask & LVIF_INDENT) out.iIndent = item.indent;
		if(out.mask & LVIF_GROUPID) out.iGroupId = item.group;
		if(out.mask & LVIF_STATE) out.state = StateOf(out.iItem) & out.stateMask;
		return TRUE;
	}

	void Removed(int index)
	{
		NMLISTVIEW info{};
		info.iItem = index;
		info.lParam = m_items[index].data;
		Notify(info.hdr, LVN_DELETEITEM);
	}

	void Changed(int index, UINT old, UINT now)
	{
		if(m_silent)
			return;
		NMLISTVIEW info{};
		info.iItem = index;
		info.uChanged = LVIF_STATE;
		info.uOldState = old;
		info.uNewState = now;
		info.lParam = m_items[index].data;
		Notify(info.hdr, LVN_ITEMCHANGED);
	}

	void SetState(int index, UINT state, UINT mask)
	{
		const UINT old = StateOf(index);
		UINT now = (old & ~mask) | (state & mask);
		if(old == now)
			return;
		if((now & LVIS_FOCUSED) && !(old & LVIS_FOCUSED))
		{
			const int before = std::exchange(m_focus, index);
			if(before >= 0 && before < static_cast<int>(m_items.size()) && before != index)
				Changed(before, m_items[before].state | LVIS_FOCUSED, m_items[before].state);
		} else if(!(now & LVIS_FOCUSED) && (old & LVIS_FOCUSED))
		{
			m_focus = -1;
		}
		if((now & LVIS_SELECTED) && !(old & LVIS_SELECTED))
		{
			if(win.style & LVS_SINGLESEL)
			{
				for(int i = 0; i < static_cast<int>(m_items.size()); i++)
				{
					if(i != index && (m_items[i].state & LVIS_SELECTED))
					{
						const UINT before = StateOf(i);
						m_items[i].state &= ~LVIS_SELECTED;
						Changed(i, before, StateOf(i));
						if(index >= static_cast<int>(m_items.size()))
							return;
					}
				}
			}
			if(m_mark < 0 || (win.style & LVS_SINGLESEL))
				m_mark = index;
		}
		m_items[index].state = now & ~LVIS_FOCUSED;
		Refresh();
		Changed(index, old, now);
	}

	void SelectOnly(int index)
	{
		for(int i = 0; i < static_cast<int>(m_items.size()); i++)
		{
			if(i != index)
				SetState(i, 0, LVIS_SELECTED);
		}
		if(index >= 0 && index < static_cast<int>(m_items.size()))
			SetState(index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
	}

	void SelectRange(int from, int to)
	{
		for(int i = 0; i < static_cast<int>(m_items.size()); i++)
			SetState(i, i >= std::min(from, to) && i <= std::max(from, to) ? LVIS_SELECTED : 0, LVIS_SELECTED);
		SetState(to, LVIS_FOCUSED, LVIS_FOCUSED);
	}

	// При сортировке фокус и начало выделения едут вместе со строкой
	void Remember()
	{
		for(int i = 0; i < static_cast<int>(m_items.size()); i++)
			m_items[i].state |= (i == m_focus ? 0x10000u : 0) | (i == m_mark ? 0x20000u : 0);
	}
	void Recall()
	{
		for(int i = 0; i < static_cast<int>(m_items.size()); i++)
		{
			if(m_items[i].state & 0x10000) m_focus = i;
			if(m_items[i].state & 0x20000) m_mark = i;
			m_items[i].state &= ~0x30000u;
		}
	}

	int Next(int from, UINT flags) const
	{
		const int count = static_cast<int>(m_items.size());
		if(flags & (LVNI_ABOVE | LVNI_BELOW))
		{
			const int next = from + ((flags & LVNI_ABOVE) ? -1 : 1);
			return next >= 0 && next < count ? next : -1;
		}
		for(int i = from + 1; i < count; i++)
		{
			const UINT state = StateOf(i);
			if((flags & LVNI_FOCUSED) && !(state & LVIS_FOCUSED)) continue;
			if((flags & LVNI_SELECTED) && !(state & LVIS_SELECTED)) continue;
			if((flags & LVNI_CUT) && !(state & LVIS_CUT)) continue;
			if((flags & LVNI_DROPHILITED) && !(state & LVIS_DROPHILITED)) continue;
			return i;
		}
		return -1;
	}

	int TopIndex() const
	{
		if(!Groups())
			return std::min(m_offset / RowHeight(), std::max(0, static_cast<int>(m_items.size()) - 1));
		for(const Line &line : Lines())
		{
			if(line.item >= 0 && line.y + line.height > m_offset)
				return line.item;
		}
		return 0;
	}

	void Layout()
	{
		if(!m_header || !win.outer)
			return;
		QS_SetWindowPos(m_header, HWND_TOP, 0, 0, Size().width(), std::max(HeaderHeight(), 0), SWP_NOACTIVATE);
		UpdateScroll();
	}

	void UpdateScroll()
	{
		m_laid = false;
		if(!win.outer || !m_header || m_layout)
			return;
		m_layout = true;
		if(!(win.style & LVS_NOSCROLL))
		{
			const int height = ContentHeight();
			// Без групп строки не режутся пополам
			const int page = Groups() ? ViewHeight() : ViewHeight() / RowHeight() * RowHeight();
			m_offset = std::clamp(m_offset, 0, std::max(0, height - page));
			SetScroll(win, SB_VERT, height, page, m_offset);
			const int width = TotalWidth();
			m_shift = std::clamp(m_shift, 0, std::max(0, width - Size().width()));
			SetScroll(win, SB_HORZ, width, Size().width(), m_shift);
		}
		Header *header = Head();
		header->shift = ShiftX();
		header->Refresh();
		m_layout = false;
		Refresh();
	}

	void SetOffset(int offset)
	{
		m_edit.Finish(true);
		if(!Groups())
			offset = (offset + RowHeight() / 2) / RowHeight() * RowHeight();
		const int was = m_offset;
		Glide glide(win, Rect().adjusted(0, HeaderHeight(), 0, 0));
		m_offset = std::max(0, offset);
		UpdateScroll();
		glide.Go(0, m_offset - was);
	}

	void SetShift(int shift)
	{
		m_edit.Finish(true);
		m_shift = std::max(0, shift);
		UpdateScroll();
	}

	void Reveal(int index)
	{
		const QRect row = RowRect(index);
		if(row.isNull())
			return;
		const int top = HeaderHeight();
		if(row.y() < top)
			SetOffset(m_offset + row.y() - top);
		else if(row.y() + row.height() > Size().height())
			SetOffset(m_offset + row.y() + row.height() - Size().height() + (Groups() ? 0 : RowHeight() / 2 - 1));
	}

	int HitItem(QPoint point, UINT &flags, int &column) const
	{
		flags = LVHT_NOWHERE;
		column = -1;
		if(!Rect().contains(point))
		{
			flags = (point.y() < 0 ? LVHT_ABOVE : point.y() >= Size().height() ? LVHT_BELOW : 0) | (point.x() < 0 ? LVHT_TOLEFT : point.x() >= Size().width() ? LVHT_TORIGHT : 0);
			return -1;
		}
		if(point.y() < HeaderHeight())
			return -1;
		const int at = point.y() - HeaderHeight() + m_offset;
		for(const Line &line : Lines())
		{
			if(at >= line.y && at < line.y + line.height)
			{
				if(line.item < 0)
					return -1;
				const auto &columns = Head()->columns;
				int x = -ShiftX();
				for(int i = 0; i < static_cast<int>(columns.size()); i++)
				{
					if(point.x() >= x && point.x() < x + columns[i].width)
						column = i;
					x += columns[i].width;
				}
				if(point.x() >= x)
					return -1;
				if(column == 0 && point.x() < CellRect(line.item, 0).x() + BoxWidth())
					flags = LVHT_ONITEMSTATEICON;
				else if(column == 0 && m_images && CellPart(line.item, 0, LVIR_ICON).contains(point))
					flags = LVHT_ONITEMICON;
				else if(column == 0 || (m_extended & LVS_EX_FULLROWSELECT))
					flags = LVHT_ONITEMLABEL;
				else
					return -1;
				return line.item;
			}
		}
		return -1;
	}

	LRESULT SendClick(UINT code, QPoint point)
	{
		NMITEMACTIVATE info{};
		UINT flags = 0;
		int column = 0;
		info.iItem = HitItem(point, flags, column);
		info.iSubItem = column;
		info.ptAction = {point.x(), point.y()};
		if(info.iItem >= 0)
			info.lParam = m_items[info.iItem].data;
		return Notify(info.hdr, code);
	}

	void Press(UINT message, QPoint point)
	{
		m_edit.Finish(true);
		if(!win.alive)
			return;
		const HWND wnd = win.hwnd;
		if(G().focus != &win)
			QS_SetFocus(wnd);
		if(!W(wnd))
			return;
		const bool right = message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK, twice = message == WM_LBUTTONDBLCLK;
		m_rightDown = right;
		m_editAsked++;  // новый щелчок отменяет отложенную правку подписи
		// Щелчок по заголовку группы сворачивает её
		if(!right && Groups() && point.y() >= HeaderHeight())
		{
			const int at = point.y() - HeaderHeight() + m_offset;
			for(const Line &line : Lines())
			{
				if(line.item < 0 && at >= line.y && at < line.y + line.height)
				{
					if(m_groups[line.group].state & LVGS_COLLAPSIBLE)
					{
						m_groups[line.group].state ^= LVGS_COLLAPSED;
						UpdateScroll();
					}
					return;
				}
			}
		}
		UINT flags = 0;
		int column = 0;
		const int item = HitItem(point, flags, column);
		if(item >= 0 && (flags & LVHT_ONITEMSTATEICON) && (m_extended & LVS_EX_CHECKBOXES) && !right)
		{
			Toggle(item);
			if(W(wnd))
				SendClick(twice ? NM_DBLCLK : NM_CLICK, point);
			return;
		}
		const bool shift = QS_GetKeyState(VK_SHIFT) < 0, ctrl = QS_GetKeyState(VK_CONTROL) < 0, multi = !(win.style & LVS_SINGLESEL);
		const bool wasSelected = item >= 0 && (m_items[item].state & LVIS_SELECTED), wasFocus = item >= 0 && item == m_focus;
		if(item < 0)
		{
			if(!ctrl && !shift)
				SelectOnly(-1);
		} else if(right)
		{
			if(!wasSelected)
				SelectOnly(item);
			m_mark = item;
		} else if(multi && shift)
		{
			SelectRange(std::max(0, m_mark), item);
		} else if(multi && ctrl)
		{
			SetState(item, wasSelected ? LVIS_FOCUSED : (LVIS_SELECTED | LVIS_FOCUSED), LVIS_SELECTED | LVIS_FOCUSED);
			m_mark = item;
		} else
		{
			SelectOnly(item);
			m_mark = item;
		}
		if(!W(wnd))
			return;
		if(!right)
			SendClick(twice ? NM_DBLCLK : NM_CLICK, point);
		if(!W(wnd) || right || twice)
			return;
		// Второй неторопливый щелчок по уже выбранной строке начинает правку подписи
		if((win.style & LVS_EDITLABELS) && item >= 0 && wasSelected && wasFocus && column == 0 && (flags & LVHT_ONITEMLABEL) && !shift && !ctrl)
		{
			QTimer::singleShot(static_cast<int>(::GetDoubleClickTime()), G().pump, [wnd, item, asked = ++m_editAsked]
			{
				if(Win *target = W(wnd); target && G().focus == target && QS_GetKeyState(VK_LBUTTON) >= 0)
				{
					auto *self = static_cast<ListView *>(target->control.get());
					if(self->m_editAsked == asked && self->m_focus == item && !self->m_edit.edit)
						self->EditLabel(item);
				}
			});
		}
	}

	void Toggle(int item)
	{
		const UINT box = (m_items[item].state & LVIS_STATEIMAGEMASK) >> 12;
		SetState(item, INDEXTOSTATEIMAGEMASK(box == 2 ? 1 : 2), LVIS_STATEIMAGEMASK);
	}

	void MoveTo(int item)
	{
		if(m_items.empty())
			return;
		item = std::clamp(item, 0, static_cast<int>(m_items.size()) - 1);
		const HWND wnd = win.hwnd;
		if(!(win.style & LVS_SINGLESEL) && QS_GetKeyState(VK_SHIFT) < 0)
		{
			SelectRange(std::max(0, m_mark), item);
		} else
		{
			SelectOnly(item);
			m_mark = item;
		}
		if(W(wnd))
			Reveal(item);
	}

	// Соседняя строка на экране: в группах порядок не такой, как в списке
	int Neighbour(int item, int by) const
	{
		if(!m_grouped || m_groups.empty())
			return item + by;
		std::vector<int> order;
		for(const Line &line : Lines())
		{
			if(line.item >= 0)
				order.push_back(line.item);
		}
		const auto place = std::find(order.begin(), order.end(), item);
		if(order.empty())
			return -1;
		const int index = place == order.end() ? 0 : static_cast<int>(place - order.begin()) + by;
		return order[std::clamp(index, 0, static_cast<int>(order.size()) - 1)];
	}

	void Key(WPARAM key)
	{
		const HWND wnd = win.hwnd;
		NMLVKEYDOWN info{};
		info.wVKey = static_cast<WORD>(key);
		Notify(info.hdr, LVN_KEYDOWN);
		if(!W(wnd))
			return;
		const int page = std::max(1, ViewHeight() / RowHeight() - 1), focus = std::max(0, m_focus);
		switch(key)
		{
		case VK_UP: MoveTo(Neighbour(focus, -1)); break;
		case VK_DOWN: MoveTo(m_focus < 0 ? 0 : Neighbour(focus, 1)); break;
		case VK_PRIOR: MoveTo(Neighbour(focus, -page)); break;
		case VK_NEXT: MoveTo(Neighbour(focus, page)); break;
		case VK_HOME: MoveTo(Neighbour(focus, -1000000)); break;
		case VK_END: MoveTo(Neighbour(focus, 1000000)); break;
		case VK_LEFT: SetShift(ShiftX() - 16); break;
		case VK_RIGHT: SetShift(ShiftX() + 16); break;
		case VK_RETURN: Notify(NM_RETURN); break;
		case VK_F2:
			if((win.style & LVS_EDITLABELS) && m_focus >= 0)
				EditLabel(m_focus);
			break;
		case VK_SPACE:
			if((m_extended & LVS_EX_CHECKBOXES) && m_focus >= 0 && m_focus < static_cast<int>(m_items.size()))
				Toggle(m_focus);
			break;
		}
	}

	void Typed(wchar_t c)
	{
		const std::wstring word = m_typed.Add(c);
		const int count = static_cast<int>(m_items.size());
		const bool one = m_typed.Repeated();
		for(int step = one ? 1 : 0; step <= count && count; step++)
		{
			const int i = (std::max(m_focus, 0) + step) % count;
			if(PrefixMatch(TextAt(i, 0), one ? std::wstring(1, c) : word))
			{
				MoveTo(i);
				return;
			}
		}
	}

	HWND EditLabel(int index)
	{
		m_edit.Finish(false);
		Reveal(index);
		QRect rect = CellPart(index, 0, LVIR_LABEL);
		rect.setWidth(std::max(rect.width(), Scale(40)));
		NMLVDISPINFOW info{};
		info.item.iItem = index;
		info.item.lParam = m_items[index].data;
		info.item.pszText = const_cast<wchar_t *>(TextAt(index, 0).c_str());
		const std::wstring text = TextAt(index, 0);
		m_edit.Begin(win, rect, text, font, [this, index](bool accept)
		{
			std::wstring entered = m_edit.Text();
			NMLVDISPINFOW done{};
			done.item.iItem = index;
			if(index < static_cast<int>(m_items.size()))
				done.item.lParam = m_items[index].data;
			done.item.mask = accept ? LVIF_TEXT : 0;
			done.item.pszText = accept ? entered.data() : nullptr;
			done.item.cchTextMax = static_cast<int>(entered.size()) + 1;
			const LRESULT keep = Notify(done.hdr, LVN_ENDLABELEDITW);
			if(accept && keep && index < static_cast<int>(m_items.size()))
			{
				if(m_items[index].text.empty())
					m_items[index].text.resize(1);
				m_items[index].text[0] = entered;
			}
			Refresh();
		});
		// Программа может настроить поле или отказаться от правки
		if(Notify(info.hdr, LVN_BEGINLABELEDITW))
		{
			m_edit.Finish(false);
			return nullptr;
		}
		return m_edit.edit;
	}

	DWORD CustomDraw(DWORD stage, int item, int column, NMLVCUSTOMDRAW *given, HFONT *cellFont, HDC *)
	{
		NMLVCUSTOMDRAW local{};
		NMLVCUSTOMDRAW &draw = given ? *given : local;
		static ScratchDC *scratch = new ScratchDC(QSize(1, 1));
		draw.nmcd.dwDrawStage = stage;
		draw.nmcd.hdc = scratch->dc;
		draw.nmcd.dwItemSpec = item;
		draw.iSubItem = std::max(0, column);
		if(item >= 0)
		{
			draw.nmcd.lItemlParam = m_items[item].data;
			draw.nmcd.uItemState = ((m_items[item].state & LVIS_SELECTED) ? CDIS_SELECTED : 0) | (item == m_focus && Focused() ? CDIS_FOCUS : 0);
			draw.nmcd.rc = R(column >= 0 ? CellRect(item, column) : RowRect(item));
		}
		if(cellFont)
			QS_SelectObject(scratch->dc, *cellFont ? *cellFont : QS_GetStockObject(DEFAULT_GUI_FONT));
		const DWORD result = static_cast<DWORD>(Notify(draw.nmcd.hdr, NM_CUSTOMDRAW));
		if(cellFont)
			*cellFont = static_cast<HFONT>(QS_GetCurrentObject(scratch->dc, OBJ_FONT));
		return result;
	}

	void PaintGroup(QPainter &p, const Group &group, const QRect &rect)
	{
		const Palette &c = Colors();
		QFont bold = Font();
		bold.setBold(true);
		p.setFont(bold);
		int left = Scale(6);
		if(group.state & LVGS_COLLAPSIBLE)
		{
			PaintChevron(p, QRect(left, rect.y(), Scale(10), rect.height()), (group.state & LVGS_COLLAPSED) ? 3 : 0, c.text, Scale(7));
			left += Scale(16);
		}
		DrawLabel(p, QRect(left, rect.y(), rect.width() - left, rect.height()), group.text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS, c.dark ? c.link : QColor(0, 51, 153));
		const int used = left + QFontMetrics(bold).horizontalAdvance(S(group.text)) + Scale(8);
		if(used < rect.width())
			p.fillRect(QRect(used, rect.center().y(), rect.width() - used - Scale(8), 1), c.border);
		p.setFont(Font());
	}

	void PaintRow(QPainter &p, int index, const QRect &row, bool focused, bool custom)
	{
		const Palette &c = Colors();
		const Item &item = m_items[index];
		const bool selected = (item.state & LVIS_SELECTED) && (focused || (win.style & LVS_SHOWSELALWAYS) || m_edit.edit);
		const bool full = (m_extended & LVS_EX_FULLROWSELECT) != 0;
		NMLVCUSTOMDRAW draw{};
		draw.clrText = static_cast<COLORREF>(Proc(LVM_GETTEXTCOLOR, 0, 0));
		draw.clrTextBk = m_textBack == CLR_NONE || m_textBack == CLR_DEFAULT ? static_cast<COLORREF>(Proc(LVM_GETBKCOLOR, 0, 0)) : m_textBack;
		HFONT rowFont = font;
		DWORD answer = custom ? CustomDraw(CDDS_ITEMPREPAINT, index, -1, &draw, &rowFont, nullptr) : 0;
		if(index >= static_cast<int>(m_items.size()))
			return;
		const COLORREF rowText = draw.clrText, rowBack = draw.clrTextBk;
		if(rowBack != static_cast<COLORREF>(Proc(LVM_GETBKCOLOR, 0, 0)))
			p.fillRect(row, ColorOf(rowBack));
		const QColor fill = focused || m_edit.edit ? c.selection : (c.dark ? QColor(52, 57, 65) : QColor(217, 217, 217));
		if(selected && full)
			p.fillRect(row, fill);
		const auto &columns = Head()->columns;
		int x = row.x();
		for(int i = 0; i < static_cast<int>(columns.size()); i++)
		{
			const QRect cell(x, row.y(), columns[i].width, row.height());
			x += columns[i].width;
			if(cell.right() < 0 || cell.x() > Size().width())
				continue;
			HFONT cellFont = rowFont;
			DWORD cellAnswer = 0;
			if(answer & CDRF_NOTIFYSUBITEMDRAW)
			{
				draw.clrText = rowText;
				draw.clrTextBk = rowBack;
				cellAnswer = CustomDraw(CDDS_ITEMPREPAINT | CDDS_SUBITEM, index, i, &draw, &cellFont, nullptr);
				if(draw.clrTextBk != rowBack && !(selected && full))
					p.fillRect(cell, ColorOf(draw.clrTextBk));
			}
			QRect text = cell;
			if(i == 0)
			{
				if(m_extended & LVS_EX_CHECKBOXES)
				{
					const int box = CheckBoxSize();
					PaintCheckMark(p, QRect(cell.x() + Scale(3), cell.y() + (cell.height() - box) / 2, box, box), ((item.state & LVIS_STATEIMAGEMASK) >> 12) == 2 ? BST_CHECKED : BST_UNCHECKED, false, win.Enabled(), false);
				} else if(m_stateImages && (item.state & LVIS_STATEIMAGEMASK))
				{
					p.drawImage(cell.topLeft(), ListImage(m_stateImages, ((item.state & LVIS_STATEIMAGEMASK) >> 12) - 1));
				}
				if(m_images)
				{
					const QRect icon = CellPart(index, 0, LVIR_ICON);
					const QImage image = ListImage(m_images, item.image);
					p.drawImage(QPoint(icon.x() + 1, icon.y() + (icon.height() - image.height()) / 2), image);
				}
				text.setLeft(CellPart(index, 0, LVIR_LABEL).x());
				if(selected && !full)
					p.fillRect(CellPart(index, 0, LVIR_SELECTBOUNDS), fill);
			}
			text.adjust(i == 0 ? 2 : 6, 0, -Scale(i == 0 ? 4 : 8), 0);
			if(cellFont != font)
				p.setFont(FontOf(cellFont));
			const int format = columns[i].format & HDF_JUSTIFYMASK;
			const bool marked = selected && (full || i == 0);
			DrawLabel(p, text, TextAt(index, i), (format == HDF_RIGHT ? DT_RIGHT : format == HDF_CENTER ? DT_CENTER : DT_LEFT) | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, !win.Enabled() ? c.muted : marked ? (focused ? c.selectionText : c.text) : ColorOf(draw.clrText));
			if(cellFont != font)
				p.setFont(Font());
			if(cellAnswer & CDRF_NOTIFYPOSTPAINT)
				CustomDraw(CDDS_ITEMPOSTPAINT | CDDS_SUBITEM, index, i, &draw, nullptr, nullptr);
		}
		if(focused && index == m_focus && ShowCues())
			PaintFocus(p, full ? row : CellPart(index, 0, LVIR_SELECTBOUNDS));
	}

	HWND m_header = nullptr;
	mutable std::vector<Line> m_lines;
	mutable int m_content = 0, m_laidRow = 0;
	mutable bool m_laid = false;
	std::vector<Item> m_items;
	std::vector<Group> m_groups;
	bool m_grouped = false, m_silent = false, m_layout = false, m_rightDown = false;
	int m_editAsked = 0;
	DWORD m_extended = 0;
	HIMAGELIST m_images = nullptr, m_stateImages = nullptr;
	COLORREF m_back = CLR_DEFAULT, m_text = CLR_DEFAULT, m_textBack = CLR_DEFAULT;
	int m_focus = -1, m_mark = -1, m_offset = 0, m_shift = 0;
	LabelEdit m_edit;
	TypedWord m_typed;
};

/////////////////////////////////////////////////////////////////////////////
// Tree

struct Node
{
	Node *parent = nullptr;
	std::vector<std::unique_ptr<Node>> children;
	std::wstring text;
	LPARAM data = 0;
	int image = 0, selectedImage = 0, hasChildren = 0;
	UINT state = 0;
	bool askText = false;
	// Где пункт нашли в прошлый раз: дерево обходят подряд, и поиск с начала стоил бы квадрат числа строк
	int place = 0, row = 0;
};

class TreeView : public Control
{
public:
	using Control::Control;

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case WM_CREATE: font = FontFor(SystemFont::Views); return 0;
		case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS | (m_edit.edit ? DLGC_WANTALLKEYS : 0);
		case WM_SETFONT:
			Control::Proc(message, wParam, lParam);
			UpdateScroll();
			return 0;
		case TVM_INSERTITEMW: return reinterpret_cast<LRESULT>(Insert(*reinterpret_cast<const TVINSERTSTRUCTW *>(lParam)));
		case TVM_DELETEITEM: Delete(reinterpret_cast<HTREEITEM>(lParam)); return TRUE;
		case TVM_SETITEMW: return SetItem(*reinterpret_cast<const TVITEMEXW *>(lParam));
		case TVM_GETITEMW: return GetItem(*reinterpret_cast<TVITEMEXW *>(lParam));
		case TVM_GETITEMSTATE:
		{
			const Node *node = Find(reinterpret_cast<HTREEITEM>(wParam));
			return node ? StateOf(node) & static_cast<UINT>(lParam) : 0;
		}
		case TVM_GETNEXTITEM: return reinterpret_cast<LRESULT>(Next(static_cast<UINT>(wParam), reinterpret_cast<HTREEITEM>(lParam)));
		case TVM_SELECTITEM:
		{
			Node *node = Find(reinterpret_cast<HTREEITEM>(lParam));
			switch(wParam & 0xF)
			{
			case TVGN_CARET: return Select(node, TVC_UNKNOWN);
			case TVGN_DROPHILITE:
				if(m_drop != node)
				{
					m_drop = node;
					Refresh();
				}
				return TRUE;
			case TVGN_FIRSTVISIBLE:
				if(!node)
					return FALSE;
				Expose(node);
				SetTop(RowOf(node));
				return TRUE;
			}
			return FALSE;
		}
		case TVM_EXPAND: return Expand(Find(reinterpret_cast<HTREEITEM>(lParam)), static_cast<UINT>(wParam), false);
		case TVM_ENSUREVISIBLE:
			if(Node *node = Find(reinterpret_cast<HTREEITEM>(lParam)))
			{
				Expose(node);
				Reveal(node);
				return TRUE;
			}
			return FALSE;
		case TVM_GETCOUNT: return static_cast<LRESULT>(m_known.size());
		case TreeAmount: case TreeChild:
		{
			const Node *node = lParam ? Find(reinterpret_cast<HTREEITEM>(lParam)) : &m_root;
			if(!node || (lParam && !(node->state & TVIS_EXPANDED)))
				return 0;
			const auto &list = node->children;
			return message == TreeAmount ? static_cast<LRESULT>(list.size()) : wParam < list.size() ? reinterpret_cast<LRESULT>(Handle(list[wParam].get())) : 0;
		}
		case TreePlace:
		{
			const Node *node = Find(reinterpret_cast<HTREEITEM>(lParam));
			return node ? PlaceOf(node) : -1;
		}
		case TVM_GETVISIBLECOUNT: return std::max(1, Size().height() / RowHeight());
		case TVM_GETITEMRECT:
		{
			// Номер пункта лежит в начале прямоугольника
			auto &rect = *reinterpret_cast<RECT *>(lParam);
			const Node *node = Find(*reinterpret_cast<const HTREEITEM *>(lParam));
			const int row = node ? RowOf(node) : -1;
			if(row < 0)
				return FALSE;
			rect = R(wParam ? TextRect(node, row) : QRect(0, (row - m_top) * RowHeight(), Size().width(), RowHeight()));
			return rect.bottom > 0 && rect.top < Size().height();
		}
		case TVM_HITTEST:
		{
			auto &info = *reinterpret_cast<TVHITTESTINFO *>(lParam);
			info.hItem = Handle(HitNode(Q(info.pt), info.flags));
			return reinterpret_cast<LRESULT>(info.hItem);
		}
		case TVM_SETIMAGELIST:
		{
			HIMAGELIST &list = wParam == TVSIL_STATE ? m_stateImages : m_images;
			const HIMAGELIST old = std::exchange(list, reinterpret_cast<HIMAGELIST>(lParam));
			UpdateScroll();
			return reinterpret_cast<LRESULT>(old);
		}
		case TVM_GETIMAGELIST: return reinterpret_cast<LRESULT>(wParam == TVSIL_STATE ? m_stateImages : m_images);
		case TVM_SETINDENT: m_indent = std::max(0, static_cast<int>(wParam)); UpdateScroll(); return 0;
		case TVM_GETINDENT: return Indent();
		case TVM_SETITEMHEIGHT:
		{
			const int old = RowHeight();
			m_height = static_cast<int>(static_cast<short>(wParam));
			UpdateScroll();
			return old;
		}
		case TVM_GETITEMHEIGHT: return RowHeight();
		case TVM_SETBKCOLOR: { const COLORREF old = std::exchange(m_back, static_cast<COLORREF>(lParam)); Refresh(); return old; }
		case TVM_GETBKCOLOR: return m_back;
		case TVM_SETTEXTCOLOR: { const COLORREF old = std::exchange(m_text, static_cast<COLORREF>(lParam)); Refresh(); return old; }
		case TVM_GETTEXTCOLOR: return m_text;
		case TVM_SETLINECOLOR: case TVM_GETLINECOLOR: return CLR_DEFAULT;
		case TVM_SETEXTENDEDSTYLE: { const DWORD old = m_extended; m_extended = wParam ? ((old & ~static_cast<DWORD>(wParam)) | static_cast<DWORD>(lParam & wParam)) : static_cast<DWORD>(lParam); return old; }
		case TVM_GETEXTENDEDSTYLE: return m_extended;
		case TVM_SORTCHILDREN: case TVM_SORTCHILDRENCB: Sort(message, lParam); return TRUE;
		case TVM_EDITLABELW: return reinterpret_cast<LRESULT>(EditLabel(Find(reinterpret_cast<HTREEITEM>(lParam))));
		case TVM_ENDEDITLABELNOW: m_edit.Finish(!wParam); return TRUE;
		case TVM_GETEDITCONTROL: return reinterpret_cast<LRESULT>(m_edit.edit);
		case TVM_SETTOOLTIPS: case TVM_GETTOOLTIPS: return 0;
		case TVM_CREATEDRAGIMAGE: return 0;
		case TreeSetLook: m_look = wParam != 0; UpdateScroll(); return 0;

		case WM_SIZE: UpdateScroll(); return 0;
		case WM_VSCROLL:
			if(!lParam)
				SetTop(ScrollBy(win, SB_VERT, wParam, 1, std::max(1, Page() - 1)));
			return 0;
		case WM_HSCROLL:
			if(!lParam)
			{
				m_shift = ScrollBy(win, SB_HORZ, wParam, 12, Size().width());
				UpdateScroll();
			}
			return 0;
		case WM_MOUSEWHEEL: SetTop(m_top + WheelRows(win, wParam, 1)); return 0;
		case WM_MOUSEHWHEEL:
			m_shift += WheelRows(win, wParam, 12) * -1;
			UpdateScroll();
			return 0;
		case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: Press(message, Unpack(lParam)); return 0;
		case WM_MOUSEMOVE: Move(wParam, Unpack(lParam)); return 0;
		case WM_LBUTTONUP: case WM_RBUTTONUP: Release(message, Unpack(lParam)); return 0;
		case WM_CAPTURECHANGED: m_pressed = nullptr; return 0;
		case WM_KEYDOWN: Key(wParam); return 0;
		case WM_CHAR:
			if(wParam > L' ')
				Typed(static_cast<wchar_t>(wParam));
			return 0;
		case WM_SETFOCUS: case WM_KILLFOCUS:
			Control::Proc(message, wParam, lParam);
			Notify(message == WM_SETFOCUS ? NM_SETFOCUS : NM_KILLFOCUS);
			return 0;
		case WM_DESTROY:
			m_edit.Finish(false);
			m_dying = true;
			break;
		}
		return Control::Proc(message, wParam, lParam);
	}

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const QColor back = m_back == static_cast<COLORREF>(-1) || m_back == CLR_DEFAULT ? c.field : ColorOf(m_back);
		const QColor color = m_text == static_cast<COLORREF>(-1) || m_text == CLR_DEFAULT ? SysColor(COLOR_WINDOWTEXT) : ColorOf(m_text);
		p.fillRect(Rect(), win.Enabled() ? back : c.face);
		const auto &rows = Rows();
		const bool focused = Focused();
		const int height = RowHeight();
		for(int i = std::max(0, m_top), y = 0; i < static_cast<int>(rows.size()) && y < Size().height(); i++, y += height)
		{
			Node *node = rows[i];
			const bool selected = node == m_selected && (focused || (win.style & TVS_SHOWSELALWAYS)), drop = node == m_drop;
			const QRect row(0, y, Size().width(), height);
			if(TREEROWLOOK look{}; m_look && AskLook(node, look))
			{
				PaintLook(p, node, look, row, selected && !look.quiet, drop, focused);
				continue;
			}
			const std::wstring text = TextOf(node);
			QFont font = Font();
			if(node->state & TVIS_BOLD)
				font.setBold(true);
			p.setFont(font);
			const QRect label = TextRect(node, i);
			if(selected || drop)
				p.fillRect((win.style & TVS_FULLROWSELECT) ? row : label, drop || focused ? c.selection : (c.dark ? QColor(52, 57, 65) : QColor(217, 217, 217)));
			const int left = LevelX(node);
			if((win.style & TVS_HASBUTTONS) && HasChildren(node) && (Level(node) > 0 || (win.style & TVS_LINESATROOT)))
				PaintChevron(p, QRect(left - Indent() + (Indent() - Scale(12)) / 2 + 1, y, Scale(12), height), (node->state & TVIS_EXPANDED) ? 0 : 3, c.dark ? c.arrow : c.muted, Scale(7));
			if(m_images)
			{
				const QImage image = ListImage(m_images, node == m_selected ? node->selectedImage : node->image);
				if(node->state & TVIS_CUT)
					p.setOpacity(0.5);
				p.drawImage(QPoint(left + 3, y + (height - image.height()) / 2), image);
				p.setOpacity(1.0);
			}
			// Без прокрутки вбок длинное имя кончается многоточием
			QRect place = label.adjusted(Scale(2), 0, Scale(2), 0);
			const bool cut = (win.style & TVS_NOHSCROLL) && place.right() > Size().width();
			if(cut)
				place.setRight(Size().width() - Scale(2));
			DrawLabel(p, place, text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | (cut ? DT_END_ELLIPSIS : DT_NOCLIP), !win.Enabled() || (node->state & TVIS_CUT) ? c.muted : (selected && focused) || drop ? c.selectionText : color);
			if(node == m_selected && focused && ShowCues())
				PaintFocus(p, label);
		}
	}

private:
	bool AskLook(Node *node, TREEROWLOOK &look) const
	{
		look.item = Handle(node);
		look.color = CLR_INVALID;
		look.image = -1;
		return Notify(look.hdr, TreeAskLook) != 0;
	}

	void PaintLook(QPainter &p, const Node *node, const TREEROWLOOK &look, const QRect &row, bool selected, bool drop, bool focused)
	{
		const Palette &c = Colors();
		const QColor back = c.field, mark = look.color != CLR_INVALID ? ColorOf(look.color) : c.accent;
		const auto mix = [&](const QColor &over, double part)
		{
			return QColor::fromRgbF(over.redF() * part + back.redF() * (1 - part), over.greenF() * part + back.greenF() * (1 - part), over.blueF() * part + back.blueF() * (1 - part));
		};
		if(look.title)
			p.fillRect(row, mix(c.text, 0.08));
		if(look.current)
			p.fillRect(row, mix(mark, c.dark ? 0.32 : 0.25));
		if(drop || (selected && !look.current))
			p.fillRect(row, drop || focused ? c.selection : mix(c.text, c.dark ? 0.13 : 0.12));
		if(look.current)
			p.fillRect(QRect(0, row.y(), Scale(3), row.height()), mark);
		if(look.rule)
			p.fillRect(QRect(0, row.y(), row.width(), 1), c.border);
		const bool bright = drop || (selected && focused && !look.current);
		const QColor text = bright ? c.selectionText : look.dim ? c.muted : c.text;
		int x = LevelX(node);
		if(HasChildren(node))
			PaintChevron(p, QRect(x - Indent() + (Indent() - Scale(12)) / 2 + 1, row.y(), Scale(12), row.height()), (node->state & TVIS_EXPANDED) ? 0 : 3, c.dark ? c.arrow : c.muted, Scale(7));
		x = LookLeft(node);
		if(look.color != CLR_INVALID)
		{
			// Немой — только контур; звучащий — крупнее
			const int size = Scale(look.playing ? 12 : 8);
			const QRectF box(x + (Scale(12) - size) / 2.0, row.y() + (row.height() - size) / 2.0, size, size);
			p.save();
			p.setRenderHint(QPainter::Antialiasing);
			p.setPen(look.dim ? QPen(mark, 1) : QPen(Qt::NoPen));
			p.setBrush(look.dim ? QBrush(Qt::NoBrush) : QBrush(mark));
			p.drawRoundedRect(look.dim ? box.adjusted(0.5, 0.5, -0.5, -0.5) : box, Scale(2), Scale(2));
			p.restore();
			x += Scale(16);
		} else if(look.image >= 0 && m_images)
		{
			const QImage image = ListImage(m_images, look.image);
			p.drawImage(QPoint(x, row.y() + (row.height() - image.height()) / 2), image);
			x += image.width() + Scale(5);
		}
		QFont font = Font();
		if(look.title || (look.playing && look.color == CLR_INVALID))
			font.setBold(true);
		const QFontMetrics size(font);
		p.setFont(font);
		int right = row.width() - Scale(6);
		if(look.number[0])
		{
			const std::wstring number = look.number;
			const int width = std::max(size.horizontalAdvance(QStringLiteral("00")), size.horizontalAdvance(S(number)));
			DrawLabel(p, QRect(x, row.y(), width, row.height()), number, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_RIGHT, bright ? c.selectionText : look.current ? c.text : c.muted);
			x += width + Scale(6);
		}
		const std::wstring name = look.name, tag = look.tag;
		// Пометка уступает место имени
		if(const int width = tag.empty() ? 0 : size.horizontalAdvance(S(tag)); width && x + size.horizontalAdvance(S(name)) + Scale(8) + width <= right)
		{
			DrawLabel(p, QRect(right - width - 1, row.y(), width + 2, row.height()), tag, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_NOCLIP, bright ? c.selectionText : c.muted);
			right -= width + Scale(8);
		}
		if(right > x)
			DrawLabel(p, QRect(x, row.y(), right - x, row.height()), name, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS, look.current ? c.text : text);
	}

	// Строки без ветвей начинаются под значком своего раздела, а не ещё правее
	int LookLeft(const Node *node) const { return LevelX(node) + 3 - (HasChildren(node) || !Level(node) || Level(node) == 1 ? 0 : Indent()); }

	static HTREEITEM Handle(const Node *node) { return reinterpret_cast<HTREEITEM>(const_cast<Node *>(node)); }

	Node *Find(HTREEITEM item) const
	{
		auto *node = reinterpret_cast<Node *>(item);
		return m_known.contains(node) ? node : nullptr;
	}

	static int Level(const Node *node)
	{
		int level = 0;
		for(; node->parent && node->parent->parent; node = node->parent)
			level++;
		return level;
	}

	int Indent() const { return m_indent > 0 ? m_indent : Scale(19); }
	int LevelX(const Node *node) const { return (Level(node) + ((win.style & TVS_LINESATROOT) ? 1 : 0)) * Indent() - m_shift; }
	int RowHeight() const { return m_height > 0 ? m_height : std::max((TextHeight() + 3) & ~1, m_images ? (ListImageSize(m_images).height() + 1) & ~1 : 0); }
	int Page() const { return std::max(1, Size().height() / RowHeight()); }
	static bool HasChildren(const Node *node) { return !node->children.empty() || node->hasChildren > 0; }
	UINT StateOf(const Node *node) const { return (node->state & ~(TVIS_SELECTED | TVIS_DROPHILITED)) | (node == m_selected ? TVIS_SELECTED : 0) | (node == m_drop ? TVIS_DROPHILITED : 0); }

	std::wstring TextOf(Node *node) const
	{
		if(!node->askText)
			return node->text;
		// Текст по запросу: программа хранит его у себя
		wchar_t buffer[512]{};
		NMTVDISPINFOW info{};
		info.item.mask = TVIF_TEXT;
		info.item.hItem = Handle(node);
		info.item.lParam = node->data;
		info.item.state = StateOf(node);
		info.item.pszText = buffer;
		info.item.cchTextMax = static_cast<int>(std::size(buffer));
		Notify(info.hdr, TVN_GETDISPINFOW);
		return info.item.pszText ? info.item.pszText : L"";
	}

	QRect TextRect(const Node *node, int row) const
	{
		QFont font = Font();
		if(node->state & TVIS_BOLD)
			font.setBold(true);
		const int width = QFontMetrics(font).horizontalAdvance(S(TextOf(const_cast<Node *>(node))));
		const int left = m_look ? LookLeft(node) + Scale(16) : LevelX(node) + 3 + (m_images ? ListImageSize(m_images).width() + 3 : 0);
		return QRect(left, (row - m_top) * RowHeight(), width + 4, RowHeight());
	}

	// Показанные строки: раскрытые ветви по порядку
	const std::vector<Node *> &Rows() const
	{
		if(m_dirty)
		{
			m_dirty = false;
			m_rows.clear();
			Collect(m_root);
		}
		return m_rows;
	}

	void Collect(const Node &parent) const
	{
		for(const auto &child : parent.children)
		{
			child->row = static_cast<int>(m_rows.size());
			m_rows.push_back(child.get());
			if((child->state & TVIS_EXPANDED) && !child->children.empty())
				Collect(*child);
		}
	}

	int RowOf(const Node *node) const
	{
		const auto &rows = Rows();
		return node && node->row < static_cast<int>(rows.size()) && rows[node->row] == node ? node->row : -1;
	}

	static int PlaceOf(const Node *node)
	{
		const auto &list = node->parent->children;
		if(node->place >= static_cast<int>(list.size()) || list[node->place].get() != node)
		{
			for(size_t i = 0; i < list.size(); i++)
				list[i]->place = static_cast<int>(i);
		}
		return node->place;
	}

	void Changed()
	{
		m_dirty = true;
		if(m_later)
			return;
		// Дерево заполняют сотнями вставок подряд: полосы прокрутки пересчитываются один раз
		m_later = true;
		QTimer::singleShot(0, G().pump, [wnd = win.hwnd]
		{
			if(Win *target = W(wnd))
			{
				auto *self = static_cast<TreeView *>(target->control.get());
				self->m_later = false;
				self->UpdateScroll();
			}
		});
	}

	void UpdateScroll()
	{
		if(!win.outer || m_layout)
			return;
		m_layout = true;
		const int count = static_cast<int>(Rows().size()), page = Page();
		m_top = std::clamp(m_top, 0, std::max(0, count - page));
		SetScroll(win, SB_VERT, count, page, m_top);
		if(!(win.style & TVS_NOHSCROLL))
		{
			int width = 0;
			// Ширина — по видимым строкам, иначе большая библиотека мерилась бы целиком
			for(int i = m_top; i < std::min(count, m_top + page + 1); i++)
				width = std::max(width, TextRect(m_rows[i], i).right() + m_shift + 1);
			m_shift = std::clamp(m_shift, 0, std::max(0, width - Size().width()));
			SetScroll(win, SB_HORZ, width, Size().width(), m_shift);
		}
		m_layout = false;
		Refresh();
	}

	void SetTop(int row)
	{
		m_edit.Finish(true);
		const int was = m_top;
		Glide glide(win, Rect());
		m_top = row;
		UpdateScroll();
		glide.Go(0, (m_top - was) * RowHeight());
	}

	void Expose(Node *node)
	{
		for(Node *up = node->parent; up && up->parent; up = up->parent)
		{
			if(!(up->state & TVIS_EXPANDED))
				Expand(up, TVE_EXPAND, false);
		}
	}

	void Reveal(const Node *node)
	{
		const int row = RowOf(node);
		if(row < 0)
			return;
		if(row < m_top)
			SetTop(row);
		else if(row >= m_top + Page())
			SetTop(row - Page() + 1);
	}

	HTREEITEM Insert(const TVINSERTSTRUCTW &source)
	{
		Node *parent = &m_root;
		if(source.hParent && source.hParent != TVI_ROOT)
			parent = Find(source.hParent);
		if(!parent)
			return nullptr;
		auto node = std::make_unique<Node>();
		node->parent = parent;
		Node *result = node.get();
		auto &list = parent->children;
		const std::wstring text = (source.item.mask & TVIF_TEXT) && source.item.pszText && source.item.pszText != LPSTR_TEXTCALLBACKW ? source.item.pszText : L"";
		size_t place = list.size();
		if(source.hInsertAfter == TVI_FIRST)
			place = 0;
		else if(source.hInsertAfter == TVI_SORT)
			place = std::upper_bound(list.begin(), list.end(), text, [](const std::wstring &value, const auto &other) { return ::lstrcmpiW(value.c_str(), other->text.c_str()) < 0; }) - list.begin();
		else if(source.hInsertAfter && source.hInsertAfter != TVI_LAST)
		{
			for(size_t i = list.size(); i-- > 0;)
			{
				if(Handle(list[i].get()) == source.hInsertAfter)
				{
					place = i + 1;
					break;
				}
			}
		}
		list.insert(list.begin() + place, std::move(node));
		m_known.insert(result);
		TVITEMEXW item = source.itemex;
		item.mask &= TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_PARAM | TVIF_STATE | TVIF_CHILDREN;
		item.hItem = Handle(result);
		SetItem(item);
		Changed();
		return Handle(result);
	}

	void Forget(Node *node)
	{
		for(const auto &child : node->children)
			Forget(child.get());
		if(node == m_drop)
			m_drop = nullptr;
		if(node == m_pressed)
			m_pressed = nullptr;
		NMTREEVIEWW info{};
		info.itemOld.hItem = Handle(node);
		info.itemOld.lParam = node->data;
		info.itemOld.mask = TVIF_HANDLE | TVIF_PARAM;
		Notify(info.hdr, TVN_DELETEITEMW);
		m_known.remove(node);
	}

	void Delete(HTREEITEM item)
	{
		m_edit.Finish(false);
		if(!item || item == TVI_ROOT)
		{
			m_selected = nullptr;
			for(const auto &child : m_root.children)
				Forget(child.get());
			m_root.children.clear();
			Changed();
			return;
		}
		Node *node = Find(item);
		if(!node)
			return;
		// Выбранный пункт уходит: выбор переходит к соседу
		bool inside = false;
		for(const Node *up = m_selected; up; up = up->parent)
			inside |= up == node;
		auto &list = node->parent->children;
		const size_t index = static_cast<size_t>(PlaceOf(node));
		if(inside)
		{
			Node *next = index + 1 < list.size() ? list[index + 1].get() : index > 0 ? list[index - 1].get() : (node->parent->parent ? node->parent : nullptr);
			Select(next, TVC_UNKNOWN);
			if(m_selected == node || !Find(Handle(node)))
				m_selected = nullptr;
		}
		Forget(node);
		const auto place = std::find_if(list.begin(), list.end(), [node](const auto &child) { return child.get() == node; });
		if(place != list.end())
		{
			Node *parent = node->parent;
			list.erase(place);
			if(parent != &m_root && parent->children.empty())
				parent->state &= ~TVIS_EXPANDED;
		}
		Changed();
	}

	BOOL SetItem(const TVITEMEXW &source)
	{
		Node *node = Find(source.hItem);
		if(!node)
			return FALSE;
		if(source.mask & TVIF_TEXT)
		{
			node->askText = source.pszText == LPSTR_TEXTCALLBACKW;
			node->text = !node->askText && source.pszText ? source.pszText : L"";
		}
		if(source.mask & TVIF_IMAGE) node->image = source.iImage;
		if(source.mask & TVIF_SELECTEDIMAGE) node->selectedImage = source.iSelectedImage;
		if(source.mask & TVIF_PARAM) node->data = source.lParam;
		if(source.mask & TVIF_CHILDREN) node->hasChildren = source.cChildren;
		if(source.mask & TVIF_STATE)
		{
			const UINT old = node->state;
			node->state = (node->state & ~source.stateMask) | (source.state & source.stateMask);
			if((old ^ node->state) & TVIS_EXPANDED)
				Changed();
			if(source.stateMask & TVIS_DROPHILITED)
				m_drop = (source.state & TVIS_DROPHILITED) ? node : (m_drop == node ? nullptr : m_drop);
		}
		Refresh();
		return TRUE;
	}

	BOOL GetItem(TVITEMEXW &out) const
	{
		Node *node = Find(out.hItem);
		if(!node)
			return FALSE;
		if((out.mask & TVIF_TEXT) && out.pszText) SendText(TextOf(node), out.cchTextMax, reinterpret_cast<LPARAM>(out.pszText));
		if(out.mask & TVIF_IMAGE) out.iImage = node->image;
		if(out.mask & TVIF_SELECTEDIMAGE) out.iSelectedImage = node->selectedImage;
		if(out.mask & TVIF_PARAM) out.lParam = node->data;
		if(out.mask & TVIF_CHILDREN) out.cChildren = HasChildren(node);
		if(out.mask & TVIF_STATE) out.state = StateOf(node);
		if(out.mask & TVIF_INTEGRAL) out.iIntegral = 1;
		return TRUE;
	}

	HTREEITEM Next(UINT what, HTREEITEM from) const
	{
		const Node *node = Find(from);
		const auto sibling = [](const Node *item, int by) -> const Node *
		{
			const auto &list = item->parent->children;
			const int place = PlaceOf(item) + by;
			return place >= 0 && place < static_cast<int>(list.size()) ? list[place].get() : nullptr;
		};
		const auto &rows = Rows();
		switch(what)
		{
		case TVGN_ROOT: return m_root.children.empty() ? nullptr : Handle(m_root.children.front().get());
		case TVGN_NEXT: return node ? Handle(sibling(node, 1)) : nullptr;
		case TVGN_PREVIOUS: return node ? Handle(sibling(node, -1)) : nullptr;
		case TVGN_PARENT: return node && node->parent != &m_root ? Handle(node->parent) : nullptr;
		case TVGN_CHILD:
			if(!from || from == TVI_ROOT)
				return m_root.children.empty() ? nullptr : Handle(m_root.children.front().get());
			return node && !node->children.empty() ? Handle(node->children.front().get()) : nullptr;
		case TVGN_FIRSTVISIBLE: return m_top < static_cast<int>(rows.size()) ? Handle(rows[m_top]) : nullptr;
		case TVGN_NEXTVISIBLE: case TVGN_PREVIOUSVISIBLE:
		{
			const int row = node ? RowOf(node) + (what == TVGN_NEXTVISIBLE ? 1 : -1) : -1;
			return node && RowOf(node) >= 0 && row >= 0 && row < static_cast<int>(rows.size()) ? Handle(rows[row]) : nullptr;
		}
		case TVGN_CARET: return Handle(m_selected);
		case TVGN_DROPHILITE: return Handle(m_drop);
		case TVGN_LASTVISIBLE: return rows.empty() ? nullptr : Handle(rows.back());
		default: return nullptr;
		}
	}

	NMTREEVIEWW Describe(UINT action, const Node *old, const Node *now) const
	{
		NMTREEVIEWW info{};
		info.action = action;
		const auto fill = [this](TVITEMW &item, const Node *node)
		{
			if(!node)
				return;
			item.mask = TVIF_HANDLE | TVIF_PARAM | TVIF_STATE;
			item.hItem = Handle(node);
			item.lParam = node->data;
			item.state = StateOf(node);
			item.stateMask = 0xFFFF;
			item.iImage = node->image;
			item.iSelectedImage = node->selectedImage;
		};
		fill(info.itemOld, old);
		fill(info.itemNew, now);
		return info;
	}

	BOOL Select(Node *node, UINT cause)
	{
		if(node == m_selected)
		{
			if(node)
			{
				Expose(node);
				Reveal(node);
			}
			return TRUE;
		}
		m_edit.Finish(true);
		const HWND wnd = win.hwnd;
		NMTREEVIEWW info = Describe(cause, m_selected, node);
		if(Notify(info.hdr, TVN_SELCHANGINGW) || !W(wnd))
			return FALSE;
		Node *old = Find(Handle(m_selected));
		m_selected = node;
		if(node)
		{
			Expose(node);
			if((win.style & TVS_SINGLEEXPAND) && cause == TVC_BYMOUSE)
			{
				if(old && old != node && (old->state & TVIS_EXPANDED))
				{
					bool above = false;
					for(const Node *up = node; up; up = up->parent)
						above |= up == old;
					if(!above)
						Expand(old, TVE_COLLAPSE, true);
				}
				Expand(node, TVE_TOGGLE, true);
			}
			Reveal(node);
		}
		Refresh();
		info = Describe(cause, Find(Handle(old)), node);
		Notify(info.hdr, TVN_SELCHANGEDW);
		return TRUE;
	}

	BOOL Expand(Node *node, UINT action, bool user)
	{
		if(!node)
			return FALSE;
		const HWND wnd = win.hwnd;
		const bool reset = (action & TVE_COLLAPSERESET) != 0, open = (node->state & TVIS_EXPANDED) != 0;
		const UINT what = (action & 3) == TVE_TOGGLE ? (open ? TVE_COLLAPSE : TVE_EXPAND) : (action & 3);
		if(what == TVE_EXPAND ? open : !open)
			return what == TVE_EXPAND && open;
		if(what == TVE_EXPAND && !HasChildren(node))
			return FALSE;
		// Извещения приходят при раскрытии пользователем и при первом раскрытии программой
		const bool tell = user || !(node->state & TVIS_EXPANDEDONCE);
		if(tell)
		{
			NMTREEVIEWW info = Describe(what, nullptr, node);
			if(Notify(info.hdr, TVN_ITEMEXPANDINGW) || !W(wnd) || !Find(Handle(node)))
				return FALSE;
		}
		if(what == TVE_EXPAND)
			node->state |= TVIS_EXPANDED | TVIS_EXPANDEDONCE;
		else
			node->state &= ~(TVIS_EXPANDED | (reset ? TVIS_EXPANDEDONCE : 0));
		m_dirty = true;
		if(what == TVE_COLLAPSE)
		{
			// Выбор не может остаться внутри закрытой ветви
			for(const Node *up = m_selected ? m_selected->parent : nullptr; up; up = up->parent)
			{
				if(up == node)
				{
					Select(node, TVC_UNKNOWN);
					break;
				}
			}
		}
		UpdateScroll();
		if(tell && W(wnd) && Find(Handle(node)))
		{
			NMTREEVIEWW info = Describe(what, nullptr, node);
			Notify(info.hdr, TVN_ITEMEXPANDEDW);
		}
		return TRUE;
	}

	void Sort(UINT message, LPARAM lParam)
	{
		const auto *callback = message == TVM_SORTCHILDRENCB ? reinterpret_cast<const TVSORTCB *>(lParam) : nullptr;
		const HTREEITEM item = callback ? callback->hParent : reinterpret_cast<HTREEITEM>(lParam);
		Node *parent = !item || item == TVI_ROOT ? &m_root : Find(item);
		if(!parent)
			return;
		std::stable_sort(parent->children.begin(), parent->children.end(), [&](const auto &a, const auto &b)
		{
			return callback ? callback->lpfnCompare(a->data, b->data, callback->lParam) < 0 : ::lstrcmpiW(TextOf(a.get()).c_str(), TextOf(b.get()).c_str()) < 0;
		});
		Changed();
	}

	// Если выделяется вся строка, то и щёлкать можно по всей
	bool OnRow(UINT flags) const { return (flags & TVHT_ONITEM) || ((win.style & TVS_FULLROWSELECT) && (flags & TVHT_ONITEMRIGHT)); }

	Node *HitNode(QPoint point, UINT &flags) const
	{
		if(!Rect().contains(point))
		{
			flags = (point.y() < 0 ? TVHT_ABOVE : point.y() >= Size().height() ? TVHT_BELOW : 0) | (point.x() < 0 ? TVHT_TOLEFT : point.x() >= Size().width() ? TVHT_TORIGHT : 0);
			return nullptr;
		}
		const auto &rows = Rows();
		const int row = m_top + point.y() / RowHeight();
		if(row >= static_cast<int>(rows.size()))
		{
			flags = TVHT_NOWHERE;
			return nullptr;
		}
		Node *node = rows[row];
		const QRect text = TextRect(node, row);
		const int left = LevelX(node);
		if(point.x() >= text.x() + text.width())
			flags = TVHT_ONITEMRIGHT;
		else if(point.x() >= text.x())
			flags = TVHT_ONITEMLABEL;
		else if(point.x() >= left || (m_look && !HasChildren(node)))
			flags = TVHT_ONITEMICON;
		else if(point.x() >= left - Indent() && HasChildren(node) && (win.style & TVS_HASBUTTONS) && (Level(node) > 0 || (win.style & TVS_LINESATROOT)))
			flags = TVHT_ONITEMBUTTON;
		else
			flags = TVHT_ONITEMINDENT;
		return node;
	}

	void Press(UINT message, QPoint point)
	{
		const HWND wnd = win.hwnd;
		m_edit.Finish(true);
		if(!W(wnd))
			return;
		const bool right = message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK, twice = message == WM_LBUTTONDBLCLK;
		UINT flags = 0;
		Node *node = HitNode(point, flags);
		m_wasSelected = node && node == m_selected && Focused();
		if(!right && G().focus != &win)
			QS_SetFocus(wnd);
		if(!W(wnd))
			return;
		if(!right && node && (flags & TVHT_ONITEMBUTTON))
		{
			Expand(node, TVE_TOGGLE, true);
			return;
		}
		if(twice)
		{
			m_editAsked++;
			const bool taken = Notify(NM_DBLCLK) != 0;
			if(!taken && W(wnd) && node && Find(Handle(node)) && OnRow(flags))
				Expand(node, TVE_TOGGLE, true);
			return;
		}
		m_pressed = node;
		m_pressPoint = point;
		m_pressRight = right;
		m_pressFlags = flags;
		m_dragged = false;
		QS_SetCapture(wnd);
	}

	void Move(WPARAM buttons, QPoint point)
	{
		if(!m_pressed || m_dragged || !(buttons & (MK_LBUTTON | MK_RBUTTON)))
			return;
		if(std::abs(point.x() - m_pressPoint.x()) < Metric(SM_CXDRAG) && std::abs(point.y() - m_pressPoint.y()) < Metric(SM_CYDRAG))
			return;
		m_dragged = true;
		Node *node = std::exchange(m_pressed, nullptr);
		if((win.style & TVS_DISABLEDRAGDROP) || !OnRow(m_pressFlags))
			return;
		if(G().capture == &win)
			QS_ReleaseCapture();
		NMTREEVIEWW info = Describe(0, nullptr, node);
		info.ptDrag = {m_pressPoint.x(), m_pressPoint.y()};
		Notify(info.hdr, m_pressRight ? TVN_BEGINRDRAGW : TVN_BEGINDRAGW);
	}

	void Release(UINT message, QPoint point)
	{
		const HWND wnd = win.hwnd;
		Node *node = std::exchange(m_pressed, nullptr);
		if(G().capture == &win)
			QS_ReleaseCapture();
		if(!W(wnd) || m_dragged)
			return;
		const bool right = message == WM_RBUTTONUP;
		if(right)
		{
			if(!Notify(NM_RCLICK) && W(wnd))
				Send(&win, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(wnd), Pack(win.Origin() + point));
			return;
		}
		if(Notify(NM_CLICK) || !W(wnd) || !node || !Find(Handle(node)) || !OnRow(m_pressFlags))
			return;
		const bool again = m_wasSelected && node == m_selected;
		Select(node, TVC_BYMOUSE);
		if(!W(wnd) || !again || !(win.style & TVS_EDITLABELS) || !(m_pressFlags & TVHT_ONITEMLABEL))
			return;
		QTimer::singleShot(static_cast<int>(::GetDoubleClickTime()), G().pump, [wnd, item = Handle(node), asked = ++m_editAsked]
		{
			Win *target = W(wnd);
			if(!target || G().focus != target)
				return;
			auto *self = static_cast<TreeView *>(target->control.get());
			if(self->m_editAsked == asked && Handle(self->m_selected) == item && !self->m_edit.edit)
				self->EditLabel(self->m_selected);
		});
	}

	void Key(WPARAM key)
	{
		const HWND wnd = win.hwnd;
		NMTVKEYDOWN info{};
		info.wVKey = static_cast<WORD>(key);
		Notify(info.hdr, TVN_KEYDOWN);
		if(!W(wnd))
			return;
		const auto &rows = Rows();
		if(rows.empty())
			return;
		const int row = m_selected ? RowOf(m_selected) : -1, last = static_cast<int>(rows.size()) - 1;
		const auto go = [&](int target) { Select(rows[std::clamp(target, 0, last)], TVC_BYKEYBOARD); };
		switch(key)
		{
		case VK_UP: go(row - 1); break;
		case VK_DOWN: go(row + 1); break;
		case VK_PRIOR: go(row - Page() + 1); break;
		case VK_NEXT: go(row + Page() - 1); break;
		case VK_HOME: go(0); break;
		case VK_END: go(last); break;
		case VK_LEFT:
			if(m_selected && (m_selected->state & TVIS_EXPANDED))
				Expand(m_selected, TVE_COLLAPSE, true);
			else if(m_selected && m_selected->parent != &m_root)
				Select(m_selected->parent, TVC_BYKEYBOARD);
			break;
		case VK_RIGHT:
			if(m_selected && HasChildren(m_selected))
			{
				if(!(m_selected->state & TVIS_EXPANDED))
					Expand(m_selected, TVE_EXPAND, true);
				else if(!m_selected->children.empty())
					Select(m_selected->children.front().get(), TVC_BYKEYBOARD);
			}
			break;
		case VK_ADD: Expand(m_selected, TVE_EXPAND, true); break;
		case VK_SUBTRACT: Expand(m_selected, TVE_COLLAPSE, true); break;
		case VK_BACK:
			if(m_selected && m_selected->parent != &m_root)
				Select(m_selected->parent, TVC_BYKEYBOARD);
			break;
		case VK_RETURN: Notify(NM_RETURN); break;
		case VK_F2:
			if(win.style & TVS_EDITLABELS)
				EditLabel(m_selected);
			break;
		}
	}

	void Typed(wchar_t c)
	{
		const std::wstring word = m_typed.Add(c);
		const auto rows = Rows();
		const int count = static_cast<int>(rows.size()), from = std::max(0, m_selected ? RowOf(m_selected) : 0);
		const bool one = m_typed.Repeated();
		for(int step = one ? 1 : 0; step <= count && count; step++)
		{
			Node *node = rows[(from + step) % count];
			if(PrefixMatch(TextOf(node), one ? std::wstring(1, c) : word))
			{
				Select(node, TVC_BYKEYBOARD);
				return;
			}
		}
	}

	HWND EditLabel(Node *node)
	{
		if(!node || !(win.style & TVS_EDITLABELS))
			return nullptr;
		m_edit.Finish(false);
		Expose(node);
		Reveal(node);
		const HWND wnd = win.hwnd;
		const HTREEITEM item = Handle(node);
		std::wstring text = TextOf(node);
		QRect rect = TextRect(node, RowOf(node));
		rect.setWidth(std::max(Scale(60), std::min(rect.width() + Scale(30), Size().width() - rect.x())));
		m_edit.Begin(win, rect, text, font, [this, item](bool accept)
		{
			Node *target = Find(item);
			std::wstring entered = m_edit.Text();
			NMTVDISPINFOW done{};
			done.item.mask = TVIF_HANDLE | TVIF_PARAM | (accept ? TVIF_TEXT : 0);
			done.item.hItem = item;
			done.item.lParam = target ? target->data : 0;
			done.item.pszText = accept ? entered.data() : nullptr;
			done.item.cchTextMax = static_cast<int>(entered.size()) + 1;
			const LRESULT keep = Notify(done.hdr, TVN_ENDLABELEDITW);
			target = Find(item);
			if(accept && keep && target)
				target->text = entered;
			Refresh();
		});
		NMTVDISPINFOW info{};
		info.item.mask = TVIF_HANDLE | TVIF_PARAM | TVIF_TEXT;
		info.item.hItem = item;
		info.item.lParam = node->data;
		info.item.pszText = text.data();
		info.item.cchTextMax = static_cast<int>(text.size()) + 1;
		if(Notify(info.hdr, TVN_BEGINLABELEDITW))
		{
			m_edit.Finish(false);
			return nullptr;
		}
		return W(wnd) ? m_edit.edit : nullptr;
	}

	Node m_root;
	QSet<const Node *> m_known;
	mutable std::vector<Node *> m_rows;
	mutable bool m_dirty = true;
	Node *m_selected = nullptr, *m_drop = nullptr, *m_pressed = nullptr;
	QPoint m_pressPoint;
	UINT m_pressFlags = 0;
	bool m_look = false, m_pressRight = false, m_dragged = false, m_wasSelected = false, m_later = false, m_layout = false, m_dying = false;
	int m_editAsked = 0;
	int m_indent = 0, m_height = 0, m_top = 0, m_shift = 0;
	DWORD m_extended = 0;
	COLORREF m_back = static_cast<COLORREF>(-1), m_text = static_cast<COLORREF>(-1);
	HIMAGELIST m_images = nullptr, m_stateImages = nullptr;
	LabelEdit m_edit;
	TypedWord m_typed;
};

}  // namespace

void RegisterViews()
{
	AddControl<Header>(WC_HEADERW);
	AddControl<ListView>(WC_LISTVIEWW);
	AddControl<TreeView>(WC_TREEVIEWW);
}

}  // namespace qs
