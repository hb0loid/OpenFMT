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
#include "openmpt/fileformat_base/magic.hpp"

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
		}
		m_plugin->Resume();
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
	}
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
		for(size_t i = 0; i < frames; i++)
		{
			if(level(i) <= db)
				return i / rate;
		}
		return -1.0;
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
	g.caption.Format(_T("%.0f Hz, %.1f semitones"), freq, bandwidth);
}


void CompressorGraph(IMixPlugin &p, EffectView::GraphData &g)
{
	// Ровный сигнал: выше порога рост делится на степень сжатия, затем общий уровень.
	const double gain = -60.0 + p.GetParameter(0) * 120.0, threshold = -60.0 + p.GetParameter(3) * 60.0, ratio = 1.0 + p.GetParameter(4) * 99.0;
	g.style = EffectView::GraphData::Lines;
	g.xMin = -60;
	g.xMax = 0;
	g.xUnit = "dB";
	g.yMin = -60;
	g.yMax = 12;
	g.yUnit = "dB";
	g.xGrid = Grid(-48, -12, 12);
	g.yGrid = Grid(-48, 0, 12);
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
	g.caption.Format(_T("%.1f dB, %.1f:1"), threshold, ratio);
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
}


void GargleGraph(IMixPlugin &p, EffectView::GraphData &g)
{
	// Ровный сигнал на входе: на выходе видна сама модуляция громкости.
	const double rate = SampleRate(p);
	const double hz = std::round(std::clamp(p.GetParameter(0), 0.0f, 1.0f) * 999.0) + 1.0;
	const size_t period = std::max<size_t>(static_cast<size_t>(rate / hz), 2);
	std::vector<float> input(period * 2, 1.0f);
	WaveGraph(p, g, input, period * 2, false);
	g.yMin = -0.1;
	g.yMax = 1.1;
	g.yGrid = {0, 0.5, 1};
	g.caption.Format(_T("%.0f Hz"), hz);
}


