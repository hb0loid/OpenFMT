/*
 * TempoDetect.cpp
 * ---------------
 * Purpose: Finds the tempo of a recording and where its beats fall.
 * Authors: OpenFMT contributors
 */


#include "stdafx.h"
#include "TempoDetect.h"

#include <algorithm>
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


OPENMPT_NAMESPACE_END
