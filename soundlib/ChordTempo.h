/*
 * ChordTempo.h
 * ------------
 * Назначение: темп лога, драйвер которого пишет в чип без остановки.
 *
 * Ни кадра, ни пачек в таком логе нет, но начала аккордов стоят ровно по сетке
 * темпа. Лог делится на отрезки так, чтобы в каждом они ложились на свою сетку
 * плотнее всего (динамическое программирование с платой за каждый отрезок).
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <utility>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace ChordTempo
{

struct Run
{
	size_t first = 0;     // Первый аккорд отрезка
	double period = 0.0;  // Шаг сетки в отсчётах
	double phase = 0.0;   // Где на шаге стоят аккорды (среднее), в отсчётах
	double score = 0.0;   // Сколько аккордов легло в одну точку шага
};

class Finder
{
	using Sum = std::complex<double>;
	static constexpr double LowHz = 40.0, StepHz = 0.01;
	static constexpr size_t Frequencies = 6000;  // До 100 Гц: выше темп не влезает в команду
	static constexpr size_t LongestHops = 25;    // Отрезки длиннее собираются склейкой
	static constexpr double Price = 6.0;         // Плата за отрезок, в аккордах
	static constexpr double TwoPi = 2.0 * 3.14159265358979323846;

	struct Part
	{
		size_t from, to;                              // Аккорды
		std::vector<std::pair<size_t, size_t>> hops;  // Из каких кусков склеен
	};
	struct Fit { double hz = 0.0, score = 0.0; };

	const double m_rate;
	std::vector<double> m_time;  // Секунды
	std::vector<std::vector<std::complex<float>>> m_prefix;

	Sum Total(size_t from, size_t to, double hz) const
	{
		Sum sum{};
		for(size_t i = from; i < to; i++)
			sum += std::polar(1.0, TwoPi * std::fmod(m_time[i] * hz, 1.0));
		return sum;
	}

	// Лучшая частота части. Почти равные (сетка вдвое, в полтора раза чаще) решаются
	// в пользу ближайшей к обычному кадру.
	Fit Best(const Part &part) const
	{
		std::vector<float> rough(Frequencies, 0.0f);
		for(const auto &[from, to] : part.hops)
		{
			for(size_t f = 0; f < Frequencies; f++)
				rough[f] += std::abs(m_prefix[to][f] - m_prefix[from][f]);
		}
		std::vector<size_t> peaks;
		for(size_t f = 1; f + 1 < Frequencies; f++)
		{
			if(rough[f] >= rough[f - 1] && rough[f] > rough[f + 1])
				peaks.push_back(f);
		}
		std::sort(peaks.begin(), peaks.end(), [&rough](size_t a, size_t b) { return rough[a] > rough[b]; });
		if(peaks.size() > 12)
			peaks.resize(12);
		const double length = std::max(1.0, m_time[part.to - 1] - m_time[part.from]);
		const double step = std::min(StepHz / 2.0, 0.1 / length);
		std::vector<Fit> fits;
		Fit best;
		for(const size_t f : peaks)
		{
			const double middle = LowHz + f * StepHz;
			Fit fit;
			for(double hz = middle - 1.5 * StepHz; hz <= middle + 1.5 * StepHz; hz += step)
			{
				if(const double score = std::abs(Total(part.from, part.to, hz)); score > fit.score)
					fit = {hz, score};
			}
			fits.push_back(fit);
			if(fit.score > best.score)
				best = fit;
		}
		const double enough = best.score - 0.04 * (part.to - part.from);
		for(const Fit &fit : fits)
		{
			if(fit.score >= enough && std::abs(std::log(fit.hz / 60.0)) < std::abs(std::log(best.hz / 60.0)))
				best = fit;
		}
		return best;
	}

public:
	Finder(const std::vector<uint32> &chords, double rate) : m_rate(rate)
	{
		for(const uint32 chord : chords)
			m_time.push_back(chord / rate);
	}

	std::vector<Run> Find()
	{
		std::vector<Run> runs;
		if(m_time.size() < 100 || m_time.back() > 1200.0)
			return runs;
		// Суммы по секундам: стоимость любого отрезка — разность двух.
		const size_t hops = static_cast<size_t>(m_time.back()) + 2;
		std::vector<size_t> edge(hops);
		for(size_t h = 0; h < hops; h++)
			edge[h] = std::distance(m_time.begin(), std::lower_bound(m_time.begin(), m_time.end(), static_cast<double>(h)));
		m_prefix.assign(hops, std::vector<std::complex<float>>(Frequencies));
		std::vector<Sum> sums(Frequencies);
		for(size_t h = 1; h < hops; h++)
		{
			for(size_t i = edge[h - 1]; i < edge[h]; i++)
			{
				Sum value = std::polar(1.0, TwoPi * std::fmod(m_time[i] * LowHz, 1.0));
				const Sum turn = std::polar(1.0, TwoPi * std::fmod(m_time[i] * StepHz, 1.0));
				for(size_t f = 0; f < Frequencies; f++)
				{
					sums[f] += value;
					value = Sum(value.real() * turn.real() - value.imag() * turn.imag(), value.real() * turn.imag() + value.imag() * turn.real());
				}
			}
			for(size_t f = 0; f < Frequencies; f++)
				m_prefix[h][f] = std::complex<float>(sums[f]);
		}
		std::vector<double> total(hops, -1.0e9);
		std::vector<size_t> before(hops, 0);
		total[0] = 0.0;
		for(size_t h = 1; h < hops; h++)
		{
			for(size_t g = h > LongestHops ? h - LongestHops : 0; g < h; g++)
			{
				float highest = 0.0f;
				for(size_t f = 0; f < Frequencies; f++)
					highest = std::max(highest, std::norm(m_prefix[h][f] - m_prefix[g][f]));
				if(const double value = total[g] + std::sqrt(highest) - Price; value > total[h])
				{
					total[h] = value;
					before[h] = g;
				}
			}
		}
		std::vector<Part> parts;
		for(size_t h = hops - 1; h > 0; h = before[h])
		{
			const size_t from = edge[before[h]], to = (h == hops - 1) ? m_time.size() : edge[h];
			if(from < to)
				parts.insert(parts.begin(), Part{from, to, {{before[h], h}}});
		}
		std::vector<Fit> fits;
		for(const Part &part : parts)
			fits.push_back(Best(part));
		for(size_t i = 1; i < parts.size();)
		{
			Part joint = parts[i - 1];
			joint.to = parts[i].to;
			joint.hops.insert(joint.hops.end(), parts[i].hops.begin(), parts[i].hops.end());
			const Fit fit = Best(joint);
			if(fit.score <= fits[i - 1].score + fits[i].score - Price)
			{
				i++;
				continue;
			}
			parts[i - 1] = std::move(joint);
			fits[i - 1] = fit;
			parts.erase(parts.begin() + i);
			fits.erase(fits.begin() + i);
			i = std::max<size_t>(1, i - 1);
		}
		// Граница — тот аккорд, с которого новая сетка подходит лучше прежней.
		constexpr size_t Around = 25;
		for(size_t i = 1; i < parts.size(); i++)
		{
			const size_t from = parts[i - 1].from, to = parts[i].to;
			const size_t low = std::max(from + 1, parts[i].from > Around ? parts[i].from - Around : size_t(0)), high = std::min(to - 1, parts[i].from + Around);
			Sum left = Total(from, low, fits[i - 1].hz), right = Total(low, to, fits[i].hz);
			double best = -1.0;
			size_t border = parts[i].from;
			for(size_t at = low; at <= high; at++)
			{
				if(const double score = std::abs(left) + std::abs(right); score > best)
				{
					best = score;
					border = at;
				}
				left += Total(at, at + 1, fits[i - 1].hz);
				right -= Total(at, at + 1, fits[i].hz);
			}
			parts[i - 1].to = parts[i].from = border;
		}
		for(size_t i = 0; i < parts.size(); i++)
		{
			const Sum sum = Total(parts[i].from, parts[i].to, fits[i].hz);
			runs.push_back({parts[i].from, m_rate / fits[i].hz, std::arg(sum) / TwoPi * m_rate / fits[i].hz, std::abs(sum)});
		}
		return runs;
	}
};

}  // namespace ChordTempo

OPENMPT_NAMESPACE_END
