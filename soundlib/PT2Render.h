/*
 * PT2Render.h
 * -----------
 * Purpose: ProTracker 2 (ZX Spectrum) module -> AY-3-8910 register log (VGM).
 * Notes  : Playback follows the ProTracker 2 player of zxtune (vitamin-caig,
 *          LGPL-3.0): note table, volume formula, sample/ornament/command
 *          semantics. One frame per 50 Hz interrupt; the module is played once
 *          (loop point from the module).
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace PT2
{

inline constexpr uint16 TABLE_PROTRACKER2[96] =
{
	0xef8, 0xe10, 0xd60, 0xc80, 0xbd8, 0xb28, 0xa88, 0x9f0, 0x960, 0x8e0, 0x858, 0x7e0,
	0x77c, 0x708, 0x6b0, 0x640, 0x5ec, 0x594, 0x544, 0x4f8, 0x4b0, 0x470, 0x42c, 0x3fd,
	0x3be, 0x384, 0x358, 0x320, 0x2f6, 0x2ca, 0x2a2, 0x27c, 0x258, 0x238, 0x216, 0x1f8,
	0x1df, 0x1c2, 0x1ac, 0x190, 0x17b, 0x165, 0x151, 0x13e, 0x12c, 0x11c, 0x10a, 0x0fc,
	0x0ef, 0x0e1, 0x0d6, 0x0c8, 0x0bd, 0x0b2, 0x0a8, 0x09f, 0x096, 0x08e, 0x085, 0x07e,
	0x077, 0x070, 0x06b, 0x064, 0x05e, 0x059, 0x054, 0x04f, 0x04b, 0x047, 0x042, 0x03f,
	0x03b, 0x038, 0x035, 0x032, 0x02f, 0x02c, 0x02a, 0x027, 0x025, 0x023, 0x021, 0x01f,
	0x01d, 0x01c, 0x01a, 0x019, 0x017, 0x016, 0x015, 0x013, 0x012, 0x011, 0x010, 0x00f
};

// Громкость PT2: канал 0–15 на уровень строки сэмпла 0–15.
inline constexpr int Volume(int volume, int level)
{
	return (volume * 17 + (volume > 7 ? 1 : 0)) * level / 256;
}

struct Cmd
{
	enum Type : uint8 { Envelope, EnvelopeOff, Gliss, GlissNote, NoGliss, NoiseAdd, Tempo };
	Type type;
	int p1 = 0, p2 = 0;
};

struct Cell
{
	bool hasEnabled = false, enabled = false;
	int note = -1, sample = -1, ornament = -1, volume = -1;
	std::vector<Cmd> cmds;
	void Add(Cmd cmd)
	{
		// Одна команда каждого вида, на прежнем месте.
		for(auto &c : cmds)
		{
			if(c.type == cmd.type)
			{
				c = cmd;
				return;
			}
		}
		cmds.push_back(cmd);
	}
	bool Has(Cmd::Type type) const
	{
		return std::any_of(cmds.begin(), cmds.end(), [&](const Cmd &c) { return c.type == type; });
	}
};

struct SampleLine
{
	int level = 0, noise = 0, vibrato = 0;
	bool toneMask = true, noiseMask = true;
};

struct Object
{
	int size = 0, loop = 0;
};

struct Module
{
	const uint8 *data = nullptr;
	size_t size = 0;

	uint8 Byte(size_t offset) const { return offset < size ? data[offset] : uint8(0); }
	uint16 LE16(size_t offset) const { return static_cast<uint16>(Byte(offset) | (Byte(offset + 1) << 8)); }
	size_t SampleOffset(int num) const { return LE16(3 + 2 * (num & 31)); }
	size_t OrnamentOffset(int num) const { return LE16(67 + 2 * (num & 15)); }
	size_t PatternsOffset() const { return LE16(99); }
	static int Tone(int halfTones) { return TABLE_PROTRACKER2[std::clamp(halfTones, 0, 95)]; }

	// Нулевое смещение — одна строка с начала файла (как у zxtune).
	Object Sample(int num) const
	{
		const size_t off = SampleOffset(num);
		if(!off)
			return {1, 0};
		const int sz = Byte(off);
		return {sz, std::min<int>(Byte(off + 1), sz)};
	}
	SampleLine Line(int num, int pos) const
	{
		const size_t off = SampleOffset(num);
		SampleLine l;
		size_t line;
		if(!off)
		{
			if(pos != 0)
				return l;
			line = 0;
		} else
		{
			if(pos < 0 || pos >= Byte(off))
				return l;
			line = off + 2 + static_cast<uint8>(pos * 3);  // 8-битное смещение
		}
		if(line + 3 > size)
			return l;
		const uint8 b0 = Byte(line), b1 = Byte(line + 1), b2 = Byte(line + 2);
		l.noiseMask = b0 & 1;
		l.toneMask = b0 & 2;
		l.noise = b0 >> 3;
		l.level = b1 >> 4;
		const int vib = ((b1 & 0x0F) << 8) | b2;
		l.vibrato = (b0 & 4) ? vib : -vib;
		return l;
	}
	Object Ornament(int num) const
	{
		const size_t off = OrnamentOffset(num);
		if(!off)
			return {1, 0};
		const int sz = Byte(off);
		return {sz, std::min<int>(Byte(off + 1), sz)};
	}
	int OrnamentLine(int num, int pos) const
	{
		const size_t off = OrnamentOffset(num);
		if(!off)
			return pos == 0 ? static_cast<int8>(Byte(0)) : 0;
		if(pos < 0 || pos >= Byte(off))
			return 0;
		return static_cast<int8>(Byte(off + 2 + static_cast<uint8>(pos)));
	}
};

// Проверка как у zxtune: темп ≥ 2, позиции < 32 до 0xFF, паттерны сразу после них.
// fileSize — длина всего файла, если в data только начало (проба формата).
inline bool IsPT2(const uint8 *data, size_t size, size_t fileSize = 0)
{
	if(!fileSize)
		fileSize = size;
	if(size < 132 || data[0] < 2 || data[1] < 1 || data[2] == 0xFF)
		return false;
	size_t end = 131;
	while(end < size && end < 131 + 256 && data[end] != 0xFF)
	{
		if(data[end] >= 32)
			return false;
		end++;
	}
	if(end >= size || data[end] != 0xFF || end == 131)
		return false;
	const size_t hdrSize = end + 1;
	const size_t patterns = data[99] | (data[100] << 8);
	if(patterns != hdrSize || patterns + 6 > fileSize || fileSize < 100)
		return false;
	for(int i = 0; i < 48; i++)
	{
		const size_t off = data[3 + 2 * i] | (data[4 + 2 * i] << 8);
		if(off >= 0x3700 || (off && off < hdrSize))
			return false;
	}
	return true;
}

inline std::vector<int> Positions(const uint8 *data, size_t size)
{
	std::vector<int> positions;
	for(size_t i = 131; i < size && data[i] != 0xFF && positions.size() < 255; i++)
		positions.push_back(data[i]);
	return positions;
}

// Ячейка канала: байты до ноты, паузы или 0x70.
inline Cell ParseCell(const Module &mod, size_t &pos, int &period)
{
	Cell cell;
	for(int guard = 0; guard < 256 && pos < mod.size; guard++)
	{
		const uint8 b = mod.Byte(pos++);
		if(b == 0x00)
			continue;
		else if(b >= 0xE1)
			cell.sample = b - 0xE0;
		else if(b == 0xE0)
		{
			cell.hasEnabled = true;
			cell.enabled = false;
			break;
		} else if(b >= 0x80)
		{
			cell.note = b - 0x80;
			cell.hasEnabled = cell.enabled = true;
			break;
		} else if(b == 0x7F)
			cell.Add({Cmd::EnvelopeOff});
		else if(b >= 0x71)
		{
			const int tone = mod.LE16(pos);
			pos += 2;
			cell.Add({Cmd::Envelope, b - 0x70, tone});
		} else if(b == 0x70)
			break;
		else if(b >= 0x60)
			cell.ornament = b - 0x60;
		else if(b >= 0x20)
			period = b - 0x20;
		else if(b >= 0x10)
			cell.volume = b - 0x10;
		else if(b == 0x0F)
			cell.Add({Cmd::Tempo, mod.Byte(pos++)});
		else if(b == 0x0E)
			cell.Add({Cmd::Gliss, 0, static_cast<int8>(mod.Byte(pos++))});
		else if(b == 0x0D)
		{
			const int step = static_cast<int8>(mod.Byte(pos++));
			pos += 2;  // предел, не нужен
			cell.Add({Cmd::GlissNote, 0, step});
		} else if(b == 0x0C)
			cell.Add({Cmd::NoGliss});
		else
			cell.Add({Cmd::NoiseAdd, 0, static_cast<int8>(mod.Byte(pos++))});
	}
	return cell;
}

constexpr int Limiter = -1;

struct Channel
{
	bool enabled = false, envelope = false;
	int note = 0, prevNote = 0;
	int sampleNum = 1, posInSample = 0, ornamentNum = 0, posInOrnament = 0;
	int volume = 15, noiseAdd = 0;
	int sliding = 0, slidingTarget = Limiter, glissade = 0;
};

struct Player
{
	const Module &mod;
	std::array<Channel, 3> chans;
	std::array<uint8, 14> regs{};
	int envType = -1;  // запись в R13 (перезапуск огибающей) в этом кадре

	explicit Player(const Module &m) : mod(m) {}

	void ApplyCell(const Cell &src, Channel &dst)
	{
		if(src.hasEnabled)
		{
			dst.enabled = src.enabled;
			if(!dst.enabled)
			{
				dst.sliding = dst.glissade = 0;
				dst.slidingTarget = Limiter;
			}
			dst.posInSample = dst.posInOrnament = 0;
		}
		if(src.note >= 0)
		{
			dst.prevNote = src.Has(Cmd::GlissNote) ? dst.prevNote : src.note;
			dst.note = src.note;
			dst.sliding = dst.glissade = 0;
			dst.slidingTarget = Limiter;
		}
		if(src.sample >= 0)
		{
			dst.sampleNum = src.sample;
			dst.posInSample = 0;
		}
		if(src.ornament >= 0)
		{
			dst.ornamentNum = src.ornament;
			dst.posInOrnament = 0;
		}
		if(src.volume >= 0)
			dst.volume = src.volume;
		for(const auto &cmd : src.cmds)
		{
			switch(cmd.type)
			{
			case Cmd::Envelope:
				envType = cmd.p1 & 15;
				regs[11] = static_cast<uint8>(cmd.p2 & 0xFF);
				regs[12] = static_cast<uint8>(cmd.p2 >> 8);
				dst.envelope = true;
				break;
			case Cmd::EnvelopeOff: dst.envelope = false; break;
			case Cmd::NoiseAdd: dst.noiseAdd = cmd.p2; break;
			case Cmd::GlissNote:
				dst.sliding = 0;
				dst.glissade = cmd.p2;
				dst.slidingTarget = dst.note;
				break;
			case Cmd::Gliss:
				dst.glissade = cmd.p2;
				dst.slidingTarget = Limiter;
				break;
			case Cmd::NoGliss: dst.glissade = 0; break;
			default: break;
			}
		}
	}

	void RenderChannel(int ch)
	{
		auto &dst = chans[ch];
		if(!dst.enabled)
		{
			regs[8 + ch] = 0;
			return;
		}
		const SampleLine line = mod.Line(dst.sampleNum, dst.posInSample);
		const Object smp = mod.Sample(dst.sampleNum), orn = mod.Ornament(dst.ornamentNum);
		const int halftones = dst.prevNote + mod.OrnamentLine(dst.ornamentNum, dst.posInOrnament);
		const int tone = (Module::Tone(halftones) + dst.sliding + line.vibrato) & 0xFFF;
		regs[ch * 2] = static_cast<uint8>(tone & 0xFF);
		regs[ch * 2 + 1] = static_cast<uint8>(tone >> 8);
		if(line.toneMask)
			regs[7] |= 1 << ch;
		regs[8 + ch] = static_cast<uint8>(std::clamp(Volume(dst.volume, line.level), 0, 15));
		if(dst.envelope)
			regs[8 + ch] |= 0x10;
		if(!line.noiseMask)
			regs[6] = static_cast<uint8>((line.noise + dst.noiseAdd) & 31);
		else
			regs[7] |= 8 << ch;

		if(dst.slidingTarget != Limiter)
		{
			const int range = Module::Tone(dst.slidingTarget) - Module::Tone(dst.prevNote);
			const int real = range - (dst.sliding + dst.glissade);
			if((dst.glissade > 0 && real <= 0) || (dst.glissade < 0 && real >= 0))
			{
				dst.note = dst.prevNote = dst.slidingTarget;
				dst.slidingTarget = Limiter;
				dst.sliding = dst.glissade = 0;
			}
		}
		dst.sliding += dst.glissade;
		if(++dst.posInSample >= smp.size)
			dst.posInSample = smp.loop;
		if(++dst.posInOrnament >= orn.size)
			dst.posInOrnament = orn.loop;
	}

	void Frame()
	{
		regs[7] = 0;
		for(int ch = 0; ch < 3; ch++)
			RenderChannel(ch);
	}
};

// Строки позиции: ячейки каналов по строкам (пропуски — пустые ячейки).
// Конец — 0x00 в первом канале, когда тот читает ячейку; не больше 64 строк.
template<typename LineFunc>
inline void ForEachLine(const Module &mod, int pattern, LineFunc onLine)
{
	const size_t patBase = mod.PatternsOffset() + pattern * 6;
	std::array<size_t, 3> chanPos;
	std::array<int, 3> skip{}, period{};
	for(int c = 0; c < 3; c++)
		chanPos[c] = mod.LE16(patBase + 2 * c);
	for(int line = 0; line < 64; line++)
	{
		if(skip[0] == 0 && (chanPos[0] >= mod.size || mod.Byte(chanPos[0]) == 0x00))
			break;
		std::array<Cell, 3> cells;
		std::array<bool, 3> parsed{};
		for(int c = 0; c < 3; c++)
		{
			if(skip[c] > 0)
			{
				skip[c]--;
				continue;
			}
			cells[c] = ParseCell(mod, chanPos[c], period[c]);
			skip[c] = period[c];
			parsed[c] = true;
		}
		if(!onLine(line, cells, parsed))
			break;
	}
}

inline std::string Title(const uint8 *data)
{
	std::string s(reinterpret_cast<const char *>(data + 101), 30);
	s.erase(std::find(s.begin(), s.end(), '\0'), s.end());
	while(!s.empty() && s.back() == ' ')
		s.pop_back();
	return s;
}

// Модуль -> VGM (AY-3-8910, 1773400 Гц, кадр 50 Гц). Пусто, если не PT2.
inline std::vector<uint8> RenderVGM(const uint8 *data, size_t size)
{
	std::vector<uint8> vgm;
	if(!IsPT2(data, size))
		return vgm;
	Module mod;
	mod.data = data;
	mod.size = size;
	const auto positions = Positions(data, size);
	if(positions.empty())
		return vgm;
	const size_t loopPosition = std::min<size_t>(data[2], positions.size() - 1);

	vgm.assign(0x100, 0);
	auto put32 = [&](size_t at, uint32 v) { for(int i = 0; i < 4; i++) vgm[at + i] = static_cast<uint8>(v >> (8 * i)); };
	vgm[0] = 'V'; vgm[1] = 'g'; vgm[2] = 'm'; vgm[3] = ' ';
	put32(0x08, 0x161);
	put32(0x24, 50);
	put32(0x34, 0x100 - 0x34);
	put32(0x74, 1773400);
	vgm[0x78] = 0;  // AY-3-8910

	Player player(mod);
	std::array<int, 14> written;
	written.fill(-1);
	int tempo = std::max(1, int(data[0]));
	uint32 totalSamples = 0, loopSamples = 0;
	size_t loopOffset = 0;
	constexpr uint32 MaxFrames = 50 * 60 * 30;  // 30 минут
	uint32 frames = 0;
	for(size_t p = 0; p < positions.size() && frames < MaxFrames; p++)
	{
		if(p == loopPosition)
		{
			loopOffset = vgm.size();
			loopSamples = totalSamples;
			written.fill(-1);  // после петли регистры пишутся заново
		}
		ForEachLine(mod, positions[p], [&](int, const std::array<Cell, 3> &cells, const std::array<bool, 3> &)
		{
			for(int c = 0; c < 3; c++)
			{
				player.ApplyCell(cells[c], player.chans[c]);
				for(const auto &cmd : cells[c].cmds)
				{
					if(cmd.type == Cmd::Tempo && cmd.p1)
						tempo = cmd.p1;
				}
			}
			for(int f = 0; f < tempo && frames < MaxFrames; f++, frames++)
			{
				player.Frame();
				for(int r = 0; r < 13; r++)  // R13 — только по команде огибающей
				{
					if(written[r] != player.regs[r])
					{
						vgm.push_back(0xA0);
						vgm.push_back(static_cast<uint8>(r));
						vgm.push_back(player.regs[r]);
						written[r] = player.regs[r];
					}
				}
				if(player.envType >= 0)
				{
					vgm.push_back(0xA0);
					vgm.push_back(13);
					vgm.push_back(static_cast<uint8>(player.envType));
					player.envType = -1;
				}
				vgm.push_back(0x63);
				totalSamples += 882;
			}
			return frames < MaxFrames;
		});
	}
	vgm.push_back(0x66);
	put32(0x04, static_cast<uint32>(vgm.size() - 4));
	put32(0x18, totalSamples);
	if(loopOffset && totalSamples > loopSamples)
	{
		put32(0x1C, static_cast<uint32>(loopOffset - 0x1C));
		put32(0x20, totalSamples - loopSamples);
	}
	return vgm;
}

}  // namespace PT2

OPENMPT_NAMESPACE_END
