/*
 * TimelineTab.h
 * -------------
 * Purpose: Timeline tab: the empty strip under the tab labels and the view that holds the timeline.
 * Authors: OpenFMT contributors
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "Globals.h"
#include "WindowMessages.h"

OPENMPT_NAMESPACE_BEGIN

class CTimelineWnd;

class CCtrlTimeline final : public CModControlDlg
{
public:
	CCtrlTimeline(CModControlView &parent, CModDoc &document) : CModControlDlg(parent, document) { }

	Setting<LONG> &GetSplitPosRef() override;
	BOOL OnInitDialog() override;
	CRuntimeClass *GetAssociatedViewClass() override;
	void RecalcLayout() override { }
	void UpdateView(UpdateHint, CObject * = nullptr) override { }
	void OnActivatePage(LPARAM) override;
	void OnDeactivatePage() override;
};


// Таймлайн у песни один: если у неё два окна, он переходит в то, с которым работают.
class CViewTimeline : public CModScrollView
{
public:
	CViewTimeline() = default;
	DECLARE_SERIAL(CViewTimeline)

	void OnInitialUpdate() override;
	void UpdateView(UpdateHint, CObject * = nullptr) override { }
	void EditorTab(int state) const { SendCtrlMessage(CTRLMSG_TIMELINE_EDITOR, state); }

protected:
	CTimelineWnd *Timeline() const;  // nullptr, если он сейчас в другом окне песни
	void Attach();
	void OnDraw(CDC *) override { }
	void OnActivateView(BOOL activate, CView *activated, CView *deactivated) override;
	LRESULT OnModViewMsg(WPARAM wParam, LPARAM lParam) override;
	afx_msg void OnDestroy();
	afx_msg void OnSetFocus(CWnd *old);
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg BOOL OnEraseBkgnd(CDC *dc);
	afx_msg LRESULT OnMidiMsg(WPARAM wParam, LPARAM lParam);
	afx_msg BOOL OnEdit(UINT id);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
