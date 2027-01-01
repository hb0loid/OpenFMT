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


double Biquad::Magnitude(double w) const
{
	if(!active)
		return 1.0;
	// |H(e^jw)| = |b0 + b1 z^-1 + b2 z^-2| / |1 + a1 z^-1 + a2 z^-2|
	const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
	const double nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2);
	const double dr = 1 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
	return std::sqrt((nr * nr + ni * ni) / std::max(dr * dr + di * di, 1e-30));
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

constexpr double EqLowCutMin = 10.0, EqLowCutMax = 1000.0;
constexpr double EqLowFreqMin = 30.0, EqLowFreqMax = 1000.0;
constexpr double EqMidFreqMin = 100.0, EqMidFreqMax = 10000.0;
constexpr double EqHighFreqMin = 1000.0, EqHighFreqMax = 16000.0;
constexpr double EqHighCutMin = 1000.0, EqHighCutMax = 22000.0;
constexpr double EqGainMin = -15.0, EqGainMax = 15.0;

double EqLowCut(float v) { return BuiltinEffect::Exponential(v, EqLowCutMin, EqLowCutMax); }
double EqLowFreq(float v) { return BuiltinEffect::Exponential(v, EqLowFreqMin, EqLowFreqMax); }
double EqMidFreq(float v) { return BuiltinEffect::Exponential(v, EqMidFreqMin, EqMidFreqMax); }
double EqMidQ(float v) { return BuiltinEffect::Exponential(v, 0.3, 8.0); }
double EqHighFreq(float v) { return BuiltinEffect::Exponential(v, EqHighFreqMin, EqHighFreqMax); }
double EqHighCut(float v) { return BuiltinEffect::Exponential(v, EqHighCutMin, EqHighCutMax); }
double EqGain(float v) { return BuiltinEffect::Linear(v, EqGainMin, EqGainMax); }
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
// Room Reverb: звук — в ReverbCore

