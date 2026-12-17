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
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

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

	std::array<float, NumPoints> m_reference{}, m_newest{}, m_part{};
	std::array<int32, NumPoints> m_whole{};
	double m_width = 0.0;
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

	// Где лежат места сравнения при куске такой ширины, от его середины: целые отсчёты и
	// доли. Ширина почти не меняется, а пересчёт на каждое сравнение стоил дороже самого сравнения.
	void SetWidth(double width)
	{
		if(width == m_width)
			return;
		m_width = width;
		const auto &points = Points();
		for(uint32 i = 0; i < NumPoints; i++)
		{
			const double offset = points[i] * width, whole = std::floor(offset);
			m_whole[i] = static_cast<int32>(whole);
			m_part[i] = static_cast<float>(offset - whole);
		}
	}

	void Take(std::array<float, NumPoints> &reference, const float *samples, double center) const
	{
		const int32 base = static_cast<int32>(center);
		const float part = static_cast<float>(center - base);
		for(uint32 i = 0; i < NumPoints; i++)
			reference[i] = At(samples + base + m_whole[i], part + m_part[i]);
	}

	// Сходство с образцом: 1 — та же волна. С exact громкость тоже должна совпасть.
	template <bool exact = false>
	float Similarity(const std::array<float, NumPoints> &reference, const float *samples, double center, uint32 count) const
	{
		const int32 base = static_cast<int32>(center);
		const float part = static_cast<float>(center - base);
		const float *from = samples + base;
		float sumA = 0.0f, sumB = 0.0f, squareA = 0.0f, squareB = 0.0f, cross = 0.0f;
#if defined(_M_X64) || defined(__SSE2__)
		static_assert(NumPoints % 4 == 0 && NumCoarse % 4 == 0);
		__m128 sums[5] = {_mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps()};
		const __m128 parts = _mm_set1_ps(part), one = _mm_set1_ps(1.0f);
		for(uint32 i = 0; i < count; i += 4)
		{
			// Доли в сумме доходят до двух: тогда нужна следующая пара отсчётов.
			__m128 fraction = _mm_add_ps(parts, _mm_loadu_ps(&m_part[i]));
			const __m128 carry = _mm_cmpge_ps(fraction, one);
			fraction = _mm_sub_ps(fraction, _mm_and_ps(carry, one));
			const int next = _mm_movemask_ps(carry);
			const auto pair = [&](uint32 lane) { return _mm_castpd_ps(_mm_load_sd(reinterpret_cast<const double *>(from + m_whole[i + lane] + ((next >> lane) & 1)))); };
			const __m128 first = _mm_movelh_ps(pair(0), pair(1)), second = _mm_movelh_ps(pair(2), pair(3));
			const __m128 left = _mm_shuffle_ps(first, second, _MM_SHUFFLE(2, 0, 2, 0)), right = _mm_shuffle_ps(first, second, _MM_SHUFFLE(3, 1, 3, 1));
			const __m128 a = _mm_loadu_ps(&reference[i]), b = _mm_add_ps(left, _mm_mul_ps(_mm_sub_ps(right, left), fraction));
			sums[0] = _mm_add_ps(sums[0], a);
			sums[1] = _mm_add_ps(sums[1], b);
			sums[2] = _mm_add_ps(sums[2], _mm_mul_ps(a, a));
			sums[3] = _mm_add_ps(sums[3], _mm_mul_ps(b, b));
			sums[4] = _mm_add_ps(sums[4], _mm_mul_ps(a, b));
		}
		const auto total = [](__m128 v)
		{
			v = _mm_add_ps(v, _mm_movehl_ps(v, v));
			return _mm_cvtss_f32(_mm_add_ss(v, _mm_shuffle_ps(v, v, 1)));
		};
		sumA = total(sums[0]);
		sumB = total(sums[1]);
		squareA = total(sums[2]);
		squareB = total(sums[3]);
		cross = total(sums[4]);
#else
		for(uint32 i = 0; i < count; i++)
		{
			const float a = reference[i], b = At(from + m_whole[i], part + m_part[i]);
			sumA += a;
			sumB += b;
			squareA += a * a;
			squareB += b * b;
			cross += a * b;
		}
#endif
		const float powerA = squareA - sumA * sumA / count, powerB = squareB - sumB * sumB / count;
		if(powerA <= 0.0f || powerB <= 0.0f)
			return 0.0f;
		const float common = cross - sumA * sumB / count;
		return exact ? 2.0f * common / (powerA + powerB) : common / std::sqrt(powerA * powerB);
	}

	// Доводит место на доли отсчёта. На пологом или ступенчатом фронте сам переход
	// гуляет на отсчёт-другой, и вся волна дрожала бы на пиксель. Дальше двух
	// отсчётов от перехода не уходит, поэтому ошибка не копится от кадра к кадру.
	double Refine(const float *samples, double at, double earliest, double latest) const
	{
		const double crossing = at;
		float score = Similarity(m_reference, samples, at, NumPoints);
		for(double step = 1.0; step > 0.01; step *= 0.5)
		{
			for(const double next : {at - step, at + step})
			{
				if(next < earliest || next > latest || std::fabs(next - crossing) > 2.0)
					continue;
				if(const float value = Similarity(m_reference, samples, next, NumPoints); value > score)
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
	void KeepNewest(const float *samples, double shortest)
	{
		const double newest = m_candidates.back().at;
		Take(m_newest, samples, newest);
		float best = 0.0f;
		for(auto &candidate : m_candidates)
		{
			candidate.score = (newest - candidate.at >= 2.0) ? Similarity<true>(m_newest, samples, candidate.at, NumCoarse) : 0.0f;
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
		SetWidth(compared - 2.0);
		if(!m_candidates.empty())
		{
			KeepNewest(samples, search / 4.0);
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
						candidate.score = Similarity(m_reference, samples, candidate.at, NumCoarse) + bonus(candidate);
					std::nth_element(m_candidates.begin(), m_candidates.begin() + MaxRefined, m_candidates.end(),
						[](const Candidate &a, const Candidate &b) { return a.score > b.score; });
					count = MaxRefined;
				}
				for(size_t i = 0; i < count; i++)
					m_candidates[i].score = Similarity(m_reference, samples, m_candidates[i].at, NumPoints) + bonus(m_candidates[i]);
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
						candidate.at = Refine(samples, candidate.at, half, latest);
						candidate.score = candidate.score * 0.02f
							+ Similarity(m_reference, samples, candidate.at, NumPoints) + bonus(candidate);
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
		Take(m_reference, samples, center);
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
