/*
 * SNESEcho.cpp
 * ------------
 * Назначение: эхо звукового чипа SNES (S-DSP) встроенным плагином.
 */

#include "stdafx.h"

#include "SNESEcho.h"
#include "../Sndfile.h"

OPENMPT_NAMESPACE_BEGIN

namespace
{

constexpr double ChipRate = 32000.0;
constexpr char ChunkMagic[4] = {'S', 'D', 'S', 'P'};
constexpr size_t ChunkSize = 4 + 6 + 8;

// Интерполяция Эрмита по четырём точкам: между второй и третьей.
float Hermite(const std::array<float, 4> &p, float t)
{
	const float c1 = 0.5f * (p[2] - p[0]);
	const float c2 = p[0] - 2.5f * p[1] + 2.0f * p[2] - 0.5f * p[3];
	const float c3 = 0.5f * (p[3] - p[0]) + 1.5f * (p[1] - p[2]);
	return ((c3 * t + c2) * t + c1) * t + p[1];
}

void Shift(std::array<float, 4> &p, float next)
{
	p[0] = p[1];
	p[1] = p[2];
	p[2] = p[3];
	p[3] = next;
}

}  // namespace


std::vector<std::byte> SNESEcho::Settings::Pack() const
{
	std::vector<std::byte> data(ChunkSize);
	std::memcpy(data.data(), ChunkMagic, 4);
	const std::array<uint8, 6> head{{delay, static_cast<uint8>(feedback), static_cast<uint8>(volumeL), static_cast<uint8>(volumeR), static_cast<uint8>(masterL), static_cast<uint8>(masterR)}};
	std::memcpy(data.data() + 4, head.data(), 6);
	std::memcpy(data.data() + 10, fir.data(), 8);
	return data;
}


bool SNESEcho::Settings::Unpack(mpt::const_byte_span data)
{
	if(data.size() != ChunkSize || std::memcmp(data.data(), ChunkMagic, 4))
		return false;
	std::array<uint8, 6> head{};
	std::memcpy(head.data(), data.data() + 4, 6);
	delay = head[0] & 0x0F;
	feedback = static_cast<int8>(head[1]);
	volumeL = static_cast<int8>(head[2]);
	volumeR = static_cast<int8>(head[3]);
	masterL = static_cast<int8>(head[4]);
	masterR = static_cast<int8>(head[5]);
	std::memcpy(fir.data(), data.data() + 10, 8);
	return true;
}


IMixPlugin* SNESEcho::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) SNESEcho(factory, sndFile, mixStruct);
}


SNESEcho::SNESEcho(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: IMixPlugin(factory, sndFile, mixStruct)
{
	m_mixBuffer.Initialize(2, 2);
	Recalculate();
}


// Отсчёт чипа. Линия читается, проходит фильтр, и туда же пишется вход с
// отфильтрованным эхом.
void SNESEcho::EchoSample(const std::array<float, 2> &input, std::array<float, 2> &output)
{
	const uint32 length = static_cast<uint32>(m_line.size() / 2);
	for(size_t ch = 0; ch < 2; ch++)
	{
		auto &history = m_history[ch];
		history[m_historyPos] = m_line[m_linePos * 2 + ch];
		float sum = 0.0f;
		// Первый коэффициент — у самого старого отсчёта.
		for(uint32 i = 0; i < 8; i++)
			sum += history[(m_historyPos + 1 + i) & 7] * m_firGain[i];
		output[ch] = sum;
		// В чипе линия ограничена 16 битами: эхо не разгоняется.
		float stored = std::clamp(input[ch] + sum * m_feedbackGain, -4.0f, 4.0f);
		if(std::abs(stored) < 1e-20f)
			stored = 0.0f;
		m_line[m_linePos * 2 + ch] = stored;
	}
	m_historyPos = (m_historyPos + 1) & 7;
	if(++m_linePos >= length)
		m_linePos = 0;
}


void SNESEcho::Process(float *pOutL, float *pOutR, uint32 numFrames)
{
	if(!m_mixBuffer.Ok() || m_line.empty())
		return;
	const float *inL = m_mixBuffer.GetInputBuffer(0), *inR = m_mixBuffer.GetInputBuffer(1);
	float *outL = m_mixBuffer.GetOutputBuffer(0), *outR = m_mixBuffer.GetOutputBuffer(1);
	for(uint32 i = 0; i < numFrames; i++)
	{
		const float l = inL[i], r = inR[i];
		Shift(m_in[0], l);
		Shift(m_in[1], r);
		m_phase += m_step;
		while(m_phase >= 1.0)
		{
			m_phase -= 1.0;
			const float at = static_cast<float>(std::clamp(1.0 - m_phase / m_step, 0.0, 1.0));
			std::array<float, 2> output{};
			EchoSample({Hermite(m_in[0], at), Hermite(m_in[1], at)}, output);
			Shift(m_out[0], output[0]);
			Shift(m_out[1], output[1]);
		}
		const float t = static_cast<float>(m_phase);
		outL[i] = l + Hermite(m_out[0], t) * m_wetL;
		outR[i] = r + Hermite(m_out[1], t) * m_wetR;
	}

	ProcessMixOps(pOutL, pOutR, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), numFrames);
}


