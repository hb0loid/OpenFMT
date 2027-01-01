/*
 * OFM8.h
 * ------
 * Purpose: OFM8, OpenFMT's own virtual FM synthesizer: eight operators per voice, free routing.
 * Notes  : Голосов столько, сколько каналов: отнимать их не приходится. Огибающая
 *          считается в дробных числах по тем же законам, что у YM2612 (приращения
 *          таблицы скоростей усреднены), поэтому голоса YM и OPL звучат так же.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "BlipKernel.h"
#include "ChannelScopes.h"
#include "ChipRoute.h"
#include "FMOperatorState.h"
#include "ModChannel.h"
#include "OFM8Patch.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

OPENMPT_NAMESPACE_BEGIN

class OFM8
{
public:
	static constexpr uint32 Rates[OFM8Patch::NumClocks] = {53267, 55930, 49716};
	// Огибающая YM идёт раз в три отсчёта, OPL3 — каждый отсчёт.
	static constexpr uint32 EnvelopeDividers[OFM8Patch::NumClocks] = {3, 3, 1};
	static constexpr double UnitDb = 0.09375;     // Единица ослабления огибающей
	static constexpr double Silence = 1023.0;
	static constexpr double ReferenceHz = 261.6256;  // C-5 трекера

	// Приращение огибающей за её шаг на ступени rate (0–63): с 60-й быстрее некуда.
	static double RateSpeed(double rate)
	{
		rate = std::min(rate, 60.0);
		const double whole = std::floor(rate / 4.0);
		return (4.0 + rate - whole * 4.0) / 8.0 * std::exp2(whole - 11.0);
	}

private:
	static constexpr size_t Ops = OFM8Patch::Operators;
	static constexpr size_t TableBits = 10, TableSize = size_t(1) << TableBits;
	static constexpr double OperatorPeak = 5461.0;  // Один оператор YM2612 из 32768
	static constexpr double FullModulation = 4.0;   // Периодов фазы при уровне 127
	static constexpr int32 MixerReference = 6169;   // Как у остальных чипов (OPN2.h)
	static constexpr double DCCutoff = 5.0;
	// Пересчёт частоты здесь глуше, чем линейная интерполяция, через которую в
	// OpenMPT звучит OPL3: её голосам верх возвращается (6 кГц — 0,7 дБ, 14 кГц — 2,6).
	static constexpr double OPLTreble = 0.27;

	enum class Stage : uint8 { Attack, Decay, Sustain, Release, Reverb };

	struct Operator
	{
		double phase = 0.0, step = 0.0;
		double envelope = Silence;
		Stage stage = Stage::Release;
		bool inverted = false;
		double amplitude = 0.0;        // Амплитуда с учётом огибающей и уровня
		double outputGain = 0.0;       // Громкость канала на выходе оператора
		double volumeDb = 0.0;         // Она же, когда правит уровень оператора
		double scaledLevel = 0.0;      // Уровень с громкостью и KSL, дБ
		std::array<double, 2> history{};  // Два последних отсчёта — обратная связь
		std::array<double, 5> speed{};    // Приращение за шаг огибающей по стадиям
		bool instant = false;
		uint32 noise = 1;
		double noiseValue = 0.0;
		double left = 0.0, right = 0.0;
		uint32 wait = 0;               // Сколько отсчётов до атаки, если она с задержкой
	};

	struct Voice
	{
		CHANNELINDEX channel = CHANNELINDEX_INVALID;
		std::shared_ptr<const OFM8Patch> patch;
		OFM8Patch work;                   // Патч с правками эффектов
		std::array<int16, Ops> levels{};  // Уровни, заданные эффектами, -1 — нет
		std::array<Operator, Ops> ops;
		std::array<double, Ops> factor{};         // Множитель частоты от макроса, 0 — нет
		std::array<uint32, Ops> opMilliHertz{};   // Своя нота оператора от макроса, 0 — нота канала
		uint8 ownNote = 0;                        // У кого она задана на этом тике
		bool changed = false;                     // Макросы поменяли голос
		std::array<std::array<double, Ops>, Ops> input{};
		uint8 used = 0, mute = 0;
		double gain = 1.0, fade = 1.0, macroGain = 1.0;
		uint8 volume = 63, modVolume = 63;
		int32 pan = 128;
		uint32 milliHertz = 0;
		bool keyed = false, active = false;
		uint32 strike = 0;
		uint32 divider = 0;
		uint32 rate = Rates[0], envelopeDivider = EnvelopeDividers[0];
		uint64 phase = 0;
		double pitchLfo = 0.0, ampLfo = 0.0;  // Фаза LFO
		double vibrato = 1.0, tremolo = 0.0;
		std::array<double, 2> dc{}, current{}, last{};
		std::array<Blip::Lane, 2> lanes;
		uint32 idle = 0;
		bool settle = false;  // Голос переставлен перемоткой: постоянную составляющую ещё не знает
	};

	std::array<std::unique_ptr<Voice>, MAX_CHANNELS> m_voices;
	// Уровни операторов, заданные эффектами, принадлежат каналу и переживают обрыв ноты.
	struct KeptLevels
	{
		std::shared_ptr<const OFM8Patch> patch;
		std::array<int16, Ops> levels{};
	};
	std::array<KeptLevels, MAX_CHANNELS> m_kept;
	uint32 m_rate;
	uint64 m_songFrames = 0;
	uint32 m_strikes = 0;  // Сколько нот взято, см. FMOperatorState
	int16 m_lfoSpeed = -1, m_opmLfo = -1;  // LFO, заданный песней

	using Table = std::array<float, TableSize>;
	static const std::array<Table, OFM8Patch::NumWaves> &Waves()
	{
		static const auto tables = []()
		{
			auto out = std::make_unique<std::array<Table, OFM8Patch::NumWaves>>();
			constexpr double pi = 3.14159265358979323846;
			for(size_t i = 0; i < TableSize; i++)
			{
				const double x = (i + 0.5) / TableSize;
				const double s = std::sin(2.0 * pi * x), s2 = std::sin(4.0 * pi * x);
				const auto set = [&](OFM8Patch::Wave wave, double value) { (*out)[wave][i] = static_cast<float>(value); };
				const bool first = x < 0.5;
				set(OFM8Patch::WaveSine, s);
				set(OFM8Patch::WaveHalfSine, first ? s : 0.0);
				set(OFM8Patch::WaveAbsSine, std::abs(s));
				set(OFM8Patch::WavePulseSine, std::fmod(x, 0.5) < 0.25 ? std::abs(s) : 0.0);
				set(OFM8Patch::WaveEvenSine, first ? s2 : 0.0);
				set(OFM8Patch::WaveEvenAbsSine, first ? std::abs(s2) : 0.0);
				set(OFM8Patch::WaveSquare, first ? 1.0 : -1.0);
				// У OPL3 показатель растёт на 1/32 за отсчёт фазы из 1024.
				set(OFM8Patch::WaveDerivedSquare, first ? std::exp2(-x * 32.0) : -std::exp2(-(1.0 - x) * 32.0));
				set(OFM8Patch::WaveSine2, s * std::abs(s));
				set(OFM8Patch::WaveHalfSine2, first ? s * s : 0.0);
				set(OFM8Patch::WaveEvenSine2, first ? s2 * std::abs(s2) : 0.0);
				set(OFM8Patch::WaveEvenAbsSine2, first ? s2 * s2 : 0.0);
				set(OFM8Patch::WaveTriangle, x < 0.25 ? 4.0 * x : x < 0.75 ? 2.0 - 4.0 * x : 4.0 * x - 4.0);
				set(OFM8Patch::WaveSaw, first ? 2.0 * x : 2.0 * x - 2.0);
				set(OFM8Patch::WaveNoise, 0.0);
			}
			return out;
		}();
		return *tables;
	}

	static double Gain(double db) { return std::exp2(db * (-1.0 / 6.020599913279624)); }
	// Громкость связи: 127 — без ослабления, шаг 0,75 дБ, 0 — нет.
	static double AmountGain(uint8 amount) { return amount ? Gain((OFM8Patch::MaxLevel - amount) * 0.75) : 0.0; }

	static double LfoHash(uint64 n)
	{
		n = (n ^ (n >> 30)) * 0xBF58476D1CE4E5B9ull;
		n = (n ^ (n >> 27)) * 0x94D049BB133111EBull;
		return static_cast<double>((n ^ (n >> 31)) >> 11) / 9007199254740992.0;
	}
	// Качание от -1 до 1; amplitude — от 0 до 1 (ослабление).
	static double Lfo(uint8 wave, double phase, bool amplitude)
	{
		const double x = phase - std::floor(phase);
		double bipolar;
		switch(wave)
		{
		case OFM8Patch::LfoSaw: return amplitude ? 1.0 - x : (x < 0.5 ? 2.0 * x : 2.0 * x - 2.0);
		case OFM8Patch::LfoSquare: return amplitude ? (x < 0.5 ? 1.0 : 0.0) : (x < 0.5 ? 1.0 : -1.0);
		case OFM8Patch::LfoNoise: bipolar = 2.0 * LfoHash(static_cast<uint64>(static_cast<int64>(std::floor(phase)))) - 1.0; break;
		case OFM8Patch::LfoSine: bipolar = std::sin(x * 6.283185307179586); break;
		default:
			if(amplitude)
				return std::abs(1.0 - 2.0 * x);
			bipolar = x < 0.25 ? 4.0 * x : x < 0.75 ? 2.0 - 4.0 * x : 4.0 * x - 4.0;
		}
		return amplitude ? (bipolar + 1.0) * 0.5 : bipolar;
	}

	Voice *Find(CHANNELINDEX c) const { return c < MAX_CHANNELS ? m_voices[c].get() : nullptr; }

	double SongSeconds() const { return m_rate ? static_cast<double>(m_songFrames) / m_rate : 0.0; }
	double PitchLfoHz(const Voice &v) const { return SongLfoHz(v, v.work.pitchLfoRate / 100.0); }
	double AmpLfoHz(const Voice &v) const { return SongLfoHz(v, v.work.ampLfoRate / 100.0); }
	double SongLfoHz(const Voice &v, double own) const
	{
		static constexpr double OPN2Hz[8] = {3.98, 5.56, 6.02, 6.37, 6.88, 9.63, 48.1, 72.2};
		if(v.work.flags & OFM8Patch::LfoOPMUnits)
		{
			if(m_opmLfo < 0)
				return own;
			return m_opmLfo ? 3579545.0 / 64.0 * static_cast<double>((16 + (m_opmLfo & 15)) << (m_opmLfo >> 4)) / 1073741824.0 : 0.0;
		}
		if(m_lfoSpeed < 0)
			return own;
		return (m_lfoSpeed & 0x30) ? OPN2Hz[m_lfoSpeed & 7] : 0.0;
	}

	void SyncLfo(Voice &v)
	{
		// Без привязки к ноте LFO общий на песню: после перемотки он стоит там же.
		const bool sync = (v.work.flags & OFM8Patch::LfoKeySync) != 0;
		v.pitchLfo = sync ? 0.0 : SongSeconds() * PitchLfoHz(v);
		v.ampLfo = sync ? 0.0 : SongSeconds() * AmpLfoHz(v);
	}

	static void UpdateSteps(Voice &v)
	{
		for(size_t i = 0; i < Ops; i++)
		{
			const auto &p = v.work.ops[i];
			const double note = (v.opMilliHertz[i] ? v.opMilliHertz[i] : v.milliHertz) / 1000.0;
			const double vibrato = (p.flags & OFM8Patch::OpVibrato) ? v.vibrato : 1.0;
			const double hz = (p.flags & OFM8Patch::OpFixed) ? p.fixedHz / 100.0
				: (note * std::exp2(p.detune / 120000.0) + p.beat / 100.0) * p.ratio / OFM8Patch::RatioUnity;
			// Выше половины частоты синтеза — тоже как у чипов: заворот спектра.
			v.ops[i].step = std::max(0.0, hz) * vibrato / v.rate * (v.factor[i] ? v.factor[i] : 1.0);
		}
	}

	static void UpdateRates(Voice &v)
	{
		const double octaves = v.milliHertz ? std::log2(v.milliHertz / (ReferenceHz * 1000.0)) : 0.0;
		for(size_t i = 0; i < Ops; i++)
		{
			const auto &p = v.work.ops[i];
			auto &op = v.ops[i];
			const double scale = p.rateScale * 0.25 * octaves;
			const auto effective = [&](uint8 rate)
			{
				const double value = std::max(rate * 0.25 + scale, 0.0);
				return (v.work.flags & OFM8Patch::SteppedRates) ? std::floor(value) : value;
			};
			const auto speed = [&](uint8 rate) { return rate ? RateSpeed(effective(rate)) : 0.0; };
			op.instant = p.attack && (p.attack == OFM8Patch::InstantRate || effective(p.attack) >= 62.0);
			op.speed = {speed(p.attack), speed(p.decay), speed(p.sustainRate), speed(p.release), speed(p.reverb)};
		}
	}

	// Ослабление громкостью volume (0–63) оператора с уровнем level, дБ.
	static double VolumeDb(uint8 law, uint8 volume, uint8 level)
	{
		if(volume >= 63)
			return 0.0;
		switch(law)
		{
		case OFM8Patch::VolumeOPL:
			{
				const int room = 63 - std::min<int>(level, 63);
				return (room - room * (volume ? volume + 1 : 0) / 64) * 0.75;
			}
		case OFM8Patch::VolumeLinear: return volume ? -20.0 * std::log10(volume / 63.0) : 200.0;
		default: return (63 - volume) * 0.75;
		}
	}

	static void UpdateMix(Voice &v)
	{
		// Панорама — как у сэмплов с полной громкостью в центре.
		v.gain = Gain(-v.work.gain * 0.25) * v.fade * v.macroGain;
		for(size_t i = 0; i < Ops; i++)
		{
			const auto &p = v.work.ops[i];
			auto &op = v.ops[i];
			op.outputGain = AmountGain(p.output) * ((p.flags & OFM8Patch::OpVolume) ? 1.0 : Gain(VolumeDb(v.work.volumeLaw, v.volume, p.level)));
			op.volumeDb = 0.0;
			if(p.flags & (OFM8Patch::OpVolume | OFM8Patch::OpCutoff))
				op.volumeDb = VolumeDb(p.volumeLevel == OFM8Patch::VolumeStep ? OFM8Patch::VolumeYM : OFM8Patch::VolumeOPL, (p.flags & OFM8Patch::OpVolume) ? v.volume : v.modVolume, p.volumeLevel);
			const int32 pan = std::clamp(v.pan + p.pan * 2, 0, 256);
			op.left = op.outputGain * std::min<int32>(256 - pan, 128) / 128.0;
			op.right = op.outputGain * std::min<int32>(pan, 128) / 128.0;
		}
	}

	static void UpdateLevels(Voice &v)
	{
		for(size_t i = 0; i < Ops; i++)
		{
			const auto &p = v.work.ops[i];
			double level = p.level * 0.75 + v.ops[i].volumeDb;
			if(p.levelScale)
				level = std::max(0.0, level + p.scaleOffset * 0.375 + OplKslAttenuation(p.levelScale, v.milliHertz) * 0.1875);
			v.ops[i].scaledLevel = level;
		}
	}

	static void UpdateInputs(Voice &v)
	{
		for(size_t i = 0; i < Ops; i++)
		{
			for(size_t src = 0; src < Ops; src++)
				v.input[i][src] = AmountGain(v.work.ops[i].input[src]) * FullModulation;
		}
		v.used = v.work.UsedMask();
	}

	void Refresh(Voice &v)
	{
		UpdateRates(v);
		UpdateSteps(v);
		UpdateInputs(v);
		UpdateMix(v);
		UpdateLevels(v);
		for(size_t i = 0; i < Ops; i++)
			UpdateAmplitude(v, i);
	}

	static void UpdateAmplitude(Voice &v, size_t i)
	{
		auto &op = v.ops[i];
		const auto &p = v.work.ops[i];
		if(op.envelope >= 1000.0 && !p.envShift)
		{
			op.amplitude = 0.0;
			return;
		}
		double level = op.envelope / (1 << p.envShift);
		if(op.inverted)
			level = std::clamp(512.0 - level, 0.0, Silence);
		level = level * UnitDb + op.scaledLevel;
		if(p.flags & OFM8Patch::OpTremolo)
			level += v.tremolo;
		op.amplitude = level >= 95.8 || (v.mute & (1u << i)) ? 0.0 : Gain(level);
	}

	static void StartAttack(Operator &op)
	{
		op.stage = Stage::Attack;
		if(op.instant)
			op.envelope = 0.0;
	}

	void KeyOn(Voice &v)
	{
		if(!v.active)
			SyncLfo(v);
		v.keyed = v.active = true;
		v.settle = false;
		v.strike = ++m_strikes;
		v.idle = 0;
		if(v.work.flags & OFM8Patch::LfoKeySync)
			v.pitchLfo = v.ampLfo = 0.0;
		for(size_t i = 0; i < Ops; i++)
		{
			auto &op = v.ops[i];
			op.phase = 0.0;
			op.noise = static_cast<uint32>(0x1F3A5 + i * 0x2B7);
			op.wait = static_cast<uint32>(std::lround(v.work.ops[i].delay / 10000.0 * v.rate));
			if(op.wait)
				continue;  // Прежний звук оператора пока затухает
			op.inverted = v.work.ops[i].envShape && (v.work.ops[i].envShape & 4);
			StartAttack(op);
			UpdateAmplitude(v, i);
		}
	}

	static void EndWait(Voice &v, size_t i)
	{
		auto &op = v.ops[i];
		op.wait = 0;
		op.phase = 0.0;
		op.inverted = v.work.ops[i].envShape && (v.work.ops[i].envShape & 4);
		StartAttack(op);
		UpdateAmplitude(v, i);
	}

	static void KeyOff(Voice &v)
	{
		if(!v.keyed)
			return;
		v.keyed = false;
		for(auto &op : v.ops)
		{
			if(op.inverted)
			{
				op.envelope = std::clamp(512.0 - op.envelope, 0.0, Silence);
				op.inverted = false;
			}
			op.stage = Stage::Release;
			op.wait = 0;
		}
	}

	// Форма SSG-EG: что делать, когда огибающая дошла до половины. Проверяется каждый отсчёт.
	static bool ClockShape(Operator &op, const OFM8Patch::Operator &p)
	{
		if(op.envelope < 512.0)
			return false;
		const uint8 mode = p.envShape & 7;
		if(mode & 1)
		{
			op.inverted = ((mode >> 2) ^ (mode >> 1)) & 1;
			if(op.stage != Stage::Attack)
				op.envelope = op.inverted ? 512.0 : Silence;
		} else
		{
			op.inverted ^= ((mode >> 1) & 1) != 0;
			if(op.stage == Stage::Decay || op.stage == Stage::Sustain)
				StartAttack(op);
			if(!(mode & 2))
				op.phase = 0.0;
		}
		if(op.stage >= Stage::Release)
			op.envelope = Silence;
		return true;
	}

	// Шаг огибающей — по ymfm, приращения усреднены.
	static void ClockEnvelope(Operator &op, const OFM8Patch::Operator &p)
	{
		const bool ssg = p.envShape != 0;
		if(op.stage == Stage::Attack)
		{
			if(op.envelope > 0.0)
			{
				// Целочисленная формула чипа (~x·inc) >> 4 в среднем.
				const double k = op.speed[0] / 16.0;
				op.envelope = std::max(0.0, (op.envelope + 8.5) * std::exp(-k) - 8.5);
				return;
			}
			op.stage = Stage::Decay;
		}
		if(op.stage == Stage::Decay && op.envelope >= p.sustain * 8.0)
			op.stage = Stage::Sustain;
		const double speed = op.speed[static_cast<size_t>(op.stage)];
		if(ssg)
		{
			if(op.envelope < 512.0)
				op.envelope += 4.0 * speed;
		} else
		{
			op.envelope += speed;
		}
		op.envelope = std::min(op.envelope, Silence);
		if(op.stage == Stage::Release && p.reverb && op.envelope >= 192.0)
			op.stage = Stage::Reverb;
	}

	// Сколько шагов подряд огибающая идёт по одной формуле. Шаг, на котором меняется
	// стадия или вступает форма SSG-EG, остаётся за ClockEnvelope и ClockShape.
	static uint64 StraightSteps(const Operator &op, const OFM8Patch::Operator &p)
	{
		constexpr double Endless = 1e15;
		const double speed = op.speed[static_cast<size_t>(op.stage)];
		double steps = Endless;
		if(op.stage == Stage::Attack)
		{
			const double end = (p.envShape && op.envelope >= 512.0) ? 512.0 : 0.0;
			if(op.envelope <= end)
				return 0;
			if(speed > 0.0)
				steps = std::log((op.envelope + 8.5) / (end + 8.5)) * 16.0 / speed;
		} else
		{
			double limit = p.envShape ? 512.0 : Endless;
			if(op.stage == Stage::Decay)
				limit = std::min(limit, p.sustain * 8.0);
			else if(op.stage == Stage::Release && p.reverb)
				limit = std::min(limit, 192.0);
			if(op.envelope >= limit)
				return 0;
			if(speed > 0.0 && limit < Endless)
				steps = (limit - op.envelope) / (p.envShape ? 4.0 * speed : speed);
		}
		return static_cast<uint64>(std::max(0.0, std::ceil(std::min(steps, Endless)) - 1.0));
	}

	static void MakeSteps(Operator &op, const OFM8Patch::Operator &p, uint64 steps)
	{
		const double way = op.speed[static_cast<size_t>(op.stage)] * steps;
		if(op.stage == Stage::Attack)
			op.envelope = std::max(0.0, (op.envelope + 8.5) * std::exp(-way / 16.0) - 8.5);
		else
			op.envelope = std::min(op.envelope + (p.envShape ? 4.0 * way : way), Silence);
	}

	// Голос на samples своих отсчётов вперёд, минуя звук: огибающие и фазы считаются сразу.
	void Skip(Voice &v, uint64 samples)
	{
		// Огибающие и LFO шагают на отсчётах first, first + spacing, …
		const uint64 first = v.divider, spacing = v.envelopeDivider;
		const uint64 steps = samples > first ? (samples - first - 1) / spacing + 1 : 0;
		v.divider = static_cast<uint32>(samples > first ? (spacing - (samples - first) % spacing) % spacing : first - samples);

		// LFO, привязанный к ноте, начал с неё; общий уже стоит на месте (SyncLfo).
		const bool sync = (v.work.flags & OFM8Patch::LfoKeySync) != 0;
		const double seconds = static_cast<double>(steps * spacing) / v.rate;
		double vibrato = 1.0;  // Средний множитель высоты за это время
		v.vibrato = 1.0;
		UpdateSteps(v);
		if(v.work.pitchLfoDepth)
		{
			const double way = PitchLfoHz(v) * seconds, from = sync ? v.pitchLfo : v.pitchLfo - way;
			const auto factor = [&](double phase) { return std::exp2(Lfo(v.work.pitchLfoWave, phase, false) * v.work.pitchLfoDepth / 12000.0); };
			constexpr uint32 Points = 256;
			vibrato = 0.0;
			for(uint32 i = 0; i < Points; i++)
				vibrato += factor(from + way * (i + 0.5) / Points) / Points;
			v.pitchLfo = from + way;
			v.vibrato = factor(v.pitchLfo);
		}
		if(v.work.ampLfoDepth)
		{
			if(sync)
				v.ampLfo += AmpLfoHz(v) * seconds;
			v.tremolo = Lfo(v.work.ampLfoWave, v.ampLfo, true) * v.work.ampLfoDepth / 100.0;
		}

		for(size_t i = 0; i < Ops; i++)
		{
			if(!(v.used & (1u << i)))
				continue;
			auto &op = v.ops[i];
			const auto &p = v.work.ops[i];
			uint64 start = 0;  // С какого отсчёта идёт фаза: повтор SSG-EG начинает её с нуля
			uint64 step = 0;
			if(op.wait > samples)
			{
				op.wait -= static_cast<uint32>(samples);
			} else if(op.wait)
			{
				start = op.wait;
				step = start > first ? (start - first - 1) / spacing + 1 : 0;
				EndWait(v, i);
			}
			// Форма проверяется каждый отсчёт, но между шагами огибающей меняет её один раз.
			const auto clockShape = [&](uint64 from, uint64 to)
			{
				for(; from < to && ClockShape(op, p); from++)
				{
					if(!(p.envShape & 3))
						start = from;
				}
			};
			if(p.envShape)
				clockShape(start, std::max(start, std::min(first, samples)));
			// Повторы SSG-EG не кончаются: пройдя их много, остальные целые круги пропускаем.
			constexpr uint32 ManyRounds = 64;
			uint32 rounds = 0;
			uint64 firstRound = 0;
			while(step < steps)
			{
				const uint64 at = first + step * spacing;
				if(const uint64 straight = std::min(StraightSteps(op, p), steps - step); straight > 1)
				{
					MakeSteps(op, p, straight);
					step += straight;
					if(p.envShape && op.envelope >= 512.0)
					{
						// Атака выше середины: форма срабатывает на каждом отсчёте.
						const uint64 to = std::min(at + straight * spacing, samples);
						if((p.envShape & 3) != 2 || ((to - at) & 1))
							ClockShape(op, p);
						if(!(p.envShape & 3))
							start = to - 1;
					}
					continue;
				}
				ClockEnvelope(op, p);
				if(p.envShape)
				{
					const bool attack = op.stage == Stage::Attack;
					clockShape(at, std::min(at + spacing, samples));
					if((p.envShape & 1) && op.envelope >= 512.0 && op.stage != Stage::Attack && (op.stage != Stage::Decay || op.envelope < p.sustain * 8.0))
						break;  // Доиграла и держит последний уровень
					if(!attack && op.stage == Stage::Attack)
					{
						if(!rounds++)
						{
							firstRound = step;
						} else if(rounds == ManyRounds + 1)
						{
							const uint64 length = step - firstRound, omit = (steps - step - 1) / length * length;
							step += omit;
							if(start)
								start += omit * spacing;
						}
					}
				}
				step++;
			}
			op.phase += op.step * ((p.flags & OFM8Patch::OpVibrato) ? vibrato : 1.0) * static_cast<double>(samples - start);
			op.phase -= std::floor(op.phase);
		}
		UpdateSteps(v);
		for(size_t i = 0; i < Ops; i++)
			UpdateAmplitude(v, i);
	}

	// Постоянная составляющая голоса, который звучит не с начала ноты: среднее по
	// ближайшим периодам. Иначе фильтр вычитал бы её 30 мс, и старт был бы с толчком.
	// Сам голос с места не двигается, берёт только память обратной связи.
	void Settle(Voice &v)
	{
		auto probe = std::make_unique<Voice>(v);
		const double periods = 4.0 * v.rate / std::max(v.milliHertz / 1000.0, 1.0);
		const auto count = static_cast<uint32>(std::clamp(periods, v.rate / 200.0, v.rate / 25.0));
		std::array<double, 2> sum{};
		double weights = 0.0;
		for(uint32 i = 0; i < count; i++)
		{
			std::array<double, 2> raw;
			Clock(*probe, raw[0], raw[1]);
			if(!i)
				v.last = raw;
			const double weight = (i + 1.0) * (count - i);  // Края глуше: периодов не целое число
			weights += weight;
			for(size_t ch = 0; ch < 2; ch++)
				sum[ch] += raw[ch] * weight;
		}
		for(size_t ch = 0; ch < 2; ch++)
			v.dc[ch] = sum[ch] / weights * OperatorPeak;
		for(size_t i = 0; i < Ops; i++)
			v.ops[i].history = probe->ops[i].history;
	}

	void Clock(Voice &v, double &left, double &right)
	{
		if(v.divider == 0)
		{
			v.divider = v.envelopeDivider;
			const double step = static_cast<double>(v.envelopeDivider) / v.rate;
			if(v.work.pitchLfoDepth)
			{
				v.pitchLfo += PitchLfoHz(v) * step;
				v.vibrato = std::exp2(Lfo(v.work.pitchLfoWave, v.pitchLfo, false) * v.work.pitchLfoDepth / 12000.0);
				UpdateSteps(v);
			} else if(v.vibrato != 1.0)
			{
				v.vibrato = 1.0;
				UpdateSteps(v);
			}
			if(v.work.ampLfoDepth)
			{
				v.ampLfo += AmpLfoHz(v) * step;
				v.tremolo = Lfo(v.work.ampLfoWave, v.ampLfo, true) * v.work.ampLfoDepth / 100.0;
			} else
			{
				v.tremolo = 0.0;
			}
			bool audible = false;
			for(size_t i = 0; i < Ops; i++)
			{
				if(!(v.used & (1u << i)))
					continue;
				ClockEnvelope(v.ops[i], v.work.ops[i]);
				UpdateAmplitude(v, i);
				// Затихший оператор с EG shift звучит и дальше, как у YM2414.
				audible |= v.work.ops[i].output && (v.ops[i].envelope < 1000.0 || v.work.ops[i].envShift);
			}
			// Голос засыпает, только когда клавиша отпущена и выходы молчат
			// дольше, чем тянется хвост фильтров.
			v.idle = (audible || v.keyed) ? 0 : v.idle + 1;
		}
		v.divider--;

		const auto &waves = Waves();
		std::array<double, Ops> previous, now;
		for(size_t i = 0; i < Ops; i++)
			previous[i] = now[i] = v.ops[i].history[0];
		left = right = 0.0;
		for(size_t i = 0; i < Ops; i++)
		{
			if(!(v.used & (1u << i)))
				continue;
			auto &op = v.ops[i];
			const auto &p = v.work.ops[i];
			if(op.wait && !--op.wait)
				EndWait(v, i);
			if(p.envShape && ClockShape(op, p))
				UpdateAmplitude(v, i);
			const double before = op.phase;
			op.phase += op.step;
			op.phase -= std::floor(op.phase);
			double value = 0.0;
			if(p.wave == OFM8Patch::WaveNoise)
			{
				// Тридцать два случайных уровня за период: высота шума слышна.
				if(std::floor(before * 32.0) != std::floor(op.phase * 32.0) || op.step >= 1.0 / 32.0)
				{
					op.noise ^= op.noise << 13;
					op.noise ^= op.noise >> 17;
					op.noise ^= op.noise << 5;
					op.noiseValue = static_cast<double>(static_cast<int32>(op.noise)) / 2147483648.0;
				}
				value = op.noiseValue * op.amplitude;
			} else if(op.amplitude > 0.0)
			{
				double modulation = 0.0;
				for(size_t src = 0; src < Ops; src++)
				{
					const double amount = v.input[i][src];
					if(amount == 0.0)
						continue;
					if(src == i)
						modulation += amount * 0.5 * (op.history[0] + op.history[1]);
					else
						modulation += amount * (src < i ? now[src] : previous[src]);
				}
				// Фаза и сдвиг округляются порознь, как у чипов: на этом держится характер сильной обратной связи.
				const auto index = static_cast<size_t>(static_cast<int64>(op.phase * TableSize) + static_cast<int64>(std::floor(modulation * TableSize))) & (TableSize - 1);
				value = waves[p.wave][index] * op.amplitude;
			}
			now[i] = value;
			op.history[1] = op.history[0];
			op.history[0] = value;
			left += value * op.left;
			right += value * op.right;
		}
		if(v.work.flags & OFM8Patch::ClipVoice)
		{
			left = std::clamp(left, -1.0, 1.0);
			right = std::clamp(right, -1.0, 1.0);
		}
		left *= v.gain;
		right *= v.gain;
	}

public:
	OFM8(uint32 sampleRate, uint64 songFrames)
		: m_songFrames{songFrames}, m_rate{sampleRate}
	{ }

	void SetSampleRate(uint32 sampleRate)
	{
		m_rate = sampleRate;
		Reset();
	}

	void Reset()
	{
		for(auto &voice : m_voices)
			voice.reset();
		m_kept.fill({});
		m_songFrames = 0;
		m_lfoSpeed = m_opmLfo = -1;
	}

	// Значение формы волны в точке периода 0…1 — для рисунка в редакторе.
	static double WaveValue(uint8 wave, double phase)
	{
		if(wave == OFM8Patch::WaveNoise)
			return 2.0 * LfoHash(static_cast<uint64>(phase * 32.0) + 5) - 1.0;
		return Waves()[wave < OFM8Patch::NumWaves ? wave : 0][static_cast<size_t>(phase * TableSize) & (TableSize - 1)];
	}

	bool HasChannel(CHANNELINDEX c) const { return Find(c) != nullptr; }

	// Громкость операторов прямо сейчас для рисунка в редакторе: 255 — полная, шаг
	// вниз 0,375 дБ, 0 — тишина. Из нескольких голосов остаётся самый громкий.
	using Activity = std::array<uint8, OFM8Patch::Operators>;
	void GetActivity(CHANNELINDEX c, Activity &activity) const
	{
		const auto *voice = Find(c);
		if(!voice || !voice->active)
			return;
		for(size_t i = 0; i < Ops; i++)
		{
			if(!(voice->used & (1u << i)))
				continue;
			const auto &p = voice->work.ops[i];
			double amplitude = voice->ops[i].amplitude;
			if(p.output && !(p.flags & OFM8Patch::OpVolume))
				amplitude *= Gain(VolumeDb(voice->work.volumeLaw, voice->volume, p.level));
			if(amplitude > 0.00002)
				activity[i] = std::max(activity[i], static_cast<uint8>(std::clamp(255.5 + 20.0 * std::log10(amplitude) / 0.375, 0.0, 255.0)));
		}
	}

	// Где сейчас огибающие операторов — для редактора.
	void GetOperatorStates(CHANNELINDEX c, FMOperatorStates &states) const
	{
		const auto *voice = Find(c);
		if(!voice || !voice->active)
			return;
		for(size_t i = 0; i < Ops; i++)
		{
			if(!(voice->used & (1u << i)))
				continue;
			const auto &op = voice->ops[i];
			FMOperatorState state;
			state.strike = voice->strike;
			state.envelope = static_cast<uint16>(std::clamp(op.envelope, 0.0, Silence));
			switch(op.stage)
			{
			case Stage::Attack: state.stage = FMOperatorState::Attack; break;
			case Stage::Decay: state.stage = FMOperatorState::Decay; break;
			case Stage::Sustain: state.stage = FMOperatorState::Sustain; break;
			default: state.stage = state.envelope < FMOperatorState::Silence ? FMOperatorState::Release : FMOperatorState::Idle; break;
			}
			states[i].Merge(state);
		}
	}

	void Patch(CHANNELINDEX c, std::shared_ptr<const OFM8Patch> patch, uint8 mute)
	{
		if(c >= MAX_CHANNELS)
			return;
		auto &voice = m_voices[c];
		const bool fresh = !voice;
		if(fresh)
		{
			voice = std::make_unique<Voice>();
			voice->channel = c;
			voice->levels = m_kept[c].levels;
			voice->patch = std::move(m_kept[c].patch);
		}
		// Правки эффектами живут до смены инструмента, как у остальных чипов.
		if(!voice->patch || (voice->patch != patch && !(*voice->patch == *patch)))
			voice->levels.fill(-1);
		voice->patch = std::move(patch);
		voice->work = *voice->patch;
		voice->macroGain = 1.0;
		for(size_t i = 0; i < Ops; i++)
			if(voice->levels[i] >= 0)
				voice->work.ops[i].level = static_cast<uint8>(voice->levels[i]);
		voice->rate = Rates[voice->work.clock];
		voice->envelopeDivider = EnvelopeDividers[voice->work.clock];
		voice->mute = mute;
		voice->modVolume = 63;
		voice->factor.fill(0.0);
		voice->opMilliHertz.fill(0);
		voice->ownNote = 0;
		voice->changed = false;
		if(fresh)
			SyncLfo(*voice);
		Refresh(*voice);
	}

	bool MoveChannel(CHANNELINDEX from, CHANNELINDEX to)
	{
		if(!Find(from) || to >= MAX_CHANNELS)
			return false;
		if(from != to)
		{
			m_voices[to] = std::move(m_voices[from]);
			m_voices[to]->channel = to;
		}
		return true;
	}

	bool NoteOff(CHANNELINDEX c)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		KeyOff(*voice);
		return true;
	}

	bool NoteCut(CHANNELINDEX c, bool unassign)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		if(unassign)
		{
			m_kept[c] = {voice->patch, voice->levels};
			m_voices[c].reset();
			return true;
		}
		KeyOff(*voice);
		voice->volume = 0;
		UpdateMix(*voice);
		UpdateLevels(*voice);
		return true;
	}

	bool Frequency(CHANNELINDEX c, uint32 milliHertz, bool keyOff, bool restart)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		const bool note = milliHertz && voice->milliHertz != milliHertz;
		if(note || voice->ownNote)
		{
			// Чего у оператора на этом тике нет, то он берёт у канала (esfm.cpp).
			for(size_t i = 0; i < Ops; i++)
				if(!(voice->ownNote & (1u << i)))
					voice->opMilliHertz[i] = 0;
			voice->ownNote = 0;
			if(note)
				voice->milliHertz = milliHertz;
			UpdateRates(*voice);
			UpdateSteps(*voice);
			UpdateLevels(*voice);
		}
		if(voice->changed)
		{
			voice->changed = false;
			Refresh(*voice);
		}
		if(keyOff || !milliHertz)
		{
			KeyOff(*voice);
			return true;
		}
		if(restart)
			KeyOff(*voice);
		if(!voice->keyed)
			KeyOn(*voice);
		return true;
	}

	// Макросы операторов: действуют со следующего вызова Frequency на этом же тике.
	void ApplyMacro(CHANNELINDEX c, uint8 target, int32 value)
	{
		auto *voice = Find(c);
		if(!voice)
			return;
		if(target == FMMacro::Volume)
		{
			voice->macroGain = value <= 0 ? 0.0 : Gain((std::min(value, int32(127)) - 127) * 0.75);
			UpdateMix(*voice);
			return;
		}
		if(target < FMMacro::OperatorBase)
			return;
		const size_t i = (target - FMMacro::OperatorBase) / FMMacro::OperatorStep;
		auto &op = voice->work.ops[i];
		const auto byte = static_cast<uint8>(std::clamp(value, int32(0), int32(255)));
		const auto flag = [&](uint8 bit) { op.flags = static_cast<uint8>(value ? (op.flags | bit) : (op.flags & ~bit)); };
		switch(target % FMMacro::OperatorStep)
		{
		case OFM8Patch::MacroTremolo: flag(OFM8Patch::OpTremolo); break;
		case OFM8Patch::MacroVibrato: flag(OFM8Patch::OpVibrato); break;
		case OFM8Patch::MacroAttack: op.attack = byte; break;
		case OFM8Patch::MacroDecay: op.decay = byte; break;
		case OFM8Patch::MacroSustain: op.sustain = std::min(byte, OFM8Patch::MaxLevel); break;
		case OFM8Patch::MacroSustainRate: op.sustainRate = byte; break;
		case OFM8Patch::MacroRelease: op.release = byte; break;
		case OFM8Patch::MacroLevel:
			op.level = std::min(byte, OFM8Patch::MaxLevel);
			if(op.volumeLevel != OFM8Patch::VolumeStep)
				op.volumeLevel = op.level;
			break;
		case OFM8Patch::MacroFactor: voice->factor[i] = std::clamp(value, int32(1), int32(64 * OFM8Patch::FactorUnity)) / static_cast<double>(OFM8Patch::FactorUnity); break;
		case OFM8Patch::MacroDelay: op.delay = static_cast<uint16>(std::clamp(value, int32(0), int32(65535))); break;
		case OFM8Patch::MacroPan: op.pan = static_cast<int8>(std::clamp(value, int32(-64), int32(64))); break;
		case OFM8Patch::MacroFixedHz: op.fixedHz = static_cast<uint32>(std::clamp(value, int32(0), int32(2000000))); break;
		case OFM8Patch::MacroInput: op.input[i ? i - 1 : 0] = std::min(byte, OFM8Patch::MaxLevel); break;
		case OFM8Patch::MacroOutput: op.output = std::min(byte, OFM8Patch::MaxLevel); break;
		case OFM8Patch::MacroLevelScale: op.levelScale = byte & 3; break;
		case OFM8Patch::MacroWave: op.wave = std::min<uint8>(byte, OFM8Patch::NumWaves - 1); break;
		default: return;
		}
		voice->changed = true;
	}

	void OperatorFrequency(CHANNELINDEX c, uint8 op, double hz)
	{
		auto *voice = Find(c);
		if(!voice || op >= Ops)
			return;
		voice->opMilliHertz[op] = static_cast<uint32>(std::clamp(std::lround(hz * 1000.0), 1l, 0x7FFFFFFFl));
		voice->ownNote |= static_cast<uint8>(1u << op);
	}

	// После перемотки: нота канала звучит уже frames выходных отсчётов. Голос встаёт
	// на своё место сразу, без расчёта звука.
	bool SkipAhead(CHANNELINDEX c, uint64 frames)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		if(voice->keyed && m_rate)
		{
			const uint64 total = voice->phase + frames * voice->rate;
			voice->phase = total % m_rate;
			Skip(*voice, total / m_rate);
			voice->settle = true;
		}
		return true;
	}

	bool Volume(CHANNELINDEX c, uint8 volume, bool applyToModulator)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		volume = std::min<uint8>(volume, 63);
		auto &target = applyToModulator ? voice->modVolume : voice->volume;
		if(target == volume)
			return true;
		target = volume;
		UpdateMix(*voice);
		UpdateLevels(*voice);
		return true;
	}

	bool Fade(CHANNELINDEX c, float gain)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		if(voice->fade != gain)
		{
			voice->fade = gain;
			UpdateMix(*voice);
		}
		return true;
	}

	bool Pan(CHANNELINDEX c, int32 pan)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		if(voice->pan != pan)
		{
			voice->pan = pan;
			UpdateMix(*voice);
		}
		return true;
	}

	bool OperatorLevel(CHANNELINDEX c, uint8 op, uint8 level)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		if(op < Ops)
		{
			voice->levels[op] = std::min(level, OFM8Patch::MaxLevel);
			voice->work.ops[op].level = static_cast<uint8>(voice->levels[op]);
			Refresh(*voice);
		}
		return true;
	}

	// Команды LFO песни — в тех же единицах, что у чипа, с которого переведён голос.
	bool LfoDepth(CHANNELINDEX c, uint8 depth)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		static constexpr uint16 Cents[2][8] = {{0, 34, 67, 100, 140, 200, 400, 800}, {0, 47, 110, 230, 490, 980, 3940, 7880}};
		static constexpr uint16 Decibels[2][4] = {{0, 140, 590, 1180}, {0, 2390, 4780, 9560}};
		const size_t units = (voice->work.flags & OFM8Patch::LfoOPMUnits) ? 1 : 0;
		if(!(depth & FMLfoKeepAMS))
			voice->work.ampLfoDepth = Decibels[units][(depth >> 4) & 3];
		if(!(depth & FMLfoKeepFMS))
			voice->work.pitchLfoDepth = Cents[units][depth & 7];
		return true;
	}

	// Граф таймлайна: глубины и скорость LFO одного голоса, в единицах инструмента.
	bool InstrumentLfo(CHANNELINDEX c, uint8 what, uint16 value)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		if(what == 0)
			voice->work.pitchLfoDepth = std::min<uint16>(value, 12000);
		else if(what == 1)
			voice->work.ampLfoDepth = std::min<uint16>(value, 9600);
		else
			voice->work.pitchLfoRate = voice->work.ampLfoRate = value;
		return true;
	}

	void LfoSpeed(uint8 speed)
	{
		m_lfoSpeed = speed;
		for(auto &voice : m_voices)
			if(voice && (speed & 0x20) && !(voice->work.flags & OFM8Patch::LfoOPMUnits))
				voice->pitchLfo = voice->ampLfo = 0.0;
	}
	void OpmLfo(uint8 rate) { m_opmLfo = rate; }

	void SongClock(uint64 frames)
	{
		m_songFrames = frames;
		for(auto &voice : m_voices)
			if(voice)
				SyncLfo(*voice);
	}

	void Mix(int32 *target, size_t count, uint32 volumeFactorQ16, const ModChannel *channels, uint16 chipVolume, ChannelScopes *scopes = nullptr, const ChipRoute *route = nullptr)
	{
		const double gain = static_cast<double>(MixerReference) * volumeFactorQ16 / 65536.0 * chipVolume / ChipVolumeUnity;
		static const double dcCoef = 1.0 - std::exp(-6.283185307179586 * DCCutoff / Rates[0]);
		for(auto &pointer : m_voices)
		{
			if(!pointer || !pointer->active)
				continue;
			Voice &v = *pointer;
			const bool muted = channels[v.channel].dwFlags[CHN_MUTE | CHN_SYNCMUTE];
			int32 *dest = route ? route->For(v.channel) : target;
			if(v.settle)
			{
				v.settle = false;
				if(!muted)
					Settle(v);
			}
			for(size_t i = 0; i < count; i++)
			{
				v.phase += v.rate;
				while(v.phase >= m_rate)
				{
					v.phase -= m_rate;
					std::array<double, 2> raw;
					Clock(v, raw[0], raw[1]);
					const double position = std::clamp(1.0 - static_cast<double>(v.phase) / v.rate, 0.0, 0.999999);
					for(size_t ch = 0; ch < 2; ch++)
					{
						const double value = v.work.clock == OFM8Patch::ClockOPL3 ? raw[ch] + OPLTreble * (raw[ch] - v.last[ch]) : raw[ch];
						v.last[ch] = raw[ch];
						const double signal = muted ? 0.0 : value * OperatorPeak;
						v.dc[ch] += dcCoef * (signal - v.dc[ch]);
						const double next = signal - v.dc[ch];
						v.lanes[ch].Add(next - v.current[ch], position);
						v.current[ch] = next;
					}
				}
				for(size_t ch = 0; ch < 2; ch++)
					dest[2 * i + ch] += static_cast<int32>(v.lanes[ch].Pop() * gain);
				if(scopes != nullptr)
					scopes->Add(v.channel, i, static_cast<float>(v.current[0] * gain / 134217728.0), static_cast<float>(v.current[1] * gain / 134217728.0));
			}
			if(v.idle > v.rate / v.envelopeDivider / 4)
			{
				v.active = false;
				v.dc.fill(0.0);
				v.current.fill(0.0);
				for(auto &lane : v.lanes)
					lane.Reset();
			}
		}
		m_songFrames += count;
	}
};

OPENMPT_NAMESPACE_END
