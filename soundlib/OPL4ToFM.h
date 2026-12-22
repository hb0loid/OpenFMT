/*
 * OPL4ToFM.h
 * ----------
 * Purpose: Перевод голосов OPL подбором: все в четыре оператора и голоса в два
 *          оператора с формами волны, которых у чипа нет.
 * Notes  : Соединения 0 и 2, а без обратной связи и 3, у YM есть точно такие же
 *          (алгоритмы 0, 4 и 6). Остальным схемам и формам волны, которых у чипа
 *          нет, алгоритм, уровни и множители подбираются по спектру — той же
 *          моделью, что и обратный перевод (FMToOPL.h). Остальные голоса в два
 *          оператора ложатся точно, их переводит FMVoice.h.
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "FMToOPL.h"
#include <execution>

OPENMPT_NAMESPACE_BEGIN

namespace OPL4ToFM
{

// Доля сравнения по полосам частот (замер: 0,5 лучше 0 и 0,8).
inline constexpr double BandWeight = 0.5;
// У двух операторов cutoff и огибающая фильтра убавляют модулятор: голос должен
// походить на исходный и с модулятором тише на QuietDb. Вес этого сравнения.
inline constexpr double QuietWeight = 0.5, QuietDb = 12.0;

// Голос YM: source — чей это оператор OPL (-1 — молчит), part — какая по счёту
// гармоника его формы волны, уровни — в шагах Total Level относительно OPL.
struct Candidate
{
	int algorithm = 0, feedback = 0;
	std::array<int, 4> source{}, level{}, multiple{};
	std::array<uint8, 4> wave{};  // форма волны YM2414
	double error = FMVoice::Infinite;
};

inline double MultipleRatio(int multiple) { return multiple ? multiple : 0.5; }
inline int NearestMultiple(double ratio) { return ratio < 0.75 ? 0 : std::clamp(static_cast<int>(std::lround(ratio)), 1, 15); }

// Два оператора: сложение или FM.
inline constexpr FMToOPL::Routing TwoOpRouting[2] = {{{0, 1, 0, 0}, 2}, {{0, 0, 0, 0}, 3}};

// Переводит голос OPL подбором; возвращает потери (FMVoice::Loss).
inline uint8 ConvertSample(ModSample &sample, bool opm, bool opz)
{
	opm |= opz;
	const bool fourOp = sample.oplPair != nullptr;
	const OPLPatch first = sample.adlib, second = fourOp ? *sample.oplPair : OPLPatch{};
	const OPLVoiceExtra extra = sample.oplExtra;
	const int connection = (first[10] & OPL::CONNECTION_BIT) | ((second[10] & OPL::CONNECTION_BIT) << 1);
	const FMToOPL::Routing &sourceRouting = fourOp ? FMToOPL::OPLRouting[connection] : TwoOpRouting[connection];
	const int feedback = (first[10] & OPL::FEEDBACK_MASK) >> 1;
	const uint8 outputs = sourceRouting.carriers;

	std::array<FMVoice::Operator, 4> ops;
	std::array<uint8, 4> sourceLevel{};
	// Уровни голоса считаются с KSL середины клавиатуры, а спектр — с настоящим
	// на ноте C-5 инструмента: kslDb — разница.
	std::array<double, 4> kslDb{};
	const uint32 milliHertz = mpt::saturate_round<uint32>(261625.565 * std::max<uint32>(sample.nC5Speed, 1) / 8363.0);
	bool vibrato = false, tremolo = false;
	for(int op = 0; op < 4; op++)
	{
		const OPLPatch &patch = op < 2 ? first : second;
		ops[op] = FMVoice::ReadOPLOperator(patch, op & 1, extra[op], opz);
		sourceLevel[op] = patch[2 + (op & 1)];
		const uint8 ksl = sourceLevel[op] >> 6;
		kslDb[op] = OplKslAttenuation(ksl, milliHertz) * 0.1875 - FMVoice::OPLKslMiddleDb[ksl];
		ops[op].silent = (!fourOp && op >= 2) || (sourceLevel[op] & OPL::TOTAL_LEVEL_MASK) == 63 || !(patch[4 + (op & 1)] >> 4);
		if(ops[op].silent)
			continue;
		vibrato |= (patch[op & 1] & OPL::VIBRATO_ON) != 0;
		tremolo |= ops[op].tremolo;
	}

	// Формы волны, у которых основная гармоника выше основного тона, могут не
	// поместиться в множитель YM: тогда весь голос опускается на октаву, а строй
	// поднимается.
	const auto &parts = opz ? FMVoice::OPZWaveParts : FMVoice::OPLWaveParts;
	uint8 lost = FMVoice::LostNothing;
	int pitchOctaves = 0;
	const auto tooHigh = [&]
	{
		return std::any_of(ops.begin(), ops.end(), [&](const auto &op) { return !op.silent && op.ratio * parts[op.waveform][0].multiple > 15.0; });
	};
	while(tooHigh() && pitchOctaves < 3)
	{
		const bool exact = std::all_of(ops.begin(), ops.end(), [](const auto &op) { return op.silent || op.ratio == 1.0 || (op.ratio >= 2.0 && std::fmod(op.ratio, 2.0) == 0.0); });
		if(!exact || !sample.nC5Speed || sample.nC5Speed > std::numeric_limits<uint32>::max() / 2)
			break;
		for(auto &op : ops)
			op.ratio *= 0.5;
		sample.nC5Speed *= 2;
		pitchOctaves++;
	}
	if(tooHigh())
		lost |= FMVoice::LostRatio;

	bool wavesFit = true;
	for(const auto &op : ops)
		wavesFit &= op.silent || op.waveform == 0;
	if(!wavesFit)
		lost |= FMVoice::LostWaveform;

	// Выходные операторы YM громче, чем у OPL: запас вверх по уровню.
	const double louderDb = FMVoice::Models[opm ? FMVoice::ChipOPM : FMVoice::ChipOPN2].carrierDb - FMVoice::Models[FMVoice::ChipOPL].carrierDb;
	const int headroom = static_cast<int>(louderDb / 0.75);
	const auto lowestLevel = [&](int algorithm, int op) { return (FMToOPL::YMRouting[algorithm].carriers & (1 << op)) ? -headroom : 0; };

	// repeated — оператору, взятому повторно, дать следующую гармонику его формы.
	const auto candidate = [&](int algorithm, const std::array<int, 4> &from, bool repeated)
	{
		Candidate c;
		c.algorithm = algorithm;
		c.feedback = from[0] == 0 ? feedback : 0;
		std::array<int, 4> used{};
		for(int op = 0; op < 4; op++)
		{
			c.source[op] = from[op] >= 0 && ops[from[op]].silent ? -1 : from[op];
			if(c.source[op] < 0)
				continue;
			const auto &source = ops[c.source[op]];
			const auto &part = parts[source.waveform][repeated ? std::min(used[c.source[op]]++, 2) : 0];
			const double multiple = part.multiple ? part.multiple : 1.0;
			c.level[op] = std::clamp(static_cast<int>(std::lround((source.levelDb - part.db) / 0.75)), lowestLevel(algorithm, op), 127);
			c.multiple[op] = NearestMultiple(source.ratio * multiple);
			c.wave[op] = source.waveform ? part.opzWave : source.opzWave;
		}
		return c;
	};

	Candidate best;
	bool exact = wavesFit && fourOp;
	if(!fourOp)
		exact = false;
	else if(connection == 0)
		best = candidate(0, {0, 1, 2, 3}, false);
	else if(connection == 2)
		best = candidate(4, {0, 1, 2, 3}, false);
	else if(connection == 3 && (!feedback || ops[0].silent))
		best = candidate(6, {1, 2, 0, 3}, false);
	else
		exact = false;

	if(!exact)
	{
		// Огибающие в модели — на ноте C-5 инструмента.
		const double octaves = std::log2(std::max<uint32>(sample.nC5Speed, 1) / 8363.0);
		const int keyScaleNumber = std::clamp(static_cast<int>(std::floor(7.0 + 2.0 * octaves)), 0, 15);
		std::array<FMToOPL::Envelope, 4> envelopes;
		FMToOPL::ModelVoice original;
		for(int op = 0; op < 4; op++)
		{
			const OPLPatch &patch = op < 2 ? first : second;
			const double speedUp = std::exp2(((ops[op].keyScale ? keyScaleNumber : keyScaleNumber >> 2) - 1) / 4.0);
			envelopes[op] = {ops[op].attackSec / speedUp, ops[op].decayDbs * speedUp, ops[op].sustainDb >= 45.0 ? 93.0 : ops[op].sustainDb, ops[op].sustainDbs * speedUp};
			original[op].ratio2 = static_cast<int>(std::lround(ops[op].ratio * 2.0));
			original[op].db = ops[op].silent ? FMToOPL::SilentDb : ops[op].levelDb + kslDb[op];
			original[op].wave = patch[8 + (op & 1)] & 0x07;
			original[op].env = envelopes[op];
		}
		const auto build = [&](const Candidate &c, double quietDb = 0.0)
		{
			FMToOPL::ModelVoice voice;
			for(int op = 0; op < 4; op++)
			{
				voice[op].db = c.source[op] < 0 ? FMToOPL::SilentDb : c.level[op] * 0.75 + kslDb[c.source[op]];
				if(c.source[op] < 0)
					continue;
				if(c.source[op] == 0 && !(FMToOPL::YMRouting[c.algorithm].carriers & (1 << op)))
					voice[op].db += quietDb;
				voice[op].ratio2 = static_cast<int>(MultipleRatio(c.multiple[op]) * 2.0);
				voice[op].wave = static_cast<uint8>(FMToOPL::OPZWaveOffset + c.wave[op]);
				voice[op].env = envelopes[c.source[op]];
			}
			return voice;
		};
		const FMToOPL::Target target{original, sourceRouting, feedback, BandWeight};
		const bool twoTargets = !fourOp && !connection && !ops[0].silent;
		FMToOPL::ModelVoice originalQuiet = original;
		originalQuiet[0].db += QuietDb;
		const FMToOPL::Target quietTarget{originalQuiet, sourceRouting, feedback, BandWeight};
		const auto error = [&](const Candidate &c, bool quick, double limit)
		{
			const FMToOPL::Routing &routing = FMToOPL::YMRouting[c.algorithm];
			if(!twoTargets)
				return target.Error(build(c), routing, c.feedback, quick, limit);
			limit *= 1.0 + QuietWeight;
			const double full = target.Error(build(c), routing, c.feedback, quick, limit);
			if(full > limit)
				return full;
			return (full + QuietWeight * quietTarget.Error(build(c, QuietDb), routing, c.feedback, quick, (limit - full) / QuietWeight)) / (1.0 + QuietWeight);
		};

		// Втрое меньше начал — в среднем на 3–4% дальше от исходного звука.
		const size_t finalists = fourOp ? 24 : 48;
		std::vector<Candidate> pool;
		for(int algorithm = 0; algorithm < 8; algorithm++)
		{
			for(int code = 0; code < 625; code++)
			{
				const std::array<int, 4> from{code % 5 - 1, code / 5 % 5 - 1, code / 25 % 5 - 1, code / 125 - 1};
				bool useful = true, repeated = false;
				for(int op = 0; op < 4; op++)
				{
					if(from[op] < 0)
						continue;
					useful &= !ops[from[op]].silent;
					// На выходе — только выходные операторы OPL: спектр сверяется в
					// начале ноты, а огибающая модулятора на длинной уведёт громкость.
					useful &= !(FMToOPL::YMRouting[algorithm].carriers & (1 << op)) || (outputs & (1 << from[op]));
					for(int other = 0; other < op; other++)
						repeated |= from[other] == from[op] && ops[from[op]].waveform != 0;
				}
				if(!useful)
					continue;
				for(int variant = 0; variant <= (repeated ? 1 : 0); variant++)
				{
					Candidate c = candidate(algorithm, from, variant != 0);
					const double limit = pool.size() < finalists ? FMVoice::Infinite : pool.back().error;
					c.error = error(c, true, limit);
					if(c.error >= limit)
						continue;
					pool.insert(std::upper_bound(pool.begin(), pool.end(), c, [](const Candidate &a, const Candidate &b) { return a.error < b.error; }), c);
					if(pool.size() > finalists)
						pool.pop_back();
				}
			}
		}
		// У двух операторов есть ещё раскладка по гармоникам (FMVoice::FromOPL):
		// в ней модуляторы приведены к номеру гармоники несущей.
		if(!fourOp)
		{
			const FMVoice::Voice split = FMVoice::FromOPL(first, opz, extra);
			Candidate c;
			c.algorithm = split.algorithm;
			c.feedback = split.feedback;
			for(int op = 0; op < 4; op++)
			{
				const auto &from = split.ops[op];
				c.source[op] = FMVoice::IsOPLModulator(split, op) ? 0 : 1;
				if(from.silent || ops[c.source[op]].silent)
				{
					c.source[op] = -1;
					continue;
				}
				c.level[op] = std::clamp(static_cast<int>(std::lround(from.levelDb / 0.75)), lowestLevel(c.algorithm, op), 127);
				c.multiple[op] = NearestMultiple(std::ldexp(from.ratio, -pitchOctaves));
				c.wave[op] = from.opzWave;
			}
			pool.push_back(c);
		}
		std::for_each(std::execution::par, pool.begin(), pool.end(), [&](Candidate &c)
		{
			c.error = error(c, false, FMVoice::Infinite);
			const auto attempt = [&](Candidate next)
			{
				next.error = error(next, false, c.error);
				// Мелкий выигрыш не стоит ухода от исходных параметров.
				if(next.error >= c.error * 0.995 - 1e-6)
					return false;
				c = next;
				return true;
			};
			for(int pass = 0; pass < 8; pass++)
			{
				bool improved = false;
				for(int op = 0; op < 4; op++)
				{
					if(c.source[op] < 0)
						continue;
					for(const int change : {-8, 8, -3, 3, -1, 1})
					{
						Candidate next = c;
						next.level[op] = std::clamp(next.level[op] + change, lowestLevel(c.algorithm, op), 127);
						if(next.level[op] != c.level[op])
							improved |= attempt(next);
					}
					for(int multiple = 0; multiple < 16; multiple++)
					{
						Candidate next = c;
						next.multiple[op] = multiple;
						if(multiple != c.multiple[op])
							improved |= attempt(next);
					}
					for(uint8 wave = 0; opz && wave < 8; wave++)
					{
						Candidate next = c;
						next.wave[op] = wave;
						if(wave != c.wave[op])
							improved |= attempt(next);
					}
				}
				// Поиск встал: на место оператора — другой исходный или другая гармоника его формы.
				for(int op = 0; op < 4 && !improved; op++)
				{
					for(int from = 0; from < 4; from++)
					{
						if(ops[from].silent || ((FMToOPL::YMRouting[c.algorithm].carriers & (1 << op)) && !(outputs & (1 << from))))
							continue;
						for(int i = 0; i < 3; i++)
						{
							const auto &part = parts[ops[from].waveform][i];
							if(i && !part.multiple)
								break;
							Candidate next = c;
							next.source[op] = from;
							next.level[op] = std::clamp(static_cast<int>(std::lround((ops[from].levelDb - part.db) / 0.75)), lowestLevel(c.algorithm, op), 127);
							next.multiple[op] = NearestMultiple(ops[from].ratio * (part.multiple ? part.multiple : 1.0));
							next.wave[op] = ops[from].waveform ? part.opzWave : ops[from].opzWave;
							improved |= attempt(next);
						}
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
		});
		best = *std::min_element(pool.begin(), pool.end(), [](const Candidate &a, const Candidate &b) { return a.error < b.error; });
		// Подбор по наименьшей ошибке занижает уровень там, где спектр сошёлся
		// не весь: выходные операторы возвращаются к исходной громкости.
		const int quieter = static_cast<int>(std::lround(target.QuieterDb(build(best), FMToOPL::YMRouting[best.algorithm], best.feedback) / 0.75));
		int shift = std::clamp(quieter, -8, 8);
		for(int op = 0; op < 4; op++)
			if(best.source[op] >= 0 && lowestLevel(best.algorithm, op) < 0)
				shift = std::min(shift, best.level[op] + headroom);
		for(int op = 0; op < 4; op++)
			if(best.source[op] >= 0 && lowestLevel(best.algorithm, op) < 0)
				best.level[op] = std::min(best.level[op] - shift, 127);
		// Схема у YM есть только для этих соединений.
		if(fourOp && !(connection == 0 && best.algorithm == 0) && !(connection == 2 && best.algorithm == 4))
			lost |= FMVoice::LostAlgorithm;
	}

	FMVoice::Voice voice;
	voice.algorithm = best.algorithm;
	voice.feedback = best.feedback;
	std::array<FMVoice::OPLSource, 4> sources;
	for(int op = 0; op < 4; op++)
	{
		const int s = best.source[op];
		voice.ops[op] = ops[std::max(s, 0)];
		voice.ops[op].silent = s < 0;
		if(s < 0)
			continue;
		// Громкость канала правит выходные операторы YM по закону выходного
		// оператора OPL, в который идёт исходный; остальные — модуляторы.
		int output = s;
		while(output < 3 && !(outputs & (1 << output)))
			output++;
		const bool carrier = voice.IsCarrier(op);
		voice.ops[op].ratio = MultipleRatio(best.multiple[op]);
		voice.ops[op].levelDb = best.level[op] * 0.75;
		if(carrier)
			voice.ops[op].levelDb += extra[4] * 0.75;
		voice.ops[op].waveform = 0;
		voice.ops[op].opzWave = best.wave[op];
		sources[op] = {static_cast<uint8>((sourceLevel[s] & OPL::KSL_MASK) | (sourceLevel[carrier ? output : s] & OPL::TOTAL_LEVEL_MASK)), !carrier, !fourOp && !carrier && s != 0};
	}
	// Cutoff у сложения правит первый оператор, он же выходной.
	const bool additive = !fourOp && connection && best.algorithm == 7;
	FMVoice::SetOPLLfo(voice, vibrato, tremolo);
	FMVoice::StoreOPLVoice(sample, voice, sources, additive, (first[11] & OPLFurnaceLogVolume) != 0, pitchOctaves, opm, opz);
	return lost;
}

// Любой инструмент OPL — на YM2612, YM2151 или YM2414 (opz).
inline uint8 ConvertOPLSample(ModSample &sample, bool opm, bool opz = false)
{
	sample.fmOpMute = sample.fmOpLock = 0;  // операторы другие
	if(sample.uFlags[CHN_ADLIB] && !sample.isOPN2 && !sample.psg && !sample.ofm8)
	{
		if(sample.oplPair || (FMVoice::OPLLosses(sample.adlib, opz) & FMVoice::LostWaveform))
			return ConvertSample(sample, opm, opz);
	}
	return FMVoice::ConvertOPLSample(sample, opm, opz);
}

}  // namespace OPL4ToFM

OPENMPT_NAMESPACE_END
