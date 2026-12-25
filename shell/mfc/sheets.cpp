/*
 * sheets.cpp
 * ----------
 * Purpose: Tabbed dialogs and system dialogs (files, fonts, messages) of the MFC replacement.
 * Notes  : The tabbed dialog is our own window with a tab control and three buttons. Its proportions follow
 *          the ones Windows uses for property sheets, so existing pages keep their size and place.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"
#include <uxtheme.h>

namespace
{

constexpr int TabControlID = 0x3020;
constexpr int ApplyID = 0x3021;
constexpr int ListID = 0x3022;

// Шаблон диалога, который можно менять перед созданием окна
#pragma pack(push, 1)
struct TemplateEx
{
	WORD version, signature;
	DWORD help, exStyle, style;
	WORD items;
	short x, y, cx, cy;
};
#pragma pack(pop)

std::vector<BYTE> LoadPageTemplate(LPCTSTR name)
{
	HINSTANCE instance = AfxGetResourceHandle();
	HRSRC resource = ::FindResource(instance, name, RT_DIALOG);
	if(resource == nullptr)
		return {};
	const BYTE *data = static_cast<const BYTE *>(::LockResource(::LoadResource(instance, resource)));
	return std::vector<BYTE>(data, data + ::SizeofResource(instance, resource));
}

// Страница — обычный диалог из ресурсов, но без рамки и заголовка
CSize PreparePage(std::vector<BYTE> &data, CString *caption)
{
	if(data.size() < sizeof(TemplateEx))
		return {};
	constexpr DWORD remove = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_VISIBLE | WS_DISABLED | DS_MODALFRAME | DS_CENTER | DS_ABSALIGN;
	constexpr DWORD add = WS_CHILD | WS_TABSTOP | DS_CONTROL | DS_3DLOOK;
	auto *extended = reinterpret_cast<TemplateEx *>(data.data());
	auto *simple = reinterpret_cast<DLGTEMPLATE *>(data.data());
	const bool isExtended = extended->version == 1 && extended->signature == 0xFFFF;
	size_t pos;
	CSize size;
	if(isExtended)
	{
		extended->style = (extended->style & ~remove) | add;
		extended->exStyle |= WS_EX_CONTROLPARENT;
		size = CSize(extended->cx, extended->cy);
		pos = sizeof(TemplateEx);
	} else
	{
		simple->style = (simple->style & ~remove) | add;
		simple->dwExtendedStyle |= WS_EX_CONTROLPARENT;
		size = CSize(simple->cx, simple->cy);
		pos = sizeof(DLGTEMPLATE);
	}
	if(caption != nullptr)
	{
		const auto skip = [&](size_t at)
		{
			const auto *text = reinterpret_cast<const WORD *>(data.data() + at);
			if(*text == 0xFFFF)
				return at + 2 * sizeof(WORD);
			while(*text != 0)
				text++;
			return static_cast<size_t>(reinterpret_cast<const BYTE *>(text + 1) - data.data());
		};
		pos = skip(skip(pos));  // меню и класс
		caption->Empty();
		for(const auto *text = reinterpret_cast<const WORD *>(data.data() + pos); *text != 0; text++)
			*caption += static_cast<TCHAR>(*text);
	}
	return size;
}

class TemplateWriter
{
public:
	template <class T>
	void Put(T value)
	{
		const auto *bytes = reinterpret_cast<const BYTE *>(&value);
		m_data.insert(m_data.end(), bytes, bytes + sizeof(value));
	}
	void Text(const wchar_t *text)
	{
		do
			Put(static_cast<WORD>(*text));
		while(*text++);
	}
	void Item(DWORD style, int id, const wchar_t *className, const wchar_t *text)
	{
		while(m_data.size() % 4)
			m_data.push_back(0);
		Put(DWORD{0});
		Put(DWORD{0});
		Put(style | WS_CHILD);
		for(int i = 0; i < 4; i++)
			Put(short{0});
		Put(static_cast<DWORD>(id));
		Text(className);
		Text(text);
		Put(WORD{0});
	}
	const DLGTEMPLATE *Get() const { return reinterpret_cast<const DLGTEMPLATE *>(m_data.data()); }

private:
	std::vector<BYTE> m_data;
};

INT_PTR CALLBACK SheetProc(HWND wnd, UINT message, WPARAM, LPARAM)
{
	if(message != WM_INITDIALOG)
		return FALSE;
	auto *sheet = dynamic_cast<CPropertySheet *>(CWnd::FromHandlePermanent(wnd));
	return sheet ? sheet->OnInitDialog() : TRUE;
}

INT_PTR CALLBACK PageProc(HWND wnd, UINT message, WPARAM, LPARAM)
{
	if(message != WM_INITDIALOG)
		return FALSE;
	auto *page = dynamic_cast<CDialog *>(CWnd::FromHandlePermanent(wnd));
	return page ? page->OnInitDialog() : TRUE;
}

}  // namespace

/////////////////////////////////////////////////////////////////////////////
// CPropertyPage

IMPLEMENT_DYNAMIC(CPropertyPage, CDialog)

BEGIN_MESSAGE_MAP(CPropertyPage, CDialog)
END_MESSAGE_MAP()

CPropertyPage::CPropertyPage() { m_psp.dwSize = sizeof(m_psp); }

CPropertyPage::CPropertyPage(UINT templateID, UINT captionID, DWORD) : CDialog(templateID)
{
	m_psp.dwSize = sizeof(m_psp);
	m_psp.pszTemplate = MAKEINTRESOURCE(templateID);
	if(captionID != 0)
		m_strCaption.LoadString(captionID);
}

CPropertyPage::~CPropertyPage()
{
	// Страницы могут исчезнуть раньше самого окна настроек
	if(m_sheet != nullptr)
		std::replace(m_sheet->m_pages.begin(), m_sheet->m_pages.end(), this, static_cast<CPropertyPage *>(nullptr));
}

CPropertySheet *CPropertyPage::GetParentSheet() const { return m_sheet; }

void CPropertyPage::SetModified(BOOL changed)
{
	if(m_hWnd == nullptr || m_creating)  // пока страница заполняет поля, это ещё не правки
		return;
	m_modified = changed != FALSE;
	if(m_sheet != nullptr)
		m_sheet->PageModified();
}

BOOL CPropertyPage::OnSetActive()
{
	// Первый раз поля уже заполнил OnInitDialog
	if(m_shown)
		UpdateData(FALSE);
	m_shown = true;
	return TRUE;
}

// Клавиши диалога (Tab, Enter, Esc) обрабатывает всё окно со вкладками, а не отдельная страница
BOOL CPropertyPage::PreTranslateMessage(MSG *msg) { return CWnd::PreTranslateMessage(msg); }

void CPropertyPage::EndDialog(int result)
{
	if(m_sheet != nullptr)
		m_sheet->EndDialog(result);
}

/////////////////////////////////////////////////////////////////////////////
// CPropertySheet

IMPLEMENT_DYNAMIC(CPropertySheet, CWnd)

BEGIN_MESSAGE_MAP(CPropertySheet, CWnd)
	ON_WM_CLOSE()
	ON_MESSAGE(WM_INITDIALOG, &CPropertySheet::HandleInitDialog)
	ON_MESSAGE(WM_KICKIDLE, &CPropertySheet::OnKickIdle)
	ON_MESSAGE(WM_DPICHANGED, &CPropertySheet::HandleDpiChanged)
END_MESSAGE_MAP()

CPropertySheet::CPropertySheet() : CPropertySheet(_T("")) {}

CPropertySheet::CPropertySheet(LPCTSTR caption, CWnd *parent, UINT selectPage) : m_caption(caption), m_parent(parent), m_first(static_cast<int>(selectPage))
{
	m_psh.dwSize = sizeof(m_psh);
}

CPropertySheet::CPropertySheet(UINT captionID, CWnd *parent, UINT selectPage) : CPropertySheet(_T(""), parent, selectPage)
{
	m_caption.LoadString(captionID);
}

CPropertySheet::~CPropertySheet()
{
	if(m_hWnd != nullptr)
		DestroyWindow();
	for(CPropertyPage *page : m_pages)
	{
		if(page != nullptr)
			page->m_sheet = nullptr;
	}
}

void CPropertySheet::AddPage(CPropertyPage *page)
{
	page->m_sheet = this;
	m_pages.push_back(page);
}

CPropertyPage *CPropertySheet::GetActivePage() const
{
	const int index = (m_active >= 0) ? m_active : m_first;
	return (index >= 0 && index < GetPageCount()) ? m_pages[index] : nullptr;
}

int CPropertySheet::GetPageIndex(CPropertyPage *page) const
{
	const auto found = std::find(m_pages.begin(), m_pages.end(), page);
	return found != m_pages.end() ? static_cast<int>(found - m_pages.begin()) : -1;
}

BOOL CPropertySheet::SetActivePage(int index)
{
	if(m_hWnd != nullptr)
		return ShowPage(index) ? TRUE : FALSE;
	m_first = index;
	return TRUE;
}

BOOL CPropertySheet::SetActivePage(CPropertyPage *page) { return SetActivePage(GetPageIndex(page)); }

INT_PTR CPropertySheet::DoModal()
{
	TemplateWriter writer;
	writer.Put(WORD{1});
	writer.Put(WORD{0xFFFF});
	writer.Put(DWORD{0});
	writer.Put(static_cast<DWORD>(WS_EX_CONTROLPARENT));
	writer.Put(static_cast<DWORD>(WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPSIBLINGS | DS_MODALFRAME | DS_SHELLFONT | DS_3DLOOK));
	writer.Put(static_cast<WORD>(Listed() ? 6 : 5));
	for(short value : {0, 0, 100, 100})
		writer.Put(value);
	writer.Put(WORD{0});  // без меню
	writer.Put(WORD{0});  // обычный класс диалога
	writer.Text(CT2W(m_caption));
	writer.Put(WORD{8});
	writer.Put(WORD{0});
	writer.Put(BYTE{0});
	writer.Put(BYTE{1});
	writer.Text(L"MS Shell Dlg");
	writer.Item(WS_VISIBLE | WS_GROUP | WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, L"Button", L"OK");
	writer.Item(WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, L"Button", L"Cancel");
	writer.Item(WS_VISIBLE | WS_TABSTOP | WS_DISABLED | BS_PUSHBUTTON, ApplyID, L"Button", L"&Apply");
	writer.Item(WS_GROUP | WS_TABSTOP | BS_PUSHBUTTON, IDHELP, L"Button", L"Help");
	if(Listed())
		writer.Item(WS_VISIBLE | WS_CLIPSIBLINGS | WS_GROUP | WS_TABSTOP | WS_BORDER | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, ListID, L"ListBox", L"");
	writer.Item((Listed() ? 0 : WS_VISIBLE) | WS_CLIPSIBLINGS | WS_GROUP | WS_TABSTOP | TCS_MULTILINE | TCS_HOTTRACK, TabControlID, WC_TABCONTROLW, L"");

	HWND disabledTop = nullptr;
	const HWND parent = shell::SafeOwner(m_parent->GetSafeHwnd(), &disabledTop);
	bool parentDisabled = false;
	if(parent != nullptr && ::IsWindowEnabled(parent))
	{
		::EnableWindow(parent, FALSE);
		parentDisabled = true;
	}
	if(const HWND capture = ::GetCapture(); capture != nullptr)
		::SendMessage(capture, WM_CANCELMODE, 0, 0);

	m_active = -1;
	m_nModalResult = -1;
	m_nFlags |= WF_CONTINUEMODAL;
	shell::HookCreate(this);
	const HWND created = ::CreateDialogIndirect(AfxGetInstanceHandle(), writer.Get(), parent, SheetProc);
	if(!shell::UnhookCreate())
		PostNcDestroy();
	if(created != nullptr)
	{
		if(m_nFlags & WF_CONTINUEMODAL)
			RunModalLoop(0x04 /* показать окно при первом простое */);
		if(m_hWnd != nullptr)
			SetWindowPos(nullptr, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER);
	}

	if(parentDisabled)
		::EnableWindow(parent, TRUE);
	if(parent != nullptr && ::GetActiveWindow() == m_hWnd)
		::SetActiveWindow(parent);
	const INT_PTR result = m_nModalResult;
	DestroyWindow();
	if(disabledTop != nullptr)
		::EnableWindow(disabledTop, TRUE);
	return result;
}

