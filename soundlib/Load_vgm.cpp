/*
 * Load_vgm.cpp
 * ------------
 * Назначение: чтение логов VGM с Mega Drive в редактируемый модуль.
 *
 * VGM хранит не музыку, а стенограмму: записи в регистры микросхемы вперемешку
 * с паузами. Нот в файле нет, поэтому их приходится восстанавливать. У YM2612
 * нота складывается из трёх записей — старшие биты частоты с октавой (A4–A6),
 * младшие (A0–A2) и включение голоса (0x28); у SN76489 из защёлки и досылки.
 * Тембр берётся снимком регистров канала в момент включения: это ровно те
 * двадцать девять байт, из которых состоит наш патч OPN2.
 *
 * Громкость идёт отдельно от тембра: драйверы ведут уровень несущих по ходу
 * ноты, и эти записи ложатся в колонку громкости. Удары ЦАПа собираются из
 * блока сэмплов по командам перемотки потока.
 *
 * Что теряется. Плавное изменение прочих регистров в стенограмме неотличимо от
 * нарисованного вручную, поэтому скольжения и вибрато не восстанавливаются:
 * выходит модуль с верными нотами, тембрами и громкостью, но без эффектов.
 * Обратно в VGM он не выгружается — исходной стенограммы мы не храним.
 */

#include "stdafx.h"

#include <functional>
#include "Loaders.h"
#include "YM2608Rhythm.h"
#include "YM2413.h"
#include "FamiTracker.h"
#include "PT3Import.h"
#include "PT2Import.h"
#include "OPLLog.h"
#include "ChordTempo.h"
#ifdef MODPLUG_TRACKER
#include "../mptrack/TrackerSettings.h"
#endif
#include <cstdlib>
#ifdef MPT_WITH_ZLIB
#include "../common/zlib_helper.h"
#include <zlib.h>
#endif
#include <cmath>
#include <map>
#include <set>
#include <string>

OPENMPT_NAMESPACE_BEGIN

namespace
{

constexpr uint32 VgmRate = 44100;             // Время в VGM считается отсчётами 44100
constexpr size_t MaxVgmBytes = 64u * 1024u * 1024u;
constexpr uint8 FMChannels = 6, PSGChannels = 4, OPMChannels = 8;
// Голоса в событиях нумеруются по всем чипам сразу: YM2612 0-5, PSG 6-9,
// YM2151 10-17. Каналы модуля заводятся только под те чипы, что есть в файле.
constexpr uint8 OPMBase = FMChannels + PSGChannels;
// YMZ280B — восемь голосов сэмплов, идут после YM2151.
constexpr uint8 YMZChannels = 8;
constexpr uint8 YMZBase = OPMBase + OPMChannels;
// Прочие PCM-чипы: RF5C164 (Mega CD) — восемь голосов, PWM (32X) — левый и
// правый, OKIM6295 — до двух чипов по четыре голоса.
constexpr uint8 RFChannels = 8, PWMChannels = 2, OKIChannels = 8;
constexpr uint8 RFBase = YMZBase + YMZChannels;
constexpr uint8 PWMBase = RFBase + RFChannels;
constexpr uint8 OKIBase = PWMBase + PWMChannels;
// Ритм YM2608: шесть ударных из ПЗУ микросхемы, каждый на своём голосе.
constexpr uint8 RhythmChannels = 6;
constexpr uint8 RhythmBase = OKIBase + OKIChannels;
// SSG YM2608 — три голоса AY-3-8910 внутри микросхемы; голоса 4–6 — второй
// AY отдельной микросхемы (TurboSound).
constexpr uint8 SSGChannels = 6;
constexpr uint8 SSGBase = RhythmBase + RhythmChannels;
// HuC6280 (PC Engine) — шесть голосов, каждый играет своим сэмплом.
constexpr uint8 HuCChannels = 6;
constexpr uint8 HuCBase = SSGBase + SSGChannels;
// Game Boy (DMG): два импульса, волна и шум.
constexpr uint8 GBChannels = 4;
constexpr uint8 GBBase = HuCBase + HuCChannels;
// YM2413 (OPLL): девять мелодических голосов и пять ударных режима ритма.
constexpr uint8 OPLLChannels = 9, OPLLDrums = 5;
constexpr uint8 OPLLBase = GBBase + GBChannels;
constexpr uint8 OPLLDrumBase = OPLLBase + OPLLChannels;
// ADPCM-B YM2608 — один голос сэмплов из памяти платы.
constexpr uint8 ADPCMBBase = OPLLDrumBase + OPLLDrums;
// OPL3, OPL2 и OPL: до двух чипов по 18 голосов и по пять ударных.
constexpr uint8 OPLBase = ADPCMBBase + 1;
constexpr uint8 OPLDrumBase = OPLBase + OPLLog::Voices;
// Операторы канала 3 YM2612, если лог играет их порознь.
constexpr uint8 ExtChannel = 2;
constexpr uint8 ExtBase = OPLDrumBase + OPLLog::Drums;
constexpr uint8 VgmChannels = ExtBase + 4;
constexpr bool IsOPN2Voice(uint8 voice) { return voice < FMChannels || voice >= ExtBase; }
constexpr const char *YM2413ToneNames[16] =
{
	"User", "Violin", "Guitar", "Piano", "Flute", "Clarinet", "Oboe", "Trumpet",
	"Organ", "Horn", "Synthesizer", "Harpsichord", "Vibraphone", "Synth Bass", "Acoustic Bass", "Electric Guitar"
};
// Номер тембра YM2413 в событии: отдельно от тембров FM, пока инструменты не
// заведены.
constexpr int OPLLPatchTag = 1 << 24;
constexpr int OPLPatchTag = 1 << 25;
// Коды нот YM2151 (младшие 4 бита KC) идут от до-диеза, каждый четвёртый
// пропущен. -1 — кода нет.
constexpr int8 OPMKeyCode[16] = {0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1};
constexpr double MiddleC = 261.6255;

// Смещения регистров операторов внутри патча: патч перечисляет операторы в
// логическом порядке 1, 2, 3, 4, а чип раскладывает их иначе.
constexpr uint8 OperatorOffset[] = {0, 8, 4, 12};
constexpr uint8 OperatorRegister[] = {0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90};
constexpr uint8 RegisterMask[] = {0x7F, 0x7F, 0xDF, 0x9F, 0x1F, 0xFF, 0x0F};
// Какие операторы доходят до выхода при каждом из восьми алгоритмов: только
// их уровень и слышен как громкость канала.
constexpr uint8 CarrierMask[] = {0x08, 0x08, 0x08, 0x08, 0x0A, 0x0E, 0x0E, 0x0F};

struct VgmHeader
{
	uint32 version = 0;
	uint32 dataOffset = 0x40;
	uint32 totalSamples = 0;
	uint32 loopOffset = 0;
	uint32 loopSamples = 0;
	uint32 psgClock = 0;
	uint32 opn2Clock = 0;
	uint32 opmClock = 0;
	uint32 ymzClock = 0;
	uint32 rfClock = 0, pwmClock = 0, okiClock = 0;
	bool okiPin7 = false;
	bool foreignChip = false;
	// Семейство OPN: YM2608 (PC-98), YM2203 (аркады, PC-88) и YM2610 (Neo Geo).
	// FM-часть идёт голосами YM2612, тогда opn2Clock — частота этого чипа.
	enum class OPNChip : uint8 { None, YM2608, YM2203, YM2610, YM2610B };
	OPNChip opnChip = OPNChip::None;
	bool opna = false;  // Есть любой из них
	bool opnDual = false;  // Два YM2203: голоса второго — FM 4–6 и вторая SSG
	const char *OPNName() const
	{
		switch(opnChip)
		{
		case OPNChip::YM2608: return "YM2608";
		case OPNChip::YM2203: return "YM2203";
		case OPNChip::YM2610: return "YM2610";
		case OPNChip::YM2610B: return "YM2610B";
		default: return "YM2612";
		}
	}
	bool IsOPNB() const { return opnChip == OPNChip::YM2610 || opnChip == OPNChip::YM2610B; }
	// Общая громкость лога (0x7C): 2^(n/32), n от -63 до 192.
	int volumeModifier = 0;
	// Громкость SSG YM2608 из доп. заголовка (1.70), 256 — как есть.
	uint16 ssgVolume = 256;
	uint32 psgGain = ChipVolumeUnity;
	uint32 opllGain = ChipVolumeUnity;
	// NES APU (2A03). Его лог играет драйвер FamiTracker, а не голоса Mega Drive.
	uint32 nesClock = 0;
	bool nesFDS = false;
	// HuC6280 (PC Engine).
	uint32 hucClock = 0;
	// Game Boy (DMG).
	uint32 gbClock = 0;
	// YM2413 (OPLL): SMS FM, MSX-MUSIC.
	uint32 opllClock = 0;
	// YMF262, YM3812 и YM3526: AdLib, Sound Blaster, аркады.
	std::vector<OPLLogChip> oplChips;
	uint32 oplGain = ChipVolumeUnity;
	// AY-3-8910 / YM2149 отдельной микросхемой (ZX Spectrum, MSX, Amstrad).
	uint32 ayClock = 0;
	uint8 ayType = 0;
	bool ayDual = false;  // второй AY (TurboSound): регистры с битом 7
};

// Частоты прочих микросхем лежат дальше в заголовке. Если какая-то из них
// задана, файл не наш: играть его было бы обманом.
constexpr uint16 ForeignClockOffset[] = {0x38, 0x40, 0x44, 0x48, 0x4C, 0x58, 0x60, 0x80, 0x84, 0x88, 0x8C, 0x90, 0x98, 0x9C, 0xA0, 0xA4};

uint32 ReadLE32(const std::vector<uint8> &data, size_t offset)
{
	if(offset + 4 > data.size())
		return 0;
	return data[offset] | (data[offset + 1] << 8) | (data[offset + 2] << 16) | (static_cast<uint32>(data[offset + 3]) << 24);
}

bool ParseHeader(const std::vector<uint8> &data, VgmHeader &header)
{
	if(data.size() < 0x40 || data[0] != 'V' || data[1] != 'g' || data[2] != 'm' || data[3] != ' ')
		return false;
	header.version = ReadLE32(data, 8);
	header.totalSamples = ReadLE32(data, 0x18);
	header.loopOffset = ReadLE32(data, 0x1C);
	header.loopSamples = ReadLE32(data, 0x20);
	header.dataOffset = (header.version >= 0x150 && ReadLE32(data, 0x34)) ? ReadLE32(data, 0x34) + 0x34 : 0x40;
	if(header.dataOffset >= data.size())
		return false;
	const size_t headerEnd = std::min<size_t>(header.dataOffset, data.size());
	header.psgClock = ReadLE32(data, 0x0C) & 0x3FFFFFFF;
	header.opllClock = ReadLE32(data, 0x10) & 0x3FFFFFFF;
	header.opn2Clock = (0x2C + 4 <= headerEnd) ? (ReadLE32(data, 0x2C) & 0x3FFFFFFF) : 0;
	header.opmClock = (0x30 + 4 <= headerEnd) ? (ReadLE32(data, 0x30) & 0x3FFFFFFF) : 0;
	header.ymzClock = (0x68 + 4 <= headerEnd) ? (ReadLE32(data, 0x68) & 0x3FFFFFFF) : 0;
	header.rfClock = (0x6C + 4 <= headerEnd) ? (ReadLE32(data, 0x6C) & 0x3FFFFFFF) : 0;
	header.pwmClock = (0x70 + 4 <= headerEnd) ? (ReadLE32(data, 0x70) & 0x3FFFFFFF) : 0;
	header.okiClock = (0x98 + 4 <= headerEnd) ? (ReadLE32(data, 0x98) & 0x3FFFFFFF) : 0;
	header.okiPin7 = (0x98 + 4 <= headerEnd) && (ReadLE32(data, 0x98) & 0x80000000u);
	int opnChips = 0;
	for(const uint16 offset : {0x44, 0x48, 0x4C})
		opnChips += offset + 4u <= headerEnd && (ReadLE32(data, offset) & 0x3FFFFFFF);
	for(uint16 offset : ForeignClockOffset)
	{
		if(offset == 0x30 || offset == 0x68 || offset == 0x98)
			continue;  // YM2151, YMZ280B и OKIM6295 у нас есть
		if((offset == 0x44 || offset == 0x48 || offset == 0x4C) && !header.opn2Clock && opnChips <= 1)
			continue;  // Чип OPN без YM2612: его FM займёт голоса YM2612
		if(offset == 0x58)
			continue;  // Y8950: разбирается вместе с OPL
		if(offset == 0x80 || offset == 0x84 || offset == 0xA4)
			continue;  // Game Boy, NES и HuC6280: см. ниже
		if(offset + 4u <= headerEnd && (ReadLE32(data, offset) & 0x3FFFFFFF))
			header.foreignChip = true;
	}
	if(header.version >= 0x151)
	{
		static constexpr std::pair<uint8, OPLChipType> OplClocks[] = {{uint8(0x5C), OPLChipType::OPL3}, {uint8(0x50), OPLChipType::OPL2}, {uint8(0x54), OPLChipType::OPL}, {uint8(0x58), OPLChipType::Y8950}};
		for(const auto &[offset, type] : OplClocks)
		{
			const uint32 value = (offset + 4u <= headerEnd) ? ReadLE32(data, offset) : 0;
			const uint32 clock = value & 0x3FFFFFFF;
			if(!clock)
				continue;
			// Бит 30 — чипов два, бит 31 у пары YM3812 — каждый в своей стороне.
			const bool dual = (value & 0x40000000u) != 0, sides = dual && type == OPLChipType::OPL2 && (value & 0x80000000u);
			for(int second = 0; second <= (dual ? 1 : 0); second++)
			{
				if(header.oplChips.size() < OPLLog::MaxChips)
					header.oplChips.push_back({type, second != 0, clock, sides ? second * 255 : -1});
			}
		}
	}
	if(header.version >= 0x160 && 0x7C < headerEnd)
	{
		// По описанию формата: 0xC1–0xFF — отрицательные, а -63 читается как -64.
		const uint8 raw = data[0x7C];
		header.volumeModifier = (raw == 0xC1) ? -64 : (raw > 0xC0) ? raw - 256 : raw;
	}
	if(header.version >= 0x170 && 0xBC + 4 <= headerEnd)
	{
		const uint32 extraOffset = ReadLE32(data, 0xBC);
		if(extraOffset && headerEnd >= 0xBC + 12 && extraOffset <= headerEnd - 0xBC - 12)
		{
			const size_t extra = 0xBC + extraOffset;
			const uint32 extraSize = ReadLE32(data, extra);
			const uint32 volumeOffset = (extraSize >= 12) ? ReadLE32(data, extra + 8) : 0;
			if(volumeOffset && volumeOffset < headerEnd - extra - 8)
			{
				const size_t table = extra + 8 + volumeOffset;
				const size_t count = std::min<size_t>(data[table], (headerEnd - table - 1) / 4);
				bool hasPsgGain = false, hasOpllGain = false, hasOplGain = false;
				uint32 ssgGain = 256, opnGain = 256;
				for(size_t i = 0; i < count; i++)
				{
					const size_t entry = table + 1 + 4 * i;
					const uint8 chip = data[entry];
					const uint8 flags = data[entry + 1];
					const uint16 volume = static_cast<uint16>(data[entry + 2] | (data[entry + 3] << 8));
					const uint32 value = volume & 0x7FFF;
					// SSG чипов OPN и сам чип: слышно их отношение. Значение без бита 15 —
					// от громкости проигрывателя: 0x100 у FM YM2203, 0x80 у остальных.
					if(chip >= 0x86 && chip <= 0x88 && value)
						ssgGain = (volume & 0x8000) ? value : value * 2;
					else if(chip >= 0x06 && chip <= 0x08 && value && !(flags & 1))
						opnGain = (volume & 0x8000) ? value : value * ((chip == 0x06) ? 1 : 2);
					if(flags & 1)
						continue;  // Only the first instance of PSG or YM2413 is imported.
					// Bit 15 selects a relative 8.8 multiplier. Absolute values are
					// relative to the VGM player's default volume for each chip.
					if(chip == 0x00 && !hasPsgGain)
					{
						header.psgGain = (volume & 0x8000) ? value : value * ChipVolumeUnity / 0x80;
						hasPsgGain = true;
					} else if(chip == 0x01 && !hasOpllGain)
					{
						header.opllGain = (volume & 0x8000) ? value : value * ChipVolumeUnity / 0x200;
						hasOpllGain = true;
					} else if((chip == 0x09 || chip == 0x0A || chip == 0x0B || chip == 0x0C) && !hasOplGain)
					{
						header.oplGain = (volume & 0x8000) ? value : value * ChipVolumeUnity / 0x100;
						hasOplGain = true;
					}
				}
				header.ssgVolume = static_cast<uint16>(std::min(ssgGain * 256 / opnGain, 512u));
			}
		}
	}
	if(header.version >= 0x161 && 0x84 + 4 <= headerEnd)
	{
		header.nesClock = ReadLE32(data, 0x84) & 0x3FFFFFFF;
		header.nesFDS = (ReadLE32(data, 0x84) & 0x80000000u) != 0;
	}
	if(header.version >= 0x161 && 0xA4 + 4 <= headerEnd)
		header.hucClock = ReadLE32(data, 0xA4) & 0x3FFFFFFF;
	if(header.version >= 0x151 && 0x78 + 2 <= headerEnd)
	{
		header.ayClock = ReadLE32(data, 0x74) & 0x3FFFFFFF;
		header.ayDual = header.ayClock && (ReadLE32(data, 0x74) & 0x40000000u);
		header.ayType = data[0x78];
	}
	if(header.version >= 0x161 && 0x80 + 4 <= headerEnd)
		header.gbClock = ReadLE32(data, 0x80) & 0x3FFFFFFF;
	if(!header.opn2Clock && opnChips == 1)
	{
		// Предделитель YM2608 после сброса — 1/6, тогда частоты и таймеры
		// считаются по той же формуле, что у YM2612 (clock / 144). У YM2203
		// делитель вдвое меньше: он звучит как YM2608 на удвоенной частоте.
		for(const uint16 offset : {0x44, 0x48, 0x4C})
		{
			const uint32 value = (offset + 4u <= headerEnd) ? ReadLE32(data, offset) : 0;
			const uint32 clock = value & 0x3FFFFFFF;
			if(!clock)
				continue;
			header.opna = true;
			header.opn2Clock = clock;
			if(offset == 0x44)
			{
				header.opnChip = VgmHeader::OPNChip::YM2203;
				header.opn2Clock = clock * 2;
				header.opnDual = (value & 0x40000000u) != 0;
				header.ssgVolume /= header.opnDual ? 4 : 2;  // У YM2203 она вдвое тише FM; двум чипам — ещё вдвое
			} else if(offset == 0x48)
			{
				header.opnChip = VgmHeader::OPNChip::YM2608;
			} else
			{
				header.opnChip = (value & 0x80000000u) ? VgmHeader::OPNChip::YM2610B : VgmHeader::OPNChip::YM2610;
			}
		}
	}
	return header.psgClock || header.opn2Clock || header.opmClock || header.rfClock || header.pwmClock || header.okiClock || header.nesClock || header.hucClock || header.gbClock || header.ayClock || header.opllClock || !header.oplChips.empty();
}

// Длина команды VGM вместе с кодом.
size_t VgmCommandSize(const std::vector<uint8> &data, size_t pos);

// Играет ли лог операторы канала 3 порознь: своими клавишами или в особом
// режиме (регистр 0x27) своими высотами.
bool HasSplitChannel3(const std::vector<uint8> &data, size_t pos)
{
	std::array<uint8, 256> regs{};
	for(; pos + 2 < data.size() && data[pos] != 0x66; pos += std::max<size_t>(VgmCommandSize(data, pos), 1))
	{
		if(data[pos] != 0x52)
			continue;
		const uint8 reg = data[pos + 1], value = data[pos + 2];
		regs[reg] = value;
		if(reg != 0x28 || (value & 7) != ExtChannel || !(value & 0xF0))
			continue;
		if((value & 0xF0) != 0xF0)
			return true;
		for(uint8 op = 0; op < 3 && (regs[0x27] & 0xC0); op++)
		{
			if(regs[0xA8 + op] != regs[0xA2] || ((regs[0xAC + op] ^ regs[0xA6]) & 0x3F))
				return true;
		}
	}
	return false;
}

size_t VgmCommandSize(const std::vector<uint8> &data, size_t pos)
{
	const uint8 code = data[pos];
	const auto word = [&](size_t at) { return at + 1 < data.size() ? static_cast<uint32>(data[at] | (data[at + 1] << 8)) : 0u; };
	if(code == 0x67)
		return 7 + (word(pos + 3) | ((word(pos + 5) & 0x7FFF) << 16));
	if(code == 0x68)
		return 12;
	if(code == 0x90 || code == 0x91 || code == 0x95)
		return 5;
	if(code == 0x92)
		return 6;
	if(code == 0x93)
		return 11;
	if(code == 0x94 || code == 0x4F || code == 0x50 || (code >= 0x30 && code <= 0x3F))
		return 2;
	if(code >= 0xE0)
		return 5;
	if(code >= 0xC0)
		return 4;
	if(code == 0x62 || code == 0x63 || code == 0x66 || (code >= 0x70 && code <= 0x8F))
		return 1;
	return 3;
}

// До версии 1.10 у YM2612 и YM2151 не было своих полей частоты: они брали
// частоту YM2413 из 0x10. Какие микросхемы в логе на самом деле, видно по
// командам.
void ApplyOldClocks(const std::vector<uint8> &data, VgmHeader &header)
{
	if(header.version >= 0x110 || !header.opllClock)
		return;
	bool opll = false, opn2 = false, opm = false;
	for(size_t pos = header.dataOffset; pos < data.size() && data[pos] != 0x66; pos += VgmCommandSize(data, pos))
	{
		const uint8 code = data[pos];
		opll |= (code == 0x51);
		opn2 |= (code == 0x52 || code == 0x53);
		opm |= (code == 0x54);
	}
	if(opn2 && !header.opn2Clock)
		header.opn2Clock = header.opllClock;
	if(opm && !header.opmClock)
		header.opmClock = header.opllClock;
	if(!opll)
		header.opllClock = 0;
}

// FM-регистры YM2608 те же, что у YM2612, и на тех же двух портах. Их записи
// переписываются в команды YM2612 — дальше их разбирает общий путь. SSG
// (порт 0, 0x00–0x0F), ритм (0x10–0x1D), предделитель (0x2D–0x2F) и ADPCM
// (порт 1, 0x00–0x10) остаются командами YM2608.
// YM2203 и YM2610 сначала приводятся к тем же командам. У YM2203 нет ни
// панорамы (0xB4), ни LFO; FM второго чипа занимает порт 1.
// У YM2610 ADPCM-B лежит на порту 0 с 0x10, ADPCM-A — на порту 1 (0x00–0x2F),
// они остаются командами 0x58 и 0x59.
void RemapOPNA(std::vector<uint8> &data, const VgmHeader &header)
{
	constexpr uint8 Unused = 0x20;  // Такого регистра у YM2608 нет
	const bool opnb = header.IsOPNB(), opn = header.opnChip == VgmHeader::OPNChip::YM2203;
	for(size_t pos = header.dataOffset; (opnb || opn) && pos + 2 < data.size() && data[pos] != 0x66; pos += VgmCommandSize(data, pos))
	{
		uint8 &code = data[pos], &reg = data[pos + 1], &value = data[pos + 2];
		if(opn && (code == 0x55 || (code == 0xA5 && header.opnDual)))
		{
			const bool second = code == 0xA5;
			if(second && reg < 0x10)
				continue;  // Вторая SSG остаётся командой 0xA5
			code = 0x56;
			if(reg == 0x28)
				value = static_cast<uint8>((value & 0xF3) | (second ? 4 : 0));
			else if(reg >= 0xB4 || reg == 0x22)
				reg = Unused;
			else if(second && reg >= 0x30)
				code = 0x57;
			else if(second)
				reg = Unused;
		} else if(opnb && (code == 0x58 || code == 0x59))
		{
			// У YM2610 без буквы нет первого канала каждой тройки.
			const bool missing = header.opnChip == VgmHeader::OPNChip::YM2610 && ((reg == 0x28 && code == 0x58) ? !(value & 3) : (reg >= 0x30 && !(reg & 3) && !(reg >= 0xA8 && reg <= 0xAF)));
			if(missing)
				reg = Unused;
			if(reg >= 0x30 || (code == 0x58 && (reg < 0x10 || reg >= 0x20)))
				code -= 2;
		}
	}
	for(size_t pos = header.dataOffset; pos + 2 < data.size() && data[pos] != 0x66; pos += VgmCommandSize(data, pos))
	{
		const uint8 code = data[pos], reg = data[pos + 1];
		if(code != 0x56 && code != 0x57)
			continue;
		const bool fm = reg >= 0x30 || (code == 0x56 && (reg == 0x22 || (reg >= 0x24 && reg <= 0x28)));
		if(fm)
			data[pos] = static_cast<uint8>(code - 4);
	}
}

// Одно событие потока: включение или выключение голоса, смена громкости.
// Длина кадра драйвера в отсчётах по временам записей. Мера — насколько
// записи собраны в одно место кадра: 1 — все в одной точке, 0 — размазаны.
// Если чёткого кадра в логе нет, остаётся обычный.
double FindFrameLength(std::vector<uint32> times, const double nominal)
{
	std::sort(times.begin(), times.end());
	times.erase(std::unique(times.begin(), times.end()), times.end());
	if(times.size() < 100)
		return nominal;
	const double span = times.back() - times.front();
	if(span < VgmRate * 10.0)
		return nominal;
	const size_t stride = std::max<size_t>(1, times.size() / 3000);
	const auto focus = [&times, stride](const double frequency, const double until)
	{
		constexpr double TwoPi = 2.0 * 3.14159265358979323846;
		double sumSin = 0.0, sumCos = 0.0;
		uint32 count = 0;
		for(size_t i = 0; i < times.size() && times[i] - times[0] <= until; i += stride)
		{
			const double angle = TwoPi * std::fmod((times[i] - times[0]) * frequency, 1.0);
			sumSin += std::sin(angle);
			sumCos += std::cos(angle);
			count++;
		}
		return std::hypot(sumSin, sumCos) / count;
	};
	// Лучшая частота в промежутке. Почти равные пики (драйвер пишет через тик)
	// решаются в пользу ближайшего к обычному кадру.
	const auto search = [&focus, nominal](const double from, const double to, const double until)
	{
		const double step = 0.2 / until;
		double best = 0.0, frequency = 1.0 / nominal;
		std::vector<std::pair<double, double>> scores;
		for(double f = from; f <= to; f += step)
		{
			scores.emplace_back(f, focus(f, until));
			best = std::max(best, scores.back().second);
		}
		double chosen = 0.0, distance = 1.0;
		for(size_t i = 1; i + 1 < scores.size(); i++)
		{
			const auto [f, score] = scores[i];
			if(score < best - 0.03 || score < scores[i - 1].second || score < scores[i + 1].second)
				continue;
			if(const double away = std::abs(f * nominal - 1.0); away < distance)
			{
				distance = away;
				frequency = f;
				chosen = score;
			}
		}
		return std::make_pair(frequency, chosen);
	};
	const double usual = focus(1.0 / nominal, span);
	// Сначала рядом с обычным кадром по всему логу, затем широко — по первой
	// минуте, с уточнением по всему логу.
	auto [frequency, score] = search(0.997 / nominal, 1.003 / nominal, span);
	if(score < 0.85)
	{
		const double part = std::min(span, VgmRate * 60.0);
		const double coarse = search(40.0 / VgmRate, 75.0 / VgmRate, part).first;
		const auto fine = search(coarse - 0.5 / part, coarse + 0.5 / part, span);
		if(fine.second < 0.6 || usual > 0.4)
			return nominal;
		return 1.0 / fine.first;
	}
	return (score > usual + 0.03) ? 1.0 / frequency : nominal;
}

struct VgmEvent
{
	uint32 sample = 0;
	uint8 channel = 0;
	ModCommand::NOTE note = NOTE_NONE;
	uint8 volume = 0;       // 0–64, 255 — не менять
	int patch = -1;         // индекс тембра, -1 — не менять
	int pan = -1;           // 0 влево, 128 по центру, 255 вправо, -1 — не менять
	// Высота внутри ноты. legato — нота без нового удара (портаменто, которое
	// в режиме слайдов Furnace доезжает за тик), fine — подстройка канала
	// E5xx: 0x80 ровно, шаг 1/128 полутона.
	bool legato = false;
	int fine = -1;
	// Уровни (TL) модуляторов, которые голос должен держать, -1 — не важно.
	// Перед записью в паттерн отсюда остаются только отличия от того, что
	// канал уже держит: они становятся эффектами 12xx–15xx.
	std::array<int8, 4> level{-1, -1, -1, -1};
	// Режим шума в понятиях движка (бит 0 — белый, бит 1 — от третьего тона),
	// -1 — не шум.
	int8 noiseMode = -1;
	// LFO YM2612: глубина канала (AMS << 4 | FMS) и скорость чипа (0 или
	// 0x10 | скорость) посреди ноты, -1 — не менять.
	int8 lfoDepth = -1, lfoSpeed = -1;
	// Легато на затухании: клавиша уже отпущена, меняется только высота.
	bool released = false;
	// SSG: режим голоса посреди ноты (бит 0 — тон, 1 — шум, 2 — огибающая),
	// период шума и байты периода огибающей, -1 — не менять. ssgPatch — ключ
	// инструмента SSG: инструменты заводятся после разбора лога.
	int8 ssgMode = -1, ssgNoise = -1;
	int16 ssgEnvHi = -1, ssgEnvLo = -1;
	int ssgPatch = -1;
};

// Голоса микросхем в этой сборке живут по нотной шкале Furnace, где до первой
// октавы это C-4, а не C-5: импорт из Furnace переносит ноты один в один, и
// шкала досталась от него. У FM это одна октава, а голоса SN76489 звучат на
// две октавы выше своей ноты — ровно это и включает флаг furnacePitch, который
// мы ставим инструментам PSG. Проверено сравнением с эталонным рендером лога:
// без поправки FM получал вдвое более высокую частоту, а PSG звучал октавой
// ниже лога.
constexpr int FMOctave = 12, PSGOctave = 24;
// Шум стоит особняком: его тактует период третьего тона, и на периоде 1 это
// 111 кГц. В шкалу PSG такая частота не влезает — нота выходит за потолок, и
// вся шумовая партия садилась ровно на октаву ниже лога. Инструменту шума мы
// ставим флаг fastNoise, который поднимает шкалу в движке на столько же.
constexpr int NoiseOctave = PSGFastNoiseShift;

ModCommand::NOTE NoteFromFrequency(double hertz, int shift = FMOctave)
{
	if(!(hertz > 8.0) || hertz > 30000.0)
		return NOTE_NONE;
	const int note = static_cast<int>(std::lround(12.0 * std::log2(hertz / MiddleC))) + NOTE_MIDDLEC - shift;
	if(note < NOTE_MIN || note > NOTE_MAX)
		return NOTE_NONE;
	return static_cast<ModCommand::NOTE>(note);
}

// Нота с дробной частью, в той же шкале, что и NoteFromFrequency.
double ExactNote(double hertz, int shift = FMOctave)
{
	return 12.0 * std::log2(hertz / MiddleC) + static_cast<int>(NOTE_MIDDLEC) - shift;
}

// Подстройка E5xx для отклонения от ноты в полутонах (±1).
int FineFromOffset(double offset)
{
	return std::clamp(0x80 + static_cast<int>(std::lround(offset * 128.0)), 1, 0xFF);
}

ModCommand::NOTE ClampedNote(double hertz, int shift = FMOctave)
{
	if(!(hertz > 0.0))
		return NOTE_NONE;
	const int note = static_cast<int>(std::lround(12.0 * std::log2(hertz / MiddleC))) + NOTE_MIDDLEC - shift;
	return static_cast<ModCommand::NOTE>(std::clamp(note, static_cast<int>(NOTE_MIN), static_cast<int>(NOTE_MAX)));
}

// NES: лог APU становится песней FamiTracker, её играет драйвер FT с ядром
// 2A03 (тем же, что у импорта .ftm). Строка — кадр (NMI). Счётчики длины,
// линейный счётчик, огибающую и свип мы моделируем сами и пишем в узор уже
// итог кадра: ноту, громкость, скважность (Vxx) и точный период (Pxx).
struct NesSong
{
	std::vector<std::array<ModCommand, 5>> rows;
	std::vector<std::shared_ptr<const FamiTracker::DSample>> samples;
	std::array<std::array<FamiTracker::DPCMKey, 12>, 8> keys{};
	bool dpcmUsed = false;
};

NesSong ParseNES(const std::vector<uint8> &data, const VgmHeader &header)
{
	using namespace FamiTracker;
	NesSong song;
	// Записи APU со временем и блоки памяти для DPCM.
	struct Write { uint32 sample; uint8 reg, value; };
	std::vector<Write> writes;
	std::vector<uint8> memory(0x10000, 0);
	uint32 sample = 0;
	for(size_t pos = header.dataOffset; pos < data.size();)
	{
		const uint8 code = data[pos];
		if(code == 0x66)
			break;
		if(code == 0xB4 && pos + 3 <= data.size())
		{
			if(data[pos + 1] <= 0x17)
				writes.push_back({sample, data[pos + 1], data[pos + 2]});
			pos += 3;
		} else if(code == 0x67 && pos + 7 <= data.size())
		{
			const uint8 type = data[pos + 2];
			const size_t size = ReadLE32(data, pos + 3) & 0x7FFFFFFF;
			if(type == 0xC2 && size > 2 && pos + 7 + size <= data.size())
			{
				const uint16 start = static_cast<uint16>(data[pos + 7] | (data[pos + 8] << 8));
				for(size_t i = 0; i + 2 < size && start + i < memory.size(); i++)
					memory[start + i] = data[pos + 9 + i];
			}
			pos += 7 + size;
		} else if(code == 0x61 && pos + 3 <= data.size())
		{
			sample += data[pos + 1] | (data[pos + 2] << 8);
			pos += 3;
		} else if(code == 0x62 || code == 0x63)
		{
			sample += (code == 0x62) ? 735 : 882;
			pos++;
		} else if(code >= 0x70 && code <= 0x7F)
		{
			sample += (code & 15) + 1;
			pos++;
		} else
		{
			pos += std::max<size_t>(VgmCommandSize(data, pos), 1);
		}
	}
	if(writes.empty())
		return song;

	// Кадр — период NMI (29780,5 такта на NTSC). Фазу сетки берём по началам
	// пачек записей: драйвер пишет пачкой в начале кадра.
	const double frameLength = VgmRate * 29780.5 / (header.nesClock ? header.nesClock : ClockNTSC);
	double sinSum = 0.0, cosSum = 0.0;
	for(size_t i = 0; i < writes.size(); i++)
	{
		if(i > 0 && writes[i].sample - writes[i - 1].sample < frameLength / 4)
			continue;
		const double angle = 6.283185307179586 * std::fmod(writes[i].sample, frameLength) / frameLength;
		sinSum += std::sin(angle);
		cosSum += std::cos(angle);
	}
	double phase = std::atan2(sinSum, cosSum) / (6.283185307179586) * frameLength;
	if(phase < 0.0)
		phase += frameLength;
	// Окно кадра k: [phase + (k - 0,5) L, phase + (k + 0,5) L), строки с нуля.
	const double origin = phase - frameLength / 2.0 - frameLength * std::ceil((phase - frameLength / 2.0) / frameLength);
	const uint32 total = std::max(header.totalSamples, writes.back().sample + 1);
	const size_t frames = static_cast<size_t>(std::ceil((total - origin) / frameLength));
	song.rows.resize(frames);

	static constexpr uint8 LengthTable[32] = {10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14, 12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30};
	static constexpr uint16 DPCMRate[16] = {428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54};
	struct Envelope
	{
		bool start = false, loop = false, constant = false;
		uint8 period = 0, divider = 0, decay = 0;
		void Clock()
		{
			if(start)
			{
				start = false;
				decay = 15;
				divider = period;
			} else if(divider == 0)
			{
				divider = period;
				if(decay)
					decay--;
				else if(loop)
					decay = 15;
			} else
			{
				divider--;
			}
		}
		uint8 Volume() const { return constant ? period : (start ? 15 : decay); }
	};
	struct Pulse
	{
		Envelope env;
		uint8 duty = 0, length = 0;
		uint16 period = 0;
		bool sweepOn = false, sweepNegate = false, sweepReload = false;
		uint8 sweepPeriod = 0, sweepShift = 0, sweepDivider = 0;
		uint16 Target(bool first) const
		{
			const int change = period >> sweepShift;
			return static_cast<uint16>(std::max(0, sweepNegate ? period - change - (first ? 1 : 0) : period + change));
		}
		bool Muted(bool first) const { return period < 8 || (!sweepNegate && Target(first) > 0x7FF); }
	};
	std::array<Pulse, 2> pulse;
	Envelope noiseEnv;
	uint8 noiseLength = 0, noisePeriod = 0, triLength = 0, triLinear = 0, triReload = 0;
	bool noiseMode = false, triControl = false, triReloadFlag = false;
	uint16 triPeriod = 0;
	// Плеер NSF включает каналы ($4015 = $0F) ещё до лога, и не все логи
	// эту запись содержат (Castlevania её не пишет ни разу).
	uint8 enabled = 0x0F;
	uint8 dpcmRate = 0, dpcmAddress = 0, dpcmLength = 0, dac = 0;
	bool dpcmLoop = false, dpcmPlaying = false;
	double dpcmEnd = 0.0;
	int dacShown = -1;
	struct DpcmStrike { size_t frame; int key; };
	std::vector<DpcmStrike> dpcmStrikes;
	std::vector<size_t> dpcmStops;
	std::map<std::pair<uint16, uint16>, int> sampleIndex;
	std::map<std::tuple<int, uint8, bool>, int> keyIndex;

	const auto write = [&](const Write &w, size_t frame)
	{
		const uint8 v = w.value;
		if(w.reg < 8)
		{
			Pulse &p = pulse[w.reg / 4];
			switch(w.reg & 3)
			{
			case 0:
				p.duty = v >> 6;
				p.env.loop = (v & 0x20) != 0;
				p.env.constant = (v & 0x10) != 0;
				p.env.period = v & 15;
				break;
			case 1:
				p.sweepOn = (v & 0x80) != 0;
				p.sweepPeriod = (v >> 4) & 7;
				p.sweepNegate = (v & 8) != 0;
				p.sweepShift = v & 7;
				p.sweepReload = true;
				break;
			case 2:
				p.period = static_cast<uint16>((p.period & 0x700) | v);
				break;
			case 3:
				p.period = static_cast<uint16>((p.period & 0xFF) | ((v & 7) << 8));
				if(enabled & (1 << (w.reg / 4)))
					p.length = LengthTable[v >> 3];
				p.env.start = true;
				break;
			}
			return;
		}
		switch(w.reg)
		{
		case 0x08:
			triControl = (v & 0x80) != 0;
			triReload = v & 0x7F;
			break;
		case 0x0A:
			triPeriod = static_cast<uint16>((triPeriod & 0x700) | v);
			break;
		case 0x0B:
			triPeriod = static_cast<uint16>((triPeriod & 0xFF) | ((v & 7) << 8));
			if(enabled & 4)
				triLength = LengthTable[v >> 3];
			triReloadFlag = true;
			break;
		case 0x0C:
			noiseEnv.loop = (v & 0x20) != 0;
			noiseEnv.constant = (v & 0x10) != 0;
			noiseEnv.period = v & 15;
			break;
		case 0x0E:
			noiseMode = (v & 0x80) != 0;
			noisePeriod = v & 15;
			break;
		case 0x0F:
			if(enabled & 8)
				noiseLength = LengthTable[v >> 3];
			noiseEnv.start = true;
			break;
		case 0x10:
			dpcmLoop = (v & 0x40) != 0;
			dpcmRate = v & 15;
			break;
		case 0x11:
			dac = v & 0x7F;
			break;
		case 0x12:
			dpcmAddress = v;
			break;
		case 0x13:
			dpcmLength = v;
			break;
		case 0x15:
		{
			enabled = v & 0x1F;
			if(!(v & 1)) pulse[0].length = 0;
			if(!(v & 2)) pulse[1].length = 0;
			if(!(v & 4)) triLength = 0;
			if(!(v & 8)) noiseLength = 0;
			const bool idle = !dpcmPlaying || (!dpcmLoop && w.sample >= dpcmEnd);
			if(!(v & 0x10))
			{
				if(dpcmPlaying && !idle)
					dpcmStops.push_back(frame);
				dpcmPlaying = false;
			} else if(idle)
			{
				// Сэмпл: адрес $C000 + A * 64, длина L * 16 + 1 байт.
				const uint16 address = static_cast<uint16>(0xC000 + dpcmAddress * 64);
				const uint16 length = static_cast<uint16>(dpcmLength * 16 + 1);
				auto found = sampleIndex.find({address, length});
				if(found == sampleIndex.end() && song.samples.size() < MaxDPCMSamples)
				{
					auto dsample = std::make_shared<DSample>();
					dsample->name = mpt::afmt::HEX0<4>(address) + " " + mpt::afmt::val(length);
					for(uint32 i = 0; i < length; i++)
						dsample->data.push_back(memory[(address + i) & 0xFFFF]);
					// FT пишет в $4013 размер / 16, так что L * 16 + 1 байт играются ровно.
					song.samples.push_back(dsample);
					found = sampleIndex.emplace(std::make_pair(address, length), static_cast<int>(song.samples.size())).first;
				}
				if(found != sampleIndex.end())
				{
					const auto key = std::make_tuple(found->second, dpcmRate, dpcmLoop);
					auto slot = keyIndex.find(key);
					if(slot == keyIndex.end() && keyIndex.size() < 96)
						slot = keyIndex.emplace(key, static_cast<int>(keyIndex.size())).first;
					if(slot != keyIndex.end())
					{
						auto &k = song.keys[slot->second / 12][slot->second % 12];
						k.sample = static_cast<uint8>(found->second);
						k.pitch = static_cast<uint8>(dpcmRate | (dpcmLoop ? 0x80 : 0));
						dpcmStrikes.push_back({frame, slot->second});
					}
				}
				dpcmPlaying = true;
				dpcmEnd = w.sample + length * 8.0 * DPCMRate[dpcmRate] * VgmRate / ClockNTSC;
			}
			break;
		}
		}
	};
	const auto quarter = [&](bool half)
	{
		pulse[0].env.Clock();
		pulse[1].env.Clock();
		noiseEnv.Clock();
		if(triReloadFlag)
			triLinear = triReload;
		else if(triLinear)
			triLinear--;
		if(!triControl)
			triReloadFlag = false;
		if(!half)
			return;
		for(int i = 0; i < 2; i++)
		{
			Pulse &p = pulse[i];
			if(!p.env.loop && p.length)
				p.length--;
			if(p.sweepDivider == 0 && p.sweepOn && p.sweepShift && !p.Muted(i == 0))
				p.period = p.Target(i == 0);
			if(p.sweepDivider == 0 || p.sweepReload)
			{
				p.sweepDivider = p.sweepPeriod;
				p.sweepReload = false;
			} else
			{
				p.sweepDivider--;
			}
		}
		if(!triControl && triLength)
			triLength--;
		if(!noiseEnv.loop && noiseLength)
			noiseLength--;
	};

	Tables tables;
	tables.Setup(true, 0);
	// Ближайшая нота FT и Pxx к периоду: у FT период = таблица + 0x80 - P.
	const auto noteOf = [&](uint16 period, int &fine)
	{
		const double hertz = static_cast<double>(header.nesClock ? header.nesClock : ClockNTSC) / (16.0 * (period + 1));
		const int note = std::clamp(static_cast<int>(std::lround(45.0 + 12.0 * std::log2(hertz / 440.0))), 0, NoteCount - 1);
		fine = std::clamp(0x80 + static_cast<int>(tables.ntsc[note]) - static_cast<int>(period), 0, 0xFF);
		return note;
	};
	struct Shown { bool sounding = false; int note = -1, volume = -1, duty = -1, fine = 0x80; };
	std::array<Shown, 4> shown;
	const auto setFx = [](ModCommand &cell, uint8 slot, EffectCommand cmd, int param)
	{
		cell.SetEffect(slot, cmd, static_cast<ModCommand::PARAM>(param));
	};
	// Тональный канал: нота, громкость, скважность, подстройка.
	const auto tone = [&](ModCommand &cell, Shown &st, bool audible, int volume, uint16 period, int duty, bool triangle)
	{
		if(!audible || volume == 0)
		{
			if(st.sounding)
				cell.note = NOTE_NOTECUT;
			st.sounding = false;
			return;
		}
		int fine = 0x80;
		const int note = noteOf(period, fine);
		const bool strike = !st.sounding;
		if(strike || note != st.note)
		{
			cell.note = static_cast<ModCommand::NOTE>(NOTE_MIN + note);
			if(strike)
				cell.instr = 1;
			st.note = note;
		}
		if(!triangle && (strike || volume != st.volume))
		{
			cell.volcmd = VOLCMD_VOLUME;
			cell.vol = VolumeToMPT(volume);
			st.volume = volume;
		}
		if(duty >= 0 && (strike || duty != st.duty))
		{
			setFx(cell, 0, CMD_FT_DUTY, duty);
			st.duty = duty;
		}
		if(fine != st.fine)
		{
			setFx(cell, triangle ? 0 : 1, CMD_FT_PITCH, fine);
			st.fine = fine;
		}
		st.sounding = true;
	};

	size_t next = 0;
	for(size_t frame = 0; frame < frames; frame++)
	{
		const double end = origin + (frame + 1) * frameLength;
		while(next < writes.size() && writes[next].sample < end)
			write(writes[next++], frame);
		auto &row = song.rows[frame];
		for(int i = 0; i < 2; i++)
		{
			const Pulse &p = pulse[i];
			tone(row[i], shown[i], (enabled & (1 << i)) && p.length && !p.Muted(i == 0), p.env.Volume(), p.period, p.duty, false);
		}
		const bool triLinearOn = triReloadFlag ? triReload != 0 : triLinear != 0;
		tone(row[2], shown[2], (enabled & 4) && triLength && triLinearOn && triPeriod >= 2, 15, triPeriod, -1, true);
		{
			ModCommand &cell = row[3];
			Shown &st = shown[3];
			const int volume = noiseEnv.Volume();
			if(!(enabled & 8) || !noiseLength || !volume)
			{
				if(st.sounding)
					cell.note = NOTE_NOTECUT;
				st.sounding = false;
			} else
			{
				// Нота шума у FT: младшие 4 бита — 15 - индекс периода.
				const int note = 15 - noisePeriod;
				const bool strike = !st.sounding;
				if(strike || note != st.note)
				{
					cell.note = static_cast<ModCommand::NOTE>(NOTE_MIN + note);
					if(strike)
						cell.instr = 1;
					st.note = note;
				}
				if(strike || volume != st.volume)
				{
					cell.volcmd = VOLCMD_VOLUME;
					cell.vol = VolumeToMPT(volume);
					st.volume = volume;
				}
				if(strike || noiseMode != (st.duty == 1))
				{
					setFx(cell, 0, CMD_FT_DUTY, noiseMode ? 1 : 0);
					st.duty = noiseMode ? 1 : 0;
				}
				st.sounding = true;
			}
		}
		if(dac != dacShown)
		{
			setFx(row[4], 0, CMD_FT_DAC, dac);
			dacShown = dac;
		}
		for(int q = 0; q < 4; q++)
			quarter(q == 1 || q == 3);
	}
	for(size_t frame : dpcmStops)
		song.rows[frame][4].note = NOTE_NOTECUT;
	for(const auto &strike : dpcmStrikes)
	{
		ModCommand &cell = song.rows[strike.frame][4];
		cell.note = static_cast<ModCommand::NOTE>(NOTE_MIN + strike.key);
		cell.instr = 2;
		song.dpcmUsed = true;
	}
	// В первой строке DAC 0 — это и так начальное состояние, команда лишняя.
	if(!song.rows.empty() && song.rows[0][4].command == CMD_FT_DAC && song.rows[0][4].param == 0)
		song.rows[0][4].SetEffect(0, CMD_NONE, 0);
	return song;
}

} // namespace





#ifdef MPT_WITH_ZLIB
static bool InflateGzip(FileReader &file, std::vector<uint8> &output)
{
	file.Rewind();
	if(file.GetLength() > MaxVgmBytes)
		return false;
	zlib::z_inflate_stream stream{};
	// 16 + MAX_WBITS просит zlib разобрать именно обёртку gzip, в которую
	// упакованы .vgz.
	if(!zlib::is_Z_OK(inflateInit2(&*stream, 16 + MAX_WBITS)))
		return false;
	std::array<uint8, 16384> input{}, block{};
	int result = Z_OK;
	while(result == Z_OK)
	{
		if(stream->avail_in == 0)
		{
			const auto chunk = file.ReadRaw(mpt::as_span(input));
			if(chunk.empty())
				break;
			stream->next_in = input.data();
			stream->avail_in = static_cast<uInt>(chunk.size());
		}
		stream->next_out = block.data();
		stream->avail_out = static_cast<uInt>(block.size());
		result = inflate(&*stream, Z_NO_FLUSH);
		if(result != Z_OK && result != Z_STREAM_END)
			return false;
		output.insert(output.end(), block.begin(), block.begin() + (block.size() - stream->avail_out));
		if(output.size() > MaxVgmBytes)
			return false;
	}
	return result == Z_STREAM_END && output.size() > 0x40;
}
#endif


CSoundFile::ProbeResult CSoundFile::ProbeFileHeaderVGM(MemoryFileReader file, const uint64 *pfilesize)
{
	MPT_UNREFERENCED_PARAMETER(pfilesize);
	uint8 magic[4]{};
	if(!file.ReadArray(magic))
		return ProbeWantMoreData;
	if((magic[0] == 'P' && magic[1] == 'r' && magic[2] == 'o' && magic[3] == 'T') || (magic[0] == 'V' && magic[1] == 'o' && magic[2] == 'r' && magic[3] == 't'))
	{
		// ProTracker 3 / Vortex Tracker II: играем своим плеером в лог AY.
		file.Rewind();
		uint8 head[202]{};
		if(!file.ReadArray(head))
			return ProbeWantMoreData;
		return PT3::IsPT3(head, sizeof(head)) ? ProbeSuccess : ProbeFailure;
	}
	if(magic[0] == 0x1F && magic[1] == 0x8B)
		return ProbeSuccess;  // .vgz, распаковку пробуем уже при загрузке
	if(magic[0] != 'V' || magic[1] != 'g' || magic[2] != 'm' || magic[3] != ' ')
		return ProbeFailure;
	return ProbeSuccess;
}


// Стерео .pt3 — ABC, как матрица zxtune по умолчанию: A слева, C справа,
// B посередине на 60% в каждую сторону.
static constexpr int PT3PanA = 0;
static constexpr double PT3GainB = 0.6;
// zxtune громче libvgm на 2.5 дБ (сверено на синтетике по всем ступеням).
static constexpr double PT3Gain = 1.334;

// Лог регистров AY из модуля трекера ZX: названия и раскладка ABC.
struct ZXLogInfo
{
	std::string title, author;
	mpt::ustring formatName, type, tracker;
	double gain = 1.0;  // TurboSound у zxtune — среднее двух чипов
};

bool CSoundFile::ReadVGM(FileReader &file, ModLoadingFlags loadFlags)
{
	file.Rewind();
	std::vector<uint8> data;
	const auto head = file.ReadArray<uint8, 2>();
	file.Rewind();
	if(head[0] == 0x1F && head[1] == 0x8B)
	{
#ifdef MPT_WITH_ZLIB
		if(!InflateGzip(file, data))
			return false;
#else
		return false;
#endif
	} else
	{
		if(file.GetLength() < 0x40 || file.GetLength() > MaxVgmBytes)
			return false;
		data.resize(static_cast<size_t>(file.GetLength()));
		if(!file.ReadRaw(mpt::as_span(data)).size())
			return false;
	}

	// ProTracker 3: свой плеер (как zxtune) даёт покадровый лог AY, дальше — как VGM.
	ZXLogInfo zx;
	bool pt3 = false;
	if(PT3::IsPT3(data.data(), data.size()))
	{
		if(loadFlags == onlyVerifyHeader)
			return true;
		// По умолчанию — структурой (паттерны, инструменты); точный лог
		// регистров — по настройке.
#ifdef MODPLUG_TRACKER
		const bool pt3Log = TrackerSettings::Instance().pt3RegisterLog;
#else
		const bool pt3Log = (std::getenv("OPENFMT_PT3_LOG") != nullptr);
#endif
		// TurboSound, где подмодули не идут в ногу, — только точным логом.
		if(!pt3Log && ReadPT3Structure(data, loadFlags))
			return true;
		bool vortex = false;
		int version = 0;
		const bool turbo = PT3::FindTurboSound(data.data(), data.size()).Active();
		data = PT3::RenderVGM(data.data(), data.size(), zx.title, zx.author, vortex, version);
		zx.formatName = turbo ? UL_("ProTracker 3 (TurboSound, AY register log)") : UL_("ProTracker 3 (AY register log)");
		zx.gain = turbo ? 0.5 : 1.0;
		zx.type = UL_("pt3");
		zx.tracker = vortex ? UL_("Vortex Tracker II") : MPT_UFORMAT("ProTracker 3.{}")(version);
		pt3 = true;
	}
	return ReadVGMData(data, loadFlags, pt3 ? &zx : nullptr);
}


bool CSoundFile::ReadVGMData(std::vector<uint8> &data, ModLoadingFlags loadFlags, const ZXLogInfo *zx)
{
	// Лог из модуля ZX (.pt3, .pt2): стерео ABC и уровень как у zxtune.
	const bool pt3 = (zx != nullptr);
	VgmHeader header;
	if(!ParseHeader(data, header))
		return false;
	ApplyOldClocks(data, header);
	const bool otherChips = header.opn2Clock || header.opmClock || header.psgClock || header.rfClock || header.pwmClock || header.okiClock || header.ymzClock || header.hucClock || header.gbClock || header.ayClock || header.opllClock || !header.oplChips.empty();
	if(header.nesClock && !otherChips && !header.foreignChip)
	{
		if(loadFlags == onlyVerifyHeader)
			return true;
		NesSong nes = ParseNES(data, header);
		if(nes.rows.empty())
			return false;
		constexpr CHANNELINDEX NesChannels = 5;
		InitializeGlobals(MOD_TYPE_MPT, NesChannels);
		m_SongFlags.set(SONG_IMPORTED);
		m_playBehaviour = GetDefaultPlaybackBehaviour(MOD_TYPE_MPT);
		m_playBehaviour.set(kExactTickDuration);
		auto song = std::make_shared<FamiTracker::Song>();
		// Строка — кадр: скорость 1, темп 150.
		song->frameRate = 60;
		song->speed = 1;
		song->tempo = 150;
		song->channelMap = {FamiTracker::CH_SQUARE1, FamiTracker::CH_SQUARE2, FamiTracker::CH_TRIANGLE, FamiTracker::CH_NOISE, FamiTracker::CH_DPCM};
		song->samples = nes.samples;
		song->samples.resize(FamiTracker::MaxDPCMSamples);
		m_nTempoMode = TempoMode::Classic;
		Order().SetDefaultTempo(TEMPO(150.0));
		Order().SetDefaultSpeed(1);
		static constexpr const char *Names[NesChannels] = {"Pulse 1", "Pulse 2", "Triangle", "Noise", "DPCM"};
		for(CHANNELINDEX c = 0; c < NesChannels; c++)
		{
			ChnSettings[c].szName = Names[c];
#ifdef OPENFMT_CHANNEL_LOOK
			ChnSettings[c].effectColumns = (c < 2) ? 2 : 1;
#endif
		}
		// Инструмент 1 — простой 2A03 без макросов, 2 — клавиши DPCM.
		for(int i = 0; i < (nes.dpcmUsed ? 2 : 1); i++)
		{
			// Инструмент FT живёт в сэмпле с тем же номером (см. Load_famitracker).
			ModInstrument *instr = AllocateInstrument(static_cast<INSTRUMENTINDEX>(i + 1), static_cast<SAMPLEINDEX>(i + 1));
			if(!instr)
				return false;
			instr->name = i ? "DPCM" : "2A03";
			Samples[i + 1].Initialize(MOD_TYPE_MPT);
			m_szNames[i + 1] = instr->name;
			m_nSamples = std::max(m_nSamples, static_cast<SAMPLEINDEX>(i + 1));
			auto inst = std::make_shared<FamiTracker::Instrument>();
			inst->type = FamiTracker::INST_2A03;
			if(i)
				inst->keys = nes.keys;
			inst->samples = song->samples;
			song->instruments[i] = std::move(inst);
		}
		m_nInstruments = nes.dpcmUsed ? 2 : 1;
		if(loadFlags & loadPatternData)
		{
			constexpr ROWINDEX PatternRows = 256;
			const size_t patterns = (nes.rows.size() + PatternRows - 1) / PatternRows;
			Order().resize(static_cast<ORDERINDEX>(std::min<size_t>(patterns, MAX_ORDERS)));
			for(ORDERINDEX order = 0; order < Order().size(); order++)
			{
				const ROWINDEX rows = static_cast<ROWINDEX>(std::min<size_t>(PatternRows, nes.rows.size() - order * PatternRows));
				const PATTERNINDEX pat = Patterns.InsertAny(rows);
				if(pat == PATTERNINDEX_INVALID)
					return false;
				Order()[order] = pat;
				for(ROWINDEX row = 0; row < rows; row++)
				{
					for(CHANNELINDEX c = 0; c < NesChannels; c++)
						*Patterns[pat].GetpModCommand(row, c) = nes.rows[order * PatternRows + row][c];
				}
			}
		}
		m_famiTracker = std::move(song);
		m_modFormat.formatName = UL_("VGM (register log)");
		m_modFormat.type = UL_("vgm");
		m_modFormat.madeWithTracker = UL_("NES sound driver");
		m_modFormat.charset = mpt::Charset::UTF8;
		return true;
	}
	if(header.foreignChip || header.nesClock || !otherChips)
		return false;  // Не Mega Drive: чужие микросхемы мы не изображаем
	if(loadFlags == onlyVerifyHeader)
		return true;
	if(header.opna)
		RemapOPNA(data, header);

	// Шаг строки. Драйверы Mega Drive тикают кадром, поэтому строка — кадр.
	// Какой именно, видно по тому, на какой кадр ложатся записи в микросхемы.
	uint32 samplesPerRow = 735;
	// Моменты, когда драйвер перезапускал таймер YM2612 (регистр 0x27): драйвер
	// без кадрового прерывания отмеряет им свои тики (см. разбор после лога).
	std::vector<uint32> driverTicks;
	uint32 tickMedian = 0;
	// Таймеры YM2612 порознь: у Thunder Force IV таймер B отмеряет ноты (темп
	// свой у каждого трека), а таймер A — эффекты.
	std::vector<uint32> timerBResets;
	int timerB = -1;
	bool timerBChanges = false;
	std::vector<std::pair<uint32, uint8>> timerBWrites;  // Когда таймер B получал новое значение
	// Начала пачек записей в YM2151 или OPL. Записи таймеров в такие логи не попадают
	// (Battle Garrega), но драйвер пишет пачкой на каждом своём тике.
	std::vector<uint32> opmBursts;
	// F-number новых нот: по нему видно, как драйвер делит высоту на блок и F-number.
	std::array<uint32, 2048> fnumUse{}, fnumLowest{}, fnumHighest{};
	uint16 fnumFloor = 1024;
	{
		uint32 when = 0;
		constexpr uint32 Frame60 = 735, Frame50 = 882;
		std::array<std::array<double, 2>, 2> onFrame{};
		uint32 frames60 = 0, frames50 = 0, lastWrite = 0, writes = 0, opmLastWrite = 0;
		std::array<uint8, FMChannels> high{}, keys{};
		std::array<uint16, FMChannels> pitch{};
		std::array<uint8, OPLLChannels> opllLow{}, opllKeys{};
		for(size_t scan = header.dataOffset; scan < data.size() && data[scan] != 0x66;)
		{
			const uint8 code = data[scan];
			const auto word = [&](size_t at) { return at + 1 < data.size() ? static_cast<uint32>(data[at] | (data[at + 1] << 8)) : 0u; };
			if(code == 0x52 && scan + 2 < data.size() && data[scan + 1] == 0x27 && (data[scan + 2] & 0x30) && (driverTicks.empty() || when > driverTicks.back() + 30))
				driverTicks.push_back(when);
			if(code == 0x52 && scan + 2 < data.size())
			{
				const uint8 reg = data[scan + 1], value = data[scan + 2];
				if(reg == 0x26)
				{
					timerBChanges |= timerB >= 0 && !timerBResets.empty() && value != timerB;
					if(value != timerB)
						timerBWrites.emplace_back(when, value);
					timerB = value;
				} else if(reg == 0x27 && (value & 0x20))
				{
					timerBResets.push_back(when);
				}
			}
			const bool oplWrite = !header.oplChips.empty() && (code == 0x5A || code == 0x5B || code == 0x5C || code == 0x5E || code == 0x5F);
			if(code == 0x54 || oplWrite)
			{
				constexpr uint32 BurstGap = 100;
				static_assert(BurstGap < VgmRate / 400);
				if(opmBursts.empty() || when > opmLastWrite + BurstGap)
					opmBursts.push_back(when);
				opmLastWrite = when;
			}
			if((code == 0x52 || code == 0x53) && scan + 2 < data.size())
			{
				const uint8 reg = data[scan + 1], value = data[scan + 2];
				const uint8 base = (code == 0x52) ? 0 : 3;
				if(reg >= 0xA4 && reg <= 0xA6)
				{
					high[base + reg - 0xA4] = value & 0x3F;
				} else if(reg >= 0xA0 && reg <= 0xA2)
				{
					pitch[base + reg - 0xA0] = static_cast<uint16>((high[base + reg - 0xA0] << 8) | value);
				} else if(reg == 0x28 && code == 0x52 && (value & 3) != 3)
				{
					const uint8 channel = static_cast<uint8>((value & 3) + ((value & 4) ? 3 : 0));
					const uint16 number = pitch[channel] & 0x7FF;
					if((value & 0xF0) && !keys[channel] && number)
					{
						// Ниже нулевого блока и выше седьмого делить некуда.
						const uint8 block = static_cast<uint8>(pitch[channel] >> 11);
						fnumUse[number]++;
						if(block == 0)
							fnumLowest[number]++;
						else if(block == 7)
							fnumHighest[number]++;
					}
					keys[channel] = value & 0xF0;
				}
			}
			if(code == 0x51 && scan + 2 < data.size() && header.opllClock && !header.opn2Clock)
			{
				// У YM2413 F-number вчетверо меньше, чем у YM2612.
				const uint8 reg = data[scan + 1], value = data[scan + 2], channel = reg & 0x0F;
				if(channel < OPLLChannels && (reg & 0xF0) == 0x10)
				{
					opllLow[channel] = value;
				} else if(channel < OPLLChannels && (reg & 0xF0) == 0x20)
				{
					const uint32 number = (opllLow[channel] | ((value & 1) << 8)) * 4;
					if((value & 0x10) && !(opllKeys[channel] & 0x10) && number)
					{
						const uint8 block = (value >> 1) & 7;
						fnumUse[number]++;
						if(block == 0)
							fnumLowest[number]++;
						else if(block == 7)
							fnumHighest[number]++;
					}
					opllKeys[channel] = value;
				}
			}
			const bool chipWrite = code == 0x50 || code == 0x51 || code == 0x53 || code == 0x54 || code == 0xB0 || code == 0x5A || code == 0x5B || code == 0x5C || code == 0x5E || code == 0x5F || (code == 0x52 && scan + 2 < data.size() && data[scan + 1] != 0x27 && data[scan + 1] != 0x2A && data[scan + 1] != 0x2B);
			if(chipWrite)
			{
				// Пачка записей считается один раз, по её началу.
				if(!writes || when > lastWrite + 60)
				{
					constexpr double TwoPi = 2.0 * 3.14159265358979323846;
					const double angle60 = TwoPi * (when % Frame60) / Frame60, angle50 = TwoPi * (when % Frame50) / Frame50;
					onFrame[0][0] += std::sin(angle60);
					onFrame[0][1] += std::cos(angle60);
					onFrame[1][0] += std::sin(angle50);
					onFrame[1][1] += std::cos(angle50);
					writes++;
				}
				lastWrite = when;
			}
			frames60 += (code == 0x62) ? 1 : 0;
			frames50 += (code == 0x63) ? 1 : 0;
			if(code == 0x61)
				when += word(scan + 1);
			else if(code == 0x62 || code == 0x63)
				when += (code == 0x62) ? 735 : 882;
			else if(code >= 0x70 && code <= 0x7F)
				when += (code & 15) + 1;
			else if(code >= 0x80 && code <= 0x8F)
				when += code & 15;
			if(code == 0x67)
				scan += 7 + (word(scan + 3) | ((word(scan + 5) & 0x7FFF) << 16));
			else if(code == 0x68)
				scan += 12;
			else if(code == 0x90 || code == 0x91 || code == 0x95)
				scan += 5;
			else if(code == 0x92)
				scan += 6;
			else if(code == 0x93)
				scan += 11;
			else if(code == 0x94 || code == 0x4F || code == 0x50 || (code >= 0x30 && code <= 0x3F))
				scan += 2;
			else if(code >= 0xE0)
				scan += 5;
			else if(code >= 0xC0)
				scan += 4;
			else if(code == 0x62 || code == 0x63 || (code >= 0x70 && code <= 0x8F))
				scan += 1;
			else
				scan += 3;
		}
		const double focus60 = std::hypot(onFrame[0][0], onFrame[0][1]) / std::max<uint32>(writes, 1);
		const double focus50 = std::hypot(onFrame[1][0], onFrame[1][1]) / std::max<uint32>(writes, 1);
		// Не ложатся ни на какой кадр (драйвер по таймеру) — по паузам файла.
		constexpr double Enough = 0.2;
		if(std::max(focus60, focus50) >= Enough ? focus50 > focus60 : frames50 > frames60)
			samplesPerRow = Frame50;
	}
	// Период тиков драйвера: промежутки между перезапусками таймера. Опрос таймера
	// в цикле (сотни записей подряд) и редкая настройка — не тики.
	std::vector<uint32> tickPeriods;
	for(size_t i = 1; i < driverTicks.size(); i++)
		tickPeriods.push_back(driverTicks[i] - driverTicks[i - 1]);
	if(driverTicks.size() >= 64)
	{
		std::vector<uint32> sorted = tickPeriods;
		std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
		tickMedian = sorted[sorted.size() / 2];
		// Короче 2,5 мс — темп выше предела MPTM.
		if(tickMedian < VgmRate / 400)
			tickMedian = 0;
	}

	// Порог F-number: такой, при котором в [порог, 2 * порог) попадает больше
	// всего нот. У SMPS это около 640, и там сходятся все ноты до одной.
	{
		constexpr uint32 Lowest = 400, Ours = 1024;
		uint32 total = 0;
		for(const uint32 use : fnumUse)
			total += use;
		std::array<uint32, Ours + 1> agree{};
		uint32 best = 0;
		for(uint32 floor = Lowest; floor <= Ours; floor++)
		{
			for(uint32 number = 1; number < fnumUse.size(); number++)
			{
				if(number < floor)
					agree[floor] += fnumLowest[number];
				else if(number >= 2 * floor)
					agree[floor] += fnumHighest[number];
				else
					agree[floor] += fnumUse[number];
			}
			best = std::max(best, agree[floor]);
		}
		if(total >= 8 && agree[Ours] < best && best * 20 >= total * 19)
		{
			// Порогов, одинаково верных для этих нот, целый отрезок. Берём
			// середину того, что ближе к делению по нотам (до — си).
			constexpr uint32 Usual = 640;
			uint32 chosen = 0;
			for(uint32 distance = 0; !chosen && distance <= Ours; distance++)
			{
				if(Usual + distance <= Ours && agree[Usual + distance] == best)
					chosen = Usual + distance;
				else if(Usual >= Lowest + distance && agree[Usual - distance] == best)
					chosen = Usual - distance;
			}
			uint32 from = chosen, to = chosen;
			while(from > Lowest && agree[from - 1] == best)
				from--;
			while(to < Ours && agree[to + 1] == best)
				to++;
			const double clockRatio = header.opn2Clock ? static_cast<double>(header.opn2Clock) / 7670454.0 : static_cast<double>(header.opllClock) / 3579545.0;
			fnumFloor = std::clamp<uint16>(mpt::saturate_round<uint16>((from + to) / 2.0 * clockRatio), Lowest, Ours);
		}
	}

	// Состояние микросхем по ходу потока.
	std::array<std::array<uint8, 256>, 2> registers{};
	std::array<uint16, FMChannels> fnum{};
	std::array<uint8, FMChannels> block{};
	std::array<uint16, PSGChannels> psgPeriod{};
	std::array<uint8, PSGChannels> psgVolume{};
	// Что сейчас звучит на голосе и с какой громкостью: по ним и решается,
	// нужна ли новая нота, смена громкости или снятие.
	std::array<ModCommand::NOTE, PSGChannels> psgSounding{};
	int8 psgSoundingMode = -1;  // режим, в котором звучит шум
	std::array<bool, 4> noiseModesUsed{};
	std::array<uint8, PSGChannels> psgLastVolume{};
	std::array<int, PSGChannels> psgPan{128, 128, 128, 128};
	std::array<int, PSGChannels> psgFine;
	psgFine.fill(0x80);
	uint8 psgLatch = 0, psgLatchType = 0;
	uint8 noiseMode = 0;
	// Поток ЦАП: блок сэмплов из файла, указатель чтения и текущий удар.
	// Команда перемотки стоит ровно в начале каждого удара, поэтому удар —
	// это кусок блока от одной перемотки до следующей, и одинаковые куски
	// становятся одним сэмплом.
	std::vector<uint8> pcm;
	uint32 pcmPointer = 0;
	bool dacEnabled = false;
	// Всё, что ушло в ЦАП побайтно (командами 0x8n или прямой записью в
	// регистр 0x2A), копится в raw, а удар — это кусок raw. Furnace при
	// выгрузке без потоков пишет в 0x2A уже готовую смесь всех своих
	// PCM-каналов, непрерывно и около 32 кГц, поэтому кусок режется не только
	// по паузе в записях, но и по тишине внутри них.
	std::vector<uint8> raw;
	struct Hit { uint32 start = 0, bytes = 0, first = 0, last = 0, writeStart = 0, writeCount = 0; double rate = 0.0; };
	// Сами записанные значения удара, по порядку. Звук снимается по времени
	// лога, и два одинаковых удара из-за дрожания записей дают чуть разные
	// байты, а последовательность записей у одного барабана одна и та же.
	std::vector<uint8> dacWrites;
	Hit hit;
	bool hitOpen = false;

	std::vector<Hit> hits;
	const auto flushHit = [&]()
	{
		if(hitOpen && hit.bytes > 64)
		{
			hit.writeCount = static_cast<uint32>(dacWrites.size()) - hit.writeStart;
			hits.push_back(hit);
		}
		hitOpen = false;
	};
	// ЦАП держит записанное значение до следующей записи, а пишут в него
	// неравномерно: Furnace при прямых записях — то чаще, то реже. Поэтому
	// поток снимается по времени лога, по значению на каждый его отсчёт
	// (44100 Гц): тогда внутри длинного куска удары стоят там же, где в логе.
	// Раньше частота куска считалась как «байты на время» по всему куску, и в
	// Death Egg Robot (104 с одним куском) удары разъезжались.
	// Кусок кончается, когда значение долго не меняется — тишина у ЦАПа не
	// обязательно 128 (там же это 138).
	constexpr uint32 SilenceSamples = VgmRate / 20;
	uint8 dacLevel = 0x80;
	uint32 dacSince = 0, lastChange = 0;
	const auto closeHit = [&]()
	{
		if(!hitOpen)
			return;
		const uint32 keep = std::min<uint32>(hit.bytes, lastChange - hit.first + 1);
		raw.resize(hit.start + keep);
		hit.bytes = keep;
		hit.last = hit.first + keep;
		flushHit();
	};
	const auto appendDAC = [&](uint8 value, uint32 when)
	{
		if(hitOpen)
		{
			if(when - lastChange > SilenceSamples)
			{
				closeHit();
			} else if(when > dacSince)
			{
				raw.insert(raw.end(), when - dacSince, dacLevel);
				hit.bytes += when - dacSince;
				hit.last = when;
			}
		}
		if(value != dacLevel)
		{
			if(!hitOpen)
			{
				hit = Hit{static_cast<uint32>(raw.size()), 0, when, when, static_cast<uint32>(dacWrites.size()), 0};
				hitOpen = true;
			}
			dacWrites.push_back(value);
			lastChange = when;
		}
		dacLevel = value;
		dacSince = when;
	};
	// Тот же ЦАП, но как журнал: все записи подряд, перемотки (0xE0), включения
	// и выключения ЦАПа (номер записи, на которой случились). По нему удары
	// режутся в конце, когда видна вся песня (см. ниже, после разбора лога).
	struct DacWrite { uint32 when = 0; uint8 value = 0; };
	std::vector<DacWrite> dacLog;
	std::vector<size_t> dacSeeks, dacOn, dacOff;
	bool dacBlockWrites = false, dacLogOn = true;
	const auto logDAC = [&](uint8 value, uint32 when)
	{
		if(when && dacLogOn)
			dacLog.push_back({when, value});
	};
	// Потоковый ЦАП (команды 0x90-0x95): так выгружает Furnace. Каждый блок
	// данных типа 0 — один сэмпл, команда 0x95 запускает блок с частотой,
	// заданной перед ней командой 0x92, а 0x94 останавливает.
	struct DataBlock { uint32 start = 0, size = 0; };
	std::vector<DataBlock> dataBlocks;
	std::array<uint32, 256> streamFrequency{};
	struct BlockStart { uint32 sample = 0, block = 0, frequency = 0; bool loop = false, stop = false; };
	std::vector<BlockStart> blockStarts;
	// Потоки других чипов: 0x90 задаёт чип и регистр, 0x91 — банк данных и шаг.
	std::array<uint8, 256> streamChip;
	streamChip.fill(0x02);  // По умолчанию — ЦАП YM2612, как пишет Furnace
	std::array<uint8, 256> streamRegister{}, streamBank{}, streamStepBase{};
	std::array<uint8, 256> streamStepSize;
	streamStepSize.fill(1);
	// Данные потоков по типу блока (0x00–0x3F), сжатые блоки распакованы.
	std::array<std::vector<uint8>, 0x40> streamData;
	std::array<std::vector<DataBlock>, 0x40> streamBlocks;
	// Таблицы распаковки (блок 0x7F) по виду сжатия и подтипу.
	std::map<uint16, std::vector<uint16>> unpackTables;
	const auto unpackBlock = [&](const uint8 *src, uint32 size, std::vector<uint8> &out) -> bool
	{
		if(size < 10)
			return false;
		const uint8 method = src[0];
		const uint32 outSize = src[1] | (src[2] << 8) | (src[3] << 16) | (static_cast<uint32>(src[4]) << 24);
		const uint8 bitsOut = src[5], bitsIn = src[6], subType = src[7];
		const uint16 addValue = static_cast<uint16>(src[8] | (src[9] << 8));
		if(!bitsIn || bitsIn > 16 || !bitsOut || bitsOut > 16 || outSize > (64u << 20))
			return false;
		const std::vector<uint16> *table = nullptr;
		if(method == 1 || subType == 2)
		{
			const auto found = unpackTables.find(static_cast<uint16>((method << 8) | subType));
			if(found == unpackTables.end())
				return false;
			table = &found->second;
		}
		const uint8 bytesOut = (bitsOut + 7) / 8;
		const uint8 *in = src + 10;
		const uint64 inBits = static_cast<uint64>(size - 10) * 8;
		uint64 bitPos = 0;
		uint32 state = addValue;  // DPCM: начальное значение
		const size_t base = out.size();
		out.reserve(base + outSize);
		while(out.size() - base + bytesOut <= outSize && bitPos + bitsIn <= inBits)
		{
			// Число идёт порциями по 8 бит, младшая первой, биты внутри порции —
			// от старшего: у 10-битного сначала младший байт, потом два старших бита.
			uint32 value = 0;
			for(uint8 done = 0; done < bitsIn; done += 8)
			{
				const uint8 part = std::min<uint8>(8, static_cast<uint8>(bitsIn - done));
				uint32 piece = 0;
				for(uint8 b = 0; b < part; b++, bitPos++)
					piece = (piece << 1) | ((in[bitPos >> 3] >> (7 - (bitPos & 7))) & 1);
				value |= piece << done;
			}
			if(method == 1)
			{
				if(value >= table->size())
					return false;
				state = (state + (*table)[value]) & ((1u << bitsOut) - 1);
				value = state;
			} else if(subType == 0)
			{
				value += addValue;
			} else if(subType == 1)
			{
				value = (value << (bitsOut - bitsIn)) + addValue;
			} else if(subType == 2)
			{
				if(value >= table->size())
					return false;
				value = (*table)[value];
			}
			for(uint8 b = 0; b < bytesOut; b++)
				out.push_back(static_cast<uint8>(value >> (8 * b)));
		}
		return true;
	};
	// PWM (32X): регистры и куски потоков. Кусок — непрерывное проигрывание:
	// перезапуск потока с того же места, где он и так был, куском не считается.
	uint16 pwmCycle = 0;
	struct PwmSegment { uint8 voice = 0, bank = 0, stepSize = 1, stepBase = 0; uint32 startSample = 0, endSample = uint32_max, byteOffset = 0, frequency = 0; uint16 cycle = 0; };
	std::vector<PwmSegment> pwmSegments;
	std::array<int, 256> streamSegment;
	streamSegment.fill(-1);
	const auto closeSegment = [&](uint8 stream, uint32 when)
	{
		if(streamSegment[stream] >= 0)
		{
			PwmSegment &seg = pwmSegments[streamSegment[stream]];
			seg.endSample = std::min(seg.endSample, when);
			streamSegment[stream] = -1;
		}
	};
	// То же, что у PSG: что звучит на голосе FM и с какой громкостью. Нужно,
	// чтобы ловить ведение уровня по ходу ноты, а не только в момент нажатия.
	std::array<ModCommand::NOTE, FMChannels> fmSounding{};
	// Какие операторы канала сейчас нажаты (биты 4-7 записи 0x28).
	std::array<uint8, FMChannels> fmKeyMask{};
	// Тембр звучащей ноты канала.
	std::array<int, FMChannels> fmPatch{};
	std::array<uint8, FMChannels> fmLastVolume{};
	// Подстройка канала, которую сейчас держит движок: E5xx переживает ноты,
	// поэтому пишем её только когда она меняется.
	std::array<int, FMChannels> fmFine;
	fmFine.fill(0x80);
	// Нота, от которой движок считает высоту. В отличие от fmSounding она
	// переживает снятие ключа: Furnace ведёт слайды и вибрато и на затухании.
	std::array<ModCommand::NOTE, FMChannels> fmPitchNote{};
	const auto fmHertz = [&](uint8 channel)
	{
		return fnum[channel] ? fnum[channel] * static_cast<double>(header.opn2Clock) / (144.0 * std::pow(2.0, 20 - block[channel])) : 0.0;
	};
	// Панорама: микросхема умеет только «влево», «вправо» и «в оба», и драйверы
	// ею пользуются вовсю — голос, уведённый в одну сторону, звучит на шесть
	// децибел тише того же голоса по центру. Пока мы её не переносили, тихие
	// крайние голоса выходили заметно громче, чем на приставке.
	std::array<bool, FMChannels> fmSilentStrike{};
	std::array<uint8, FMChannels> fmPan{3, 3, 3, 3, 3, 3};
	struct FMVoice
	{
		OPN2Patch patch{};
		FMLfo lfo = DefaultFMLfo;
		bool opm = false;
		bool operator==(const FMVoice &other) const { return patch == other.patch && lfo == other.lfo && opm == other.opm; }
	};
	std::vector<FMVoice> patches;
	// Тембры, которые отличаются только уровнем модуляторов, — один
	// инструмент: это тот же звук, у которого макрос или эффект подкрутил
	// яркость. Уровни модуляторов ноты уходят в эффекты 12xx–15xx. Без этого
	// из Death Egg Act 1 выходило 75 инструментов при 28 в самом .fur.
	std::array<int8, 4> noteLevels{-1, -1, -1, -1};
	const auto findPatch = [&](const FMVoice &voice) -> int
	{
		const uint8 carriers = CarrierMask[voice.patch[0] & 7];
		for(uint8 op = 0; op < 4; op++)
			noteLevels[op] = (carriers & (1u << op)) ? int8(-1) : static_cast<int8>(voice.patch[1 + op * 7 + 1] & 0x7F);
		const auto sameButModulators = [carriers](const FMVoice &a, const FMVoice &b)
		{
			if(a.opm != b.opm || a.lfo != b.lfo || a.patch[0] != b.patch[0])
				return false;
			for(size_t i = 1; i < a.patch.size(); i++)
			{
				const size_t op = (i - 1) / 7;
				if((i - 1) % 7 == 1 && !(carriers & (1u << op)))
					continue;
				if(a.patch[i] != b.patch[i])
					return false;
			}
			return true;
		};
		for(size_t i = 0; i < patches.size(); i++)
		{
			if(sameButModulators(patches[i], voice))
				return static_cast<int>(i);
		}
		patches.push_back(voice);
		return static_cast<int>(patches.size() - 1);
	};
	// YM2151: регистры, высота, что звучит.
	std::array<uint8, 256> opm{};
	uint8 opmAMD = 0, opmPMD = 0;
	std::array<ModCommand::NOTE, OPMChannels> opmSounding{}, opmPitchNote{};
	std::array<uint8, OPMChannels> opmLastVolume{};
	std::array<int, OPMChannels> opmFine;
	opmFine.fill(0x80);
	std::array<uint8, OPMChannels> opmPan{3, 3, 3, 3, 3, 3, 3, 3};
	// YMZ280B: образ памяти сэмплов (блок данных 0x86), регистры и то, что
	// происходило с голосами. Ноты из этого собираются после чтения, когда
	// известны все сэмплы и их обычные частоты.
	std::vector<uint8> ymzRom;
	std::array<uint8, 256> ymz{};
	struct YMZSound
	{
		uint32 start = 0, end = 0, loopStart = 0, loopEnd = 0;
		uint8 mode = 0;
		bool loop = false;
		bool operator==(const YMZSound &o) const { return start == o.start && end == o.end && loopStart == o.loopStart && loopEnd == o.loopEnd && mode == o.mode && loop == o.loop; }
	};
	enum class YMZWhat : uint8 { KeyOn, Pitch, KeyOff, Level, Pan };
	struct YMZEvent { uint32 sample = 0; uint8 channel = 0; YMZWhat what = YMZWhat::KeyOn; YMZSound sound; double rate = 0.0; uint8 value = 0; };
	std::vector<YMZEvent> ymzEvents;
	const auto ymzAddress = [&](uint8 base, uint8 channel) -> uint32
	{
		return (ymz[base + channel * 4] << 16) | (ymz[base + 0x20 + channel * 4] << 8) | ymz[base + 0x40 + channel * 4];
	};
	const auto ymzRate = [&](uint8 channel) -> double
	{
		const uint32 fnum = ((ymz[0x01 + channel * 4] & 1) << 8) | ymz[0x00 + channel * 4];
		return (fnum + 1) * static_cast<double>(header.ymzClock) / (384.0 * 256.0);
	};
	// Прочие PCM-чипы (OKIM6295, RF5C164, PWM) сводятся к одному: голос
	// играет звук — кусок PCM, который чип реально прочитал, — с какой-то
	// частотой. Одинаковые звуки (по содержимому) становятся одним сэмплом,
	// частота — нотой и подстройкой относительно обычной для этого звука.
	struct PcmSound { std::vector<int16> data; double rate = 0.0; uint32 loopStart = uint32_max; std::string name; };
	std::vector<PcmSound> pcmSounds;
	std::multimap<uint64, size_t> pcmSoundByHash;
	// Звуки, где нота всегда обрывается в конце (RF5C164): короткий звук,
	// который совпадает с началом длинного, — тот же звук. Ключ — первые 64
	// отсчёта.
	std::multimap<uint64, size_t> pcmSoundByHead;
	const auto headHash = [](const std::vector<int16> &d)
	{
		uint64 hash = 1469598103934665603ull;
		for(size_t i = 0; i < std::min<size_t>(d.size(), 64); i++)
			hash = (hash ^ static_cast<uint16>(d[i])) * 1099511628211ull;
		return hash;
	};
	const auto addPrefixSound = [&](std::vector<int16> &&pcmData, double rate, const char *prefix) -> int
	{
		if(pcmData.size() < 64)
			return -1;
		const uint64 head = headHash(pcmData);
		for(auto [it, end] = pcmSoundByHead.equal_range(head); it != end; ++it)
		{
			PcmSound &known = pcmSounds[it->second];
			const size_t common = std::min(known.data.size(), pcmData.size());
			if(!std::equal(pcmData.begin(), pcmData.begin() + common, known.data.begin()))
				continue;
			if(pcmData.size() > known.data.size())
				known.data = std::move(pcmData);
			return static_cast<int>(it->second);
		}
		PcmSound sound;
		sound.data = std::move(pcmData);
		sound.rate = rate;
		sound.name = prefix;
		pcmSounds.push_back(std::move(sound));
		pcmSoundByHead.emplace(head, pcmSounds.size() - 1);
		return static_cast<int>(pcmSounds.size() - 1);
	};
	const auto addPcmSound = [&](std::vector<int16> &&pcmData, double rate, uint32 loopStart, const char *prefix) -> int
	{
		if(pcmData.empty())
			return -1;
		uint64 hash = 1469598103934665603ull ^ pcmData.size() ^ (static_cast<uint64>(loopStart) << 32);
		for(int16 v : pcmData)
			hash = (hash ^ static_cast<uint16>(v)) * 1099511628211ull;
		for(auto [it, end] = pcmSoundByHash.equal_range(hash); it != end; ++it)
		{
			const PcmSound &known = pcmSounds[it->second];
			if(known.loopStart == loopStart && known.data == pcmData)
				return static_cast<int>(it->second);
		}
		PcmSound sound;
		sound.data = std::move(pcmData);
		sound.rate = rate;
		sound.loopStart = loopStart;
		sound.name = prefix;
		pcmSounds.push_back(std::move(sound));
		pcmSoundByHash.emplace(hash, pcmSounds.size() - 1);
		return static_cast<int>(pcmSounds.size() - 1);
	};
	enum class PcmWhat : uint8 { On, Pitch, Off, Volume, Pan };
	struct PcmEvent { uint32 sample = 0; uint8 voice = 0; PcmWhat what = PcmWhat::On; int sound = -1; double rate = 0.0; int value = 0; };
	std::vector<PcmEvent> pcmEvents;
	std::array<bool, VgmChannels> pcmVoiceUsed{};
	// Ритм YM2608: общий уровень (0x11), уровень и панорама ударных (0x18–0x1D).
	// Звук ударного — его кусок ПЗУ, разжатый как АДИКМ-A (как в ymfm: 12-битный
	// сигнал с переполнением, старший полубайт первый). Бочка, малый, тарелка и
	// хай-хэт читаются раз в три такта FM (clock / 432), том и римшот — вдвое реже.
	uint8 rhythmTotal = 0;
	std::array<uint8, RhythmChannels> rhythmLevel{};
	std::array<int, RhythmChannels> rhythmSound, rhythmVolume, rhythmPan;
	rhythmSound.fill(-1);
	rhythmVolume.fill(-1);
	rhythmPan.fill(-1);
	// SSG YM2608: регистры 0–15 как у AY-3-8910. Нота — голос стал слышен
	// (включён тон или шум, есть громкость или огибающая) или драйвер заново
	// записал форму огибающей (так звучат удары SSG у PC-98). Период шума и
	// огибающей — общие на чип, они идут командами при ноте, которой нужны.
	struct SsgLane
	{
		bool sounding = false;
		uint8 mode = 0;
		ModCommand::NOTE note = NOTE_NONE;
		int fine = -1, volume = -1;
		size_t strike = 0;
		uint32 strikeSample = 0;
	};
	// Состояние на чип: регистры, общие шум и огибающая.
	struct SsgChip
	{
		std::array<uint8, 16> reg{};
		int noiseNow = -1, envHiNow = -1, envLoNow = -1;
		uint32 shapeSample = 0;
		bool shapeWritten = false;
		// Форму записали, а ни один канал с огибающей её ещё не взял: на чипе она
		// уже действует, поэтому её получает первый же удар с огибающей.
		bool shapePending = false;
	};
	std::array<SsgChip, 2> ssgChips{};
	std::array<SsgLane, SSGChannels> ssgLane{};
	// Ключ инструмента: голос, режим, форма огибающей (16 — не перезапускать).
	std::vector<uint16> ssgKeys;
	const auto ssgKey = [&](uint8 lane, uint8 mode, uint8 shape) -> int
	{
		const uint16 key = static_cast<uint16>(lane | (mode << 3) | (((mode & 4) ? std::min<uint8>(shape, 16) : 16) << 6));
		const auto found = std::find(ssgKeys.begin(), ssgKeys.end(), key);
		if(found != ssgKeys.end())
			return static_cast<int>(std::distance(ssgKeys.begin(), found));
		ssgKeys.push_back(key);
		return static_cast<int>(ssgKeys.size() - 1);
	};
	// Удары SSG пишут несколько регистров подряд: форма в ту же пачку — часть удара.
	constexpr uint32 SsgBurst = 256;
	// HuC6280 (PC Engine): шесть голосов с волной из 32 пятибитных отсчётов,
	// режим DDA (драйвер сам пишет уровень в ЦАП) и шум на голосах 5 и 6.
	// Каждый голос идёт голосом сэмплов: волна — петля, DDA — запись, шум —
	// петля LFSR. Уровни — как в libvgm (ядро Ootake, его играют VGMPlay и
	// foobar): ступень громкости голоса ~1,09 дБ, баланса — вдвое больше,
	// шум и DDA на своей шкале, высокие ноты (период до 128) на четверть тише.
	struct HuCVoice
	{
		uint16 period = 0;
		uint8 control = 0, balance = 0, noise = 0, index = 0;
		std::array<uint8, 32> wave{};
		bool playing = false;  // звучит волна или шум
		int sound = -1, volume = -1, pan = -1;
		double rate = 0.0;
		// Запись DDA: уровни и моменты записи. Новая запись начинается, когда
		// уровень сдвинулся с места, и кончается паузой или долгим постоянством.
		std::vector<uint8> dda;
		std::vector<uint32> ddaTime;
		int ddaVolume = 0;
		uint8 ddaLevel = 16;
	};
	std::array<HuCVoice, HuCChannels> huc{};
	uint8 hucSelect = 0, hucBalance = 0;
	int hucNoiseSound = -1;
	const double hucClock = header.hucClock ? header.hucClock : 3579545.0;
	const double hucNoiseBase = hucClock / 512.0;
	constexpr double HuCWaveBase = 256.0 * MiddleC;  // волна на до первой октавы
	constexpr uint32 HuCDdaGap = 50, HuCDdaStill = 64;
	const auto hucNoise = [&](const HuCVoice &v) { return &v >= &huc[4] && (v.noise & 0x80); };
	// Период волны как в Ootake: на единицу меньше записанного, 0 — молчание.
	const auto hucPeriod = [](const HuCVoice &v) { return static_cast<uint16>((v.period - 1) & 0xFFF); };
	const auto hucLevel = [&](const HuCVoice &v, int &volume, int &pan)
	{
		const auto side = [&](int shift)
		{
			const int channel = (v.balance >> shift) & 15, level = v.control & 0x1F;
			if(!channel || !level)
				return 0.0;
			return std::pow(10.0, -1.0869 * (91 - level - 2 * (channel + ((hucBalance >> shift) & 15))) / 20.0);
		};
		double factor = 1.0;
		if(!(v.control & 0x40))
		{
			if(hucNoise(v))
				factor = ((v.noise & 0x1F) == 0x1F) ? 0.5 : 1.0;
			else if(hucPeriod(v) < 128)
				factor = 0.75;
		}
		const double left = side(4) * factor, right = side(0) * factor;
		// Панорама у нас линейная: в центре каждая сторона вдвое тише крайней.
		volume = std::clamp(static_cast<int>(std::lround(32.0 * (left + right))), 0, 64);
		pan = (left + right > 0.0) ? std::clamp(static_cast<int>(std::lround(256.0 * right / (left + right))), 0, 255) : 128;
	};
	const auto hucCloseDda = [&](uint8 ch)
	{
		HuCVoice &v = huc[ch];
		// Хвост без движения — уже не звук.
		size_t length = v.dda.size();
		while(length > 1 && v.dda[length - 1] == v.dda[length - 2])
			length--;
		if(length >= 16)
		{
			const uint32 start = v.ddaTime.front(), last = v.ddaTime[length - 1];
			const double rate = std::clamp((last > start) ? (length - 1) * static_cast<double>(VgmRate) / (last - start) : 7000.0, 1000.0, 48000.0);
			std::vector<int16> pcmData(length);
			for(size_t i = 0; i < length; i++)
				pcmData[i] = static_cast<int16>((std::max<int>(v.dda[i], 6) - 18.5) * 2458);  // шкала DDA Ootake: снизу срезано, ×1,2
			const int sound = (length >= 64) ? addPrefixSound(std::move(pcmData), rate, "DDA") : addPcmSound(std::move(pcmData), rate, uint32_max, "DDA");
			if(sound >= 0)
			{
				const uint8 voice = static_cast<uint8>(HuCBase + ch);
				pcmVoiceUsed[voice] = true;
				pcmEvents.push_back({start, voice, PcmWhat::On, sound, rate, v.ddaVolume});
				pcmEvents.push_back({last + static_cast<uint32>(VgmRate / rate) + 1, voice, PcmWhat::Off});
			}
		}
		v.dda.clear();
		v.ddaTime.clear();
	};
	const auto hucRefresh = [&](uint8 ch, uint32 when)
	{
		HuCVoice &v = huc[ch];
		const uint8 voice = static_cast<uint8>(HuCBase + ch);
		int volume = 0, pan = 128;
		hucLevel(v, volume, pan);
		if(pan != v.pan)
		{
			pcmEvents.push_back({when, voice, PcmWhat::Pan, -1, 0.0, pan});
			v.pan = pan;
		}
		const bool tone = (v.control & 0x80) && !(v.control & 0x40) && (hucNoise(v) || hucPeriod(v));
		if(!tone)
		{
			if(v.playing)
				pcmEvents.push_back({when, voice, PcmWhat::Off});
			v.playing = false;
			if(!v.dda.empty() && volume != v.volume)
				pcmEvents.push_back({when, voice, PcmWhat::Volume, -1, 0.0, volume});
			v.volume = volume;
			return;
		}
		int sound = -1;
		double rate = 0.0;
		if(hucNoise(v))
		{
			if(hucNoiseSound < 0)
			{
				std::vector<int16> pcmData(32767);
				uint16 lfsr = 1;
				for(auto &value : pcmData)
				{
					value = static_cast<int16>((lfsr & 1) ? -9 * 2048 : 9 * 2048);  // размах шума — 18 ступеней волны
					lfsr = static_cast<uint16>((lfsr >> 1) | ((((lfsr >> 0) ^ (lfsr >> 1)) & 1) << 14));
				}
				hucNoiseSound = addPcmSound(std::move(pcmData), hucNoiseBase, 0, "Noise");
			}
			sound = hucNoiseSound;
			// Шаг LFSR — (31 − n) · 64 такта, при n = 31 — 64 такта (и вдвое тише).
			const uint8 nf = v.noise & 0x1F;
			rate = hucClock / (64.0 * std::max(0x1F - nf, 1));
		} else
		{
			std::vector<int16> pcmData(256);
			for(size_t i = 0; i < pcmData.size(); i++)
				pcmData[i] = static_cast<int16>((v.wave[i / 8] - 15.5) * 2048);
			sound = addPcmSound(std::move(pcmData), HuCWaveBase, 0, "Wave");
			// Волна — clock / (32 · период); в сэмпле 256 кадров.
			rate = 8.0 * hucClock / std::max<uint16>(hucPeriod(v), 1);
		}
		if(sound < 0)
			return;
		if(!v.playing || sound != v.sound)
		{
			pcmVoiceUsed[voice] = true;
			pcmEvents.push_back({when, voice, PcmWhat::On, sound, rate, volume});
		} else
		{
			if(rate != v.rate)
				pcmEvents.push_back({when, voice, PcmWhat::Pitch, -1, rate});
			if(volume != v.volume)
				pcmEvents.push_back({when, voice, PcmWhat::Volume, -1, 0.0, volume});
		}
		v.playing = true;
		v.sound = sound;
		v.rate = rate;
		v.volume = volume;
	};
	// Game Boy (DMG): два импульса (у первого свип), волна из 32 четырёхбитных
	// отсчётов и шум. Каждый — голос сэмплов. Длину, свип и огибающую ведёт
	// секвенсор кадров 512 Гц, как в libvgm (ядро MAME): из него — громкость,
	// высота и конец ноты. Шкала: ступень выхода чипа — 2048.
	struct GBVoice
	{
		std::array<uint8, 5> reg{};
		bool on = false, envelopeOn = false, lengthOn = false, sweepOn = false;
		uint16 frequency = 0, shadow = 0, length = 0;
		int envelope = 0, envelopeCount = 0, sweepCount = 0;
		// Что звучит у нас.
		bool playing = false;
		int sound = -1, volume = -1, pan = -1;
		double rate = 0.0;
	};
	std::array<GBVoice, GBChannels> gb{};
	std::array<uint8, 16> gbWave{};
	uint8 gbMaster = 0x77, gbRoute = 0xFF;
	bool gbPower = true;
	const double gbClock = header.gbClock ? header.gbClock : 4194304.0;
	uint64 gbStep = 0;  // шагов секвенсора кадров позади
	std::array<int, 4> gbDuty;
	gbDuty.fill(-1);
	std::array<int, 8> gbNoise;  // ширина × полоса частот
	// Шаг LFSR держится ступенькой (как у чипа), а не сглаживается интерполяцией.
	constexpr int GBNoiseHold = 4;
	gbNoise.fill(-1);
	const auto gbDac = [&](uint8 ch) { return (ch == 2) ? (gb[ch].reg[0] & 0x80) != 0 : (gb[ch].reg[2] & 0xF8) != 0; };
	const auto gbNextSweep = [&]() -> int
	{
		GBVoice &v = gb[0];
		const int shift = v.reg[0] & 7;
		const int next = v.shadow + ((v.reg[0] & 8) ? -1 : 1) * (v.shadow >> shift);
		if(next > 0x7FF)
			v.on = false;
		return next;
	};
	const auto gbRefresh = [&](uint8 ch, uint32 when, bool trigger)
	{
		GBVoice &v = gb[ch];
		const uint8 voice = static_cast<uint8>(GBBase + ch);
		static constexpr double WaveLevel[4] = {0.0, 1.0, 0.5, 0.25};
		const double gain = (ch == 2) ? WaveLevel[(v.reg[2] >> 5) & 3] : v.envelope / 15.0;
		// NR50 и NR51: младшие биты — правый выход, старшие — левый.
		const double left = (gbRoute & (0x10 << ch)) ? (1 + (gbMaster >> 4 & 7)) / 8.0 : 0.0;
		const double right = (gbRoute & (0x01 << ch)) ? (1 + (gbMaster & 7)) / 8.0 : 0.0;
		const int volume = std::clamp(static_cast<int>(std::lround(32.0 * gain * (left + right))), 0, 64);
		const int pan = (left + right > 0.0) ? std::clamp(static_cast<int>(std::lround(256.0 * right / (left + right))), 0, 255) : 128;
		if(pan != v.pan)
		{
			pcmEvents.push_back({when, voice, PcmWhat::Pan, -1, 0.0, pan});
			v.pan = pan;
		}
		if(!v.on || !gbPower)
		{
			if(v.playing)
				pcmEvents.push_back({when, voice, PcmWhat::Off});
			v.playing = false;
			return;
		}
		int sound = -1;
		double rate = 0.0;
		if(ch < 2)
		{
			const uint8 duty = v.reg[1] >> 6;
			if(gbDuty[duty] < 0)
			{
				static constexpr uint8 Duty[4] = {0x80, 0x81, 0xE1, 0x7E};
				std::vector<int16> pcmData(32);
				for(size_t i = 0; i < pcmData.size(); i++)
					pcmData[i] = static_cast<int16>(((Duty[duty] >> (i / 4)) & 1) ? 15 * 2048 : -15 * 2048);
				gbDuty[duty] = addPcmSound(std::move(pcmData), 32.0 * MiddleC, 0, "Pulse");
			}
			sound = gbDuty[duty];
			// Импульс — clock / 32 / (2048 − f), восемь ступеней по 4 кадра.
			rate = gbClock / (2048 - v.frequency);
		} else if(ch == 2)
		{
			std::vector<int16> pcmData(256);
			for(size_t i = 0; i < pcmData.size(); i++)
			{
				const uint8 step = static_cast<uint8>(i / 8), byte = gbWave[step / 2];
				pcmData[i] = static_cast<int16>((((step & 1) ? (byte & 15) : (byte >> 4)) - 8) * 2 * 2048);
			}
			sound = addPcmSound(std::move(pcmData), 256.0 * MiddleC, 0, "Wave");
			// Волна — clock / 64 / (2048 − f) на 32 отсчёта, в сэмпле 256 кадров.
			rate = 4.0 * gbClock / (2048 - v.frequency);
		} else
		{
			static constexpr uint8 Divisor[8] = {8, 16, 32, 48, 64, 80, 96, 112};
			const uint8 shift = v.reg[3] >> 4, width = (v.reg[3] >> 3) & 1;
			const uint8 band = static_cast<uint8>(std::min(shift / 5, 3));
			rate = GBNoiseHold * gbClock / (static_cast<double>(Divisor[v.reg[3] & 7]) * (1u << shift));
			const int key = width * 4 + band;
			if(gbNoise[key] < 0)
			{
				// LFSR как в MAME; короткий период — 127 шагов. Полосы частот —
				// разные сэмплы, чтобы нота влезла в диапазон.
				std::vector<int16> pcmData;
				uint16 lfsr = 0x7FFF;
				for(int i = 0; i < (width ? 127 + 256 : 32767); i++)
				{
					const uint16 feedback = ((lfsr >> 1) ^ lfsr) & 1;
					lfsr = static_cast<uint16>((lfsr >> 1) | (feedback << 14));
					if(width)
						lfsr = static_cast<uint16>((lfsr & ~(1 << 6)) | (feedback << 6));
					if(!width || i >= 256)
						pcmData.insert(pcmData.end(), GBNoiseHold, static_cast<int16>((~lfsr & 1) ? 15 * 2048 : -15 * 2048));
				}
				PcmSound noise;
				noise.data = std::move(pcmData);
				noise.rate = GBNoiseHold * gbClock / (8.0 * (1u << (5 * band))) / 16.0;
				noise.loopStart = 0;
				noise.name = width ? "Noise 7" : "Noise";
				pcmSounds.push_back(std::move(noise));
				gbNoise[key] = static_cast<int>(pcmSounds.size() - 1);
			}
			sound = gbNoise[key];
		}
		if(trigger || !v.playing || sound != v.sound)
		{
			pcmVoiceUsed[voice] = true;
			pcmEvents.push_back({when, voice, PcmWhat::On, sound, rate, volume});
		} else
		{
			if(rate != v.rate)
				pcmEvents.push_back({when, voice, PcmWhat::Pitch, -1, rate});
			if(volume != v.volume)
				pcmEvents.push_back({when, voice, PcmWhat::Volume, -1, 0.0, volume});
		}
		v.playing = true;
		v.sound = sound;
		v.rate = rate;
		v.volume = volume;
	};
	// Секвенсор кадров до момента записи: длина на чётных шагах, свип на 2 и 6,
	// огибающая на 7. Включение звука ставит следующим шаг 0.
	const auto gbAdvance = [&](uint32 until)
	{
		for(;;)
		{
			const uint32 at = static_cast<uint32>((gbStep + 1) * 8192.0 * VgmRate / gbClock);
			if(at > until)
				break;
			const uint8 kind = gbStep++ & 7;
			if(!gbPower)
				continue;
			std::array<bool, GBChannels> changed{};
			for(uint8 ch = 0; ch < GBChannels && !(kind & 1); ch++)
			{
				GBVoice &v = gb[ch];
				if(!v.lengthOn)
					continue;
				v.length = (v.length + 1) & ((ch == 2) ? 0xFF : 0x3F);
				if(!v.length && v.on)
				{
					v.on = false;
					changed[ch] = true;
				}
			}
			if(kind == 2 || kind == 6)
			{
				GBVoice &v = gb[0];
				v.sweepCount = (v.sweepCount - 1) & 7;
				const int time = (v.reg[0] >> 4) & 7;
				if(!v.sweepCount)
				{
					v.sweepCount = time;
					if(v.sweepOn && time && v.on)
					{
						const int next = gbNextSweep();
						if(v.on && (v.reg[0] & 7))
						{
							v.frequency = v.shadow = static_cast<uint16>(next);
							gbNextSweep();
						}
						changed[0] = true;
					}
				}
			}
			if(kind == 7)
			{
				for(uint8 ch : {uint8(0), uint8(1), uint8(3)})
				{
					GBVoice &v = gb[ch];
					if(!v.envelopeOn)
						continue;
					v.envelopeCount = (v.envelopeCount - 1) & 7;
					if(v.envelopeCount)
						continue;
					v.envelopeCount = v.reg[2] & 7;
					if(!v.envelopeCount)
						continue;
					const int next = v.envelope + ((v.reg[2] & 8) ? 1 : -1);
					if(next >= 0 && next <= 15)
					{
						v.envelope = next;
						changed[ch] = true;
					} else
					{
						v.envelopeOn = false;
					}
				}
			}
			for(uint8 ch = 0; ch < GBChannels; ch++)
			{
				if(changed[ch])
					gbRefresh(ch, at, false);
			}
		}
	};
	const auto rhythmDecode = [](uint8 drum)
	{
		return DecodeADPCMA(mpt::as_span(YM2608RhythmROM).subspan(YM2608RhythmStart[drum], YM2608RhythmEnd[drum] + 1 - YM2608RhythmStart[drum]));
	};
	// Громкость 0–64 из общего уровня и уровня ударного: шаг 0,75 дБ, как в ymfm.
	// Левый и правый выходы у чипа — независимые ключи: в центре звук идёт в оба
	// уха в полную силу. У нас центр на 6 дБ тише крайней панорамы, поэтому
	// ударный, выведенный в одну сторону, получает вдвое меньшую громкость.
	const auto rhythmGain = [&](uint8 drum)
	{
		const uint8 sides = rhythmLevel[drum] & 0xC0;
		if(!sides)
			return 0;
		const int attenuation = ((rhythmLevel[drum] & 0x1F) ^ 0x1F) + ((rhythmTotal & 0x3F) ^ 0x3F);
		if(attenuation >= 63)
			return 0;
		const double side = (sides == 0xC0) ? 1.0 : 0.5;
		return static_cast<int>(std::lround(64.0 * side * (15 - (attenuation & 7)) / 15.0 / static_cast<double>(1 << (attenuation >> 3))));
	};
	const auto rhythmPanning = [&](uint8 drum)
	{
		const uint8 sides = rhythmLevel[drum] & 0xC0;
		return (sides == 0x80) ? 0 : (sides == 0x40) ? 255 : 128;
	};
	// OKIM6295: образ ROM (блок 0x8B), банки NMK112 и запуск фраз.
	struct OkiChip
	{
		std::vector<uint8> rom;
		std::array<uint8, 4> nmkBank{};
		uint8 nmkFlags = 0, bank = 0;
		int pendingPhrase = -1;
		bool pin7 = false;
	};
	std::array<OkiChip, 2> oki;
	for(auto &chip : oki)
		chip.pin7 = header.okiPin7;
	// RF5C164 (Mega CD): 64 КБ памяти волн, восемь голосов. Голос шагает по
	// памяти с дробным шагом, байт 0xFF — переход на точку петли. Драйвер
	// часто подкачивает звук в память на ходу (кольцевой буфер), поэтому мы
	// повторяем чтение чипа по времени и собираем для каждого нажатия байты,
	// которые голос реально прочитал, — по одному на адрес. Это и есть звук
	// ноты на родной скорости, а шаг — её частота.
	struct RfVoice
	{
		uint8 env = 0xFF, pan = 0xFF, start = 0;
		uint16 step = 0, loop = 0;
		bool enabled = false;
		uint16 position = 0;
		uint32 fraction = 0;
		std::vector<int16> heard;
		std::vector<uint8> heardRaw;
		// Снимок сэмпла в момент нажатия: от начала до 0xFF и точка петли.
		std::vector<uint8> snapshot;
		uint32 snapshotLoop = uint32_max;
		int onEvent = -1;
		double noteRate = 0.0;
		int volume = -1, panning = -1;
	};
	std::array<RfVoice, RFChannels> rf;
	std::map<uint32, int> rfSoundAt;  // место в банке сэмплов -> звук
	std::vector<uint8> rfRam(65536, 0);
	uint8 rfBank = 0, rfSelected = 0;
	bool rfRunning = false;
	double rfTicks = 0.0;
	const double rfRate = header.rfClock / 384.0;
	const auto rfByte = [](uint8 b) { return static_cast<int16>(((b & 0x80) ? (b & 0x7F) : -(b & 0x7F)) * 256); };
	const auto rfAdvance = [&](uint32 when)
	{
		if(!header.rfClock)
			return;
		const double target = when * rfRate / VgmRate;
		const uint64 ticks = static_cast<uint64>(std::max(0.0, std::floor(target - rfTicks)));
		rfTicks += static_cast<double>(ticks);
		if(!rfRunning)
			return;
		for(auto &v : rf)
		{
			if(!v.enabled || v.onEvent < 0 || !v.step)
				continue;
			for(uint64 t = 0; t < ticks; t++)
			{
				v.fraction += v.step;
				while(v.fraction >= 2048)
				{
					v.fraction -= 2048;
					v.position++;
					uint8 b = rfRam[v.position];
					if(b == 0xFF)
					{
						v.position = v.loop;
						b = rfRam[v.position];
					}
					if(v.heard.size() < MAX_SAMPLE_LENGTH)
					{
						v.heard.push_back(rfByte(b == 0xFF ? 0 : b));
						v.heardRaw.push_back(b);
					}
				}
			}
		}
	};
	const auto rfRateOf = [&](const RfVoice &v) { return rfRate * v.step / 2048.0; };
	const auto rfLevel = [&](const RfVoice &v, int &volume, int &panning)
	{
		const int left = v.pan & 15, right = v.pan >> 4;
		volume = std::clamp((v.env * std::max(left, right) * 64 + 255 * 15 / 2) / (255 * 15), 0, 64);
		panning = (left + right) ? (right * 255 + (left + right) / 2) / (left + right) : 128;
	};
	// Нота RF5C164 разбирается после чтения всего файла: только тогда
	// известно, какие страницы памяти драйвер переписывал на ходу.
	struct RfNote
	{
		std::vector<int16> heard;
		std::vector<uint8> heardRaw, snapshot;
		uint32 snapshotLoop = uint32_max;
		uint8 start = 0;
		double noteRate = 0.0;
		int onEvent = -1;
	};
	std::vector<RfNote> rfNotes;
	std::array<uint32, 256> rfPageWrites{};  // сколько раз писали в страницу 256 байт
	const auto rfTouch = [&](uint32 from, uint32 count)
	{
		if(!count)
			return;
		const uint32 last = std::min<uint32>(from + count - 1, 0xFFFF);
		for(uint32 page = (from & 0xFFFF) >> 8; page <= (last >> 8); page++)
			rfPageWrites[page]++;
	};
	// Страница, в которую писали много раз, — буфер подкачки, а не сэмпл.
	const auto rfStreamed = [&](uint8 start, size_t length)
	{
		const uint32 first = static_cast<uint32>(start), last = std::min<uint32>((static_cast<uint32>(start) * 256 + static_cast<uint32>(length)) >> 8, 255);
		for(uint32 page = first; page <= last; page++)
		{
			if(rfPageWrites[page] > 8)
				return true;
		}
		return false;
	};
	const auto rfResolve = [&](RfNote &n, bool loopsOnly) -> bool
	{
		int sound = -1;
		// Драйвер подкачивает в память куски своего банка сэмплов (блок
		// данных типа 2) подряд. Если услышанное нашлось в банке, звук — это
		// место в банке: одно и то же место — один инструмент, даже если ноты
		// были разной длины или начинались в разных местах памяти.
		// Память под нотой не менялась: услышанное — это снимок, а дальше
		// повторы его петли. Тогда инструмент — сам сэмпл с петлёй, как в
		// памяти чипа, и звучит как надо при любой длине ноты.
		if(!n.snapshot.empty() && n.snapshot.size() >= 16 && !rfStreamed(n.start, n.snapshot.size()))
		{
			const size_t length = n.snapshot.size();
			bool same = true;
			for(size_t i = 0; i < n.heardRaw.size() && same; i++)
			{
				size_t at = i;
				if(at >= length)
				{
					if(n.snapshotLoop == uint32_max)
					{
						same = false;
						break;
					}
					at = n.snapshotLoop + (at - length) % (length - n.snapshotLoop);
				}
				same = (n.heardRaw[i] == n.snapshot[at]);
			}
			if(same)
			{
				std::vector<int16> sampleData(length);
				for(size_t i = 0; i < length; i++)
					sampleData[i] = rfByte(n.snapshot[i]);
				sound = addPcmSound(std::move(sampleData), n.noteRate, n.snapshotLoop, "RF");
			}
		}
		const auto &bank = streamData[0x02];
		// Петля, которую делает драйвер: он подкачивает из банка сэмпл целиком,
		// а потом раз за разом его петлевой кусок. Раскладываем услышанное на
		// куски банка; вид «[X..Y), затем [L..Y), [L..Y)…» — это сэмпл X..Y с
		// петлёй от L, и инструмент получает настоящую петлю.
		if(sound < 0 && n.heardRaw.size() >= 64 && !bank.empty())
		{
			std::vector<std::pair<uint32, uint32>> pieces;  // начало в банке, длина
			size_t i = 0;
			bool ok = true;
			while(i < n.heardRaw.size() && ok)
			{
				const size_t left = n.heardRaw.size() - i;
				// Продолжение прошлого куска или новое место: сначала пробуем
				// петлю (начало второго куска), потом поиск по банку.
				uint32 at = uint32_max;
				const auto runFrom = [&](uint32 candidate)
				{
					size_t len = 0;
					while(len < left && candidate + len < bank.size() && bank[candidate + len] == n.heardRaw[i + len])
						len++;
					return len;
				};
				if(pieces.size() >= 2 && runFrom(pieces[1].first) >= std::min<size_t>(left, 16))
					at = pieces[1].first;
				if(at == uint32_max)
				{
					if(left < 16)
					{
						ok = false;
						break;
					}
					const std::boyer_moore_horspool_searcher searcher(n.heardRaw.begin() + i, n.heardRaw.begin() + i + 16);
					const auto found = std::search(bank.begin(), bank.end(), searcher);
					if(found == bank.end())
					{
						ok = false;
						break;
					}
					at = static_cast<uint32>(std::distance(bank.begin(), found));
				}
				const size_t len = runFrom(at);
				if(!len)
				{
					ok = false;
					break;
				}
				pieces.emplace_back(at, static_cast<uint32>(len));
				i += len;
				if(pieces.size() > 4096)
					ok = false;
			}
			// Петля — первый прыжок на место банка, которое уже звучало. Сэмпл —
			// всё до прыжка, петля — от того места; остаток ноты обязан по ней
			// циклиться, иначе это не петля.
			if(ok && pieces.size() >= 2)
			{
				size_t offset = pieces[0].second;
				for(size_t k = 1; k < pieces.size() && sound < 0; k++)
				{
					const uint32 target = pieces[k].first;
					size_t loopAt = SIZE_MAX, earlier = 0;
					for(size_t m = 0; m < k; m++)
					{
						if(target >= pieces[m].first && target < pieces[m].first + pieces[m].second)
						{
							loopAt = earlier + (target - pieces[m].first);
							break;
						}
						earlier += pieces[m].second;
					}
					if(loopAt != SIZE_MAX)
					{
						const size_t loopEnd = offset, loopLength = loopEnd - loopAt;
						bool cycles = loopLength > 0;
						for(size_t t = loopEnd; t < n.heardRaw.size() && cycles; t++)
							cycles = n.heardRaw[t] == n.heardRaw[loopAt + (t - loopEnd) % loopLength];
						if(cycles)
						{
							std::vector<int16> sampleData(n.heard.begin(), n.heard.begin() + loopEnd);
							sound = addPcmSound(std::move(sampleData), n.noteRate, static_cast<uint32>(loopAt), "RF");
						}
						break;
					}
					offset += pieces[k].second;
				}
			}
		}
		if(loopsOnly)
		{
			if(sound >= 0)
				pcmEvents[n.onEvent].sound = sound;
			return sound >= 0;
		}
		// Нота не дошла до петли, но это начало уже известного зацикленного
		// звука: берём его, тогда и у короткой ноты инструмент с петлёй.
		for(size_t k = 0; k < pcmSounds.size() && sound < 0; k++)
		{
			const PcmSound &known = pcmSounds[k];
			if(known.loopStart != uint32_max && known.name == "RF" && n.heard.size() >= 64 && n.heard.size() <= known.data.size()
				&& std::equal(n.heard.begin(), n.heard.end(), known.data.begin()))
				sound = static_cast<int>(k);
		}
		if(sound < 0 && n.heardRaw.size() >= 32 && !bank.empty())
		{
			// Ищем по первому окну, где звук меняется: начало из одинаковых
			// байт (тишина) нашлось бы в первом же пустом месте банка.
			size_t window = 0;
			while(window + 32 <= n.heardRaw.size()
				&& std::all_of(n.heardRaw.begin() + window, n.heardRaw.begin() + window + 32, [&](uint8 x) { return x == n.heardRaw[window]; }))
				window += 32;
			if(window + 32 <= n.heardRaw.size())
			{
				const std::boyer_moore_horspool_searcher searcher(n.heardRaw.begin() + window, n.heardRaw.begin() + window + 32);
				auto from = bank.begin();
				while(sound < 0)
				{
					const auto found = std::search(from, bank.end(), searcher);
					if(found == bank.end())
						break;
					from = found + 1;
					const size_t foundAt = static_cast<size_t>(std::distance(bank.begin(), found));
					if(foundAt < window)
						continue;
					const uint32 at = static_cast<uint32>(foundAt - window);
					// Склеиваем, только если вся нота совпала с банком байт в байт.
					if(at + n.heardRaw.size() > bank.size() || !std::equal(n.heardRaw.begin(), n.heardRaw.end(), bank.begin() + at))
						continue;
					if(const auto known = rfSoundAt.find(at); known != rfSoundAt.end())
					{
						sound = known->second;
						if(n.heard.size() > pcmSounds[sound].data.size())
							pcmSounds[sound].data = std::move(n.heard);
					} else
					{
						PcmSound made;
						made.data = std::move(n.heard);
						made.rate = n.noteRate;
						made.name = "RF";
						pcmSounds.push_back(std::move(made));
						sound = static_cast<int>(pcmSounds.size() - 1);
						rfSoundAt[at] = sound;
					}
				}
			}
		}
		if(sound < 0)
			sound = addPrefixSound(std::move(n.heard), n.noteRate, "RF");
		pcmEvents[n.onEvent].sound = sound;
		return true;
	};
	const auto rfFinish = [&](uint8 index, uint32 when)
	{
		RfVoice &v = rf[index];
		if(v.onEvent < 0)
			return;
		RfNote note;
		note.heard = std::move(v.heard);
		note.heardRaw = std::move(v.heardRaw);
		note.snapshot = std::move(v.snapshot);
		note.snapshotLoop = v.snapshotLoop;
		note.start = v.start;
		note.noteRate = v.noteRate;
		note.onEvent = v.onEvent;
		rfNotes.push_back(std::move(note));
		v.heard.clear();
		v.heardRaw.clear();
		v.snapshot.clear();
		pcmEvents.push_back({when, static_cast<uint8>(RFBase + index), PcmWhat::Off});
		v.onEvent = -1;
	};
	const auto rfKeyOn = [&](uint8 index, uint32 when)
	{
		RfVoice &v = rf[index];
		rfFinish(index, when);
		v.position = static_cast<uint16>(v.start << 8);
		v.fraction = 0;
		v.heard.clear();
		uint8 b = rfRam[v.position];
		if(b == 0xFF)
		{
			v.position = v.loop;
			b = rfRam[v.position];
		}
		v.heardRaw.clear();
		v.snapshot.clear();
		v.snapshotLoop = uint32_max;
		{
			const uint32 first = static_cast<uint32>(v.start) << 8;
			for(uint32 a = first; a < 0x10000 && rfRam[a] != 0xFF; a++)
				v.snapshot.push_back(rfRam[a]);
			if(v.loop >= first && v.loop < first + v.snapshot.size())
				v.snapshotLoop = v.loop - first;
		}
		v.heard.push_back(rfByte(b == 0xFF ? 0 : b));
		v.heardRaw.push_back(b);
		v.noteRate = rfRateOf(v);
		rfLevel(v, v.volume, v.panning);
		const uint8 voice = static_cast<uint8>(RFBase + index);
		pcmVoiceUsed[voice] = true;
		pcmEvents.push_back({when, voice, PcmWhat::Pan, -1, 0.0, v.panning});
		pcmEvents.push_back({when, voice, PcmWhat::On, -1, v.noteRate, v.volume});
		v.onEvent = static_cast<int>(pcmEvents.size() - 1);
	};
	const auto okiByte = [](const OkiChip &chip, uint8 chipIndex, uint32 address) -> uint8
	{
		address &= 0x3FFFF;
		uint32 physical;
		if(chip.nmkFlags & 0x80)
		{
			// NMK112: четыре окна по 64 КБ, у каждого свой банк. Если таблица фраз
			// постраничная, её четверти по 256 байт берутся из банков окон.
			if(address < 0x400 && (chip.nmkFlags & (1 << chipIndex)))
				physical = (static_cast<uint32>(chip.nmkBank[(address >> 8) & 3]) << 16) | address;
			else
				physical = (static_cast<uint32>(chip.nmkBank[(address >> 16) & 3]) << 16) | (address & 0xFFFF);
		} else
		{
			physical = (static_cast<uint32>(chip.bank) << 18) | address;
		}
		return physical < chip.rom.size() ? chip.rom[physical] : uint8(0);
	};
	// АДИКМ OKI (как у MAME): 49 шагов, 12-битный сигнал, старший полубайт первый.
	const auto okiDecode = [&](const OkiChip &chip, uint8 chipIndex, uint32 start, uint32 end) -> std::vector<int16>
	{
		static const auto diffTable = []()
		{
			std::array<int, 49 * 16> table{};
			for(int step = 0; step < 49; step++)
			{
				const int value = static_cast<int>(std::floor(16.0 * std::pow(11.0 / 10.0, step)));
				for(int nib = 0; nib < 16; nib++)
				{
					int diff = value / 8;
					if(nib & 1)
						diff += value / 4;
					if(nib & 2)
						diff += value / 2;
					if(nib & 4)
						diff += value;
					table[step * 16 + nib] = (nib & 8) ? -diff : diff;
				}
			}
			return table;
		}();
		static constexpr int IndexShift[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
		std::vector<int16> out;
		if(end < start)
			return out;
		const uint32 bytes = std::min<uint32>(end - start + 1, 0x40000);
		out.reserve(bytes * 2);
		int signal = -2, step = 0;
		for(uint32 n = 0; n < bytes * 2; n++)
		{
			const uint8 byte = okiByte(chip, chipIndex, start + n / 2);
			const int nibble = (n & 1) ? (byte & 15) : (byte >> 4);
			signal = std::clamp(signal + diffTable[step * 16 + nibble], -2048, 2047);
			step = std::clamp(step + IndexShift[nibble & 7], 0, 48);
			out.push_back(static_cast<int16>(signal * 16));
		}
		return out;
	};
	std::vector<VgmEvent> events;
	uint32 sample = 0;
	// Канал 3, разложенный на операторы: у каждого свои высота, клавиша и канал модуля.
	const bool splitChannel3 = header.opn2Clock && HasSplitChannel3(data, header.dataOffset);
	struct ExtOperator
	{
		ModCommand::NOTE sounding = NOTE_NONE, pitchNote = NOTE_NONE;
		int fine = 0x80;
	};
	std::array<ExtOperator, 4> extOps;
	uint8 extKeys = 0;
	const auto extHertz = [&](uint8 op)
	{
		static constexpr uint8 Low[4] = {0xA9, 0xAA, 0xA8, 0xA2}, High[4] = {0xAD, 0xAE, 0xAC, 0xA6};
		const size_t source = (registers[0][0x27] & 0xC0) ? op : 3;
		const uint8 high = registers[0][High[source]];
		const int number = ((high & 7) << 8) | registers[0][Low[source]];
		return number * static_cast<double>(header.opn2Clock) / (144.0 * std::pow(2.0, 20 - ((high >> 3) & 7)));
	};
	// Тембр оператора: алгоритм (обратная связь — у первого) и его регистры.
	// Уровень ведут эффекты 12xx–15xx, поэтому тембров он не плодит.
	const auto extPatch = [&](uint8 op) -> int
	{
		FMVoice voice;
		voice.patch[0] = registers[0][0xB0 + ExtChannel] & (op ? 0x07 : 0x3F);
		for(uint8 r = 0; r < 7; r++)
			voice.patch[1 + op * 7 + r] = registers[0][OperatorRegister[r] + OperatorOffset[op] + ExtChannel] & RegisterMask[r];
		const uint8 b4 = registers[0][0xB4 + ExtChannel];
		voice.lfo[FMLfoAMS] = (b4 >> 4) & 3;
		voice.lfo[FMLfoFMS] = b4 & 7;
		voice.lfo[FMLfoFlags] = static_cast<uint8>(((op + 1) << FMLfoExt3Shift) | FMLfoExt3FullVolume);
		if((registers[0][0x22] & 0x08) && (b4 & 0x37))
		{
			voice.lfo[FMLfoFlags] |= FMLfoSetChip;
			voice.lfo[FMLfoRate] = registers[0][0x22] & 7;
		}
		const size_t level = 1 + op * 7 + 1;
		for(size_t i = 0; i < patches.size(); i++)
		{
			voice.patch[level] = patches[i].patch[level];
			if(patches[i] == voice)
				return static_cast<int>(i);
		}
		voice.patch[level] = registers[0][0x40 + OperatorOffset[op] + ExtChannel] & 0x7F;
		patches.push_back(voice);
		return static_cast<int>(patches.size() - 1);
	};
	const auto extPitch = [&](uint8 op)
	{
		ExtOperator &state = extOps[op];
		const double hertz = extHertz(op);
		if(state.pitchNote == NOTE_NONE || NoteFromFrequency(hertz) == NOTE_NONE)
			return;
		VgmEvent event{sample, static_cast<uint8>(ExtBase + op), NOTE_NONE, 255, -1};
		const double exact = ExactNote(hertz);
		const bool keyed = state.sounding != NOTE_NONE;
		if(std::abs(exact - state.pitchNote) > 127.0 / 128.0 && (keyed || tickMedian))
		{
			event.note = NoteFromFrequency(hertz);
			event.legato = true;
			event.released = !keyed;
			if(keyed)
				state.sounding = event.note;
			state.pitchNote = event.note;
		}
		if(const int fine = FineFromOffset(exact - state.pitchNote); fine != state.fine)
			event.fine = state.fine = fine;
		if(event.legato || event.fine >= 0)
			events.push_back(event);
	};
	const auto extLevel = [&](uint8 op)
	{
		std::array<int8, 4> level{-1, -1, -1, -1};
		level[op] = static_cast<int8>(registers[0][0x40 + OperatorOffset[op] + ExtChannel] & 0x7F);
		return level;
	};
	const auto extStrike = [&](uint8 op)
	{
		const double hertz = extHertz(op);
		const auto note = NoteFromFrequency(hertz);
		if(note == NOTE_NONE)
			return;
		ExtOperator &state = extOps[op];
		const int fine = FineFromOffset(ExactNote(hertz) - note);
		events.push_back({sample, static_cast<uint8>(ExtBase + op), note, 255, extPatch(op), -1, false, fine != state.fine ? fine : -1, extLevel(op)});
		state.fine = fine;
		state.sounding = state.pitchNote = note;
	};
	// LFO посреди ноты: драйверы Tiny Toon и Thunder Force IV ведут глубину
	// вибрато (0xB4) и скорость LFO (0x22), пока нота звучит. Глубину канала
	// ставит нота (из инструмента), дальше её меняют эффекты. Скорость — общая,
	// пишется в то же время, что в логе: LFO идёт непрерывно, и фаза слышна.
	std::array<uint8, FMChannels> engineLfoDepth{};
	std::vector<std::pair<uint32, uint8>> lfoSpeeds{{0, uint8(0)}};
	bool lfoFollowed = false;
	const auto followLfo = [&](uint8 channel)
	{
		const uint8 b4 = registers[channel < 3 ? 0 : 1][0xB4 + channel % 3] & 0x37;
		if(b4 == engineLfoDepth[channel])
			return;
		VgmEvent event{};
		event.sample = sample;
		event.channel = channel;
		event.volume = 255;
		event.lfoDepth = static_cast<int8>(engineLfoDepth[channel] = b4);
		events.push_back(event);
		lfoFollowed = true;
	};
	size_t pos = header.dataOffset;

	// Громкость канала FM — это уровень его несущих операторов. Берём самый
	// громкий из них: он и слышен, а разницу между несущими несёт тембр.
	const auto carrierBase = [&](uint8 channel) -> uint8
	{
		const uint8 port = channel < 3 ? 0 : 1;
		const uint8 slot = channel % 3;
		const uint8 carriers = CarrierMask[registers[port][0xB0 + slot] & 7];
		uint8 base = 127;
		for(uint8 op = 0; op < 4; op++)
		{
			if(carriers & (1u << op))
				base = std::min<uint8>(base, registers[port][0x40 + OperatorOffset[op] + slot] & 0x7F);
		}
		return std::min<uint8>(base, 63);  // Ниже этого колонка громкости не достаёт
	};
	const auto volumeFromBase = [](uint8 base) -> uint8
	{
		return static_cast<uint8>(std::clamp(64 - static_cast<int>(base), 1, 64));
	};

	// Тембр и громкость ноты: снимок регистров канала в момент включения.
	//
	// Громкость в YM2612 это уровень несущих операторов, и драйвер игры двигает
	// именно его. Если оставить уровень в тембре, каждая нота другой громкости
	// заводит новый инструмент, а колонка громкости остаётся пустой и ни на что
	// не влияет. Поэтому общий уровень несущих уходит в колонку, а в тембре
	// остаётся только их баланс между собой: движок потом складывает одно с
	// другим обратно и выдаёт чипу исходный уровень.
	const auto patchAndVolume = [&](uint8 channel) -> std::pair<int, uint8>
	{
		const uint8 port = channel < 3 ? 0 : 1;
		const uint8 slot = channel % 3;
		OPN2Patch patch{};
		patch[0] = registers[port][0xB0 + slot] & 0x3F;
		for(uint8 op = 0; op < 4; op++)
		{
			for(uint8 r = 0; r < 7; r++)
			{
				patch[1 + op * 7 + r] = registers[port][OperatorRegister[r] + OperatorOffset[op] + slot] & RegisterMask[r];
			}
		}
		const uint8 carriers = CarrierMask[patch[0] & 7];
		const uint8 base = carrierBase(channel);
		for(uint8 op = 0; op < 4; op++)
		{
			if(carriers & (1u << op))
				patch[1 + op * 7 + 1] = static_cast<uint8>(patch[1 + op * 7 + 1] - std::min(patch[1 + op * 7 + 1], base));
		}
		const uint8 volume = volumeFromBase(base);
		FMVoice voice;
		voice.patch = patch;
		// LFO канала: чувствительность AMS/FMS в B4, общий LFO в 0x22.
		const uint8 b4 = registers[port][0xB4 + slot];
		voice.lfo[FMLfoAMS] = (b4 >> 4) & 3;
		voice.lfo[FMLfoFMS] = b4 & 7;
		if((registers[0][0x22] & 0x08) && (b4 & 0x37))
		{
			voice.lfo[FMLfoFlags] = FMLfoSetChip;
			voice.lfo[FMLfoRate] = registers[0][0x22] & 7;
		}
		return {findPatch(voice), volume};
	};

	// То же для YM2151: регистры оператора идут через 0x20, операторы
	// M1, C1, M2, C2 лежат со сдвигом 0, 16, 8, 24.
	static constexpr uint8 OPMOperatorOffset[] = {0, 16, 8, 24};
	static constexpr uint8 OPMRegisterMask[] = {0x7F, 0x7F, 0xDF, 0x9F, 0xDF, 0xFF};
	const auto opmCarrierBase = [&](uint8 channel) -> uint8
	{
		const uint8 carriers = CarrierMask[opm[0x20 + channel] & 7];
		uint8 base = 127;
		for(uint8 op = 0; op < 4; op++)
		{
			if(carriers & (1u << op))
				base = std::min<uint8>(base, opm[0x60 + OPMOperatorOffset[op] + channel] & 0x7F);
		}
		return std::min<uint8>(base, 63);
	};
	const auto opmPatchAndVolume = [&](uint8 channel) -> std::pair<int, uint8>
	{
		FMVoice voice;
		voice.opm = true;
		voice.patch[0] = opm[0x20 + channel] & 0x3F;
		for(uint8 op = 0; op < 4; op++)
		{
			for(uint8 r = 0; r < 6; r++)
				voice.patch[1 + op * 7 + r] = opm[0x40 + r * 0x20 + OPMOperatorOffset[op] + channel] & OPMRegisterMask[r];
		}
		const uint8 carriers = CarrierMask[voice.patch[0] & 7];
		const uint8 base = opmCarrierBase(channel);
		for(uint8 op = 0; op < 4; op++)
		{
			if(carriers & (1u << op))
				voice.patch[1 + op * 7 + 1] = static_cast<uint8>(voice.patch[1 + op * 7 + 1] - std::min(voice.patch[1 + op * 7 + 1], base));
		}
		const uint8 pmsAms = opm[0x38 + channel];
		voice.lfo[FMLfoAMS] = pmsAms & 3;
		voice.lfo[FMLfoFMS] = (pmsAms >> 4) & 7;
		if(pmsAms & 0x73)
		{
			voice.lfo[FMLfoFlags] = FMLfoSetChip;
			voice.lfo[FMLfoRate] = opm[0x18];
			voice.lfo[FMLfoAMD] = opmAMD;
			voice.lfo[FMLfoPMD] = opmPMD;
			voice.lfo[FMLfoWave] = opm[0x1B] & 3;
		}
		return {findPatch(voice), volumeFromBase(base)};
	};
	// Высота YM2151 из KC и KF: нота с дробью в шкале FM.
	const auto opmExactNote = [&](uint8 channel) -> double
	{
		const uint8 kc = opm[0x28 + channel];
		const int code = OPMKeyCode[kc & 15];
		if(code < 0)
			return -1.0;
		const double key = (kc >> 4) * 12 + code + (opm[0x30 + channel] >> 2) / 64.0;
		// Ключ 56 — ля первой октавы, 440 Гц при штатной частоте 3,579545 МГц.
		const double hertz = 440.0 * std::pow(2.0, (key - 56.0) / 12.0) * header.opmClock / 3579545.0;
		// Голоса YM2151 в движке звучат на октаву ниже YM2612 при той же ноте
		// (сверено по кадрам с логом), поэтому сдвиг шкалы у них нулевой.
		return ExactNote(hertz, 0);
	};
	const auto opmPitchChanged = [&](uint8 channel)
	{
		const uint8 voiceIndex = static_cast<uint8>(OPMBase + channel);
		if(opmPitchNote[channel] == NOTE_NONE)
			return;
		const double exact = opmExactNote(channel);
		if(exact < static_cast<int>(NOTE_MIN) || exact > static_cast<int>(NOTE_MAX))
			return;
		const bool keyed = opmSounding[channel] != NOTE_NONE;
		VgmEvent event{sample, voiceIndex, NOTE_NONE, 255, -1};
		if(std::abs(exact - opmPitchNote[channel]) > 127.0 / 128.0 && keyed)
		{
			event.note = static_cast<ModCommand::NOTE>(std::lround(exact));
			event.legato = true;
			opmSounding[channel] = event.note;
			opmPitchNote[channel] = event.note;
		}
		const int fine = FineFromOffset(exact - opmPitchNote[channel]);
		if(fine != opmFine[channel])
		{
			event.fine = fine;
			opmFine[channel] = fine;
		}
		if(event.legato || event.fine >= 0)
			events.push_back(event);
	};

	// YM2413 (OPLL). Мелодический голос играет инструмент OPL: у обеих
	// микросхем два оператора и одни и те же поля регистров, тембр берётся
	// снимком в момент нажатия (свой тембр — из регистров 0–7, прочие — из ПЗУ).
	// Громкость канала — уровень несущей, она уходит в колонку. Ударные режима
	// ритма — сэмплы, снятые с emu2413 для каждой высоты, на которой они звучат.
	std::array<uint8, 0x40> opll{};
	std::array<ModCommand::NOTE, OPLLChannels> opllSounding, opllPitchNote;
	opllSounding.fill(NOTE_NONE);
	opllPitchNote.fill(NOTE_NONE);
	std::array<int, OPLLChannels> opllFine, opllVolume;
	int64 opllUserChanged = -1;
	opllFine.fill(-1);
	opllVolume.fill(-1);
	std::array<int, OPLLDrums> opllDrumVolume;
	opllDrumVolume.fill(-1);
	std::array<bool, VgmChannels> opllVoiceUsed{};
	struct OPLLVoice { OPLPatch patch{}; uint8 tone = 0; };
	std::vector<OPLLVoice> opllPatches;
	std::map<uint64, int> opllDrumSound;
	const double opllRate = header.opllClock / 72.0;
	const auto opllExactNote = [&](uint8 channel) -> double
	{
		const uint16 fnum = static_cast<uint16>(opll[0x10 + channel] | ((opll[0x20 + channel] & 1) << 8));
		const uint8 block = (opll[0x20 + channel] >> 1) & 7;
		if(!fnum)
			return -1.0;
		// Голос OPL у движка: до пятой октавы — 261,6 Гц.
		return ExactNote(fnum * opllRate / std::exp2(19 - block), 0);
	};
	const auto opllPatchOf = [&](uint8 channel) -> int
	{
		const uint8 tone = opll[0x30 + channel] >> 4;
		const uint8 *r = tone ? &YM2413Tones[tone * 8] : opll.data();
		OPLLVoice voice;
		voice.tone = tone;
		voice.patch = YM2413ToneToOPL(r, (opll[0x20 + channel] & 0x20) != 0);
		const OPLPatch &p = voice.patch;
		for(size_t i = 0; i < opllPatches.size(); i++)
		{
			if(opllPatches[i].patch == p)
				return OPLLPatchTag + static_cast<int>(i);
		}
		opllPatches.push_back(voice);
		return OPLLPatchTag + static_cast<int>(opllPatches.size() - 1);
	};
	OPLLog oplLog{header.oplChips};
	// Громкость чипа из заголовка — это баланс чипов: одному OPL она ни к чему.
	const bool oplAlone = !(header.opn2Clock || header.opmClock || header.psgClock || header.rfClock || header.pwmClock || header.okiClock || header.ymzClock
		|| header.hucClock || header.gbClock || header.ayClock || header.opllClock);
	const auto opllChannelVolume = [&](uint8 channel) { return volumeFromBase(static_cast<uint8>((opll[0x30 + channel] & 15) * 4)); };
	const auto opllPitchChanged = [&](uint8 channel)
	{
		const uint8 voiceIndex = static_cast<uint8>(OPLLBase + channel);
		if(opllSounding[channel] == NOTE_NONE)
			return;
		const double exact = opllExactNote(channel);
		if(exact < static_cast<int>(NOTE_MIN) || exact > static_cast<int>(NOTE_MAX))
			return;
		VgmEvent event{sample, voiceIndex, NOTE_NONE, 255, -1};
		if(std::abs(exact - opllPitchNote[channel]) > 127.0 / 128.0)
		{
			event.note = static_cast<ModCommand::NOTE>(std::lround(exact));
			event.legato = true;
			opllSounding[channel] = event.note;
			opllPitchNote[channel] = event.note;
		}
		const int fine = FineFromOffset(exact - opllPitchNote[channel]);
		if(fine != opllFine[channel])
		{
			event.fine = fine;
			opllFine[channel] = fine;
		}
		if(event.legato || event.fine >= 0)
			events.push_back(event);
	};
	// Ударные: 0 бочка (бит 4 регистра 0x0E), 1 малый, 2 том, 3 тарелка,
	// 4 хай-хэт (бит 0). Высоту бочке задаёт канал 7, малому — 8, тому — 9,
	// тарелке и хай-хэту — каналы 8 и 9 вместе.
	static constexpr const char *OPLLDrumNames[OPLLDrums] = {"Bass Drum", "Snare", "Tom", "Top Cymbal", "Hi-Hat"};
	const auto opllDrumLevel = [&](uint8 drum) -> int
	{
		static constexpr uint8 Reg[OPLLDrums] = {0x36, 0x37, 0x38, 0x38, 0x37};
		static constexpr uint8 Shift[OPLLDrums] = {0, 0, 4, 0, 4};
		const uint8 attenuation = (opll[Reg[drum]] >> Shift[drum]) & 15;  // шаг 3 дБ
		return static_cast<int>(std::lround(64.0 * std::pow(10.0, -3.0 * attenuation / 20.0)));
	};
	const auto opllDrumHit = [&](uint8 drum)
	{
		uint64 key = drum;
		const auto addChannel = [&](uint8 channel) { key |= static_cast<uint64>(opll[0x10 + channel] | ((opll[0x20 + channel] & 0x0F) << 8)) << (3 + 12 * (channel - 6)); };
		if(drum == 0)
			addChannel(6);
		if(drum == 1 || drum >= 3)
			addChannel(7);
		if(drum >= 2)
			addChannel(8);
		int sound;
		if(const auto found = opllDrumSound.find(key); found != opllDrumSound.end())
		{
			sound = found->second;
		} else
		{
			std::array<uint16, 3> frequency{};
			for(uint8 channel = 0; channel < 3; channel++)
				frequency[channel] = static_cast<uint16>(opll[0x16 + channel] | ((opll[0x26 + channel] & 0x0F) << 8));
			auto pcm = RenderYM2413Drum(header.opllClock, drum, frequency);
			if(header.opllGain != ChipVolumeUnity)
			{
				for(int16 &v : pcm)
					v = mpt::saturate_cast<int16>(Util::muldivr(v, header.opllGain, ChipVolumeUnity));
			}
			sound = addPcmSound(std::move(pcm), opllRate, uint32_max, OPLLDrumNames[drum]);
			opllDrumSound[key] = sound;
		}
		if(sound < 0)
			return;
		const uint8 voice = static_cast<uint8>(OPLLDrumBase + drum);
		pcmVoiceUsed[voice] = true;
		opllDrumVolume[drum] = opllDrumLevel(drum);
		pcmEvents.push_back({sample, voice, PcmWhat::On, sound, opllRate, opllDrumVolume[drum]});
	};

	// ADPCM-B YM2608 и Y8950 (как в ymfm): память из блоков 0x81 и 0x88 или
	// записанная через регистр данных, регистры порта 1 0x00–0x0D (у Y8950 —
	// 0x07–0x12). Звук — кусок памяти от начала до конца, разжатый дельта-T;
	// голос читает его со скоростью delta-N / 65536 от частоты FM.
	// Повтор начинает тот же звук заново, поэтому петля — весь звук.
	const auto y8950 = std::find_if(header.oplChips.begin(), header.oplChips.end(), [](const OPLLogChip &chip) { return chip.type == OPLChipType::Y8950 && !chip.second; });
	const bool adpcmY8950 = !header.opna && y8950 != header.oplChips.end();
	const double adpcmClock = adpcmY8950 ? y8950->Rate() : header.opn2Clock / 144.0;
	std::vector<uint8> adpcmMemory;
	uint32 adpcmWriteAt = 0;
	std::array<uint8, 0x10> adpcmReg{};
	if(adpcmY8950)
		adpcmReg[0x01] = 0xC0;
	std::map<uint64, int> adpcmSounds;
	bool adpcmPlaying = false;
	int adpcmVolume = -1, adpcmPan = -1;
	double adpcmNoteRate = 0.0;
	const auto adpcmRate = [&]() { return (adpcmReg[0x09] | (adpcmReg[0x0A] << 8)) * adpcmClock / 65536.0; };
	// Громкость — level / 4, данные × 0,735: так звук ADPCM-B стоит к ударным
	// ритма (они сверены раньше) как в ymfm (синтетический лог, удар и звук по
	// очереди). Один выход — вдвое тише, как у ритма (центр у нас на 6 дБ тише
	// крайней панорамы).
	const auto adpcmGain = [&]() -> int
	{
		const uint8 sides = adpcmReg[0x01] & 0xC0;
		if(!sides)
			return 0;
		return static_cast<int>(std::lround(adpcmReg[0x0B] / 4.0 * ((sides == 0xC0) ? 1.0 : 0.5)));
	};
	const auto adpcmPanning = [&]() { const uint8 sides = adpcmReg[0x01] & 0xC0; return (sides == 0x80) ? 0 : (sides == 0x40) ? 255 : 128; };
	const auto adpcmShift = [&]() -> uint8 { return header.IsOPNB() ? 8 : (adpcmReg[0x01] & 0x03) ? 5 : 2; };
	const auto adpcmStart = [&]()
	{
		const uint8 shift = adpcmShift();
		const uint32 first = static_cast<uint32>(adpcmReg[0x02] | (adpcmReg[0x03] << 8)) << shift;
		const uint32 last = ((static_cast<uint32>(adpcmReg[0x04] | (adpcmReg[0x05] << 8)) + 1) << shift) - 1;
		const bool repeat = (adpcmReg[0x00] & 0x10) != 0;
		const double rate = adpcmRate();
		if(adpcmMemory.empty() || last < first || !(rate > 0.0))
			return;
		const uint64 key = (static_cast<uint64>(first) << 32) | (static_cast<uint64>(last) << 1) | (repeat ? 1 : 0);
		int sound;
		if(const auto found = adpcmSounds.find(key); found != adpcmSounds.end())
		{
			sound = found->second;
		} else
		{
			std::vector<int16> pcm;
			int32 accumulator = 0, step = 127;
			static constexpr uint8 StepScale[8] = {57, 57, 57, 57, 77, 102, 128, 153};
			for(uint32 at = first; at <= last; at++)
			{
				const uint8 byte = adpcmMemory[at % adpcmMemory.size()];
				// Последний полубайт конца ymfm не играет: на нём звук кончается.
				for(int half = 0; half < ((at == last) ? 1 : 2); half++)
				{
					const uint8 nibble = half ? (byte & 0x0F) : (byte >> 4);
					int32 delta = (2 * (nibble & 7) + 1) * step / 8;
					if(nibble & 8)
						delta = -delta;
					accumulator = std::clamp(accumulator + delta, -32768, 32767);
					step = std::clamp(step * StepScale[nibble & 7] / 64, 127, 24576);
					pcm.push_back(static_cast<int16>(accumulator * (adpcmY8950 ? 16 : 47) / 64));
				}
			}
			sound = addPcmSound(std::move(pcm), rate, repeat ? 0 : uint32_max, "ADPCM-B");
			adpcmSounds[key] = sound;
		}
		if(sound < 0)
			return;
		const uint8 voice = ADPCMBBase;
		pcmVoiceUsed[voice] = true;
		if(const int pan = adpcmPanning(); pan != adpcmPan)
			pcmEvents.push_back({sample, voice, PcmWhat::Pan, -1, 0.0, adpcmPan = pan});
		adpcmVolume = adpcmGain();
		adpcmNoteRate = rate;
		pcmEvents.push_back({sample, voice, PcmWhat::On, sound, rate, adpcmVolume});
		adpcmPlaying = true;
	};
	const auto adpcmWrite = [&](uint8 reg, uint8 value)
	{
		adpcmReg[reg] = value;
		const uint8 voice = ADPCMBBase;
		if(reg == 0x08)
		{
			// Запись в память сэмплов через чип: не исполнение, запись, внешняя память.
			if((adpcmReg[0x00] & 0xE0) != 0x60 || adpcmWriteAt >= (256u << 10))
				return;
			if(adpcmMemory.size() <= adpcmWriteAt)
				adpcmMemory.resize(256u << 10);
			if(adpcmMemory[adpcmWriteAt] != value)
			{
				adpcmMemory[adpcmWriteAt] = value;
				adpcmSounds.clear();
			}
			adpcmWriteAt++;
		} else if(reg == 0x00)
		{
			if((value & 0xE0) == 0x60)
				adpcmWriteAt = static_cast<uint32>(adpcmReg[0x02] | (adpcmReg[0x03] << 8)) << adpcmShift();
			// Старт: исполнение, внешняя память, не запись. Иначе — стоп.
			if((value & 0xE0) == 0xA0 && !(value & 0x01))
			{
				adpcmStart();
			} else if(adpcmPlaying)
			{
				pcmEvents.push_back({sample, voice, PcmWhat::Off});
				adpcmPlaying = false;
			}
		} else if(!adpcmPlaying)
		{
			return;
		} else if(reg == 0x09 || reg == 0x0A)
		{
			if(const double rate = adpcmRate(); rate > 0.0 && rate != adpcmNoteRate)
			{
				pcmEvents.push_back({sample, voice, PcmWhat::Pitch, -1, rate});
				adpcmNoteRate = rate;
			}
		} else if(reg == 0x01 || reg == 0x0B)
		{
			if(const int volume = adpcmGain(); volume != adpcmVolume)
				pcmEvents.push_back({sample, voice, PcmWhat::Volume, -1, 0.0, adpcmVolume = volume});
			if(const int pan = adpcmPanning(); pan != adpcmPan)
				pcmEvents.push_back({sample, voice, PcmWhat::Pan, -1, 0.0, adpcmPan = pan});
		}
	};

	// ADPCM-A YM2610 — тот же узел, что ритм YM2608, но звуки берутся из ПЗУ
	// картриджа (блок 0x82) по адресам начала и конца (шаг 256 байт).
	std::vector<uint8> adpcmAMemory;
	std::array<uint8, 0x30> adpcmAReg{};
	std::map<uint32, int> adpcmASounds;
	const double adpcmARate = header.opn2Clock / 432.0;
	const auto adpcmASound = [&](uint8 drum) -> int
	{
		const uint32 first = adpcmAReg[0x10 + drum] | (adpcmAReg[0x18 + drum] << 8), last = adpcmAReg[0x20 + drum] | (adpcmAReg[0x28 + drum] << 8);
		const size_t from = static_cast<size_t>(first) << 8, to = std::min((static_cast<size_t>(last) + 1) << 8, adpcmAMemory.size());
		if(from >= to)
			return -1;
		const auto [known, added] = adpcmASounds.try_emplace((first << 16) | last, -1);
		if(added)
			known->second = addPcmSound(DecodeADPCMA(mpt::as_span(adpcmAMemory).subspan(from, to - from)), adpcmARate, uint32_max, "ADPCM-A");
		return known->second;
	};

	while(pos < data.size())
	{
		const uint8 code = data[pos++];
		if(code == 0x66)
			break;
		if(code == 0x52 || code == 0x53)
		{
			if(pos + 2 > data.size())
				break;
			const uint8 reg = data[pos], value = data[pos + 1];
			pos += 2;
			const uint8 port = (code == 0x52) ? 0 : 1;
			registers[port][reg] = value;
			// Драйвер включает ЦАП заново с каждым звуком. Если новый удар
			// перебивает звучащий и перемотки (0xE0) при этом нет, это
			// единственный признак начала: в Sonic 1/3/S&K/3D Blast таких 1118, и
			// после 87% из них идёт начало известного удара. 5 мс — запас: рядом с
			// перемоткой удар уже открыт, и резать его атаку нельзя.
			if(code == 0x52 && reg == 0x2B && (value & 0x80) && hitOpen && sample > hit.first + VgmRate / 200)
				closeHit();
			if(code == 0x52 && reg == 0x2B)
				dacEnabled = (value & 0x80) != 0;
				if(!dacEnabled)
					closeHit();
			if(code == 0x52 && reg == 0x22)
			{
				const uint8 speed = (value & 0x08) ? static_cast<uint8>(0x10 | (value & 7)) : uint8(0);
				// Выключил и тут же включил — так Thunder Force IV начинает LFO
				// заново; обе записи в одну строку, поэтому это одна команда.
				auto &last = lfoSpeeds.back();
				if(speed && !last.second && sample - last.first < VgmRate / 500)
					last = {sample, static_cast<uint8>(speed + 0x10)};
				else if(last.first == sample)
					last.second = speed;
				else if((last.second & 7) != (speed & 7) || !last.second != !speed)
					lfoSpeeds.emplace_back(sample, speed);
			}
			if(code == 0x52 && reg == 0x2B)
			{
				dacLogOn = dacEnabled;
				if(sample)
					(dacEnabled ? dacOn : dacOff).push_back(dacLog.size());
			}
			if(code == 0x52 && reg == 0x2A)
			{
				logDAC(value, sample);
				if(dacEnabled)
					appendDAC(value, sample);
				continue;
			}
			if(code == 0x52 && reg == 0x28)
			{
				const uint8 channel = static_cast<uint8>((value & 3) + ((value & 4) ? 3 : 0));
				if(channel >= FMChannels)
					continue;
				if(splitChannel3 && channel == ExtChannel)
				{
					const uint8 keys = value >> 4;
					for(uint8 op = 0; op < 4; op++)
					{
						const uint8 bit = static_cast<uint8>(1u << op);
						if((keys & bit) && !(extKeys & bit))
							extStrike(op);
						else if(!(keys & bit) && extOps[op].sounding != NOTE_NONE)
						{
							events.push_back({sample, static_cast<uint8>(ExtBase + op), NOTE_KEYOFF, 255, -1});
							extOps[op].sounding = NOTE_NONE;
						}
					}
					engineLfoDepth[ExtChannel] = registers[0][0xB4 + ExtChannel] & 0x37;
					extKeys = keys;
					continue;
				}
				// Под ЦАПом шестой канал играет сэмплы, а не ноты FM.
				if(channel == 5 && dacEnabled)
					continue;
				// Атака у чипа начинается только у оператора, который был
				// отпущен. Повторное нажатие уже нажатого канала ничего не
				// делает, а драйверы так пишут (Sonic 2, Emerald Hill: KEY ON
				// без KEY OFF перед ним) — у нас из этого выходила новая нота
				// и звук переигрывался.
				const uint8 keyMask = value & 0xF0;
				const bool rising = (keyMask & ~fmKeyMask[channel]) != 0;
				fmKeyMask[channel] = keyMask;
				// Тембр за это время драйвер мог поправить. Уровни модуляторов
				// (яркость) и громкость уходят в строку без удара: Drowning
				// так делает крещендо, и без них звук стоял на месте. Если
				// поменялся весь тембр — это уже другая нота.
				if(keyMask && !rising && fmSounding[channel] != NOTE_NONE)
				{
					const auto [patch, volume] = patchAndVolume(channel);
					if(patch == fmPatch[channel])
					{
						events.push_back({sample, channel, NOTE_NONE, volume != fmLastVolume[channel] ? volume : uint8(255), -1, -1, false, -1, noteLevels});
						fmLastVolume[channel] = volume;
						continue;
					}
				}
				if(keyMask)
				{
					const double hertz = fmHertz(channel);
					const auto note = NoteFromFrequency(hertz);
					if(note != NOTE_NONE)
					{
						const auto [patch, volume] = patchAndVolume(channel);
						const int fine = FineFromOffset(ExactNote(hertz) - note);
						events.push_back({sample, channel, note, volume, patch, -1, false, fine != fmFine[channel] ? fine : -1, noteLevels});
						fmFine[channel] = fine;
						fmSounding[channel] = note;
						fmPitchNote[channel] = note;
						fmLastVolume[channel] = volume;
						fmPatch[channel] = patch;
						// Патч ставит каналу глубину LFO.
						engineLfoDepth[channel] = registers[channel < 3 ? 0 : 1][0xB4 + channel % 3] & 0x37;
						fmSilentStrike[channel] = false;
					} else
					{
						// Нажатие на нулевой частоте (Tiny Toon): нота начнётся с
						// первой слышной высотой.
						fmSilentStrike[channel] = rising;
					}
				} else
				{
					fmSilentStrike[channel] = false;
					events.push_back({sample, channel, NOTE_KEYOFF, 255, -1});
					fmSounding[channel] = NOTE_NONE;
				}
			} else if(reg >= 0xB4 && reg <= 0xB6)
			{
				const uint8 channel = static_cast<uint8>((port ? 3 : 0) + reg - 0xB4);
				const uint8 sides = (value >> 6) & 3;
				// Ноль — голос отключён от обоих выходов; это не положение в
				// панораме, и прежнее положение мы сохраняем.
				if(sides && sides != fmPan[channel])
				{
					fmPan[channel] = sides;
					const int pan = (sides == 1) ? 255 : ((sides == 2) ? 0 : 128);
					if(splitChannel3 && channel == ExtChannel)
					{
						for(uint8 op = 0; op < 4; op++)
							events.push_back({sample, static_cast<uint8>(ExtBase + op), NOTE_NONE, 255, -1, pan});
					} else
					{
						events.push_back({sample, channel, NOTE_NONE, 255, -1, pan});
					}
				}
				if(fmPitchNote[channel] != NOTE_NONE && !(channel == 5 && dacEnabled))
					followLfo(channel);
			} else if(splitChannel3 && !port && ((reg >= 0xA8 && reg <= 0xAA) || reg == 0xA0 + ExtChannel || reg == 0x27))
			{
				// Младшие биты высоты — момент её смены, а смена режима меняет
				// высоту первых трёх операторов.
				static constexpr uint8 Low[4] = {0xA9, 0xAA, 0xA8, 0xA2};
				for(uint8 op = 0; op < 4; op++)
				{
					const bool own = (registers[0][0x27] & 0xC0) != 0;
					if(reg == 0x27 || reg == (own ? Low[op] : Low[3]))
						extPitch(op);
				}
			} else if(splitChannel3 && !port && reg >= 0x40 && reg <= 0x4E && (reg & 3) == ExtChannel)
			{
				for(uint8 op = 0; op < 4; op++)
				{
					if(reg == 0x40 + OperatorOffset[op] + ExtChannel && extOps[op].sounding != NOTE_NONE)
						events.push_back({sample, static_cast<uint8>(ExtBase + op), NOTE_NONE, 255, -1, -1, false, -1, extLevel(op)});
				}
			} else if(reg >= 0x40 && reg <= 0x4E)
			{
				// Ведение уровня по ходу ноты. Драйвер плавно двигает уровень
				// несущих (в логе это идёт подряд: 92, 93, 94, 95…), и на слух
				// это затухание или подъём внутри ноты. Снимка в момент нажатия
				// для такого мало, поэтому каждая запись уровня при звучащей
				// ноте выносится в колонку громкости. Записи до нажатия — это
				// ещё настройка тембра, в поток они не идут.
				const uint8 slot = reg & 3;
				if(slot < 3)
				{
					const uint8 channel = static_cast<uint8>((port ? 3 : 0) + slot);
					if(fmSounding[channel] != NOTE_NONE && !(channel == 5 && dacEnabled))
					{
						// Уровень модулятора посреди ноты (яркость) не переносим:
						// пробовал эффектами 12xx–15xx — на слух и по огибающей
						// выходило хуже, чем без них (Mushroom Hill 1: 0.91 -> 0.88).
						const uint8 volume = volumeFromBase(carrierBase(channel));
						if(volume != fmLastVolume[channel])
						{
							events.push_back({sample, channel, NOTE_NONE, volume, -1});
							fmLastVolume[channel] = volume;
						}
					}
				}
			} else if(reg >= 0xA4 && reg <= 0xA6)
			{
				const uint8 channel = static_cast<uint8>((port ? 3 : 0) + reg - 0xA4);
				block[channel] = (value >> 3) & 7;
				fnum[channel] = static_cast<uint16>(((value & 7) << 8) | (fnum[channel] & 0xFF));
			} else if(reg >= 0xA0 && reg <= 0xA2)
			{
				const uint8 channel = static_cast<uint8>((port ? 3 : 0) + reg - 0xA0);
				fnum[channel] = static_cast<uint16>((fnum[channel] & 0x700) | value);
				// Запись младших битов и есть момент смены высоты: старшие чип
				// держит в защёлке до неё. Если нота звучит, это слайд, вибрато
				// или подстройка: в пределах полутона от ноты строки пишем E5xx,
				// дальше — новую ноту без удара.
				if(fmSilentStrike[channel] && !(channel == 5 && dacEnabled))
				{
					const double hertz = fmHertz(channel);
					if(const auto note = NoteFromFrequency(hertz); note != NOTE_NONE)
					{
						const auto [patch, volume] = patchAndVolume(channel);
						const int fine = FineFromOffset(ExactNote(hertz) - note);
						events.push_back({sample, channel, note, volume, patch, -1, false, fine != fmFine[channel] ? fine : -1, noteLevels});
						fmFine[channel] = fine;
						fmSounding[channel] = note;
						fmPitchNote[channel] = note;
						fmLastVolume[channel] = volume;
						fmPatch[channel] = patch;
						engineLfoDepth[channel] = registers[channel < 3 ? 0 : 1][0xB4 + channel % 3] & 0x37;
						fmSilentStrike[channel] = false;
					}
				} else if(fmPitchNote[channel] != NOTE_NONE && !(channel == 5 && dacEnabled))
				{
					const double hertz = fmHertz(channel);
					const bool keyed = fmSounding[channel] != NOTE_NONE;
					if(NoteFromFrequency(hertz) != NOTE_NONE)
					{
						const double exact = ExactNote(hertz);
						VgmEvent event{sample, channel, NOTE_NONE, 255, -1};
						const bool farAway = std::abs(exact - fmPitchNote[channel]) > 127.0 / 128.0;
						// На затухании легато меняет одну высоту (FurnaceReleasedLegato):
						// драйверы по таймеру отпускают барабан сразу, а его высота
						// едет дальше. Остальным там разрешён полутон, не дальше.
						if(farAway && (keyed || tickMedian))
						{
							event.note = NoteFromFrequency(hertz);
							event.legato = true;
							event.released = !keyed;
							if(keyed)
								fmSounding[channel] = event.note;
							fmPitchNote[channel] = event.note;
						}
						const int fine = FineFromOffset(exact - fmPitchNote[channel]);
						if(fine != fmFine[channel])
						{
							event.fine = fine;
							fmFine[channel] = fine;
						}
						if(event.legato || event.fine >= 0)
							events.push_back(event);
					}
				}
			}
		} else if(code == 0x50)
		{
			if(pos >= data.size())
				break;
			const uint8 value = data[pos++];
			if(value & 0x80)
			{
				psgLatch = (value >> 5) & 3;
				psgLatchType = (value >> 4) & 1;
				if(psgLatchType == 0)
				{
					psgPeriod[psgLatch] = static_cast<uint16>((psgPeriod[psgLatch] & 0x3F0) | (value & 15));
					if(psgLatch == 3)
						noiseMode = value & 7;  // Биты 0-1 — скорость, бит 2 — белый шум
				} else
				{
					psgVolume[psgLatch] = static_cast<uint8>(15 - (value & 15));
				}
			} else if(psgLatchType == 0)
			{
				psgPeriod[psgLatch] = static_cast<uint16>((psgPeriod[psgLatch] & 15) | ((value & 0x3F) << 4));
			} else
			{
				psgVolume[psgLatch] = static_cast<uint8>(15 - (value & 0x0F));
			}

			// Нота PSG складывается из двух независимых записей: период и
			// громкость, и порядок у драйверов разный. Поэтому решение
			// принимается после каждой записи по текущему состоянию голоса, а
			// не по той единственной, которая оказалась последней. Из-за
			// прежней проверки «громкость появилась» канал, у которого драйвер
			// ставил громкость раньше периода, молчал всю песню: ноты в тот
			// миг ещё не было, а потом событие уже не возникало.
			// Период третьего голоса правит высоту шума, если тот на него
			// настроен, поэтому решение принимается и за шум тоже. Но только
			// запись периода: громкость третьего голоса — его собственная, и
			// её выключение раньше уходило шуму, а нота тона 3 так и звучала
			// (Sonic 2, Casino Night 2P — короткие аккорды тянулись бесконечно).
			const uint8 lane = (psgLatch == 2 && psgLatchType == 0 && (noiseMode & 3) == 3 && !psgVolume[2]) ? 3 : psgLatch;
			const uint8 channel = static_cast<uint8>(FMChannels + lane);
			const uint8 level = psgVolume[lane];
			// Высота шума. Три значения скорости задают её сами, а четвёртое
			// берёт период третьего тонального голоса — тогда этот голос
			// обычно и не звучит вовсе, он работает подстройкой шума. Без
			// этого все удары выходили одной высоты.
			double hertz = 0.0;
			if(lane == 3)
			{
				// Нулевой период микросхема считает единицей, и драйверы этим
				// пользуются: период третьего голоса они вообще не ставят, а шум
				// идёт на предельной скорости — то высокое шипение, которое и
				// слышно вместо хета. Такую частоту мы прежде отбрасывали, и весь
				// голос шума молчал всю песню.
				const uint16 period = ((noiseMode & 3) == 3)
					? std::max<uint16>(psgPeriod[2], 1)
					: static_cast<uint16>(0x10u << (noiseMode & 3));
				hertz = header.psgClock / (32.0 * period);
			} else if(psgPeriod[lane])
			{
				hertz = header.psgClock / (32.0 * psgPeriod[lane]);
			}
			// У шума крайние частоты законны: на предельной скорости он уходит
			// далеко за слышимый тон, и это шипение, а не промах. Поэтому
			// нота поджимается к краю шкалы, а не отбрасывается.
			const auto note = (lane == 3) ? ClampedNote(hertz, NoiseOctave) : NoteFromFrequency(hertz, PSGOctave);
			const uint8 volume = static_cast<uint8>(level * 64 / 15);
			if(!level)
			{
				if(psgSounding[lane] != NOTE_NONE)
				{
					events.push_back({sample, channel, NOTE_KEYOFF, 255, -1});
					psgSounding[lane] = NOTE_NONE;
				}
			} else if(lane < 3 && note != NOTE_NONE)
			{
				// Тон ведётся как FM: в пределах полутона от ноты строки —
				// подстройка E5xx, чуть дальше — легато (слайд, вибрато), а
				// скачок больше трёх полутонов — новая нота. Ключа у PSG нет,
				// так что новая нота ничего не обрывает, а портаменто до далёкой
				// ноты ехало бы несколько тиков и было бы слышно.
				const double exact = ExactNote(hertz, PSGOctave);
				VgmEvent event{sample, channel, NOTE_NONE, 255, -1};
				const double away = (psgSounding[lane] == NOTE_NONE) ? 99.0 : std::abs(exact - psgSounding[lane]);
				if(away > 3.0)
				{
					event.note = note;
					event.volume = volume;
					psgSounding[lane] = note;
				} else if(away > 127.0 / 128.0)
				{
					event.note = note;
					event.legato = true;
					psgSounding[lane] = note;
				}
				const int fine = FineFromOffset(exact - psgSounding[lane]);
				if(fine != psgFine[lane])
				{
					event.fine = fine;
					psgFine[lane] = fine;
				}
				if(event.volume == 255 && volume != psgLastVolume[lane])
					event.volume = volume;
				if(event.note != NOTE_NONE || event.fine >= 0 || event.volume != 255)
					events.push_back(event);
			} else if(note != NOTE_NONE && lane == 3)
			{
				// Шум. Режим у движка свой: бит 0 — белый, бит 1 — частота от
				// третьего тона. На фиксированной скорости (в играх Master System
				// так почти всегда) движок берёт скорость по ноте C, C# или D, и
				// третий тон тогда не трогает; иначе шум переписывал высоту
				// третьего голоса, и тот вдруг пищал высоко.
				const int8 engineMode = static_cast<int8>(((noiseMode & 4) ? 1 : 0) | (((noiseMode & 3) == 3) ? 2 : 0));
				const auto noiseNote = (engineMode & 2) ? note : static_cast<ModCommand::NOTE>(NOTE_MIDDLEC + 2 - (noiseMode & 3));
				// Новая нота — только когда сменился полутон или режим.
				if(noiseNote != psgSounding[lane] || engineMode != psgSoundingMode)
				{
					VgmEvent event{sample, channel, noiseNote, volume, -1};
					event.noiseMode = engineMode;
					events.push_back(event);
					psgSounding[lane] = noiseNote;
					psgSoundingMode = engineMode;
					noiseModesUsed[engineMode] = true;
				} else if(volume != psgLastVolume[lane])
				{
					events.push_back({sample, channel, NOTE_NONE, volume, -1});
				}
			} else if(volume != psgLastVolume[lane])
			{
				events.push_back({sample, channel, NOTE_NONE, volume, -1});
			}
			psgLastVolume[lane] = volume;
		} else if(code == 0x61)
		{
			if(pos + 2 > data.size())
				break;
			sample += static_cast<uint32>(data[pos] | (data[pos + 1] << 8));
			pos += 2;
		} else if(code == 0x62)
		{
			sample += 735;
		} else if(code == 0x63)
		{
			sample += 882;
		} else if(code >= 0x70 && code <= 0x7F)
		{
			sample += (code & 15) + 1;
		} else if(code >= 0x80 && code <= 0x8F)
		{
			// Байт из блока в ЦАП и пауза. Из таких команд и состоит удар.
			dacBlockWrites = true;
			logDAC(pcmPointer < pcm.size() ? pcm[pcmPointer] : uint8(0x80), sample);
			appendDAC(pcmPointer < pcm.size() ? pcm[pcmPointer] : uint8(0x80), sample);
			pcmPointer++;
			sample += code & 15;
		} else if(code == 0x67)
		{
			if(pos + 6 > data.size())
				break;
			const uint8 blockType = data[pos + 1];
			const uint32 size = ReadLE32(data, pos + 2) & 0x7FFFFFFF;
			if((blockType == (header.IsOPNB() ? 0x83 : 0x81) || (blockType == 0x88 && adpcmY8950)) && size > 8 && pos + 6 + size <= data.size())
			{
				// Память ADPCM-B: полный размер, адрес начала, данные.
				const uint32 total = std::min<uint32>(ReadLE32(data, pos + 6), 16u << 20);
				const uint32 at = ReadLE32(data, pos + 10);
				if(adpcmMemory.size() < total)
					adpcmMemory.resize(total);
				const uint32 count = size - 8;
				if(at < adpcmMemory.size())
					std::copy(data.begin() + pos + 14, data.begin() + pos + 14 + std::min<size_t>(count, adpcmMemory.size() - at), adpcmMemory.begin() + at);
				adpcmSounds.clear();
			} else if(blockType == 0x82 && header.IsOPNB() && size > 8 && pos + 6 + size <= data.size())
			{
				const uint32 total = std::min<uint32>(ReadLE32(data, pos + 6), 16u << 20);
				const uint32 at = ReadLE32(data, pos + 10);
				if(adpcmAMemory.size() < total)
					adpcmAMemory.resize(total);
				if(at < adpcmAMemory.size())
					std::copy(data.begin() + pos + 14, data.begin() + pos + 14 + std::min<size_t>(size - 8, adpcmAMemory.size() - at), adpcmAMemory.begin() + at);
				adpcmASounds.clear();
			} else if(blockType >= 0x01 && blockType <= 0x3F && pos + 6 + size <= data.size())
			{
				streamBlocks[blockType].push_back({static_cast<uint32>(streamData[blockType].size()), size});
				streamData[blockType].insert(streamData[blockType].end(), data.begin() + pos + 6, data.begin() + pos + 6 + size);
			} else if(blockType >= 0x41 && blockType <= 0x7E && pos + 6 + size <= data.size())
			{
				// Сжатый поток: распаковываем сразу.
				auto &target = streamData[blockType - 0x40];
				const uint32 before = static_cast<uint32>(target.size());
				if(unpackBlock(data.data() + pos + 6, size, target))
					streamBlocks[blockType - 0x40].push_back({before, static_cast<uint32>(target.size()) - before});
				else
					target.resize(before);
			} else if(blockType == 0x7F && size >= 6 && pos + 6 + size <= data.size())
			{
				// Таблица распаковки: вид, подтип, биты, число значений, значения.
				const uint8 *t = data.data() + pos + 6;
				const uint8 bytes = (t[2] + 7) / 8;
				const uint16 count = static_cast<uint16>(t[4] | (t[5] << 8));
				std::vector<uint16> values;
				for(uint32 i = 0; i < count && 6u + (i + 1) * bytes <= size; i++)
					values.push_back(static_cast<uint16>(bytes == 1 ? t[6 + i] : (t[6 + i * 2] | (t[7 + i * 2] << 8))));
				unpackTables[static_cast<uint16>((t[0] << 8) | t[1])] = std::move(values);
			} else if(blockType == 0x00 && pos + 6 + size <= data.size())
			{
				// Тип 0 — сэмплы для ЦАПа YM2612. Блоков бывает несколько, и
				// указатель потока считает их как один непрерывный кусок.
				dataBlocks.push_back({static_cast<uint32>(pcm.size()), size});
				pcm.insert(pcm.end(), data.begin() + pos + 6, data.begin() + pos + 6 + size);
			} else if(blockType == 0xC1 && size > 2 && pos + 6 + size <= data.size())
			{
				// Прямая запись в память RF5C164: адрес и байты.
				rfAdvance(sample);
				const uint32 to = (data[pos + 6] | (data[pos + 7] << 8)) | (static_cast<uint32>(rfBank) << 12);
				rfTouch(to, size - 2);
				for(uint32 i = 0; i + 2 < size && to + i < 0x10000; i++)
					rfRam[to + i] = data[pos + 8 + i];
			} else if(blockType == 0x8B && size > 8 && pos + 6 + size <= data.size())
			{
				// ROM OKIM6295: полный размер, адрес куска, сам кусок; старший бит
				// размера блока — второй чип.
				OkiChip &chip = oki[(ReadLE32(data, pos + 2) & 0x80000000u) ? 1 : 0];
				const uint32 offset = ReadLE32(data, pos + 10);
				const uint32 length = size - 8;
				if(offset < (16u << 20) && length <= (16u << 20) - offset)
				{
					if(chip.rom.size() < offset + length)
						chip.rom.resize(offset + length);
					std::copy(data.begin() + pos + 14, data.begin() + pos + 14 + length, chip.rom.begin() + offset);
				}
			} else if(blockType == 0x86 && size > 8 && pos + 6 + size <= data.size())
			{
				// Образ памяти YMZ280B: полный размер, адрес куска, сам кусок.
				const uint32 offset = ReadLE32(data, pos + 10);
				const uint32 length = size - 8;
				if(offset < (16u << 20) && length <= (16u << 20) - offset)
				{
					if(ymzRom.size() < offset + length)
						ymzRom.resize(offset + length);
					std::copy(data.begin() + pos + 14, data.begin() + pos + 14 + length, ymzRom.begin() + offset);
				}
			}
			pos += 6 + size;
		} else if(code == 0xE0)
		{
			if(pos + 4 > data.size())
				break;
			closeHit();
			if(sample)
				dacSeeks.push_back(dacLog.size());
			pcmPointer = ReadLE32(data, pos);
			pos += 4;
		} else if(code >= 0x90 && code <= 0x95)
		{
			static constexpr uint8 StreamCommandSize[] = {4, 4, 5, 10, 1, 4};
			const uint8 size = StreamCommandSize[code - 0x90];
			if(pos + size > data.size())
				break;
			const uint8 stream = data[pos];
			const bool pwm = (streamChip[stream] & 0x7F) == 0x11;
			// Куда пишет поток PWM: регистр 3 — правый, 2 и 4 (моно) — левый голос.
			const auto pwmVoice = [&]() { return static_cast<uint8>(PWMBase + ((streamRegister[stream] == 3) ? 1 : 0)); };
			const auto startPwm = [&](uint32 byteOffset)
			{
				// Продолжение того же проигрывания — не новый кусок.
				if(streamSegment[stream] >= 0)
				{
					const PwmSegment &seg = pwmSegments[streamSegment[stream]];
					const double expected = seg.byteOffset + (sample - seg.startSample) * static_cast<double>(seg.frequency) / VgmRate * seg.stepSize * 2.0;
					if(std::abs(expected - byteOffset) <= seg.stepSize * 2.0 * (seg.frequency / 1000.0 + 8.0) && seg.frequency == streamFrequency[stream])
						return;
				}
				closeSegment(stream, sample);
				PwmSegment seg;
				seg.voice = pwmVoice();
				seg.bank = streamBank[stream] & 0x3F;
				seg.stepSize = std::max<uint8>(streamStepSize[stream], 1);
				seg.stepBase = streamStepBase[stream];
				seg.startSample = sample;
				seg.byteOffset = byteOffset;
				seg.frequency = streamFrequency[stream];
				seg.cycle = pwmCycle;
				pwmSegments.push_back(seg);
				streamSegment[stream] = static_cast<int>(pwmSegments.size() - 1);
				pcmVoiceUsed[seg.voice] = true;
			};
			if(code == 0x90)
			{
				streamChip[stream] = data[pos + 1];
				streamRegister[stream] = data[pos + 3];
			} else if(code == 0x91)
			{
				streamBank[stream] = data[pos + 1];
				streamStepSize[stream] = data[pos + 2];
				streamStepBase[stream] = data[pos + 3];
			} else if(code == 0x92)
			{
				streamFrequency[stream] = ReadLE32(data, pos + 1);
			} else if(code == 0x95)
			{
				const uint32 blockID = data[pos + 1] | (data[pos + 2] << 8);
				if(pwm)
				{
					const auto &blocks = streamBlocks[streamBank[stream] & 0x3F];
					if(blockID < blocks.size())
						startPwm(blocks[blockID].start);
				} else if(blockID < dataBlocks.size())
				{
					blockStarts.push_back({sample, blockID, streamFrequency[stream], (data[pos + 3] & 1) != 0, false});
				}
			} else if(code == 0x93)
			{
				const uint32 offset = ReadLE32(data, pos + 1);
				if(pwm)
				{
					if(offset != uint32_max)
						startPwm(offset);
				} else
				{
					// Запуск с произвольного места. Furnace так не пишет, но если
					// место совпадает с началом блока, это тот же удар.
					const auto found = std::find_if(dataBlocks.begin(), dataBlocks.end(),
						[offset](const DataBlock &b) { return b.start == offset; });
					if(found != dataBlocks.end())
						blockStarts.push_back({sample, static_cast<uint32>(std::distance(dataBlocks.begin(), found)), streamFrequency[stream], false, false});
				}
			} else if(code == 0x94)
			{
				if(pwm || stream == 0xFF)
				{
					for(int s2 = 0; s2 < 256; s2++)
					{
						if(stream == 0xFF || s2 == stream)
							closeSegment(static_cast<uint8>(s2), sample);
					}
				}
				if(!pwm && !blockStarts.empty() && !blockStarts.back().stop)
					blockStarts.push_back({sample, 0, 0, false, true});
			}
			pos += size;
		} else if(code == 0xB2)
		{
			// PWM напрямую: нужен только цикл (регистр 1) — по нему середина.
			if(pos + 2 > data.size())
				break;
			const uint8 reg = data[pos] >> 4;
			const uint16 value = static_cast<uint16>(((data[pos] & 15) << 8) | data[pos + 1]);
			pos += 2;
			if(reg == 1)
				pwmCycle = value;
		} else if(code == 0x54)
		{
			if(pos + 2 > data.size())
				break;
			const uint8 reg = data[pos], value = data[pos + 1];
			pos += 2;
			if(reg == 0x19)
			{
				// Один адрес на две глубины: старший бит выбирает PMD или AMD.
				if(value & 0x80)
					opmPMD = value & 0x7F;
				else
					opmAMD = value & 0x7F;
				continue;
			}
			opm[reg] = value;
			if(reg == 0x08)
			{
				const uint8 channel = value & 7;
				const uint8 voiceIndex = static_cast<uint8>(OPMBase + channel);
				if(value & 0x78)
				{
					if(opmSounding[channel] != NOTE_NONE)
						continue;  // Догоняющее нажатие других операторов той же ноты
					const double exact = opmExactNote(channel);
					if(exact < static_cast<int>(NOTE_MIN) || exact > static_cast<int>(NOTE_MAX))
						continue;
					const auto note = static_cast<ModCommand::NOTE>(std::lround(exact));
					const auto [patch, volume] = opmPatchAndVolume(channel);
					const int fine = FineFromOffset(exact - note);
					events.push_back({sample, voiceIndex, note, volume, patch, -1, false, fine != opmFine[channel] ? fine : -1, noteLevels});
					opmFine[channel] = fine;
					opmSounding[channel] = note;
					opmPitchNote[channel] = note;
					opmLastVolume[channel] = volume;
				} else if(opmSounding[channel] != NOTE_NONE)
				{
					events.push_back({sample, voiceIndex, NOTE_KEYOFF, 255, -1});
					opmSounding[channel] = NOTE_NONE;
				}
			} else if(reg >= 0x20 && reg <= 0x27)
			{
				const uint8 channel = reg & 7;
				// RL: бит 6 — левый выход, бит 7 — правый.
				const uint8 sides = (value >> 6) & 3;
				if(sides && sides != opmPan[channel])
				{
					opmPan[channel] = sides;
					const int pan = (sides == 1) ? 0 : ((sides == 2) ? 255 : 128);
					events.push_back({sample, static_cast<uint8>(OPMBase + channel), NOTE_NONE, 255, -1, pan});
				}
			} else if(reg >= 0x28 && reg <= 0x37)
			{
				opmPitchChanged(reg & 7);
			} else if(reg >= 0x60 && reg <= 0x7F)
			{
				const uint8 channel = reg & 7;
				if(opmSounding[channel] != NOTE_NONE)
				{
					const uint8 volume = volumeFromBase(opmCarrierBase(channel));
					if(volume != opmLastVolume[channel])
					{
						events.push_back({sample, static_cast<uint8>(OPMBase + channel), NOTE_NONE, volume, -1});
						opmLastVolume[channel] = volume;
					}
				}
			}
		} else if(code == 0x51)
		{
			if(pos + 2 > data.size())
				break;
			const uint8 reg = data[pos], value = data[pos + 1];
			pos += 2;
			if(reg >= 0x40 || !header.opllClock)
				continue;
			if(reg >= 8 && opllUserChanged >= 0)
			{
				// Свой тембр переписан (восемь регистров подряд), пока им играют ноты.
				for(uint8 voice = 0; voice < OPLLChannels; voice++)
				{
					if(opllSounding[voice] != NOTE_NONE && !(opll[0x30 + voice] >> 4))
						events.push_back({static_cast<decltype(sample)>(opllUserChanged), static_cast<uint8>(OPLLBase + voice), NOTE_NONE, opllChannelVolume(voice), opllPatchOf(voice)});
				}
				opllUserChanged = -1;
			}
			const uint8 old = opll[reg];
			opll[reg] = value;
			const bool rhythm = (opll[0x0E] & 0x20) != 0;
			if(reg == 0x0E)
			{
				if(!rhythm)
					continue;
				// Каналы 7–9 отдают место ударным.
				for(uint8 channel = 6; channel < OPLLChannels; channel++)
				{
					if(opllSounding[channel] != NOTE_NONE)
						events.push_back({sample, static_cast<uint8>(OPLLBase + channel), NOTE_KEYOFF, 255, -1});
					opllSounding[channel] = NOTE_NONE;
					opllPitchNote[channel] = NOTE_NONE;
				}
				const uint8 pressed = static_cast<uint8>(value & 0x1F & ~((old & 0x20) ? old : 0));
				for(uint8 drum = 0; drum < OPLLDrums; drum++)
				{
					if(pressed & (0x10 >> drum))
						opllDrumHit(drum);
				}
				continue;
			}
			const uint8 channel = reg & 0x0F;
			if(reg < 8 && old != value && opllUserChanged < 0)
				opllUserChanged = static_cast<int64>(sample);
			if(reg < 0x10 || channel >= OPLLChannels)
				continue;
			if(rhythm && channel >= 6)
			{
				// Уровни ударных: в 0x36–0x38.
				if(reg < 0x36)
					continue;
				for(uint8 drum = 0; drum < OPLLDrums; drum++)
				{
					if(opllDrumVolume[drum] < 0)
						continue;
					if(const int volume = opllDrumLevel(drum); volume != opllDrumVolume[drum])
					{
						pcmEvents.push_back({sample, static_cast<uint8>(OPLLDrumBase + drum), PcmWhat::Volume, -1, 0.0, volume});
						opllDrumVolume[drum] = volume;
					}
				}
				continue;
			}
			const uint8 voiceIndex = static_cast<uint8>(OPLLBase + channel);
			const uint8 type = reg & 0xF0;
			if(type == 0x20)
			{
				const bool keyed = (value & 0x10) != 0;
				if(keyed && !(old & 0x10))
				{
					const double exact = opllExactNote(channel);
					if(exact < static_cast<int>(NOTE_MIN) || exact > static_cast<int>(NOTE_MAX))
						continue;
					const auto note = static_cast<ModCommand::NOTE>(std::lround(exact));
					const int fine = FineFromOffset(exact - note);
					const uint8 volume = opllChannelVolume(channel);
					events.push_back({sample, voiceIndex, note, volume, opllPatchOf(channel), -1, false, fine != opllFine[channel] ? fine : -1});
					opllFine[channel] = fine;
					opllSounding[channel] = note;
					opllPitchNote[channel] = note;
					opllVolume[channel] = volume;
					opllVoiceUsed[voiceIndex] = true;
				} else if(!keyed && (old & 0x10))
				{
					if(opllSounding[channel] != NOTE_NONE)
						events.push_back({sample, voiceIndex, NOTE_KEYOFF, 255, -1});
					opllSounding[channel] = NOTE_NONE;
				} else if(keyed)
				{
					opllPitchChanged(channel);
				}
			} else if(type == 0x10)
			{
				opllPitchChanged(channel);
			} else if(type == 0x30 && opllSounding[channel] != NOTE_NONE)
			{
				const uint8 volume = opllChannelVolume(channel);
				if((old ^ value) & 0xF0)
				{
					// Тембр меняется под звучащей нотой: огибающая идёт дальше.
					events.push_back({sample, voiceIndex, NOTE_NONE, volume, opllPatchOf(channel)});
					opllVolume[channel] = volume;
				} else if(volume != opllVolume[channel])
				{
					events.push_back({sample, voiceIndex, NOTE_NONE, volume, -1});
					opllVolume[channel] = volume;
				}
			}
		} else if(code == 0xB1)
		{
			if(pos + 2 > data.size())
				break;
			const uint8 reg = data[pos], value = data[pos + 1];
			pos += 2;
			rfAdvance(sample);
			RfVoice &v = rf[rfSelected];
			const uint8 voice = static_cast<uint8>(RFBase + rfSelected);
			switch(reg)
			{
			case 0:
			case 1:
				(reg == 0 ? v.env : v.pan) = value;
				if(v.onEvent >= 0)
				{
					int volume, panning;
					rfLevel(v, volume, panning);
					if(volume != v.volume)
						pcmEvents.push_back({sample, voice, PcmWhat::Volume, -1, 0.0, volume});
					if(panning != v.panning)
						pcmEvents.push_back({sample, voice, PcmWhat::Pan, -1, 0.0, panning});
					v.volume = volume;
					v.panning = panning;
				}
				break;
			case 2:
			case 3:
				v.step = (reg == 2) ? static_cast<uint16>((v.step & 0xFF00) | value) : static_cast<uint16>((v.step & 0x00FF) | (value << 8));
				if(v.onEvent >= 0 && v.step)
					pcmEvents.push_back({sample, voice, PcmWhat::Pitch, -1, rfRateOf(v)});
				break;
			case 4:
				v.loop = static_cast<uint16>((v.loop & 0xFF00) | value);
				break;
			case 5:
				v.loop = static_cast<uint16>((v.loop & 0x00FF) | (value << 8));
				break;
			case 6:
				v.start = value;
				break;
			case 7:
				rfRunning = (value & 0x80) != 0;
				if(value & 0x40)
					rfSelected = value & 7;
				else
					rfBank = value & 15;
				break;
			case 8:
				for(uint8 i = 0; i < RFChannels; i++)
				{
					const bool enable = !((value >> i) & 1);
					if(enable && !rf[i].enabled)
						rfKeyOn(i, sample);
					else if(!enable && rf[i].enabled)
						rfFinish(i, sample);
					rf[i].enabled = enable;
				}
				break;
			}
		} else if(code == 0xC2)
		{
			if(pos + 3 > data.size())
				break;
			rfAdvance(sample);
			const uint16 offset = static_cast<uint16>(data[pos] | (data[pos + 1] << 8));
			rfRam[(offset | (rfBank << 12)) & 0xFFFF] = data[pos + 2];
			rfTouch((offset | (rfBank << 12)) & 0xFFFF, 1);
			pos += 3;
		} else if(code == 0x68)
		{
			// Запись в память PCM из блока данных: тип блока, откуда, куда, сколько.
			if(pos + 11 > data.size())
				break;
			const uint8 type = data[pos + 1] & 0x3F;
			const uint32 from = data[pos + 2] | (data[pos + 3] << 8) | (data[pos + 4] << 16);
			const uint32 to = data[pos + 5] | (data[pos + 6] << 8) | (data[pos + 7] << 16);
			uint32 count = data[pos + 8] | (data[pos + 9] << 8) | (data[pos + 10] << 16);
			if(!count)
				count = 0x01000000;
			pos += 11;
			if(type == 0x02)
			{
				rfAdvance(sample);
				const auto &source = streamData[0x02];
				// Адрес записи — внутри окна памяти, выбранного регистром 7 (как в libvgm).
				const uint32 base = to | (static_cast<uint32>(rfBank) << 12);
				rfTouch(base, count);
				for(uint32 i = 0; i < count && from + i < source.size() && base + i < 0x10000; i++)
					rfRam[base + i] = source[from + i];
			}
		} else if(code == 0xB3)
		{
			if(pos + 2 > data.size())
				break;
			const uint8 reg = data[pos] & 0x7F, value = data[pos + 1];
			pos += 2;
			if(!header.gbClock || (data[pos - 2] & 0x80))
				continue;  // второй чип не изображаем
			gbAdvance(sample);
			if(reg >= 0x20 && reg < 0x30)
			{
				gbWave[reg - 0x20] = value;
				if(gb[2].playing)
					gbRefresh(2, sample, false);
				continue;
			}
			if(reg >= 0x14)
			{
				if(reg == 0x14)
					gbMaster = value;
				else if(reg == 0x15)
					gbRoute = value;
				else if(reg == 0x16)
				{
					gbPower = (value & 0x80) != 0;
					if(!gbPower)
					{
						for(auto &v : gb)
						{
							v.reg.fill(0);
							v.on = v.lengthOn = v.envelopeOn = v.sweepOn = false;
						}
						gbMaster = gbRoute = 0;
					}
				}
				for(uint8 ch = 0; ch < GBChannels; ch++)
					gbRefresh(ch, sample, false);
				continue;
			}
			const uint8 ch = reg / 5, index = reg % 5;
			if(ch == 1 && index == 0)
				continue;  // NR20 и NR40 нет
			if(ch == 3 && index == 0)
				continue;
			GBVoice &v = gb[ch];
			const uint8 old = v.reg[index];
			v.reg[index] = value;
			bool trigger = false;
			switch(index)
			{
			case 0:
				if(ch == 2 && !(value & 0x80))
					v.on = false;
				break;
			case 1:
				v.length = (ch == 2) ? value : (value & 0x3F);
				break;
			case 2:
				// Запись в звучащий голос («зомби-режим», как в SameBoy для DMG):
				// громкость не ставится, а сдвигается по правилу микросхемы — в
				// два шага, через 0xFF. Драйверы так гасят и поднимают ноту.
				if(ch != 2 && v.on)
				{
					const auto glitch = [&](uint8 now, uint8 before)
					{
						bool tick = (now & 7) && !(before & 7);
						if((now & 0xF) == 8 && (before & 0xF) == 8)
							tick = true;
						if((now ^ before) & 8)
						{
							if(now & 8)
							{
								v.envelope = (before & 7) ? ((0xE - v.envelope) & 0xF) : (v.envelope ^ 0xF);
								tick = false;
							} else
							{
								v.envelope = (0x10 - v.envelope) & 0xF;
							}
						}
						if(tick)
							v.envelope = (v.envelope + ((now & 8) ? 1 : -1)) & 0xF;
					};
					glitch(0xFF, old);
					glitch(value, 0xFF);
				}
				if(!gbDac(ch))
					v.on = false;
				break;
			case 3:
				if(ch < 3 && !(ch == 0 && v.sweepOn))
					v.frequency = static_cast<uint16>(((v.reg[4] & 7) << 8) | v.reg[3]);
				break;
			case 4:
				v.lengthOn = (value & 0x40) != 0;
				if(ch < 3 && !(ch == 0 && v.sweepOn && !(value & 0x80)))
					v.frequency = static_cast<uint16>(((v.reg[4] & 7) << 8) | v.reg[3]);
				if(value & 0x80)
				{
					trigger = true;
					v.on = true;
					v.envelopeOn = true;
					v.envelope = v.reg[2] >> 4;
					v.envelopeCount = v.reg[2] & 7;
					if(ch == 0)
					{
						v.shadow = v.frequency;
						v.sweepCount = (v.reg[0] >> 4) & 7;
						v.sweepOn = (v.reg[0] & 0x77) != 0;
						if(v.reg[0] & 7)
							gbNextSweep();
					}
					if(!gbDac(ch))
						v.on = false;
				}
				break;
			}
			gbRefresh(ch, sample, trigger);
		} else if(code == 0xB9)
		{
			if(pos + 2 > data.size())
				break;
			const uint8 reg = data[pos] & 0x0F, value = data[pos + 1];
			pos += 2;
			if(!header.hucClock || (data[pos - 2] & 0x80))
				continue;  // второй чип не изображаем
			if(reg == 0)
			{
				hucSelect = value & 7;
				continue;
			}
			if(reg == 1)
			{
				hucBalance = value;
				for(uint8 ch = 0; ch < HuCChannels; ch++)
					hucRefresh(ch, sample);
				continue;
			}
			if(hucSelect >= HuCChannels)
				continue;
			const uint8 ch = hucSelect;
			HuCVoice &v = huc[ch];
			switch(reg)
			{
			case 2: v.period = static_cast<uint16>((v.period & 0xF00) | value); hucRefresh(ch, sample); break;
			case 3: v.period = static_cast<uint16>((v.period & 0xFF) | ((value & 0x0F) << 8)); hucRefresh(ch, sample); break;
			case 4:
				if((v.control & 0x40) && !(value & 0x40))
					v.index = 0;  // выход из DDA сбрасывает адрес записи волны
				if((v.control & 0xC0) == 0xC0 && (value & 0xC0) != 0xC0)
					hucCloseDda(ch);
				v.control = value;
				hucRefresh(ch, sample);
				break;
			case 5: v.balance = value; hucRefresh(ch, sample); break;
			case 6:
				if(v.control & 0x40)
				{
					const uint8 level = value & 0x1F;
					if((v.control & 0x80) && (!v.dda.empty() || level != v.ddaLevel))
					{
						if(!v.dda.empty() && sample - v.ddaTime.back() > HuCDdaGap)
							hucCloseDda(ch);
						if(v.dda.empty())
						{
							v.dda.push_back(v.ddaLevel);  // с какого уровня сдвинулись
							v.ddaTime.push_back(sample);
							int pan = 128;
							hucLevel(v, v.ddaVolume, pan);
							v.volume = v.ddaVolume;
						}
						v.dda.push_back(level);
						v.ddaTime.push_back(sample);
						const size_t n = v.dda.size();
						if(n > HuCDdaStill && std::all_of(v.dda.end() - HuCDdaStill, v.dda.end(), [&](uint8 x) { return x == level; }))
							hucCloseDda(ch);
					}
					v.ddaLevel = level;
				} else
				{
					// Как в MAME: адрес растёт, только пока голос выключен.
					v.wave[v.index & 31] = value & 0x1F;
					if(!(v.control & 0x80))
						v.index = (v.index + 1) & 31;
					else
						hucRefresh(ch, sample);
				}
				break;
			case 7: v.noise = value; if(ch >= 4) hucRefresh(ch, sample); break;
			default: break;  // LFO в логах не встречается
			}
		} else if(code == 0xB8)
		{
			if(pos + 2 > data.size())
				break;
			const uint8 chipIndex = data[pos] >> 7, reg = data[pos] & 0x7F, value = data[pos + 1];
			pos += 2;
			OkiChip &chip = oki[chipIndex];
			if(reg == 0x00)
			{
				const double rate = header.okiClock / (chip.pin7 ? 132.0 : 165.0);
				if(chip.pendingPhrase >= 0)
				{
					// Второй байт: какие голоса (биты 4–7) и ослабление.
					static constexpr uint8 Volume[16] = {64, 44, 32, 22, 16, 12, 8, 6, 4, 0, 0, 0, 0, 0, 0, 0};
					const uint32 entry = static_cast<uint32>(chip.pendingPhrase) * 8;
					const auto address = [&](uint32 at)
					{
						return (static_cast<uint32>(okiByte(chip, chipIndex, at) & 3) << 16) | (okiByte(chip, chipIndex, at + 1) << 8) | okiByte(chip, chipIndex, at + 2);
					};
					const uint32 start = address(entry), end = address(entry + 3);
					const int sound = addPcmSound(okiDecode(chip, chipIndex, start, end), rate, uint32_max, "OKI");
					for(uint8 v = 0; v < 4; v++)
					{
						if(!(value & (0x10 << v)) || sound < 0)
							continue;
						const uint8 voice = static_cast<uint8>(OKIBase + chipIndex * 4 + v);
						pcmVoiceUsed[voice] = true;
						pcmEvents.push_back({sample, voice, PcmWhat::On, sound, rate, Volume[value & 15]});
					}
					chip.pendingPhrase = -1;
				} else if(value & 0x80)
				{
					chip.pendingPhrase = value & 0x7F;
				} else
				{
					for(uint8 v = 0; v < 4; v++)
					{
						if(value & (0x08 << v))
							pcmEvents.push_back({sample, static_cast<uint8>(OKIBase + chipIndex * 4 + v), PcmWhat::Off});
					}
				}
			} else if(reg == 0x0C)
			{
				chip.pin7 = value != 0;
			} else if(reg == 0x0E)
			{
				chip.nmkFlags = value;
			} else if(reg == 0x0F)
			{
				chip.bank = value;
			} else if(reg >= 0x10 && reg <= 0x13)
			{
				chip.nmkBank[reg - 0x10] = value;
			}
		} else if(code == 0x5D)
		{
			if(pos + 2 > data.size())
				break;
			const uint8 reg = data[pos], value = data[pos + 1];
			pos += 2;
			const uint8 old = ymz[reg];
			ymz[reg] = value;
			if(reg < 0x20)
			{
				const uint8 channel = reg >> 2;
				const bool playing = (ymz[0x01 + channel * 4] & 0x80) != 0;
				switch(reg & 3)
				{
				case 0:
					if(playing)
						ymzEvents.push_back({sample, channel, YMZWhat::Pitch, {}, ymzRate(channel)});
					break;
				case 1:
					if((value & 0x80) && !(old & 0x80) && (value & 0x60))
					{
						YMZSound sound;
						sound.start = ymzAddress(0x20, channel);
						sound.loopStart = ymzAddress(0x21, channel);
						sound.loopEnd = ymzAddress(0x22, channel);
						sound.end = ymzAddress(0x23, channel);
						sound.mode = (value >> 5) & 3;
						sound.loop = (value & 0x10) != 0;
						if(!sound.loop)
							sound.loopStart = sound.loopEnd = 0;
						ymzEvents.push_back({sample, channel, YMZWhat::KeyOn, sound, ymzRate(channel), ymz[0x02 + channel * 4]});
					} else if(!(value & 0x80) && (old & 0x80))
					{
						ymzEvents.push_back({sample, channel, YMZWhat::KeyOff});
					} else if(playing && ((value ^ old) & 1))
					{
						ymzEvents.push_back({sample, channel, YMZWhat::Pitch, {}, ymzRate(channel)});
					}
					break;
				case 2:
					if(playing && value != old)
						ymzEvents.push_back({sample, channel, YMZWhat::Level, {}, 0.0, value});
					break;
				case 3:
					if(value != old)
						ymzEvents.push_back({sample, channel, YMZWhat::Pan, {}, 0.0, static_cast<uint8>(value & 15)});
					break;
				}
			}
		} else if(code == 0x4F)
		{
			// Стерео Game Gear: биты 4–7 — левый выход голосов PSG, 0–3 — правый.
			if(pos >= data.size())
				break;
			const uint8 value = data[pos++];
			for(uint8 lane = 0; lane < PSGChannels; lane++)
			{
				const bool left = (value >> (4 + lane)) & 1, right = (value >> lane) & 1;
				const int pan = (left && right) ? 128 : left ? 0 : right ? 255 : -1;
				if(pan >= 0 && pan != psgPan[lane])
				{
					psgPan[lane] = pan;
					events.push_back({sample, static_cast<uint8>(FMChannels + lane), NOTE_NONE, 255, -1, pan});
				}
			}
		} else if(code >= 0x30 && code <= 0x3F)
		{
			pos += 1;
		} else if(code == 0x57 && header.opna)
		{
			if(pos + 2 > data.size())
				break;
			const uint8 reg = data[pos], value = data[pos + 1];
			pos += 2;
			if(reg < 0x10)
				adpcmWrite(reg, value);
		} else if(code == 0x58 && header.IsOPNB())
		{
			if(pos + 2 > data.size())
				break;
			// ADPCM-B: порядок регистров как у YM2608, память всегда внешняя.
			const uint8 reg = data[pos], value = data[pos + 1];
			pos += 2;
			if(reg >= 0x10 && reg < 0x1C)
				adpcmWrite(reg - 0x10, (reg == 0x10) ? static_cast<uint8>((value & 0x91) | 0x20) : value);
		} else if((code == 0x56 && header.opna) || (code == 0xA5 && header.opnDual) || (code == 0x59 && header.IsOPNB()) || (code == 0xA0 && header.ayClock && !header.opna))
		{
			if(pos + 2 > data.size())
				break;
			uint8 reg = data[pos];
			const uint8 value = data[pos + 1];
			pos += 2;
			// Второй AY (TurboSound) — регистры с битом 7, голоса 4–6.
			const uint8 ssgChip = (code == 0xA5 || (code == 0xA0 && header.ayDual && (reg & 0x80))) ? 1 : 0;
			if(ssgChip && code == 0xA0)
				reg &= 0x7F;
			if(code == 0xA0 && reg >= 0x10)
				continue;
			if(code == 0x59)
			{
				// ADPCM-A: нажатие, общий уровень, уровень и сторона голоса — как у ритма.
				if(reg >= adpcmAReg.size())
					continue;
				adpcmAReg[reg] = value;
				if(reg == 0x00)
					reg = 0x10;
				else if(reg == 0x01)
					reg = 0x11;
				else if(reg >= 0x08 && reg <= 0x0D)
					reg += 0x10;
				else
					continue;
			}
			if(reg < 0x10)
			{
				SsgChip &chipState = ssgChips[ssgChip];
				auto &ssgReg = chipState.reg;
				int &ssgNoiseNow = chipState.noiseNow, &ssgEnvHiNow = chipState.envHiNow, &ssgEnvLoNow = chipState.envLoNow;
				uint32 &ssgShapeSample = chipState.shapeSample;
				bool &ssgShapeWritten = chipState.shapeWritten, &ssgShapePending = chipState.shapePending;
				ssgReg[reg] = value;
				const bool shapeWrite = (reg == 13);
				if(shapeWrite)
				{
					ssgShapeSample = sample;
					ssgShapeWritten = true;
					ssgShapePending = true;
				}
				const double ssgClock = header.opna ? header.opn2Clock / 4.0 : header.ayClock;
				for(uint8 lane = 0; lane < 3; lane++)
				{
					if((reg < 6 && reg / 2 != lane) || (reg >= 8 && reg <= 10 && reg - 8 != lane))
						continue;
					const uint8 voiceLane = static_cast<uint8>(ssgChip * 3 + lane);
					SsgLane &st = ssgLane[voiceLane];
					const uint8 channel = static_cast<uint8>(SSGBase + voiceLane);
					uint8 mode = 0;
					if(!(ssgReg[7] & (1 << lane)))
						mode |= 1;
					if(!(ssgReg[7] & (8 << lane)))
						mode |= 2;
					if(ssgReg[8 + lane] & 0x10)
						mode |= 4;
					// Тон выше слышимого (период 1–4) просто открывает шум и громкость.
					if(ssgClock / (16.0 * std::max(1, ssgReg[lane * 2] | ((ssgReg[lane * 2 + 1] & 15) << 8))) > 20000.0)
						mode &= ~1;
					const uint8 amplitude = ssgReg[8 + lane] & 15;
					// Без тона и шума звучит только огибающая (она сама становится
					// формой волны); постоянный уровень без огибающей не слышен.
					if(!(mode & 4) && (!(mode & 3) || !amplitude))
					{
						if(st.sounding)
							events.push_back({sample, channel, NOTE_KEYOFF, 255, -1});
						st.sounding = false;
						continue;
					}
					const uint8 volume = (mode & 4) ? uint8(64) : static_cast<uint8>(amplitude * 64 / 15);
					const uint16 period = static_cast<uint16>(std::max(1, ssgReg[lane * 2] | ((ssgReg[lane * 2 + 1] & 15) << 8)));
					const double hertz = ssgClock / (16.0 * period);
					const auto toneNote = NoteFromFrequency(hertz, FMOctave);
					const bool pitched = (mode & 1) && toneNote != NOTE_NONE;
					const double exact = ExactNote(hertz, FMOctave);
					const bool recent = st.sounding && sample - st.strikeSample <= SsgBurst && st.strike < events.size() && events[st.strike].channel == channel;
					// Общие регистры чипа: что паттерн ещё не знает — в событие.
					const auto shared = [&](VgmEvent &event)
					{
						if((mode & 2) && (ssgReg[6] & 31) != ssgNoiseNow)
							event.ssgNoise = static_cast<int8>(ssgNoiseNow = ssgReg[6] & 31);
						if(mode & 4)
						{
							if(ssgReg[12] != ssgEnvHiNow)
								event.ssgEnvHi = static_cast<int16>(ssgEnvHiNow = ssgReg[12]);
							if(ssgReg[11] != ssgEnvLoNow)
								event.ssgEnvLo = static_cast<int16>(ssgEnvLoNow = ssgReg[11]);
						}
					};
					if(shapeWrite && (mode & 4) && recent)
					{
						// Форма пришла в той же пачке, что и нота: удар с перезапуском.
						events[st.strike].ssgPatch = ssgKey(voiceLane, mode, ssgReg[13] & 15);
						shared(events[st.strike]);
						ssgShapePending = false;
						continue;
					}
					const bool restart = shapeWrite && (mode & 4);
					const double away = (!pitched || st.note == NOTE_NONE) ? 0.0 : std::abs(exact - st.note);
					if(!st.sounding || restart || away > 3.0 || ((mode & 4) && ssgShapePending))
					{
						// Удар. Огибающую он перезапускает, только если форму записали
						// рядом: иначе она идёт дальше, как на микросхеме.
						const bool withShape = (mode & 4) && (restart || ssgShapePending || (!st.sounding && ssgShapeWritten && sample - ssgShapeSample <= SsgBurst));
						if(withShape)
							ssgShapePending = false;
						VgmEvent event{sample, channel, pitched ? toneNote : (st.note != NOTE_NONE ? st.note : static_cast<ModCommand::NOTE>(NOTE_MIDDLEC)), volume, -1};
						event.ssgPatch = ssgKey(voiceLane, mode, withShape ? (ssgReg[13] & 15) : 16);
						if(pitched)
						{
							const int fine = FineFromOffset(exact - event.note);
							if(fine != st.fine)
								event.fine = st.fine = fine;
						}
						shared(event);
						st.sounding = true;
						st.mode = mode;
						st.note = event.note;
						st.volume = volume;
						st.strike = events.size();
						st.strikeSample = sample;
						events.push_back(event);
						pcmVoiceUsed[channel] = true;
						continue;
					}
					// Посреди ноты: режим, громкость, высота (легато и подстройка).
					VgmEvent event{sample, channel, NOTE_NONE, 255, -1};
					if(mode != st.mode)
						event.ssgMode = static_cast<int8>(st.mode = mode);
					if(volume != st.volume)
						event.volume = static_cast<uint8>(st.volume = volume);
					if(pitched)
					{
						if(away > 127.0 / 128.0)
						{
							event.note = toneNote;
							event.legato = true;
							st.note = toneNote;
						}
						const int fine = FineFromOffset(exact - st.note);
						if(fine != st.fine)
							event.fine = st.fine = fine;
					}
					shared(event);
					if(event.ssgMode >= 0 || event.volume != 255 || event.note != NOTE_NONE || event.fine >= 0
						|| event.ssgNoise >= 0 || event.ssgEnvHi >= 0 || event.ssgEnvLo >= 0)
						events.push_back(event);
				}
			} else if(reg == 0x10)
			{
				for(uint8 drum = 0; drum < RhythmChannels; drum++)
				{
					if(!(value & (1 << drum)))
						continue;
					const uint8 voice = static_cast<uint8>(RhythmBase + drum);
					if(value & 0x80)
					{
						pcmEvents.push_back({sample, voice, PcmWhat::Off});
						continue;
					}
					double rhythmRate = header.opn2Clock / (drum < 4 ? 432.0 : 864.0);
					if(header.IsOPNB())
					{
						rhythmRate = adpcmARate;
						rhythmSound[drum] = adpcmASound(drum);
						if(rhythmSound[drum] < 0)
							continue;
					} else if(rhythmSound[drum] < 0)
					{
						static constexpr const char *Names[RhythmChannels] = {"Bass Drum", "Snare", "Top Cymbal", "Hi-Hat", "Tom", "Rim Shot"};
						rhythmSound[drum] = addPcmSound(rhythmDecode(drum), rhythmRate, uint32_max, Names[drum]);
					}
					pcmVoiceUsed[voice] = true;
					const int pan = rhythmPanning(drum);
					if(pan != rhythmPan[drum])
						pcmEvents.push_back({sample, voice, PcmWhat::Pan, -1, 0.0, pan});
					rhythmPan[drum] = pan;
					rhythmVolume[drum] = rhythmGain(drum);
					pcmEvents.push_back({sample, voice, PcmWhat::On, rhythmSound[drum], rhythmRate, rhythmVolume[drum]});
				}
			} else if(reg == 0x11 || (reg >= 0x18 && reg <= 0x1D))
			{
				if(reg == 0x11)
					rhythmTotal = value;
				else
					rhythmLevel[reg - 0x18] = value;
				for(uint8 drum = 0; drum < RhythmChannels; drum++)
				{
					if(rhythmVolume[drum] < 0)
						continue;  // Ещё не звучал: уровень возьмёт при нажатии
					const uint8 voice = static_cast<uint8>(RhythmBase + drum);
					if(const int volume = rhythmGain(drum); volume != rhythmVolume[drum])
					{
						pcmEvents.push_back({sample, voice, PcmWhat::Volume, -1, 0.0, volume});
						rhythmVolume[drum] = volume;
					}
					if(const int pan = rhythmPanning(drum); pan != rhythmPan[drum])
					{
						pcmEvents.push_back({sample, voice, PcmWhat::Pan, -1, 0.0, pan});
						rhythmPan[drum] = pan;
					}
				}
			}
		} else if(!header.oplChips.empty() && ((code >= 0x5A && code <= 0x5F) || (code >= 0xAA && code <= 0xAF)))
		{
			if(pos + 2 > data.size())
				break;
			if(code == 0x5C && adpcmY8950 && data[pos] >= 0x07 && data[pos] <= 0x12)
				adpcmWrite(data[pos] - 0x07, (data[pos] == 0x08) ? static_cast<uint8>((data[pos + 1] & 0x0F) | 0xC0) : data[pos + 1]);
			else
				oplLog.Write(sample, code, data[pos], data[pos + 1]);
			pos += 2;
		} else if((code >= 0x40 && code <= 0x4E) || (code >= 0x55 && code <= 0x5F) || (code >= 0xA0 && code <= 0xBF))
		{
			pos += 2;
		} else if(code >= 0xC0 && code <= 0xDF)
		{
			pos += 3;
		} else if(code >= 0xE1)
		{
			pos += 4;
		} else
		{
			return false;  // Незнакомая команда: лучше отказаться, чем играть мусор
		}
	}

	closeHit();
	if(!header.oplChips.empty())
	{
		oplLog.Finish(sample);
		std::array<ModCommand::NOTE, OPLLog::Voices> pitchNote{};
		std::array<int, OPLLog::Voices> fineNow;
		fineNow.fill(0x80);
		for(const auto &e : oplLog.events)
		{
			VgmEvent event{e.sample, static_cast<uint8>(OPLBase + e.voice), NOTE_NONE, 255, -1};
			ModCommand::NOTE &base = pitchNote[e.voice];
			if(e.hertz > 0.0)
			{
				const double exact = ExactNote(e.hertz, 0);
				const bool playable = exact >= static_cast<int>(NOTE_MIN) && exact <= static_cast<int>(NOTE_MAX);
				if(e.what == OPLLog::What::On)
				{
					// Неиграемо низкая высота — голос молчит до следующего удара.
					base = playable ? static_cast<ModCommand::NOTE>(std::lround(exact)) : ModCommand::NOTE(NOTE_NONE);
					event.note = playable ? base : ModCommand::NOTE(NOTE_KEYOFF);
					if(playable)
						event.patch = OPLPatchTag + e.patch;
				} else if(playable && base != NOTE_NONE && std::abs(exact - base) > 127.0 / 128.0)
				{
					event.legato = true;
					event.note = base = static_cast<ModCommand::NOTE>(std::lround(exact));
				}
				if(playable && base != NOTE_NONE)
				{
					if(const int fine = FineFromOffset(exact - base); fine != fineNow[e.voice])
						event.fine = fineNow[e.voice] = fine;
				}
			} else if(e.what == OPLLog::What::Off)
			{
				event.note = NOTE_KEYOFF;
			} else if(e.what == OPLLog::What::Cut)
			{
				event.note = NOTE_NOTECUT;
			}
			if(e.volume >= 0)
				event.volume = static_cast<uint8>(e.volume);
			event.pan = e.pan;
			event.level = e.level;
			if(event.note != NOTE_NONE || event.fine >= 0 || event.volume != 255 || event.pan >= 0 || event.level != std::array<int8, 4>{-1, -1, -1, -1})
				events.push_back(event);
		}
		std::stable_sort(events.begin(), events.end(), [](const VgmEvent &a, const VgmEvent &b) { return a.sample < b.sample; });
		for(uint8 i = 0; i < OPLLog::Voices; i++)
			opllVoiceUsed[OPLBase + i] = oplLog.voiceUsed[i];
		for(const auto &e : oplLog.drumEvents)
		{
			const uint8 voice = static_cast<uint8>(OPLDrumBase + e.drum);
			if(e.pan >= 0)
				pcmEvents.push_back({e.sample, voice, PcmWhat::Pan, -1, 0.0, e.pan});
			if(e.sound >= 0)
			{
				const double rate = header.oplChips[e.drum / OPLLog::ChipDrums].Rate();
				std::vector<int16> drumPcm = oplLog.drumSounds[e.sound];
				for(int16 &v : drumPcm)
					v = oplAlone ? v : mpt::saturate_cast<int16>(Util::muldivr(v, header.oplGain, ChipVolumeUnity));
				const int sound = addPcmSound(std::move(drumPcm), rate, uint32_max, OPLLDrumNames[e.drum % OPLLog::ChipDrums]);
				pcmEvents.push_back({e.sample, voice, PcmWhat::On, sound, rate, e.volume});
				pcmVoiceUsed[voice] = true;
			} else if(e.volume >= 0)
			{
				pcmEvents.push_back({e.sample, voice, PcmWhat::Volume, -1, 0.0, e.volume});
			}
		}
	}
	// Частоту новой ноты драйвер ставит чуть раньше нажатия. Хвосту прежней она
	// слышна миг, а в строке тянулась бы целый кадр, поэтому пропускаем.
	if(tickMedian)
	{
		std::array<size_t, VgmChannels> nextStrike;
		nextStrike.fill(events.size());
		std::vector<bool> drop(events.size(), false);
		for(size_t i = events.size(); i-- > 0;)
		{
			VgmEvent &event = events[i];
			size_t &next = nextStrike[event.channel];
			if(ModCommand::IsNote(event.note) && !event.legato)
			{
				next = i;
			} else if(event.released && next < events.size() && events[next].sample - event.sample < std::min<uint32>(samplesPerRow, 2 * tickMedian))
			{
				drop[i] = true;
				if(events[next].fine < 0)
					events[next].fine = event.fine;
			}
		}
		size_t kept = 0;
		for(size_t i = 0; i < events.size(); i++)
		{
			if(!drop[i])
				events[kept++] = events[i];
		}
		events.resize(kept);
	}
	// Ведение LFO — только у драйверов по таймеру (Tiny Toon, Thunder Force IV): на
	// них это сверено с эталоном. Остальным глубину и скорость пока ставит нота.
	if(lfoFollowed && !tickMedian)
	{
		lfoFollowed = false;
		events.erase(std::remove_if(events.begin(), events.end(), [](const VgmEvent &e) { return e.lfoDepth >= 0; }), events.end());
	}
	if(lfoFollowed)
	{
		const auto first = std::find_if(events.begin(), events.end(), [](const VgmEvent &e) { return IsOPN2Voice(e.channel) && ModCommand::IsNote(e.note) && !e.legato; });
		const uint8 channel = (first != events.end()) ? first->channel : uint8(0);
		std::vector<VgmEvent> speeds;
		for(const auto &[when, speed] : lfoSpeeds)
		{
			VgmEvent event{};
			event.sample = when;
			event.channel = channel;
			event.volume = 255;
			event.lfoSpeed = static_cast<int8>(speed);
			speeds.push_back(event);
		}
		std::vector<VgmEvent> merged;
		std::merge(speeds.begin(), speeds.end(), events.begin(), events.end(), std::back_inserter(merged), [](const VgmEvent &l, const VgmEvent &r) { return l.sample < r.sample; });
		events = std::move(merged);
	}
	// Игровые логи (записи 0x8n): нарезка заново, по журналу. Перемотка 0xE0 —
	// не начало удара, а прыжок сжатия лога: один и тот же барабан Sonic 3 от
	// включения до выключения ЦАПа всегда 3836 записей, где бы внутри него ни
	// стояла перемотка. Резка по перемоткам дробила барабаны на десятки
	// обрывков (Angel Island 2: 73 сэмпла вместо трёх).
	//  - Драйверы Sonic 1/3/S&K/3D Blast/Spinball включают ЦАП (0x2B) заново с
	//    каждым ударом — это и есть начало.
	//  - Драйвер Sonic 2 включает ЦАП один раз. Там достоверно начало после
	//    тишины, а ещё после паузы драйвера с перемоткой рядом, если такие же
	//    записи приходят после разных звуков.
	//  - Удар, перебивший другой без всех этих признаков, узнаётся по перемотке,
	//    за которой (или чуть раньше) идёт начало уже известного удара.
	bool dacExact = false;
	if(dacBlockWrites && !dacLog.empty())
	{
		constexpr uint32 IdleSamples = VgmRate * 8 / 1000, StallSamples = VgmRate * 24 / 10000;
		constexpr size_t SignatureLength = 32, SeekBack = 32, WeakBack = 16;
		const size_t count = dacLog.size();
		std::string values(count, char(0));
		for(size_t i = 0; i < count; i++)
			values[i] = static_cast<char>(dacLog[i].value);
		const auto gap = [&](size_t i) { return i ? (dacLog[i].when - dacLog[i - 1].when) : uint32_max; };
		const auto signature = [&](size_t i) -> std::string
		{
			if(i + SignatureLength > count)
				return {};
			std::string s = values.substr(i, SignatureLength);
			return (std::set<char>(s.begin(), s.end()).size() >= 6) ? s : std::string{};
		};
		std::set<size_t> cuts;
		for(size_t i = 0; i < count; i++)
		{
			if(gap(i) > IdleSamples)
				cuts.insert(i);
		}
		const bool restarts = dacOn.size() >= 2 && dacOn.size() * 2 >= cuts.size();
		dacExact = restarts || !dacSeeks.empty();
		if(restarts)
		{
			cuts.clear();
			cuts.insert(0);  // Лог может начаться с уже включённым ЦАПом
			for(const size_t i : dacOn)
			{
				if(i < count)
					cuts.insert(i);
			}
		}
		if(dacExact)
		{
			std::set<std::string> starts;
			for(const size_t i : cuts)
			{
				if(auto s = signature(i); !s.empty())
					starts.insert(std::move(s));
			}
			if(!restarts)
			{
				std::map<std::string, int> candidates;
				for(size_t i = 0; i < count; i++)
				{
					if(gap(i) <= StallSamples || gap(i) > IdleSamples)
						continue;
					const auto seek = std::lower_bound(dacSeeks.begin(), dacSeeks.end(), i);
					if(seek == dacSeeks.end() || *seek > i + WeakBack)
						continue;
					if(auto s = signature(i); !s.empty())
						candidates[std::move(s)]++;
				}
				for(const auto &[s, times] : candidates)
				{
					if(times < 2 || starts.count(s))
						continue;
					std::set<std::string> before;
					for(size_t at = values.find(s); at != std::string::npos && before.size() < 3; at = values.find(s, at + 1))
					{
						const size_t length = std::min<size_t>(at, 12);
						before.insert(values.substr(at - length, length));
					}
					if(before.size() >= 3)
						starts.insert(s);
				}
				// Перед ударом драйвер готовит звук (от 1,8 мс), и пауза стоит почти
				// у каждого его начала. Ложное начало (драйвер задержался посреди
				// звука или лог начался на пару записей позже) идёт обычно без неё.
				constexpr uint32 SetupSamples = VgmRate * 15 / 10000, LongestStall = VgmRate * 17 / 1000;
				constexpr size_t LateStart = 8;
				std::set<std::string> real;
				std::vector<size_t> realAt;
				for(const auto &s : starts)
				{
					std::vector<size_t> paused;
					size_t total = 0;
					for(size_t at = values.find(s); at != std::string::npos; at = values.find(s, at + 1))
					{
						total++;
						if(gap(at) >= SetupSamples)
							paused.push_back(at);
					}
					if(paused.size() * 2 < total)
						continue;
					real.insert(s);
					realAt.insert(realAt.end(), paused.begin(), paused.end());
				}
				for(auto cut = cuts.begin(); cut != cuts.end();)
				{
					const auto s = signature(*cut);
					const bool rejected = !s.empty() && !real.count(s);
					bool late = false;
					for(size_t i = *cut + 1; rejected && !late && i <= *cut + LateStart; i++)
						late = std::find(realAt.begin(), realAt.end(), i) != realAt.end();
					if(rejected && (late || (*cut && gap(*cut) <= LongestStall)))
						cut = cuts.erase(cut);
					else
						++cut;
				}
				// Настоящее начало режет и без перемотки: звуки могли лечь в сжатый лог подряд.
				cuts.insert(realAt.begin(), realAt.end());
				starts = std::move(real);
			}
			for(const size_t seek : dacSeeks)
			{
				for(size_t back = 0; back <= std::min(SeekBack, seek); back++)
				{
					if(const auto s = signature(seek - back); !s.empty() && starts.count(s))
					{
						cuts.insert(seek - back);
						break;
					}
				}
			}
			raw.clear();
			hits.clear();
			dacWrites.clear();
			for(auto cut = cuts.begin(); cut != cuts.end(); ++cut)
			{
				size_t end = (std::next(cut) != cuts.end()) ? *std::next(cut) : count;
				if(const auto off = std::upper_bound(dacOff.begin(), dacOff.end(), *cut); off != dacOff.end() && *off < end)
					end = *off;
				for(size_t i = *cut; i < end;)
				{
					// Хвост без изменений — тишина; после неё внутри куска новый удар.
					Hit h{static_cast<uint32>(raw.size()), 0, dacLog[i].when, dacLog[i].when, static_cast<uint32>(dacWrites.size()), 0};
					size_t lastChanged = i, next = i + 1;
					uint8 held = dacLog[i].value;
					for(; next < end && dacLog[next].when - dacLog[lastChanged].when <= SilenceSamples; next++)
					{
						if(dacLog[next].value != held)
						{
							held = dacLog[next].value;
							lastChanged = next;
						}
					}
					// Частота записей — без пауз, которые драйвер делает каждый кадр.
					uint32 steps = 0, stepTime = 0;
					for(size_t k = i; k <= lastChanged; k++)
					{
						dacWrites.push_back(dacLog[k].value);
						h.writeCount++;
						if(k < lastChanged)
						{
							const uint32 length = dacLog[k + 1].when - dacLog[k].when;
							raw.insert(raw.end(), length, dacLog[k].value);
							if(length <= VgmRate / 1000)
							{
								steps++;
								stepTime += length;
							}
						}
					}
					raw.push_back(dacLog[lastChanged].value);
					h.last = dacLog[lastChanged].when + 1;
					h.bytes = h.last - h.first;
					h.rate = (steps >= 64 && stepTime) ? static_cast<double>(steps) * VgmRate / stepTime : 0.0;
					if(h.bytes > 64 && h.writeCount >= 16)
						hits.push_back(h);
					i = next;
				}
			}
		}
	}
	rfAdvance(sample);
	for(uint8 i = 0; i < RFChannels; i++)
		rfFinish(i, sample);
	// Сначала ноты с петлёй, потом остальные — им уже есть с кем сверяться.
	std::vector<bool> rfResolved(rfNotes.size(), false);
	for(size_t i = 0; i < rfNotes.size(); i++)
		rfResolved[i] = rfResolve(rfNotes[i], true);
	for(size_t i = 0; i < rfNotes.size(); i++)
	{
		if(!rfResolved[i])
			rfResolve(rfNotes[i], false);
	}
	rfNotes.clear();
	// HuC6280: недописанные записи DDA и звучащие голоса.
	for(uint8 ch = 0; ch < HuCChannels; ch++)
	{
		hucCloseDda(ch);
		if(huc[ch].playing)
			pcmEvents.push_back({sample, static_cast<uint8>(HuCBase + ch), PcmWhat::Off});
	}
	// Game Boy: секвенсор до конца лога, звучащие голоса гасим.
	if(header.gbClock)
		gbAdvance(sample);
	for(uint8 ch = 0; ch < GBChannels; ch++)
	{
		if(gb[ch].playing)
			pcmEvents.push_back({sample, static_cast<uint8>(GBBase + ch), PcmWhat::Off});
	}
	// Куски PWM: значения из данных потока по шагу, относительно середины цикла.
	for(int stream = 0; stream < 256; stream++)
		closeSegment(static_cast<uint8>(stream), sample);
	std::array<bool, VgmChannels> pwmPanned{};
	for(const auto &seg : pwmSegments)
	{
		const auto &source = streamData[seg.bank];
		if(!seg.frequency || seg.endSample <= seg.startSample)
			continue;
		const uint64 commands = static_cast<uint64>((seg.endSample - seg.startSample) * static_cast<double>(seg.frequency) / VgmRate);
		std::vector<int16> pcmData;
		pcmData.reserve(static_cast<size_t>(std::min<uint64>(commands, MAX_SAMPLE_LENGTH)));
		// Значение PWM — 12 бит со знаком (как читает libvgm).
		std::vector<double> values;
		values.reserve(static_cast<size_t>(std::min<uint64>(commands, MAX_SAMPLE_LENGTH)));
		for(uint64 n = 0; n < commands && values.size() < MAX_SAMPLE_LENGTH; n++)
		{
			const uint64 at = seg.byteOffset + (seg.stepBase + n * seg.stepSize) * 2u;
			if(at + 1 >= source.size())
				break;
			const int raw = (source[at] | (source[at + 1] << 8)) & 0xFFF;
			values.push_back((raw & 0x800) ? raw - 0x1000 : raw);
		}
		const double halfCycle = (seg.cycle >= 64) ? seg.cycle / 2.0 : 2048.0;
		// Выход PWM идёт через разделительный конденсатор: постоянную
		// составляющую убираем фильтром около 20 Гц, иначе на краях щелчки.
		const double keep = 1.0 - 2.0 * 3.14159265358979323846 * 20.0 / seg.frequency;
		double previous = values.empty() ? 0.0 : values.front(), filtered = 0.0;
		for(const double value : values)
		{
			filtered = value - previous + keep * filtered;
			previous = value;
			// Полный размах — половина цикла в каждую сторону.
			pcmData.push_back(static_cast<int16>(std::clamp(filtered / halfCycle * 32767.0, -32768.0, 32767.0)));
		}
		const uint32 played = static_cast<uint32>(pcmData.size());
		const int sound = addPcmSound(std::move(pcmData), seg.frequency, uint32_max, "PWM");
		if(sound < 0)
			continue;
		if(!pwmPanned[seg.voice])
		{
			pcmEvents.push_back({seg.startSample, seg.voice, PcmWhat::Pan, -1, 0.0, (seg.voice == PWMBase) ? 0 : 255});
			pwmPanned[seg.voice] = true;
		}
		pcmEvents.push_back({seg.startSample, seg.voice, PcmWhat::On, sound, static_cast<double>(seg.frequency), 64});
		const uint32 naturalEnd = seg.startSample + static_cast<uint32>(played * static_cast<double>(VgmRate) / seg.frequency);
		if(seg.endSample < naturalEnd)
			pcmEvents.push_back({seg.endSample, seg.voice, PcmWhat::Off});
	}
	std::stable_sort(pcmEvents.begin(), pcmEvents.end(), [](const PcmEvent &a, const PcmEvent &b) { return a.sample < b.sample; });
	if(events.empty() && hits.empty() && pcmEvents.empty() && ymzEvents.empty() && blockStarts.empty())
		return false;

	// Голосов YMZ280B заводим столько, сколько их реально нажималось.
	uint8 ymzVoicesUsed = 0;
	for(const auto &e : ymzEvents)
	{
		if(e.what == YMZWhat::KeyOn)
			ymzVoicesUsed = std::max<uint8>(ymzVoicesUsed, static_cast<uint8>(e.channel + 1));
	}
	// Каналы модуля — только под чипы из файла, в порядке YM2612, PSG, YM2151, YMZ280B.
	std::array<int, VgmChannels> moduleChannel;
	moduleChannel.fill(-1);
	CHANNELINDEX usedChannels = 0;
	for(uint8 voice = 0; voice < VgmChannels; voice++)
	{
		const bool present = (voice < FMChannels) ? (header.opn2Clock != 0)
			: (voice < OPMBase) ? (header.psgClock != 0)
			: (voice < YMZBase) ? (header.opmClock != 0)
			: (voice < RFBase) ? (header.ymzClock != 0 && !ymzRom.empty() && voice - YMZBase < ymzVoicesUsed)
			: pcmVoiceUsed[voice] || opllVoiceUsed[voice];
		if(voice == ExtChannel && splitChannel3)
		{
			for(uint8 op = 0; op < 4; op++)
				moduleChannel[ExtBase + op] = usedChannels++;
			continue;
		}
		if(present)
			moduleChannel[voice] = usedChannels++;
	}
	InitializeGlobals(MOD_TYPE_MPT, usedChannels);
	m_fmFnumFloor = fnumFloor;
	m_SongFlags.set(SONG_IMPORTED);  // Ctrl+S спросит имя, а не запишет модуль поверх лога
	m_nSamplePreAmp = m_nVSTiVolume = 48;
	// Баланс чипов как у плат в MAME. Сэмплы (PCM) идут через общее
	// усиление сэмплов, синтезаторы — через громкость своего чипа.
	// Battle Garrega: YM2151 0,3, OKIM6295 0,6; при выходах самих чипов это
	// OKI на 24 дБ громче, чем у нас вышло бы по умолчанию.
	// 32X: PWM в полный размах в 3,5 раза громче полного голоса FM, как в
	// libvgm (в PicoDrive 4; в MAME 2,5, но FM и ЦАП там приглушены вынужденно).
	// FM и PSG между собой как на Mega Drive; запас в 6 дБ на сумму с PWM.
	const bool pwmSong = !pwmSegments.empty();
	if(header.okiClock && std::any_of(pcmVoiceUsed.begin() + OKIBase, pcmVoiceUsed.begin() + OKIBase + OKIChannels, [](bool b) { return b; }))
	{
		// Ещё -6 дБ на оба: удары OKI иначе упираются в потолок. И OKI ещё
		// на 5 дБ тише соотношения MAME: так комфортнее на слух (автор
		// подобрал громкость каналов 36 из 64), 96 * 36 / 64 = 54.
		m_chipVolume[ChipOPM] = ChipVolumeUnity / 8;
		m_nSamplePreAmp = 54;
	}
	if(header.opna)
	{
		// Ритм YM2608 против FM как у libvgm (ядро MAME): сверено синтетическим
		// логом с каждым ударным, разница 13,9 дБ при усилении 48.
		m_nSamplePreAmp = 238;
		// Двум чипам — вдвое тише, как у libvgm.
		if(header.opnDual)
			m_chipVolume[ChipOPN2] = ChipVolumeUnity / 2;
	}
	if(header.hucClock)
	{
		// HuC6280 против libvgm (Ootake): все шесть голосов поодиночке
		// выходили на 2,4 дБ тише при усилении 48.
		m_nSamplePreAmp = 64;
	}
	if(header.opllClock)
	{
		// YM2413 против emu2413: голоса OPL выходили на 9,6 дБ громче, снятые
		// с emu2413 ударные при усилении 48 — на 14,7 дБ тише (синтетические
		// логи, все тембры ПЗУ и ударные по одному). libvgm играет чип ещё на
		// 5,8 дБ громче: мелодия и ударные 40 логов MSX сходятся до 0,1 дБ.
		m_chipVolume[ChipOPL] = 167;
		if(std::any_of(pcmVoiceUsed.begin() + OPLLDrumBase, pcmVoiceUsed.begin() + OPLLDrumBase + OPLLDrums, [](bool b) { return b; }))
			m_nSamplePreAmp = 510;
	}
	if(!header.oplChips.empty())
	{
		// OPL3 и OPL2 против libvgm: голоса выходили на 3,6 дБ громче (медиана по
		// 51 логу), ударные при усилении 48 — на 8,3 дБ тише (синтетические логи).
		// Двум чипам — вдвое тише, как у libvgm: иначе сумма упирается в потолок.
		const uint16 share = header.oplChips.size() > 1 ? 2 : 1;
		m_chipVolume[ChipOPL] = 170 / share;
		if(std::any_of(pcmVoiceUsed.begin() + OPLDrumBase, pcmVoiceUsed.begin() + OPLDrumBase + OPLLog::Drums, [](bool b) { return b; }) || (adpcmY8950 && pcmVoiceUsed[ADPCMBBase]))
			m_nSamplePreAmp = 125 / share;
	}
	if(pwmSong)
	{
		m_chipVolume[ChipOPN2] = ChipVolumeUnity / 2;
		m_chipVolume[ChipPSG] = ChipVolumeUnity / 2;
		m_nSamplePreAmp = 53;
	} else if(!hits.empty() && !header.okiClock && !header.ymzClock
		&& std::none_of(pcmVoiceUsed.begin(), pcmVoiceUsed.end(), [](bool b) { return b; }))
	{
		// ЦАП YM2612 — единственные сэмплы песни. В микросхеме он подменяет
		// выход шестого канала на той же шкале, что FM, а при усилении 48 у
		// нас выходил на 2,1 дБ тише (медиана по 170 трекам семи игр):
		// барабаны звучали слабее, чем на приставке.
		m_nSamplePreAmp = 61;
	}
	if(header.psgClock)
		m_chipVolume[ChipPSG] = mpt::saturate_cast<uint16>(Util::muldivr_unsigned(m_chipVolume[ChipPSG], header.psgGain, ChipVolumeUnity));
	if(!header.oplChips.empty() && !oplAlone)
		m_chipVolume[ChipOPL] = mpt::saturate_cast<uint16>(Util::muldivr_unsigned(m_chipVolume[ChipOPL], header.oplGain, ChipVolumeUnity));
	if(header.opllClock)
		m_chipVolume[ChipOPL] = mpt::saturate_cast<uint16>(Util::muldivr_unsigned(m_chipVolume[ChipOPL], header.opllGain, ChipVolumeUnity));
	if(header.volumeModifier)
	{
		// Громкость лога, заданная тем, кто его снимал (так её играют VGMPlay и
		// libvgm). Тише — общей громкостью песни, громче — усилением сэмплов и
		// чипов: общая громкость выше 256 не поднимается.
		const double gain = std::exp2(header.volumeModifier / 32.0);
		if(gain < 1.0)
		{
			m_nDefaultGlobalVolume = static_cast<uint32>(std::max(1l, std::lround(MAX_GLOBAL_VOLUME * gain)));
		} else
		{
			m_nSamplePreAmp = static_cast<uint32>(std::min(2000l, std::lround(m_nSamplePreAmp * gain)));
			for(auto &volume : m_chipVolume)
				volume = mpt::saturate_round<uint16>(volume * gain);
		}
	}
	// Заголовок может поднять YM2413 выше обычного; libvgm тогда убавляет всю
	// сумму, а у нас она упиралась в потолок.
	if(header.opllClock && header.opllGain > ChipVolumeUnity)
		m_nDefaultGlobalVolume = std::max(1u, Util::muldivr_unsigned(m_nDefaultGlobalVolume, ChipVolumeUnity, header.opllGain));
	// Драйвер по таймеру (Tiny Toon: тик 4,3 мс): строка — его тик. Барабаны там
	// собраны прыжками высоты на каждом тике, и в кадр попадал лишь каждый
	// четвёртый. Берём только ровный таймер: у Thunder Force IV он служит и
	// другому, и записи по нему не ложатся. Тик, который драйвер пропустил,
	// становится пустой строкой, иначе сетка уползала бы от лога.
	// Кадр Game Boy — 70224 такта (59,73 Гц): 735 отсчётов уползали бы от
	// записей драйвера на строку за 220 строк.
	double frameLength = header.gbClock ? VgmRate * 70224.0 / header.gbClock : static_cast<double>(samplesPerRow);
	double rowLength = frameLength;
	std::vector<uint32> tickRow;
	if(tickMedian)
	{
		uint64 total = 0;
		uint32 even = 0;
		for(const uint32 period : tickPeriods)
		{
			if(period * 10 < tickMedian * 9 || period * 10 > tickMedian * 11)
				continue;
			total += period;
			even++;
		}
		// Тики не чаще пары за кадр сетке не нужны.
		if(tickMedian * 2 <= samplesPerRow && even * 20u >= tickPeriods.size() * 19u)
		{
			rowLength = static_cast<double>(total) / even;
			uint32 row = mpt::saturate_round<uint32>(driverTicks[0] / rowLength);
			tickRow.push_back(row);
			for(size_t i = 1; i < driverTicks.size(); i++)
			{
				row++;
				while(driverTicks[i] > (row + 0.75) * rowLength)
					row++;
				tickRow.push_back(row);
			}
		}
	}
	// Драйвер, у которого ноты отмеряет таймер B, а обработка тика запаздывает
	// как придётся (Thunder Force IV): период считаем по самому таймеру и
	// уточняем по логу. Длинный тик делим на строки, чтобы эффекты не грубели.
	uint32 timerSplit = 1;
	int32 timerShift = 0;  // На сколько строк сдвинуть, чтобы ноты были ближе к логу
	std::vector<std::pair<uint32, double>> timerStart;  // С какого отсчёта лога где начало тика
	// Без YM2612 тики YM2151 видны по пачкам его записей: период — по ним же.
	const bool opmTimer = tickRow.empty() && !header.opn2Clock && (header.opmClock || !header.oplChips.empty()) && opmBursts.size() >= 64;
	if(tickRow.empty() && ((timerB >= 0 && !timerBChanges && tickMedian) || opmTimer))
	{
		constexpr double TwoPi = 2.0 * 3.14159265358979323846;
		const auto &ticks = opmTimer ? opmBursts : timerBResets;
		std::vector<uint32> strikes;
		for(const auto &event : events)
		{
			const bool fm = IsOPN2Voice(event.channel) || (event.channel >= OPMBase && event.channel < OPMBase + OPMChannels) || (event.channel >= OPLBase && event.channel < OPLDrumBase);
			if(fm && ModCommand::IsNote(event.note) && !event.legato)
				strikes.push_back(event.sample);
		}
		// Насколько моменты ложатся на сетку с таким периодом.
		const auto focus = [](const std::vector<uint32> &times, double period, double until) -> double
		{
			double sumSin = 0.0, sumCos = 0.0;
			uint32 count = 0;
			for(const uint32 time : times)
			{
				if(time > until)
					break;
				const double angle = TwoPi * std::fmod(time, period) / period;
				sumSin += std::sin(angle);
				sumCos += std::cos(angle);
				count++;
			}
			return count ? std::hypot(sumSin, sumCos) / count : 0.0;
		};
		double period = 0.0;
		if(opmTimer)
		{
			// Тик, где драйверу нечего писать, выпадает, поэтому середина, а не среднее.
			std::vector<uint32> gaps;
			for(size_t i = 1; i < ticks.size(); i++)
				gaps.push_back(ticks[i] - ticks[i - 1]);
			std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());
			period = gaps[gaps.size() / 2];
		} else
		{
			period = (256 - timerB) * 16.0 * 144.0 / header.opn2Clock * VgmRate;
		}
		if(ticks.size() >= 64 && strikes.size() >= 16 && period >= VgmRate / 400.0)
		{
			double span = period * 0.01;
			for(double length = VgmRate * 4.0;; length *= 2.0)
			{
				const double step = 0.1 * period * period / length;
				double best = -1.0, bestPeriod = period;
				for(double candidate = period - span; candidate <= period + span; candidate += step)
				{
					if(const double value = focus(ticks, candidate, ticks.front() + length); value > best)
					{
						best = value;
						bestPeriod = candidate;
					}
				}
				period = bestPeriod;
				span = step * 2.0;
				if(ticks.front() + length >= ticks.back())
					break;
			}
			double sharp = focus(ticks, period, uint32_max);
			// Начало песни бывает в другой фазе (Thunder Force IV, 14: первые 2 с), и
			// по первым секундам период выходит с перекосом, а дальше окно поиска уже
			// не пускает к верному. Тогда ищем по всей песне сразу.
			if(sharp < 0.5 && ticks.back() > ticks.front())
			{
				const double formula = period;
				const double step = 0.1 * formula * formula / (ticks.back() - ticks.front());
				for(double candidate = formula * 0.99; candidate <= formula * 1.01; candidate += step)
				{
					if(const double value = focus(ticks, candidate, uint32_max); value > sharp)
					{
						sharp = value;
						period = candidate;
					}
				}
			}
			// Ноты, которые ложатся на кадр, идут не от таймера. Пачки YM2151 и
			// есть записи: кадровый драйвер дал бы период кадра, а совпадение нот с
			// кадром там — кратность тиков (367 * 2 = 735).
			// Шаг в несколько кадров — не тик, а промежуток между аккордами.
			const bool chordStep = !header.oplChips.empty() && period > samplesPerRow * 3.5;
			bool steady = opmTimer || focus(strikes, samplesPerRow, uint32_max) < 0.3;
			// Тик в кадр (выгрузка Furnace) — кадровая сетка и так верна.
			if(opmTimer && (chordStep || std::abs(period - samplesPerRow) < samplesPerRow * 0.02))
				steady = false;
			// Смена темпа посреди песни (Battle Garrega, Ending: 459 -> 580) одной
			// сетке не по силам, такие песни делятся на отрезки ниже. Короче
			// полутора тиков — одиночные тики.
			constexpr size_t Stretch = 400;
			for(size_t from = 1; opmTimer && steady && from + Stretch / 2 < ticks.size(); from += Stretch)
			{
				std::vector<uint32> gaps;
				for(size_t i = from; i < std::min(from + Stretch, ticks.size()); i++)
				{
					if(ticks[i] - ticks[i - 1] < period * 1.5)
						gaps.push_back(ticks[i] - ticks[i - 1]);
				}
				if(gaps.size() < Stretch / 4)
					continue;
				std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());
				steady = std::abs(gaps[gaps.size() / 2] - period) < period * 0.08;
			}
			// Тик в логах OPL ровный; размытый — это драйвер, который пишет в чип
			// без остановки, и пачки там не тики.
			if(sharp >= (header.oplChips.empty() ? 0.5 : 0.85) && steady)
			{
				timerSplit = std::max<uint32>(1, static_cast<uint32>(std::ceil(period / (samplesPerRow * 1.05))));
				rowLength = period / timerSplit;
				// Обработка только запаздывает: начало тика — там, где моменты гуще
				// всего. Оно понемногу плывёт, поэтому ищем его по участкам.
				constexpr size_t Bins = 50;
				// Фаза тика YM2151 не плывёт, а нажатия последних каналов у быстрых
				// песен (Erupter: пачка дольше тика) заходят в следующий тик и сбили
				// бы поиск по участкам. Граница одна на песню — там, где за весь лог
				// меньше всего нажатий и начал пачек: ноты одного тика не разойдутся.
				if(opmTimer)
				{
					std::array<uint32, Bins> bins{};
					const auto bin = [&](uint32 time) { return std::min(static_cast<size_t>(std::fmod(time, period) / period * Bins), Bins - 1); };
					for(const uint32 strike : strikes)
						bins[bin(strike)]++;
					for(const uint32 tick : ticks)
						bins[bin(tick)]++;
					size_t emptiest = 0;
					uint32 fewest = uint32_max;
					for(size_t i = 0; i < Bins; i++)
					{
						const uint32 around = bins[(i + Bins - 1) % Bins] + 2 * bins[i] + bins[(i + 1) % Bins];
						if(around < fewest)
						{
							fewest = around;
							emptiest = i;
						}
					}
					timerStart.emplace_back(0, std::remainder((emptiest + 0.5) / Bins * period, period));
				}
				for(size_t from = 0; !opmTimer && from < ticks.size(); from += Stretch)
				{
					const size_t to = std::min(from + Stretch, ticks.size());
					// Короткий хвост лога своего начала не показывает.
					if(from && to - from < Stretch / 4)
						break;
					std::array<uint32, Bins> bins{};
					for(size_t i = from; i < to; i++)
						bins[std::min(static_cast<size_t>(std::fmod(ticks[i], period) / period * Bins), Bins - 1)]++;
					size_t densest = 0;
					for(size_t i = 1; i < Bins; i++)
					{
						if(bins[i] + bins[(i + 1) % Bins] > bins[densest] + bins[(densest + 1) % Bins])
							densest = i;
					}
					// Граница строк — в самом пустом месте перед началом тика: туда
					// не доходят ни ранние тики, ни самые поздние ноты прошлого.
					for(const uint32 strike : strikes)
					{
						if(strike >= ticks[from] && strike < ticks[to - 1])
							bins[std::min(static_cast<size_t>(std::fmod(strike, period) / period * Bins), Bins - 1)]++;
					}
					size_t gap = 1;
					uint32 fewest = uint32_max;
					for(size_t back = 1; back <= Bins / 4; back++)
					{
						const uint32 around = bins[(densest + Bins - back) % Bins] + bins[(densest + Bins - back - 1) % Bins];
						if(around < fewest)
						{
							fewest = around;
							gap = back;
						}
					}
					const double start = (static_cast<double>(densest) - gap) / Bins * period;
					if(timerStart.empty())
						timerStart.emplace_back(0, std::remainder(start, period));
					else
						timerStart.emplace_back(ticks[from], timerStart.back().second + std::remainder(start - timerStart.back().second, period));
				}
				double late = 0.0;
				for(const uint32 strike : strikes)
				{
					const auto next = std::upper_bound(timerStart.begin(), timerStart.end(), strike, [](uint32 time, const auto &start) { return time < start.first; });
					const double start = std::prev(next)->second;
					late += start - timerStart.front().second + std::fmod(std::max(0.0, strike - start), period);
				}
				timerShift = mpt::saturate_round<int32>((timerStart.front().second + late / strikes.size()) / rowLength);
			}
		}
	}
	// Сколько кадров в строке. Кадр на строку точен, но паттерны выходят в 2–3
	// раза длиннее исходных. Компактный режим (по умолчанию) ищет шаг строки
	// по моментам нажатий: самый крупный шаг, на сетку которого ложится
	// большинство нот; остальные ноты получают задержку SDx, так что время
	// нот остаётся точным. Сглаживаются только изменения внутри строки.
	// Смену темпа компактные строки не переносят.
#ifdef MODPLUG_TRACKER
	const bool compact = TrackerSettings::Instance().vgmCompactRows;
#else
	const bool compact = (std::getenv("OPENFMT_VGM_COMPACT") != nullptr);  // По умолчанию точный режим, как в трекере
#endif
	// Темп меняется посреди песни (Thunder Force IV: новое значение таймера B,
	// замедления в конце; Battle Garrega, Ending: тик 459 -> 530 -> 580). Песня
	// делится на отрезки с ровным тиком. Темп у модуля один, а у паттернов
	// отрезка своё число строк на долю: строка в каждом отрезке почти точно
	// равна тику лога, и сетка не уплывает ни внутри отрезка, ни на стыке.
	struct TimerPiece
	{
		uint32 from;     // С какого отсчёта лога действует
		double start;    // Где начинается тик
		double period;
		uint32 split;
		int32 rowBase;   // Строка этого начала тика
	};
	struct TimerRun
	{
		size_t piece;    // Первый кусок отрезка
		double rowLength;
		ROWINDEX rowsPerBeat;
		int32 rows;
		ROWINDEX lastRowsPerBeat = 0;  // Последняя строка перед следующим отрезком, если она не как все
	};
	std::vector<TimerPiece> timerPieces;
	std::vector<TimerRun> timerRuns;
	double runTempo = 0.0;
	if(!compact && timerStart.empty() && tickRow.empty() && ((timerB >= 0 && timerBChanges && tickMedian && header.opn2Clock) || opmTimer))
	{
		constexpr double TwoPi = 2.0 * 3.14159265358979323846;
		constexpr size_t Stretch = 400, Bins = 50;
		const auto &ticks = opmTimer ? opmBursts : timerBResets;
		std::vector<uint32> strikes;
		for(const auto &event : events)
		{
			const bool fm = IsOPN2Voice(event.channel) || (event.channel >= OPMBase && event.channel < OPMBase + OPMChannels) || (event.channel >= OPLBase && event.channel < OPLDrumBase);
			if(fm && ModCommand::IsNote(event.note) && !event.legato)
				strikes.push_back(event.sample);
		}
		const auto focus = [](const std::vector<uint32> &times, double period, double until) -> double
		{
			double sumSin = 0.0, sumCos = 0.0;
			uint32 count = 0;
			for(const uint32 time : times)
			{
				if(time > until)
					break;
				const double angle = TwoPi * std::fmod(time, period) / period;
				sumSin += std::sin(angle);
				sumCos += std::cos(angle);
				count++;
			}
			return count ? std::hypot(sumSin, sumCos) / count : 0.0;
		};
		const auto medianOf = [](std::vector<double> values)
		{
			std::nth_element(values.begin(), values.begin() + values.size() / 2, values.end());
			return values[values.size() / 2];
		};
		struct Run
		{
			size_t first;    // Первый тик (YM2151)
			double period;
			uint32 write;    // Когда записан новый таймер (YM2612)
		};
		std::vector<Run> runs;
		if(ticks.size() >= 64 && strikes.size() >= 16)
		{
			if(opmTimer)
			{
				// Новый темп — когда тики подряд идут ровно с другим шагом.
				// Одиночный выпавший тик (шаг вдвое) медиану не сдвинет.
				std::vector<double> gaps;
				for(size_t i = 1; i < ticks.size(); i++)
					gaps.push_back(ticks[i] - ticks[i - 1]);
				constexpr size_t Confirm = 8;
				// Логи OPL пишут трекеры и эмуляторы: тик там ровный, и видны мелкие
				// шаги темпа (замедление по 2 %).
				const double differs = header.opmClock ? 0.04 : 0.012;
				double current = medianOf(std::vector<double>(gaps.begin(), gaps.begin() + std::min<size_t>(32, gaps.size())));
				runs.push_back({0, current, 0});
				for(size_t i = 1; i + Confirm < gaps.size(); i++)
				{
					if(std::abs(gaps[i] - current) < current * differs)
						continue;
					const double next = medianOf(std::vector<double>(gaps.begin() + i, gaps.begin() + i + Confirm));
					if(std::abs(next - current) < current * differs)
						continue;
					const auto agree = std::count_if(gaps.begin() + i, gaps.begin() + i + Confirm, [next](double gap) { return std::abs(gap - next) < next * 0.02; });
					if(agree < static_cast<ptrdiff_t>(Confirm * 3 / 4))
						continue;
					runs.push_back({i, next, 0});
					current = next;
					i += Confirm - 1;
				}
				// Период отрезка — по всему отрезку, а не по медиане.
				for(size_t r = 0; r < runs.size(); r++)
				{
					const size_t last = (r + 1 < runs.size()) ? runs[r + 1].first : ticks.size() - 1;
					double count = 0.0;
					for(size_t i = runs[r].first + 1; i <= last; i++)
						count += std::max(1.0, std::round((ticks[i] - ticks[i - 1]) / runs[r].period));
					if(count >= 1.0)
						runs[r].period = (ticks[last] - ticks[runs[r].first]) / count;
				}
			} else if(!timerBWrites.empty())
			{
				const double unit = 16.0 * 144.0 / header.opn2Clock * VgmRate;
				uint8 value = timerBWrites.front().second;
				for(const auto &[when, written] : timerBWrites)
				{
					if(when <= ticks.front())
						value = written;
				}
				runs.push_back({0, (256 - value) * unit, 0});
				for(const auto &[when, written] : timerBWrites)
				{
					if(when > ticks.front() && written != value)
					{
						runs.push_back({0, (256 - written) * unit, when});
						value = written;
					}
				}
			}
		}
		// Тики отрезка (YM2612 — по времени записи таймера).
		std::vector<std::vector<uint32>> ticksOf;
		size_t longest = 0;
		for(size_t r = 0; r < runs.size(); r++)
		{
			if(opmTimer)
			{
				ticksOf.emplace_back(ticks.begin() + runs[r].first, (r + 1 < runs.size()) ? ticks.begin() + runs[r + 1].first : ticks.end());
			} else
			{
				ticksOf.emplace_back();
				for(const uint32 tick : ticks)
				{
					if(tick >= runs[r].write && (r + 1 == runs.size() || tick < runs[r + 1].write))
						ticksOf.back().push_back(tick);
				}
			}
			if(ticksOf[r].size() > ticksOf[longest].size())
				longest = r;
		}
		// Период уточняем по логу: так, чтобы тики ложились на сетку плотнее всего.
		const auto refine = [&](const std::vector<uint32> &times, double period)
		{
			double span = period * 0.01;
			for(double length = VgmRate * 4.0;; length *= 2.0)
			{
				const double step = 0.1 * period * period / length;
				double best = -1.0, bestPeriod = period;
				for(double candidate = period - span; candidate <= period + span; candidate += step)
				{
					if(const double value = focus(times, candidate, times.front() + length); value > best)
					{
						best = value;
						bestPeriod = candidate;
					}
				}
				period = bestPeriod;
				span = step * 2.0;
				if(times.front() + length >= times.back())
					break;
			}
			return period;
		};
		bool fits = runs.size() >= 2 && ticksOf[longest].size() >= 64 && ticksOf[0].size() >= Stretch / 4;
		if(fits && opmTimer)
		{
			for(size_t r = 0; r < runs.size(); r++)
			{
				if(ticksOf[r].size() >= 64)
					runs[r].period = refine(ticksOf[r], runs[r].period);
			}
		} else if(fits)
		{
			// Таймер YM2612 — по самому длинному отрезку, поправка на всех одна.
			const double formula = runs[longest].period;
			const double period = refine(ticksOf[longest], formula);
			for(auto &run : runs)
				run.period *= period / formula;
			// Ноты, которые ложатся на кадр, идут не от таймера.
			fits = focus(strikes, samplesPerRow, uint32_max) < 0.3;
		}
		if(fits)
		{
			fits = focus(ticksOf[longest], runs[longest].period, uint32_max) >= (header.oplChips.empty() ? 0.5 : 0.85)
				&& std::abs(runs[longest].period - samplesPerRow) >= samplesPerRow * 0.02;
			for(const auto &run : runs)
				fits = fits && run.period >= VgmRate / 400.0;
		}
		for(size_t r = 0; fits && r < runs.size(); r++)
		{
			const double period = runs[r].period;
			const uint32 split = std::max<uint32>(1, static_cast<uint32>(std::ceil(period / (samplesPerRow * 1.05))));
			const auto &times = ticksOf[r];
			// Где отрезок начнётся по сетке прошлого: таймер YM2612 берёт новое
			// значение на следующем переполнении; тик YM2151 — с первой пачки
			// нового шага, с тем же запаздыванием пачек, что было.
			double predicted = 0.0;
			if(r > 0)
			{
				const TimerPiece &prev = timerPieces.back();
				if(opmTimer)
				{
					double sumSin = 0.0, sumCos = 0.0;
					for(const uint32 tick : ticksOf[r - 1])
					{
						const double angle = TwoPi * std::fmod(tick - prev.start + prev.period * 64.0, prev.period) / prev.period;
						sumSin += std::sin(angle);
						sumCos += std::cos(angle);
					}
					double late = std::atan2(sumSin, sumCos) / TwoPi * prev.period;
					if(late < 0.0)
						late += prev.period;
					predicted = ticks[runs[r].first] - late;
				} else
				{
					predicted = prev.start + (std::floor((runs[r].write - prev.start) / prev.period) + 1.0) * prev.period;
				}
			}
			const auto addPiece = [&](uint32 from, double start)
			{
				int32 rowBase = 0;
				if(!timerPieces.empty())
				{
					const TimerPiece &prev = timerPieces.back();
					from = std::max(from, prev.from + 1);
					rowBase = prev.rowBase;
					if(timerRuns.back().piece == timerPieces.size())
						rowBase += mpt::saturate_round<int32>((start - prev.start) / prev.period) * static_cast<int32>(prev.split);
				}
				timerPieces.push_back({from, start, period, split, rowBase});
			};
			timerRuns.push_back({timerPieces.size(), period / split, 0, 0});
			if(times.size() < Stretch / 4)
			{
				// Короткий отрезок (замедление в конце) своего начала не покажет.
				addPiece(static_cast<uint32>(std::max(0.0, predicted)), predicted);
				continue;
			}
			if(opmTimer)
			{
				// Граница — там, где за весь отрезок меньше всего нажатий и начал
				// пачек (как и без смены темпа).
				std::array<uint32, Bins> bins{};
				const auto bin = [&](uint32 time) { return std::min(static_cast<size_t>(std::fmod(time - predicted + period * 64.0, period) / period * Bins), Bins - 1); };
				for(const uint32 strike : strikes)
				{
					if(strike >= times.front() && strike <= times.back())
						bins[bin(strike)]++;
				}
				for(const uint32 tick : times)
					bins[bin(tick)]++;
				size_t emptiest = 0;
				uint32 fewest = uint32_max;
				for(size_t i = 0; i < Bins; i++)
				{
					const uint32 around = bins[(i + Bins - 1) % Bins] + 2 * bins[i] + bins[(i + 1) % Bins];
					if(around < fewest)
					{
						fewest = around;
						emptiest = i;
					}
				}
				const double start = predicted + std::remainder((emptiest + 0.5) / Bins * period, period);
				addPiece(r ? static_cast<uint32>(std::max(0.0, start)) : 0, start);
				continue;
			}
			// YM2612: начало тика плывёт, ищем его по участкам, как без смены темпа.
			for(size_t from = 0; from < times.size(); from += Stretch)
			{
				const size_t to = std::min(from + Stretch, times.size());
				if(from && to - from < Stretch / 4)
					break;
				std::array<uint32, Bins> bins{};
				for(size_t i = from; i < to; i++)
					bins[std::min(static_cast<size_t>(std::fmod(times[i], period) / period * Bins), Bins - 1)]++;
				size_t densest = 0;
				for(size_t i = 1; i < Bins; i++)
				{
					if(bins[i] + bins[(i + 1) % Bins] > bins[densest] + bins[(densest + 1) % Bins])
						densest = i;
				}
				for(const uint32 strike : strikes)
				{
					if(strike >= times[from] && strike < times[to - 1])
						bins[std::min(static_cast<size_t>(std::fmod(strike, period) / period * Bins), Bins - 1)]++;
				}
				size_t gap = 1;
				uint32 fewest = uint32_max;
				for(size_t back = 1; back <= Bins / 4; back++)
				{
					const uint32 around = bins[(densest + Bins - back) % Bins] + bins[(densest + Bins - back - 1) % Bins];
					if(around < fewest)
					{
						fewest = around;
						gap = back;
					}
				}
				const double found = (static_cast<double>(densest) - gap) / Bins * period;
				if(!from)
				{
					const double start = r ? predicted + std::remainder(found - predicted, period) : std::remainder(found, period);
					addPiece(r ? static_cast<uint32>(std::max(0.0, start)) : 0, start);
				} else
				{
					addPiece(times[from], timerPieces.back().start + std::remainder(found - timerPieces.back().start, period));
				}
			}
		}
		if(fits)
		{
			// Общий темп: чтобы строка каждого отрезка (темп / строк на долю)
			// уходила от тика лога меньше всего за длину отрезка.
			for(size_t r = 0; r < timerRuns.size(); r++)
			{
				const TimerPiece &first = timerPieces[timerRuns[r].piece];
				if(r + 1 < timerRuns.size())
					timerRuns[r].rows = timerPieces[timerRuns[r + 1].piece].rowBase - first.rowBase;
				else
					timerRuns[r].rows = static_cast<int32>((events.back().sample - first.start) / timerRuns[r].rowLength) + 2;
				timerRuns[r].rows = std::max(timerRuns[r].rows, 1);
			}
			const double lowest = 60.0 * VgmRate / 1000.0, highest = 60.0 * VgmRate / 32.0;
			const auto drift = [&](double beat, double &sum)
			{
				double worst = 0.0;
				sum = 0.0;
				for(const auto &run : timerRuns)
				{
					const double perBeat = std::max(1.0, std::round(beat / run.rowLength));
					const double away = run.rows * std::abs(beat / perBeat - run.rowLength);
					worst = std::max(worst, away);
					sum += away;
				}
				return worst;
			};
			double bestBeat = 0.0, bestWorst = std::numeric_limits<double>::max(), bestSum = 0.0;
			for(const auto &run : timerRuns)
			{
				for(double n = std::ceil(lowest / run.rowLength); n * run.rowLength <= highest; n++)
				{
					double sum = 0.0;
					const double worst = drift(n * run.rowLength, sum);
					if(worst < bestWorst - 1e-6 || (worst < bestWorst + 1e-6 && sum < bestSum))
					{
						bestBeat = n * run.rowLength;
						bestWorst = worst;
						bestSum = sum;
					}
				}
			}
			runTempo = TEMPO(60.0 * VgmRate / bestBeat).ToDouble();
			const double beat = 60.0 * VgmRate / runTempo;
			for(auto &run : timerRuns)
				run.rowsPerBeat = static_cast<ROWINDEX>(std::max(1.0, std::round(beat / run.rowLength)));
			// Начало отрезка — та строка, что в модуле звучит ближе всего к его
			// началу в логе. Новые тики идут не через целое число старых строк
			// (Thunder Force IV: на 0,36 строки позже), поэтому последняя строка
			// перед отрезком длиннее или короче на остаток — у неё свой паттерн
			// со своим числом строк на долю. Ничего не копится от отрезка к отрезку.
			double played = 0.0;
			for(size_t r = 1; r < timerRuns.size(); r++)
			{
				TimerRun &prev = timerRuns[r - 1];
				const double prevRow = beat / prev.rowsPerBeat;
				const int32 prevBase = timerPieces[prev.piece].rowBase;
				const double exact = (timerPieces[timerRuns[r].piece].start - timerPieces[0].start - played) / prevRow;
				const int32 rows = std::max(1, mpt::saturate_round<int32>(exact));
				played += rows * prevRow;
				const double rest = timerPieces[timerRuns[r].piece].start - timerPieces[0].start - played;
				const ROWINDEX lastBeat = static_cast<ROWINDEX>(std::clamp(std::round(beat / (prevRow + rest)), 1.0, static_cast<double>(MAX_ROWS_PER_BEAT)));
				if(lastBeat != prev.rowsPerBeat)
				{
					prev.lastRowsPerBeat = lastBeat;
					played += beat / lastBeat - prevRow;
				}
				const size_t end = (r + 1 < timerRuns.size()) ? timerRuns[r + 1].piece : timerPieces.size();
				for(size_t p = timerRuns[r].piece; p < end; p++)
					timerPieces[p].rowBase = prevBase + rows;
			}
			// Сдвиг строк к нотам — как без смены темпа: по среднему запаздыванию.
			double late = 0.0;
			for(const uint32 strike : strikes)
			{
				const auto next = std::upper_bound(timerPieces.begin(), timerPieces.end(), strike, [](uint32 time, const TimerPiece &piece) { return time < piece.from; });
				const size_t index = static_cast<size_t>(std::distance(timerPieces.begin(), next)) - 1;
				const auto run = std::prev(std::upper_bound(timerRuns.begin(), timerRuns.end(), index, [](size_t piece, const TimerRun &run) { return piece < run.piece; }));
				const TimerPiece &piece = timerPieces[index];
				late += (timerPieces[0].start + piece.start - timerPieces[run->piece].start + std::fmod(std::max(0.0, strike - piece.start), piece.period)) / run->rowLength;
			}
			timerShift = mpt::saturate_round<int32>(late / strikes.size());
			rowLength = timerRuns[0].rowLength;
			timerSplit = timerPieces[0].split;
		} else
		{
			timerPieces.clear();
			timerRuns.clear();
		}
	}
	std::vector<uint32> chordStarts;  // Не пусто — сетка найдена по ним
	bool chordTempo = false;          // Отрезки темпа найдены по аккордам, темп ставят команды
	double chordFrame = 0.0;          // Один темп на весь лог
	if(timerStart.empty() && timerPieces.empty() && tickRow.empty() && !header.oplChips.empty() && !header.opn2Clock && !header.opmClock)
	{
		// Драйвер, который пишет в чип без остановки (Touhou), размазывает
		// аккорд на полкадра. Ровно по сетке идут начала аккордов.
		constexpr uint32 ChordGap = 300;
		uint32 last = 0;
		for(const auto &event : events)
		{
			if(event.channel < OPLBase || event.channel >= OPLDrumBase || !ModCommand::IsNote(event.note) || event.legato)
				continue;
			if(chordStarts.empty() || event.sample > last + ChordGap)
				chordStarts.push_back(event.sample);
			last = event.sample;
		}
		std::complex<double> onFrame{};
		for(const uint32 chord : chordStarts)
			onFrame += std::polar(1.0, 2.0 * 3.14159265358979323846 * std::fmod(chord / frameLength, 1.0));
		std::vector<ChordTempo::Run> runs;
		if(std::abs(onFrame) < 0.85 * chordStarts.size())
			runs = ChordTempo::Finder(chordStarts, VgmRate).Find();
		double fitted = 0.0;
		for(const auto &run : runs)
			fitted += run.score;
		// Аккорд тянется от своего начала вперёд, ему нужен почти весь шаг сетки.
		constexpr double Early = 0.15;
		if(runs.size() == 1 && fitted >= 0.6 * chordStarts.size())
		{
			chordFrame = runs[0].period;
		} else if(runs.size() > 1 && fitted >= 0.6 * chordStarts.size())
		{
			for(const auto &run : runs)
			{
				const double line = run.phase - Early * run.period;
				if(timerPieces.empty())
				{
					timerPieces.push_back({0, std::remainder(line + Early * run.period, run.period) - Early * run.period, run.period, 1, 0});
					continue;
				}
				const TimerPiece &prev = timerPieces.back();
				const double start = line + std::floor((chordStarts[run.first] - line) / run.period) * run.period;
				const int32 rows = std::max(1, mpt::saturate_round<int32>((start - prev.start) / prev.period));
				timerPieces.push_back({std::max(prev.from + 1, static_cast<uint32>(std::max(0.0, start))), start, run.period, 1, prev.rowBase + rows});
			}
			chordTempo = true;
			chordStarts.clear();
			rowLength = timerPieces.front().period;
		}
	}
	const bool timerGrid = !timerStart.empty() || !timerPieces.empty();
	const bool tickGrid = !tickRow.empty() || timerGrid;
	if(!tickGrid)
	{
		// Кадр лога не обязан быть ровно 1/60 секунды: у TG-16 это 59,92 Гц, у
		// PC-98 и части игр Game Boy драйвер идёт по своему таймеру.
		std::vector<uint32> times;
		times.reserve(events.size());
		for(const auto &event : events)
			times.push_back(event.sample);
		// Громкость и конец сэмпла бывают посчитаны нами (огибающая Game Boy),
		// поэтому из чипов с волнами — только удары и высота.
		for(const auto &event : pcmEvents)
		{
			if(event.what == PcmWhat::On || event.what == PcmWhat::Pitch)
				times.push_back(event.sample);
		}
		const double usual = frameLength;
		if(chordFrame > 0.0)
			rowLength = frameLength = chordFrame;
		else
			chordStarts.clear();
		if(chordStarts.empty())
			rowLength = frameLength = FindFrameLength(std::move(times), usual);
	}

	Order().SetDefaultSpeed(1);
	// Строка равна кадру: при скорости 1 темп задаёт число тиков в секунду.
	// В классическом счёте тиков в секунду выходит темп * 0,4, поэтому кадр в
	// секунду переводится в темп умножением на 2,5. В «современном» режиме
	// счёт идёт от долей, и тот же кадр потребовал бы темпа 900.
	Order().SetDefaultTempo(TEMPO(static_cast<double>(VgmRate) / rowLength * 2.5));
	m_nTempoMode = TempoMode::Classic;
	m_nDefaultRowsPerBeat = 4;
	m_nDefaultRowsPerMeasure = 16;
	if(tickGrid && !chordTempo)
	{
		// Тик короче кадра в классическом счёте обрезался бы до целых отсчётов,
		// и песня уползала бы на полпроцента. «Современный» счёт копит остаток.
		m_nTempoMode = TempoMode::Modern;
		m_nDefaultRowsPerBeat = 32;
		m_nDefaultRowsPerMeasure = 128;
		Order().SetDefaultTempo(TEMPO(60.0 * VgmRate / (rowLength * m_nDefaultRowsPerBeat)));
		if(!timerRuns.empty())
		{
			m_nDefaultRowsPerBeat = timerRuns.front().rowsPerBeat;
			m_nDefaultRowsPerMeasure = m_nDefaultRowsPerBeat * 4;
			Order().SetDefaultTempo(TEMPO(runTempo));
		}
	}
	m_SongFlags.set(SONG_LINEARSLIDES);
	// Слайды и подстройка по правилам Furnace: портаменто работает и на первом
	// тике (строка здесь — один тик), а E5xx держится в канале через ноты.
	// Остановка у цели обязательна: иначе портаменто Furnace остаётся
	// включённым и после легато, и следующие настоящие ноты тоже становятся
	// легато — голос FM не нажимается заново, громкость проседает (Lava Reef 2).
	// Множитель 4 — до 8 полутонов за тик. Драйверу по таймеру мало: его барабаны
	// прыгают за тик на две октавы и больше.
	m_furnaceSlides = static_cast<uint16>((tickGrid ? 64 : 4) | FurnaceStopAtTarget);
	m_playBehaviour = GetDefaultPlaybackBehaviour(MOD_TYPE_MPT);
	m_playBehaviour.set(kFurnacePersistentFinetune);
	m_playBehaviour.set(kExactTickDuration);
	if(tickMedian)
		m_furnaceArpFlags |= FurnaceReleasedLegato;

	// Тембры FM становятся инструментами, каналы PSG — четырьмя своими.
	for(size_t i = 0; i < patches.size() && m_nSamples < MAX_SAMPLES - 1 && m_nInstruments < MAX_INSTRUMENTS - 1; i++)
	{
		const SAMPLEINDEX smp = ++m_nSamples;
		ModSample &smpl = Samples[smp];
		smpl.Initialize(MOD_TYPE_MPT);
		smpl.SetAdlib(true);
		smpl.isOPN2 = true;
		smpl.isOPM = patches[i].opm;
		// Громкость ноты здесь живёт в строке, а не в канале, поэтому
		// SMP_NODEFAULTVOLUME не нужен: пустая строка должна звучать полно.
		smpl.opn2 = patches[i].patch;
		smpl.fmLfo = patches[i].lfo;
		const int extOp = patches[i].opm ? 0 : (patches[i].lfo[FMLfoFlags] & FMLfoExt3Mask) >> FMLfoExt3Shift;
		m_szNames[smp] = (patches[i].opm ? "OPM " : "FM ") + std::to_string(i + 1) + (extOp ? " (OP" + std::to_string(extOp) + ")" : "");
		const INSTRUMENTINDEX ins = ++m_nInstruments;
		if(auto *instrument = AllocateInstrument(ins, smp); instrument != nullptr)
		{
			instrument->name = m_szNames[smp];
			instrument->midiPWD = 1;  // E5xx: шаг 1/128 полутона
			// После отпускания гасит чип, а не инструмент: общее затухание (по
			// умолчанию 128 тиков) укорачивало хвосты. У YM2151 не сверено.
			if(!patches[i].opm)
				instrument->nFadeOut = 0;
		}
	}
	// Тембры YM2413 — инструменты OPL.
	{
		const INSTRUMENTINDEX firstOPLL = m_nInstruments;
		for(size_t i = 0; i < opllPatches.size() && m_nSamples < MAX_SAMPLES - 1 && m_nInstruments < MAX_INSTRUMENTS - 1; i++)
		{
			const SAMPLEINDEX smp = ++m_nSamples;
			ModSample &smpl = Samples[smp];
			smpl.Initialize(MOD_TYPE_MPT);
			smpl.SetAdlib(true, opllPatches[i].patch);
			m_szNames[smp] = std::string("OPLL ") + YM2413ToneNames[opllPatches[i].tone] + " " + std::to_string(i + 1);
			const INSTRUMENTINDEX ins = ++m_nInstruments;
			if(auto *instrument = AllocateInstrument(ins, smp); instrument != nullptr)
			{
				instrument->name = m_szNames[smp];
				instrument->midiPWD = 1;
				instrument->nFadeOut = 0;
			}
		}
		for(auto &event : events)
		{
			if(event.patch < OPLLPatchTag || event.patch >= OPLPatchTag)
				continue;
			const size_t index = firstOPLL + static_cast<size_t>(event.patch - OPLLPatchTag);
			event.patch = (index < m_nInstruments) ? static_cast<int>(index) : -1;
		}
	}
	// Тембры OPL3, OPL2 и OPL.
	if(!oplLog.patches.empty())
	{
		const INSTRUMENTINDEX firstOPL = m_nInstruments;
		for(size_t i = 0; i < oplLog.patches.size() && m_nSamples < MAX_SAMPLES - 1 && m_nInstruments < MAX_INSTRUMENTS - 1; i++)
		{
			const auto &patch = oplLog.patches[i];
			const SAMPLEINDEX smp = ++m_nSamples;
			ModSample &smpl = Samples[smp];
			smpl.Initialize(MOD_TYPE_MPT);
			smpl.SetAdlib(true, patch.first);
			if(patch.fourOp)
				smpl.oplPair = std::make_shared<const OPLPatch>(patch.second);
			m_szNames[smp] = std::string(header.oplChips[patch.chip].Name()) + (patch.fourOp ? " 4-op " : " ") + std::to_string(i + 1);
			const INSTRUMENTINDEX ins = ++m_nInstruments;
			if(auto *instrument = AllocateInstrument(ins, smp); instrument != nullptr)
			{
				instrument->name = m_szNames[smp];
				instrument->midiPWD = 1;
				instrument->nFadeOut = 0;
			}
		}
		for(auto &event : events)
		{
			if(event.patch < OPLPatchTag)
				continue;
			const size_t index = firstOPL + static_cast<size_t>(event.patch - OPLPatchTag);
			event.patch = (index < m_nInstruments) ? static_cast<int>(index) : -1;
		}
		// Пары каналов под четыре оператора и голоса в два не должны вытеснять друг друга.
		if(header.oplChips.size() > 1 || std::any_of(oplLog.patches.begin(), oplLog.patches.end(), [](const auto &p) { return p.fourOp; }))
			m_fmChipCount[3] = 2;
	}
	// Удары ЦАПа, записанные побайтно: одинаковые удары становятся одним
	// сэмплом, а каждый удар — нотой на шестом канале. Одинаковость — по
	// последовательности записанных значений: звук снят по времени лога, и два
	// одинаковых удара из-за дрожания записей дают чуть разные байты.
	// Звук сэмпла — у самого длинного удара; удар короче обрывается там же,
	// где в логе. Тот же удар, сыгранный быстрее или медленнее (томы), — тот же
	// сэмпл другой нотой.
	const INSTRUMENTINDEX firstDAC = m_nInstruments;
	const SAMPLEINDEX firstDacSample = m_nSamples;
	const size_t MaxDacSamples = MAX_SAMPLES - 1 - m_nSamples;
	struct DacSample { uint32 hit = 0; double writeRate = 0.0; };
	std::vector<DacSample> dacSamples;
	std::vector<int> hitSample(hits.size(), -1);
	std::vector<int> hitNote(hits.size(), NOTE_MIDDLEC);
	const auto writeRate = [&](const Hit &h) { return (h.last > h.first) ? static_cast<double>(h.writeCount) * VgmRate / (h.last - h.first) : 0.0; };
	// Тот же ли это звук и на сколько полутонов он выше. Драйвер играет один
	// барабан на разной высоте, шагая по сэмплу, а не меняя скорость записей,
	// поэтому высоту ищем подбором: сжимаем звук на целое число полутонов и
	// сравниваем средние по блокам в 8 отсчётов (записи дрожат на отсчёт-два).
	// Возвращает сдвиг в полутонах или NoMatch.
	constexpr int NoMatch = 999;
	const auto soundShift = [&](const Hit &h, const Hit &k) -> int
	{
		const auto error = [&](double ratio) -> double  // время h -> время k
		{
			const uint32 length = static_cast<uint32>(std::min<double>(h.bytes, k.bytes / ratio));
			if(length < 16)
				return 0.0;
			double diff = 0.0, energy = 0.0;
			for(uint32 block = 0; block + 8 <= length; block += 8)
			{
				int x = 0, y = 0;
				for(uint32 t = block; t < block + 8; t++)
				{
					x += raw[h.start + t] - 128;
					y += raw[k.start + std::min<uint32>(static_cast<uint32>(t * ratio), k.bytes - 1)] - 128;
				}
				diff += std::abs(x - y);
				energy += std::abs(x) + std::abs(y);
			}
			return (energy > 0.0) ? diff / energy : 0.0;
		};
		constexpr double Limit = 0.3;
		if(error(1.0) < Limit)
			return 0;
		// Шаг в десятую полутона: драйвер ещё и плавает по скорости на
		// несколько процентов, и за полсекунды удара волна уезжает.
		int best = NoMatch;
		double bestError = Limit;
		for(int tenths = -120; tenths <= 120; tenths++)
		{
			if(tenths == 0)
				continue;
			const double e = error(std::exp2(tenths / 120.0));
			if(e < bestError)
			{
				bestError = e;
				best = static_cast<int>(std::lround(tenths / 10.0));
			}
		}
		return best;
	};
	// Нарезка по журналу: удары точные, и один барабан — это одна
	// последовательность записей. Последние записи удара бывают уже от
	// следующего (драйвер пишет их до включения ЦАПа), их не сверяем. Высота —
	// по частоте записей; некратная полутону — отдельный сэмпл. Начинаем с
	// длинных ударов: короткие — их оборванные начала.
	const auto exactShift = [&](const Hit &h, const Hit &k) -> int
	{
		const uint32 shorter = std::min(h.writeCount, k.writeCount);
		const uint32 compare = shorter - ((shorter > 24) ? 4u : 0u);
		if(std::memcmp(dacWrites.data() + h.writeStart, dacWrites.data() + k.writeStart, compare))
			return NoMatch;
		if(h.rate <= 0.0 || k.rate <= 0.0)
			return 0;
		const double semitones = 12.0 * std::log2(h.rate / k.rate);
		if(std::abs(semitones) < 0.7)
			return 0;
		const int shift = mpt::saturate_round<int>(semitones);
		return (std::abs(semitones - shift) <= 0.25) ? shift : NoMatch;
	};
	std::vector<size_t> hitOrder(hits.size());
	for(size_t i = 0; i < hitOrder.size(); i++)
		hitOrder[i] = i;
	if(dacExact)
		std::stable_sort(hitOrder.begin(), hitOrder.end(), [&](size_t l, size_t r) { return hits[l].writeCount > hits[r].writeCount; });
	for(const size_t i : hitOrder)
	{
		const Hit &h = hits[i];
		int match = -1;
		if(dacExact)
		{
			for(size_t s = 0; s < dacSamples.size() && match < 0; s++)
			{
				if(const int shift = exactShift(h, hits[dacSamples[s].hit]); shift != NoMatch)
				{
					match = static_cast<int>(s);
					hitNote[i] = std::clamp(NOTE_MIDDLEC + shift, int(NOTE_MIN), int(NOTE_MAX));
				}
			}
			if(match < 0)
			{
				if(dacSamples.size() >= MaxDacSamples)
					return false;
				match = static_cast<int>(dacSamples.size());
				dacSamples.push_back({static_cast<uint32>(i), writeRate(h)});
			}
			hitSample[i] = match;
			continue;
		}
		for(size_t s = 0; s < dacSamples.size() && match < 0; s++)
		{
			DacSample &known = dacSamples[s];
			const Hit &k = hits[known.hit];
			// Тот же удар начинается с тех же записей (первые 16, короткий
			// кусок — целиком). Но одинаковое начало ещё не тот же звук: у
			// Furnace прямой ЦАП — смесь всех PCM-каналов, и дальше куски разные;
			// а склейка «удар + следующий» тоже начинается как удар. Поэтому
			// нужно совпадение записей на всей общей длине, а при совпавшем
			// лишь начале — сверка самого звука.
			const uint32 common = std::min<uint32>(16, std::min(h.writeCount, k.writeCount));
			if(common < 4 || std::memcmp(dacWrites.data() + h.writeStart, dacWrites.data() + k.writeStart, common))
				continue;
			const uint32 shorter = std::min(h.writeCount, k.writeCount), longer = std::max(h.writeCount, k.writeCount);
			const bool similar = shorter * 10 >= longer * 9;
			const bool whole = shorter >= 16 && !std::memcmp(dacWrites.data() + h.writeStart, dacWrites.data() + k.writeStart, shorter);
			int shift = NoMatch;
			// Записи совпали на всей общей длине — тот же удар (короткий —
			// оборванное начало длинного); высота — по скорости записей.
			if(whole)
			{
				const double rh = writeRate(h), rk = writeRate(k);
				shift = (rh > 0.0 && rk > 0.0) ? mpt::saturate_round<int>(12.0 * std::log2(rh / rk)) : 0;
				if(std::abs(shift) > 1)
					shift = soundShift(h, k);
			} else if(similar)
			{
				// Совпало лишь начало: решает сам звук, и только у кусков
				// похожей длины — иначе это склейка с чужим продолжением.
				shift = soundShift(h, k);
			}
			if(shift == NoMatch)
				continue;
			match = static_cast<int>(s);
			hitNote[i] = std::clamp(NOTE_MIDDLEC + shift, int(NOTE_MIN), int(NOTE_MAX));
			// Звук берём у более длинного удара той же высоты.
			if(shift == 0 && h.bytes > k.bytes)
				known.hit = static_cast<uint32>(i);
		}
		if(match < 0)
		{
			if(dacSamples.size() >= MaxDacSamples)
				return false;
			match = static_cast<int>(dacSamples.size());
			dacSamples.push_back({static_cast<uint32>(i), writeRate(h)});
		}
		if(match >= 0)
			hitSample[i] = match;
	}
	if(dacExact)
	{
		// Номера сэмплов — по первому появлению в песне.
		std::vector<int> renumber(dacSamples.size(), -1);
		std::vector<DacSample> ordered;
		for(auto &s : hitSample)
		{
			if(s < 0)
				continue;
			if(renumber[s] < 0)
			{
				renumber[s] = static_cast<int>(ordered.size());
				ordered.push_back(dacSamples[s]);
			}
			s = renumber[s];
		}
		dacSamples = std::move(ordered);
	}
	const auto addDacSample = [&](const uint8 *source, uint32 length, uint32 rate, bool loop, std::string name, bool createInstrument = true) -> bool
	{
		if(m_nSamples >= MAX_SAMPLES - 1 || (createInstrument && m_nInstruments >= MAX_INSTRUMENTS - 1))
			return false;
		const SAMPLEINDEX smp = ++m_nSamples;
		ModSample &smpl = Samples[smp];
		smpl.Initialize(MOD_TYPE_MPT);
		smpl.nLength = length;
		smpl.nC5Speed = std::clamp<uint32>(rate, 1000, 96000);
		// Панорама ЦАПа только отключает сторону, другая громче не становится.
		// На центре chipPanning вдвое громче обычной панорамы — отсюда половина.
		smpl.chipPanning = true;
		smpl.nGlobalVol = 32;
		if(loop)
		{
			smpl.nLoopStart = 0;
			smpl.nLoopEnd = length;
			smpl.uFlags.set(CHN_LOOP);
		}
		if(smpl.AllocateSample())
		{
			int8 *target = smpl.sample8();
			for(uint32 i = 0; i < length; i++)
				target[i] = static_cast<int8>(static_cast<int>(source[i]) - 128);
			smpl.PrecomputeLoops(*this, false);
		}
		m_szNames[smp] = std::move(name);
		if(!createInstrument)
			return true;
		const INSTRUMENTINDEX ins = ++m_nInstruments;
		if(auto *instrument = AllocateInstrument(ins, smp); instrument != nullptr)
		{
			instrument->name = m_szNames[smp];
			instrument->midiPWD = 1;  // E5xx: шаг 1/128 полутона
			if(pwmSong)
				instrument->nGlobalVol = 37;  // ЦАП YM2612 вровень с FM: 61 / 2 против усиления 53
		}
		return true;
	};
	// Dense mixed-DAC logs can exceed the instrument limit. Sample maps retain
	// all chunks and pitches without requiring one instrument per sample.
	const bool bankDac = dacSamples.size() > static_cast<size_t>(MAX_INSTRUMENTS - 1 - m_nInstruments);
	size_t dacMade = 0;
	for(const auto &known : dacSamples)
	{
		// Звук снят по времени лога, на его частоте; отличие скорости удара от
		// эталонного учтено нотой.
		const Hit &h = hits[known.hit];
		if(!addDacSample(raw.data() + h.start, h.bytes, VgmRate, false, "DAC " + std::to_string(dacMade + 1), !bankDac))
			return false;
		dacMade++;
	}
	std::map<std::pair<int, int>, std::pair<INSTRUMENTINDEX, ModCommand::NOTE>> dacMap;
	INSTRUMENTINDEX bankInstrument = 0;
	constexpr size_t DacBankKeys = 120; // IT/MPTM serialize 120 sample-map keys.
	size_t bankKeys = DacBankKeys;
	for(size_t i = 0; i < hits.size(); i++)
	{
		if(hitSample[i] < 0 || static_cast<size_t>(hitSample[i]) >= dacMade)
			continue;
		int instrument = static_cast<int>(firstDAC) + hitSample[i];
		auto note = static_cast<ModCommand::NOTE>(hitNote[i]);
		if(bankDac)
		{
			const auto key = std::make_pair(hitSample[i], hitNote[i]);
			auto entry = dacMap.find(key);
			if(entry == dacMap.end())
			{
				if(bankKeys >= DacBankKeys)
				{
					if(m_nInstruments >= MAX_INSTRUMENTS - 1)
						return false;
					bankInstrument = ++m_nInstruments;
					auto *bank = AllocateInstrument(bankInstrument, 0);
					if(bank == nullptr)
						return false;
					bank->name = "DAC sample bank";
					bank->midiPWD = 1;
					if(pwmSong)
						bank->nGlobalVol = 37;
					bankKeys = 0;
				}
				auto &bank = *Instruments[bankInstrument];
				bank.Keyboard[bankKeys] = static_cast<SAMPLEINDEX>(firstDacSample + hitSample[i] + 1);
				bank.NoteMap[bankKeys] = note;
				const auto mappedNote = static_cast<ModCommand::NOTE>(NOTE_MIN + bankKeys++);
				entry = dacMap.emplace(key, std::make_pair(bankInstrument, mappedNote)).first;
			}
			instrument = entry->second.first - 1; // Events use zero-based instrument indices.
			note = entry->second.second;
		}
		events.push_back({hits[i].first, 5, note, 64, instrument});
		// Удар короче звука своего сэмпла — обрываем там же, где в логе.
		const Hit &sound = hits[dacSamples[hitSample[i]].hit];
		if(hits[i].bytes + 64 < sound.bytes)
			events.push_back({hits[i].last, 5, NOTE_NOTECUT, 255, -1});
	}

	// Потоковый ЦАП: сэмпл на каждый использованный блок. Его частота — та,
	// с которой блок запускали чаще всего; другие частоты становятся другой
	// нотой того же сэмпла.
	{
		std::vector<int> blockInstrument(dataBlocks.size(), -1);
		std::vector<uint32> blockRate(dataBlocks.size(), 0);
		for(size_t b = 0; b < dataBlocks.size(); b++)
		{
			std::map<uint32, int> rates;
			bool loop = false;
			for(const auto &start : blockStarts)
			{
				if(!start.stop && start.block == b && start.frequency)
				{
					rates[start.frequency]++;
					loop = loop || start.loop;
				}
			}
			if(rates.empty() || !dataBlocks[b].size)
				continue;
			const uint32 rate = std::max_element(rates.begin(), rates.end(),
				[](const auto &x, const auto &y) { return x.second < y.second; })->first;
			if(!addDacSample(pcm.data() + dataBlocks[b].start, dataBlocks[b].size, rate, loop, "DAC block " + std::to_string(b)))
				break;
			blockInstrument[b] = static_cast<int>(m_nInstruments) - 1;
			blockRate[b] = rate;
		}
		for(const auto &start : blockStarts)
		{
			if(start.stop)
			{
				events.push_back({start.sample, 5, NOTE_NOTECUT, 255, -1});
				continue;
			}
			if(blockInstrument[start.block] < 0 || !start.frequency)
				continue;
			const int shift = mpt::saturate_round<int>(12.0 * std::log2(static_cast<double>(start.frequency) / blockRate[start.block]));
			const int note = std::clamp(NOTE_MIDDLEC + shift, int(NOTE_MIN), int(NOTE_MAX));
			events.push_back({start.sample, 5, static_cast<ModCommand::NOTE>(note), 64, blockInstrument[start.block]});
		}
	}
	// YMZ280B: сэмпл на каждый разный кусок памяти, нота по частоте нажатия
	// относительно обычной для этого сэмпла, подстройка и легато — как у FM.
	if(!ymzEvents.empty() && !ymzRom.empty())
	{
		std::vector<YMZSound> sounds;
		std::vector<std::map<int64, int>> rates;
		for(const auto &e : ymzEvents)
		{
			if(e.what != YMZWhat::KeyOn)
				continue;
			auto found = std::find(sounds.begin(), sounds.end(), e.sound);
			if(found == sounds.end())
			{
				sounds.push_back(e.sound);
				rates.emplace_back();
				found = sounds.end() - 1;
			}
			rates[std::distance(sounds.begin(), found)][std::llround(e.rate)]++;
		}
		std::vector<int> soundInstrument(sounds.size(), -1);
		std::vector<double> soundRate(sounds.size(), 0.0);
		for(size_t i = 0; i < sounds.size(); i++)
		{
			if(m_nSamples >= MAX_SAMPLES - 1 || m_nInstruments >= MAX_INSTRUMENTS - 1)
				break;
			const YMZSound &sound = sounds[i];
			// Длина в кадрах по режиму: ADPCM — полбайта, 8 бит — байт, 16 бит — два.
			const auto frames = [&](uint32 from, uint32 to) -> uint32
			{
				if(to <= from)
					return 0;
				return (sound.mode == 1) ? (to - from) * 2 : (sound.mode == 2) ? (to - from) : (to - from) / 2;
			};
			const uint32 length = std::min<uint32>(frames(sound.start, sound.end), MAX_SAMPLE_LENGTH);
			if(!length || sound.start >= ymzRom.size())
				continue;
			const SAMPLEINDEX smp = ++m_nSamples;
			ModSample &smpl = Samples[smp];
			smpl.Initialize(MOD_TYPE_MPT);
			smpl.nLength = length;
			smpl.uFlags.set(CHN_16BIT);
			smpl.chipPanning = true;  // Панорама YMZ280B: центр — полная громкость в оба уха
			const auto best = std::max_element(rates[i].begin(), rates[i].end(), [](const auto &a, const auto &b) { return a.second < b.second; });
			soundRate[i] = static_cast<double>(best->first);
			smpl.nC5Speed = std::clamp<uint32>(static_cast<uint32>(best->first), 1000, 192000);
			if(sound.loop && sound.loopEnd > sound.loopStart && sound.loopStart >= sound.start)
			{
				smpl.nLoopStart = std::min(frames(sound.start, sound.loopStart), length);
				smpl.nLoopEnd = std::min(frames(sound.start, sound.loopEnd), length);
				if(smpl.nLoopEnd > smpl.nLoopStart)
					smpl.uFlags.set(CHN_LOOP);
			}
			if(smpl.AllocateSample())
			{
				int16 *target = smpl.sample16();
				const auto romByte = [&](uint32 address) -> uint8 { return address < ymzRom.size() ? ymzRom[address] : uint8(0); };
				if(sound.mode == 1)
				{
					// ADPCM YMZ280B (как в эмуляторе MAME): старший полубайт первый.
					static constexpr int Diff[16] = {1, 3, 5, 7, 9, 11, 13, 15, -1, -3, -5, -7, -9, -11, -13, -15};
					static constexpr int Scale[8] = {0x0E6, 0x0E6, 0x0E6, 0x0E6, 0x133, 0x199, 0x200, 0x266};
					int signal = 0, step = 0x7F;
					for(uint32 n = 0; n < length; n++)
					{
						const uint8 byte = romByte(sound.start + n / 2);
						const int nibble = (n & 1) ? (byte & 15) : (byte >> 4);
						signal = std::clamp(signal + step * Diff[nibble] / 8, -32768, 32767);
						step = std::clamp((step * Scale[nibble & 7]) >> 8, 0x7F, 0x6000);
						target[n] = static_cast<int16>(signal);
					}
				} else if(sound.mode == 2)
				{
					for(uint32 n = 0; n < length; n++)
						target[n] = static_cast<int16>(static_cast<int8>(romByte(sound.start + n)) * 256);
				} else
				{
					// 16 бит, старший байт первым (так их раскладывает Furnace).
					for(uint32 n = 0; n < length; n++)
						target[n] = static_cast<int16>((romByte(sound.start + n * 2) << 8) | romByte(sound.start + n * 2 + 1));
				}
				smpl.PrecomputeLoops(*this, false);
			}
			m_szNames[smp] = "YMZ " + std::to_string(i + 1);
			const INSTRUMENTINDEX ins = ++m_nInstruments;
			if(auto *instrument = AllocateInstrument(ins, smp); instrument != nullptr)
			{
				instrument->name = m_szNames[smp];
				instrument->midiPWD = 1;
			}
			soundInstrument[i] = static_cast<int>(m_nInstruments) - 1;
		}
		std::array<ModCommand::NOTE, YMZChannels> sounding{}, pitchNote{};
		std::array<int, YMZChannels> fineNow;
		fineNow.fill(0x80);
		std::array<double, YMZChannels> baseRate{};
		const auto levelToVolume = [](uint8 level) { return static_cast<uint8>((level * 64 + 127) / 255); };
		for(const auto &e : ymzEvents)
		{
			const uint8 voice = static_cast<uint8>(YMZBase + e.channel);
			const uint8 ch = e.channel;
			switch(e.what)
			{
			case YMZWhat::KeyOn:
			{
				const auto found = std::find(sounds.begin(), sounds.end(), e.sound);
				const size_t index = std::distance(sounds.begin(), found);
				if(found == sounds.end() || soundInstrument[index] < 0 || !(e.rate > 0.0))
					break;
				baseRate[ch] = soundRate[index];
				const double exact = static_cast<int>(NOTE_MIDDLEC) + 12.0 * std::log2(e.rate / baseRate[ch]);
				const auto note = static_cast<ModCommand::NOTE>(std::clamp(static_cast<int>(std::lround(exact)), int(NOTE_MIN), int(NOTE_MAX)));
				const int fine = FineFromOffset(exact - note);
				events.push_back({e.sample, voice, note, levelToVolume(e.value), soundInstrument[index], -1, false, fine != fineNow[ch] ? fine : -1});
				fineNow[ch] = fine;
				sounding[ch] = note;
				pitchNote[ch] = note;
				break;
			}
			case YMZWhat::Pitch:
			{
				if(sounding[ch] == NOTE_NONE || !(baseRate[ch] > 0.0) || !(e.rate > 0.0))
					break;
				const double exact = static_cast<int>(NOTE_MIDDLEC) + 12.0 * std::log2(e.rate / baseRate[ch]);
				VgmEvent event{e.sample, voice, NOTE_NONE, 255, -1};
				if(std::abs(exact - pitchNote[ch]) > 127.0 / 128.0)
				{
					event.note = static_cast<ModCommand::NOTE>(std::clamp(static_cast<int>(std::lround(exact)), int(NOTE_MIN), int(NOTE_MAX)));
					event.legato = true;
					pitchNote[ch] = event.note;
				}
				const int fine = FineFromOffset(exact - pitchNote[ch]);
				if(fine != fineNow[ch])
				{
					event.fine = fine;
					fineNow[ch] = fine;
				}
				if(event.legato || event.fine >= 0)
					events.push_back(event);
				break;
			}
			case YMZWhat::KeyOff:
				if(sounding[ch] != NOTE_NONE)
					events.push_back({e.sample, voice, NOTE_NOTECUT, 255, -1});
				sounding[ch] = NOTE_NONE;
				break;
			case YMZWhat::Level:
				if(sounding[ch] != NOTE_NONE)
					events.push_back({e.sample, voice, NOTE_NONE, levelToVolume(e.value), -1});
				break;
			case YMZWhat::Pan:
			{
				// 8 — центр, 1 — крайний левый, 15 — крайний правый.
				const int pan = (e.value == 8) ? 128 : (e.value < 8) ? std::max(0, (e.value - 1) * 128 / 7) : std::min(255, 128 + (e.value - 8) * 127 / 7);
				events.push_back({e.sample, voice, NOTE_NONE, 255, -1, pan});
				break;
			}
			}
		}
	}
	// Прочие PCM-чипы: сэмпл на каждый разный звук, нота по частоте нажатия.
	if(!pcmEvents.empty())
	{
		std::vector<int> soundInstrument(pcmSounds.size(), -1);
		// Место под тембры FM, голоса PSG и режимы шума оставляем.
		const size_t reserve = patches.size() + PSGChannels + 3;
		for(size_t i = 0; i < pcmSounds.size(); i++)
		{
			if(m_nSamples + reserve >= MAX_SAMPLES - 1 || m_nInstruments + reserve >= MAX_INSTRUMENTS - 1)
				break;
			const PcmSound &sound = pcmSounds[i];
			const SAMPLEINDEX smp = ++m_nSamples;
			ModSample &smpl = Samples[smp];
			smpl.Initialize(MOD_TYPE_MPT);
			smpl.nLength = std::min<SmpLength>(static_cast<SmpLength>(sound.data.size()), MAX_SAMPLE_LENGTH);
			smpl.uFlags.set(CHN_16BIT);
			smpl.nC5Speed = std::clamp<uint32>(mpt::saturate_round<uint32>(sound.rate), 1000, 192000);
			if(sound.loopStart < smpl.nLength)
			{
				smpl.nLoopStart = sound.loopStart;
				smpl.nLoopEnd = smpl.nLength;
				smpl.uFlags.set(CHN_LOOP);
			}
			if(smpl.AllocateSample() && smpl.sample16() != nullptr)
			{
				std::copy(sound.data.begin(), sound.data.begin() + smpl.nLength, smpl.sample16());
				smpl.PrecomputeLoops(*this, false);
			}
			m_szNames[smp] = sound.name + " " + std::to_string(i + 1);
			const INSTRUMENTINDEX ins = ++m_nInstruments;
			if(auto *instrument = AllocateInstrument(ins, smp); instrument != nullptr)
			{
				instrument->name = m_szNames[smp];
				instrument->midiPWD = 1;
			}
			soundInstrument[i] = static_cast<int>(m_nInstruments) - 1;
		}
		std::array<ModCommand::NOTE, VgmChannels> sounding{}, pitchNote{};
		std::array<int, VgmChannels> fineNow;
		fineNow.fill(0x80);
		std::array<double, VgmChannels> baseRate{};
		// Где голос в звуке: смена высоты после конца звука без петли уже ничего
		// не играет, а легато на доигравшем канале запустило бы звук заново.
		std::array<double, VgmChannels> playPos{}, playRate{};
		std::array<uint32, VgmChannels> playSince{};
		std::array<int, VgmChannels> playSound;
		playSound.fill(-1);
		const auto finished = [&](uint8 voice, uint32 when)
		{
			if(playSound[voice] < 0 || pcmSounds[playSound[voice]].loopStart != uint32_max)
				return false;
			playPos[voice] += (when - playSince[voice]) * playRate[voice] / VgmRate;
			playSince[voice] = when;
			return playPos[voice] >= pcmSounds[playSound[voice]].data.size();
		};
		for(const auto &e : pcmEvents)
		{
			const uint8 voice = e.voice;
			switch(e.what)
			{
			case PcmWhat::On:
			{
				if(e.sound < 0 || soundInstrument[e.sound] < 0 || !(e.rate > 0.0))
					break;
				playSound[voice] = e.sound;
				playPos[voice] = 0.0;
				playRate[voice] = e.rate;
				playSince[voice] = e.sample;
				baseRate[voice] = pcmSounds[e.sound].rate;
				const double exact = static_cast<int>(NOTE_MIDDLEC) + 12.0 * std::log2(e.rate / baseRate[voice]);
				const auto note = static_cast<ModCommand::NOTE>(std::clamp(static_cast<int>(std::lround(exact)), int(NOTE_MIN), int(NOTE_MAX)));
				const int fine = FineFromOffset(exact - note);
				events.push_back({e.sample, voice, note, static_cast<uint8>(std::clamp(e.value, 0, 64)), soundInstrument[e.sound], -1, false, fine != fineNow[voice] ? fine : -1});
				fineNow[voice] = fine;
				sounding[voice] = note;
				pitchNote[voice] = note;
				break;
			}
			case PcmWhat::Pitch:
			{
				if(sounding[voice] == NOTE_NONE || !(baseRate[voice] > 0.0) || !(e.rate > 0.0))
					break;
				if(finished(voice, e.sample))
				{
					sounding[voice] = NOTE_NONE;
					break;
				}
				playRate[voice] = e.rate;
				const double exact = static_cast<int>(NOTE_MIDDLEC) + 12.0 * std::log2(e.rate / baseRate[voice]);
				VgmEvent event{e.sample, voice, NOTE_NONE, 255, -1};
				if(std::abs(exact - pitchNote[voice]) > 127.0 / 128.0)
				{
					event.note = static_cast<ModCommand::NOTE>(std::clamp(static_cast<int>(std::lround(exact)), int(NOTE_MIN), int(NOTE_MAX)));
					event.legato = true;
					pitchNote[voice] = event.note;
				}
				const int fine = FineFromOffset(exact - pitchNote[voice]);
				if(fine != fineNow[voice])
				{
					event.fine = fine;
					fineNow[voice] = fine;
				}
				if(event.legato || event.fine >= 0)
					events.push_back(event);
				break;
			}
			case PcmWhat::Off:
				if(sounding[voice] != NOTE_NONE)
					events.push_back({e.sample, voice, NOTE_NOTECUT, 255, -1});
				sounding[voice] = NOTE_NONE;
				break;
			case PcmWhat::Volume:
				if(sounding[voice] != NOTE_NONE)
					events.push_back({e.sample, voice, NOTE_NONE, static_cast<uint8>(std::clamp(e.value, 0, 64)), -1});
				break;
			case PcmWhat::Pan:
				events.push_back({e.sample, voice, NOTE_NONE, 255, -1, std::clamp(e.value, 0, 255)});
				break;
			}
		}
	}
	// Инструменты SSG: по одному на голос, режим и форму огибающей.
	if(!ssgKeys.empty())
	{
		// Рядом с YM2413 голоса AY выходили на 1,3 дБ громче, чем у libvgm.
		const uint16 ayVolume = header.opllClock ? static_cast<uint16>(header.ssgVolume * 220 / 256) : header.ssgVolume;
		std::vector<int> ssgInstrument(ssgKeys.size(), -1);
		std::vector<size_t> order(ssgKeys.size());
		for(size_t i = 0; i < order.size(); i++)
			order[i] = i;
		std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return ssgKeys[a] < ssgKeys[b]; });
		for(const size_t i : order)
		{
			if(m_nSamples >= MAX_SAMPLES - 1 || m_nInstruments >= MAX_INSTRUMENTS - 1)
				break;
			const uint8 voiceLane = ssgKeys[i] & 7, lane = voiceLane % 3, mode = (ssgKeys[i] >> 3) & 7, shape = static_cast<uint8>(ssgKeys[i] >> 6);
			const SAMPLEINDEX smp = ++m_nSamples;
			ModSample &smpl = Samples[smp];
			smpl.Initialize(MOD_TYPE_MPT);
			smpl.SetAdlib(true);
			smpl.uFlags.set(SMP_NODEFAULTVOLUME);
			auto patch = std::make_shared<PSGPatch>();
			patch->ay = true;
			// YM2608 — огибающая YM (32 ступени); отдельный чип — по типу из заголовка.
			patch->ayYM = header.opna || header.ayType >= 0x10;
			patch->ayClock = header.opna ? header.opn2Clock / 4 : header.ayClock;
			patch->lane = lane;
			patch->chip = static_cast<uint8>(voiceLane / 3);
			patch->ayDefaultMode = mode;
			patch->ayEnvShape = (mode & 4) && shape < 16 ? shape : uint8(0xFF);
			patch->mixGain = pt3 ? static_cast<uint16>(header.ssgVolume * PT3Gain * zx->gain * (lane == 1 ? PT3GainB : 1.0) + 0.5) : ayVolume;
			smpl.psg = std::move(patch);
			std::string name = std::string(voiceLane >= 3 ? (header.opna ? "SSG2 " : "AY2 ") : (header.opna ? "SSG " : "AY ")) + static_cast<char>('A' + lane);
			if(mode & 1)
				name += " tone";
			if(mode & 2)
				name += (mode & 1) ? "+noise" : " noise";
			if(mode & 4)
				name += " env" + ((shape < 16) ? " " + std::to_string(shape) : std::string());
			m_szNames[smp] = name;
			const INSTRUMENTINDEX ins = ++m_nInstruments;
			if(auto *instrument = AllocateInstrument(ins, smp); instrument != nullptr)
			{
				instrument->name = name;
				instrument->midiPWD = 1;
			}
			ssgInstrument[i] = static_cast<int>(ins) - 1;
		}
		for(auto &event : events)
		{
			if(event.ssgPatch >= 0)
				event.patch = ssgInstrument[event.ssgPatch];
		}
	}
	std::stable_sort(events.begin(), events.end(),
		[](const VgmEvent &a, const VgmEvent &b) { return a.sample < b.sample; });

	// В смешанных логах YM2413 + PSG периодический шум PSG на 6 дБ громче
	// своих тонов и белого шума (по балансу libvgm).
	const bool mixedWithOPLL = header.psgClock && std::any_of(moduleChannel.begin() + OPLLBase, moduleChannel.begin() + ADPCMBBase, [](int channel) { return channel >= 0; });
	const uint16 periodicNoiseGain = mixedWithOPLL ? ChipVolumeUnity * 2 : ChipVolumeUnity;
	const INSTRUMENTINDEX firstPSG = m_nInstruments;
	for(uint8 lane = 0; lane < PSGChannels && m_nSamples < MAX_SAMPLES - 1 && m_nInstruments < MAX_INSTRUMENTS - 1; lane++)
	{
		const SAMPLEINDEX smp = ++m_nSamples;
		ModSample &smpl = Samples[smp];
		smpl.Initialize(MOD_TYPE_MPT);
		smpl.SetAdlib(true);
		smpl.uFlags.set(SMP_NODEFAULTVOLUME);
		auto patch = std::make_shared<PSGPatch>();
		patch->lane = lane;
		patch->chip = 0;
		// Периоды мы знаем точно, поэтому фёрнейсовское отображение высоких
		// нот здесь только мешает: с ним шум уходит ещё на две октавы вниз
		// (проверено сверкой с логом).
		patch->easyPitch = false;
		if(lane == 3)
		{
			// Своя шкала у шума: см. NoiseOctave. Режим голос берёт из
			// значения по умолчанию — белый шум от периода третьего тона,
			// а другого в логах Mega Drive и не встречается.
			patch->fastNoise = true;
			// Если в песне есть шум других режимов, режим основного задаём
			// явно: иначе чип оставался бы в режиме предыдущего удара.
			if(noiseModesUsed[0] || noiseModesUsed[1] || noiseModesUsed[2])
				patch->macros[PSGPatch::Duty].values = {3};
		} else
		{
			patch->furnacePitch = true;  // Те же две октавы, что и у импорта из Furnace
		}
		smpl.psg = std::move(patch);
		m_szNames[smp] = (lane == 3) ? "PSG noise" : ("PSG tone " + std::to_string(lane + 1));
		const INSTRUMENTINDEX ins = ++m_nInstruments;
		if(auto *instrument = AllocateInstrument(ins, smp); instrument != nullptr)
		{
			instrument->name = m_szNames[smp];
			instrument->midiPWD = 1;  // E5xx: шаг 1/128 полутона
		}
	}
	// Шум в других режимах — свои инструменты, режим задан постоянным
	// значением макроса Duty. Основной («PSG noise») — белый от третьего тона.
	std::array<INSTRUMENTINDEX, 4> noiseInstrument{};
	for(uint8 mode = 0; mode < 3; mode++)
	{
		if(!noiseModesUsed[mode] || m_nSamples >= MAX_SAMPLES - 1 || m_nInstruments >= MAX_INSTRUMENTS - 1)
			continue;
		const SAMPLEINDEX smp = ++m_nSamples;
		ModSample &smpl = Samples[smp];
		smpl.Initialize(MOD_TYPE_MPT);
		smpl.SetAdlib(true);
		smpl.uFlags.set(SMP_NODEFAULTVOLUME);
		auto patch = std::make_shared<PSGPatch>();
		patch->lane = 3;
		patch->chip = 0;
		patch->easyPitch = false;
		patch->fastNoise = true;
		if(!(mode & 1))
			patch->mixGain = periodicNoiseGain;
		patch->macros[PSGPatch::Duty].values = {mode};
		smpl.psg = std::move(patch);
		m_szNames[smp] = std::string("PSG noise") + ((mode & 1) ? " white" : " periodic") + ((mode & 2) ? "" : " fixed");
		const INSTRUMENTINDEX ins = ++m_nInstruments;
		if(auto *instrument = AllocateInstrument(ins, smp); instrument != nullptr)
		{
			instrument->name = m_szNames[smp];
			instrument->midiPWD = 1;
		}
		noiseInstrument[mode] = ins;
	}

	const auto oplVoiceName = [&](size_t chip) { return std::string(header.oplChips[chip].Name()) + (header.oplChips.size() > 1 ? (chip ? " B " : " A ") : " "); };
	for(uint8 voice = 0; voice < VgmChannels; voice++)
	{
		if(moduleChannel[voice] < 0)
			continue;
		const CHANNELINDEX chn = static_cast<CHANNELINDEX>(moduleChannel[voice]);
		ChnSettings[chn].szName = (voice < FMChannels) ? header.OPNName() + std::string(header.opna ? " FM " : " ") + std::to_string(voice + 1)
			: (voice >= ExtBase) ? header.OPNName() + std::string(header.opna ? " FM " : " ") + std::to_string(ExtChannel + 1) + " OP" + std::to_string(voice - ExtBase + 1)
			: (voice >= OPLDrumBase) ? oplVoiceName((voice - OPLDrumBase) / OPLLog::ChipDrums) + OPLLDrumNames[(voice - OPLDrumBase) % OPLLog::ChipDrums]
			: (voice >= OPLBase) ? oplVoiceName((voice - OPLBase) / OPLLog::ChipVoices) + std::to_string((voice - OPLBase) % OPLLog::ChipVoices + 1)
			: (voice == ADPCMBBase) ? std::string("ADPCM-B")
			: (voice >= OPLLDrumBase) ? std::string("OPLL ") + OPLLDrumNames[voice - OPLLDrumBase]
			: (voice >= OPLLBase) ? "YM2413 " + std::to_string(voice - OPLLBase + 1)
			: (voice >= GBBase) ? std::string((voice == GBBase + 3) ? "GB Noise" : (voice == GBBase + 2) ? "GB Wave" : (voice == GBBase) ? "GB Pulse 1" : "GB Pulse 2")
			: (voice >= HuCBase) ? "HuC6280 " + std::to_string(voice - HuCBase + 1)
			: (voice >= SSGBase) ? std::string(voice >= SSGBase + 3 ? (header.opna ? "SSG2 " : "AY2 ") : (header.opna ? "SSG " : "AY ")) + static_cast<char>('A' + (voice - SSGBase) % 3)
			: (voice >= RhythmBase) ? (header.IsOPNB() ? "ADPCM-A " : "Rhythm ") + std::to_string(voice - RhythmBase + 1)
			: (voice >= OKIBase) ? "OKIM6295 " + std::to_string(voice - OKIBase + 1)
			: (voice >= PWMBase) ? std::string((voice == PWMBase) ? "PWM L" : "PWM R")
			: (voice >= RFBase) ? "RF5C164 " + std::to_string(voice - RFBase + 1)
			: (voice >= YMZBase) ? "YMZ280B " + std::to_string(voice - YMZBase + 1)
			: (voice >= OPMBase) ? "YM2151 " + std::to_string(voice - OPMBase + 1)
			: (voice == OPMBase - 1) ? "PSG Noise" : "PSG " + std::to_string(voice - FMChannels + 1);
		// Раскладка ABC, как у zxtune по умолчанию.
		if(pt3 && voice >= SSGBase && voice < SSGBase + SSGChannels)
			ChnSettings[chn].nPan = static_cast<uint16>(PT3PanA + (voice - SSGBase) % 3 * (128 - PT3PanA));
#ifdef OPENFMT_CHANNEL_LOOK
		ChnSettings[chn].color = IsOPN2Voice(voice) ? 0x5A6AE0u : (voice >= OPLDrumBase) ? 0x6A9AD0u : (voice >= OPLBase) ? 0xD0A04Au : (voice >= OPLLDrumBase) ? 0x6A9AD0u : (voice >= OPLLBase) ? 0xD0A04Au : (voice >= GBBase) ? 0x40B090u : (voice >= HuCBase) ? 0xD08A4Au : (voice >= SSGBase) ? 0x7AC86Au : (voice >= YMZBase) ? 0xB070C0u : (voice >= OPMBase) ? 0xC0806Au : 0x7AC86Au;
#endif
	}

	if(!(loadFlags & loadPatternData))
		return true;

	// Уровни модуляторов: оставить только отличия от того, что держит канал.
	// Движок (как Furnace) держит уровни, пока играет тот же инструмент, и
	// сбрасывает их к тембру при смене инструмента.
	{
		std::array<int, VgmChannels> channelPatch;
		channelPatch.fill(-1);
		std::array<std::array<int8, 4>, VgmChannels> held{};
		for(auto &event : events)
		{
			if(event.channel >= OPLBase && event.channel < OPLDrumBase)
				continue;  // Уже только отличия
			if((event.channel >= OPMBase + OPMChannels && !IsOPN2Voice(event.channel)) || (event.channel >= FMChannels && event.channel < OPMBase))
			{
				event.level.fill(-1);
				continue;
			}
			auto &levels = held[event.channel];
			// Удар ЦАПа на шестом канале — другой инструмент: уровни сброшены.
			if(event.patch >= 0 && static_cast<size_t>(event.patch) >= patches.size())
				channelPatch[event.channel] = -1;
			if(event.patch >= 0 && static_cast<size_t>(event.patch) < patches.size() && ModCommand::IsNote(event.note))
			{
				if(event.patch != channelPatch[event.channel])
				{
					channelPatch[event.channel] = event.patch;
					for(uint8 op = 0; op < 4; op++)
						levels[op] = static_cast<int8>(patches[event.patch].patch[1 + op * 7 + 1] & 0x7F);
				}
			}
			if(channelPatch[event.channel] < 0)
			{
				event.level.fill(-1);
				continue;
			}
			for(uint8 op = 0; op < 4; op++)
			{
				if(event.level[op] < 0)
					continue;
				if(event.level[op] == levels[op])
					event.level[op] = -1;
				else
					levels[op] = event.level[op];
			}
		}
	}

	// Где внутри кадра драйвер пишет регистры. Игровой драйвер работает по
	// кадровому прерыванию, и его записи за кадр идут пачкой в одном месте
	// кадра, но лог VGM начат не с края кадра: у многих треков пачка ложится
	// ровно на границу 735 отсчётов. Тогда ноты одного кадра разлетались то в
	// этот кадр, то в следующий, и ритм дрожал на кадр. Сетку сдвигаем так,
	// чтобы пачка оказалась посередине кадра. Сдвиг один на все каналы (так
	// точнее, чем по каналу: пачка одна на весь драйвер) и выбирается из двух
	// вариантов — раньше или позже — тот, что ближе к времени лога, чтобы трек
	// не съезжал больше чем на полкадра. Драйверу, который идёт не от кадра
	// (нажатия по всему кадру), сдвиг не поможет — там сетка как есть.
	int32 gridShift = 0;
	if(!tickGrid)
	{
		constexpr double TwoPi = 2.0 * 3.14159265358979323846;
		double sumSin = 0.0, sumCos = 0.0;
		uint32 count = 0;
		const auto addTime = [&](uint32 time)
		{
			const double angle = TwoPi * std::fmod(static_cast<double>(time), frameLength) / frameLength;
			sumSin += std::sin(angle);
			sumCos += std::cos(angle);
			count++;
		};
		for(const uint32 time : chordStarts)
			addTime(time);
		for(const auto &event : events)
		{
			if(event.note == NOTE_NONE || event.legato || !chordStarts.empty())
				continue;
			addTime(event.sample);
		}
		// Насколько записи сбиты в одно место кадра: 1 — все в одной точке,
		// 0 — размазаны по всему кадру.
		const double focus = count ? std::hypot(sumSin, sumCos) / count : 0.0;
		// Аккорд тянется от своего начала вперёд, ему нужен почти весь кадр.
		const double target = frameLength * (chordStarts.empty() ? 0.5 : 0.15);
		if(count >= 8 && focus >= (chordStarts.empty() ? 0.7 : 0.6))
		{
			double center = std::atan2(sumSin, sumCos) / TwoPi * frameLength;
			if(center < 0.0)
				center += frameLength;
			gridShift = mpt::saturate_round<int32>(target - center);
			// Строка звучит с начала кадра, а пачка теперь в его середине: при
			// отрицательном сдвиге трек ушёл бы почти на кадр раньше лога.
			if(gridShift < 0)
				gridShift += mpt::saturate_round<int32>(frameLength);
		}
	}
	const auto frameIndex = [&](const VgmEvent &event) -> uint32
	{
		if(!timerPieces.empty())
		{
			const auto next = std::upper_bound(timerPieces.begin(), timerPieces.end(), event.sample, [](uint32 time, const TimerPiece &piece) { return time < piece.from; });
			const TimerPiece &piece = *std::prev(next);
			const double tick = std::max(0.0, (event.sample - piece.start) / piece.period);
			const double part = (tick - std::floor(tick)) * piece.split - 0.25;
			const int32 row = piece.rowBase + static_cast<int32>(tick) * static_cast<int32>(piece.split) + ((piece.split > 1 && part > 0.0) ? static_cast<int32>(part) : 0);
			return static_cast<uint32>(std::max(row + timerShift, 0));
		}
		if(timerGrid)
		{
			const auto next = std::upper_bound(timerStart.begin(), timerStart.end(), event.sample, [](uint32 time, const auto &start) { return time < start.first; });
			// Ноты тика запаздывают до его середины, поэтому первая из строк тика
			// дольше, а остальные сдвинуты к концу.
			const double tick = std::max(0.0, (event.sample - std::prev(next)->second) / (rowLength * timerSplit));
			const double part = (tick - std::floor(tick)) * timerSplit - 0.25;
			const int32 row = static_cast<int32>(tick) * static_cast<int32>(timerSplit) + ((timerSplit > 1 && part > 0.0) ? static_cast<int32>(part) : 0);
			return static_cast<uint32>(std::max(row + timerShift, 0));
		}
		if(tickGrid)
		{
			// Записи тика идут после перезапуска таймера и до следующего.
			const auto next = std::upper_bound(driverTicks.begin(), driverTicks.end(), event.sample);
			if(next == driverTicks.begin())
				return std::min(static_cast<uint32>(event.sample / rowLength), tickRow.front());
			const size_t tick = std::distance(driverTicks.begin(), next) - 1;
			// После последнего тика лог может ещё тянуться.
			if(next == driverTicks.end())
				return tickRow[tick] + static_cast<uint32>((event.sample - driverTicks[tick]) / rowLength);
			return tickRow[tick];
		}
		return static_cast<uint32>(std::max(static_cast<double>(event.sample) + gridShift, 0.0) / frameLength);
	};

	uint32 framesPerRow = 1, phase = 0;
	if(compact)
	{
		std::vector<uint32> noteFrames;
		for(const auto &event : events)
		{
			if(ModCommand::IsNote(event.note) && !event.legato)
				noteFrames.push_back(frameIndex(event));
		}
		const auto bestPhase = [&](uint32 step) -> std::pair<double, uint32>
		{
			std::vector<uint32> count(step, 0);
			for(uint32 frame : noteFrames)
				count[frame % step]++;
			const auto best = std::max_element(count.begin(), count.end());
			return {noteFrames.empty() ? 0.0 : static_cast<double>(*best) / noteFrames.size(), static_cast<uint32>(std::distance(count.begin(), best))};
		};
		// Крупный шаг берём, только если он ловит почти столько же нот, сколько
		// мелкий: шаг 6 при 85% попаданий хуже шага 3 при 98% — внутри строки
		// громкость и высота сглаживаются, и чем строка длиннее, тем грубее.
		framesPerRow = 2;
		phase = bestPhase(2).second;
		double bestRatio = bestPhase(2).first;
		for(uint32 step = 3; step <= 8; step++)
		{
			const auto [ratio, stepPhase] = bestPhase(step);
			if(ratio >= 0.9 && ratio >= bestRatio - 0.03)
			{
				framesPerRow = step;
				phase = stepPhase;
				bestRatio = std::max(bestRatio, ratio);
			}
		}
		Order().SetDefaultSpeed(framesPerRow);
		// Timer-driven logs may already change pitch in their first tick.
		// Clamping the prefix to a later phase merges those initial notes.
		if(tickGrid)
			phase = 0;
		// У драйверов по таймеру темп «современный»: длина строки там от
		// скорости не зависит, и строка из двух тиков звучала бы за один —
		// песня шла вдвое быстрее (Tiny Toon). Строка длиннее во столько же раз.
		if(m_nTempoMode == TempoMode::Modern)
		{
			if(timerRuns.empty() && m_nDefaultRowsPerBeat % framesPerRow == 0)
			{
				m_nDefaultRowsPerBeat /= framesPerRow;
				m_nDefaultRowsPerMeasure = m_nDefaultRowsPerBeat * 4;
			}
			else
				Order().SetDefaultTempo(TEMPO(Order().GetDefaultTempo().ToDouble() / framesPerRow));
		}
	}
	// Сетка начинается с кадра phase: первая строка — это он. Сдвигать весь
	// трек позже нельзя — всё звучало бы на кадр-два позже лога; поэтому
	// раньше сетки только самые первые события, и они встают на её начало.
	const auto frameOf = [&](const VgmEvent &event) { return std::max(frameIndex(event), phase) - phase; };

	const uint32 lastRow = frameOf(events.back()) / framesPerRow;
	// После последней записи лог ещё длится: там дозвучивает последняя нота, а
	// у песни с петлёй — пауза до её начала.
	VgmEvent logEnd{};
	logEnd.sample = sample;
	const uint32 endRow = std::min(frameOf(logEnd) / framesPerRow, lastRow + static_cast<uint32>(VgmRate * 10.0 / (rowLength * framesPerRow)));
	const ROWINDEX totalRows = static_cast<ROWINDEX>(std::min<uint32>(std::max(lastRow + 2, endRow), MAX_PATTERN_ROWS * 1000u));
	// Кадр на строку — это 60 строк в секунду; паттерн по 128 строк держит
	// около двух секунд. В компактном режиме строки длиннее, хватает 64.
	// По тикам драйвера строк вчетверо больше — узор в те же две секунды.
	const ROWINDEX RowsPerPattern = (compact ? 64 : 128) * (tickGrid && !timerGrid ? 4 : 1);
	// Со сменой темпа паттерн начинается с каждого отрезка: у отрезка своё
	// число строк на долю.
	std::vector<ROWINDEX> patternStart;
	std::vector<ROWINDEX> patternBeat;
	if(!timerRuns.empty())
	{
		for(size_t r = 0; r < timerRuns.size(); r++)
		{
			const ROWINDEX begin = r ? static_cast<ROWINDEX>(std::max(timerPieces[timerRuns[r].piece].rowBase + timerShift, 0)) : 0;
			const ROWINDEX end = std::min((r + 1 < timerRuns.size()) ? static_cast<ROWINDEX>(std::max(timerPieces[timerRuns[r + 1].piece].rowBase + timerShift, 0)) : totalRows, totalRows);
			const bool lastOwn = timerRuns[r].lastRowsPerBeat && end > 0 && r + 1 < timerRuns.size();
			for(ROWINDEX row = begin; row < (lastOwn ? end - 1 : end); row += RowsPerPattern)
			{
				if(!patternStart.empty() && row <= patternStart.back())
					continue;
				patternStart.push_back(row);
				patternBeat.push_back(timerRuns[r].rowsPerBeat);
			}
			if(lastOwn && (patternStart.empty() || end - 1 > patternStart.back()))
			{
				patternStart.push_back(end - 1);
				patternBeat.push_back(timerRuns[r].lastRowsPerBeat);
			} else if(lastOwn && end - 1 == patternStart.back())
			{
				patternBeat.back() = timerRuns[r].lastRowsPerBeat;
			}
		}
	}
	const PATTERNINDEX patternCount = static_cast<PATTERNINDEX>(patternStart.empty() ? (totalRows + RowsPerPattern - 1) / RowsPerPattern : patternStart.size());
	Order().resize(patternCount);
	for(PATTERNINDEX pat = 0; pat < patternCount; pat++)
	{
		// Последний паттерн — ровно до конца трека, без хвоста тишины.
		ROWINDEX rows = (pat + 1 == patternCount && totalRows % RowsPerPattern) ? std::max<ROWINDEX>(totalRows % RowsPerPattern, 2) : RowsPerPattern;
		if(!patternStart.empty())
			rows = std::max<ROWINDEX>(((pat + 1 < patternCount) ? patternStart[pat + 1] : totalRows) - patternStart[pat], pat + 1 < patternCount ? 1 : 2);
		const PATTERNINDEX index = Patterns.InsertAny(rows);
		if(index == PATTERNINDEX_INVALID)
			return false;
		if(!patternBeat.empty() && patternBeat[pat] != m_nDefaultRowsPerBeat)
			Patterns[index].SetSignature(patternBeat[pat], patternBeat[pat] * 4);
		Order()[pat] = index;
	}
	const auto cellAt = [&](uint32 row, uint8 voice) -> ModCommand *
	{
		if(!patternStart.empty())
		{
			if(row >= totalRows || moduleChannel[voice] < 0)
				return nullptr;
			const auto at = std::prev(std::upper_bound(patternStart.begin(), patternStart.end(), static_cast<ROWINDEX>(row)));
			const PATTERNINDEX pat = static_cast<PATTERNINDEX>(std::distance(patternStart.begin(), at));
			return Patterns[Order()[pat]].GetpModCommand(static_cast<ROWINDEX>(row - *at), static_cast<CHANNELINDEX>(moduleChannel[voice]));
		}
		const PATTERNINDEX pat = static_cast<PATTERNINDEX>(row / RowsPerPattern);
		if(pat >= patternCount || moduleChannel[voice] < 0)
			return nullptr;
		return Patterns[Order()[pat]].GetpModCommand(static_cast<ROWINDEX>(row % RowsPerPattern), static_cast<CHANNELINDEX>(moduleChannel[voice]));
	};
	const auto instrumentOf = [&](const VgmEvent &event) -> int
	{
		if(event.patch >= 0)
			return event.patch + 1;
		if(event.noiseMode >= 0 && event.noiseMode < 3 && noiseInstrument[event.noiseMode])
			return noiseInstrument[event.noiseMode];
		if(event.channel >= FMChannels && event.channel < OPMBase && !event.legato && ModCommand::IsNote(event.note))
			return firstPSG + event.channel - FMChannels + 1;
		return 0;
	};

	// Смена тембра YM2413 под звучащей нотой: инструмент без ноты.
	const auto toneOnly = [](const VgmEvent &event) { return event.note == NOTE_NONE && event.patch >= 0 && event.channel >= OPLLBase && event.channel < OPLLDrumBase; };

	// Эффект в ячейку: тот же эффект заменяем, иначе берём свободную колонку.
	const auto setEffect = [](ModCommand &cell, EffectCommand command, uint8 param)
	{
		uint8 slot = 0;
		while(slot < ModCommand::Effects() && cell.GetEffect(slot).first != command)
			slot++;
		if(slot == ModCommand::Effects())
			slot = cell.FreeEffectSlot();
		if(slot < ModCommand::Effects())
			cell.SetEffect(slot, command, param);
	};
	// Команда в первую колонку (портаменто и задержку движок ищет только
	// там): что там было, переезжает в свободную.
	const auto setFirstEffect = [&](ModCommand &cell, EffectCommand command, uint8 param)
	{
		const auto [oldCommand, oldParam] = cell.GetEffect(0);
		cell.SetEffect(0, command, param);
		if(oldCommand != CMD_NONE && oldCommand != command)
			setEffect(cell, oldCommand, oldParam);
	};

	if(!compact)
	{
		// Удар длиной в кадр (хет шумом, щелчок FM) и его отпускание из-за
		// дрожания времени лога попадают в один кадр, и отпускание затирало
		// ноту — удар пропадал целиком. Тогда отпускание встаёт на кадр позже.
		// Сдвигается только отпускание и без накопления: два удара в одном кадре
		// (быстрое арпеджио у драйвера, который чаще кадра) так и остаются —
		// второй побеждает, иначе всё дальше уползало бы.
		// Если же в том же кадре нота нажата снова, отпускание отменяется:
		// иначе оно оборвало бы эту, держащуюся ноту. Нажатие и отпускание
		// в один миг (драйвер так сбрасывает голос при старте) — не удар, его
		// по-прежнему затирает отпускание.
		constexpr uint32 NoFrame = std::numeric_limits<uint32>::max();
		std::array<uint32, VgmChannels> notedFrame;  // кадр последнего удара канала
		notedFrame.fill(NoFrame);
		std::array<uint32, VgmChannels> pushedFrame;  // куда отложено отпускание
		std::array<uint32, VgmChannels> notedSample{};  // когда был последний удар
		pushedFrame.fill(NoFrame);
		// Драйвер пишет канал раз за кадр, но не в одно и то же время: запись
		// прошлого кадра запоздала, этого — пришла рано, и обе попадают в одну
		// строку. Первая терялась (громкое начало удара PSG). Пачки записей
		// канала, между которыми заметный промежуток, разводим по соседним
		// строкам, если там пусто.
		std::vector<uint32> eventFrame(events.size());
		{
			struct Burst { uint32 first = 0, last = 0, frame = 0; std::vector<size_t> events; };
			std::array<std::vector<Burst>, VgmChannels> bursts;
			const uint32 apart = static_cast<uint32>(rowLength * 0.35);
			for(size_t i = 0; i < events.size(); i++)
			{
				const uint32 frame = frameOf(events[i]);
				auto &list = bursts[events[i].channel];
				if(list.empty() || frame != list.back().frame || events[i].sample > list.back().last + apart)
					list.push_back({events[i].sample, events[i].sample, frame, {}});
				list.back().last = events[i].sample;
				list.back().events.push_back(i);
			}
			for(uint8 voice = 0; voice < VgmChannels; voice++)
			{
				auto &list = bursts[voice];
				// У FM отпускание и нажатие одного кадра сами стоят порознь, и
				// разводить их незачем: нота уезжала бы с места.
				const bool spread = !tickGrid && voice >= FMChannels && voice < FMChannels + PSGChannels;
				for(size_t i = 1; spread && i < list.size(); i++)
				{
					if(list[i].frame != list[i - 1].frame)
						continue;
					const uint32 frame = list[i].frame;
					const bool before = frame > 0 && (i < 2 || list[i - 2].frame + 1 < frame);
					const bool after = i + 1 >= list.size() || list[i + 1].frame > frame + 1;
					// Кто ближе к своему краю строки, тот и уходит.
					const double start = frame * rowLength - gridShift;
					const bool early = (list[i - 1].first - start) < (start + rowLength - list[i].last);
					if(before && (early || !after))
						list[i - 1].frame = frame - 1;
					else if(after)
						list[i].frame = frame + 1;
				}
				for(const auto &burst : list)
				{
					for(const size_t i : burst.events)
						eventFrame[i] = burst.frame;
				}
			}
		}
		for(const auto &event : events)
		{
			uint32 frame = eventFrame[&event - events.data()];
			const bool strike = ModCommand::IsNote(event.note) && !event.legato;
			if((event.note == NOTE_KEYOFF || event.note == NOTE_NOTECUT) && notedFrame[event.channel] == frame
				&& event.sample >= notedSample[event.channel] + static_cast<uint32>(rowLength / 4))
			{
				frame++;
				pushedFrame[event.channel] = frame;
			} else if(strike && pushedFrame[event.channel] == frame + 1)
			{
				if(ModCommand *pushed = cellAt(frame + 1, event.channel); pushed != nullptr && (pushed->note == NOTE_KEYOFF || pushed->note == NOTE_NOTECUT))
					pushed->note = NOTE_NONE;
				pushedFrame[event.channel] = NoFrame;
			}
			if(strike)
			{
				notedFrame[event.channel] = frame;
				notedSample[event.channel] = event.sample;
			}
			ModCommand *found = cellAt(frame, event.channel);
			if(!found)
				continue;
			ModCommand &cell = *found;
			// Отпускание и сдвиг высоты затухания в одной строке, в любом порядке:
			// нота остаётся высотой, а отпускание становится командой.
			if(tickMedian && IsOPN2Voice(event.channel))
			{
				const bool pitchCell = ModCommand::IsNote(cell.note) && !cell.instr;
				if(event.released && (cell.note == NOTE_KEYOFF || cell.note == NOTE_NOTECUT))
				{
					cell.note = NOTE_NONE;
					setEffect(cell, CMD_FM_KEYOFF, 0);
				} else if(event.note == NOTE_KEYOFF && pitchCell)
				{
					setEffect(cell, CMD_FM_KEYOFF, 0);
					continue;
				}
				for(uint8 slot = 0; strike && slot < ModCommand::Effects(); slot++)
				{
					if(cell.GetEffect(slot).first == CMD_FM_KEYOFF)
						cell.SetEffect(slot, CMD_NONE, 0);
				}
			}
			if(event.note != NOTE_NONE)
			{
				cell.note = event.note;
				if(const int instr = instrumentOf(event); instr > 0)
					cell.instr = static_cast<ModCommand::INSTR>(instr);
				// В одной строке-кадре легато может смениться настоящим ударом:
				// тогда портаменто от него убираем, иначе удар потеряется.
				for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
				{
					if(cell.GetEffect(slot).first == CMD_TONEPORTAMENTO)
						cell.SetEffect(slot, CMD_NONE, 0);
				}
				if(event.legato && !cell.instr)
					setFirstEffect(cell, CMD_TONEPORTAMENTO, 0xFF);
				// Режим SSG из той же строки до удара: удар ставит свой инструмент.
				for(uint8 slot = 0; strike && slot < ModCommand::Effects(); slot++)
				{
					if(cell.GetEffect(slot).first == CMD_SSG_MIX)
						cell.SetEffect(slot, CMD_NONE, 0);
				}
			}
			if(toneOnly(event))
			{
				// Вместе с портаменто новый инструмент всё равно начал бы ноту заново.
				cell.instr = static_cast<ModCommand::INSTR>(event.patch + 1);
				for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
				{
					if(cell.GetEffect(slot).first == CMD_TONEPORTAMENTO)
						cell.SetEffect(slot, CMD_NONE, 0);
				}
			}
			if(event.fine >= 0)
				setEffect(cell, CMD_FINETUNE, static_cast<uint8>(event.fine));
			if(event.ssgMode >= 0)
				setEffect(cell, CMD_SSG_MIX, static_cast<uint8>(event.ssgMode));
			if(event.ssgNoise >= 0)
				setEffect(cell, CMD_SSG_NOISE, static_cast<uint8>(event.ssgNoise));
			if(event.ssgEnvHi >= 0)
				setEffect(cell, CMD_SSG_ENV_HI, static_cast<uint8>(event.ssgEnvHi));
			if(event.ssgEnvLo >= 0)
				setEffect(cell, CMD_SSG_ENV_LO, static_cast<uint8>(event.ssgEnvLo));
			for(uint8 op = 0; op < 4; op++)
			{
				if(event.level[op] >= 0)
					setEffect(cell, static_cast<EffectCommand>(CMD_FM_LEVEL1 + op), static_cast<uint8>(event.level[op]));
			}
			if(event.volume != 255)
			{
				cell.volcmd = VOLCMD_VOLUME;
				cell.vol = std::min<uint8>(event.volume, 64);
			}
			if(event.pan >= 0)
				setEffect(cell, CMD_PANNING8, static_cast<uint8>(event.pan));
			if(event.lfoDepth >= 0)
				setEffect(cell, CMD_FM_LFO_DEPTH, static_cast<uint8>(event.lfoDepth));
			if(event.lfoSpeed >= 0)
				setEffect(cell, CMD_FM_LFO_SPEED, static_cast<uint8>(event.lfoSpeed));
		}
	} else
	{
		// Что набралось у канала за строку. Ячейка вмещает одну ноту, одну
		// громкость и по одному эффекту каждого вида, поэтому то, что пришло
		// после ноты (второй удар, отпускание, громкость, подстройка), уезжает
		// на первый тик следующей строки.
		struct RowState
		{
			bool used = false;
			uint32 row = 0;
			ModCommand::NOTE note = NOTE_NONE;
			uint32 noteTick = 0;
			int instr = 0;
			bool legato = false;
			int volume = -1, fine = -1, pan = -1, lfoDepth = -1, lfoSpeed = -1;
			int ssgMode = -1, ssgNoise = -1, ssgEnvHi = -1, ssgEnvLo = -1;
			int keyoffTick = -1;
			bool fineSmooth = false;
			// Громкость по ходу строки (тик, значение): в ячейку идёт начало и
			// плавный спад или подъём Dxy к концу строки.
			std::vector<std::pair<uint32, int>> volumes;
			std::array<int8, 4> level{-1, -1, -1, -1};
			std::vector<VgmEvent> carry;  // что переезжает в следующую строку
		};
		std::array<RowState, VgmChannels> rows;
		std::array<int, VgmChannels> currentVolume;  // что держит канал, -1 — неизвестно
		currentVolume.fill(-1);
		const auto flush = [&](uint8 voice)
		{
			RowState &state = rows[voice];
			if(!state.used)
				return;
			if(ModCommand *found = cellAt(state.row, voice); found != nullptr)
			{
				ModCommand &cell = *found;
				if(state.note != NOTE_NONE)
				{
					cell.note = state.note;
					if(state.instr > 0)
						cell.instr = static_cast<ModCommand::INSTR>(state.instr);
					if(state.legato && !state.instr)
						setFirstEffect(cell, CMD_TONEPORTAMENTO, 0xFF);
					else if(state.noteTick > 0)
						setFirstEffect(cell, CMD_S3MCMDEX, static_cast<uint8>(0xD0 | std::min<uint32>(state.noteTick, 15)));
				}
				if(state.note == NOTE_NONE && state.instr > 0)
					cell.instr = static_cast<ModCommand::INSTR>(state.instr);
				// Громкость строки. В ячейку влезает одно значение, а огибающие
				// меняют её каждый кадр. Dxy не годится: в режиме слайдов Furnace
				// он тянется через строки. Поэтому берём значение из середины
				// строки — для затухания оно ближе всего к среднему.
				const bool noteRow = ModCommand::IsNote(state.note) && !state.legato;
				if(noteRow)
				{
					currentVolume[voice] = state.volume;
					if(state.volume >= 0)
					{
						cell.volcmd = VOLCMD_VOLUME;
						cell.vol = static_cast<ModCommand::VOL>(std::min(state.volume, 64));
					}
				} else if(!state.volumes.empty())
				{
					const uint32 middle = (framesPerRow - 1) / 2;
					int value = -1;
					for(const auto &[tick, volume] : state.volumes)
					{
						if(tick <= middle || value < 0)
							value = volume;
					}
					if(value >= 0 && value != currentVolume[voice])
					{
						cell.volcmd = VOLCMD_VOLUME;
						cell.vol = static_cast<ModCommand::VOL>(std::min(value, 64));
						currentVolume[voice] = value;
					}
				}
				// Что громкость сделала после ноты в той же строке — в начало
				// следующей строки (если та не задаст свою).
				if(noteRow && !state.volumes.empty())
				{
					VgmEvent late{};
					late.channel = voice;
					late.volume = static_cast<uint8>(state.volumes.back().second);
					state.carry.insert(state.carry.begin(), late);
				}
				if(state.keyoffTick >= 0)
					setEffect(cell, CMD_FM_KEYOFF, static_cast<uint8>(state.keyoffTick));
				if(state.fine >= 0)
					setEffect(cell, state.fineSmooth ? CMD_FINETUNE_SMOOTH : CMD_FINETUNE, static_cast<uint8>(state.fine));
				if(state.pan >= 0)
					setEffect(cell, CMD_PANNING8, static_cast<uint8>(state.pan));
				if(state.lfoDepth >= 0)
					setEffect(cell, CMD_FM_LFO_DEPTH, static_cast<uint8>(state.lfoDepth));
				if(state.lfoSpeed >= 0)
					setEffect(cell, CMD_FM_LFO_SPEED, static_cast<uint8>(state.lfoSpeed));
				if(state.ssgMode >= 0)
					setEffect(cell, CMD_SSG_MIX, static_cast<uint8>(state.ssgMode));
				if(state.ssgNoise >= 0)
					setEffect(cell, CMD_SSG_NOISE, static_cast<uint8>(state.ssgNoise));
				if(state.ssgEnvHi >= 0)
					setEffect(cell, CMD_SSG_ENV_HI, static_cast<uint8>(state.ssgEnvHi));
				if(state.ssgEnvLo >= 0)
					setEffect(cell, CMD_SSG_ENV_LO, static_cast<uint8>(state.ssgEnvLo));
				for(uint8 op = 0; op < 4; op++)
				{
					if(state.level[op] >= 0)
						setEffect(cell, static_cast<EffectCommand>(CMD_FM_LEVEL1 + op), static_cast<uint8>(state.level[op]));
				}
			}
			std::vector<VgmEvent> carry = std::move(state.carry);
			const uint32 nextRow = state.row + 1;
			state = RowState{};
			if(!carry.empty())
			{
				state.used = true;
				state.row = nextRow;
				for(auto &event : carry)
				{
					// Deferred controls start at the next row. Note events remain
					// queued if that row already contains an attack.
					const bool realNote = ModCommand::IsNote(event.note) && !event.legato;
					// A deferred release, pitch target or second strike must not
					// replace a strike already assigned to this row. Keep its order
					// for the next row instead of silently erasing the attack.
					if(event.note != NOTE_NONE && ModCommand::IsNote(state.note) && !state.legato)
					{
						state.carry.push_back(event);
						continue;
					}
					if(event.note != NOTE_NONE)
					{
						state.note = event.note;
						state.noteTick = 0;
						if(const int instrument = instrumentOf(event); instrument > 0)
							state.instr = instrument;
						state.legato = event.legato && !state.instr;
					} else if(toneOnly(event))
					{
						state.instr = event.patch + 1;
						state.legato = false;
					}
					if(event.volume != 255)
					{
						if(realNote)
							state.volume = event.volume;
						else
							state.volumes.emplace_back(0, event.volume);
					}
					if(event.fine >= 0)
					{
						state.fine = event.fine;
						state.fineSmooth = !realNote && event.note == NOTE_NONE;
					}
					if(event.pan >= 0)
						state.pan = event.pan;
					if(event.lfoDepth >= 0)
						state.lfoDepth = event.lfoDepth;
					if(event.lfoSpeed >= 0)
						state.lfoSpeed = event.lfoSpeed;
					if(event.ssgMode >= 0)
						state.ssgMode = event.ssgMode;
					if(event.ssgNoise >= 0)
						state.ssgNoise = event.ssgNoise;
					if(event.ssgEnvHi >= 0)
						state.ssgEnvHi = event.ssgEnvHi;
					if(event.ssgEnvLo >= 0)
						state.ssgEnvLo = event.ssgEnvLo;
					for(uint8 op = 0; op < 4; op++)
					{
						if(event.level[op] >= 0)
							state.level[op] = event.level[op];
					}
				}
			}
		};
		for(const auto &event : events)
		{
			if(moduleChannel[event.channel] < 0)
				continue;
			const uint32 frame = frameOf(event);
			const uint32 row = frame / framesPerRow;
			const uint32 tick = frame % framesPerRow;
			RowState &state = rows[event.channel];
			while(state.used && state.row < row)
			{
				flush(event.channel);
			}
			if(!state.used)
			{
				state.used = true;
				state.row = row;
			}
			// A released FM voice can continue changing pitch. Keep keyoff
			// separate from the pitch note, just as in the precise importer.
			if(event.released && state.note == NOTE_KEYOFF)
			{
				state.keyoffTick = static_cast<int>(state.noteTick);
				state.note = NOTE_NONE;
				state.instr = 0;
				state.legato = false;
			}
			const bool hasRealNote = ModCommand::IsNote(state.note) && !state.legato;
			const bool realNote = ModCommand::IsNote(event.note) && !event.legato;
			if(event.note == NOTE_KEYOFF && ModCommand::IsNote(state.note) && (!hasRealNote || tick > state.noteTick))
			{
				state.keyoffTick = static_cast<int>(tick);
				continue;
			}
			// Нота строки уже есть, а пришло событие позже неё: в ячейку оно не
			// поместится, переезжает в следующую строку целиком.
			// Громкость после ноты в той же строке не переезжает, а становится
			// спадом Dxy — если нота на первом тике (с задержкой Dxy не годится).
			if(hasRealNote && tick > state.noteTick && event.note == NOTE_NONE && !toneOnly(event) && event.fine < 0 && event.pan < 0
				&& event.volume != 255 && state.noteTick == 0)
			{
				state.volumes.emplace_back(tick, event.volume);
				continue;
			}
			const bool hasLevel = std::any_of(event.level.begin(), event.level.end(), [](int8 l) { return l >= 0; });
			// Отпускание или новый удар на том же тике, что и нота строки,
			// затёр бы её: короткий удар в кадр (хет шумом, щелчок FM) и его
			// отпускание из-за дрожания времени лога попадают в одну строку, и
			// удар пропадал целиком. Такое тоже переезжает дальше.
			if(event.released && (state.note == NOTE_KEYOFF || state.note == NOTE_NOTECUT))
			{
				state.carry.push_back(event);
				continue;
			}
			const bool sameTickNote = hasRealNote && tick == state.noteTick
				&& (realNote || event.note == NOTE_KEYOFF || event.note == NOTE_NOTECUT);
			if(sameTickNote || (hasRealNote && tick > state.noteTick && (toneOnly(event) || event.note != NOTE_NONE || event.volume != 255 || event.fine >= 0 || hasLevel)))
			{
				state.carry.push_back(event);
				continue;
			}
			if(event.note != NOTE_NONE)
			{
				state.note = event.note;
				if(realNote || event.note == NOTE_KEYOFF || event.note == NOTE_NOTECUT)
					state.noteTick = tick;
				else if(!hasRealNote)
					state.noteTick = 0;
				if(const int instrument = instrumentOf(event); instrument > 0)
					state.instr = instrument;
				state.legato = event.legato && !state.instr;
				if(realNote)
					state.volumes.clear();  // громкости до удара относились к прошлой ноте
			} else if(toneOnly(event))
			{
				state.instr = event.patch + 1;
				state.legato = false;
			}
			if(event.volume != 255)
			{
				// Громкость в том же кадре, что удар, — громкость самого удара
				// (драйвер включил выход голоса сразу после нажатия).
				if(realNote || (hasRealNote && tick == state.noteTick))
					state.volume = event.volume;
				else
					state.volumes.emplace_back(tick, event.volume);
			}
			if(event.fine >= 0)
			{
				state.fine = event.fine;
				// Подстройка без ноты в строке — это вибрато или слайд: доводим
				// её плавно к концу строки, а не прыжком на первом тике.
				state.fineSmooth = !realNote && !hasRealNote;
			}
			if(event.pan >= 0)
				state.pan = event.pan;
			if(event.lfoDepth >= 0)
				state.lfoDepth = event.lfoDepth;
			if(event.lfoSpeed >= 0)
				state.lfoSpeed = event.lfoSpeed;
			if(realNote)
				state.ssgMode = -1;
			if(event.ssgMode >= 0)
				state.ssgMode = event.ssgMode;
			if(event.ssgNoise >= 0)
				state.ssgNoise = event.ssgNoise;
			if(event.ssgEnvHi >= 0)
				state.ssgEnvHi = event.ssgEnvHi;
			if(event.ssgEnvLo >= 0)
				state.ssgEnvLo = event.ssgEnvLo;
			for(uint8 op = 0; op < 4; op++)
			{
				if(event.level[op] >= 0)
					state.level[op] = event.level[op];
			}
		}
		for(uint8 voice = 0; voice < VgmChannels; voice++)
		{
			while(rows[voice].used && rows[voice].row < totalRows)
				flush(voice);
		}
	}

	// У каждого вида эффекта в канале — своя постоянная колонка. Иначе одна и
	// та же подстройка (+xx) стояла то в первой колонке, то во второй, смотря
	// что ещё было в строке, и читать узор было нельзя. Портаменто и задержка
	// всегда в первой (движок ищет их только там), остальные — по частоте
	// употребления. Колонок в редакторе показывается столько, сколько нужно.
	for(CHANNELINDEX chn = 0; chn < GetNumChannels(); chn++)
	{
		const auto firstColumn = [](EffectCommand command) { return command == CMD_TONEPORTAMENTO || command == CMD_S3MCMDEX; };
		std::map<EffectCommand, uint32> uses;
		bool anyFirst = false;
		for(const auto &pat : Patterns)
		{
			for(ROWINDEX row = 0; row < pat.GetNumRows(); row++)
			{
				const ModCommand &cell = *pat.GetpModCommand(row, chn);
				for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
				{
					const EffectCommand command = cell.GetEffect(slot).first;
					if(command == CMD_NONE)
						continue;
					if(firstColumn(command))
						anyFirst = true;
					else
						uses[command]++;
				}
			}
		}
		std::vector<std::pair<uint32, EffectCommand>> order;
		for(const auto &[command, count] : uses)
			order.emplace_back(count, command);
		std::stable_sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
		// Постоянная колонка — только у частых эффектов. Редкий (уровень
		// оператора раз за песню, панорама) садится в свободную колонку той
		// строки, иначе он один раздувал бы канал до трёх-четырёх колонок.
		uint32 total = 0;
		for(const auto &[command, count] : uses)
			total += count;
		std::map<EffectCommand, uint8> column;
		uint8 next = anyFirst ? 1 : 0;
		for(const auto &[count, command] : order)
		{
			if(next < ModCommand::Effects() && count >= 16 && count * 50 >= total)
				column[command] = next++;
		}
		uint8 used = 1;
		for(auto &pat : Patterns)
		{
			for(ROWINDEX row = 0; row < pat.GetNumRows(); row++)
			{
				ModCommand &cell = *pat.GetpModCommand(row, chn);
				std::array<std::pair<EffectCommand, uint8>, ModCommand::Effects()> effects;
				for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
				{
					effects[slot] = cell.GetEffect(slot);
					cell.SetEffect(slot, CMD_NONE, 0);
				}
				std::vector<std::pair<EffectCommand, uint8>> homeless;
				for(const auto &[command, param] : effects)
				{
					if(command == CMD_NONE)
						continue;
					uint8 slot = ModCommand::Effects();
					if(firstColumn(command))
						slot = 0;
					else if(auto it = column.find(command); it != column.end())
						slot = it->second;
					if(slot < ModCommand::Effects() && cell.GetEffect(slot).first == CMD_NONE)
						cell.SetEffect(slot, command, param);
					else
						homeless.emplace_back(command, param);
				}
				for(const auto &[command, param] : homeless)
				{
					if(const uint8 slot = cell.FreeEffectSlot(); slot < ModCommand::Effects())
						cell.SetEffect(slot, command, param);
				}
				for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
				{
					if(cell.GetEffect(slot).first != CMD_NONE)
						used = std::max<uint8>(used, slot + 1);
				}
			}
		}
#ifdef OPENFMT_CHANNEL_LOOK
		ChnSettings[chn].effectColumns = used;
#else
		MPT_UNUSED(used);
#endif
	}

	// Темп отрезков — командами T в начале отрезков и узоров. Темп там целый,
	// поэтому каждый раз берём тот, с которым к концу куска набежавшая ошибка
	// меньше всего.
	if(chordTempo)
	{
		const auto timeOf = [&](uint32 row)
		{
			const int32 tick = static_cast<int32>(row * framesPerRow);
			size_t i = timerPieces.size() - 1;
			while(i > 0 && timerPieces[i].rowBase > tick)
				i--;
			return timerPieces[i].start + (tick - timerPieces[i].rowBase) * timerPieces[i].period - timerPieces[0].start;
		};
		std::set<uint32> starts;
		for(uint32 row = 0; row < totalRows; row += RowsPerPattern)
			starts.insert(row);
		for(const TimerPiece &piece : timerPieces)
		{
			if(const uint32 row = (piece.rowBase + framesPerRow - 1) / framesPerRow; row < totalRows)
				starts.insert(row);
		}
		int current = 0;
		double played = 0.0;
		for(auto it = starts.begin(); it != starts.end(); ++it)
		{
			const uint32 row = *it, end = (std::next(it) != starts.end()) ? *std::next(it) : static_cast<uint32>(totalRows);
			const double tickSum = 2.5 * VgmRate * (end - row) * framesPerRow;
			const double exact = tickSum / (timeOf(end) - timeOf(row));
			const double wanted = tickSum / std::max(1.0, timeOf(end) - played);
			const int tempo = std::clamp(mpt::saturate_round<int>(std::clamp(wanted, exact * 0.97, exact * 1.03)), 32, 255);
			if(row == 0)
			{
				Order().SetDefaultTempo(TEMPO(static_cast<double>(tempo)));
				current = tempo;
			}
			// Сначала канал, где для команды есть место без новой колонки.
			for(int pass = 0; pass < 2 && current != tempo; pass++)
			{
				for(uint8 voice = OPLBase; voice < VgmChannels && current != tempo; voice++)
				{
					ModCommand *cell = cellAt(row, voice);
					if(!cell)
						continue;
					const uint8 slot = cell->FreeEffectSlot();
					if(slot >= (pass ? ModCommand::Effects() : 1))
						continue;
					cell->SetEffect(slot, CMD_TEMPO, static_cast<uint8>(tempo));
					current = tempo;
#ifdef OPENFMT_CHANNEL_LOOK
					auto &columns = ChnSettings[moduleChannel[voice]].effectColumns;
					columns = std::max<uint8>(columns, slot + 1);
#endif
				}
			}
			played += tickSum / current;
		}
	}

	// Глубина тремоло и вибрато OPL — общая на чип: команда и её значение в
	// следующей строке того же слота. Свободный слот ищем по каналам OPL, при
	// тесноте — строкой-другой раньше или позже.
	{
		uint8 depth = 0;
		for(const auto &change : oplLog.depths)
		{
			VgmEvent at{};
			at.sample = change.sample;
			const uint32 wanted = frameOf(at) / framesPerRow;
			for(const uint8 bit : {uint8(2), uint8(1)})
			{
				if(!((change.bits ^ depth) & bit))
					continue;
				const uint8 what = static_cast<uint8>((bit == 2 ? OPLParamAMDepth : OPLParamVibDepth) << 4);
				bool placed = false;
				for(const int shift : {0, -1, 1, -2, 2, 3, 4})
				{
					const int64 row = static_cast<int64>(wanted) + shift;
					for(uint8 voice = OPLBase; row >= 0 && voice < OPLDrumBase && !placed; voice++)
					{
						ModCommand *cell = cellAt(static_cast<uint32>(row), voice), *next = cellAt(static_cast<uint32>(row + 1), voice);
						// Обе строки — в одном узоре.
						if(!cell || !next || next != cell + GetNumChannels())
							continue;
						for(uint8 slot = 0; slot < ModCommand::Effects() && !placed; slot++)
						{
							if(cell->GetEffect(slot).first != CMD_NONE || next->GetEffect(slot).first != CMD_NONE)
								continue;
							cell->SetEffect(slot, CMD_OPL, what);
							next->SetEffect(slot, CMD_XPARAM, (change.bits & bit) ? 1 : 0);
							placed = true;
#ifdef OPENFMT_CHANNEL_LOOK
							auto &columns = ChnSettings[moduleChannel[voice]].effectColumns;
							columns = std::max<uint8>(columns, slot + 1);
#endif
						}
					}
					if(placed)
						break;
				}
			}
			depth = change.bits;
		}
	}

	m_modFormat.formatName = UL_("VGM (register log)");
	m_modFormat.type = UL_("vgm");
	m_modFormat.madeWithTracker = UL_("Mega Drive sound driver");
	m_modFormat.charset = mpt::Charset::UTF8;
	if(zx)
	{
		m_songName = zx->title;
		m_songArtist = mpt::ToUnicode(mpt::Charset::CP437, zx->author);
		m_modFormat.formatName = zx->formatName;
		m_modFormat.type = zx->type;
		m_modFormat.madeWithTracker = zx->tracker;
		m_modFormat.charset = mpt::Charset::CP437;
	}
	return true;
}


// ProTracker 2 (ZX): метки нет, проверка по устройству заголовка (как у zxtune).
CSoundFile::ProbeResult CSoundFile::ProbeFileHeaderPT2(MemoryFileReader file, const uint64 *pfilesize)
{
	std::vector<uint8> head(std::min<size_t>(file.GetLength(), 131 + 257));
	if(head.size() < 132)
		return ProbeWantMoreData;
	file.ReadRaw(mpt::as_span(head));
	const uint64 total = pfilesize ? *pfilesize : file.GetLength();
	return PT2::IsPT2(head.data(), head.size(), static_cast<size_t>(std::min<uint64>(total, 0x10000))) ? ProbeSuccess : ProbeFailure;
}


bool CSoundFile::ReadPT2(FileReader &file, ModLoadingFlags loadFlags)
{
	file.Rewind();
	if(file.GetLength() < 132 || file.GetLength() > 0x10000)
		return false;
	std::vector<uint8> data(static_cast<size_t>(file.GetLength()));
	if(file.ReadRaw(mpt::as_span(data)).size() != data.size())
		return false;
	if(!PT2::IsPT2(data.data(), data.size()))
		return false;
	if(loadFlags == onlyVerifyHeader)
		return true;
#ifdef MODPLUG_TRACKER
	const bool log = TrackerSettings::Instance().pt3RegisterLog;
#else
	const bool log = (std::getenv("OPENFMT_PT3_LOG") != nullptr);
#endif
	if(!log)
		return ReadPT2Structure(data, loadFlags);
	ZXLogInfo zx;
	zx.title = PT2::Title(data.data());
	zx.formatName = UL_("ProTracker 2 (AY register log)");
	zx.type = UL_("pt2");
	zx.tracker = UL_("ProTracker 2");
	data = PT2::RenderVGM(data.data(), data.size());
	if(data.empty())
		return false;
	return ReadVGMData(data, loadFlags, &zx);
}

OPENMPT_NAMESPACE_END