namespace
{
const BuiltinEffect::ParamInfo ReverbParams[] =
{
	{"Size", "%", 0.5f},
	{"Damping", "%", 0.25f},
	{"Width", "%", 1.0f},
	{"Pre-Delay", "ms", 0.1f},
	{"Low Cut", "Hz", 0.354f},   // 80 Гц
	{"Dry", "dB", 1.0f},
	{"Wet", "dB", 0.35f},        // -6 дБ
	{"Space", "", 0.5f},
	{"Decay", "s", 0.507f},      // 1,8 с
	{"Low Decay", "x", 0.55f},
	{"High Freq", "Hz", 0.66f},  // 5 кГц
	{"Distance", "%", 0.75f},
	{"Diffusion", "%", 1.0f},
	{"Modulation", "%", 0.25f},
	{"High Cut", "Hz", 1.0f},
	{"Ducking", "%", 0.0f},
};
static_assert(std::size(ReverbParams) == RoomReverb::kNumParameters);

struct Range
{
	double from, to;
	double At(float v) const { return BuiltinEffect::Exponential(v, from, to); }
	float Of(double x) const { return static_cast<float>(std::clamp(std::log(std::max(x, 1e-9) / from) / std::log(to / from), 0.0, 1.0)); }
};
constexpr Range ReverbSize{0.4, 2.5}, ReverbDecay{0.1, 30.0}, ReverbLows{0.25, 4.0}, ReverbHighs{1.0, 0.05}, ReverbHighFreq{500.0, 16000.0}, ReverbLowCut{20.0, 1000.0}, ReverbHighCut{1000.0, 20000.0};
constexpr double MaxReverbDelay = 0.2, MaxReverbWet = 4.0;

struct ReverbPreset
{
	const char *name;
	ReverbCore::Space space;
	double size, preDelay, decay, lowDecay, highDecay, highFreq, diffusion, modulation, distance, lowCut, highCut, width, ducking, wet;
};
using ReverbSpace = ReverbCore::Space;
const ReverbPreset ReverbPresets[] =
{
	{"Hall", ReverbSpace::Hall, 1.0, 0.02, 1.8, 1.15, 0.47, 5000, 1, 0.25, 0.75, 80, 0, 1, 0, 0.5},
	{"Small Room", ReverbSpace::Room, 0.7, 0.002, 0.45, 0.9, 0.6, 6000, 1, 0.1, 0.45, 100, 0, 0.9, 0, 0.45},
	{"Drum Room", ReverbSpace::Room, 1.3, 0.005, 0.7, 0.8, 0.7, 7000, 1, 0.05, 0.5, 120, 0, 1, 0, 0.5},
	{"Studio", ReverbSpace::Chamber, 0.8, 0.008, 0.9, 0.9, 0.55, 6000, 1, 0.15, 0.6, 120, 0, 1, 0, 0.4},
	{"Chamber", ReverbSpace::Chamber, 1.2, 0.015, 1.4, 1.0, 0.5, 5500, 1, 0.2, 0.7, 90, 0, 1, 0, 0.45},
	{"Bright Hall", ReverbSpace::Hall, 0.9, 0.025, 2.2, 0.9, 0.75, 8000, 1, 0.3, 0.8, 150, 0, 1, 0, 0.4},
	{"Concert Hall", ReverbSpace::Hall, 1.3, 0.03, 2.6, 1.3, 0.42, 4000, 1, 0.3, 0.75, 60, 12000, 1, 0, 0.5},
	{"Warm Hall", ReverbSpace::Hall, 1.1, 0.02, 3.0, 1.4, 0.3, 2500, 1, 0.35, 0.85, 70, 6000, 1, 0, 0.5},
	{"Cathedral", ReverbSpace::Cathedral, 1.4, 0.045, 6.5, 1.3, 0.35, 3500, 1, 0.3, 0.85, 80, 9000, 1, 0, 0.45},
	{"Short Plate", ReverbSpace::Plate, 0.8, 0, 0.8, 0.7, 0.8, 8000, 1, 0.2, 1, 200, 0, 1, 0, 0.4},
	{"Vocal Plate", ReverbSpace::Plate, 1.1, 0.035, 1.8, 0.7, 0.65, 7000, 1, 0.3, 1, 250, 0, 1, 0.3, 0.4},
	{"Long Plate", ReverbSpace::Plate, 1.5, 0.01, 3.8, 0.8, 0.6, 6000, 1, 0.35, 1, 180, 0, 1, 0, 0.4},
	{"Ambience", ReverbSpace::Room, 1.6, 0, 0.35, 1.0, 0.7, 7000, 0.8, 0, 0.15, 100, 0, 1, 0, 0.7},
	{"Slap Echoes", ReverbSpace::Hall, 2.2, 0.06, 1.5, 1.0, 0.5, 5000, 0.1, 0.1, 0.6, 150, 8000, 1, 0, 0.45},
	{"Endless Space", ReverbSpace::Cathedral, 2.5, 0.06, 25, 1.0, 0.5, 5000, 1, 0.8, 1, 150, 9000, 1, 0.5, 0.4},
};

ReverbCore::Settings ToSettings(const ReverbPreset &p)
{
	ReverbCore::Settings s;
	s.space = p.space;
	s.size = p.size;
	s.preDelay = p.preDelay;
	s.decay = p.decay;
	s.lowDecay = p.lowDecay;
	s.highDecay = p.highDecay;
	s.highFreq = p.highFreq;
	s.diffusion = p.diffusion;
	s.modulation = p.modulation;
	s.distance = p.distance;
	s.lowCut = p.lowCut;
	s.highCut = p.highCut;
	s.width = p.width;
	s.ducking = p.ducking;
	s.dry = 1.0;
	s.wet = p.wet;
	return s;
}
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


ReverbCore::Settings RoomReverb::Settings() const
{
	ReverbCore::Settings s;
	s.space = static_cast<ReverbCore::Space>(mpt::saturate_round<int>(Param(kSpace) * (static_cast<int>(ReverbCore::Space::Count) - 1)));
	s.size = ReverbSize.At(Param(kSize));
	s.preDelay = Linear(Param(kPreDelay), 0.0, MaxReverbDelay);
	s.decay = ReverbDecay.At(Param(kDecay));
	s.lowDecay = ReverbLows.At(Param(kLowDecay));
	s.highDecay = ReverbHighs.At(Param(kDamping));
	s.highFreq = ReverbHighFreq.At(Param(kHighFreq));
	s.diffusion = Param(kDiffusion);
	s.modulation = Param(kModulation);
	s.distance = Param(kDistance);
	s.lowCut = Param(kLowCut) > 0.0f ? ReverbLowCut.At(Param(kLowCut)) : 0.0;
	s.highCut = Param(kHighCut) < 1.0f ? ReverbHighCut.At(Param(kHighCut)) : 0.0;
	s.width = Param(kWidth);
	s.ducking = Param(kDucking);
	s.dry = Param(kDry);
	s.wet = Param(kWet) * Param(kWet) * MaxReverbWet;
	return s;
}


std::vector<float> RoomReverb::Values(const ReverbCore::Settings &s)
{
	const auto unit = [](double v) { return static_cast<float>(std::clamp(v, 0.0, 1.0)); };
	std::vector<float> v(kNumParameters);
	v[kSpace] = static_cast<int>(s.space) / static_cast<float>(static_cast<int>(ReverbCore::Space::Count) - 1);
	v[kSize] = ReverbSize.Of(s.size);
	v[kPreDelay] = unit(s.preDelay / MaxReverbDelay);
	v[kDecay] = ReverbDecay.Of(s.decay);
	v[kLowDecay] = ReverbLows.Of(s.lowDecay);
	v[kDamping] = ReverbHighs.Of(s.highDecay);
	v[kHighFreq] = ReverbHighFreq.Of(s.highFreq);
	v[kDiffusion] = unit(s.diffusion);
	v[kModulation] = unit(s.modulation);
	v[kDistance] = unit(s.distance);
	v[kLowCut] = s.lowCut > 0 ? ReverbLowCut.Of(s.lowCut) : 0.0f;
	v[kHighCut] = s.highCut > 0 ? ReverbHighCut.Of(s.highCut) : 1.0f;
	v[kWidth] = unit(s.width);
	v[kDucking] = unit(s.ducking);
	v[kDry] = unit(s.dry);
	v[kWet] = unit(std::sqrt(std::max(s.wet, 0.0) / MaxReverbWet));
	return v;
}


// Приближение замеров ReverbCore, ошибка до 0,6 дБ.
double RoomReverb::UnitEnergy(double decay, double highDecay)
{
	const double d = std::log(std::clamp(decay, 0.1, 30.0)), h = std::log(std::clamp(highDecay, 0.05, 1.0));
	return std::exp(-0.44 + 0.1 * d + 0.24 * h + 0.08 * d * h);
}


// До версии 2.2 здесь была схема Freeverb: Room Size, Damping, Width, Pre-Delay, Low Cut, Dry, Wet.
void RoomReverb::Upgrade(std::vector<float> &values, size_t stored) const
{
	if(stored < 7 || stored > 7)
		return;
	constexpr double loop = 0.0312;  // с, в среднем на круг гребёнки
	const double feedback = values[kSize] * 0.28 + 0.7, damp = values[kDamping] * 0.4;
	const double highLoss = feedback * (1.0 - damp) / (1.0 + damp);
	ReverbCore::Settings s;
	s.space = ReverbCore::Space::Room;
	s.size = 1.0;
	s.preDelay = values[kPreDelay] * 0.2;
	s.decay = -3.0 * loop / std::log10(feedback);
	s.lowDecay = 1.0;
	s.highDecay = std::log10(feedback) / std::log10(highLoss);
	s.highFreq = 6000.0;
	s.modulation = 0.15;
	s.distance = 0.85;
	s.lowCut = values[kLowCut] > 0.0f ? ReverbLowCut.At(values[kLowCut]) : 0.0;
	s.width = values[kWidth];
	s.dry = values[kDry];
	// Энергия восьми гребёнок и четырёх фазовых звеньев. Общее для обоих каналов прежний эффект складывал в моно и
	// отзывался громче, разное — нет; поправка посередине.
	double combs = 0;
	constexpr int points = 32;
	for(int i = 0; i < points; i++)
	{
		const double w = 2.0 * Pi * 100.0 * std::pow(80.0, (i + 0.5) / points) / 44100.0;
		const double gain = feedback * feedback * (1.0 - damp) * (1.0 - damp) / (1.0 - 2.0 * damp * std::cos(w) + damp * damp);
		combs += 1.0 / (1.0 - gain) / points;
	}
	s.wet = values[kWet] * 1.2 * std::sqrt(0.96 * combs / UnitEnergy(s.decay, std::sqrt(s.highDecay)));
	values = Values(s);
}


int32 RoomReverb::GetNumPrograms() const
{
	return static_cast<int32>(std::size(ReverbPresets));
}


bool RoomReverb::IsPreset(int32 program) const
{
	const auto values = Values(ToSettings(ReverbPresets[program]));
	for(PlugParamIndex p = 0; p < kNumParameters; p++)
		if(p != kDry && std::abs(values[p] - Param(p)) >= 1e-3f)
			return false;
	return true;
}


// Настройки могли прийти из файла, а не из списка.
int32 RoomReverb::GetCurrentProgram()
{
	for(int32 i = 0; i < GetNumPrograms(); i++)
		if(IsPreset(i))
			m_program = i;
	return m_program;
}


void RoomReverb::SetCurrentProgram(int32 program)
{
	if(program < 0 || program >= GetNumPrograms())
		return;
	m_program = program;
	// На отдельной шине прямой звук выключен, и пресет его не возвращает.
	auto values = Values(ToSettings(ReverbPresets[program]));
	values[kDry] = Param(kDry);
	SetAll(values);
}


void RoomReverb::Update()
{
	m_core.Set(Settings());
}


void RoomReverb::Reset()
{
	m_core.Reset(SampleRate() ? SampleRate() : 48000);
}


void RoomReverb::ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames)
{
	m_core.Process(inL, inR, outL, outR, numFrames);
}


