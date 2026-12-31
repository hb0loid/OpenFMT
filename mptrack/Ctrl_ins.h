/*
 * Ctrl_ins.h
 * ----------
 * Purpose: Instrument tab, upper panel.
 * Notes  : (currently none)
 * Authors: Olivier Lapicque
 *          OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "CDecimalSupport.h"
#include "Globals.h"
#include "PluginComboBox.h"
#include "../soundlib/modcommand.h"

OPENMPT_NAMESPACE_BEGIN

class CModDoc;
class CCtrlInstruments;

class CCtrlInstruments: public CModControlDlg
{
protected:
	CModControlBar m_ToolBar;
	CSpinButtonCtrl m_SpinInstrument, m_SpinFadeOut, m_SpinGlobalVol, m_SpinPanning;
	CSpinButtonCtrl m_SpinMidiPR, m_SpinPPS, m_SpinMidiBK, m_SpinPWD;
	CComboBox m_ComboNNA, m_ComboDCT, m_ComboDCA, m_ComboPPC, m_CbnMidiCh, m_CbnResampling, m_CbnFilterMode, m_CbnPluginVolumeHandling;
	PluginComboBox m_CbnMixPlug;
	CEdit m_EditName, m_EditFileName, m_EditGlobalVol, m_EditPanning, m_EditFadeOut;
	CNumberEdit m_EditPPS, m_EditPWD;
	CButton m_CheckPanning, m_CheckCutOff, m_CheckResonance, velocityStyle;
	CSliderCtrl m_SliderVolSwing, m_SliderPanSwing, m_SliderCutSwing, m_SliderResSwing, m_SliderCutOff, m_SliderResonance;
	CSliderCtrl m_SliderAttack;
	CSpinButtonCtrl m_SpinAttack;
	//Tuning
	CComboBox m_ComboTuning;
	// Pitch/Tempo lock
	CNumberEdit m_EditPitchTempoLock;
	CButton m_CheckPitchTempoLock;

	INSTRUMENTINDEX m_nInstrument = 1;
	bool m_openendPluginListWithMouse = false;
	bool m_startedHScroll = false;
	bool m_startedEdit = false;

	void UpdateTuningComboBox();
	void BuildTuningComboBox();

public:
	CCtrlInstruments(CModControlView &parent, CModDoc &document);

public:
	void SetModified(InstrumentHint hint, bool updateAll);
	BOOL SetCurrentInstrument(UINT nIns, BOOL bUpdNum=TRUE);
	bool InsertInstrument(bool duplicate);
	bool IsEmptySlot() const;
	bool OpenInstrument(const mpt::PathString &fileName, bool allowRaw = false);
	bool OpenInstrument(const CSoundFile &sndFile, INSTRUMENTINDEX nInstr);
	void SaveInstrument(bool doBatchSave);
	bool m_rememberRawFormat = false;
	BOOL EditSample(UINT nSample);
	void UpdateFilterText();

public:
	//{{AFX_VIRTUAL(CCtrlInstruments)
	Setting<LONG> &GetSplitPosRef() override;
	BOOL OnInitDialog() override;
	void OnDPIChanged() override;
	void DoDataExchange(CDataExchange* pDX) override;	// DDX/DDV support
	CRuntimeClass *GetAssociatedViewClass() override;
	void RecalcLayout() override;
	void OnActivatePage(LPARAM) override;
	void PrepareHidden() override;
	void OnDeactivatePage() override;
	void UpdateView(UpdateHint hint, CObject *pObj = nullptr) override;
	LRESULT OnModCtrlMsg(WPARAM wParam, LPARAM lParam) override;
	CString GetToolTipText(UINT uId, HWND hwnd) const override;
	BOOL PreTranslateMessage(MSG* pMsg) override;
	bool OnDragonDrop(bool doDrop, const DRAGONDROP &dropInfo) override;
	//}}AFX_VIRTUAL
protected:
	void PrepareUndo(const char *description);

	//{{AFX_MSG(CCtrlInstruments)
	afx_msg void OnEditFocus();
	afx_msg void OnVScroll(UINT nCode, UINT nPos, CScrollBar *pSB);
	afx_msg void OnHScroll(UINT nCode, UINT nPos, CScrollBar *pSB);
	afx_msg void OnTbnDropDownToolBar(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg void OnInstrumentChanged();
	afx_msg void OnPrevInstrument();
	afx_msg void OnNextInstrument();
	afx_msg void OnInstrumentNew();
	afx_msg void OnInstrumentDuplicate() { InsertInstrument(true); }
	afx_msg void OnInstrumentOpen();
	afx_msg void OnInstrumentSave();
	afx_msg void OnInstrumentSaveOne() { SaveInstrument(false); }
	afx_msg void OnInstrumentSaveAll() { SaveInstrument(true); }
	afx_msg void OnInstrumentPlay();
	afx_msg void OnNameChanged();
	afx_msg void OnFileNameChanged();
	afx_msg void OnFadeOutVolChanged();
	afx_msg void OnGlobalVolChanged();
	afx_msg void OnSetPanningChanged();
	afx_msg void OnPanningChanged();
	afx_msg void OnNNAChanged();
	afx_msg void OnDCTChanged();
	afx_msg void OnDCAChanged();
	afx_msg void OnMPRChanged();
	afx_msg void OnMPRKillFocus();
	afx_msg void OnMBKChanged();
	afx_msg void OnMCHChanged();
	afx_msg void OnResamplingChanged();
	afx_msg void OnMixPlugChanged();
	afx_msg void OnPPSChanged();
	afx_msg void OnPPCChanged();
	afx_msg void OnFilterModeChanged();
	afx_msg void OnPluginVelocityHandlingChanged();
	afx_msg void OnPluginVolumeHandlingChanged();
	afx_msg void OnPitchWheelDepthChanged();
	afx_msg void OnOpenPluginList() { m_openendPluginListWithMouse = true; }
	afx_msg void OnAttackChanged();
	afx_msg void OnEnableCutOff();
	afx_msg void OnEnableResonance();
	afx_msg void TogglePluginEditor();
	afx_msg LRESULT OnCustomKeyMsg(WPARAM, LPARAM);
	afx_msg void OnCbnSelchangeCombotuning();
	afx_msg void OnEnChangeEditPitchTempoLock();
	afx_msg void OnBnClickedCheckPitchtempolock();
	afx_msg void OnEnKillFocusEditPitchTempoLock();
	afx_msg void OnEnKillFocusEditFadeOut();
	afx_msg void OnXButtonUp(UINT nFlags, UINT nButton, CPoint point);
	//}}AFX_MSG
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
