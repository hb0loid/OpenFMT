/*
 * SNESEcho.h
 * ----------
 * Назначение: эхо звукового чипа SNES (S-DSP) встроенным плагином.
 *
 * Линия задержки и фильтр на восемь отводов в обратной связи, как в чипе, на
 * его частоте 32 кГц. Вход — голоса с включённым эхом; сухой звук проходит
 * без изменений, к нему добавляется эхо.
 */

#pragma once

#include "PlugInterface.h"
#include "openmpt/fileformat_base/magic.hpp"

OPENMPT_NAMESPACE_BEGIN

class SNESEcho final : public IMixPlugin
{
public:
	static constexpr uint32 PluginMagic = MagicLE("SNES");
	static constexpr uint32 PluginID = MagicLE("Echo");

	enum Parameters
	{
		kDelay = 0,  // EDL, 16 мс
		kFeedback,   // EFB
		kVolumeL,    // EVOL
		kVolumeR,
		kMasterL,    // MVOL: уровень сухого звука, относительно него считается эхо
		kMasterR,
		kFilter0,
		kNumParameters = kFilter0 + 8
	};

	// Настройки: регистры чипа как есть.
	struct Settings
	{
		uint8 delay = 5;
		int8 feedback = 40, volumeL = 40, volumeR = 40, masterL = 127, masterR = 127;
		std::array<int8, 8> fir{{127, 0, 0, 0, 0, 0, 0, 0}};

		std::vector<std::byte> Pack() const;
		bool Unpack(mpt::const_byte_span data);
	};

protected:
	Settings m_settings;
	std::vector<float> m_line;                         // левый и правый подряд
	uint32 m_linePos = 0;
	std::array<std::array<float, 8>, 2> m_history{};   // последние восемь отсчётов линии
	uint32 m_historyPos = 0;
	std::array<std::array<float, 4>, 2> m_in{}, m_out{};
	double m_phase = 0.0, m_step = 1.0;
	float m_wetL = 0.0f, m_wetR = 0.0f, m_feedbackGain = 0.0f;
	std::array<float, 8> m_firGain{};
	std::vector<std::byte> m_packed;

public:
	static IMixPlugin* Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
	SNESEcho(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);

	void SaveAllParameters() override;
	void RestoreAllParameters(int32 program) override;
	int32 GetUID() const override { return static_cast<int32>(PluginID); }
	int32 GetVersion() const override { return 0; }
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
	CString GetDefaultEffectName() override { return _T("SNES Echo"); }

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
	int8 *SignedParameter(PlugParamIndex index);
	void Recalculate();
	void EchoSample(const std::array<float, 2> &input, std::array<float, 2> &output);
};

OPENMPT_NAMESPACE_END
