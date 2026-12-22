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
#include "../soundlib/RandomModes.h"
#include <functional>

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
	CurrentMode = static_cast<Mode>(std::clamp<int>(settings.Read<int32>(U_("Random"), U_("Mode"), 0), 0, static_cast<int>(Mode::Hybrid)));
	Strength = std::clamp<int>(settings.Read<int32>(U_("Random"), U_("Strength"), 100), 0, 100);
	ChosenOperators = std::clamp<int>(settings.Read<int32>(U_("Random"), U_("Operators"), 0), 0, static_cast<int>(OFM8Patch::Operators));
	ChosenKind = std::clamp(settings.Read<int32>(U_("Random"), U_("Kind"), Any), static_cast<int32>(Any), static_cast<int32>(Wild));
	Parts = settings.Read<uint32>(U_("Random"), U_("Parts"), AllParts) & AllParts;
	PSGParts = settings.Read<uint32>(U_("Random"), U_("PSGParts"), AllParts) & AllParts;
	WaveMask = settings.Read<uint32>(U_("Random"), U_("Waveforms"), DefaultWaves) & AllWaves;
	OPLWaveMask = settings.Read<uint32>(U_("Random"), U_("OPLWaveforms"), AllOPLWaves) & AllOPLWaves;
}

inline void SaveChoices()
{
	auto &settings = theApp.GetSettings();
	settings.Write<int32>(U_("Random"), U_("Mode"), static_cast<int32>(CurrentMode));
	settings.Write<int32>(U_("Random"), U_("Strength"), Strength);
	settings.Write<int32>(U_("Random"), U_("Operators"), ChosenOperators);
	settings.Write<int32>(U_("Random"), U_("Kind"), ChosenKind);
	settings.Write<uint32>(U_("Random"), U_("Parts"), Parts);
	settings.Write<uint32>(U_("Random"), U_("PSGParts"), PSGParts);
	settings.Write<uint32>(U_("Random"), U_("Waveforms"), WaveMask);
	settings.Write<uint32>(U_("Random"), U_("OPLWaveforms"), OPLWaveMask);
}

// Панель настроек кнопки Random под кнопкой button (в координатах owner): что можно
// менять и какие формы волны брать (waves — те, что есть у синтезатора). Кнопка
// Random на панели посылает owner команду randomCommand.
using Capture = std::function<bool(bool)>;
inline bool Ready(bool haveDonor)
{
	if(!Strength)
		return false;
	if(CurrentMode != Mode::Hybrid || haveDonor)
		return true;
	AfxMessageBox(_T("Hybrid needs a second instrument of the same type. Open Random options on that instrument and click Capture B."), MB_ICONINFORMATION);
	return false;
}

using Voice = std::vector<uint8>;
enum class Engine { OPN, OPM, OPZ, OPL2, OPL4, OFM8, SN, AY, Count };
struct Browser
{
	Engine engine;
	std::function<Voice()> current;
	std::function<void(const Voice &)> recall;
};

void Record(Engine engine, Voice before, Voice after);

// The editor rejects silent candidates before preparing undo or publishing a patch.
template<typename Try>
void Generate(const Browser &browser, Try attempt)
{
	const auto before = browser.current();
	if(before.empty())
		return;
	for(int tries = 0; tries < 6; tries++)
	{
		attempt();
		const auto after = browser.current();
		if(before != after)
		{
			Record(browser.engine, before, after);
			break;
		}
	}
}

void ShowOptions(CWnd &owner, CRect button, UINT randomCommand, uint32 waves, bool psg, Capture capture, Browser browser, uint32 &mask = WaveMask);

inline constexpr const TCHAR *OptionsTooltip = _T("Random mode, strength, history, favorites and locks");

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
