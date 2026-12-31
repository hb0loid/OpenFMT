/*
 * FurWaves.h
 * ----------
 * Purpose: Waveforms of the sound chips which have no engine of their own.
 * Notes  : The Furnace importer plays them as samples: every function describes
 *          one full cycle of a voice, in levels from -1 to 1.
 *          Polynomials and dividers follow the cores used by Furnace.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>
#include <map>
#include <numeric>
#include <tuple>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace FurWaves
{

enum class Kind : uint8
{
	None, VBNoise, PCE, Namco30, Swan4, VRC6Pulse, Saw, Square, SM8521Noise, SAA, T6W28Noise, PV1000, GBNoise, NESNoise,
	SID, SID6581, TIA, AY8930, Lynx, VIC20, VICNoise, TED, PET, PokeMini, Beeper, Dave, DaveNoise, MSM5232, Bifurcator, NDSPulse, NDSNoise,
	POKEY, SupervisionNoise, PowerNoise, PowerSlope, SID3, E01Pulse, E01Wave, E01Noise,
};

struct Cycle
{
	std::vector<float> points;
	double periods = 1.0;  // Сколько периодов ноты занимает весь цикл
	bool ownRate = false;  // Скорость задаёт не частота ноты, а Hertz()
	double pointRate = 0.0;  // Точек цикла в секунду, если она известна сразу
};

// Последовательность битов регистра сдвига до повтора состояния.
template <typename TStep>
std::vector<float> Shift(uint32 state, uint32 mask, TStep step, size_t limit = 32767)
{
	for(size_t i = 0; i < 64; i++)
		state = step(state) & mask;
	std::vector<float> out;
	const uint32 start = state;
	do
	{
		out.push_back((state & 1) ? 1.0f : -1.0f);
		state = step(state) & mask;
	} while(state != start && out.size() < limit);
	return out;
}

// Шум Virtual Boy и WonderSwan: один регистр, восемь отводов.
inline std::vector<float> Tapped(int tap)
{
	static constexpr uint8 Taps[] = {14, 10, 13, 4, 8, 6, 9, 11};
	const int t = Taps[tap & 7];
	return Shift(1, 0x7FFF, [t](uint32 r) { return (r << 1) | ((1 ^ (r >> 7) ^ (r >> t)) & 1); });
}

inline std::vector<float> White(size_t length)
{
	// Первые шаги после r = 1 — почти сплошной ноль, а ноты начинаются с начала
	// цикла: удары выходили глухими. У чипа регистр к ноте давно разошёлся.
	uint32 r = 1;
	const auto step = [&r]() { r = (r >> 1) | (((r ^ (r >> 1) ^ (r >> 11) ^ (r >> 12) ^ (r >> 17)) & 1) << 17); };
	for(int i = 0; i < 1000; i++)
		step();
	std::vector<float> out(length);
	for(auto &v : out)
	{
		step();
		v = (r & 1) ? 1.0f : -1.0f;
	}
	return out;
}

// Atari TIA (AudioChannel.cpp): два счётчика, тембр — регистр AUDC.
inline std::vector<float> TIA(int audc)
{
	uint32 pulse = 0, noise = 0;
	std::vector<float> out;
	std::map<uint32, size_t> seen;
	for(size_t i = 0; i < 4096; i++)
	{
		const auto [at, inserted] = seen.try_emplace((pulse << 8) | noise, out.size());
		if(!inserted)
			return {out.begin() + at->second, out.end()};
		const bool bit4 = noise & 1;
		const bool hold = (audc & 3) == 2 ? (noise & 0x1E) != 2 : (audc & 3) == 3 && !bit4;
		const bool noiseIn = (audc & 3) == 0 ? (((pulse ^ noise) & 1) || !(noise || pulse != 0x0A) || !(audc & 0x0C)) : ((((noise >> 2) ^ noise) & 1) || noise == 0);
		bool pulseIn = false;
		switch(audc >> 2)
		{
		case 0: pulseIn = (((pulse >> 1) ^ pulse) & 1) && pulse != 0x0A && (audc & 3); break;
		case 1: pulseIn = !(pulse & 8); break;
		case 2: pulseIn = !bit4; break;
		default: pulseIn = !((pulse & 2) || !(pulse & 0x0E)); break;
		}
		noise = (noise >> 1) | (noiseIn ? 0x10 : 0);
		if(!hold)
			pulse = (~(pulse >> 1) & 7) | (pulseIn ? 8 : 0);
		out.push_back((pulse & 1) ? 1.0f : -1.0f);
	}
	return out;
}

// У «чистого» тембра TIA низкие ноты Furnace играет другими делителями.
inline int TIAShape(int shape, int note)
{
	return (shape == 4 || shape == 5) ? (note < 40 ? 6 : note < 59 ? 12 : 4) : shape;
}

// Полином Dave и подобных: maximal-length register.
inline std::vector<float> Poly(int bits, int tap, int stride = 1)
{
	std::vector<float> all = Shift(1, (1u << bits) - 1, [=](uint32 r) { return (r >> 1) | (((r ^ (r >> tap)) & 1) << (bits - 1)); }), out;
	size_t at = 0;
	do
	{
		out.push_back(all[at]);
		at = (at + stride) % all.size();
	} while(at);
	return out;
}

inline std::vector<float> Pulse(int high, int total)
{
	std::vector<float> out(total, -1.0f);
	std::fill(out.begin(), out.begin() + std::clamp(high, 0, total), 1.0f);
	return out;
}

// POKEY: сколько тактов чипа между событиями голоса. fast — голос идёт прямо от
// частоты чипа, slow — от 15 кГц. Тембры 6 и 7 — полином из 15 шагов, и его период
// Furnace подбирает так, чтобы получился нужный из двух звуков.
constexpr double POKEYClock = 1789772.5;
inline int POKEYPeriod(int wave, double note, bool fast, bool slow)
{
	static constexpr uint8 Long[] = {0, 1, 1, 3, 3, 6, 6, 7, 7, 10, 10, 12, 12, 13, 13}, Short[] = {2, 2, 2, 2, 5, 5, 5, 8, 8, 11, 11, 11, 11, 17, 17};
	static constexpr uint8 LongFast[] = {0, 0, 3, 3, 3, 5, 6, 6, 8, 9, 9, 11, 11, 14, 14}, ShortFast[] = {1, 1, 1, 4, 4, 4, 4, 4, 10, 10, 10, 10, 13, 13, 13};
	int n = static_cast<int>(POKEYClock / 2.0 / (261.625565 * std::exp2((note - 48) / 12.0)));
	if(fast)
	{
		if(wave >= 6)
			n = n * 2 / (wave == 6 ? 5 : 15);
	} else
	{
		n /= 7;
		n = wave == 6 ? n / 10 : wave == 7 ? n / (slow ? 10 : 30) : n / 4;
		if(slow)
			n /= 4;
	}
	n = std::max(n - 1, 0);
	if(wave >= 6 && fast)
		n = n / 15 * 15 + (wave == 7 ? LongFast : ShortFast)[n % 15] + 1;
	else if(wave >= 6 && !slow)
		n = n / 15 * 15 + (wave == 7 ? Long : Short)[n % 15];
	n = std::min(n, wave == 6 ? 251 : 255);
	return fast ? n + 4 : (n + 1) * (slow ? 114 : 28);
}

inline int POKEYShape(int wave, int note, bool fast, bool slow)
{
	return (wave & 7) | (POKEYPeriod(wave & 7, note, fast, slow) << 3);
}

// Голос POKEY по событиям: полиномы идут на частоте чипа, и голос видит их через период.
inline std::vector<float> POKEY(int wave, int period)
{
	const int mode = std::min(wave, 6);
	const auto poly4 = Poly(4, 1), poly5 = Poly(5, 2);
	const bool gated = mode < 4, square = (mode & 1) != 0, noise = !square && !(mode & 2);
	const size_t length = noise ? 32768 : 15 * 31 * 2;
	const auto white = noise ? White(length) : std::vector<float>{};
	std::vector<float> out;
	float level = 1.0f;
	for(size_t i = 0; i < length; i++)
	{
		if(!gated || poly5[i * period % 31] > 0.0f)
			level = square ? -level : noise ? white[i] : poly4[i * period % 15];
		out.push_back(level);
	}
	return out;
}

// Тот же голос после фильтра POKEY: события другого канала каждый раз опускают его выход.
inline Cycle POKEYFiltered(int wave, int period, int partner)
{
	const auto own = POKEY(wave, period);
	// При равных периодах события расходятся на половину: сдвиг у чипа случаен
	const int64 unit = std::max(period == partner ? period / 4 : std::gcd(period, partner), 1);
	const auto length = static_cast<size_t>(std::clamp<int64>(std::lcm<int64>(period * 2, partner) / unit, 2, 65536));
	Cycle c;
	c.points.reserve(length);
	c.pointRate = POKEYClock / unit;
	c.ownRate = true;
	bool level = true;
	// Два круга: первый приводит выход к установившемуся виду
	for(int pass = 0; pass < 2; pass++)
	{
		c.points.clear();
		for(size_t i = 0; i < length; i++)
		{
			const int64 clock = i * unit;
			if((clock + partner / 2) % partner < unit)
				level = false;
			if(clock % period < unit)
			{
				const size_t event = static_cast<size_t>(clock / period);
				if(own[event % own.size()] != own[(event + own.size() - 1) % own.size()])
					level = !level;
			}
			c.points.push_back(level ? 1.0f : -1.0f);
		}
	}
	return c;
}

// Шумовой голос PowerNoise: регистр в 16 бит с одним или двумя отводами.
inline std::vector<float> PowerNoise(int tapA, int tapB, bool useB, uint32 r)
{
	const auto step = [&] { r = ((r << 1) | (((r >> tapA) ^ (useB ? r >> tapB : 0)) & 1)) & 0xFFFF; };
	for(int i = 0; i < 16; i++)
		step();
	const uint32 start = r;
	std::vector<float> out;
	do
	{
		out.push_back((r & 0x8000) ? 1.0f : -1.0f);
		step();
	} while(r != start && out.size() < 32768);
	return out;
}

// Голос наклонов PowerNoise: счётчик идёт двумя отрезками, у каждого свои длина и шаг.
inline std::vector<float> PowerSlope(int control, int lengthA, int lengthB, int stepA, int stepB)
{
	std::vector<float> out;
	std::map<int, size_t> seen;
	int value = 0;
	const auto part = [&](int length, int by, bool down, bool clip)
	{
		for(int i = 0; i <= length; i++)
		{
			value += down ? -by : by;
			if(clip)
				value = std::clamp(value, 0, 127);
			value &= 127;
			out.push_back(static_cast<float>((value >> 3) / 7.5 - 1.0));
		}
	};
	while(out.size() < 32768)
	{
		const auto [at, inserted] = seen.try_emplace(value, out.size());
		if(!inserted)
			return {out.begin() + at->second, out.end()};
		part(lengthA, stepA, control & 2, control & 0x20);
		if(control & 4)
			value = (control & 1) ? 127 : 0;
		part(lengthB, stepB, control & 1, control & 0x10);
		if(control & 8)
			value = (control & 2) ? 127 : 0;
	}
	return out;
}

// Пустой цикл значит, что голос играет волновую таблицу.
inline Cycle Make(Kind kind, int shape, int duty)
{
	Cycle c;
	switch(kind)
	{
	case Kind::VBNoise:
		c.points = Tapped(duty);
		c.periods = c.points.size() / 3.2;
		break;
	case Kind::PCE:
		if(duty > 0)
		{
			c.points = White(32768);
			c.ownRate = true;
		}
		break;
	case Kind::Namco30:
		if(duty > 0)
		{
			c.points = White(32768);
			c.periods = c.points.size() / 8.0;
		}
		break;
	case Kind::Swan4:
		if(duty > 0)
		{
			c.points = Tapped(duty - 1);
			c.periods = c.points.size() / 32.0;
		}
		break;
	case Kind::VRC6Pulse:
		c.points = Pulse(std::max(duty, 0) % 8 + 1, 16);
		break;
	case Kind::Saw:
		for(int i = 0; i < 7; i++)
			c.points.push_back(static_cast<float>(i / 3.0 - 1.0));
		break;
	case Kind::Square:
	case Kind::PV1000:
		c.points = Pulse(1, 2);
		break;
	case Kind::SM8521Noise:
		c.points = White(32768);
		c.periods = c.points.size() / 32.0;
		break;
	case Kind::SAA:
		if(shape < 0 || (shape & 3) == 1)
		{
			c.points = Pulse(1, 2);
		} else if((shape & 3) == 0)
		{
			c.points.assign(2, 0.0f);
		} else
		{
			c.points = White(32768);
			c.ownRate = true;
		}
		break;
	case Kind::T6W28Noise:
		c.points = (duty < 0 || duty == 1) ? White(32768) : Pulse(1, 16);
		c.periods = static_cast<double>(c.points.size());
		break;
	case Kind::GBNoise:
		c.points = Shift(0x7FFF, 0x7FFF, [duty](uint32 r)
		{
			const uint32 bit = (r ^ (r >> 1)) & 1;
			return duty > 0 ? ((r >> 1) & 0x3F) | (bit << 6) : (r >> 1) | (bit << 14);
		});
		c.ownRate = true;
		break;
	case Kind::SID:
	case Kind::SID6581:
	{
		// Пила, треугольник и импульс идут обычными формами; здесь — шум и смеси.
		if((shape & 15) == 0)
		{
			c.points.assign(2, 0.0f);
		} else if(shape & 8)
		{
			uint32 r = 0x7FFFF8;
			for(int i = 0; i < 32768; i++)
			{
				r = ((r << 1) | (((r >> 22) ^ (r >> 17)) & 1)) & 0x7FFFFF;
				const uint32 level = ((r >> 13) & 128) | ((r >> 12) & 64) | ((r >> 9) & 32) | ((r >> 7) & 16) | ((r >> 4) & 8) | ((r >> 2) & 4) | ((r << 1) & 2) | ((r >> 0) & 1);
				c.points.push_back(static_cast<float>(level / 127.5 - 1.0));
			}
			c.periods = c.points.size() / 16.0;
		} else if((shape & 7) == 3 || (shape & 7) > 4)
		{
			for(int i = 0; i < 256; i++)
			{
				const uint32 x = i * 16;
				uint32 level = 4095;
				if(shape & 1)
					level &= ((x & 2048) ? ~x : x) * 2;
				if(shape & 2)
					level &= x;
				if((shape & 4) && static_cast<int>(x) < std::max(duty, 0))
					level = 0;
				c.points.push_back(static_cast<float>(level / 2047.5 - 1.0));
			}
		}
		break;
	}
	case Kind::TIA:
		c.points = TIA(shape & 15);
		c.ownRate = true;
		break;
	case Kind::AY8930:
	{
		static constexpr uint8 Width[] = {1, 2, 4, 8, 16, 24, 28, 30, 31};
		const int mode = shape < 0 ? 1 : shape & 7, width = shape < 0 ? 4 : (shape >> 8) - 1;
		if(mode & 2)
		{
			c.points = White(32768);
			c.ownRate = true;
		} else if(mode & 1)
			c.points = Pulse(Width[width < 0 ? 4 : std::min(width, 8)], 32);
		else
			c.points.assign(2, 0.0f);
		break;
	}
	case Kind::Lynx:
	{
		// Отводы регистра: биты 0–5, 7, 10 и 11 маски
		const int d = std::max(duty, 0);
		const uint32 taps = (d & 0x3F) | ((d & 0x40) << 1) | ((d & 0x180) << 3);
		c.points = Shift(0, 0xFFF, [taps](uint32 r)
		{
			uint32 x = r & taps;
			x ^= x >> 8;
			x ^= x >> 4;
			x ^= x >> 2;
			return (r << 1) | (((x ^ (x >> 1)) & 1) ^ 1);
		});
		c.periods = c.points.size() / 8.0;
		break;
	}
	case Kind::VIC20:
	{
		static constexpr uint8 Patterns[] = {0, 2, 4, 6, 8, 10, 11, 14, 18, 20, 22, 24, 26, 36, 42, 44};
		uint32 r = Patterns[std::max(shape, 0) & 15];
		for(int i = 0; i < 16; i++)
		{
			r = ((r << 1) | (((r >> 7) & 1) ^ 1)) & 0xFF;
			c.points.push_back((r & 1) ? 1.0f : -1.0f);
		}
		break;
	}
	case Kind::VICNoise:
		c.points = White(32768);
		c.periods = c.points.size() / 8.0;
		break;
	case Kind::TED:
		if(duty >= 0 && (duty & 3) == 2)
		{
			c.points = Shift(0, 0xFF, [](uint32 r) { return (r << 1) | (1 ^ (((r >> 7) ^ (r >> 5) ^ (r >> 4) ^ (r >> 1)) & 1)); });
			c.periods = c.points.size() / 32.0;
		} else
			c.points = Pulse(1, 2);
		break;
	case Kind::PET:
	{
		const int pattern = shape < 0 ? 0x0F : shape & 255;
		for(int i = 7; i >= 0; i--)
			c.points.push_back(((pattern >> i) & 1) ? 1.0f : -1.0f);
		break;
	}
	case Kind::PokeMini:
		c.points = Pulse(256 - (duty < 0 ? 128 : std::min(duty, 255)), 256);
		break;
	case Kind::Beeper:
		c.points = Pulse(duty < 0 ? 512 : std::max(duty, 1), 1024);
		break;
	case Kind::Dave:
		switch(std::max(shape, 0) & 7)
		{
		case 1: c.points = Poly(4, 1, 3); c.periods = 1.0; break;
		case 2: c.points = Poly(4, 1); c.periods = 1.0; break;
		case 3: c.points = Poly(5, 2); c.periods = 1.0; break;
		case 4: c.points = Poly(7, 1); c.periods = c.points.size() / 16.0; break;
		default: c.points = Pulse(1, 2); break;
		}
		break;
	case Kind::DaveNoise:
		c.points = White(32768);
		c.ownRate = true;
		break;
	case Kind::MSM5232:
	{
		const int feet = duty < 0 ? 15 : duty & 15;
		for(int i = 0; i < 16; i++)
		{
			float v = 0.0f;
			for(int k = 0; k < 4; k++)
			{
				if(feet & (1 << k))
					v += ((i & (8 >> k)) ? 0.25f : -0.25f) * static_cast<float>((static_cast<uint32>(shape) >> ((3 - k) * 8)) & 255) / 255.0f;
			}
			c.points.push_back(v);
		}
		break;
	}
	case Kind::NDSPulse:
		c.points = Pulse(duty < 0 ? 1 : ((duty & 7) + 1) % 8, 8);
		break;
	case Kind::NDSNoise:
		c.points = White(32768);
		c.periods = c.points.size() / 8.0;
		break;
	case Kind::Bifurcator:
	{
		// Логистическое отображение: каждый шаг — следующее значение
		int64 x = 1;
		const auto next = [&x, param = std::max(duty, 0)]() { x = std::min<int64>(x * (param + 65536) / 32768 * (65536 - x) / 65536, 65535); return static_cast<float>(x / 32768.0 - 1.0); };
		for(int i = 0; i < 2048; i++)
			next();
		for(int i = 0; i < 4096; i++)
			c.points.push_back(next());
		c.periods = c.points.size() / 2.0;
		break;
	}
	case Kind::POKEY:
		if(duty > 0)
			return POKEYFiltered(shape & 7, shape >> 3, duty);
		c.points = POKEY(shape & 7, shape >> 3);
		c.pointRate = POKEYClock / std::max(shape >> 3, 1);
		c.ownRate = true;
		break;
	case Kind::SupervisionNoise:
		// Без эффекта и макроса — длинный шум
		c.points = Shift(1, 0x7FFF, [duty](uint32 r) { return (r >> 1) | (((r ^ (r >> 1)) & 1) << (duty > 0 && (duty & 1) ? 6 : 14)); });
		c.ownRate = true;
		break;
	case Kind::PowerNoise:
		c.points = PowerNoise(shape & 15, (shape >> 4) & 15, (shape & 0x100) != 0, static_cast<uint32>(shape) >> 16);
		c.periods = c.points.size() / 2.0;
		break;
	case Kind::PowerSlope:
		c.points = PowerSlope(shape & 63, (shape >> 6) & 255, (shape >> 14) & 255, (shape >> 22) & 15, (shape >> 26) & 15);
		c.periods = c.points.size() / 64.0;
		break;
	case Kind::E01Pulse:
		c.points = Pulse((std::max(duty, 0) & 3) + 1, 8);
		break;
	case Kind::E01Wave:
	{
		static constexpr uint8 Waves[4][32] = {
			{15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15},
			{11,11,11,11,10,10,10,10,9,9,9,9,8,8,8,8,7,7,7,7,6,6,6,6,5,5,5,5,4,4,4,4},
			{11,11,11,11,11,11,11,11,11,11,11,11,11,11,11,11,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4},
			{8,9,10,12,13,14,14,15,15,15,14,14,13,12,10,9,8,6,5,3,2,1,1,0,0,0,1,1,2,3,5,6}};
		for(const uint8 level : Waves[std::max(duty, 0) & 3])
			c.points.push_back((level - 7.5f) / 7.5f);
		break;
	}
	case Kind::E01Noise:
	case Kind::NESNoise:
		c.points = Shift(1, 0x7FFF, [duty](uint32 r) { return (r >> 1) | (((r ^ (r >> (duty > 0 ? 6 : 1))) & 1) << 14); });
		c.ownRate = true;
		break;
	default:
		break;
	}
	return c;
}

// Частота, на которой чип сыграет эту ноту: у одних голосов её задаёт таблица,
// у других делитель такой грубый, что расстройка слышна. note — ноты от C-0.
inline double Hertz(Kind kind, const Cycle &cycle, int duty, int note, double hertz, bool properNoise)
{
	switch(kind)
	{
	case Kind::PCE:
		if(cycle.ownRate)
		{
			static constexpr uint8 Frequency[] = {4, 13, 15, 18, 21, 23, 25, 27, 29, 31, 0, 2};
			const int divider = 31 - (properNoise ? note & 31 : Frequency[std::max(note, 0) % 12]);
			return 7159090.0 / (divider ? divider * 128.0 : 64.0) / cycle.points.size();
		}
		break;
	case Kind::TIA:
	{
		static constexpr double Divider[] = {4.0, 30.0, 465.0, 58.125, 4.0, 4.0, 62.0, 62.0, 63.875, 62.0, 62.0, 4.0, 12.0, 12.0, 186.0, 186.0};
		constexpr double Clock = 3579545.0 / 28.5;
		const double steps = std::clamp(std::round(Clock / (Divider[TIAShape(duty, note) & 15] * hertz * 2.0)), 1.0, 32.0);
		return Clock / 4.0 / steps / cycle.points.size();
	}
	case Kind::AY8930:
		if(cycle.ownRate)
			return 1789773.0 / 16.0 / std::max(duty, 1) / cycle.points.size();
		break;
	case Kind::POKEY:
		return cycle.pointRate / cycle.points.size();
	case Kind::SupervisionNoise:
		return 4000000.0 / (8 << (15 - (note & 15))) / cycle.points.size();
	case Kind::DaveNoise:
		return 250000.0 / (4 << (2 * (3 - (std::max(duty, 0) & 3)))) / cycle.points.size();
	case Kind::GBNoise:
	{
		// Ноты идут по четыре на сдвиг: делитель 7, 6, 5, 4, а в конце 3, 2, 1, 0
		const int n = std::clamp(note, 0, 68);
		const int shift = n < 1 ? 0 : n <= 64 ? 15 - (n - 1) / 4 : 0;
		const int divider = n < 1 ? 0 : n <= 64 ? 7 - (n - 1) % 4 : 68 - n;
		return 524288.0 / (divider ? divider : 0.5) / (2 << shift) / cycle.points.size();
	}
	case Kind::NESNoise:
	{
		static constexpr uint16 Periods[] = {4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068};
		static constexpr uint8 Old[] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 11, 10, 9, 8, 7, 6, 5, 4};
		int period = 15 - (note & 15);
		if(!properNoise)
			period = note < 0 ? 6 : note < 10 ? 6 : note < 12 ? 15 - note + 0 : note < 24 ? 27 - note : note < 96 ? Old[(note - 24) % 24] : 15;
		return 1789773.0 / Periods[std::clamp(period, 0, 15)] / cycle.points.size();
	}
	case Kind::E01Noise:
	{
		static constexpr uint16 Periods[] = {4, 5, 6, 7, 9, 12, 15, 19, 23, 29, 37, 46, 58, 72, 91, 114, 142, 178, 222, 278, 348, 435, 544, 681, 851, 1064, 1331, 1664, 2081, 2602, 3253, 4068};
		return 1789773.0 / Periods[31 - (note & 31)] / cycle.points.size();
	}
	case Kind::SAA:
		if(cycle.ownRate)
			return 8000000.0 / (256 << std::clamp(duty, 0, 2)) / cycle.points.size();
		break;
	case Kind::PV1000:
	{
		constexpr double Clock = 17897725.0 / 2048.0;
		return Clock / std::clamp(std::round(Clock / hertz), 1.0, 63.0);
	}
	default:
		break;
	}
	return hertz;
}

// Зависит ли от ноты не только высота: такие голоса пишутся на каждую ноту.
inline bool PerNote(Kind kind, const Cycle &cycle)
{
	return cycle.ownRate || kind == Kind::PV1000;
}

// Голоса, у которых форму выбирает номер волны канала.
inline bool Selects(Kind kind)
{
	return kind == Kind::SAA || kind == Kind::TIA || kind == Kind::VIC20 || kind == Kind::PET || kind == Kind::Dave || kind == Kind::SID || kind == Kind::SID6581 || kind == Kind::POKEY;
}

// Готовые циклы: форм немного, а нот с ними тысячи.
class Cache
{
public:
	const Cycle &Get(Kind kind, int shape, int duty)
	{
		auto [at, inserted] = m_cycles.try_emplace({kind, shape, duty});
		if(inserted)
			at->second = Make(kind, shape, duty);
		return at->second;
	}

private:
	std::map<std::tuple<Kind, int, int>, Cycle> m_cycles;
};

// Синтез таблиц Furnace (waveSynth.cpp): волна меняется каждый тик.
struct SynthSettings
{
	bool enabled = false;
	int wave1 = 0, wave2 = 0;
	int rate = 1, effect = 0, speed = 0, param1 = 0, param2 = 0;

	bool Moves() const { return enabled && (effect & 0x7F) != 0; }
};

// Таблица так, как её получает чип: ширина и число уровней у каждого свои.
inline std::vector<int> Quantize(const std::vector<float> &source, int width, int top)
{
	std::vector<int> out(width);
	for(int i = 0; i < width && !source.empty(); i++)
		out[i] = std::clamp(static_cast<int>((source[i * source.size() / width] + 1.0) * 0.5 * top + 1e-3), 0, top);
	return out;
}

// Чип отдаёт таблицу без постоянной составляющей: её снимает выход.
inline std::vector<float> Centered(const std::vector<int> &levels, int top)
{
	double mean = 0.0;
	for(int v : levels)
		mean += v;
	mean /= std::max<size_t>(levels.size(), 1);
	std::vector<float> out;
	for(int v : levels)
		out.push_back(static_cast<float>((v - mean) * 2.0 / top));
	return out;
}

class Synth
{
public:
	Synth(const SynthSettings &settings, int top, std::vector<int> wave1, std::vector<int> wave2)
	    : m_set(settings), m_top(top), m_width(static_cast<int>(wave1.size())), m_wave1(std::move(wave1)), m_wave2(std::move(wave2)), m_out(m_wave1)
	{
	}

	void ChangeWave(std::vector<int> wave)
	{
		m_wave1 = std::move(wave);
		if(!m_set.enabled || m_set.effect <= 4)
			m_out = m_wave1;
	}

	void Tick()
	{
		if(!m_set.Moves() || m_width < 1 || --m_wait > 0)
			return;
		m_wait = m_set.rate;
		for(int i = 0; i <= m_set.speed; i++)
		{
			Step();
			if(++m_pos >= m_width)
			{
				m_pos = 0;
				NextStage();
			}
		}
	}

	uint64 State() const
	{
		uint64 hash = 14695981039346656037ull;
		const auto add = [&hash](int v) { hash = (hash ^ static_cast<uint32>(v)) * 1099511628211ull; };
		for(int v : m_out)
			add(v);
		for(int v : m_wave1)
			add(v);
		add(m_pos);
		add(m_stage);
		add(m_down);
		add(std::max(m_wait, 0));
		return hash;
	}

	const std::vector<int> &Output() const { return m_out; }

private:
	void Step()
	{
		int &out = m_out[m_pos];
		const int a = m_wave1[m_pos], b = m_wave2[m_pos];
		const auto shifted = [this](const std::vector<int> &wave, int by) { return wave[(m_pos + by) % m_width]; };
		switch(m_set.effect)
		{
		case 1: out = m_top - out; break;
		case 2: out += std::min(m_top, m_set.param1); if(out >= m_top) out -= m_top; break;
		case 3: out -= std::min(m_top, m_set.param1); if(out < 0) out += m_top; break;
		case 4: out = std::clamp((128 + out * (256 - m_set.param1) + m_out[(m_pos + 1) % m_width] * m_set.param1) >> 8, 0, m_top); break;
		case 5: out = shifted(m_wave1, m_stage); break;
		case 6: out = (a + shifted(m_wave1, m_stage)) >> 1; break;
		case 129: out = (m_stage & 1) ? a : b; break;
		case 130: out = a + (((b - a) * m_stage) >> 9); break;
		case 131: out = a + (((b - a) * m_stage) >> 8); break;
		case 132: out += b; if(out >= m_top) out -= m_top; break;
		case 133: out -= b; if(out < 0) out += m_top; break;
		case 134:
		{
			const int at = (m_pos + m_stage) % (m_width * 2);
			out = at >= m_width ? m_wave2[at - m_width] : m_wave1[at];
			break;
		}
		case 135: out = (a + shifted(m_wave2, m_stage)) >> 1; break;
		case 136: out = shifted(m_wave1, std::max(0, (b * (m_set.param2 - m_stage) * m_width) / (64 * (m_top + 1)))); break;
		default: break;
		}
	}

	void NextStage()
	{
		switch(m_set.effect)
		{
		case 5: m_stage = (m_stage + 1) % m_width; break;
		case 6: case 135: m_stage = (m_stage + m_set.param1) % m_width; break;
		case 129: m_stage = !m_stage; break;
		case 130: m_stage = std::min(m_stage + 1 + m_set.param1, 512); break;
		case 131:
			m_stage += m_down ? -(1 + m_set.param1) : 1 + m_set.param1;
			if(m_stage <= 0 || m_stage >= 256)
			{
				m_down = m_stage > 0;
				m_stage = std::clamp(m_stage, 0, 256);
			}
			break;
		case 134: m_stage = (m_stage + 1) % (m_width * 2); break;
		case 136: m_stage = std::min(m_stage + m_set.param1, m_set.param2); break;
		default: break;
		}
	}

	SynthSettings m_set;
	int m_top, m_width;
	std::vector<int> m_wave1, m_wave2, m_out;
	int m_pos = 0, m_stage = 0, m_wait = 0;
	bool m_down = false;
};

}  // namespace FurWaves

OPENMPT_NAMESPACE_END
