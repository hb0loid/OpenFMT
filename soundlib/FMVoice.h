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
	uint8 opzWave = 0;           // форма волны YM2414, если она есть у чипа напрямую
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
	LostWaveform = 1,  // форма волны собрана из синусов (приближённо)
	LostKSL = 2,       // KSL усреднён на середину клавиатуры
	LostRatio = 4,     // гармоника не помещается в множитель YM
	LostAlgorithm = 8, // схемы соединения операторов нет, голос подобран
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

// Формы волны OPL как сумма синусов: кратность частоты и уровень в дБ
// относительно синуса той же высоты. Уровни измерены рендером Opal (до первой
// октавы, один оператор, TL 0): три сильнейшие гармоники каждой формы.
// Форма 7 у Opal — короткие всплески на границе периода, спектр ровный
// (2-6-я гармоники около -20 дБ, основной тон -26 дБ).
struct Partial { double multiple, db; uint8 opzWave = 0; };
inline constexpr Partial OPLWaveParts[8][3] =
{
	{{1, 0.0}, {0, 0}, {0, 0}},                     // синус
	{{1, -6.0}, {2, -12.3}, {4, -26.3}},            // полусинус
	{{2, -6.3}, {4, -20.3}, {6, -27.8}},            // модуль синуса
	{{2, -5.3}, {4, -14.0}, {6, -18.2}},            // импульсы синуса
	{{2, -4.9}, {1, -7.5}, {3, -11.6}},             // синус в чётных полупериодах (OPL3)
	{{1, -7.4}, {3, -11.6}, {4, -12.4}},            // модуль синуса в чётных полупериодах (OPL3)
	{{1, 2.1}, {3, -7.2}, {5, -11.3}},              // меандр (OPL3)
	{{4, -19.8}, {3, -20.6}, {5, -20.8}},           // производный меандр (OPL3)
};

// Ослабление KSL OPL на до первой октавы (таблица Opal: 76 единиц по
// 0,1875 дБ, сдвиг по режиму 1, 2, 0) — среднее по клавиатуре значение.
inline constexpr double OPLKslMiddleDb[4] = {0.0, 7.125, 3.5625, 14.25};

inline Operator MakePartial(const Operator &base, const Partial &part)
{
	Operator op = base;
	op.ratio = base.ratio * part.multiple;
	op.levelDb = base.levelDb - part.db;
	// Синусная составляющая сама по себе; готовая форма YM2414 переносится
	// только вместе с основной частотой (у неё одна составляющая — она сама).
	if(part.opzWave)
		op.opzWave = part.opzWave;
	else if(base.waveform != 0 || part.multiple != 1 || part.db != 0)
		op.opzWave = 0;
	op.waveform = 0;
	return op;
}

// У YM2414 формы OPL 2 и 3 собираются парой операторов с его формами волны
// (подбор по спектру амплитуд идеальных форм, 40 гармоник; уровни как у
// OPLWaveParts — по рендеру Opal, у которого эти формы на 1,15 дБ громче
// идеальных): модуль синуса — Sine² ×2 и Half sine ×2 (расстояние спектра
// 0,02 против 0,35 у двух синусов), импульсы синуса — Half sine² ×2 и
// Alternating² ×4 (0,14 против 0,76). Остальные формы — как у YM2612.
inline constexpr Partial OPZWaveParts[8][3] =
{
	{{1, 0.0}, {0, 0}, {0, 0}},
	{{1, -6.0}, {2, -12.3}, {4, -26.3}},
	{{2, -10.87, 1}, {2, -6.37, 2}, {0, 0}},
	{{2, 2.17, 3}, {4, -11.33, 5}, {0, 0}},
	{{2, -4.9}, {1, -7.5}, {3, -11.6}},
	{{1, -7.4}, {3, -11.6}, {4, -12.4}},
	{{1, 2.1}, {3, -7.2}, {5, -11.3}},
	{{4, -19.8}, {3, -20.6}, {5, -20.8}},
};

