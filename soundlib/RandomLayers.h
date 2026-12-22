/*
 * RandomLayers.h
 * --------------
 * Purpose: Random instruments made of two voices: OPL with four operators and OFM8.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "FMToOFM8.h"
#include "OPL.h"
#include "RandomSound.h"

OPENMPT_NAMESPACE_BEGIN

namespace RandomSound
{

// Четыре оператора OPL: два родственных голоса вместе, второй тише.
inline std::array<OPLPatch, 2> LayeredOPL(int kind)
{
	auto &random = Random();
	const auto quieter = [](uint8 &level, int steps) { level = static_cast<uint8>(std::min((level & OPL::TOTAL_LEVEL_MASK) + steps, 63) | (level & OPL::KSL_MASK)); };
	OPLPatch first = random.OPL2(kind, true), second = random.OPL2(kind, true, !random.OneIn(3));
	quieter(first[3], 4);
	quieter(second[3], random.Int(4, 14));
	second[10] = OPL::CONNECTION_BIT;
	return {first, second};
}


// Голос выбранного вида — один или два четырёхоператорных слоя того же вида.
inline OFM8Patch LayeredOFM8(int kind)
{
	auto &random = Random();
	const bool drum = kind >= Kick, wide = !drum && kind != Bass;
	ModSample sample;
	sample.Initialize(MOD_TYPE_MPT);
	sample.uFlags.set(CHN_ADLIB);
	sample.isOPN2 = true;
	sample.opn2 = random.YM(kind, false);
	OFM8Patch first = FMToOFM8::FromYM(sample);
	random.Waves(first, kind);
	// Same voice in chorus, a related variation, or an independent voice
	// from the same instrument family. Keep the lower register centred.
	const bool layered = wide || random.OneIn(2);
	const bool chorus = layered && !drum && random.OneIn(3);
	OFM8Patch second = first;
	if(layered && !chorus)
	{
		sample.opn2 = random.YM(kind, false, -1, random.OneIn(2));
		second = FMToOFM8::FromYM(sample);
		random.Waves(second, kind);
		// Add an octave above without disturbing the FM ratios within the layer.
		if((kind == Keys || kind == Lead || kind == Strings || kind == Organ) && random.OneIn(3))
		{
			for(int i = 0; i < 4; i++)
				second.ops[i].ratio *= 2;
		}
	}
	const int backing = layered && !chorus ? random.Int(3, 10) : 0;

	OFM8Patch patch;
	const int detune = wide ? random.Int(150, 700) : 0, pan = wide && random.OneIn(2) ? random.Int(8, 28) : 0;
	for(int layer = 0; layer < (layered ? 2 : 1); layer++)
	{
		const OFM8Patch &source = layer ? second : first;
		for(int i = 0; i < 4; i++)
		{
			auto &op = patch.ops[layer * 4 + i];
			op = source.ops[i];
			op.input = {};
			op.envShape = 0;
			for(int from = 0; from < 4; from++)
				op.input[layer * 4 + from] = source.ops[i].input[from];
			op.flags &= static_cast<uint8>(~(OFM8Patch::OpVolume | OFM8Patch::OpCutoff));
			op.detune = static_cast<int16>(op.detune + (layer ? detune : -detune));
			if(!op.output)
				continue;
			op.pan = static_cast<int8>(layer ? pan : -pan);
			// Два слоя вместе — не громче одного; непохожий — чуть позади.
			if(layered)
				op.level = static_cast<uint8>(std::min<int>(op.level + 4 + (layer ? backing : 0), OFM8Patch::MaxLevel));
		}
	}
	if(random.HasVibrato(kind))
	{
		patch.pitchLfoDepth = static_cast<uint16>(random.Int(30, 120));
		patch.pitchLfoRate = static_cast<uint16>(random.Int(400, 650));
	}
	return patch;
}

}  // namespace RandomSound

OPENMPT_NAMESPACE_END
