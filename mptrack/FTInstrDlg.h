/*
 * FTInstrDlg.h
 * ------------
 * Purpose: Editor for FamiTracker instruments (2A03, VRC6, VRC7, FDS, N163, 5B)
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
class CModDoc;

// Новая песня FamiTracker: 2A03 всегда, расширения и число каналов N163 — по выбору.
struct NewFamiTrackerSong
{
	int n163 = 0;
	bool fds = false, vrc6 = false, vrc7 = false, mmc5 = false, s5b = false;
	bool pal = false;
};
bool AskNewFamiTrackerSong(CWnd *parent, NewFamiTrackerSong &song);
// Превращает только что созданный пустой документ в песню FT.
void SetupFamiTrackerSong(CModDoc &modDoc, const NewFamiTrackerSong &song);

// Подменяет сэмплы DPCM песни (и их список у каждого инструмента) под замком звука.
void ReplaceFamiTrackerSamples(CSoundFile &sndFile, std::vector<std::shared_ptr<const FamiTracker::DSample>> samples);

// Подменяет инструмент FT с номером ins (номер сэмпла, с 1) под замком звука:
// драйвер читает песню из потока звука.
void ReplaceFamiTrackerInstrument(CSoundFile &sndFile, INSTRUMENTINDEX ins, std::shared_ptr<const FamiTracker::Instrument> inst);
// Инструмент FT живёт в сэмпле. Если ни один инструмент OpenMPT на сэмпл не ведёт,
// заводит такой (номер сэмпла, если свободен). Возвращает его номер или 0.
INSTRUMENTINDEX LinkFamiTrackerSample(CSoundFile &sndFile, SAMPLEINDEX smp);

class FTInstrDlg : public DialogBase
{
public:
	struct Callbacks
	{
		// Новый инструмент (с точкой отмены).
		std::function<void(std::shared_ptr<const FamiTracker::Instrument>)> apply;
		// Новый список сэмплов DPCM песни.
		std::function<void(std::vector<std::shared_ptr<const FamiTracker::DSample>>)> setSamples;
		// Имя инструмента OpenMPT (после загрузки .fti).
		std::function<void(const std::string &)> rename;
	};

	FTInstrDlg(CWnd &parent, Callbacks callbacks);
	~FTInstrDlg();

	void SetInstrument(const CSoundFile &sndFile, INSTRUMENTINDEX ins);
	bool WheelStep(short delta, CPoint screenPoint);

protected:
	Callbacks m_cb;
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
	CComboBox m_vrc7Patch;

	bool m_filling = false;
	bool m_applying = false;

	CWnd *MakeControl(LPCTSTR cls, LPCTSTR text, DWORD style, UINT id);
	void MakeGraph(PSGMacroCtrl &graph, UINT id, PSGSequence *seq, int32 low, int32 high);
	void Fill();
	void FillDPCMKeys(bool scrollToKey = false);
	void FillDPCMFields();
	void FillVRC7();
	void LayoutVRC7();
	void OnVRC7PatchChanged();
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
	void OnLoadFTI();
	void OnSaveFTI();
	void OnLoadDMC();
	// Кладёт сэмпл в песню (или находит такой же); номер с 0 или -1, если места нет.
	int AddSample(std::vector<std::shared_ptr<const FamiTracker::DSample>> &samples, std::shared_ptr<const FamiTracker::DSample> sample, std::string &error) const;

	BOOL OnInitDialog() override;
	void OnOK() override { }
	BOOL PreTranslateMessage(MSG *pMsg) override;
	void OnCancel() override { }
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint point);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
