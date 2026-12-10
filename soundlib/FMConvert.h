/*
 * FMConvert.h
 * -----------
 * Purpose: Convert FM instruments between YM2612 (OPN2) and YM2151 (OPM)
 * Notes  : Оба чипа — четыре оператора с одинаковыми регистрами огибающей,
 *          множителя, DT1 и уровня, те же восемь алгоритмов и обратная связь,
 *          поэтому патч переносится почти без потерь. Разное только это:
 *          DT2 есть лишь у YM2151 (подменяется ближайшим множителем), SSG-EG —
 *          лишь у YM2612 (пропадает), а шкалы LFO у чипов свои: глубины и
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
	LostDetune2 = 1,  // DT2 подменён множителем
	LostSSGEG = 2,    // SSG-EG у YM2151 нет
};

// Несущие операторы каждого из восьми алгоритмов (бит 0 — оператор 1).
inline constexpr uint8 CarrierMask[8] = {0x08, 0x08, 0x08, 0x08, 0x0A, 0x0E, 0x0E, 0x0F};
// На сколько шагов TL (0,75 дБ) YM2151 громче YM2612 при том же патче.
inline constexpr int OPMLouderTL = 5;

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
	for(int op = 0; op < 4; op++)
	{
		uint8 *reg = &patch[1 + op * 7];
		if(toOPM)
		{
			if(reg[6] & 0x08)
				lost |= LostSSGEG;
			reg[6] = 0;
		} else
		{
			const int dt2 = reg[4] >> 6;
			if(dt2)
			{
				// Множитель с DT2 — дробный; берём ближайший целый (или 0,5).
				const int mul = reg[0] & 0x0F;
				const double ratio = (mul ? mul : 0.5) * OPMDt2Ratio[dt2];
				int best = 0;
				double bestDistance = 1e9;
				for(int m = 0; m < 16; m++)
				{
					const double distance = std::abs(std::log((m ? m : 0.5) / ratio));
					if(distance < bestDistance)
					{
						bestDistance = distance;
						best = m;
					}
				}
				reg[0] = static_cast<uint8>((reg[0] & 0x70) | best);
				lost |= LostDetune2;
			}
			reg[6] = 0;
		}
		reg[4] &= 0x1F;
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
