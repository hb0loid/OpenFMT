/*
 * View_pianoroll.cpp
 * ------------------
 * Purpose: Piano roll tab, lower panel: hosts the piano roll canvas
 * Notes  : (currently none)
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "View_pianoroll.h"
#include "Moddoc.h"
#include "PianoRoll.h"

OPENMPT_NAMESPACE_BEGIN

IMPLEMENT_SERIAL(CViewPianoRoll, CModScrollView, 0)

BEGIN_MESSAGE_MAP(CViewPianoRoll, CModScrollView)
	ON_WM_SIZE()
	ON_WM_ERASEBKGND()
	ON_WM_SETFOCUS()
END_MESSAGE_MAP()


CViewPianoRoll::CViewPianoRoll() = default;
CViewPianoRoll::~CViewPianoRoll() = default;


void CViewPianoRoll::OnInitialUpdate()
{
	CModScrollView::OnInitialUpdate();
	SetScrollSizes(MM_TEXT, CSize(1, 1));
	if(!m_roll && GetDocument())
	{
		m_roll = std::make_unique<CPianoRollWnd>(*GetDocument());
		m_roll->OpenChild(this);
		CRect rect;
		GetClientRect(rect);
		m_roll->MoveWindow(rect);
	}
}


void CViewPianoRoll::UpdateView(UpdateHint, CObject *) { }


void CViewPianoRoll::OnSize(UINT type, int cx, int cy)
{
	CModScrollView::OnSize(type, cx, cy);
	if(m_roll && m_roll->m_hWnd && cx > 0 && cy > 0)
		m_roll->MoveWindow(0, 0, cx, cy);
}


void CViewPianoRoll::OnSetFocus(CWnd *old)
{
	CModScrollView::OnSetFocus(old);
	if(m_roll && m_roll->m_hWnd)
		m_roll->SetFocus();
}

OPENMPT_NAMESPACE_END
