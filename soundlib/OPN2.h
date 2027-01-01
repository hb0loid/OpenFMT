/*
 * OPN2.h
 * ------
 * Purpose: Native Yamaha FM voices (YM2612, YM2151 and YM2414/OPZ) driven by the tracker mixer.
 * Notes  : One chip instance serves all of its own channels, the way OpenMPT drives
 *          the OPL. Channel volume is applied to the total level of the operators that
 *          reach the output, panning is applied through the chip's own output enable
 *          bits, and the chip's stereo output is mixed once per rendered chunk.
 *
 */

#pragma once

#include "Snd_defs.h"
#include "ChannelScopes.h"
#include "ChipRoute.h"
#include "ModChannel.h"
#include "ModSample.h"
#include "BlipKernel.h"
#include "FMOperatorState.h"
#include "../include/ymfm/ymfm_opn.h"
#include "../include/ymfm/ymfm_opm.h"
#include "../include/ymfm/ymfm_opz.h"

#include <algorithm>
#include <cmath>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

class OPN2
{
public:
	static constexpr uint8 OPN2Channels = 6, OPMChannels = 8;

private:
	static constexpr uint16 DefaultFnumFloor = 1024, MinFnumFloor = 400;
	static constexpr uint32 OPN2Clock = 7670454;  // YM2612 as clocked in the Mega Drive
	static constexpr uint32 OPMClock = 3579545;   // YM2151

	// OpenMPT scales the OPL's 16-bit output by this factor so that a chip voice ends up
	// about as loud as a sample voice (see OPL::Mix). ymfm normalises both FM chips to the
	// same 16-bit full scale, so reusing the identical factor keeps every chip on the
	// mixer's single reference level instead of a constant tuned per chip by ear.
	static constexpr int32 MixerReference = 6169;

	// Patch byte 0 holds algorithm and feedback, followed by seven register values for each
	// of the four operators, in logical operator order 1, 2, 3, 4.
	static constexpr uint8 OPN2OperatorOffset[] = {0, 8, 4, 12};
	static constexpr uint8 OPMOperatorOffset[] = {0, 16, 8, 24};
	static constexpr uint8 OPN2RegisterMask[] = {0x7F, 0x7F, 0xDF, 0x9F, 0x1F, 0xFF, 0x0F};
	static constexpr uint8 OPMRegisterMask[] = {0x7F, 0x7F, 0xDF, 0x9F, 0xDF, 0xFF};
	// Operators that reach the output for each of the eight algorithms, bit 0 = operator 1.
	static constexpr uint8 CarrierMask[] = {0x08, 0x08, 0x08, 0x08, 0x0A, 0x0E, 0x0E, 0x0F};
	static constexpr size_t LevelRegister = 1;  // Total level is the second register of an operator
	static constexpr size_t DecayRegister = 3;
	static constexpr uint8 MaxLevel = 127;      // Total level is seven bits, 127 is silence
	static constexpr double DCCutoff = 5.0;     // Hz, removes the YM2612 DAC's idle offset
	// Расширенный третий канал YM2612 (режим CH3 special): четыре оператора
	// третьего голоса первого чипа получают свои частоты и ключи и звучат как
	// четыре отдельных канала трекера. Голос 2 тогда занят под них целиком.
	static constexpr uint8 ExtSlot = 2;
	static constexpr CHANNELINDEX ExtVoice = CHANNELINDEX_INVALID - 1;
	static constexpr uint8 ExtFreqLow[4] = {0xA9, 0xAA, 0xA8, 0xA2};
	static constexpr uint8 ExtFreqHigh[4] = {0xAD, 0xAE, 0xAC, 0xA6};

	struct Slot
	{
		OPN2Patch patch = DefaultOPN2Patch;
		OPZExtra opz{};  // формы волны и прочее YM2414
		uint8 opzKf = 0;  // последний KF (0x30) YM2414: в его бите 0 живёт панорама
		OPZTrack opzTrack{};  // операторы фиксированной частоты YM2414, идущие за нотой
		uint8 opMute = 0;  // операторы, заглушённые в редакторе
		// Patch таким, каким его дал инструмент, до правок эффектами 12xx–15xx,
		// и сами эти правки. У Furnace уровень оператора живёт в канале и
		// переживает новые ноты: commitState перечитывает инструмент только
		// при insChanged, а TL на ноте берёт из состояния канала. У нас же
		// каждая нота заново грузила patch, и инструмент на миг возвращался к
		// своему исходному, более резкому уровню.
		OPN2Patch source = DefaultOPN2Patch;
		FMLfo lfo = DefaultFMLfo;
		FMOplVolume oplVolume{};
		FMOplKsl oplKsl{};
		std::array<uint8, 4> kslAttenuation{};
		uint32 milliHertz = 0;
		uint32 trackMilliHertz = 0;  // Высота без макросов инструмента: за ней идут операторы YM2414
		std::array<int16, 4> levels = {-1, -1, -1, -1};
		CHANNELINDEX channel = CHANNELINDEX_INVALID;
		// Последний отсчёт голоса для осциллографа по каналам.
		std::array<double, 2> scopeValue{};
		// Какому каналу голос принадлежал в прошлый раз. NoteCut снимает голос
		// с канала, и следующая нота берёт его заново как чужой — а вместе со
		// всем состоянием стирались бы и уровни операторов. У Furnace они
		// живут в канале и переживают это, поэтому при возврате к тому же
		// каналу уровни сохраняются.
		CHANNELINDEX lastChannel = CHANNELINDEX_INVALID;
		uint8 volume = 63, modVolume = 63, macroVolume = MaxLevel;
		uint8 loss = 0;  // Потери от огибающей, шаги TL (IsFMSumVolume)
		int8 panning = 0;
		// Состояние, которое ведут макросы инструмента (FMMacro). Как у Furnace, оно
		// живёт в канале: панорама — до смены панорамы канала, остальное — до
		// смены инструмента.
		int8 macroPan = -1;  // Бит 1 — левый выход, бит 0 — правый; -1 — панорама канала
		uint8 keyMask = 0x0F;  // Какие операторы запускает нота
		bool edited = false;  // Голос правили эффекты: до смены инструмента нота его не перечитывает
		bool hardReset = false;  // Нота начинается с тишины, а не с остатка прошлой
		const ModSample *macroSample = nullptr;
		OPZExtra sourceOpz{};  // Каким инструмент был на ноте: правка в редакторе перечитывается
		FMLfo sourceLfo = DefaultFMLfo;
		bool keyed = false, hasPlayed = false, muted = false;
		uint8 fade = 0;  // граф громкости таймлайна, шаги TL
		uint32 strike = 0;
		bool extDepthOverridden = false;
		// Сколько отсчётов чипа осталось выждать до постановки ключа.
		uint16 keyOnDelay = 0;
		// Блок и высота (в единицах F-number нулевого блока) прошлой записи.
		uint8 block = 0;
		double pitch = 0.0;
	};

	struct Chip
	{
		ymfm::ymfm_interface host;
		// ym3438 — та же YM2612 без разрыва ЦАП. Furnace по умолчанию считает
		// именно так, а ladder effect включается отдельным флагом песни. С
		// обычной ym2612 выход заметно шумит.
		std::unique_ptr<ymfm::ym3438> opn;
		std::unique_ptr<ymfm::ym2151> opm;
		// YM2414 (OPZ): раскладка регистров YM2151, поэтому isOPM у него тоже стоит.
		std::unique_ptr<ymfm::ym2414> opz;
		std::array<Slot, OPMChannels> slots;
		uint32 rate = 0;
		uint64 phase = 0;
		std::array<double, 2> previous{}, current{}, dc{};
		double dcCoef = 0.0;
		// Левая и правая дорожки: в них копятся ступеньки от изменений выхода
		// микросхемы, из них же берётся готовый отсчёт на частоте микшера.
		std::array<Blip::Lane, 2> lanes;
		// Голоса каналов с плагином: свой выход на каждый вход плагина, со
		// своими дорожками и снятием постоянной (как у общего выхода).
		struct RouteOut
		{
			int32 *buffer = nullptr;
			std::array<double, 2> previous{}, current{}, dc{}, raw{};
			std::array<Blip::Lane, 2> lanes;
		};
		std::vector<RouteOut> routes;
		size_t next = 0;
		bool isOPM = false;
		bool isOPZ = false;
		bool lfoRestart = false;  // LFO выключен на один отсчёт ради сброса фазы
		bool keyPending = false;  // Хоть у одного голоса ключ ждёт постановки
		bool settle = false;  // Голоса переставлены перемоткой: постоянная составляющая ещё не известна
		bool clockStale = false;  // Чип простаивал, счётчики отстали от песни
		// Расширенный третий канал: чей каждый оператор, его громкость, ключ.
		bool ext = false;
		std::array<int16, 4> extScope{};  // Hold the last chip sample between output frames.
		std::array<const ModSample *, 4> extSample{};
		std::array<CHANNELINDEX, 4> extOwner{CHANNELINDEX_INVALID, CHANNELINDEX_INVALID, CHANNELINDEX_INVALID, CHANNELINDEX_INVALID};
		std::array<uint8, 4> extVolume{63, 63, 63, 63};
		std::array<uint8, 4> extFade{};
		std::array<uint16, 4> extKeyDelay{};
		std::array<uint32, 4> extStrike{};
		std::array<uint8, 4> extBlock{};
		std::array<double, 4> extPitch{};
		uint8 extKeys = 0, extMuted = 0;
		// Таймер CSM: перезапускает все операторы третьего голоса со своей частотой.
		CHANNELINDEX csmOwner = CHANNELINDEX_INVALID;
		uint16 csmPeriod = 0, csmCount = 0;  // В отсчётах чипа; период 0 — таймер стоит
		uint8 lfoWave = 0;  // Регистр 0x1B: форма LFO, у YM2414 в битах 2–3 — второго
		// Шум YM2151: регистр 0x0F, чей он и какой голос его играет. Пока голос
		// шума занят другим каналом, шум выключен.
		uint8 noise = 0, noiseVoice = 0;
		CHANNELINDEX noiseOwner = CHANNELINDEX_INVALID;
		bool noiseHeld = false;

		uint8 NumChannels() const { return isOPM ? OPMChannels : OPN2Channels; }
		bool Exists() const { return opn != nullptr || opm != nullptr || opz != nullptr; }
		size_t Type() const { return isOPZ ? 2 : (isOPM ? 1 : 0); }
	};

public:
	// Полифония: у песни может быть до четырёх чипов каждого типа. По
	// умолчанию один, как у настоящей приставки и у импорта из Furnace.
	static constexpr uint8 MaxChipsPerType = 4;
protected:
	// 0..3 — YM2612, 4..7 — YM2151, 8..11 — YM2414 (OPZ).
	static constexpr size_t ChipTypes = 3;
	static constexpr double DacIdle = 4 * 128 / 6;  // Выход молчащего голоса YM2612, см. ym2612::generate_output
	static size_t TypeOf(const ModSample &sample) { return sample.isOPZ ? 2 : (sample.isOPM ? 1 : 0); }
	std::array<Chip, MaxChipsPerType * ChipTypes> m_chips;
	std::array<uint8, ChipTypes> m_chipCount{1, 1, 1};
	std::array<size_t, ChipTypes> m_nextSteal{};
	std::array<uint32, ChipTypes> m_voiceSteals{};
	uint32 m_strikes = 0;  // Сколько нот взято, см. FMOperatorState
	uint16 m_fnumFloor = DefaultFnumFloor;
	FMDac m_dac = FMDac::YM3438;
	bool m_longReset = true;
	uint8 m_lfoSpeed = 0x08;  // Регистр 0x22 YM2612 для новых чипов
	uint64 m_songFrames = 0;  // Выходных отсчётов с начала песни
	bool m_lfoRunning = false;  // Песня задала LFO командой
	int16 m_opmLfo = -1;  // Частота LFO YM2151 после `%xx`; -1 — ведут инструменты
	std::vector<std::pair<CHANNELINDEX, uint8>> m_pendingNoise;  // Шум, заданный до первой ноты канала
	uint32 m_rate;

