/*
 * FMToOFM8.h
 * ----------
 * Purpose: Convert YM2612, YM2151, YM2414 and OPL instruments to OFM8.
 * Notes  : Подбора здесь нет: у OFM8 есть всё, чем эти чипы играют, — переводятся
 *          сами величины. Скорости огибающей даны на ноте C-5.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "FMConvert.h"
#include "FMVoice.h"
#include "OFM8Patch.h"

OPENMPT_NAMESPACE_BEGIN

namespace FMToOFM8
{

// Код клавиши YM на C-5 — с долей, чтобы ступени менялись на своих нотах, — и добавка скорости при KS.
inline double YMKeyRate(bool opm, int keyScale)
{
	return (opm ? 15.3 : 14.4) / (1 << (3 - (keyScale & 3)));
}

// Скорость чипа rate (0–63 без добавки) в единицах патча.
inline uint8 Rate(int rate, double keyRate)
{
	if(rate <= 0)
		return 0;
	return static_cast<uint8>(std::clamp<long>(std::lround(4.0 * std::min(63.0, rate + keyRate)), 1, 254));
}

// Отношение частот: ближайшее значение, остаток — в расстройку.
inline void SetRatio(OFM8Patch::Operator &op, double ratio)
{
	op.ratio = static_cast<uint16>(std::clamp<long>(std::lround(ratio * OFM8Patch::RatioUnity), 1, 65535));
	op.detune = static_cast<int16>(std::clamp<long>(std::lround(op.detune + 120000.0 * std::log2(ratio * OFM8Patch::RatioUnity / op.ratio)), -12000, 12000));
}

// Detune 1 чипов YM — прибавка к шагу фазы, растущая медленнее высоты. Она
// раскладывается на постоянную и пропорциональную части по C-4 и C-6.
inline void SetDetune(OFM8Patch::Operator &op, int detune, bool opm)
{
	static constexpr uint8 Low[4] = {0, 1, 3, 5}, High[4] = {0, 3, 7, 10};  // коды клавиши 11 и 19
	const double unit = (opm ? 3579545.0 / 64.0 : 7670454.0 / 144.0) / 1048576.0;
	const double low = Low[detune & 3] * unit, high = High[detune & 3] * unit;
	const double slope = (high - low) / (523.2511 - 130.8128), base = low - slope * 130.8128;
	const double sign = (detune & 4) ? -1.0 : 1.0;
	op.beat = static_cast<int16>(std::lround(sign * base * 100.0));
	op.detune = static_cast<int16>(std::lround(120000.0 * std::log2(1.0 + sign * slope)));
}

inline constexpr uint8 Full = OFM8Patch::MaxLevel;
// Обратная связь 1–7: сумма двух отсчётов на 7 качает фазу вдвое слабее полной связи.
inline uint8 Feedback(int feedback) { return feedback ? static_cast<uint8>(Full - 8 * (8 - feedback)) : uint8(0); }

inline int8 GainUnits(double db) { return static_cast<int8>(std::clamp<long>(std::lround(db * 4.0), -127, 127)); }

inline bool CanConvert(const ModSample &sample)
{
	if(!sample.uFlags[CHN_ADLIB] || sample.psg || sample.ofm8)
		return false;
	// Один оператор третьего канала YM2612 — не голос, а часть чужого.
	return !(sample.isOPN2 && !sample.isOPM && (sample.fmLfo[FMLfoFlags] & FMLfoExt3Mask));
}

inline OFM8Patch FromYM(const ModSample &sample)
{
	static constexpr uint8 Waves[8] = {OFM8Patch::WaveSine, OFM8Patch::WaveSine2, OFM8Patch::WaveHalfSine, OFM8Patch::WaveHalfSine2,
		OFM8Patch::WaveEvenSine, OFM8Patch::WaveEvenSine2, OFM8Patch::WaveEvenAbsSine, OFM8Patch::WaveEvenAbsSine2};
	// Модуляторы каждого оператора (бит 0 — оператор 1) для восьми алгоритмов.
	static constexpr uint8 Inputs[8][4] =
	{
		{0, 1, 2, 4}, {0, 0, 3, 4}, {0, 0, 2, 5}, {0, 1, 0, 6},
		{0, 1, 0, 4}, {0, 1, 1, 1}, {0, 1, 0, 0}, {0, 0, 0, 0},
	};
	OFM8Patch patch;
	const bool opm = sample.isOPM, opz = sample.isOPZ;
	const auto &reg = sample.opn2;
	const uint8 algorithm = reg[0] & 7;
	const bool oplVolume = HasOplVolume(sample.fmOplVolume), oplKsl = HasOplKsl(sample.fmOplKsl);
	patch.gain = GainUnits(opm ? 3.52 : 0.0);
	patch.clock = opm ? OFM8Patch::ClockYM2151 : OFM8Patch::ClockYM2612;
	patch.flags = OFM8Patch::SteppedRates;
	for(size_t i = 0; i < 4; i++)
	{
		const uint8 *r = &reg[1 + i * 7];
		auto &op = patch.ops[i];
		const int keyScale = r[2] >> 6;
		const double keyRate = YMKeyRate(opm, keyScale);
		const int mul = r[0] & 15, fine = opz ? (sample.opz[i] & 15) : 0;
		const bool fixed = opz && (r[2] & 0x20);
		const uint8 *track = &sample.opzTrack[i * 4];
		const double semitones = static_cast<int8>(track[1]) + static_cast<int16>(track[2] | (track[3] << 8)) / 128.0;
		if(!fixed)
			SetDetune(op, (r[0] >> 4) & 7, opm);
		if(fixed && track[0] != OPZTrackNote)
		{
			const double hz = track[0] == OPZTrackFixedNote ? 440.0 * std::exp2((semitones - 57.0) / 12.0)
				: static_cast<double>(((mul ? mul << 4 : 8) | fine) << ((r[0] >> 4) & 7));
			op.flags |= OFM8Patch::OpFixed;
			op.fixedHz = static_cast<uint32>(std::clamp(hz * 100.0, 0.0, 2000000.0) + 0.5);
		} else if(fixed)
		{
			SetRatio(op, std::exp2(semitones / 12.0));
		} else
		{
			SetRatio(op, (mul ? mul : 0.5) * (1.0 + fine / 16.0) * (opm ? FMConvert::OPMDt2Ratio[r[4] >> 6] : 1.0));
		}
		op.wave = opz ? Waves[(sample.opz[i] >> 4) & 7] : uint8(OFM8Patch::WaveSine);
		op.level = r[1] & 127;
		op.attack = ((r[2] & 31) == 31) ? OFM8Patch::InstantRate : Rate((r[2] & 31) * 2, keyRate);
		op.decay = Rate((r[3] & 31) * 2, keyRate);
		op.sustainRate = Rate((r[4] & 31) * 2, keyRate);
		op.release = Rate((r[5] & 15) * 4 + 2, keyRate);
		op.sustain = static_cast<uint8>((r[5] >> 4) == 15 ? 124 : (r[5] >> 4) * 4);
		op.rateScale = static_cast<uint8>(2 << keyScale);
		if(r[3] & 0x80)
			op.flags |= OFM8Patch::OpTremolo;
		if(!opm && (r[6] & 8))
			op.envShape = r[6] & 15;
		if(opz)
		{
			op.envShift = sample.opz[4 + i] >> 6;
			if(const int reverb = sample.opz[4 + i] & 15; reverb)
				op.reverb = std::min(Rate(reverb * 4 + 2, keyRate), op.release);
		}
		if(oplKsl && sample.fmOplKsl[i])
		{
			op.levelScale = sample.fmOplKsl[i];
			op.scaleOffset = static_cast<int8>(std::clamp(OplKslOffset(sample.fmOplKsl, i) / 2, -127, 127));
		}
		for(size_t src = 0; src < 4; src++)
			if(Inputs[algorithm][i] & (1u << src))
				op.input[src] = Full;
		const bool carrier = (FMConvert::CarrierMask[algorithm] & (1u << i)) != 0;
		if(carrier)
			op.output = Full;
		if(oplVolume && sample.fmOplVolume[i + 1] <= 63)
		{
			// Голос, переведённый с OPL, помнит, чья громкость правила его операторы.
			const uint8 law = sample.fmOplVolume[0];
			const bool modulator = (law & (1u << i)) != 0 && !(law & 0x10);
			op.flags |= modulator ? OFM8Patch::OpCutoff : OFM8Patch::OpVolume;
			if(!(law & FMOplVolumeLog) || modulator)
				op.volumeLevel = sample.fmOplVolume[i + 1];
		} else if(carrier)
		{
			op.flags |= OFM8Patch::OpVolume;
		}
	}
	patch.ops[0].input[0] = Feedback((reg[0] >> 3) & 7);

	// LFO: у чипа один на высоту и громкость, здесь два одинаковых.
	const auto &lfo = sample.fmLfo;
	const bool setsChip = (lfo[FMLfoFlags] & FMLfoSetChip) != 0;
	double hz, cents, db;
	if(opm)
	{
		static constexpr uint8 LfoWaves[4] = {OFM8Patch::LfoSaw, OFM8Patch::LfoSquare, OFM8Patch::LfoTriangle, OFM8Patch::LfoNoise};
		hz = setsChip ? FMConvert::OPMLfoHz(lfo[FMLfoRate]) : 0.0;
		cents = FMConvert::OPMPmsCents[lfo[FMLfoFMS] & 7] * (setsChip ? (lfo[FMLfoPMD] & 127) : 127) / 127.0;
		db = FMConvert::OPMAmsDb[lfo[FMLfoAMS] & 3] * (setsChip ? (lfo[FMLfoAMD] & 127) : 127) / 127.0;
		patch.pitchLfoWave = patch.ampLfoWave = LfoWaves[setsChip ? (lfo[FMLfoWave] & 3) : 0];
		if(!(lfo[FMLfoFlags] & FMLfoFollowOPN2))
			patch.flags |= OFM8Patch::LfoOPMUnits;
	} else
	{
		hz = FMConvert::OPN2LfoHz[setsChip ? (lfo[FMLfoRate] & 7) : 0];
		cents = FMConvert::OPN2FmsCents[lfo[FMLfoFMS] & 7];
		db = FMConvert::OPN2AmsDb[lfo[FMLfoAMS] & 3];
		patch.flags |= OFM8Patch::FnumSlides | OFM8Patch::ClipVoice;
	}
	patch.pitchLfoRate = patch.ampLfoRate = static_cast<uint16>(std::lround(hz * 100.0));
	patch.pitchLfoDepth = static_cast<uint16>(std::lround(cents * 10.0));
	patch.ampLfoDepth = static_cast<uint16>(std::lround(db * 100.0));
	return patch;
}

inline OFM8Patch FromOPL(const ModSample &sample)
{
	OFM8Patch patch;
	const bool fourOp = sample.oplPair != nullptr;
	const std::array<OPLPatch, 2> regs = {sample.adlib, fourOp ? *sample.oplPair : OPLPatch{}};
	patch.clock = OFM8Patch::ClockOPL3;
	patch.gain = GainUnits(-2.49);
	patch.flags = OFM8Patch::SteppedRates;
	const uint8 opll = regs[0][11] & OPLReleaseOPLLSustain;
	for(size_t i = 0; i < (fourOp ? 4u : 2u); i++)
	{
		static constexpr double Mul[16] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15};
		const auto &p = regs[i / 2];
		const size_t k = i & 1;
		auto &op = patch.ops[i];
		const uint8 flags = p[k];
		const bool ksr = (flags & OPL::KSR) != 0;
		// Номер клавиши OPL на C-5 — 7, две ступени на октаву; без KSR он делится на четыре.
		const double keyRate = ksr ? 7.4 : 1.715;
		SetRatio(op, Mul[flags & OPL::MULTIPLE_MASK]);
		op.wave = p[8 + k] & 7;
		op.level = p[2 + k] & OPL::TOTAL_LEVEL_MASK;
		op.levelScale = p[2 + k] >> 6;
		const int ar = p[4 + k] >> 4, dr = p[4 + k] & 15, sl = p[6 + k] >> 4, rr = p[6 + k] & 15;
		op.attack = ar == 15 ? OFM8Patch::InstantRate : Rate(ar * 4, keyRate);
		op.decay = Rate(dr * 4, keyRate);
		op.sustain = static_cast<uint8>(sl == 15 ? 124 : sl * 4);
		op.sustainRate = (flags & OPL::SUSTAIN_ON) ? uint8(0) : Rate(rr * 4, keyRate);
		int release = sample.oplExtra[i] == OPLReleaseKeep ? rr : (sample.oplExtra[i] & 15);
		if(opll == OPLReleaseOPLL || opll == OPLReleaseOPLLSustain)
			release = k == 0 ? 0 : opll == OPLReleaseOPLLSustain ? 5 : (flags & OPL::SUSTAIN_ON) ? rr : 7;
		op.release = Rate(release * 4, keyRate);
		op.rateScale = ksr ? 8 : 2;
		op.flags = static_cast<uint8>(((flags & OPL::VIBRATO_ON) ? OFM8Patch::OpVibrato : 0) | ((flags & OPL::TREMOLO_ON) ? OFM8Patch::OpTremolo : 0));
	}
	const uint8 out = static_cast<uint8>(Full - std::min<uint8>(sample.oplExtra[4], Full - 1));
	const bool first = regs[0][10] & OPL::CONNECTION_BIT, second = fourOp && (regs[1][10] & OPL::CONNECTION_BIT);
	auto &ops = patch.ops;
	ops[0].input[0] = Feedback((regs[0][10] & OPL::FEEDBACK_MASK) >> 1);
	if(!fourOp)
	{
		if(first)
			ops[0].output = out;
		else
			ops[1].input[0] = Full;
		ops[1].output = out;
	} else
	{
		// Как у Furnace: бит первой половины отцепляет оператор 1, второй — делит голос.
		if(!first && !second)
			ops[1].input[0] = ops[2].input[1] = ops[3].input[2] = Full;
		else if(first && !second)
			ops[0].output = out, ops[2].input[1] = ops[3].input[2] = Full;
		else if(!first)
			ops[1].input[0] = ops[3].input[2] = Full, ops[1].output = out;
		else
			ops[0].output = ops[2].output = out, ops[2].input[1] = Full;
		ops[3].output = out;
	}
	// Громкость канала правит уровень несущих, cutoff — уровень модуляторов.
	for(size_t i = 0; i < (fourOp ? 4u : 2u); i++)
	{
		const bool carrier = ops[i].output != 0;
		ops[i].flags |= carrier ? OFM8Patch::OpVolume : OFM8Patch::OpCutoff;
		if(!carrier || !(regs[0][11] & OPLFurnaceLogVolume))
			ops[i].volumeLevel = ops[i].level;
	}
	patch.pitchLfoWave = patch.ampLfoWave = OFM8Patch::LfoTriangle;
	patch.pitchLfoRate = 607;
	patch.pitchLfoDepth = 70;
	patch.ampLfoRate = 370;
	patch.ampLfoDepth = 112;
	return patch;
}

inline auto SourceChip(const ModSample &sample)
{
	return sample.isOPN2 ? (sample.isOPZ ? ChipOPZ : sample.isOPM ? ChipOPM : ChipOPN2) : ChipOPL;
}

// Переводит инструмент так, чтобы при нынешних громкостях чипов песни он звучал одинаково.
inline bool Convert(ModSample &sample, const std::array<uint16, ChipKinds> &chipVolume)
{
	if(!CanConvert(sample))
		return false;
	OFM8Patch patch = sample.isOPN2 ? FromYM(sample) : FromOPL(sample);
	const double source = chipVolume[SourceChip(sample)];
	const double target = chipVolume[ChipOFM8];
	if(source > 0.0 && target > 0.0)
		patch.gain = GainUnits(patch.gain * 0.25 + 20.0 * std::log10(source / target));
	const auto macros = sample.fmMacros;
	const auto pitchMacros = PitchMacros(sample.fmMacroSet);
	const uint8 mute = sample.fmOpMute;
	patch.locked = sample.fmOpLock;
	if(sample.linearVolume)
	{
		// Линейная громкость остаётся линейной и на выходные операторы ложится целиком.
		patch.volumeLaw = OFM8Patch::VolumeLinear;
		for(auto &op : patch.ops)
			if(op.output)
				op.flags &= ~OFM8Patch::OpVolume;
		sample.linearVolume = false;
	}
	sample.SetAdlib(true);
	sample.fmMacros = macros;
	sample.fmMacroSet = pitchMacros;
	sample.fmOpMute = mute;
	sample.fmLfo = DefaultFMLfo;
	sample.ofm8 = std::make_shared<const OFM8Patch>(patch);
	return true;
}

}  // namespace FMToOFM8

OPENMPT_NAMESPACE_END
