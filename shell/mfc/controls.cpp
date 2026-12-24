/*
 * controls.cpp
 * ------------
 * Purpose: Control classes of the MFC replacement.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"

#include <uxtheme.h>
#include <vssym32.h>

IMPLEMENT_DYNAMIC(CStatic, CWnd)
IMPLEMENT_DYNAMIC(CButton, CWnd)
IMPLEMENT_DYNAMIC(CEdit, CWnd)
IMPLEMENT_DYNAMIC(CListBox, CWnd)
IMPLEMENT_DYNAMIC(CCheckListBox, CListBox)
IMPLEMENT_DYNAMIC(CComboBox, CWnd)
IMPLEMENT_DYNAMIC(CComboBoxEx, CComboBox)
IMPLEMENT_DYNAMIC(CScrollBar, CWnd)
IMPLEMENT_DYNAMIC(CSliderCtrl, CWnd)
IMPLEMENT_DYNAMIC(CSpinButtonCtrl, CWnd)
IMPLEMENT_DYNAMIC(CProgressCtrl, CWnd)
IMPLEMENT_DYNAMIC(CHotKeyCtrl, CWnd)
IMPLEMENT_DYNAMIC(CToolTipCtrl, CWnd)
IMPLEMENT_DYNAMIC(CTabCtrl, CWnd)
IMPLEMENT_DYNAMIC(CListCtrl, CWnd)
IMPLEMENT_DYNAMIC(CMFCListCtrl, CListCtrl)
IMPLEMENT_DYNAMIC(CTreeCtrl, CWnd)
IMPLEMENT_DYNAMIC(CToolBarCtrl, CWnd)

/////////////////////////////////////////////////////////////////////////////
// Owner-drawn controls: the parent sends the request back to the control

BOOL CStatic::OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result)
{
	if(message != WM_DRAWITEM)
		return CWnd::OnChildNotify(message, wParam, lParam, result);
	DrawItem(reinterpret_cast<LPDRAWITEMSTRUCT>(lParam));
	return TRUE;
}

BOOL CButton::OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result)
{
	if(message != WM_DRAWITEM)
		return CWnd::OnChildNotify(message, wParam, lParam, result);
	DrawItem(reinterpret_cast<LPDRAWITEMSTRUCT>(lParam));
	return TRUE;
}

BOOL CListBox::OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result)
{
	if(message == WM_DRAWITEM)
		DrawItem(reinterpret_cast<LPDRAWITEMSTRUCT>(lParam));
	else if(message == WM_MEASUREITEM)
		MeasureItem(reinterpret_cast<LPMEASUREITEMSTRUCT>(lParam));
	else
		return CWnd::OnChildNotify(message, wParam, lParam, result);
	return TRUE;
}

BOOL CComboBox::OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result)
{
	if(message == WM_DRAWITEM)
		DrawItem(reinterpret_cast<LPDRAWITEMSTRUCT>(lParam));
	else if(message == WM_MEASUREITEM)
		MeasureItem(reinterpret_cast<LPMEASUREITEMSTRUCT>(lParam));
	else
		return CWnd::OnChildNotify(message, wParam, lParam, result);
	return TRUE;
}

BOOL CListCtrl::OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result)
{
	if(message != WM_DRAWITEM)
		return CWnd::OnChildNotify(message, wParam, lParam, result);
	DrawItem(reinterpret_cast<LPDRAWITEMSTRUCT>(lParam));
	return TRUE;
}

void CListBox::GetText(int index, CString &text) const
{
	const int length = GetTextLen(index);
	GetText(index, text.GetBufferSetLength(std::max(length, 0)));
	text.ReleaseBuffer();
}

void CComboBox::GetLBText(int index, CString &text) const
{
	const int length = GetLBTextLen(index);
	GetLBText(index, text.GetBufferSetLength(std::max(length, 0)));
	text.ReleaseBuffer();
}

/////////////////////////////////////////////////////////////////////////////
// List with check boxes

BEGIN_MESSAGE_MAP(CCheckListBox, CListBox)
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_KEYDOWN()
END_MESSAGE_MAP()

void CCheckListBox::PreSubclassWindow()
{
	CListBox::PreSubclassWindow();
	if(!::IsWindow(m_hWnd))
		return;
	m_items.resize(static_cast<size_t>(std::max<LRESULT>(::SendMessage(m_hWnd, LB_GETCOUNT, 0, 0), 0)));
	// Высоту строки Windows спросила у диалога ещё до того, как список стал нашим
	::SendMessage(m_hWnd, LB_SETITEMHEIGHT, 0, RowHeight());
}

int CCheckListBox::BoxSize() const
{
	SIZE size{};
	if(HTHEME theme = ::OpenThemeData(m_hWnd, L"Button"))
	{
		HDC dc = ::GetDC(m_hWnd);
		::GetThemePartSize(theme, dc, BP_CHECKBOX, CBS_CHECKEDNORMAL, nullptr, TS_TRUE, &size);
		::ReleaseDC(m_hWnd, dc);
		::CloseThemeData(theme);
	}
	return size.cy > 0 ? size.cy : ::GetSystemMetrics(SM_CYMENUCHECK) - 2;
}

int CCheckListBox::TextHeight() const
{
	HDC dc = ::GetDC(m_hWnd);
	HGDIOBJ old = ::SelectObject(dc, reinterpret_cast<HFONT>(::SendMessage(m_hWnd, WM_GETFONT, 0, 0)));
	TEXTMETRIC metrics{};
	::GetTextMetrics(dc, &metrics);
	::SelectObject(dc, old);
	::ReleaseDC(m_hWnd, dc);
	return metrics.tmHeight + metrics.tmExternalLeading;
}

int CCheckListBox::RowHeight() const { return std::max(TextHeight(), BoxSize() + 1); }

CRect CCheckListBox::CheckRect(const CRect &item) const
{
	const int size = BoxSize();
	return CRect(CPoint(item.left + 1, item.top + 1 + std::max<int>(item.Height() - size, 0) / 2), CSize(size, size));
}

LRESULT CCheckListBox::WindowProc(UINT message, WPARAM wParam, LPARAM lParam)
{
	// Строка не бывает ниже подписи с галочкой, сколько бы ни просили
	if(message == LB_SETITEMHEIGHT)
		lParam = MAKELPARAM(std::max<int>(LOWORD(lParam), RowHeight()), 0);
	// Галочки хранятся рядом со строками, поэтому список строк отслеживается по сообщениям
	const LRESULT result = CListBox::WindowProc(message, wParam, lParam);
	switch(message)
	{
	case LB_ADDSTRING: case LB_INSERTSTRING:
		if(result >= 0 && static_cast<size_t>(result) <= m_items.size())
			m_items.insert(m_items.begin() + result, Item{});
		break;
	case LB_DELETESTRING:
		if(result != LB_ERR && wParam < m_items.size())
			m_items.erase(m_items.begin() + wParam);
		break;
	case LB_RESETCONTENT:
		m_items.clear();
		break;
	case WM_SETFONT:
		if(m_hWnd != nullptr)
			SetItemHeight(0, RowHeight());
		break;
	}
	return result;
}

BOOL CCheckListBox::OnChildNotify(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result)
{
	return CListBox::OnChildNotify(message, wParam, lParam, result);
}

void CCheckListBox::MeasureItem(LPMEASUREITEMSTRUCT mis) { mis->itemHeight = RowHeight(); }

void CCheckListBox::SetCheck(int index, int check)
{
	if(index < 0 || static_cast<size_t>(index) >= m_items.size() || m_items[index].check == check)
		return;
	m_items[index].check = check;
	CRect rect;
	GetItemRect(index, rect);
	InvalidateRect(rect, FALSE);
}

int CCheckListBox::GetCheck(int index) const { return (index >= 0 && static_cast<size_t>(index) < m_items.size()) ? m_items[index].check : 0; }

void CCheckListBox::Enable(int index, BOOL enabled)
{
	if(index < 0 || static_cast<size_t>(index) >= m_items.size())
		return;
	m_items[index].enabled = enabled != FALSE;
	CRect rect;
	GetItemRect(index, rect);
	InvalidateRect(rect, FALSE);
}

BOOL CCheckListBox::IsEnabled(int index) const { return index >= 0 && static_cast<size_t>(index) < m_items.size() && m_items[index].enabled; }

void CCheckListBox::DrawItem(LPDRAWITEMSTRUCT dis)
{
	CDC &dc = *CDC::FromHandle(dis->hDC);
	const CRect row(dis->rcItem);
	const CRect box = CheckRect(row);
	const CRect text(box.right + 2, row.top, row.right, row.bottom);
	const bool enabled = IsWindowEnabled() && (static_cast<int>(dis->itemID) < 0 || IsEnabled(static_cast<int>(dis->itemID)));
	const bool selected = (dis->itemState & ODS_SELECTED) != 0;

	if(static_cast<int>(dis->itemID) >= 0 && (dis->itemAction & (ODA_DRAWENTIRE | ODA_SELECT)))
	{
		dc.FillSolidRect(CRect(row.left, row.top, box.right + 2, row.bottom), ::GetSysColor(COLOR_WINDOW));
		const int check = GetCheck(static_cast<int>(dis->itemID));
		if(HTHEME theme = ::OpenThemeData(m_hWnd, L"Button"))
		{
			const int base = check == 1 ? CBS_CHECKEDNORMAL : (check == 2 ? CBS_MIXEDNORMAL : CBS_UNCHECKEDNORMAL);
			::DrawThemeBackground(theme, dc, BP_CHECKBOX, enabled ? base : base + 3, box, nullptr);
			::CloseThemeData(theme);
		} else
		{
			CRect frame = box;
			dc.DrawFrameControl(frame, DFC_BUTTON, DFCS_BUTTONCHECK | (check ? DFCS_CHECKED : 0) | (enabled ? 0 : DFCS_INACTIVE));
		}

		const COLORREF back = ::GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW);
		const COLORREF front = ::GetSysColor(!enabled ? COLOR_GRAYTEXT : (selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
		const COLORREF oldText = dc.SetTextColor(front), oldBack = dc.SetBkColor(back);
		CString string;
		GetText(static_cast<int>(dis->itemID), string);
		dc.ExtTextOut(text.left, text.top + std::max<int>(0, (text.Height() - TextHeight()) / 2), ETO_OPAQUE, text, string, nullptr);
		dc.SetTextColor(oldText);
		dc.SetBkColor(oldBack);
	}
	if(dis->itemAction & (ODA_FOCUS | ODA_DRAWENTIRE))
	{
		if(((dis->itemAction & ODA_FOCUS) || (dis->itemState & ODS_FOCUS)) && !(dis->itemState & ODS_NOFOCUSRECT))
			dc.DrawFocusRect(text);
	}
}

void CCheckListBox::Toggle(int index)
{
	if(!IsEnabled(index))
		return;
	SetCheck(index, GetCheck(index) ? 0 : 1);
	::SendMessage(::GetParent(m_hWnd), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(), CLBN_CHKCHANGE), reinterpret_cast<LPARAM>(m_hWnd));
}

void CCheckListBox::OnLButtonDown(UINT flags, CPoint point)
{
	SetFocus();
	BOOL outside = FALSE;
	const int index = static_cast<int>(ItemFromPoint(point, outside));
	if(!outside && index < GetCount())
	{
		CRect rect;
		GetItemRect(index, rect);
		if(rect.PtInRect(point) && point.x < CheckRect(rect).right + 1)
		{
			SetCurSel(index);
			::SendMessage(::GetParent(m_hWnd), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(), LBN_SELCHANGE), reinterpret_cast<LPARAM>(m_hWnd));
			Toggle(index);
			return;
		}
	}
	CListBox::OnLButtonDown(flags, point);
}

void CCheckListBox::OnKeyDown(UINT key, UINT repeat, UINT flags)
{
	if(key == VK_SPACE)
	{
		Toggle(GetCaretIndex());
		return;
	}
	CListBox::OnKeyDown(key, repeat, flags);
}

/////////////////////////////////////////////////////////////////////////////
// Small controls

CString CHotKeyCtrl::GetKeyName(UINT vk, BOOL extended)
{
	LONG scan = static_cast<LONG>(::MapVirtualKeyEx(vk, 0, ::GetKeyboardLayout(0))) << 16;
	if(extended)
		scan |= 0x01000000L;
	TCHAR name[64] = {};
	::GetKeyNameText(scan, name, static_cast<int>(std::size(name)));
	return name;
}

BOOL CToolTipCtrl::Create(CWnd *parent, DWORD style)
{
	if(!CWnd::CreateEx(WS_EX_TOPMOST, TOOLTIPS_CLASS, nullptr, WS_POPUP | style, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, parent->GetSafeHwnd(), nullptr))
		return FALSE;
	SetOwner(parent);
	return TRUE;
}

namespace
{

TOOLINFO ToolInfo(CWnd *wnd, UINT_PTR id)
{
	TOOLINFO info{};
	info.cbSize = TTTOOLINFO_V1_SIZE;
	if(id == 0)
	{
		// Подсказка всего окна
		info.hwnd = ::GetParent(wnd->m_hWnd);
		info.uFlags = TTF_IDISHWND;
		info.uId = reinterpret_cast<UINT_PTR>(wnd->m_hWnd);
	} else
	{
		info.hwnd = wnd->m_hWnd;
		info.uId = id;
	}
	return info;
}

}  // namespace

BOOL CToolTipCtrl::AddTool(CWnd *wnd, LPCTSTR text, LPCRECT rect, UINT_PTR id)
{
	TOOLINFO info = ToolInfo(wnd, id);
	info.hinst = AfxGetInstanceHandle();
	if(rect != nullptr)
		info.rect = *rect;
	info.lpszText = const_cast<LPTSTR>(text);
	return static_cast<BOOL>(SendMessage(TTM_ADDTOOL, 0, reinterpret_cast<LPARAM>(&info)));
}

void CToolTipCtrl::DelTool(CWnd *wnd, UINT_PTR id)
{
	TOOLINFO info = ToolInfo(wnd, id);
	SendMessage(TTM_DELTOOL, 0, reinterpret_cast<LPARAM>(&info));
}

void CToolTipCtrl::UpdateTipText(LPCTSTR text, CWnd *wnd, UINT_PTR id)
{
	TOOLINFO info = ToolInfo(wnd, id);
	info.hinst = AfxGetInstanceHandle();
	info.lpszText = const_cast<LPTSTR>(text);
	SendMessage(TTM_UPDATETIPTEXT, 0, reinterpret_cast<LPARAM>(&info));
}

LONG CTabCtrl::InsertItem(UINT mask, int index, LPCTSTR text, int image, LPARAM param, DWORD state, DWORD stateMask)
{
	TCITEM item{};
	item.mask = mask;
	item.pszText = const_cast<LPTSTR>(text);
	item.iImage = image;
	item.lParam = param;
	item.dwState = state;
	item.dwStateMask = stateMask;
	return InsertItem(index, &item);
}

BOOL CToolBarCtrl::Create(DWORD style, const RECT &rect, CWnd *parent, UINT id)
{
	if(!CWnd::Create(TOOLBARCLASSNAME, nullptr, style, rect, parent, id))
		return FALSE;
	SetButtonStructSize(sizeof(TBBUTTON));
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// List view

BOOL CListCtrl::SetItem(int row, int column, UINT mask, LPCTSTR text, int image, UINT state, UINT stateMask, LPARAM param)
{
	LVITEM item{};
	item.mask = mask;
	item.iItem = row;
	item.iSubItem = column;
	item.stateMask = stateMask;
	item.state = state;
	item.pszText = const_cast<LPTSTR>(text);
	item.iImage = image;
	item.lParam = param;
	return SetItem(&item);
}

BOOL CListCtrl::SetItemState(int row, UINT state, UINT mask)
{
	LVITEM item{};
	item.state = state;
	item.stateMask = mask;
	return static_cast<BOOL>(SendMessage(LVM_SETITEMSTATE, row, reinterpret_cast<LPARAM>(&item)));
}

int CListCtrl::GetItemText(int row, int column, LPTSTR text, int length) const
{
	LVITEM item{};
	item.iSubItem = column;
	item.pszText = text;
	item.cchTextMax = length;
	return static_cast<int>(SendMessage(LVM_GETITEMTEXT, row, reinterpret_cast<LPARAM>(&item)));
}

CString CListCtrl::GetItemText(int row, int column) const
{
	CString text;
	int length = 128, got;
	do
	{
		length *= 2;
		got = GetItemText(row, column, text.GetBufferSetLength(length), length);
	} while(got >= length - 1);
	text.ReleaseBuffer(got);
	return text;
}

BOOL CListCtrl::SetItemText(int row, int column, LPCTSTR text)
{
	LVITEM item{};
	item.iSubItem = column;
	item.pszText = const_cast<LPTSTR>(text);
	return static_cast<BOOL>(SendMessage(LVM_SETITEMTEXT, row, reinterpret_cast<LPARAM>(&item)));
}

DWORD_PTR CListCtrl::GetItemData(int row) const
{
	LVITEM item{};
	item.iItem = row;
	item.mask = LVIF_PARAM;
	SendMessage(LVM_GETITEM, 0, reinterpret_cast<LPARAM>(&item));
	return static_cast<DWORD_PTR>(item.lParam);
}

BOOL CListCtrl::SetItemData(int row, DWORD_PTR data) { return SetItem(row, 0, LVIF_PARAM, nullptr, 0, 0, 0, static_cast<LPARAM>(data)); }

int CListCtrl::InsertColumn(int column, LPCTSTR heading, int format, int width, int subItem)
{
	LVCOLUMN info{};
	info.mask = LVCF_TEXT | LVCF_FMT;
	info.pszText = const_cast<LPTSTR>(heading);
	info.fmt = format;
	if(width != -1)
	{
		info.mask |= LVCF_WIDTH;
		info.cx = width;
	}
	if(subItem != -1)
	{
		info.mask |= LVCF_SUBITEM;
		info.iSubItem = subItem;
	}
	return InsertColumn(column, &info);
}

int CListCtrl::InsertItem(UINT mask, int row, LPCTSTR text, UINT state, UINT stateMask, int image, LPARAM param)
{
	LVITEM item{};
	item.mask = mask;
	item.iItem = row;
	item.pszText = const_cast<LPTSTR>(text);
	item.state = state;
	item.stateMask = stateMask;
	item.iImage = image;
	item.lParam = param;
	return InsertItem(&item);
}

BEGIN_MESSAGE_MAP(CMFCListCtrl, CListCtrl)
	ON_NOTIFY_REFLECT(NM_CUSTOMDRAW, &CMFCListCtrl::OnCustomDraw)
	ON_NOTIFY_REFLECT(LVN_COLUMNCLICK, &CMFCListCtrl::OnColumnClick)
END_MESSAGE_MAP()

void CMFCListCtrl::OnCustomDraw(NMHDR *header, LRESULT *result)
{
	auto *draw = reinterpret_cast<NMLVCUSTOMDRAW *>(header);
	*result = CDRF_DODEFAULT;
	switch(draw->nmcd.dwDrawStage)
	{
	case CDDS_PREPAINT:
		*result = CDRF_NOTIFYITEMDRAW;
		break;
	case CDDS_ITEMPREPAINT:
		*result = CDRF_NOTIFYSUBITEMDRAW;
		break;
	case CDDS_ITEMPREPAINT | CDDS_SUBITEM:
	{
		const int row = static_cast<int>(draw->nmcd.dwItemSpec), column = draw->iSubItem;
		const COLORREF text = OnGetCellTextColor(row, column), back = OnGetCellBkColor(row, column);
		draw->clrText = text != CLR_DEFAULT ? text : GetTextColor();
		draw->clrTextBk = back != CLR_DEFAULT ? back : GetBkColor();
		if(HFONT font = OnGetCellFont(row, column))
		{
			::SelectObject(draw->nmcd.hdc, font);
			*result = CDRF_NEWFONT;
		}
		break;
	}
	}
}

void CMFCListCtrl::OnColumnClick(NMHDR *header, LRESULT *result)
{
	const int column = reinterpret_cast<const NMLISTVIEW *>(header)->iSubItem;
	Sort(column, column == m_sortColumn ? !m_sortAscending : TRUE, FALSE);
	*result = 0;
}

void CMFCListCtrl::Sort(int column, BOOL ascending, BOOL)
{
	SetSortColumn(column, ascending);
	SortItems([](LPARAM a, LPARAM b, LPARAM list) -> int
	{
		auto *self = reinterpret_cast<CMFCListCtrl *>(list);
		const int order = self->OnCompareItems(a, b, self->m_sortColumn);
		return self->m_sortAscending ? order : -order;
	}, reinterpret_cast<DWORD_PTR>(this));

	// Стрелка в заголовке
	HWND head = GetHeaderCtrl();
	const int columns = static_cast<int>(::SendMessage(head, HDM_GETITEMCOUNT, 0, 0));
	for(int i = 0; i < columns; i++)
	{
		HDITEM item{};
		item.mask = HDI_FORMAT;
		::SendMessage(head, HDM_GETITEM, i, reinterpret_cast<LPARAM>(&item));
		item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
		if(i == column)
			item.fmt |= ascending ? HDF_SORTUP : HDF_SORTDOWN;
		::SendMessage(head, HDM_SETITEM, i, reinterpret_cast<LPARAM>(&item));
	}
}

/////////////////////////////////////////////////////////////////////////////
// Tree view

BOOL CTreeCtrl::SetItem(HTREEITEM handle, UINT mask, LPCTSTR text, int image, int selectedImage, UINT state, UINT stateMask, LPARAM param)
{
	TVITEM item{};
	item.hItem = handle;
	item.mask = mask;
	item.pszText = const_cast<LPTSTR>(text);
	item.iImage = image;
	item.iSelectedImage = selectedImage;
	item.state = state;
	item.stateMask = stateMask;
	item.lParam = param;
	return SetItem(&item);
}

BOOL CTreeCtrl::GetItemImage(HTREEITEM handle, int &image, int &selectedImage) const
{
	TVITEM item{};
	item.hItem = handle;
	item.mask = TVIF_IMAGE | TVIF_SELECTEDIMAGE;
	const BOOL result = GetItem(&item);
	image = item.iImage;
	selectedImage = item.iSelectedImage;
	return result;
}

CString CTreeCtrl::GetItemText(HTREEITEM handle) const
{
	CString text;
	int length = 128, got;
	do
	{
		length *= 2;
		TVITEM item{};
		item.hItem = handle;
		item.mask = TVIF_TEXT;
		item.pszText = text.GetBufferSetLength(length);
		item.pszText[0] = 0;
		item.cchTextMax = length;
		GetItem(&item);
		got = lstrlen(item.pszText);
	} while(got >= length - 1);
	text.ReleaseBuffer();
	return text;
}

DWORD_PTR CTreeCtrl::GetItemData(HTREEITEM handle) const
{
	TVITEM item{};
	item.hItem = handle;
	item.mask = TVIF_PARAM;
	GetItem(&item);
	return static_cast<DWORD_PTR>(item.lParam);
}

BOOL CTreeCtrl::ItemHasChildren(HTREEITEM handle) const
{
	TVITEM item{};
	item.hItem = handle;
	item.mask = TVIF_CHILDREN;
	GetItem(&item);
	return item.cChildren != 0;
}

HTREEITEM CTreeCtrl::InsertItem(UINT mask, LPCTSTR text, int image, int selectedImage, UINT state, UINT stateMask, LPARAM param, HTREEITEM parent, HTREEITEM after)
{
	TVINSERTSTRUCT insert{};
	insert.hParent = parent;
	insert.hInsertAfter = after;
	insert.item.mask = mask;
	insert.item.pszText = const_cast<LPTSTR>(text);
	insert.item.iImage = image;
	insert.item.iSelectedImage = selectedImage;
	insert.item.state = state;
	insert.item.stateMask = stateMask;
	insert.item.lParam = param;
	return InsertItem(&insert);
}

HTREEITEM CTreeCtrl::HitTest(CPoint point, UINT *flags) const
{
	TVHITTESTINFO info{};
	info.pt = point;
	const HTREEITEM item = HitTest(&info);
	if(flags != nullptr)
		*flags = info.flags;
	return item;
}

/////////////////////////////////////////////////////////////////////////////
// Resource data describing how the controls follow the size of the dialog

namespace
{

class LayoutReader : public CMFCDynamicLayoutData
{
public:
	std::vector<ShellDialogLayout::Item> Items(const CWnd &dialog) const
	{
		std::vector<ShellDialogLayout::Item> items;
		HWND child = ::GetWindow(dialog.m_hWnd, GW_CHILD);
		for(POSITION pos = m_listCtrls.GetHeadPosition(); pos != nullptr && child != nullptr; child = ::GetWindow(child, GW_HWNDNEXT))
		{
			const Item &source = m_listCtrls.GetNext(pos);
			if(source.m_moveSettings.IsNone() && source.m_sizeSettings.IsNone())
				continue;
			CRect rect;
			::GetWindowRect(child, rect);
			dialog.ScreenToClient(rect);
			items.push_back({child, rect, source.m_moveSettings, source.m_sizeSettings});
		}
		return items;
	}
};

}  // namespace

CWnd::CWnd() = default;

static CSize DialogUnits(HWND dialog)
{
	CRect rect(0, 0, 400, 800);
	return ::MapDialogRect(dialog, rect) ? rect.Size() : CSize(0, 0);
}

BOOL CWnd::EnableDynamicLayout(BOOL enable)
{
	m_layout.reset();
	if(enable)
		m_layout = std::make_shared<ShellDialogLayout>();
	return TRUE;
}

BOOL CWnd::LoadDynamicLayoutResource(LPCTSTR templateName)
{
	HINSTANCE instance = AfxGetResourceHandle();
	HRSRC resource = ::FindResource(instance, templateName, RT_DIALOG_LAYOUT);
	LayoutReader reader;
	if(resource == nullptr || !reader.ReadResource(::LockResource(::LoadResource(instance, resource)), ::SizeofResource(instance, resource)))
		return FALSE;
	std::vector<ShellDialogLayout::Item> items = reader.Items(*this);
	if(items.empty())
		return FALSE;
	CRect client;
	GetClientRect(client);
	if(!(GetStyle() & WS_CHILD))
	{
		// Окно, элементы которого следуют за размером, само должно растягиваться
		ModifyStyle(DS_MODALFRAME, WS_POPUP | WS_THICKFRAME);
		CRect window = client;
		::AdjustWindowRectEx(window, GetStyle(), ::GetMenu(m_hWnd) != nullptr, GetExStyle());
		SetWindowPos(nullptr, 0, 0, window.Width(), window.Height(), SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
	}
	EnableDynamicLayout();
	m_layout->client = client.Size();
	m_layout->units = DialogUnits(m_hWnd);
	m_layout->items = std::move(items);
	return TRUE;
}

void CWnd::ResizeDynamicLayout()
{
	if(m_layout == nullptr || m_layout->items.empty() || IsIconic())
		return;
	const CSize units = DialogUnits(m_hWnd), before = m_layout->units;
	if(units != before && units.cx > 0 && units.cy > 0 && before.cx > 0 && before.cy > 0)
	{
		const auto x = [&](LONG value) { return ::MulDiv(value, units.cx, before.cx); };
		const auto y = [&](LONG value) { return ::MulDiv(value, units.cy, before.cy); };
		m_layout->client = CSize(x(m_layout->client.cx), y(m_layout->client.cy));
		for(auto &item : m_layout->items)
			item.rect.SetRect(x(item.rect.left), y(item.rect.top), x(item.rect.right), y(item.rect.bottom));
		m_layout->units = units;
	}
	CRect client;
	GetClientRect(client);
	// Меньше исходного размера элементы не сжимаются
	const int dx = std::max(client.Width() - static_cast<int>(m_layout->client.cx), 0), dy = std::max(client.Height() - static_cast<int>(m_layout->client.cy), 0);
	HDWP defer = ::BeginDeferWindowPos(static_cast<int>(m_layout->items.size()));
	for(const auto &item : m_layout->items)
	{
		if(::IsWindow(item.wnd) && defer != nullptr)
			defer = ::DeferWindowPos(defer, item.wnd, nullptr, item.rect.left + dx * item.move.m_nXRatio / 100, item.rect.top + dy * item.move.m_nYRatio / 100,
				item.rect.Width() + dx * item.size.m_nXRatio / 100, item.rect.Height() + dy * item.size.m_nYRatio / 100, SWP_NOZORDER | SWP_NOREPOSITION | SWP_NOACTIVATE | SWP_NOCOPYBITS);
	}
	if(defer != nullptr)
		::EndDeferWindowPos(defer);
}

BOOL CMFCDynamicLayoutData::ReadResource(LPVOID resource, UINT size)
{
	// Слово с номером версии (0), затем по четыре слова на каждый элемент: доли сдвига и растяжения в процентах
	const auto *data = static_cast<const WORD *>(resource);
	if(data == nullptr || size < sizeof(WORD) || data[0] != 0)
		return FALSE;
	const size_t count = (size / sizeof(WORD) - 1) / 4;
	for(size_t i = 0; i < count; i++)
	{
		const WORD *values = data + 1 + i * 4;
		Item item;
		item.m_moveSettings.m_nXRatio = values[0];
		item.m_moveSettings.m_nYRatio = values[1];
		item.m_sizeSettings.m_nXRatio = values[2];
		item.m_sizeSettings.m_nYRatio = values[3];
		m_listCtrls.AddTail(item);
	}
	return TRUE;
}
