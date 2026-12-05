/*
 * Gargle.cpp
 * ----------
 * Purpose: Implementation of the DMO Gargle DSP (for non-Windows platforms)
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"

#include "Gargle.h"
#include "DMOUtils.h"
#include "mpt/base/numbers.hpp"
#include "../../Sndfile.h"

OPENMPT_NAMESPACE_BEGIN



namespace DMO
{

IMixPlugin* Gargle::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) Gargle(factory, sndFile, mixStruct);
}


Gargle::Gargle(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: IMixPlugin(factory, sndFile, mixStruct)
{
	m_param[kGargleRate] = 5.0f / 999;
	m_param[kGargleWaveShape] = 0.0f;
	m_param[kGargleDepth] = 0.65f;
	m_param[kGargleStereo] = 0.0f;
	m_param[kGargleDuty] = 0.5f;
	m_param[kGargleSmooth] = 0.25f;
	m_param[kGargleEngine] = 0.0f;

	m_mixBuffer.Initialize(2, 2);
}


void Gargle::Process(float *pOutL, float *pOutR, uint32 numFrames)
{
	if(!m_mixBuffer.Ok())
		return;

	const float *inL = m_mixBuffer.GetInputBuffer(0), *inR = m_mixBuffer.GetInputBuffer(1);
	float *outL = m_mixBuffer.GetOutputBuffer(0), *outR = m_mixBuffer.GetOutputBuffer(1);
	if(!UsesLegacyEngine())
	{
		const double step = static_cast<double>(RateInHertz()) / std::max(m_SndFile.GetSampleRate(), uint32{1});
		const double offset = 0.5 * m_param[kGargleStereo];
		for(uint32 i = 0; i < numFrames; i++)
		{
			outL[i] = inL[i] * ModulationLevel(m_phase);
			outR[i] = inR[i] * ModulationLevel(m_phase + offset);
			m_phase += step;
			m_phase -= std::floor(m_phase);
		}
		ProcessMixOps(pOutL, pOutR, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), numFrames);
		return;
	}
	const bool triangle = m_param[kGargleWaveShape] < 1.0f;

	for(uint32 frame = numFrames; frame != 0;)
	{
		if(m_counter < m_periodHalf)
		{
			// First half of gargle period
			const uint32 remain = std::min(frame, m_periodHalf - m_counter);
			if(triangle)
			{
				const uint32 stop = m_counter + remain;
				const float factor = 1.0f / static_cast<float>(m_periodHalf);
				for(uint32 i = m_counter; i < stop; i++)
				{
					*outL++ = *inL++ * static_cast<float>(i) * factor;
					*outR++ = *inR++ * static_cast<float>(i) * factor;
				}
			} else
			{
				for(uint32 i = 0; i < remain; i++)
				{
					*outL++ = *inL++;
					*outR++ = *inR++;
				}
			}
			frame -= remain;
			m_counter += remain;
		} else
		{
			// Second half of gargle period
			const uint32 remain = std::min(frame, m_period - m_counter);
			if(triangle)
			{
				const uint32 stop = m_period - m_counter - remain;
				const float factor = 1.0f / static_cast<float>(m_periodHalf);
				for(uint32 i = m_period - m_counter; i > stop; i--)
				{
					*outL++ = *inL++ * static_cast<float>(i) * factor;
					*outR++ = *inR++ * static_cast<float>(i) * factor;
				}
			} else
			{
				for(uint32 i = 0; i < remain; i++)
				{
					*outL++ = 0;
					*outR++ = 0;
				}
				inL += remain;
				inR += remain;

			}
			frame -= remain;
			m_counter += remain;
			if(m_counter >= m_period) m_counter = 0;
		}
	}

	ProcessMixOps(pOutL, pOutR, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), numFrames);
}


float Gargle::ModulationLevel(double phase) const
{
	phase -= std::floor(phase);
	double wave;
	const float shape = m_param[kGargleWaveShape];
	if(shape < 0.25f)
	{
		wave = 1.0 - std::abs(2.0 * phase - 1.0);
	} else if(shape < 0.75f)
	{
		wave = 0.5 - 0.5 * std::cos(phase * 2 * mpt::numbers::pi);
	} else
	{
		const double duty = 0.1 + 0.8 * m_param[kGargleDuty];
		const double maxEdge = std::min(duty, 1.0 - duty);
		const double oneSample = static_cast<double>(RateInHertz()) / std::max(m_SndFile.GetSampleRate(), uint32{1});
		const double edge = std::clamp(0.24 * m_param[kGargleSmooth], std::min(oneSample, maxEdge), maxEdge);
		const double distance = duty * 0.5 - std::abs(phase - 0.5);
		const double t = std::clamp(0.5 + distance / edge, 0.0, 1.0);
		wave = t * t * (3.0 - 2.0 * t);
	}
	return static_cast<float>(1.0 - m_param[kGargleDepth] * (1.0 - wave));
}


PlugParamValue Gargle::GetParameter(PlugParamIndex index)
{
	if(index < kGargleNumParameters)
	{
		return m_param[index];
	}
	return 0;
}


void Gargle::SetParameter(PlugParamIndex index, PlugParamValue value, PlayState *, CHANNELINDEX)
{
	if(index < kGargleNumParameters)
	{
		value = mpt::safe_clamp(value, 0.0f, 1.0f);
		if(index == kGargleWaveShape)
			value = mpt::round(value * 2.0f) * 0.5f;
		if(index == kGargleEngine)
		{
			value = mpt::round(value);
			if(value != m_param[index])
				PositionChanged();
		}
		m_param[index] = value;
		RecalculateGargleParams();
	}
}


void Gargle::RestoreAllParameters(int32)
{
	if(m_pMixStruct)
		DMO::RestoreParameters(*this, *m_pMixStruct, kGargleDepth);
}


void Gargle::Resume()
{
	RecalculateGargleParams();
	PositionChanged();
	m_isResumed = true;
}


#ifdef MODPLUG_TRACKER

CString Gargle::GetParamName(PlugParamIndex param)
{
	switch(param)
	{
	case kGargleRate: return _T("Rate");
	case kGargleWaveShape: return _T("Wave");
	case kGargleDepth: return _T("Depth");
	case kGargleStereo: return _T("Stereo Phase");
	case kGargleDuty: return _T("Pulse Width");
	case kGargleSmooth: return _T("Smoothing");
	case kGargleEngine: return _T("Engine");
	}
	return CString();
}


CString Gargle::GetParamLabel(PlugParamIndex param)
{
	switch(param)
	{
	case kGargleRate:
		return _T("Hz");
	case kGargleDepth:
	case kGargleDuty:
	case kGargleSmooth:
		return _T("%");
	case kGargleStereo:
		return _T("deg");
	}
	return CString();
}


CString Gargle::GetParamDisplay(PlugParamIndex param)
{
	CString s;
	switch(param)
	{
	case kGargleRate:
		s.Format(_T("%u"), RateInHertz());
		break;
	case kGargleWaveShape:
		if(UsesLegacyEngine())
			return m_param[param] < 1.0f ? _T("Triangle") : _T("Square");
		return m_param[param] < 0.25f ? _T("Triangle") : (m_param[param] < 0.75f ? _T("Sine") : _T("Pulse"));
	case kGargleDepth:
	case kGargleSmooth:
		s.Format(_T("%.0f"), 100.0 * m_param[param]);
		break;
	case kGargleDuty:
		s.Format(_T("%.0f"), 10.0 + 80.0 * m_param[param]);
		break;
	case kGargleStereo:
		s.Format(_T("%.0f"), 180.0 * m_param[param]);
		break;
	case kGargleEngine:
		return UsesLegacyEngine() ? _T("Legacy") : _T("Soft");
	}
	return s;
}

#endif // MODPLUG_TRACKER


uint32 Gargle::RateInHertz() const
{
	return static_cast<uint32>(mpt::round(std::clamp(m_param[kGargleRate], 0.0f, 1.0f) * 999.0f)) + 1;
}


void Gargle::RecalculateGargleParams()
{
	m_period = m_SndFile.GetSampleRate() / RateInHertz();
	if(m_period < 2) m_period = 2;
	m_periodHalf = m_period / 2;
	LimitMax(m_counter, m_period);
}

} // namespace DMO


OPENMPT_NAMESPACE_END