#ifdef MODPLUG_TRACKER
CString RoomReverb::GetProgramName(int32 program)
{
	if(program < 0 || program >= GetNumPrograms())
		return CString();
	CString name = mpt::ToCString(mpt::Charset::ASCII, ReverbPresets[program].name);
	// Звёздочка: после выбора ручки уже крутили.
	if(program == m_program && !IsPreset(program))
		name += _T(" *");
	return name;
}


const std::vector<EffectView::ParamChoice> *RoomReverb::ParamChoices(PlugParamIndex param) const
{
	static const std::vector<ParamChoice> spaces = {{_T("Room"), 0}, {_T("Studio"), 0.25f}, {_T("Hall"), 0.5f}, {_T("Church"), 0.75f}, {_T("Plate"), 1}};
	return param == kSpace ? &spaces : nullptr;
}


CString RoomReverb::Display(PlugParamIndex param)
{
	const auto s = Settings();
	const auto decibels = [](double gain) { return gain > 1e-4 ? Format(_T("%+.1f"), 20.0 * std::log10(gain)) : CString(_T("off")); };
	switch(param)
	{
	case kSpace: return (*ParamChoices(kSpace))[static_cast<size_t>(s.space)].label;
	case kSize: return Format(_T("%.0f"), s.size * 100.0);
	case kPreDelay: return Format(_T("%.0f"), s.preDelay * 1000.0);
	case kDecay: return Format(s.decay < 10 ? _T("%.2f") : _T("%.1f"), s.decay);
	case kLowDecay: return Format(_T("%.2f"), s.lowDecay);
	case kHighFreq: return Hertz(s.highFreq);
	case kLowCut: return s.lowCut > 0 ? Hertz(s.lowCut) : CString(_T("off"));
	case kHighCut: return s.highCut > 0 ? Hertz(s.highCut) : CString(_T("off"));
	case kDry: return decibels(s.dry);
	case kWet: return decibels(s.wet);
	}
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

constexpr double CrushRateMin = 500.0, CrushRateMax = 48000.0;
double CrushRate(float v) { return BuiltinEffect::Exponential(v, CrushRateMin, CrushRateMax); }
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

constexpr double CompThresholdMin = -60.0, CompThresholdMax = 0.0, CompRatioMax = 20.0;
double CompRatio(float v) { return BuiltinEffect::Exponential(v, 1.0, CompRatioMax); }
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
	m_threshold = static_cast<float>(Linear(Param(kThreshold), CompThresholdMin, CompThresholdMax));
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
	const bool useSidechain = m_pMixStruct->HasSidechain();
#ifdef MPT_INTMIXER
	const float scale = m_SndFile.GetPlayConfig().getIntToFloat();
#else
	const float scale = 1.0f;
#endif
	for(uint32 i = 0; i < numFrames; i++)
	{
		// Общий для обоих каналов уровень: картина стерео не плывёт.
		const float peak = useSidechain
			? std::max(std::abs(static_cast<float>(m_sidechain[2 * i])), std::abs(static_cast<float>(m_sidechain[2 * i + 1]))) * scale
			: std::max(std::abs(inL[i]), std::abs(inR[i]));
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
	case kThreshold: return Format(_T("%.1f"), Linear(v, CompThresholdMin, CompThresholdMax));
	case kRatio: return Format(_T("%.1f"), CompRatio(v));
	case kAttack: return Format(_T("%.1f"), CompAttack(v));
	case kRelease: return Format(_T("%.0f"), CompRelease(v));
	case kKnee: return Format(_T("%.1f"), Linear(v, 0.0, 12.0));
	case kMakeup: return Format(_T("%.1f"), Linear(v, 0.0, 24.0));
	default: return BuiltinEffect::Display(param);
	}
}
#endif



