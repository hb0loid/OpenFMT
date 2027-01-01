/*
 * PluginChain.h
 * -------------
 * Purpose: A channel's, instrument's or the master's effects as one ordered list.
 * Notes  : The list is built on the existing plugin slots and their "Output To" links,
 *          so songs stay readable by any OpenMPT: the chain is only a different view.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "../soundlib/Snd_defs.h"
#include <vector>

OPENMPT_NAMESPACE_BEGIN

class CModDoc;
class CSoundFile;

struct ChainTarget
{
	enum Kind : uint8 { Channel, Instrument, Master, Send, Track, Sample };
	Kind kind = Channel;
	uint32 index = 0;  // канал с нуля, инструмент и сэмпл с единицы; у мастера не нужен

	static ChainTarget ForChannel(CHANNELINDEX chn) { return {Channel, chn}; }
	static ChainTarget ForInstrument(INSTRUMENTINDEX ins) { return {Instrument, ins}; }
	static ChainTarget ForSample(SAMPLEINDEX smp) { return {Sample, smp}; }
	static ChainTarget ForMaster() { return {Master, 0}; }
	static ChainTarget ForSend(uint32 bus) { return {Send, bus}; }
	static ChainTarget ForTrack(uint32 track) { return {Track, track}; }
};

namespace PluginChain
{
	// Слоты цепочки по порядку прохождения звука.
	std::vector<PLUGINDEX> Get(const CSoundFile &sndFile, ChainTarget target);
	// Сколько каналов и инструментов слышат этот слот (цепочка бывает общей).
	int Users(const CSoundFile &sndFile, PLUGINDEX slot);

	// Каждая операция сама сообщает документу о правке.
	bool Append(CModDoc &doc, ChainTarget target, CWnd *parent);
	bool Replace(CModDoc &doc, PLUGINDEX slot, CWnd *parent);
	bool Remove(CModDoc &doc, ChainTarget target, size_t position);
	bool Move(CModDoc &doc, ChainTarget target, size_t position, int direction);
	// Плагины инструментов дорожки, чей звук проходит мимо её эффектов. blocked — тот же плагин играет и на другой дорожке.
	struct Missed
	{
		PLUGINDEX slot;
		bool blocked;
	};
	std::vector<Missed> MissedByTrack(const CSoundFile &sndFile, uint32 track);
	// Перенести эффекты дорожки в слоты после этих плагинов.
	bool MoveAfterInstruments(CModDoc &doc, uint32 track);
	// Копии эффектов одной дорожки встают на другую, у которой их нет.
	bool CopyTrack(CModDoc &doc, uint32 from, uint32 to);
	void ToggleBypass(CModDoc &doc, PLUGINDEX slot);
	void SetWet(CModDoc &doc, PLUGINDEX slot, int percent);
	int Wet(const CSoundFile &sndFile, PLUGINDEX slot);
	void Changed(CModDoc &doc, PLUGINDEX slot = PLUGINDEX_INVALID);
}

OPENMPT_NAMESPACE_END
