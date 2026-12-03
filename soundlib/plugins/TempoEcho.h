/*
 * TempoEcho.h
 * -----------
 * Purpose: Stereo echo whose delay is set in pattern rows and follows the song tempo.
 * Notes  : The row length is taken from the current tempo and rows per beat, so the
 *          echo stays on the grid when the tempo changes.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "PlugInterface.h"
#include "openmpt/fileformat_base/magic.hpp"

OPENMPT_NAMESPACE_BEGIN

class TempoEcho final : public IMixPlugin
{
public:
	static constexpr uint32 PluginMagic = MagicLE("OFMT");
	static constexpr uint32 PluginID = MagicLE("TEch");

	enum Parameters
	{
		kDelayLeft = 0,
		kDelayRight,
		kFeedback,
		kPingPong,
		kDamping,
		kDry,
		kWet,
		kNumParameters
	};

	// Настройки в файле: подпись и значения параметров 0..1.
	struct PluginChunk
	{
		char id[4];
		float param[kNumParameters];
	};

protected:
	std::vector<float> m_delayLine;  // пары L/R
	uint32 m_bufferSize = 0;         // длина линии в кадрах
	uint32 m_writePos = 0;
	float m_delay[2] = {0, 0};       // текущая задержка в кадрах (плавно идёт к нужной)
	float m_lowpass[2] = {0, 0};     // состояние фильтра повторов
	PluginChunk m_chunk;

public:
	static IMixPlugin *Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
	TempoEcho(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);

	// Задержка в строках по значению параметра: 0.5..32 с шагом в полстроки.
	static double Rows(float value);

	void SaveAllParameters() override;
	void RestoreAllParameters(int32 program) override;
	int32 GetUID() const override { return static_cast<int32>(PluginID); }
	int32 GetVersion() const override { return 1; }
	void Idle() override { }
	uint32 GetLatency() const override { return 0; }

	void Process(float *pOutL, float *pOutR, uint32 numFrames) override;

	float RenderSilence(uint32) override { return 0.0f; }

	int32 GetNumPrograms() const override { return 0; }
	int32 GetCurrentProgram() override { return 0; }
	void SetCurrentProgram(int32) override { }

	PlugParamIndex GetNumParameters() const override { return kNumParameters; }
	PlugParamValue GetParameter(PlugParamIndex index) override;
	void SetParameter(PlugParamIndex index, PlugParamValue value, PlayState * = nullptr, CHANNELINDEX = CHANNELINDEX_INVALID) override;

	void Resume() override;
	void Suspend() override { m_isResumed = false; }
	void PositionChanged() override;

	bool IsInstrument() const override { return false; }
	bool CanRecieveMidiEvents() override { return false; }
	bool ShouldProcessSilence() override { return true; }

#ifdef MODPLUG_TRACKER
	CString GetDefaultEffectName() override { return _T("Tempo Echo"); }

	CString GetParamName(PlugParamIndex param) override;
	CString GetParamLabel(PlugParamIndex param) override;
	CString GetParamDisplay(PlugParamIndex param) override;

	CString GetCurrentProgramName() override { return CString(); }
	void SetCurrentProgramName(const CString &) override { }
	CString GetProgramName(int32) override { return CString(); }

	bool HasEditor() const override { return false; }
#endif

	int GetNumInputChannels() const override { return 2; }
	int GetNumOutputChannels() const override { return 2; }

	bool ProgramsAreChunks() const override { return true; }
	ChunkData GetChunk(bool) override;
	void SetChunk(const ChunkData &chunk, bool) override;

protected:
	static PluginChunk Default();
	double SamplesPerRow() const;
};

OPENMPT_NAMESPACE_END
