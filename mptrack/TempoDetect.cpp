/*
 * TempoDetect.cpp
 * ---------------
 * Purpose: Finds the tempo of a recording and where its beats fall.
 * Authors: OpenFMT contributors
 */


#include "stdafx.h"
#include "TempoDetect.h"
#include "../soundlib/Sndfile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <vector>


OPENMPT_NAMESPACE_BEGIN


namespace
{

constexpr double Pi = 3.14159265358979323846;
constexpr size_t Window = 512;
constexpr double LowRate = 11025.0;
constexpr double MaxSeconds = 600.0;  // дальше темп уже ясен


void Transform(std::vector<std::complex<float>> &x, const std::vector<std::complex<float>> &turns)
{
	const size_t n = x.size();
	for(size_t i = 1, j = 0; i < n; i++)
	{
		size_t bit = n >> 1;
		for(; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if(i < j)
			std::swap(x[i], x[j]);
	}
	for(size_t len = 2; len <= n; len <<= 1)
	{
		for(size_t i = 0; i < n; i += len)
		{
			for(size_t k = 0; k < len / 2; k++)
			{
				const auto u = x[i + k], v = x[i + k + len / 2] * turns[k * (n / len)];
				x[i + k] = u + v;
				x[i + k + len / 2] = u - v;
			}
		}
	}
}


// Насколько громче стало в каждый момент: сумма приростов по полосам.
std::vector<float> Attacks(const std::vector<float> &audio, size_t step)
{
	std::vector<std::complex<float>> turns(Window / 2), x(Window);
	std::vector<float> window(Window);
	for(size_t i = 0; i < Window; i++)
		window[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * Pi * i / Window));
	for(size_t i = 0; i < Window / 2; i++)
		turns[i] = std::polar(1.0f, static_cast<float>(-2 * Pi * i / Window));
	std::vector<size_t> edges;
	for(double edge = 2; edge < Window / 2; edge = std::max(edge * 1.19, edge + 1))
		edges.push_back(static_cast<size_t>(edge));
	edges.push_back(Window / 2);

	std::vector<float> result, before(edges.size(), 0.0f), older = before;
	for(size_t at = 0; at + Window <= audio.size(); at += step)
	{
		for(size_t i = 0; i < Window; i++)
			x[i] = audio[at + i] * window[i];
		Transform(x, turns);
		float sum = 0;
		for(size_t b = 0; b + 1 < edges.size(); b++)
		{
			float energy = 0;
			for(size_t i = edges[b]; i < edges[b + 1]; i++)
				energy += std::norm(x[i]);
			const float level = std::log1p(std::sqrt(energy) * 10.0f);
			if(!result.empty())
				sum += std::max(level - std::max(before[b], older[b]), 0.0f);
			older[b] = before[b];
			before[b] = level;
		}
		result.push_back(sum);
	}
	return result;
}


// Обычная громкость ударов вокруг вычитается: тихая часть песни считает наравне с громкой.
void Flatten(std::vector<float> &curve, size_t reach)
{
	std::vector<double> sums(curve.size() + 1, 0.0), squares = sums;
	for(size_t i = 0; i < curve.size(); i++)
	{
		sums[i + 1] = sums[i] + curve[i];
		squares[i + 1] = squares[i] + static_cast<double>(curve[i]) * curve[i];
	}
	double total = squares.back() / std::max<size_t>(curve.size(), 1);
	for(size_t i = 0; i < curve.size(); i++)
	{
		const size_t from = i > reach ? i - reach : 0, to = std::min(i + reach + 1, curve.size());
		const size_t wideFrom = i > reach * 8 ? i - reach * 8 : 0, wideTo = std::min(i + reach * 8 + 1, curve.size());
		const double mean = (sums[to] - sums[from]) / (to - from), power = (squares[wideTo] - squares[wideFrom]) / (wideTo - wideFrom);
		curve[i] = static_cast<float>(std::max(curve[i] - mean, 0.0) / std::sqrt(power + total * 0.05 + 1e-9));
	}
}


std::complex<double> Turn(const std::vector<float> &curve, double frequency)
{
	std::complex<double> sum = 0, now = 1;
	const auto step = std::polar(1.0, -2 * Pi * frequency);
	for(size_t i = 0; i < curve.size(); i++)
	{
		if(!(i & 1023))
			now = std::polar(1.0, -2 * Pi * std::fmod(frequency * static_cast<double>(i), 1.0));
		sum += now * static_cast<double>(curve[i]);
		now *= step;
	}
	return sum;
}


float At(const std::vector<float> &curve, double x)
{
	if(x < 0 || x + 1 >= curve.size())
		return 0;
	const size_t i = static_cast<size_t>(x);
	return curve[i] + (curve[i + 1] - curve[i]) * static_cast<float>(x - i);
}

}  // namespace


