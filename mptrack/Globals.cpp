/*
 * Globals.cpp
 * -----------
 * Purpose: Implementation of the base classes for the upper and lower half of the MDI child windows.
 * Notes  : CModControlDlg = Upper half (Ctrl_*.cpp/h), which is contained inside a CModControlView together with the tab switcher (CModTabCtrl).
 *          CModScrollView = Lower half (View_*.cpp/h).
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"
#include "DarkUI.h"
#include "Globals.h"
#include "Childfrm.h"
#include "Ctrl_com.h"
#include "Ctrl_chips.h"
#include "Ctrl_pianoroll.h"
#include "TimelineTab.h"
#include "TimelineWnd.h"
#include "Ctrl_gen.h"
#include "Ctrl_ins.h"
#include "Ctrl_pat.h"
#include "Ctrl_smp.h"
#include "HighDPISupport.h"
#include "ImageLists.h"
#include "InputHandler.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "Mptrack.h"
#include "resource.h"
#include "TrackerSettings.h"
#include "WindowMessages.h"
#include "../soundlib/mod_specifications.h"

#include <afxpriv.h>


OPENMPT_NAMESPACE_BEGIN


// The item may have been hidden since it had the focus, e.g. the text field of a finished edit or the editor of another chip.
// Handing the focus to it would swallow the keys, or recurse endlessly if the field returns the focus to the view.
static bool CanRestoreFocus(HWND parent, HWND item)
{
	if(!item || !IsChild(parent, item) || !IsWindowEnabled(item))
		return false;
	// The parent itself may still be hidden while its page is being shown
	for(HWND wnd = item; wnd && wnd != parent; wnd = GetParent(wnd))
	{
		if(!(GetWindowLong(wnd, GWL_STYLE) & WS_VISIBLE))
			return false;
	}
	return true;
}


static void RestoreLastFocusItem(HWND parent, HWND &lastFocusItem)
{
	if(!CTrackApp::HasForeground())
		return;
	if(CanRestoreFocus(parent, lastFocusItem))
		SetFocus(lastFocusItem);
	else if(HWND firstWnd = GetNextDlgTabItem(parent, nullptr, FALSE))
		SetFocus(lastFocusItem = firstWnd);
	else
		SetFocus(parent);
}


/////////////////////////////////////////////////////////////////////////////
// CModControlDlg

BEGIN_MESSAGE_MAP(CModControlDlg, DialogBase)
	//{{AFX_MSG_MAP(CModControlDlg)
	ON_WM_SIZE()
	ON_MESSAGE(WM_MOD_UNLOCKCONTROLS, &CModControlDlg::OnUnlockControls)
	ON_MESSAGE(WM_MOD_DRAGONDROPPING, &CModControlDlg::OnDragonDropping)
	//}}AFX_MSG_MAP
END_MESSAGE_MAP()


CModControlDlg::CModControlDlg(CModControlView &parent, CModDoc &document) : m_modDoc(document), m_sndFile(document.GetSoundFile()), m_parent(parent)
{
}


CModControlDlg::~CModControlDlg()
{
	MPT_ASSERT(m_hWnd == nullptr);
}


void CModControlDlg::OnSize(UINT nType, int cx, int cy)
{
	DialogBase::OnSize(nType, cx, cy);
	if (((nType == SIZE_RESTORED) || (nType == SIZE_MAXIMIZED)) && (cx > 0) && (cy > 0))
	{
		RecalcLayout();
	}
}


void CModControlDlg::SaveLastFocusItem(HWND hwnd)
{
	MPT_ASSERT(::IsChild(m_hWnd, hwnd));
	if(hwnd)
		m_lastFocusItem = hwnd;
}


void CModControlDlg::RestoreLastFocusItem()
{
	OPENMPT_NAMESPACE::RestoreLastFocusItem(*this, m_lastFocusItem);
}


afx_msg void CModControlDlg::OnEditCut() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_CUT, 0); }
afx_msg void CModControlDlg::OnEditCopy() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_COPY, 0); }
afx_msg void CModControlDlg::OnEditPaste() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_PASTE, 0); }
afx_msg void CModControlDlg::OnEditMixPaste() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_MIXPASTE, 0); }
afx_msg void CModControlDlg::OnEditMixPasteITStyle() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_MIXPASTE_ITSTYLE, 0); }
afx_msg void CModControlDlg::OnEditPasteFlood() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_PASTEFLOOD, 0); }
afx_msg void CModControlDlg::OnEditPushForwardPaste() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_PUSHFORWARDPASTE, 0); }
afx_msg void CModControlDlg::OnEditFind() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_FIND, 0); }
afx_msg void CModControlDlg::OnEditFindNext() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_FINDNEXT, 0); }
afx_msg void CModControlDlg::OnSwitchToView() { if(m_hWndView) ::PostMessage(m_hWndView, WM_MOD_VIEWMSG, VIEWMSG_SETFOCUS, 0); }


LRESULT CModControlDlg::OnModCtrlMsg(WPARAM wParam, LPARAM lParam)
{
	switch(wParam)
	{
	case CTRLMSG_SETVIEWWND:
		m_hWndView = reinterpret_cast<HWND>(lParam);
		break;

	case CTRLMSG_ACTIVATEPAGE:
		OnActivatePage(lParam);
		break;

	case CTRLMSG_DEACTIVATEPAGE:
		OnDeactivatePage();
		break;

	case CTRLMSG_SETFOCUS:
		GetParentFrame()->SetActiveView(&m_parent);
		RestoreLastFocusItem();
		break;
	}
	return 0;
}


LRESULT CModControlDlg::SendViewMessage(UINT uMsg, LPARAM lParam) const
{
	if(m_hWndView)
		return ::SendMessage(m_hWndView, WM_MOD_VIEWMSG, uMsg, lParam);
	return 0;
}


BOOL CModControlDlg::PostViewMessage(UINT uMsg, LPARAM lParam) const
{
	if(m_hWndView)
		return ::PostMessage(m_hWndView, WM_MOD_VIEWMSG, uMsg, lParam);
	return FALSE;
}

void CModControlDlg::SwitchToView() const
{
	SendViewMessage(VIEWMSG_SETACTIVE);
}

void CModControlDlg::SwitchToViewIfMouse() const
{
	if(m_lastInputDevice == InputDevice::Mouse)
		SendViewMessage(VIEWMSG_SETACTIVE);
}

// Enter в поле: набор закончен, клавиши возвращаются виду
void CModControlDlg::OnOK()
{
	TCHAR className[8]{};
	const HWND focus = ::GetFocus();
	if(focus && ::IsChild(m_hWnd, focus) && ::GetClassName(focus, className, mpt::saturate_cast<int>(std::size(className))) && !_tcsicmp(className, _T("Edit")))
		SwitchToView();
}


LRESULT CModControlDlg::SendNoteToView(WPARAM command, LPARAM key) const
{
	if(!m_hWndView)
		return kcNull;
	return ::SendMessage(m_hWndView, WM_MOD_KEYCOMMAND, command, key);
}

void CModControlDlg::UnlockControls()
{
	PostMessage(WM_MOD_UNLOCKCONTROLS);
}


/////////////////////////////////////////////////////////////////////////////
// CModControlView

BOOL CModTabCtrl::Create(DWORD dwStyle, const RECT& rect, CWnd* pParentWnd, UINT nID)
{
	CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
	if (!pMainFrm) return FALSE;
	if (!CTabCtrl::Create(dwStyle, rect, pParentWnd, nID)) return FALSE;
	OnDPIChanged();
	return TRUE;
}


BOOL CModTabCtrl::InsertItem(int nIndex, LPCTSTR pszText, LPARAM lParam, int iImage)
{
	TC_ITEM tci;
	tci.mask = TCIF_TEXT | TCIF_PARAM | TCIF_IMAGE;
	tci.pszText = const_cast<LPTSTR>(pszText);
	tci.lParam = lParam;
	tci.iImage = iImage;
	return CTabCtrl::InsertItem(nIndex, &tci);
}


LPARAM CModTabCtrl::GetItemData(int nIndex)
{
	TC_ITEM tci;
	tci.mask = TCIF_PARAM;
	tci.lParam = 0;
	if (!GetItem(nIndex, &tci)) return 0;
	return tci.lParam;
}


void CModTabCtrl::OnDPIChanged()
{
	CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
	SendMessage(WM_SETFONT, (WPARAM)pMainFrm->GetGUIFont());
	SetImageList(&pMainFrm->m_MiscIcons);
}


// Вкладки в обычном порядке; имена записываются в настройки.
static constexpr std::pair<UINT, const char *> ModuleTabs[] =
{
	{IDD_CONTROL_GLOBALS, "General"},
	{IDD_CONTROL_PATTERNS, "Patterns"},
	{IDD_CONTROL_TIMELINE, "Timeline"},
	{IDD_CONTROL_PIANOROLL, "TimelineEditor"},
	{IDD_CONTROL_SAMPLES, "Samples"},
	{IDD_CONTROL_INSTRUMENTS, "Instruments"},
	{IDD_CONTROL_CHIPS, "Scopes"},
	{IDD_CONTROL_COMMENTS, "Comments"},
};


// Добавляет в список недостающие вкладки: каждую сразу после той, за которой она стоит в reference.
static void AddMissingTabs(std::vector<LPARAM> &order, const std::vector<LPARAM> &reference)
{
	for(size_t i = 0; i < reference.size(); i++)
	{
		if(mpt::contains(order, reference[i]))
			continue;
		auto place = order.begin();
		if(i > 0)
			place = std::find(order.begin(), order.end(), reference[i - 1]) + 1;
		order.insert(place, reference[i]);
	}
}


static std::vector<LPARAM> GetTabOrder()
{
	std::vector<LPARAM> order, standard;
	for(const auto &tab : ModuleTabs)
		standard.push_back(tab.first);
	for(const auto &name : mpt::split(mpt::ToCharset(mpt::Charset::ASCII, TrackerSettings::Instance().moduleTabOrder.Get()), std::string(",")))
	{
		for(const auto &[id, tabName] : ModuleTabs)
		{
			if(name == tabName && !mpt::contains(order, static_cast<LPARAM>(id)))
				order.push_back(id);
		}
	}
	AddMissingTabs(order, standard);
	return order;
}


int CModTabCtrl::FindItemData(LPARAM data)
{
	for(int i = 0; i < GetItemCount(); i++)
	{
		if(GetItemData(i) == data)
			return i;
	}
	return -1;
}


void CModTabCtrl::SwapItems(int first, int second)
{
	TCHAR text[2][256] = {};
	TCITEM items[2] = {};
	for(int i = 0; i < 2; i++)
	{
		items[i].mask = TCIF_TEXT | TCIF_PARAM | TCIF_IMAGE;
		items[i].pszText = text[i];
		items[i].cchTextMax = static_cast<int>(std::size(text[i]));
		if(!GetItem(i ? second : first, &items[i]))
			return;
	}
	const int selected = GetCurSel();
	SetItem(first, &items[1]);
	SetItem(second, &items[0]);
	if(selected == first)
		SetCurSel(second);
	else if(selected == second)
		SetCurSel(first);
}


void CModTabCtrl::ApplyOrder()
{
	int place = 0;
	for(const LPARAM id : GetTabOrder())
	{
		int from = FindItemData(id);
		if(from < 0)
			continue;
		for(; from > place; from--)
			SwapItems(from - 1, from);
		place++;
	}
}


void CModTabCtrl::SaveOrder()
{
	std::vector<LPARAM> order;
	for(int i = 0; i < GetItemCount(); i++)
		order.push_back(GetItemData(i));
	// У песни может не быть части вкладок (Instruments): их место сохраняется.
	AddMissingTabs(order, GetTabOrder());
	mpt::ustring names;
	for(const LPARAM id : order)
	{
		for(const auto &[tabID, tabName] : ModuleTabs)
		{
			if(static_cast<LPARAM>(tabID) == id)
				names += (names.empty() ? mpt::ustring{} : mpt::ustring(UL_(","))) + mpt::ToUnicode(mpt::Charset::ASCII, tabName);
		}
	}
	TrackerSettings::Instance().moduleTabOrder = names;
	// Остальные открытые песни
	for(CModDoc *modDoc : theApp.GetOpenDocuments())
	{
		POSITION pos = modDoc->GetFirstViewPosition();
		while(pos != nullptr)
		{
			CView *view = modDoc->GetNextView(pos);
			if(view && view->IsKindOf(RUNTIME_CLASS(CModControlView)))
				static_cast<CModControlView *>(view)->ApplyTabOrder();
		}
	}
}


void CModTabCtrl::DragTo(int x)
{
	if(!m_dragging && std::abs(x - m_dragStart) <= std::max(4, GetSystemMetrics(SM_CXDRAG)))
		return;
	m_dragging = true;
	for(int item = FindItemData(m_dragItem), count = GetItemCount(); item >= 0;)
	{
		CRect own, other;
		GetItemRect(item, &own);
		// Меняемся местами, когда мышь за серединой соседа и после обмена останется над своей вкладкой.
		if(item + 1 < count && GetItemRect(item + 1, &other) && x > std::max(static_cast<int>(other.CenterPoint().x), static_cast<int>(other.right - own.Width())))
		{
			SwapItems(item, item + 1);
			item++;
		} else if(item > 0 && GetItemRect(item - 1, &other) && x < std::min(static_cast<int>(other.CenterPoint().x), static_cast<int>(other.left + own.Width())))
		{
			SwapItems(item - 1, item);
			item--;
		} else
		{
			break;
		}
		m_orderChanged = true;
	}
}


void CModTabCtrl::EndDrag()
{
	m_dragItem = 0;
	m_dragging = false;
	if(std::exchange(m_orderChanged, false))
		SaveOrder();
}


LRESULT CModTabCtrl::WindowProc(UINT message, WPARAM wParam, LPARAM lParam)
{
	const CPoint point(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
	switch(message)
	{
	case WM_LBUTTONDOWN:
	case WM_LBUTTONDBLCLK:
	{
		TCHITTESTINFO hit{};
		hit.pt = point;
		const int item = HitTest(&hit);
		const LPARAM data = (item >= 0) ? GetItemData(item) : 0;
		const HWND window = m_hWnd;
		const LRESULT result = CTabCtrl::WindowProc(message, wParam, lParam);
		if(data && ::IsWindow(window) && GetItemData(GetCurSel()) == data)
		{
			m_dragItem = data;
			m_dragStart = point.x;
			SetCapture();
		}
		return result;
	}
	case WM_MOUSEMOVE:
		if(m_dragItem)
		{
			if(wParam & MK_LBUTTON)
				DragTo(point.x);
			else
				ReleaseCapture();
		}
		break;
	case WM_LBUTTONUP:
		if(m_dragItem)
			ReleaseCapture();
		break;
	case WM_CAPTURECHANGED:
		if(m_dragItem)
			EndDrag();
		break;
	}
	return CTabCtrl::WindowProc(message, wParam, lParam);
}


/////////////////////////////////////////////////////////////////////////////////
// CModControlView

IMPLEMENT_DYNCREATE(CModControlView, CView)

BEGIN_MESSAGE_MAP(CModControlView, CView)
	ON_WM_ERASEBKGND()
	//{{AFX_MSG_MAP(CModControlView)
	ON_WM_SIZE()
	ON_WM_DESTROY()
	ON_WM_SETFOCUS()
	ON_MESSAGE(WM_DPICHANGED_AFTERPARENT,  &CModControlView::OnDPIChangedAfterParent)
	ON_NOTIFY(TCN_SELCHANGE, IDC_TABCTRL1, &CModControlView::OnTabSelchange)
	ON_MESSAGE(WM_MOD_ACTIVATEVIEW,        &CModControlView::OnActivateModView)
	ON_MESSAGE(WM_MOD_CTRLMSG,             &CModControlView::OnModCtrlMsg)
	ON_COMMAND(ID_EDIT_CUT,                &CModControlView::OnEditCut)
	ON_COMMAND(ID_EDIT_COPY,               &CModControlView::OnEditCopy)
	ON_COMMAND(ID_EDIT_PASTE,              &CModControlView::OnEditPaste)
	ON_COMMAND(ID_EDIT_MIXPASTE,           &CModControlView::OnEditMixPaste)
	ON_COMMAND(ID_EDIT_MIXPASTE_ITSTYLE,   &CModControlView::OnEditMixPasteITStyle)
	ON_COMMAND(ID_EDIT_FIND,               &CModControlView::OnEditFind)
	ON_COMMAND(ID_EDIT_FINDNEXT,           &CModControlView::OnEditFindNext)
	//}}AFX_MSG_MAP
END_MESSAGE_MAP()

CModDoc *CModControlView::GetDocument() const noexcept { return static_cast<CModDoc *>(m_pDocument); }

void CModControlView::OnInitialUpdate() // called first time after construct
{
	CView::OnInitialUpdate();
	if(DarkUI::Enabled())
		ModifyStyle(0, WS_CLIPCHILDREN);
	CRect rect;

	CChildFrame *pParentFrame = (CChildFrame *)GetParentFrame();
	if (pParentFrame) m_hWndView = pParentFrame->GetHwndView();
	GetClientRect(&rect);
	m_TabCtrl.Create(WS_CHILD|WS_VISIBLE|TCS_FOCUSNEVER|TCS_FORCELABELLEFT, rect, this, IDC_TABCTRL1);
	UpdateView(UpdateHint().ModType());
	// Новая песня открывается на General, где бы ни стояла эта вкладка
	m_TabCtrl.SetCurSel(std::max(0, m_TabCtrl.FindItemData(IDD_CONTROL_GLOBALS)));
	SetActivePage();
}


void CModControlView::OnSetFocus(CWnd *pOldWnd)
{
	if(CModControlDlg *activeDlg = GetCurrentControlDlg())
		activeDlg->RestoreLastFocusItem();
	CView::OnSetFocus(pOldWnd);
}


void CModControlView::OnSize(UINT nType, int cx, int cy)
{
	CView::OnSize(nType, cx, cy);
	if (((nType == SIZE_RESTORED) || (nType == SIZE_MAXIMIZED)) && (cx > 0) && (cy > 0))
	{
		RecalcLayout();
	}
}


LRESULT CModControlView::OnDPIChangedAfterParent(WPARAM, LPARAM)
{
	auto result = Default();
	m_TabCtrl.OnDPIChanged();
	RecalcLayout();
	return result;
}


BOOL CModControlView::OnEraseBkgnd(CDC *dc)
{
	if(!DarkUI::Enabled())
		return CView::OnEraseBkgnd(dc);
	CRect rect;
	GetClientRect(&rect);
	dc->FillSolidRect(rect, DarkUI::Color(COLOR_BTNFACE));
	return TRUE;
}


void CModControlView::RecalcLayout()
{
	if(!m_TabCtrl.m_hWnd)
		return;
	CRect client;
	GetClientRect(&client);
	CRect panel = client;
	m_TabCtrl.AdjustRect(FALSE, &panel);
	CRect tabs = client;
	const bool dark = DarkUI::Enabled();
	if(dark)
	{
		// Keep the tab HWND above the page instead of painting behind it.
		// MFC swaps page HWNDs while the tab control remains visible.
		tabs.bottom = std::clamp(panel.top, client.top, client.bottom);
	}
	if(CWnd *page = GetCurrentControlDlg())
	{
		HDWP layout = BeginDeferWindowPos(2);
		layout = DeferWindowPos(layout, m_TabCtrl.m_hWnd, nullptr, tabs.left, tabs.top, tabs.Width(), tabs.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
		layout = DeferWindowPos(layout, page->m_hWnd, HWND_TOP, panel.left, panel.top, panel.Width(), panel.Height(), dark ? SWP_NOACTIVATE : SWP_NOZORDER | SWP_NOACTIVATE);
		EndDeferWindowPos(layout);
	} else
	{
		m_TabCtrl.MoveWindow(tabs);
	}
}


void CModControlView::OnUpdate(CView *, LPARAM lHint, CObject *pHint)
{
	UpdateView(UpdateHint::FromLPARAM(lHint), pHint);
}


// Диалоги страниц в порядке CModControlView::Page
static constexpr UINT PageDialogs[] = {IDD_CONTROL_GLOBALS, IDD_CONTROL_PATTERNS, IDD_CONTROL_SAMPLES, IDD_CONTROL_INSTRUMENTS, IDD_CONTROL_COMMENTS, IDD_CONTROL_CHIPS, IDD_CONTROL_PIANOROLL, IDD_CONTROL_TIMELINE};
static_assert(std::size(PageDialogs) == static_cast<size_t>(CModControlView::Page::NumPages));


void CModControlView::ForceRefresh()
{
	// SetActivePage ждёт номер вкладки, а порядок вкладок не совпадает с порядком страниц:
	// ищем вкладку текущей страницы по её диалогу.
	const Page page = GetActivePage();
	if(page >= Page::First && page < Page::NumPages)
	{
		for(int i = 0; i < m_TabCtrl.GetItemCount(); i++)
		{
			if(m_TabCtrl.GetItemData(i) == PageDialogs[static_cast<size_t>(page)])
			{
				SetActivePage(static_cast<Page>(i));
				return;
			}
		}
	}
	SetActivePage(Page::First);
}


CModControlDlg *CModControlView::GetCurrentControlDlg() const
{
	if(m_nActiveDlg >= Page::First && m_nActiveDlg < Page::NumPages)
		return m_Pages[static_cast<size_t>(m_nActiveDlg)];
	else
		return nullptr;
}


bool CModControlView::SetActivePage(Page page, LPARAM lParam)
{
	CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
	CModControlDlg *pDlg = nullptr;

	if(page == Page::Unknown)
		page = static_cast<Page>(m_TabCtrl.GetCurSel());

	const UINT nID = static_cast<UINT>(m_TabCtrl.GetItemData(static_cast<int>(page)));
	if(nID == 0)
		return false;

	switch(nID)
	{
		case IDD_CONTROL_COMMENTS:
			page = Page::Comments;
			break;
		case IDD_CONTROL_GLOBALS:
			page = Page::Globals;
			break;
		case IDD_CONTROL_PATTERNS:
			page = Page::Patterns;
			break;
		case IDD_CONTROL_SAMPLES:
			page = Page::Samples;
			break;
		case IDD_CONTROL_INSTRUMENTS:
			page = Page::Instruments;
			break;
		case IDD_CONTROL_CHIPS:
			page = Page::Chips;
			break;
		case IDD_CONTROL_PIANOROLL:  // тот же таймлайн, редактор во всё окно
		case IDD_CONTROL_TIMELINE:
			page = Page::Timeline;
			break;
		default:
			return false;
	}

	if(page < Page::First || page >= Page::NumPages || !pMainFrm)
		return false;

	CModControlDlg *oldActiveDlg = GetCurrentControlDlg();
	if(oldActiveDlg)
		oldActiveDlg->GetSplitPosRef() = static_cast<CChildFrame *>(GetParentFrame())->GetSplitterHeight();

	if(page == m_nActiveDlg)
	{
		pDlg = oldActiveDlg;
		PostMessage(WM_MOD_CTRLMSG, CTRLMSG_ACTIVATEPAGE, lParam);
		return true;
	}
	// Панель и вид новой вкладки создаются, показываются и заполняются в нескольких
	// отложенных сообщениях; без блокировки их контролы появлялись на экране по одному.
	if(CFrameWnd *frame = GetParentFrame())
		theApp.LockUpdateUntilIdle(frame->m_hWnd);
	if(oldActiveDlg)
	{
		OnModCtrlMsg(CTRLMSG_DEACTIVATEPAGE, 0);
		oldActiveDlg->ShowWindow(SW_HIDE);
	}
	if(m_Pages[static_cast<size_t>(page)]) // Ctrl window already created?
	{
		m_nActiveDlg = page;
		pDlg = m_Pages[static_cast<size_t>(page)];
		pDlg->ForgetLastFocusItem();
	} else // Ctrl window is not created yet - creating one.
	{
		m_nActiveDlg = Page::Unknown;
		pDlg = CreatePage(nID);
		if(!pDlg)
			return false;
		m_nActiveDlg = page;
		m_Pages[static_cast<size_t>(page)] = pDlg;
	}
	RecalcLayout();
	pMainFrm->SetUserText(_T(""));
	pMainFrm->SetInfoText(_T(""));
	pMainFrm->SetXInfoText(_T(""));
	pDlg->ShowWindow(SW_SHOW);
	static_cast<CChildFrame *>(GetParentFrame())->SetSplitterHeight(pDlg->GetSplitPosRef());
	if(m_hWndMDI)
		::PostMessage(m_hWndMDI, WM_MOD_CHANGEVIEWCLASS, (WPARAM)lParam, (LPARAM)pDlg);
	return true;
}


CModControlDlg *CModControlView::CreatePage(UINT nID)
{
	MPT_ASSERT_ALWAYS(GetDocument() != nullptr);
	CModControlDlg *pDlg = nullptr;
	switch(nID)
	{
	case IDD_CONTROL_COMMENTS:
		pDlg = new CCtrlComments(*this, *GetDocument());
		break;
	case IDD_CONTROL_GLOBALS:
		pDlg = new CCtrlGeneral(*this, *GetDocument());
		break;
	case IDD_CONTROL_PATTERNS:
		pDlg = new CCtrlPatterns(*this, *GetDocument());
		break;
	case IDD_CONTROL_SAMPLES:
		pDlg = new CCtrlSamples(*this, *GetDocument());
		break;
	case IDD_CONTROL_INSTRUMENTS:
		pDlg = new CCtrlInstruments(*this, *GetDocument());
		break;
	case IDD_CONTROL_CHIPS:
		pDlg = new CCtrlChips(*this, *GetDocument());
		break;
	case IDD_CONTROL_PIANOROLL:
		pDlg = new CCtrlPianoRoll(*this, *GetDocument());
		break;
	case IDD_CONTROL_TIMELINE:
		pDlg = new CCtrlTimeline(*this, *GetDocument());
		break;
	default:
		return nullptr;
	}
	pDlg->SetViewWnd(m_hWndView);
	if(!pDlg->Create(nID, this)) // Creation failed.
	{
		delete pDlg;
		return nullptr;
	}
	return pDlg;
}


// Первое открытие вкладки — 250–500 мс (сотни контролов в тёмной теме). Панели вкладок,
// которые есть у песни, создаются заранее, скрытыми, по одной; заполняются они, как и
// раньше, при первом показе.
bool CModControlView::PreparePage()
{
	if(!m_TabCtrl.m_hWnd || !GetDocument())
		return false;
	static constexpr std::pair<UINT, Page> order[] =
	{
		{IDD_CONTROL_SAMPLES, Page::Samples},
		{IDD_CONTROL_INSTRUMENTS, Page::Instruments},
		{IDD_CONTROL_GLOBALS, Page::Globals},
		{IDD_CONTROL_PATTERNS, Page::Patterns},
	};
	for(const auto &[nID, page] : order)
	{
		if(m_Pages[static_cast<size_t>(page)])
			continue;
		bool hasTab = false;
		for(int i = 0; i < m_TabCtrl.GetItemCount() && !hasTab; i++)
			hasTab = (m_TabCtrl.GetItemData(i) == nID);
		if(!hasTab)
			continue;
		// Некоторые панели при создании ставят фокус себе (скрытой); возвращаем его.
		const HWND focus = ::GetFocus();
		CModControlDlg *pDlg = CreatePage(nID);
		if(focus && ::GetFocus() != focus && ::IsWindow(focus))
			::SetFocus(focus);
		if(!pDlg)
			return false;
		m_Pages[static_cast<size_t>(page)] = pDlg;
		pDlg->PrepareHidden();
		// SetRedraw(TRUE) в OnInitDialog ставит окну WS_VISIBLE; панель должна остаться скрытой.
		if(pDlg->GetStyle() & WS_VISIBLE)
			pDlg->ShowWindow(SW_HIDE);
		// Сразу размером панели, чтобы при показе не раскладывать её заново.
		CRect panel;
		GetClientRect(&panel);
		m_TabCtrl.AdjustRect(FALSE, &panel);
		pDlg->SetWindowPos(nullptr, panel.left, panel.top, panel.Width(), panel.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
		return true;
	}
	return false;
}


void CModControlView::OnDestroy()
{
	m_nActiveDlg = Page::Unknown;
	for(auto &pDlg : m_Pages)
	{
		if(pDlg)
		{
			pDlg->DestroyWindow();
			delete pDlg;
			pDlg = nullptr;
		}
	}
	CView::OnDestroy();
}


void CModControlView::UpdateView(UpdateHint lHint, CObject *pObject)
{
	CWnd *pActiveDlg = nullptr;
	CModDoc *pDoc = GetDocument();
	if(!pDoc)
		return;
	// Module type changed: update tabs
	if (lHint.GetType()[HINT_MODTYPE])
	{
		UINT nCount = 4;
		UINT mask = 1 | 2 | 4 | 16;

		if(pDoc->GetSoundFile().GetModSpecifications().instrumentsMax > 0 || pDoc->GetNumInstruments() > 0)
		{
			mask |= 8;
			//mask |= 32; //rewbs.graph
			nCount++;
		}
		// Таймлайн и осциллографы каналов есть у любой песни.
		mask |= 64 | 256;
		nCount += 2;
		// Редактор таймлайна получает вкладку, когда его открывают во всё окно.
		if(m_editorTab)
			nCount++;
		if (nCount != (UINT)m_TabCtrl.GetItemCount())
		{
			UINT count = 0;
			pActiveDlg = GetCurrentControlDlg();
			if(pActiveDlg)
				pActiveDlg->ShowWindow(SW_HIDE);
			m_TabCtrl.DeleteAllItems();
			if (mask & 1) m_TabCtrl.InsertItem(count++, _T("General"), IDD_CONTROL_GLOBALS, IMAGE_GENERAL);
			if (mask & 2) m_TabCtrl.InsertItem(count++, _T("Patterns"), IDD_CONTROL_PATTERNS, IMAGE_PATTERNS);
			if (mask & 256) m_TabCtrl.InsertItem(count++, _T("Timeline"), IDD_CONTROL_TIMELINE, IMAGE_TIMELINE);
			if (mask & 4) m_TabCtrl.InsertItem(count++, _T("Samples"), IDD_CONTROL_SAMPLES, IMAGE_SAMPLES);
			if (mask & 8) m_TabCtrl.InsertItem(count++, _T("Instruments"), IDD_CONTROL_INSTRUMENTS, IMAGE_INSTRUMENTS);
			//if (mask & 32) m_TabCtrl.InsertItem(count++, _T("Graph"), IDD_CONTROL_GRAPH, IMAGE_GRAPH); //rewbs.graph
			if (mask & 64) m_TabCtrl.InsertItem(count++, _T("Scopes"), IDD_CONTROL_CHIPS, IMAGE_CHIP);
			// Комментарии — последней вкладкой.
			if (mask & 16) m_TabCtrl.InsertItem(count++, _T("Comments"), IDD_CONTROL_COMMENTS, IMAGE_COMMENTS);
			if(m_editorTab)
				InsertEditorTab();
			m_TabCtrl.ApplyOrder();
			// Список вкладок собран заново: выделить открытую
			if(pActiveDlg)
				m_TabCtrl.SetCurSel(std::max(0, m_TabCtrl.FindItemData(CurrentTab())));
		}
	}
	// Update child dialogs
	for (UINT nIndex=0; nIndex<int(Page::NumPages); nIndex++)
	{
		CModControlDlg *pDlg = m_Pages[nIndex];
		if ((pDlg) && (pObject != pDlg)) pDlg->UpdateView(UpdateHint(lHint), pObject);
	}
	// Restore the displayed child dialog
	if (pActiveDlg) pActiveDlg->ShowWindow(SW_SHOW);
}


void CModControlView::OnTabSelchange(NMHDR*, LRESULT* pResult)
{
	const UINT tab = static_cast<UINT>(m_TabCtrl.GetItemData(m_TabCtrl.GetCurSel()));
	SetActivePage(static_cast<Page>(m_TabCtrl.GetCurSel()));
	SwitchEditor(tab);
	if(pResult)
		*pResult = 0;
}


////////////////////////////////////////////////////////////////////////////////
// Вкладка редактора таймлайна. Окно у неё общее с вкладкой «Таймлайн»: вкладки переключают вид.

UINT CModControlView::CurrentTab() const
{
	if(m_nActiveDlg < Page::First || m_nActiveDlg >= Page::NumPages)
		return 0;
	if(m_nActiveDlg == Page::Timeline && (m_editorTab & 3) == 2)
		return IDD_CONTROL_PIANOROLL;
	return PageDialogs[static_cast<size_t>(m_nActiveDlg)];
}


void CModControlView::InsertEditorTab()
{
	m_TabCtrl.InsertItem(m_TabCtrl.GetItemCount(), (m_editorTab & 4) ? _T("Piano Roll") : _T("Editor"), IDD_CONTROL_PIANOROLL, IMAGE_PATTERNS);
}


void CModControlView::SetEditorTab(int state)
{
	if(!m_TabCtrl.m_hWnd || state == m_editorTab)
		return;
	const bool renamed = (state ^ m_editorTab) & 4;
	m_editorTab = state;
	int item = m_TabCtrl.FindItemData(IDD_CONTROL_PIANOROLL);
	if(item >= 0 && (!state || renamed))
	{
		m_TabCtrl.DeleteItem(item);
		item = -1;
	}
	if(state && item < 0)
	{
		InsertEditorTab();
		m_TabCtrl.ApplyOrder();
	}
	if(const int current = m_TabCtrl.FindItemData(CurrentTab()); current >= 0)
		m_TabCtrl.SetCurSel(current);
	m_TabCtrl.Invalidate(FALSE);
}


void CModControlView::SwitchEditor(UINT tab)
{
	if(tab != IDD_CONTROL_PIANOROLL && tab != IDD_CONTROL_TIMELINE)
		return;
	if(auto *timeline = GetDocument() ? GetDocument()->GetTimelineWnd() : nullptr)
		timeline->ShowEditorTab(tab == IDD_CONTROL_PIANOROLL);
}


LRESULT CModControlView::OnActivateModView(WPARAM nIndex, LPARAM lParam)
{
	if(::GetActiveWindow() != CMainFrame::GetMainFrame()->m_hWnd)
	{
		// If we are in a dialog (e.g. Amplify Sample), do not allow to switch to a different tab. Otherwise, watch the tracker crash!
		return 0;
	}

	if (m_TabCtrl.m_hWnd)
	{
		if (static_cast<Page>(nIndex) < Page::NumPages)
		{
			m_TabCtrl.SetCurSel(static_cast<int>(nIndex));
			SetActivePage(static_cast<Page>(nIndex), lParam);
		} else
		// Might be a dialog id IDD_XXXX
		{
			int nItems = m_TabCtrl.GetItemCount();
			for (int i = 0; i < nItems; i++)
			{
				if (static_cast<WPARAM>(m_TabCtrl.GetItemData(i)) == nIndex)
				{
					m_TabCtrl.SetCurSel(i);
					SetActivePage(static_cast<Page>(i), lParam);
					SwitchEditor(static_cast<UINT>(nIndex));
					break;
				}
			}
		}
	}
	return 0;
}

afx_msg void CModControlView::OnEditCut() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_CUT, 0); }
afx_msg void CModControlView::OnEditCopy() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_COPY, 0); }
afx_msg void CModControlView::OnEditPaste() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_PASTE, 0); }
afx_msg void CModControlView::OnEditMixPaste() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_MIXPASTE, 0); }
afx_msg void CModControlView::OnEditMixPasteITStyle() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_MIXPASTE_ITSTYLE, 0); }
afx_msg void CModControlView::OnEditFind() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_FIND, 0); }
afx_msg void CModControlView::OnEditFindNext() { if(m_hWndView) ::SendMessage(m_hWndView, WM_COMMAND, ID_EDIT_FINDNEXT, 0); }
afx_msg void CModControlView::OnSwitchToView() { if(m_hWndView) ::PostMessage(m_hWndView, WM_MOD_VIEWMSG, VIEWMSG_SETFOCUS, 0); }


LRESULT CModControlView::OnModCtrlMsg(WPARAM wParam, LPARAM lParam)
{
	if(wParam == CTRLMSG_TIMELINE_EDITOR)
	{
		SetEditorTab(static_cast<int>(lParam));
		return 0;
	}
	CModControlDlg *pActiveDlg = GetCurrentControlDlg();
	if(!pActiveDlg)
		return 0;
	switch(wParam)
	{
	case CTRLMSG_SETVIEWWND:
		m_hWndView = reinterpret_cast<HWND>(lParam);
		for(CModControlDlg *dlg : m_Pages)
		{
			if(dlg)
				dlg->SetViewWnd(m_hWndView);
		}
		break;
	}
	const auto result = pActiveDlg->OnModCtrlMsg(wParam, lParam);
	if(wParam == CTRLMSG_ACTIVATEPAGE && DarkUI::Enabled())
		GetParent()->RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
	return result;
}


void CModControlView::SampleChanged(SAMPLEINDEX smp)
{
	const CModDoc *modDoc = GetDocument();
	if(modDoc && modDoc->GetNumInstruments())
	{
		INSTRUMENTINDEX k = static_cast<INSTRUMENTINDEX>(GetInstrumentChange());
		if(!modDoc->IsChildSample(k, smp))
		{
			INSTRUMENTINDEX nins = modDoc->FindSampleParent(smp);
			if(nins != INSTRUMENTINDEX_INVALID)
			{
				InstrumentChanged(nins);
			}
		}
	} else
	{
		InstrumentChanged(smp);
	}
}


//////////////////////////////////////////////////////////////////
// CModScrollView

#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x20E // Only available on Vista and newer
#endif

IMPLEMENT_SERIAL(CModScrollView, CScrollView, 0)
BEGIN_MESSAGE_MAP(CModScrollView, CScrollView)
	//{{AFX_MSG_MAP(CModScrollView)
	ON_WM_DESTROY()
	ON_WM_MOUSEWHEEL()
	ON_WM_MOUSEHWHEEL()
	ON_WM_SETFOCUS()
	ON_MESSAGE(WM_DPICHANGED_AFTERPARENT, &CModScrollView::OnDPIChangedAfterParent)
	ON_MESSAGE(WM_MOD_VIEWMSG,            &CModScrollView::OnReceiveModViewMsg)
	ON_MESSAGE(WM_MOD_DRAGONDROPPING,     &CModScrollView::OnDragonDropping)
	ON_MESSAGE(WM_MOD_UPDATEPOSITION,     &CModScrollView::OnUpdatePosition)
	ON_MESSAGE(WM_MOD_DISPLAYFRAME,       &CModScrollView::OnDisplayFrameMsg)
	//}}AFX_MSG_MAP
END_MESSAGE_MAP()

CModDoc *CModScrollView::GetDocument() const noexcept { return static_cast<CModDoc *>(m_pDocument); }

LRESULT CModScrollView::SendCtrlMessage(UINT uMsg, LPARAM lParam) const
{
	if (m_hWndCtrl)	return ::SendMessage(m_hWndCtrl, WM_MOD_CTRLMSG, uMsg, lParam);
	return 0;
}


void CModScrollView::SendCtrlCommand(int id) const
{
	::SendMessage(m_hWndCtrl, WM_COMMAND, id, 0);
}


BOOL CModScrollView::PostCtrlMessage(UINT uMsg, LPARAM lParam) const
{
	if (m_hWndCtrl)	return ::PostMessage(m_hWndCtrl, WM_MOD_CTRLMSG, uMsg, lParam);
	return FALSE;
}


LRESULT CModScrollView::OnReceiveModViewMsg(WPARAM wParam, LPARAM lParam)
{
	return OnModViewMsg(wParam, lParam);
}


void CModScrollView::SaveLastFocusItem(HWND hwnd)
{
	MPT_ASSERT(::IsChild(m_hWnd, hwnd));
	if(hwnd)
		m_lastFocusItem = hwnd;
}


void CModScrollView::OnSetFocus(CWnd *pOldWnd)
{
	RestoreLastFocusItem(*this, m_lastFocusItem);
	CScrollView::OnSetFocus(pOldWnd);
}


void CModScrollView::OnUpdate(CView *pView, LPARAM lHint, CObject *pHint)
{
	if (pView != this) UpdateView(UpdateHint::FromLPARAM(lHint), pHint);
}


LRESULT CModScrollView::OnModViewMsg(WPARAM wParam, LPARAM lParam)
{
	switch(wParam)
	{
	case VIEWMSG_SETCTRLWND:
		m_hWndCtrl = (HWND)lParam;
		break;

	case VIEWMSG_SETFOCUS:
	case VIEWMSG_SETACTIVE:
		GetParentFrame()->SetActiveView(this);
		RestoreLastFocusItem(*this, m_lastFocusItem);
		break;

	case VIEWMSG_VIEWHIDDEN:
		// Вид прячут вместо уничтожения: отпускаем то же, что OnDestroy.
		if(CModDoc *pModDoc = GetDocument(); pModDoc != nullptr)
		{
			CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
			if(pMainFrm && pMainFrm->GetFollowSong(pModDoc) == m_hWnd)
			{
				pModDoc->SetNotifications(Notification::Default);
				pModDoc->SetFollowWnd(NULL);
			}
			if(pMainFrm && pMainFrm->GetMidiRecordWnd() == m_hWnd)
				pMainFrm->SetMidiRecordWnd(NULL);
		}
		break;
	}
	return 0;
}


void CModScrollView::OnInitialUpdate()
{
	m_dpi = HighDPISupport::GetDpiForWindow(m_hWnd);
}


BOOL CModScrollView::PreTranslateMessage(MSG *pMsg)
{
	// We handle keypresses before Windows has a chance to handle them (for alt etc..)
	if(pMsg->message == WM_KEYDOWN || pMsg->message == WM_KEYUP || pMsg->message == WM_SYSKEYUP || pMsg->message == WM_SYSKEYDOWN)
	{
		CInputHandler *ih = CMainFrame::GetInputHandler();
		const auto event = ih->Translate(*pMsg);
		if(ih->KeyEvent(kCtxAllContexts, event) != kcNull)
			return TRUE;  // Mapped to a command, no need to pass message on.
	}

	return CScrollView::PreTranslateMessage(pMsg);
}


LRESULT CModScrollView::OnDPIChangedAfterParent(WPARAM, LPARAM)
{
	auto result = Default();
	m_dpi = HighDPISupport::GetDpiForWindow(m_hWnd);
	OnDPIChanged();
	return result;
}


void CModScrollView::UpdateIndicator(LPCTSTR lpszText)
{
	CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
	if (pMainFrm) pMainFrm->SetUserText((lpszText) ? lpszText : _T(""));
}


// Accumulate mouse wheel steps for laptop precision touchpads that emit wheel events < WHEEL_DELTA
static short RoundMouseWheelToWholeStep(int value, int &accum)
{
	accum += value;
	value = mpt::align_down(accum, WHEEL_DELTA);
	accum -= value;
	return mpt::saturate_cast<short>(value);
}


int CModScrollView::WheelSteps(int delta) { return RoundMouseWheelToWholeStep(delta, m_wheelRest) / WHEEL_DELTA; }


BOOL CModScrollView::OnMouseWheel(UINT fFlags, short zDelta, CPoint point)
{
	// we don't handle anything but scrolling just now
	if(fFlags & (MK_SHIFT | MK_CONTROL))
		return FALSE;

	// we can't get out of it--perform the scroll ourselves
	return DoMouseWheel(fFlags, RoundMouseWheelToWholeStep(zDelta, m_nScrollPosYfine), point);
}


void CModScrollView::OnMouseHWheel(UINT fFlags, short zDelta, CPoint point)
{
	zDelta = RoundMouseWheelToWholeStep(zDelta, m_nScrollPosXfine);

	// we don't handle anything but scrolling just now
	if(fFlags & (MK_SHIFT | MK_CONTROL))
	{
		CScrollView::OnMouseHWheel(fFlags, zDelta, point);
		return;
	}

	if(OnScrollBy(CSize(zDelta * m_lineDev.cx / WHEEL_DELTA, 0), TRUE))
		UpdateWindow();
}


void CModScrollView::OnDestroy()
{
	CModDoc *pModDoc = GetDocument();
	CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
	if ((pMainFrm) && (pModDoc))
	{
		if (pMainFrm->GetFollowSong(pModDoc) == m_hWnd)
		{
			pModDoc->SetNotifications(Notification::Default);
			pModDoc->SetFollowWnd(NULL);
		}
		if (pMainFrm->GetMidiRecordWnd() == m_hWnd)
		{
			pMainFrm->SetMidiRecordWnd(NULL);
		}
	}
	CScrollView::OnDestroy();
}


LRESULT CModScrollView::OnUpdatePosition(WPARAM, LPARAM lParam)
{
	Notification *pnotify = (Notification *)lParam;
	if (pnotify) return OnPlayerNotify(pnotify);
	return 0;
}


void CModScrollView::ShowColumns(HDC source, std::vector<int> &columns)
{
	CRect client;
	GetClientRect(client);
	std::sort(columns.begin(), columns.end());
	for(size_t first = 0; first < columns.size();)
	{
		// Соседние столбцы дешевле показать одним куском
		size_t last = first;
		while(last + 1 < columns.size() && columns[last + 1] - columns[last] <= 32)
			last++;
		const CRect part = CRect(columns[first], client.top, columns[last] + 1, client.bottom) & client;
		if(!part.IsRectEmpty())
		{
			CClientDC dc(this);
			::BitBlt(dc, part.left, part.top, part.Width(), part.Height(), source, part.left, part.top, SRCCOPY);
		}
		first = last + 1;
	}
}


BOOL CModScrollView::OnScroll(UINT nScrollCode, UINT nPos, BOOL bDoScroll)
{
	SCROLLINFO info;
	if(LOBYTE(nScrollCode) == SB_THUMBTRACK)
	{
		if(GetScrollInfo(SB_HORZ, &info, SIF_TRACKPOS))
			nPos = info.nTrackPos;
		m_nScrollPosX = nPos;
	} else if(HIBYTE(nScrollCode) == SB_THUMBTRACK)
	{
		if(GetScrollInfo(SB_VERT, &info, SIF_TRACKPOS))
			nPos = info.nTrackPos;
		m_nScrollPosY = nPos;
	}
	if(bDoScroll)
		m_nScrollPosXfine = m_nScrollPosYfine = 0;
	return CScrollView::OnScroll(nScrollCode, nPos, bDoScroll);
}


BOOL CModScrollView::OnScrollBy(CSize sizeScroll, BOOL bDoScroll)
{
	BOOL ret = CScrollView::OnScrollBy(sizeScroll, bDoScroll);
	if(ret)
	{
		SCROLLINFO info;
		if(sizeScroll.cx)
		{
			if(GetScrollInfo(SB_HORZ, &info, SIF_POS))
				m_nScrollPosX = info.nPos;
		}
		if(sizeScroll.cy)
		{
			if(GetScrollInfo(SB_VERT, &info, SIF_POS))
				m_nScrollPosY = info.nPos;
		}
		if(bDoScroll)
			m_nScrollPosXfine = m_nScrollPosYfine = 0;
	}
	return ret;
}


int CModScrollView::SetScrollPos(int nBar, int nPos, BOOL bRedraw)
{
	if(nBar == SB_HORZ)
		m_nScrollPosX = nPos;
	else if(nBar == SB_VERT)
		m_nScrollPosY = nPos;
	return CScrollView::SetScrollPos(nBar, nPos, bRedraw);
}


void CModScrollView::SetScrollSizes(int nMapMode, SIZE sizeTotal, const SIZE& sizePage, const SIZE& sizeLine)
{
	CScrollView::SetScrollSizes(nMapMode, sizeTotal, sizePage, sizeLine);
	// Fix scroll positions
	SCROLLINFO info;
	if(GetScrollInfo(SB_HORZ, &info, SIF_POS))
		m_nScrollPosX = info.nPos;
	else
		m_nScrollPosX = 0;
	if(GetScrollInfo(SB_VERT, &info, SIF_POS))
		m_nScrollPosY = info.nPos;
	else
		m_nScrollPosY = 0;
}


BOOL CModScrollView::OnGesturePan(CPoint ptFrom, CPoint ptTo)
{
	// On Windows 8 and later, panning with touch gestures does not generate sensible WM_*SCROLL messages.
	// OnScrollBy is only ever called with a size of 0/0 in this case.
	// WM_GESTURE on the other hand gives us sensible data to work with.
	OnScrollBy(ptTo - ptFrom, TRUE);
	return TRUE;
}


////////////////////////////////////////////////////////////////////////////
// 	CModControlBar


BOOL CModControlBar::Init(CImageList &icons, CImageList &disabledIcons)
{
	SetButtonStructSize(sizeof(TBBUTTON));
	OnDPIChanged();

	// Add bitmaps
	SetImageList(&icons);
	SetDisabledImageList(&disabledIcons);
	UpdateStyle();
	return TRUE;
}


BOOL CModControlBar::AddButton(UINT nID, int iImage, UINT nStyle, UINT nState)
{
	TBBUTTON btn;

	btn.iBitmap = iImage;
	btn.idCommand = nID;
	btn.fsStyle = (BYTE)nStyle;
	btn.fsState = (BYTE)nState;
	btn.dwData = 0;
	btn.iString = 0;
	return AddButtons(1, &btn);
}


void CModControlBar::UpdateStyle()
{
	if (m_hWnd)
	{
		LONG style = GetWindowLong(m_hWnd, GWL_STYLE);
		if(TrackerSettings::Instance().patternSetup & PatternSetup::FlatToolbarButtons)
			style |= TBSTYLE_FLAT;
		else
			style &= ~TBSTYLE_FLAT;
		style |= CCS_NORESIZE | CCS_NOPARENTALIGN | CCS_NODIVIDER | TBSTYLE_TOOLTIPS;
		SetWindowLong(m_hWnd, GWL_STYLE, style);
		Invalidate();
	}
}


void CModControlBar::OnDPIChanged()
{
	const int imgSize = HighDPISupport::ScalePixels(16, m_hWnd), btnSizeX = HighDPISupport::ScalePixels(26, m_hWnd), btnSizeY = HighDPISupport::ScalePixels(24, m_hWnd);
	const auto extendedStyle = GetExtendedStyle();
	// Forcing button size after dropdown buttons have been enabled enforces a larger minimum button width, so we temporarily disable dropdown buttons
	// (See comment in MFC's CToolBar::OnPreserveSizingPolicyHelper)
	SetExtendedStyle(extendedStyle & ~TBSTYLE_EX_DRAWDDARROWS);
	SetBitmapSize(CSize(imgSize, imgSize));
	SetButtonSize(CSize(btnSizeX, btnSizeY));
	SetExtendedStyle(extendedStyle);
}


OPENMPT_NAMESPACE_END
