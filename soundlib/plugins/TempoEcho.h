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

#include "BuiltinEffect.h"

#include <array>

OPENMPT_NAMESPACE_BEGIN

class TempoEcho final : public BuiltinEffect
{
public:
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
		kDetune,
		kNumParameters
	};

	static IMixPlugin *Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);
	TempoEcho(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct);

	// Задержка в строках по значению параметра: 0.5..32 с шагом в полстроки.
	static double Rows(float value);

#ifdef MODPLUG_TRACKER
	CString GetDefaultEffectName() override { return _T("Tempo Echo"); }
#endif

protected:
	void Reset() override;
	void ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames) override;
#ifdef MODPLUG_TRACKER
	CString Display(PlugParamIndex param) override;
public:
	std::vector<EditorGroup> EditorGroups() const override;
	void FillGraph(GraphData &graph) const override;
	bool FollowsTempo() const override { return true; }
	int ParamSteps(PlugParamIndex param) const override { return (param == kDelayLeft || param == kDelayRight) ? 63 : 0; }
protected:
#endif
	double SamplesPerRow() const;
	// Средняя длина строки за последние строки: свинг (скорость 5/3 через строку)
	// не дёргает задержку, а настоящая смена темпа подхватывается.
	double RowLength() const;
	float TargetDelay(int channel) const;
	float ReadDelay(int channel, float delay) const;

	std::vector<float> m_delayLine;  // пары L/R
	uint32 m_bufferSize = 0;         // длина линии в кадрах
	float m_pitchPhase = 0.5f, m_pitchMix = 0.0f;
	uint32 m_writePos = 0;
	float m_delay[2] = {0, 0};       // текущая задержка в кадрах (плавно идёт к нужной)
	float m_lowpass[2] = {0, 0};     // состояние фильтра повторов
	// 24 делится на 2, 3, 4, 6, 8 и 12: свинг с таким периодом даёт ровное среднее.
	std::array<double, 24> m_rowHistory{};
	uint32 m_rowCount = 0, m_rowPos = 0;
	ROWINDEX m_lastRow = ROWINDEX_INVALID;
	ORDERINDEX m_lastOrder = ORDERINDEX_INVALID;
};

OPENMPT_NAMESPACE_END
