/*
 * FMConvert.h
 * -----------
 * Purpose: Convert FM instruments between YM2612 (OPN2) and YM2151 (OPM)
 * Notes  : Оба чипа — четыре оператора с одинаковыми регистрами огибающей,
 *          множителя, DT1 и уровня, те же восемь алгоритмов и обратная связь,
 *          поэтому патч переносится почти без потерь. Разное только это:
 *          DT2 есть лишь у YM2151 (ApproximateRatios подбирает множители и строй
 *          инструмента), SSG-EG — лишь у YM2612 (ApproximateSSGEG подбирает обычную
 *          огибающую), а шкалы LFO у чипов свои: глубины и
 *          частоты пересчитываются по таблицам из документации, к ближайшему.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "ModSample.h"
#include "Sndfile.h"
#include "modcommand.h"
#include <cmath>
#include <limits>

OPENMPT_NAMESPACE_BEGIN

namespace FMConvert
{

// Глубина вибрато в центах: YM2612 по FMS, YM2151 по PMS при PMD = 127.
inline constexpr double OPN2FmsCents[8] = {0, 3.4, 6.7, 10, 14, 20, 40, 80};
inline constexpr double OPMPmsCents[8] = {0, 4.7, 11, 23, 49, 98, 394, 788};
// Глубина тремоло в дБ: YM2612 по AMS, YM2151 по AMS при AMD = 127.
inline constexpr double OPN2AmsDb[4] = {0, 1.4, 5.9, 11.8};
inline constexpr double OPMAmsDb[4] = {0, 23.9, 47.8, 95.6};
// Частоты LFO YM2612 (регистр 0x22) в герцах.
inline constexpr double OPN2LfoHz[8] = {3.98, 5.56, 6.02, 6.37, 6.88, 9.63, 48.1, 72.2};
// DT2 YM2151: +0, +600, +781, +950 центов.
inline constexpr double OPMDt2Ratio[4] = {1.0, 1.41421, 1.56956, 1.73101};

// Частота LFO YM2151 по LFRQ (счётчик ymfm: шаг (16 + младшие 4 бита) << старшие 4).
inline double OPMLfoHz(int lfrq)
{
	const double step = static_cast<double>((16 + (lfrq & 15)) << (lfrq >> 4));
	return 3579545.0 / 64.0 * step / 1073741824.0;
}

// Ближайшее по логарифму значение таблицы (0 — если величина почти нулевая).
template<size_t N>
inline int NearestIndex(double value, const double (&table)[N])
{
	if(value < table[1] * 0.5)
		return 0;
	int best = 1;
	for(int i = 2; i < static_cast<int>(N); i++)
	{
		if(std::abs(std::log(table[i] / value)) < std::abs(std::log(table[best] / value)))
			best = i;
	}
	return best;
}

inline uint8 OPMLfrqForHz(double hz)
{
	int best = 1;
	for(int r = 2; r < 256; r++)
	{
		if(std::abs(std::log(OPMLfoHz(r) / hz)) < std::abs(std::log(OPMLfoHz(best) / hz)))
			best = r;
	}
	return static_cast<uint8>(best);
}

inline uint8 OPN2RateForHz(double hz)
{
	int best = 0;
	for(int r = 1; r < 8; r++)
	{
		if(std::abs(std::log(OPN2LfoHz[r] / hz)) < std::abs(std::log(OPN2LfoHz[best] / hz)))
			best = r;
	}
	return static_cast<uint8>(best);
}

enum Loss : uint8
{
	LostNothing = 0,
	LostDetune2 = 1,  // дробные множители (DT2, YM2414) приближены
	LostSSGEG = 2,    // SSG-EG приближён обычной огибающей
};

// Несущие операторы каждого из восьми алгоритмов (бит 0 — оператор 1).
inline constexpr uint8 CarrierMask[8] = {0x08, 0x08, 0x08, 0x08, 0x0A, 0x0E, 0x0E, 0x0F};
// На сколько шагов TL (0,75 дБ) YM2151 громче YM2612 при том же патче.
inline constexpr int OPMLouderTL = 5;

// На сколько формы волны YM2414 тише синуса (мощность без постоянной составляющей), дБ.
inline constexpr double OPZWaveDb[8] = {0.0, 1.25, 5.26, 6.02, 3.01, 4.26, 5.26, 6.02};

// LFO инструмента: чувствительность и общий LFO чипа — в шкалах другого чипа.
inline void ConvertLfo(FMLfo &lfo, bool toOPM)
{
	const bool setsChip = (lfo[FMLfoFlags] & FMLfoSetChip) != 0;
	if(toOPM)
	{
		const double amDb = OPN2AmsDb[lfo[FMLfoAMS] & 3];
		const double pmCents = OPN2FmsCents[lfo[FMLfoFMS] & 7];
		if(amDb > 0 || pmCents > 0 || setsChip)
		{
			// У YM2612 LFO после сброса качает на самой медленной скорости, у
			// YM2151 он стоит, пока его не запустят: инструмент запускает сам.
			lfo[FMLfoFlags] |= FMLfoSetChip;
			lfo[FMLfoRate] = OPMLfrqForHz(OPN2LfoHz[setsChip ? (lfo[FMLfoRate] & 7) : 0]);
			lfo[FMLfoWave] = 2;  // треугольник, как у YM2612
			lfo[FMLfoAMS] = static_cast<uint8>(amDb > 0 ? 1 : 0);
			lfo[FMLfoAMD] = static_cast<uint8>(amDb > 0 ? std::clamp<long>(std::lround(127.0 * amDb / OPMAmsDb[1]), 1, 127) : 0);
			int pms = 0;
			if(pmCents > 0)
			{
				pms = 1;
				while(pms < 7 && OPMPmsCents[pms] < pmCents)
					pms++;
			}
			lfo[FMLfoFMS] = static_cast<uint8>(pms);
			lfo[FMLfoPMD] = static_cast<uint8>(pms ? std::clamp<long>(std::lround(127.0 * pmCents / OPMPmsCents[pms]), 1, 127) : 0);
		}
	} else
	{
		const double amd = setsChip ? (lfo[FMLfoAMD] & 0x7F) : 127.0;
		const double pmd = setsChip ? (lfo[FMLfoPMD] & 0x7F) : 127.0;
		lfo[FMLfoAMS] = static_cast<uint8>(NearestIndex(OPMAmsDb[lfo[FMLfoAMS] & 3] * amd / 127.0, OPN2AmsDb));
		lfo[FMLfoFMS] = static_cast<uint8>(NearestIndex(OPMPmsCents[lfo[FMLfoFMS] & 7] * pmd / 127.0, OPN2FmsCents));
		if(setsChip)
			lfo[FMLfoRate] = OPN2RateForHz(OPMLfoHz(std::max<int>(lfo[FMLfoRate], 1)));
		lfo[FMLfoAMD] = DefaultFMLfo[FMLfoAMD];
		lfo[FMLfoPMD] = DefaultFMLfo[FMLfoPMD];
		lfo[FMLfoWave] = DefaultFMLfo[FMLfoWave];
	}
}

// SSG-EG обычной огибающей YM2151. С ним спад идёт вчетверо быстрее (четыре
// шага скорости, два шага отпускания) и только до 48 дБ, дальше — по режиму.
// Зацикленные режимы становятся ровным звуком на среднем уровне пилы.
// Замер на 92 настоящих патчах (work/opnopm-qa): расстояние спектра 0,36 → 0,21.
inline void ApproximateSSGEG(uint8 *reg)
{
	constexpr double Floor = 48.0;
	constexpr int LoopLevel = 5;  // по 3 дБ
	int mode = reg[6] & 7;
	const int d1r = reg[3] & 31, d2r = reg[4] & 31, d1l = reg[5] >> 4;
	// При постепенной атаке режимы с остановкой срабатывают ещё во время неё:
	// 7 играет как 1, а 3 — как 5.
	if((reg[2] & 31) < 31)
		mode = mode == 7 ? 1 : mode == 3 ? 5 : mode;
	// Время до 48 дБ; отрицательное — огибающая туда не доходит.
	const double sustain = std::min(Floor, d1l == 15 ? 93.0 : d1l * 3.0);
	const auto speed = [](int rate) { return 4.0 * 2.025 * std::exp2((rate - 4) / 2.0); };
	double seconds = 0.0;
	if((sustain > 0 && !d1r) || (sustain < Floor && !d2r))
		seconds = -1.0;
	else
		seconds = (sustain > 0 ? sustain / speed(d1r) : 0.0) + (sustain < Floor ? (Floor - sustain) / speed(d2r) : 0.0);
	const auto faster = [](int rate) { return rate ? std::min(31, rate + 4) : 0; };
	const auto set = [&](int decay, int decay2, int level)
	{
		reg[3] = static_cast<uint8>((reg[3] & 0x80) | decay);
		reg[4] = static_cast<uint8>((reg[4] & 0xC0) | decay2);
		reg[5] = static_cast<uint8>((level << 4) | std::min(15, (reg[5] & 15) + 2));
	};
	const auto quieter = [&](double db) { reg[1] = static_cast<uint8>(std::min<long>(127, (reg[1] & 127) + std::lround(db / 0.75))); };
	if(!(mode & 4))
	{
		if(seconds < 0 || mode == 1 || (mode == 3 && seconds >= 0.25))
			set(faster(d1r), faster(d2r), d1l);
		else if(mode == 3)
			set(0, 0, 0);
		else
			set(faster(d1l ? d1r : d2r), 0, LoopLevel);
	} else if(seconds < 0)
	{
		// Перевёрнутая огибающая стоит на месте.
		set(0, 0, 0);
		quieter(Floor - (d1r ? sustain : 0.0));
	} else if(mode == 5 || mode == 7)
	{
		// Нарастание — атакой той же длины, потом звук держится или обрывается.
		int attack = 31;
		double best = std::abs(std::log(0.001 / std::max(seconds, 1e-6)));
		for(int r = 2; r < 31; r++)
		{
			const double distance = std::abs(std::log(1.795 * std::exp2(-(r - 4) / 2.0) / std::max(seconds, 1e-6)));
			if(distance < best)
			{
				best = distance;
				attack = r;
			}
		}
		reg[2] = static_cast<uint8>((reg[2] & 0xC0) | attack);
		if(mode == 5)
			set(0, 0, 0);
		else
			set(31, 31, 15);
	} else
	{
		set(0, 0, 0);
		quieter(LoopLevel * 3.0);
	}
}


// Дробные отношения частот (DT2 у YM2151; тонкий множитель и операторы со своей
// частотой у YM2414) целыми множителями YM2612. Подбирается общий сдвиг: все
// множители умножаются на него, а строй инструмента на него делится. Одна из
// несущих всегда попадает точно. Возвращает сдвиг (1 — строй прежний).
// Замер (work/opnopm-qa): расстояние спектра 0,69 → 0,39.
inline double ApproximateRatios(OPN2Patch &patch, const std::array<double, 4> &ratios)
{
	const uint8 carriers = CarrierMask[patch[0] & 7];
	const auto multiple = [](int mul) { return mul ? static_cast<double>(mul) : 0.5; };
	const auto nearest = [&](double ratio)
	{
		int best = 0;
		for(int m = 1; m < 16; m++)
			if(std::abs(std::log(m / ratio)) < std::abs(std::log(multiple(best) / ratio)))
				best = m;
		return best;
	};
	std::array<double, 4> weight{};
	double total = 0.0;
	for(int op = 0; op < 4; op++)
	{
		const uint8 *reg = &patch[1 + op * 7];
		if((reg[1] & 127) < 127 && (reg[2] & 31))
			total += weight[op] = std::exp2(-(reg[1] & 127) / 16.0);
	}
	double bestError = std::numeric_limits<double>::infinity(), bestScale = 1.0;
	for(int i = 0; i < 4; i++)
	{
		if(!(carriers & (1 << i)) || weight[i] <= 0)
			continue;
		for(int m = 0; m < 16; m++)
		{
			const double scale = multiple(m) / ratios[i];
			double error = 0.0;
			for(int op = 0; op < 4; op++)
			{
				const double ratio = ratios[op] * scale;
				error += weight[op] * std::min(400.0, std::abs(1200.0 * std::log2(multiple(nearest(ratio)) / ratio)));
			}
			// При равной точности строй лучше сдвигать меньше.
			error = error / total + 4.0 * std::abs(std::log2(scale));
			if(error < bestError - 1e-9)
			{
				bestError = error;
				bestScale = scale;
			}
		}
	}
	// Нота чипа сдвинулась — скорости огибающей с Key Scale идут за ней.
	const double keyCodes = 4.0 * std::log2(bestScale);
	for(int op = 0; op < 4; op++)
	{
		uint8 *reg = &patch[1 + op * 7];
		reg[0] = static_cast<uint8>((reg[0] & 0x70) | nearest(ratios[op] * bestScale));
		const int steps = static_cast<int>(std::lround(keyCodes / (1 << (3 - (reg[2] >> 6))) / 2.0));
		for(int r = 2; r <= 4; r++)
		{
			const int rate = reg[r] & 31;
			if(rate > 0 && rate < 31)
				reg[r] = static_cast<uint8>((reg[r] & 0xE0) | std::clamp(rate + steps, 1, 31));
		}
	}
	return bestScale;
}


// Отношение частоты оператора YM2151 / YM2414 к ноте канала.
inline double OperatorRatio(const ModSample &sample, int op)
{
	const uint8 *reg = &sample.opn2[1 + op * 7];
	const int mul = reg[0] & 15, fine = sample.isOPZ ? (sample.opz[op] & 15) : 0;
	if(sample.isOPZ && (reg[2] & 0x20))
	{
		const auto track = &sample.opzTrack[op * 4];
		const double semitones = static_cast<int8>(track[1]) + static_cast<int16>(track[2] | (track[3] << 8)) / 128.0;
		if(track[0] == OPZTrackNote)
			return std::exp2(semitones / 12.0);
		// Постоянной частоты у YM2612 нет: берётся отношение к ноте C-5.
		const double hz = track[0] == OPZTrackFixedNote ? 440.0 * std::exp2((semitones - 57.0) / 12.0)
			: static_cast<double>(((mul ? mul << 4 : 8) | fine) << ((reg[0] >> 4) & 7));
		return hz / (std::max<uint32>(sample.nC5Speed, 1) * 261.625 / 8363.0);
	}
	return (mul ? mul : 0.5) * (1.0 + fine / 16.0) * OPMDt2Ratio[reg[4] >> 6];
}


// Переводит FM-инструмент (сэмпл с isOPN2) на другой чип. Возвращает, что не
// перенеслось точно.
// adjustLevel: уровнять громкость уровнем несущих (для одного инструмента).
// Когда переезжает вся песня, громкость ровняет громкость чипа (ConvertSongChip),
// а несущие не трогаются: у громких патчей TL упёрся бы в ноль.
inline uint8 ConvertSample(ModSample &sample, bool toOPM, bool adjustLevel = true)
{
	if(!sample.isOPN2 || sample.isOPM == toOPM)
		return LostNothing;
	uint8 lost = LostNothing;
	OPN2Patch &patch = sample.opn2;
	std::array<double, 4> ratios{};
	for(int op = 0; op < 4; op++)
	{
		uint8 *reg = &patch[1 + op * 7];
		if(toOPM)
		{
			if(reg[6] & 0x08)
			{
				ApproximateSSGEG(reg);
				lost |= LostSSGEG;
			}
			reg[6] = 0;
		} else
		{
			const bool fixed = sample.isOPZ && (reg[2] & 0x20);
			ratios[op] = OperatorRatio(sample, op);
			if(((reg[4] >> 6) || fixed || (sample.isOPZ && (sample.opz[op] & 15))) && (reg[1] & 127) < 127)
				lost |= LostDetune2;
			if(fixed)
				reg[0] &= 0x0F;  // вместо Detune здесь был диапазон частоты
			reg[2] &= 0xDF;
			reg[6] = 0;
			if(sample.isOPZ)
				reg[1] = static_cast<uint8>(std::min<long>(127, (reg[1] & 127) + std::lround(OPZWaveDb[(sample.opz[op] >> 4) & 7] / 0.75)));
		}
		reg[4] &= 0x1F;
	}
	if(lost & LostDetune2)
	{
		const double scale = ApproximateRatios(patch, ratios);
		sample.nC5Speed = static_cast<uint32>(std::clamp<int64>(std::llround(sample.nC5Speed / scale), 1, 999999999));
	}

	// Несущие: у YM2151 один оператор на 3,5 дБ громче, чем у YM2612 (рендер
	// калибровки: -11,5 и -15,1 дБ), — громкость сохраняется уровнем несущих.
	const uint8 carriers = CarrierMask[patch[0] & 7];
	for(int op = 0; op < 4; op++)
	{
		if(adjustLevel && (carriers & (1 << op)))
		{
			uint8 &tl = patch[1 + op * 7 + 1];
			tl = static_cast<uint8>(std::clamp(tl + (toOPM ? OPMLouderTL : -OPMLouderTL), 0, 127));
		}
	}
	const auto originalLfo = sample.fmLfo;
	sample.fmLfo[FMLfoFlags] &= ~FMLfoFollowOPN2;
	ConvertLfo(sample.fmLfo, toOPM);
	if(toOPM && adjustLevel)
	{
		// Pattern commands still use YM2612 units after an individual
		// conversion. Instrument controls themselves remain native OPM units.
		sample.fmLfo[FMLfoFlags] |= FMLfoFollowOPN2;
		sample.fmLfo[FMLfoAMS] = originalLfo[FMLfoAMS] & 3;
		sample.fmLfo[FMLfoFMS] = static_cast<uint8>(NearestIndex(OPN2FmsCents[originalLfo[FMLfoFMS] & 7], OPMPmsCents));
		sample.fmLfo[FMLfoAMD] = 16;
		sample.fmLfo[FMLfoPMD] = 127;
		sample.fmLfo[FMLfoWave] = 2;
	}
	sample.isOPM = toOPM;
	// Формы волны YM2414 на YM2612 не переносятся: остаётся синус.
	sample.isOPZ = false;
	sample.opz = {};
	sample.opzTrack = {};
	sample.fmMacroSet = PortableMacros(sample.fmMacroSet);
	return lost;
}

// Команды LFO в узорах: скорость LFO чипа и чувствительность канала.
inline bool ConvertCommand(ModCommand &m, bool toOPM)
{
	bool changed = false;
	for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
	{
		const auto [cmd, param] = m.GetEffect(slot);
		if(toOPM && cmd == CMD_FM_LFO_SPEED)
		{
			m.SetEffect(slot, CMD_FM_OPM_LFO, (param >> 4) ? OPMLfrqForHz(OPN2LfoHz[param & 7]) : uint8(0));
			changed = true;
		} else if(!toOPM && cmd == CMD_FM_OPM_LFO)
		{
			m.SetEffect(slot, CMD_FM_LFO_SPEED, param ? static_cast<uint8>(0x10 | OPN2RateForHz(OPMLfoHz(param))) : uint8(0));
			changed = true;
		} else if(cmd == CMD_FM_LFO_DEPTH)
		{
			int ams = param >> 4, pms = param & 0x0F;
			if(toOPM)
			{
				ams = NearestIndex(OPN2AmsDb[std::min(ams, 3)], OPMAmsDb);
				pms = NearestIndex(OPN2FmsCents[std::min(pms, 7)], OPMPmsCents);
			} else
			{
				ams = NearestIndex(OPMAmsDb[std::min(ams, 3)], OPN2AmsDb);
				pms = NearestIndex(OPMPmsCents[std::min(pms, 7)], OPN2FmsCents);
			}
			m.SetEffect(slot, CMD_FM_LFO_DEPTH, static_cast<uint8>((ams << 4) | pms));
			changed = true;
		}
	}
	return changed;
}

// Песня целиком переезжает на другой чип: громкость чипа и полифония — те же.
// У YM2612 на микросхему 6 голосов, у YM2151 — 8, поэтому число микросхем
// пересчитывается так, чтобы голосов хватило на все прежние.
inline void ConvertSongChip(CSoundFile &sndFile, bool toOPM)
{
	const ChipKind from = toOPM ? ChipOPN2 : ChipOPM, to = toOPM ? ChipOPM : ChipOPN2;
	const double gain = std::pow(10.0, (toOPM ? -OPMLouderTL : OPMLouderTL) * 0.75 / 20.0);
	sndFile.m_chipVolume[to] = static_cast<uint16>(std::clamp<long>(std::lround(sndFile.m_chipVolume[from] * gain), 1, 65535));
	const int voices = sndFile.m_fmChipCount[toOPM ? 0 : 1] * (toOPM ? 6 : 8);
	const int perChip = toOPM ? 8 : 6;
	sndFile.m_fmChipCount[toOPM ? 1 : 0] = static_cast<uint8>(std::clamp((voices + perChip - 1) / perChip, 1, 4));
}

}  // namespace FMConvert

OPENMPT_NAMESPACE_END