namespace
{
constexpr BuiltinEffect::ParamInfo TremoloParams[] = {
	{"Rate", "", 0.63f}, {"Depth", "%", 0.55f}, {"Wave", "", 0.0f},
	{"Stereo Phase", "deg", 0.0f}, {"Timing", "", 0.0f},
};
constexpr BuiltinEffect::ParamInfo SaturationParams[] = {
	{"Drive", "dB", 0.25f}, {"Hardness", "%", 0.0f}, {"Tone", "Hz", 1.0f},
	{"Mix", "%", 1.0f}, {"Output", "dB", 0.5f},
};
static_assert(std::size(TremoloParams) == Tremolo::kNumParameters && std::size(SaturationParams) == Saturation::kNumParameters);
constexpr double TremoloBeats[] = {8, 4, 2, 1, 0.5, 0.25, 0.125};
constexpr double TremoloMin = 0.1, TremoloMax = 35.0;

size_t TremoloDivision(float value)
{
	return mpt::saturate_round<size_t>(value * (std::size(TremoloBeats) - 1));
}

// Even antiderivative of tanh. This form avoids overflow at large input levels.
double LogCosh(double x)
{
	const double magnitude = std::abs(x);
	return magnitude + std::log1p(std::exp(-2 * magnitude)) - std::log(2.0);
}

double ClipPrimitive(double x)
{
	const double magnitude = std::abs(x);
	return magnitude < 1 ? 0.5 * x * x : magnitude - 0.5;
}
}


IMixPlugin *Tremolo::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) Tremolo(factory, sndFile, mixStruct);
}


