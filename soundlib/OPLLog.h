/*
 * OPLLog.h
 * --------
 * Назначение: разбор записей YMF262 (OPL3), YM3812 (OPL2), YM3526 (OPL) и FM-части
 * Y8950 (OPL и голос ADPCM, его играет Load_vgm.cpp) из лога VGM.
 *
 * Драйвер пишет тембр, громкость и панораму когда до нажатия ноты, когда сразу
 * после него, поэтому голос смотрим не в момент записи, а когда закончилась вся
 * пачка. Громкость — наименьшее ослабление выходных операторов, она уходит в
 * колонку; остальные отличия уровней от тембра — отдельные значения операторов.
 * Ударные режима ритма снимаются с ядра ymfm сэмплами.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "Snd_defs.h"
#include "OPL.h"
#if MPT_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4100 4244)
#endif
#include "../include/ymfm/ymfm_opl.h"
#if MPT_COMPILER_MSVC
#pragma warning(pop)
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

enum class OPLChipType : uint8 { OPL, OPL2, OPL3, Y8950 };

struct OPLLogChip
{
	OPLChipType type = OPLChipType::OPL3;
	bool second = false;  // Второй такой же чип: у его команд старший бит кода
	uint32 clock = 0;
	int side = -1;        // Весь чип в одной стороне (две OPL2 у Sound Blaster Pro), -1 — нет

	double Rate() const { return clock / (type == OPLChipType::OPL3 ? 288.0 : 72.0); }
	const char *Name() const { return type == OPLChipType::OPL3 ? "YMF262" : type == OPLChipType::OPL2 ? "YM3812" : type == OPLChipType::Y8950 ? "Y8950" : "YM3526"; }
	bool SineOnly() const { return type == OPLChipType::OPL || type == OPLChipType::Y8950; }
};

class OPLLog
{
public:
	static constexpr uint8 MaxChips = 2, ChipVoices = 18, ChipDrums = 5;
	static constexpr uint8 Voices = MaxChips * ChipVoices, Drums = MaxChips * ChipDrums;

	enum class What : uint8 { On, Off, Cut, Change };
	struct Event
	{
		uint32 sample = 0;
		uint8 voice = 0;
		What what = What::Change;
		double hertz = 0.0;  // 0 — высота не менялась
		int patch = -1;
		int volume = -1;     // Колонка громкости 0–64, -1 — не менять
		int pan = -1;
		std::array<int8, 4> level{-1, -1, -1, -1};
	};
	struct Patch
	{
		OPLPatch first{}, second{};
		bool fourOp = false;
		uint8 chip = 0;
	};
	struct DrumEvent
	{
		uint32 sample = 0;
		uint8 drum = 0;    // Чип * 5 + ударный
		int sound = -1;    // -1 — только громкость или панорама
		int volume = -1;
		int pan = -1;
	};
	struct Depth { uint32 sample = 0; uint8 bits = 0; };  // Бит 1 — тремоло, бит 0 — вибрато

	std::vector<Event> events;
	std::vector<Patch> patches;
	std::vector<DrumEvent> drumEvents;
	std::vector<std::vector<int16>> drumSounds;
	std::vector<Depth> depths;
	std::array<bool, Voices> voiceUsed{};
	std::array<bool, Drums> drumUsed{};

	explicit OPLLog(std::vector<OPLLogChip> chips) : m_chips(std::move(chips))
	{
		for(auto &chip : m_state)
			chip.regs[0].fill(0), chip.regs[1].fill(0);
	}

	// Команда VGM: код, регистр, значение. false — не наша.
	bool Write(uint32 sample, uint8 code, uint8 reg, uint8 value)
	{
		const bool second = code >= 0xA0;
		const uint8 base = second ? static_cast<uint8>(code - 0x50) : code;
		for(uint8 i = 0; i < m_chips.size() && i < MaxChips; i++)
		{
			const auto &chip = m_chips[i];
			if(chip.second != second)
				continue;
			const bool ours = (chip.type == OPLChipType::OPL3) ? (base == 0x5E || base == 0x5F)
				: (base == (chip.type == OPLChipType::OPL2 ? 0x5A : chip.type == OPLChipType::Y8950 ? 0x5C : 0x5B));
			if(!ours)
				continue;
			Settle(sample, false);
			WriteReg(sample, i, base == 0x5F ? 1 : 0, reg, value);
			return true;
		}
		return false;
	}

	void Finish(uint32 sample)
	{
		Settle(sample, true);
		for(uint8 drum = 0; drum < Drums; drum++)
			CloseDrum(drum, sample);
	}

private:
	using Regs = std::array<std::array<uint8, 256>, 2>;
	// Записи одной пачки разнесены не дальше миллисекунды.
	static constexpr uint32 Window = 44;
	// Клавишу ударных драйвер отпускает сразу после нажатия: удар короче трёх
	// миллисекунд — затухание со скоростью отпускания с самого начала.
	static constexpr uint32 Tap = 132;

	struct Chip
	{
		Regs regs;
	};
	struct Voice
	{
		bool dirty = false, strike = false, sounding = false, released = false;
		uint32 since = 0;
		int patch = -1, volume = -1, pan = 128;
		uint8 release = 0;  // Скорость отпускания выходного оператора на момент ноты
		uint16 pitch = 0;
		std::array<int8, 4> level{-1, -1, -1, -1};
	};
	struct Drum
	{
		bool pressed = false, dirty = false, strike = false;
		uint32 since = 0, start = 0;
		int volume = -1, pan = 128;
		Regs regs{};
	};
	struct Rendered { uint32 silentAfter = 0; int sound = -1; };  // В отсчётах VGM; uint32_max — не смолк

	std::vector<OPLLogChip> m_chips;
	std::array<Chip, MaxChips> m_state;
	std::array<Voice, Voices> m_voices;
	std::array<Drum, Drums> m_drums;
	std::map<std::vector<uint8>, std::map<uint32, Rendered>> m_drumCache;
	bool m_anyDirty = false;
	uint32 m_dirtySince = 0;

	static constexpr uint8 Slot(uint8 channel, uint8 op) { return static_cast<uint8>((channel / 3) * 8 + channel % 3 + op * 3); }

	bool IsNew(uint8 chip) const { return m_chips[chip].type == OPLChipType::OPL3 && (m_state[chip].regs[1][5] & 1); }
	bool IsRhythm(uint8 chip) const { return (m_state[chip].regs[0][0xBD] & 0x20) != 0; }
	// Канал — первая половина голоса в четыре оператора.
	bool IsFourOp(uint8 chip, uint8 port, uint8 channel) const
	{
		return channel < 3 && IsNew(chip) && ((m_state[chip].regs[1][4] >> (port * 3 + channel)) & 1);
	}
	bool IsSecondHalf(uint8 chip, uint8 port, uint8 channel) const { return channel >= 3 && channel < 6 && IsFourOp(chip, port, static_cast<uint8>(channel - 3)); }

	void MarkDirty(uint32 sample)
	{
		if(!m_anyDirty)
			m_dirtySince = sample;
		m_anyDirty = true;
	}

	void TouchVoice(uint32 sample, uint8 chip, uint8 port, uint8 channel)
	{
		if(IsSecondHalf(chip, port, channel))
			channel -= 3;
		Voice &voice = m_voices[chip * ChipVoices + port * 9 + channel];
		if(!voice.dirty)
			voice.since = sample;
		voice.dirty = true;
		MarkDirty(sample);
	}

	void TouchDrums(uint32 sample, uint8 chip)
	{
		for(uint8 i = 0; i < ChipDrums; i++)
		{
			Drum &drum = m_drums[chip * ChipDrums + i];
			if(!drum.dirty)
				drum.since = sample;
			drum.dirty = true;
		}
		MarkDirty(sample);
	}

	void WriteReg(uint32 sample, uint8 chip, uint8 port, uint8 reg, uint8 value)
	{
		uint8 &stored = m_state[chip].regs[port][reg];
		const uint8 old = stored;
		if(reg >= 0xB0 && reg <= 0xB8)
		{
			const uint8 channel = reg - 0xB0;
			const uint8 index = static_cast<uint8>(chip * ChipVoices + port * 9 + channel);
			const bool drumChannel = port == 0 && channel >= 6 && IsRhythm(chip);
			if(((old ^ value) & OPL::KEYON_BIT) && !drumChannel && !IsSecondHalf(chip, port, channel))
			{
				// Прежнее состояние голоса — до смены клавиши.
				const bool tap = !(value & OPL::KEYON_BIT) && m_voices[index].strike && sample > m_voices[index].since && sample <= m_voices[index].since + Tap;
				SettleVoice(index, tap);
				stored = value;
				Voice &voice = m_voices[index];
				if(tap && voice.sounding)
				{
					voice.sounding = false;
					voice.released = true;
					return;
				}
				if(value & OPL::KEYON_BIT)
				{
					voice.strike = true;
					TouchVoice(sample, chip, port, channel);
				} else if(voice.sounding)
				{
					Event event;
					event.sample = sample;
					event.voice = index;
					event.what = What::Off;
					events.push_back(event);
					voice.sounding = false;
					voice.released = true;
				}
				return;
			}
		}
		if(port == 0 && reg == 0xBD)
		{
			const bool rhythm = (value & 0x20) != 0, before = (old & 0x20) != 0;
			const uint8 keysBefore = before ? (old & 0x1F) : 0, keys = rhythm ? (value & 0x1F) : 0;
			if(keysBefore != keys)
				SettleDrums(chip);
			stored = value;
			if(rhythm && !before)
				ReleaseRhythmChannels(sample, chip);
			for(uint8 i = 0; i < ChipDrums; i++)
			{
				const uint8 bit = static_cast<uint8>(0x10 >> i);
				const uint8 index = static_cast<uint8>(chip * ChipDrums + i);
				if((keysBefore & bit) && !(keys & bit))
				{
					CloseDrum(index, sample);
				} else if(!(keysBefore & bit) && (keys & bit))
				{
					Drum &drum = m_drums[index];
					drum.strike = drum.dirty = true;
					drum.since = sample;
					MarkDirty(sample);
				}
			}
			if((value ^ old) >> 6)
				depths.push_back({sample, static_cast<uint8>(value >> 6)});
			return;
		}
		if(port == 1 && (reg == 4 || reg == 5) && value != old && m_chips[chip].type == OPLChipType::OPL3)
		{
			// Смена режима: всё, что пишется раньше, — ещё по старому.
			for(uint8 i = 0; i < ChipVoices; i++)
				SettleVoice(static_cast<uint8>(chip * ChipVoices + i));
			stored = value;
			return;
		}
		stored = value;
		if(old == value)
			return;
		uint8 channel = 0xFF;
		if((reg >= 0xA0 && reg <= 0xA8) || (reg >= 0xB0 && reg <= 0xB8) || (reg >= 0xC0 && reg <= 0xC8))
			channel = reg & 0x0F;
		else if(((reg >= 0x20 && reg < 0xA0) || reg >= 0xE0) && (reg & 0x1F) < 0x16 && (reg & 7) < 6)
			channel = static_cast<uint8>((reg & 0x1F) / 8 * 3 + (reg & 7) % 3);
		if(channel >= 9)
			return;
		if(port == 0 && channel >= 6 && IsRhythm(chip))
			TouchDrums(sample, chip);
		else
			TouchVoice(sample, chip, port, channel);
	}

	void ReleaseRhythmChannels(uint32 sample, uint8 chip)
	{
		for(uint8 channel = 6; channel < 9; channel++)
		{
			const uint8 index = static_cast<uint8>(chip * ChipVoices + channel);
			SettleVoice(index);
			Voice &voice = m_voices[index];
			if(voice.sounding)
			{
				Event event;
				event.sample = sample;
				event.voice = index;
				event.what = What::Off;
				events.push_back(event);
			}
			voice.sounding = voice.released = false;
		}
	}

	void Settle(uint32 sample, bool force)
	{
		if(!m_anyDirty || (!force && sample <= m_dirtySince + Window))
			return;
		uint32 oldest = uint32_max;
		for(uint8 i = 0; i < Voices; i++)
		{
			if(!m_voices[i].dirty)
				continue;
			if(force || sample > m_voices[i].since + (m_voices[i].strike ? Tap : Window))
				SettleVoice(i);
			else
				oldest = std::min(oldest, m_voices[i].since);
		}
		for(uint8 i = 0; i < Drums; i++)
		{
			if(!m_drums[i].dirty)
				continue;
			if(force || sample > m_drums[i].since + Window)
				SettleDrum(i);
			else
				oldest = std::min(oldest, m_drums[i].since);
		}
		m_anyDirty = oldest != uint32_max;
		m_dirtySince = oldest;
	}

	// Колонка громкости, которая даёт голосу ровно такое ослабление (шаг 0,75 дБ).
	static int VolumeFor(uint8 attenuation)
	{
		const int value = 63 - std::min<int>(attenuation, 63);
		return value <= 32 ? value : value + 1;
	}

	int PanOf(uint8 chip, uint8 connection) const
	{
		if(m_chips[chip].side >= 0)
			return m_chips[chip].side;
		if(!IsNew(chip))
			return 128;
		switch(connection & OPL::STEREO_BITS)
		{
		case OPL::VOICE_TO_LEFT: return 0;
		case OPL::VOICE_TO_RIGHT: return 255;
		case 0: return -1;  // Не выведен никуда
		default: return 128;
		}
	}

	OPLPatch ReadPatch(uint8 chip, const std::array<uint8, 256> &r, uint8 channel) const
	{
		OPLPatch p{};
		uint8 waves = 7;
		if(m_chips[chip].SineOnly())
			waves = 0;
		else if(m_chips[chip].type == OPLChipType::OPL2)
			waves = (m_state[chip].regs[0][1] & 0x20) ? 3 : 0;
		else if(!IsNew(chip))
			waves = 3;
		for(uint8 op = 0; op < 2; op++)
		{
			const uint8 slot = Slot(channel, op);
			p[0 + op] = r[0x20 + slot];
			p[2 + op] = r[0x40 + slot];
			p[4 + op] = r[0x60 + slot];
			p[6 + op] = r[0x80 + slot];
			p[8 + op] = r[0xE0 + slot] & waves;
		}
		p[10] = r[0xC0 + channel] & 0x0F;
		p[11] = OPLFurnaceLogVolume;
		return p;
	}

	void SettleVoice(uint8 index, bool tap = false)
	{
		Voice &voice = m_voices[index];
		if(!voice.dirty)
			return;
		voice.dirty = false;
		const bool strike = std::exchange(voice.strike, false);
		const uint8 chip = index / ChipVoices, port = (index % ChipVoices) / 9, channel = (index % ChipVoices) % 9;
		if(!strike && !voice.sounding && !voice.released)
			return;
		if(IsSecondHalf(chip, port, channel))
			return;
		const auto &r = m_state[chip].regs[port];

		Patch patch;
		patch.chip = chip;
		patch.first = ReadPatch(chip, r, channel);
		patch.fourOp = IsFourOp(chip, port, channel);
		if(patch.fourOp)
			patch.second = ReadPatch(chip, r, static_cast<uint8>(channel + 3));
		const uint8 ops = patch.fourOp ? 4 : 2;
		const uint8 last = patch.fourOp ? patch.second[7] : patch.first[7];
		if(tap)
		{
			for(uint8 op = 0; op < ops; op++)
			{
				OPLPatch &half = op < 2 ? patch.first : patch.second;
				const uint8 k = op & 1, release = half[6 + k] & OPL::RELEASE_MASK;
				half[4 + k] = static_cast<uint8>((half[4 + k] & OPL::ATTACK_MASK) | release);
				half[6 + k] = static_cast<uint8>(OPL::SUSTAIN_MASK | release);
				half[k] &= static_cast<uint8>(~OPL::SUSTAIN_ON);
			}
		}
		// Какие операторы слышны (для двух операторов — бит соединения).
		uint8 outputs = (patch.first[10] & 1) ? 0x03 : 0x02;
		if(patch.fourOp)
		{
			static constexpr uint8 Outputs[4] = {0x08, 0x09, 0x0A, 0x0D};
			outputs = Outputs[(patch.first[10] & 1) | ((patch.second[10] & 1) << 1)];
		}
		const auto levelOf = [&patch](uint8 op) -> uint8 & { return (op < 2 ? patch.first : patch.second)[2 + (op & 1)]; };
		uint8 attenuation = 63;
		for(uint8 op = 0; op < ops; op++)
		{
			if(outputs & (1 << op))
				attenuation = std::min<uint8>(attenuation, levelOf(op) & 63);
		}
		std::array<int8, 4> level{-1, -1, -1, -1};
		for(uint8 op = 0; op < ops; op++)
		{
			uint8 &reg = levelOf(op);
			if(outputs & (1 << op))
				reg = static_cast<uint8>(reg - attenuation);
			level[op] = static_cast<int8>(reg & 63);
		}
		const int pan = PanOf(chip, r[0xC0 + channel]);
		const int volume = pan < 0 ? 0 : VolumeFor(attenuation);
		const uint16 pitch = static_cast<uint16>(r[0xA0 + channel] | ((r[0xB0 + channel] & 0x1F) << 8));

		Event event;
		event.sample = voice.since;
		event.voice = index;
		if(strike)
		{
			event.hertz = Hertz(chip, pitch);
			voice.sounding = event.hertz > 0.0;
			voice.released = false;
			if(!voice.sounding)
				return;
			event.what = What::On;
			event.patch = FindPatch(patch, voice.patch);
			// Уровни держатся в канале, пока не сменится инструмент.
			if(event.patch != voice.patch)
			{
				voice.patch = event.patch;
				for(uint8 op = 0; op < 4; op++)
				{
					const Patch &known = patches[event.patch];
					voice.level[op] = op < ops ? static_cast<int8>((op < 2 ? known.first : known.second)[2 + (op & 1)] & 63) : int8(-1);
				}
			}
			voice.pitch = pitch;
			voice.volume = -1;
			voice.release = last & 15;
			voiceUsed[index] = true;
		} else if(voice.sounding && pitch != voice.pitch)
		{
			event.hertz = Hertz(chip, pitch);
			voice.pitch = pitch;
		} else if(voice.released && (last & 15) >= 14 && voice.release < 14)
		{
			// Хвост оборван: отпускание сделали мгновенным.
			event.what = What::Cut;
			events.push_back(event);
			voice.released = false;
			return;
		}
		if(voice.patch < 0 || patches[voice.patch].fourOp != patch.fourOp)
			return;
		if(volume != voice.volume)
			event.volume = voice.volume = volume;
		if(pan >= 0 && pan != voice.pan)
			event.pan = voice.pan = pan;
		if(volume > 0)  // Молчащему голосу уровни не важны
		{
			for(uint8 op = 0; op < ops; op++)
			{
				if(level[op] != voice.level[op])
					event.level[op] = voice.level[op] = level[op];
			}
		}
		if(strike || event.hertz > 0.0 || event.volume >= 0 || event.pan >= 0 || event.level != std::array<int8, 4>{-1, -1, -1, -1})
			events.push_back(event);
	}

	double Hertz(uint8 chip, uint16 pitch) const
	{
		return (pitch & 0x3FF) * m_chips[chip].Rate() / std::exp2(20 - ((pitch >> 10) & 7));
	}

	// Тембр с теми же уровнями; если вариантов по уровням уже много, годится
	// любой такой же с другими — разница уйдёт в эффекты.
	int FindPatch(const Patch &patch, int current)
	{
		constexpr size_t MaxVariants = 4;
		const auto timbre = [](Patch p)
		{
			for(uint8 i = 2; i < 4; i++)
			{
				p.first[i] &= 0xC0;
				p.second[i] &= 0xC0;
			}
			return p;
		};
		const auto same = [](const Patch &a, const Patch &b) { return a.fourOp == b.fourOp && a.first == b.first && a.second == b.second; };
		const Patch bare = timbre(patch);
		size_t variants = 0;
		int similar = -1;
		for(size_t i = 0; i < patches.size(); i++)
		{
			if(same(patches[i], patch))
				return static_cast<int>(i);
			if(same(timbre(patches[i]), bare))
			{
				variants++;
				if(similar < 0 || static_cast<int>(i) == current)
					similar = static_cast<int>(i);
			}
		}
		if(variants >= MaxVariants)
			return similar;
		patches.push_back(patch);
		return static_cast<int>(patches.size() - 1);
	}

	// Ударные: 0 бочка (канал 7), 1 малый, 2 том, 3 тарелка, 4 хай-хэт (каналы 8 и 9).
	static constexpr uint8 DrumChannel[ChipDrums] = {6, 7, 8, 8, 7};
	static constexpr uint8 DrumSlot[ChipDrums] = {0x13, 0x14, 0x12, 0x15, 0x11};

	void SettleDrums(uint8 chip)
	{
		for(uint8 i = 0; i < ChipDrums; i++)
			SettleDrum(static_cast<uint8>(chip * ChipDrums + i));
	}

	void SettleDrum(uint8 index)
	{
		Drum &drum = m_drums[index];
		if(!drum.dirty)
			return;
		drum.dirty = false;
		const uint8 chip = index / ChipDrums, kind = index % ChipDrums;
		const auto &r = m_state[chip].regs[0];
		const int pan = PanOf(chip, r[0xC0 + DrumChannel[kind]]);
		const int volume = pan < 0 ? 0 : static_cast<int>(std::lround(64.0 * std::pow(10.0, -0.75 * (r[0x40 + DrumSlot[kind]] & 63) / 20.0)));
		if(std::exchange(drum.strike, false))
		{
			drum.pressed = true;
			drum.start = drum.since;
			drum.regs = m_state[chip].regs;
			drum.volume = volume;
			drumUsed[index] = true;
			DrumEvent event;
			event.sample = drum.start;
			event.drum = index;
			event.volume = volume;
			if(pan >= 0 && pan != drum.pan)
				event.pan = drum.pan = pan;
			event.sound = -2;  // Звук — когда узнаем, сколько держали клавишу
			drumEvents.push_back(event);
			return;
		}
		if(!drumUsed[index])
			return;
		DrumEvent event;
		event.sample = drum.since;
		event.drum = index;
		if(volume != drum.volume)
			event.volume = drum.volume = volume;
		if(pan >= 0 && pan != drum.pan)
			event.pan = drum.pan = pan;
		if(event.volume >= 0 || event.pan >= 0)
			drumEvents.push_back(event);
	}

	void CloseDrum(uint8 index, uint32 sample)
	{
		Drum &drum = m_drums[index];
		if(!std::exchange(drum.pressed, false))
			return;
		const int sound = DrumSound(index, std::max<uint32>(1, sample - drum.start));
		for(auto event = drumEvents.rbegin(); event != drumEvents.rend(); ++event)
		{
			if(event->drum == index && event->sound == -2)
			{
				event->sound = sound;
				break;
			}
		}
	}

	int DrumSound(uint8 index, uint32 held)
	{
		const uint8 chip = index / ChipDrums, kind = index % ChipDrums;
		const auto &r = m_drums[index].regs[0];
		// Всё, от чего зависит звук: свои операторы без громкости, высота каналов
		// и множители, из которых складывается фаза тарелки и хай-хэта.
		std::vector<uint8> key{chip, kind, static_cast<uint8>(r[0xBD] & 0xC0)};
		const auto addSlot = [&](uint8 slot, bool output)
		{
			key.insert(key.end(), {r[0x20 + slot], static_cast<uint8>(output ? (r[0x40 + slot] & 0xC0) : r[0x40 + slot]), r[0x60 + slot], r[0x80 + slot], r[0xE0 + slot]});
		};
		const auto addPitch = [&](uint8 channel) { key.insert(key.end(), {r[0xA0 + channel], static_cast<uint8>(r[0xB0 + channel] & 0x1F)}); };
		addSlot(DrumSlot[kind], true);
		addPitch(DrumChannel[kind]);
		if(kind == 0)
		{
			addSlot(0x10, false);
			key.push_back(r[0xC6] & 0x0F);
		} else if(kind != 2)
		{
			addPitch(7);
			addPitch(8);
			key.push_back(r[0x20 + 0x11] & 15);
			key.push_back(r[0x20 + 0x15] & 15);
		}
		// Клавишу держали дольше, чем звучит удар, — длина не важна.
		constexpr uint32 Step = 441;
		held = std::min<uint32>((held + Step / 2) / Step, 200) * Step;
		held = std::max(held, Step);
		auto &known = m_drumCache[key];
		if(!known.empty() && known.rbegin()->second.silentAfter <= held)
			return known.rbegin()->second.sound;
		if(const auto found = known.find(held); found != known.end())
			return found->second.sound;
		Rendered rendered;
		std::vector<int16> pcm = RenderDrum(chip, kind, r, held, rendered.silentAfter);
		for(size_t i = 0; i < drumSounds.size() && rendered.sound < 0; i++)
		{
			if(drumSounds[i] == pcm)
				rendered.sound = static_cast<int>(i);
		}
		if(rendered.sound < 0)
		{
			drumSounds.push_back(std::move(pcm));
			rendered.sound = static_cast<int>(drumSounds.size() - 1);
		}
		known[held] = rendered;
		return rendered.sound;
	}

	std::vector<int16> RenderDrum(uint8 chip, uint8 kind, const std::array<uint8, 256> &r, uint32 held, uint32 &silentAfter) const
	{
		if(m_chips[chip].type == OPLChipType::OPL3)
			return RenderDrumOn<ymfm::ymf262>(chip, kind, r, held, silentAfter);
		return RenderDrumOn<ymfm::ym3812>(chip, kind, r, held, silentAfter);
	}

	template <typename TChip>
	std::vector<int16> RenderDrumOn(uint8 chip, uint8 kind, const std::array<uint8, 256> &r, uint32 held, uint32 &silentAfter) const
	{
		ymfm::ymfm_interface host;
		auto core = std::make_unique<TChip>(host);
		core->reset();
		const auto write = [&core](uint8 reg, uint8 value) { core->write_address(reg); core->write_data(value); };
		write(0x01, 0x20);
		for(uint16 reg = 0x20; reg < 0x100; reg++)
		{
			const uint8 channel = (reg >= 0xA0 && reg < 0xE0) ? (reg & 0x0F) : static_cast<uint8>((reg & 0x1F) / 8 * 3 + (reg & 7) % 3);
			if(channel < 6 || channel > 8 || reg == 0xBD)
				continue;
			uint8 value = r[reg];
			if(reg == 0x40u + DrumSlot[kind])
				value &= 0xC0;  // Громкость удара — в колонке
			else if(reg >= 0xB0 && reg < 0xC0)
				value &= 0x1F;
			else if(m_chips[chip].SineOnly() && reg >= 0xE0)
				value = 0;
			write(static_cast<uint8>(reg), value);
		}
		const uint8 depth = r[0xBD] & 0xC0;
		write(0xBD, depth | 0x20);
		typename TChip::output_data out;
		core->generate(&out);
		write(0xBD, static_cast<uint8>(depth | 0x20 | (0x10 >> kind)));
		const double rate = m_chips[chip].Rate();
		const size_t heldLength = static_cast<size_t>(held * rate / 44100.0), maxLength = heldLength + static_cast<size_t>(rate);
		const size_t patience = static_cast<size_t>(rate / 20.0);
		std::vector<int16> pcm;
		size_t loud = 0;
		silentAfter = uint32_max;
		for(size_t i = 0; i < maxLength; i++)
		{
			if(i == heldLength)
				write(0xBD, depth | 0x20);
			core->generate(&out);
			// Полная шкала YM3812 в ymfm вдвое меньше, чем у YMF262.
			const int32 raw = m_chips[chip].type == OPLChipType::OPL3 ? out.data[0] : out.data[0] * 2;
			const int16 value = static_cast<int16>(std::clamp<int32>(raw, int16_min, int16_max));
			pcm.push_back(value);
			if(std::abs(value) > 2)
				loud = i + 1;
			else if(i > loud + patience)
				break;
		}
		if(pcm.size() < heldLength)
			silentAfter = static_cast<uint32>(loud * 44100.0 / rate) + 1;
		pcm.resize(loud);
		return pcm;
	}
};

OPENMPT_NAMESPACE_END
