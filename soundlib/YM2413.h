/*
 * YM2413.h
 * --------
 * Purpose: YM2413 (OPLL) for the importers: ROM tones as OPL voices, rhythm sounds rendered with emu2413.
 * Notes  : Shared by the VGM and Furnace importers.
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "Snd_defs.h"
#include "../include/emu2413/emu2413.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

// Тембры ПЗУ YM2413 (из emu2413): 0 — свой тембр, 1–15 — мелодические,
// 16–18 — ударные.
inline constexpr uint8 YM2413Tones[19 * 8] =
{
#include "../include/emu2413/2413tone.h"
};

// То же у VRC7 (Konami).
inline constexpr uint8 VRC7Tones[19 * 8] =
{
#include "../include/emu2413/vrc7tone_nuke.h"
};

// Патч OPL из регистров тембра OPLL (0–7). Уровень несущей — громкость канала,
// в тембре его нет.
inline OPLPatch YM2413ToneToOPL(const uint8 *r, bool sustain)
{
	// Масштаб уровня по клавиатуре: у OPLL 1 — 1,5 дБ на октаву, 2 — 3 дБ,
	// у OPL эти два значения переставлены.
	const auto ksl = [](uint8 v) { return static_cast<uint8>(((v & 0x80) >> 1) | ((v & 0x40) << 1) | (v & 0x3F)); };
	OPLPatch p{};
	p[0] = r[0];
	p[1] = r[1];
	p[2] = ksl(r[2]);
	p[3] = ksl(r[3] & 0xC0);
	p[4] = r[4];
	p[5] = r[5];
	p[6] = r[6];
	p[7] = r[7];
	// Отпускание — по правилам YM2413, с флагом SUS канала или без.
	p[11] = sustain ? OPLReleaseOPLLSustain : OPLReleaseOPLL;
	// Выпрямленная синусоида OPLL — полусинусоида OPL (волна 1).
	p[8] = (r[3] & 0x08) ? 1 : 0;
	p[9] = (r[3] & 0x10) ? 1 : 0;
	p[10] = static_cast<uint8>((r[3] & 7) << 1);
	return p;
}

// Тембр, сменённый на ходу, продолжает огибающую прежнего: оператор может
// остаться на уровне, на котором его застали. Возвращает этот уровень для обоих
// операторов в шагах TL (0,75 дБ); -1 — огибающая сама приходит туда же, куда у
// ноты, взятой последним тембром. samplesPerTone — отсчёты clock / 72.
inline std::array<int, 2> YM2413HeldLevels(const std::array<uint8, 8> &own, const std::vector<uint8> &tones, uint32 samplesPerTone)
{
	std::array<int, 2> held{-1, -1};
	if(tones.size() < 2)
		return held;
	constexpr uint32 Clock = 3579545, Rate = Clock / 72;
	// Уровни операторов через 0,1 и 0,3 с после последней смены.
	const auto run = [&](size_t first)
	{
		std::array<std::array<int, 2>, 2> levels{};
		OPLL *chip = OPLL_new(Clock, Rate);
		if(!chip)
			return levels;
		OPLL_resetPatch(chip, 7);
		OPLL_reset(chip);
		for(uint8 r = 0; r < 8; r++)
			OPLL_writeReg(chip, r, own[r]);
		OPLL_writeReg(chip, 0x10, 0x22);
		for(size_t i = first; i < tones.size(); i++)
		{
			OPLL_writeReg(chip, 0x30, static_cast<uint8>((tones[i] & 15) << 4));
			if(i == first)
				OPLL_writeReg(chip, 0x20, 0x19);
			const uint32 samples = (i + 1 < tones.size()) ? samplesPerTone : Rate / 10;
			for(uint32 s = 0; s < samples; s++)
				OPLL_calc(chip);
		}
		levels[0] = {static_cast<int>(chip->slot[0].eg_out), static_cast<int>(chip->slot[1].eg_out)};
		for(uint32 s = 0; s < Rate / 5; s++)
			OPLL_calc(chip);
		levels[1] = {static_cast<int>(chip->slot[0].eg_out), static_cast<int>(chip->slot[1].eg_out)};
		OPLL_delete(chip);
		return levels;
	};
	const auto changed = run(0), plain = run(tones.size() - 1);
	for(size_t op = 0; op < 2; op++)
	{
		// Почти тишина (от 45 дБ) — затухшая нота, а не удержание.
		if(changed[0][op] == changed[1][op] && changed[0][op] < 120 && std::abs(changed[1][op] - plain[1][op]) > 1)
			held[op] = (changed[0][op] + 1) / 2;
	}
	return held;
}

// Звук ударного (0 бочка, 1 малый, 2 том, 3 тарелка, 4 хай-хэт) на полной
// громкости, частота — clock / 72. frequency — регистры 1x и 2x каналов 7–9.
// Тембры ударных у OPLL затухающие, нота доигрывает сама.
inline std::vector<int16> RenderYM2413Drum(uint32 clock, uint8 drum, const std::array<uint16, 3> &frequency)
{
	const double rate = clock / 72.0;
	std::vector<int16> pcm;
	OPLL *chip = OPLL_new(clock, static_cast<uint32_t>(std::lround(rate)));
	if(!chip)
		return pcm;
	// Набор тембров 7 — YM2413 (0–6 у этой сборки emu2413 — VRC7).
	OPLL_resetPatch(chip, 7);
	OPLL_reset(chip);
	for(uint8 channel = 0; channel < 3; channel++)
	{
		OPLL_writeReg(chip, 0x16 + channel, frequency[channel] & 0xFF);
		OPLL_writeReg(chip, 0x26 + channel, (frequency[channel] >> 8) & 0x0F);
	}
	static constexpr uint8 Reg[] = {0x36, 0x37, 0x38, 0x38, 0x37};
	static constexpr uint8 Mask[] = {0x0F, 0x0F, 0xF0, 0x0F, 0xF0};
	OPLL_writeReg(chip, 0x36, 0xFF);
	OPLL_writeReg(chip, 0x37, 0xFF);
	OPLL_writeReg(chip, 0x38, 0xFF);
	OPLL_writeReg(chip, Reg[drum], static_cast<uint8>(0xFF & ~Mask[drum]));
	OPLL_writeReg(chip, 0x0E, 0x20);
	OPLL_writeReg(chip, 0x0E, static_cast<uint8>(0x20 | (0x10 >> drum)));
	const size_t maxLength = static_cast<size_t>(rate * 2.0);
	size_t quiet = 0, lastLoud = 0;
	for(size_t i = 0; i < maxLength && quiet < static_cast<size_t>(rate / 20.0); i++)
	{
		const int16 v = OPLL_calc(chip);
		pcm.push_back(v);
		if(std::abs(v) > 2)
		{
			quiet = 0;
			lastLoud = i + 1;
		} else if(i > static_cast<size_t>(rate / 50.0))
		{
			quiet++;
		}
	}
	pcm.resize(lastLoud);
	OPLL_delete(chip);
	return pcm;
}

OPENMPT_NAMESPACE_END