DetectedTempo DetectTempo(size_t length, double rate, const std::function<float(size_t)> &read)
{
	DetectedTempo found;
	if(rate < 1000 || length < rate * 3)
		return found;
	length = std::min(length, static_cast<size_t>(rate * MaxSeconds));
	const size_t less = std::max<size_t>(1, static_cast<size_t>(std::lround(rate / LowRate)));
	std::vector<float> audio(length / less);
	float peak = 0;
	for(size_t i = 0; i < audio.size(); i++)
	{
		float sum = 0;
		for(size_t k = 0; k < less; k++)
			sum += read(i * less + k);
		audio[i] = sum / less;
		peak = std::max(peak, std::abs(audio[i]));
	}
	if(peak < 1e-4f)
		return found;
	for(auto &value : audio)
		value /= peak;

	const double low = rate / less;
	const size_t step = std::max<size_t>(1, static_cast<size_t>(std::lround(low * 0.005)));
	const double perSecond = low / step;
	auto curve = Attacks(audio, step);
	if(curve.size() < perSecond * 2)
		return found;
	Flatten(curve, static_cast<size_t>(perSecond * 0.2));

	// Удары, повторяющиеся через долю, две, три и четыре.
	const size_t most = std::min(curve.size() / 2, static_cast<size_t>(perSecond * 60.0 / 55.0 * 4) + 2);
	std::vector<float> again(most + 1, 0.0f);
	double all = 0;
	for(const float value : curve)
		all += static_cast<double>(value) * value;
	if(all <= 0)
		return found;
	for(size_t lag = 1; lag <= most; lag++)
	{
		double sum = 0;
		for(size_t i = lag; i < curve.size(); i++)
			sum += static_cast<double>(curve[i]) * curve[i - lag];
		again[lag] = static_cast<float>(sum / all * curve.size() / (curve.size() - lag));
	}
	double best = 0, bpm = 0, mean = 0;
	int count = 0;
	for(double now = 60; now < 200; now *= 1.002)
	{
		const double beat = 60.0 * perSecond / now;
		double score = 0, weight = 0;
		for(int k = 1; k <= 4; k++)
		{
			if(beat * k >= most)
				break;
			const double w = k == 3 ? 0.5 : 1.0;
			score += w * std::max({At(again, beat * k - 1), At(again, beat * k), At(again, beat * k + 1)});
			weight += w;
		}
		// Половина доли подсказывает, что доля найдена, а не её кусок.
		score = (score + 0.5 * At(again, beat / 2)) / std::max(weight + 0.5, 1.0);
		mean += score;
		count++;
		// Привычный темп вероятнее двойного и половинного.
		const double octaves = std::log2(now / 120.0);
		score *= std::exp(-0.5 * octaves * octaves / (0.9 * 0.9));
		if(score > best)
		{
			best = score;
			bpm = now;
		}
	}
	if(!(bpm > 0))
		return found;
	found.strength = best / std::max(mean / count, 1e-6);
	// Шум и ровные звуки: ни один темп не выделяется.
	if(found.strength < 1.9)
		return found;

	// Точный темп — тот, при котором доли не расходятся до самого конца записи.
	const double seconds = curve.size() / perSecond;
	const auto agree = [&](double tempo)
	{
		double sum = 0;
		for(const int k : {1, 2, 4})
			sum += std::abs(Turn(curve, tempo * k / 60.0 / perSecond));
		return sum;
	};
	// Шаг меньше ширины пика: мимо не проскочить.
	const double fine = 60.0 / seconds / 16.0;
	double top = -1, exact = bpm;
	for(double now = bpm * 0.985; now <= bpm * 1.015; now += fine)
	{
		if(const double score = agree(now); score > top)
		{
			top = score;
			exact = now;
		}
	}
	for(double width = fine; width > 0.0005; width /= 2)
	{
		for(const double now : {exact - width / 2, exact + width / 2})
		{
			if(const double score = agree(now); score > top)
			{
				top = score;
				exact = now;
			}
		}
	}
	// Музыку пишут в круглом темпе: берём его, если доли при нём сходятся так же.
	for(const double part : {1.0, 2.0})
	{
		const double round = std::round(exact * part) / part;
		if(std::abs(round - exact) < std::max(0.03, 60.0 / seconds * 0.05) && agree(round) > top * 0.985)
		{
			exact = round;
			break;
		}
	}
	found.bpm = exact;

	// Доли — там, где вместе набирается больше всего ударов.
	const double beat = 60.0 * perSecond / exact;
	double loudest = -1;
	for(double shift = 0; shift < beat; shift += 0.5)
	{
		double sum = 0;
		for(double x = shift; x < curve.size(); x += beat)
			sum += At(curve, x) + 0.5 * (At(curve, x - 1) + At(curve, x + 1));
		if(sum > loudest)
		{
			loudest = sum;
			found.offset = shift;
		}
	}
	// Удар слышен, когда заходит в окно: его начало — почти у правого края.
	found.offset = (found.offset * step + Window * 0.78) / low;
	while(found.offset >= 60.0 / exact)
		found.offset -= 60.0 / exact;
	return found;
}


template<typename Fn>
static void Scan(const std::function<float(size_t)> &read, size_t from, size_t to, const Fn &fn)
{
	for(size_t i = from; i < to; i++)
		fn(i, read(i));
}


