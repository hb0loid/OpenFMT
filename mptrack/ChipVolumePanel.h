/*
 * ChipVolumePanel.h
 * -----------------
 * Purpose: Volume faders of the sound chips and of the samples, with the chip counts.
 * Notes  : Shown both on the General tab and on the Chips tab.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "../soundlib/Snd_defs.h"
#include <array>

OPENMPT_NAMESPACE_BEGIN

class CModDoc;
class ChipVolumePanel;

// Ползунок, который по правой кнопке возвращается к исходному.
class ChipSlider final : public CSliderCtrl
{
public:
	ChipVolumePanel *owner = nullptr;
	uint8 index = 0;

protected:
	afx_msg void OnRButtonUp(UINT flags, CPoint point);
	DECLARE_MESSAGE_MAP()
};


class ChipVolumePanel final : public CWnd
{
public:
	static constexpr uint8 SampleStrip = ChipKinds;
	static constexpr uint8 NumStrips = ChipKinds + 1;

	bool Create(CWnd *parent, UINT id, CModDoc *doc);
	void ReadSong();
	void Reset(uint8 strip);
	// Сколько места нужно всем полоскам.
	CSize Needed() const;
	bool IsUpdating() const { return m_updating; }

protected:
	struct Strip
	{
		CStatic name;
		ChipSlider slider;
		CStatic value;
		int max = 0;
		int def = 0;
	};
	CModDoc *m_doc = nullptr;
	std::array<Strip, NumStrips> m_strips;
	std::array<CComboBox, 3> m_chipCount;  // YM2612, YM2151, SN76489
	bool m_updating = false;
	int m_lineHeight = 14;

	static const TCHAR *StripName(uint8 strip);
	int Value(uint8 strip) const;
	void SetValue(uint8 strip, int value);
	void ShowValue(uint8 strip, int value);
	void Layout();

	afx_msg void OnVScroll(UINT code, UINT pos, CScrollBar *bar);
	afx_msg void OnChipCountChanged(UINT id);
	afx_msg BOOL OnEraseBkgnd(CDC *dc);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
