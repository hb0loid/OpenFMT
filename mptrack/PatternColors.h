/*
 * PatternColors.h
 * ---------------
 * Purpose: Colours of the pattern editor and which of them an effect gets
 * Notes  : Без типов Windows: теми же цветами рисует паттерн окно под Linux (папка qt).
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "EffectGroups.h"
#include "../soundlib/modcommand.h"
#include "mpt/base/numbers.hpp"
#include "mpt/base/saturate_round.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

OPENMPT_NAMESPACE_BEGIN

// User-defined colors
enum ModColor : uint8
{
	MODCOLOR_BACKNORMAL = 0,
	MODCOLOR_TEXTNORMAL,
	MODCOLOR_BACKCURROW,
	MODCOLOR_TEXTCURROW,
	MODCOLOR_BACKSELECTED,
	MODCOLOR_TEXTSELECTED,
	MODCOLOR_SAMPLE,
	MODCOLOR_BACKPLAYCURSOR,
	MODCOLOR_TEXTPLAYCURSOR,
	MODCOLOR_BACKHILIGHT,
	MODCOLOR_NOTE,
	MODCOLOR_INSTRUMENT,
	MODCOLOR_VOLUME,
	MODCOLOR_PANNING,
	MODCOLOR_PITCH,
	MODCOLOR_GLOBALS,
	MODCOLOR_ENVELOPES,
	MODCOLOR_VUMETER_LO,
	MODCOLOR_VUMETER_MED,
	MODCOLOR_VUMETER_HI,
	MODCOLOR_SEPSHADOW,
	MODCOLOR_SEPFACE,
	MODCOLOR_SEPHILITE,
	MODCOLOR_BLENDCOLOR,
	MODCOLOR_DODGY_COMMANDS,
	MODCOLOR_BACKSAMPLE,
	MODCOLOR_SAMPLESELECTED,
	MODCOLOR_BACKENV,
	MODCOLOR_VUMETER_LO_VST,
	MODCOLOR_VUMETER_MED_VST,
	MODCOLOR_VUMETER_HI_VST,
	MODCOLOR_ENVELOPE_RELEASE,
	MODCOLOR_SAMPLE_LOOPMARKER,
	MODCOLOR_SAMPLE_SUSTAINMARKER,
	MODCOLOR_SAMPLE_CUEPOINT,
	MODCOLOR_BACKRECORDROW,
	// Свои цвета для остальных типов эффектов: без них обычные команды берут
	// цвет строки, а громкостные — цвет колонки громкости, и половина эффектов
	// в строке выглядит одинаково.
	MODCOLOR_FXNORMAL,
	MODCOLOR_FXVOLUME,
	// Команды отдельных чипов: FM (OPN, OPM, OPL), PSG/SSG и FamiTracker.
	MODCOLOR_FXCHIP_FM,
	MODCOLOR_FXCHIP_PSG,
	MODCOLOR_FXCHIP_FAMI,
	MAX_MODCOLORS,
	// Internal color codes (not saved to color preset files)
	MODCOLOR_2NDHIGHLIGHT,
	MODCOLOR_DEFAULTVOLUME,
	MODCOLOR_DUMMYCOMMAND,
	MAX_MODPALETTECOLORS
};


// Тёмная схема автора: новые пользователи видят трекер таким же, как на снимках.
// Порядок — как в ModColor (Color00 … Color40 в mptrack.ini), байты — как в COLORREF: 0xBBGGRR.
inline constexpr uint32 DefaultModColors[] =
{
	0x160E0C,
	0x817703,
	0x48302A,
	0xFFFFFF,
	0x784830,
	0xFFFFFF,
	0x70E860,
	0x183C44,
	0xB0F0FF,
	0x281A16,
	0xF4ECE8,
	0xFFC878,
	0x90E050,
	0xD8D840,
	0x40C0FF,
	0x6060FF,
	0xFFC878,
	0x50C030,
	0x40C0FF,
	0x5050FF,
	0x1C1210,
	0x32221E,
	0x5C423A,
	0x1E1412,
	0x3030FF,
	0x160E0C,
	0xFFFFFF,
	0x160E0C,
	0xE0A040,
	0x40C0FF,
	0x5050FF,
	0x40C0FF,
	0x90E050,
	0xD8D840,
	0x40C0FF,
	0x2A2250,
	0xFF90C8,
	0x70E860,
	0xA748F4,
	0xF49E48,
	0x4896F4,
};

static_assert(std::size(DefaultModColors) == MAX_MODCOLORS);


// EffectType => ModColor mapping
inline constexpr int effectColors[] =
{
	0,
	MODCOLOR_GLOBALS,
	MODCOLOR_VOLUME,
	MODCOLOR_PANNING,
	MODCOLOR_PITCH,
};

static_assert(std::size(effectColors) == static_cast<size_t>(EffectType::NumTypes));

// То же для колонки эффектов. Там обычным и громкостным командам даны свои
// цвета: иначе арпеджио, ретригер и смещение сливаются с текстом строки, а
// скольжение громкости — с колонкой громкости.
inline constexpr int commandColors[] =
{
	MODCOLOR_FXNORMAL,
	MODCOLOR_GLOBALS,
	MODCOLOR_FXVOLUME,
	MODCOLOR_PANNING,
	MODCOLOR_PITCH,
};

static_assert(std::size(commandColors) == static_cast<size_t>(EffectType::NumTypes));

// Цвет буквы эффекта: команды чипов — цветом своего семейства (по разделам
// списка эффектов), остальные — по типу действия, как раньше.
inline int EffectLetterColor(EffectCommand command, uint8 param)
{
	static const auto chipColors = []
	{
		std::array<uint8, MAX_EFFECTS> colors{};
		for(size_t c = 0; c < MAX_EFFECTS; c++)
		{
			switch(EffectGroups::GroupOfCommand(static_cast<EffectCommand>(c)))
			{
			case EffectGroups::EffectGroup::FM:
			case EffectGroups::EffectGroup::FMExt:
			case EffectGroups::EffectGroup::OPL:
				colors[c] = MODCOLOR_FXCHIP_FM;
				break;
			case EffectGroups::EffectGroup::PSG:
			case EffectGroups::EffectGroup::SSG:
				colors[c] = MODCOLOR_FXCHIP_PSG;
				break;
			case EffectGroups::EffectGroup::FamiTracker:
				colors[c] = MODCOLOR_FXCHIP_FAMI;
				break;
			default:
				break;
			}
		}
		return colors;
	}();
	if(command < MAX_EFFECTS && chipColors[command])
		return chipColors[command];
	ModCommand probe;
	probe.command = command;
	probe.param = param;
	return commandColors[static_cast<size_t>(probe.GetEffectType())];
}


// Смесь двух цветов: из неё получаются полосы долей и приглушённые надписи.
inline uint8 HighlightColor(int c0, int c1)
{
	int cf0 = 0xC0 - (c1 >> 2) - (c0 >> 3);
	Limit(cf0, 0x40, 0xC0);
	int cf1 = 0x100 - cf0;
	return static_cast<uint8>((c0 * cf0 + c1 * cf1) >> 8);
}


// Цвета каналов песни, в которой их нет. rainbow: радуга по каналам, где соседи с одним
// именем получают один цвет; иначе у каждого канала цвет, далёкий от соседних.
// Возвращает, изменилось ли что-нибудь.
template <typename TChannels>
bool AssignChannelColors(TChannels &channels, const size_t minChannel, const size_t maxChannel, const bool rainbow)
{
	const auto startsGroup = [&channels](size_t i) { return channels[i].szName.empty() || channels[i].szName != channels[i - 1].szName; };
	int numGroups = 0;
	if(rainbow)
	{
		for(size_t i = minChannel + 1u; i < maxChannel; i++)
		{
			if(startsGroup(i))
				numGroups++;
		}
	}
	bool modified = false;
	const double hueFactor = rainbow ? (1.5 * mpt::numbers::pi) / std::max(1, numGroups - 1) : 1000.0;  // Three quarters of the color wheel, red to purple
	for(size_t i = minChannel, group = minChannel; i < maxChannel; i++)
	{
		if(i > minChannel && startsGroup(i))
			group++;
		const double hue = static_cast<double>(group) * hueFactor;  // 0...2pi
		const double saturation = 0.3;         // 0...2/3
		const double brightness = 1.2;         // 0...4/3
		const auto component = [&](double shift) { return static_cast<uint32>(mpt::saturate_round<uint8>(brightness * (1 + saturation * (std::cos(hue + shift) - 1.0)) * 255)); };
		const uint32 color = component(0.0) | (component(-2.09439) << 8) | (component(2.09439) << 16);
		if(channels[i].color != color)
		{
			channels[i].color = color;
			modified = true;
		}
	}
	return modified;
}

OPENMPT_NAMESPACE_END
