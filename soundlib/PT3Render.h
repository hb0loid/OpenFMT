/*
 * PT3Render.h
 * -----------
 * Purpose: ProTracker 3 / Vortex Tracker II module -> AY-3-8910 register log (VGM).
 * Notes  : Playback follows the Vortex player of zxtune (vitamin-caig, LGPL-3.0):
 *          frequency and volume tables, sample/ornament/command semantics.
 *          The module is played once (loop point from the module), one frame
 *          per 50 Hz interrupt; the result is a VGM stream for the VGM importer.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "PT3Tables.h"

OPENMPT_NAMESPACE_BEGIN

namespace PT3
{

struct Cmd
{
	enum Type : uint8 { Gliss, GlissNote, SampleOffset, OrnamentOffset, Vibrate, SlideEnv, Envelope, EnvelopeOff, NoiseBase, Tempo };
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
		// Одна команда каждого вида; огибающая отменяет «огибающую выкл.» и наоборот.
		cmds.erase(std::remove_if(cmds.begin(), cmds.end(), [&](const Cmd &c)
		{
			return c.type == cmd.type || ((cmd.type == Cmd::Envelope || cmd.type == Cmd::EnvelopeOff) && (c.type == Cmd::Envelope || c.type == Cmd::EnvelopeOff));
		}), cmds.end());
		cmds.push_back(cmd);
	}
	bool Has(Cmd::Type type) const
	{
		return std::any_of(cmds.begin(), cmds.end(), [&](const Cmd &c) { return c.type == type; });
	}
};

struct Slider
{
	int period = 0, value = 0, counter = 0, delta = 0;
	bool Update()
	{
		if(counter > 0 && !--counter)
		{
			value += delta;
			counter = period;
			return true;
		}
		return false;
	}
	void Reset() { counter = 0; value = 0; }
};

constexpr int Limiter = -1;

struct Channel
{
	bool enabled = false, envelope = false;
	int note = 0, prevNote = 0;
	int sampleNum = 1, posInSample = 0, ornamentNum = 0, posInOrnament = 0;
	int volume = 15, volSlide = 0;
	Slider toneSlider;
	int slidingTarget = Limiter, slidingDelta = 0;
	int toneAccumulator = 0, envSliding = 0, noiseSliding = 0;
	int vibrateCounter = 0, vibrateOn = 0, vibrateOff = 0;
};

struct Module
{
	const uint8 *data = nullptr;
	size_t size = 0;
	int version = 6;
	const uint16 *table = TABLE_PROTRACKER3_3;
	const uint8 *volTable = Vol35;
	std::string title, author;
	bool vortex = false;

	uint8 Byte(size_t offset) const { return offset < size ? data[offset] : uint8(0); }
	uint16 LE16(size_t offset) const { return static_cast<uint16>(Byte(offset) | (Byte(offset + 1) << 8)); }
	size_t SampleOffset(int num) const { return LE16(105 + 2 * (num & 31)); }
	size_t OrnamentOffset(int num) const { return LE16(169 + 2 * (num & 15)); }
	int Tone(int halfTones) const { return table[std::clamp(halfTones, 0, 95)]; }
};

inline bool IsPT3(const uint8 *data, size_t size)
{
	if(size < 202)
		return false;
	const std::string id(reinterpret_cast<const char *>(data), 13);
	if(id != "ProTracker 3." && id != "Vortex Tracke")
		return false;
	const size_t patterns = data[103] | (data[104] << 8);
	return patterns >= 201 && patterns < size && data[99] < 16;
}

// Ячейка канала: разбор байтов до конца строки (как в zxtune/Vortex).
inline Cell ParseCell(const Module &mod, size_t &pos, int &period, bool &endOfPattern)
{
	Cell cell;
	std::vector<uint8> pending;
	auto sampleByte = [&](uint8 b) { return (b & 1) || b / 2 >= 32 ? 0 : b / 2; };
	for(int guard = 0; guard < 256; guard++)
	{
		const uint8 b = mod.Byte(pos++);
		if(b == 0x00)
		{
			endOfPattern = true;
			break;
		} else if(b <= 0x0F)
		{
			pending.push_back(b);
		} else if(b == 0x10)
		{
			cell.Add({Cmd::EnvelopeOff});
			cell.sample = sampleByte(mod.Byte(pos++));
		} else if(b <= 0x1F)
		{
			const int tone = (mod.Byte(pos) << 8) | mod.Byte(pos + 1);
			pos += 2;
			cell.Add({Cmd::Envelope, b - 0x10, tone});
			cell.sample = sampleByte(mod.Byte(pos++));
		} else if(b <= 0x3F)
		{
			cell.Add({Cmd::NoiseBase, b - 0x20});
		} else if(b <= 0x4F)
		{
			cell.ornament = b - 0x40;
		} else if(b <= 0xAF)
		{
			cell.note = b - 0x50;
			cell.hasEnabled = cell.enabled = true;
			break;
		} else if(b == 0xB0)
		{
			cell.Add({Cmd::EnvelopeOff});
		} else if(b == 0xB1)
		{
			period = (mod.Byte(pos++) - 1) & 0xFF;
		} else if(b <= 0xBF)
		{
			const int tone = (mod.Byte(pos) << 8) | mod.Byte(pos + 1);
			pos += 2;
			cell.Add({Cmd::Envelope, b - 0xB1, tone});
		} else if(b == 0xC0)
		{
			cell.hasEnabled = true;
			cell.enabled = false;
			break;
		} else if(b <= 0xCF)
		{
			cell.volume = b - 0xC0;
		} else if(b == 0xD0)
		{
			break;
		} else if(b <= 0xEF)
		{
			cell.sample = b - 0xD0;
		} else
		{
			cell.Add({Cmd::EnvelopeOff});
			cell.ornament = b - 0xF0;
			cell.sample = sampleByte(mod.Byte(pos++));
		}
	}
	// Параметры команд идут после ноты, в обратном порядке.
	for(auto it = pending.rbegin(); it != pending.rend(); ++it)
	{
		auto i16 = [&]() { const int v = static_cast<int16>(mod.LE16(pos)); pos += 2; return v; };
		switch(*it)
		{
		case 1:
		{
			const int p = mod.Byte(pos++);
			cell.Add({Cmd::Gliss, p, i16()});
			break;
		}
		case 2:
		{
			const int p = mod.Byte(pos++);
			pos += 2;  // предел, не нужен
			cell.Add({Cmd::GlissNote, p, i16()});
			break;
		}
		case 3: cell.Add({Cmd::SampleOffset, mod.Byte(pos++)}); break;
		case 4: cell.Add({Cmd::OrnamentOffset, mod.Byte(pos++)}); break;
		case 5:
		{
			const int on = mod.Byte(pos++);
			cell.Add({Cmd::Vibrate, on, mod.Byte(pos++)});
			break;
		}
		case 8:
		{
			const int p = mod.Byte(pos++);
			cell.Add({Cmd::SlideEnv, p, i16()});
			break;
		}
		case 9: cell.Add({Cmd::Tempo, mod.Byte(pos++)}); break;
		default: break;
		}
	}
	return cell;
}

struct Player
{
	const Module &mod;
	std::array<Channel, 3> chans;
	int envBase = 0, noiseBase = 0, noiseAddon = 0;
	Slider envSlider;
	std::array<uint8, 14> regs{};
	int envType = -1;  // запись в R13 (перезапуск огибающей) в этом кадре

	explicit Player(const Module &m) : mod(m) {}

	void ApplyCell(const Cell &src, Channel &dst)
	{
		const int prevSlide = dst.toneSlider.value;
		if(src.hasEnabled)
		{
			dst.posInSample = dst.posInOrnament = 0;
			dst.volSlide = dst.envSliding = dst.noiseSliding = 0;
			dst.toneSlider.Reset();
			dst.toneAccumulator = 0;
			dst.vibrateCounter = 0;
			dst.enabled = src.enabled;
		}
		if(src.note >= 0)
		{
			if(src.Has(Cmd::GlissNote))
			{
				if(dst.slidingTarget == Limiter)
					dst.prevNote = dst.note;
			} else
			{
				dst.prevNote = src.note;
			}
			dst.note = src.note;
		}
		if(src.sample >= 0)
			dst.sampleNum = src.sample;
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
			case Cmd::Gliss:
				dst.toneSlider.period = dst.toneSlider.counter = cmd.p1;
				dst.toneSlider.delta = cmd.p2;
				dst.slidingTarget = Limiter;
				dst.vibrateCounter = 0;
				if(dst.toneSlider.counter == 0 && mod.version >= 7)
					dst.toneSlider.counter++;
				break;
			case Cmd::GlissNote:
				dst.vibrateCounter = 0;
				dst.toneSlider.period = dst.toneSlider.counter = cmd.p1;
				dst.toneSlider.delta = std::abs(cmd.p2);
				dst.slidingTarget = dst.note;
				dst.slidingDelta = mod.Tone(dst.slidingTarget) - mod.Tone(dst.prevNote);
				if(mod.version >= 6)
					dst.toneSlider.value = prevSlide;
				if(dst.slidingDelta - dst.toneSlider.value < 0)
					dst.toneSlider.delta = -dst.toneSlider.delta;
				break;
			case Cmd::SampleOffset: dst.posInSample = cmd.p1; break;
			case Cmd::OrnamentOffset: dst.posInOrnament = cmd.p1; break;
			case Cmd::Vibrate:
				dst.vibrateCounter = dst.vibrateOn = cmd.p1;
				dst.vibrateOff = cmd.p2;
				dst.toneSlider.value = 0;
				dst.toneSlider.counter = 0;
				break;
			case Cmd::SlideEnv:
				envSlider.period = envSlider.counter = cmd.p1;
				envSlider.delta = cmd.p2;
				break;
			case Cmd::Envelope:
				envType = cmd.p1 & 0x0F;
				envBase = cmd.p2 & 0xFFFF;
				dst.envelope = true;
				envSlider.Reset();
				dst.posInOrnament = 0;
				break;
			case Cmd::EnvelopeOff:
				dst.envelope = false;
				dst.posInOrnament = 0;
				break;
			case Cmd::NoiseBase: noiseBase = cmd.p1; break;
			default: break;
			}
		}
	}

	void RenderChannel(int ch, int &envelopeAddon)
	{
		auto &dst = chans[ch];
		if(!dst.enabled)
		{
			regs[8 + ch] = 0;
			return;
		}
		// Сэмпл: строки по 4 байта, номер строки по модулю 64 (как в плеере ZX).
		const size_t smp = mod.SampleOffset(dst.sampleNum);
		const int smpLoop = mod.Byte(smp), smpSize = mod.Byte(smp + 1);
		const size_t line = smp + 2 + 4 * (dst.posInSample & 63);
		const uint8 b0 = mod.Byte(line), b1 = mod.Byte(line + 1);
		const int toneOffset = static_cast<int16>(mod.LE16(line + 2));
		const bool envMask = b0 & 1, toneMask = b1 & 0x10, keepNoiseEnv = b1 & 0x20, keepTone = b1 & 0x40, noiseMask = b1 & 0x80;
		int noiseEnvOffset = (b0 >> 1) & 31;
		if(noiseEnvOffset & 16)
			noiseEnvOffset -= 32;
		const int volSlideAddon = (b0 & 0x80) ? ((b0 & 0x40) ? 1 : -1) : 0;
		const int level = b1 & 15;
		// Орнамент: смещения в полутонах, позиция — байт.
		const size_t orn = mod.OrnamentOffset(dst.ornamentNum);
		const int ornLoop = mod.Byte(orn), ornSize = mod.Byte(orn + 1);
		const int ornValue = static_cast<int8>(mod.Byte(orn + 2 + (dst.posInOrnament & 0xFF)));

		const int toneAddon = toneOffset + dst.toneAccumulator;
		if(keepTone)
			dst.toneAccumulator = toneAddon;
		const int tone = (mod.Tone(dst.prevNote + ornValue) + dst.toneSlider.value + toneAddon) & 0xFFF;
		regs[ch * 2] = static_cast<uint8>(tone & 0xFF);
		regs[ch * 2 + 1] = static_cast<uint8>(tone >> 8);
		if(toneMask)
			regs[7] |= 1 << ch;
		dst.volSlide = std::clamp(dst.volSlide + volSlideAddon, -15, 15);
		regs[8 + ch] = mod.volTable[(dst.volume & 15) * 16 + std::clamp(dst.volSlide + level, 0, 15)];
		if(dst.envelope && !envMask)
			regs[8 + ch] |= 0x10;
		if(noiseMask)
		{
			const int envAddon = noiseEnvOffset + dst.envSliding;
			if(keepNoiseEnv)
				dst.envSliding = envAddon;
			envelopeAddon += envAddon;
			regs[7] |= 8 << ch;
		} else
		{
			noiseAddon = noiseEnvOffset + dst.noiseSliding;
			if(keepNoiseEnv)
				dst.noiseSliding = noiseAddon;
		}
		if(dst.toneSlider.Update() && dst.slidingTarget != Limiter)
		{
			if((dst.toneSlider.delta < 0 && dst.toneSlider.value <= dst.slidingDelta) || (dst.toneSlider.delta >= 0 && dst.toneSlider.value >= dst.slidingDelta))
			{
				dst.prevNote = dst.note = dst.slidingTarget;
				dst.slidingTarget = Limiter;
				dst.toneSlider.value = 0;
				dst.toneSlider.counter = 0;
			}
		}
		if(++dst.posInSample >= smpSize)
			dst.posInSample = smpLoop;
		if(++dst.posInOrnament >= ornSize)
			dst.posInOrnament = ornLoop;
	}

	void Frame()
	{
		regs[7] = 0;
		int envelopeAddon = 0;
		for(int ch = 0; ch < 3; ch++)
		{
			RenderChannel(ch, envelopeAddon);
			auto &dst = chans[ch];
			if(dst.vibrateCounter > 0 && !--dst.vibrateCounter)
			{
				dst.enabled = !dst.enabled;
				dst.vibrateCounter = dst.enabled ? dst.vibrateOn : dst.vibrateOff;
			}
		}
		regs[6] = static_cast<uint8>((noiseBase + noiseAddon) & 31);
		const int envPeriod = (envelopeAddon + envSlider.value + envBase) & 0xFFFF;
		regs[11] = static_cast<uint8>(envPeriod & 0xFF);
		regs[12] = static_cast<uint8>(envPeriod >> 8);
		envSlider.Update();
	}
};

// Модуль по данным файла: версия, таблицы громкости и нот.
inline Module LoadModule(const uint8 *data, size_t size)
{
	Module mod;
	mod.data = data;
	mod.size = size;
	const uint8 sub = data[13];
	mod.version = (sub >= '0' && sub <= '9') ? sub - '0' : 6;
	mod.vortex = data[0] == 'V';
	mod.volTable = mod.version <= 4 ? Vol33_34 : Vol35;
	mod.table = NoteTable(data[99], mod.version);
	return mod;
}

inline std::vector<int> Positions(const Module &mod)
{
	std::vector<int> positions;
	for(size_t i = 201; i < mod.size && mod.data[i] != 0xFF && positions.size() < 256; i++)
		positions.push_back(mod.data[i] / 3);
	return positions;
}

// TurboSound (два AY), как у zxtune: либо два модуля подряд с концовкой
// «PT3! размер PT3! размер 02TS», либо один модуль, где байт 98 (режим) —
// основание зеркальных паттернов второго чипа: паттерн p второго — base−1−p.
struct TurboSound
{
	size_t size1 = 0, size2 = 0;  // контейнер: длины модулей
	int mirrorBase = -1;          // один модуль: основание паттернов второго чипа
	bool Container() const { return size2 != 0; }
	bool Active() const { return Container() || mirrorBase >= 0; }
};

inline TurboSound FindTurboSound(const uint8 *data, size_t size)
{
	TurboSound ts;
	if(size >= 16 + 202 * 2)
	{
		const uint8 *f = data + size - 16;
		const size_t s1 = f[4] | (f[5] << 8), s2 = f[10] | (f[11] << 8);
		if(!std::memcmp(f, "PT3!", 4) && !std::memcmp(f + 6, "PT3!", 4) && !std::memcmp(f + 12, "02TS", 4)
		   && s1 + s2 == size - 16 && IsPT3(data, s1) && IsPT3(data + s1, s2))
		{
			ts.size1 = s1;
			ts.size2 = s2;
			return ts;
		}
	}
	if(IsPT3(data, size) && data[98] != 0x20)
	{
		const Module mod = LoadModule(data, size);
		const auto positions = Positions(mod);
		const int maxPattern = positions.empty() ? 0 : *std::max_element(positions.begin(), positions.end());
		if(data[98] > maxPattern && data[98] < maxPattern * 2)
			ts.mirrorBase = data[98];
	}
	return ts;
}

// Покадровый лог одного чипа: регистры 0–12 и запись формы огибающей.
struct FrameLog
{
	std::vector<std::array<uint8, 13>> regs;
	std::vector<int16> envType;  // -1 — формы в этом кадре нет
	size_t loopFrame = 0;
	bool hasLoop = false;
};

// Проигрывание позиций: первый чип по паттерну позиции, второй (если есть) —
// по зеркальному паттерну того же модуля. Длина строк — по первому.
inline void RenderLog(const Module &mod, int mirrorBase, FrameLog &first, FrameLog *second)
{
	const auto positions = Positions(mod);
	if(positions.empty())
		return;
	const size_t loopPosition = std::min<size_t>(mod.Byte(102), positions.size() - 1);
	Player player(mod), mirror(mod);
	int tempo = std::max(1, int(mod.Byte(100)));
	constexpr uint32 MaxFrames = 50 * 60 * 30;  // 30 минут
	uint32 frames = 0;
	for(size_t p = 0; p < positions.size() && frames < MaxFrames; p++)
	{
		if(p == loopPosition)
		{
			first.loopFrame = first.regs.size();
			first.hasLoop = true;
			if(second)
			{
				second->loopFrame = second->regs.size();
				second->hasLoop = true;
			}
		}
		struct Track
		{
			std::array<size_t, 3> chanPos;
			std::array<int, 3> skip{}, period{};
			bool ended = false;
		};
		const auto start = [&](int pattern)
		{
			Track t;
			const size_t patBase = mod.LE16(103) + pattern * 6;
			for(int c = 0; c < 3; c++)
				t.chanPos[c] = mod.LE16(patBase + 2 * c);
			return t;
		};
		const auto readLine = [&](Track &t, std::array<Cell, 3> &cells)
		{
			if(t.ended || (t.skip[0] == 0 && mod.Byte(t.chanPos[0]) == 0x00))
			{
				t.ended = true;
				return;
			}
			for(int c = 0; c < 3; c++)
			{
				if(t.skip[c] > 0)
				{
					t.skip[c]--;
					continue;
				}
				bool end = false;
				cells[c] = ParseCell(mod, t.chanPos[c], t.period[c], end);
				t.skip[c] = t.period[c];
			}
		};
		const auto apply = [&](Player &pl, const std::array<Cell, 3> &cells)
		{
			for(int c = 0; c < 3; c++)
			{
				pl.ApplyCell(cells[c], pl.chans[c]);
				for(const auto &cmd : cells[c].cmds)
				{
					if(cmd.type == Cmd::Tempo && cmd.p1)
						tempo = cmd.p1;
				}
			}
		};
		const auto record = [](Player &pl, FrameLog &log)
		{
			pl.Frame();
			std::array<uint8, 13> r;
			std::copy(pl.regs.begin(), pl.regs.begin() + 13, r.begin());
			log.regs.push_back(r);
			log.envType.push_back(static_cast<int16>(pl.envType));
			pl.envType = -1;
		};
		Track main = start(positions[p]), mirrored;
		if(second)
			mirrored = start(mirrorBase - 1 - positions[p]);
		for(int line = 0; line < 256 && frames < MaxFrames; line++)
		{
			// Конец паттерна — 0x00 в первом канале, когда тот читает ячейку.
			std::array<Cell, 3> cells, cells2;
			readLine(main, cells);
			if(main.ended)
				break;
			if(second)
				readLine(mirrored, cells2);
			if(line == 0)
				player.noiseBase = mirror.noiseBase = 0;
			apply(player, cells);
			if(second)
				apply(mirror, cells2);  // темп второго важнее, как у zxtune
			for(int f = 0; f < tempo && frames < MaxFrames; f++, frames++)
			{
				record(player, first);
				if(second)
					record(mirror, *second);
			}
		}
	}
}

// Модуль -> VGM (AY-3-8910, 1773400 Гц, кадр 50 Гц; TurboSound — два AY).
// Пусто, если не PT3.
inline std::vector<uint8> RenderVGM(const uint8 *data, size_t size, std::string &title, std::string &author, bool &vortex, int &versionOut)
{
	std::vector<uint8> vgm;
	if(!IsPT3(data, size))
		return vgm;
	const TurboSound ts = FindTurboSound(data, size);
	const Module mod = LoadModule(data, ts.Container() ? ts.size1 : size);
	auto trim = [](const uint8 *p, size_t n)
	{
		std::string s(reinterpret_cast<const char *>(p), n);
		s.erase(std::find(s.begin(), s.end(), '\0'), s.end());
		while(!s.empty() && s.back() == ' ')
			s.pop_back();
		return s;
	};
	title = trim(data + 30, 32);
	author = trim(data + 66, 32);
	vortex = mod.vortex;
	versionOut = mod.version;

	FrameLog logs[2];
	if(ts.Container())
	{
		RenderLog(mod, -1, logs[0], nullptr);
		RenderLog(LoadModule(data + ts.size1, ts.size2), -1, logs[1], nullptr);
	} else
	{
		RenderLog(mod, ts.mirrorBase, logs[0], ts.Active() ? &logs[1] : nullptr);
	}
	if(logs[0].regs.empty())
		return vgm;
	const int chips = ts.Active() ? 2 : 1;

	vgm.assign(0x100, 0);
	auto put32 = [&](size_t at, uint32 v) { for(int i = 0; i < 4; i++) vgm[at + i] = static_cast<uint8>(v >> (8 * i)); };
	vgm[0] = 'V'; vgm[1] = 'g'; vgm[2] = 'm'; vgm[3] = ' ';
	put32(0x08, 0x161);
	put32(0x24, 50);
	put32(0x34, 0x100 - 0x34);
	put32(0x74, 1773400 | (chips > 1 ? 0x40000000u : 0u));
	vgm[0x78] = 0;  // AY-3-8910

	std::array<std::array<int, 13>, 2> written;
	uint32 totalSamples = 0, loopSamples = 0;
	size_t loopOffset = 0;
	const size_t frames = logs[0].regs.size();
	for(size_t f = 0; f < frames; f++)
	{
		const bool loopHere = logs[0].hasLoop && f == logs[0].loopFrame;
		if(loopHere)
		{
			loopOffset = vgm.size();
			loopSamples = totalSamples;
		}
		if(f == 0 || loopHere)
		{
			for(auto &w : written)
				w.fill(-1);  // после петли регистры пишутся заново
		}
		for(int chip = 0; chip < chips; chip++)
		{
			const FrameLog &log = logs[chip];
			if(log.regs.empty())
				continue;
			// Второй модуль контейнера короче — крутится по своей петле.
			size_t k = f;
			if(k >= log.regs.size())
			{
				const size_t loop = log.hasLoop ? log.loopFrame : 0;
				k = loop + (f - loop) % (log.regs.size() - loop);
			}
			const uint8 high = static_cast<uint8>(chip ? 0x80 : 0x00);
			for(int r = 0; r < 13; r++)  // R13 — только по команде огибающей
			{
				if(written[chip][r] != log.regs[k][r])
				{
					vgm.push_back(0xA0);
					vgm.push_back(static_cast<uint8>(r | high));
					vgm.push_back(log.regs[k][r]);
					written[chip][r] = log.regs[k][r];
				}
			}
			if(log.envType[k] >= 0)
			{
				vgm.push_back(0xA0);
				vgm.push_back(static_cast<uint8>(13 | high));
				vgm.push_back(static_cast<uint8>(log.envType[k]));
			}
		}
		vgm.push_back(0x63);
		totalSamples += 882;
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

}  // namespace PT3

OPENMPT_NAMESPACE_END