void SNESEcho::SaveAllParameters()
{
	m_pMixStruct->defaultProgram = -1;
	try
	{
		m_pMixStruct->pluginData = m_settings.Pack();
	} catch(mpt::out_of_memory e)
	{
		mpt::delete_out_of_memory(e);
		m_pMixStruct->pluginData.clear();
	}
}


void SNESEcho::RestoreAllParameters(int32 program)
{
	if(!m_settings.Unpack(mpt::as_span(m_pMixStruct->pluginData)))
		IMixPlugin::RestoreAllParameters(program);
	Recalculate();
	PositionChanged();
}


int8 *SNESEcho::SignedParameter(PlugParamIndex index)
{
	switch(index)
	{
	case kFeedback: return &m_settings.feedback;
	case kVolumeL: return &m_settings.volumeL;
	case kVolumeR: return &m_settings.volumeR;
	case kMasterL: return &m_settings.masterL;
	case kMasterR: return &m_settings.masterR;
	default:
		if(index >= kFilter0 && index < kNumParameters)
			return &m_settings.fir[index - kFilter0];
		return nullptr;
	}
}


PlugParamValue SNESEcho::GetParameter(PlugParamIndex index)
{
	if(index == kDelay)
		return m_settings.delay / 15.0f;
	if(const int8 *value = SignedParameter(index); value != nullptr)
		return (*value + 128) / 255.0f;
	return 0;
}


void SNESEcho::SetParameter(PlugParamIndex index, PlugParamValue value, PlayState *, CHANNELINDEX)
{
	value = mpt::safe_clamp(value, 0.0f, 1.0f);
	if(index == kDelay)
	{
		const uint8 delay = mpt::saturate_round<uint8>(value * 15.0f);
		if(delay != m_settings.delay)
		{
			m_settings.delay = delay;
			PositionChanged();
		}
	} else if(int8 *target = SignedParameter(index); target != nullptr)
	{
		*target = static_cast<int8>(mpt::saturate_round<int>(value * 255.0f) - 128);
	}
	Recalculate();
}


void SNESEcho::Resume()
{
	m_isResumed = true;
	Recalculate();
	PositionChanged();
}


void SNESEcho::PositionChanged()
{
	// Блок задержки — 2 КБ, 512 отсчётов; нулевая задержка — один отсчёт.
	const size_t length = std::max<size_t>(1, m_settings.delay * 512u);
	try
	{
		m_line.assign(length * 2, 0.0f);
	} catch(mpt::out_of_memory e)
	{
		mpt::delete_out_of_memory(e);
		m_line.clear();
	}
	m_linePos = m_historyPos = 0;
	m_history = {};
	m_in = {};
	m_out = {};
	m_phase = 0.0;
}


void SNESEcho::Recalculate()
{
	m_step = ChipRate / std::max<uint32>(m_SndFile.GetSampleRate(), 1000u);
	const auto wet = [](int8 volume, int8 master) { return master ? static_cast<float>(volume) / std::abs(static_cast<float>(master)) : 0.0f; };
	m_wetL = wet(m_settings.volumeL, m_settings.masterL);
	m_wetR = wet(m_settings.volumeR, m_settings.masterR);
	m_feedbackGain = m_settings.feedback / 128.0f;
	for(size_t i = 0; i < 8; i++)
		m_firGain[i] = m_settings.fir[i] / 128.0f;
}


IMixPlugin::ChunkData SNESEcho::GetChunk(bool)
{
	m_packed = m_settings.Pack();
	return ChunkData(mpt::as_span(m_packed));
}


void SNESEcho::SetChunk(const ChunkData &chunk, bool)
{
	if(m_settings.Unpack(chunk))
	{
		Recalculate();
		PositionChanged();
	}
}


#ifdef MODPLUG_TRACKER

CString SNESEcho::GetParamName(PlugParamIndex param)
{
	switch(param)
	{
	case kDelay: return _T("Delay");
	case kFeedback: return _T("Feedback");
	case kVolumeL: return _T("Echo Volume L");
	case kVolumeR: return _T("Echo Volume R");
	case kMasterL: return _T("Dry Level L");
	case kMasterR: return _T("Dry Level R");
	}
	CString s;
	s.Format(_T("Filter %d"), static_cast<int>(param - kFilter0));
	return s;
}


CString SNESEcho::GetParamLabel(PlugParamIndex param)
{
	return param == kDelay ? _T("ms") : _T("");
}


CString SNESEcho::GetParamDisplay(PlugParamIndex param)
{
	CString s;
	if(param == kDelay)
		s.Format(_T("%d"), m_settings.delay * 16);
	else if(const int8 *value = SignedParameter(param); value != nullptr)
		s.Format(_T("%d"), static_cast<int>(*value));
	return s;
}

#endif  // MODPLUG_TRACKER

OPENMPT_NAMESPACE_END
