/*
 * ChipRoute.h
 * -----------
 * Purpose: Where a chip voice is mixed: the main mix buffer or the input of its channel's plugin.
 * Notes  : Built once per mix block by CSoundFile; the chip engines only look it up.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "Snd_defs.h"

#include <array>

OPENMPT_NAMESPACE_BEGIN

// Голос чипа смешивается туда же, куда смешался бы сэмпл в этом канале:
// во вход плагина канала (или инструмента), если он есть, иначе в общий буфер.
struct ChipRoute
{
	int32 *main = nullptr;
	std::array<int32 *, MAX_CHANNELS> channel{};

	int32 *For(CHANNELINDEX c) const
	{
		return (c < MAX_CHANNELS && channel[c] != nullptr) ? channel[c] : main;
	}
	bool Routed(CHANNELINDEX c) const
	{
		return c < MAX_CHANNELS && channel[c] != nullptr;
	}
};

OPENMPT_NAMESPACE_END
