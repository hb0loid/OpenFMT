/*
 * View_gen.h
 * ----------
 * Purpose: General tab, lower panel: one strip per channel, sample or instrument with its effects.
 * Notes  : The strips are laid out by code: as many as the window fits, the rest is
 *          reached with the scroll bar under them.
 * Authors: Olivier Lapicque
 *          OpenMPT Devs
 *          OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "ColorPickerButton.h"
#include "PluginChainCtrl.h"
#include "UpdateHints.h"
#include <memory>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

class CModDoc;

class CViewGlobals: public CFormView
{
public:
	enum class Mode : uint8 { Channels, Samples, Instruments };

protected:
	struct Strip
	{
		CStatic title;
		ColorPickerButton color;
		CEdit name;
		CStatic volumeLabel, panLabel, effectsLabel;
		CEdit volume, pan;
		CSpinButtonCtrl volumeSpin, panSpin;
		CSliderCtrl volumeSlider, panSlider;
		CButton mute, surround;
		CStatic sendLabel;
		CSliderCtrl sendSlider;  // доля в цепочку посыла
		PluginChainCtrl chain;
		CRect frame, meter;  // рамка полоски и место шкалы уровня
		uint8 vuLeft = 0, vuRight = 0;
		uint32 item = uint32_max;  // канал с нуля, сэмпл или инструмент с единицы; uint32_max — пусто
	};
	std::vector<std::unique_ptr<Strip>> m_strips;
	// Полоски сверх видимых: спрятаны и ждут следующего показа. Создание и удаление
	// полоски стоит 10–15 мс (тема и первая отрисовка ~20 окон).
	std::vector<std::unique_ptr<Strip>> m_spareStrips;
	// Пакет перестановок и показов окон полосок (Layout/FillStrips): по одному окну
	// это ~0,3 мс на окно, а окон у полоски около двадцати.
	HDWP m_defer = nullptr;
	CButton m_showChannels, m_showSamples, m_showInstruments;
	CStatic m_perPageLabel;
	CComboBox m_perPage;
	CScrollBar m_scrollBar;
	CStatic m_emptyText;
	Mode m_mode = Mode::Channels;
	size_t m_sendBus = 0;
	bool m_trackingInstrumentSend = false;
	uint32 m_first = 0;  // первая показанная полоска
	int m_lockCount = 1;
	bool m_updatingScroll = false;
	CHANNELINDEX m_lastEdit = CHANNELINDEX_INVALID;
	uint32 m_lastSampleEdit = 0;  // сэмпл и ручка, для которых уже есть шаг отмены

protected:
	CViewGlobals();
	DECLARE_SERIAL(CViewGlobals)

public:
	CModDoc *GetDocument() const;
	void UpdateView(UpdateHint hint, CObject *pObj = nullptr);

protected:
	void OnInitialUpdate() override;
	void OnUpdate(CView *pSender, LPARAM lHint, CObject *pHint) override;
	void OnDraw(CDC *dc) override;
	BOOL OnScrollBy(CSize sizeScroll, BOOL doScroll = TRUE) override;

	void LockControls() { m_lockCount++; }
	void UnlockControls() { if(m_lockCount > 0) m_lockCount--; }
	uint32 ItemCount() const;
	int StripWidth() const;
	void Layout(bool refill = true);
	void CreateStrip(Strip &strip, size_t index);
	void FillStrip(Strip &strip);
	void FillStrips();
	void RefreshChains();
	void ScrollTo(int first);
	void PrepareUndo(CHANNELINDEX chn);
	void PrepareSampleUndo(SAMPLEINDEX smp, UINT part, const char *description);
	void SetMode(Mode mode);
	void UndoRedo(bool undo);
	Strip *StripFromID(UINT id, UINT &part);
	void DrawMeter(CDC &dc, const Strip &strip) const;

	afx_msg BOOL OnEraseBkgnd(CDC *dc);
	afx_msg void OnSize(UINT nType, int cx, int cy);
	afx_msg LRESULT OnDPIChangedAfterParent(WPARAM, LPARAM);
	afx_msg void OnHScroll(UINT nSBCode, UINT nPos, CScrollBar *pScrollBar);
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint point);
	afx_msg void OnDestroy();
	afx_msg void OnStripButton(UINT id);
	afx_msg void OnStripEdit(UINT id);
	afx_msg void OnShowChannels();
	afx_msg void OnShowSamples();
	afx_msg void OnShowInstruments();
	afx_msg void OnPerPageChanged();
	afx_msg void OnEditUndo();
	afx_msg void OnEditRedo();
	afx_msg void OnUpdateUndo(CCmdUI *pCmdUI);
	afx_msg void OnUpdateRedo(CCmdUI *pCmdUI);
	afx_msg LRESULT OnMDIDeactivate(WPARAM, LPARAM);
	afx_msg LRESULT OnModViewMsg(WPARAM, LPARAM);
	afx_msg LRESULT OnMidiMsg(WPARAM, LPARAM);
	afx_msg LRESULT OnUnlockControls(WPARAM, LPARAM) { if(m_lockCount > 0) m_lockCount--; return 0; }
	afx_msg LRESULT OnPluginChanged(WPARAM, LPARAM);
	afx_msg LRESULT OnUpdatePosition(WPARAM, LPARAM);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
