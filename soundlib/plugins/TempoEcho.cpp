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

namespace
{
constexpr double MaxSeconds = 10.0;  // самая длинная задержка: 32 строки на медленном темпе упираются сюда
constexpr float MaxFeedback = 0.95f;
}


IMixPlugin *TempoEcho::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) TempoEcho(factory, sndFile, mixStruct);
}


TempoEcho::TempoEcho(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: IMixPlugin(factory, sndFile, mixStruct)
	, m_chunk(Default())
{
	m_mixBuffer.Initialize(2, 2);
}


TempoEcho::PluginChunk TempoEcho::Default()
{
	PluginChunk chunk;
	memcpy(chunk.id, "TEch", 4);
	chunk.param[kDelayLeft] = 5.0f / 63.0f;   // 3 строки
	chunk.param[kDelayRight] = 5.0f / 63.0f;
	chunk.param[kFeedback] = 0.4f;
	chunk.param[kPingPong] = 0.0f;
	chunk.param[kDamping] = 0.3f;
	chunk.param[kDry] = 1.0f;
	chunk.param[kWet] = 0.5f;
	return chunk;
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


void TempoEcho::Process(float *pOutL, float *pOutR, uint32 numFrames)
{
	if(!m_bufferSize)
		return;
	const float *src[2] = {m_mixBuffer.GetInputBuffer(0), m_mixBuffer.GetInputBuffer(1)};
	float *out[2] = {m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1)};

	const double rowLength = SamplesPerRow();
	float target[2];
	for(int c = 0; c < 2; c++)
		target[c] = static_cast<float>(std::clamp(Rows(m_chunk.param[kDelayLeft + c]) * rowLength, 1.0, static_cast<double>(m_bufferSize - 2)));
	const float feedback = m_chunk.param[kFeedback] * MaxFeedback;
	const float cross = m_chunk.param[kPingPong];
	// Затухание: однополюсный фильтр в обратной связи, 0 — без фильтра.
	const float damp = m_chunk.param[kDamping] * 0.9f;
	const float dry = m_chunk.param[kDry], wet = m_chunk.param[kWet];
	// Смена темпа: задержка подтягивается за ~20 мс, без щелчка.
	const float glide = 1.0f - std::exp(-1.0f / (0.02f * static_cast<float>(m_SndFile.GetSampleRate())));

	for(uint32 i = 0; i < numFrames; i++)
	{
		float delayed[2];
		for(int c = 0; c < 2; c++)
		{
			m_delay[c] += (target[c] - m_delay[c]) * glide;
			const float pos = static_cast<float>(m_writePos) - m_delay[c];
			float readPos = pos < 0 ? pos + static_cast<float>(m_bufferSize) : pos;
			const uint32 i0 = static_cast<uint32>(readPos) % m_bufferSize, i1 = (i0 + 1) % m_bufferSize;
			const float frac = readPos - std::floor(readPos);
			delayed[c] = m_delayLine[i0 * 2 + c] + (m_delayLine[i1 * 2 + c] - m_delayLine[i0 * 2 + c]) * frac;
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
			out[c][i] = in * dry + delayed[c] * wet;
		}
		if(++m_writePos == m_bufferSize)
			m_writePos = 0;
	}

	ProcessMixOps(pOutL, pOutR, out[0], out[1], numFrames);
}


void TempoEcho::SaveAllParameters()
{
	m_pMixStruct->defaultProgram = -1;
	try
	{
		m_pMixStruct->pluginData.resize(sizeof(m_chunk));
		memcpy(m_pMixStruct->pluginData.data(), &m_chunk, sizeof(m_chunk));
	} catch(mpt::out_of_memory e)
	{
		mpt::delete_out_of_memory(e);
		m_pMixStruct->pluginData.clear();
	}
}


void TempoEcho::RestoreAllParameters(int32 program)
{
	if(m_pMixStruct->pluginData.size() == sizeof(m_chunk) && !memcmp(m_pMixStruct->pluginData.data(), "TEch", 4))
		memcpy(&m_chunk, m_pMixStruct->pluginData.data(), sizeof(m_chunk));
	else
		IMixPlugin::RestoreAllParameters(program);
}


PlugParamValue TempoEcho::GetParameter(PlugParamIndex index)
{
	return index < kNumParameters ? m_chunk.param[index] : 0.0f;
}


void TempoEcho::SetParameter(PlugParamIndex index, PlugParamValue value, PlayState *, CHANNELINDEX)
{
	if(index < kNumParameters)
		m_chunk.param[index] = mpt::safe_clamp(value, 0.0f, 1.0f);
}


void TempoEcho::Resume()
{
	m_isResumed = true;
	PositionChanged();
}


void TempoEcho::PositionChanged()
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
	m_lowpass[0] = m_lowpass[1] = 0.0f;
	const double rowLength = SamplesPerRow();
	for(int c = 0; c < 2; c++)
		m_delay[c] = m_bufferSize ? static_cast<float>(std::clamp(Rows(m_chunk.param[kDelayLeft + c]) * rowLength, 1.0, static_cast<double>(m_bufferSize - 2))) : 0.0f;
}


#ifdef MODPLUG_TRACKER

CString TempoEcho::GetParamName(PlugParamIndex param)
{
	switch(param)
	{
	case kDelayLeft: return _T("Delay Left");
	case kDelayRight: return _T("Delay Right");
	case kFeedback: return _T("Feedback");
	case kPingPong: return _T("Ping-Pong");
	case kDamping: return _T("Damping");
	case kDry: return _T("Dry");
	case kWet: return _T("Wet");
	}
	return CString();
}


CString TempoEcho::GetParamLabel(PlugParamIndex param)
{
	if(param == kDelayLeft || param == kDelayRight)
		return _T("rows");
	if(param < kNumParameters)
		return _T("%");
	return CString();
}


CString TempoEcho::GetParamDisplay(PlugParamIndex param)
{
	CString s;
	if(param == kDelayLeft || param == kDelayRight)
	{
		const double rows = Rows(m_chunk.param[param]);
		if(rows == std::floor(rows))
			s.Format(_T("%d"), static_cast<int>(rows));
		else
			s.Format(_T("%d.5"), static_cast<int>(rows));
	} else if(param == kFeedback)
	{
		s.Format(_T("%d"), mpt::saturate_round<int>(m_chunk.param[param] * MaxFeedback * 100.0f));
	} else if(param < kNumParameters)
	{
		s.Format(_T("%d"), mpt::saturate_round<int>(m_chunk.param[param] * 100.0f));
	}
	return s;
}

#endif // MODPLUG_TRACKER


IMixPlugin::ChunkData TempoEcho::GetChunk(bool)
{
	return ChunkData(reinterpret_cast<const std::byte *>(&m_chunk), sizeof(m_chunk));
}


void TempoEcho::SetChunk(const ChunkData &chunk, bool)
{
	if(chunk.size() == sizeof(m_chunk) && !memcmp(chunk.data(), "TEch", 4))
		memcpy(&m_chunk, chunk.data(), chunk.size());
}

OPENMPT_NAMESPACE_END
