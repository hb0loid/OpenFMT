/*
 * YM2612Preset.h
 * Standalone FM preset import for the sample editor.
 */

#pragma once

#include "Snd_defs.h"
#include "../common/FileReader.h"
#include <iosfwd>

OPENMPT_NAMESPACE_BEGIN

enum class YM2612PresetFormat { None, Furnace, DMP, TFI, OPNI, Y12, VGI, OPM };

struct YM2612Preset
{
	OPN2Patch patch;
	std::string name;
	FMLfo lfo = DefaultFMLfo;
	bool opm = false;  // инструмент YM2151, а не YM2612
	bool opz = false;  // инструмент YM2414 (тогда opm тоже стоит)
	OPZExtra opzExtra{};
	OPZTrack opzTrack{};
	std::shared_ptr<const PSGPatch> sequences;  // ModSample::fmMacros
	std::shared_ptr<const FMMacroSet> macros;   // ModSample::fmMacroSet
};

YM2612PresetFormat GetYM2612PresetFormat(std::string_view extension);
std::optional<YM2612Preset> ReadYM2612Preset(FileReader file, YM2612PresetFormat format);
// Сохранение тембра: .fui — все FM-чипы, .tfi — YM2612, .opm — YM2151.
struct ModSample;
bool CanSaveFMPreset(const ModSample &sample, YM2612PresetFormat format);
bool SaveFMPreset(std::ostream &f, const ModSample &sample, const std::string &name, YM2612PresetFormat format);

OPENMPT_NAMESPACE_END

