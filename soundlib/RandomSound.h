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

// Что меняет кнопка Random; невыбранное остаётся от прежнего инструмента.
enum Part : uint32
{
	PartScheme = 1, PartFrequencies = 2, PartLevels = 4, PartEnvelopes = 8, PartWaves = 16, PartVibrato = 32,
	AllParts = 63,
};
inline uint32 Parts = AllParts, PSGParts = AllParts;

// Какие формы волны можно подмешивать к синусу (биты — OFM8Patch::Wave).
inline constexpr uint32 AllWaves = (1u << OFM8Patch::NumWaves) - 2;
// Сразу включены те, с которыми голоса, рассчитанные на синусы, остаются похожи на
// себя, и шум: его получают только удары. Остальные меняют звук сильнее.
inline constexpr uint32 DefaultWaves = (1u << OFM8Patch::WaveHalfSine) | (1u << OFM8Patch::WaveSine2) | (1u << OFM8Patch::WaveHalfSine2)
	| (1u << OFM8Patch::WaveTriangle) | (1u << OFM8Patch::WaveNoise);
inline uint32 WaveMask = DefaultWaves;
// У OPL формы пришли вместе с голосами, в которых встретились, поэтому включены все.
inline constexpr uint32 AllOPLWaves = 0xFE;
inline uint32 OPLWaveMask = AllOPLWaves;

// Формы волны YM2414 по порядку его регистра.
inline constexpr uint8 OPZWaves[8] = {OFM8Patch::WaveSine, OFM8Patch::WaveSine2, OFM8Patch::WaveHalfSine, OFM8Patch::WaveHalfSine2,
	OFM8Patch::WaveEvenSine, OFM8Patch::WaveEvenSine2, OFM8Patch::WaveEvenAbsSine, OFM8Patch::WaveEvenAbsSine2};