// Задержка хоруса или флэнжера во времени: левый ярко, правый бледно.
void ModulationGraph(IMixPlugin &p, EffectView::GraphData &g, bool flanger)
{
	const int depthIndex = flanger ? 3 : 1, waveIndex = flanger ? 1 : 3;
	const double delay = p.GetParameter(6) * (flanger ? 4.0 : 20.0), depth = p.GetParameter(depthIndex), hz = p.GetParameter(2) * 10.0;
	const bool triangle = p.GetParameter(waveIndex) < 1.0f;
	const double phase = (mpt::saturate_round<int>(p.GetParameter(4) * 4.0f) - 2) * 0.25;  // доля периода
	const double seconds = hz > 0.01 ? 2.0 / hz : 1.0;
	const auto wave = [&](double t)
	{
		const double x = t - std::floor(t);
		return triangle ? (x < 0.5 ? 4.0 * x - 1.0 : 3.0 - 4.0 * x) : std::sin(2.0 * Pi * x);
	};
	constexpr int points = 300;
	for(int c = 0; c < 2; c++)
	{
		g.curves[c].resize(points);
		for(int i = 0; i < points; i++)
		{
			const double t = seconds * i / (points - 1.0) * hz + (c ? phase : 0.0);
			g.curves[c][i] = static_cast<float>(delay * (1.0 + 0.5 * depth * wave(t)));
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
	g.caption.Format(_T("LFO %.2f Hz"), hz);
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
	GraphFunc m_graph;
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
			view->Steps({3}, 1).Steps({4}, 4).Bipolar({5}).Names({{0, "Mix"}, {3, "Wave"}});
			return view;
		}
		case 0xEFCA3D92:  // Flanger: WetDry, WaveShape, Frequency, Depth, Phase, Feedback, Delay
		{
			auto view = make({{"LFO", {1, 2, 3, 4}}, {"Delay", {6, 5}}, {"Mix", {0}}}, [](IMixPlugin &p, EffectView::GraphData &g) { ModulationGraph(p, g, true); });
			view->Steps({1}, 1).Steps({4}, 4).Bipolar({5}).Names({{0, "Mix"}, {1, "Wave"}});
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
			auto view = make({{"Drive", {1, 2}}, {"Post EQ", {3, 4}}, {"Output", {0}}}, DistortionGraph);
			view->Names({{2, "Pre Lowpass"}, {3, "Center"}, {4, "Bandwidth"}});
			return view;
		}
		case 0xEF3E932C:  // Echo: WetDry, Feedback, LeftDelay, RightDelay, PanDelay
		{
			auto view = make({{"Delay", {2, 3, 4}}, {"Repeats", {1}}, {"Mix", {0}}}, [](IMixPlugin &p, EffectView::GraphData &g) { EchoGraph(p, g, 6.0); });
			view->Steps({4}, 1).Names({{0, "Mix"}, {2, "Left"}, {3, "Right"}, {4, "Pan Delay"}});
			return view;
		}
		case 0xDAFD8210:  // Gargle: Rate, WaveShape
		{
			auto view = make({{"Modulation", {0, 1}}}, GargleGraph);
			view->Steps({1}, 1).Names({{1, "Wave"}});
			return view;
		}
		case 0x120CED89:  // ParamEq: Center, Bandwidth, Gain
		{
			auto view = make({{"Band", {0, 1, 2}}}, ParamEqGraph);
			view->Bipolar({2});
			return view;
		}
		case 0x87FC0268:  // WavesReverb: InGain, ReverbMix, ReverbTime, HighFreqRTRatio
		{
			auto view = make({{"Reverb", {2, 3}}, {"Levels", {0, 1}}}, [](IMixPlugin &p, EffectView::GraphData &g)
				{ DecayGraph(p, g, std::min(0.3 + p.GetParameter(2) * 3.0 * 1.6, 5.5)); });
			view->Names({{0, "In Gain"}, {1, "Reverb Mix"}, {2, "Time"}, {3, "HF Ratio"}});
			return view;
		}
		case 0xEF985E71:  // I3DL2Reverb
		{
			auto view = make({{"Room", {0, 1, 2}}, {"Decay", {3, 4, 11}}, {"Early", {5, 6}}, {"Late", {7, 8, 9, 10}}, {"Quality", {12}}}, [](IMixPlugin &p, EffectView::GraphData &g)
				{ DecayGraph(p, g, std::min(0.6 + (0.1 + p.GetParameter(3) * 19.9) * 1.3, 6.0)); });
			view->Steps({12}, 3).Names({{1, "Room HF"}, {2, "Rolloff"}, {3, "Time"}, {4, "HF Ratio"}, {5, "Level"}, {6, "Delay"}, {7, "Level"}, {8, "Delay"}, {11, "HF Ref"}});
			return view;
		}
		}
		return nullptr;
	}
	if(is(static_cast<int32>(MagicLE("DBM0")), static_cast<int32>(MagicLE("Echo"))))  // Delay, Feedback, Mix, Cross
	{
		auto view = make({{"Echo", {0, 1, 3}}, {"Mix", {2}}}, [](IMixPlugin &p, EffectView::GraphData &g) { EchoGraph(p, g, 4.0); });
		view->Steps({0, 1, 2, 3}, 255).Names({{2, "Mix"}, {3, "Cross"}});
		return view;
	}
	if(is(static_cast<int32>(MagicLE("SymM")), static_cast<int32>(MagicLE("Echo"))))  // Type, Delay, Feedback
	{
		auto view = make({{"Echo", {0, 1, 2}}}, [](IMixPlugin &p, EffectView::GraphData &g) { EchoGraph(p, g, 4.0); });
		view->Steps({0, 1, 2}, 127).Tempo();  // задержка в тиках
		return view;
	}
	if(is(static_cast<int32>(MagicLE("SNES")), static_cast<int32>(MagicLE("Echo"))))  // Delay, Feedback, Volume L/R, Master L/R, Filter 0-7
	{
		auto view = make({{"Echo", {0, 1}}, {"Levels", {2, 3, 4, 5}}, {"FIR filter", Range(6, 13)}}, [](IMixPlugin &p, EffectView::GraphData &g) { EchoGraph(p, g, 3.0); });
		view->Steps({0}, 15).Steps({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}, 255).Bipolar({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13})
			.Names({{2, "Echo L"}, {3, "Echo R"}, {4, "Dry L"}, {5, "Dry R"}});
		return view;
	}
	return nullptr;
}

OPENMPT_NAMESPACE_END
