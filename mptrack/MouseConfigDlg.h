/*
 * MouseConfigDlg.h
 * ----------------
 * Purpose: What the mouse wheel does in every window, and the settings page for it.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <array>

OPENMPT_NAMESPACE_BEGIN

namespace Wheel
{
	// Порядок и номера попадают в файл настроек: новое — только в конец.
	enum class Place { Patterns, Tracks, Notes, Samples, Envelopes, Keys, NumPlaces };
	enum class Action : uint8 { Nothing, Vertical, Horizontal, Zoom, Height, Transpose, Value, ValueCoarse, Cursor, Order, Item, Octave, NumActions };
	enum Combination { Plain, Ctrl, Shift, Alt, CtrlShift, NumCombinations };

	inline constexpr int NumPlaces = static_cast<int>(Place::NumPlaces);

	Combination Held(UINT flags);                           // flags — из сообщения колеса
	Action Get(Place place, UINT flags);
	Action Get(Place place, Combination combination);
	uint32 Default(Place place);
	CString Describe(Place place, bool help = false);       // «Колесо: масштаб.  Ctrl+колесо: …» для подсказок и справки

	double TimelineSpeed();
	bool MayChange(CWnd *under, CPoint screen);             // можно ли менять число под мышью без щелчка по нему
	void Apply();                                           // скорость и правило для чисел — элементам окон
}


class COptionsMouse : public CPropertyPage
{
public:
	COptionsMouse();

protected:
	std::array<uint32, Wheel::NumPlaces> m_actions{};
	std::array<CComboBox, Wheel::NumCombinations> m_combos;
	CListBox m_places;
	CComboBox m_listSpeed, m_patternSpeed, m_timelineSpeed;

	void DoDataExchange(CDataExchange *pDX) override;
	BOOL OnInitDialog() override;
	BOOL OnSetActive() override;
	void OnOK() override;

	void ShowPlace();
	void ShowSpeed(uint32 lists, uint32 patterns, uint32 timeline);

	afx_msg void OnPlaceChanged() { ShowPlace(); }
	afx_msg void OnActionChanged(UINT id);
	afx_msg void OnSettingsChanged() { SetModified(TRUE); }
	afx_msg void OnRestoreDefaults();

	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
