/*
 * TimelineTab.cpp
 * ---------------
 * Purpose: Timeline tab: the empty strip under the tab labels and the view that holds the timeline.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineTab.h"
#include "DarkUI.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "TimelineWnd.h"
#include "TrackerSettings.h"
#include "WindowMessages.h"
#include "resource.h"

OPENMPT_NAMESPACE_BEGIN

// Верхняя панель пустая, как у осциллографов: таймлайн начинается сразу под ярлыками.
Setting<LONG> &CCtrlTimeline::GetSplitPosRef()
{
	auto &height = TrackerSettings::Instance().glChipsWindowHeight;
	height = 26;
	return height;
}


CRuntimeClass *CCtrlTimeline::GetAssociatedViewClass() { return RUNTIME_CLASS(CViewTimeline); }


BOOL CCtrlTimeline::OnInitDialog()
{
	CModControlDlg::OnInitDialog();
	return FALSE;
}


void CCtrlTimeline::OnActivatePage(LPARAM)
{
	m_modDoc.SetNotifications(Notification::Default);
	m_modDoc.SetFollowWnd(m_hWnd);
	CMainFrame::GetMainFrame()->SetInfoText(_T(""));
	PostViewMessage(VIEWMSG_SETFOCUS);
}


void CCtrlTimeline::OnDeactivatePage()
{
	m_modDoc.SetFollowWnd(nullptr);
}


IMPLEMENT_SERIAL(CViewTimeline, CModScrollView, 0)

BEGIN_MESSAGE_MAP(CViewTimeline, CModScrollView)
	ON_WM_DESTROY()
	ON_WM_SETFOCUS()
	ON_WM_SIZE()
	ON_WM_ERASEBKGND()
	ON_MESSAGE(WM_MOD_MIDIMSG, &CViewTimeline::OnMidiMsg)
	ON_COMMAND_EX(ID_EDIT_UNDO, &CViewTimeline::OnEdit)
	ON_COMMAND_EX(ID_EDIT_REDO, &CViewTimeline::OnEdit)
	ON_COMMAND_EX(ID_EDIT_CUT, &CViewTimeline::OnEdit)
	ON_COMMAND_EX(ID_EDIT_COPY, &CViewTimeline::OnEdit)
	ON_COMMAND_EX(ID_EDIT_PASTE, &CViewTimeline::OnEdit)
	ON_COMMAND_EX(ID_EDIT_SELECT_ALL, &CViewTimeline::OnEdit)
END_MESSAGE_MAP()


CTimelineWnd *CViewTimeline::Timeline() const
{
	CTimelineWnd *wnd = GetDocument() ? GetDocument()->GetTimelineWnd() : nullptr;
	return (wnd && ::GetParent(wnd->m_hWnd) == m_hWnd) ? wnd : nullptr;
}


void CViewTimeline::Attach()
{
	if(!GetDocument() || Timeline())
		return;
	if(auto *wnd = GetDocument()->TimelineIn(*this))
	{
		CRect rect;
		GetClientRect(rect);
		wnd->MoveWindow(rect);
		wnd->TabShown();
	}
}


void CViewTimeline::OnInitialUpdate()
{
	CModScrollView::OnInitialUpdate();
	SetScrollSizes(MM_TEXT, CSize(1, 1));
	Attach();
}


void CViewTimeline::OnActivateView(BOOL activate, CView *activated, CView *deactivated)
{
	if(activate && IsWindowVisible())
		Attach();
	CModScrollView::OnActivateView(activate, activated, deactivated);
}


LRESULT CViewTimeline::OnModViewMsg(WPARAM wParam, LPARAM lParam)
{
	if(wParam == VIEWMSG_VIEWSHOWN)
	{
		Attach();
		if(auto *wnd = Timeline())
			wnd->TabShown();
	} else if(wParam == VIEWMSG_VIEWHIDDEN)
	{
		if(auto *wnd = Timeline())
			wnd->TabHidden();
	}
	return CModScrollView::OnModViewMsg(wParam, lParam);
}


// Закрывают одно из окон песни: таймлайн с его отменой переходит в другое.
void CViewTimeline::OnDestroy()
{
	if(Timeline())
	{
		for(POSITION pos = GetDocument()->GetFirstViewPosition(); pos;)
		{
			if(auto *other = dynamic_cast<CViewTimeline *>(GetDocument()->GetNextView(pos)); other && other != this)
			{
				Timeline()->TabHidden();
				other->Attach();
				break;
			}
		}
	}
	CModScrollView::OnDestroy();
}


void CViewTimeline::OnSetFocus(CWnd *old)
{
	if(auto *wnd = Timeline())
		wnd->SetFocus();
	else
		CModScrollView::OnSetFocus(old);
}


void CViewTimeline::OnSize(UINT type, int cx, int cy)
{
	CModScrollView::OnSize(type, cx, cy);
	if(auto *wnd = Timeline(); wnd && cx > 0 && cy > 0)
		wnd->MoveWindow(0, 0, cx, cy);
}


BOOL CViewTimeline::OnEraseBkgnd(CDC *dc)
{
	if(!Timeline())
	{
		CRect rect;
		GetClientRect(rect);
		dc->FillSolidRect(rect, DarkUI::Color(COLOR_APPWORKSPACE));
	}
	return TRUE;
}


LRESULT CViewTimeline::OnMidiMsg(WPARAM wParam, LPARAM lParam)
{
	auto *wnd = Timeline();
	return wnd ? wnd->SendMessage(WM_MOD_MIDIMSG, wParam, lParam) : 0;
}


BOOL CViewTimeline::OnEdit(UINT id)
{
	if(auto *wnd = Timeline())
		wnd->EditCommand(id);
	return TRUE;
}

OPENMPT_NAMESPACE_END
