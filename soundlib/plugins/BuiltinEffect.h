/*
 * BuiltinEffect.h
 * ---------------
 * Purpose: Common base of OpenFMT's built-in effects: parameters, file chunk, plugin plumbing.
 * Notes  : An effect only describes its parameters and processes audio. The file chunk is the
 *          four-byte id followed by the normalized parameter values as floats.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "PlugInterface.h"
#include "openmpt/fileformat_base/magic.hpp"

#include <vector>

OPENMPT_NAMESPACE_BEGIN

class BuiltinEffect : public IMixPlugin
{
public:
	static constexpr uint32 PluginMagic = MagicLE("OFMT");

	struct ParamInfo
	{
		const char *name;
		const char *label;
		float defaultValue;  // 0..1
	};

	// Шкалы параметров: значение 0..1 в величину и обратно.
	static double Linear(float v, double from, double to) { return from + (to - from) * std::clamp(v, 0.0f, 1.0f); }
	static double Exponential(float v, double from, double to) { return from * std::pow(to / from, std::clamp(static_cast<double>(v), 0.0, 1.0)); }
	static double DecibelsToGain(double db) { return std::pow(10.0, db / 20.0); }

protected:
	BuiltinEffect(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct, const char (&id)[5], const ParamInfo *params, size_t numParams);

	// Пересчитать коэффициенты после смены параметра или частоты.
	virtual void Update() { }
	// Очистить внутреннее состояние (линии задержки, фильтры).
	virtual void Reset() { }
	virtual void ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames) = 0;
#ifdef MODPLUG_TRACKER
	// Текст значения; по умолчанию — проценты.
	virtual CString Display(PlugParamIndex param);
#endif

	float Param(PlugParamIndex index) const { return m_param[index]; }
	uint32 SampleRate() const { return m_sampleRate; }

public:
	int32 GetUID() const override { return static_cast<int32>(m_uid); }
	int32 GetVersion() const override { return 1; }
	void Idle() override { }
	uint32 GetLatency() const override { return 0; }

	void Process(float *pOutL, float *pOutR, uint32 numFrames) override;
	float RenderSilence(uint32) override { return 0.0f; }

	int32 GetNumPrograms() const override { return 0; }
	int32 GetCurrentProgram() override { return 0; }
	void SetCurrentProgram(int32) override { }

	PlugParamIndex GetNumParameters() const override { return static_cast<PlugParamIndex>(m_param.size()); }
	PlugParamValue GetParameter(PlugParamIndex index) override;
	void SetParameter(PlugParamIndex index, PlugParamValue value, PlayState * = nullptr, CHANNELINDEX = CHANNELINDEX_INVALID) override;

	void SaveAllParameters() override;
	void RestoreAllParameters(int32 program) override;

	void Resume() override;
	void Suspend() override { m_isResumed = false; }
	void PositionChanged() override { Reset(); }

	bool IsInstrument() const override { return false; }
	bool CanRecieveMidiEvents() override { return false; }
	bool ShouldProcessSilence() override { return true; }

#ifdef MODPLUG_TRACKER
	CString GetParamName(PlugParamIndex param) override;
	CString GetParamLabel(PlugParamIndex param) override;
	CString GetParamDisplay(PlugParamIndex param) override;

	CString GetCurrentProgramName() override { return CString(); }
	void SetCurrentProgramName(const CString &) override { }
	CString GetProgramName(int32) override { return CString(); }

	bool HasEditor() const override { return true; }
	CAbstractVstEditor *OpenEditor() override;

	// Окно эффекта: ручки по группам и график над ними.
	struct EditorGroup
	{
		const char *name;
		std::vector<PlugParamIndex> params;
	};
	struct GraphData
	{
		enum Style { None, Lines, Stems };
		Style style = None;
		double xMin = 0, xMax = 1, yMin = -1, yMax = 1;
		bool xLog = false;
		const char *xUnit = "";
		const char *yUnit = "";
		std::vector<double> xGrid, yGrid;
		// Точки равномерно от xMin до xMax (по логарифму, если xLog).
		// Lines: вторая кривая бледнее. Stems: первая вверх от середины, вторая вниз.
		std::vector<float> curves[2];
		CString caption;
	};
	virtual std::vector<EditorGroup> EditorGroups() const;
	virtual void FillGraph(GraphData &) const { }
	// Число шагов у ступенчатого параметра (0 — плавный).
	virtual int ParamSteps(PlugParamIndex) const { return 0; }
	// Шкала справа от графика (ослабление компрессора), дБ <= 0.
	virtual bool HasMeter() const { return false; }
	virtual float Meter() const { return 0.0f; }
	float DefaultValue(PlugParamIndex param) const { return param < m_param.size() ? m_info[param].defaultValue : 0.0f; }
	// Ручка от середины: усиление в дБ с нулём посередине.
	bool IsBipolar(PlugParamIndex param) const;
#endif

	int GetNumInputChannels() const override { return 2; }
	int GetNumOutputChannels() const override { return 2; }

	bool ProgramsAreChunks() const override { return true; }
	ChunkData GetChunk(bool) override;
	void SetChunk(const ChunkData &chunk, bool) override;

private:
	bool ReadChunk(mpt::const_byte_span data);

	char m_id[4];
	uint32 m_uid;
	const ParamInfo *m_info;
	std::vector<float> m_param;
	std::vector<std::byte> m_chunk;
	uint32 m_sampleRate = 0;
};

OPENMPT_NAMESPACE_END
