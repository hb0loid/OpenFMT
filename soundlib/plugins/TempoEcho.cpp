/*
 * TempoEcho.cpp
 * -------------
 * Purpose: Stereo echo whose delay is set in pattern rows and follows the song tempo.
 * Notes  : (currently none)
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"

#include "TempoEcho.h"
#include "../Sndfile.h"

OPENMPT_NAMESPACE_BEGIN

IMixPlugin *TempoEcho::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) TempoEcho(factory, sndFile, mixStruct);
}


namespace
{
constexpr double MaxSeconds = 10.0;  // самая длинная задержка: 32 строки на медленном темпе упираются сюда
constexpr float MaxFeedback = 0.95f;

float DetuneCents(float value) { return (value - 0.5f) * 100.0f; }

// Порядок и значения по умолчанию те же, что в первой версии (файлы с ней читаются как есть).
const BuiltinEffect::ParamInfo TempoEchoParams[] =
{
	{"Delay Left", "rows", 5.0f / 63.0f},   // 3 строки
	{"Delay Right", "rows", 5.0f / 63.0f},
	{"Feedback", "%", 0.4f},
	{"Ping-Pong", "%", 0.0f},
	{"Damping", "%", 0.3f},
	{"Dry", "%", 1.0f},
	{"Wet", "%", 0.5f},
	{"Detune", "cent", 0.5f},
};
static_assert(std::size(TempoEchoParams) == TempoEcho::kNumParameters);
}


TempoEcho::TempoEcho(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: BuiltinEffect(factory, sndFile, mixStruct, "TEch", TempoEchoParams, kNumParameters)
{
}


double TempoEcho::Rows(float value)
{
	return (mpt::saturate_round<int>(std::clamp(value, 0.0f, 1.0f) * 63.0f) + 1) * 0.5;
}


// Длина строки из текущего темпа: одинаково для всех режимов темпа.
double TempoEcho::SamplesPerRow() const
{
	const double rate = m_SndFile.GetSampleRate();
	double bpm = m_SndFile.GetCurrentBPM();
	if(!(bpm > 1.0) || !std::isfinite(bpm))
		bpm = 125.0;
	ROWINDEX rowsPerBeat = m_SndFile.m_PlayState.m_nCurrentRowsPerBeat;
	if(!rowsPerBeat)
		rowsPerBeat = m_SndFile.m_nDefaultRowsPerBeat ? m_SndFile.m_nDefaultRowsPerBeat : DEFAULT_ROWS_PER_BEAT;
	return rate * 60.0 / (bpm * rowsPerBeat);
}


float TempoEcho::TargetDelay(int channel) const
{
	return static_cast<float>(std::clamp(Rows(Param(kDelayLeft + channel)) * RowLength(), 1.0, static_cast<double>(m_bufferSize - 2)));
}


float TempoEcho::ReadDelay(int channel, float delay) const
{
	const float pos = static_cast<float>(m_writePos) - delay;
	const float readPos = pos < 0 ? pos + static_cast<float>(m_bufferSize) : pos;
	const uint32 i0 = static_cast<uint32>(readPos) % m_bufferSize, i1 = (i0 + 1) % m_bufferSize;
	const float frac = readPos - std::floor(readPos);
	return m_delayLine[i0 * 2 + channel] + (m_delayLine[i1 * 2 + channel] - m_delayLine[i0 * 2 + channel]) * frac;
}


double TempoEcho::RowLength() const
{
	if(!m_rowCount)
		return SamplesPerRow();
	double sum = 0.0, lo = m_rowHistory[0], hi = m_rowHistory[0];
	for(uint32 i = 0; i < m_rowCount; i++)
	{
		sum += m_rowHistory[i];
		lo = std::min(lo, m_rowHistory[i]);
		hi = std::max(hi, m_rowHistory[i]);
	}
	return lo == hi ? lo : sum / m_rowCount;
}


void TempoEcho::Reset()
{
	m_bufferSize = static_cast<uint32>(m_SndFile.GetSampleRate() * MaxSeconds) + 2;
	try
	{
		m_delayLine.assign(m_bufferSize * 2, 0.0f);
	} catch(mpt::out_of_memory e)
	{
		mpt::delete_out_of_memory(e);
		m_bufferSize = 0;
	}
	m_writePos = 0;
	m_pitchPhase = 0.5f;
	m_pitchMix = Param(kDetune) == 0.5f ? 0.0f : 1.0f;
	m_lowpass[0] = m_lowpass[1] = 0.0f;
	m_rowCount = m_rowPos = 0;
	m_lastRow = ROWINDEX_INVALID;
	m_lastOrder = ORDERINDEX_INVALID;
	for(int c = 0; c < 2; c++)
		m_delay[c] = m_bufferSize ? TargetDelay(c) : 0.0f;
}


void TempoEcho::ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames)
{
	if(m_bufferSize < 4)
	{
		std::copy(inL, inL + numFrames, outL);
		std::copy(inR, inR + numFrames, outR);
		return;
	}
	// Новая строка: её длина идёт в среднее.
	const auto &playState = m_SndFile.m_PlayState;
	if(playState.m_nRow != m_lastRow || playState.m_nCurrentOrder != m_lastOrder)
	{
		m_lastRow = playState.m_nRow;
		m_lastOrder = playState.m_nCurrentOrder;
		m_rowHistory[m_rowPos] = SamplesPerRow();
		m_rowPos = (m_rowPos + 1) % static_cast<uint32>(m_rowHistory.size());
		m_rowCount = std::min(m_rowCount + 1, static_cast<uint32>(m_rowHistory.size()));
	}
	const float *src[2] = {inL, inR};
	float *out[2] = {outL, outR};
	const float target[2] = {TargetDelay(0), TargetDelay(1)};
	const float feedback = Param(kFeedback) * MaxFeedback;
	const float cross = Param(kPingPong);
	// Затухание: однополюсный фильтр в обратной связи, 0 — без фильтра.
	const float damp = Param(kDamping) * 0.9f;
	const float dry = Param(kDry), wet = Param(kWet);
	// Смена темпа: задержка подтягивается за ~20 мс, без щелчка.
	const float glide = 1.0f - std::exp(-1.0f / (0.02f * static_cast<float>(m_SndFile.GetSampleRate())));

	// Two overlapping delay taps shift the wet signal. Feedback keeps the original grid.
	const float cents = DetuneCents(Param(kDetune));
	const float pitchWindow = std::max(2.0f, std::min({0.045f * m_SndFile.GetSampleRate(), target[0], target[1]}));
	const float phaseStep = (1.0f - std::exp2(cents / 1200.0f)) / pitchWindow;
	const float pitchTarget = cents != 0.0f ? 1.0f : 0.0f;
	const bool shifting = pitchTarget > 0.0f || m_pitchMix > 0.0f;
	for(uint32 i = 0; i < numFrames; i++)
	{
		if(shifting)
			m_pitchMix += (pitchTarget - m_pitchMix) * glide;
		if(pitchTarget == 0.0f && m_pitchMix < 1e-5f)
		{
			m_pitchMix = 0.0f;
			m_pitchPhase = 0.5f;
		}
		const float secondPhase = m_pitchPhase < 0.5f ? m_pitchPhase + 0.5f : m_pitchPhase - 0.5f;
		const float triangle = 1.0f - 2.0f * std::abs(m_pitchPhase - 0.5f);
		const float weight = triangle * triangle * (3.0f - 2.0f * triangle);
		float delayed[2], wetSignal[2];
		for(int c = 0; c < 2; c++)
		{
			m_delay[c] += (target[c] - m_delay[c]) * glide;
			wetSignal[c] = delayed[c] = ReadDelay(c, m_delay[c]);
			if(m_pitchMix > 0.0f)
			{
				const float halfWindow = pitchWindow * 0.5f;
				const float center = std::clamp(m_delay[c], 1.0f + halfWindow, static_cast<float>(m_bufferSize - 2) - halfWindow);
				const float a = ReadDelay(c, center + (m_pitchPhase - 0.5f) * pitchWindow);
				const float b = ReadDelay(c, center + (secondPhase - 0.5f) * pitchWindow);
				wetSignal[c] += (a * weight + b * (1.0f - weight) - delayed[c]) * m_pitchMix;
			}
		}
		for(int c = 0; c < 2; c++)
		{
			const float in = src[c][i];
			// Пинг-понг: повтор уходит в другой канал.
			const float back = delayed[c] * (1.0f - cross) + delayed[1 - c] * cross;
			m_lowpass[c] += (back - m_lowpass[c]) * (1.0f - damp);
			float w = in + m_lowpass[c] * feedback;
			if(std::abs(w) < 1e-24f)
				w = 0.0f;
			m_delayLine[m_writePos * 2 + c] = w;
			out[c][i] = in * dry + wetSignal[c] * wet;
		}
		m_pitchPhase += phaseStep;
		if(m_pitchPhase < 0.0f) m_pitchPhase += 1.0f;
		if(m_pitchPhase >= 1.0f) m_pitchPhase -= 1.0f;
		if(++m_writePos == m_bufferSize)
			m_writePos = 0;
	}
}


#ifdef MODPLUG_TRACKER

CString TempoEcho::Display(PlugParamIndex param)
{
	CString s;
	if(param == kDelayLeft || param == kDelayRight)
	{
		const double rows = Rows(Param(param));
		if(rows == std::floor(rows))
			s.Format(_T("%d"), static_cast<int>(rows));
		else
			s.Format(_T("%d.5"), static_cast<int>(rows));
		return s;
	}
	if(param == kDetune)
	{
		s.Format(_T("%+.1f"), DetuneCents(Param(param)));
		return s;
	}
	if(param == kFeedback)
	{
		s.Format(_T("%d"), mpt::saturate_round<int>(Param(param) * MaxFeedback * 100.0f));
		return s;
	}
	return BuiltinEffect::Display(param);
}



std::vector<BuiltinEffect::EditorGroup> TempoEcho::EditorGroups() const
{
	return {{"Delay", {kDelayLeft, kDelayRight}}, {"Repeats", {kFeedback, kPingPong, kDamping, kDetune}}, {"Mix", {kDry, kWet}}};
}


void TempoEcho::FillGraph(GraphData &graph) const
{
	// Повторы одного удара по сетке в полстроки: та же схема, что в обработке, без затухания.
	const int delay[2] = {static_cast<int>(Rows(Param(kDelayLeft)) * 2), static_cast<int>(Rows(Param(kDelayRight)) * 2)};
	int rows = 8;
	while(rows < 64 && rows < std::max(delay[0], delay[1]) * 3)
		rows *= 2;
	if(graph.lockedXMax > 0)
		rows = static_cast<int>(graph.lockedXMax);
	const int slots = rows * 2 + 1;
	const float feedback = Param(kFeedback) * MaxFeedback, cross = Param(kPingPong);
	std::vector<float> line[2];
	for(int c = 0; c < 2; c++)
	{
		line[c].assign(slots, 0.0f);
		graph.curves[c].assign(slots, 0.0f);
	}
	for(int k = 0; k < slots; k++)
	{
		float delayed[2];
		for(int c = 0; c < 2; c++)
			delayed[c] = k >= delay[c] ? line[c][k - delay[c]] : 0.0f;
		for(int c = 0; c < 2; c++)
		{
			const float in = k == 0 ? 1.0f : 0.0f;
			line[c][k] = in + (delayed[c] * (1.0f - cross) + delayed[1 - c] * cross) * feedback;
			graph.curves[c][k] = in * Param(kDry) + delayed[c] * Param(kWet);
		}
	}
	graph.style = GraphData::Stems;
	graph.xMin = 0;
	graph.xMax = rows;
	graph.xUnit = "rows";
	graph.yMin = -1;
	graph.yMax = 1;
	const double markerLevel = std::max(0.24f, Param(kWet));
	using Axis = GraphAxisControl;
	graph.controls = {
		{Axis::Linear(kDelayLeft, (delay[0] - 1) / 63.0f, 0.5, 32), Axis::Fixed(markerLevel)},
		{Axis::Linear(kDelayRight, (delay[1] - 1) / 63.0f, 0.5, 32), Axis::Fixed(-markerLevel), NoParameter, true, "", GraphControl::Secondary},
	};
	for(int r = 4; r < rows; r += (rows <= 16 ? 4 : 8))
		graph.xGrid.push_back(r);
	graph.caption.Format(_T("1 row = %.0f ms"), RowLength() * 1000.0 / m_SndFile.GetSampleRate());
}

#endif // MODPLUG_TRACKER

OPENMPT_NAMESPACE_END