Tremolo::Tremolo(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: BuiltinEffect(factory, sndFile, mixStruct, "OFTR", TremoloParams, kNumParameters)
{
}


double Tremolo::Frequency() const
{
	if(Param(kSync) < 0.5f)
		return Exponential(Param(kRate), TremoloMin, TremoloMax);
	const double bpm = m_SndFile.GetCurrentBPM();
	return (bpm > 1.0 && std::isfinite(bpm) ? bpm : 125) / (60.0 * TremoloBeats[TremoloDivision(Param(kRate))]);
}


float Tremolo::Level(double phase) const
{
	phase -= std::floor(phase);
	const int shape = mpt::saturate_round<int>(2.0f * Param(kWave));
	double wave = 0.5 - 0.5 * std::cos(2 * Pi * phase);
	if(shape == 1)
		wave = 1.0 - std::abs(2 * phase - 1);
	else if(shape == 2)
	{
		// Ease the pulse transitions over 4% of a cycle to avoid hard discontinuities.
		const double t = std::clamp((std::min(phase, 1.0 - phase) - 0.23) / 0.04, 0.0, 1.0);
		wave = t * t * (3 - 2 * t);
	}
	return static_cast<float>(1.0 - Param(kDepth) * (1.0 - wave));
}


void Tremolo::ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames)
{
	const double phaseOffset = 0.5 * Param(kStereo);
	const double step = Frequency() / SampleRate();
	for(uint32 i = 0; i < numFrames; i++)
	{
		outL[i] = inL[i] * Level(m_phase);
		outR[i] = inR[i] * Level(m_phase + phaseOffset);
		m_phase += step;
		m_phase -= std::floor(m_phase);
	}
}