	static void Write(Chip &chip, uint16 reg, uint8 value)
	{
		// Лог записей в чип: сравнивать его с VGM-экспортом Furnace оказалось
		// самым быстрым способом ловить расхождения, поэтому он остаётся здесь.
		// Путь берётся один раз, а в тихом случае это одна проверка указателя.
		static const char *const logPath = std::getenv("OPN2_LOG");
		if(logPath != nullptr)
		{
			if(FILE *f = std::fopen(logPath, "a"))
			{
				std::fprintf(f, "%03X %02X\n", reg, value);
				std::fclose(f);
			}
		}
		if(chip.opm)
		{
			chip.opm->write_address(static_cast<uint8>(reg));
			chip.opm->write_data(value);
		} else if(chip.opz)
		{
			chip.opz->write_address(static_cast<uint8>(reg));
			chip.opz->write_data(value);
		} else if(chip.opn)
		{
			if(reg & 0x100)
			{
				chip.opn->write_address_hi(static_cast<uint8>(reg));
				chip.opn->write_data_hi(value);
			} else
			{
				chip.opn->write_address(static_cast<uint8>(reg));
				chip.opn->write_data(value);
			}
		}
	}

	// Register address of a channel register such as 0xA0 or 0xB4. The YM2612 keeps its
	// last three channels on the second port, which bit 8 of the returned address selects.
	static uint16 ChannelRegister(const Chip &chip, uint8 channel, uint8 base)
	{
		if(chip.isOPM)
			return static_cast<uint16>(base + channel);
		return static_cast<uint16>((channel >= 3 ? 0x100 : 0x000) + base + (channel % 3));
	}

	static uint16 OperatorRegister(const Chip &chip, uint8 channel, size_t op, size_t reg)
	{
		if(chip.isOPM)
			return static_cast<uint16>(0x40 + reg * 0x20 + OPMOperatorOffset[op] + channel);
		return static_cast<uint16>((channel >= 3 ? 0x100 : 0x000) + 0x30 + reg * 0x10 + OPN2OperatorOffset[op] + (channel % 3));
	}

	// Ordinary YM/Furnace patches retain their tracker TL-step volume law.
	// Converted OPL patches instead carry their source TL and operator mapping;
	// WriteLevels preserves OPL's TL-dependent control response for those only.
	static uint8 CalcLevel(uint8 baseLevel, uint8 vol)
	{
		baseLevel &= MaxLevel;
		if(vol >= 63)
			return baseLevel;
		const int missing = 63 - static_cast<int>(vol);
		return static_cast<uint8>(std::min<int>(MaxLevel, baseLevel + missing));
	}

	void InitChip(Chip &chip, size_t type)
	{
		const bool useOPM = type >= 1;
		chip.isOPM = useOPM;
		chip.isOPZ = type == 2;
		// Очерёдность отнятия голосов сбрасывается вместе с первым чипом типа,
		// как раньше сбрасывался счётчик внутри чипа: иначе после перемотки
		// ноты попадали бы в другие голоса, чем при игре с начала.
		if(&chip == &m_chips[type * MaxChipsPerType])
			m_nextSteal[type] = 0;
		if(chip.isOPZ)
		{
			// Тактовая частота YM2414 — как у YM2151 (так считает и Furnace).
			if(!chip.opz)
				chip.opz = std::make_unique<ymfm::ym2414>(chip.host);
			chip.opz->reset();
			chip.rate = chip.opz->sample_rate(OPMClock);
		} else if(useOPM)
		{
			if(!chip.opm)
				chip.opm = std::make_unique<ymfm::ym2151>(chip.host);
			chip.opm->reset();
			chip.rate = chip.opm->sample_rate(OPMClock);
		} else
		{
			if(!chip.opn)
				chip.opn = std::make_unique<ymfm::ym3438>(chip.host);
			chip.opn->reset();
			chip.rate = chip.opn->sample_rate(OPN2Clock);
		}
		chip.phase = 0;
		chip.clockStale = false;
		chip.settle = false;
		chip.previous.fill(0.0);
		chip.current.fill(0.0);
		chip.dc.fill(!useOPM && m_dac == FMDac::YM2612 ? 6 * DacIdle : 0.0);
		for(auto &lane : chip.lanes)
			lane.Reset();
		chip.routes.clear();
		// One-pole high pass at a fixed audio frequency, derived from the rate the chip is
		// actually clocked at rather than a hand-picked coefficient.
		constexpr double twoPi = 6.283185307179586;
		chip.dcCoef = chip.rate ? 1.0 - std::exp(-twoPi * DCCutoff / chip.rate) : 0.0;
		chip.next = 0;
		for(auto &slot : chip.slots)
			slot = Slot{};
		chip.ext = false;
		chip.extOwner.fill(CHANNELINDEX_INVALID);
		chip.extScope.fill(0);
		chip.extSample.fill(nullptr);
		chip.extVolume.fill(63);
		chip.extKeyDelay.fill(0);
		chip.extBlock.fill(0);
		chip.extPitch.fill(0.0);
		chip.extKeys = chip.extMuted = 0;
		chip.csmOwner = CHANNELINDEX_INVALID;
		chip.csmPeriod = chip.csmCount = 0;
		chip.lfoWave = 0;
		chip.noise = chip.noiseVoice = 0;
		chip.noiseOwner = CHANNELINDEX_INVALID;
		chip.noiseHeld = false;
		// LFO после сброса — как у Furnace: у YM2612 включён на самой медленной
		// скорости (0x22 = 8), у YM2151 глубины AM и PM на максимуме, скорость 0,
		// форма пила. Тогда инструмент с чувствительностью AMS/FMS качает
		// звук сразу, как и в Furnace.
		if(chip.isOPZ)
		{
			// Сброс YM2414, как у Furnace: режим OPZ, моно-бит, оба LFO стоят
			// с глубинами на максимуме.
			Write(chip, 0x15, 0x01);
			Write(chip, 0x0A, 0x04);
			Write(chip, 0x18, static_cast<uint8>(std::max<int16>(m_opmLfo, 0)));
			Write(chip, 0x16, 0x00);
			Write(chip, 0x19, 0x7F);
			Write(chip, 0x19, 0x80 | 0x7F);
			Write(chip, 0x17, 0x7F);
			Write(chip, 0x17, 0x80 | 0x7F);
			Write(chip, 0x1B, 0x00);
		} else if(useOPM)
		{
			// Furnace после сброса держит LFO YM2151 в сбросе (бит 1 регистра
			// 0x01): счётчик стоит на нуле, пока LFO не включат.
			Write(chip, 0x01, (m_opmLfo > 0) ? uint8(0x00) : uint8(0x02));
			Write(chip, 0x18, static_cast<uint8>(std::max<int16>(m_opmLfo, 0)));
			Write(chip, 0x19, 0x7F);
			Write(chip, 0x19, 0x80 | 0x7F);
			Write(chip, 0x1B, 0x00);
		} else
		{
			Write(chip, 0x22, m_lfoSpeed);
		}
		SyncClock(chip);
	}

	// Общий LFO чипа, если инструмент его задаёт.
	static void WriteChipLfo(Chip &chip, const FMLfo &lfo)
	{
		if(!(lfo[FMLfoFlags] & FMLfoSetChip))
			return;
		if(chip.isOPM)
		{
			Write(chip, 0x01, 0x00);
			Write(chip, 0x18, lfo[FMLfoRate]);
			Write(chip, 0x19, static_cast<uint8>(lfo[FMLfoAMD] & 0x7F));
			Write(chip, 0x19, static_cast<uint8>(0x80 | (lfo[FMLfoPMD] & 0x7F)));
			chip.lfoWave = static_cast<uint8>((chip.lfoWave & 0x0C) | (lfo[FMLfoWave] & 3));
			Write(chip, 0x1B, chip.lfoWave);
		} else
		{
			Write(chip, 0x22, static_cast<uint8>(0x08 | (lfo[FMLfoRate] & 7)));
		}
	}

	void WriteLinkedOPMLfo(Chip &chip, const FMLfo &lfo)
	{
		if(m_opmLfo >= 0)
			return; // An explicit YM2151 LFO command takes precedence.
		static constexpr uint8 Rates[8] = {195, 202, 204, 206, 208, 215, 252, 255};
		const bool enabled = !m_lfoRunning || (m_lfoSpeed & 8);
		const uint8 rate = m_lfoRunning ? Rates[m_lfoSpeed & 7] : ((lfo[FMLfoFlags] & FMLfoSetChip) ? lfo[FMLfoRate] : Rates[0]);
		Write(chip, 0x01, enabled ? uint8(0) : uint8(2));
		Write(chip, 0x18, rate);
		// One shared OPM depth range, with per-channel sensitivity. Vibrato
		// uses full PMD; AMD=16 approximates the YM2612's upper AM levels.
		Write(chip, 0x19, static_cast<uint8>(lfo[FMLfoAMD] & 127));
		Write(chip, 0x19, static_cast<uint8>(0x80 | (lfo[FMLfoPMD] & 127)));
		chip.lfoWave = static_cast<uint8>((chip.lfoWave & 0x0C) | (lfo[FMLfoWave] & 3));
		Write(chip, 0x1B, chip.lfoWave);
	}

	Slot *Find(CHANNELINDEX channel, Chip **owner = nullptr, uint8 *index = nullptr)
	{
		for(auto &chip : m_chips)
		{
			if(!chip.Exists())
				continue;
			for(uint8 i = 0; i < chip.NumChannels(); i++)
			{
				if(chip.slots[i].channel != channel)
					continue;
				if(owner)
					*owner = &chip;
				if(index)
					*index = i;
				return &chip.slots[i];
			}
		}
		return nullptr;
	}

	// Оператор расширенного третьего канала, которым владеет канал трекера.
	Chip *FindExt(CHANNELINDEX channel, uint8 &op)
	{
		Chip &chip = m_chips[0];
		if(!chip.Exists() || !chip.ext || channel == CHANNELINDEX_INVALID)
			return nullptr;
		for(uint8 i = 0; i < 4; i++)
		{
			if(chip.extOwner[i] == channel)
			{
				op = i;
				return &chip;
			}
		}
		return nullptr;
	}

	static void WriteExtKeys(Chip &chip)
	{
		// Пока идёт CSM, ключи обращены, как у Furnace: снятый ключ взводит таймер.
		Write(chip, 0x28, static_cast<uint8>(((chip.csmPeriod ? chip.extKeys ^ 0x0F : chip.extKeys) << 4) | ExtSlot));
	}

	// Канал таймера CSM. Период — высота ноты, от 1 до 1024 отсчётов чипа.
	Chip *FindCSM(CHANNELINDEX channel)
	{
		Chip &chip = m_chips[0];
		return (chip.Exists() && channel != CHANNELINDEX_INVALID && chip.csmOwner == channel) ? &chip : nullptr;
	}

	static void RunCSM(Chip &chip, uint32 period)
	{
		const bool toggled = (period != 0) != (chip.csmPeriod != 0);
		chip.csmPeriod = static_cast<uint16>(period);
		if(!toggled)
			return;
		chip.csmCount = 0;
		if(chip.ext)
			WriteExtKeys(chip);
	}

	void ReleaseCSM(CHANNELINDEX channel)
	{
		if(Chip *chip = FindCSM(channel))
		{
			RunCSM(*chip, 0);
			chip->csmOwner = CHANNELINDEX_INVALID;
		}
	}

	static void ClockCSM(Chip &chip)
	{
		if(!chip.csmPeriod || !chip.ext)
			return;
		if(++chip.csmCount >= chip.csmPeriod)
		{
			chip.csmCount = 0;
			chip.opn->csm_key(true);
		} else if(chip.csmCount == 1)
		{
			chip.opn->csm_key(false);
		}
	}

	// Ключ одного оператора; постановка — с той же задержкой в отсчёт, что у голоса.
	void ExtKey(Chip &chip, uint8 op, bool on)
	{
		const uint8 bit = static_cast<uint8>(1u << op);
		if(!on)
		{
			chip.extKeyDelay[op] = 0;
			if(chip.extKeys & bit)
			{
				chip.extKeys &= ~bit;
				WriteExtKeys(chip);
			}
			return;
		}
		if((chip.extKeys & bit) || chip.extKeyDelay[op])
			return;
		chip.extKeyDelay[op] = 1;
		chip.extStrike[op] = ++m_strikes;
		chip.keyPending = true;
	}

	// Канал отдаёт свой оператор. Когда операторов не осталось, голос 2
	// возвращается в общий пул, а чип — в обычный режим.
	void ReleaseExt(CHANNELINDEX channel)
	{
		uint8 op = 0;
		Chip *chip = FindExt(channel, op);
		if(!chip)
			return;
		ExtKey(*chip, op, false);
		chip->extOwner[op] = CHANNELINDEX_INVALID;
		chip->extSample[op] = nullptr;
		chip->extVolume[op] = chip->extFade[op] = 0;
		WriteLevels(*chip, ExtSlot);
		for(const auto owner : chip->extOwner)
		{
			if(owner != CHANNELINDEX_INVALID)
				return;
		}
		chip->ext = false;
		chip->extKeys = 0;
		chip->extKeyDelay.fill(0);
		WriteExtKeys(*chip);
		Write(*chip, 0x27, 0x00);
		chip->slots[ExtSlot] = Slot{};
		chip->extVolume.fill(63);
	}

