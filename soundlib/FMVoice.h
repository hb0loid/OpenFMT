/*
 * FMVoice.h
 * ---------
 * Purpose: Chip-neutral FM voice, the meeting point for converting instruments between FM chips
 * Notes  : Голос хранится в физических величинах: отношение частот, ослабление в
 *          дБ, время атаки и скорости спада в дБ/с. У каждого чипа своя пара
 *          функций «в голос» и «из голоса», поэтому новый чип подключается одной
 *          такой парой и сразу переводится во все остальные.
 *          Времена огибающей у чипов измерены рендерами наших же эмуляторов
 *          (OPL — Opal, YM2612/YM2151 — ymfm), нота C-5, KSR/KS выключены:
 *            атака до -3 дБ  OPL 0,665 с · 2^-(R-2)   YM2612 2,095 с · 2^-(R-4)/2   YM2151 1,795 с · 2^-(R-4)/2
 *            спад, дБ/с       OPL 5,69 · 2^(R-2)       YM2612 2,025 · 2^(R-4)/2      YM2151 2,128 · 2^(R-4)/2
 *            отпускание, дБ/с OPL 5,69 · 2^(R-2)       YM2612 2,841 · 2^(R-2)        YM2151 2,982 · 2^(R-2)
 *          Глубина модуляции при одном и том же TL у всех трёх одинакова (доля
 *          гармоник совпала до 0,4 дБ), а несущая без ослабления звучит на
 *          -17,5 / -15,1 / -11,5 дБ — это учитывается уровнем несущих.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "FMConvert.h"
#include "OPL.h"
#include <limits>

OPENMPT_NAMESPACE_BEGIN

namespace FMVoice
{

enum Chip { ChipOPL = 0, ChipOPN2, ChipOPM, ChipCount };

struct EnvelopeModel
{
	double attackSec, attackShift;  // атака: attackSec · 2^-((R - attackShift) / attackPerOctave)
	double attackPerOctave;
	double decayDbs, decayShift, decayPerOctave;  // спад и второй спад
	double releaseDbs, releaseShift;               // отпускание (шаг — октава)
	double carrierDb;                              // несущая с TL 0
};

inline constexpr EnvelopeModel Models[ChipCount] =
{
	{0.665, 2, 1, 5.69, 2, 1, 5.69, 2, -17.54},   // OPL: скорости 0-15
	{2.095, 4, 2, 2.025, 4, 2, 2.841, 2, -15.05}, // YM2612: атака/спад 0-31, отпускание 0-15
	{1.795, 4, 2, 2.128, 4, 2, 2.982, 2, -11.53}, // YM2151
};
inline constexpr int MaxRate[ChipCount] = {15, 31, 31};
inline constexpr double Infinite = std::numeric_limits<double>::infinity();

struct Operator
{
	double ratio = 1.0;          // множитель частоты (0,5 = MUL 0)
	int detune = 0;              // DT1 в кодах YM2612/YM2151 (0-7)
	double levelDb = 0.0;        // ослабление, дБ (TL · 0,75)
	int keyScale = 0;            // ускорение огибающей к верху, как KS 0-3
	double attackSec = 0.0;      // до -3 дБ; 0 — мгновенно, Infinite — никогда
	double decayDbs = 0.0;       // спад до уровня удержания, дБ/с
	double sustainDb = 0.0;      // уровень удержания, дБ ниже пика
	double sustainDbs = 0.0;     // спад после уровня удержания (0 — держит)
	double releaseDbs = 0.0;     // после отпускания клавиши
	bool tremolo = false;        // оператор слушает LFO по громкости
	uint8 waveform = 0;          // 0 — синус; у OPL ещё 1-7
	bool silent = false;         // оператор не звучит и ни на что не влияет
};

struct Voice
{
	int algorithm = 7;           // нумерация YM2612/YM2151
	int feedback = 0;            // 0-7, у первого оператора
	std::array<Operator, 4> ops;
	double vibratoCents = 0.0;   // вибрато всего голоса
	double tremoloDb = 0.0;
	double lfoHz = 0.0;          // 0 — LFO чипа не задаётся
	bool IsCarrier(int op) const { return (FMConvert::CarrierMask[algorithm & 7] >> op) & 1; }
};

// Что не перенеслось.
enum Loss : uint8
{
	LostNothing = 0,
	LostWaveform = 1,  // у YM2612/YM2151 только синус
	LostKSL = 2,       // нет ослабления к верху клавиатуры
};

inline double AttackTime(Chip chip, int rate)
{
	const auto &m = Models[chip];
	if(rate <= 0)
		return Infinite;
	if(rate >= MaxRate[chip])
		return 0.0;
	return m.attackSec * std::exp2(-(rate - m.attackShift) / m.attackPerOctave);
}
inline double DecaySpeed(Chip chip, int rate)
{
	const auto &m = Models[chip];
	return rate <= 0 ? 0.0 : m.decayDbs * std::exp2((rate - m.decayShift) / m.decayPerOctave);
}
inline double ReleaseSpeed(Chip chip, int rate)
{
	const auto &m = Models[chip];
	if(chip == ChipOPL && rate <= 0)
		return 0.0;  // у OPL отпускание 0 — звук не гаснет
	return m.releaseDbs * std::exp2(rate - m.releaseShift);
}

// Ближайшая скорость по логарифму времени (0 и максимум — особые значения).
template<typename F>
inline int NearestRate(double value, int lo, int hi, F &&f)
{
	int best = lo;
	double bestDistance = Infinite;
	for(int r = lo; r <= hi; r++)
	{
		const double v = f(r);
		double distance;
		if(value == v)
			distance = 0;
		else if(value <= 0 || v <= 0 || std::isinf(value) || std::isinf(v))
			distance = Infinite;
		else
			distance = std::abs(std::log(v / value));
		if(distance < bestDistance)
		{
			bestDistance = distance;
			best = r;
		}
	}
	return best;
}

// OPL: модулятор и несущая. FM-пара ложится в алгоритм 4 (1→2, 3→4), сложение —
// в алгоритм 7; операторы 3 и 4 молчат.
inline Voice FromOPL(const OPLPatch &patch)
{
	static constexpr double oplMul[16] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15};
	Voice v;
	v.algorithm = (patch[10] & OPL::CONNECTION_BIT) ? 7 : 4;
	v.feedback = (patch[10] & OPL::FEEDBACK_MASK) >> 1;
	bool vibrato = false, tremolo = false;
	for(int o = 0; o < 2; o++)
	{
		Operator &op = v.ops[o];
		const uint8 flags = patch[0 + o];
		op.ratio = oplMul[flags & OPL::MULTIPLE_MASK];
		op.keyScale = (flags & OPL::KSR) ? 2 : 0;  // KSR даёт полный код клавиши, как KS 2
		op.levelDb = (patch[2 + o] & OPL::TOTAL_LEVEL_MASK) * 0.75;
		const int ar = patch[4 + o] >> 4, dr = patch[4 + o] & 0x0F, sl = patch[6 + o] >> 4, rr = patch[6 + o] & 0x0F;
		op.attackSec = AttackTime(ChipOPL, ar);
		op.decayDbs = DecaySpeed(ChipOPL, dr);
		op.sustainDb = sl * 3.0;
		op.releaseDbs = ReleaseSpeed(ChipOPL, rr);
		// Без флага удержания OPL после уровня удержания уходит дальше со
		// скоростью отпускания.
		op.sustainDbs = (flags & OPL::SUSTAIN_ON) ? 0.0 : op.releaseDbs;
		op.tremolo = (flags & OPL::TREMOLO_ON) != 0;
		op.waveform = patch[8 + o] & 0x07;
		vibrato |= (flags & OPL::VIBRATO_ON) != 0;
		tremolo |= op.tremolo;
	}
	for(int o = 2; o < 4; o++)
	{
		v.ops[o] = v.ops[o - 2];
		v.ops[o].silent = true;
	}
	// LFO OPL: вибрато 7 центов на 6,07 Гц, тремоло 1 дБ на 3,7 Гц.
	if(vibrato)
	{
		v.vibratoCents = 7.0;
		v.lfoHz = 6.07;
	}
	if(tremolo)
	{
		v.tremoloDb = 1.0;
		if(!vibrato)
			v.lfoHz = 0.0;  // LFO YM2612 по умолчанию (~4 Гц) и так близко к 3,7 Гц
	}
	return v;
}

inline uint8 OPLLosses(const OPLPatch &patch)
{
	uint8 lost = LostNothing;
	for(int o = 0; o < 2; o++)
	{
		if(patch[8 + o] & 0x07)
			lost |= LostWaveform;
		if(patch[2 + o] & OPL::KSL_MASK)
			lost |= LostKSL;
	}
	return lost;
}

// В патч YM2612 (opm = false) или YM2151. sourceChip — чей уровень несущих взять за образец.
inline void ToOPN(const Voice &v, Chip sourceChip, bool opm, OPN2Patch &patch, FMLfo &lfo)
{
	const Chip chip = opm ? ChipOPM : ChipOPN2;
	patch.fill(0);
	patch[0] = static_cast<uint8>((v.algorithm & 7) | ((v.feedback & 7) << 3));
	const double carrierShift = Models[chip].carrierDb - Models[sourceChip].carrierDb;
	for(int o = 0; o < 4; o++)
	{
		const Operator &op = v.ops[o];
		uint8 *reg = &patch[1 + o * 7];
		int mul = 0;
		double best = Infinite;
		for(int m = 0; m < 16; m++)
		{
			const double d = std::abs(std::log((m ? m : 0.5) / op.ratio));
			if(d < best)
			{
				best = d;
				mul = m;
			}
		}
		reg[0] = static_cast<uint8>(((op.detune & 7) << 4) | mul);
		double level = op.levelDb + (v.IsCarrier(o) ? carrierShift : 0.0);
		reg[1] = op.silent ? uint8(127) : static_cast<uint8>(std::clamp<long>(std::lround(level / 0.75), 0, 127));
		const int ar = NearestRate(op.attackSec, 0, 31, [&](int r) { return AttackTime(chip, r); });
		reg[2] = static_cast<uint8>(((op.keyScale & 3) << 6) | ar);
		const int d1r = NearestRate(op.decayDbs, 0, 31, [&](int r) { return DecaySpeed(chip, r); });
		reg[3] = static_cast<uint8>((op.tremolo ? 0x80 : 0) | d1r);
		reg[4] = static_cast<uint8>(NearestRate(op.sustainDbs, 0, 31, [&](int r) { return DecaySpeed(chip, r); }));
		const int d1l = std::clamp<int>(static_cast<int>(std::lround(op.sustainDb / 3.0)), 0, 15);
		const int rr = NearestRate(op.releaseDbs, 0, 15, [&](int r) { return ReleaseSpeed(chip, r); });
		reg[5] = static_cast<uint8>((d1l << 4) | rr);
		reg[6] = 0;
	}
	// LFO сначала в шкале YM2612, затем, если нужно, теми же правилами в YM2151.
	lfo = DefaultFMLfo;
	lfo[FMLfoAMS] = static_cast<uint8>(FMConvert::NearestIndex(v.tremoloDb, FMConvert::OPN2AmsDb));
	lfo[FMLfoFMS] = static_cast<uint8>(FMConvert::NearestIndex(v.vibratoCents, FMConvert::OPN2FmsCents));
	if(v.lfoHz > 0)
	{
		lfo[FMLfoFlags] |= FMLfoSetChip;
		lfo[FMLfoRate] = FMConvert::OPN2RateForHz(v.lfoHz);
	}
	if(opm)
		FMConvert::ConvertLfo(lfo, true);
}

// Инструмент OPL в сэмпле — на YM2612 или YM2151. Возвращает потери.
inline uint8 ConvertOPLSample(ModSample &sample, bool opm)
{
	if(!sample.uFlags[CHN_ADLIB] || sample.isOPN2 || sample.psg)
		return LostNothing;
	const OPLPatch opl = sample.adlib;
	const Voice voice = FromOPL(opl);
	ToOPN(voice, ChipOPL, opm, sample.opn2, sample.fmLfo);
	sample.isOPN2 = true;
	sample.isOPM = opm;
	return OPLLosses(opl);
}

}  // namespace FMVoice

OPENMPT_NAMESPACE_END
