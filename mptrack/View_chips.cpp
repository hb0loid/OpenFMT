/*
 * View_chips.cpp
 * --------------
 * Purpose: Chips tab, lower panel: a mixer with one strip per chip.
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "View_chips.h"
#include "HighDPISupport.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "TrackerSettings.h"

OPENMPT_NAMESPACE_BEGIN

static constexpr UINT VolumesID = 0x4300;
static constexpr UINT ScopeGridID = 0x4100;


IMPLEMENT_SERIAL(CViewChips, CModScrollView, 0)

BEGIN_MESSAGE_MAP(CViewChips, CModScrollView)
	ON_WM_SIZE()
	ON_WM_ERASEBKGND()
	ON_WM_RBUTTONUP()
END_MESSAGE_MAP()


void CViewChips::OnInitialUpdate()
{
	CModScrollView::OnInitialUpdate();
	if(!m_created)
	{
		m_created = true;
		m_volumes.Create(this, VolumesID, GetDocument());
		m_scopes.Create(this, ScopeGridID);
	}
	LayoutStrips();
	m_volumes.ReadSong();
}


void CViewChips::LayoutStrips()
{
	if(!m_created || !m_hWnd)
		return;
	const int margin = HighDPISupport::ScalePixels(6, m_hWnd);
	const CSize size = m_volumes.Needed();
	m_volumes.SetWindowPos(nullptr, margin, margin, size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);

	// Осциллографы — под полосками, на всю ширину: громкости чипов наверху, картинка ниже.
	CRect client;
	GetClientRect(&client);
	const int stripsBottom = margin + size.cy + margin;
	CRect scopes(margin, stripsBottom, client.right - margin, client.bottom - margin);
	m_scopes.Place(scopes, TrackerSettings::Instance().chipsShowScopes
		&& scopes.Width() > HighDPISupport::ScalePixels(120, m_hWnd));
}


void CViewChips::UpdateView(UpdateHint hint, CObject *)
{
	if(m_created && !m_volumes.IsUpdating() && hint.GetType()[HINT_MODGENERAL | HINT_MODTYPE])
		m_volumes.ReadSong();
}


// Когда сетку спрятали, вернуть её можно отсюда: на самой сетке щёлкать уже
// негде, а панель под ней остаётся.
void CViewChips::OnRButtonUp(UINT, CPoint point)
{
	CMenu menu;
	menu.CreatePopupMenu();
	const bool shown = TrackerSettings::Instance().chipsShowScopes;
	menu.AppendMenu(MF_STRING | (shown ? MF_CHECKED : 0), 1, _T("&Oscilloscopes"));
	CPoint screen = point;
	ClientToScreen(&screen);
	const UINT choice = menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
		screen.x, screen.y, this);
	menu.DestroyMenu();
	if(choice == 1)
	{
		TrackerSettings::Instance().chipsShowScopes = !shown;
		LayoutStrips();
		Invalidate(FALSE);
	}
}


void CViewChips::OnSize(UINT type, int cx, int cy)
{
	CModScrollView::OnSize(type, cx, cy);
	LayoutStrips();
}


BOOL CViewChips::OnEraseBkgnd(CDC *dc)
{
	CRect client;
	GetClientRect(&client);
	dc->FillSolidRect(&client, GetSysColor(COLOR_BTNFACE));
	return TRUE;
}

OPENMPT_NAMESPACE_END
