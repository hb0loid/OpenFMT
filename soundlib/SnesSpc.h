/*
 * SnesSpc.h
 * ---------
 * Назначение: звуковой процессор SNES для импорта SPC — процессор SPC700,
 * таймеры и та часть S-DSP, от которой зависит музыка (нажатия, огибающие,
 * ход BRR; звук голосов — только в песнях с модуляцией высоты; эхо не
 * считается).
 *
 * Файл .spc — снимок памяти звукового процессора вместе с драйвером игры.
 * Нот в нём нет, поэтому драйвер приходится исполнять: он пишет в регистры
 * S-DSP, а импорт собирает из этих записей ноты. Точность — до отсчёта
 * 32 кГц: такт процессора внутри команды на музыку не влияет.
 *
 * Не зависит от остального кода, чтобы его можно было собрать отдельно.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace SnesSpc
{

// Период огибающих и шума S-DSP в отсчётах для каждой из 32 скоростей.
// 0 — никогда.
inline constexpr std::array<uint16_t, 32> RatePeriod =
{
	0, 2048, 1536, 1280, 1024, 768, 640, 512, 384, 320, 256, 192, 160, 128, 96, 80,
	64, 48, 40, 32, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2, 1
};

// Фаза счётчика у скорости: один общий счётчик, ряды 3 · 2^n и 5 · 2^n сдвинуты.
constexpr uint32_t RateOffset(uint32_t rate)
{
	if(rate == 0)
		return 1;
	if(rate >= 30)
		return 0;
	return (rate % 3 == 1) ? 0 : (rate % 3 == 2) ? 1040 : 536;
}

// Какие скорости срабатывают при каждом значении общего счётчика.
inline const std::vector<uint32_t> &RateFires()
{
	static const std::vector<uint32_t> table = []
	{
		std::vector<uint32_t> t(0x7800, 0);
		for(uint32_t counter = 0; counter < t.size(); counter++)
		{
			for(uint32_t rate = 1; rate < 32; rate++)
			{
				if((counter + RateOffset(rate)) % RatePeriod[rate] == 0)
					t[counter] |= 1u << rate;
			}
		}
		return t;
	}();
	return table;
}

inline constexpr uint32_t SampleRate = 32000;
inline constexpr uint32_t CyclesPerSample = 32;
inline constexpr size_t MinFileSize = 0x10180;

enum class EnvMode : uint8_t { Release, Attack, Decay, Sustain };

// Огибающая одного голоса. Отдельно от чипа, чтобы импорт мог предсказать ход
// огибающей инструмента.
struct Envelope
{
	int level = 0;   // 0..0x7FF
	int hidden = 0;  // уровень до ограничения: по нему ломается GAIN 7
	EnvMode mode = EnvMode::Release;

	// Один отсчёт.
	// fires — какие из 32 скоростей срабатывают на этом отсчёте.
	void Step(uint8_t adsr1, uint8_t adsr2, uint8_t gain, uint32_t fires)
	{
		int env = level;
		if(mode == EnvMode::Release)
		{
			env -= 8;
			level = env < 0 ? 0 : env;
			return;
		}
		uint32_t rate = 0;
		uint8_t data = 0;
		if(adsr1 & 0x80)
		{
			data = adsr2;
			if(mode != EnvMode::Attack)
			{
				env--;
				env -= env >> 8;
				rate = data & 0x1F;
				if(mode == EnvMode::Decay)
					rate = ((adsr1 >> 3) & 0x0E) + 0x10;
			} else
			{
				rate = (adsr1 & 0x0F) * 2 + 1;
				env += (rate < 31) ? 0x20 : 0x400;
			}
		} else
		{
			data = gain;
			const uint8_t how = data >> 5;
			if(how < 4)
			{
				env = data * 0x10;
				rate = 31;
			} else
			{
				rate = data & 0x1F;
				if(how == 4)
				{
					env -= 0x20;
				} else if(how == 5)
				{
					env--;
					env -= env >> 8;
				} else
				{
					env += 0x20;
					if(how == 7 && static_cast<unsigned>(hidden) >= 0x600)
						env += 0x8 - 0x20;
				}
			}
		}
		if((env >> 8) == (data >> 5) && mode == EnvMode::Decay)
			mode = EnvMode::Sustain;
		hidden = env;
		if(static_cast<unsigned>(env) > 0x7FF)
		{
			env = env < 0 ? 0 : 0x7FF;
			if(mode == EnvMode::Attack)
				mode = EnvMode::Decay;
		}
		if((fires >> rate) & 1)
			level = env;
	}
};

struct Voice
{
	Envelope env;
	uint8_t konDelay = 0;
	bool silenced = true;     // BRR кончился без петли
	uint8_t header = 0;
	uint16_t addr = 0;        // текущий блок BRR
	uint8_t block = 0;        // четвёрка внутри блока, 0..3
	uint32_t position = 0;    // 0x1000 — отсчёт BRR; четвёрка декодируется на 0x4000
	uint8_t source = 0;       // номер сэмпла, с которым голос запущен
	uint16_t startAddr = 0;   // начало BRR этого нажатия
	uint16_t loopAddr = 0;    // куда ведёт петля звучащего сэмпла
	// Звук считается только в песнях с модуляцией высоты (PMON).
	std::array<int, 12> buffer{};
	uint8_t bufferPos = 0;
	int output = 0;           // после огибающей: им модулируется следующий голос
};

struct Write
{
	uint32_t time;  // отсчёт 32 кГц
	uint8_t reg, value;
};

struct KeyOn
{
	uint32_t time;
	uint8_t voice;
	uint8_t source;
	uint16_t start, loop;
	bool swapped = false;  // нажатия не было: петля увела голос в другой сэмпл
};

class Chip
{
public:
	std::array<uint8_t, 0x10000> ram{};
	std::array<uint8_t, 128> dsp{};
	std::array<Voice, 8> voices{};
	std::vector<Write> *log = nullptr;
	uint32_t time = 0;  // отсчётов пройдено
	bool stopped = false;

	bool Load(const uint8_t *data, size_t size)
	{
		if(size < MinFileSize || std::memcmp(data, "SNES-SPC700 Sound File Data", 27))
			return false;
		m_pc = static_cast<uint16_t>(data[0x25] | (data[0x26] << 8));
		m_a = data[0x27];
		m_x = data[0x28];
		m_y = data[0x29];
		SetPSW(data[0x2A]);
		m_sp = data[0x2B];
		std::memcpy(ram.data(), data + 0x100, 0x10000);
		std::memcpy(dsp.data(), data + 0x10100, 128);
		// В снимке под ПЗУ загрузчика может лежать ОЗУ: оно сохранено отдельно.
		if(size >= 0x10200 && (ram[0xF1] & 0x80))
		{
			bool any = false;
			for(size_t i = 0; i < 64; i++)
				any = any || data[0x101C0 + i];
			if(any)
				std::memcpy(ram.data() + 0xFFC0, data + 0x101C0, 64);
		}
		for(int i = 0; i < 4; i++)
			m_ports[i] = ram[0xF4 + i];
		m_dspAddr = ram[0xF2];
		for(int i = 0; i < 3; i++)
		{
			m_timer[i] = {};
			m_timer[i].enabled = (ram[0xF1] >> i) & 1;
			m_timer[i].target = ram[0xFA + i];
			m_timer[i].counter = ram[0xFD + i] & 0x0F;
		}
		// Голоса, которые звучали в момент снимка, продолжают: драйвер считает
		// их живыми, а нажатие в снимке осталось в KON.
		m_counter = 0;
		m_newKon = dsp[0x4C];
		dsp[0x7C] = 0;
		return true;
	}

	// Исполнить count отсчётов.
	void Run(uint32_t count)
	{
		const uint32_t end = time + count;
		while(time < end)
		{
			if(stopped)
			{
				Advance(CyclesPerSample);
				continue;
			}
			Step();
		}
	}

	uint32_t Counter() const { return m_counter; }
	uint8_t TimerTarget(int timer) const { return m_timer[timer].target; }
	bool TimerEnabled(int timer) const { return m_timer[timer].enabled; }
	// Нажатия, дошедшие до голосов (а не записи в KON).
	const int16_t *gauss = nullptr;  // таблица S-DSP; без неё звук голосов не считается
	// Звук голосов до огибающей и сколько отсчётов высоту сдвигал предыдущий голос.
	bool sounds = false;
	std::array<std::vector<int16_t>, 8> raw;
	std::array<uint32_t, 8> modulated{};
	std::vector<KeyOn> *keyOns = nullptr;

private:
	struct Timer
	{
		bool enabled = false;
		uint8_t target = 0, stage = 0, counter = 0;
		uint32_t divider = 0;
	};

	std::array<Timer, 3> m_timer{};
	std::array<uint8_t, 4> m_ports{};
	const std::vector<uint32_t> &m_rateFires = RateFires();
	uint32_t m_cycles = 0;
	uint32_t m_counter = 0;
	uint16_t m_pc = 0;
	uint8_t m_a = 0, m_x = 0, m_y = 0, m_sp = 0xFF, m_dspAddr = 0;
	uint8_t m_newKon = 0, m_kon = 0, m_koff = 0;
	bool m_everyOther = true;
	int m_noise = 0x4000;
	// Флаги
	bool m_n = false, m_v = false, m_p = false, m_b = false, m_h = false, m_i = false, m_z = false, m_c = false;

	// --- Время -------------------------------------------------------------
	void Advance(uint32_t cycles)
	{
		for(int i = 0; i < 3; i++)
		{
			Timer &t = m_timer[i];
			const uint32_t period = (i == 2) ? 16 : 128;
			t.divider += cycles;
			while(t.divider >= period)
			{
				t.divider -= period;
				if(!t.enabled)
					continue;
				t.stage++;
				if(t.stage == t.target)
				{
					t.stage = 0;
					t.counter = (t.counter + 1) & 0x0F;
				}
			}
		}
		m_cycles += cycles;
		while(m_cycles >= CyclesPerSample)
		{
			m_cycles -= CyclesPerSample;
			Sample();
			time++;
		}
	}

	// --- S-DSP ---------------------------------------------------------------
	uint16_t Directory(uint8_t source, int entry) const
	{
		const uint16_t at = static_cast<uint16_t>((dsp[0x5D] << 8) + source * 4 + entry * 2);
		return static_cast<uint16_t>(ram[at] | (ram[static_cast<uint16_t>(at + 1)] << 8));
	}

	void Sample()
	{
		m_counter = m_counter ? m_counter - 1 : 0x77FF;
		const uint32_t fires = m_rateFires[m_counter];
		m_everyOther = !m_everyOther;
		sounds = sounds || (gauss && (dsp[0x2D] & 0xFE));
		if((fires >> (dsp[0x6C] & 0x1F)) & 1)
			m_noise = (((m_noise << 13) ^ (m_noise << 14)) & 0x4000) ^ (m_noise >> 1);
		if(m_everyOther)
		{
			m_newKon &= ~m_kon;
			m_kon = m_newKon;
			m_koff = dsp[0x5C];
		}
		for(int i = 0; i < 8; i++)
		{
			Voice &v = voices[i];
			const uint8_t *regs = &dsp[i * 16];
			uint32_t pitch = (regs[2] | (regs[3] << 8)) & 0x3FFF;
			if(sounds && i > 0 && ((dsp[0x2D] >> i) & 1))
			{
				const int shift = voices[i - 1].output >> 5;
				pitch += (shift * static_cast<int>(pitch)) >> 10;
				if(shift)
					modulated[i]++;
			}
			if(v.konDelay)
			{
				if(v.konDelay == 5)
				{
					v.source = regs[4];
					v.startAddr = v.addr = Directory(v.source, 0);
					v.loopAddr = Directory(v.source, 1);
					v.block = 0;
					v.header = 0;
					v.silenced = false;
					dsp[0x7C] &= ~(1 << i);
					if(keyOns)
						keyOns->push_back({time, static_cast<uint8_t>(i), v.source, v.startAddr, v.loopAddr});
				}
				v.env.level = 0;
				v.env.hidden = 0;
				v.position = 0;
				if(--v.konDelay & 3)
					v.position = 0x4000;
				pitch = 0;
			}
			if(sounds)
			{
				const int value = ((dsp[0x3D] >> i) & 1) ? static_cast<int16_t>(m_noise * 2) : Interpolate(v);
				raw[i].push_back(static_cast<int16_t>(value));
				v.output = ((value * v.env.level) >> 11) & ~1;
			}
			dsp[i * 16 + 8] = static_cast<uint8_t>(v.env.level >> 4);
			if((dsp[0x6C] & 0x80) || (!v.konDelay && (v.header & 3) == 1))
			{
				v.env.mode = EnvMode::Release;
				v.env.level = 0;
				v.silenced = true;
			}
			if(m_everyOther)
			{
				if(m_koff & (1 << i))
					v.env.mode = EnvMode::Release;
				if(m_kon & (1 << i))
				{
					v.konDelay = 5;
					v.env.mode = EnvMode::Attack;
				}
			}
			if(!v.konDelay)
				v.env.Step(regs[5], regs[6], regs[7], fires);
			if(v.position >= 0x4000)
			{
				v.header = ram[v.addr];
				if(sounds)
					Decode(v);
				if(++v.block >= 4)
				{
					v.block = 0;
					v.addr = static_cast<uint16_t>(v.addr + 9);
					if(v.header & 1)
					{
						// Номер сэмпла читается на каждом круге петли: сменив его
						// посреди ноты, драйвер меняет и звук.
						v.addr = Directory(regs[4], 1);
						if((v.header & 2) && !v.silenced && !v.konDelay && v.addr != v.loopAddr && v.env.mode != EnvMode::Release)
						{
							v.source = regs[4];
							v.loopAddr = v.addr;
							if(keyOns)
								keyOns->push_back({time, static_cast<uint8_t>(i), v.source, v.addr, v.addr, true});
						}
						dsp[0x7C] |= (1 << i);
					}
				}
			}
			v.position = (v.position & 0x3FFF) + pitch;
			if(v.position > 0x7FFF)
				v.position = 0x7FFF;
		}
	}

	int Interpolate(const Voice &v) const
	{
		const int phase = (v.position >> 4) & 0xFF;
		const int16_t *forward = gauss + 255 - phase, *reverse = gauss + phase;
		const auto at = [&](uint32_t i) { return v.buffer[((v.position >> 12) + v.bufferPos + i) % 12]; };
		int out = ((forward[0] * at(0)) >> 11) + ((forward[256] * at(1)) >> 11) + ((reverse[256] * at(2)) >> 11);
		out = static_cast<int16_t>(out);
		out += (reverse[0] * at(3)) >> 11;
		return (out < -32768 ? -32768 : out > 32767 ? 32767 : out) & ~1;
	}

	// Четвёрка отсчётов BRR в кольцо голоса.
	void Decode(Voice &v) const
	{
		const int shift = v.header >> 4, filter = (v.header >> 2) & 3;
		for(int i = 0; i < 4; i++)
		{
			const uint8_t byte = ram[static_cast<uint16_t>(v.addr + 1 + v.block * 2 + i / 2)];
			int s = (i & 1) ? (byte & 0x0F) : (byte >> 4);
			if(s >= 8)
				s -= 16;
			s = (shift <= 12) ? ((s * (1 << shift)) >> 1) : (s < 0 ? -2048 : 0);
			const int p1 = v.buffer[(v.bufferPos + 11) % 12], p2 = v.buffer[(v.bufferPos + 10) % 12] >> 1;
			if(filter == 1)
				s += (p1 >> 1) + ((-p1) >> 5);
			else if(filter == 2)
				s += p1 - p2 + (p2 >> 4) + ((p1 * -3) >> 6);
			else if(filter == 3)
				s += p1 - p2 + ((p1 * -13) >> 7) + ((p2 * 3) >> 4);
			s = s < -32768 ? -32768 : s > 32767 ? 32767 : s;
			v.buffer[v.bufferPos] = static_cast<int16_t>(s * 2);
			v.bufferPos = static_cast<uint8_t>((v.bufferPos + 1) % 12);
		}
	}

	void WriteDSP(uint8_t reg, uint8_t value)
	{
		if(reg & 0x80)
			return;
		if(log)
			log->push_back({time, reg, value});
		dsp[reg] = value;
		if(reg == 0x4C)
			m_newKon = value;
		else if(reg == 0x7C)
			dsp[0x7C] = 0;
	}

	// --- Память --------------------------------------------------------------
	uint8_t Read(uint16_t addr)
	{
		if(addr >= 0xF0 && addr <= 0xFF)
		{
			switch(addr)
			{
			case 0xF2: return m_dspAddr;
			case 0xF3: return dsp[m_dspAddr & 0x7F];
			case 0xF4: case 0xF5: case 0xF6: case 0xF7: return m_ports[addr - 0xF4];
			case 0xF8: case 0xF9: return ram[addr];
			case 0xFD: case 0xFE: case 0xFF:
				{
					const uint8_t value = m_timer[addr - 0xFD].counter;
					m_timer[addr - 0xFD].counter = 0;
					return value;
				}
			default: return 0;
			}
		}
		return ram[addr];
	}

	void Store(uint16_t addr, uint8_t value)
	{
		ram[addr] = value;
		if(addr < 0xF0 || addr > 0xFF)
			return;
		switch(addr)
		{
		case 0xF1:
			for(int i = 0; i < 3; i++)
			{
				const bool enable = (value >> i) & 1;
				if(enable && !m_timer[i].enabled)
				{
					m_timer[i].stage = 0;
					m_timer[i].counter = 0;
				}
				m_timer[i].enabled = enable;
			}
			if(value & 0x10)
				m_ports[0] = m_ports[1] = 0;
			if(value & 0x20)
				m_ports[2] = m_ports[3] = 0;
			break;
		case 0xF2: m_dspAddr = value; break;
		case 0xF3: WriteDSP(m_dspAddr, value); break;
		case 0xFA: case 0xFB: case 0xFC: m_timer[addr - 0xFA].target = value; break;
		default: break;
		}
	}

	uint16_t Read16(uint16_t addr) { const uint8_t lo = Read(addr); return static_cast<uint16_t>(lo | (Read(static_cast<uint16_t>(addr + 1)) << 8)); }
	uint16_t DP(uint8_t offset) const { return static_cast<uint16_t>((m_p ? 0x100 : 0) | offset); }
	uint16_t ReadDP16(uint8_t offset) { const uint8_t lo = Read(DP(offset)); return static_cast<uint16_t>(lo | (Read(DP(static_cast<uint8_t>(offset + 1))) << 8)); }
	uint8_t Fetch() { return Read(m_pc++); }
	uint16_t Fetch16() { const uint8_t lo = Fetch(); return static_cast<uint16_t>(lo | (Fetch() << 8)); }
	void Push(uint8_t v) { ram[0x100 | m_sp--] = v; }
	uint8_t Pop() { return ram[0x100 | ++m_sp]; }

	uint8_t PSW() const { return static_cast<uint8_t>((m_n << 7) | (m_v << 6) | (m_p << 5) | (m_b << 4) | (m_h << 3) | (m_i << 2) | (m_z << 1) | (m_c ? 1 : 0)); }
	void SetPSW(uint8_t v)
	{
		m_n = v & 0x80; m_v = v & 0x40; m_p = v & 0x20; m_b = v & 0x10;
		m_h = v & 0x08; m_i = v & 0x04; m_z = v & 0x02; m_c = v & 0x01;
	}
	uint8_t NZ(uint8_t v) { m_n = v & 0x80; m_z = !v; return v; }
	void NZ16(uint16_t v) { m_n = v & 0x8000; m_z = !v; }

	// --- Арифметика ------------------------------------------------------------
	uint8_t ADC(uint8_t a, uint8_t b)
	{
		const int r = a + b + (m_c ? 1 : 0);
		m_v = (~(a ^ b) & (a ^ r) & 0x80) != 0;
		m_h = ((a ^ b ^ r) & 0x10) != 0;
		m_c = r > 0xFF;
		return NZ(static_cast<uint8_t>(r));
	}
	uint8_t SBC(uint8_t a, uint8_t b) { return ADC(a, static_cast<uint8_t>(~b)); }
	void CMP(uint8_t a, uint8_t b)
	{
		const int r = a - b;
		m_c = r >= 0;
		NZ(static_cast<uint8_t>(r));
	}
	uint8_t ASL(uint8_t v) { m_c = v & 0x80; return NZ(static_cast<uint8_t>(v << 1)); }
	uint8_t LSR(uint8_t v) { m_c = v & 1; return NZ(v >> 1); }
	uint8_t ROL(uint8_t v) { const bool c = m_c; m_c = v & 0x80; return NZ(static_cast<uint8_t>((v << 1) | (c ? 1 : 0))); }
	uint8_t ROR(uint8_t v) { const bool c = m_c; m_c = v & 1; return NZ(static_cast<uint8_t>((v >> 1) | (c ? 0x80 : 0))); }
	// OR, AND, EOR, CMP, ADC, SBC по старшим битам кода команды.
	uint8_t ALU(int op, uint8_t a, uint8_t b)
	{
		switch(op)
		{
		case 0: return NZ(a | b);
		case 1: return NZ(a & b);
		case 2: return NZ(a ^ b);
		case 3: CMP(a, b); return a;
		case 4: return ADC(a, b);
		default: return SBC(a, b);
		}
	}
	uint8_t Shift(int op, uint8_t v)
	{
		switch(op)
		{
		case 0: return ASL(v);
		case 1: return ROL(v);
		case 2: return LSR(v);
		case 3: return ROR(v);
		case 4: return NZ(static_cast<uint8_t>(v - 1));
		default: return NZ(static_cast<uint8_t>(v + 1));
		}
	}
	void Branch(bool take)
	{
		const int8_t offset = static_cast<int8_t>(Fetch());
		if(take)
		{
			m_pc = static_cast<uint16_t>(m_pc + offset);
			Advance(2);
		}
	}
	void Call(uint16_t to)
	{
		Push(static_cast<uint8_t>(m_pc >> 8));
		Push(static_cast<uint8_t>(m_pc));
		m_pc = to;
	}

	void Step()
	{
		static constexpr uint8_t cycles[256] =
		{
			2,8,4,5,3,4,3,6,2,6,5,4,5,4,6,8, 2,8,4,5,4,5,5,6,5,5,6,5,2,2,4,6,
			2,8,4,5,3,4,3,6,2,6,5,4,5,4,5,4, 2,8,4,5,4,5,5,6,5,5,6,5,2,2,3,8,
			2,8,4,5,3,4,3,6,2,6,4,4,5,4,6,6, 2,8,4,5,4,5,5,6,5,5,4,5,2,2,4,3,
			2,8,4,5,3,4,3,6,2,6,4,4,5,4,5,5, 2,8,4,5,4,5,5,6,5,5,5,5,2,2,3,6,
			2,8,4,5,3,4,3,6,2,6,5,4,5,2,4,5, 2,8,4,5,4,5,5,6,5,5,5,5,2,2,12,5,
			3,8,4,5,3,4,3,6,2,6,4,4,5,2,4,4, 2,8,4,5,4,5,5,6,5,5,5,5,2,2,3,4,
			3,8,4,5,4,5,4,7,2,5,6,4,5,2,4,9, 2,8,4,5,5,6,6,7,4,5,5,5,2,2,6,3,
			2,8,4,5,3,4,3,6,2,4,5,3,4,3,4,3, 2,8,4,5,4,5,5,6,3,4,5,4,2,2,4,3,
		};
		const uint8_t op = Fetch();
		Advance(cycles[op]);
		const int lo = op & 0x1F;
		const int group = op >> 5;

		// Таблица вызовов TCALL и работа с битами — по младшей половине.
		switch(op & 0x0F)
		{
		case 0x01:
			Call(Read16(static_cast<uint16_t>(0xFFDE - (op >> 4) * 2)));
			return;
		case 0x02:
			{
				const uint16_t a = DP(Fetch());
				const uint8_t bit = static_cast<uint8_t>(1 << (op >> 5));
				const uint8_t v = Read(a);
				Store(a, (op & 0x10) ? static_cast<uint8_t>(v & ~bit) : static_cast<uint8_t>(v | bit));
				return;
			}
		case 0x03:
			{
				const uint8_t v = Read(DP(Fetch()));
				const bool set = (v >> (op >> 5)) & 1;
				Branch((op & 0x10) ? !set : set);
				return;
			}
		default:
			break;
		}

		// Основной ряд: OR AND EOR CMP ADC SBC с A.
		if(group < 6)
		{
			switch(lo)
			{
			case 0x04: m_a = ALU(group, m_a, Read(DP(Fetch()))); return;
			case 0x05: m_a = ALU(group, m_a, Read(Fetch16())); return;
			case 0x06: m_a = ALU(group, m_a, Read(DP(m_x))); return;
			case 0x07: m_a = ALU(group, m_a, Read(ReadDP16(static_cast<uint8_t>(Fetch() + m_x)))); return;
			case 0x08: m_a = ALU(group, m_a, Fetch()); return;
			case 0x09:
				{
					const uint8_t src = Read(DP(Fetch()));
					const uint16_t a = DP(Fetch());
					const uint8_t r = ALU(group, Read(a), src);
					if(group != 3)
						Store(a, r);
					return;
				}
			case 0x14: m_a = ALU(group, m_a, Read(DP(static_cast<uint8_t>(Fetch() + m_x)))); return;
			case 0x15: m_a = ALU(group, m_a, Read(static_cast<uint16_t>(Fetch16() + m_x))); return;
			case 0x16: m_a = ALU(group, m_a, Read(static_cast<uint16_t>(Fetch16() + m_y))); return;
			case 0x17: m_a = ALU(group, m_a, Read(static_cast<uint16_t>(ReadDP16(Fetch()) + m_y))); return;
			case 0x18:
				{
					const uint8_t src = Fetch();
					const uint16_t a = DP(Fetch());
					const uint8_t r = ALU(group, Read(a), src);
					if(group != 3)
						Store(a, r);
					return;
				}
			case 0x19:
				{
					const uint8_t src = Read(DP(m_y));
					const uint16_t a = DP(m_x);
					const uint8_t r = ALU(group, Read(a), src);
					if(group != 3)
						Store(a, r);
					return;
				}
			default:
				break;
			}
		}
		// Сдвиги, DEC, INC.
		if(group < 4 || group == 4 || group == 5)
		{
			switch(lo)
			{
			case 0x0B: { const uint16_t a = DP(Fetch()); Store(a, Shift(group, Read(a))); return; }
			case 0x0C: { const uint16_t a = Fetch16(); Store(a, Shift(group, Read(a))); return; }
			case 0x1B: { const uint16_t a = DP(static_cast<uint8_t>(Fetch() + m_x)); Store(a, Shift(group, Read(a))); return; }
			case 0x1C: m_a = Shift(group, m_a); return;
			default: break;
			}
		}

		switch(op)
		{
		case 0x00: return;  // NOP
		// Переходы
		case 0x10: Branch(!m_n); return;
		case 0x30: Branch(m_n); return;
		case 0x50: Branch(!m_v); return;
		case 0x70: Branch(m_v); return;
		case 0x90: Branch(!m_c); return;
		case 0xB0: Branch(m_c); return;
		case 0xD0: Branch(!m_z); return;
		case 0xF0: Branch(m_z); return;
		case 0x2F: { const int8_t o = static_cast<int8_t>(Fetch()); m_pc = static_cast<uint16_t>(m_pc + o); return; }
		case 0x2E: { const uint8_t v = Read(DP(Fetch())); Branch(m_a != v); return; }
		case 0xDE: { const uint8_t v = Read(DP(static_cast<uint8_t>(Fetch() + m_x))); Branch(m_a != v); return; }
		case 0x6E: { const uint16_t a = DP(Fetch()); const uint8_t v = static_cast<uint8_t>(Read(a) - 1); Store(a, v); Branch(v != 0); return; }
		case 0xFE: m_y--; Branch(m_y != 0); return;
		case 0x1F: m_pc = Read16(static_cast<uint16_t>(Fetch16() + m_x)); return;
		case 0x5F: m_pc = Fetch16(); return;
		case 0x3F: { const uint16_t a = Fetch16(); Call(a); return; }
		case 0x4F: { const uint8_t a = Fetch(); Call(static_cast<uint16_t>(0xFF00 | a)); return; }
		case 0x6F: m_pc = Pop(); m_pc = static_cast<uint16_t>(m_pc | (Pop() << 8)); return;
		case 0x7F: SetPSW(Pop()); m_pc = Pop(); m_pc = static_cast<uint16_t>(m_pc | (Pop() << 8)); return;
		case 0x0F: Call(Read16(0xFFDE)); Push(PSW()); m_b = true; m_i = false; return;
		// Стек
		case 0x0D: Push(PSW()); return;
		case 0x2D: Push(m_a); return;
		case 0x4D: Push(m_x); return;
		case 0x6D: Push(m_y); return;
		case 0x8E: SetPSW(Pop()); return;
		case 0xAE: m_a = Pop(); return;
		case 0xCE: m_x = Pop(); return;
		case 0xEE: m_y = Pop(); return;
		// Флаги
		case 0x20: m_p = false; return;
		case 0x40: m_p = true; return;
		case 0x60: m_c = false; return;
		case 0x80: m_c = true; return;
		case 0xA0: m_i = true; return;
		case 0xC0: m_i = false; return;
		case 0xE0: m_v = m_h = false; return;
		case 0xED: m_c = !m_c; return;
		// Биты по абсолютному адресу
		case 0x0A: case 0x2A: case 0x4A: case 0x6A: case 0x8A: case 0xAA: case 0xCA: case 0xEA:
			{
				const uint16_t w = Fetch16();
				const uint16_t a = w & 0x1FFF;
				const int bit = w >> 13;
				const uint8_t v = Read(a);
				const bool set = (v >> bit) & 1;
				switch(op)
				{
				case 0x0A: m_c = m_c || set; break;
				case 0x2A: m_c = m_c || !set; break;
				case 0x4A: m_c = m_c && set; break;
				case 0x6A: m_c = m_c && !set; break;
				case 0x8A: m_c = m_c != set; break;
				case 0xAA: m_c = set; break;
				case 0xCA: Store(a, static_cast<uint8_t>((v & ~(1 << bit)) | ((m_c ? 1 : 0) << bit))); break;
				default: Store(a, static_cast<uint8_t>(v ^ (1 << bit))); break;
				}
				return;
			}
		case 0x0E: { const uint16_t a = Fetch16(); const uint8_t v = Read(a); NZ(static_cast<uint8_t>(m_a - v)); Store(a, v | m_a); return; }
		case 0x4E: { const uint16_t a = Fetch16(); const uint8_t v = Read(a); NZ(static_cast<uint8_t>(m_a - v)); Store(a, static_cast<uint8_t>(v & ~m_a)); return; }
		// 16 бит
		case 0x1A: case 0x3A:
			{
				const uint8_t d = Fetch();
				const uint16_t v = static_cast<uint16_t>(ReadDP16(d) + (op == 0x3A ? 1 : -1));
				Store(DP(d), static_cast<uint8_t>(v));
				Store(DP(static_cast<uint8_t>(d + 1)), static_cast<uint8_t>(v >> 8));
				NZ16(v);
				return;
			}
		case 0x5A:
			{
				const int r = YA() - ReadDP16(Fetch());
				m_c = r >= 0;
				NZ16(static_cast<uint16_t>(r));
				return;
			}
		case 0x7A: case 0x9A:
			{
				const uint16_t v = ReadDP16(Fetch());
				m_c = (op == 0x9A);
				if(op == 0x7A)
				{
					m_a = ADC(m_a, static_cast<uint8_t>(v));
					m_y = ADC(m_y, static_cast<uint8_t>(v >> 8));
				} else
				{
					m_a = SBC(m_a, static_cast<uint8_t>(v));
					m_y = SBC(m_y, static_cast<uint8_t>(v >> 8));
				}
				m_z = YA() == 0;
				return;
			}
		case 0xBA: { const uint16_t v = ReadDP16(Fetch()); m_a = static_cast<uint8_t>(v); m_y = static_cast<uint8_t>(v >> 8); NZ16(v); return; }
		case 0xDA: { const uint8_t d = Fetch(); Store(DP(d), m_a); Store(DP(static_cast<uint8_t>(d + 1)), m_y); return; }
		case 0xCF: { const uint16_t r = static_cast<uint16_t>(m_y * m_a); m_a = static_cast<uint8_t>(r); m_y = static_cast<uint8_t>(r >> 8); NZ(m_y); return; }
		case 0x9E:
			{
				const unsigned ya = YA();
				m_v = m_y >= m_x;
				m_h = (m_y & 15) >= (m_x & 15);
				if(m_y < m_x * 2)
				{
					m_a = static_cast<uint8_t>(m_x ? ya / m_x : 0xFF);
					m_y = static_cast<uint8_t>(m_x ? ya % m_x : m_y);
				} else
				{
					m_a = static_cast<uint8_t>(255 - (ya - m_x * 512) / (256 - m_x));
					m_y = static_cast<uint8_t>(m_x + (ya - m_x * 512) % (256 - m_x));
				}
				NZ(m_a);
				return;
			}
		case 0xDF:
			if(m_c || m_a > 0x99) { m_a = static_cast<uint8_t>(m_a + 0x60); m_c = true; }
			if(m_h || (m_a & 0x0F) > 9) m_a = static_cast<uint8_t>(m_a + 6);
			NZ(m_a);
			return;
		case 0xBE:
			if(!m_c || m_a > 0x99) { m_a = static_cast<uint8_t>(m_a - 0x60); m_c = false; }
			if(!m_h || (m_a & 0x0F) > 9) m_a = static_cast<uint8_t>(m_a - 6);
			NZ(m_a);
			return;
		case 0x9F: m_a = NZ(static_cast<uint8_t>((m_a >> 4) | (m_a << 4))); return;
		// INC / DEC / CMP X и Y
		case 0x1D: NZ(--m_x); return;
		case 0x3D: NZ(++m_x); return;
		case 0xDC: NZ(--m_y); return;
		case 0xFC: NZ(++m_y); return;
		case 0xC8: CMP(m_x, Fetch()); return;
		case 0x3E: CMP(m_x, Read(DP(Fetch()))); return;
		case 0x1E: CMP(m_x, Read(Fetch16())); return;
		case 0xAD: CMP(m_y, Fetch()); return;
		case 0x7E: CMP(m_y, Read(DP(Fetch()))); return;
		case 0x5E: CMP(m_y, Read(Fetch16())); return;
		// Пересылки в A
		case 0xE8: m_a = NZ(Fetch()); return;
		case 0xE6: m_a = NZ(Read(DP(m_x))); return;
		case 0xBF: m_a = NZ(Read(DP(m_x++))); return;
		case 0xE4: m_a = NZ(Read(DP(Fetch()))); return;
		case 0xF4: m_a = NZ(Read(DP(static_cast<uint8_t>(Fetch() + m_x)))); return;
		case 0xE5: m_a = NZ(Read(Fetch16())); return;
		case 0xF5: m_a = NZ(Read(static_cast<uint16_t>(Fetch16() + m_x))); return;
		case 0xF6: m_a = NZ(Read(static_cast<uint16_t>(Fetch16() + m_y))); return;
		case 0xE7: m_a = NZ(Read(ReadDP16(static_cast<uint8_t>(Fetch() + m_x)))); return;
		case 0xF7: m_a = NZ(Read(static_cast<uint16_t>(ReadDP16(Fetch()) + m_y))); return;
		// в X
		case 0xCD: m_x = NZ(Fetch()); return;
		case 0xF8: m_x = NZ(Read(DP(Fetch()))); return;
		case 0xF9: m_x = NZ(Read(DP(static_cast<uint8_t>(Fetch() + m_y)))); return;
		case 0xE9: m_x = NZ(Read(Fetch16())); return;
		// в Y
		case 0x8D: m_y = NZ(Fetch()); return;
		case 0xEB: m_y = NZ(Read(DP(Fetch()))); return;
		case 0xFB: m_y = NZ(Read(DP(static_cast<uint8_t>(Fetch() + m_x)))); return;
		case 0xEC: m_y = NZ(Read(Fetch16())); return;
		// из A
		case 0xC6: Store(DP(m_x), m_a); return;
		case 0xAF: Store(DP(m_x++), m_a); return;
		case 0xC4: Store(DP(Fetch()), m_a); return;
		case 0xD4: Store(DP(static_cast<uint8_t>(Fetch() + m_x)), m_a); return;
		case 0xC5: Store(Fetch16(), m_a); return;
		case 0xD5: Store(static_cast<uint16_t>(Fetch16() + m_x), m_a); return;
		case 0xD6: Store(static_cast<uint16_t>(Fetch16() + m_y), m_a); return;
		case 0xC7: Store(ReadDP16(static_cast<uint8_t>(Fetch() + m_x)), m_a); return;
		case 0xD7: Store(static_cast<uint16_t>(ReadDP16(Fetch()) + m_y), m_a); return;
		// из X и Y
		case 0xD8: Store(DP(Fetch()), m_x); return;
		case 0xD9: Store(DP(static_cast<uint8_t>(Fetch() + m_y)), m_x); return;
		case 0xC9: Store(Fetch16(), m_x); return;
		case 0xCB: Store(DP(Fetch()), m_y); return;
		case 0xDB: Store(DP(static_cast<uint8_t>(Fetch() + m_x)), m_y); return;
		case 0xCC: Store(Fetch16(), m_y); return;
		// регистры
		case 0x7D: m_a = NZ(m_x); return;
		case 0xDD: m_a = NZ(m_y); return;
		case 0x5D: m_x = NZ(m_a); return;
		case 0xFD: m_y = NZ(m_a); return;
		case 0x9D: m_x = NZ(m_sp); return;
		case 0xBD: m_sp = m_x; return;
		// память — память
		case 0xFA: { const uint8_t v = Read(DP(Fetch())); Store(DP(Fetch()), v); return; }
		case 0x8F: { const uint8_t v = Fetch(); Store(DP(Fetch()), v); return; }
		// SLEEP, STOP
		default:
			stopped = true;
			return;
		}
	}

	unsigned YA() const { return static_cast<unsigned>((m_y << 8) | m_a); }
};

}  // namespace SnesSpc
