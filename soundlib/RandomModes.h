// Random instrument modes shared by the FM and PSG editors.
#pragma once

#include "RandomSound.h"

#include <optional>

OPENMPT_NAMESPACE_BEGIN
namespace RandomSound
{

enum class Mode { Classic, Creative, Experimental, Mutation, Hybrid };
inline Mode CurrentMode = Mode::Classic;
inline int Strength = 100;
// Сколько операторов занимает голос OFM8, 0 — сколько выйдет.
inline int ChosenOperators = 0;

// One independent, value-owned donor per compatible chip layout.
struct YMVoice
{
	OPN2Patch patch;
	OPZExtra extra;
	uint8 vibrato;
};
using OPLVoice = std::array<OPLPatch, 2>;
inline std::optional<YMVoice> YMDonors[3];
inline std::optional<OPLVoice> OPLDonors[2];
inline std::optional<OFM8Patch> OFM8Donor;
inline std::optional<PSGPatch> PSGDonors[2];

inline bool Chance(int percent)
{
	return percent >= 100 || Random().Int(1, 100) <= percent;
}

// Discrete changes are made in coherent groups. A crossover keeps material
// from both parents even at full strength when multiple groups are available.
inline uint32 DrawParts(uint32 allowed, int amount, bool crossover = false)
{
	if(!amount || !allowed)
		return 0;
	uint32 result = 0;
	for(uint32 bit = 1; bit <= PartVibrato; bit <<= 1)
		if((allowed & bit) && Chance(amount))
			result |= bit;
	if(!result || (crossover && result == allowed && (allowed & (allowed - 1))))
	{
		uint32 pick = 0;
		int seen = 0;
		for(uint32 bit = 1; bit <= PartVibrato; bit <<= 1)
			if((allowed & bit) && Random().OneIn(++seen))
				pick = bit;
		result ^= pick;
	}
	return result;
}

inline uint32 ActiveParts(uint32 allowed)
{
	if(!Strength)
		return 0;
	if(CurrentMode == Mode::Hybrid)
		return DrawParts(allowed, (Strength * 7 + 9) / 10, true);
	return DrawParts(allowed, CurrentMode == Mode::Mutation ? 100 : Strength);
}

inline int Shift(int value, int range, int low, int high)
{
	if(!Strength)
		return value;
	const int delta = Random().Int(1, (range * Strength + 99) / 100);
	return std::clamp(value + (Random().OneIn(2) ? delta : -delta), low, high);
}

inline void VaryField(uint8 &v, int mask, int shift, int range, int low = 0)
{
	const int value = (v & mask) >> shift;
	v = static_cast<uint8>((v & ~mask) | (Shift(value, range, low, mask >> shift) << shift));
}

// Preserve the fundamental on carriers. Explore new harmonic combinations
// on modulators, with bounded feedback and attenuation.
inline int Harmonic()
{
	static constexpr int ratios[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 13};
	return ratios[Random().Int(0, 10)];
}

inline void VaryYM(OPN2Patch &p, bool explore)
{
	VaryField(p[0], 56, 3, explore ? 5 : 2);
	for(int i = 0; i < 4; i++)
	{
		uint8 *r = &p[1 + 7 * i];
		if(r[1] >= 120)
			continue;
		const bool heard = (Carriers[p[0] & 7] >> i) & 1;
		if(heard && explore && (p[0] & 7) == 7 && i != 3)
			r[0] = static_cast<uint8>((r[0] & 0x70) | Random().Int(1, 5));
		else if(!heard && explore)
			r[0] = static_cast<uint8>((r[0] & 0x70) | Harmonic());
		else if(!heard && Chance(Strength / 2))
			VaryField(r[0], 15, 0, 2);
		r[1] = static_cast<uint8>(Shift(r[1], heard ? 3 : explore ? 20 : 9, 0, 119));
		if(r[2] & 31)
			VaryField(r[2], 31, 0, 4, 1);
		VaryField(r[3], 31, 0, 4);
		VaryField(r[5], 15, 0, 3, 1);
	}
}

inline void VaryOPL(OPLPatch &p, bool explore)
{
	VaryField(p[10], 14, 1, explore ? 5 : 2);
	for(int i = 0; i < 2; i++)
	{
		const bool heard = i || (p[10] & 1);
		if(!i && explore)
			p[i] = static_cast<uint8>((p[i] & 0xf0) | Harmonic());
		else if(!heard && Chance(Strength / 2))
			VaryField(p[i], 15, 0, 2);
		if((p[2 + i] & 63) < 63)
			p[2 + i] = static_cast<uint8>((p[2 + i] & 192) | Shift(p[2 + i] & 63, heard ? 2 : explore ? 14 : 6, 0, 62));
		if(p[4 + i] & 240)
			VaryField(p[4 + i], 240, 4, 2, 1);
		VaryField(p[4 + i], 15, 0, 3);
		VaryField(p[6 + i], 15, 0, 2, 1);
	}
}

inline void VaryOFM8(OFM8Patch &p, bool explore)
{
	for(auto &op : p.ops)
	{
		if(op.level >= OFM8Patch::MaxLevel)
			continue;
		if(!op.output && explore)
			op.ratio = static_cast<uint16>(Harmonic() * OFM8Patch::RatioUnity);
		op.detune = static_cast<int16>(Shift(op.detune, op.output ? 450 : 1200, -12000, 12000));
		op.level = static_cast<uint8>(Shift(op.level, op.output ? 3 : explore ? 18 : 8, 0, 126));
		op.attack = static_cast<uint8>(Shift(op.attack, 24, 1, 255));
		op.decay = static_cast<uint8>(Shift(op.decay, 28, 0, 255));
		op.release = static_cast<uint8>(Shift(op.release, 20, 1, 255));
		for(auto &input : op.input)
			if(input)
				input = static_cast<uint8>(Shift(input, 16, 1, 127));
	}
}

// Match the new contour to the old voice gradually when its routing stays
// intact. Do not interpolate packed flags, frequency ratios or loop indices.
inline uint8 BlendField(uint8 before, uint8 after, int mask, int shift = 0)
{
	const int a = (before & mask) >> shift, b = (after & mask) >> shift;
	const int value = (a * (100 - Strength) + b * Strength + 50) / 100;
	return static_cast<uint8>((after & ~mask) | (value << shift));
}

inline bool Smooth(uint32 parts)
{
	return Strength < 100 && CurrentMode != Mode::Mutation && !(parts & PartScheme);
}

// A new algorithm can leave a very quiet carrier as the only output.
// Retry instead of boosting it. Allow an already quiet voice to stay quiet.
inline bool AudibleYM(const OPN2Patch &old, const OPN2Patch &candidate)
{
	const auto attenuation = [](const OPN2Patch &patch)
	{
		int best = 127;
		for(int op = 0; op < 4; op++)
			if((Carriers[patch[0] & 7] & (1 << op)) && (patch[3 + 7 * op] & 31))
				best = std::min(best, patch[2 + 7 * op] & 127);
		return best;
	};
	const int level = attenuation(candidate);
	// 0.75 dB per step. Keep the existing absolute cutoff at 72 dB.
	return level < 64 || (level < 96 && level <= attenuation(old) + 8);
}

inline void SmoothYM(const OPN2Patch &old, OPN2Patch &result, uint32 parts)
{
	if(!Smooth(parts))
		return;
	for(int i = 1; i < 29; i += 7)
	{
		result[i + 1] = BlendField(old[i + 1], result[i + 1], 127);
		for(int j : {2, 3, 4})
			result[i + j] = BlendField(old[i + j], result[i + j], 31);
		result[i + 5] = BlendField(old[i + 5], result[i + 5], 15);
	}
}

inline void SmoothOPL(const OPLPatch &old, OPLPatch &result, uint32 parts)
{
	if(!Smooth(parts))
		return;
	for(int i : {2, 3})
		result[i] = BlendField(old[i], result[i], 63);
	for(int i = 4; i < 8; i++)
		result[i] = BlendField(old[i], BlendField(old[i], result[i], 15), 240, 4);
}

inline void SmoothOFM8(const OFM8Patch &old, OFM8Patch &result, uint32 parts)
{
	if(!Smooth(parts))
		return;
	for(size_t i = 0; i < result.ops.size(); i++)
	{
		const auto &a = old.ops[i];
		auto &b = result.ops[i];
		for(auto field : {&OFM8Patch::Operator::level, &OFM8Patch::Operator::attack, &OFM8Patch::Operator::decay, &OFM8Patch::Operator::sustainRate, &OFM8Patch::Operator::release, &OFM8Patch::Operator::sustain})
			b.*field = BlendField(a.*field, b.*field, 255);
	}
}

} // namespace RandomSound
OPENMPT_NAMESPACE_END
