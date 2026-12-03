/*
 * BuiltinEffects.cpp
 * ------------------
 * Purpose: OpenFMT's built-in effects: equalizer, reverb, bitcrusher, compressor.
 * Notes  : The reverb follows the public domain Freeverb design by Jezar at Dreampoint.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"

#include "BuiltinEffects.h"
#include "../Sndfile.h"

OPENMPT_NAMESPACE_BEGIN

namespace
{
constexpr double Pi = 3.14159265358979323846;

#ifdef MODPLUG_TRACKER
CString Format(const TCHAR *fmt, double value)
{
	CString s;
	s.Format(fmt, value);
	return s;
}

CString Hertz(double hz)
{
	return hz >= 1000.0 ? Format(_T("%.2f k"), hz / 1000.0) : Format(_T("%.0f"), hz);
}
#endif
}


void Biquad::Set(Type type, double freq, double q, double gainDB, double rate)
{
	freq = std::clamp(freq, 5.0, rate * 0.49);
	const double w = 2.0 * Pi * freq / rate, cw = std::cos(w), sw = std::sin(w);
	const double A = std::pow(10.0, gainDB / 40.0);
	const double alpha = sw / (2.0 * q);
	double nb0 = 1, nb1 = 0, nb2 = 0, na0 = 1, na1 = 0, na2 = 0;
	switch(type)
	{
	case LowCut:
		nb0 = (1 + cw) / 2; nb1 = -(1 + cw); nb2 = (1 + cw) / 2;
		na0 = 1 + alpha; na1 = -2 * cw; na2 = 1 - alpha;
		break;
	case HighCut:
		nb0 = (1 - cw) / 2; nb1 = 1 - cw; nb2 = (1 - cw) / 2;
		na0 = 1 + alpha; na1 = -2 * cw; na2 = 1 - alpha;
		break;
	case Peak:
		nb0 = 1 + alpha * A; nb1 = -2 * cw; nb2 = 1 - alpha * A;
		na0 = 1 + alpha / A; na1 = -2 * cw; na2 = 1 - alpha / A;
		break;
	case LowShelf:
	case HighShelf:
		{
			// Наклон полки S = 1: alpha = sin(w) / 2 * sqrt(2).
			const double k = 2 * std::sqrt(A) * sw / std::sqrt(2.0);
			if(type == LowShelf)
			{
				nb0 = A * ((A + 1) - (A - 1) * cw + k); nb1 = 2 * A * ((A - 1) - (A + 1) * cw); nb2 = A * ((A + 1) - (A - 1) * cw - k);
				na0 = (A + 1) + (A - 1) * cw + k; na1 = -2 * ((A - 1) + (A + 1) * cw); na2 = (A + 1) + (A - 1) * cw - k;
			} else
			{
				nb0 = A * ((A + 1) + (A - 1) * cw + k); nb1 = -2 * A * ((A - 1) + (A + 1) * cw); nb2 = A * ((A + 1) + (A - 1) * cw - k);
				na0 = (A + 1) - (A - 1) * cw + k; na1 = 2 * ((A - 1) - (A + 1) * cw); na2 = (A + 1) - (A - 1) * cw - k;
			}
		}
		break;
	}
	b0 = nb0 / na0; b1 = nb1 / na0; b2 = nb2 / na0; a1 = na1 / na0; a2 = na2 / na0;
	active = true;
}


//////////////////////////////////////////////////////////////////////////
// Equalizer

namespace
{
const BuiltinEffect::ParamInfo EqualizerParams[] =
{
	{"Low Cut", "Hz", 0.0f},         // 0 — выключен
	{"Low Gain", "dB", 0.5f},
	{"Low Freq", "Hz", 0.344f},      // 100 Гц
	{"Mid Gain", "dB", 0.5f},
	{"Mid Freq", "Hz", 0.5f},        // 1 кГц
	{"Mid Q", "", 0.367f},           // 1.0
	{"High Gain", "dB", 0.5f},
	{"High Freq", "Hz", 0.646f},     // 6 кГц
	{"High Cut", "Hz", 1.0f},        // 1 — выключен
	{"Output", "dB", 0.5f},
};
static_assert(std::size(EqualizerParams) == Equalizer::kNumParameters);

double EqLowCut(float v) { return BuiltinEffect::Exponential(v, 10.0, 1000.0); }
double EqLowFreq(float v) { return BuiltinEffect::Exponential(v, 30.0, 1000.0); }
double EqMidFreq(float v) { return BuiltinEffect::Exponential(v, 100.0, 10000.0); }
double EqMidQ(float v) { return BuiltinEffect::Exponential(v, 0.3, 8.0); }
double EqHighFreq(float v) { return BuiltinEffect::Exponential(v, 1000.0, 16000.0); }
double EqHighCut(float v) { return BuiltinEffect::Exponential(v, 1000.0, 22000.0); }
double EqGain(float v) { return BuiltinEffect::Linear(v, -15.0, 15.0); }
}


IMixPlugin *Equalizer::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) Equalizer(factory, sndFile, mixStruct);
}


Equalizer::Equalizer(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: BuiltinEffect(factory, sndFile, mixStruct, "OFEQ", EqualizerParams, kNumParameters)
{
	Update();
}


void Equalizer::Update()
{
	const double rate = SampleRate() ? SampleRate() : 48000;
	if(Param(kLowCut) > 0.0f)
		m_bands[0].Set(Biquad::LowCut, EqLowCut(Param(kLowCut)), 0.7071, 0, rate);
	else
		m_bands[0].Off();
	const double low = EqGain(Param(kLowGain)), mid = EqGain(Param(kMidGain)), high = EqGain(Param(kHighGain));
	if(std::abs(low) > 0.01) m_bands[1].Set(Biquad::LowShelf, EqLowFreq(Param(kLowFreq)), 0.7071, low, rate); else m_bands[1].Off();
	if(std::abs(mid) > 0.01) m_bands[2].Set(Biquad::Peak, EqMidFreq(Param(kMidFreq)), EqMidQ(Param(kMidQ)), mid, rate); else m_bands[2].Off();
	if(std::abs(high) > 0.01) m_bands[3].Set(Biquad::HighShelf, EqHighFreq(Param(kHighFreq)), 0.7071, high, rate); else m_bands[3].Off();
	if(Param(kHighCut) < 1.0f)
		m_bands[4].Set(Biquad::HighCut, EqHighCut(Param(kHighCut)), 0.7071, 0, rate);
	else
		m_bands[4].Off();
	m_output = static_cast<float>(DecibelsToGain(Linear(Param(kOutput), -12.0, 12.0)));
}


void Equalizer::Reset()
{
	for(auto &band : m_bands)
		band.Reset();
}


void Equalizer::ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames)
{
	const float *in[2] = {inL, inR};
	float *out[2] = {outL, outR};
	for(int c = 0; c < 2; c++)
	{
		for(uint32 i = 0; i < numFrames; i++)
		{
			float x = in[c][i];
			for(auto &band : m_bands)
			{
				if(band.active)
					x = band.Run(c, x);
			}
			out[c][i] = x * m_output;
		}
	}
}


#ifdef MODPLUG_TRACKER
CString Equalizer::Display(PlugParamIndex param)
{
	const float v = Param(param);
	switch(param)
	{
	case kLowCut: return v > 0.0f ? Hertz(EqLowCut(v)) : CString(_T("off"));
	case kHighCut: return v < 1.0f ? Hertz(EqHighCut(v)) : CString(_T("off"));
	case kLowFreq: return Hertz(EqLowFreq(v));
	case kMidFreq: return Hertz(EqMidFreq(v));
	case kHighFreq: return Hertz(EqHighFreq(v));
	case kMidQ: return Format(_T("%.2f"), EqMidQ(v));
	case kOutput: return Format(_T("%+.1f"), Linear(v, -12.0, 12.0));
	default: return Format(_T("%+.1f"), EqGain(v));
	}
}
#endif


//////////////////////////////////////////////////////////////////////////
// Room Reverb (схема Freeverb)

namespace
{
const BuiltinEffect::ParamInfo ReverbParams[] =
{
	{"Room Size", "%", 0.6f},
	{"Damping", "%", 0.5f},
	{"Width", "%", 1.0f},
	{"Pre-Delay", "ms", 0.1f},   // 20 мс
	{"Low Cut", "Hz", 0.354f},   // 80 Гц
	{"Dry", "%", 1.0f},
	{"Wet", "%", 0.3f},
};
static_assert(std::size(ReverbParams) == RoomReverb::kNumParameters);

constexpr int CombTuning[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
constexpr int AllpassTuning[4] = {556, 441, 341, 225};
constexpr int StereoSpread = 23;
constexpr float FixedGain = 0.015f, ScaleWet = 3.0f, ScaleDamp = 0.4f, ScaleRoom = 0.28f, OffsetRoom = 0.7f;
constexpr double MaxPreDelayMs = 200.0;
double ReverbLowCut(float v) { return BuiltinEffect::Exponential(v, 20.0, 1000.0); }
}


IMixPlugin *RoomReverb::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) RoomReverb(factory, sndFile, mixStruct);
}


RoomReverb::RoomReverb(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: BuiltinEffect(factory, sndFile, mixStruct, "OFRV", ReverbParams, kNumParameters)
{
	Update();
	Reset();
}


void RoomReverb::Update()
{
	const double rate = SampleRate() ? SampleRate() : 48000;
	m_feedback = Param(kRoomSize) * ScaleRoom + OffsetRoom;
	m_damp = Param(kDamping) * ScaleDamp;
	const float wet = Param(kWet) * ScaleWet, width = Param(kWidth);
	m_wet1 = wet * (width / 2.0f + 0.5f);
	m_wet2 = wet * ((1.0f - width) / 2.0f);
	m_dry = Param(kDry);
	m_preDelayLength = static_cast<size_t>(Linear(Param(kPreDelay), 0.0, MaxPreDelayMs) * rate / 1000.0);
	m_lowCut = static_cast<float>(std::exp(-2.0 * Pi * ReverbLowCut(Param(kLowCut)) / rate));
}


void RoomReverb::Reset()
{
	const uint32 rate = SampleRate() ? SampleRate() : 48000;
	const double scale = rate / 44100.0;
	for(int c = 0; c < 2; c++)
	{
		for(int i = 0; i < 8; i++)
		{
			m_combs[c][i].buffer.assign(static_cast<size_t>((CombTuning[i] + c * StereoSpread) * scale) + 1, 0.0f);
			m_combs[c][i].pos = 0;
			m_combs[c][i].store = 0;
		}
		for(int i = 0; i < 4; i++)
		{
			m_allpasses[c][i].buffer.assign(static_cast<size_t>((AllpassTuning[i] + c * StereoSpread) * scale) + 1, 0.0f);
			m_allpasses[c][i].pos = 0;
		}
	}
	m_preDelay.assign(static_cast<size_t>(MaxPreDelayMs * rate / 1000.0) + 2, 0.0f);
	m_preDelayPos = 0;
	m_lowCutState = {};
	m_builtRate = rate;
}


void RoomReverb::ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames)
{
	if(m_builtRate != SampleRate())
		Reset();
	const size_t preSize = m_preDelay.size();
	for(uint32 i = 0; i < numFrames; i++)
	{
		m_preDelay[m_preDelayPos] = (inL[i] + inR[i]) * FixedGain;
		const size_t readPos = (m_preDelayPos + preSize - std::min(m_preDelayLength, preSize - 1)) % preSize;
		const float input = m_preDelay[readPos];
		m_preDelayPos = (m_preDelayPos + 1) % preSize;

		float wet[2];
		for(int c = 0; c < 2; c++)
		{
			float sum = 0;
			for(auto &comb : m_combs[c])
			{
				const float y = comb.buffer[comb.pos];
				comb.store = y * (1.0f - m_damp) + comb.store * m_damp;
				if(std::abs(comb.store) < 1e-20f)
					comb.store = 0;
				comb.buffer[comb.pos] = input + comb.store * m_feedback;
				if(++comb.pos == comb.buffer.size())
					comb.pos = 0;
				sum += y;
			}
			for(auto &ap : m_allpasses[c])
			{
				const float b = ap.buffer[ap.pos];
				ap.buffer[ap.pos] = sum + b * 0.5f;
				if(++ap.pos == ap.buffer.size())
					ap.pos = 0;
				sum = b - sum;
			}
			// Срез низа у хвоста: однополюсный фильтр высоких.
			m_lowCutState[c] = sum + (m_lowCutState[c] - sum) * m_lowCut;
			wet[c] = sum - m_lowCutState[c];
		}
		outL[i] = inL[i] * m_dry + wet[0] * m_wet1 + wet[1] * m_wet2;
		outR[i] = inR[i] * m_dry + wet[1] * m_wet1 + wet[0] * m_wet2;
	}
}


#ifdef MODPLUG_TRACKER
CString RoomReverb::Display(PlugParamIndex param)
{
	const float v = Param(param);
	if(param == kPreDelay)
		return Format(_T("%.0f"), Linear(v, 0.0, MaxPreDelayMs));
	if(param == kLowCut)
		return Hertz(ReverbLowCut(v));
	return BuiltinEffect::Display(param);
}
#endif


//////////////////////////////////////////////////////////////////////////
// Bitcrusher

namespace
{
const BuiltinEffect::ParamInfo BitcrusherParams[] =
{
	{"Drive", "dB", 0.0f},
	{"Bits", "", 1.0f},       // 16 — без огрубления
	{"Rate", "Hz", 1.0f},     // 1 — без понижения
	{"Tone", "Hz", 1.0f},     // 1 — без фильтра
	{"Dry", "%", 0.0f},
	{"Wet", "%", 1.0f},
	{"Output", "dB", 0.5f},
};
static_assert(std::size(BitcrusherParams) == Bitcrusher::kNumParameters);

double CrushRate(float v) { return BuiltinEffect::Exponential(v, 500.0, 48000.0); }
double CrushTone(float v) { return BuiltinEffect::Exponential(v, 500.0, 20000.0); }
}


IMixPlugin *Bitcrusher::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) Bitcrusher(factory, sndFile, mixStruct);
}


Bitcrusher::Bitcrusher(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: BuiltinEffect(factory, sndFile, mixStruct, "OFBC", BitcrusherParams, kNumParameters)
{
	Update();
}


int Bitcrusher::Bits() const
{
	return 1 + mpt::saturate_round<int>(Param(kBits) * 15.0f);
}


void Bitcrusher::Update()
{
	const double rate = SampleRate() ? SampleRate() : 48000;
	m_drive = static_cast<float>(DecibelsToGain(Linear(Param(kDrive), 0.0, 36.0)));
	m_levels = Bits() < 16 ? static_cast<float>(1 << (Bits() - 1)) : 0.0f;
	m_step = Param(kRate) < 1.0f ? static_cast<float>(std::min(1.0, CrushRate(Param(kRate)) / rate)) : 1.0f;
	if(Param(kTone) < 1.0f)
		m_tone.Set(Biquad::HighCut, CrushTone(Param(kTone)), 0.7071, 0, rate);
	else
		m_tone.Off();
	m_dry = Param(kDry);
	m_wet = Param(kWet);
	m_output = static_cast<float>(DecibelsToGain(Linear(Param(kOutput), -12.0, 12.0)));
}


void Bitcrusher::Reset()
{
	m_phase = 1.0f;
	m_hold = {};
	m_tone.Reset();
}


void Bitcrusher::ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames)
{
	const float *in[2] = {inL, inR};
	float *out[2] = {outL, outR};
	const bool drive = m_drive > 1.0001f;
	for(uint32 i = 0; i < numFrames; i++)
	{
		// Понижение частоты: новое значение берётся, когда набежал целый шаг.
		m_phase += m_step;
		const bool take = m_phase >= 1.0f;
		if(take)
			m_phase -= std::floor(m_phase);
		for(int c = 0; c < 2; c++)
		{
			if(take)
			{
				float x = in[c][i];
				if(drive)
					x = std::tanh(x * m_drive);
				if(m_levels > 0)
					x = std::round(x * m_levels) / m_levels;
				m_hold[c] = x;
			}
			float y = m_hold[c];
			if(m_tone.active)
				y = m_tone.Run(c, y);
			out[c][i] = (in[c][i] * m_dry + y * m_wet) * m_output;
		}
	}
}


#ifdef MODPLUG_TRACKER
CString Bitcrusher::Display(PlugParamIndex param)
{
	const float v = Param(param);
	switch(param)
	{
	case kDrive: return Format(_T("%.1f"), Linear(v, 0.0, 36.0));
	case kBits: return Bits() < 16 ? Format(_T("%.0f"), Bits()) : CString(_T("off"));
	case kRate: return v < 1.0f ? Hertz(CrushRate(v)) : CString(_T("off"));
	case kTone: return v < 1.0f ? Hertz(CrushTone(v)) : CString(_T("off"));
	case kOutput: return Format(_T("%+.1f"), Linear(v, -12.0, 12.0));
	default: return BuiltinEffect::Display(param);
	}
}
#endif


//////////////////////////////////////////////////////////////////////////
// Bus Compressor

namespace
{
const BuiltinEffect::ParamInfo CompressorParams[] =
{
	{"Threshold", "dB", 0.7f},   // -18 дБ
	{"Ratio", ":1", 0.463f},     // 4:1
	{"Attack", "ms", 0.667f},    // 10 мс
	{"Release", "ms", 0.5f},     // 100 мс
	{"Knee", "dB", 0.5f},        // 6 дБ
	{"Makeup", "dB", 0.0f},
	{"Mix", "%", 1.0f},
};
static_assert(std::size(CompressorParams) == BusCompressor::kNumParameters);

double CompRatio(float v) { return BuiltinEffect::Exponential(v, 1.0, 20.0); }
double CompAttack(float v) { return BuiltinEffect::Exponential(v, 0.1, 100.0); }
double CompRelease(float v) { return BuiltinEffect::Exponential(v, 10.0, 1000.0); }
}


IMixPlugin *BusCompressor::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) BusCompressor(factory, sndFile, mixStruct);
}


BusCompressor::BusCompressor(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: BuiltinEffect(factory, sndFile, mixStruct, "OFCP", CompressorParams, kNumParameters)
{
	Update();
}


void BusCompressor::Update()
{
	const double rate = SampleRate() ? SampleRate() : 48000;
	m_threshold = static_cast<float>(Linear(Param(kThreshold), -60.0, 0.0));
	m_ratio = static_cast<float>(CompRatio(Param(kRatio)));
	m_knee = static_cast<float>(Linear(Param(kKnee), 0.0, 12.0));
	m_attack = static_cast<float>(std::exp(-1.0 / (CompAttack(Param(kAttack)) * 0.001 * rate)));
	m_release = static_cast<float>(std::exp(-1.0 / (CompRelease(Param(kRelease)) * 0.001 * rate)));
	m_makeup = static_cast<float>(DecibelsToGain(Linear(Param(kMakeup), 0.0, 24.0)));
	m_mix = Param(kMix);
}


void BusCompressor::ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames)
{
	const float slope = 1.0f - 1.0f / m_ratio;
	for(uint32 i = 0; i < numFrames; i++)
	{
		// Общий для обоих каналов уровень: картина стерео не плывёт.
		const float peak = std::max(std::abs(inL[i]), std::abs(inR[i]));
		const float level = peak > 1e-9f ? 20.0f * std::log10(peak) : -180.0f;
		const float over = level - m_threshold;
		float target;
		if(2.0f * over <= -m_knee)
			target = 0.0f;
		else if(2.0f * std::abs(over) < m_knee)
			target = -slope * (over + m_knee / 2.0f) * (over + m_knee / 2.0f) / (2.0f * m_knee);
		else
			target = -slope * over;
		// Ослабление растёт со скоростью атаки, спадает со скоростью отпускания.
		const float coef = target < m_reduction ? m_attack : m_release;
		m_reduction = target + (m_reduction - target) * coef;
		const float gain = std::pow(10.0f, m_reduction / 20.0f) * m_makeup;
		outL[i] = inL[i] * (1.0f - m_mix) + inL[i] * gain * m_mix;
		outR[i] = inR[i] * (1.0f - m_mix) + inR[i] * gain * m_mix;
	}
}


#ifdef MODPLUG_TRACKER
CString BusCompressor::Display(PlugParamIndex param)
{
	const float v = Param(param);
	switch(param)
	{
	case kThreshold: return Format(_T("%.1f"), Linear(v, -60.0, 0.0));
	case kRatio: return Format(_T("%.1f"), CompRatio(v));
	case kAttack: return Format(_T("%.1f"), CompAttack(v));
	case kRelease: return Format(_T("%.0f"), CompRelease(v));
	case kKnee: return Format(_T("%.1f"), Linear(v, 0.0, 12.0));
	case kMakeup: return Format(_T("%.1f"), Linear(v, 0.0, 24.0));
	default: return BuiltinEffect::Display(param);
	}
}
#endif

OPENMPT_NAMESPACE_END
