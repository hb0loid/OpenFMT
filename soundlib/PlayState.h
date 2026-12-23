/*
 * PlayState.h
 * -----------
 * Purpose: This class represents all of the playback state of a module.
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "ModChannel.h"
#include "Snd_defs.h"

#include <map>
#include <optional>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

struct PlayState
{
	friend class CSoundFile;

public:
	samplecount_t m_lTotalSampleCount = 0;  // Total number of rendered samples
protected:
	samplecount_t m_nBufferCount = 0;  // Remaining number samples to render for this tick
	double m_dBufferDiff = 0.0;        // Modern tempo rounding error compensation

public:
	double m_ppqPosFract = 0.0;  // Fractional PPQ position within current measure
	uint32 m_ppqPosBeat = 0;     // PPQ position of the last start of measure
	// Сыгранные доли без округления до такта. NaN — место узнаётся при игре.
	double m_timelinePos = 0.0, m_timelinePatternPos = 0.0;
	uint32 m_nTickCount = 0;     // Current tick being processed
protected:
	uint32 m_nPatternDelay = 0;  // Pattern delay (rows)
	uint32 m_nFrameDelay = 0;    // Fine pattern delay (ticks)
public:
	uint32 m_nSamplesPerTick = 0;
	ROWINDEX m_nCurrentRowsPerBeat = 0;     // Current time signature
	ROWINDEX m_nCurrentRowsPerMeasure = 0;  // Current time signature
	uint32 m_nMusicSpeed = 0;               // Current speed
	TEMPO m_nMusicTempo;                    // Current tempo

	// Playback position
	ROWINDEX m_nRow = 0;      // Current row being processed
	ROWINDEX m_nNextRow = 0;  // Next row to process
protected:
	ROWINDEX m_nextPatStartRow = 0;  // For FT2's E60 bug
	ROWINDEX m_breakRow = 0;         // Candidate target row for pattern break
	ROWINDEX m_patLoopRow = 0;       // Candidate target row for pattern loop
	ORDERINDEX m_posJump = 0;        // Candidate target order for position jump

public:
	PATTERNINDEX m_nPattern = 0;                     // Current pattern being processed
	ORDERINDEX m_nCurrentOrder = 0;                  // Current order being processed
	ORDERINDEX m_nNextOrder = 0;                     // Next order to process
	ORDERINDEX m_nSeqOverride = ORDERINDEX_INVALID;  // Queued order to be processed next, regardless of what order would normally follow
	struct PluginRamp
	{
		ROWINDEX first = ROWINDEX_INVALID, last = ROWINDEX_INVALID;
		PLUGINDEX plugin = 0;
		PlugParamIndex parameter = 0;
		uint16 from = 0, to = 0;
		CHANNELINDEX channel = 0;
	};
	std::vector<PluginRamp> m_pluginRamps;  // переходы, идущие на текущей строке
	PATTERNINDEX m_pluginRampPattern = PATTERNINDEX_INVALID;
	ORDERINDEX m_pluginRampOrder = ORDERINDEX_INVALID;
	ROWINDEX m_pluginRampRow = ROWINDEX_INVALID;
	OrderTransitionMode m_seqOverrideMode = OrderTransitionMode::AtPatternEnd;

	CHANNELINDEX m_lastMovedChannel = CHANNELINDEX_INVALID;  // IT compat Gxx + carry + porta bug emulation

	// Global volume
public:
	int32 m_nGlobalVolume = MAX_GLOBAL_VOLUME;  // Current global volume (0...MAX_GLOBAL_VOLUME)
	double m_chipSeekTime = -1.0;  // Время точки старта по счёту перемотки (для голосов чипов)
	uint32 m_chipSeekTick = 0;     // Она же в тиках
	uint8 m_furnaceArpSpeed = 0;  // Скорость арпеджио после `=xx` (E0xx Furnace); 0 — как в свойствах песни
	int16 m_fmLfoSpeed = -1;      // LFO чипа FM после эффекта; -1 — не менялся
	uint32 m_fmLfoCounter = 0;    // Счётчик LFO YM2612 по счёту перемотки на момент m_fmLfoTime
	double m_fmLfoTime = 0.0;
	int16 m_fmOpmLfo = -1;        // Частота LFO YM2151 после `%xx`; -1 — не менялась
	int16 m_fmNoise = -1;         // Шум YM2151 после `@xx` и чей он; -1 — не менялся
	CHANNELINDEX m_fmNoiseChannel = 0;
	// Channel 3 operator effects modify one shared voice, in song order.
	struct FMExtSeek
	{
		std::array<int16, 4> levels{-1, -1, -1, -1};
		std::array<int8, 4> decay{-1, -1, -1, -1};
		std::array<int8, 4> decay2{-1, -1, -1, -1};
		int16 depth = -1;
	} m_fmExtSeek;
	// Темп FamiTracker (CSoundGen): строка начинается, когда накопитель дошёл
	// до нуля; m_ftReset — начать песню FT заново (чип и темп).
	struct FamiTrackerTempo
	{
		int speed = 6, tempo = 150, accum = 0, decrement = 0, remainder = 0;
		int grooveIndex = -1, groovePos = 0;
		bool halt = false;
	} m_ft;
	bool m_ftReset = true;
	bool m_ftChipReset = true;  // сбросить чип FT (после старта или перемотки)
protected:
	// Global volume ramping
	int32 m_nSamplesToGlobalVolRampDest = 0, m_nGlobalVolumeRampAmount = 0;
	int32 m_nGlobalVolumeDestination = 0, m_lHighResRampingGlobalVolume = 0;

public:
	FlagSet<PlayFlags> m_flags = SONG_POSITIONCHANGED;

	std::array<CHANNELINDEX, MAX_CHANNELS> ChnMix;  // Index of channels in Chn to be actually mixed
	std::array<ModChannel, MAX_CHANNELS> Chn;       // Mixing channels... First m_nChannels channels are directly mapped to pattern channels (i.e. they are never NNA channels)!
	GlobalScriptState m_globalScriptState;

	struct MIDIMacroEvaluationResults
	{
		std::map<PLUGINDEX, float> pluginDryWetRatio;
		std::map<std::pair<PLUGINDEX, PlugParamIndex>, PlugParamValue> pluginParameter;
	};

	std::vector<uint8> m_midiMacroScratchSpace;
	std::optional<MIDIMacroEvaluationResults> m_midiMacroEvaluationResults;

public:
	PlayState();

	void ResetGlobalVolumeRamping() noexcept;

	void UpdateTimeSignature(const CSoundFile &sndFile) noexcept;
	void UpdatePPQ(bool patternTransition) noexcept;
	double PPQPos() const noexcept;

	// Сколько отсчётов текущего тика ещё не отрисовано (для плавного положения в интерфейсе).
	constexpr samplecount_t SamplesLeftInTick() const noexcept { return m_nBufferCount; }

	constexpr bool AtStartOfTick() const noexcept
	{
		return m_nBufferCount == m_nSamplesPerTick;
	}

	constexpr uint32 TicksOnRow() const noexcept
	{
		return (m_nMusicSpeed + m_nFrameDelay) * std::max(m_nPatternDelay, uint32(1));
	}

	mpt::span<ModChannel> PatternChannels(const CSoundFile &sndFile) noexcept;
	mpt::span<const ModChannel> PatternChannels(const CSoundFile &sndFile) const noexcept
	{
		return const_cast<PlayState *>(this)->PatternChannels(sndFile);
	}

	mpt::span<ModChannel> BackgroundChannels(const CSoundFile &sndFile) noexcept;
	mpt::span<const ModChannel> BackgroundChannels(const CSoundFile &sndFile) const noexcept
	{
		return const_cast<PlayState *>(this)->PatternChannels(sndFile);
	}
};


OPENMPT_NAMESPACE_END