// Операторы, которые слышны при каждом алгоритме YM (бит 0 — оператор 1).
inline constexpr uint8 Carriers[8] = {0x08, 0x08, 0x08, 0x08, 0x0A, 0x0E, 0x0E, 0x0F};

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
	// algorithm >= 0 — по возможности с этим алгоритмом. similar — родня прошлого голоса.
	OPN2Patch YM(int kind, bool opm, int algorithm = -1, bool similar = false)
	{
		similar = similar && m_lastYM && m_lastYM->kind == kind;
		const YMGroup *picked = similar ? m_lastYM : &Pick(YMGroups, kind, m_recentYM, [&](const YMGroup &g) { return algorithm < 0 || g.algorithm == algorithm; });
		m_lastYM = picked;
		const YMGroup &group = *picked;
		const YMTones &tones = PickTones(group, opm);
		const double shade = Normal() * 4.25, speed = Normal() * 0.7;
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
	OPLPatch OPL2(int kind, bool fmOnly = false, bool similar = false)
	{
		similar = similar && m_lastOPL && m_lastOPL->kind == kind && !(fmOnly && m_lastOPL->additive);
		const OPLGroup *group = similar ? m_lastOPL : &Pick(OPLGroups, kind, m_recentOPL, [&](const OPLGroup &g) { return !fmOnly || !g.additive; });
		m_lastOPL = group;
		// Сочетания с запрещённой формой волны — только если других нет.
		const OPLTones *chosen = nullptr;
		for(int tries = 0; tries < 40; tries++)
		{
			chosen = &group->tones[Int(0, group->numTones - 1)];
			if(WaveAllowed(chosen->tone[0][1] & 7) && WaveAllowed(chosen->tone[1][1] & 7))
				break;
		}
		const OPLTones &tones = *chosen;
		const double shade = Normal() * 3.5, speed = Normal() * 0.7;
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
			patch[8 + op] = WaveAllowed(tones.tone[op][1] & 7) ? tones.tone[op][1] & 7 : 0;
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

	// Какие формы волны идут голосам каждого вида: измерено, насколько голос с такой
	// формой ещё похож на настоящие своего вида.
	struct WaveTaste
	{
		uint8 soften;  // насколько ослаблять модуляцию под богатые формы: 0 — никак, 2 — вполне
		uint8 heard;   // как часто форма меняется у слышимых операторов, %
		uint8 weights[2][OFM8Patch::NumWaves];  // модуляторы, слышимые
	};
	static constexpr WaveTaste WaveTastes[NumKinds] =
	{
		// син ½ |син| ¼ 2× |2×| квадр произв; YM2414: четыре; треуг пила шум
		{2, 55, {{0, 7, 0, 0, 6, 0, 2, 0, 7, 7, 7, 0, 6, 7, 0}, {0, 5, 1, 0, 5, 2, 0, 0, 6, 4, 4, 3, 6, 5, 0}}},  // Bass
		{1, 55, {{0, 5, 4, 4, 9, 8, 8, 7, 7, 3, 8, 8, 5, 8, 0}, {0, 5, 1, 2, 1, 0, 9, 0, 6, 3, 2, 0, 8, 4, 0}}},  // Lead
		{2, 20, {{0, 5, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 5, 0, 0}, {0, 2, 0, 0, 0, 0, 0, 0, 2, 2, 0, 0, 2, 0, 0}}},  // Keys
		{2, 20, {{0, 7, 0, 0, 5, 5, 2, 3, 6, 6, 4, 4, 7, 5, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0}}},  // Bell
		{0, 60, {{0, 0, 0, 0, 6, 6, 0, 0, 5, 0, 6, 3, 0, 0, 0}, {0, 8, 7, 7, 7, 9, 9, 0, 7, 8, 7, 9, 7, 9, 0}}},  // Guitar
		{1, 55, {{0, 4, 0, 0, 4, 5, 4, 4, 4, 3, 2, 0, 3, 0, 0}, {0, 7, 4, 0, 5, 6, 0, 0, 5, 5, 4, 5, 5, 0, 0}}},  // Brass
		{2, 25, {{0, 6, 5, 0, 5, 5, 0, 0, 5, 5, 3, 5, 6, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 0, 0, 6, 0, 0}}},  // Woodwind
		{1, 55, {{0, 5, 0, 0, 7, 1, 0, 8, 7, 4, 8, 4, 9, 4, 0}, {0, 8, 5, 0, 3, 5, 0, 0, 7, 4, 2, 6, 7, 0, 0}}},  // Strings
		{2, 15, {{0, 5, 0, 0, 2, 3, 0, 0, 6, 5, 2, 4, 5, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0}}},  // Organ
		{2, 30, {{0, 6, 4, 5, 6, 4, 4, 4, 6, 5, 5, 4, 6, 6, 3}, {0, 0, 0, 0, 0, 0, 0, 0, 4, 1, 0, 0, 2, 0, 0}}},  // Kick
		{0, 60, {{0, 0, 7, 0, 1, 0, 0, 0, 5, 0, 2, 0, 7, 7, 18}, {0, 4, 7, 8, 5, 7, 9, 0, 6, 5, 2, 6, 6, 9, 18}}},  // Snare
		{0, 60, {{0, 0, 9, 0, 4, 0, 0, 0, 6, 0, 3, 0, 7, 8, 16}, {0, 5, 6, 6, 8, 7, 9, 0, 7, 4, 7, 7, 6, 9, 10}}},  // Hi-hat
		{0, 25, {{0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0}}},  // Percussion
		{0, 60, {{0, 0, 4, 0, 0, 1, 0, 0, 5, 0, 0, 0, 5, 0, 18}, {0, 0, 2, 4, 4, 3, 1, 7, 4, 4, 4, 4, 4, 3, 18}}},  // Effect
	};

	// Форма волны для оператора голоса, сделанного из синусов; heard — слышен сам.
	// Только из разрешённых: синус (0), если выбирать не из чего.
	uint8 PickWave(int kind, bool heard, uint32 allowed)
	{
		const auto &taste = WaveTastes[kind].weights[heard ? 1 : 0];
		std::array<int, OFM8Patch::NumWaves> weights{};
		int total = 0;
		// Если разрешено лишь то, чего у этого вида не бывает, — воля автора.
		for(int any = 0; any < 2 && !total; any++)
		{
			for(int wave = 1; wave < OFM8Patch::NumWaves; wave++)
				total += weights[wave] = ((allowed >> wave) & 1) ? (any ? 1 : taste[wave]) : 0;
		}
		if(!total)
			return OFM8Patch::WaveSine;
		int at = Int(0, total - 1), wave = 0;
		while((at -= weights[wave]) >= 0)
			wave++;
		return static_cast<uint8>(wave);
	}

	// Решить, какие операторы получат не синус. У голоса одна форма на слышимые
	// операторы и одна на модуляторы: так звук остаётся цельным.
	struct WaveChoice
	{
		std::array<uint8, 2> wave{};  // модуляторы, слышимые
		uint8 operators = 0;
	};
	WaveChoice ChooseWaves(int kind, uint32 allowed, uint32 heardAllowed)
	{
		WaveChoice choice;
		choice.wave = {PickWave(kind, false, allowed), PickWave(kind, true, heardAllowed)};
		const bool heard = Int(0, 99) < WaveTastes[kind].heard, modulators = !heard || Int(0, 99) < 60;
		if(!modulators)
			choice.wave[0] = OFM8Patch::WaveSine;
		if(!heard)
			choice.wave[1] = OFM8Patch::WaveSine;
		for(int op = 0; op < 4; op++)
			choice.operators |= static_cast<uint8>(OneIn(4) ? 0 : 1 << op);
		return choice;
	}

	// Богатая обертонами форма: сильная модуляция превращает её в шум.
	static constexpr bool IsRich(uint8 wave)
	{
		return wave == OFM8Patch::WavePulseSine || wave == OFM8Patch::WaveEvenAbsSine || wave == OFM8Patch::WaveSquare
			|| wave == OFM8Patch::WaveDerivedSquare || wave == OFM8Patch::WaveSaw || wave == OFM8Patch::WaveEvenAbsSine2;
	}
	// Тише всего этого модулятор звучать не обязан, громче — портит форму (шаги 0,75 дБ).
	static constexpr int GentleLevel(uint8 wave)
	{
		return wave == OFM8Patch::WaveSine ? 0 : IsRich(wave) ? 44 : 30;
	}
	// Богатая форма громче синуса того же уровня.
	static constexpr int Quieter(uint8 wave)
	{
		return wave == OFM8Patch::WaveSquare ? 4 : wave == OFM8Patch::WaveDerivedSquare ? 2 : wave == OFM8Patch::WaveNoise ? 4 : wave == OFM8Patch::WaveSaw ? 1 : 0;
	}

	// Формы волны OFM8 для четырёхоператорного голоса, сделанного из синусов.
	static constexpr uint32 Doubled = (1u << OFM8Patch::WaveAbsSine) | (1u << OFM8Patch::WavePulseSine);
	void Waves(OFM8Patch &patch, int kind)
	{
		if(!(Parts & PartWaves))
			return;
		// Give metallic FM textures a chance alongside broadband noise.
		uint32 allowed = WaveMask;
		constexpr uint32 noise = 1u << OFM8Patch::WaveNoise;
		if((kind == Effect || kind == HiHat) && (allowed & noise) && (allowed & ~noise) && OneIn(2))
			allowed &= ~noise;
		ApplyWaves(patch, ChooseWaves(kind, allowed, (Parts & PartFrequencies) ? allowed : allowed & ~Doubled), WaveTastes[kind].soften);
	}

	static void ApplyWaves(OFM8Patch &patch, const WaveChoice &choice, int soften)
	{
		for(int i = 0; i < 4; i++)
		{
			auto &op = patch.ops[i];
			if(!((choice.operators >> i) & 1) || op.level >= OFM8Patch::MaxLevel)
				continue;
			const bool heard = op.output != 0;
			const uint8 wave = choice.wave[heard ? 1 : 0];
			if(wave == OFM8Patch::WaveSine)
				continue;
			op.wave = wave;
			op.level = static_cast<uint8>(std::min<int>(op.level + Quieter(wave), OFM8Patch::MaxLevel - 1));
			// Эти две формы повторяются дважды за период: без поправки голос уходит на октаву вверх.
			if(heard && ((Doubled >> wave) & 1))
				op.ratio = std::max<uint16>(op.ratio / 2, 1);
		}
		// Голос был рассчитан на синусы: под новые формы модуляция ослабляется.
		for(int i = 0; i < 4 && soften; i++)
		{
			for(int from = 0; from < 4; from++)
			{
				if(!patch.ops[i].input[from])
					continue;
				auto &source = patch.ops[from];
				const int gentle = std::max(GentleLevel(patch.ops[i].wave), GentleLevel(source.wave)) * soften / 2;
				if(from == i)
					patch.ops[i].input[i] = static_cast<uint8>(std::max(patch.ops[i].input[i] - gentle / 2, 1));
				else if(!source.output)
					source.level = static_cast<uint8>(std::max<int>(source.level, gentle));
			}
		}
	}

	// То же для голоса YM2414: у него восемь своих форм. extra — формы по операторам.
	void WavesOPZ(OPN2Patch &patch, std::array<uint8, 4> &waves, int kind)
	{
		waves = {};
		if(!(Parts & PartWaves))
			return;
		uint32 allowed = 0;
		for(const uint8 wave : OPZWaves)
			allowed |= WaveMask & (1u << wave);
		const auto choice = ChooseWaves(kind, allowed, allowed);
		const uint8 carriers = Carriers[patch[0] & 7];
		int gentle = 0;
		for(int op = 0; op < 4; op++)
		{
			const uint8 wave = choice.wave[(carriers >> op) & 1];
			if(!((choice.operators >> op) & 1) || wave == OFM8Patch::WaveSine)
				continue;
			waves[op] = static_cast<uint8>(std::find(std::begin(OPZWaves), std::end(OPZWaves), wave) - std::begin(OPZWaves));
			gentle = std::max(gentle, GentleLevel(wave));
		}
		gentle = gentle * WaveTastes[kind].soften / 2;
		for(int op = 0; op < 4 && gentle; op++)
		{
			if(uint8 &level = patch[2 + op * 7]; !((carriers >> op) & 1))
				level = static_cast<uint8>(std::max<int>(level, gentle));
		}
	}

private:
	static bool WaveAllowed(int wave) { return wave == 0 || ((OPLWaveMask >> wave) & 1); }

	// Keep recent families out of the draw, separately for each instrument kind.
	// With a locked algorithm the pool can be tiny. Prefer the oldest eligible
	// family, relaxing the algorithm only if the bank has no match at all.
	template<typename Group>
	using History = std::array<std::array<const Group *, 3>, NumKinds>;

	template<size_t N, typename Group, typename Matches>
	const Group &Pick(const Group (&groups)[N], int kind, History<Group> &history, Matches matches)
	{
		if(kind < 0 || kind >= NumKinds)
			return groups[0];
		auto &recent = history[kind];
		const auto eligible = [&](const Group &g) { return g.kind == kind && matches(g); };
		const bool constrained = std::any_of(std::begin(groups), std::end(groups), eligible);
		const Group *picked = nullptr;
		int bestAge = -1, total = 0;
		for(const auto &group : groups)
		{
			if(group.kind != kind || (constrained && !matches(group)))
				continue;
			const int age = static_cast<int>(std::find(recent.begin(), recent.end(), &group) - recent.begin());
			if(age < bestAge)
				continue;
			if(age > bestAge)
			{
				bestAge = age;
				total = 0;
			}
			const int weight = group.weight + 2;
			total += weight;
			if(Int(1, total) <= weight)
				picked = &group;
		}
		if(!picked)
			return groups[0];
		std::move_backward(recent.begin(), recent.end() - 1, recent.end());
		recent.front() = picked;
		return *picked;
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

	History<YMGroup> m_recentYM{};
	History<OPLGroup> m_recentOPL{};
	const YMGroup *m_lastYM = nullptr;
	const OPLGroup *m_lastOPL = nullptr;
	std::mt19937 m_rng{std::random_device{}()};
};

// Роль оператора: не участвует, модулирует, слышен.
enum Role : uint8 { Unused, Modulates, Heard };

// Из какого оператора другого голоса брать значения: слышимому — от слышимого,
// модулятору — от модулятора. -1 — брать не у кого, остаётся своё.
template<size_t N>
std::array<int, N> MatchOperators(const std::array<Role, N> &to, const std::array<Role, N> &from)
{
	std::array<int, N> match{};
	std::array<size_t, 3> next{};
	for(size_t op = 0; op < N; op++)
	{
		match[op] = -1;
		if(from[op] == to[op])
		{
			match[op] = static_cast<int>(op);
			continue;
		}
		for(size_t step = 0, at = next[to[op]]; step < N && match[op] < 0; step++, at++)
		{
			if(from[at % N] != to[op])
				continue;
			match[op] = static_cast<int>(at % N);
			next[to[op]] = at + 1;
		}
	}
	return match;
}

// Больше слышимых операторов — каждый тише: 3 дБ на удвоение, step — шагов на 3 дБ.
template<size_t N>
int CountLevel(const std::array<Role, N> &to, const std::array<Role, N> &from, int step)
{
	const auto count = [](const auto &roles) { return std::max(1.0, static_cast<double>(std::count(roles.begin(), roles.end(), Heard))); };
	return static_cast<int>(std::lround(std::log2(count(to) / count(from)) * step));
}

inline std::array<Role, 8> Roles(const OFM8Patch &patch)
{
	std::array<Role, 8> roles{};
	const uint8 used = patch.UsedMask();
	for(size_t op = 0; op < roles.size(); op++)
		roles[op] = !((used >> op) & 1) ? Unused : patch.ops[op].output ? Heard : Modulates;
	return roles;
}

inline std::array<Role, 4> RolesYM(const OPN2Patch &patch)
{
	std::array<Role, 4> roles{};
	for(size_t op = 0; op < roles.size(); op++)
		roles[op] = patch[2 + op * 7] >= 120 ? Unused : ((Carriers[patch[0] & 7] >> op) & 1) ? Heard : Modulates;
	return roles;
}

// Соединить прежний голос с новым: выбранные части — от нового.
inline OFM8Patch Mix(const OFM8Patch &old, const OFM8Patch &fresh, uint32 parts)
{
	const bool scheme = (parts & PartScheme) != 0;
	const OFM8Patch &other = scheme ? old : fresh;
	OFM8Patch result = scheme ? fresh : old;
	const auto to = Roles(result), from = Roles(other);
	const auto match = MatchOperators(to, from);
	const int quieter = CountLevel(to, from, 4);
	// Часть берётся у второго голоса, если основа не тот, от кого она нужна.
	const auto foreign = [&](uint32 part) { return ((parts & part) != 0) != scheme; };
	for(size_t i = 0; i < OFM8Patch::Operators; i++)
	{
		if(match[i] < 0 || to[i] == Unused)
			continue;
		auto &op = result.ops[i];
		const auto &source = other.ops[match[i]];
		// Оператор с постоянной частотой живёт только целиком: его уровень рассчитан
		// на неё, и по отдельности они дают шум.
		if((op.flags | source.flags) & OFM8Patch::OpFixed)
			continue;
		if(foreign(PartFrequencies))
		{
			op.ratio = source.ratio;
			op.detune = source.detune;
			op.beat = source.beat;
			op.fixedHz = source.fixedHz;
			op.flags = static_cast<uint8>((op.flags & ~OFM8Patch::OpFixed) | (source.flags & OFM8Patch::OpFixed));
		}
		if(foreign(PartLevels))
		{
			op.level = static_cast<uint8>(std::clamp(source.level + (to[i] == Heard ? quieter : 0), 0, static_cast<int>(OFM8Patch::MaxLevel) - 1));
			op.levelScale = source.levelScale;
			op.volumeLevel = source.volumeLevel;
			op.scaleOffset = source.scaleOffset;
			op.pan = source.pan;
		}
		if(foreign(PartEnvelopes))
		{
			op.attack = source.attack;
			op.decay = source.decay;
			op.sustainRate = source.sustainRate;
			op.release = source.release;
			op.reverb = source.reverb;
			op.sustain = source.sustain;
			op.rateScale = source.rateScale;
			op.envShape = source.envShape;
			op.envShift = source.envShift;
		}
		if(foreign(PartWaves))
			op.wave = source.wave;
	}
	if(foreign(PartVibrato))
	{
		result.pitchLfoWave = other.pitchLfoWave;
		result.ampLfoWave = other.ampLfoWave;
		result.pitchLfoRate = other.pitchLfoRate;
		result.ampLfoRate = other.ampLfoRate;
		result.pitchLfoDepth = other.pitchLfoDepth;
		result.ampLfoDepth = other.ampLfoDepth;
	}
	return result;
}

// То же, но запертые операторы остаются точно такими же, вместе со всеми своими
// проводами. Ветка запертого оператора — всё, что с ним соединено, — сохраняет
// схему; новая схема достаётся остальным. LFO общий на голос, поэтому тоже прежний.
inline OFM8Patch MixUnlocked(const OFM8Patch &old, const OFM8Patch &fresh, uint32 parts)
{
	constexpr size_t Ops = OFM8Patch::Operators;
	if(!old.locked)
		return Mix(old, fresh, parts);
	parts &= ~PartVibrato;
	OFM8Patch result = Mix(old, fresh, parts & ~PartScheme);
	const auto bit = [](size_t op) { return static_cast<uint8>(1u << op); };
	if(parts & PartScheme)
	{
		const auto grow = [&](uint8 mask, bool sources)
		{
			for(uint8 previous = 0; previous != mask;)
			{
				previous = mask;
				for(size_t to = 0; to < Ops; to++)
				{
					for(size_t from = 0; from < Ops; from++)
					{
						if(old.ops[to].input[from] && (mask & bit(sources ? to : from)))
							mask |= bit(sources ? from : to);
					}
				}
			}
			return mask;
		};
		const uint8 kept = grow(grow(old.locked, false), true);
		// На свободные места — ветки нового голоса: слышимый оператор и ближайшие
		// к нему модуляторы, сколько поместится.
		const OFM8Patch source = Mix(old, fresh, parts);
		const auto roles = Roles(source);
		std::array<int, Ops> place;
		place.fill(-1);
		size_t slot = 0;
		const auto put = [&](size_t op)
		{
			while(slot < Ops && (kept & bit(slot)))
				slot++;
			if(place[op] < 0 && slot < Ops)
				place[op] = static_cast<int>(slot++);
			return place[op] >= 0;
		};
		for(size_t carrier = 0; carrier < Ops; carrier++)
		{
			if(roles[carrier] != Heard || !put(carrier))
				continue;
			std::array<size_t, Ops> queue{carrier};
			uint8 seen = bit(carrier);
			for(size_t at = 0, count = 1; at < count; at++)
			{
				for(size_t from = 0; from < Ops; from++)
				{
					if((seen & bit(from)) || !source.ops[queue[at]].input[from] || roles[from] == Unused || !put(from))
						continue;
					seen |= bit(from);
					queue[count++] = from;
				}
			}
		}
		for(size_t op = 0; op < Ops; op++)
		{
			if(!(kept & bit(op)))
				result.ops[op] = {};
		}
		for(size_t op = 0; op < Ops; op++)
		{
			if(place[op] < 0)
				continue;
			auto &target = result.ops[place[op]];
			target = source.ops[op];
			target.input.fill(0);
			for(size_t from = 0; from < Ops; from++)
			{
				if(place[from] >= 0)
					target.input[place[from]] = source.ops[op].input[from];
			}
		}
		const int quieter = CountLevel(Roles(result), roles, 4);
		for(size_t op = 0; op < Ops; op++)
		{
			if(place[op] >= 0 && roles[op] == Heard)
			{
				uint8 &level = result.ops[place[op]].level;
				level = static_cast<uint8>(std::clamp(level + quieter, 0, static_cast<int>(OFM8Patch::MaxLevel) - 1));
			}
		}
	}
	for(size_t op = 0; op < Ops; op++)
	{
		if(old.locked & bit(op))
			result.ops[op] = old.ops[op];
		result.ops[op].placeX = old.ops[op].placeX;
		result.ops[op].placeY = old.ops[op].placeY;
	}
	return result;
}

// Голос YM и то, чего нет в самом патче: у YM2414 форма волны, тонкий множитель и
// сдвиг огибающей (по два байта на оператор, как в регистрах).
inline OPN2Patch Mix(const OPN2Patch &old, const OPN2Patch &fresh, uint32 parts, const OPZExtra &oldExtra, OPZExtra &extra)
{
	const bool scheme = (parts & PartScheme) != 0;
	const OPN2Patch &other = scheme ? old : fresh;
	OPN2Patch result = scheme ? fresh : old;
	const OPZExtra freshExtra = extra;
	const OPZExtra &otherExtra = scheme ? oldExtra : freshExtra;
	if(!scheme)
		extra = oldExtra;
	const auto to = RolesYM(result), from = RolesYM(other);
	const auto match = MatchOperators(to, from);
	const int quieter = CountLevel(to, from, 4);
	const auto foreign = [&](uint32 part) { return ((parts & part) != 0) != scheme; };
	const auto take = [](uint8 &value, uint8 source, uint8 mask) { value = static_cast<uint8>((value & ~mask) | (source & mask)); };
	for(int i = 0; i < 4; i++)
	{
		if(match[i] < 0 || to[i] == Unused)
			continue;
		uint8 *reg = &result[1 + i * 7];
		const uint8 *source = &other[1 + match[i] * 7];
		if(foreign(PartFrequencies))
		{
			reg[0] = source[0];
			take(reg[4], source[4], 0xC0);
			take(extra[i], otherExtra[match[i]], 0x0F);
		}
		if(foreign(PartLevels))
			reg[1] = static_cast<uint8>(std::clamp(source[1] + (to[i] == Heard ? quieter : 0), 0, 127));
		if(foreign(PartEnvelopes))
		{
			reg[2] = source[2];
			take(reg[3], source[3], 0x1F);
			take(reg[4], source[4], 0x3F);
			reg[5] = source[5];
			reg[6] = source[6];
			extra[4 + i] = otherExtra[4 + match[i]];
		}
		if(foreign(PartWaves))
			take(extra[i], otherExtra[match[i]], 0x70);
		if(foreign(PartVibrato))
			take(reg[3], source[3], 0x80);
	}
	return result;
}

// Пара операторов OPL. pair — вторая пара четырёхоператорного голоса или обе в нём:
// бит соединения там значит другое, слышен только второй оператор.
inline OPLPatch Mix(const OPLPatch &old, const OPLPatch &fresh, uint32 parts, bool fourOp)
{
	const bool scheme = (parts & PartScheme) != 0;
	const OPLPatch &other = scheme ? old : fresh;
	OPLPatch result = scheme ? fresh : old;
	const auto roles = [fourOp](const OPLPatch &patch) { return std::array<Role, 2>{{!fourOp && (patch[10] & 1) ? Heard : Modulates, Heard}}; };
	const auto to = roles(result), from = roles(other);
	const auto match = MatchOperators(to, from);
	const int quieter = CountLevel(to, from, 4);
	const auto foreign = [&](uint32 part) { return ((parts & part) != 0) != scheme; };
	const auto take = [](uint8 &value, uint8 source, uint8 mask) { value = static_cast<uint8>((value & ~mask) | (source & mask)); };
	for(int i = 0; i < 2; i++)
	{
		if(match[i] < 0)
			continue;
		const int at = match[i];
		if(foreign(PartFrequencies))
			take(result[i], other[at], 0x0F);
		if(foreign(PartLevels))
			result[2 + i] = static_cast<uint8>((other[2 + at] & 0xC0) | std::clamp((other[2 + at] & 0x3F) + (to[i] == Heard ? quieter : 0), 0, 63));
		if(foreign(PartEnvelopes))
		{
			take(result[i], other[at], 0x30);
			result[4 + i] = other[4 + at];
			result[6 + i] = other[6 + at];
		}
		if(foreign(PartWaves))
			result[8 + i] = other[8 + at];
		if(foreign(PartVibrato))
			take(result[i], other[at], 0xC0);
	}
	return result;
}

// То же с запертыми операторами (бит 0 — первый): они и соединение голоса остаются
// как есть. Обратная связь принадлежит первому оператору.
inline OPN2Patch MixUnlocked(const OPN2Patch &old, const OPN2Patch &fresh, uint32 parts, const OPZExtra &oldExtra, OPZExtra &extra, uint8 locked)
{
	if(!(locked & 0x0F))
		return Mix(old, fresh, parts, oldExtra, extra);
	OPN2Patch result = Mix(old, fresh, parts & ~PartScheme, oldExtra, extra);
	if((parts & PartScheme) && !(locked & 1))
		result[0] = static_cast<uint8>((result[0] & ~0x38) | (fresh[0] & 0x38));
	for(size_t op = 0; op < 4; op++)
	{
		if(!((locked >> op) & 1))
			continue;
		std::copy_n(old.begin() + 1 + op * 7, 7, result.begin() + 1 + op * 7);
		extra[op] = oldExtra[op];
		extra[4 + op] = oldExtra[4 + op];
	}
	return result;
}

// Пара операторов OPL; anyLocked — в голосе заперт хоть один, пусть и в другой паре.
inline OPLPatch MixUnlocked(const OPLPatch &old, const OPLPatch &fresh, uint32 parts, bool fourOp, uint8 locked, bool anyLocked)
{
	if(!anyLocked)
		return Mix(old, fresh, parts, fourOp);
	OPLPatch result = Mix(old, fresh, parts & ~PartScheme, fourOp);
	if((parts & PartScheme) && !(locked & 1))
		result[10] = static_cast<uint8>((result[10] & ~0x0E) | (fresh[10] & 0x0E));
	for(size_t op = 0; op < 2; op++)
	{
		for(size_t value = op; value < 10 && ((locked >> op) & 1); value += 2)
			result[value] = old[value];
	}
	return result;
}

inline Generator &Random()
{
	static Generator generator;
	return generator;
}

}  // namespace RandomSound

OPENMPT_NAMESPACE_END