// Формы OPL, которые у YM2414 есть один в один: полусинус (OPL 1 = OPZ 2),
// синус в чётных полупериодах (4 = 4) и модуль синуса в чётных полупериодах
// (5 = 6). Остальные (2, 3, 6, 7) собираются из гармоник, как у YM2612.
inline constexpr int8 OPZWaveForOPL[8] = {0, 2, -1, -1, 4, 6, -1, -1};

// OPL: модулятор и несущая. Без форм волны FM-пара ложится в алгоритм 4
// (1→2, 3→4), сложение — в алгоритм 7, операторы 3 и 4 молчат. Форма волны
// собирается из гармоник свободными операторами:
//   несущая в FM-паре — алгоритм 4: две гармоники, у каждой свой модулятор;
//     для формы 4 с быстро затухающим модулятором — алгоритм 5, три гармоники;
//   модулятор в FM-паре — алгоритм 2: две гармоники модулятора на несущую;
//   сложение — алгоритм 7: к каждому оператору по второй гармонике.
// Собирать ли формы волны из гармоник (выключается только для сравнения).
inline bool ApproximateWaveforms = true;

// Один оператор патча. release — своя скорость отпускания (OPLVoiceExtra).
inline Operator ReadOPLOperator(const OPLPatch &patch, int o, uint8 release, bool opz)
{
	static constexpr double oplMul[16] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15};
	Operator op;
	const uint8 flags = patch[0 + o];
	op.ratio = oplMul[flags & OPL::MULTIPLE_MASK];
	op.keyScale = (flags & OPL::KSR) ? 2 : 0;  // KSR даёт полный код клавиши, как KS 2
	op.levelDb = (patch[2 + o] & OPL::TOTAL_LEVEL_MASK) * 0.75 + OPLKslMiddleDb[patch[2 + o] >> 6];
	const int ar = patch[4 + o] >> 4, dr = patch[4 + o] & 0x0F, sl = patch[6 + o] >> 4, rr = patch[6 + o] & 0x0F;
	op.attackSec = AttackTime(ChipOPL, ar);
	op.decayDbs = DecaySpeed(ChipOPL, dr);
	op.sustainDb = sl * 3.0;
	op.releaseDbs = ReleaseSpeed(ChipOPL, release == OPLReleaseKeep ? rr : release & 0x0F);
	// Без флага удержания OPL после уровня удержания уходит дальше со
	// скоростью отпускания.
	op.sustainDbs = (flags & OPL::SUSTAIN_ON) ? 0.0 : ReleaseSpeed(ChipOPL, rr);
	op.tremolo = (flags & OPL::TREMOLO_ON) != 0;
	op.waveform = ApproximateWaveforms ? (patch[8 + o] & 0x07) : 0;
	if(opz && OPZWaveForOPL[patch[8 + o] & 0x07] >= 0)
	{
		op.opzWave = static_cast<uint8>(OPZWaveForOPL[patch[8 + o] & 0x07]);
		op.waveform = 0;
	}
	return op;
}

// LFO OPL: вибрато 7 центов на 6,07 Гц, тремоло 1 дБ на 3,7 Гц.
inline void SetOPLLfo(Voice &v, bool vibrato, bool tremolo)
{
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
}

