/*
 * View_chips.h
 * ------------
 * Purpose: Chips tab, lower panel: oscilloscopes of the chip channels.
 * Notes  : The strips are laid out by code rather than by a dialog resource,
 *          so the panel does not run out of room as more chips are added, and
 *          a new gadget only needs a place in the layout.
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "Globals.h"
#include "ChannelScopeGrid.h"
#include "../soundlib/Snd_defs.h"
#include <array>

OPENMPT_NAMESPACE_BEGIN

class CViewChips : public CModScrollView
{
public:
	CViewChips() = default;
	DECLARE_SERIAL(CViewChips)

protected:
	// Осциллографы по каналам живут под полосками: смотреть на них надо вместе с балансом.
	ChannelScopeGrid m_scopes;
	bool m_created = false;

	void LayoutStrips();

public:
	void OnInitialUpdate() override;
	void UpdateView(UpdateHint hint, CObject *pObject = nullptr) override;

protected:
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnRButtonUp(UINT flags, CPoint point);
	afx_msg BOOL OnEraseBkgnd(CDC *dc);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