	static void WriteKey(Chip &chip, uint8 channel, bool on)
	{
		const uint8 mask = on ? chip.slots[channel].keyMask : uint8(0);
		if(chip.isOPM)
			Write(chip, 0x08, static_cast<uint8>((mask << 3) | channel));
		else
			Write(chip, 0x28, static_cast<uint8>((mask << 4) | (channel < 3 ? channel : (channel - 3) + 4)));
	}

	// Ключ голоса, который ждал своего отсчёта (keyOnDelay).
	static void StrikeKey(Chip &chip, uint8 channel)
	{
		if(chip.slots[channel].hardReset)
		{
			for(size_t op = 0; op < 4; op++)
				WriteOperator(chip, channel, op, 5);
		}
		WriteKey(chip, channel, true);
		chip.slots[channel].keyed = true;
		chip.slots[channel].hasPlayed = true;
	}

	// Постоянная составляющая чипа, голоса которого звучат не с начала нот: среднее за
	// ближайшие 40 мс, generate считает один отсчёт. Иначе фильтр вычитал бы её столько
	// же, и старт был бы с толчком. Сам чип остаётся на том же месте.
	template<typename F>
	static void Settle(Chip &chip, F &&generate)
	{
		std::vector<uint8_t> buffer;
		const auto state = [&](bool saving)
		{
			ymfm::ymfm_saved_state saved(buffer, saving);
			if(chip.opz)
				chip.opz->save_restore(saved);
			else if(chip.opm)
				chip.opm->save_restore(saved);
			else
				chip.opn->save_restore(saved);
		};
		state(true);
		chip.dc.fill(0.0);
		for(auto &out : chip.routes)
			out.dc.fill(0.0);
		const uint32 count = chip.rate / 25;
		double weights = 0.0;
		for(uint32 i = 0; i < count; i++)
			weights += (i + 1.0) * (count - i);
		for(uint32 i = 0; i < count; i++)
		{
			const std::array<double, 2> raw = generate();
			const double weight = (i + 1.0) * (count - i) / weights;  // Края глуше: периодов не целое число
			for(size_t ch = 0; ch < 2; ch++)
			{
				chip.dc[ch] += raw[ch] * weight;
				for(auto &out : chip.routes)
					out.dc[ch] += out.raw[ch] * weight;
			}
		}
		state(false);
	}

	// Выходы голоса: бит 1 — левый, бит 0 — правый.
	static uint8 PanMask(const Slot &slot)
	{
		if(slot.macroPan >= 0)
			return static_cast<uint8>(slot.macroPan);
		return slot.panning < 0 ? uint8(2) : slot.panning > 0 ? uint8(1) : uint8(3);
	}

	void KeyOn(Chip &chip, uint8 channel, bool on)
	{
		Slot &slot = chip.slots[channel];
		if(!on)
		{
			slot.keyOnDelay = 0;
			if(!slot.keyed)
				return;
			WriteKey(chip, channel, false);
			slot.keyed = false;
			return;
		}
		if(slot.keyed || slot.keyOnDelay)
			return;
		// Ключ ставится не сразу, а после того как чип отработает хотя бы один
		// свой отсчёт со снятым ключом. На смене ноты микшер присылает снятие и
		// постановку в одном тике, то есть до того как чип успеет тактироваться,
		// и генератор огибающей перехода не видит: нота тянется дальше вместо
		// того чтобы начаться заново. Пока у каждого голоса был свой экземпляр
		// чипа, это получалось само, потому что выделение голоса сбрасывало весь
		// чип; у общего экземпляра так делать нельзя.
		// hasPlayed ставится только когда ключ действительно записан, в Mix.
		// Иначе голос, который уже занят под ноту этого тика, но ещё не запущен,
		// выглядит освободившимся, и соседний канал его отбирает: в аккорде
		// часть нот просто пропадает.
		slot.keyOnDelay = 1;
		if(slot.hardReset)
		{
			// Как у Furnace: самое быстрое затухание, пауза, потом свои значения и ключ.
			for(size_t op = 0; op < 4; op++)
				Write(chip, OperatorRegister(chip, channel, op, 5), 0x0F);
			// Паузы хватает, чтобы стих и громкий голос: иначе медленная атака пойдёт с его остатка.
			// Песни до выпуска 2.0 включительно сделаны с короткой, см. CSoundFile::m_fmLongReset.
			slot.keyOnDelay = !m_longReset ? 6 : chip.isOPM ? 250 : 121;
		}
		slot.strike = ++m_strikes;
		chip.keyPending = true;
	}

	// Algorithm, feedback and the output enable bits share one register on the YM2151,
	// so panning and the algorithm are always written together.
	void WriteAlgorithmAndPanning(Chip &chip, uint8 channel)
	{
		const Slot &slot = chip.slots[channel];
		const uint8 algorithmFeedback = slot.patch[0] & 0x3F;
		if(chip.isOPZ)
		{
			// YM2414: бит 7 регистра 0x20 — правый выход, бит 0 регистра KF
			// (0x30) — «оба»; без обоих звучит левый. Бит 6 занимать нельзя.
			// Заглушённый голос молчит через уровни операторов.
			Write(chip, ChannelRegister(chip, channel, 0x20), static_cast<uint8>(algorithmFeedback | ((PanMask(slot) & 1) ? 0x80 : 0x00)));
			Write(chip, ChannelRegister(chip, channel, 0x30), OPZKeyFraction(slot, slot.opzKf));
			Write(chip, ChannelRegister(chip, channel, 0x38), static_cast<uint8>(((slot.lfo[FMLfoFMS] & 7) << 4) | (slot.lfo[FMLfoAMS] & 3)));
		} else if(chip.isOPM)
		{
			const uint8 pan = PanMask(slot);
			const uint8 outputs = slot.muted ? uint8(0) : static_cast<uint8>(((pan & 2) << 5) | ((pan & 1) << 7));
			Write(chip, ChannelRegister(chip, channel, 0x20), static_cast<uint8>(algorithmFeedback | outputs));
			// Чувствительность канала к LFO: PMS в битах 4-6, AMS в битах 0-1.
			Write(chip, ChannelRegister(chip, channel, 0x38), static_cast<uint8>(((slot.lfo[FMLfoFMS] & 7) << 4) | (slot.lfo[FMLfoAMS] & 3)));
		} else
		{
			const uint8 outputs = slot.muted ? uint8(0) : static_cast<uint8>(PanMask(slot) << 6);
			Write(chip, ChannelRegister(chip, channel, 0xB0), algorithmFeedback);
			// Тот же регистр, что панорама: AMS в битах 4-5, FMS в битах 0-2.
			Write(chip, ChannelRegister(chip, channel, 0xB4), static_cast<uint8>(outputs | ((slot.lfo[FMLfoAMS] & 3) << 4) | (slot.lfo[FMLfoFMS] & 7)));
		}
	}

	static uint8 OPZKeyFraction(const Slot &slot, uint8 kf)
	{
		const uint8 pan = PanMask(slot);
		return static_cast<uint8>((kf & 0xFC) | ((pan == 0 || pan == 3) ? 1 : 0));
	}

	// The original OPL channel frequency sets KSL, not an operator harmonic.
	static std::array<uint8, 4> CalcOplKsl(const FMOplKsl &ksl, uint32 milliHertz)
	{
		std::array<uint8, 4> attenuation{};
		if(!milliHertz || !HasOplKsl(ksl))
			return attenuation;
		const uint32 scale = uint32(1) << ksl[4];
		const uint32 frequency = static_cast<uint32>((static_cast<uint64>(milliHertz) + scale / 2) / scale);
		for(size_t op = 0; op < 4; op++)
			attenuation[op] = OplKslAttenuation(ksl[op], frequency);
		return attenuation;
	}

	void WriteLevels(Chip &chip, uint8 channel)
	{
		const Slot &slot = chip.slots[channel];
		const uint8 algorithm = slot.patch[0] & 0x07;
		if(chip.ext && channel == ExtSlot)
		{
			// Как у Furnace: громкость канала оператора правит уровень только
			// своего оператора, будь он несущим или модулятором.
			for(size_t op = 0; op < 4; op++)
			{
				const uint8 baseLevel = slot.patch[1 + op * 7 + LevelRegister] & MaxLevel;
				const bool silent = (chip.extMuted & (1u << op)) || (slot.opMute & (1u << op));
				const auto *sample = chip.extSample[op];
				const uint8 flags = sample ? sample->fmLfo[FMLfoFlags] : 0;
				const uint8 volume = chip.extVolume[op];
				uint8 level;
				if(silent)
					level = MaxLevel;
				else if(!(flags & FMLfoExt3FullVolume))
					level = CalcLevel(baseLevel, volume);
				else if(flags & FMLfoExt3LinearVolume)
					level = MaxLevel - ((MaxLevel - baseLevel) * volume + ((flags & FMLfoExt3CeilVolume) ? MaxLevel - 1 : 0)) / MaxLevel;
				else
					level = std::min<int>(MaxLevel, baseLevel + MaxLevel - volume);
				level = static_cast<uint8>(std::min<int>(MaxLevel, level + chip.extFade[op]));
				Write(chip, OperatorRegister(chip, channel, op, LevelRegister), level);
			}
			return;
		}
		for(size_t op = 0; op < 4; op++)
		{
			const uint8 baseLevel = slot.patch[1 + op * 7 + LevelRegister] & MaxLevel;
			const bool carrier = (CarrierMask[algorithm] & (1u << op)) != 0;
			const uint8 lfoFlags = slot.lfo[FMLfoFlags];
			int level = (carrier && IsFMLinearVolume(lfoFlags))
				? MaxLevel - ((MaxLevel - baseLevel) * slot.volume + ((lfoFlags & FMLfoCeilVolume) ? MaxLevel - 1 : 0)) / MaxLevel
				: CalcLevel(baseLevel, carrier ? slot.volume : slot.modVolume);
			if(carrier && IsFMSumVolume(lfoFlags))
				level = slot.volume ? std::min<int>(MaxLevel, level + slot.loss) : MaxLevel;
			if(HasOplVolume(slot.oplVolume) && slot.oplVolume[op + 1] <= 63)
			{
				const int originalTL = slot.oplVolume[op + 1];
				const bool sourceMod = (slot.oplVolume[0] & (1u << op)) != 0;
				const uint8 volume = sourceMod ? slot.modVolume : slot.volume;
				// У модулятора громкость — это cutoff, он всегда по закону OPL.
				const bool logVolume = (slot.oplVolume[0] & FMOplVolumeLog) && (!sourceMod || (slot.oplVolume[0] & 0x10));
				const int scaledTL = logVolume ? originalTL + 63 - std::min<int>(volume, 63) : volume >= 63 ? originalTL : 63 - ((63 - originalTL) * (volume ? volume + 1 : 0)) / 64;
				level = baseLevel + scaledTL - originalTL;
			} else if(HasOplVolume(slot.oplVolume) && !carrier)
			{
				// Модулятор, собранный из несущей OPL: cutoff на неё не действует.
				level = baseLevel;
			}
			if(HasOplKsl(slot.oplKsl) && slot.oplKsl[op])
			{
				const int quarterSteps = level * 4 + OplKslOffset(slot.oplKsl, op) + slot.kslAttenuation[op];
				level = (std::max(0, quarterSteps) + 2) / 4;
			}
			if(carrier)
				level = slot.macroVolume ? level + MaxLevel - slot.macroVolume : MaxLevel;
			if(carrier && slot.fade)
				level = std::max(0, level) + slot.fade;
			// Оператор, заглушённый в редакторе для прослушивания, молчит и не модулирует.
			level = (slot.muted || (slot.opMute & (1u << op))) ? MaxLevel : std::clamp<int>(level, 0, MaxLevel);
			Write(chip, OperatorRegister(chip, channel, op, LevelRegister), static_cast<uint8>(level));
		}
	}

	static void WriteOperator(Chip &chip, uint8 channel, size_t op, size_t reg)
	{
		// У YM2414 бит 5 регистра KS/AR — фиксированная частота оператора.
		const uint8 mask = (chip.isOPZ && reg == 2) ? uint8(0xFF) : chip.isOPM ? OPMRegisterMask[reg] : OPN2RegisterMask[reg];
		Write(chip, OperatorRegister(chip, channel, op, reg), chip.slots[channel].patch[1 + op * 7 + reg] & mask);
	}

