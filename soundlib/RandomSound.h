/*
 * RandomSound.h
 * -------------
 * Purpose: Random instruments of a chosen kind (bass, bell, snare...) for the FM and PSG editors.
 * Notes  : Случайные числа берутся не со всего диапазона, а вокруг групп настоящих
 *          голосов (RandomSoundData.h): сочетание частот — из встретившихся, остальное —
 *          среднее группы с её же разбросом. Часть разброса общая на весь голос, чтобы
 *          он целиком становился ярче или короче, а не разваливался по операторам.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "OFM8Patch.h"
#include "RandomSoundData.h"
#include "Snd_defs.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

OPENMPT_NAMESPACE_BEGIN

namespace RandomSound
{

enum Kind : int
{
	Any = -1,
	Bass, Lead, Keys, Bell, Guitar, Brass, Woodwind, Strings, Organ, Kick, Snare, HiHat, Percussion, Effect,
	NumKinds,
	Wild = NumKinds,  // Без образцов: случайно всё
};

inline constexpr const char *KindNames[NumKinds] = {"Bass", "Lead", "Keys", "Bell", "Guitar", "Brass", "Woodwind", "Strings", "Organ", "Kick", "Snare", "Hi-hat", "Percussion", "Effect"};

// Выбор общий для всех редакторов и держится до закрытия трекера.
inline int ChosenKind = Any;

class Generator
{
public:
	int Int(int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(m_rng); }
	double Normal() { return std::clamp(std::normal_distribution<double>()(m_rng), -1.8, 1.8); }
	bool OneIn(int n) { return Int(1, n) == 1; }

	// Звучит как набор: удары выпадают реже остальных видов.
	int PickKind(int kind)
	{
		if(kind >= 0 && kind < NumKinds)
			return kind;
		return Int(0, 9) < 8 ? Int(Bass, Organ) : Int(Kick, Effect);
	}

	// Лёгкое вибрато бывает у тянущихся звуков.
	bool HasVibrato(int kind)
	{
		return (kind == Lead || (kind >= Brass && kind <= Organ)) && OneIn(3);
	}

	// Голос YM2612 (opm = false) или YM2151. Чего на микросхеме нет, из выбора исключено.
	OPN2Patch YM(int kind, bool opm)
	{
		const YMGroup &group = Pick(YMGroups, kind);
		const YMTones &tones = PickTones(group, opm);
		const double shade = Normal() * 3.5, speed = Normal() * 0.6;
		OPN2Patch patch{};
		patch[0] = static_cast<uint8>(group.algorithm | (Vary(group.feedback, group.feedbackSpread, 0.0, 0, 7) << 3));
		const uint8 carriers = Carriers[group.algorithm];
		// Уровень самой громкой несущей: чем их больше, тем тише каждая.
		static constexpr uint8 BaseLevel[5] = {0, 4, 9, 12, 14};
		int loudest = 127;
		for(int op = 0; op < 4; op++)
		{
			const uint8 *mean = group.mean[op], *spread = group.spread[op];
			uint8 *reg = &patch[1 + op * 7];
			const bool heard = (carriers >> op) & 1;
			int level = tones.tone[op][2];
			if(level < 120)
				level = std::clamp(static_cast<int>(std::lround(level + (heard ? 0.0 : shade) + Normal() * std::min(spread[0] / 4.0, 2.5))), 0, 110);
			if(heard)
				loudest = std::min(loudest, level);
			reg[0] = tones.tone[op][0];
			reg[1] = static_cast<uint8>(level);
			reg[2] = static_cast<uint8>((Vary(mean[6], 0, 0.0, 0, 3) << 6) | Vary(mean[1], spread[1], 0.0, 1, 31));
			reg[3] = static_cast<uint8>(Vary(mean[2], spread[2], speed, 0, 31));
			reg[4] = static_cast<uint8>(Vary(mean[3], spread[3], speed, 0, 31) | (opm ? tones.tone[op][1] & 0xC0 : 0));
			reg[5] = static_cast<uint8>((Vary(mean[4], spread[4], 0.0, 0, 15) << 4) | Vary(mean[5], spread[5], speed, ShortestRelease(kind), 15));
			reg[6] = opm ? uint8(0) : static_cast<uint8>(tones.tone[op][1] & 0x0F);
		}
		int count = 0;
		for(int op = 0; op < 4; op++)
			count += ((carriers >> op) & 1) && patch[2 + op * 7] < loudest + 24;
		for(int op = 0; op < 4; op++)
		{
			if(uint8 &level = patch[2 + op * 7]; ((carriers >> op) & 1) && level < 120)
				level = static_cast<uint8>(std::min(level - loudest + BaseLevel[count], 127));
		}
		return patch;
	}

	// Голос OPL в два оператора. fmOnly — только «модулятор → несущая».
	OPLPatch OPL2(int kind, bool fmOnly = false)
	{
		const OPLGroup *group = &Pick(OPLGroups, kind);
		for(int tries = 0; fmOnly && group->additive && tries < 50; tries++)
			group = &Pick(OPLGroups, kind);
		const OPLTones &tones = group->tones[Int(0, group->numTones - 1)];
		const double shade = Normal() * 3.0, speed = Normal() * 0.6;
		OPLPatch patch{{}};
		int loudest = 63;
		for(int op = 0; op < 2; op++)
		{
			const uint8 *mean = group->mean[op], *spread = group->spread[op];
			const bool heard = op == 1 || group->additive;
			const int level = std::clamp(static_cast<int>(std::lround(tones.tone[op][2] + (heard ? 0.0 : shade) + Normal() * std::min(spread[0] / 4.0, 2.0))), 0, 63);
			if(heard)
				loudest = std::min(loudest, level);
			patch[op] = tones.tone[op][0];
			patch[2 + op] = static_cast<uint8>(level);
			patch[4 + op] = static_cast<uint8>((Vary(mean[1], spread[1], 0.0, 1, 15) << 4) | Vary(mean[2], spread[2], speed, 0, 15));
			patch[6 + op] = static_cast<uint8>((Vary(mean[3], spread[3], 0.0, 0, 15) << 4) | Vary(mean[4], spread[4], speed, ShortestRelease(kind), 15));
			patch[8 + op] = tones.tone[op][1] & 7;
		}
		for(int op = 0; op < 2; op++)
		{
			if(op == 1 || group->additive)
				patch[2 + op] = static_cast<uint8>(std::min(patch[2 + op] - loudest + (group->additive ? 4 : 0), 63));
			patch[2 + op] |= static_cast<uint8>((tones.tone[op][1] >> 4) << 6);
		}
		patch[10] = static_cast<uint8>((Vary(group->feedback, group->feedbackSpread, 0.0, 0, 7) << 1) | (group->additive ? 1 : 0));
		return patch;
	}

private:
	template<size_t N, typename Group>
	const Group &Pick(const Group (&groups)[N], int kind)
	{
		int total = 0;
		for(const auto &group : groups)
			total += group.kind == kind ? group.weight + 2 : 0;
		int at = Int(0, std::max(total - 1, 0));
		for(const auto &group : groups)
		{
			if(group.kind != kind)
				continue;
			at -= group.weight + 2;
			if(at < 0)
				return group;
		}
		return groups[0];
	}

	const YMTones &PickTones(const YMGroup &group, bool opm)
	{
		const auto fits = [opm](const YMTones &tones)
		{
			return std::none_of(std::begin(tones.tone), std::end(tones.tone), [opm](const uint8 (&tone)[3]) { return (tone[1] & (opm ? 0x0F : 0xC0)) != 0; });
		};
		int count = 0;
		for(int i = 0; i < group.numTones; i++)
			count += fits(group.tones[i]);
		int at = count ? Int(0, count - 1) : 0;
		for(int i = 0; count && i < group.numTones; i++)
		{
			if(fits(group.tones[i]) && at-- == 0)
				return group.tones[i];
		}
		return group.tones[0];
	}

	// Отпускание не длиннее нескольких секунд, у ударных — доли секунды.
	static constexpr int ShortestRelease(int kind) { return kind >= Kick && kind <= Percussion ? 5 : 3; }

	// spread — в половинах; shared — общий на голос сдвиг в долях разброса.
	int Vary(int mean, int spread, double shared, int lo, int hi)
	{
		return std::clamp(static_cast<int>(std::lround(mean + spread * 0.5 * (shared + Normal() * 0.55))), lo, hi);
	}

	static constexpr uint8 Carriers[8] = {0x08, 0x08, 0x08, 0x08, 0x0A, 0x0E, 0x0E, 0x0F};

	std::mt19937 m_rng{std::random_device{}()};
};

inline Generator &Random()
{
	static Generator generator;
	return generator;
}

}  // namespace RandomSound

OPENMPT_NAMESPACE_END
