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

// Меню кнопки Mix: слева — что меняет Random, справа — какие формы волны можно
// подмешивать (waves — те, что есть у синтезатора). После щелчка меню остаётся.
inline void ShowMixMenu(CWnd &owner, CRect button, uint32 waves, bool psg, uint32 &mask = WaveMask)
{
	struct Item { uint32 part; const TCHAR *text; };
	static constexpr Item FMItems[] = {
		{PartScheme, _T("Algorithm and feedback")}, {PartFrequencies, _T("Frequencies")}, {PartLevels, _T("Levels")},
		{PartEnvelopes, _T("Envelopes")}, {PartWaves, _T("Waveforms")}, {PartVibrato, _T("Vibrato and tremolo")}};
	static constexpr Item PSGItems[] = {
		{PartEnvelopes, _T("Volume")}, {PartScheme, _T("Arpeggio")}, {PartFrequencies, _T("Pitch")}, {PartWaves, _T("Tone or noise")}};
	static constexpr const TCHAR *WaveNames[OFM8Patch::NumWaves] = {
		_T("Sine"), _T("Half sine"), _T("Absolute sine"), _T("Pulse sine"), _T("Even sine"), _T("Even absolute sine"), _T("Square"), _T("Log saw"),
		_T("Sine, squared"), _T("Half sine, squared"), _T("Even sine, squared"), _T("Even absolute sine, squared"), _T("Triangle"), _T("Saw"), _T("Noise")};
	enum : UINT { PartId = 1, AllPartsId = 100, WaveId = 200, AllWavesId = 300, SineOnlyId = 301, UsualId = 302 };
	uint32 &parts = psg ? PSGParts : Parts;
	const mpt::span<const Item> items = psg ? mpt::span<const Item>(PSGItems) : mpt::span<const Item>(FMItems);
	owner.ClientToScreen(&button);
	while(true)
	{
		CMenu menu;
		menu.CreatePopupMenu();
		const auto title = [&menu](const TCHAR *text, UINT flags) { menu.AppendMenu(MF_STRING | MF_DISABLED | flags, UINT_PTR(0), text); };
		title(_T("Random changes"), 0);
		menu.AppendMenu(MF_SEPARATOR);
		for(size_t i = 0; i < items.size(); i++)
		{
			if(items[i].part == PartWaves && !psg && !waves)
				continue;
			menu.AppendMenu(MF_STRING | ((parts & items[i].part) ? MF_CHECKED : 0), PartId + i, items[i].text);
		}
		menu.AppendMenu(MF_SEPARATOR);
		menu.AppendMenu(MF_STRING, AllPartsId, _T("Everything"));
		if(waves)
		{
			const UINT state = (parts & PartWaves) ? 0 : MF_GRAYED;
			title(_T("Waveforms besides sine"), MF_MENUBARBREAK);
			menu.AppendMenu(MF_SEPARATOR);
			for(UINT wave = 1; wave < OFM8Patch::NumWaves; wave++)
			{
				if((waves >> wave) & 1)
					menu.AppendMenu(MF_STRING | state | (((mask >> wave) & 1) ? MF_CHECKED : 0), WaveId + wave, WaveNames[wave]);
			}
			menu.AppendMenu(MF_SEPARATOR);
			if(&mask == &WaveMask)
				menu.AppendMenu(MF_STRING | state, UsualId, _T("Gentle ones"));
			menu.AppendMenu(MF_STRING | state, AllWavesId, _T("All"));
			menu.AppendMenu(MF_STRING | state, SineOnlyId, _T("Only sine"));
		}
		const UINT picked = menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_RETURNCMD | TPM_NONOTIFY, button.left, button.bottom, &owner);
		if(!picked)
			return;
		if(picked >= PartId && picked < PartId + items.size())
			parts ^= items[picked - PartId].part;
		else if(picked == AllPartsId)
			parts = AllParts;
		else if(picked > WaveId && picked < WaveId + OFM8Patch::NumWaves)
			mask ^= 1u << (picked - WaveId);
		else if(picked == UsualId)
			mask = (mask & ~waves) | (DefaultWaves & waves);
		else if(picked == AllWavesId)
			mask |= waves & AllWaves;
		else if(picked == SineOnlyId)
			mask &= ~waves;
		SaveChoices();
	}
}

inline constexpr const TCHAR *MixTooltip = _T("What the Random button may change and which waveforms it may use. The rest stays as it is.");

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