inline Voice FromOPL(const OPLPatch &patch, bool opz = false, const OPLVoiceExtra &extra = NoOPLVoiceExtra)
{
	Voice v;
	const bool additive = (patch[10] & OPL::CONNECTION_BIT) != 0;
	v.feedback = (patch[10] & OPL::FEEDBACK_MASK) >> 1;
	bool vibrato = false, tremolo = false;
	std::array<Operator, 2> src;
	for(int o = 0; o < 2; o++)
	{
		src[o] = ReadOPLOperator(patch, o, extra[o], opz);
		if(o == 1 || additive)
			src[o].levelDb += extra[4] * 0.75;
		vibrato |= (patch[o] & OPL::VIBRATO_ON) != 0;
		tremolo |= src[o].tremolo;
	}
	// Модулятор с сильной обратной связью (4 и выше) пара операторов YM2414
	// передаёт хуже двух синусов: обратная связь YM действует только на
	// первый оператор пары (замер на 39 патчах с формой 2: при 0-3 лучше
	// 14, хуже ни одного; при 4-7 хуже 10 из 16).
	const auto &modParts = (opz && v.feedback < 4 ? OPZWaveParts : OPLWaveParts)[src[0].waveform];
	const auto &carParts = (opz ? OPZWaveParts : OPLWaveParts)[src[1].waveform];
	const auto silent = [](Operator op) { op.silent = true; return op; };
	if(additive)
	{
		v.algorithm = 7;
		v.ops[0] = MakePartial(src[0], modParts[0]);
		v.ops[1] = MakePartial(src[1], carParts[0]);
		v.ops[2] = src[0].waveform ? MakePartial(src[0], modParts[1]) : silent(src[0]);
		v.ops[3] = src[1].waveform ? MakePartial(src[1], carParts[1]) : silent(src[1]);
	} else if(src[1].waveform)
	{
		// k-я гармоника формы несущей качается модулятором в k раз глубже:
		// sin(k(wt + I sin vt)) = sin(kwt + kI sin vt). Поэтому у каждой из двух
		// гармоник свой модулятор, громче на 20·lg k (алгоритм 4: 1→2, 3→4).
		// Wave 4 has three strong partials. A quiet, rapidly fading modulator
		// can be shared (algorithm 5), freeing an operator for the third one.
		// Shared modulation cannot scale its index for each partial, so keep
		// the independent pairs for sustained/slow modulation and feedback.
		bool shared = src[1].waveform == 4 && src[0].waveform == 0 && !v.feedback
			&& src[0].attackSec == 0.0 && src[0].decayDbs >= DecaySpeed(ChipOPL, 10)
			&& src[0].sustainDb >= 21.0 && src[0].levelDb >= 15.75
			&& src[0].keyScale == 0 && !(patch[2] & OPL::KSL_MASK) && !vibrato && !tremolo;
		for(const auto &part : carParts)
		{
			const double ratio = src[1].ratio * part.multiple;
			shared &= ratio == 0.5 || (ratio >= 1.0 && ratio <= 15.0 && ratio == std::floor(ratio));
		}
		if(shared)
		{
			v.algorithm = 5;
			v.ops[0] = MakePartial(src[0], modParts[0]);
			v.ops[0].levelDb -= 20.0 * std::log10(carParts[0].multiple);
			for(int i = 0; i < 3; i++)
				v.ops[i + 1] = MakePartial(src[1], carParts[i]);
		} else
		{
			v.algorithm = 4;
			for(int i = 0; i < 2; i++)
			{
				Operator mod = MakePartial(src[0], modParts[0]);
				mod.levelDb -= 20.0 * std::log10(carParts[i].multiple);
				v.ops[i * 2] = mod;
				v.ops[i * 2 + 1] = MakePartial(src[1], carParts[i]);
			}
		}
	} else if(src[0].waveform)
	{
		v.algorithm = 2;
		v.ops[0] = MakePartial(src[0], modParts[0]);
		v.ops[1] = silent(src[0]);
		v.ops[2] = MakePartial(src[0], modParts[1]);
		v.ops[3] = src[1];
	} else
	{
		v.algorithm = 4;
		v.ops[0] = src[0];
		v.ops[1] = src[1];
		v.ops[2] = silent(src[0]);
		v.ops[3] = silent(src[1]);
	}
	SetOPLLfo(v, vibrato, tremolo);
	return v;
}

// Какие операторы раскладки FromOPL взяты из модулятора OPL.
inline bool IsOPLModulator(const Voice &v, int op)
{
	return v.algorithm == 5 ? op == 0 : v.algorithm == 2 ? op == 0 || op == 2 : (op % 2) == 0;
}

// Формы волны пересобираются из ограниченного числа гармоник, KSL усреднён.
inline uint8 OPLLosses(const OPLPatch &patch, bool opz = false)
{
	uint8 lost = LostNothing;
	for(int o = 0; o < 2; o++)
	{
		if((patch[8 + o] & 0x07) && !(opz && OPZWaveForOPL[patch[8 + o] & 0x07] >= 0))
			lost |= LostWaveform;
		if(patch[2 + o] & OPL::KSL_MASK)
			lost |= LostKSL;
	}
	return lost;
}

