/*
 * Ctrl_pianoroll.h
 * ----------------
 * Purpose: Piano roll tab, upper panel (empty strip under the tabs)
 * Notes  : (currently none)
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "Globals.h"

OPENMPT_NAMESPACE_BEGIN

class CCtrlPianoRoll final : public CModControlDlg
{
public:
	CCtrlPianoRoll(CModControlView &parent, CModDoc &document);

	Setting<LONG> &GetSplitPosRef() override;
	BOOL OnInitDialog() override;
	CRuntimeClass *GetAssociatedViewClass() override;
	void RecalcLayout() override;
	void UpdateView(UpdateHint hint, CObject *pObj = nullptr) override;
	void OnActivatePage(LPARAM) override;
	void OnDeactivatePage() override;

protected:
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
