/*
 * FMToOPL.h
 * ---------
 * Purpose: Convert YM2612 / YM2151 / YM2414 instruments to four-operator OPL3 voices
 * Notes  : Операторы у чипов похожи: те же синусы, шаг уровня 0,75 дБ, та же
 *          глубина модуляции и обратная связь. Отличаются четыре вещи:
 *          схем соединения у OPL3 четыре, а не восемь (алгоритмы YM 0 и 4
 *          есть один в один, 6 — если нет обратной связи); множителей 11, 13
 *          и 14 нет; скорости огибающей вдвое грубее; нет второго спада и DT1.
 *          Когда точного соответствия нет, голос подбирается по спектру:
 *          обе стороны считаются простой моделью FM в нескольких точках
 *          огибающей, перебираются схемы и раскладки операторов, у лучших
 *          уточняются уровни, множители и формы волны.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "FMVoice.h"
#include "mpt/base/numbers.hpp"
#include <algorithm>
#include <complex>
#include <numeric>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace FMToOPL
{

// Множитель OPL по номеру регистра; 11, 13 и 14 чип не различает.
inline constexpr double Multiple[16] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15};
inline constexpr int Multiples[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 14};

// Схема: кто модулирует каждый оператор (биты) и кто идёт на выход.
struct Routing
{
	uint8 modulators[4];
	uint8 carriers;
};
inline constexpr Routing YMRouting[8] =
{
	{{0, 1, 2, 4}, 8}, {{0, 0, 3, 4}, 8}, {{0, 0, 2, 5}, 8}, {{0, 1, 0, 6}, 8},
	{{0, 1, 0, 4}, 10}, {{0, 1, 1, 1}, 14}, {{0, 1, 0, 0}, 14}, {{0, 0, 0, 0}, 15},
};
// Бит 0 — соединение первой половины голоса, бит 1 — второй.
inline constexpr Routing OPLRouting[4] =
{
	{{0, 1, 2, 4}, 8}, {{0, 0, 2, 4}, 9}, {{0, 1, 0, 4}, 10}, {{0, 0, 2, 0}, 13},
};

inline constexpr double SilentDb = 200.0;

struct Envelope
{
	double attack = 0.0, decay = 0.0, sustainDb = 0.0, sustain = 0.0;  // с, дБ/с, дБ, дБ/с
	// Ослабление в дБ через время после нажатия клавиши.
	double Level(double time) const
	{
		if(std::isinf(attack))
			return SilentDb;
		// Атака сходится к нулю по экспоненте, attack — время до -3 дБ.
		const double peak = attack * 1.5;
		if(time < peak)
			return 96.0 * std::exp(-3.47 * time / attack);
		time -= peak;
		const double untilSustain = sustainDb <= 0 ? 0.0 : decay > 0 ? sustainDb / decay : FMVoice::Infinite;
		return time < untilSustain ? time * decay : sustainDb + (time - untilSustain) * sustain;
	}
};

// Оператор модели: отношение частот в половинках.
struct ModelOperator
{
	int ratio2 = 2;
	double db = 0.0, detuneHz = 0.0;
	uint8 wave = 0;
	Envelope env;
};
using ModelVoice = std::array<ModelOperator, 4>;

inline constexpr size_t Period = 512;  // отсчётов на период самого низкого оператора
inline constexpr size_t Bins = Period / 2;
using Spectrum = std::array<float, Bins>;
inline constexpr double Times[] = {0.01, 0.04, 0.12, 0.35, 0.8};

// Формы волны на 1024 отсчёта: 0-7 — OPL3, с OPZWaveOffset — YM2414 (у нечётных
// ослабление синуса удвоено, то есть квадрат со знаком).
inline constexpr uint8 OPZWaveOffset = 8;
inline const std::array<std::array<float, 1024>, 16> &Waves()
{
	static const auto table = []
	{
		std::array<std::array<float, 1024>, 16> w{};
		for(int i = 0; i < 1024; i++)
		{
			const double s = std::sin((i + 0.5) * 2.0 * mpt::numbers::pi / 1024.0), twice = std::sin((i + 0.5) * 4.0 * mpt::numbers::pi / 1024.0);
			const bool first = i < 512;
			// Форма 7: экспоненциальный спад по 1/16 логарифмической шкалы чипа.
			const int ramp = first ? i : 1023 - i;
			const double derived = std::exp2(-ramp / 32.0) * (first ? 1.0 : -1.0);
			const double values[8] = {s, first ? s : 0.0, std::abs(s), (i & 256) ? 0.0 : std::abs(s),
				first ? twice : 0.0, first ? std::abs(twice) : 0.0, first ? 1.0 : -1.0, derived};
			for(int k = 0; k < 8; k++)
				w[k][i] = static_cast<float>(values[k]);
			static constexpr int Shape[4] = {0, 1, 4, 5};
			for(int k = 0; k < 4; k++)
			{
				const double v = values[Shape[k]];
				w[OPZWaveOffset + k * 2][i] = static_cast<float>(v);
				w[OPZWaveOffset + k * 2 + 1][i] = static_cast<float>(v * std::abs(v));
			}
		}
		return w;
	}();
	return table;
}

inline Spectrum Render(const ModelVoice &voice, const Routing &routing, int feedback, double time)
{
	const auto &waves = Waves();
	std::array<float, 4> gain, last{};
	std::array<uint32, 4> phase, step;
	for(int op = 0; op < 4; op++)
	{
		const double db = voice[op].db + voice[op].env.Level(time);
		gain[op] = db >= 96.0 ? 0.0f : static_cast<float>(std::pow(10.0, db / -20.0));
		step[op] = static_cast<uint32>(voice[op].ratio2) << (32 - 9);
		const double cycles = voice[op].detuneHz * voice[op].ratio2 * 0.5 * time;
		phase[op] = static_cast<uint32>(static_cast<int64>((cycles - std::floor(cycles)) * 4294967295.0));
	}
	// Полный размах оператора двигает фазу на 4 периода; обратная связь 7 — на 2.
	constexpr float Depth = 4.0f * 4294967296.0f;
	const float feedbackDepth = feedback && gain[0] > 0 ? 4294967296.0f * std::exp2(static_cast<float>(feedback - 7)) : 0.0f;
	std::array<std::complex<float>, Period> data;
	float previous[2] = {0.0f, 0.0f};
	for(size_t i = feedbackDepth > 0 ? 0 : Period * 2; i < Period * 3; i++)
	{
		float out = 0.0f;
		for(int op = 0; op < 4; op++)
		{
			if(gain[op] <= 0)
			{
				last[op] = 0.0f;
				continue;
			}
			float mod = 0.0f;
			for(int m = 0; m < op; m++)
				if(routing.modulators[op] & (1 << m))
					mod += last[m];
			mod *= Depth;
			if(op == 0)
				mod = (previous[0] + previous[1]) * feedbackDepth;
			last[op] = gain[op] * waves[voice[op].wave][(phase[op] + static_cast<uint32>(static_cast<int64>(mod))) >> 22];
			phase[op] += step[op];
			if(routing.carriers & (1 << op))
				out += last[op];
		}
		previous[1] = previous[0];
		previous[0] = last[0];
		if(i >= Period * 2)
			data[i - Period * 2] = out;
	}
	// Быстрое преобразование Фурье на месте.
	for(size_t i = 1, j = 0; i < Period; i++)
	{
		size_t bit = Period >> 1;
		for(; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if(i < j)
			std::swap(data[i], data[j]);
	}
	static const auto twiddles = []
	{
		std::array<std::complex<float>, Period / 2> t;
		for(size_t i = 0; i < t.size(); i++)
			t[i] = std::polar(1.0f, static_cast<float>(-2.0 * mpt::numbers::pi * i / Period));
		return t;
	}();
	for(size_t length = 2; length <= Period; length <<= 1)
	{
		const size_t half = length / 2, stride = Period / length;
		for(size_t start = 0; start < Period; start += length)
		{
			for(size_t k = 0; k < half; k++)
			{
				const auto a = data[start + k], b = data[start + k + half], t = twiddles[k * stride];
				const std::complex<float> c{b.real() * t.real() - b.imag() * t.imag(), b.real() * t.imag() + b.imag() * t.real()};
				data[start + k] = a + c;
				data[start + k + half] = a - c;
			}
		}
	}
	Spectrum result;
	result[0] = 0.0f;  // постоянной составляющей не слышно
	for(size_t i = 1; i < Bins; i++)
		result[i] = std::sqrt(std::norm(data[i])) * (2.0f / Period);
	return result;
}

struct Target
{
	std::array<Spectrum, std::size(Times)> spectra;
	double energy = 0.0;
	double bandWeight = 0.0;  // доля сравнения по полосам: шумовой спектр по линиям не сходится

	Target(const ModelVoice &voice, const Routing &routing, int feedback, double weight = 0.0)
		: bandWeight{weight}
	{
		for(size_t t = 0; t < std::size(Times); t++)
		{
			spectra[t] = Render(voice, routing, feedback, Times[t]);
			for(const float v : spectra[t])
				energy += v * v;
		}
		energy = std::max(energy, 1e-12);
	}

	// На сколько дБ голос тише исходного (по энергии спектра во всех точках).
	double QuieterDb(const ModelVoice &voice, const Routing &routing, int feedback) const
	{
		double sum = 0.0;
		for(const double time : Times)
			for(const float v : Render(voice, routing, feedback, time))
				sum += v * v;
		return sum > 0.0 ? 10.0 * std::log10(energy / sum) : 0.0;
	}

	double Error(const ModelVoice &voice, const Routing &routing, int feedback, bool quick, double limit) const
	{
		double error = 0.0;
		for(size_t t = 0; t < std::size(Times); t++)
		{
			if(quick && (t & 1) == 0)
				continue;
			const Spectrum s = Render(voice, routing, feedback, Times[t]);
			float sum = 0.0f;
			for(size_t i = 1; i < Bins; i++)
				sum += (s[i] - spectra[t][i]) * (s[i] - spectra[t][i]);
			if(bandWeight > 0.0)
			{
				static constexpr size_t Edges[] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, Bins};
				float bands = 0.0f;
				for(size_t b = 0; b + 1 < std::size(Edges); b++)
				{
					float x = 0.0f, y = 0.0f;
					for(size_t i = Edges[b]; i < Edges[b + 1]; i++)
					{
						x += s[i] * s[i];
						y += spectra[t][i] * spectra[t][i];
					}
					const float difference = std::sqrt(x) - std::sqrt(y);
					bands += difference * difference;
				}
				error += sum * (1.0 - bandWeight) + bands * bandWeight;
			} else
				error += sum;
			if(error / energy > limit)
				break;
		}
		return error / energy;
	}
};

// Голос OPL3 в четыре оператора: source — чья огибающая (-1 — оператор молчит).
struct Candidate
{
	int connection = 0, feedback = 0;
	std::array<int, 4> source{}, level{}, multiple{};
	std::array<uint8, 4> wave{};
	double error = FMVoice::Infinite;
};

struct SourceOperator
{
	FMVoice::Operator op;
	double detuneHz = 0.0;
	uint8 wave = 0;
	bool silent = false;
	// Регистры огибающей OPL для этого оператора.
	int ar = 0, dr = 0, sl = 0, rr = 0, releaseRate = 0;
	bool hold = true, ksr = false;
	uint8 ksl = 0;  // ослабление по клавиатуре у инструментов, пришедших с OPL
};

inline Envelope QuantizedEnvelope(const SourceOperator &src, double speedUp)
{
	Envelope env;
	env.attack = FMVoice::AttackTime(FMVoice::ChipOPL, src.ar) / speedUp;
	env.decay = FMVoice::DecaySpeed(FMVoice::ChipOPL, src.dr) * speedUp;
	env.sustainDb = src.sl == 15 ? 93.0 : src.sl * 3.0;
	env.sustain = src.hold ? 0.0 : FMVoice::ReleaseSpeed(FMVoice::ChipOPL, src.rr) * speedUp;
	return env;
}

inline int NearestMultiple(double ratio)
{
	int best = 0;
	for(const int m : Multiples)
		if(std::abs(std::log(Multiple[m] / ratio)) < std::abs(std::log(Multiple[best] / ratio)))
			best = m;
	return best;
}

// Общий сдвиг множителей, при котором они лучше всего ложатся на множители OPL
// (как FMConvert::ApproximateRatios). Строй инструмента делится на него.
inline double FindScale(const std::array<double, 4> &ratios, const std::array<SourceOperator, 4> &ops, uint8 carriers)
{
	double best = FMVoice::Infinite, bestScale = 1.0;
	for(int i = 0; i < 4; i++)
	{
		if(!(carriers & (1 << i)) || ops[i].silent)
			continue;
		for(const int m : Multiples)
		{
			const double scale = Multiple[m] / ratios[i];
			double error = 0.0, total = 0.0;
			for(int op = 0; op < 4; op++)
			{
				if(ops[op].silent)
					continue;
				const double weight = std::exp2(-ops[op].op.levelDb / 12.0), ratio = ratios[op] * scale;
				total += weight;
				error += weight * std::min(400.0, std::abs(1200.0 * std::log2(Multiple[NearestMultiple(ratio)] / ratio)));
			}
			error = error / total + 4.0 * std::abs(std::log2(scale));
			if(error < best - 1e-9)
			{
				best = error;
				bestScale = scale;
			}
		}
	}
	return bestScale;
}

enum Loss : uint8
{
	LostNothing = 0,
	LostAlgorithm = 1,  // схемы соединения нет, голос подобран
	LostRatios = 2,     // множители приближены
	LostDetune = 4,     // DT1 у OPL нет
};

// Результат перевода: первая и вторая пары операторов и отпускание.
struct Result
{
	OPLPatch first{}, second{};
	OPLVoiceExtra release = NoOPLVoiceExtra;
	bool fourOp = true;
	double scale = 1.0;
	uint8 lost = LostNothing;
};

// louderDb — на сколько поднять выходные операторы.
inline Result Convert(const ModSample &source, double louderDb)
{
	ModSample sample = source;
	const bool opm = sample.isOPM;
	const auto chip = opm ? FMVoice::ChipOPM : FMVoice::ChipOPN2;
	const int algorithm = sample.opn2[0] & 7, feedback = (sample.opn2[0] >> 3) & 7;
	const double octaves = std::log2(std::max<uint32>(sample.nC5Speed, 1) / 8363.0);

	// LFO: у OPL глубина тремоло и вибрато одна на чип, у оператора только флажок.
	const auto &lfo = sample.fmLfo;
	const bool chipLfo = (lfo[FMLfoFlags] & FMLfoSetChip) != 0;
	const double tremoloDb = opm ? FMConvert::OPMAmsDb[lfo[FMLfoAMS] & 3] * (chipLfo ? (lfo[FMLfoAMD] & 0x7F) / 127.0 : 1.0) : FMConvert::OPN2AmsDb[lfo[FMLfoAMS] & 3];
	const double vibratoCents = opm ? FMConvert::OPMPmsCents[lfo[FMLfoFMS] & 7] * (chipLfo ? (lfo[FMLfoPMD] & 0x7F) / 127.0 : 1.0) : FMConvert::OPN2FmsCents[lfo[FMLfoFMS] & 7];

	Result result;
	std::array<SourceOperator, 4> ops;
	std::array<double, 4> ratios{};
	// Формы волны YM2414, которые есть у OPL; квадраты — ближайшая по спектру.
	static constexpr uint8 OPZToOPL[8] = {0, 0, 1, 1, 4, 4, 5, 5};
	static constexpr double OPZLevel[8] = {0.0, 1.4, 0.0, 1.4, 0.0, 1.4, 0.0, 1.4};
	// Код ноты C-5 в единицах ускорения огибающей: четверть октавы на единицу.
	const double keyCode = std::clamp(16.0 + 4.0 * octaves, 0.0, 31.0);
	for(int op = 0; op < 4; op++)
	{
		uint8 *reg = &sample.opn2[1 + op * 7];
		ratios[op] = FMConvert::OperatorRatio(sample, op);
		if(!opm && (reg[6] & 8))
			FMConvert::ApproximateSSGEG(reg);
		SourceOperator &o = ops[op];
		const int ks = reg[2] >> 6;
		const double speed = std::exp2((std::floor(keyCode / (1 << (3 - ks))) - 2.0) / 4.0);
		o.op.levelDb = (reg[1] & 127) * 0.75;
		o.op.keyScale = ks;
		o.op.attackSec = FMVoice::AttackTime(chip, reg[2] & 31) / speed;
		o.op.decayDbs = FMVoice::DecaySpeed(chip, reg[3] & 31) * speed;
		o.op.sustainDb = (reg[5] >> 4) == 15 ? 93.0 : (reg[5] >> 4) * 3.0;
		o.op.sustainDbs = FMVoice::DecaySpeed(chip, reg[4] & 31) * speed;
		o.op.releaseDbs = FMVoice::ReleaseSpeed(chip, reg[5] & 15) * speed;
		o.op.tremolo = (reg[3] & 0x80) && tremoloDb >= 0.6;
		if(HasOplKsl(sample.fmOplKsl))
			o.ksl = sample.fmOplKsl[op] & 3;
		o.silent = (reg[1] & 127) >= 120 || !(reg[2] & 31);
		if(sample.isOPZ)
		{
			const int wave = (sample.opz[op] >> 4) & 7;
			o.wave = OPZToOPL[wave];
			o.op.levelDb += OPZLevel[wave];
		}
		const bool fixed = sample.isOPZ && (reg[2] & 0x20);
		if(const int dt = (reg[0] >> 4) & 7; dt & 3 && !fixed)
		{
			static constexpr double DetuneHz[4] = {0.0, 0.11, 0.27, 0.42};
			o.detuneHz = (dt & 4) ? -DetuneHz[dt & 3] : DetuneHz[dt & 3];
			if(!o.silent)
				result.lost |= LostDetune;
		}
	}

	// Множители: если какого-то у OPL нет, сдвинуть все вместе со строем.
	bool ratiosFit = true;
	for(int op = 0; op < 4; op++)
		ratiosFit &= ops[op].silent || std::abs(std::log2(Multiple[NearestMultiple(ratios[op])] / ratios[op])) < 0.001;
	if(!ratiosFit)
	{
		result.scale = FindScale(ratios, ops, YMRouting[algorithm].carriers);
		for(auto &ratio : ratios)
			ratio *= result.scale;
		ratiosFit = true;
		for(int op = 0; op < 4; op++)
			ratiosFit &= ops[op].silent || std::abs(std::log2(Multiple[NearestMultiple(ratios[op])] / ratios[op])) < 0.001;
		if(!ratiosFit)
			result.lost |= LostRatios;
	}

	// Огибающие в регистрах OPL.
	const int keyScaleNumber = std::clamp(static_cast<int>(std::floor(7.0 + 2.0 * (octaves - std::log2(result.scale)))), 0, 15);
	std::array<double, 4> speedUp;
	for(int i = 0; i < 4; i++)
	{
		SourceOperator &o = ops[i];
		o.ksr = o.op.keyScale >= 2;
		speedUp[i] = std::exp2(((o.ksr ? keyScaleNumber : keyScaleNumber >> 2) - 1) / 4.0);
		const double s = speedUp[i];
		o.ar = std::isinf(o.op.attackSec) ? 0 : FMVoice::NearestRate(o.op.attackSec, 1, 15, [s](int r) { return FMVoice::AttackTime(FMVoice::ChipOPL, r) / s; });
		const auto nearest = [s](double speed) { return FMVoice::NearestRate(speed, 1, 15, [s](int r) { return FMVoice::DecaySpeed(FMVoice::ChipOPL, r) * s; }); };
		const double slowest = FMVoice::DecaySpeed(FMVoice::ChipOPL, 1) * s * 0.5;
		o.dr = o.op.decayDbs < slowest ? 0 : nearest(o.op.decayDbs);
		o.sl = std::min(15, static_cast<int>(o.op.sustainDb / 3.0 + 0.5));
		o.releaseRate = nearest(o.op.releaseDbs);
		// Второго спада у OPL нет, но без флага удержания после SL он идёт дальше
		// со скоростью RR. Настоящую RR движок записывает при отпускании ноты.
		o.hold = o.op.sustainDbs < slowest;
		o.rr = o.hold ? o.releaseRate : nearest(o.op.sustainDbs);
	}

	// Исходный голос в модели.
	ModelVoice original;
	for(int i = 0; i < 4; i++)
	{
		original[i].ratio2 = std::clamp(static_cast<int>(std::lround(ratios[i] * 2.0)), 1, 60);
		original[i].db = ops[i].silent ? SilentDb : ops[i].op.levelDb;
		original[i].detuneHz = ops[i].detuneHz;
		original[i].wave = ops[i].wave;
		original[i].env = {ops[i].op.attackSec, ops[i].op.decayDbs, ops[i].op.sustainDb, ops[i].op.sustainDbs};
	}
	const auto build = [&](const Candidate &c)
	{
		ModelVoice voice;
		for(int i = 0; i < 4; i++)
		{
			const int s = c.source[i];
			voice[i].db = s < 0 ? SilentDb : c.level[i] * 0.75;
			if(s < 0)
				continue;
			voice[i].ratio2 = static_cast<int>(Multiple[c.multiple[i]] * 2.0);
			voice[i].wave = c.wave[i];
			voice[i].env = QuantizedEnvelope(ops[s], speedUp[s]);
		}
		return voice;
	};
	const auto candidate = [&](int connection, const std::array<int, 4> &from)
	{
		Candidate c;
		c.connection = connection;
		c.source = from;
		for(int i = 0; i < 4; i++)
		{
			if(from[i] >= 0 && ops[from[i]].silent)
				c.source[i] = -1;
			const int s = std::max(from[i], 0);
			c.level[i] = std::clamp(static_cast<int>(std::lround(ops[s].op.levelDb / 0.75)), 0, 63);
			c.multiple[i] = NearestMultiple(ratios[s]);
			c.wave[i] = ops[s].wave;
		}
		c.feedback = feedback;
		return c;
	};

	Candidate best;
	bool exact = true;
	if(algorithm == 0)
		best = candidate(0, {0, 1, 2, 3});
	else if(algorithm == 4)
		best = candidate(2, {0, 1, 2, 3});
	else if(algorithm == 6 && (!feedback || ops[0].silent))
	{
		best = candidate(3, {2, 0, 1, 3});
		best.feedback = 0;
	} else
		exact = false;

	if(!exact || !ratiosFit)
	{
		if(!exact)
			result.lost |= LostAlgorithm;
		const Target target{original, YMRouting[algorithm], feedback};
		std::vector<Candidate> pool;
		constexpr size_t Finalists = 8;
		if(exact)
			pool.push_back(best);
		else
		{
			for(int connection = 0; connection < 4; connection++)
			{
				for(int code = 0; code < 625; code++)
				{
					const std::array<int, 4> from{code % 5 - 1, code / 5 % 5 - 1, code / 25 % 5 - 1, code / 125 - 1};
					bool useful = true;
					for(const int s : from)
						useful &= s < 0 || !ops[s].silent;
					if(!useful)
						continue;
					// Обратная связь только у первого оператора: исходная — если он
					// и есть исходный первый.
					Candidate c = candidate(connection, from);
					c.feedback = from[0] == 0 ? feedback : 0;
					const double limit = pool.size() < Finalists ? FMVoice::Infinite : pool.back().error;
					c.error = target.Error(build(c), OPLRouting[connection], c.feedback, true, limit);
					if(c.error >= limit)
						continue;
					pool.insert(std::upper_bound(pool.begin(), pool.end(), c, [](const Candidate &a, const Candidate &b) { return a.error < b.error; }), c);
					if(pool.size() > Finalists)
						pool.pop_back();
				}
			}
		}
		best.error = FMVoice::Infinite;
		for(Candidate c : pool)
		{
			c.error = target.Error(build(c), OPLRouting[c.connection], c.feedback, false, FMVoice::Infinite);
			const auto attempt = [&](Candidate next)
			{
				next.error = target.Error(build(next), OPLRouting[next.connection], next.feedback, false, c.error);
				// Мелкий выигрыш не стоит ухода от исходных параметров.
				if(next.error < c.error * 0.995 - 1e-6)
				{
					c = next;
					return true;
				}
				return false;
			};
			for(int pass = 0; pass < 8; pass++)
			{
				bool improved = false;
				for(int i = 0; i < 4; i++)
				{
					if(c.source[i] < 0)
						continue;
					for(const int change : {-8, 8, -3, 3, -1, 1})
					{
						Candidate next = c;
						next.level[i] = std::clamp(next.level[i] + change, 0, 63);
						if(next.level[i] != c.level[i])
							improved |= attempt(next);
					}
					for(const int m : Multiples)
					{
						Candidate next = c;
						next.multiple[i] = m;
						if(m != c.multiple[i])
							improved |= attempt(next);
					}
					for(uint8 w = 0; w < 8; w++)
					{
						Candidate next = c;
						next.wave[i] = w;
						if(w != c.wave[i])
							improved |= attempt(next);
					}
				}
				for(int f = 0; f < 8 && c.source[0] >= 0; f++)
				{
					Candidate next = c;
					next.feedback = f;
					if(f != c.feedback)
						improved |= attempt(next);
				}
				if(!improved)
					break;
			}
			if(c.error < best.error)
				best = c;
		}
	}

	// Голос, которому хватает двух операторов, не занимает пару каналов.
	const auto unused = [&](int op) { return best.source[op] < 0 || best.level[op] >= 63; };
	if(best.connection == 2 && unused(3))
		result.fourOp = false;
	else if(best.connection == 3 && unused(2))
	{
		for(auto *field : {&best.source, &best.level, &best.multiple})
			std::swap((*field)[1], (*field)[3]);
		std::swap(best.wave[1], best.wave[3]);
		best.connection = 1;
		result.fourOp = false;
	}

	// Громкость добирается уровнем выходных операторов, всем поровну, пока
	// самый громкий не упрётся в ноль.
	const uint8 carriers = result.fourOp ? OPLRouting[best.connection].carriers : (best.connection & 1) ? 3 : 2;
	const int wanted = static_cast<int>(std::lround(louderDb / 0.75));
	int shift = wanted;
	// Инструменты, пришедшие с OPL, держат его закон громкости, отсчитанный от
	// исходного уровня: уровень возвращается им, а разница уходит в ослабление.
	const bool oplLaw = HasOplVolume(sample.fmOplVolume) && !(sample.fmOplVolume[0] & FMOplVolumeLog);
	int aboveOriginal = 0;
	if(oplLaw)
	{
		aboveOriginal = 127;
		for(int op = 0; op < 4; op++)
		{
			const uint8 original = sample.fmOplVolume[op + 1];
			if(!(YMRouting[algorithm].carriers & (1 << op)) || ops[op].silent || original > 63)
				continue;
			const int ksl = static_cast<int>(std::lround(FMVoice::OPLKslMiddleDb[ops[op].ksl] / 0.75));
			aboveOriginal = std::min(aboveOriginal, (sample.opn2[2 + op * 7] & 127) - original - ksl);
		}
		aboveOriginal = std::clamp(aboveOriginal == 127 ? 0 : aboveOriginal, 0, 63);
		shift = std::max(shift, aboveOriginal);
	}
	if(shift)
	{
		for(int op = 0; op < (result.fourOp ? 4 : 2); op++)
			if((carriers & (1 << op)) && best.source[op] >= 0)
				shift = std::min(shift, best.level[op]);
		for(int op = 0; op < 4; op++)
			if((carriers & (1 << op)) && best.source[op] >= 0)
				best.level[op] = std::min(63, best.level[op] - shift);
	}
	result.release[4] = static_cast<uint8>(std::clamp(shift - wanted, 0, 63));

	for(int op = 0; op < 4; op++)
	{
		OPLPatch &patch = op < 2 ? result.first : result.second;
		const int i = op & 1;
		if(best.source[op] < 0)
		{
			patch[0 + i] = OPL::SUSTAIN_ON | 1;
			patch[2 + i] = 63;
			patch[6 + i] = 0x0F;
			continue;
		}
		const SourceOperator &o = ops[best.source[op]];
		patch[0 + i] = static_cast<uint8>((o.op.tremolo ? OPL::TREMOLO_ON : 0) | (vibratoCents >= 3.0 ? OPL::VIBRATO_ON : 0) | (o.hold ? OPL::SUSTAIN_ON : 0) | (o.ksr ? OPL::KSR : 0) | best.multiple[op]);
		// Уровень YM включает KSL середины клавиатуры, у OPL его считает сам чип.
		const int ksl = static_cast<int>(std::lround(FMVoice::OPLKslMiddleDb[o.ksl] / 0.75));
		patch[2 + i] = static_cast<uint8>((o.ksl << 6) | std::max(0, best.level[op] - ksl));
		patch[4 + i] = static_cast<uint8>((o.ar << 4) | o.dr);
		patch[6 + i] = static_cast<uint8>((o.sl << 4) | o.rr);
		patch[8 + i] = best.wave[op];
		if(!o.hold)
			result.release[op] = static_cast<uint8>(o.releaseRate);
	}
	result.first[10] = static_cast<uint8>((best.feedback << 1) | (best.connection & 1));
	result.second[10] = static_cast<uint8>(best.connection >> 1);
	// Шаг громкости канала — шаг Total Level, как у микшера YM. Инструменты,
	// пришедшие с OPL, и на YM держали его закон громкости.
	if(!oplLaw)
		result.first[11] = result.second[11] = OPLFurnaceLogVolume;
	return result;
}

// Канал оператора (Ext-режим третьего канала YM2612) играет один оператор
// общего голоса: отдельным голосом OPL он не переводится.
inline bool CanConvert(const ModSample &sample)
{
	return sample.isOPN2 && !(sample.fmLfo[FMLfoFlags] & FMLfoExt3Mask);
}

// На сколько дБ несущая чипа этого инструмента громче несущей OPL с учётом
// громкости чипов в песне.
inline double LouderDb(const ModSample &sample, const std::array<uint16, ChipKinds> &chipVolume, double oplVolume)
{
	const auto chip = sample.isOPM ? FMVoice::ChipOPM : FMVoice::ChipOPN2;
	const double volume = chipVolume[sample.isOPZ ? ChipOPZ : sample.isOPM ? ChipOPM : ChipOPN2];
	return FMVoice::Models[chip].carrierDb - FMVoice::Models[FMVoice::ChipOPL].carrierDb + 20.0 * std::log10(std::max(volume, 1.0) / std::max(oplVolume, 1.0));
}

// Ставит переведённый голос в сэмпл вместо патча YM.
inline void Apply(ModSample &sample, const Result &result)
{
	const auto macros = sample.fmMacros;
	const auto pitchMacros = PitchMacros(sample.fmMacroSet);
	sample.SetAdlib(true, result.first);
	sample.fmOpMute = 0;  // операторы другие
	sample.fmMacros = macros;
	sample.fmMacroSet = pitchMacros;
	if(result.fourOp)
		sample.oplPair = std::make_shared<OPLPatch>(result.second);
	sample.oplExtra = result.release;
	sample.nC5Speed = static_cast<uint32>(std::clamp<int64>(std::llround(sample.nC5Speed / result.scale), 1, 999999999));
}

}  // namespace FMToOPL

OPENMPT_NAMESPACE_END