// Preserve an out-of-range primary partial by moving whole octaves from the
// operator multipliers into the sample tuning. Only exact ratios are accepted;
// do not disturb the whole voice merely to recover a quieter extra partial.
inline int NormalizeOPLPitch(Voice &voice, uint32 &c5Speed)
{
	const int secondPrimary = voice.algorithm == 2 ? 3 : 1;
	if((voice.ops[0].ratio <= 15.0 && voice.ops[secondPrimary].ratio <= 15.0) || !c5Speed)
		return 0;
	for(int octaves = 1; octaves <= 3; octaves++)
	{
		const uint32 scale = uint32(1) << octaves;
		if(c5Speed > std::numeric_limits<uint32>::max() / scale)
			break;
		bool exact = true;
		for(const auto &op : voice.ops)
		{
			if(op.silent)
				continue;
			const double ratio = op.ratio / scale;
			exact &= ratio == 0.5 || (ratio >= 1.0 && ratio <= 15.0 && ratio == std::floor(ratio));
		}
		if(!exact)
			continue;
		for(auto &op : voice.ops)
			if(!op.silent)
				op.ratio /= scale;
		c5Speed *= scale;
		return octaves;
	}
	return 0;
}

// В патч YM2612 (opm = false) или YM2151. sourceChip — чей уровень несущих взять за образец.
// opz — ещё и формы волны YM2414 (тогда opm тоже должен стоять).
inline void ToOPN(const Voice &v, Chip sourceChip, bool opm, OPN2Patch &patch, FMLfo &lfo, int pitchOctaves = 0, OPZExtra *opz = nullptr)
{
	if(opz)
		opz->fill(0);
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
		// An octave raises the YM key code by four; KS 2 adds two effective
		// rate units, i.e. one AR/DR/SR register step. Keep zero and instant
		// attack special values. The OPL KSR second decay additionally needs
		// one slower step (isolated renders across three octaves).
		const int transposeRate = sourceChip == ChipOPL && op.keyScale == 2 ? pitchOctaves : 0;
		const auto slower = [](int rate, int steps) { return rate ? std::max(1, rate - steps) : 0; };
		int ar = NearestRate(op.attackSec, 0, 31, [&](int r) { return AttackTime(chip, r); });
		if(ar != 31)
			ar = slower(ar, transposeRate);
		reg[2] = static_cast<uint8>(((op.keyScale & 3) << 6) | ar);
		const int d1r = slower(NearestRate(op.decayDbs, 0, 31, [&](int r) { return DecaySpeed(chip, r); }), transposeRate);
		reg[3] = static_cast<uint8>((op.tremolo ? 0x80 : 0) | d1r);
		const int sustainCorrection = sourceChip == ChipOPL && op.keyScale == 2 ? 1 : 0;
		reg[4] = static_cast<uint8>(slower(NearestRate(op.sustainDbs, 0, 31, [&](int r) { return DecaySpeed(chip, r); }), transposeRate + sustainCorrection));
		const int d1l = std::clamp<int>(static_cast<int>(std::lround(op.sustainDb / 3.0)), 0, 15);
		const int rr = NearestRate(op.releaseDbs, 0, 15, [&](int r) { return ReleaseSpeed(chip, r); });
		reg[5] = static_cast<uint8>((d1l << 4) | rr);
		reg[6] = 0;
		if(opz)
			(*opz)[o] = static_cast<uint8>((op.opzWave & 7) << 4);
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

// Исходный оператор OPL для оператора YM: уровень с KSL и был ли он модулятором.
// fixed — уровень не зависит ни от громкости канала, ни от cutoff.
struct OPLSource
{
	uint8 level = 0;
	bool modulator = false;
	bool fixed = false;
};

// Ставит в сэмпл голос, полученный из OPL. Закон громкости OPL и управление
// модуляторами (cutoff, огибающая фильтра) сохраняются независимо от схемы YM.
// logVolume — громкость канала прибавляется к уровню (OPLFurnaceLogVolume).
inline void StoreOPLVoice(ModSample &sample, const Voice &voice, const std::array<OPLSource, 4> &sources, bool additive, bool logVolume, int pitchOctaves, bool opm, bool opz)
{
	ToOPN(voice, ChipOPL, opm, sample.opn2, sample.fmLfo, pitchOctaves, opz ? &sample.opz : nullptr);
	sample.fmOplVolume = {static_cast<uint8>(0x80 | (additive ? 0x10 : 0) | (logVolume ? FMOplVolumeLog : 0)), 0xFF, 0xFF, 0xFF, 0xFF};
	sample.fmOplKsl = {};
	const double carrierShift = Models[opm ? ChipOPM : ChipOPN2].carrierDb - Models[ChipOPL].carrierDb;
	for(int o = 0; o < 4; o++)
	{
		if(voice.ops[o].silent)
			continue;
		if(!sources[o].fixed)
			sample.fmOplVolume[o + 1] = sources[o].level & OPL::TOTAL_LEVEL_MASK;
		const uint8 ksl = sources[o].level >> 6;
		if(ksl)
		{
			sample.fmOplKsl[4] = static_cast<uint8>(pitchOctaves);
			sample.fmOplKsl[o] = ksl;
			const double baseDb = voice.ops[o].levelDb - OPLKslMiddleDb[ksl] + (voice.IsCarrier(o) ? carrierShift : 0.0);
			const int correction = static_cast<int>(std::lround(baseDb / 0.1875)) - sample.opn2[2 + o * 7] * 4;
			const uint16 encoded = static_cast<uint16>(correction);
			sample.fmOplKsl[5 + o * 2] = static_cast<uint8>(encoded & 0xFF);
			sample.fmOplKsl[6 + o * 2] = static_cast<uint8>(encoded >> 8);
		}
		if(sources[o].modulator)
			sample.fmOplVolume[0] |= uint8(1u << o);
	}
	// Строй поднят на октавы: ноты макроса, заданные твёрдо, от него не зависят.
	if(pitchOctaves && sample.fmMacros)
	{
		auto macros = std::make_shared<PSGPatch>(*sample.fmMacros);
		for(auto &value : macros->macros[PSGPatch::Arpeggio].values)
			if((value < 0) != ((value & 0x40000000) != 0))
				value = ((value ^ 0x40000000) + 12 * pitchOctaves) ^ 0x40000000;
		sample.fmMacros = std::move(macros);
	}
	sample.oplPair.reset();
	sample.oplExtra = NoOPLVoiceExtra;
	sample.isOPN2 = true;
	sample.isOPM = opm;
	sample.isOPZ = opz;
	if(!opz)
		sample.opz = {};
}

// Инструмент OPL в два оператора — на YM2612, YM2151 или YM2414 (opz, тогда и
// opm). Возвращает потери. Голоса в четыре оператора и с формами волны, которых
// нет у чипа, переводит OPL4ToFM.h.
inline uint8 ConvertOPLSample(ModSample &sample, bool opm, bool opz = false)
{
	if(!sample.uFlags[CHN_ADLIB] || sample.isOPN2 || sample.psg || sample.ofm8)
		return LostNothing;
	opm |= opz;
	const OPLPatch opl = sample.adlib;
	Voice voice = FromOPL(opl, opz, sample.oplExtra);
	const int pitchOctaves = NormalizeOPLPitch(voice, sample.nC5Speed);
	std::array<OPLSource, 4> sources;
	for(int o = 0; o < 4; o++)
	{
		const bool mod = IsOPLModulator(voice, o);
		sources[o] = {opl[2 + (mod ? 0 : 1)], mod};
	}
	StoreOPLVoice(sample, voice, sources, (opl[10] & OPL::CONNECTION_BIT) != 0, (opl[11] & OPLFurnaceLogVolume) != 0, pitchOctaves, opm, opz);
	uint8 lost = static_cast<uint8>(OPLLosses(opl, opz) & ~LostKSL);
	for(const auto &op : voice.ops)
		if(!op.silent && (op.ratio > 15.0 || (op.ratio != 0.5 && op.ratio != std::floor(op.ratio))))
			lost |= LostRatio;
	return lost;
}

}  // namespace FMVoice

OPENMPT_NAMESPACE_END
