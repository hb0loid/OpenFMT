/*
 * EffectVis.h
 * -----------
 * Purpose: Implementation of parameter visualisation dialog.
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "DialogBase.h"
#include "EffectInfo.h"

OPENMPT_NAMESPACE_BEGIN

class CViewPattern;
class CModDoc;
class CSoundFile;
class IMixPlugin;

// EffectVis dialog
class CEffectVis : public DialogBase
{
public:
	enum class Action
	{
		OverwriteFX,
		OverwriteFXWithNote,
		FillFX,
		OverwritePC,
		FillPC,
		Preserve
	};

	CEffectVis(CViewPattern *pViewPattern, ROWINDEX startRow, ROWINDEX endRow, CHANNELINDEX nchn, CModDoc &modDoc, PATTERNINDEX pat, bool automation);

	void UpdateSelection(ROWINDEX startRow, ROWINDEX endRow, CHANNELINDEX nchn, PATTERNINDEX pat);
	void Update();
	void OpenEditor(CWnd *parent);
	void SetPlayCursor(PATTERNINDEX nPat, ROWINDEX nRow);
	void DoClose();
	bool IsAutomation() const { return m_automation; }

	afx_msg void OnSize(UINT nType, int cx, int cy);

protected:
	BOOL OnInitDialog() override;
	void OnOK() override;
	void OnCancel() override;
	void DoDataExchange(CDataExchange *pDX) override;  // DDX/DDV support
	void PostNcDestroy() override;

	void UpdateEffectList();
	void MakeChange(ROWINDEX currentRow, int newY);
	void DrawAutomation();
	void RefreshAutomation();
	void EditAutomationPoint(ROWINDEX row, int y);
	bool IsAutomationPoint(const ModCommand &m) const;
	// Канал, в котором на этой строке стоит точка выбранного параметра.
	CHANNELINDEX FindAutomationPoint(ROWINDEX row) const;
	// Куда на этой строке поставить точку; CHANNELINDEX_INVALID — все каналы заняты.
	CHANNELINDEX FindFreeChannel(ROWINDEX row, CHANNELINDEX preferred) const;
	ROWINDEX HitAutomationPoint(CPoint point) const;
	bool FollowPattern();
	void FillPluginList();
	void ShowMessage(const TCHAR *text);
	void OnPluginChanged();
	
	void DrawNodes();
	void DrawGrid();
	void ShowVis(CDC *pDC);
	void ShowVisImage(CDC *pDC);
	void InvalidateRow(int row);
	
	std::pair<ROWINDEX, ROWINDEX> GetTimeSignature() const;
	int RowToScreenX(ROWINDEX row) const;
	int RowToScreenY(ROWINDEX row) const;
	int PCParamToScreenY(uint16 param) const;
	int FXParamToScreenY(uint16 param) const;
	uint16 GetParam(ROWINDEX row) const;
	EffectCommand GetCommand(ROWINDEX row) const;
	void SetParamFromY(ROWINDEX row, int y);
	void SetCommand(ROWINDEX row, EffectCommand cmd);
	ModCommand::PARAM ScreenYToFXParam(int y) const;
	uint16 ScreenYToPCParam(int y) const;
	ROWINDEX ScreenXToRow(int x) const;
	bool IsPcNote(ROWINDEX row) const;
	void SetPcNote(ROWINDEX row);

	afx_msg void OnClose();
	afx_msg void OnPaint();
	afx_msg void OnLButtonDown(UINT nFlags, CPoint point);
	afx_msg void OnLButtonUp(UINT nFlags, CPoint point);
	afx_msg void OnMouseMove(UINT nFlags, CPoint point);
	afx_msg void OnRButtonDown(UINT nFlags, CPoint point);
	afx_msg void OnRButtonUp(UINT nFlags, CPoint point);
	afx_msg void OnEffectChanged();
	afx_msg void OnActionChanged();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }

	DECLARE_MESSAGE_MAP()

protected:
	CModDoc &m_ModDoc;
	CSoundFile &m_SndFile;
	CViewPattern *m_pViewPattern = nullptr;
	CRect m_rcDraw;
	CRect m_rcFullWin;

	CComboBox m_cmbEffectList, m_cmbActionList, m_cmbPluginList;
	CEdit m_edVisStatus;
	CBitmap m_bGrid, m_bNodes, m_bPlayPos;
	HBITMAP m_pbOldGrid = nullptr, m_pbOldNodes = nullptr, m_pbOldPlayPos = nullptr;
	CDC m_dcGrid, m_dcNodes, m_dcPlayPos;

	EffectInfo m_effectInfo;

	ROWINDEX m_nLastDrawnRow = ROWINDEX_INVALID;  // for interpolation
	int m_nLastDrawnY = -1;                       // for interpolation
	int m_nRowToErase = -1;
	int m_nParamToErase = -1;

	int m_nodeSizeHalf;  // Half width of a node
	int m_marginBottom;
	int m_innerBorder;

	ROWINDEX m_nOldPlayPos = ROWINDEX_INVALID;
	ModCommand m_templatePCNote;

	ROWINDEX m_startRow;
	ROWINDEX m_endRow;
	ROWINDEX m_nRows;
	CHANNELINDEX m_nChan;
	PATTERNINDEX m_nPattern;
	int m_nFillEffect;
	static Action m_nAction;

	ROWINDEX m_nDragItem = 0;
	UINT m_nBtnMouseOver;
	
	enum
	{
		FXVSTATUS_LDRAGGING = 0x01,
		FXVSTATUS_RDRAGGING = 0x02,
	};
	DWORD m_dwStatus = 0;

	float m_pixelsPerRow = 1, m_pixelsPerFXParam = 1, m_pixelsPerPCParam = 1;

	bool m_forceRedraw = true;
	bool m_automation = false;
	bool m_linear = false;
	bool m_automationUndo = false;
	ROWINDEX m_automationPoint = ROWINDEX_INVALID;
	std::vector<const IMixPlugin *> m_listedPlugins;
	DWORD m_messageTime = 0;  // сообщение держится, пока его не успели прочитать
};

OPENMPT_NAMESPACE_END
