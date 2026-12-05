/*
 * Distortion.cpp
 * --------------
 * Purpose: Implementation of the DMO Distortion DSP (for non-Windows platforms)
 * Notes  : The original plugin's integer and floating point code paths only
 *          behave identically when feeding floating point numbers in range
 *          [-32768, +32768] rather than the usual [-1, +1] into the plugin.
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"

#include "Distortion.h"
#include "../../Sndfile.h"
#include "DMOUtils.h"
#include "mpt/base/numbers.hpp"

OPENMPT_NAMESPACE_BEGIN


namespace DMO
{

IMixPlugin* Distortion::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) Distortion(factory, sndFile, mixStruct);
}


Distortion::Distortion(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: IMixPlugin(factory, sndFile, mixStruct)
{
	m_param[kDistGain] = 0.7f;
	m_param[kDistEdge] = 0.15f;
	m_param[kDistPreLowpassCutoff] = 1.0f;
	m_param[kDistPostEQCenterFrequency] = 0.291f;
	m_param[kDistPostEQBandwidth] = 0.291f;
	m_param[kDistTone] = 0.5f;
	m_param[kDistMix] = 1.0f;
	m_param[kDistEngine] = 0.0f;
	m_param[kDistBrightness] = 0.5f + 2.0f / 18.0f;

	m_mixBuffer.Initialize(2, 2);
}


void Distortion::Process(float *pOutL, float *pOutR, uint32 numFrames)
{
	if(!m_mixBuffer.Ok())
		return;

	if(m_rate != m_SndFile.GetSampleRate())
		RecalculateDistortionParams();

	const float *in[2] = { m_mixBuffer.GetInputBuffer(0), m_mixBuffer.GetInputBuffer(1) };
	float *out[2] = { m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1) };

	if(m_param[kDistEngine] < 0.5f)
	{
		ProcessWide(in, out, numFrames);
		ProcessMixOps(pOutL, pOutR, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), numFrames);
		return;
	}

	for(uint32 i = numFrames; i != 0; i--)
	{
		for(uint8 channel = 0; channel < 2; channel++)
		{
			float x = *(in[channel])++;

			// Pre EQ
			float z = x * m_preEQa0 + m_preEQz1[channel] * m_preEQb1;
			m_preEQz1[channel] = z;

			z *= 1073741824.0f;	// 32768^2

			// The actual distortion
			z = logGain(z, m_edge, m_shift);

			// Post EQ / Gain
			z = (z * m_postEQa0) - m_postEQz1[channel] * m_postEQb1 - m_postEQz2[channel] * m_postEQb0;
			m_postEQz1[channel] = z * m_postEQb0 + m_postEQz2[channel];
			m_postEQz2[channel] = z;

			z *= (1.0f / 1073741824.0f);	// 32768^2
			*(out[channel])++ = z;
		}
	}

	ProcessMixOps(pOutL, pOutR, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), numFrames);
}


void Distortion::ProcessWide(const float *const (&in)[2], float *const (&out)[2], uint32 numFrames)
{
	// Integrate the soft clip over each sample interval to reduce aliasing.
	const auto primitive = [](double x)
	{
		const double square = x * x;
		return square < 1.0 ? square * (0.75 - 0.125 * square) : std::abs(x) - 0.375;
	};
	for(int channel = 0; channel < 2; channel++)
	{
		double previous = m_previous[channel] * m_drive;
		double prevIntegral = primitive(previous);
		for(uint32 i = 0; i < numFrames; i++)
		{
			const float dry = in[channel][i];
			const double filtered = m_widePreFilter.active ? m_widePreFilter.Run(channel, dry) : dry;
			const double x = filtered * m_drive, integral = primitive(x), delta = x - previous;
			const double mid = std::clamp((x + previous) * 0.5, -1.0, 1.0);
			const double clipped = std::abs(delta) > 1e-6 ? (integral - prevIntegral) / delta : mid * (1.5 - 0.5 * mid * mid);
			const float shaped = static_cast<float>(clipped * m_wetLevel);
			float wet = m_wideToneFilter.active ? m_wideToneFilter.Run(channel, shaped) : shaped;
			if(m_brightnessFilter.active)
				wet = m_brightnessFilter.Run(channel, wet);
			out[channel][i] = static_cast<float>(std::lerp(static_cast<double>(dry), static_cast<double>(wet), static_cast<double>(m_param[kDistMix])) * m_wideOutput);
			previous = x;
			prevIntegral = integral;
			m_previous[channel] = filtered;
		}
	}
}


PlugParamValue Distortion::GetParameter(PlugParamIndex index)
{
	if(index < kDistNumParameters)
	{
		return m_param[index];
	}
	return 0;
}


void Distortion::SetParameter(PlugParamIndex index, PlugParamValue value, PlayState *, CHANNELINDEX)
{
	if(index < kDistNumParameters)
	{
		value = mpt::safe_clamp(value, 0.0f, 1.0f);
		if(index == kDistEngine)
		{
			value = mpt::round(value);
			if(value != m_param[index])
				PositionChanged();
		}
		m_param[index] = value;
		RecalculateDistortionParams();
	}
}


void Distortion::RestoreAllParameters(int32)
{
	if(m_pMixStruct)
		DMO::RestoreParameters(*this, *m_pMixStruct, kDistTone);
}


void Distortion::Resume()
{
	m_isResumed = true;
	RecalculateDistortionParams();
	PositionChanged();
}


void Distortion::PositionChanged()
{
	// Reset filter state
	m_preEQz1[0] = m_preEQz1[1] = 0;
	m_postEQz1[0] = m_postEQz2[0] = 0;
	m_postEQz1[1] = m_postEQz2[1] = 0;
	m_previous = {};
	m_widePreFilter.Reset();
	m_wideToneFilter.Reset();
	m_brightnessFilter.Reset();
}


#ifdef MODPLUG_TRACKER

CString Distortion::GetParamName(PlugParamIndex param)
{
	switch(param)
	{
	case kDistGain: return _T("Gain");
	case kDistEdge: return _T("Edge");
	case kDistPreLowpassCutoff: return _T("PreLowpassCutoff");
	case kDistPostEQCenterFrequency: return _T("PostEQCenterFrequency");
	case kDistPostEQBandwidth: return _T("PostEQBandwidth");
	case kDistTone: return _T("EQ Gain");
	case kDistMix: return _T("Mix");
	case kDistEngine: return _T("Engine");
	case kDistBrightness: return _T("Brightness");
	}
	return CString();
}


CString Distortion::GetParamLabel(PlugParamIndex param)
{
	switch(param)
	{
	case kDistGain:
	case kDistTone:
	case kDistBrightness:
		return _T("dB");
	case kDistMix:
		return _T("%");
	case kDistPreLowpassCutoff:
	case kDistPostEQCenterFrequency:
	case kDistPostEQBandwidth:
		return _T("Hz");
	}
	return CString();
}


CString Distortion::GetParamDisplay(PlugParamIndex param)
{
	float value = m_param[param];
	switch(param)
	{
	case kDistEngine:
		return value < 0.5f ? _T("Wide") : _T("Legacy");
	case kDistGain:
		value = m_param[kDistEngine] < 0.5f ? -36.0f + 48.0f * value : GainInDecibel();
		break;
	case kDistEdge:
	case kDistMix:
		value *= 100.0f;
		break;
	case kDistTone:
		value = 24.0f * value - 12.0f;
		break;
	case kDistBrightness:
		value = static_cast<float>(BrightnessInDecibel());
		break;
	case kDistPreLowpassCutoff:
		if(m_param[kDistEngine] < 0.5f)
		{
			if(value >= 1.0f)
				return _T("off");
			value = static_cast<float>(std::min(WideCutoff(value), m_rate * 0.49));
		} else
		{
			value = FreqInHertz(value);
		}
		break;
	case kDistPostEQCenterFrequency:
	case kDistPostEQBandwidth:
		value = FreqInHertz(value);
		break;
	}
	CString s;
	s.Format(_T("%.2f"), value);
	return s;
}

#endif // MODPLUG_TRACKER


void Distortion::RecalculateDistortionParams()
{
	m_rate = std::max(m_SndFile.GetSampleRate(), uint32{1000});
	m_drive = std::pow(10.0, 36.0 * m_param[kDistEdge] / 20.0);
	m_wetLevel = std::pow(m_drive, -0.25) * (2.0 / 3.0);
	m_wideOutput = std::pow(10.0, (-36.0 + 48.0 * m_param[kDistGain]) / 20.0);
	const double center = FreqInHertz(m_param[kDistPostEQCenterFrequency]);
	const double bandwidth = FreqInHertz(m_param[kDistPostEQBandwidth]);
	const double tone = 24.0 * (m_param[kDistTone] - 0.5);
	const float cutoff = m_param[kDistPreLowpassCutoff];
	const bool preFilterActive = cutoff < 1.0f;
	if(preFilterActive != m_widePreFilter.active)
		m_widePreFilter.Reset();
	if(preFilterActive)
		m_widePreFilter.Set(Biquad::HighCut, WideCutoff(cutoff), 0.7071, 0, m_rate);
	else
		m_widePreFilter.Off();
	const double brightness = BrightnessInDecibel();
	const bool brightnessActive = std::abs(brightness) > 0.001;
	if(brightnessActive != m_brightnessFilter.active)
		m_brightnessFilter.Reset();
	if(brightnessActive)
		m_brightnessFilter.Set(Biquad::HighShelf, 4500, 0.7071, brightness, m_rate);
	else
		m_brightnessFilter.Off();
	if(std::abs(tone) > 0.001)
		m_wideToneFilter.Set(Biquad::Peak, center, std::clamp(center / bandwidth, 0.25, 8.0), tone, m_rate);
	else
		m_wideToneFilter.Off();

	// Pre-EQ
	m_preEQb1 = std::sqrt((2.0f * std::cos(2.0f * mpt::numbers::pi_v<float> * std::min(FreqInHertz(m_param[kDistPreLowpassCutoff]) / static_cast<float>(m_SndFile.GetSampleRate()), 0.5f)) + 3.0f) / 5.0f);
	m_preEQa0 = std::sqrt(1.0f - m_preEQb1 * m_preEQb1);

	// Distortion
	float edge = 2.0f + m_param[kDistEdge] * 29.0f;
	m_edge = static_cast<uint8>(edge);  // 2...31 shifted bits
	m_shift = static_cast<uint8>(mpt::bit_width(m_edge));

	static constexpr float LogNorm[32] =
	{
		1.00f, 1.00f, 1.50f, 1.00f, 1.75f, 1.40f, 1.17f, 1.00f,
		1.88f, 1.76f, 1.50f, 1.36f, 1.25f, 1.15f, 1.07f, 1.00f,
		1.94f, 1.82f, 1.72f, 1.63f, 1.55f, 1.48f, 1.41f, 1.35f,
		1.29f, 1.24f, 1.19f, 1.15f, 1.11f, 1.07f, 1.03f, 1.00f,
	};

	// Post-EQ
	const float gain = std::pow(10.0f, GainInDecibel() / 20.0f);
	const float postFreq = 2.0f * mpt::numbers::pi_v<float> * std::min(FreqInHertz(m_param[kDistPostEQCenterFrequency]) / static_cast<float>(m_SndFile.GetSampleRate()), 0.5f);
	const float postBw = 2.0f * mpt::numbers::pi_v<float> * std::min(FreqInHertz(m_param[kDistPostEQBandwidth]) / static_cast<float>(m_SndFile.GetSampleRate()), 0.5f);
	const float t = std::tan(5.0e-1f * postBw);
	m_postEQb1 = ((1.0f - t) / (1.0f + t));
	m_postEQb0 = -std::cos(postFreq);
	m_postEQa0 = gain * std::sqrt(1.0f - m_postEQb0 * m_postEQb0) * std::sqrt(1.0f - m_postEQb1 * m_postEQb1) * LogNorm[m_edge];
}

} // namespace DMO


OPENMPT_NAMESPACE_END
