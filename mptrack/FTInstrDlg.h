/*
 * FTInstrDlg.h
 * ------------
 * Purpose: Editor for FamiTracker instruments (2A03, N163, FDS)
 * Notes  : Песню FT играет перенесённый драйвер, и звук инструмента живёт не в
 *          ModInstrument, а в данных драйвера: пять макросов, волны N163, волна
 *          и модуляция FDS, раскладка DPCM. Редактор показывается во вкладке
 *          инструментов вместо огибающих, которых драйвер не знает.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "DialogBase.h"
#include "PSGMacroCtrl.h"
#include "../soundlib/FamiTracker.h"
#include <functional>

OPENMPT_NAMESPACE_BEGIN

class CSoundFile;

// Подменяет инструмент FT с номером ins (как у OpenMPT, с 1) под замком звука:
// драйвер читает песню из потока звука.
void ReplaceFamiTrackerInstrument(CSoundFile &sndFile, INSTRUMENTINDEX ins, std::shared_ptr<const FamiTracker::Instrument> inst);

class FTInstrDlg : public DialogBase
{
public:
	using ApplyFunc = std::function<void(std::shared_ptr<const FamiTracker::Instrument>)>;

	FTInstrDlg(CWnd &parent, ApplyFunc apply);
	~FTInstrDlg();

	void SetInstrument(const CSoundFile &sndFile, INSTRUMENTINDEX ins);
	bool WheelStep(short delta, CPoint screenPoint);

protected:
	ApplyFunc m_apply;
	const CSoundFile *m_sndFile = nullptr;
	INSTRUMENTINDEX m_ins = 0;
	// Рабочая копия: из неё и графиков собирается новый инструмент.
	std::shared_ptr<const FamiTracker::Instrument> m_current;
	FamiTracker::Instrument m_inst;
	bool m_hasInst = false;
	std::array<PSGSequence, FamiTracker::SEQ_COUNT> m_seq;
	PSGSequence m_n163Wave, m_fdsWave, m_fdsMod;
	int m_wave = 0;
	int m_dpcmKey = 36;

	std::array<PSGMacroCtrl, FamiTracker::SEQ_COUNT> m_graphs;
	PSGMacroCtrl m_n163Graph, m_fdsWaveGraph, m_fdsModGraph;
	CComboBox m_type;
	std::array<CComboBox, FamiTracker::SEQ_COUNT> m_setting;
	CComboBox m_waveSel, m_dpcmSample, m_dpcmPitch;
	CListBox m_dpcmKeys;

	bool m_filling = false;
	bool m_applying = false;

	CWnd *MakeControl(LPCTSTR cls, LPCTSTR text, DWORD style, UINT id);
	void MakeGraph(PSGMacroCtrl &graph, UINT id, PSGSequence *seq, int32 low, int32 high);
	void Fill();
	void FillDPCMKeys(bool scrollToKey = false);
	void FillDPCMFields();
	void UpdateRanges();
	void ShowControls();
	void Layout();
	void Commit();
	std::shared_ptr<FamiTracker::Instrument> Build();
	FamiTracker::InstType CurrentType() const;

	void OnTypeChanged();
	void OnFieldChanged(UINT) { Commit(); }
	void OnSettingChanged(UINT);
	void OnWaveChanged();
	void OnDPCMKeyChanged();

	BOOL OnInitDialog() override;
	void OnOK() override { }
	void OnCancel() override { }
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint point);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