LRESULT CPropertySheet::HandleInitDialog(WPARAM, LPARAM)
{
	CreateControls();
	return Default();  // внутри — процедура диалога, она вызывает OnInitDialog
}

LRESULT CPropertySheet::HandleDpiChanged(WPARAM, LPARAM)
{
	const LRESULT result = Default();
	ArrangeControls();
	for(const CPropertyPage *page : m_pages)
	{
		if(page->m_hWnd != nullptr)
			::SetWindowPos(page->m_hWnd, nullptr, m_pageRect.left, m_pageRect.top, m_pageRect.Width(), m_pageRect.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
	}
	return result;
}

void CPropertySheet::CreateControls()
{
	m_ok.SubclassDlgItem(IDOK, this);
	m_cancel.SubclassDlgItem(IDCANCEL, this);
	m_apply.SubclassDlgItem(ApplyID, this);
	m_tabs.SubclassDlgItem(TabControlID, this);
	if(Listed())
		m_list.SubclassDlgItem(ListID, this);

	// Все страницы одного размера: по самой большой
	m_pageSize = CSize(0, 0);
	for(int i = 0; i < GetPageCount(); i++)
	{
		CPropertyPage &page = *m_pages[i];
		page.m_shown = page.m_modified = false;
		std::vector<BYTE> data = LoadPageTemplate(page.m_lpszTemplateName);
		CString caption;
		const CSize size = PreparePage(data, &caption);
		m_pageSize.cx = std::max(m_pageSize.cx, size.cx);
		m_pageSize.cy = std::max(m_pageSize.cy, size.cy);
		if(!page.m_strCaption.IsEmpty())
			caption = page.m_strCaption;
		m_tabs.InsertItem(i, caption);
		if(Listed())
			m_list.AddString(caption);
	}
	ArrangeControls();
}

void CPropertySheet::ArrangeControls()
{
	CRect content(CPoint(0, 0), m_pageSize), margin(0, 0, 4, 4), button(0, 0, 50, 14);
	::MapDialogRect(m_hWnd, content);
	::MapDialogRect(m_hWnd, margin);
	::MapDialogRect(m_hWnd, button);
	CRect base(0, 0, 4, 8);
	::MapDialogRect(m_hWnd, base);
	const int gap = base.bottom / 2;
	const int buttonsWidth = 3 * button.Width() + 2 * margin.right;

	if(Listed())
	{
		int listWidth = 20 * base.right;
		{
			CClientDC dc(&m_list);
			CFont *old = dc.SelectObject(m_list.GetFont());
			for(int i = 0; i < m_list.GetCount(); i++)
			{
				CString text;
				m_list.GetText(i, text);
				listWidth = std::max(listWidth, static_cast<int>(dc.GetTextExtent(text).cx + 7 * base.right));
			}
			dc.SelectObject(old);
		}
		const int side = base.right * 3 / 2;
		m_list.SetItemHeight(0, base.bottom * 7 / 4);
		// Верх и низ списка — по рамкам на странице
		m_list.SetWindowPos(nullptr, side, side + base.bottom / 2, listWidth, content.Height() - base.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
		m_pageRect = CRect(CPoint(side + listWidth, side - base.bottom / 2), content.Size());
		const int buttonTop = side + content.Height(), right = m_pageRect.left + content.Width() - base.right * 9 / 4, step = button.Width() + side;
		int left = right - button.Width();
		for(CButton *item : {&m_apply, &m_cancel, &m_ok})
		{
			item->SetWindowPos(nullptr, left, buttonTop, button.Width(), button.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
			left -= step;
		}
		CRect window(0, 0, right + side, buttonTop + button.Height() + side);
		::AdjustWindowRectEx(window, GetStyle(), FALSE, GetExStyle());
		SetWindowPos(nullptr, 0, 0, window.Width(), window.Height(), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
		return;
	}

	// Высота ярлыков зависит от ширины: они могут лечь в несколько рядов
	CRect tabs = content;
	m_tabs.AdjustRect(TRUE, tabs);
	const int width = std::max(static_cast<int>(tabs.Width()), buttonsWidth), probe = content.Height() * 2 + 200;
	m_tabs.SetWindowPos(nullptr, 0, 0, width, probe, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	CRect inner(0, 0, width, probe);
	m_tabs.AdjustRect(FALSE, inner);
	const int height = inner.top + content.Height() + (probe - inner.bottom);
	m_tabs.SetWindowPos(nullptr, margin.right, margin.bottom, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
	m_pageRect = CRect(CPoint(margin.right + inner.left, margin.bottom + inner.top), CSize(inner.Width(), content.Height()));

	const int buttonTop = margin.bottom + height + gap, right = margin.right + width, step = button.Width() + margin.right;
	int left = right - button.Width();
	for(CButton *item : {&m_apply, &m_cancel, &m_ok})
	{
		item->SetWindowPos(nullptr, left, buttonTop, button.Width(), button.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
		left -= step;
	}
	::SetWindowPos(::GetDlgItem(m_hWnd, IDHELP), nullptr, right + margin.right, buttonTop, button.Width(), button.Height(), SWP_NOZORDER | SWP_NOACTIVATE);

	CRect window(0, 0, right + margin.right, buttonTop + button.Height() + margin.bottom);
	::AdjustWindowRectEx(window, GetStyle(), FALSE, GetExStyle());
	SetWindowPos(nullptr, 0, 0, window.Width(), window.Height(), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

BOOL CPropertySheet::OnInitDialog()
{
	int first = std::clamp(m_first, 0, std::max(GetPageCount() - 1, 0));
	ShowPage(first);
	CenterWindow();
	return FALSE;  // фокус уже у первого поля страницы
}

bool CPropertySheet::CreatePage(CPropertyPage &page)
{
	if(page.m_hWnd != nullptr)
		return true;
	std::vector<BYTE> data = LoadPageTemplate(page.m_lpszTemplateName);
	if(data.empty())
		return false;
	PreparePage(data, nullptr);
	page.m_shown = page.m_modified = false;
	page.m_creating = true;
	shell::HookCreate(&page);
	const HWND created = ::CreateDialogIndirect(AfxGetInstanceHandle(), reinterpret_cast<const DLGTEMPLATE *>(data.data()), m_hWnd, PageProc);
	if(!shell::UnhookCreate())
		ShellWndAccess::NcDestroy(&page);
	page.m_creating = false;
	if(created == nullptr)
		return false;
	if(!Listed())
		::EnableThemeDialogTexture(created, ETDT_ENABLETAB);
	::SetWindowPos(created, nullptr, m_pageRect.left, m_pageRect.top, m_pageRect.Width(), m_pageRect.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
	return true;
}

bool CPropertySheet::ShowPage(int index)
{
	if(index < 0 || index >= GetPageCount())
		return false;
	if(index == m_active)
		return true;
	CPropertyPage *old = (m_active >= 0) ? m_pages[m_active] : nullptr;
	if(old != nullptr && old->m_hWnd != nullptr && !old->OnKillActive())
	{
		m_tabs.SetCurSel(m_active);
		return false;
	}
	CPropertyPage &page = *m_pages[index];
	if(!CreatePage(page))
	{
		m_tabs.SetCurSel(m_active);
		return false;
	}
	if(!page.OnSetActive())
	{
		// Страница отказалась показываться
		if(old != nullptr)
			old->OnSetActive();
		m_tabs.SetCurSel(m_active);
		return false;
	}
	const HWND focus = ::GetFocus();
	m_active = index;
	if(Listed() && m_list.GetCurSel() != index)
		m_list.SetCurSel(index);
	if(m_tabs.GetCurSel() != index)
		m_tabs.SetCurSel(index);
	page.SetWindowPos(&CWnd::wndTop, m_pageRect.left, m_pageRect.top, m_pageRect.Width(), m_pageRect.Height(), SWP_SHOWWINDOW | SWP_NOACTIVATE);
	if(old != nullptr && old->m_hWnd != nullptr)
		old->SetWindowPos(&CWnd::wndBottom, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	if(focus == nullptr || (focus != m_tabs.m_hWnd && focus != m_list.m_hWnd))
	{
		if(const HWND field = ::GetNextDlgTabItem(page.m_hWnd, nullptr, FALSE); field != nullptr)
		{
			::SetFocus(field);
			if(::SendMessage(field, WM_GETDLGCODE, 0, 0) & DLGC_HASSETSEL)
				::SendMessage(field, EM_SETSEL, 0, -1);
		} else
		{
			m_ok.SetFocus();
		}
	}
	return true;
}

BOOL CPropertySheet::PreTranslateMessage(MSG *msg)
{
	if(CWnd::PreTranslateMessage(msg))
		return TRUE;
	if(msg->message == WM_KEYDOWN && ::GetKeyState(VK_CONTROL) < 0 && GetPageCount() > 0)
	{
		int step = 0;
		if(msg->wParam == VK_TAB)
			step = (::GetKeyState(VK_SHIFT) < 0) ? -1 : 1;
		else if(msg->wParam == VK_PRIOR)
			step = -1;
		else if(msg->wParam == VK_NEXT)
			step = 1;
		if(step != 0)
		{
			ShowPage((m_active + step + GetPageCount()) % GetPageCount());
			return TRUE;
		}
	}
	return PreTranslateInput(msg);
}

BOOL CPropertySheet::OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo)
{
	if(CWnd::OnCmdMsg(nID, nCode, pExtra, pHandlerInfo))
		return TRUE;
	if((nCode != CN_COMMAND && nCode != static_cast<int>(CN_UPDATE_COMMAND_UI)) || !(nID & 0x8000) || nID >= 0xF000)
		return FALSE;
	if(CWnd *owner = GetParent(); owner != nullptr && owner->OnCmdMsg(nID, nCode, pExtra, pHandlerInfo))
		return TRUE;
	CWinThread *thread = AfxGetThread();
	return thread != nullptr && thread->OnCmdMsg(nID, nCode, pExtra, pHandlerInfo);
}

BOOL CPropertySheet::OnCommand(WPARAM wParam, LPARAM lParam)
{
	if(CWnd::OnCommand(wParam, lParam))
		return TRUE;
	if(LOWORD(wParam) == ListID && HIWORD(wParam) == LBN_SELCHANGE)
	{
		// Страница может не отпустить: тогда список возвращается к ней
		if(!ShowPage(m_list.GetCurSel()))
			m_list.SetCurSel(m_active);
		return TRUE;
	}
	if(HIWORD(wParam) != BN_CLICKED)
		return FALSE;
	switch(LOWORD(wParam))
	{
	case IDOK:
	case IDCANCEL:
	case ApplyID:
		PressButton(LOWORD(wParam));
		return TRUE;
	}
	return FALSE;
}

BOOL CPropertySheet::PressButton(int button)
{
	switch(button)
	{
	case IDOK:
		if(m_ok.IsWindowEnabled() && Apply())
			EndModalLoop(IDOK);
		return TRUE;
	case ApplyID:
		if(Apply() && GetActivePage() != nullptr)
			GetActivePage()->OnSetActive();
		return TRUE;
	case IDCANCEL:
		Cancel();
		return TRUE;
	}
	return FALSE;
}

BOOL CPropertySheet::OnNotify(WPARAM wParam, LPARAM lParam, LRESULT *result)
{
	if(CWnd::OnNotify(wParam, lParam, result))
		return TRUE;
	const auto &header = *reinterpret_cast<const NMHDR *>(lParam);
	if(header.hwndFrom != m_tabs.m_hWnd || header.code != TCN_SELCHANGE)
		return FALSE;
	ShowPage(m_tabs.GetCurSel());
	*result = 0;
	return TRUE;
}

void CPropertySheet::PageModified()
{
	const bool modified = std::any_of(m_pages.begin(), m_pages.end(), [](const CPropertyPage *page) { return page->m_modified; });
	if(!modified && ::GetFocus() == m_apply.m_hWnd)
		m_ok.SetFocus();
	m_apply.EnableWindow(modified);
}

bool CPropertySheet::Apply()
{
	CPropertyPage *active = GetActivePage();
	if(active != nullptr && active->m_hWnd != nullptr && !active->OnKillActive())
		return false;
	for(int i = 0; i < GetPageCount(); i++)
	{
		// Страницы, которые не открывали, ничего не меняли
		if(m_pages[i]->m_hWnd == nullptr || m_pages[i]->OnApply())
			continue;
		ShowPage(i);
		return false;
	}
	for(CPropertyPage *page : m_pages)
		page->m_modified = false;
	PageModified();
	return true;
}

void CPropertySheet::Cancel()
{
	for(CPropertyPage *page : m_pages)
	{
		if(page->m_hWnd != nullptr && !page->OnQueryCancel())
			return;
	}
	Reset();
	EndModalLoop(IDCANCEL);
}

void CPropertySheet::Reset()
{
	for(CPropertyPage *page : m_pages)
	{
		if(page->m_hWnd != nullptr)
			page->OnReset();
	}
}

void CPropertySheet::EndDialog(int result)
{
	Reset();
	EndModalLoop(result);
}

void CPropertySheet::OnClose() { Cancel(); }

LRESULT CPropertySheet::OnKickIdle(WPARAM wParam, LPARAM lParam)
{
	CPropertyPage *page = GetActivePage();
	return (page != nullptr && page->m_hWnd != nullptr) ? page->SendMessage(WM_KICKIDLE, wParam, lParam) : 0;
}

/////////////////////////////////////////////////////////////////////////////
// CFileDialog

IMPLEMENT_DYNAMIC(CFileDialog, CDialog)

namespace
{

CString FileSystemPath(IShellItem *item)
{
	LPWSTR path = nullptr;
	if(item == nullptr || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
		return {};
	CString result(path);
	::CoTaskMemFree(path);
	return result;
}

CComPtr<IShellItem> ItemFromPath(const CString &path)
{
	CComPtr<IShellItem> item;
	::SHCreateItemFromParsingName(CT2W(path), nullptr, IID_PPV_ARGS(&item));
	return item;
}

}  // namespace

class ShellFileDialogEvents final : public IFileDialogEvents
{
public:
	explicit ShellFileDialogEvents(CFileDialog &dialog) : m_dialog(dialog) {}

	STDMETHODIMP QueryInterface(REFIID id, void **object) override
	{
		if(id != IID_IUnknown && id != __uuidof(IFileDialogEvents))
		{
			*object = nullptr;
			return E_NOINTERFACE;
		}
		*object = static_cast<IFileDialogEvents *>(this);
		return S_OK;
	}
	// Объект живёт на стеке дольше самого диалога
	STDMETHODIMP_(ULONG) AddRef() override { return 2; }
	STDMETHODIMP_(ULONG) Release() override { return 1; }

	STDMETHODIMP OnFileOk(IFileDialog *) override { return S_OK; }
	STDMETHODIMP OnFolderChanging(IFileDialog *, IShellItem *) override { return S_OK; }
	STDMETHODIMP OnFolderChange(IFileDialog *) override { return S_OK; }
	STDMETHODIMP OnShareViolation(IFileDialog *, IShellItem *, FDE_SHAREVIOLATION_RESPONSE *) override { return S_OK; }
	STDMETHODIMP OnTypeChange(IFileDialog *) override { return S_OK; }
	STDMETHODIMP OnOverwrite(IFileDialog *, IShellItem *, FDE_OVERWRITE_RESPONSE *) override { return S_OK; }
	STDMETHODIMP OnSelectionChange(IFileDialog *dialog) override
	{
		CComPtr<IShellItem> item;
		m_dialog.m_results.clear();
		if(SUCCEEDED(dialog->GetCurrentSelection(&item)))
		{
			if(const CString path = FileSystemPath(item); !path.IsEmpty())
				m_dialog.m_results.push_back(path);
		}
		m_dialog.OnFileNameChange();
		return S_OK;
	}

private:
	CFileDialog &m_dialog;
};

CFileDialog::CFileDialog(BOOL openFile, LPCTSTR defaultExt, LPCTSTR fileName, DWORD flags, LPCTSTR filter, CWnd *parent, DWORD, BOOL vistaStyle)
	: CCommonDialog(parent), m_bOpenFileDialog(openFile), m_bVistaStyle(vistaStyle), m_defaultExt(defaultExt), m_filter(filter), m_fileName(MAX_PATH)
{
	m_ofn.lStructSize = sizeof(m_ofn);
	m_ofn.Flags = flags | OFN_EXPLORER;
	if(fileName != nullptr)
		_tcsncpy_s(m_fileName.data(), m_fileName.size(), fileName, _TRUNCATE);
	m_ofn.lpstrFile = m_fileName.data();
	m_ofn.nMaxFile = static_cast<DWORD>(m_fileName.size());
	if(!m_defaultExt.IsEmpty())
		m_ofn.lpstrDefExt = m_defaultExt;
	// «Название|маски|Название|маски||»
	m_pairs.assign(m_filter.GetString(), m_filter.GetString() + m_filter.GetLength());
	std::replace(m_pairs.begin(), m_pairs.end(), _T('|'), _T('\0'));
	m_pairs.insert(m_pairs.end(), 2, _T('\0'));
	if(!m_filter.IsEmpty())
		m_ofn.lpstrFilter = m_pairs.data();
	if(m_bVistaStyle && FAILED(::CoCreateInstance(openFile ? CLSID_FileOpenDialog : CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_pIFileDialog))))
		m_bVistaStyle = FALSE;
}

CFileDialog::~CFileDialog()
{
	if(m_items != nullptr)
		m_items->Release();
	if(m_pIFileDialog != nullptr)
		m_pIFileDialog->Release();
}

INT_PTR CFileDialog::DoModal()
{
	m_results.clear();
	HWND disabledTop = nullptr;
	const HWND owner = shell::SafeOwner(m_pParentWnd->GetSafeHwnd(), &disabledTop);
	const HWND focus = ::GetFocus();
	const bool ok = m_bVistaStyle ? ShowShellDialog(shell::NativeWindow(owner)) : ShowCommonDialog(shell::NativeWindow(owner));
	if(disabledTop != nullptr)
		::EnableWindow(disabledTop, TRUE);
	if(::IsWindow(focus))
		::SetFocus(focus);
	return ok ? IDOK : IDCANCEL;
}

bool CFileDialog::ShowShellDialog(HWND owner)
{
	IFileDialog &dialog = *m_pIFileDialog;
	static constexpr struct { DWORD ofn; DWORD fos; } flags[] =
	{
		{OFN_ALLOWMULTISELECT, FOS_ALLOWMULTISELECT},
		{OFN_OVERWRITEPROMPT, FOS_OVERWRITEPROMPT},
		{OFN_FILEMUSTEXIST, FOS_FILEMUSTEXIST},
		{OFN_PATHMUSTEXIST, FOS_PATHMUSTEXIST},
		{OFN_NOCHANGEDIR, FOS_NOCHANGEDIR},
		{OFN_CREATEPROMPT, FOS_CREATEPROMPT},
		{OFN_DONTADDTORECENT, FOS_DONTADDTORECENT},
		{OFN_FORCESHOWHIDDEN, FOS_FORCESHOWHIDDEN},
		{OFN_NOREADONLYRETURN, FOS_NOREADONLYRETURN},
		{OFN_SHAREAWARE, FOS_SHAREAWARE},
		{OFN_NOVALIDATE, FOS_NOVALIDATE},
		{OFN_NODEREFERENCELINKS, FOS_NODEREFERENCELINKS},
	};
	DWORD options = 0;
	dialog.GetOptions(&options);
	for(const auto &flag : flags)
		options = (m_ofn.Flags & flag.ofn) ? (options | flag.fos) : (options & ~flag.fos);
	options |= FOS_FORCEFILESYSTEM;
	if(m_bPickFoldersMode)
		options |= FOS_PICKFOLDERS;
	dialog.SetOptions(options);

	std::vector<COMDLG_FILTERSPEC> types;
	if(!m_bPickFoldersMode && m_ofn.lpstrFilter != nullptr)
	{
		for(const TCHAR *text = m_ofn.lpstrFilter; *text != 0;)
		{
			const TCHAR *name = text;
			text += _tcslen(text) + 1;
			const TCHAR *mask = text;
			if(*mask != 0)
				text += _tcslen(text) + 1;
			types.push_back({name, mask});
		}
	}
	if(!types.empty())
	{
		dialog.SetFileTypes(static_cast<UINT>(types.size()), types.data());
		dialog.SetFileTypeIndex(std::max(m_ofn.nFilterIndex, DWORD{1}));
	}
	if(m_ofn.lpstrDefExt != nullptr)
		dialog.SetDefaultExtension(m_ofn.lpstrDefExt);
	if(m_ofn.lpstrTitle != nullptr && *m_ofn.lpstrTitle != 0)
		dialog.SetTitle(m_ofn.lpstrTitle);

	CString folder(m_ofn.lpstrInitialDir), name(m_ofn.lpstrFile);
	if(m_bPickFoldersMode)
	{
		if(!name.IsEmpty())
			folder = name;
		name.Empty();
	} else if(const int slash = std::max(name.ReverseFind(_T('\\')), name.ReverseFind(_T('/'))); slash >= 0)
	{
		folder = name.Left(slash + 1);
		name = name.Mid(slash + 1);
	}
	if(!folder.IsEmpty())
	{
		if(const CComPtr<IShellItem> item = ItemFromPath(folder); item != nullptr)
			dialog.SetFolder(item);
	}
	if(!name.IsEmpty())
		dialog.SetFileName(name);

	ShellFileDialogEvents events(*this);
	DWORD cookie = 0;
	const bool advised = SUCCEEDED(dialog.Advise(&events, &cookie));
	const HRESULT shown = dialog.Show(owner);
	if(advised)
		dialog.Unadvise(cookie);
	m_results.clear();
	if(FAILED(shown))
		return false;

	UINT type = 0;
	if(SUCCEEDED(dialog.GetFileTypeIndex(&type)))
		m_ofn.nFilterIndex = type;
	if(CComQIPtr<IFileOpenDialog> open(&dialog); open != nullptr && m_bOpenFileDialog)
	{
		if(m_items != nullptr)
			m_items->Release();
		m_items = nullptr;
		DWORD count = 0;
		if(SUCCEEDED(open->GetResults(&m_items)) && m_items != nullptr)
			m_items->GetCount(&count);
		for(DWORD i = 0; i < count; i++)
		{
			CComPtr<IShellItem> item;
			if(SUCCEEDED(m_items->GetItemAt(i, &item)))
			{
				if(const CString path = FileSystemPath(item); !path.IsEmpty())
					m_results.push_back(path);
			}
		}
	}
	if(m_results.empty())
	{
		CComPtr<IShellItem> item;
		if(SUCCEEDED(dialog.GetResult(&item)))
		{
			if(const CString path = FileSystemPath(item); !path.IsEmpty())
				m_results.push_back(path);
		}
	}
	if(m_results.empty())
		return false;
	if(static_cast<DWORD>(m_results.front().GetLength()) < m_ofn.nMaxFile)
		_tcscpy_s(m_ofn.lpstrFile, m_ofn.nMaxFile, m_results.front());
	return true;
}

UINT_PTR CALLBACK CFileDialog::CommonDialogHook(HWND wnd, UINT message, WPARAM, LPARAM lParam)
{
	if(message != WM_NOTIFY || reinterpret_cast<const NMHDR *>(lParam)->code != CDN_SELCHANGE)
		return 0;
	const auto &notify = *reinterpret_cast<const OFNOTIFY *>(lParam);
	auto &dialog = *reinterpret_cast<CFileDialog *>(notify.lpOFN->lCustData);
	std::vector<TCHAR> path(32768);
	dialog.m_results.clear();
	if(::SendMessage(::GetParent(wnd), CDM_GETFILEPATH, path.size(), reinterpret_cast<LPARAM>(path.data())) > 0)
		dialog.m_results.push_back(path.data());
	dialog.OnFileNameChange();
	return 0;
}

// Окно выбора файла прежнего образца (Wine)
bool CFileDialog::ShowCommonDialog(HWND owner)
{
	m_ofn.hwndOwner = owner;
	m_ofn.hInstance = AfxGetInstanceHandle();
	m_ofn.lCustData = reinterpret_cast<LPARAM>(this);
	m_ofn.lpfnHook = CommonDialogHook;
	m_ofn.Flags |= OFN_ENABLEHOOK;
	const BOOL ok = m_bOpenFileDialog ? ::GetOpenFileName(&m_ofn) : ::GetSaveFileName(&m_ofn);
	m_results.clear();
	if(!ok)
		return false;
	const TCHAR *text = m_ofn.lpstrFile;
	const CString first = text;
	if((m_ofn.Flags & OFN_ALLOWMULTISELECT) && m_ofn.nFileOffset > 0 && text[m_ofn.nFileOffset - 1] == 0)
	{
		// Папка, затем имена файлов в ней
		CString folder = first;
		if(folder.Right(1) != _T("\\") && folder.Right(1) != _T("/"))
#ifdef _WIN32
			folder += _T('\\');
#else
			folder += _T('/');
#endif
		for(text += first.GetLength() + 1; *text != 0; text += _tcslen(text) + 1)
			m_results.push_back(folder + text);
	} else
	{
		m_results.push_back(first);
	}
	return !m_results.empty();
}

CString CFileDialog::GetFileName() const
{
	const CString path = GetPathName();
	return path.Mid(std::max(path.ReverseFind(_T('\\')), path.ReverseFind(_T('/'))) + 1);
}

CString CFileDialog::GetFolderPath() const
{
	const CString path = GetPathName();
	return path.Left(std::max({path.ReverseFind(_T('\\')), path.ReverseFind(_T('/')), 0}));
}

CString CFileDialog::GetNextPathName(POSITION &pos) const
{
	const size_t index = reinterpret_cast<size_t>(pos) - 1;
	pos = (index + 1 < m_results.size()) ? reinterpret_cast<POSITION>(index + 2) : nullptr;
	return m_results[index];
}

/////////////////////////////////////////////////////////////////////////////
// CFontDialog

IMPLEMENT_DYNAMIC(CFontDialog, CDialog)

CFontDialog::CFontDialog(LPLOGFONT initial, DWORD flags, CDC *printer, CWnd *parent) : CCommonDialog(parent)
{
	m_cf.lStructSize = sizeof(m_cf);
	m_cf.Flags = flags;
	m_cf.lpLogFont = &m_lf;
	if(initial != nullptr)
	{
		m_lf = *initial;
		m_cf.lpLogFont = initial;
		m_cf.Flags |= CF_INITTOLOGFONTSTRUCT;
	}
	if(printer != nullptr)
	{
		m_cf.hDC = printer->m_hDC;
		m_cf.Flags |= CF_PRINTERFONTS;
	}
}

INT_PTR CFontDialog::DoModal()
{
	HWND disabledTop = nullptr;
	if(m_cf.hwndOwner == nullptr)
		m_cf.hwndOwner = shell::SafeOwner(m_pParentWnd->GetSafeHwnd(), &disabledTop);
	m_cf.hwndOwner = shell::NativeWindow(m_cf.hwndOwner);
	const BOOL ok = ::ChooseFont(&m_cf);
	if(ok)
		m_lf = *m_cf.lpLogFont;
	if(disabledTop != nullptr)
		::EnableWindow(disabledTop, TRUE);
	return ok ? IDOK : IDCANCEL;
}

/////////////////////////////////////////////////////////////////////////////
// CTaskDialog

CTaskDialog::CTaskDialog(const CString &content, const CString &mainInstruction, const CString &title, int commonButtons, int options, const CString &footer)
	: m_content(content), m_instruction(mainInstruction), m_title(title), m_footer(footer), m_buttons(commonButtons), m_options(options)
{
}

INT_PTR CTaskDialog::DoModal(HWND parent)
{
	std::vector<TASKDIALOG_BUTTON> commands;
	for(const Command &command : m_commands)
		commands.push_back({command.id, command.text});
	TASKDIALOGCONFIG config{};
	config.cbSize = sizeof(config);
	config.hwndParent = shell::NativeWindow(parent != nullptr ? parent : ::GetActiveWindow());
	config.hInstance = AfxGetInstanceHandle();
	config.dwFlags = m_options;
	config.dwCommonButtons = m_buttons;
	config.pszWindowTitle = m_title;
	config.pszMainInstruction = m_instruction;
	config.pszContent = m_content;
	if(!m_footer.IsEmpty())
		config.pszFooter = m_footer;
	if(!m_verification.IsEmpty())
		config.pszVerificationText = m_verification;
	if(m_checked)
		config.dwFlags |= TDF_VERIFICATION_FLAG_CHECKED;
	if(m_icon != nullptr)
	{
		config.hMainIcon = m_icon;
		config.dwFlags |= TDF_USE_HICON_MAIN;
	} else
	{
		config.pszMainIcon = m_iconID;
	}
	if(!commands.empty())
	{
		config.pButtons = commands.data();
		config.cButtons = static_cast<UINT>(commands.size());
		config.dwFlags |= TDF_USE_COMMAND_LINKS;
		config.nDefaultButton = m_default;
	}
	int pressed = 0;
	BOOL checked = m_checked;
	if(FAILED(::TaskDialogIndirect(&config, &pressed, nullptr, &checked)))
		return -1;
	m_checked = checked != FALSE;
	return pressed;
}

INT_PTR CTaskDialog::ShowDialog(const CString &content, const CString &mainInstruction, const CString &title, int commandFirst, int commandLast, int commonButtons, int options, const CString &footer)
{
	CTaskDialog dialog(content, mainInstruction, title, commonButtons, options, footer);
	for(int id = commandFirst; id <= commandLast; id++)
	{
		if(CString text; text.LoadString(id))
			dialog.AddCommandControl(id, text);
	}
	return dialog.DoModal();
}
