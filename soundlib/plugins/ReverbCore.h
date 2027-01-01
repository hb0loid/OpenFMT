/*
 * ReverbCore.h
 * ------------
 * Purpose: Sound of the Room Reverb effect, independent of the plugin plumbing.
 * Notes  : Stereo input -> pre-delay -> early reflections (mirrored walls of a room)
 *                                    -> diffusion (3 steps of 8 delays mixed with each other)
 *                                    -> 16 modulated delay lines fed back through a Hadamard matrix,
 *                                       every line with its own loss for lows, mids and highs.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <array>
#include <cstdint>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

class ReverbCore
{
public:
	enum class Space { Room, Chamber, Hall, Cathedral, Plate, Count };

	struct Settings
	{
		Space space = Space::Hall;
		double size = 1.0;         // во сколько раз помещение больше обычного
		double preDelay = 0.02;    // с
		double decay = 2.0;        // с, спад середины на 60 дБ
		double lowDecay = 1.0;     // во сколько раз дольше держатся низы
		double highDecay = 0.5;    // и верх, не больше 1
		double highFreq = 5000;    // Гц, отсюда начинается верх
		double diffusion = 1.0;    // 0..1
		double modulation = 0.3;   // 0..1
		double distance = 0.7;     // 0 — одни ранние отражения, 1 — один хвост
		double lowCut = 0;         // Гц, 0 — выключен
		double highCut = 0;
		double width = 1.0;
		double ducking = 0;        // 0..1
		double dry = 1.0, wet = 0.3;
	};

	static constexpr double MaxPreDelay = 0.25;
	static constexpr double LowFreq = 250.0;

	// Выделяет память под частоту и очищает всё.
	void Reset(double rate);
	void Set(const Settings &settings);
	void Process(const float *inL, const float *inR, float *outL, float *outR, uint32_t count);

private:
	static constexpr int Lines = 16, Channels = 8, Steps = 3, MaxTaps = 24;

	// Кольцо длиной в степень двойки.
	struct Ring
	{
		std::vector<float> data;
		uint32_t mask = 0;
		void Resize(double samples);
		float &At(uint32_t pos) { return data[pos & mask]; }
		float At(uint32_t pos) const { return data[pos & mask]; }
	};

	struct Tap
	{
		uint32_t delay[2] = {};  // до левого и правого уха
		float gain[2] = {};
	};

	// Всё, что нельзя сменить на ходу без щелчка: новое проявляется, старое гаснет.
	struct Layout
	{
		std::array<std::array<Tap, MaxTaps>, 2> taps{};  // от левого и правого входа
		std::array<std::array<uint32_t, Channels>, Steps> diffuser{};
		bool operator==(const Layout &other) const;
	};

	// Фильтр второго порядка, не щёлкает при смене частоты.
	struct Filter
	{
		static constexpr float k = 1.4142136f;
		float a[3] = {}, next[3] = {};
		float s1[2] = {}, s2[2] = {};
		void Set(double freq, double rate);
		void Glide(float step)
		{
			for(int i = 0; i < 3; i++)
				a[i] += (next[i] - a[i]) * step;
		}
		void Run(int channel, float x, float &low, float &high);
	};

	Layout MakeLayout(const Settings &s) const;

	double m_rate = 0;
	Settings m_settings;

	uint32_t m_pos = 0;
	std::array<Ring, 2> m_input;
	std::array<std::array<Ring, Channels>, Steps> m_diffuser;
	std::array<Ring, Lines> m_line;
	Layout m_layout, m_nextLayout, m_wantedLayout;
	float m_fade = 1, m_fadeStep = 0;

	// Линии: длина сейчас и та, к которой она плавно идёт.
	std::array<float, Lines> m_length{}, m_target{};
	struct Loss
	{
		std::array<float, Lines> gain{}, low{}, high{};
	};
	Loss m_loss, m_nextLoss;
	std::array<float, Lines> m_lowState{}, m_highState{};
	std::array<float, Lines> m_sin{}, m_cos{}, m_stepSin{}, m_stepCos{};
	float m_lowCoef = 0, m_highCoef = 0;
	float m_turnSin = 0, m_turnCos = 1, m_nextTurnSin = 0, m_nextTurnCos = 1;  // поворот в рассеивателе: 45° — полное перемешивание

	uint32_t m_preDelay = 0, m_fadingPreDelay = 0, m_nextPreDelay = 0;

	struct Level
	{
		float now = 0, target = 0;
	};
	Level m_dry, m_early, m_late, m_width, m_depth;
	float m_smooth = 1;

	Filter m_lowCut, m_highCut;
	float m_earlyState[2] = {}, m_earlyCoef = 1;

	float m_duck = 0, m_envelope = 0, m_attack = 0, m_release = 0;
	uint64_t m_silent = 0;  // столько отсчётов подряд ни входа, ни хвоста
};

OPENMPT_NAMESPACE_END