IMixPlugin *Saturation::Create(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
{
	return new (std::nothrow) Saturation(factory, sndFile, mixStruct);
}


Saturation::Saturation(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct)
	: BuiltinEffect(factory, sndFile, mixStruct, "OFSA", SaturationParams, kNumParameters)
{
}


void Saturation::Update()
{
	m_drive = DecibelsToGain(Linear(Param(kDrive), 0, 36));
	m_shape = Param(kShape);
	m_mix = Param(kMix);
	m_output = DecibelsToGain(Linear(Param(kOutput), -12, 12));
	if(Param(kTone) < 1.0f)
		m_tone.Set(Biquad::HighCut, Exponential(Param(kTone), 500, 20000), 0.7071, 0, SampleRate());
	else
		m_tone.Off();
}


void Saturation::Reset()
{
	m_previous = {};
	m_tone.Reset();
}


void Saturation::ProcessFrames(const float *inL, const float *inR, float *outL, float *outR, uint32 numFrames)
{
	const float *input[] = {inL, inR};
	float *output[] = {outL, outR};
	for(int c = 0; c < 2; c++)
	{
		double previous = m_previous[c] * m_drive, softPrev = LogCosh(previous), hardPrev = ClipPrimitive(previous);
		for(uint32 i = 0; i < numFrames; i++)
		{
			const double dry = input[c][i], x = dry * m_drive, delta = x - previous;
			const double soft = LogCosh(x), hard = ClipPrimitive(x);
			const double midpoint = (x + previous) * 0.5;
			// Integrate the shaper between adjacent samples to reduce aliasing.
			const double shaped = std::abs(delta) > 1e-5
				? std::lerp(soft - softPrev, hard - hardPrev, m_shape) / delta
				: std::lerp(std::tanh(midpoint), std::clamp(midpoint, -1.0, 1.0), m_shape);
			const float wet = m_tone.active ? m_tone.Run(c, static_cast<float>(shaped)) : static_cast<float>(shaped);
			output[c][i] = static_cast<float>(std::lerp(dry, static_cast<double>(wet), m_mix) * m_output);
			previous = x;
			softPrev = soft;
			hardPrev = hard;
		}
		if(numFrames)
			m_previous[c] = input[c][numFrames - 1];
	}
}


#ifdef MODPLUG_TRACKER

//////////////////////////////////////////////////////////////////////////
// Окна эффектов: группы ручек и графики

namespace
{
std::vector<double> Steps(double from, double to, double step)
{
	std::vector<double> v;
	for(double x = from; x <= to + step * 1e-6; x += step)
		v.push_back(x);
	return v;
}

float ToDecibels(double gain, float floor)
{
	return gain > 0 ? std::max(floor, static_cast<float>(20.0 * std::log10(gain))) : floor;
}
}


std::vector<BuiltinEffect::EditorGroup> Equalizer::EditorGroups() const
{
	return {{"Low", {kLowCut, kLowGain, kLowFreq}}, {"Mid", {kMidGain, kMidFreq, kMidQ}}, {"High", {kHighGain, kHighFreq, kHighCut}}, {"Out", {kOutput}}};
}


void Equalizer::FillGraph(GraphData &graph) const
{
	const double rate = SampleRate() ? SampleRate() : 48000;
	graph.style = GraphData::Lines;
	graph.xMin = 20;
	graph.xMax = std::min(20000.0, rate / 2);
	graph.xLog = true;
	graph.xUnit = "Hz";
	graph.yMin = -18;
	graph.yMax = 18;
	graph.yUnit = "dB";
	graph.xGrid = {50, 100, 200, 500, 1000, 2000, 5000, 10000};
	graph.yGrid = Steps(-12, 12, 6);
	using Axis = GraphAxisControl;
	graph.controls = {
		{Axis::Log(kLowCut, Param(kLowCut), EqLowCutMin, EqLowCutMax), Axis::Fixed(-3), NoParameter, Param(kLowCut) > 0.0f},
		{Axis::Log(kLowFreq, Param(kLowFreq), EqLowFreqMin, EqLowFreqMax), Axis::Linear(kLowGain, Param(kLowGain), EqGainMin, EqGainMax)},
		{Axis::Log(kMidFreq, Param(kMidFreq), EqMidFreqMin, EqMidFreqMax), Axis::Linear(kMidGain, Param(kMidGain), EqGainMin, EqGainMax), kMidQ},
		{Axis::Log(kHighFreq, Param(kHighFreq), EqHighFreqMin, EqHighFreqMax), Axis::Linear(kHighGain, Param(kHighGain), EqGainMin, EqGainMax)},
		{Axis::Log(kHighCut, Param(kHighCut), EqHighCutMin, EqHighCutMax), Axis::Fixed(-3), NoParameter, Param(kHighCut) < 1.0f},
	};
	const double output = DecibelsToGain(Linear(Param(kOutput), -12.0, 12.0));
	constexpr int points = 400;
	graph.curves[0].resize(points);
	for(int i = 0; i < points; i++)
	{
		const double freq = graph.xMin * std::pow(graph.xMax / graph.xMin, i / (points - 1.0));
		double gain = output;
		for(const auto &band : m_bands)
			gain *= band.Magnitude(2.0 * Pi * freq / rate);
		graph.curves[0][i] = ToDecibels(gain, -100.0f);
	}
}


std::vector<BuiltinEffect::EditorGroup> RoomReverb::EditorGroups() const
{
	return {{"Space", {kSpace, kSize, kPreDelay, kDistance}}, {"Decay", {kDecay, kLowDecay, kDamping, kHighFreq}},
		{"Character", {kDiffusion, kModulation}}, {"Output", {kLowCut, kHighCut, kWidth, kDucking, kDry, kWet}}};
}


void RoomReverb::FillGraph(GraphData &graph) const
{
	// Спад середины и верха; низы — числом в подписи.
	const auto s = Settings();
	const double times[2] = {s.decay, s.decay * s.highDecay};
	const double preDelay = s.preDelay;
	const auto level = [&](int band, double t) { return t < preDelay ? -100.0 : -60.0 * (t - preDelay) / times[band]; };
	using Axis = GraphAxisControl;
	graph.controls = {
		{Axis::Linear(kPreDelay, Param(kPreDelay), 0, MaxReverbDelay), Axis::Fixed(0), NoParameter, true, "Pre-delay", GraphControl::Neutral},
		{{kDecay, preDelay + times[0], [=](double time) { return ReverbDecay.Of(time - preDelay); }}, Axis::Fixed(-60), NoParameter, true, "Decay"},
		{{kDamping, preDelay + times[1] * 0.7, [=](double time) { return ReverbHighs.Of((time - preDelay) / 0.7 / times[0]); }}, Axis::Fixed(-42), kHighFreq, true, "High", GraphControl::Secondary},
	};
	double span = 1;
	for(double x : {0.5, 1.0, 2.0, 3.0, 5.0, 8.0, 12.0, 20.0, 36.0})
	{
		span = x;
		if(x >= preDelay + times[0] * 1.1)
			break;
	}
	graph.style = GraphData::Lines;
	graph.xMin = 0;
	if(graph.lockedXMax > 0)
		span = graph.lockedXMax;
	graph.xMax = span;
	graph.xUnit = "s";
	graph.yMin = -66;
	graph.yMax = 3;
	graph.secondarySignal = true;
	graph.yUnit = "dB";
	graph.xGrid = Steps(0, span, span <= 1 ? 0.25 : span <= 3 ? 0.5 : span <= 8 ? 1 : span <= 20 ? 2 : 4);
	graph.yGrid = Steps(-60, 0, 12);
	constexpr int points = 300;
	for(int band = 0; band < 2; band++)
	{
		graph.curves[band].resize(points);
		for(int i = 0; i < points; i++)
			graph.curves[band][i] = static_cast<float>(level(band, span * i / (points - 1.0)));
	}
	graph.caption.Format(_T("RT60: lows %.2f s, mids %.2f s, highs %.2f s"), s.decay * s.lowDecay, times[0], times[1]);
}


std::vector<BuiltinEffect::EditorGroup> Bitcrusher::EditorGroups() const
{
	return {{"Crush", {kDrive, kBits, kRate, kTone}}, {"Mix", {kDry, kWet, kOutput}}};
}


void Bitcrusher::FillGraph(GraphData &graph) const
{
	// Синус 100 Гц через огрубление при 48 кГц; второй период, чтобы фильтр успел войти в режим.
	constexpr double rate = 48000, freq = 100, amplitude = 0.7;
	constexpr int period = static_cast<int>(rate / freq);
	const float drive = static_cast<float>(DecibelsToGain(Linear(Param(kDrive), 0.0, 36.0)));
	const float levels = Bits() < 16 ? static_cast<float>(1 << (Bits() - 1)) : 0.0f;
	const float step = Param(kRate) < 1.0f ? static_cast<float>(std::min(1.0, CrushRate(Param(kRate)) / rate)) : 1.0f;
	const float output = static_cast<float>(DecibelsToGain(Linear(Param(kOutput), -12.0, 12.0)));
	Biquad tone;
	if(Param(kTone) < 1.0f)
		tone.Set(Biquad::HighCut, CrushTone(Param(kTone)), 0.7071, 0, rate);
	float phase = 1.0f, hold = 0.0f;
	graph.curves[0].resize(period + 1);
	graph.curves[1].resize(period + 1);
	for(int i = 0; i <= 2 * period; i++)
	{
		const float in = static_cast<float>(amplitude * std::sin(2.0 * Pi * i / period));
		phase += step;
		if(phase >= 1.0f)
		{
			phase -= std::floor(phase);
			float x = in;
			if(drive > 1.0001f)
				x = std::tanh(x * drive);
			if(levels > 0)
				x = std::round(x * levels) / levels;
			hold = x;
		}
		const float y = tone.active ? tone.Run(0, hold) : hold;
		if(i >= period)
		{
			graph.curves[0][i - period] = (in * Param(kDry) + y * Param(kWet)) * output;
			graph.curves[1][i - period] = in;
		}
	}
	graph.style = GraphData::Lines;
	graph.xMin = 0;
	graph.xMax = 1000.0 / freq;
	graph.xUnit = "ms";
	graph.yMin = -1.25;
	graph.yMax = 1.25;
	graph.xGrid = Steps(0, graph.xMax, 2);
	graph.yGrid = {-1, -0.5, 0, 0.5, 1};
}


void Bitcrusher::FillControlGraph(GraphData &graph) const
{
	graph.style = GraphData::Lines;
	graph.xMin = CrushRateMin;
	graph.xMax = CrushRateMax;
	graph.xLog = true;
	graph.xUnit = "Hz";
	graph.yMin = 0;
	graph.yMax = 17;
	graph.yUnit = "bits";
	graph.xGrid = {1000, 2000, 5000, 10000, 20000};
	graph.yGrid = {4, 8, 12, 16};
	using Axis = GraphAxisControl;
	graph.controls = {{Axis::Log(kRate, Param(kRate), CrushRateMin, CrushRateMax), Axis::Linear(kBits, (Bits() - 1) / 15.0f, 1, 16)}};
}


std::vector<BuiltinEffect::EditorGroup> BusCompressor::EditorGroups() const
{
	return {{"Dynamics", {kThreshold, kRatio, kKnee}}, {"Timing", {kAttack, kRelease}}, {"Output", {kMakeup, kMix}}};
}


void BusCompressor::FillGraph(GraphData &graph) const
{
	// Уровень на выходе при ровном сигнале на входе: та же формула, что в обработке.
	graph.style = GraphData::Lines;
	graph.xMin = CompThresholdMin;
	graph.xMax = CompThresholdMax;
	graph.xUnit = "dB";
	graph.yMin = -60;
	graph.yMax = 12;
	graph.yUnit = "dB";
	graph.xGrid = Steps(-48, -12, 12);
	graph.yGrid = Steps(-48, 0, 12);
	constexpr int points = 241;
	const auto output = [threshold = m_threshold, knee = m_knee, mix = m_mix, makeup = m_makeup](float level, float ratio)
	{
		const float slope = 1.0f - 1.0f / ratio, over = level - threshold;
		float reduction;
		if(2.0f * over <= -knee)
			reduction = 0.0f;
		else if(2.0f * std::abs(over) < knee)
			reduction = -slope * (over + knee / 2.0f) * (over + knee / 2.0f) / (2.0f * knee);
		else
			reduction = -slope * over;
		const double gain = (1.0f - mix) + std::pow(10.0f, reduction / 20.0f) * makeup * mix;
		return level + ToDecibels(gain, -100.0f);
	};
	graph.curves[0].resize(points);
	graph.curves[1].resize(points);
	for(int i = 0; i < points; i++)
	{
		const float level = static_cast<float>(graph.xMin + (graph.xMax - graph.xMin) * i / (points - 1.0));
		graph.curves[0][i] = output(level, m_ratio);
		graph.curves[1][i] = level;
	}
	using Axis = GraphAxisControl;
	graph.controls.push_back({Axis::Linear(kThreshold, Param(kThreshold), CompThresholdMin, CompThresholdMax),
		Axis::Fixed(output(m_threshold, m_ratio)), NoParameter, true, "Threshold"});
	// The output at 0 dB decreases monotonically with ratio, as long as there is wet compression.
	if(m_threshold < -2.0f && output(0, 1) - output(0, CompRatioMax) > 0.01f)
	{
		graph.controls.push_back({Axis::Fixed(0), {kRatio, output(0, m_ratio), [output](double y)
		{
			float lo = 0, hi = 1;
			for(int i = 0; i < 20; i++)
			{
				const float mid = (lo + hi) / 2;
				(output(0, static_cast<float>(CompRatio(mid))) > y ? lo : hi) = mid;
			}
			return (lo + hi) / 2;
		}}, NoParameter, true, "Ratio"});
	}
}

std::vector<BuiltinEffect::EditorGroup> Tremolo::EditorGroups() const
{
	return {{"Modulation", {kRate, kDepth, kWave, kStereo, kSync}}};
}


const std::vector<EffectView::ParamChoice> *Tremolo::ParamChoices(PlugParamIndex param) const
{
	static const std::vector<ParamChoice> waves = {{_T("Sine"), 0}, {_T("Triangle"), 0.5f}, {_T("Pulse"), 1}};
	static const std::vector<ParamChoice> timing = {{_T("Hz"), 0}, {_T("Tempo"), 1}};
	if(param == kWave)
		return &waves;
	if(param == kSync)
		return &timing;
	return nullptr;
}


int Tremolo::ParamSteps(PlugParamIndex param) const
{
	switch(param)
	{
	case kRate: return Param(kSync) >= 0.5f ? static_cast<int>(std::size(TremoloBeats)) - 1 : 0;
	case kWave: return 2;
	case kSync: return 1;
	}
	return 0;
}


CString Tremolo::Display(PlugParamIndex param)
{
	switch(param)
	{
	case kRate: return Param(kSync) < 0.5f ? Format(_T("%.2f Hz"), Frequency()) : Format(_T("%g beats"), TremoloBeats[TremoloDivision(Param(kRate))]);
	case kStereo: return Format(_T("%.0f"), Param(kStereo) * 180);
	case kWave: return (*ParamChoices(kWave))[mpt::saturate_round<size_t>(Param(kWave) * 2)].label;
	case kSync: return Param(kSync) < 0.5f ? _T("Hz") : _T("Tempo");
	}
	return BuiltinEffect::Display(param);
}


void Tremolo::FillGraph(GraphData &graph) const
{
	const double frequency = Frequency();
	graph.style = GraphData::Lines;
	graph.xMin = 0;
	graph.xMax = graph.lockedXMax > 0 ? graph.lockedXMax : 2 / frequency;
	graph.xUnit = "s";
	graph.yMin = -0.05;
	graph.yMax = 1.05;
	graph.yGrid = {0, 0.25, 0.5, 0.75, 1};
	graph.xGrid = Steps(0, graph.xMax, graph.xMax / 4);
	graph.secondarySignal = true;
	using Axis = GraphAxisControl;
	graph.controls = {{Axis::Fixed(1.0 / frequency), Axis::Linear(kDepth, Param(kDepth), 1, 0), NoParameter, true, "Depth"}};
	for(int i = 0; i <= 320; i++)
	{
		const double phase = frequency * graph.xMax * i / 320;
		graph.curves[0].push_back(Level(phase));
		graph.curves[1].push_back(Level(phase + 0.5 * Param(kStereo)));
	}
	graph.caption.Format(_T("%.2f Hz  /  L and R amplitude"), frequency);
}


std::vector<BuiltinEffect::EditorGroup> Saturation::EditorGroups() const
{
	return {{"Shaper", {kDrive, kShape, kTone}}, {"Output", {kMix, kOutput}}};
}


CString Saturation::Display(PlugParamIndex param)
{
	const float value = Param(param);
	switch(param)
	{
	case kDrive: return Format(_T("%.1f"), Linear(value, 0, 36));
	case kTone: return value < 1 ? Hertz(Exponential(value, 500, 20000)) : CString(_T("off"));
	case kOutput: return Format(_T("%+.1f"), Linear(value, -12, 12));
	}
	return BuiltinEffect::Display(param);
}


void Saturation::FillGraph(GraphData &graph) const
{
	graph.style = GraphData::Lines;
	graph.xMin = -1;
	graph.xMax = 1;
	graph.yMin = -1.3;
	graph.yMax = 1.3;
	graph.xGrid = graph.yGrid = {-1, -0.5, 0, 0.5, 1};
	graph.caption = _T("Transfer curve  /  input to output");
	for(int i = 0; i <= 256; i++)
	{
		const double input = i / 128.0 - 1, x = input * m_drive;
		const double wet = std::lerp(std::tanh(x), std::clamp(x, -1.0, 1.0), m_shape);
		graph.curves[0].push_back(static_cast<float>(std::lerp(input, wet, m_mix) * m_output));
		graph.curves[1].push_back(static_cast<float>(input));
	}
}

#endif // MODPLUG_TRACKER

OPENMPT_NAMESPACE_END
