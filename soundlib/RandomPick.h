/*
 * RandomPick.h
 * ------------
 * Purpose: Lets the Random button hear its own candidates.
 * Notes  : Каждый вариант проигрывается про себя. Похожий на недавние, немой или
 *          потерявший высоту отбрасывается, и берётся следующий.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "OFM8.h"
#include "RandomRoutes.h"

#include <complex>

OPENMPT_NAMESPACE_BEGIN

namespace RandomSound
{

// Как звучит голос: громкость по ходу ноты и спектр в несколько моментов.
struct Heard8
{
	static constexpr int Rate = 24000, Length = 16384, Points = 8, Moments = 5, Bands = 16;
	std::array<float, Points + Moments * Bands> features{};
	float tone = 0.0f;   // Доля энергии на обертонах ноты и её нижней октавы
	float level = 0.0f;  // Самое громкое место, дБ

	float Distance(const Heard8 &other) const
	{
		float sum = 0.0f;
		for(size_t i = 0; i < features.size(); i++)
			sum += (features[i] - other.features[i]) * (features[i] - other.features[i]);
		return std::sqrt(sum / features.size());
	}
};

// Энергия по частотам куска с окном Ханна.
template<size_t N>
std::array<float, N / 2> Spectrum(const float *input)
{
	static const auto roots = []()
	{
		std::array<std::complex<float>, N / 2> out;
		for(size_t i = 0; i < N / 2; i++)
			out[i] = std::polar(1.0f, -6.2831853f * i / N);
		return out;
	}();
	std::vector<std::complex<float>> data(N);
	for(size_t i = 0; i < N; i++)
	{
		size_t to = 0;
		for(size_t bit = 1, value = i; bit < N; bit <<= 1, value >>= 1)
			to = (to << 1) | (value & 1);
		data[to] = input[i] * (0.5f - 0.5f * std::cos(6.2831853f * i / N));
	}
	for(size_t half = 1; half < N; half *= 2)
	{
		for(size_t start = 0; start < N; start += half * 2)
		{
			for(size_t i = 0; i < half; i++)
			{
				const auto odd = data[start + half + i] * roots[i * (N / 2 / half)];
				data[start + half + i] = data[start + i] - odd;
				data[start + i] += odd;
			}
		}
	}
	std::array<float, N / 2> power;
	for(size_t i = 0; i < N / 2; i++)
		power[i] = std::norm(data[i]) + 1e-14f;
	return power;
}

inline Heard8 Listen(OFM8Patch patch, int kind)
{
	static const ModChannel channel{};
	Heard8 result;
	const uint32 milliHertz = kind == Bass ? 130813 : 261626;
	std::vector<int32> mixed(Heard8::Length * 2);
	patch.Sanitize();
	OFM8 synth(Heard8::Rate, 0);
	synth.Patch(0, std::make_shared<OFM8Patch>(patch), 0);
	synth.Volume(0, 63, false);
	synth.Frequency(0, milliHertz, false, true);
	synth.Mix(mixed.data(), Heard8::Length, 65536, &channel, ChipVolumeUnity);
	std::vector<float> sound(Heard8::Length);
	for(size_t i = 0; i < sound.size(); i++)
		sound[i] = (static_cast<float>(mixed[i * 2]) + static_cast<float>(mixed[i * 2 + 1])) / 268435456.0f;

	constexpr int Step = 480;
	std::array<float, Heard8::Length / Step> loud;
	for(size_t i = 0; i < loud.size(); i++)
	{
		float sum = 1e-12f;
		for(int k = 0; k < Step; k++)
			sum += sound[i * Step + k] * sound[i * Step + k];
		loud[i] = 10.0f * std::log10(sum / Step);
	}
	result.level = *std::max_element(loud.begin(), loud.end());
	static constexpr uint8 Points[Heard8::Points] = {0, 1, 2, 4, 8, 14, 22, 32};
	size_t at = 0;
	for(uint8 point : Points)
		result.features[at++] = std::max(loud[point] - result.level, -60.0f) / 15.0f;

	constexpr size_t Window = 2048;
	static constexpr int Moments[Heard8::Moments] = {0, 960, 3600, 8000, 14000};
	for(int moment : Moments)
	{
		const auto power = Spectrum<Window>(sound.data() + moment);
		std::array<float, Heard8::Bands> bands{};
		float total = 1e-9f;
		for(size_t i = 5; i < power.size(); i++)
		{
			const int band = static_cast<int>(std::log2(i / 5.0f) * (Heard8::Bands / 7.7f));
			bands[std::min(band, Heard8::Bands - 1)] += power[i];
			total += power[i];
		}
		for(float band : bands)
			result.features[at++] = 10.0f * std::log10(band / total + 1e-4f) / 12.0f;
	}

	constexpr size_t Long = 8192;
	const auto power = Spectrum<Long>(sound.data() + 2400);
	const float half = milliHertz / 2000.0f, bin = static_cast<float>(Heard8::Rate) / Long;
	float total = 0.0f, tonal = 0.0f;
	for(size_t i = 17; i < power.size(); i++)
	{
		const float hz = i * bin, off = std::abs(hz - std::round(hz / half) * half);
		total += power[i];
		if(off < std::max(7.0f, hz * 0.006f))
			tonal += power[i];
	}
	result.tone = tonal / total;
	return result;
}

// Выбор варианта. Помнит, как звучали последние.
class Chooser
{
	std::array<Heard8, 16> m_recent;
	size_t m_count = 0;

	// Меньше этого от любого из недавних — уже было.
	static constexpr float Different = 0.55f;
	static constexpr float LeastTone[NumKinds] = {0.35f, 0.6f, 0.6f, 0.2f, 0.35f, 0.5f, 0.6f, 0.5f, 0.6f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

	float Nearest(const Heard8 &sound) const
	{
		float nearest = 9.0f;
		for(size_t i = 0; i < std::min(m_count, m_recent.size()); i++)
			nearest = std::min(nearest, sound.Distance(m_recent[i]));
		return nearest;
	}

public:
	// make — новый вариант, voice — он же голосом OFM8, чтобы его услышать.
	template<typename Make, typename AsVoice>
	auto Pick(int kind, Make make, AsVoice voice)
	{
		auto best = make();
		Heard8 bestSound = Listen(voice(best), kind);
		const auto score = [&](const Heard8 &sound)
		{
			const float need = kind >= 0 && kind < NumKinds ? LeastTone[kind] : 0.0f;
			return std::min(Nearest(sound), Different) + (sound.tone < need ? sound.tone - 2.0f : 0.0f) + (sound.level < -36.0f ? -4.0f : 0.0f);
		};
		float bestScore = score(bestSound);
		for(int tries = 1; tries < 6 && bestScore < Different; tries++)
		{
			auto next = make();
			const Heard8 sound = Listen(voice(next), kind);
			if(const float value = score(sound); value > bestScore)
			{
				best = std::move(next);
				bestSound = sound;
				bestScore = value;
			}
		}
		m_recent[m_count++ % m_recent.size()] = bestSound;
		return best;
	}
};

}  // namespace RandomSound

OPENMPT_NAMESPACE_END
