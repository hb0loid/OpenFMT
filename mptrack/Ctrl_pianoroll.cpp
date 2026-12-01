/*
 * Ctrl_pianoroll.cpp
 * ------------------
 * Purpose: Piano roll tab, upper panel (empty strip under the tabs)
 * Notes  : (currently none)
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "Ctrl_pianoroll.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "resource.h"
#include "TrackerSettings.h"
#include "View_pianoroll.h"

OPENMPT_NAMESPACE_BEGIN

BEGIN_MESSAGE_MAP(CCtrlPianoRoll, CModControlDlg)
END_MESSAGE_MAP()


CCtrlPianoRoll::CCtrlPianoRoll(CModControlView &parent, CModDoc &document)
	: CModControlDlg(parent, document)
{
}


// Верхняя панель пустая, как у вкладки Chips: пианоролл начинается сразу под ярлыками.
Setting<LONG> &CCtrlPianoRoll::GetSplitPosRef()
{
	auto &height = TrackerSettings::Instance().glChipsWindowHeight;
	height = 26;
	return height;
}


CRuntimeClass *CCtrlPianoRoll::GetAssociatedViewClass() { return RUNTIME_CLASS(CViewPianoRoll); }


BOOL CCtrlPianoRoll::OnInitDialog()
{
	CModControlDlg::OnInitDialog();
	return FALSE;
}


void CCtrlPianoRoll::RecalcLayout() { }


void CCtrlPianoRoll::UpdateView(UpdateHint, CObject *) { }


void CCtrlPianoRoll::OnActivatePage(LPARAM)
{
	m_modDoc.SetNotifications(Notification::Default);
	m_modDoc.SetFollowWnd(m_hWnd);
	CMainFrame::GetMainFrame()->SetInfoText(_T(""));
}


void CCtrlPianoRoll::OnDeactivatePage()
{
	m_modDoc.SetFollowWnd(nullptr);
}

OPENMPT_NAMESPACE_END
