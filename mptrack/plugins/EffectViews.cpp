/*
 * EffectViews.cpp
 * ---------------
 * Purpose: Knob groups and graphs for the built-in effects that do not describe themselves
 *          (DirectX Media Objects, DigiBooster, SymMOD and SNES echoes).
 * Notes  : Only the plugins' public interface is used, their processing is not touched.
 *          Echoes, reverbs, distortion and gargle are drawn from what a fresh copy of the
 *          effect with the same knob values makes of a test signal.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"

#include "EffectViews.h"
#include "../../soundlib/Sndfile.h"
#include "../../soundlib/plugins/PluginManager.h"
#include "../../soundlib/plugins/dmo/Gargle.h"
#include "openmpt/fileformat_base/magic.hpp"
#include <complex>

OPENMPT_NAMESPACE_BEGIN

namespace
{
constexpr double Pi = 3.14159265358979323846;

// Свежая копия эффекта: на ней прогоняются пробные сигналы, живой эффект не трогается.
class FreshCopy
{
	SNDMIXPLUGIN m_struct;  // объявлен раньше копии: уничтожается после неё
	struct Releaser { void operator()(IMixPlugin *p) const { p->Release(); } };
	std::unique_ptr<IMixPlugin, Releaser> m_plugin;

public:
	FreshCopy(IMixPlugin &source, bool copyValues)
	{
		VSTPluginLib &lib = source.GetPluginFactory();
		if(!lib.Create)
			return;
		m_plugin.reset(lib.Create(lib, source.GetSoundFile(), m_struct));
		if(!m_plugin)
			return;
		if(copyValues)
		{
			for(PlugParamIndex i = 0; i < source.GetNumParameters(); i++)
				m_plugin->SetParameter(i, source.GetParameter(i));
			m_plugin->Resume();
		}
	}
	~FreshCopy() { m_plugin.reset(); }

	IMixPlugin *Get() const { return m_plugin.get(); }

	bool Run(const std::vector<float> &inL, const std::vector<float> &inR, std::vector<float> &outL, std::vector<float> &outR)
	{
		if(!m_plugin || !m_plugin->m_mixBuffer.Ok())
			return false;
		const size_t total = inL.size();
		outL.assign(total, 0.0f);
		outR.assign(total, 0.0f);
		std::vector<float> scratchL(MIXBUFFERSIZE), scratchR(MIXBUFFERSIZE);
		for(size_t pos = 0; pos < total;)
		{
			const uint32 count = static_cast<uint32>(std::min<size_t>(MIXBUFFERSIZE, total - pos));
			std::copy(inL.begin() + pos, inL.begin() + pos + count, m_plugin->m_mixBuffer.GetInputBuffer(0));
			std::copy(inR.begin() + pos, inR.begin() + pos + count, m_plugin->m_mixBuffer.GetInputBuffer(1));
			std::fill(scratchL.begin(), scratchL.end(), 0.0f);
			std::fill(scratchR.begin(), scratchR.end(), 0.0f);
			m_plugin->Process(scratchL.data(), scratchR.data(), count);
			std::copy(m_plugin->m_mixBuffer.GetOutputBuffer(0), m_plugin->m_mixBuffer.GetOutputBuffer(0) + count, outL.begin() + pos);
			std::copy(m_plugin->m_mixBuffer.GetOutputBuffer(1), m_plugin->m_mixBuffer.GetOutputBuffer(1) + count, outR.begin() + pos);
			pos += count;
		}
		return true;
	}
};


uint32 SampleRate(const IMixPlugin &plugin)
{
	const uint32 rate = plugin.GetSoundFile().GetSampleRate();
	return rate ? rate : 48000;
}


// Ровный шаг сетки: примерно пять делений на всю ось.
double GridStep(double span)
{
	for(double step : {0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 25.0, 50.0, 100.0, 200.0, 250.0, 500.0, 1000.0, 2000.0})
	{
		if(span / step <= 6.0)
			return step;
	}
	return span / 5.0;
}


std::vector<double> Grid(double from, double to, double step)
{
	std::vector<double> v;
	for(double x = std::ceil(from / step) * step; x <= to + step * 1e-6; x += step)
		v.push_back(std::abs(x) < step * 1e-6 ? 0.0 : x);
	return v;
}


// Наименьшее «круглое» число не меньше value.
double NiceSpan(double value, std::initializer_list<double> choices)
{
	double result = value;
	for(double c : choices)
	{
		result = c;
		if(c >= value)
			break;
	}
	return result;
}


void FrequencyAxis(EffectView::GraphData &g, double rate)
{
	g.style = EffectView::GraphData::Lines;
	g.xMin = 20;
	g.xMax = std::min(20000.0, rate / 2);
	g.xLog = true;
	g.xUnit = "Hz";
	g.yMin = -18;
	g.yMax = 18;
	g.yUnit = "dB";
	g.xGrid = {50, 100, 200, 500, 1000, 2000, 5000, 10000};
	g.yGrid = {-12, -6, 0, 6, 12};
}


// Отклик на щелчок в оба канала.
bool Impulse(IMixPlugin &plugin, double seconds, std::vector<float> &outL, std::vector<float> &outR)
{
	const size_t frames = static_cast<size_t>(seconds * SampleRate(plugin));
	std::vector<float> inL(frames, 0.0f), inR(frames, 0.0f);
	inL[0] = inR[0] = 1.0f;
	FreshCopy fresh(plugin, true);
	return fresh.Run(inL, inR, outL, outR);
}


// Повторы эха: пики отклика на щелчок, левый канал вверх, правый вниз.
void EchoGraph(IMixPlugin &plugin, EffectView::GraphData &g, double seconds)
{
	std::vector<float> outL, outR;
	if(!Impulse(plugin, seconds, outL, outR))
		return;
	const double rate = SampleRate(plugin);
	size_t last = 0;
	for(size_t i = 0; i < outL.size(); i++)
	{
		if(std::max(std::abs(outL[i]), std::abs(outR[i])) > 0.003f)
			last = i;
	}
	const double spanMs = NiceSpan(std::max(last * 1000.0 / rate * 1.08, 20.0), {20, 50, 100, 200, 250, 500, 1000, 1500, 2000, 3000, 4000, 5000, 6000, 8000});
	constexpr int bins = 200;
	for(int c = 0; c < 2; c++)
	{
		const auto &out = c ? outR : outL;
		g.curves[c].assign(bins + 1, 0.0f);
		for(size_t i = 0; i < out.size(); i++)
		{
			const double ms = i * 1000.0 / rate;
			if(ms > spanMs)
				break;
			float &bin = g.curves[c][static_cast<size_t>(std::lround(ms / spanMs * bins))];
			bin = std::max(bin, std::abs(out[i]));
		}
		for(float &peak : g.curves[c])
			peak = peak > 0.0f ? std::max(0.0f, 1.0f + 20.0f * std::log10(peak) / 54.0f) : 0.0f;
	}
	g.caption = _T("Echo level  /  log scale");
	const double span = spanMs >= 1000 ? spanMs / 1000.0 : spanMs;
	g.style = EffectView::GraphData::Stems;
	g.xMin = 0;
	g.xMax = span;
	g.xUnit = spanMs >= 1000 ? "s" : "ms";
	g.yMin = -1;
	g.yMax = 1;
	g.xGrid = Grid(GridStep(span), span, GridStep(span));
}


// Спад реверба по отклику на щелчок: кривая Шрёдера (остаток энергии) и пики.
void DecayGraph(IMixPlugin &plugin, EffectView::GraphData &g, double seconds)
{
	std::vector<float> outL, outR;
	if(!Impulse(plugin, seconds, outL, outR))
		return;
	const double rate = SampleRate(plugin);
	const size_t skip = static_cast<size_t>(rate * 0.0005);  // сухой щелчок в самом начале
	const size_t frames = outL.size();
	std::vector<double> rest(frames + 1, 0.0);
	for(size_t i = frames; i-- > 0;)
		rest[i] = rest[i + 1] + (i < skip ? 0.0 : static_cast<double>(outL[i]) * outL[i] + static_cast<double>(outR[i]) * outR[i]);
	if(!(rest[0] > 1e-20))
		return;
	const auto level = [&](size_t i) { return 10.0 * std::log10(std::max(rest[std::min(i, frames)] / rest[0], 1e-12)); };
	const auto timeAt = [&](double db) -> double
	{
		const double threshold = rest[0] * std::pow(10.0, db / 10.0);
		const auto end = rest.begin() + frames;
		const auto first = std::lower_bound(rest.begin(), end, threshold, std::greater<double>());
		return first != end ? (first - rest.begin()) / rate : -1.0;
	};
	const double t5 = timeAt(-5), t35 = timeAt(-35), t25 = timeAt(-25), t60 = timeAt(-60);
	double rt60 = -1;
	if(t5 >= 0 && t35 > t5)
		rt60 = (t35 - t5) * 2.0;
	else if(t5 >= 0 && t25 > t5)
		rt60 = (t25 - t5) * 3.0;
	const double end = t60 > 0 ? t60 : frames / rate;
	const double span = NiceSpan(std::max(end * 1.1, 0.2), {0.2, 0.5, 1, 2, 3, 4, 5, 6, 8, 10});

	constexpr int points = 300;
	g.curves[0].resize(points);
	g.curves[1].assign(points, -100.0f);
	float peak = 1e-12f;
	for(size_t i = skip; i < frames; i++)
		peak = std::max(peak, std::max(std::abs(outL[i]), std::abs(outR[i])));
	for(int p = 0; p < points; p++)
	{
		const size_t from = static_cast<size_t>(span * p / points * rate), to = static_cast<size_t>(span * (p + 1) / points * rate);
		g.curves[0][p] = static_cast<float>(level(from));
		float binPeak = 0;
		for(size_t i = std::max(from, skip); i < std::min(to, frames); i++)
			binPeak = std::max(binPeak, std::max(std::abs(outL[i]), std::abs(outR[i])));
		if(binPeak > 0)
			g.curves[1][p] = static_cast<float>(20.0 * std::log10(binPeak / peak));
	}
	g.style = EffectView::GraphData::Lines;
	g.xMin = 0;
	g.xMax = span;
	g.xUnit = "s";
	g.yMin = -66;
	g.yMax = 3;
	g.yUnit = "dB";
	g.xGrid = Grid(GridStep(span), span, GridStep(span));
	g.yGrid = Grid(-60, 0, 12);
	if(rt60 > 0)
		g.caption.Format(_T("RT60 %.2f s"), rt60);
	else
		g.caption.Format(_T("RT60 > %.1f s"), frames / rate);
}


// Пробный сигнал через копию эффекта: выход ярко, вход бледно.
void WaveGraph(IMixPlugin &plugin, EffectView::GraphData &g, const std::vector<float> &input, size_t show, bool drawInput)
{
	std::vector<float> outL, outR;
	FreshCopy fresh(plugin, true);
	if(!fresh.Run(input, input, outL, outR))
		return;
	const double rate = SampleRate(plugin);
	const size_t from = input.size() - show;
	g.curves[0].assign(outL.begin() + from, outL.end());
	if(drawInput)
		g.curves[1].assign(input.begin() + from, input.end());
	float peak = 0.0f;
	for(int c = 0; c < 2; c++)
		for(float v : g.curves[c])
			peak = std::max(peak, std::abs(v));
	const double range = NiceSpan(peak * 1.1, {0.25, 0.5, 1.0, 1.5, 2.0, 4.0, 8.0});
	g.style = EffectView::GraphData::Lines;
	g.xMin = 0;
	g.xMax = show * 1000.0 / rate;
	g.xUnit = "ms";
	g.yMin = -range;
	g.yMax = range;
	g.xGrid = Grid(GridStep(g.xMax), g.xMax, GridStep(g.xMax));
	g.yGrid = Grid(-range, range, GridStep(2 * range));
}


//////////////////////////////////////////////////////////////////////////
// Графики отдельных эффектов. Номера параметров — как в их перечислениях.

void ParamEqGraph(IMixPlugin &p, EffectView::GraphData &g)
{
	// Те же формулы, что в DMO::ParamEq::RecalculateEqParams.
	const double rate = SampleRate(p);
	const double freq = std::min(80.0 + p.GetParameter(0) * 15920.0, rate * 0.499);
	const double bandwidth = 1.0 + p.GetParameter(1) * 35.0, gain = (p.GetParameter(2) - 0.5) * 30.0;
	const double a = std::pow(10.0, gain / 40.0), w0 = 2.0 * Pi * freq / rate;
	const double alpha = std::sin(w0) * std::sinh(bandwidth * (std::log(2.0) / 24.0) * w0 / std::sin(w0));
	const double a0 = 1.0 + alpha / a;
	const double b0 = (1.0 + alpha * a) / a0, b1 = -2.0 * std::cos(w0) / a0, b2 = (1.0 - alpha * a) / a0, a1 = b1, a2 = (1.0 - alpha / a) / a0;
	FrequencyAxis(g, rate);
	constexpr int points = 400;
	g.curves[0].resize(points);
	for(int i = 0; i < points; i++)
	{
		const double f = g.xMin * std::pow(g.xMax / g.xMin, i / (points - 1.0)), w = 2.0 * Pi * f / rate;
		const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
		const double nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2);
		const double dr = 1 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
		g.curves[0][i] = static_cast<float>(10.0 * std::log10(std::max((nr * nr + ni * ni) / std::max(dr * dr + di * di, 1e-30), 1e-12)));
	}
	using Axis = EffectView::GraphAxisControl;
	auto center = Axis::Linear(0, p.GetParameter(0), 80.0, 16000.0);
	center.position = freq;
	g.controls = {{center, Axis::Linear(2, p.GetParameter(2), -15.0, 15.0), 1}};
	const double halfWidth = std::exp2(bandwidth / 24);
	const auto edge = [=](bool upper)
	{
		return Axis{1, upper ? freq * halfWidth : freq / halfWidth, [=](double position)
		{
			const double ratio = std::max(1e-9, position / freq);
			const double semitones = (upper ? 24 : -24) * std::log2(ratio);
			return static_cast<float>((semitones - 1.0) / 35.0);
		}};
	};
	const double edgeLevel = std::abs(gain) < 5.0 ? -6.0 : gain / 2.0;
	g.controls.push_back({edge(false), Axis::Fixed(edgeLevel), EffectView::NoParameter, true, "Bandwidth", EffectView::GraphControl::Neutral});
	g.controls.push_back({edge(true), Axis::Fixed(edgeLevel), EffectView::NoParameter, true, "Bandwidth", EffectView::GraphControl::Neutral});
	g.caption.Format(_T("Single band  |  %.0f Hz  /  %.1f st"), freq, bandwidth);
}


void I3DL2PreviewGraph(IMixPlugin &plugin, EffectView::GraphData &g)
{
	// Plot only the interval that is actually measured. The preset decay is independent of this preview window.
	constexpr double span = 1.5;
	std::vector<float> left, right;
	if(!Impulse(plugin, span, left, right) || left.empty())
		return;
	const size_t skip = static_cast<size_t>(SampleRate(plugin) * 0.0005);
	constexpr size_t bins = 150;
	std::array<double, bins> rms{}, peak{};
	for(size_t bin = 0; bin < bins; bin++)
	{
		const size_t from = bin * left.size() / bins, to = (bin + 1) * left.size() / bins;
		for(size_t i = std::max(from, skip); i < to; i++)
		{
			const double value = (left[i] * left[i] + right[i] * right[i]) * 0.5;
			rms[bin] += value;
			peak[bin] = std::max(peak[bin], value);
		}
		rms[bin] /= std::max<size_t>(to - from, 1);
	}
	const double reference = *std::max_element(rms.begin(), rms.end());
	g.style = EffectView::GraphData::Lines;
	g.xMin = 0;
	g.xMax = span;
	g.xUnit = "s";
	g.yMin = -64;
	g.yMax = 18;
	g.yUnit = "dB";
	g.xGrid = {0.25, 0.5, 0.75, 1, 1.25, 1.5};
	g.yGrid = Grid(-60, 12, 12);
	for(size_t bin = 0; bin < bins; bin++)
	{
		const auto level = [&](double value) { return static_cast<float>(10 * std::log10(std::max(value / std::max(reference, 1e-20), 1e-9))); };
		g.curves[0].push_back(level(rms[bin]));
		g.curves[1].push_back(level(peak[bin]));
	}
	g.caption.Format(_T("Measured 1.5 s  |  Decay setting %.2f s"), 0.1 + 19.9 * plugin.GetParameter(3));
}


void CompressorGraph(IMixPlugin &p, EffectView::GraphData &g)
{
	// Ровный сигнал: выше порога рост делится на степень сжатия, затем общий уровень.
	const double gain = -60.0 + p.GetParameter(0) * 120.0, threshold = -60.0 + p.GetParameter(3) * 60.0, ratio = 1.0 + p.GetParameter(4) * 99.0;
	const double top = threshold - threshold / ratio + gain;
	g.style = EffectView::GraphData::Lines;
	g.xMin = -60;
	g.xMax = 0;
	g.xUnit = "dB";
	g.yMin = std::min(-60.0, -60.0 + gain);
	g.yMax = std::max(12.0, top + 3.0);
	g.yUnit = "dB";
	g.xGrid = Grid(-48, -12, 12);
	g.yGrid = Grid(g.yMin, g.yMax, GridStep(g.yMax - g.yMin));
	constexpr int points = 241;
	g.curves[0].resize(points);
	g.curves[1].resize(points);
	for(int i = 0; i < points; i++)
	{
		const double in = -60.0 + 60.0 * i / (points - 1.0);
		const double over = std::max(0.0, in - threshold);
		g.curves[0][i] = static_cast<float>(in - over * (1.0 - 1.0 / ratio) + gain);
		g.curves[1][i] = static_cast<float>(in);
	}
	using Axis = EffectView::GraphAxisControl;
	g.controls.push_back({Axis::Linear(3, p.GetParameter(3), -60, 0), Axis::Fixed(threshold + gain), 4, true, "Threshold"});
	if(threshold < -2.0)
	{
		g.controls.push_back({Axis::Fixed(0), {4, top, [=](double output)
		{
			const double rise = std::clamp(output - threshold - gain, -threshold / 100.0, -threshold);
			return static_cast<float>((-threshold / rise - 1.0) / 99.0);
		}}, EffectView::NoParameter, true, "Ratio"});
	}
	g.caption.Format(_T("%.1f dB  /  %.1f:1"), threshold, ratio);
}


void DistortionGraph(IMixPlugin &p, EffectView::GraphData &g)
{
	// Синус 220 Гц: три периода, чтобы фильтры вошли в режим, показаны два последних.
	const double rate = SampleRate(p);
	const size_t period = static_cast<size_t>(rate / 220.0);
	std::vector<float> input(period * 3);
	for(size_t i = 0; i < input.size(); i++)
		input[i] = static_cast<float>(0.5 * std::sin(2.0 * Pi * i / period));
	WaveGraph(p, g, input, period * 2, true);
	g.caption = _T("220 Hz test  /  input and output");
}


void GargleGraph(IMixPlugin &p, EffectView::GraphData &g)
{
	const double rate = SampleRate(p);
	const double hz = std::round(p.GetParameter(0) * 999.0) + 1.0;
	const int period = std::max(static_cast<int>(rate / hz), 2), half = period / 2;
	const auto &effect = static_cast<const DMO::Gargle &>(p);
	const bool legacy = effect.UsesLegacyEngine(), triangle = p.GetParameter(1) < 1.0f;
	const double periodMs = legacy ? 1000.0 * period / rate : 1000.0 / hz;
	const double stereo = 0.5 * p.GetParameter(DMO::Gargle::kGargleStereo);
	g.secondarySignal = !legacy && stereo > 0;
	g.style = EffectView::GraphData::Lines;
	g.xMin = 0;
	g.xMax = g.lockedXMax > 0 ? g.lockedXMax : 2.0 * periodMs;
	g.xUnit = "ms";
	g.yMin = -0.1;
	g.yMax = 1.1;
	g.yGrid = {0, 0.5, 1};
	g.xGrid = Grid(GridStep(g.xMax), g.xMax, GridStep(g.xMax));
	using Axis = EffectView::GraphAxisControl;
	g.controls = {{{0, periodMs * 0.5, [](double ms) {
		return static_cast<float>((500 / std::max(0.5, ms) - 1) / 999);
	}}, Axis::Fixed(legacy ? 1 : effect.ModulationLevel(0.5)), EffectView::NoParameter, true, "Rate"}};
	if(!legacy)
	{
		const auto depth = DMO::Gargle::kGargleDepth;
		g.controls.push_back({Axis::Fixed(periodMs), Axis::Linear(depth, p.GetParameter(depth), 1, 0), EffectView::NoParameter, true, "Depth"});
	}
	for(int i = 0; i <= 400; i++)
	{
		const double ms = g.xMax * i / 400;
		if(legacy)
		{
			const int sample = static_cast<int>(ms * rate / 1000) % period;
			g.curves[0].push_back(triangle ? static_cast<float>(sample < half ? sample : period - sample) / half : (sample < half ? 1.0f : 0.0f));
		} else
		{
			g.curves[0].push_back(effect.ModulationLevel(ms / periodMs));
			if(g.secondarySignal)
				g.curves[1].push_back(effect.ModulationLevel(ms / periodMs + stereo));
		}
	}
	g.caption.Format(_T("%.0f Hz  /  %s"), hz, legacy ? _T("Legacy") : _T("Amplitude modulation"));
}


// Задержка хоруса или флэнжера во времени: левый ярко, правый бледно.
void ModulationGraph(IMixPlugin &p, EffectView::GraphData &g, bool flanger)
{
	const int depthIndex = flanger ? 3 : 1, waveIndex = flanger ? 1 : 3;
	const double base = p.GetParameter(6) * (flanger ? 4.0 : 20.0);
	const double delay = base + 2000.0 / SampleRate(p), depth = p.GetParameter(depthIndex), hz = p.GetParameter(2) * 10.0;
	const bool triangle = p.GetParameter(waveIndex) < 1.0f;  // The compatibility oscillator labelled Square produces a triangle delay.
	const int phase = mpt::saturate_round<int>(p.GetParameter(4) * 4.0f);
	const double seconds = hz > 0.01 ? 2.0 / hz : 1.0;
	const auto wave = [&](double t)
	{
		const double x = t - std::floor(t);
		return triangle ? std::abs(2.0 * x - 2.0 * std::floor(x + 0.5)) * 2.0 - 1.0 : std::sin(2.0 * Pi * x);
	};
	constexpr int points = 300;
	for(int c = 0; c < 2; c++)
	{
		g.curves[c].resize(points);
		for(int i = 0; i < points; i++)
		{
			const double t = seconds * i / (points - 1.0) * hz + ((c && phase % 2) ? 0.25 : 0.0);
			const double sign = (c ? phase < 2 : phase == 4) ? -1.0 : 1.0;
			g.curves[c][i] = static_cast<float>(delay + sign * 0.5 * base * depth * wave(t));
		}
	}
	const bool ms = seconds < 1.0;
	g.style = EffectView::GraphData::Lines;
	g.xMin = 0;
	g.xMax = ms ? seconds * 1000.0 : seconds;
	g.xUnit = ms ? "ms" : "s";
	g.yMin = 0;
	g.yMax = std::max(delay * 1.6, 0.5);
	g.yUnit = "ms";
	g.secondarySignal = true;
	g.xGrid = Grid(GridStep(g.xMax), g.xMax, GridStep(g.xMax));
	g.yGrid = Grid(GridStep(g.yMax), g.yMax, GridStep(g.yMax));
	g.caption.Format(_T("Delay  %.2f-%.2f ms  |  %.2f Hz"), delay - 0.5 * base * depth, delay + 0.5 * base * depth, hz);
}


// Frequency response at the two extremes of the modulated delay, with the LFO held still.
void ModulationResponse(IMixPlugin &p, EffectView::GraphData &g, bool flanger)
{
	const double rate = SampleRate(p), base = p.GetParameter(6) * (flanger ? 4.0 : 20.0) * rate / 1000.0;
	const double depth = 0.5 * base * p.GetParameter(flanger ? 3 : 1), mix = p.GetParameter(0), feedback = (2.0 * p.GetParameter(5) - 1.0) * 0.99;
	FrequencyAxis(g, rate);
	g.yMin = -36;
	g.yMax = 24;
	g.yGrid = {-36, -24, -12, 0, 12, 24};
	g.secondarySignal = true;
	g.caption = _T("Response at min. / max. delay");
	constexpr int count = 360;
	const double feedbackTap = std::floor(base + 2.0);
	const double halfBand = std::exp2(1.0 / 24);  // Average power over 1/12 octave, so dense comb teeth remain readable.
	for(int side = 0; side < 2; side++)
	{
		const double samples = base + 2.0 + (side ? depth : -depth);
		const double integral = std::floor(samples), fraction = samples - integral;
		for(int i = 0; i < count; i++)
		{
			const double hz = g.xMin * std::pow(g.xMax / g.xMin, i / (count - 1.0));
			const double low = hz / halfBand, high = std::min(hz * halfBand, rate * 0.5);
			const int measurements = std::clamp(static_cast<int>(4 * (high - low) * samples / rate), 3, 48);
			double energy = 0;
			for(int j = 0; j < measurements; j++)
			{
				const double w = 2 * Pi * std::lerp(low, high, (j + 0.5) / measurements) / rate;
				const auto tap = [&](double delay) { return std::polar(1.0, -w * delay); };
				const auto wet = ((1 - fraction) * tap(integral) + fraction * tap(integral + 1)) / (1.0 - feedback * tap(feedbackTap));
				const auto dry = tap(flanger ? 1.0 : 0.0);
				energy += std::norm((1.0 - mix) * dry + mix * wet);
			}
			g.curves[side].push_back(static_cast<float>(10 * std::log10(std::max(1e-8, energy / measurements))));
		}
	}
}


//////////////////////////////////////////////////////////////////////////
// Вид по таблице: группы, ступени, ручки от середины и функция графика.

class TableView final : public EffectView
{
public:
	using GraphFunc = std::function<void(IMixPlugin &, GraphData &)>;

	TableView(IMixPlugin &plugin, std::vector<EditorGroup> groups, GraphFunc graph)
		: m_plugin(plugin), m_groups(std::move(groups)), m_graph(std::move(graph))
	{
		FreshCopy fresh(plugin, false);
		if(fresh.Get())
		{
			for(PlugParamIndex i = 0; i < fresh.Get()->GetNumParameters(); i++)
				m_defaults.push_back(fresh.Get()->GetParameter(i));
		}
	}

	TableView &Steps(std::initializer_list<PlugParamIndex> params, int steps)
	{
		for(PlugParamIndex p : params)
			m_steps[p] = steps;
		return *this;
	}
	TableView &Names(std::initializer_list<std::pair<PlugParamIndex, const char *>> names)
	{
		for(const auto &[p, name] : names)
			m_names[p] = name;
		return *this;
	}
	TableView &Bipolar(std::initializer_list<PlugParamIndex> params)
	{
		m_bipolar.insert(m_bipolar.end(), params);
		return *this;
	}

	TableView &Response(GraphFunc response) { m_response = std::move(response); return *this; }
	TableView &Deferred(uint32 delay) { m_delay = delay; return *this; }
	TableView &Choices(PlugParamIndex param, std::initializer_list<ParamChoice> choices)
	{
		m_choices[param] = choices;
		return *this;
	}

	bool HasControlGraph() const override { return static_cast<bool>(m_response); }
	void FillControlGraph(GraphData &graph) const override { if(m_response) m_response(m_plugin, graph); }
	uint32 GraphRefreshDelay() const override { return m_delay; }
	const std::vector<ParamChoice> *ParamChoices(PlugParamIndex param) const override
	{
		const auto it = m_choices.find(param);
		return it != m_choices.end() ? &it->second : nullptr;
	}
	std::vector<EditorGroup> EditorGroups() const override { return m_groups; }
	void FillGraph(GraphData &graph) const override { if(m_graph) m_graph(m_plugin, graph); }
	int ParamSteps(PlugParamIndex param) const override
	{
		const auto it = m_steps.find(param);
		return it != m_steps.end() ? it->second : 0;
	}
	bool IsBipolar(PlugParamIndex param) const override { return std::find(m_bipolar.begin(), m_bipolar.end(), param) != m_bipolar.end(); }
	bool FollowsTempo() const override { return m_followsTempo; }
	TableView &Tempo() { m_followsTempo = true; return *this; }
	float DefaultValue(PlugParamIndex param) const override { return param < m_defaults.size() ? m_defaults[param] : 0.0f; }
	const char *ParamName(PlugParamIndex param) const override
	{
		const auto it = m_names.find(param);
		return it != m_names.end() ? it->second : nullptr;
	}

private:
	IMixPlugin &m_plugin;
	std::vector<EditorGroup> m_groups;
	GraphFunc m_graph, m_response;
	std::map<PlugParamIndex, std::vector<ParamChoice>> m_choices;
	uint32 m_delay = 0;
	std::map<PlugParamIndex, int> m_steps;
	std::map<PlugParamIndex, const char *> m_names;
	std::vector<PlugParamIndex> m_bipolar;
	std::vector<float> m_defaults;
	bool m_followsTempo = false;
};


std::vector<PlugParamIndex> Range(PlugParamIndex from, PlugParamIndex to)
{
	std::vector<PlugParamIndex> v;
	for(PlugParamIndex i = from; i <= to; i++)
		v.push_back(i);
	return v;
}

} // namespace


std::unique_ptr<EffectView> MakeEffectView(IMixPlugin &plugin)
{
	const VSTPluginLib &lib = plugin.GetPluginFactory();
	if(!lib.isBuiltIn)
		return nullptr;
	const auto is = [&](int32 id1, int32 id2) { return lib.pluginId1 == id1 && lib.pluginId2 == id2; };
	const auto make = [&](std::vector<EffectView::EditorGroup> groups, TableView::GraphFunc graph) { return std::make_unique<TableView>(plugin, std::move(groups), std::move(graph)); };

	if(lib.pluginId1 == kDmoMagic)
	{
		switch(static_cast<uint32>(lib.pluginId2))
		{
		case 0xEFE6629C:  // Chorus: WetDry, Depth, Frequency, WaveShape, Phase, Feedback, Delay
		{
			auto view = make({{"LFO", {3, 2, 1, 4}}, {"Delay", {6, 5}}, {"Mix", {0}}}, [](IMixPlugin &p, EffectView::GraphData &g) { ModulationGraph(p, g, false); });
			view->Steps({3}, 1).Steps({4}, 4).Bipolar({5}).Names({{0, "Mix"}, {3, "Wave"}})
				.Choices(3, {{_T("Triangle"), 0}, {_T("Sine"), 1}})
				.Response([](IMixPlugin &p, EffectView::GraphData &g) { ModulationResponse(p, g, false); });
			return view;
		}
		case 0xEFCA3D92:  // Flanger: WetDry, WaveShape, Frequency, Depth, Phase, Feedback, Delay
		{
			auto view = make({{"LFO", {1, 2, 3, 4}}, {"Delay", {6, 5}}, {"Mix", {0}}}, [](IMixPlugin &p, EffectView::GraphData &g) { ModulationGraph(p, g, true); });
			view->Steps({1}, 1).Steps({4}, 4).Bipolar({5}).Names({{0, "Mix"}, {1, "Wave"}})
				.Choices(1, {{_T("Triangle"), 0}, {_T("Sine"), 1}})
				.Response([](IMixPlugin &p, EffectView::GraphData &g) { ModulationResponse(p, g, true); });
			return view;
		}
		case 0xEF011F79:  // Compressor: Gain, Attack, Release, Threshold, Ratio, Predelay
		{
			auto view = make({{"Dynamics", {3, 4}}, {"Timing", {1, 2, 5}}, {"Output", {0}}}, CompressorGraph);
			view->Bipolar({0});
			return view;
		}
		case 0xEF114C90:  // Distortion: Gain, Edge, PreLowpassCutoff, PostEQCenterFrequency, PostEQBandwidth
		{
			auto view = make({{"Drive", {1, 2}}, {"Post EQ", {3, 4, 5, 8}}, {"Output", {6, 0}}, {"Sound", {7}}}, DistortionGraph);
			view->Names({{2, "Pre Lowpass"}, {3, "Center"}, {4, "Bandwidth"}}).Bipolar({5, 8}).Steps({7}, 1)
				.Choices(7, {{_T("Wide"), 0}, {_T("Legacy"), 1}});
			return view;
		}
		case 0xEF3E932C:  // Echo: WetDry, Feedback, LeftDelay, RightDelay, PanDelay
		{
			auto view = make({{"Delay", {2, 3, 4}}, {"Repeats", {1}}, {"Mix", {0}}}, [](IMixPlugin &p, EffectView::GraphData &g) { EchoGraph(p, g, 6.0); });
			view->Deferred(100).Steps({4}, 1).Names({{0, "Mix"}, {2, "Left"}, {3, "Right"}, {4, "Pan Delay"}});
			return view;
		}
		case 0xDAFD8210:  // Gargle: Rate, WaveShape
		{
			using G = DMO::Gargle;
			auto view = make({{"Modulation", {G::kGargleRate, G::kGargleDepth, G::kGargleWaveShape, G::kGargleStereo}},
				{"Pulse", {G::kGargleDuty, G::kGargleSmooth}}, {"Sound", {G::kGargleEngine}}}, GargleGraph);
			view->Steps({G::kGargleRate}, 999).Steps({G::kGargleWaveShape}, 2).Steps({G::kGargleEngine}, 1)
				.Choices(G::kGargleWaveShape, {{_T("Triangle"), 0}, {_T("Sine"), 0.5f}, {_T("Pulse"), 1}})
				.Choices(G::kGargleEngine, {{_T("Soft"), 0}, {_T("Legacy"), 1}});
			return view;
		}
		case 0x120CED89:  // ParamEq: Center, Bandwidth, Gain
		{
			auto view = make({{"Band", {0, 1, 2}}}, ParamEqGraph);
			view->Bipolar({2}).Names({{1, "Width"}});
			return view;
		}
		case 0x87FC0268:  // WavesReverb: InGain, ReverbMix, ReverbTime, HighFreqRTRatio
		{
			auto view = make({{"Reverb", {2, 3}}, {"Levels", {0, 1}}}, [](IMixPlugin &p, EffectView::GraphData &g)
				{ DecayGraph(p, g, std::min(0.3 + p.GetParameter(2) * 3.0 * 1.6, 5.5)); });
			view->Deferred(130).Names({{0, "In Gain"}, {1, "Reverb Mix"}, {2, "Time"}, {3, "HF Ratio"}});
			return view;
		}
		case 0xEF985E71:  // I3DL2Reverb
		{
			auto view = make({{"Room", {0, 1, 2}}, {"Decay", {3, 4, 11}}, {"Early", {5, 6}}, {"Late", {7, 8, 9, 10}}, {"Quality", {12}}}, I3DL2PreviewGraph);
			view->Deferred(150).Steps({12}, 3).Names({{1, "Room HF"}, {2, "Rolloff"}, {3, "Time"}, {4, "HF Ratio"}, {5, "Level"}, {6, "Delay"}, {7, "Level"}, {8, "Delay"}, {11, "HF Ref"}});
			return view;
		}
		}
		return nullptr;
	}
	if(is(static_cast<int32>(MagicLE("DBM0")), static_cast<int32>(MagicLE("Echo"))))  // Delay, Feedback, Mix, Cross
	{
		auto view = make({{"Echo", {0, 1, 3}}, {"Mix", {2}}}, [](IMixPlugin &p, EffectView::GraphData &g) { EchoGraph(p, g, 4.0); });
		view->Deferred(100).Steps({0, 1, 2, 3}, 255).Names({{2, "Mix"}, {3, "Cross"}});
		return view;
	}
	if(is(static_cast<int32>(MagicLE("SymM")), static_cast<int32>(MagicLE("Echo"))))  // Type, Delay, Feedback
	{
		auto view = make({{"Echo", {0, 1, 2}}}, [](IMixPlugin &p, EffectView::GraphData &g) { EchoGraph(p, g, 4.0); });
		view->Steps({0, 1, 2}, 127).Tempo().Deferred(100)
			.Choices(0, {{_T("Off"), 0}, {_T("Normal"), 1.0f / 127}, {_T("Cross"), 2.0f / 127}, {_T("Cross 2"), 3.0f / 127}, {_T("Center"), 4.0f / 127}});
		return view;
	}
	if(is(static_cast<int32>(MagicLE("SNES")), static_cast<int32>(MagicLE("Echo"))))  // Delay, Feedback, Volume L/R, Master L/R, Filter 0-7
	{
		auto view = make({{"Echo", {0, 1}}, {"Levels", {2, 3, 4, 5}}, {"FIR filter", Range(6, 13)}}, [](IMixPlugin &p, EffectView::GraphData &g) { EchoGraph(p, g, 3.0); });
		view->Deferred(100).Steps({0}, 15).Steps({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}, 255).Bipolar({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13})
			.Names({{2, "Echo L"}, {3, "Echo R"}, {4, "Dry L"}, {5, "Dry R"}});
		return view;
	}
	return nullptr;
}

OPENMPT_NAMESPACE_END
