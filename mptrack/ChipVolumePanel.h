/*
 * ChipVolumePanel.h
 * -----------------
 * Purpose: Volume faders of the sound chips, with the chip counts.
 * Notes  : Shown on the General tab next to the song's main volumes.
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
	// Громкость сэмплов уже есть рядом («Sample Volume»), второй её копии не нужно.
	static constexpr uint8 NumStrips = ChipKinds;

	bool Create(CWnd *parent, UINT id, CModDoc *doc);
	void ReadSong();
	void Reset(uint8 strip);
	// Сколько места нужно всем полоскам.
	CSize Needed() const;
	// Высота хода ползунка: панель подстраивается под соседние ползунки.
	void SetSliderHeight(int height);
	// Высота всей панели без хода ползунка: подписи сверху и снизу и список чипов.
	int FixedHeight() const;
	int LineHeight() const { return m_lineHeight; }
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
	int m_sliderHeight = 0;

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