// Удар — резкий подъём громкости сразу в нескольких полосах частот.
std::vector<size_t> FindHits(size_t length, double rate, const std::function<float(size_t)> &read, int sensitivity)
{
	rate = std::max(rate, 1.0);
	const size_t hop = std::max<size_t>(1, static_cast<size_t>(rate * 0.0025)), count = length / hop;
	if(count < 16)
		return {};
	constexpr size_t Bands = 4;
	std::vector<std::array<float, Bands>> energy(count + 1, std::array<float, Bands>{});
	std::vector<float> loud(count + 1, 0.0f);
	const auto pole = [&](double hz) { return static_cast<float>(1.0 - std::exp(-6.283185307 * std::min(hz / rate, 0.45))); };
	const float k[Bands - 1] = {pole(150), pole(800), pole(4000)};
	float low[Bands - 1] = {}, twice[Bands - 1] = {};
	Scan(read, 0, count * hop, [&](size_t i, float value)
	{
		auto &e = energy[i / hop];
		float &peak = loud[i / hop];
		peak = std::max(peak, std::abs(value));
		float below = 0;
		for(size_t b = 0; b < Bands - 1; b++)
		{
			low[b] += k[b] * (value - low[b]);
			twice[b] += k[b] * (low[b] - twice[b]);
			const float band = twice[b] - below;
			below = twice[b];
			e[b] += band * band;
		}
		e[Bands - 1] += (value - below) * (value - below);
	});
	std::array<float, Bands> top{};
	for(const auto &e : energy)
		for(size_t b = 0; b < Bands; b++)
			top[b] = std::max(top[b], e[b]);
	const float loudest = *std::max_element(top.begin(), top.end());
	if(loudest <= 0)
		return {};
	std::vector<float> rise(count, 0.0f);
	for(size_t t = 0; t < count; t++)
	{
		for(size_t b = 0; b < Bands; b++)
		{
			// Полоса, которой в записи почти нет, судьёй быть не может.
			const float floor = std::max(top[b] * 1e-4f, loudest * 1e-5f);
			float before = 0;
			for(size_t i = 1; i <= 8; i++)
				before = std::max(before, t >= i ? energy[t - i][b] : 0.0f);
			const float now = std::max(energy[t][b], t + 1 < count ? energy[t + 1][b] : 0.0f);
			rise[t] += std::max(0.0f, 10 * std::log10((now + floor) / (before + floor)));
		}
	}
	const float needed = sensitivity == 1 ? 40.0f : sensitivity == 2 ? 22.0f : 12.0f;
	const float quiet = *std::max_element(loud.begin(), loud.end()) * (sensitivity == 1 ? 0.2f : sensitivity == 2 ? 0.06f : 0.02f);
	const size_t apart = sensitivity == 1 ? 32 : 20;
	std::vector<size_t> cuts;
	size_t last = 0;
	for(size_t t = 1; t + 1 < count; t++)
	{
		if(rise[t] < needed || t < last + apart)
			continue;
		size_t best = t;
		float after = 0;
		for(size_t i = t; i < std::min(t + 8, count); i++)
		{
			if(rise[i] > rise[best])
				best = i;
			after = std::max(after, loud[i]);
		}
		if(after < quiet)
			continue;
		// Самое начало подъёма: последнее место перед ударом, где ещё тихо относительно него.
		const size_t first = (best > 3 ? best - 3 : 0) * hop, end = std::min((best + 3) * hop, length);
		float peak = 0, base = 0;
		Scan(read, first, end, [&](size_t i, float value) { (i < first + hop ? base : peak) = std::max(i < first + hop ? base : peak, std::abs(value)); });
		const float level = base + (peak - base) * 0.12f;
		size_t start = 0, zero = first;
		float previous = 0;
		Scan(read, first, end, [&](size_t i, float value)
		{
			if(start)
				return;
			if((value >= 0) != (previous >= 0) || value == 0)
				zero = i;
			previous = value;
			if(i > first + hop / 2 && std::abs(value) > level)
				start = i;
		});
		if(!start)
			start = best * hop;
		// Рядом есть переход через ноль — резать там.
		if(start - zero < static_cast<size_t>(rate * 0.004))
			start = zero;
		last = best;
		t = best;
		if(start > static_cast<size_t>(rate * 0.01) && (cuts.empty() || start > cuts.back() + rate * 0.03))
			cuts.push_back(start);
	}
	return cuts;
}


std::function<float(size_t)> SampleReader(const ModSample &sample, size_t from, bool reverse)
{
	return [&sample, from, reverse, channels = static_cast<size_t>(sample.GetNumChannels()), wide = sample.uFlags[CHN_16BIT]](size_t i)
	{
		const size_t at = (reverse ? sample.nLength - 1 - (from + i) : from + i) * channels;
		float value = 0;
		for(size_t c = 0; c < channels; c++)
			value += wide ? sample.sample16()[at + c] / 32768.0f : sample.sample8()[at + c] / 128.0f;
		return value / channels;
	};
}


OPENMPT_NAMESPACE_END
