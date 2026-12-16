/*
 * ScopeStabilizer.h
 * -----------------
 * Purpose: Keeps a playing wave standing still in an oscilloscope
 * Notes  : Plain arithmetic without any window code, shared by the main
 *          oscilloscope, the channel grid and the pattern channel headers.
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

// Выбирает, с какого места показать волну, чтобы она стояла.
//
// Звук приходит порциями, и «самое свежее» каждый раз попадает на другую долю
// периода. Одного перехода через ноль мало: у волны FM их за период несколько,
// и картинка прыгает с одного на другой. Поэтому места-кандидаты — все переходы
// снизу вверх, а выбирается тот, вокруг которого волна больше всего похожа на
// прошлый кадр. Переход ставится в середину окна: если высота плывёт, края
// расходятся вдвое меньше, чем при привязке к левому краю.
//
// Искать можно только в самом свежем звуке, не дальше одного периода от конца.
// Иначе на прошлый кадр больше всего похож он сам: волна показывала бы один и
// тот же кусок, пока тот не выйдет из запаса, то есть раз в сорок миллисекунд.
class ScopeStabilizer
{
	static constexpr uint32 NumPoints = 384, NumCoarse = 48, MaxRefined = 16;
	// Ниже этого сходства считается, что зазвучало другое, и место выбирается заново.
	static constexpr float SameWave = 0.5f, SamePeriod = 0.7f, Unchanged = 0.99f, NearlySame = 0.02f;

	struct Candidate
	{
		double at;
		float prominence, score;
	};

	std::array<float, NumPoints> m_reference{}, m_newest{};
	std::vector<Candidate> m_candidates;
	float m_level = 0.0f;
	uint32 m_span = 0;  // Ширина сравниваемого куска; 0 — сравнивать пока не с чем

	// Места сравнения разбросаны по окну неравномерно: при ровном шаге волна,
	// период которой ему кратен, на всех сдвигах выглядела бы одинаково.
	static const std::array<float, NumPoints> &Points()
	{
		static const std::array<float, NumPoints> points = []()
		{
			std::array<float, NumPoints> result{};
			double at = 0.5;
			for(float &point : result)
			{
				point = static_cast<float>(at - 0.5);
				at += 0.6180339887498949;
				at -= std::floor(at);
			}
			return result;
		}();
		return points;
	}

	static float At(const float *samples, double position)
	{
		const uint32 index = static_cast<uint32>(position);
		const float fraction = static_cast<float>(position - index);
		return samples[index] + (samples[index + 1] - samples[index]) * fraction;
	}

	static void Take(std::array<float, NumPoints> &reference, const float *samples, double center, double width)
	{
		const auto &points = Points();
		for(uint32 i = 0; i < NumPoints; i++)
			reference[i] = At(samples, center + points[i] * width);
	}

	// Сходство с образцом: 1 — та же волна. С exact громкость тоже должна совпасть.
	template <bool exact = false>
	static float Similarity(const std::array<float, NumPoints> &reference, const float *samples, double center, double width, uint32 count)
	{
		const auto &points = Points();
		float sumA = 0.0f, sumB = 0.0f, squareA = 0.0f, squareB = 0.0f, cross = 0.0f;
		for(uint32 i = 0; i < count; i++)
		{
			const float a = reference[i], b = At(samples, center + points[i] * width);
			sumA += a;
			sumB += b;
			squareA += a * a;
			squareB += b * b;
			cross += a * b;
		}
		const float powerA = squareA - sumA * sumA / count, powerB = squareB - sumB * sumB / count;
		if(powerA <= 0.0f || powerB <= 0.0f)
			return 0.0f;
		const float common = cross - sumA * sumB / count;
		return exact ? 2.0f * common / (powerA + powerB) : common / std::sqrt(powerA * powerB);
	}

	// Доводит место на доли отсчёта. На пологом или ступенчатом фронте сам переход
	// гуляет на отсчёт-другой, и вся волна дрожала бы на пиксель. Дальше двух
	// отсчётов от перехода не уходит, поэтому ошибка не копится от кадра к кадру.
	double Refine(const float *samples, double at, double width, double earliest, double latest) const
	{
		const double crossing = at;
		float score = Similarity(m_reference, samples, at, width, NumPoints);
		for(double step = 1.0; step > 0.01; step *= 0.5)
		{
			for(const double next : {at - step, at + step})
			{
				if(next < earliest || next > latest || std::fabs(next - crossing) > 2.0)
					continue;
				if(const float value = Similarity(m_reference, samples, next, width, NumPoints); value > score)
				{
					score = value;
					at = next;
				}
			}
		}
		return at;
	}

	// Оставляет кандидатов последнего периода. Период — наименьшее расстояние до
	// места, которое похоже на самый свежий переход почти так же, как лучшее из
	// всех. Звук без периода (шум, аккорд) ограничивается коротким запасом. Пока же
	// звук не меняется вовсе, годится весь запас: там найдётся место, где крутой
	// фронт лёг на отсчёты так же, как в прошлый раз, и не дрожит.
	void KeepNewest(const float *samples, double width, double shortest)
	{
		const double newest = m_candidates.back().at;
		Take(m_newest, samples, newest, width);
		float best = 0.0f;
		for(auto &candidate : m_candidates)
		{
			candidate.score = (newest - candidate.at >= 2.0) ? Similarity<true>(m_newest, samples, candidate.at, width, NumCoarse) : 0.0f;
			best = std::max(best, candidate.score);
		}
		double period = 0.0;
		if(best >= SamePeriod)
		{
			for(auto candidate = m_candidates.rbegin(); candidate != m_candidates.rend(); ++candidate)
			{
				if(candidate->score >= best - 0.04f)
				{
					period = newest - candidate->at;
					break;
				}
			}
		}
		double oldest = newest - std::max(period, shortest);
		if(const auto same = std::find_if(m_candidates.begin(), m_candidates.end(), [](const Candidate &candidate) { return candidate.score >= Unchanged; });
			same != m_candidates.end())
			oldest = std::min(oldest, same->at);
		m_candidates.erase(m_candidates.begin(), std::find_if(m_candidates.begin(), m_candidates.end(),
			[oldest](const Candidate &candidate) { return candidate.at >= oldest; }));
	}

public:
	// Канал замолчал или показ начался заново: прошлый кадр больше не образец.
	void Reset() { m_span = 0; }

	// В samples лежат span + search отсчётов, самые свежие в конце. Возвращает
	// начало показа от 0 до search, дробное: у высокой ноты сдвиг на отсчёт заметен.
	double Find(const float *samples, uint32 span, uint32 search)
	{
		const uint32 total = span + search;
		if(span < 4 || search < 2)
			return search;
		// В коротком окне видна лишь часть периода, и сравнивать по ней нельзя:
		// сравнивается кусок пошире, насколько позволяет запас.
		const uint32 compared = std::max(span, search / 2);
		if(m_span != compared)
			m_span = 0;

		// Средний уровень с плавными краями: простое среднее качалось бы от того,
		// сколько неполных периодов попало в кусок, а с ним и пологие фронты.
		double sum = 0.0, weights = 0.0, cosine = 1.0, sine = 0.0;
		const double turn = 6.283185307179586 / total, turnCos = std::cos(turn), turnSin = std::sin(turn);
		for(uint32 i = 0; i < total; i++)
		{
			const double weight = 1.0 - cosine;
			sum += samples[i] * weight;
			weights += weight;
			const double next = cosine * turnCos - sine * turnSin;
			sine = sine * turnCos + cosine * turnSin;
			cosine = next;
		}
		const float measured = static_cast<float>(sum / weights);
		m_level = m_span ? m_level + (measured - m_level) * 0.1f : measured;
		const float level = m_level;

		// Выраженность перехода — площадь впадины перед ним и горба после него:
		// мелкая рябь даёт крохи, основной фронт — много, и порог не нужен.
		m_candidates.clear();
		const double half = compared * 0.5, latest = total - half - 1.0;
		float lobe = 0.0f;
		bool open = false;  // Горб последнего кандидата ещё не кончился
		for(uint32 i = 1; i < total; i++)
		{
			const float before = samples[i - 1] - level, value = samples[i] - level;
			if(before <= 0.0f && value > 0.0f)
			{
				const double at = i - 1 + static_cast<double>(before / (before - value));
				open = (at >= half && at <= latest);
				if(open)
					m_candidates.push_back({at, -lobe, 0.0f});
				lobe = 0.0f;
			} else if(before > 0.0f && value <= 0.0f)
			{
				if(open)
					m_candidates.back().prominence += lobe;
				open = false;
				lobe = 0.0f;
			}
			lobe += value;
		}
		if(open)
			m_candidates.back().prominence += lobe;

		double center = latest;
		const double width = compared - 2.0;
		if(!m_candidates.empty())
		{
			KeepNewest(samples, width, search / 4.0);
			float highest = 0.0f;
			for(const auto &candidate : m_candidates)
				highest = std::max(highest, candidate.prominence);
			const auto byScore = [](const Candidate &a, const Candidate &b) { return a.score < b.score; };
			// Среди одинаковых побеждает выраженный: так после новой ноты все
			// кадры сходятся к одному и тому же фронту.
			const auto bonus = [highest](const Candidate &c) { return (highest > 0.0f) ? c.prominence / highest * 0.02f : 0.0f; };
			bool same = false;
			if(m_span)
			{
				size_t count = m_candidates.size();
				if(count > MaxRefined)
				{
					for(auto &candidate : m_candidates)
						candidate.score = Similarity(m_reference, samples, candidate.at, width, NumCoarse) + bonus(candidate);
					std::nth_element(m_candidates.begin(), m_candidates.begin() + MaxRefined, m_candidates.end(),
						[](const Candidate &a, const Candidate &b) { return a.score > b.score; });
					count = MaxRefined;
				}
				for(size_t i = 0; i < count; i++)
					m_candidates[i].score = Similarity(m_reference, samples, m_candidates[i].at, width, NumPoints) + bonus(m_candidates[i]);
				auto best = std::max_element(m_candidates.begin(), m_candidates.begin() + count, byScore);
				if(best->score >= SameWave)
				{
					// Крутой фронт ложится на отсчёты в каждом периоде по-своему, и до
					// подгонки разница между почти равными местами случайна: сравнивать их
					// надо уже подогнанными. Прежнее сходство решает, только если равны и они.
					const float close = best->score - NearlySame;
					for(size_t i = 0; i < count; i++)
					{
						Candidate &candidate = m_candidates[i];
						if(candidate.score < close)
							continue;
						candidate.at = Refine(samples, candidate.at, width, half, latest);
						candidate.score = candidate.score * 0.02f
							+ Similarity(m_reference, samples, candidate.at, width, NumPoints) + bonus(candidate);
					}
					best = std::max_element(m_candidates.begin(), m_candidates.begin() + count, byScore);
					center = best->at;
					same = true;
				}
			}
			if(!same)
			{
				for(auto &candidate : m_candidates)
					candidate.score = candidate.prominence;
				center = std::max_element(m_candidates.begin(), m_candidates.end(), byScore)->at;
			}
		}

		m_span = compared;
		Take(m_reference, samples, center, width);
		return std::clamp(center - span * 0.5, 0.0, static_cast<double>(search));
	}

	// Размах волны в каждом столбце: draw(x, low, high). Края столбца дробные и
	// берутся по прямой между отсчётами, иначе при сдвиге на долю отсчёта
	// столбцы высокой ноты мерцали бы. total — сколько отсчётов в samples.
	template <typename Draw>
	static void ForEachColumn(const float *samples, uint32 total, double start, uint32 span, int width, Draw &&draw)
	{
		if(total < 2 || width <= 0)
			return;
		const double step = static_cast<double>(span) / width, last = total - 1.001;
		const auto clamp = [last](double at) { return std::clamp(at, 0.0, last); };
		double from = clamp(start);
		float edge = At(samples, from);
		for(int x = 0; x < width; x++)
		{
			const double to = clamp(start + (x + 1) * step);
			const float next = At(samples, to);
			float low = std::min(edge, next), high = std::max(edge, next);
			for(uint32 i = static_cast<uint32>(from) + 1; i <= static_cast<uint32>(to); i++)
			{
				low = std::min(low, samples[i]);
				high = std::max(high, samples[i]);
			}
			draw(x, low, high);
			from = to;
			edge = next;
		}
	}
};

OPENMPT_NAMESPACE_END