	static void WriteOPZWave(Chip &chip, uint8 channel, size_t op)
	{
		Write(chip, OperatorRegister(chip, channel, op, 0), static_cast<uint8>(0x80 | (chip.slots[channel].opz[op] & 0x7F)));
	}

	void WritePatch(Chip &chip, uint8 channel)
	{
		const Slot &slot = chip.slots[channel];
		const size_t registers = chip.isOPM ? std::size(OPMRegisterMask) : std::size(OPN2RegisterMask);
		for(size_t op = 0; op < 4; op++)
		{
			for(size_t reg = 0; reg < registers; reg++)
			{
				if(reg != LevelRegister)  // Written by WriteLevels, which folds in the channel volume
					WriteOperator(chip, channel, op, reg);
			}
			if(chip.isOPZ)
			{
				// Второй банк YM2414: запись в 0x40 с битом 7 — форма волны и
				// тонкий множитель, в 0xC0 с битом 5 — сдвиг огибающей и реверб.
				WriteOPZWave(chip, channel, op);
				Write(chip, OperatorRegister(chip, channel, op, 4), static_cast<uint8>(0x20 | (slot.opz[4 + op] & 0xC7)));
			}
		}
		WriteLevels(chip, channel);
		WriteAlgorithmAndPanning(chip, channel);
		if(chip.isOPZ && slot.trackMilliHertz)
			WriteOPZTrack(chip, channel, slot);
	}

	// Фиксированная частота оператора YM2414: диапазон и восемь бит частоты.
	static std::pair<int, int> OPZFixedFrequency(double hz)
	{
		int value = static_cast<int>(std::clamp(std::round(hz), 0.0, 65280.0));
		int range = 0;
		while(value > 0xFF)
		{
			value >>= 1;
			range++;
		}
		return range > 7 ? std::pair{7, 0xFF} : std::pair{range, value};
	}

	// YM2414: оператор с фиксированной частотой, идущий за нотой. Частота
	// в герцах (как у Furnace: calcFreq с делителем 32 и toFreq) раскладывается
	// на диапазон (поле DT), старшие 4 бита (MUL) и тонкий множитель.
	void WriteOPZTrack(Chip &chip, uint8 channel, const Slot &slot)
	{
		for(size_t op = 0; op < 4; op++)
		{
			const uint8 mode = slot.opzTrack[op * 4];
			if(mode == OPZTrackOff || !(slot.patch[1 + op * 7 + 2] & 0x20))
				continue;
			const int8 note = static_cast<int8>(slot.opzTrack[op * 4 + 1]);
			const int16 pitch = static_cast<int16>(slot.opzTrack[op * 4 + 2] | (slot.opzTrack[op * 4 + 3] << 8));
			double hz;
			if(mode == OPZTrackFixedNote)
				hz = 440.0 * std::pow(2.0, (note - 57) / 12.0 + pitch / 1536.0);
			else if(slot.trackMilliHertz)
				hz = slot.trackMilliHertz / 1000.0 * std::pow(2.0, (note * 128 + pitch) / 1536.0);
			else
				continue;
			const auto [range, value] = OPZFixedFrequency(hz);
			Write(chip, OperatorRegister(chip, channel, op, 0), static_cast<uint8>((range << 4) | (value >> 4)));
			Write(chip, OperatorRegister(chip, channel, op, 0), static_cast<uint8>(0x80 | (slot.opz[op] & 0x70) | (value & 0x0F)));
		}
	}

public:
	explicit OPN2(uint32 rate, uint64 songFrames = 0) : m_songFrames{songFrames}, m_rate{rate} {}
	void SetSampleRate(uint32 rate) { m_rate = rate; }

	bool HasChannel(CHANNELINDEX channel) const
	{
		for(const auto &chip : m_chips)
		{
			if(!chip.Exists())
				continue;
			for(uint8 i = 0; i < chip.NumChannels(); i++)
				if(chip.slots[i].channel == channel)
					return true;
			if(chip.ext && std::find(chip.extOwner.begin(), chip.extOwner.end(), channel) != chip.extOwner.end())
				return true;
		}
		return false;
	}

	// Где сейчас огибающие операторов канала — для редактора.
	void GetOperatorStates(CHANNELINDEX channel, FMOperatorStates &states) const
	{
		for(const auto &chip : m_chips)
		{
			if(!chip.Exists())
				continue;
			const auto merge = [&](uint8 voice, uint8 op, uint32 strike)
			{
				const auto read = [&](auto &engine)
				{
					const auto *source = engine.debug_channel(voice)->debug_operator(op);
					FMOperatorState state;
					state.strike = strike;
					state.envelope = std::min<uint16>(source->debug_eg_attenuation(), FMOperatorState::Silence);
					switch(source->debug_eg_state())
					{
					case ymfm::EG_ATTACK: state.stage = FMOperatorState::Attack; break;
					case ymfm::EG_DECAY: state.stage = FMOperatorState::Decay; break;
					case ymfm::EG_SUSTAIN: state.stage = FMOperatorState::Sustain; break;
					default: state.stage = state.envelope < FMOperatorState::Silence ? FMOperatorState::Release : FMOperatorState::Idle; break;
					}
					// SSG-EG переворачивает огибающую; общий уровень чипа уже с громкостью канала.
					const int envelope = source->debug_ssg_inverted() ? ((0x200 - state.envelope) & 0x3FF) : state.envelope;
					state.SetLoudness(envelope + static_cast<int>(engine.debug_operator_level(voice, op)));
					states[op].Merge(state);
				};
				if(chip.opz)
					read(*chip.opz->debug_engine());
				else if(chip.opm)
					read(*chip.opm->debug_engine());
				else
					read(*chip.opn->debug_engine());
			};
			for(uint8 voice = 0; voice < chip.NumChannels(); voice++)
			{
				for(uint8 op = 0; op < 4 && chip.slots[voice].channel == channel; op++)
					merge(voice, op, chip.slots[voice].strike);
			}
			for(uint8 op = 0; op < 4 && chip.ext; op++)
			{
				if(chip.extOwner[op] == channel)
					merge(ExtSlot, op, chip.extStrike[op]);
			}
		}
	}

	const std::array<uint32, ChipTypes> &GetVoiceSteals() const { return m_voiceSteals; }

	void Reset()
	{
		m_voiceSteals.fill(0);
		m_lfoSpeed = 0x08;
		m_lfoRunning = false;
		m_opmLfo = -1;
		m_pendingNoise.clear();
		m_songFrames = 0;
		for(auto &chip : m_chips)
		{
			if(chip.Exists())
				InitChip(chip, chip.Type());
		}
	}

	// Наименьший F-number ноты YM2612: нота пишется в [порог, 2 * порог).
	void SetFnumFloor(uint16 floor)
	{
		m_fnumFloor = std::clamp<uint16>(floor, MinFnumFloor, DefaultFnumFloor);
	}

	// Выход YM2612. Ступенька ЦАП даёт и молчащим голосам постоянную составляющую,
	// поэтому при смене выхода её среднее отмеряется заново.
	void SetLongReset(bool longReset)
	{
		m_longReset = longReset;
	}

	void SetDac(FMDac dac)
	{
		if(m_dac == dac)
			return;
		m_dac = dac;
		for(auto &chip : m_chips)
		{
			if(chip.Exists() && !chip.isOPM)
				chip.settle = true;
		}
	}

	// Число YM2414 пока идёт за числом YM2151: своего поля в песне у него нет.
	void SetChipCount(bool opm, uint8 count)
	{
		m_chipCount[opm ? 1 : 0] = std::clamp<uint8>(count, 1, MaxChipsPerType);
		if(opm)
			m_chipCount[2] = m_chipCount[1];
	}

	void Patch(CHANNELINDEX channel, const ModSample &sample)
	{
		const auto &patch = sample.opn2;
		const auto &lfo = sample.fmLfo;
		const auto &oplVolume = sample.fmOplVolume;
		const auto &oplKsl = sample.fmOplKsl;
		const bool useOPM = sample.isOPM;
		const uint8 opMute = sample.fmOpMute;
		const uint8 extOp = static_cast<uint8>((lfo[FMLfoFlags] & FMLfoExt3Mask) >> FMLfoExt3Shift);
		if(!useOPM && extOp >= 1 && extOp <= 4)
		{
			ReleaseCSM(channel);
			PatchExt(channel, static_cast<uint8>(extOp - 1), sample);
			return;
		}
		ReleaseExt(channel);
		if(!useOPM && extOp == FMLfoExt3CSM)
		{
			if(Find(channel))
				NoteCut(channel, true);
			if(!m_chips[0].Exists())
				InitChip(m_chips[0], 0);
			if(m_chips[0].csmOwner != channel)
				RunCSM(m_chips[0], 0);
			m_chips[0].csmOwner = channel;
			return;
		}
		ReleaseCSM(channel);
		const size_t type = TypeOf(sample);
		const size_t base = type * MaxChipsPerType;
		const uint8 chips = m_chipCount[type];
		const uint8 perChip = useOPM ? OPMChannels : OPN2Channels;

		Chip *target = nullptr;
		uint8 found = 0;
		// Канал уже звучит на чипе этого типа — там и остаётся. Канал,
		// переходящий на чип другого типа, сначала освобождает старый голос.
		Chip *previousChip = nullptr;
		uint8 previousIndex = 0;
		if(Find(channel, &previousChip, &previousIndex))
		{
			if(previousChip->Type() == type)
			{
				target = previousChip;
				found = previousIndex;
			} else
			{
				NoteCut(channel, true);
			}
		}
		// Голос ищется по всем включённым чипам этого типа.
		const auto pick = [&](auto &&suits)
		{
			for(uint8 c = 0; c < chips && target == nullptr; c++)
			{
				Chip &chip = m_chips[base + c];
				for(uint8 i = 0; i < perChip; i++)
				{
					if(chip.ext && i == ExtSlot)
						continue;
					if(suits(chip, chip.slots[i]))
					{
						target = &chip;
						found = i;
						return;
					}
				}
			}
		};
		// Notes starting on the same tick are assigned before any of them are keyed on,
		// so keep their reservations while there are unused channels left.
		if(target == nullptr)
			pick([](const Chip &, const Slot &slot) { return slot.channel == CHANNELINDEX_INVALID; });
		// Голос с ожидающим ключом занят нотой этого тика, отбирать его
		// нельзя: иначе в аккорде часть нот пропадёт.
		if(target == nullptr)
			pick([](const Chip &chip, const Slot &slot) { return chip.Exists() && !slot.keyed && slot.hasPlayed && !slot.keyOnDelay; });
		if(target == nullptr)
		{
			// Only forced replacement counts: released/free voices are handled above.
			if(m_voiceSteals[type] != uint32_max)
				m_voiceSteals[type]++;
			const size_t voices = static_cast<size_t>(chips) * perChip;
			size_t n = m_nextSteal[type] % voices;
			// Голос расширенного канала не отбирается.
			if(m_chips[base + n / perChip].ext && n % perChip == ExtSlot)
				n = (n + 1) % voices;
			m_nextSteal[type] = (n + 1) % voices;
			target = &m_chips[base + n / perChip];
			found = static_cast<uint8>(n % perChip);
		}
		Chip &chip = *target;
		if(!chip.Exists())
			InitChip(chip, type);

		Slot &slot = chip.slots[found];
		if(slot.channel != channel)
		{
			KeyOn(chip, found, false);
			// Уровни операторов принадлежат каналу, а не голосу: если голос
			// возвращается к тому же каналу, правки эффектами 12xx-15xx
			// остаются в силе.
			const Slot kept = slot;
			slot = Slot{};
			slot.channel = slot.lastChannel = channel;
			if(kept.lastChannel == channel)
			{
				slot.source = kept.source;
				slot.oplVolume = kept.oplVolume;
				slot.oplKsl = kept.oplKsl;
				slot.levels = kept.levels;
				slot.macroPan = kept.macroPan;
				slot.hardReset = kept.hardReset;
				if(kept.macroSample == &sample)
				{
					slot.macroSample = kept.macroSample;
					slot.sourceOpz = kept.sourceOpz;
					slot.sourceLfo = kept.sourceLfo;
					slot.patch = kept.patch;
					slot.lfo = kept.lfo;
					slot.opz = kept.opz;
					slot.keyMask = kept.keyMask;
					slot.edited = kept.edited;
				}
			}
			BindNoise(chip, found, channel);
		}
		slot.lastChannel = channel;
		const bool sourceChanged = slot.source != patch || slot.oplVolume != oplVolume || slot.oplKsl != oplKsl;
		slot.opMute = opMute;
		slot.opzTrack = sample.isOPZ ? sample.opzTrack : OPZTrack{};
		if(sample.isOPZ && sample.fmMacroSet)
		{
			// Высоту этих операторов ведут макросы.
			for(const auto &macro : sample.fmMacroSet->macros)
			{
				const uint8 what = macro.target % FMMacro::OperatorStep;
				if(macro.target >= FMMacro::OperatorBase && (what == FMMacro::OpArpeggio || what == FMMacro::OpPitch))
					slot.opzTrack[(macro.target - FMMacro::OperatorBase) / FMMacro::OperatorStep * 4] = OPZTrackOff;
			}
		}
		// Как у Furnace: что записали макросы, держится в канале, пока он не
		// сменит инструмент, — новая нота инструмент не перечитывает.
		if(sourceChanged || (!sample.fmMacroSet && !slot.edited) || slot.macroSample != &sample || slot.sourceOpz != sample.opz || slot.sourceLfo != lfo)
		{
			slot.opz = slot.sourceOpz = sample.opz;
			slot.patch = patch;
			slot.lfo = slot.sourceLfo = lfo;
			slot.keyMask = 0x0F;
			slot.macroSample = &sample;
			slot.macroVolume = MaxLevel;
			slot.edited = false;
		}
		slot.oplVolume = oplVolume;
		slot.oplKsl = oplKsl;
		slot.kslAttenuation = CalcOplKsl(oplKsl, slot.milliHertz);
		slot.modVolume = HasOplVolume(oplVolume) && (oplVolume[0] & 0x10) ? slot.volume : 63;
		// LFO YM2612, который песня ведёт командами `>xx`, инструменту не
		// принадлежит: иначе нота включала LFO посреди паузы и тут же снимала
		// перезапуск, поставленный в том же тике (Thunder Force IV).
		if(chip.isOPM && (lfo[FMLfoFlags] & FMLfoFollowOPN2))
			WriteLinkedOPMLfo(chip, lfo);
		else if(chip.isOPM ? m_opmLfo < 0 : !m_lfoRunning)
			WriteChipLfo(chip, lfo);
		if(sourceChanged)
		{
			// Инструмент сменился: правки уровней к нему не относятся.
			slot.source = patch;
			slot.levels.fill(-1);
		} else
		{
			for(uint8 op = 0; op < 4; op++)
			{
				if(slot.levels[op] >= 0)
					slot.patch[1 + op * 7 + LevelRegister] = static_cast<uint8>(slot.levels[op]);
			}
		}
		WritePatch(chip, found);
	}

