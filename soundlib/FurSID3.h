/*
 * FurSID3.h
 * ---------
 * Purpose: SID3 voice of Furnace, used to render notes of imported songs
 * Notes  : Follows the SID3 core and platform/sid3.cpp from Furnace (GPL-2.0-or-later).
 *          Used here under the GPL-3.0, as the rest of OpenFMT.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "Snd_defs.h"

#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <tuple>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace FurSID3
{

constexpr double Clock = 1000000.0, OutputRate = 44100.0;
constexpr size_t Filters = 4;

struct Filter
{
	uint16 cutoff = 0;
	uint8 resonance = 0, volume = 0, distortion = 0, mode = 0, matrix = 0;
	bool enabled = false, init = false, absolute = false;
	// Срез и резонанс, идущие за нотой
	struct Binding { bool on = false, down = false, onNote = false; uint8 strength = 0, center = 0; } cutoffNote, resonanceNote;
};

// Раздел S3 инструмента Furnace.
struct Patch
{
	uint8 wave = 2, special = 0, mix = 0;
	uint8 a = 0, d = 64, s = 0, sr = 0, r = 0;
	uint16 duty = 32768;
	uint8 feedback = 0, ringSource = 0, syncSource = 0, phaseSource = 0;
	uint8 inversion = 0;  // Бит 0 — правая сторона, бит 1 — левая
	uint32 taps = (1u << 29) | (1u << 5) | (1u << 3) | 1u;
	bool dutyAbsolute = false, ring = false, sync = false, phase = false, oneBit = false, separateNoise = false, table = false;
	std::array<Filter, Filters> filters{};
	std::vector<FMMacro> macros;  // Канала — под номером Furnace, оператора — ForOperator
};

// Что поверх инструмента поставили эффекты; -1 — ничего.
struct State
{
	enum Field : size_t
	{
		Wave, Special, Mix, Attack, Decay, Sustain, SustainRate, Release, Duty, Feedback, OneBit, Table,
		Modulation, RingSource, SyncSource, PhaseSource, Taps, Inversion,
		Level,  // Громкость канала: она стоит до искажения и обратной связи
		DutySlide,
		Cutoff, Resonance = Cutoff + Filters, Volume = Resonance + Filters, Distortion = Volume + Filters, Enabled = Distortion + Filters, Shape = Enabled + Filters,
		Connection = Shape + Filters, Matrix = Connection + Filters, Slide = Matrix + Filters,
		Count = Slide + Filters
	};
	std::array<int, Count> values;
	// Каналы, которыми модулируют этот: номер в чипе, инструмент, интервал, настройки
	std::vector<std::tuple<int, int, int, std::array<int, Count>>> partners;
	State()
	{
		values.fill(-1);
		values[DutySlide] = 0;
		for(size_t i = 0; i < Filters; i++)
			values[Slide + i] = 0;
	}
	// Новый инструмент снимает поставленное эффектами. Фильтр, которого он не
	// задаёт, остаётся таким, каким был у прошлого.
	void Change(const Patch *before, const Patch &now)
	{
		for(size_t i = 0; i < DutySlide; i++)
			values[i] = -1;
		for(size_t i = 0; i < Filters; i++)
		{
			const bool keep = !now.filters[i].init && before;
			const auto &f = before ? before->filters[i] : now.filters[i];
			const auto hold = [&](size_t field, int value) { int &v = values[field + i]; v = !keep ? -1 : v >= 0 ? v : value; };
			hold(Cutoff, f.cutoff);
			hold(Resonance, f.resonance);
			hold(Volume, f.volume);
			hold(Distortion, f.distortion);
			hold(Enabled, f.enabled);
			hold(Shape, ((f.mode & 1) ? 1 : 0) | ((f.mode & 4) ? 2 : 0) | ((f.mode & 2) ? 4 : 0));
			hold(Connection, (f.mode >> 4) & 3);
			hold(Matrix, f.matrix);
		}
	}
	int operator[](size_t i) const { return values[i]; }
	int &operator[](size_t i) { return values[i]; }
};

struct Note
{
	Patch patch;
	State state;
	double pitch = 0.0;    // Полутона от ноты 261,6 Гц
	double tuning = 1.0;
	double seconds = 1.0, tickSeconds = 1.0 / 60.0;
	std::function<double(int32)> fixedPitch;  // Своя нота макроса арпеджио
	std::vector<uint8> table;     // Волновая таблица седьмого канала, 256 отсчётов
	std::vector<int16> sample;    // Или сэмпл: частота на ноте pitch и петля
	double sampleRate = 0.0;
	size_t loopStart = 0, loopEnd = 0;
	std::vector<std::pair<uint8, std::shared_ptr<const Note>>> partners;  // Кто модулирует
	bool last = false;            // Седьмой канал: у него нет своих форм волны
};

// Время спада от полного уровня, секунд.
inline double FallSeconds(int rate) { return rate ? rate * rate * 225.0 / Clock : 1.0 / Clock; }
// Амплитуда при положении огибающей 0…1.
inline double Level(double x) { return (std::exp(4.0 * x - 2.0) - 0.1353352832) / 7.2537208156; }

class Voice
{
	static constexpr uint32 Mask = (1u << 30) - 1;
	static constexpr size_t SpecialLength = 16384, SpecialCount = 58;
	enum class Stage { Attack, Decay, Sustain, Release };

	struct FilterState { float hp = 0, bp = 0, lp = 0, input = 0, output = 0, w0 = 0, damping = 1, drive = 0, shape = 1; };

	const Note &m_note;
	Patch m_patch;
	std::array<FilterState, Filters> m_filters;
	uint32 m_phase = 0, m_step = 0, m_noisePhase = 0, m_noiseStep = 0;
	uint32 m_lfsr = 0x3FFFFFFF;
	std::vector<std::pair<uint8, std::unique_ptr<Voice>>> m_partners;
	Voice *m_ring = nullptr, *m_sync = nullptr, *m_phaseMod = nullptr;
	int32 m_signal = 0;
	float m_output = 0.0f;
	bool m_syncBit = false;
	std::vector<FurnaceMacroState> m_macros;
	double m_pitch = 0.0, m_noisePitch = 0.0, m_slide = 0.0, m_noiseSlide = 0.0;
	bool m_first = true;
	int32 m_previous = 0, m_previous2 = 0;
	Stage m_stage = Stage::Attack;
	double m_envelope = 0.0, m_speed = 0.0;  // Положение 0…1
	bool m_silent = false, m_gate = true, m_filtering = false, m_odd = false;
	float m_volume = 1.0f, m_level = 1.0f;
	double m_samplePosition = 0.0, m_sampleStep = 0.0;
	bool m_sampleEnded = false;
	double m_hertz = 0.0;

	static const std::vector<uint16> &Special()
	{
		static const std::vector<uint16> table = []
		{
			constexpr double Pi = 3.14159265358979323846;
			const auto tri = [](double x) { return std::asin(std::sin(x)) / (Pi / 2); };
			const auto saw = [](double x) { return std::atan(std::tan(x / 2)) / (Pi / 2); };
			const auto positive = [](double v) { return std::max(v, 0.0); };
			const auto quarter = [](double x) { return std::fmod(2 * x, 2 * Pi) < Pi ? 1.0 : 0.0; };
			const auto shape = [&](int i, double x) -> double
			{
				const double s = std::sin(x), twice = s >= 0 ? std::sin(2 * x) : 0.0, t = tri(x), tw = s >= 0 ? tri(2 * x) : 0.0, w = saw(x);
				const auto cube = [](double v) { return v * v * v; };
				switch(i)
				{
				case 0: return s;
				case 1: return positive(s);
				case 2: return std::abs(s);
				case 3: return std::abs(s) * quarter(x);
				case 4: return twice;
				case 5: return std::abs(twice);
				case 6: return positive(w);
				case 7: return w < 0 ? w + 1 : w;
				case 8: return cube(w);
				case 9: return cube(positive(w));
				case 10: return cube(w < 0 ? w + 1 : w);
				case 11: return cube(s);
				case 12: return cube(positive(s));
				case 13: return cube(std::abs(s));
				case 14: return cube(std::abs(s) * quarter(x));
				case 15: return cube(twice);
				case 16: return std::abs(cube(twice));
				case 17: return positive(t);
				case 18: return std::abs(t);
				case 19: return std::abs(t) * quarter(x);
				case 20: return tw;
				case 21: return std::abs(tw);
				case 22: return cube(t);
				case 23: return cube(positive(t));
				case 24: return cube(std::abs(t));
				case 25: return cube(std::abs(t) * quarter(x));
				case 26: return cube(tw);
				case 27: return std::abs(cube(tw));
				case 28: return t;
				default: return w;
				}
			};
			std::vector<uint16> out(SpecialLength * SpecialCount);
			for(size_t i = 0; i < SpecialCount; i++)
			{
				const bool clipped = i >= 28;  // Вторая половина — те же формы вдвое громче, со срезом
				for(size_t j = 0; j < SpecialLength; j++)
				{
					const double value = shape(static_cast<int>(clipped ? i - 28 : i), j * 2.0 * Pi / SpecialLength) * (clipped ? 2.0 : 1.0);
					out[i * SpecialLength + j] = static_cast<uint16>(std::clamp(value, -1.0, 1.0) * 32767.0 + 32767.0);
				}
			}
			return out;
		}();
		return table;
	}

	static double AttackSpeed(int rate) { return rate ? 1.0 / (rate * rate * 100.0) : 1.0; }
	static double FallSpeed(int rate) { return rate ? 1.0 / (rate * rate * 225.0) : 1.0; }
	static double SustainSpeed(int rate) { return rate ? 1.0 / ((256 - rate) * (256 - rate) * 100.0) : 0.0; }

	void Gate(bool on)
	{
		if(on)
		{
			if(m_stage != Stage::Attack)
				m_envelope = FurSID3::Level(m_envelope);
			m_stage = Stage::Attack;
			m_speed = AttackSpeed(m_patch.a);
			m_silent = false;
		} else
		{
			if(m_stage == Stage::Attack && !m_silent)
				m_envelope = (std::log(m_envelope * 7.2537208156 + 0.1353352832) + 2.0) / 4.0;
			m_stage = Stage::Release;
			m_speed = FallSpeed(m_patch.r);
		}
	}

	void ClockEnvelope()
	{
		if(m_silent)
			return;
		if(m_stage == Stage::Attack)
		{
			m_envelope += m_speed;
			if(m_envelope >= 1.0)
			{
				m_envelope = 1.0;
				m_stage = Stage::Decay;
				m_speed = FallSpeed(m_patch.d);
			}
			return;
		}
		m_envelope -= m_speed;
		if(m_stage == Stage::Decay && m_envelope <= m_patch.s / 255.0)
		{
			m_stage = Stage::Sustain;
			m_envelope = m_patch.s / 255.0;
			m_speed = SustainSpeed(m_patch.sr);
		}
		if(m_envelope <= m_speed)
		{
			m_envelope = 0.0;
			m_silent = true;
		}
	}

	float Amplitude() const
	{
		if(m_stage == Stage::Attack)
			return static_cast<float>(m_envelope);
		static const std::vector<float> table = []
		{
			std::vector<float> levels(4097);
			for(size_t i = 0; i < levels.size(); i++)
				levels[i] = static_cast<float>(FurSID3::Level(i / 4096.0));
			return levels;
		}();
		return table[static_cast<size_t>(m_envelope * 4096.0)];
	}

	uint32 Noise() const
	{
		if(m_patch.oneBit)
			return (m_lfsr & 1) ? 0xFFFF : 0;
		const uint32 r = m_lfsr;
		return (((r & 1) << 7) | ((r & 4) << 4) | ((r & 0x40) >> 1) | ((r & 0x200) >> 5) | ((r & 0x800) >> 8) | ((r & 0x8000) >> 13) | ((r & 0x40000) >> 17) | ((r & 0x100000) >> 20)) << 8;
	}

	int32 Wave(uint32 phase) const
	{
		const uint8 on = m_patch.wave & 31;
		if(!on)
			return 0;
		std::array<uint32, 5> forms;
		size_t count = 0;
		if(on & 1)
			forms[count++] = ((phase > (1u << 29)) ? (~phase >> 13) : (phase >> 13)) & 0xFFFF;
		if(on & 2)
			forms[count++] = (phase >> 14) & 0xFFFF;
		if(on & 4)
			forms[count++] = (phase >> 14) >= (m_patch.duty == 0xFFFF ? 0x10000u : m_patch.duty) ? 0xFFFF : 0;
		if(on & 8)
			forms[count++] = Noise();
		if(on & 16)
			forms[count++] = Special()[std::min<size_t>(m_patch.special, SpecialCount - 1) * SpecialLength + (phase >> 16)];
		uint32 value = forms[0];
		switch(m_patch.mix)
		{
		case 2: for(size_t i = 1; i < count; i++) value |= forms[i]; break;
		case 3: for(size_t i = 1; i < count; i++) value ^= forms[i]; break;
		case 4:
		{
			int32 sum = 0;
			for(size_t i = 0; i < count; i++)
				sum += static_cast<int32>(forms[i]) - 0x8000;
			return sum;
		}
		default: for(size_t i = 1; i < count; i++) value &= forms[i]; break;  // Смеси 8580 близки к этому
		}
		return static_cast<int32>(value) - 0x8000;
	}

	void UpdateFilters()
	{
		m_filtering = false;
		for(size_t i = 0; i < Filters; i++)
		{
			const auto &p = m_patch.filters[i];
			auto &f = m_filters[i];
			m_filtering |= p.enabled;
			constexpr double Pi = 3.14159265358979323846;
			f.w0 = static_cast<float>(2.0 * Pi * std::min(p.cutoff / 5.0, 20000.0) / (Clock / 2.0));
			f.damping = static_cast<float>(1.0 / (0.707 + 4.0 * p.resonance / 255.0));
			f.drive = p.distortion / 16.0f;
			f.shape = p.distortion ? std::tanh(f.drive) : 1.0f;
			if(!p.enabled)
				f.output = 0.0f;
		}
	}

	float Filtered(float input)
	{
		m_odd = !m_odd;
		if(!m_odd)
		{
			for(size_t i = 0; i < Filters; i++)
			{
				auto &f = m_filters[i];
				f.input = (m_patch.filters[i].mode & 16) ? input : 0.0f;
				for(size_t j = 0; j < Filters; j++)
					if(m_patch.filters[i].matrix & (1 << j))
						f.input += m_filters[j].output;
			}
			for(size_t i = 0; i < Filters; i++)
			{
				const auto &p = m_patch.filters[i];
				auto &f = m_filters[i];
				if(!p.enabled)
					continue;
				const float bp = f.w0 * f.hp, lp = f.w0 * f.bp;
				f.bp += bp;
				f.lp += lp;
				f.hp = f.input - f.lp - f.bp * f.damping;
				float out = ((p.mode & 1) ? f.lp : 0.0f) + ((p.mode & 2) ? f.hp : 0.0f) + ((p.mode & 4) ? f.bp : 0.0f);
				if(p.distortion)
				{
					const float x = out / 39767.0f * f.drive;
					out = (out > 0.0f ? std::tanh(x) : std::exp(x) - 1.0f) / f.shape * 39767.0f;
				}
				f.output = out * p.volume / 255.0f;
			}
		}
		float sum = 0.0f;
		for(size_t i = 0; i < Filters; i++)
			if(m_patch.filters[i].mode & 32)
				sum += m_filters[i].output;
		return sum;
	}

	void FindPartners()
	{
		const auto find = [&](bool on, uint8 source) -> Voice *
		{
			for(auto &[number, voice] : m_partners)
				if(on && number == source)
					return voice.get();
			return nullptr;
		};
		m_ring = find(m_patch.ring, m_patch.ringSource);
		m_sync = find(m_patch.sync, m_patch.syncSource);
		m_phaseMod = find(m_patch.phase, m_patch.phaseSource);
	}

	// Такт макросов, раз в тик песни.
	void Tick()
	{
		for(auto &partner : m_partners)
			partner.second->Tick();
		bool filters = m_first;
		if(m_note.state[State::DutySlide])
			m_patch.duty = static_cast<uint16>(std::clamp<int>(m_patch.duty - m_note.state[State::DutySlide], 0, 65535));
		for(size_t i = 0; i < Filters; i++)
		{
			if(const int step = m_note.state[State::Slide + i])
			{
				m_patch.filters[i].cutoff = static_cast<uint16>(std::clamp<int>(m_patch.filters[i].cutoff + step, 0, 65535));
				filters = true;
			}
		}
		bool frequency = m_first;
		for(size_t m = 0; m < m_macros.size(); m++)
		{
			const auto &macro = m_patch.macros[m];
			int32 value = 0;
			if(!m_macros[m].Tick(macro, false, value))
				continue;
			const auto byte = static_cast<uint8>(value);
			const auto note = [&](int32 v) { return ((v < 0) != ((v & 0x40000000) != 0)) ? m_note.fixedPitch(v ^ 0x40000000) : m_note.pitch + v; };
			if(macro.target < FMMacro::OperatorBase)
			{
				switch(macro.target)
				{
				case 0: m_volume = std::clamp<int>(value, 0, 255) / 255.0f; break;
				case 1: m_pitch = note(value); frequency = true; break;
				case 2: m_patch.duty = static_cast<uint16>(m_patch.dutyAbsolute ? value : m_patch.duty - value); break;
				case 3: m_patch.wave = byte; break;
				case 4: m_slide = macro.relative ? m_slide + value : value; frequency = true; break;
				case 5: m_patch.ring = (value & 4) != 0; m_patch.sync = (value & 2) != 0; m_patch.phase = (value & 1) != 0; FindPartners(); break;
				case 6: m_patch.a = byte; if(m_stage == Stage::Attack) m_speed = AttackSpeed(byte); break;
				case 7: m_patch.d = byte; if(m_stage == Stage::Decay) m_speed = FallSpeed(byte); break;
				case 8: m_patch.special = byte; break;
				case 9: m_patch.phaseSource = byte; FindPartners(); break;
				case 10: m_patch.ringSource = byte; FindPartners(); break;
					case 11: m_patch.syncSource = byte; FindPartners(); break;
				case 14:
					if(value & 1)
					{
						m_phase = 0;
						m_samplePosition = 0.0;
						m_sampleEnded = false;
					}
					break;
				case 15: m_patch.s = byte; if(m_stage == Stage::Sustain) m_envelope = byte / 255.0; break;
				case 16: m_patch.sr = byte; if(m_stage == Stage::Sustain) m_speed = SustainSpeed(byte); break;
				case 17: m_patch.r = byte; if(m_stage == Stage::Release) m_speed = FallSpeed(byte); break;
				case 18: m_patch.taps = value & 0x3FFFFFFF; frequency = true; break;
				case 19: m_patch.mix = byte; break;
				}
				continue;
			}
			const size_t op = (macro.target - FMMacro::OperatorBase) / FMMacro::OperatorStep;
			const uint8 code = macro.target % FMMacro::OperatorStep;
			auto &filter = m_patch.filters[op & 3];
			const auto bit = [&](uint8 mask) { filter.mode = static_cast<uint8>((value & 1) ? (filter.mode | mask) : (filter.mode & ~mask)); };
			if(code == 0)
			{
				if(op == 0 && ((value & 1) != 0) != m_gate)
					Gate(m_gate = (value & 1) != 0);
				else if(op == 1 && (value & 1))
					m_noisePhase = 0, m_lfsr = 0x3FFFFFFF;
				else if(op == 2 && (value & 1))
					m_envelope = 0.0, m_stage = Stage::Attack, m_speed = AttackSpeed(m_patch.a), m_silent = false;
				else if(op == 3)
					m_noisePitch = note(value), frequency = true;
				continue;
			}
			if(code == 1)
			{
				if(op == 0)
					m_noiseSlide = macro.relative ? m_noiseSlide + value : value, frequency = true;
				else if(op == 1)
					m_patch.oneBit = (value & 1) != 0;
				else if(op == 3)
					m_patch.feedback = byte;
				continue;
			}
			filters = true;
			switch(code)
			{
			case 2: filter.enabled = (value & 1) != 0; break;
			case 7: filter.distortion = byte; break;
			case 9: filter.volume = byte; break;
			case 10: filter.cutoff = static_cast<uint16>(filter.absolute ? value : filter.cutoff + value); break;
			case 12: filter.resonance = byte; break;
			case 13: bit(16); break;
			case 14: bit(32); break;
			case 15: filter.matrix = value & 15; break;
			case 19: filter.mode = static_cast<uint8>((filter.mode & ~7) | ((value & 1) ? 1 : 0) | ((value & 2) ? 4 : 0) | ((value & 4) ? 2 : 0)); break;
			}
		}
		if(frequency)
		{
			const auto hertz = [&](double semitones) { return 261.625565 * m_note.tuning * std::exp2(std::clamp(semitones, -96.0, 132.0) / 12.0); };
			const auto step = [](double value) { return static_cast<uint32>(std::clamp(value * 1073.741824, 0.0, 16777215.0)); };
			m_hertz = hertz(m_pitch + m_slide / 128.0);
			m_step = step(m_hertz);
			double noise = m_patch.separateNoise ? hertz(m_noisePitch + m_noiseSlide / 128.0) : m_hertz;
			switch(m_patch.taps)
			{
			case 524288: noise *= 523.0 / 1675.0; break;
			case 541065280: noise *= 523.0 / 208.0; break;
			case 66: noise *= 523.0 / 1080.0; break;
			}
			m_noiseStep = step(noise);
			m_sampleStep = m_note.sampleRate * std::exp2((m_pitch - m_note.pitch + m_slide / 128.0) / 12.0) / Clock;
			for(size_t i = 0; i < Filters; i++)
			{
				auto &filter = m_patch.filters[i];
				const auto bound = [&](const Filter::Binding &b, double scale, int base, int top)
				{
					const double center = 0.5109875 * m_note.tuning * std::exp2((b.center - 60) / 12.0), away = m_hertz / center - 1.0;
					return std::clamp(base + static_cast<int>(std::clamp((b.down ? -away : away) * b.strength * scale, -1e6, 1e6)), 0, top);
				};
				if(filter.cutoffNote.on && (m_first || !filter.cutoffNote.onNote))
					filter.cutoff = static_cast<uint16>(bound(filter.cutoffNote, 80.0, m_note.patch.filters[i].cutoff, 65535)), filters = true;
				if(filter.resonanceNote.on && (m_first || !filter.resonanceNote.onNote))
					filter.resonance = static_cast<uint8>(bound(filter.resonanceNote, 80.0 / 256.0, m_note.patch.filters[i].resonance, 255)), filters = true;
			}
		}
		if(filters)
			UpdateFilters();
		m_first = false;
	}

	float Clocked()
	{
		for(auto &partner : m_partners)
			partner.second->Clocked();
		return m_output = Sound();
	}

	float Sound()
	{
		const uint32 noiseBefore = m_noisePhase;
		m_phase += m_step;
		m_syncBit = m_phase > Mask;
		m_noisePhase = (m_noisePhase + m_noiseStep) & Mask;
		if(m_sync && m_sync->m_syncBit)
		{
			m_phase = m_noisePhase = 0;
			m_lfsr = 0x3FFFFFFF;
		}
		if((noiseBefore ^ m_noisePhase) & (1u << 24))
			m_lfsr = (m_lfsr >> 1) ^ ((m_lfsr & 1) ? m_patch.taps : 0);
		float value = 0.0f;
		if(!m_silent)
		{
			int32 wave = 0;
			if(!m_note.sample.empty())
			{
				if(!m_sampleEnded)
				{
					wave = m_note.sample[static_cast<size_t>(m_samplePosition)];
					m_samplePosition += m_sampleStep;
					if(m_note.loopEnd > m_note.loopStart && m_samplePosition >= m_note.loopEnd)
						m_samplePosition = m_note.loopStart + std::fmod(m_samplePosition - m_note.loopStart, static_cast<double>(m_note.loopEnd - m_note.loopStart));
					m_sampleEnded = m_samplePosition >= m_note.sample.size();
				}
			} else if(m_note.last)
			{
				if(m_patch.table && !m_note.table.empty())
					wave = (static_cast<int32>(m_note.table[((m_phase & Mask) >> 22) % m_note.table.size()]) << 8) - 0x7FFF;
			} else
			{
				wave = Wave((m_phase + (m_patch.feedback ? static_cast<uint32>(m_previous + m_previous2) * m_patch.feedback : 0)
					+ (m_phaseMod ? static_cast<uint32>(static_cast<int32>(m_phaseMod->m_output)) << 18 : 0)) & Mask);
			}
			m_signal = wave;
			if(m_patch.ring && m_patch.ringSource == 7 && !m_note.last)
				wave = static_cast<int32>(static_cast<int64>(wave) * wave / 0xFFFF);
			else if(m_ring)
				wave = static_cast<int32>(static_cast<int64>(wave) * m_ring->m_signal / 0xFFFF);
			value = static_cast<float>(wave);
		}
		m_phase &= Mask;
		ClockEnvelope();
		if(m_silent)
			return 0.0f;
		value *= Amplitude() * m_volume * m_level;
		if(m_filtering)
			value = Filtered(value);
		if(m_patch.feedback)
		{
			m_previous2 = m_previous;
			m_previous = static_cast<int32>(value) + 0xFFFF;
		}
		return value;
	}

public:
	Voice(const Note &note) : m_note(note), m_patch(note.patch)
	{
		const auto apply = [&](size_t field, auto &target) { if(note.state[field] >= 0) target = static_cast<std::remove_reference_t<decltype(target)>>(note.state[field]); };
		apply(State::Wave, m_patch.wave);
		apply(State::Special, m_patch.special);
		apply(State::Mix, m_patch.mix);
		apply(State::Attack, m_patch.a);
		apply(State::Decay, m_patch.d);
		apply(State::Sustain, m_patch.s);
		apply(State::SustainRate, m_patch.sr);
		apply(State::Release, m_patch.r);
		apply(State::Duty, m_patch.duty);
		apply(State::Feedback, m_patch.feedback);
		apply(State::OneBit, m_patch.oneBit);
		apply(State::RingSource, m_patch.ringSource);
		apply(State::SyncSource, m_patch.syncSource);
		apply(State::PhaseSource, m_patch.phaseSource);
		apply(State::Taps, m_patch.taps);
		apply(State::Inversion, m_patch.inversion);
		if(const int bits = note.state[State::Modulation]; bits >= 0)
		{
			m_patch.ring = (bits & 1) != 0;
			m_patch.sync = (bits & 2) != 0;
			m_patch.phase = (bits & 4) != 0;
		}
		if(note.state[State::Level] >= 0)
			m_level = std::max(note.state[State::Level], 1) / 255.0f;
		m_macros.resize(m_patch.macros.size());
		m_pitch = m_noisePitch = note.pitch;
		for(const auto &[source, partner] : note.partners)
			m_partners.emplace_back(source, std::make_unique<Voice>(*partner));
		FindPartners();
		Gate(true);
		for(size_t i = 0; i < Filters; i++)
		{
			apply(State::Cutoff + i, m_patch.filters[i].cutoff);
			apply(State::Resonance + i, m_patch.filters[i].resonance);
			apply(State::Volume + i, m_patch.filters[i].volume);
			apply(State::Distortion + i, m_patch.filters[i].distortion);
			apply(State::Enabled + i, m_patch.filters[i].enabled);
			apply(State::Matrix + i, m_patch.filters[i].matrix);
			auto &mode = m_patch.filters[i].mode;
			if(const int bits = note.state[State::Shape + i]; bits >= 0)
				mode = static_cast<uint8>((mode & ~7) | ((bits & 1) ? 1 : 0) | ((bits & 2) ? 4 : 0) | ((bits & 4) ? 2 : 0));
			if(const int bits = note.state[State::Connection + i]; bits >= 0)
				mode = static_cast<uint8>((mode & ~48) | ((bits & 3) << 4));
		}
	}

	// Нота с зажатой клавишей, отсчёты 44100 Гц в размахе 16 бит.
	std::vector<float> Render()
	{
		constexpr int Box = 4;  // Сначала среднее по четырём тактам, потом фильтр
		const auto clocks = static_cast<size_t>(m_note.seconds * Clock) / Box * Box;
		std::vector<float> coarse;
		coarse.reserve(clocks / Box);
		double nextTick = 0.0;
		for(size_t clock = 0; clock < clocks; clock += Box)
		{
			if(clock >= nextTick)
			{
				nextTick += m_note.tickSeconds * Clock;
				Tick();
			}
			float sum = 0.0f;
			for(int i = 0; i < Box; i++)
				sum += Clocked();
			coarse.push_back(sum / Box);
		}
		return Resample(coarse, Clock / Box);
	}

	float Level() const { return m_level; }
	int Inversion() const { return m_patch.inversion & 3; }
	double Hertz() const { return m_hertz; }
	bool Silent() const { return m_silent; }

private:
	static std::vector<float> Resample(const std::vector<float> &in, double rate)
	{
		constexpr int Half = 80, Phases = 64;
		static const std::vector<float> kernel = [rate]
		{
			constexpr double Pi = 3.14159265358979323846;
			std::vector<float> table((Phases + 1) * Half * 2);
			for(int phase = 0; phase <= Phases; phase++)
			{
				double sum = 0.0;
				for(int i = 0; i < Half * 2; i++)
				{
					const double x = i - Half + 1 - static_cast<double>(phase) / Phases, c = 2.0 * 20500.0 / rate, w = x / Half;
					const double value = std::abs(w) >= 1.0 ? 0.0 : (std::abs(x) < 1e-9 ? c : std::sin(Pi * c * x) / (Pi * x)) * (0.42 + 0.5 * std::cos(Pi * w) + 0.08 * std::cos(2.0 * Pi * w));
					table[phase * Half * 2 + i] = static_cast<float>(value);
					sum += value;
				}
				for(int i = 0; i < Half * 2; i++)
					table[phase * Half * 2 + i] /= static_cast<float>(sum);
			}
			return table;
		}();
		std::vector<float> out(static_cast<size_t>(in.size() * OutputRate / rate));
		for(size_t n = 0; n < out.size(); n++)
		{
			const double at = n * rate / OutputRate;
			auto whole = static_cast<ptrdiff_t>(at);
			const auto phase = static_cast<int>(std::lround((at - whole) * Phases));
			const float *k = &kernel[phase * Half * 2];
			float sum = 0.0f;
			for(int i = 0; i < Half * 2; i++)
			{
				const ptrdiff_t from = whole + i - Half + 1;
				if(from >= 0 && from < static_cast<ptrdiff_t>(in.size()))
					sum += in[from] * k[i];
			}
			out[n] = sum;
		}
		return out;
	}
};

}  // namespace FurSID3

OPENMPT_NAMESPACE_END
