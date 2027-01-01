/*
 * ReverbCore.cpp
 * --------------
 * Purpose: Sound of the Room Reverb effect, independent of the plugin plumbing.
 * Notes  : See ReverbCore.h for the signal flow.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"

#include "ReverbCore.h"

#include <algorithm>
#include <cmath>

OPENMPT_NAMESPACE_BEGIN

namespace
{
constexpr double Pi = 3.14159265358979323846;
constexpr double SpeedOfSound = 343.0;

struct SpaceShape
{
	double lineMin, lineMax;  // длины линий, мс
	double diffusion;         // растяжка рассеивателя, мс
	double dims[3];           // ширина, глубина, высота, м; у пластины нет
	double earlyLoss;         // сколько остаётся после одной стены
	double earlyTone;         // Гц, верх ранних отражений
};
constexpr SpaceShape Shapes[] =
{
	{17, 53, 26, {5.3, 6.7, 2.9}, 0.78, 9000},
	{24, 71, 38, {8.1, 11.3, 4.7}, 0.84, 8000},
	{37, 101, 60, {19.7, 31.1, 11.9}, 0.82, 7000},
	{53, 149, 95, {27.1, 53.3, 23.3}, 0.84, 5500},
	{14, 47, 20, {0, 0, 0}, 0.9, 16000},
};
static_assert(std::size(Shapes) == static_cast<size_t>(ReverbCore::Space::Count));

constexpr double MaxSize = 2.5, MaxLineMs = 149 * 1.1 * MaxSize, MaxDiffusionMs = 95, MaxEarly = 0.3;
constexpr double StepShare[3] = {0.16, 0.3, 0.54};

// Знаки, с которыми линии попадают в левый и правый выход. Взяты так, чтобы ни одна строка матрицы не выделялась
// (тогда повторы линий в хвосте слышны меньше всего), а каналы между собой не были связаны.
constexpr float OutSign[2][16] =
{
	{1, 1, 1, -1, 1, 1, 1, -1, 1, 1, 1, -1, -1, -1, -1, 1},
	{1, -1, 1, 1, -1, 1, -1, -1, 1, -1, 1, 1, 1, -1, 1, 1},
};

// Одинаковая на всех машинах «случайность».
struct Random
{
	uint32_t state;
	double Next()
	{
		state = state * 1664525u + 1013904223u;
		return (state >> 8) / 16777216.0;
	}
};

inline float ReadCubic(const float *data, uint32_t mask, uint32_t pos, float delay)
{
	const uint32_t whole = static_cast<uint32_t>(delay);
	const float f = delay - static_cast<float>(whole);
	const float a = data[(pos - whole + 1) & mask], b = data[(pos - whole) & mask], c = data[(pos - whole - 1) & mask], d = data[(pos - whole - 2) & mask];
	return b + 0.5f * f * (c - a + f * (2.0f * a - 5.0f * b + 4.0f * c - d + f * (3.0f * (b - c) + d - a)));
}

inline double GainFor(double seconds, double decay) { return std::pow(10.0, -3.0 * seconds / decay); }
}


void ReverbCore::Ring::Resize(double samples)
{
	uint32_t size = 64;
	while(size < samples + 8)
		size *= 2;
	data.assign(size, 0.0f);
	mask = size - 1;
}


bool ReverbCore::Layout::operator==(const Layout &other) const
{
	for(int side = 0; side < 2; side++)
		for(int i = 0; i < MaxTaps; i++)
			for(int ear = 0; ear < 2; ear++)
				if(taps[side][i].delay[ear] != other.taps[side][i].delay[ear] || taps[side][i].gain[ear] != other.taps[side][i].gain[ear])
					return false;
	return diffuser == other.diffuser;
}


// Фильтр переменного состояния (Simper).
void ReverbCore::Filter::Set(double freq, double rate)
{
	const double g = std::tan(Pi * std::clamp(freq, 5.0, rate * 0.45) / rate);
	const double first = 1.0 / (1.0 + g * (g + k));
	next[0] = static_cast<float>(first);
	next[1] = static_cast<float>(g * first);
	next[2] = static_cast<float>(g * g * first);
}


void ReverbCore::Filter::Run(int c, float x, float &low, float &high)
{
	const float v3 = x - s2[c];
	const float v1 = a[0] * s1[c] + a[1] * v3;
	low = s2[c] + a[1] * s1[c] + a[2] * v3;
	high = x - k * v1 - low;
	s1[c] = 2.0f * v1 - s1[c];
	s2[c] = 2.0f * low - s2[c];
}


ReverbCore::Layout ReverbCore::MakeLayout(const Settings &s) const
{
	const auto &shape = Shapes[static_cast<size_t>(s.space)];
	Layout layout;
	Random random{static_cast<uint32_t>(s.space) * 7919u + 17u};
	for(int step = 0; step < Steps; step++)
	{
		const double length = shape.diffusion * StepShare[step] * std::sqrt(s.size) / 1000.0 * m_rate;
		for(int i = 0; i < Channels; i++)
			layout.diffuser[step][i] = 1 + static_cast<uint32_t>(length * (i + random.Next()) / Channels);
		// Иначе самый короткий путь всегда шёл бы через один и тот же канал.
		for(int i = Channels - 1; i > 0; i--)
			std::swap(layout.diffuser[step][i], layout.diffuser[step][static_cast<int>(random.Next() * (i + 1))]);
	}

	struct Echo
	{
		double time, gain[2], earTime[2];
	};
	for(int side = 0; side < 2; side++)
	{
		std::vector<Echo> echoes;
		if(shape.dims[0] > 0)
		{
			// Источники, отражённые в стенах, полу и потолке. Слушатель стоит не по центру: иначе отражения совпали бы попарно.
			const double room[3] = {shape.dims[0] * s.size, shape.dims[1] * s.size, shape.dims[2] * s.size};
			const double ear[3] = {room[0] * 0.47, room[1] * 0.38, room[2] * 0.43};
			const double source[3] = {room[0] * (side ? 0.71 : 0.26), room[1] * 0.67, room[2] * 0.37};
			const auto distance = [](double x, double y, double z) { return std::sqrt(x * x + y * y + z * z); };
			const double direct = distance(source[0] - ear[0], source[1] - ear[1], source[2] - ear[2]);
			for(int x = -2; x <= 2; x++)
				for(int y = -2; y <= 2; y++)
					for(int z = -1; z <= 1; z++)
					{
						const int order = std::abs(x) + std::abs(y) + std::abs(z);
						if(order < 1 || order > 3)
							continue;
						const auto mirror = [](double at, double size, int n) { return n * size + (n % 2 ? size - at : at); };
						const double dx = mirror(source[0], room[0], x) - ear[0], dy = mirror(source[1], room[1], y) - ear[1], dz = mirror(source[2], room[2], z) - ear[2];
						const double r = distance(dx, dy, dz), time = (r - direct) / SpeedOfSound;
						if(time > MaxEarly - 0.001)
							continue;
						const double gain = std::pow(shape.earlyLoss, order) * direct / r, pan = dx / r;
						const double angle = (pan * 0.9 + 1.0) * Pi / 4;
						echoes.push_back({time, {gain * std::cos(angle), gain * std::sin(angle)}, {0.00032 * std::max(0.0, pan), 0.00032 * std::max(0.0, -pan)}});
					}
		} else
		{
			// У пластины стен нет: звук сразу рассыпается на частые отголоски.
			for(int i = 0; i < MaxTaps; i++)
			{
				const double time = 0.0012 + 0.034 * std::sqrt(s.size) * std::pow((i + random.Next()) / MaxTaps, 1.3);
				const double gain = std::pow(10.0, -time / 0.05) * (random.Next() < 0.5 ? -1 : 1), angle = (0.15 + 0.7 * random.Next()) * Pi / 2;
				echoes.push_back({time, {gain * std::cos(angle), gain * std::sin(angle)}, {0, 0}});
			}
		}
		std::sort(echoes.begin(), echoes.end(), [](const Echo &a, const Echo &b) { return a.time < b.time; });
		if(echoes.size() > MaxTaps)
			echoes.resize(MaxTaps);
		double energy = 0;
		for(const auto &echo : echoes)
			energy += echo.gain[0] * echo.gain[0] + echo.gain[1] * echo.gain[1];
		const double scale = energy > 0 ? 1.0 / std::sqrt(energy) : 0.0;
		for(size_t i = 0; i < echoes.size(); i++)
		{
			for(int ear = 0; ear < 2; ear++)
			{
				layout.taps[side][i].delay[ear] = static_cast<uint32_t>((echoes[i].time + echoes[i].earTime[ear]) * m_rate);
				layout.taps[side][i].gain[ear] = static_cast<float>(echoes[i].gain[ear] * scale);
			}
		}
	}
	return layout;
}


void ReverbCore::Reset(double rate)
{
	const bool resize = rate != m_rate;
	m_rate = rate;
	const auto prepare = [&](Ring &ring, double samples)
	{
		if(resize)
			ring.Resize(samples);
		else
			std::fill(ring.data.begin(), ring.data.end(), 0.0f);
	};
	for(auto &ring : m_input)
		prepare(ring, (MaxPreDelay + MaxEarly + 0.002) * rate);
	for(int step = 0; step < Steps; step++)
		for(auto &ring : m_diffuser[step])
			prepare(ring, MaxDiffusionMs * StepShare[step] * std::sqrt(MaxSize) / 1000.0 * rate + 2);
	for(auto &ring : m_line)
		prepare(ring, (MaxLineMs + 3) / 1000.0 * rate);
	m_lowState = m_highState = {};
	m_lowCut = m_highCut = {};
	m_earlyState[0] = m_earlyState[1] = 0;
	m_envelope = 0;
	m_silent = UINT32_MAX;
	m_pos = 0;
	for(int i = 0; i < Lines; i++)
	{
		const double phase = 2 * Pi * i * 0.381966;
		m_sin[i] = static_cast<float>(std::sin(phase));
		m_cos[i] = static_cast<float>(std::cos(phase));
	}
	Set(m_settings);
	// Дальше всё меняется плавно, а начинается сразу с нужного.
	m_layout = m_nextLayout = m_wantedLayout;
	m_preDelay = m_nextPreDelay;
	m_fade = 1;
	m_length = m_target;
	m_loss = m_nextLoss;
	m_turnSin = m_nextTurnSin;
	m_turnCos = m_nextTurnCos;
	m_lowCut.Glide(1);
	m_highCut.Glide(1);
	for(Level *level : {&m_dry, &m_early, &m_late, &m_width, &m_depth})
		level->now = level->target;
}


void ReverbCore::Set(const Settings &settings)
{
	m_settings = settings;
	if(!(m_rate > 0))
		return;
	auto &s = m_settings;
	s.size = std::clamp(s.size, 0.1, MaxSize);
	s.preDelay = std::clamp(s.preDelay, 0.0, MaxPreDelay);
	s.decay = std::max(s.decay, 0.05);
	const auto &shape = Shapes[static_cast<size_t>(s.space)];
	m_wantedLayout = MakeLayout(s);
	m_nextPreDelay = static_cast<uint32_t>(s.preDelay * m_rate);

	Random random{static_cast<uint32_t>(s.space) * 104729u + 5u};
	double mean = 0;
	for(int i = 0; i < Lines; i++)
	{
		// Длины растут в одно и то же число раз, с разбросом: общих кратных почти не остаётся. Соседние линии получают далёкие длины.
		const int place = (i * 7) % Lines;
		const double ms = shape.lineMin * std::pow(shape.lineMax / shape.lineMin, (place + 0.8 * random.Next()) / (Lines - 0.2)) * s.size;
		const double seconds = std::floor(ms / 1000.0 * m_rate) / m_rate;
		m_target[i] = static_cast<float>(seconds * m_rate);
		mean += seconds / Lines;
		const double middle = GainFor(seconds, s.decay);
		m_nextLoss.gain[i] = static_cast<float>(middle);
		m_nextLoss.low[i] = static_cast<float>(GainFor(seconds, s.decay * s.lowDecay) / middle - 1.0);
		m_nextLoss.high[i] = static_cast<float>(GainFor(seconds, s.decay * std::min(s.highDecay, 1.0)) / middle);
		const double speed = 2 * Pi * (0.31 + 0.53 * random.Next()) / m_rate;
		m_stepSin[i] = static_cast<float>(std::sin(speed));
		m_stepCos[i] = static_cast<float>(std::cos(speed));
	}
	m_lowCoef = static_cast<float>(1.0 - std::exp(-2 * Pi * LowFreq / m_rate));
	m_highCoef = static_cast<float>(1.0 - std::exp(-2 * Pi * std::min(s.highFreq, m_rate * 0.45) / m_rate));
	const double turn = std::clamp(s.diffusion, 0.0, 1.0) * Pi / 4;
	m_nextTurnSin = static_cast<float>(std::sin(turn));
	m_nextTurnCos = static_cast<float>(std::cos(turn));

	// Долгий хвост накапливает больше: часть этой прибавки снимается, чтобы ручка спада не была ручкой громкости.
	const double kept = 1.0 - std::pow(GainFor(mean, s.decay), 2), reference = 1.0 - std::pow(GainFor(mean, 2.0), 2);
	const double tail = std::sqrt(reference / 2) * std::pow(kept / reference, 0.35);
	const double balance = std::clamp(s.distance, 0.0, 1.0) * Pi / 2;
	m_dry.target = static_cast<float>(s.dry);
	m_early.target = static_cast<float>(s.wet * std::cos(balance));
	m_late.target = static_cast<float>(s.wet * std::sin(balance) * tail);
	m_width.target = static_cast<float>(s.width);
	m_depth.target = static_cast<float>(std::clamp(s.modulation, 0.0, 1.0) * 0.0009 * m_rate);
	m_smooth = static_cast<float>(1.0 - std::exp(-1.0 / (0.012 * m_rate)));
	m_fadeStep = static_cast<float>(1.0 / (0.03 * m_rate));

	m_lowCut.Set(s.lowCut > 0 ? s.lowCut : 5.0, m_rate);
	m_highCut.Set(s.highCut > 0 ? s.highCut : m_rate, m_rate);
	m_earlyCoef = static_cast<float>(1.0 - std::exp(-2 * Pi * std::min(shape.earlyTone, m_rate * 0.4) / m_rate));

	m_duck = static_cast<float>(std::clamp(s.ducking, 0.0, 1.0));
	m_attack = static_cast<float>(1.0 - std::exp(-1.0 / (0.004 * m_rate)));
	m_release = static_cast<float>(1.0 - std::exp(-1.0 / (0.25 * m_rate)));
}


void ReverbCore::Process(const float *inL, const float *inR, float *outL, float *outR, uint32_t count)
{
	float peak = 0;
	for(uint32_t i = 0; i < count; i++)
		peak = std::max({peak, std::abs(inL[i]), std::abs(inR[i])});
	const bool quiet = !(peak > 1e-8f);
	if(quiet && m_silent > m_rate * 2)
	{
		// Хвост давно затих.
		for(uint32_t i = 0; i < count; i++)
		{
			outL[i] = inL[i];
			outR[i] = inR[i];
		}
		return;
	}

	// Смешивание поворотами пар: сколько ни поворачивай, энергия не меняется.
	constexpr float half = 0.70710678f;
	float loudest = 0;
	for(uint32_t n = 0; n < count; n++)
	{
		for(Level *level : {&m_dry, &m_early, &m_late, &m_width, &m_depth})
			level->now += (level->target - level->now) * m_smooth;
		for(int i = 0; i < Lines; i++)
		{
			m_loss.gain[i] += (m_nextLoss.gain[i] - m_loss.gain[i]) * m_smooth;
			m_loss.low[i] += (m_nextLoss.low[i] - m_loss.low[i]) * m_smooth;
			m_loss.high[i] += (m_nextLoss.high[i] - m_loss.high[i]) * m_smooth;
		}
		m_turnSin += (m_nextTurnSin - m_turnSin) * m_smooth;
		m_turnCos += (m_nextTurnCos - m_turnCos) * m_smooth;
		m_lowCut.Glide(m_smooth);
		m_highCut.Glide(m_smooth);
		if(m_fade >= 1 && (m_nextPreDelay != m_preDelay || !(m_wantedLayout == m_layout)) && (n & 31) == 0)
		{
			m_nextLayout = m_wantedLayout;
			m_fade = 0;
			m_fadingPreDelay = m_nextPreDelay;
		}
		const bool fading = m_fade < 1;
		const uint32_t pos = ++m_pos;
		const float dry[2] = {inL[n], inR[n]};
		m_input[0].At(pos) = dry[0];
		m_input[1].At(pos) = dry[1];

		// Ранние отражения
		float early[2] = {};
		const auto reflections = [&](const Layout &layout, uint32_t preDelay, float level)
		{
			for(int side = 0; side < 2; side++)
			{
				const float *data = m_input[side].data.data();
				const uint32_t mask = m_input[side].mask, from = pos - preDelay;
				for(const Tap &tap : layout.taps[side])
				{
					early[0] += data[(from - tap.delay[0]) & mask] * tap.gain[0] * level;
					early[1] += data[(from - tap.delay[1]) & mask] * tap.gain[1] * level;
				}
			}
		};
		if(fading)
		{
			reflections(m_layout, m_preDelay, 1.0f - m_fade);
			reflections(m_nextLayout, m_fadingPreDelay, m_fade);
		} else
			reflections(m_layout, m_preDelay, 1.0f);
		for(int c = 0; c < 2; c++)
			early[c] = m_earlyState[c] += (early[c] - m_earlyState[c]) * m_earlyCoef;

		// Рассеивание: левый вход идёт в чётные каналы, правый — в нечётные
		float input[2];
		for(int c = 0; c < 2; c++)
		{
			input[c] = m_input[c].At(pos - m_preDelay);
			if(fading)
				input[c] += (m_input[c].At(pos - m_fadingPreDelay) - input[c]) * m_fade;
		}
		float x[Channels];
		for(int i = 0; i < Channels; i++)
			x[i] = input[i & 1] * ((i * 5 & 4) ? -0.5f : 0.5f);
		for(int step = 0; step < Steps; step++)
		{
			for(int i = 0; i < Channels; i++)
			{
				Ring &ring = m_diffuser[step][i];
				ring.At(pos) = x[i];
				x[i] = ring.At(pos - m_layout.diffuser[step][i]);
				if(fading)
					x[i] += (ring.At(pos - m_nextLayout.diffuser[step][i]) - x[i]) * m_fade;
			}
			for(int span = 1; span < Channels; span *= 2)
				for(int i = 0; i < Channels; i += 2 * span)
					for(int j = i; j < i + span; j++)
					{
						const float a = x[j], b = x[j + span];
						x[j] = a * m_turnCos + b * m_turnSin;
						x[j + span] = a * m_turnSin - b * m_turnCos;
					}
		}

		// Хвост
		float y[Lines];
		for(int i = 0; i < Lines; i++)
			m_length[i] += std::clamp((m_target[i] - m_length[i]) * 0.002f, -0.3f, 0.3f);
		for(int i = 0; i < Lines; i++)
		{
			const float s = m_sin[i] * m_stepCos[i] + m_cos[i] * m_stepSin[i];
			m_cos[i] = m_cos[i] * m_stepCos[i] - m_sin[i] * m_stepSin[i];
			m_sin[i] = s;
		}
		for(int i = 0; i < Lines; i++)
		{
			// Плавает половина линий: верх от чтения между отсчётами теряется меньше.
			const float wave = (i & 1) ? (1.0f + m_sin[i]) * m_depth.now : 0.0f;
			y[i] = ReadCubic(m_line[i].data.data(), m_line[i].mask, pos, std::max(m_length[i] + wave, 3.0f));
		}
		float late[2] = {};
		for(int i = 0; i < Lines; i++)
		{
			late[0] += y[i] * OutSign[0][i];
			late[1] += y[i] * OutSign[1][i];
		}
		for(int i = 0; i < Lines; i++)
		{
			m_highState[i] += (y[i] - m_highState[i]) * m_highCoef;
			const float v = m_loss.high[i] * y[i] + (1.0f - m_loss.high[i]) * m_highState[i];
			m_lowState[i] += (v - m_lowState[i]) * m_lowCoef;
			y[i] = (v + m_loss.low[i] * m_lowState[i]) * m_loss.gain[i] * 0.25f;
		}
		for(int span = 1; span < Lines; span *= 2)
			for(int i = 0; i < Lines; i += 2 * span)
				for(int j = i; j < i + span; j++)
				{
					const float a = y[j], b = y[j + span];
					y[j] = a + b;
					y[j + span] = a - b;
				}
		for(int i = 0; i < Lines; i++)
			m_line[i].At(pos) = y[i] + x[i % Channels] * (i < Channels ? half : -half) + 1e-18f;

		// Выход
		float wet[2];
		for(int c = 0; c < 2; c++)
		{
			wet[c] = early[c] * m_early.now + late[c] * m_late.now;
			float low, high;
			m_lowCut.Run(c, wet[c], low, high);
			m_highCut.Run(c, high, low, high);
			wet[c] = low;
		}
		const float level = std::max(std::abs(dry[0]), std::abs(dry[1]));
		m_envelope += (level - m_envelope) * (level > m_envelope ? m_attack : m_release);
		if(m_duck > 0)
		{
			// Полная ручка: хвост тише на столько же, на сколько звук громче −26 дБ.
			const float gain = std::pow(1.0f + m_envelope * 20.0f, -m_duck);
			wet[0] *= gain;
			wet[1] *= gain;
		}
		const float middle = (wet[0] + wet[1]) * 0.5f, sides = (wet[0] - wet[1]) * 0.5f * m_width.now;
		loudest = std::max({loudest, std::abs(late[0]), std::abs(late[1]), std::abs(early[0])});
		outL[n] = dry[0] * m_dry.now + middle + sides;
		outR[n] = dry[1] * m_dry.now + middle - sides;

		if(fading && (m_fade += m_fadeStep) >= 1)
		{
			m_fade = 1;
			m_layout = m_nextLayout;
			m_preDelay = m_fadingPreDelay;
		}
	}
	// Повороты копят ошибку округления.
	for(int i = 0; i < Lines; i++)
	{
		const float scale = 1.5f - 0.5f * (m_sin[i] * m_sin[i] + m_cos[i] * m_cos[i]);
		m_sin[i] *= scale;
		m_cos[i] *= scale;
	}
	m_silent = quiet && loudest < 1e-7f ? m_silent + count : 0;
}

OPENMPT_NAMESPACE_END
