/*
 * RandomKind.h
 * ------------
 * Purpose: The list next to the Random button of the FM and PSG instrument editors.
 * Notes  : (currently none)
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "Mptrack.h"
#include "Settings.h"
#include "../soundlib/RandomSound.h"

OPENMPT_NAMESPACE_BEGIN

namespace RandomSound
{

// Строка списка: 0 — любой вид, дальше виды по порядку, последняя — «что угодно».
inline CString KindText(int row)
{
	if(row == 0)
		return _T("Any kind");
	if(row > NumKinds)
		return _T("Anything goes");
	return mpt::ToCString(mpt::Charset::ASCII, KindNames[row - 1]);
}

// Выбор хранится в настройках программы.
inline void LoadChoices()
{
	static bool loaded = false;
	if(loaded)
		return;
	loaded = true;
	auto &settings = theApp.GetSettings();
	ChosenKind = std::clamp(settings.Read<int32>(U_("Random"), U_("Kind"), Any), static_cast<int32>(Any), static_cast<int32>(Wild));
	Parts = settings.Read<uint32>(U_("Random"), U_("Parts"), AllParts) & AllParts;
	PSGParts = settings.Read<uint32>(U_("Random"), U_("PSGParts"), AllParts) & AllParts;
	WaveMask = settings.Read<uint32>(U_("Random"), U_("Waveforms"), DefaultWaves) & AllWaves;
	OPLWaveMask = settings.Read<uint32>(U_("Random"), U_("OPLWaveforms"), AllOPLWaves) & AllOPLWaves;
}

inline void SaveChoices()
{
	auto &settings = theApp.GetSettings();
	settings.Write<int32>(U_("Random"), U_("Kind"), ChosenKind);
	settings.Write<uint32>(U_("Random"), U_("Parts"), Parts);
	settings.Write<uint32>(U_("Random"), U_("PSGParts"), PSGParts);
	settings.Write<uint32>(U_("Random"), U_("Waveforms"), WaveMask);
	settings.Write<uint32>(U_("Random"), U_("OPLWaveforms"), OPLWaveMask);
}

// Панель настроек кнопки Random под кнопкой button (в координатах owner): что можно
// менять и какие формы волны брать (waves — те, что есть у синтезатора). Кнопка
// Random на панели посылает owner команду randomCommand.
void ShowOptions(CWnd &owner, CRect button, UINT randomCommand, uint32 waves, bool psg, uint32 &mask = WaveMask);

inline constexpr const TCHAR *OptionsTooltip = _T("What the Random button may change, and which waveforms it may use");

inline void FillKinds(CComboBox &box)
{
	LoadChoices();
	for(int row = 0; row <= NumKinds + 1; row++)
		box.AddString(KindText(row));
	box.SetCurSel(ChosenKind + 1);
	box.SetMinVisibleItems(NumKinds + 2);
}

}  // namespace RandomSound

OPENMPT_NAMESPACE_END
