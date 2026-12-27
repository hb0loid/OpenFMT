/*
 * SongSelectDialog.h
 * ------------------
 * Purpose: Lets the user choose which songs of a file with many of them (.gbs) should be opened.
 * Notes  : (currently none)
 * Authors: OpenFMT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "CListCtrl.h"
#include "ResizableDialog.h"
#include "../soundlib/GBSPlayer.h"

#include <atomic>
#include <thread>

OPENMPT_NAMESPACE_BEGIN

class SongSelectDialog : public ResizableDialog
{
public:
	// Мелодии, которые надо открыть, с единицы. Если файл не из таких, wanted — {0}; отмена — пусто.
	static std::vector<uint8> Choose(const mpt::PathString &filename, CWnd *parent);
	inline static bool cancelled = false;  // последний выбор отменили

	SongSelectDialog(std::vector<uint8> data, const GBS::Header &header, CString file, CWnd *parent);
	~SongSelectDialog();

protected:
	BOOL OnInitDialog() override;
	void DoDataExchange(CDataExchange *pDX) override;
	void OnOK() override;
	void StopMeasuring();

	afx_msg void OnTimer(UINT_PTR id);
	afx_msg void OnDblClick(NMHDR *, LRESULT *);
	afx_msg void OnSelectAll();

	DECLARE_MESSAGE_MAP()

	const std::vector<uint8> m_data;
	const GBS::Header m_header;
	const CString m_file;
	CListCtrlEx m_list;
	std::vector<uint8> m_selected;

	// Длину мелодий считает отдельный поток, список показывает готовое по таймеру.
	struct Measured
	{
		double seconds = 0.0;
		bool loops = false, audible = false;
	};
	std::vector<Measured> m_measured;
	std::atomic<size_t> m_ready{0};
	std::atomic<bool> m_stop{false};
	size_t m_shown = 0;
	std::thread m_thread;
};

OPENMPT_NAMESPACE_END
