/*
 * FMOperatorState.h
 * -----------------
 * Purpose: Envelope position of an FM operator, for the editors
 * Notes  : (currently none)
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <algorithm>
#include <array>

OPENMPT_NAMESPACE_BEGIN

struct FMOperatorState
{
	enum Stage : uint8 { Idle, Attack, Decay, Sustain, Release };
	static constexpr uint16 Silence = 1023;

	uint32 strike = 0;          // Номер удара клавиши: у новой ноты больше
	uint16 envelope = Silence;  // Ослабление огибающей, шаг 0,09375 дБ
	Stage stage = Idle;
	uint8 loudness = 0;         // С уровнем оператора: 255 — полная, шаг вниз 0,375 дБ

	// attenuation — всё ослабление оператора, шаг 0,09375 дБ.
	void SetLoudness(int attenuation)
	{
		loudness = stage == Idle ? uint8(0) : static_cast<uint8>(std::clamp(255 - attenuation / 4, 0, 255));
	}

	// Из нескольких нот остаётся взятая последней, а громкость — самой громкой.
	void Merge(const FMOperatorState &other)
	{
		const uint8 louder = std::max(loudness, other.loudness);
		if(other.stage != Idle && (stage == Idle || other.strike > strike))
			*this = other;
		loudness = louder;
	}
};

// Операторы в порядке редактора; у чипов заняты первые два или четыре.
using FMOperatorStates = std::array<FMOperatorState, 8>;

OPENMPT_NAMESPACE_END
