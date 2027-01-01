/*
 * BuiltinEffects.h
 * ----------------
 * Purpose: OpenFMT's built-in effects: equalizer, reverb, bitcrusher, compressor.
 * Notes  : Each one is a BuiltinEffect: it lists its parameters and processes audio.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "BuiltinEffect.h"
#include "ReverbCore.h"

#include <array>

OPENMPT_NAMESPACE_BEGIN

// Двухполюсный фильтр (формулы RBJ), состояние на два канала.
struct Biquad
{
	double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
	std::array<double, 2> z1{}, z2{};
	bool active = false;

	enum Type { LowCut, HighCut, LowShelf, HighShelf, Peak };
	void Set(Type type, double freq, double q, double gainDB, double rate);
	void Off() { active = false; }
	void Reset() { z1 = {}; z2 = {}; }
	// Усиление на частоте w (радианы на отсчёт).
	double Magnitude(double w) const;
	float Run(int c, float x)
	{
		const double y = b0 * x + z1[c];
		z1[c] = b1 * x - a1 * y + z2[c];
		z2[c] = b2 * x - a2 * y;
		return static_cast<float>(y);
	}
};


class Equalizer final : public BuiltinEffect
{
public:
	enum Parameters { kLowCut, kLowGain, kLowFreq, kMidGain, kMidFreq, kMidQ, kHighGain, kHighFreq, kHighCut, kOutput, kNumParameters };
	static constexpr uint32 PluginID = MagicLE("OFEQ");
	static IMixPlugin *Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
	Equalizer(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
#ifdef MODPLUG_TRACKER
	CString GetDefaultEffectName() override { return _T("Equalizer"); }
#endif
protected:
	void Update() override;
	void Reset() override;
	void ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames) override;
#ifdef MODPLUG_TRACKER
	CString Display(PlugParamIndex param) override;
public:
	std::vector<EditorGroup> EditorGroups() const override;
	void FillGraph(GraphData &graph) const override;
protected:
#endif
	std::array<Biquad, 5> m_bands;
	float m_output = 1.0f;
};


class RoomReverb final : public BuiltinEffect
{
public:
	// Первые семь — в том же порядке, что у прежнего эффекта: на них ссылаются макросы и графы.
	enum Parameters { kSize, kDamping, kWidth, kPreDelay, kLowCut, kDry, kWet, kSpace, kDecay, kLowDecay, kHighFreq, kDistance, kDiffusion, kModulation, kHighCut, kDucking, kNumParameters };
	static constexpr uint32 PluginID = MagicLE("OFRV");
	static IMixPlugin *Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
	RoomReverb(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);

	// Значения ручек 0..1 для этих настроек.
	static std::vector<float> Values(const ReverbCore::Settings &settings);
	// Энергия отклика обоих ушей на единичный импульс в одном канале при Wet = 0 дБ.
	static double UnitEnergy(double decay, double highDecay);

	int32 GetNumPrograms() const override;
	int32 GetCurrentProgram() override;
	void SetCurrentProgram(int32 program) override;
#ifdef MODPLUG_TRACKER
	CString GetDefaultEffectName() override { return _T("Room Reverb"); }
	CString GetCurrentProgramName() override { return GetProgramName(GetCurrentProgram()); }
	CString GetProgramName(int32 program) override;
#endif
protected:
	void Update() override;
	void Reset() override;
	void Upgrade(std::vector<float> &values, size_t stored) const override;
	void ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames) override;
#ifdef MODPLUG_TRACKER
	CString Display(PlugParamIndex param) override;
public:
	std::vector<EditorGroup> EditorGroups() const override;
	void FillGraph(GraphData &graph) const override;
	int ParamSteps(PlugParamIndex param) const override { return param == kSpace ? static_cast<int>(ReverbCore::Space::Count) - 1 : 0; }
	const std::vector<ParamChoice> *ParamChoices(PlugParamIndex param) const override;
	bool IsBipolar(PlugParamIndex param) const override { return param == kLowDecay; }
protected:
#endif
	ReverbCore::Settings Settings() const;
	bool IsPreset(int32 program) const;

	ReverbCore m_core;
	int32 m_program = 0;
};


class Bitcrusher final : public BuiltinEffect
{
public:
	enum Parameters { kDrive, kBits, kRate, kTone, kDry, kWet, kOutput, kNumParameters };
	static constexpr uint32 PluginID = MagicLE("OFBC");
	static IMixPlugin *Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
	Bitcrusher(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
#ifdef MODPLUG_TRACKER
	CString GetDefaultEffectName() override { return _T("Bitcrusher"); }
#endif
protected:
	void Update() override;
	void Reset() override;
	void ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames) override;
#ifdef MODPLUG_TRACKER
	CString Display(PlugParamIndex param) override;
public:
	std::vector<EditorGroup> EditorGroups() const override;
	void FillGraph(GraphData &graph) const override;
	bool HasControlGraph() const override { return true; }
	void FillControlGraph(GraphData &graph) const override;
	int ParamSteps(PlugParamIndex param) const override { return param == kBits ? 15 : 0; }
protected:
#endif
	int Bits() const;
	float m_drive = 1, m_levels = 0, m_step = 1, m_phase = 0, m_dry = 0, m_wet = 1, m_output = 1;
	std::array<float, 2> m_hold{};
	Biquad m_tone;
};


class BusCompressor final : public BuiltinEffect
{
public:
	enum Parameters { kThreshold, kRatio, kAttack, kRelease, kKnee, kMakeup, kMix, kNumParameters };
	static constexpr uint32 PluginID = MagicLE("OFCP");
	static IMixPlugin *Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
	BusCompressor(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
	bool HasSidechainInput() const override { return true; }
	bool ConfigureSidechain(bool) override { return true; }
	mixsample_t *GetSidechainBuffer() override { return m_sidechain.data(); }
#ifdef MODPLUG_TRACKER
	CString GetDefaultEffectName() override { return _T("Bus Compressor"); }
#endif
protected:
	void Update() override;
	void Reset() override { m_reduction = 0; }
	void ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames) override;
#ifdef MODPLUG_TRACKER
	CString Display(PlugParamIndex param) override;
public:
	std::vector<EditorGroup> EditorGroups() const override;
	void FillGraph(GraphData &graph) const override;
	bool HasMeter() const override { return true; }
	float Meter() const override { return m_reduction; }
protected:
#endif
	float m_threshold = 0, m_ratio = 1, m_knee = 0, m_attack = 0, m_release = 0, m_makeup = 1, m_mix = 1;
	std::array<mixsample_t, MIXBUFFERSIZE * 2> m_sidechain{};
	float m_reduction = 0;  // текущее ослабление, дБ (<= 0)
};

class Tremolo final : public BuiltinEffect
{
public:
	enum Parameters { kRate, kDepth, kWave, kStereo, kSync, kNumParameters };
	static constexpr uint32 PluginID = MagicLE("OFTR");
	static IMixPlugin *Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
	Tremolo(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
#ifdef MODPLUG_TRACKER
	CString GetDefaultEffectName() override { return _T("Tremolo"); }
	std::vector<EditorGroup> EditorGroups() const override;
	void FillGraph(GraphData &graph) const override;
	bool FollowsTempo() const override { return true; }
	const std::vector<ParamChoice> *ParamChoices(PlugParamIndex param) const override;
	int ParamSteps(PlugParamIndex param) const override;
#endif
protected:
	void Reset() override { m_phase = 0; }
	void ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames) override;
#ifdef MODPLUG_TRACKER
	CString Display(PlugParamIndex param) override;
#endif
private:
	double Frequency() const;
	float Level(double phase) const;
	double m_phase = 0;
};


class Saturation final : public BuiltinEffect
{
public:
	enum Parameters { kDrive, kShape, kTone, kMix, kOutput, kNumParameters };
	static constexpr uint32 PluginID = MagicLE("OFSA");
	static IMixPlugin *Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
	Saturation(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
#ifdef MODPLUG_TRACKER
	CString GetDefaultEffectName() override { return _T("Saturation"); }
	std::vector<EditorGroup> EditorGroups() const override;
	void FillGraph(GraphData &graph) const override;
#endif
protected:
	void Update() override;
	void Reset() override;
	void ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames) override;
#ifdef MODPLUG_TRACKER
	CString Display(PlugParamIndex param) override;
#endif
private:
	std::array<double, 2> m_previous{};
	Biquad m_tone;
	double m_drive = 1, m_shape = 0, m_mix = 1, m_output = 1;
};

OPENMPT_NAMESPACE_END