	// Инструмент на канале оператора расширенного третьего канала, как в
	// системе Genesis Extended у Furnace: алгоритм берётся у любого оператора,
	// обратная связь — у первого, регистры — только своего оператора.
	void PatchExt(CHANNELINDEX channel, uint8 op, const ModSample &sample)
	{
		const auto &patch = sample.opn2;
		const auto &lfo = sample.fmLfo;
		if(Find(channel))
			NoteCut(channel, true);
		uint8 owned = 0;
		if(FindExt(channel, owned) && owned != op)
			ReleaseExt(channel);
		Chip &chip = m_chips[0];
		if(!chip.Exists())
			InitChip(chip, 0);
		Slot &slot = chip.slots[ExtSlot];
		if(!chip.ext)
		{
			if(slot.channel != CHANNELINDEX_INVALID)
				KeyOn(chip, ExtSlot, false);
			slot = Slot{};
			slot.channel = slot.lastChannel = ExtVoice;
			slot.hasPlayed = true;
			slot.source = slot.patch = patch;
			chip.ext = true;
			chip.extKeys = 0;
			chip.extKeyDelay.fill(0);
			chip.extVolume.fill(63);
			Write(chip, 0x27, 0x40);
		}
		const CHANNELINDEX previous = chip.extOwner[op];
		if(previous != channel)
		{
			ExtKey(chip, op, false);
			chip.extVolume[op] = (lfo[FMLfoFlags] & FMLfoExt3FullVolume) ? 127 : 63;
			chip.extMuted &= ~static_cast<uint8>(1u << op);
			chip.extScope[op] = 0;
		}
		chip.extOwner[op] = channel;
		const bool instrumentChanged = chip.extSample[op] != &sample;
		chip.extSample[op] = &sample;
		const size_t offset = 1 + op * 7;
		if(instrumentChanged || slot.source[offset + LevelRegister] != patch[offset + LevelRegister])
			slot.levels[op] = -1;
		slot.patch[0] = (op == 0) ? patch[0] : static_cast<uint8>((slot.patch[0] & 0x38) | (patch[0] & 0x07));
		const uint8 decay = slot.patch[offset + DecayRegister];
		const uint8 decay2 = slot.patch[offset + DecayRegister + 1];
		std::copy_n(patch.begin() + offset, 7, slot.source.begin() + offset);
		std::copy_n(patch.begin() + offset, 7, slot.patch.begin() + offset);
		if(!instrumentChanged)
		{
			slot.patch[offset + DecayRegister] = decay;
			slot.patch[offset + DecayRegister + 1] = decay2;
		}
		if(slot.levels[op] >= 0)
			slot.patch[offset + LevelRegister] = static_cast<uint8>(slot.levels[op]);
		slot.opMute = static_cast<uint8>((slot.opMute & ~(1u << op)) | (sample.fmOpMute & (1u << op)));
		if(instrumentChanged)
		{
			slot.lfo = lfo;
			slot.extDepthOverridden = false;
		}
		if(!m_lfoRunning)
			WriteChipLfo(chip, lfo);
		WritePatch(chip, ExtSlot);
	}

	bool HasExtEffects(CHANNELINDEX channel)
	{
		uint8 owner = 0;
		if(const Chip *chip = FindExt(channel, owner))
		{
			const Slot &slot = chip->slots[ExtSlot];
			if(slot.extDepthOverridden || std::any_of(slot.levels.begin(), slot.levels.end(), [](int16 level) { return level >= 0; }))
				return true;
			for(size_t op = 0; op < 4; ++op)
			{
				const auto offset = 1 + op * 7 + DecayRegister;
				if(slot.patch[offset] != slot.source[offset] || slot.patch[offset + 1] != slot.source[offset + 1])
					return true;
			}
		}
		return false;
	}

	void ExtOperatorDecay(CHANNELINDEX channel, uint8 target, uint8 rate, bool second)
	{
		uint8 owner = 0;
		Chip *chip = FindExt(channel, owner);
		if(!chip || target > 4)
			return;
		Slot &slot = chip->slots[ExtSlot];
		const size_t reg = DecayRegister + second;
		for(size_t op = 0; op < 4; ++op)
		{
			if(target != 4 && target != op)
				continue;
			auto &value = slot.patch[1 + op * 7 + reg];
			value = (value & 0x80) | (rate & 31);
			Write(*chip, OperatorRegister(*chip, ExtSlot, op, reg), value);
		}
	}

