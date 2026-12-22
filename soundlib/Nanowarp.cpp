/*
 * Nanowarp.cpp
 * ------------
 * Purpose: Offline time stretching that keeps transients sharp.
 * Notes  : C++ port of nanowarp, https://github.com/neputevshina/nanowarp (commit 78b19ed)
 *          Copyright 2025-2027 neputevshina
 *
 *          Licensed under the Apache License, Version 2.0 (the "License"); you may not use this file
 *          except in compliance with the License. You may obtain a copy of the License at
 *          http://www.apache.org/licenses/LICENSE-2.0
 *          Unless required by applicable law or agreed to in writing, software distributed under the
 *          License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND.
 *
 *          Changes from the original:
 *          - only the default quality and reset modes; no pitch or formant shifting
 *          - the whole time map is known in advance, its points between transients are kept,
 *            and the sound after the last transient is stretched to the end of the map
 *          - opposite channels do not cancel each other in the reference signal
 *          - own FFT and running maximum, fewer transforms, single precision spectra
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "Nanowarp.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>

OPENMPT_NAMESPACE_BEGIN

namespace Nanowarp
{

namespace
{

using Real = float;
constexpr double Pi = 3.14159265358979323846;

struct Complex
{
	Real re = 0, im = 0;
};

inline Complex operator+(Complex a, Complex b) { return {a.re + b.re, a.im + b.im}; }
inline Complex operator-(Complex a, Complex b) { return {a.re - b.re, a.im - b.im}; }
inline Complex operator*(Complex a, Complex b) { return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; }
inline Complex operator*(Complex a, Real b) { return {a.re * b, a.im * b}; }
inline Real Abs(Complex a) { return std::sqrt(a.re * a.re + a.im * a.im); }
inline Complex TurnBack(Complex a) { return {a.im, -a.re}; }  // * -i

// Вещественное БПФ размера 2^a 3^b 5^c через комплексное вдвое короче (Стокгем: без перестановки).
// Масштаб не нормирован в обе стороны.
class FFT
{
public:
	explicit FFT(int size)
		: m_size{size}, m_half{size / 2}, m_turn(m_half + 1), m_a(m_half), m_b(m_half)
	{
		for(int i = 0; i <= m_half; i++)
			m_turn[i] = Unit(i, size);
		int left = m_half, done = 1;
		while(left > 1)
		{
			const int radix = left % 4 == 0 ? 4 : left % 2 == 0 ? 2 : left % 3 == 0 ? 3 : 5;
			left /= radix;
			Stage stage{radix, done, left, {}};
			for(int k = 0; k < left; k++)
				for(int r = 1; r < radix; r++)
					stage.turn.push_back(Unit(static_cast<int64>(k) * r, static_cast<int64>(left) * radix));
			m_stages.push_back(std::move(stage));
			done *= radix;
		}
	}

	static int Size(int at)
	{
		for(int n = std::max(32, (at + 31) / 32 * 32);; n += 32)
		{
			int left = n;
			for(int p : {2, 3, 5})
				while(left % p == 0)
					left /= p;
			if(left == 1)
				return n;
		}
	}

	void Forward(const Real *in, Complex *out)
	{
		std::memcpy(static_cast<void *>(m_a.data()), in, m_size * sizeof(Real));
		const Complex *z = Transform();
		for(int k = 0; k <= m_half; k++)
		{
			const Complex a = z[k == m_half ? 0 : k], b = z[k == 0 ? 0 : m_half - k];
			const Complex even{(a.re + b.re) / 2, (a.im - b.im) / 2}, odd{(a.im + b.im) / 2, (b.re - a.re) / 2};
			out[k] = even + m_turn[k] * odd;
		}
	}

	// Мнимые части нулевой и последней частот не используются.
	void Inverse(const Complex *in, Real *out)
	{
		for(int k = 0; k < m_half; k++)
		{
			Complex a = in[k], b = in[m_half - k];
			if(k == 0)
				a.im = b.im = 0;
			const Complex even{a.re + b.re, a.im - b.im}, diff{a.re - b.re, a.im + b.im}, t = m_turn[k];
			const Complex odd{diff.re * t.re + diff.im * t.im, diff.im * t.re - diff.re * t.im};
			m_a[k] = {even.re - odd.im, -(even.im + odd.re)};
		}
		const Complex *z = Transform();
		for(int i = 0; i < m_half; i++)
		{
			out[2 * i] = z[i].re;
			out[2 * i + 1] = -z[i].im;
		}
	}

private:
	struct Stage
	{
		int radix, stride, count;
		std::vector<Complex> turn;
	};

	int m_size, m_half;
	std::vector<Complex> m_turn, m_a, m_b;
	std::vector<Stage> m_stages;

	static Complex Unit(int64 i, int64 n)
	{
		const double angle = -2 * Pi * static_cast<double>(i) / static_cast<double>(n);
		return {static_cast<Real>(std::cos(angle)), static_cast<Real>(std::sin(angle))};
	}

	const Complex *Transform()
	{
		Complex *x = m_a.data(), *y = m_b.data();
		for(const Stage &stage : m_stages)
		{
			const int s = stage.stride, m = stage.count, step = s * m;
			for(int k = 0; k < m; k++)
			{
				const Complex *in = x + k * s, *w = stage.turn.data() + k * (stage.radix - 1);
				Complex *out = y + k * s * stage.radix;
				switch(stage.radix)
				{
				case 2:
					for(int i = 0; i < s; i++)
					{
						const Complex a = in[i], b = in[i + step];
						out[i] = a + b;
						out[i + s] = (a - b) * w[0];
					}
					break;
				case 3:
					for(int i = 0; i < s; i++)
					{
						const Complex a = in[i], b = in[i + step], c = in[i + 2 * step];
						const Complex sum = b + c, mid = a - sum * Real(0.5), side = TurnBack((b - c) * Real(0.86602540378443864676));
						out[i] = a + sum;
						out[i + s] = (mid + side) * w[0];
						out[i + 2 * s] = (mid - side) * w[1];
					}
					break;
				case 4:
					for(int i = 0; i < s; i++)
					{
						const Complex a = in[i], b = in[i + step], c = in[i + 2 * step], d = in[i + 3 * step];
						const Complex ac = a + c, bd = b + d, am = a - c, bm = TurnBack(b - d);
						out[i] = ac + bd;
						out[i + s] = (am + bm) * w[0];
						out[i + 2 * s] = (ac - bd) * w[1];
						out[i + 3 * s] = (am - bm) * w[2];
					}
					break;
				default:
					for(int i = 0; i < s; i++)
					{
						constexpr Real C1 = Real(0.30901699437494742410), C2 = Real(-0.80901699437494742410), S1 = Real(0.95105651629515357212), S2 = Real(0.58778525229247312917);
						const Complex a = in[i], b = in[i + step], c = in[i + 2 * step], d = in[i + 3 * step], e = in[i + 4 * step];
						const Complex be = b + e, cd = c + d, bm = b - e, cm = c - d;
						const Complex p = a + be * C1 + cd * C2, q = a + be * C2 + cd * C1;
						const Complex u = TurnBack(bm * S1 + cm * S2), v = TurnBack(bm * S2 - cm * S1);
						out[i] = a + be + cd;
						out[i + s] = (p + u) * w[0];
						out[i + 2 * s] = (q + v) * w[1];
						out[i + 3 * s] = (q - v) * w[2];
						out[i + 4 * s] = (p - u) * w[3];
					}
					break;
				}
			}
			std::swap(x, y);
		}
		return x;
	}
};


// Точка карты времени. reset — кусок до следующей точки играет атаку без растяжения.
struct Mark
{
	double in, out;
	bool reset;
};


class TimeMap
{
public:
	std::vector<Mark> marks;

	double In(double out)
	{
		if(out >= marks.back().out)
			return marks.back().in + out - marks.back().out;
		if(out < marks.front().out)
			return marks.front().in + out - marks.front().out;
		const auto &a = marks[Find(out)], &b = marks[m_at + 1];
		return a.in + (b.in - a.in) * (out - a.out) / (b.out - a.out);
	}
	// Во сколько раз здесь длиннее, чем в записи.
	double Factor(double out)
	{
		const size_t i = out >= marks.back().out ? marks.size() - 2 : out < marks.front().out ? 0 : Find(out);
		return (marks[i + 1].out - marks[i].out) / (marks[i + 1].in - marks[i].in);
	}
	bool Reset(double out) { return out < marks.back().out && out >= marks.front().out && marks[Find(out)].reset; }

private:
	size_t m_at = 0;

	size_t Find(double out)
	{
		if(m_at + 1 >= marks.size() || marks[m_at].out > out)
			m_at = 0;
		while(marks[m_at + 1].out <= out)
			m_at++;
		return m_at;
	}
};


// Максимум последних size значений.
class RunningMax
{
public:
	explicit RunningMax(int64 size) : m_size{size} { }

	double Filter(double v)
	{
		while(!m_items.empty() && m_items.back().second <= v)
			m_items.pop_back();
		m_items.emplace_back(m_at, v);
		if(m_items.front().first <= m_at - m_size)
			m_items.pop_front();
		m_at++;
		return m_items.front().second;
	}

private:
	std::deque<std::pair<int64, double>> m_items;
	int64 m_size, m_at = 0;
};


class Warper
{
public:
	Warper(int channels, uint32 sampleRate, const std::vector<Point> &map, const Reader &read)
		: m_channels{channels}, m_rate{sampleRate}, m_read{read}, m_map{map}
	{
	}

	bool Run(const Writer &write, std::atomic<float> &progress, const std::atomic<bool> &abort)
	{
		std::vector<double> onsets;
		if(!FindOnsets(onsets, progress, abort))
			return false;
		BendMap(onsets);
		return Warp(write, progress, abort);
	}

private:
	static constexpr int Overlap = 6;
	static constexpr int Bands = 128;         // полосы детектора атак
	static constexpr int PickingMs = 200;     // не чаще одной атаки за это время
	static constexpr double MinPeak = 1.1;    // во столько раз атака заметнее среднего вокруг
	static constexpr int BaseWindow = 3600;   // при 48 кГц
	static constexpr int HighRidge = 5;       // линия выше стольких полос за раз — атака
	static constexpr int LongRidge = 8;       // линия дольше стольких шагов — тон
	static constexpr int Influence = 2;       // полосы вокруг тона, которые не сбрасываются
	static constexpr int TransientLength = 6; // шагов

	enum : uint8 { Right = 1, Down = 2, Up = 4 };

	struct Arrow
	{
		int bin;
		uint8 dir;
	};
	struct Item
	{
		Real level;
		int bin;  // со знаком: ~bin — прошлый кадр
	};

	const int m_channels;
	const uint32 m_rate;
	const Reader &m_read;
	const std::vector<Point> &m_map;
	TimeMap m_scan;
	bool m_opposite = false;

	int Scale(int size) const
	{
		const int n = static_cast<int>(std::ceil(size * (m_rate / 48000.0)));
		return (n + Overlap - 1) / Overlap * Overlap;
	}

	static double Bessel(double x)
	{
		double sum = 1, term = 1;
		for(int k = 1; k < 200 && term > sum * 1e-17; k++)
		{
			term *= (x / 2 / k) * (x / 2 / k);
			sum += term;
		}
		return sum;
	}

	// Несимметричное окно Олли Ниемитало: резкий край справа.
	static std::vector<Real> SharpWindow(int n)
	{
		static constexpr double A[] = {2.57392230162633461887, -1.58661480271141974718, 3.80257516644523141380, -1.93437090055110760822, -3.27163999159752183488, 3.26617449847621266201, -0.30335261753524439543, -0.92126091064427817479, 2.33100177294084742741, -1.19953922321306438725, -1.25098147932225423062, 0.99132076607048635886, -0.34506787787355830410, -0.04028033685700077582, 0.55461815542612269425, -0.21882110175036428856, -0.10756484378756643594, 0.06025986430527170007, -0.05777077835678736534, 0.00920984524892982936, 0.01501989089735343216};
		std::vector<double> w(n, 0.0);
		for(int i = n / 4; i < n * 7 / 8; i++)
		{
			const double x = 2 * Pi * ((i + 0.5) / n - 1.75);
			w[i] = A[0];
			for(int k = 1; k <= 10; k++)
				w[i] += A[k * 2 - 1] * std::cos(k * x) + A[k * 2] * std::sin(k * x);
		}
		for(int i = 0; i < n / 8; i++)
			w[n - 1 - i] = (1 - w[n * 3 / 4 - 1 - i] * w[n * 3 / 4 + i]) / w[n / 2 + i];
		std::vector<Real> out(n, Real(0));
		for(int i = 0; i < n * 6 / 8; i++)
			out[i] = static_cast<Real>(w[i + n / 4]);
		return out;
	}

	bool FindOnsets(std::vector<double> &onsets, std::atomic<float> &progress, const std::atomic<bool> &abort)
	{
		const int size = FFT::Size(Scale(1024)), bins = size / 2 + 1, hop = size / 16;
		const int64 length = static_cast<int64>(m_map.back().in);
		FFT fft{size};
		const std::vector<Real> window = SharpWindow(size);
		std::vector<Real> grain(size), previous(bins, Real(0)), level(bins);
		std::vector<Complex> spectrum(bins);
		std::array<int, Bands> from, to;
		const double k = std::log(static_cast<double>(bins)) / Bands;
		for(int i = 0; i < Bands; i++)
		{
			from[i] = static_cast<int>(std::exp((i - 1) * k));
			to[i] = std::min(bins - 1, static_cast<int>(std::ceil(std::exp((i + 1) * k))));
		}

		// Кривая новизны: насколько каждая полоса громче, чем была. Кадры складываются внахлёст,
		// и хранить нужно только окно поиска максимума.
		const int step = static_cast<int>((static_cast<int64>(PickingMs) * m_rate / 1000 + 1) | 1) + 1, half = step / 2;
		RunningMax filter{step};
		std::vector<double> curve(size, 0.0), ring(step, 0.0);
		double total = 0;
		int64 at = 0, last = 0;
		double mid = 0, side = 0;
		for(int64 pos = 0; pos <= length + half; pos += hop)
		{
			if((pos / hop) % 64 == 0)
			{
				if(abort)
					return false;
				progress = static_cast<float>(0.1 * pos / std::max(length, int64(1)));
			}
			std::fill(level.begin(), level.end(), Real(0));
			std::array<std::vector<float>, 2> &raw = m_grain;
			for(int c = 0; c < m_channels; c++)
			{
				raw[c].resize(size);
				m_read(c, pos, size, raw[c].data());
				for(int i = 0; i < size; i++)
					grain[i] = raw[c][i] * window[i];
				fft.Forward(grain.data(), spectrum.data());
				for(int w = 0; w < bins; w++)
					level[w] += Abs(spectrum[w]);
			}
			if(m_channels == 2)
			{
				for(int i = 0; i < hop; i++)
				{
					const double l = raw[0][i], r = raw[1][i];
					mid += (l + r) * (l + r);
					side += (l - r) * (l - r);
				}
			}
			double novelty = 0;
			for(int b = 0; b < Bands; b++)
			{
				double sum = 0;
				Real peak = 0;
				for(int w = from[b]; w < to[b]; w++)
				{
					sum += level[w];
					peak = std::max(peak, previous[w]);
				}
				if(peak > 0 && to[b] > from[b])
					novelty += sum / (to[b] - from[b]) / peak;
			}
			std::swap(level, previous);
			for(int i = 0; i < size; i++)
				curve[i] += novelty * window[size - 1 - i];
			for(int i = 0; i < hop; i++, at++)
			{
				// Пик ищем в середине окна. На ровном звуке новизна почти постоянна, и её рябь — не атаки.
				const double now = curve[i];
				double &slot = ring[static_cast<size_t>(at % step)];
				total += now - slot;
				slot = now;
				if(at < half)
					continue;
				const int64 place = at - half;
				const double before = ring[static_cast<size_t>(place % step)];
				if(filter.Filter(now) == before && place - last > half && before * std::min(at + 1, int64(step)) > total * MinPeak)
				{
					onsets.push_back(static_cast<double>(place));
					last = place;
				}
			}
			std::copy(curve.begin() + hop, curve.end(), curve.begin());
			std::fill(curve.end() - hop, curve.end(), 0.0);
		}
		// Противофазные каналы в сумме дали бы тишину, а по ней строятся фазы обоих.
		m_opposite = mid < side * 1e-3;
		return true;
	}

	// Вокруг атак запись идёт со своей скоростью, а растягивается то, что между ними.
	void BendMap(const std::vector<double> &onsets)
	{
		TimeMap map;
		for(const Point &p : m_map)
			map.marks.push_back({p.in, p.out, false});
		const double hop = m_hop = FFT::Size(Scale(BaseWindow) * 2) / 2 / Overlap;
		auto &marks = m_scan.marks;
		marks.push_back({0, 0, false});
		size_t next = 1, segment = 0;
		// Точки карты между атаками остаются, если до соседних не меньше шага.
		const auto keep = [&](double before)
		{
			for(; next + 1 < m_map.size() && m_map[next].out < before - hop; next++)
				if(m_map[next].out > marks.back().out + hop && m_map[next].in > marks.back().in)
					marks.push_back({m_map[next].in, m_map[next].out, false});
			while(next + 1 < m_map.size() && m_map[next].out < before)
				next++;
		};
		double busy = 0;
		for(const double in : onsets)
		{
			while(segment + 2 < m_map.size() && m_map[segment + 1].in <= in)
				segment++;
			const Point &a = m_map[segment], &b = m_map[segment + 1];
			const double speed = (b.in - a.in) / (b.out - a.out), out = a.out + (in - a.in) / speed;
			const double r = (speed < 1 ? std::max(std::trunc(TransientLength * speed), 1.0) : TransientLength) * hop / 2;
			if(out - r * 2 < busy || in + r >= m_map.back().in || out + r >= m_map.back().out)
				continue;
			busy = out + r * 2;
			keep(out - r);
			if(in - r <= marks.back().in || out - r <= marks.back().out)
				continue;
			marks.push_back({in - r, out - r, true});
			marks.push_back({in + r, out + r, false});
		}
		keep(m_map.back().out);
		marks.push_back({m_map.back().in, m_map.back().out, false});
	}

	int m_hop = 0;
	std::array<std::vector<float>, 2> m_grain;

	bool Warp(const Writer &write, std::atomic<float> &progress, const std::atomic<bool> &abort)
	{
		const int size = m_hop * Overlap * 2, window = size / 2, bins = size / 2 + 1, hop = m_hop;
		FFT fft{size};
		// Окна: анализ, его производная, взвешенное по времени и синтез.
		std::vector<Real> wa(window), wd(window), wt(window), ws(window);
		{
			std::vector<double> w(window), sum(window, 0.0);
			const double alpha = 3 * Pi, top = Bessel(alpha);
			for(int i = 0; i < window; i++)
			{
				const double x = 2.0 * i / window - 1;
				w[i] = Bessel(alpha * std::sqrt(std::max(0.0, 1 - x * x))) / top;
			}
			for(int i = 0; i < window; i++)
				for(int k = 0; k < Overlap; k++)
					sum[i] += w[(i + k * hop) % window] * w[(i + k * hop) % window];
			double gain = 0;
			for(int i = 0; i < window; i++)
				gain += w[i] * w[i] * sum[i] / window;
			const double scale = 1 / (static_cast<double>(size) * Overlap * gain);
			// Производная окна Кайзера: I0' = I1, у края конечна.
			for(int i = 0; i < window; i++)
			{
				const double x = 2.0 * i / window - 1, root = std::sqrt(std::max(0.0, 1 - x * x)), z = alpha * root;
				// I1(z) / z = сумма (z²/4)^k / (k! (k+1)!) / 2
				double part = 0.5, total = 0.5;
				for(int k = 1; k < 200 && part > total * 1e-17; k++)
				{
					part *= z * z / 4 / k / (k + 1);
					total += part;
				}
				const double slope = -total * alpha * alpha * x * 2 / window / top;
				wa[i] = static_cast<Real>(w[i]);
				wd[i] = static_cast<Real>(i ? -slope * window : 0.0);
				wt[i] = static_cast<Real>(w[i] * (-window / 2.0 + (window + 1) * static_cast<double>(i) / window));
				ws[i] = static_cast<Real>(w[i] * sum[i] * scale);
			}
		}

		const int64 total = std::llround(m_map.back().out);
		const int refs = m_channels;
		std::vector<Real> scratch(size), sum(window), level(bins), next(bins), fadv(bins), tadv(bins), phase(bins, Real(0)), eq(bins, Real(1));
		std::vector<Complex> mid(bins), midNext(bins), midD(bins), midT(bins), midDNext(bins), midTNext(bins), out(bins);
		std::array<std::vector<Complex>, 2> now, ahead;
		std::array<std::vector<Real>, 2> tail;
		for(int c = 0; c < refs; c++)
		{
			now[c].resize(bins);
			ahead[c].resize(bins);
			tail[c].assign(window, Real(0));
			m_grain[c].resize(window);
		}
		std::vector<uint8> ridges(bins, 0), armed(bins);
		std::vector<Real> trace(bins, Real(0)), spread(bins);
		std::vector<Arrow> arrows, arrowsBefore;
		std::vector<Item> heap;
		std::vector<float> block(static_cast<size_t>(hop) * m_channels);
		arrows.reserve(bins * 2);
		arrowsBefore.reserve(bins * 2);
		heap.reserve(bins * 2);

		const auto transform = [&](const std::vector<Real> &w, const auto &in, std::vector<Complex> &to)
		{
			for(int i = 0; i < window; i++)
				scratch[i] = in[i] * w[i];
			std::fill(scratch.begin() + window, scratch.end(), Real(0));
			fft.Forward(scratch.data(), to.data());
		};
		// Спектры куска записи с центром в at.
		const auto analyze = [&](double at)
		{
			const int64 from = static_cast<int64>(at) - window / 2;
			std::fill(sum.begin(), sum.end(), Real(0));
			for(int c = 0; c < refs; c++)
			{
				m_read(c, from, window, m_grain[c].data());
				const Real sign = (c && m_opposite) ? Real(-1) : Real(1);
				for(int i = 0; i < window; i++)
					sum[i] += m_grain[c][i] * sign;
				transform(wa, m_grain[c], ahead[c]);
			}
			for(int w = 0; w < bins; w++)
			{
				midNext[w] = refs == 1 ? ahead[0][w] : m_opposite ? ahead[0][w] - ahead[1][w] : ahead[0][w] + ahead[1][w];
				next[w] = Abs(midNext[w]);
			}
			transform(wd, sum, midDNext);
			transform(wt, sum, midTNext);
		};
		const auto advance = [&]
		{
			std::swap(now, ahead);
			std::swap(mid, midNext);
			std::swap(level, next);
			std::swap(midD, midDNext);
			std::swap(midT, midTNext);
		};

		double factor = 0;
		bool first = true;
		int64 done = -window;
		for(int64 pos = -window / 2; done < total; pos += hop)
		{
			if(abort)
				return false;
			progress = static_cast<float>(0.1 + 0.9 * std::clamp(static_cast<double>(pos) / std::max(total, int64(1)), 0.0, 1.0));
			const double at = static_cast<double>(pos), stretch = m_scan.Factor(at);
			if(first)
			{
				analyze(m_scan.In(at));
				first = false;
			}
			advance();
			analyze(m_scan.In(at + hop));

			FindArrows(level, next, heap, armed, arrows, ridges);
			Trace(trace, spread, ridges);

			// Частные производные фазы методом переназначения.
			const double tscale = static_cast<double>(size) / hop / 2;
			const Real perBin = static_cast<Real>(Pi / tscale), perIm = static_cast<Real>(1 / tscale), delay = static_cast<Real>(-Pi * stretch / bins);
			for(int w = 0; w < bins; w++)
			{
				const Complex x = mid[w];
				const Real power = x.re * x.re + x.im * x.im;
				if(power > 0)
				{
					const Real inv = 1 / power;
					fadv[w] = (midT[w].re * x.re + midT[w].im * x.im) * inv * delay - static_cast<Real>(Pi / 2);
					tadv[w] = perBin * w + (midD[w].im * x.re - midD[w].re * x.im) * inv * perIm;
					if(!std::isfinite(fadv[w]))
						fadv[w] = 0;
					if(!std::isfinite(tadv[w]))
						tadv[w] = 0;
				} else
				{
					fadv[w] = tadv[w] = 0;
				}
			}
			// Направления — из прошлого кадра: он уже видел этот.
			for(const Arrow &a : arrowsBefore)
			{
				if(a.dir == Right)
				{
					const Real p = phase[a.bin];
					phase[a.bin] = p - std::nearbyint(p * static_cast<Real>(0.5 / Pi)) * static_cast<Real>(2 * Pi) + tadv[a.bin];
				} else if(a.dir == Down)
				{
					phase[a.bin - 1] = phase[a.bin] - fadv[a.bin - 1];
				} else
				{
					phase[a.bin + 1] = phase[a.bin] + fadv[a.bin + 1];
				}
			}
			std::swap(arrows, arrowsBefore);

			if(stretch != factor)
				Compensate(eq, stretch);
			factor = stretch;

			const bool reset = m_scan.Reset(at);
			const Real tone = static_cast<Real>(LongRidge * std::max(1.0, stretch));
			for(int w = 0; w < bins; w++)
			{
				if(reset && spread[w] <= tone)
				{
					phase[w] = std::atan2(mid[w].im, mid[w].re);
					out[w] = {1, 0};
					continue;
				}
				// Поворот от исходной фазы к новой: он общий для каналов, и разность фаз между ними остаётся.
				const Real l = level[w];
				const Real p = phase[w];
				out[w] = l > 0 ? Complex{eq[w] * std::cos(p), eq[w] * std::sin(p)} * Complex{mid[w].re / l, -mid[w].im / l} : Complex{0, 0};
			}

			for(int c = 0; c < refs; c++)
			{
				auto &spectrum = now[c];
				for(int w = 0; w < bins; w++)
					spectrum[w] = spectrum[w] * out[w];
				fft.Inverse(spectrum.data(), scratch.data());
				for(int i = 0; i < window; i++)
					tail[c][i] += scratch[i] * ws[i];
			}
			const int skip = static_cast<int>(std::clamp(-done, int64(0), int64(hop))), count = static_cast<int>(std::min(int64(hop), total - done));
			if(count > skip)
			{
				for(int i = skip; i < count; i++)
					for(int c = 0; c < m_channels; c++)
						block[static_cast<size_t>(i - skip) * m_channels + c] = static_cast<float>(tail[c][i]);
				write(block.data(), count - skip);
			}
			for(int c = 0; c < refs; c++)
			{
				std::copy(tail[c].begin() + hop, tail[c].end(), tail[c].begin());
				std::fill(tail[c].end() - hop, tail[c].end(), Real(0));
			}
			done += hop;
		}
		progress = 1.0f;
		return true;
	}

	// Куда вести фазу: от громких полос к тихим, вперёд по времени и вверх-вниз по частоте.
	// Průša, Z., & Holighaus, N. (2017). Phase vocoder done right.
	static void FindArrows(const std::vector<Real> &level, const std::vector<Real> &next, std::vector<Item> &heap, std::vector<uint8> &armed, std::vector<Arrow> &arrows, std::vector<uint8> &ridges)
	{
		const int bins = static_cast<int>(level.size());
		const auto less = [](const Item &a, const Item &b) { return a.level < b.level; };
		heap.clear();
		arrows.clear();
		for(int w = 0; w < bins; w++)
		{
			armed[w] = 1;
			heap.push_back({level[w], ~w});
			ridges[w] = static_cast<uint8>(ridges[w] << 3);
		}
		std::make_heap(heap.begin(), heap.end(), less);
		int left = bins;
		const auto reach = [&](int from, int to, uint8 dir)
		{
			arrows.push_back({from, dir});
			armed[to] = 0;
			left--;
			heap.push_back({next[to], to});
			std::push_heap(heap.begin(), heap.end(), less);
		};
		while(left > 0 && !heap.empty())
		{
			const Item top = heap.front();
			std::pop_heap(heap.begin(), heap.end(), less);
			heap.pop_back();
			if(top.bin < 0)
			{
				const int w = ~top.bin;
				if(!armed[w])
					continue;
				ridges[w] |= Right << 3;
				reach(w, w, Right);
				continue;
			}
			const int w = top.bin;
			if(w > 0 && armed[w - 1])
			{
				ridges[w] |= Down;
				reach(w, w - 1, Down);
			}
			if(w + 1 < bins && armed[w + 1])
			{
				ridges[w] |= Up;
				reach(w, w + 1, Up);
			}
		}
	}

	// Сколько шагов тянется каждый тон; spread — вместе с соседними полосами, которые он ведёт.
	static void Trace(std::vector<Real> &trace, std::vector<Real> &spread, const std::vector<uint8> &ridges)
	{
		const int bins = static_cast<int>(trace.size());
		for(int w = 0; w < bins; w++)
		{
			const int v = (ridges[w] >> 3) & 7;
			const bool ridge = v == 3 || v >= 5;
			trace[w] = ridge ? trace[w] + 1 : Real(0);
		}
		for(int i = 0; i < bins;)
		{
			if(trace[i] == 0)
			{
				i++;
				continue;
			}
			int end = i;
			Real top = 0;
			for(; end < bins && trace[end] != 0; end++)
				top = std::max(top, trace[end]);
			if(end < bins && end - i >= HighRidge)
				top = 0;
			std::fill(trace.begin() + i, trace.begin() + end, top);
			i = end;
		}
		std::fill(spread.begin(), spread.end(), Real(0));
		for(int w = 0; w < bins; w++)
		{
			if(trace[w] == 0)
				continue;
			for(int e = w - 1; e >= 0 && w - e <= Influence && trace[e] == 0 && (ridges[e] & (Down << 3)); e--)
				spread[e] = trace[w];
			for(int e = w + 1; e < bins && e - w <= Influence && trace[e] == 0 && (ridges[e] & (Up << 3)); e++)
				spread[e] = trace[w];
		}
		for(int w = 0; w < bins; w++)
			if(trace[w] != 0)
				spread[w] = trace[w];
	}

	// Растяжение тише исходного звука на верхних частотах: поправка измерена автором на свипах.
	void Compensate(std::vector<Real> &eq, double stretch) const
	{
		static constexpr double Table[][12] =
		{
			{1.0, 0.73, 0.9797, 0.44, 1, 0.63, 0.7000, 1.0000, 0.9994, 0.6400, 0.9797, 0.63},
			{1.2, 0.79, 0.9775, 0.29, 1, 1.00, 0.6900, 1.0000, 0.9907, 0.6000, 0.9773, 0.73},
			{1.5, 0.92, 0.9455, 0.29, 1, 1.10, 0.6550, 0.9400, 0.9577, 0.2800, 1.0000, 1.40},
			{1.9, 1.00, 0.8900, 0.25, 1, 1.10, 0.6685, 1.0000, 0.9020, 0.2500, 1.0000, 0.75},
			{2.0, 1.00, 0.8680, 0.26, 1, 0.90, 0.6845, 1.0000, 0.8880, 0.2600, 1.0000, 0.80},
			{3.0, 1.00, 0.7150, 0.27, 1, 0.92, 0.7530, 1.0000, 0.7655, 0.2970, 1.0000, 0.89},
			{4.0, 1.00, 0.5950, 0.25, 1, 0.88, 0.7954, 1.0000, 0.6763, 0.2700, 1.0000, 0.92},
		};
		constexpr int Rows = static_cast<int>(std::size(Table));
		const double s = std::clamp(stretch, Table[0][0], Table[Rows - 1][0]);
		int row = 0;
		while(row + 2 < Rows && Table[row + 1][0] < s)
			row++;
		const auto step = [](const double *c, double y) { return (c[3] - c[1]) * (std::tanh(Pi * c[4] * (2 * (y - c[0]) / (c[2] - c[0]) - 1)) + 1) / 2 + c[1]; };
		const auto value = [&](const double *c, double y) { return y < c[6] ? step(c + 1, y) : step(c + 7, y); };
		const double mix = (s - Table[row][0]) / (Table[row + 1][0] - Table[row][0]);
		const int bins = static_cast<int>(eq.size());
		for(int w = 0; w < bins; w++)
		{
			const double hz = static_cast<double>(w) * m_rate / (2.0 * (bins - 1));
			const double y = std::log(std::max(hz, 1e-3) / 20) / std::log(1000.0);
			eq[w] = static_cast<Real>(1 / (value(Table[row], y) * (1 - mix) + value(Table[row + 1], y) * mix));
		}
	}
};

}  // namespace


bool Stretch(int channels, uint32 sampleRate, const std::vector<Point> &map, const Reader &read, const Writer &write, std::atomic<float> &progress, const std::atomic<bool> &abort)
{
	if(channels < 1 || channels > 2 || map.size() < 2 || !sampleRate)
		return false;
	return Warper{channels, sampleRate, map, read}.Run(write, progress, abort);
}

}  // namespace Nanowarp

OPENMPT_NAMESPACE_END
