/*
 * GBSPlayer.h
 * -----------
 * Purpose: Runs the music program of a Game Boy sound file (.gbs) and records what it writes to the sound chip.
 * Notes  : Процессор SM83 написан по описанию (Pan Docs). В GBS нет ни нот, ни длины, ни
 *          петли: программу игры надо запустить, а повтор найти по её записям в чип.
 * Authors: OpenFMT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "openmpt/base/Types.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace GBS
{

inline constexpr uint32 Clock = 4194304;
inline constexpr uint32 FrameCycles = 70224;
inline constexpr size_t HeaderSize = 0x70;
inline constexpr size_t MaxFileSize = 0x800000 + HeaderSize;

struct Header
{
	uint8 songs = 0, firstSong = 1;
	uint16 load = 0, init = 0, play = 0, stack = 0;
	uint8 timerModulo = 0, timerControl = 0;
	std::string title, author, copyright;
};

inline bool ReadHeader(const uint8 *data, size_t size, Header &header)
{
	if(size < HeaderSize || data[0] != 'G' || data[1] != 'B' || data[2] != 'S' || data[3] != 1)
		return false;
	const auto word = [&](size_t at) { return static_cast<uint16>(data[at] | (data[at + 1] << 8)); };
	const auto text = [&](size_t at) { const char *s = reinterpret_cast<const char *>(data + at); return std::string(s, std::find(s, s + 32, '\0')); };
	header.songs = data[4];
	header.firstSong = data[5];
	header.load = word(6);
	header.init = word(8);
	header.play = word(10);
	header.stack = word(12);
	header.timerModulo = data[14];
	header.timerControl = data[15];
	header.title = text(0x10);
	header.author = text(0x30);
	header.copyright = text(0x50);
	if(header.firstSong < 1 || header.firstSong > header.songs)
		header.firstSong = 1;
	return header.songs > 0 && header.load >= 0x70 && header.load < 0x8000 && header.init < 0x8000 && header.play < 0x8000;
}


struct Write
{
	uint64 time;  // такты 4,19 МГц
	uint8 reg;    // от 0xFF10
	uint8 value;
};


// Сколько нужно от чипа программе и нам: какие голоса ещё звучат.
class SoundState
{
public:
	void Set(uint8 reg, uint8 value)
	{
		if(!m_power && reg != 0x16 && reg < 0x20)
			return;
		m_regs[reg] = value;
		if(reg == 0x16)
		{
			m_power = (value & 0x80) != 0;
			if(!m_power)
			{
				std::fill(m_regs.begin(), m_regs.begin() + 0x16, uint8(0));
				m_voices = {};
			}
			return;
		}
		if(reg >= 0x14)
			return;
		const uint8 ch = reg / 5;
		Voice &v = m_voices[ch];
		switch(reg % 5)
		{
		case 0:
			if(ch == 2 && !(value & 0x80))
				v.on = false;
			break;
		case 1: v.length = (ch == 2) ? 256 - value : 64 - (value & 0x3F); break;
		case 2:
			if(ch == 2)
				break;
			if(!(value & 0xF8))
				v.on = false;
			// Громкость звучащего голоса запись сдвигает; для «слышно или нет» достаточно этого.
			else if(v.on && (value & 0x0F) == 8)
				v.volume = (v.volume + 1) & 0x0F;
			break;
		case 4:
			if(value & 0x80)
			{
				v.on = (ch == 2) ? (m_regs[10] & 0x80) != 0 : (m_regs[ch * 5 + 2] & 0xF8) != 0;
				v.volume = m_regs[ch * 5 + 2] >> 4;
				v.envelope = m_regs[ch * 5 + 2] & 7;
				if(!v.length)
					v.length = (ch == 2) ? 256 : 64;
			}
			break;
		}
	}

	uint8 Get(uint8 reg) const
	{
		static constexpr uint8 Mask[0x20] = {0x80, 0x3F, 0x00, 0xFF, 0xBF, 0xFF, 0x3F, 0x00, 0xFF, 0xBF, 0x7F, 0xFF, 0x9F, 0xFF, 0xBF, 0xFF,
			0xFF, 0x00, 0x00, 0xBF, 0x00, 0x00, 0x70, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
		if(reg >= 0x20)
			return m_regs[reg];
		if(reg != 0x16)
			return m_regs[reg] | Mask[reg];
		uint8 status = m_power ? 0xF0 : 0x70;
		for(uint8 ch = 0; ch < 4; ch++)
			status |= m_voices[ch].on ? (1 << ch) : 0;
		return status;
	}

	// Шаг секвенсора, 512 Гц.
	void Step()
	{
		m_step = (m_step + 1) & 7;
		for(uint8 ch = 0; ch < 4; ch++)
		{
			Voice &v = m_voices[ch];
			if(!(m_step & 1) && (m_regs[ch * 5 + 4] & 0x40) && v.length && --v.length == 0)
				v.on = false;
			const uint8 envelope = m_regs[ch * 5 + 2];
			if(m_step == 7 && ch != 2 && v.on && (envelope & 7) && --v.envelope <= 0)
			{
				v.envelope = envelope & 7;
				v.volume = std::clamp(v.volume + ((envelope & 8) ? 1 : -1), 0, 15);
			}
		}
	}

	bool Audible() const
	{
		if(!m_power)
			return false;
		for(uint8 ch = 0; ch < 4; ch++)
		{
			const bool loud = (ch == 2) ? (m_regs[12] & 0x60) != 0 : m_voices[ch].volume > 0;
			if(m_voices[ch].on && loud && (m_regs[0x15] & (0x11 << ch)))
				return true;
		}
		return false;
	}

private:
	struct Voice
	{
		bool on = false;
		int length = 0, volume = 0, envelope = 0;
	};
	std::array<uint8, 0x30> m_regs{};
	std::array<Voice, 4> m_voices{};
	uint8 m_step = 0;
	bool m_power = true;
};


class Machine
{
public:
	Machine(const Header &header, const uint8 *program, size_t size)
		: m_header{header}
	{
		m_rom.assign((header.load + size + 0x3FFF) / 0x4000 * 0x4000, 0xFF);
		if(m_rom.size() < 0x8000)
			m_rom.resize(0x8000, 0xFF);
		std::fill(m_rom.begin(), m_rom.begin() + header.load, uint8(0));
		std::memcpy(m_rom.data() + header.load, program, size);
		// Команды RST переходят на то же место, считая от адреса загрузки.
		for(uint16 vector = 0; vector < 0x40; vector += 8)
		{
			const uint16 to = header.load + vector;
			m_rom[vector] = 0xC3;
			m_rom[vector + 1] = static_cast<uint8>(to);
			m_rom[vector + 2] = static_cast<uint8>(to >> 8);
		}
		for(uint16 vector = 0x40; vector <= 0x60; vector += 8)
			m_rom[vector] = 0xD9;
	}

	// song с нуля
	void Start(uint8 song)
	{
		m_io[0x06] = m_header.timerModulo;
		m_io[0x07] = m_header.timerControl & 7;
		m_doubleSpeed = (m_header.timerControl & 0x80) != 0;
		m_byTimer = (m_header.timerControl & 4) != 0;
		SetSound(0x16, 0x80);
		SetSound(0x14, 0x77);
		SetSound(0x15, 0xFF);
		for(uint8 i = 0; i < 16; i++)
			SetSound(0x20 + i, (i & 1) ? 0xFF : 0x00);
		m_sp = m_header.stack;
		m_a = song;
		Push(Idle);
		m_pc = m_header.init;
		m_inInit = true;
		m_nextPlay = PlayPeriod();
	}

	// Выполняет программу до следующего вызова play; false — она зависла.
	bool RunCall()
	{
		const uint64 giveUp = m_time + uint64(Clock) * 20;
		while(true)
		{
			if(m_pc == Idle || (m_halted && m_time < m_nextPlay))
			{
				if(m_pc == Idle)
					m_inInit = false;
				Advance(std::max(m_nextPlay, m_time));
			}
			// Программа, которая из init не возвращается, ждёт play как прерывания.
			if(m_time >= m_nextPlay && (m_pc == Idle || (m_inInit && m_interrupts)))
			{
				m_halted = false;
				Push(m_pc);
				m_pc = m_header.play;
				m_interrupts = false;
				m_nextPlay += PlayPeriod();
				// Не успевает — пропускает, а не догоняет пачкой.
				if(m_nextPlay + PlayPeriod() < m_time)
					m_nextPlay = m_time;
				return true;
			}
			if(m_halted && m_time >= m_nextPlay)
			{
				m_halted = false;
				if(!m_interrupts && !m_inInit)
					m_nextPlay += PlayPeriod();
			}
			if(m_stuck || m_time > giveUp)
				return false;
			const uint32 cycles = Execute() * 4;
			Advance(m_time + (m_doubleSpeed ? cycles / 2 : cycles));
		}
	}

	uint64 Time() const { return m_time; }
	const std::vector<Write> &Writes() const { return m_writes; }
	bool Audible() const { return m_sound.Audible(); }

private:
	static constexpr uint16 Idle = 0xFEA5;  // в пустой области адресов
	static constexpr uint8 FlagZ = 0x80, FlagN = 0x40, FlagH = 0x20, FlagC = 0x10;

	uint64 PlayPeriod() const
	{
		if(!m_byTimer)
			return FrameCycles;
		static constexpr uint16 Rates[4] = {1024, 16, 64, 256};
		const uint64 period = static_cast<uint64>(Rates[m_io[7] & 3]) * (256 - m_io[6]);
		return std::max<uint64>(m_doubleSpeed ? period / 2 : period, 256);
	}

	void Advance(uint64 time)
	{
		m_time = time;
		while(m_nextStep <= m_time)
		{
			m_sound.Step();
			m_nextStep += 8192;
		}
	}

	void SetSound(uint8 reg, uint8 value)
	{
		m_sound.Set(reg, value);
		m_writes.push_back({m_time, reg, value});
	}

	uint8 Read(uint16 address)
	{
		if(address < 0x4000)
			return m_rom[address];
		if(address < 0x8000)
			return m_rom[m_bank * 0x4000 + (address - 0x4000)];
		if(address < 0xFF00)
			return m_ram[(address >= 0xE000 && address < 0xFE00) ? address - 0x2000 : address];
		const uint8 io = static_cast<uint8>(address);
		if(io >= 0x10 && io < 0x40)
			return m_sound.Get(io - 0x10);
		switch(io)
		{
		case 0x00: return 0xCF;
		case 0x04: return static_cast<uint8>(m_time >> 8);
		case 0x05:
			{
				const uint64 left = (m_nextPlay > m_time) ? m_nextPlay - m_time : 0;
				return m_byTimer ? static_cast<uint8>(255 - left * (256 - m_io[6]) / PlayPeriod()) : 0;
			}
		case 0x0F: return 0xE1;
		case 0x41: return (m_time % 456) < 80 ? 0x82 : (m_time % 456) < 252 ? 0x83 : 0x80;
		case 0x44: return static_cast<uint8>((m_time % FrameCycles) / 456);
		case 0x4D: return m_doubleSpeed ? 0xFE : 0x7E;
		}
		return m_io[io];
	}

	void Store(uint16 address, uint8 value)
	{
		if(address < 0x8000)
		{
			const size_t banks = m_rom.size() / 0x4000;
			if(address >= 0x3000 && address < 0x4000 && banks > 256)
				m_bankHigh = value & 1;
			else if(address >= 0x2000 && address < 0x4000)
				m_bankLow = value;
			else
				return;
			const size_t bank = (static_cast<size_t>(m_bankHigh) << 8 | m_bankLow) % banks;
			m_bank = bank ? bank : 1;
			return;
		}
		if(address < 0xFF00)
		{
			m_ram[(address >= 0xE000 && address < 0xFE00) ? address - 0x2000 : address] = value;
			return;
		}
		const uint8 io = static_cast<uint8>(address);
		m_io[io] = value;
		if(io >= 0x10 && io < 0x40)
			SetSound(io - 0x10, value);
		// Темп драйвер меняет, переставляя таймер.
		if((io == 0x06 || io == 0x07) && m_byTimer)
			m_nextPlay = std::min(m_nextPlay, m_time + PlayPeriod());
	}

	uint8 Fetch() { return Read(m_pc++); }
	uint16 Fetch16() { const uint8 low = Fetch(); return static_cast<uint16>(low | (Fetch() << 8)); }
	void Push(uint16 value) { Store(--m_sp, static_cast<uint8>(value >> 8)); Store(--m_sp, static_cast<uint8>(value)); }
	uint16 Pop() { const uint8 low = Read(m_sp++); return static_cast<uint16>(low | (Read(m_sp++) << 8)); }

	uint16 BC() const { return static_cast<uint16>(m_r[0] << 8 | m_r[1]); }
	uint16 DE() const { return static_cast<uint16>(m_r[2] << 8 | m_r[3]); }
	uint16 HL() const { return static_cast<uint16>(m_r[4] << 8 | m_r[5]); }
	uint16 Pair(uint8 p) const { return (p == 3) ? m_sp : static_cast<uint16>(m_r[p * 2] << 8 | m_r[p * 2 + 1]); }
	void SetPair(uint8 p, uint16 value)
	{
		if(p == 3)
		{
			m_sp = value;
			return;
		}
		m_r[p * 2] = static_cast<uint8>(value >> 8);
		m_r[p * 2 + 1] = static_cast<uint8>(value);
	}
	// Операнды по номеру: B C D E H L (HL) A
	uint8 Get(uint8 r) { return (r == 6) ? Read(HL()) : (r == 7) ? m_a : m_r[r]; }
	void Set(uint8 r, uint8 value)
	{
		if(r == 6)
			Store(HL(), value);
		else if(r == 7)
			m_a = value;
		else
			m_r[r] = value;
	}
	bool Condition(uint8 c) const
	{
		const bool set = (m_f & ((c & 2) ? FlagC : FlagZ)) != 0;
		return (c & 1) ? set : !set;
	}

	void Arithmetic(uint8 op, uint8 value)
	{
		const int carry = (m_f & FlagC) ? 1 : 0;
		int result = 0;
		switch(op)
		{
		case 0: case 1:
			{
				const int in = (op == 1) ? carry : 0;
				result = m_a + value + in;
				m_f = (((m_a & 15) + (value & 15) + in > 15) ? FlagH : 0) | ((result > 255) ? FlagC : 0);
				m_a = static_cast<uint8>(result);
				break;
			}
		case 2: case 3: case 7:
			{
				const int in = (op == 3) ? carry : 0;
				result = m_a - value - in;
				m_f = FlagN | (((m_a & 15) - (value & 15) - in < 0) ? FlagH : 0) | ((result < 0) ? FlagC : 0);
				if(op == 7)
				{
					m_f |= static_cast<uint8>(result) ? 0 : FlagZ;
					return;
				}
				m_a = static_cast<uint8>(result);
				break;
			}
		case 4: m_a &= value; m_f = FlagH; break;
		case 5: m_a ^= value; m_f = 0; break;
		case 6: m_a |= value; m_f = 0; break;
		}
		m_f |= m_a ? 0 : FlagZ;
	}

	uint8 Shift(uint8 op, uint8 value)
	{
		const uint8 carry = (m_f & FlagC) ? 1 : 0;
		uint8 out = 0, result = 0;
		switch(op)
		{
		case 0: out = value >> 7; result = static_cast<uint8>(value << 1 | out); break;
		case 1: out = value & 1; result = static_cast<uint8>(value >> 1 | out << 7); break;
		case 2: out = value >> 7; result = static_cast<uint8>(value << 1 | carry); break;
		case 3: out = value & 1; result = static_cast<uint8>(value >> 1 | carry << 7); break;
		case 4: out = value >> 7; result = static_cast<uint8>(value << 1); break;
		case 5: out = value & 1; result = static_cast<uint8>(value >> 1 | (value & 0x80)); break;
		case 6: result = static_cast<uint8>(value << 4 | value >> 4); break;
		case 7: out = value & 1; result = value >> 1; break;
		}
		m_f = (result ? 0 : FlagZ) | (out ? FlagC : 0);
		return result;
	}

	// Одна команда; возвращает машинные циклы.
	uint32 Execute()
	{
		static constexpr uint8 Low[0x40] = {
			1, 3, 2, 2, 1, 1, 2, 1, 5, 2, 2, 2, 1, 1, 2, 1,
			1, 3, 2, 2, 1, 1, 2, 1, 3, 2, 2, 2, 1, 1, 2, 1,
			2, 3, 2, 2, 1, 1, 2, 1, 2, 2, 2, 2, 1, 1, 2, 1,
			2, 3, 2, 2, 3, 3, 3, 1, 2, 2, 2, 2, 1, 1, 2, 1};
		static constexpr uint8 High[0x40] = {
			2, 3, 3, 4, 3, 4, 2, 4, 2, 4, 3, 0, 3, 6, 2, 4,
			2, 3, 3, 1, 3, 4, 2, 4, 2, 4, 3, 1, 3, 1, 2, 4,
			3, 3, 2, 1, 1, 4, 2, 4, 4, 1, 4, 1, 1, 1, 2, 4,
			3, 3, 2, 1, 1, 4, 2, 4, 3, 2, 4, 1, 1, 1, 2, 4};
		const uint8 op = Fetch(), y = (op >> 3) & 7, z = op & 7;
		if(op >= 0x40 && op < 0x80)
		{
			if(op == 0x76)
			{
				m_halted = true;
				return 1;
			}
			Set(y, Get(z));
			return (y == 6 || z == 6) ? 2 : 1;
		}
		if(op >= 0x80 && op < 0xC0)
		{
			Arithmetic(y, Get(z));
			return (z == 6) ? 2 : 1;
		}
		if(op < 0x40)
			return Low[op] + ExecuteLow(op, y, z);
		if(op == 0xCB)
		{
			const uint8 sub = Fetch(), bit = (sub >> 3) & 7, r = sub & 7;
			const uint8 value = Get(r);
			switch(sub >> 6)
			{
			case 0: Set(r, Shift(bit, value)); break;
			case 1:
				m_f = (m_f & FlagC) | FlagH | ((value & (1 << bit)) ? 0 : FlagZ);
				return (r == 6) ? 3 : 2;
			case 2: Set(r, static_cast<uint8>(value & ~(1 << bit))); break;
			case 3: Set(r, static_cast<uint8>(value | (1 << bit))); break;
			}
			return (r == 6) ? 4 : 2;
		}
		return High[op - 0xC0] + ExecuteHigh(op, y, z);
	}

	uint32 ExecuteLow(uint8 op, uint8 y, uint8 z)
	{
		const uint8 p = y >> 1;
		switch(z)
		{
		case 0:
			if(op == 0x08)
			{
				const uint16 to = Fetch16();
				Store(to, static_cast<uint8>(m_sp));
				Store(to + 1, static_cast<uint8>(m_sp >> 8));
			} else if(op == 0x10)
			{
				// STOP: в файле музыки — только переключение скорости
				Fetch();
			} else if(op >= 0x18)
			{
				const int8 by = static_cast<int8>(Fetch());
				if(op != 0x18 && !Condition(y & 3))
					return 0;
				m_pc = static_cast<uint16>(m_pc + by);
				return (op == 0x18) ? 0 : 1;
			}
			break;
		case 1:
			if(!(y & 1))
			{
				SetPair(p, Fetch16());
			} else
			{
				const uint32 hl = HL(), add = Pair(p);
				m_f = (m_f & FlagZ) | (((hl & 0xFFF) + (add & 0xFFF) > 0xFFF) ? FlagH : 0) | ((hl + add > 0xFFFF) ? FlagC : 0);
				SetPair(2, static_cast<uint16>(hl + add));
			}
			break;
		case 2:
			{
				const uint16 at = (p == 0) ? BC() : (p == 1) ? DE() : HL();
				if(y & 1)
					m_a = Read(at);
				else
					Store(at, m_a);
				if(p == 2)
					SetPair(2, at + 1);
				else if(p == 3)
					SetPair(2, at - 1);
				break;
			}
		case 3: SetPair(p, static_cast<uint16>(Pair(p) + ((y & 1) ? -1 : 1))); break;
		case 4:
			{
				const uint8 value = static_cast<uint8>(Get(y) + 1);
				Set(y, value);
				m_f = (m_f & FlagC) | (value ? 0 : FlagZ) | ((value & 15) ? 0 : FlagH);
				break;
			}
		case 5:
			{
				const uint8 value = static_cast<uint8>(Get(y) - 1);
				Set(y, value);
				m_f = (m_f & FlagC) | FlagN | (value ? 0 : FlagZ) | (((value & 15) == 15) ? FlagH : 0);
				break;
			}
		case 6: Set(y, Fetch()); break;
		case 7:
			switch(y)
			{
			case 0: case 1: case 2: case 3:
				m_a = Shift(y, m_a);
				m_f &= FlagC;
				break;
			case 4:
				{
					uint8 fix = 0;
					bool carry = (m_f & FlagC) != 0;
					if((m_f & FlagH) || (!(m_f & FlagN) && (m_a & 15) > 9))
						fix |= 0x06;
					if(carry || (!(m_f & FlagN) && m_a > 0x99))
					{
						fix |= 0x60;
						carry = true;
					}
					m_a = static_cast<uint8>((m_f & FlagN) ? m_a - fix : m_a + fix);
					m_f = (m_f & FlagN) | (m_a ? 0 : FlagZ) | (carry ? FlagC : 0);
					break;
				}
			case 5: m_a = static_cast<uint8>(~m_a); m_f |= FlagN | FlagH; break;
			case 6: m_f = (m_f & FlagZ) | FlagC; break;
			case 7: m_f = (m_f & (FlagZ | FlagC)) ^ FlagC; break;
			}
			break;
		}
		return 0;
	}

	uint32 ExecuteHigh(uint8 op, uint8 y, uint8 z)
	{
		const uint8 p = (y >> 1) & 3;
		const auto withStack = [&]()
		{
			const uint8 by = Fetch();
			m_f = (((m_sp & 15) + (by & 15) > 15) ? FlagH : 0) | (((m_sp & 255) + by > 255) ? FlagC : 0);
			return static_cast<uint16>(m_sp + static_cast<int8>(by));
		};
		switch(op)
		{
		case 0xE0: Store(0xFF00 | Fetch(), m_a); return 0;
		case 0xF0: m_a = Read(0xFF00 | Fetch()); return 0;
		case 0xE2: Store(0xFF00 | m_r[1], m_a); return 0;
		case 0xF2: m_a = Read(0xFF00 | m_r[1]); return 0;
		case 0xEA: Store(Fetch16(), m_a); return 0;
		case 0xFA: m_a = Read(Fetch16()); return 0;
		case 0xE8: m_sp = withStack(); return 0;
		case 0xF8: SetPair(2, withStack()); return 0;
		case 0xF9: m_sp = HL(); return 0;
		case 0xE9: m_pc = HL(); return 0;
		case 0xC3: m_pc = Fetch16(); return 0;
		case 0xC9: m_pc = Pop(); return 0;
		case 0xD9: m_pc = Pop(); m_interrupts = true; return 0;
		case 0xF3: m_interrupts = false; return 0;
		case 0xFB: m_interrupts = true; return 0;
		case 0xCD: { const uint16 to = Fetch16(); Push(m_pc); m_pc = to; return 0; }
		case 0xF1: { const uint16 value = Pop(); m_a = static_cast<uint8>(value >> 8); m_f = value & 0xF0; return 0; }
		case 0xF5: Push(static_cast<uint16>(m_a << 8 | m_f)); return 0;
		}
		switch(z)
		{
		case 0:
			if(y < 4 && Condition(y))
			{
				m_pc = Pop();
				return 3;
			}
			return 0;
		case 1: SetPair(p, Pop()); return 0;
		case 2:
			if(const uint16 to = Fetch16(); Condition(y & 3))
			{
				m_pc = to;
				return 1;
			}
			return 0;
		case 4:
			if(y < 4)
			{
				if(const uint16 to = Fetch16(); Condition(y))
				{
					Push(m_pc);
					m_pc = to;
					return 3;
				}
				return 0;
			}
			break;
		case 5:
			if(!(y & 1))
			{
				Push(Pair(p));
				return 0;
			}
			break;
		case 6: Arithmetic(y, Fetch()); return 0;
		case 7: Push(m_pc); m_pc = y * 8; return 0;
		}
		m_stuck = true;  // такой команды нет, процессор останавливается
		return 0;
	}

	const Header m_header;
	std::vector<uint8> m_rom;
	std::array<uint8, 0x10000> m_ram{};
	std::array<uint8, 0x100> m_io{};
	std::vector<Write> m_writes;
	SoundState m_sound;
	std::array<uint8, 6> m_r{};  // B C D E H L
	uint8 m_a = 0, m_f = 0;
	uint16 m_pc = 0, m_sp = 0;
	size_t m_bank = 1;
	uint8 m_bankLow = 1, m_bankHigh = 0;
	uint64 m_time = 0, m_nextPlay = 0, m_nextStep = 8192;
	bool m_interrupts = false, m_halted = false, m_inInit = false, m_stuck = false;
	bool m_doubleSpeed = false, m_byTimer = false;
};


struct Track
{
	std::vector<Write> writes;
	uint64 length = 0, loopStart = 0;  // такты
	size_t loopWrite = 0;              // с какой записи начинается повтор
	bool loops = false, audible = false;

	double Seconds() const { return static_cast<double>(length) / Clock; }
};


// Наименьший повтор, который тянется до конца записей: {начало, период} в вызовах play.
inline std::pair<size_t, size_t> FindRepeat(const std::vector<uint64> &calls, size_t least)
{
	const size_t n = calls.size();
	std::vector<uint32> prefix(n + 1, 0);
	const auto at = [&](size_t i) { return calls[n - 1 - i]; };
	std::pair<size_t, size_t> best{0, 0};
	for(size_t i = 1, k = 0; i < n; i++)
	{
		while(k && at(i) != at(k))
			k = prefix[k];
		if(at(i) == at(k))
			k++;
		prefix[i + 1] = static_cast<uint32>(k);
		const size_t length = i + 1, period = length - k;
		if(length >= period * 2 && k >= least)
			best = {n - length, period};
	}
	return best;
}


// Повтор по нотам: у многих драйверов вибрато и шум идут сами по себе, и записи второго
// круга отличаются, а ноты те же. Возвращает {начало, период} в вызовах play.
inline std::pair<size_t, size_t> FindMelodyRepeat(const std::vector<Write> &writes, const std::vector<size_t> &firstWrite, double callsPerSecond)
{
	// Шаг сравнения — около кадра, даже если драйвер вызывается чаще.
	const size_t calls = firstWrite.size() - 1, group = std::max<size_t>(1, static_cast<size_t>(callsPerSecond / 60.0 + 0.5));
	const size_t frames = calls / group;
	const size_t second = std::max<size_t>(1, static_cast<size_t>(callsPerSecond / group));
	if(frames < second * 20)
		return {0, 0};
	struct Note
	{
		uint32 frame;
		uint64 key;
	};
	std::vector<Note> notes;
	std::vector<uint64> exact(frames, 0), around(frames, 0);
	{
		std::array<uint8, 0x30> regs{};
		std::array<int, 4> pitch{-1, -1, -1, -1};
		for(size_t i = 0; i < firstWrite[0]; i++)
			regs[writes[i].reg] = writes[i].value;
		for(size_t frame = 0; frame < frames; frame++)
		{
			for(size_t i = firstWrite[frame * group]; i < firstWrite[(frame + 1) * group]; i++)
			{
				const uint8 reg = writes[i].reg, value = writes[i].value;
				regs[reg] = value;
				if(reg >= 0x14 || reg % 5 < 3)
					continue;
				const uint8 ch = reg / 5;
				const bool strike = (reg % 5 == 4) && (value & 0x80);
				if(reg % 5 == 3 && ch < 3)
					continue;  // младший байт высоты: старший придёт следом
				int now = regs[18];
				if(ch < 3)
					now = static_cast<int>(12.0 * std::log2(2048.0 / (2048 - (((regs[ch * 5 + 4] & 7) << 8) | regs[ch * 5 + 3]))) + 0.5);
				if(!strike && (ch == 3 || std::abs(now - pitch[ch]) < 2))
					continue;
				pitch[ch] = now;
				const uint64 key = uint64(1) << ((ch * 23 + now * 5) & 63);
				if(exact[frame] & key)
					continue;
				exact[frame] |= key;
				notes.push_back({static_cast<uint32>(frame), key});
			}
		}
		for(size_t frame = 0; frame < frames; frame++)
			around[frame] = exact[frame] | (frame ? exact[frame - 1] : 0) | (frame + 1 < frames ? exact[frame + 1] : 0);
	}
	if(notes.size() < 16)
		return {0, 0};
	const auto score = [&](size_t period, const std::vector<uint64> &where)
	{
		const auto from = std::lower_bound(notes.begin(), notes.end(), period, [](const Note &n, size_t frame) { return n.frame < frame; });
		size_t same = 0;
		for(auto n = from; n != notes.end(); ++n)
			same += (where[n->frame - period] & n->key) != 0;
		return (notes.end() - from >= 8) ? static_cast<double>(same) / (notes.end() - from) : 0.0;
	};
	std::vector<double> scores(frames / 2 + 2, 0.0);
	double best = 0.0;
	for(size_t period = second; period <= frames / 2; period++)
	{
		scores[period] = score(period, around);
		best = std::max(best, scores[period]);
	}
	for(size_t period = second + 1; period < frames / 2; period++)
	{
		if(scores[period] < std::max(0.4, best * 0.6) || scores[period] < scores[period - 1] || scores[period] < scores[period + 1])
			continue;
		size_t precise = period;
		for(const size_t other : {period - 1, period + 1})
			if(score(other, exact) > score(precise, exact))
				precise = other;
		// От конца назад, пока ноты совпадают: где перестали — там вступление.
		constexpr size_t Window = 12;
		size_t same = 0, seen = 0, start = frames - precise;
		std::array<bool, Window> last{};
		size_t recent = 0;
		for(auto n = notes.rbegin(); n != notes.rend() && n->frame >= precise; ++n)
		{
			const bool match = (around[n->frame - precise] & n->key) != 0;
			recent += match;
			recent -= (seen >= Window && last[seen % Window]) ? 1 : 0;
			last[seen % Window] = match;
			seen++;
			same += match;
			if(seen >= Window && recent * 3 < Window * 2)
				break;
			if(match)
				start = n->frame - precise;
		}
		const size_t covered = frames - start;
		if(same * 10 >= seen * 8 && covered >= std::max(precise * 2, second * 30))
			return {start * group, precise * group};
	}
	return {0, 0};
}


// song с нуля. Повтор ищем на всё более длинном отрезке и верим ему, когда он подтвердился на следующем.
inline Track Play(const Header &header, const uint8 *program, size_t size, uint8 song, const std::atomic<bool> *stop = nullptr)
{
	static constexpr uint32 Horizons[] = {60, 120, 180, 270, 405, 600};
	static constexpr uint32 Silence = 25, NoRepeatLength = 300;
	Track track;
	Machine machine(header, program, size);
	machine.Start(song);
	std::vector<uint64> hashes, times;  // что записал каждый вызов и когда он начался
	std::vector<size_t> firstWrite;
	uint64 lastSound = 0;
	std::pair<size_t, size_t> found{0, 0}, foundMelody{0, 0};
	bool ended = false, running = true;
	const auto &writes = machine.Writes();
	running = machine.RunCall();  // init
	times.push_back(machine.Time());
	firstWrite.push_back(writes.size());
	for(const uint32 seconds : Horizons)
	{
		while(running && !(stop && *stop) && machine.Time() < uint64(seconds) * Clock)
		{
			if(machine.Audible())
				lastSound = machine.Time();
			running = machine.RunCall();
			uint64 hash = 14695981039346656037u;
			for(size_t i = firstWrite.back(); i < writes.size(); i++)
				hash = (hash ^ (writes[i].reg << 8 | writes[i].value)) * 1099511628211u;
			hashes.push_back(hash);
			times.push_back(machine.Time());
			firstWrite.push_back(writes.size());
		}
		if(stop && *stop)
			return track;
		if(!running || lastSound + uint64(Silence) * Clock < machine.Time())
		{
			ended = true;
			break;
		}
		const auto repeat = FindRepeat(hashes, hashes.size() * 5 / seconds);
		const bool same = repeat.second && repeat == found;
		found = repeat;
		const double rate = static_cast<double>(hashes.size()) * Clock / machine.Time();
		const auto melody = FindMelodyRepeat(writes, firstWrite, rate);
		const auto close = [&](size_t a, size_t b, double seconds) { return std::abs(static_cast<double>(a) - static_cast<double>(b)) <= seconds * rate; };
		const bool sameMelody = melody.second && close(melody.second, foundMelody.second, 0.05) && close(melody.first, foundMelody.first, 2.0);
		foundMelody = melody;
		if(same || sameMelody)
			break;
	}
	track.audible = lastSound > 0;
	// Повтор, который начался лишь под конец, — случайный обрывок.
	if(found.first > hashes.size() / 2)
		found = {0, 0};
	if(foundMelody.first > hashes.size() / 2)
		foundMelody = {0, 0};
	// Точный повтор ждёт, пока совпадёт и вибрато, и бывает в несколько раз длиннее самой мелодии.
	const double ratio = foundMelody.second ? static_cast<double>(found.second) / foundMelody.second : 0.0;
	if(!found.second || (ratio > 1.5 && std::abs(ratio - std::round(ratio)) < 0.02))
		found = foundMelody.second ? foundMelody : found;
	if(ended)
	{
		track.length = std::min(lastSound + Clock / 2, machine.Time());
	} else if(found.second)
	{
		auto [start, period] = found;
		// Совсем короткий повтор — тянущаяся нота: петля не короче секунды.
		const size_t second = std::max<size_t>(1, static_cast<size_t>(hashes.size() * uint64(Clock) / machine.Time()));
		if(period < second)
			period *= (second + period - 1) / period;
		// Регистры, поставленные один раз до повтора, во втором круге могут быть другими.
		// Тогда круг начинается позже, когда они уже одинаковы.
		std::array<int, 0x30> now{}, later{};
		now.fill(-1);
		later.fill(-1);
		const auto apply = [&](std::array<int, 0x30> &regs, size_t from, size_t to)
		{
			for(size_t i = from; i < to; i++)
				regs[writes[i].reg] = writes[i].value;
		};
		apply(now, 0, firstWrite[start]);
		apply(later, 0, firstWrite[start + period]);
		size_t begin = start;
		while(now != later && begin + period + 1 < hashes.size() && begin < start + period)
		{
			apply(now, firstWrite[begin], firstWrite[begin + 1]);
			apply(later, firstWrite[begin + period], firstWrite[begin + period + 1]);
			begin++;
		}
		if(now == later)
			start = begin;
		track.loops = true;
		track.loopStart = times[start];
		track.loopWrite = firstWrite[start];
		track.length = times[start + period];
	} else
	{
		track.length = std::min(uint64(NoRepeatLength) * Clock, machine.Time());
	}
	track.writes.assign(writes.begin(), std::find_if(writes.begin(), writes.end(), [&](const Write &w) { return w.time >= track.length; }));
	return track;
}


// Журнал записей в виде VGM: его уже умеет разбирать Load_vgm.
inline std::vector<uint8> MakeVGM(const Track &track)
{
	constexpr size_t DataOffset = 0x100;
	std::vector<uint8> out(DataOffset, 0);
	const auto put32 = [&](size_t at, uint32 value)
	{
		for(int i = 0; i < 4; i++)
			out[at + i] = static_cast<uint8>(value >> (8 * i));
	};
	const auto sampleAt = [](uint64 cycles) { return cycles * 44100 / Clock; };
	uint64 now = 0;
	const auto waitUntil = [&](uint64 sample)
	{
		while(now < sample)
		{
			const uint32 wait = static_cast<uint32>(std::min<uint64>(sample - now, 65535));
			out.insert(out.end(), {uint8(0x61), static_cast<uint8>(wait), static_cast<uint8>(wait >> 8)});
			now += wait;
		}
	};
	size_t loopOffset = 0;
	for(size_t i = 0; i <= track.writes.size(); i++)
	{
		if(track.loops && i == track.loopWrite)
		{
			waitUntil(sampleAt(track.loopStart));
			loopOffset = out.size();
		}
		if(i == track.writes.size())
			break;
		waitUntil(sampleAt(track.writes[i].time));
		out.insert(out.end(), {uint8(0xB3), track.writes[i].reg, track.writes[i].value});
	}
	waitUntil(sampleAt(track.length));
	out.push_back(0x66);
	put32(0, 0x206D6756);  // "Vgm "
	put32(0x08, 0x161);
	put32(0x18, static_cast<uint32>(now));
	if(loopOffset)
	{
		put32(0x1C, static_cast<uint32>(loopOffset - 0x1C));
		put32(0x20, static_cast<uint32>(now - sampleAt(track.loopStart)));
	}
	put32(0x34, DataOffset - 0x34);
	put32(0x80, Clock);
	put32(0x04, static_cast<uint32>(out.size() - 4));
	return out;
}

}  // namespace GBS

OPENMPT_NAMESPACE_END
