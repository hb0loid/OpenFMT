/*
 * ModSample.h
 * -----------
 * Purpose: Module Sample header class and helpers
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "Snd_defs.h"

OPENMPT_NAMESPACE_BEGIN

class CSoundFile;

// Sample Struct
struct ModSample
{
	SmpLength nLength;						// In frames
	SmpLength nLoopStart, nLoopEnd;			// Ditto
	SmpLength nSustainStart, nSustainEnd;	// Ditto
	union
	{
		void  *pSample;						// Pointer to sample data
		int8  *pSample8;					// Pointer to 8-bit sample data
		int16 *pSample16;					// Pointer to 16-bit sample data
	} pData;
	uint32 nC5Speed;						// Frequency of middle-C, in Hz (for IT/S3M/MPTM)
	uint16 nPan;							// Default sample panning (if pan flag is set), 0...256
	uint16 nVolume;							// Default volume, 0...256 (ignored if uFlags[SMP_NODEFAULTVOLUME] is set)
	uint16 nGlobalVol;						// Global volume (sample volume is multiplied by this), 0...64
	SampleFlags uFlags;						// Sample flags (see ChannelFlags enum)
	int8   RelativeTone;					// Relative note to middle c (for MOD/XM)
	int8   nFineTune;						// Finetune period (for MOD/XM), -128...127, unit is 1/128th of a semitone
	VibratoType nVibType;					// Auto vibrato type
	uint8  nVibSweep;						// Auto vibrato sweep (i.e. how long it takes until the vibrato effect reaches its full depth)
	uint8  nVibDepth;						// Auto vibrato depth
	uint8  nVibRate;						// Auto vibrato rate (speed)
	uint8  rootNote;						// For multisample import

	//char name[MAX_SAMPLENAME];			// Maybe it would be nicer to have sample names here, but that would require some refactoring.
	mpt::charbuf<MAX_SAMPLEFILENAME> filename;
	std::string GetFilename() const { return filename; }

	union
	{
		std::array<SmpLength, 9> cues;
		OPLPatch adlib;
	};

	OPN2Patch opn2{};
	FMLfo fmLfo = DefaultFMLfo;
	FMOplVolume fmOplVolume{};
	FMOplKsl fmOplKsl{};
	std::shared_ptr<const FMLevelMacro> fmLevelMacro;
	// Только на время работы, не сохраняется: операторы, заглушённые в
	// редакторе FM для прослушивания (бит 0 — оператор 1).
	uint8 fmOpMute = 0;
	// Операторы OPL и YM, которых не трогает Random в редакторе; у OFM8 — в его патче.
	uint8 fmOpLock = 0;
	// Громкость голоса чипа линейна, как у обычного сэмпла: патч всегда играет на полном уровне,
	// а громкость ложится множителем поверх. У OFM8 для этого свой закон громкости в патче.
	bool linearVolume = false;
	bool isOPN2 = false;  // Four-operator Yamaha patch uses the native FM mixer.
	bool isOPM = false;
	// YM2414 (OPZ): патч в раскладке YM2151 (isOPM тоже стоит) плюс opz.
	bool isOPZ = false;
	OPZExtra opz{};
	OPZTrack opzTrack{};  // YM2414: операторы фиксированной частоты, идущие за нотой
	// Сэмпл сэмплерного чипа (YMZ280B и т.п.): панорама как у чипа — на центре
	// полная громкость в оба уха, а не половина, как у обычного сэмпла.
	bool chipPanning = false;
	std::shared_ptr<const PSGPatch> psg;
	// OFM8 — свой синтезатор OpenFMT. Патч есть — голос играет он, а не OPL.
	std::shared_ptr<const OFM8Patch> ofm8;
	// Макросы Furnace у голоса OPL: арпеджио, высота, сброс фазы (из PSGPatch
	// берутся только они). Голос остаётся голосом OPL, а не PSG.
	std::shared_ptr<const PSGPatch> fmMacros;
	// Остальные макросы Furnace у голоса YM: регистры операторов, LFO, шум и т. д.
	std::shared_ptr<const FMMacroSet> fmMacroSet;

	const FMMacro *GetFMVolumeMacro() const
	{
		if(fmMacroSet)
			for(const auto &macro : fmMacroSet->macros)
				if(macro.target == FMMacro::Volume)
					return &macro;
		return nullptr;
	}
	// Вторая пара операторов голоса OPL3 в четыре оператора (регистры второго
	// канала пары в той же раскладке, что adlib). Пусто — голос в два оператора.
	std::shared_ptr<const OPLPatch> oplPair;
	OPLVoiceExtra oplExtra = NoOPLVoiceExtra;
	// Микшер: место сэмпла в нём остаётся за слотом, когда звук в слоте меняют, поэтому Initialize их не трогает.
	PLUGINDEX mixPlugin = 0;        // Начало своей цепочки эффектов, слот с единицы
	std::vector<uint8> sendLevels;  // Доли в посылы, 0..100%; недостающие — ноль
	uint8 SendLevel(size_t bus) const { return bus < sendLevels.size() ? sendLevels[bus] : uint8(0); }
	void SetSendLevel(size_t bus, uint8 level)
	{
		if(bus >= sendLevels.size())
			sendLevels.resize(bus + 1);
		sendLevels[bus] = level;
		while(!sendLevels.empty() && !sendLevels.back())
			sendLevels.pop_back();
	}
	void CopyMixer(const ModSample &other)
	{
		mixPlugin = other.mixPlugin;
		sendLevels = other.sendLevels;
	}
	void ResetMixer()
	{
		mixPlugin = 0;
		sendLevels.clear();
	}

	ModSample(MODTYPE type = MOD_TYPE_NONE)
	{
		pData.pSample = nullptr;
		Initialize(type);
	}

	bool HasSampleData() const noexcept
	{
		MPT_ASSERT(!pData.pSample || (pData.pSample && nLength > 0));  // having sample pointer implies non-zero sample length
		return pData.pSample != nullptr && nLength != 0;
	}

	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE const void *samplev() const noexcept
	{
		return pData.pSample;
	}
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE void *samplev() noexcept
	{
		return pData.pSample;
	}
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE const std::byte *sampleb() const noexcept
	{
		return mpt::void_cast<const std::byte*>(pData.pSample);
	}
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE std::byte *sampleb() noexcept
	{
		return mpt::void_cast<std::byte*>(pData.pSample);
	}
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE const int8 *sample8() const noexcept
	{
		MPT_ASSERT(GetElementarySampleSize() == sizeof(int8));
		return pData.pSample8;
	}
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE int8 *sample8() noexcept
	{
		MPT_ASSERT(GetElementarySampleSize() == sizeof(int8));
		return pData.pSample8;
	}
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE const int16 *sample16() const noexcept
	{
		MPT_ASSERT(GetElementarySampleSize() == sizeof(int16));
		return pData.pSample16;
	}
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE int16 *sample16() noexcept
	{
		MPT_ASSERT(GetElementarySampleSize() == sizeof(int16));
		return pData.pSample16;
	}
	template <typename Tsample>
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE const Tsample *sample() const noexcept = delete;
	template <typename Tsample>
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE Tsample *sample() noexcept = delete;

	// Return the size of one (elementary) sample in bytes.
	uint8 GetElementarySampleSize() const noexcept { return (uFlags & CHN_16BIT) ? 2 : 1; }

	// Return the number of channels in the sample.
	uint8 GetNumChannels() const noexcept { return (uFlags & CHN_STEREO) ? 2 : 1; }

	// Return the number of bytes per frame (Channels * Elementary Sample Size)
	uint8 GetBytesPerSample() const noexcept { return GetElementarySampleSize() * GetNumChannels(); }

	// Return the size which pSample is at least.
	SmpLength GetSampleSizeInBytes() const noexcept { return nLength * GetBytesPerSample(); }

	// Returns sample rate of the sample. The argument is needed because
	// the sample rate is obtained differently for different module types.
	uint32 GetSampleRate(const MODTYPE type) const;

	// Translate sample properties between two given formats.
	void Convert(MODTYPE fromType, MODTYPE toType);

	// Initialize sample slot with default values.
	void Initialize(MODTYPE type = MOD_TYPE_NONE);

	// Copies sample data from another sample slot and ensures that the 16-bit/stereo flags are set accordingly.
	bool CopyWaveform(const ModSample &smpFrom, SmpLength start = 0, SmpLength end = MAX_SAMPLE_LENGTH);

	// Replace waveform with given data, keeping the currently chosen format of the sample slot.
	void ReplaceWaveform(void *newWaveform, const SmpLength newLength, CSoundFile &sndFile);

	// Allocate sample based on a ModSample's properties.
	// Returns number of bytes allocated, 0 on failure.
	size_t AllocateSample();
	// Allocate sample memory. On sucess, a pointer to the silenced sample buffer is returned. On failure, nullptr is returned.
	static void *AllocateSample(SmpLength numFrames, size_t bytesPerSample);
	// Compute sample buffer size in bytes, including any overhead introduced by pre-computed loops and such. Returns 0 if sample is too big.
	static size_t GetRealSampleBufferSize(SmpLength numSamples, size_t bytesPerSample);

	void FreeSample();
	static void FreeSample(void *samplePtr);

	// Set loop points and update loop wrap-around buffer
	void SetLoop(SmpLength start, SmpLength end, bool enable, bool pingpong, CSoundFile &sndFile);
	// Set sustain loop points and update loop wrap-around buffer
	void SetSustainLoop(SmpLength start, SmpLength end, bool enable, bool pingpong, CSoundFile &sndFile);
	// Retrieve the normal loop points
	std::pair<SmpLength, SmpLength> GetLoop() const noexcept { return std::make_pair(nLoopStart, nLoopEnd); }
	// Retrieve the sustain loop points
	std::pair<SmpLength, SmpLength> GetSustainLoop() const noexcept { return std::make_pair(nSustainStart, nSustainEnd); }
	// Update loop wrap-around buffer
	void PrecomputeLoops(CSoundFile &sndFile, bool updateChannels = true);

	// Propagate loop point changes to player
	bool UpdateLoopPointsInActiveChannels(CSoundFile &sndFile);

	constexpr bool HasLoop() const noexcept { return uFlags[CHN_LOOP] && nLoopEnd > nLoopStart; }
	constexpr bool HasSustainLoop() const noexcept { return uFlags[CHN_SUSTAINLOOP] && nSustainEnd > nSustainStart; }
	constexpr bool HasPingPongLoop() const noexcept { return uFlags.test_all(CHN_LOOP | CHN_PINGPONGLOOP) && nLoopEnd > nLoopStart; }
	constexpr bool HasPingPongSustainLoop() const noexcept { return uFlags.test_all(CHN_SUSTAINLOOP | CHN_PINGPONGSUSTAIN) && nSustainEnd > nSustainStart; }

	// Remove loop points if they're invalid.
	void SanitizeLoops();

	// Transpose <-> Frequency conversions
	static uint32 TransposeToFrequency(int transpose, int finetune = 0);
	void TransposeToFrequency();
	static std::pair<int8, int8> FrequencyToTranspose(uint32 freq);
	void FrequencyToTranspose();

	// Transpose the sample by amount specified in octaves (i.e. amount=1 transposes one octave up)
	void Transpose(double amount);

	// Check if the sample has any valid cue points
	bool HasAnyCuePoints() const;
	// Check if the sample's cue points are the default cue point set.
	bool HasCustomCuePoints() const;
	void SetDefaultCuePoints();
	// Set cue points so that they are suitable for regular offset command extension
	void Set16BitCuePoints();
	void RemoveAllCuePoints();

	void SetAdlib(bool enable, OPLPatch patch = OPLPatch{{}});
};

template <>
MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE const int8 *ModSample::sample<int8>() const noexcept
{
	MPT_ASSERT(GetElementarySampleSize() == sizeof(int8));
	return pData.pSample8;
}
template <>
MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE int8 *ModSample::sample<int8>() noexcept
{
	MPT_ASSERT(GetElementarySampleSize() == sizeof(int8));
	return pData.pSample8;
}
template <>
MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE const int16 *ModSample::sample<int16>() const noexcept
{
	MPT_ASSERT(GetElementarySampleSize() == sizeof(int16));
	return pData.pSample16;
}
template <>
MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE int16 *ModSample::sample<int16>() noexcept
{
	MPT_ASSERT(GetElementarySampleSize() == sizeof(int16));
	return pData.pSample16;
}

// Макросы, у которых есть смысл на другом чипе: only — какие оставить.
template<typename TPredicate>
std::shared_ptr<const FMMacroSet> FilterMacros(const std::shared_ptr<const FMMacroSet> &set, TPredicate &&only)
{
	if(!set)
		return {};
	auto result = std::make_shared<FMMacroSet>(*set);
	std::erase_if(result->macros, [&only](const FMMacro &macro) { return !only(macro.target); });
	if(result->macros.empty())
		return {};
	return result;
}

// Арпеджио и высота — для любого чипа.
inline std::shared_ptr<const FMMacroSet> PitchMacros(const std::shared_ptr<const FMMacroSet> &set)
{
	return FilterMacros(set, [](uint8 target) { return target == FMMacro::Arpeggio || target == FMMacro::Pitch; });
}

// Между YM2612, YM2151 и YM2414: без LFO, шума и фиксированной частоты — они у чипов разные.
inline std::shared_ptr<const FMMacroSet> PortableMacros(const std::shared_ptr<const FMMacroSet> &set)
{
	return FilterMacros(set, [](uint8 target)
	{
		if(target >= FMMacro::OperatorBase)
			return target % FMMacro::OperatorStep != FMMacro::DT2 && target % FMMacro::OperatorStep < FMMacro::SSG;
		return target == FMMacro::Volume || target == FMMacro::Arpeggio || target == FMMacro::Pitch || target == FMMacro::Algorithm || target == FMMacro::Feedback || target == FMMacro::Pan || target == FMMacro::KeyMask;
	});
}

OPENMPT_NAMESPACE_END