	// Furnace commands 12xx to 15xx set the level of a single operator.
	void OperatorLevel(CHANNELINDEX channel, uint8 op, uint8 level)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		if(op >= 4)
			return;
		Slot *slot = Find(channel, &chip, &index);
		uint8 owner = 0;
		if(!slot && (chip = FindExt(channel, owner)))
		{
			index = ExtSlot;
			slot = &chip->slots[index];
		}
		if(slot)
		{
			slot->patch[1 + op * 7 + LevelRegister] = level & MaxLevel;
			slot->levels[op] = static_cast<int16>(level & MaxLevel);
			WriteLevels(*chip, index);
		}
	}

	// Глубина LFO канала посреди ноты: тремоло в старшей цифре, вибрато в
	// младшей. Следующая нота снова берёт её из инструмента.
	void LfoDepth(CHANNELINDEX channel, uint8 depth)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		Slot *slot = Find(channel, &chip, &index);
		uint8 owner = 0;
		if(!slot && (chip = FindExt(channel, owner)))
		{
			index = ExtSlot;
			slot = &chip->slots[index];
		}
		if(slot)
		{
			const auto oldLfo = slot->lfo;
			if(!(depth & FMLfoKeepAMS))
				slot->lfo[FMLfoAMS] = (depth >> 4) & 3;
			static constexpr uint8 LinkedPMS[8] = {0, 1, 1, 2, 2, 3, 4, 5};
			if(!(depth & FMLfoKeepFMS))
				slot->lfo[FMLfoFMS] = (chip->isOPM && (slot->lfo[FMLfoFlags] & FMLfoFollowOPN2)) ? LinkedPMS[depth & 7] : (depth & 7);
			if(chip->ext && index == ExtSlot && oldLfo != slot->lfo)
				slot->extDepthOverridden = true;
			WriteAlgorithmAndPanning(*chip, index);
		}
	}

	// LFO чипа YM2612: 00 — выключен, 1x — скорость x, 2x — она же, но фаза с
	// начала (драйвер выключил LFO и сразу включил). Чип, который ещё не
	// заведён, получит её при первой ноте.
	void LfoSpeed(uint8 speed)
	{
		// LFO идёт непрерывно, и его фаза слышна: первый чип заводим сразу.
		// До смены скорости: до этой команды счётчик LFO шёл с прежней.
		if(!m_chips[0].Exists())
			InitChip(m_chips[0], 0);
		m_lfoSpeed = static_cast<uint8>((speed & 0x30) ? (0x08 | (speed & 7)) : 0x00);
		m_lfoRunning = true;
		for(auto &chip : m_chips)
		{
			if(!chip.Exists())
				continue;
			if(chip.isOPM)
			{
				for(const auto &slot : chip.slots)
				{
					if(slot.channel != CHANNELINDEX_INVALID && (slot.lfo[FMLfoFlags] & FMLfoFollowOPN2))
					{
						WriteLinkedOPMLfo(chip, slot.lfo);
						break;
					}
				}
				continue;
			}
			// Счётчик LFO обнуляется, только когда чип отработал отсчёт с
			// выключенным LFO; включим обратно после него, в Mix.
			chip.lfoRestart = (speed & 0x20) != 0;
			Write(chip, 0x22, chip.lfoRestart ? uint8(0x00) : m_lfoSpeed);
		}
	}

	// Скорость LFO чипа, на котором играет голос (граф таймлайна): ступень YM2612 или LFRQ YM2151.
	void LfoRate(CHANNELINDEX channel, uint8 rate)
	{
		Chip *chip = nullptr;
		uint8 index = 0, owner = 0;
		const Slot *slot = Find(channel, &chip, &index);
		if(!slot && !(chip = FindExt(channel, owner)))
			return;
		if(!chip->isOPM)
		{
			if(!chip->lfoRestart)
				Write(*chip, 0x22, static_cast<uint8>(0x08 | (rate & 7)));
			return;
		}
		static constexpr uint8 Linked[8] = {195, 202, 204, 206, 208, 215, 252, 255};
		if(slot && (slot->lfo[FMLfoFlags] & FMLfoFollowOPN2))
			rate = Linked[rate & 7];
		Write(*chip, 0x01, 0x00);
		Write(*chip, 0x18, rate);
	}

	// Частота LFO YM2151 (17xx у Furnace): 0 — LFO в сбросе, иначе идёт.
	// Глубины и форму не трогаем: они остаются после сброса или от инструмента.
	void OpmLfo(uint8 rate)
	{
		m_opmLfo = rate;
		for(auto &chip : m_chips)
		{
			if(!chip.Exists() || !chip.isOPM)
				continue;
			Write(chip, 0x01, rate ? uint8(0x00) : uint8(0x02));
			Write(chip, 0x18, rate);
		}
	}

	// Счётчик LFO YM2612 через samples отсчётов чипа — шаг в шаг как в ymfm
	// (clock_noise_and_lfo): младший байт считает отсчёты, на пороге скорости
	// растёт значение LFO в битах 8–14. Нужен, чтобы после перемотки LFO стоял
	// в той же фазе, что и при игре с начала.
	static uint32 LfoAdvance(uint32 counter, uint8 speed, uint64 samples)
	{
		if(!(speed & 0x30))
			return 0;
		static constexpr uint8 maxCount[8] = {109, 78, 72, 68, 63, 45, 9, 6};
		const uint32 limit = maxCount[speed & 7];
		while(samples)
		{
			const uint32 sub = counter & 0xFF;
			// После шага младший байт всегда 2, и дальше круг из 128 шагов.
			if(sub == 2)
			{
				samples %= uint64(128) * (limit - 1);
				if(!samples)
					break;
			}
			const uint64 toStep = (sub >= limit ? 0 : limit - sub) + 1;
			if(samples < toStep)
			{
				counter += static_cast<uint32>(samples);
				break;
			}
			counter += static_cast<uint32>(toStep) + 0x101 - std::max(sub, limit);
			counter &= 0x7FFF;
			samples -= toStep;
		}
		return counter & 0x7FFF;
	}

	static constexpr uint32 OPN2SampleRate = OPN2Clock / 144;

	// Общие счётчики чипа — огибающих, LFO и пересчёта частоты — такие, будто
	// чип работал с самого начала песни. Тогда после перемотки они те же, что
	// при игре с начала, и огибающие шагают в те же отсчёты: иначе ноты
	// расходились с игрой с начала на 2–3 дБ до самого конца песни.
	void SyncClock(Chip &chip)
	{
		chip.clockStale = false;
		if(!chip.rate || !m_rate)
			return;
		const uint64 total = m_songFrames * chip.rate;
		const uint64 samples = total / m_rate;
		chip.phase = total % m_rate;
		// Счётчик огибающих ymfm прибавляет 4 за каждые три отсчёта.
		const auto env = static_cast<uint32>(4 * (samples / 3) + samples % 3);
		if(chip.opm)
		{
			chip.opm->set_env_counter(env);
		} else if(chip.opz)
		{
			chip.opz->set_env_counter(env);
		} else if(chip.opn)
		{
			chip.opn->set_env_counter(env);
			chip.opn->set_lfo_counter(LfoAdvance(0, (m_lfoSpeed & 0x08) ? static_cast<uint8>(0x10 | (m_lfoSpeed & 7)) : uint8(0), samples));
		}
	}

	void SongClock(uint64 frames)
	{
		m_songFrames = frames;
		for(auto &chip : m_chips)
		{
			if(chip.Exists())
				SyncClock(chip);
		}
	}

	// После перемотки: нота канала звучит уже frames выходных отсчётов. Огибающие и фазы
	// операторов встают на свои места сразу, без расчёта звука. Время песни (SongClock) к
	// этому моменту уже то, куда перемотали.
	// more: клавиша уже нажата или отпущена раньше, промотать то, что было после.
	bool SkipAhead(CHANNELINDEX channel, uint64 frames, bool more = false)
	{
		Chip *chip = nullptr;
		uint8 index = 0, extOp = 0;
		Slot *slot = Find(channel, &chip, &index);
		if(!slot)
		{
			chip = FindExt(channel, extOp);
			if(!chip)
				return false;
			index = ExtSlot;
		}
		const auto samplesAt = [&](uint64 frame) { return frame * chip->rate / m_rate; };
		if(!chip->rate || !m_rate)
			return true;
		const uint64 total = samplesAt(m_songFrames) - samplesAt(m_songFrames - std::min(frames, m_songFrames));
		// Первые отсчёты ноты ключ ещё снят, см. KeyOn.
		uint16 &delay = slot ? slot->keyOnDelay : chip->extKeyDelay[extOp];
		if(delay ? total <= delay : !more)
			return true;
		const bool strike = delay != 0;
		const auto samples = static_cast<uint32>(std::min<uint64>(total - delay, int32_max));
		delay = 0;
		uint8 ops = 0x0F;
		if(slot)
		{
			if(strike)
				StrikeKey(*chip, index);
		} else
		{
			ops = static_cast<uint8>(1u << extOp);
			chip->extKeys |= ops;
			WriteExtKeys(*chip);
		}
		if(chip->opz)
			chip->opz->skip_channel(index, samples, ops);
		else if(chip->opm)
			chip->opm->skip_channel(index, samples, ops);
		else
			chip->opn->skip_channel(index, samples, ops);
		chip->settle = true;
		return true;
	}

	void LfoCounter(uint32 counter)
	{
		for(auto &chip : m_chips)
		{
			if(!chip.Exists() || chip.isOPM)
				continue;
			chip.lfoRestart = false;
			Write(chip, 0x22, m_lfoSpeed);
			chip.opn->set_lfo_counter(counter);
		}
	}

	bool NoteOff(CHANNELINDEX channel)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		if(!Find(channel, &chip, &index))
		{
			uint8 op = 0;
			if(Chip *extChip = FindExt(channel, op))
			{
				ExtKey(*extChip, op, false);
				return true;
			}
			if(Chip *timer = FindCSM(channel))
			{
				RunCSM(*timer, 0);
				return true;
			}
			return false;
		}
		KeyOn(*chip, index, false);
		return true;
	}

	bool NoteCut(CHANNELINDEX channel, bool unassign)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		Slot *slot = Find(channel, &chip, &index);
		if(!slot)
		{
			uint8 op = 0;
			Chip *extChip = FindExt(channel, op);
			if(!extChip)
			{
				Chip *timer = FindCSM(channel);
				if(!timer)
					return false;
				RunCSM(*timer, 0);
				if(unassign)
					timer->csmOwner = CHANNELINDEX_INVALID;
				return true;
			}
			if(unassign)
			{
				ReleaseExt(channel);
			} else
			{
				ExtKey(*extChip, op, false);
				extChip->extVolume[op] = 0;
				WriteLevels(*extChip, ExtSlot);
			}
			return true;
		}
		KeyOn(*chip, index, false);
		// Only the output volume is silenced here. The modulator level is the mixer's
		// "cutoff doubles as modulator intensity" control, which ordinary modules never
		// write, so zeroing it would strip the FM timbre for good after the first cut.
		slot->volume = 0;
		WriteLevels(*chip, index);
		if(unassign)
			slot->channel = CHANNELINDEX_INVALID;
		return true;
	}

	bool MoveChannel(CHANNELINDEX from, CHANNELINDEX to)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		Slot *slot = Find(from, &chip, &index);
		if(!slot)
		{
			uint8 op = 0;
			Chip *extChip = FindExt(from, op);
			if(!extChip)
			{
				Chip *timer = FindCSM(from);
				if(!timer)
					return false;
				if(from != to)
				{
					NoteCut(to, true);
					timer->csmOwner = to;
				}
				return true;
			}
			if(from != to)
			{
				NoteCut(to, true);
				extChip->extOwner[op] = to;
			}
			return true;
		}
		if(from != to)
		{
			NoteCut(to, true);
			slot->channel = to;
		}
		return true;
	}

	// F-number и блок ноты YM2612. lastBlock и lastPitch — прошлая запись этого
	// голоса (или оператора): слайды держат блок, пока не ушли на полутон.
	uint16 OPN2Fnum(uint32 milliHertz, bool strike, uint8 &lastBlock, double &lastPitch) const
	{
		// The OPN2 phase accumulator advances F-number * 2^block / 2 at the chip rate.
		const uint64 numerator = static_cast<uint64>(milliHertz) * (uint64{1} << 21) * 144;
		const uint64 denominator = static_cast<uint64>(OPN2Clock) * 1000;
		uint8 block = 0;
		uint64 fnum = (numerator + denominator / 2) / denominator;
		const auto setBlock = [&](uint8 newBlock)
		{
			block = newBlock;
			const uint64 scaled = denominator << block;
			fnum = (numerator + scaled / 2) / scaled;
		};
		while(fnum >= 2u * m_fnumFloor && block < 7)
			setBlock(static_cast<uint8>(block + 1));
		// Блок выбирает нота, а слайды и вибрато драйвер ведёт одним
		// F-number: код клавиши (расстройка, скорость огибающих) на них
		// не прыгает. Шаг от полутона — уже новая нота.
		const double pitch = static_cast<double>(numerator) / denominator;
		if(m_fnumFloor != DefaultFnumFloor && !strike && lastPitch > 0.0 && block != lastBlock && pitch < lastPitch * 1.055 && lastPitch < pitch * 1.055)
		{
			const uint8 chosen = block;
			setBlock(lastBlock);
			if(fnum > 2047 || fnum < m_fnumFloor / 2u)
				setBlock(chosen);
		}
		lastBlock = block;
		lastPitch = pitch;
		fnum = std::clamp<uint64>(fnum, 1, 2047);
		return static_cast<uint16>((block << 11) | fnum);
	}

	// trackMilliHertz — высота до макросов инструмента, 0 — макросов нет.
	bool Frequency(CHANNELINDEX channel, uint32 milliHertz, bool keyOff, uint32 trackMilliHertz = 0)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		Slot *slot = Find(channel, &chip, &index);
		if(!slot)
		{
			uint8 op = 0;
			Chip *extChip = FindExt(channel, op);
			if(!extChip)
			{
				Chip *timer = FindCSM(channel);
				if(!timer)
					return false;
				const uint32 period = milliHertz ? static_cast<uint32>(std::clamp<uint64>((static_cast<uint64>(timer->rate) * 1000 + milliHertz / 2) / milliHertz, 1, 1024)) : 0;
				RunCSM(*timer, keyOff ? 0 : period);
				return true;
			}
			if(milliHertz)
			{
				const bool strike = !keyOff && !(extChip->extKeys & (1u << op)) && !extChip->extKeyDelay[op];
				const uint16 value = OPN2Fnum(milliHertz, strike, extChip->extBlock[op], extChip->extPitch[op]);
				// Старший байт защёлкивается и уходит в чип вместе с младшим.
				Write(*extChip, ExtFreqHigh[op], static_cast<uint8>(value >> 8));
				Write(*extChip, ExtFreqLow[op], static_cast<uint8>(value & 0xFF));
			}
			ExtKey(*extChip, op, !keyOff && milliHertz != 0);
			return true;
		}
		if(milliHertz)
		{
			slot->milliHertz = milliHertz;
			slot->trackMilliHertz = trackMilliHertz ? trackMilliHertz : milliHertz;
			const auto attenuation = CalcOplKsl(slot->oplKsl, milliHertz);
			if(attenuation != slot->kslAttenuation)
			{
				slot->kslAttenuation = attenuation;
				WriteLevels(*chip, index);
			}
		}
		if(milliHertz && chip->isOPM)
		{
			// Key code starts at C sharp; the remaining quarter-octave codes are skipped.
			constexpr uint8 codes[] = {0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14};
			// OPM key fraction at concert A for the 3.579545 MHz clock.
			const double key = 56.0 + 12.0 * std::log2(milliHertz / 440000.0);
			const int fraction = std::clamp(static_cast<int>(std::lround(key * 64)), 0, 96 * 64 - 1);
			const int note = fraction / 64;
			Write(*chip, ChannelRegister(*chip, index, 0x28), static_cast<uint8>((note / 12) * 16 + codes[note % 12]));
			const uint8 kf = static_cast<uint8>((fraction % 64) * 4);
			slot->opzKf = kf;
			Write(*chip, ChannelRegister(*chip, index, 0x30), chip->isOPZ ? OPZKeyFraction(*slot, kf) : kf);
			// Как у Furnace: частота такого оператора берётся от ноты в её начале
			// (макрос оператора срабатывает на первом тике), скольжения её не двигают.
			if(chip->isOPZ && !keyOff && !slot->keyed)
				WriteOPZTrack(*chip, index, *slot);
		} else if(milliHertz)
		{
			const bool strike = !keyOff && !slot->keyed && !slot->keyOnDelay;
			const uint16 value = OPN2Fnum(milliHertz, strike, slot->block, slot->pitch);
			Write(*chip, ChannelRegister(*chip, index, 0xA4), static_cast<uint8>(value >> 8));
			Write(*chip, ChannelRegister(*chip, index, 0xA0), static_cast<uint8>(value & 0xFF));
		}
		KeyOn(*chip, index, !keyOff && milliHertz != 0);
		return true;
	}

	// Шум YM2151: 0 — выключить, 1–32 — частота (как 10xx и макрос duty у
	// Furnace). У настоящего чипа шум играет только восьмой голос; голоса у нас
	// раздаются по мере нот, поэтому шум ставится на тот, что занял канал.
	void Noise(CHANNELINDEX channel, uint8 value)
	{
		const uint8 reg = value ? static_cast<uint8>(0x80 | (std::min<uint8>(value, 32) - 1)) : uint8(0);
		Chip *chip = nullptr;
		uint8 index = 0;
		std::erase_if(m_pendingNoise, [channel](const auto &pending) { return pending.first == channel; });
		if(Find(channel, &chip, &index))
		{
			if(!chip->opm)
				return;
			chip->noise = reg;
			chip->noiseOwner = reg ? channel : CHANNELINDEX_INVALID;
			chip->noiseVoice = index;
			chip->noiseHeld = false;
			chip->opm->set_noise_channel(index);
			Write(*chip, 0x0F, reg);
			return;
		}
		// Канал сейчас без голоса: чип, где шум его, иначе — ждать первой ноты.
		for(auto &other : m_chips)
		{
			if(!other.opm || other.noiseOwner != channel)
				continue;
			other.noise = reg;
			if(!reg)
				other.noiseOwner = CHANNELINDEX_INVALID;
			if(!other.noiseHeld)
				Write(other, 0x0F, reg);
			return;
		}
		if(reg)
			m_pendingNoise.emplace_back(channel, value);
	}

	// Канал занял голос: шум идёт за своим каналом, а чужому не достаётся.
	void BindNoise(Chip &chip, uint8 index, CHANNELINDEX channel)
	{
		if(!chip.opm)
			return;
		for(const auto &[waiting, value] : m_pendingNoise)
		{
			if(waiting == channel)
			{
				Noise(channel, uint8(value));
				return;
			}
		}
		if(chip.noiseOwner == channel)
		{
			chip.noiseVoice = index;
			chip.noiseHeld = false;
			chip.opm->set_noise_channel(index);
			Write(chip, 0x0F, chip.noise);
		} else if(chip.noiseOwner != CHANNELINDEX_INVALID && chip.noiseVoice == index && !chip.noiseHeld)
		{
			chip.noiseHeld = true;
			Write(chip, 0x0F, 0x00);
		}
	}

	// Значение макроса инструмента (FMMacro) — в голос или в чип.
	void ApplyMacro(CHANNELINDEX channel, uint8 target, int32 value, bool keepLevels)
	{
		Chip *chip = nullptr;
		uint8 index = 0, extOp = 0;
		Slot *slot = Find(channel, &chip, &index);
		const bool ext = !slot;
		if(ext)
		{
			chip = FindExt(channel, extOp);
			if(!chip)
				return;
			index = ExtSlot;
			slot = &chip->slots[index];
		}
		const auto byte = static_cast<uint8>(value);
		if(target >= FMMacro::OperatorBase)
		{
			const size_t op = (target - FMMacro::OperatorBase) / FMMacro::OperatorStep;
			if(op < 4 && (!ext || op == extOp))
				ApplyOperatorMacro(*chip, index, op, target % FMMacro::OperatorStep, value);
			return;
		}
		switch(target)
		{
		case FMMacro::Volume:
			if(!ext && slot->macroVolume != std::clamp(value, 0, int32(MaxLevel)))
			{
				slot->macroVolume = static_cast<uint8>(std::clamp(value, 0, int32(MaxLevel)));
				WriteLevels(*chip, index);
			}
			break;
		case FMMacro::Noise:
			Noise(channel, static_cast<uint8>(std::clamp(value, 0, 32)));
			break;
		case FMMacro::LfoWave:
		case FMMacro::Lfo2Wave:
			if(!chip->isOPM || (target == FMMacro::Lfo2Wave && !chip->isOPZ))
				break;
			chip->lfoWave = (target == FMMacro::Lfo2Wave) ? static_cast<uint8>((chip->lfoWave & 0x03) | ((byte & 3) << 2)) : static_cast<uint8>((chip->lfoWave & 0x0C) | (byte & 3));
			Write(*chip, 0x1B, chip->lfoWave);
			break;
		case FMMacro::LfoAMD:
		case FMMacro::LfoPMD:
			if(!chip->isOPM)
				break;
			Write(*chip, 0x19, static_cast<uint8>((target == FMMacro::LfoPMD ? 0x80 : 0x00) | (byte & 0x7F)));
			if(chip->opm)
				Write(*chip, 0x01, 0x00);
			break;
		case FMMacro::LfoRate:
			if(chip->isOPM)
			{
				Write(*chip, 0x18, byte);
				if(chip->opm)
					Write(*chip, 0x01, 0x00);
			} else
			{
				m_lfoSpeed = value > 7 ? uint8(0) : static_cast<uint8>(0x08 | (byte & 7));
				if(!chip->lfoRestart)
					Write(*chip, 0x22, m_lfoSpeed);
			}
			break;
		case FMMacro::Lfo2AMD:
		case FMMacro::Lfo2PMD:
			if(chip->isOPZ)
				Write(*chip, 0x17, static_cast<uint8>((target == FMMacro::Lfo2PMD ? 0x80 : 0x00) | (byte & 0x7F)));
			break;
		case FMMacro::Lfo2Rate:
			if(chip->isOPZ)
				Write(*chip, 0x16, byte);
			break;
		case FMMacro::Algorithm:
			slot->patch[0] = static_cast<uint8>((slot->patch[0] & 0x38) | (byte & 7));
			WriteAlgorithmAndPanning(*chip, index);
			if(!keepLevels)
				WriteLevels(*chip, index);
			break;
		case FMMacro::Feedback:
			// У расширенного канала 3 обратная связь — у первого оператора.
			if(ext && extOp != 0)
				break;
			slot->patch[0] = static_cast<uint8>((slot->patch[0] & 0x07) | ((byte & 7) << 3));
			WriteAlgorithmAndPanning(*chip, index);
			break;
		case FMMacro::FMS:
			slot->lfo[FMLfoFMS] = byte & 7;
			WriteAlgorithmAndPanning(*chip, index);
			break;
		case FMMacro::AMS:
			slot->lfo[FMLfoAMS] = byte & 3;
			WriteAlgorithmAndPanning(*chip, index);
			break;
		case FMMacro::Pan:
			slot->macroPan = static_cast<int8>(byte & 3);
			WriteAlgorithmAndPanning(*chip, index);
			break;
		case FMMacro::KeyMask:
			if(ext)
				break;
			slot->keyMask = byte & 0x0F;
			if(slot->keyed)
				WriteKey(*chip, index, true);
			break;
		}
	}

	// Эффект, меняющий голос (поле и оператор — см. OPLParam). Держится, пока канал
	// не сменит инструмент.
	void VoiceParam(CHANNELINDEX channel, uint8 field, uint8 op, uint8 value)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		Slot *slot = Find(channel, &chip, &index);
		if(field == FMParamHardReset)
		{
			if(slot)
				slot->hardReset = value != 0;
			return;
		}
		if(op > 4)
			return;
		if(slot)
			slot->edited = true;
		static constexpr uint8 Operators[] = {FMMacro::MULT, 0, FMMacro::AR, FMMacro::DR, FMMacro::SL, FMMacro::RR, FMMacro::AM, FMMacro::DT, FMMacro::D2R, FMMacro::RS, FMMacro::DT2};
		static constexpr uint8 Voice[] = {FMMacro::Feedback, FMMacro::Algorithm, FMMacro::KeyMask, FMMacro::FMS, FMMacro::AMS};
		if(field == OPLParamAMDepth || field == OPLParamVibDepth)
		{
			ApplyMacro(channel, field == OPLParamAMDepth ? FMMacro::LfoAMD : FMMacro::LfoPMD, value, false);
		} else if(field == OPLParamFeedback)
		{
			ApplyMacro(channel, Voice[op], value, false);
		} else if(field < std::size(Operators))
		{
			for(uint8 i = 0; i < 4; i++)
			{
				if(op && i != op - 1)
					continue;
				if(field == OPLParamWave)
				{
					if(slot && chip->isOPZ)
					{
						slot->opz[i] = static_cast<uint8>((slot->opz[i] & 0x0F) | ((value & 7) << 4));
						WriteOPZWave(*chip, index, i);
					}
					continue;
				}
				const uint8 what = (field == OPLParamKSL && slot && !chip->isOPM) ? uint8(FMMacro::SSG) : Operators[field];
				ApplyMacro(channel, FMMacro::ForOperator(i, what), value, false);
			}
		}
	}

	void ApplyOperatorMacro(Chip &chip, uint8 channel, size_t op, uint8 what, int32 value)
	{
		// Расстройка в файле Furnace — от −3 до 3 подряд, в чипе — знак и величина.
		static constexpr uint8 Detune[8] = {7, 6, 5, 0, 1, 2, 3, 4};
		Slot &slot = chip.slots[channel];
		uint8 *regs = &slot.patch[1 + op * 7];
		const bool fixed = chip.isOPZ && (regs[2] & 0x20);
		const auto set = [&](size_t reg, uint8 mask, int bits)
		{
			regs[reg] = static_cast<uint8>((regs[reg] & ~mask) | (bits & mask));
			WriteOperator(chip, channel, op, reg);
		};
		switch(what)
		{
		case FMMacro::AM: set(3, 0x80, (value & 1) << 7); break;
		case FMMacro::AR: set(2, 0x1F, value); break;
		case FMMacro::DR: set(3, 0x1F, value); break;
		case FMMacro::MULT: set(0, 0x0F, value); break;
		case FMMacro::RR: set(5, 0x0F, chip.isOPZ ? std::max(value & 15, 1) : value); break;
		case FMMacro::SL: set(5, 0xF0, (value & 15) << 4); break;
		case FMMacro::TL:
			regs[LevelRegister] = static_cast<uint8>(value & MaxLevel);
			slot.levels[op] = regs[LevelRegister];
			WriteLevels(chip, channel);
			break;
		case FMMacro::DT2:
			if(chip.isOPM)
				set(4, 0xC0, (value & 3) << 6);
			break;
		case FMMacro::RS: set(2, 0xC0, (value & 3) << 6); break;
		case FMMacro::DT: set(0, 0x70, (fixed ? (value & 7) : Detune[value & 7]) << 4); break;
		case FMMacro::D2R: set(4, 0x1F, value); break;
		case FMMacro::SSG:
			if(!chip.isOPM)
				set(6, 0x0F, value);
			break;
		case FMMacro::OpFnum:
			if(!fixed)
				break;
			set(0, 0x0F, (value >> 4) & 15);
			slot.opz[op] = static_cast<uint8>((slot.opz[op] & 0x70) | (value & 15));
			WriteOPZWave(chip, channel, op);
			break;
		}
	}

	// YM2414: частота оператора с фиксированной частотой, которую ведут макросы.
	void OperatorFrequency(CHANNELINDEX channel, size_t op, double hz)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		Slot *slot = Find(channel, &chip, &index);
		if(!slot || !chip->isOPZ || op >= 4 || !(slot->patch[1 + op * 7 + 2] & 0x20))
			return;
		const auto [range, value] = OPZFixedFrequency(hz);
		slot->patch[1 + op * 7] = static_cast<uint8>((range << 4) | (value >> 4));
		slot->opz[op] = static_cast<uint8>((slot->opz[op] & 0x70) | (value & 0x0F));
		WriteOperator(*chip, index, op, 0);
		WriteOPZWave(*chip, index, op);
	}

	void Fade(CHANNELINDEX channel, uint8 steps)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		if(Slot *slot = Find(channel, &chip, &index); slot)
		{
			if(slot->fade != steps)
			{
				slot->fade = steps;
				WriteLevels(*chip, index);
			}
			return;
		}
		uint8 op = 0;
		if(Chip *extChip = FindExt(channel, op); extChip && extChip->extFade[op] != steps)
		{
			extChip->extFade[op] = steps;
			WriteLevels(*extChip, ExtSlot);
		}
	}

	bool Volume(CHANNELINDEX channel, uint8 volume, bool applyToModulator, uint8 loss = 0)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		Slot *slot = Find(channel, &chip, &index);
		if(!slot)
		{
			uint8 op = 0;
			Chip *extChip = FindExt(channel, op);
			if(!extChip)
				return FindCSM(channel) != nullptr;
			const auto *sample = extChip->extSample[op];
			const bool fullVolume = sample && (sample->fmLfo[FMLfoFlags] & FMLfoExt3FullVolume);
			const uint8 clamped = std::min<uint8>(volume, fullVolume ? 127 : 63);
			if(!applyToModulator && extChip->extVolume[op] != clamped)
			{
				extChip->extVolume[op] = clamped;
				WriteLevels(*extChip, ExtSlot);
			}
			return true;
		}
		// Only converted OPL patches have a known mapping to the original
		// modulator. Keep the existing behaviour for ordinary four-op patches.
		const uint8 clamped = std::min<uint8>(volume, (!applyToModulator && IsFMLinearVolume(slot->lfo[FMLfoFlags])) ? 127 : 63);
		if(applyToModulator)
		{
			if(HasOplVolume(slot->oplVolume) && slot->modVolume != clamped)
			{
				slot->modVolume = clamped;
				WriteLevels(*chip, index);
			}
			return true;
		}
		const bool additiveOpl = HasOplVolume(slot->oplVolume) && (slot->oplVolume[0] & 0x10);
		const bool modChanged = additiveOpl && slot->modVolume != clamped;
		if(additiveOpl)
			slot->modVolume = clamped;
		if(slot->volume != clamped || slot->loss != loss || modChanged)
		{
			slot->volume = clamped;
			slot->loss = loss;
			WriteLevels(*chip, index);
		}
		return true;
	}

	// These chips only choose between left, right and both, which is what the mixer expects
	// back from OPL::Pan as -1, 0 and 1.
	bool Pan(CHANNELINDEX channel, int32 pan, int8 &result)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		Slot *slot = Find(channel, &chip, &index);
		if(!slot)
		{
			// Панорама у операторов общая — у третьего голоса чипа.
			uint8 op = 0;
			Chip *extChip = FindExt(channel, op);
			if(!extChip)
			{
				// Своего выхода у таймера нет.
				result = 0;
				return FindCSM(channel) != nullptr;
			}
			chip = extChip;
			index = ExtSlot;
			slot = &extChip->slots[ExtSlot];
		}
		const int8 panning = static_cast<int8>(pan <= 84 ? -1 : pan >= 171 ? 1 : 0);
		if(slot->panning != panning)
		{
			slot->panning = panning;
			slot->macroPan = -1;
			WriteAlgorithmAndPanning(*chip, index);
		}
		result = panning;
		return true;
	}

	// Muted channels stop receiving volume updates, so the chip has to be silenced here.
	bool Mute(CHANNELINDEX channel, bool muted)
	{
		Chip *chip = nullptr;
		uint8 index = 0;
		Slot *slot = Find(channel, &chip, &index);
		if(!slot)
		{
			uint8 op = 0;
			Chip *extChip = FindExt(channel, op);
			if(!extChip)
			{
				Chip *timer = FindCSM(channel);
				if(timer && muted)
					RunCSM(*timer, 0);
				return timer != nullptr;
			}
			const uint8 bit = static_cast<uint8>(1u << op);
			const uint8 mutedOps = static_cast<uint8>(muted ? (extChip->extMuted | bit) : (extChip->extMuted & ~bit));
			if(mutedOps != extChip->extMuted)
			{
				extChip->extMuted = mutedOps;
				WriteLevels(*extChip, ExtSlot);
			}
			return true;
		}
		if(slot->muted != muted)
		{
			slot->muted = muted;
			WriteLevels(*chip, index);
			WriteAlgorithmAndPanning(*chip, index);
		}
		return true;
	}

	void Mix(int32 *target, size_t count, uint32 volumeFactorQ16, const uint16 *chipVolume, ChannelScopes *scopes = nullptr, const ChipRoute *route = nullptr)
	{
		for(auto &chip : m_chips)
		{
			if(!chip.Exists() || !chip.rate)
				continue;
			bool assigned = false;
			for(uint8 i = 0; i < chip.NumChannels(); i++)
				assigned |= chip.slots[i].channel != CHANNELINDEX_INVALID;
			// LFO, заданный песней, идёт и без звучащих голосов.
			if(!assigned && (chip.isOPM ? m_opmLfo <= 0 : !m_lfoRunning))
			{
				chip.clockStale = true;
				continue;
			}
			if(chip.clockStale)
				SyncClock(chip);

			const double gain = static_cast<double>(MixerReference) * volumeFactorQ16 / 65536.0
				* chipVolume[chip.isOPZ ? ChipOPZ : (chip.isOPM ? ChipOPM : ChipOPN2)] / ChipVolumeUnity;
			// Куда идёт каждый голос: -1 — в общий выход, иначе номер выхода
			// плагина. Выходы плагинов, которых больше нет, отбрасываются.
			std::array<int, OPMChannels> dest;
			dest.fill(-1);
			if(route == nullptr)
			{
				chip.routes.clear();
			} else
			{
				std::erase_if(chip.routes, [route](const Chip::RouteOut &out)
					{ return std::find(route->channel.begin(), route->channel.end(), out.buffer) == route->channel.end(); });
				for(uint8 v = 0; v < chip.NumChannels(); v++)
				{
					const CHANNELINDEX channel = chip.slots[v].channel;
					if(!route->Routed(channel))
						continue;
					int32 *buffer = route->For(channel);
					auto it = std::find_if(chip.routes.begin(), chip.routes.end(), [buffer](const Chip::RouteOut &out) { return out.buffer == buffer; });
					if(it == chip.routes.end())
					{
						chip.routes.emplace_back().buffer = buffer;
						it = chip.routes.end() - 1;
					}
					dest[v] = static_cast<int>(it - chip.routes.begin());
				}
			}
			const bool split = scopes != nullptr || !chip.routes.empty();
			// Голоса по отдельности: для осциллографа и для выходов плагинов.
			// Общему выходу остаётся сумма минус уведённые голоса.
			const auto spread = [&](const auto *voices, uint8 numVoices, std::array<double, 2> &raw)
			{
				for(auto &out : chip.routes)
					out.raw.fill(0.0);
				for(uint8 v = 0; v < numVoices; v++)
				{
					chip.slots[v].scopeValue = {static_cast<double>(voices[v].data[0]), static_cast<double>(voices[v].data[1])};
					if(dest[v] < 0)
						continue;
					for(size_t ch = 0; ch < 2; ch++)
					{
						chip.routes[dest[v]].raw[ch] += voices[v].data[ch];
						raw[ch] -= voices[v].data[ch];
					}
				}
			};
			// Один отсчёт микросхемы: общий выход и, в chip.routes, выходы плагинов.
			// Параметр — чтобы у цикла ниже был свой экземпляр: с единственным вызовом
			// компилятор встраивает его, а общий на двоих звал бы на каждый отсчёт.
			const auto generate = [&](auto /*settling*/)
			{
				std::array<double, 2> raw{};
				if(chip.opz)
				{
					ymfm::ym2414::output_data sample;
					if(split)
					{
						std::array<ymfm::ym2414::output_data, OPMChannels> voices{};
						chip.opz->generate_split(&sample, voices.data());
						raw = {static_cast<double>(sample.data[0]), static_cast<double>(sample.data[1])};
						spread(voices.data(), OPMChannels, raw);
					} else
					{
						chip.opz->generate(&sample);
						raw[0] = sample.data[0];
						raw[1] = sample.data[1];
					}
				} else if(chip.opm)
				{
					ymfm::ym2151::output_data sample;
					if(split)
					{
						// ymfm и так считает каналы по отдельности,
						// generate() их только складывает.
						std::array<ymfm::ym2151::output_data, OPMChannels> voices{};
						chip.opm->generate_split(&sample, voices.data());
						raw = {static_cast<double>(sample.data[0]), static_cast<double>(sample.data[1])};
						spread(voices.data(), OPMChannels, raw);
					} else
					{
						chip.opm->generate(&sample);
						raw[0] = sample.data[0];
						raw[1] = sample.data[1];
					}
				} else
				{
					ClockCSM(chip);
					ymfm::ym2612::output_data sample;
					if(m_dac != FMDac::YM3438)
					{
						std::array<ymfm::ym2612::output_data, OPN2Channels> voices{};
						chip.opn->generate_output(m_dac == FMDac::YMF276, &sample, split ? voices.data() : nullptr, scopes && chip.ext ? &chip.extScope : nullptr);
						raw = {static_cast<double>(sample.data[0]), static_cast<double>(sample.data[1])};
						if(split)
							spread(voices.data(), OPN2Channels, raw);
					} else if(split)
					{
						std::array<ymfm::ym2612::output_data, OPN2Channels> voices{};
						chip.opn->generate_split(&sample, voices.data(), scopes && chip.ext ? &chip.extScope : nullptr);
						raw = {static_cast<double>(sample.data[0]), static_cast<double>(sample.data[1])};
						spread(voices.data(), OPN2Channels, raw);
					} else
					{
						chip.opn->generate(&sample);
						raw[0] = sample.data[0];
						raw[1] = sample.data[1];
					}
				}
				return raw;
			};
			if(chip.settle)
			{
				chip.settle = false;
				Settle(chip, [&]() { return generate(std::true_type{}); });
			}
			for(size_t i = 0; i < count; i++)
			{
				chip.phase += chip.rate;
				while(chip.phase >= m_rate)
				{
					chip.phase -= m_rate;
					chip.previous = chip.current;
					const std::array<double, 2> raw = generate(std::false_type{});
					for(size_t ch = 0; ch < 2; ch++)
					{
						// Remove the DAC's idle offset without changing the waveform.
						chip.dc[ch] += chip.dcCoef * (raw[ch] - chip.dc[ch]);
						chip.current[ch] = raw[ch] - chip.dc[ch];
					}
					// Где внутри выходного отсчёта оказался этот отсчёт
					// микросхемы: остаток накопителя — время, прошедшее с него.
					const double position = std::clamp(
						1.0 - static_cast<double>(chip.phase) / chip.rate, 0.0, 0.999999);
					for(size_t ch = 0; ch < 2; ch++)
						chip.lanes[ch].Add(chip.current[ch] - chip.previous[ch], position);
					for(auto &out : chip.routes)
					{
						for(size_t ch = 0; ch < 2; ch++)
						{
							out.previous[ch] = out.current[ch];
							out.dc[ch] += chip.dcCoef * (out.raw[ch] - out.dc[ch]);
							out.current[ch] = out.raw[ch] - out.dc[ch];
							out.lanes[ch].Add(out.current[ch] - out.previous[ch], position);
						}
					}
					if(chip.lfoRestart)
					{
						chip.lfoRestart = false;
						Write(chip, 0x22, m_lfoSpeed);
					}
					// Отсчёт со снятым ключом отработан, теперь можно ставить
					// ключ: огибающая начнётся заново.
					if(chip.keyPending)
					{
						bool pending = false;
						if(chip.ext)
						{
							bool changed = false;
							for(uint8 op = 0; op < 4; op++)
							{
								if(!chip.extKeyDelay[op])
									continue;
								if(--chip.extKeyDelay[op] == 0)
								{
									chip.extKeys |= static_cast<uint8>(1u << op);
									changed = true;
								} else
									pending = true;
							}
							if(changed)
								WriteExtKeys(chip);
						}
						for(uint8 slot = 0; slot < chip.NumChannels(); slot++)
						{
							if(!chip.slots[slot].keyOnDelay)
								continue;
							if(--chip.slots[slot].keyOnDelay == 0)
								StrikeKey(chip, slot);
							else
								pending = true;
						}
						chip.keyPending = pending;
					}
				}
				for(size_t ch = 0; ch < 2; ch++)
					target[2 * i + ch] += static_cast<int32>(chip.lanes[ch].Pop() * gain);
				for(auto &out : chip.routes)
				{
					for(size_t ch = 0; ch < 2; ch++)
						out.buffer[2 * i + ch] += static_cast<int32>(out.lanes[ch].Pop() * gain);
				}
				if(scopes != nullptr)
				{
					// Отсчёт голоса в тех же единицах, что и общий осциллограф:
					// вклад канала в выход, приведённый к единице.
					for(uint8 v = 0; v < chip.NumChannels(); v++)
					{
						const CHANNELINDEX channel = chip.slots[v].channel;
						if(channel == ExtVoice)
						{
							// CH3 has one stereo output but each tracker channel owns an
							// operator. Use the YM3438 scale (>> 5, then * 128 / 6)
							// without rounding quiet modulators down to zero.
							const auto &slot = chip.slots[v];
							const double scale = gain * (128.0 / (32 * 6 * 134217728.0));
							for(size_t op = 0; op < chip.extOwner.size(); op++)
							{
								const auto owner = chip.extOwner[op];
								if(owner == CHANNELINDEX_INVALID)
									continue;
								const bool muted = ((chip.extMuted | slot.opMute) & (1u << op)) != 0;
								const float value = muted ? 0.0f : static_cast<float>(chip.extScope[op] * scale);
								scopes->Add(owner, i, slot.panning <= 0 ? value : 0.0f, slot.panning >= 0 ? value : 0.0f);
							}
						} else if(channel != CHANNELINDEX_INVALID)
						{
							const auto &value = chip.slots[v].scopeValue;
							scopes->Add(channel, i, static_cast<float>(value[0] * gain / 134217728.0), static_cast<float>(value[1] * gain / 134217728.0));
						}
					}
				}
			}
		}
		m_songFrames += count;
	}
};

OPENMPT_NAMESPACE_END
