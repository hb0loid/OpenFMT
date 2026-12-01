/*
 * View_pianoroll.h
 * ----------------
 * Purpose: Piano roll tab, lower panel: hosts the piano roll canvas
 * Notes  : (currently none)
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "Globals.h"
#include <memory>

OPENMPT_NAMESPACE_BEGIN

class CPianoRollWnd;

class CViewPianoRoll : public CModScrollView
{
public:
	CViewPianoRoll();
	~CViewPianoRoll() override;
	DECLARE_SERIAL(CViewPianoRoll)

	void OnInitialUpdate() override;
	void UpdateView(UpdateHint hint, CObject *pObject = nullptr) override;

protected:
	std::unique_ptr<CPianoRollWnd> m_roll;
	void OnDraw(CDC *) override { }
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnSetFocus(CWnd *old);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
