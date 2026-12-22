/*
 * modcommand.h
 * ------------
 * Purpose: ModCommand declarations and helpers. One ModCommand corresponds to one pattern cell.
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include <array>
#include <utility>
#include "Snd_defs.h"
#include "mpt/base/algorithm.hpp"

OPENMPT_NAMESPACE_BEGIN

class CSoundFile;

// Note definitions
enum : uint8 // ModCommand::NOTE
{
	NOTE_NONE        = 0,    // Empty note cell
	NOTE_MIN         = 1,    // Minimum note value
	NOTE_MAX         = 128,  // Maximum note value
	NOTE_MIDDLEC     = (5 * 12 + NOTE_MIN),
	NOTE_KEYOFF      = 0xFF, // === (Note Off, releases envelope / fades samples, stops plugin note)
	NOTE_NOTECUT     = 0xFE, // ^^^ (Cuts sample / stops all plugin notes)
	NOTE_FADE        = 0xFD, // ~~~ (Fades samples, stops plugin note)
	NOTE_PC          = 0xFC, // Param Control 'note'. Changes param value on first tick.
	NOTE_PCS         = 0xFB, // Param Control (Smooth) 'note'. Interpolates param value during the whole row.
	NOTE_MIN_SPECIAL = NOTE_PCS,
	NOTE_MAX_SPECIAL = NOTE_KEYOFF,
};


// Volume Column commands
enum VolumeCommand : uint8
{
	VOLCMD_NONE           = 0,
	VOLCMD_VOLUME         = 1,
	VOLCMD_PANNING        = 2,
	VOLCMD_VOLSLIDEUP     = 3,
	VOLCMD_VOLSLIDEDOWN   = 4,
	VOLCMD_FINEVOLUP      = 5,
	VOLCMD_FINEVOLDOWN    = 6,
	VOLCMD_VIBRATOSPEED   = 7,
	VOLCMD_VIBRATODEPTH   = 8,
	VOLCMD_PANSLIDELEFT   = 9,
	VOLCMD_PANSLIDERIGHT  = 10,
	VOLCMD_TONEPORTAMENTO = 11,
	VOLCMD_PORTAUP        = 12,
	VOLCMD_PORTADOWN      = 13,
	VOLCMD_PLAYCONTROL    = 14,
	VOLCMD_OFFSET         = 15,
	MAX_VOLCMDS
};


// Effect column commands
enum EffectCommand : uint8
{
	CMD_NONE                = 0,
	CMD_ARPEGGIO            = 1,
	CMD_PORTAMENTOUP        = 2,
	CMD_PORTAMENTODOWN      = 3,
	CMD_TONEPORTAMENTO      = 4,
	CMD_VIBRATO             = 5,
	CMD_TONEPORTAVOL        = 6,
	CMD_VIBRATOVOL          = 7,
	CMD_TREMOLO             = 8,
	CMD_PANNING8            = 9,
	CMD_OFFSET              = 10,
	CMD_VOLUMESLIDE         = 11,
	CMD_POSITIONJUMP        = 12,
	CMD_VOLUME              = 13,
	CMD_PATTERNBREAK        = 14,
	CMD_RETRIG              = 15,
	CMD_SPEED               = 16,
	CMD_TEMPO               = 17,
	CMD_TREMOR              = 18,
	CMD_MODCMDEX            = 19,
	CMD_S3MCMDEX            = 20,
	CMD_CHANNELVOLUME       = 21,
	CMD_CHANNELVOLSLIDE     = 22,
	CMD_GLOBALVOLUME        = 23,
	CMD_GLOBALVOLSLIDE      = 24,
	CMD_KEYOFF              = 25,
	CMD_FINEVIBRATO         = 26,
	CMD_PANBRELLO           = 27,
	CMD_XFINEPORTAUPDOWN    = 28,
	CMD_PANNINGSLIDE        = 29,
	CMD_SETENVPOSITION      = 30,
	CMD_MIDI                = 31,
	CMD_SMOOTHMIDI          = 32,
	CMD_DELAYCUT            = 33,
	CMD_XPARAM              = 34,
	CMD_FINETUNE            = 35,
	CMD_FINETUNE_SMOOTH     = 36,
	CMD_DUMMY               = 37,
	CMD_NOTESLIDEUP         = 38, // IMF Gxy / PTM Jxy (Slide y notes up every x ticks)
	CMD_NOTESLIDEDOWN       = 39, // IMF Hxy / PTM Kxy (Slide y notes down every x ticks)
	CMD_NOTESLIDEUPRETRIG   = 40, // PTM Lxy (Slide y notes up every x ticks + retrigger note)
	CMD_NOTESLIDEDOWNRETRIG = 41, // PTM Mxy (Slide y notes down every x ticks + retrigger note)
	CMD_REVERSEOFFSET       = 42, // PTM Nxx Revert sample + offset
	CMD_DBMECHO             = 43, // DBM enable/disable echo
	CMD_OFFSETPERCENTAGE    = 44, // PLM Percentage Offset
	CMD_DIGIREVERSESAMPLE   = 45, // DIGI reverse sample
	CMD_VOLUME8             = 46, // 8-bit volume
	CMD_HMN_MEGA_ARP        = 47, // His Master's Noise "mega-arp"
	CMD_MED_SYNTH_JUMP      = 48, // MED synth jump / MIDI panning
	CMD_AUTO_VOLUMESLIDE    = 49,
	CMD_AUTO_PORTAUP        = 50,
	CMD_AUTO_PORTADOWN      = 51,
	CMD_AUTO_PORTAUP_FINE   = 52,
	CMD_AUTO_PORTADOWN_FINE = 53,
	CMD_AUTO_PORTAMENTO_FC  = 54, // Future Composer
	CMD_TONEPORTA_DURATION  = 55, // Parameter = how many rows the slide should last
	CMD_VOLUMEDOWN_DURATION = 56, // Parameter = how many rows the slide should last
	CMD_VOLUMEDOWN_ETX      = 57, // EasyTrax fade-out (parameter = speed, independent of song tempo)
	CMD_PSG_NOISE           = 58,
	CMD_FM_LEVEL1          = 59,
	CMD_FM_LEVEL2          = 60,
	CMD_FM_LEVEL3          = 61,
	CMD_FM_LEVEL4          = 62,
	CMD_ARP_SPEED          = 63, // Furnace E0xx: скорость арпеджио, тиков на ступень
	CMD_FM_LFO_DEPTH       = 64, // глубина LFO канала FM: x — тремоло (AMS), y — вибрато (FMS), до следующей ноты
	CMD_FM_LFO_SPEED       = 65, // LFO чипа YM2612: 00 — выключен, 1x — скорость x (как 10xx у Furnace), 2x — с перезапуском фазы
	CMD_FM_KEYOFF          = 66, // отпустить клавишу голоса чипа, не трогая ноту строки (высоту затухания)
	CMD_FM_OPM_LFO         = 67, // частота LFO чипа YM2151 (LFRQ, как 17xx у Furnace); 00 — LFO стоит в сбросе
	CMD_FT_SPEED           = 68, // FamiTracker Fxx: скорость ниже точки раздела, темп от неё
	CMD_FT_GROOVE          = 69, // FamiTracker Oxx: грув
	CMD_FT_HALT            = 70, // FamiTracker Cxx: остановить песню
	CMD_FT_VOLUME          = 71, // FamiTracker Exx: счётчик длины / огибающая 2A03 (у FDS — огибающая громкости)
	CMD_FT_SWEEPUP         = 72, // FamiTracker Hxy: свип вверх (у FDS — глубина модуляции)
	CMD_FT_SWEEPDOWN       = 73, // FamiTracker Ixy: свип вниз (у FDS — скорость модуляции, старший)
	CMD_FT_MODSPEEDLO      = 74, // FamiTracker Jxx: скорость модуляции FDS, младший
	CMD_FT_DELAY           = 75, // FamiTracker Gxx: задержка ноты на xx тиков
	CMD_FT_DAC             = 76, // FamiTracker Zxx: ЦАП DPCM (N163 — буфер волны, FDS — смещение модуляции)
	CMD_FT_DUTY            = 77, // FamiTracker Vxx: скважность / режим шума
	CMD_FT_NOTECUT         = 78, // FamiTracker Sxx: обрыв ноты через xx тиков
	CMD_FT_SLIDEUP         = 79, // FamiTracker Qxy: слайд на y полутонов вверх, скорость x
	CMD_FT_SLIDEDOWN       = 80, // FamiTracker Rxy: слайд на y полутонов вниз, скорость x
	CMD_FT_RELEASE         = 81, // FamiTracker Lxx: отпустить ноту через xx тиков
	CMD_FT_DELAYVOL        = 82, // FamiTracker Mxy: громкость y через x тиков
	CMD_FT_TRANSPOSE       = 83, // FamiTracker Txy: транспонирование через x тиков
	CMD_FT_DPCMPITCH       = 84, // FamiTracker Wxx: скорость DPCM
	CMD_FT_TARGETVOL       = 85, // FamiTracker Nxy: слайд громкости к y со скоростью x
	CMD_FT_HARMONIC        = 86, // FamiTracker Kxx: умножить частоту на xx
	CMD_FT_PHASERESET      = 87, // FamiTracker =xx: сброс фазы без перезапуска ноты
	CMD_FT_PITCH           = 88, // FamiTracker Pxx: подстройка, 80 — без сдвига
	CMD_SSG_MIX            = 89, // AY/SSG: режим голоса до следующей ноты, биты 1 тон, 2 шум, 4 огибающая
	CMD_SSG_NOISE          = 90, // AY/SSG: период шума чипа, 00–1F
	CMD_SSG_ENV_SHAPE      = 91, // AY/SSG: форма огибающей чипа, 0–F; запись перезапускает огибающую
	CMD_SSG_ENV_HI         = 92, // AY/SSG: период огибающей чипа, старший байт
	CMD_SSG_ENV_LO         = 93, // AY/SSG: период огибающей чипа, младший байт
	CMD_FM_EXT_DECAY       = 94, // YM2612 CH3: operator (4 = all) in the upper bits, rate in the lower five
	CMD_FM_EXT_DECAY2      = 95,
	CMD_FM_EXT_VOLUME      = 96, // YM2612 CH3: Furnace channel volume 0–127
	CMD_FM_EXT_MACRO_RELEASE = 97, // Release the operator TL macro without changing the FM key
	CMD_PC_RAMP            = 98, // Extra data on a PC note: interpolate towards the next matching point
	// Параметр голоса чипа — OPL, YM2612, YM2151, YM2414 (Furnace), всегда с продолжением #xx на следующей строке:
	// xy — x поле (OPLParam), y оператор 1–4 (0 — все); #xx — значение.
	CMD_OPL                = 99,
	CMD_FM_NOISE           = 100, // шум вместо четвёртого оператора YM2151 (10xx у Furnace): 00 — выключен, 01–20 — частота
	MAX_EFFECTS
};

// Поле команды CMD_OPL (старшая цифра первого байта). 0–A — параметры оператора
// в порядке OPL::OPLField, B–D — общие для канала или чипа.
enum OPLParam : uint8
{
	OPLParamMult = 0x0, OPLParamWave, OPLParamAttack, OPLParamDecay, OPLParamSustainLevel, OPLParamRelease,
	OPLParamAM, OPLParamVib, OPLParamSustain, OPLParamKSR, OPLParamKSL,
	OPLParamAMDepth = 0xB,   // глубина тремоло, общая на чип
	OPLParamVibDepth = 0xC,  // глубина вибрато, общая на чип
	OPLParamFeedback = 0xD,  // обратная связь канала
	// У голосов YM поля значат своё: 7 — расстройка (3 — ноль), 8 — второй спад,
	// A — DT2 или SSG-EG, B и C — глубина тремоло и вибрато LFO чипа YM2151,
	// D: оператор 0 — обратная связь, 1 — алгоритм, 2 — маска операторов,
	// 3 — FMS, 4 — AMS.
	FMParamHardReset = 0xE,  // новая нота начинается с тишины
};


enum class EffectType : uint8
{
	Normal   = 0,
	Global   = 1,
	Volume   = 2,
	Panning  = 3,
	Pitch    = 4,
	NumTypes = 5
};


class ModCommand
{
public:
	using NOTE = uint8;
	using INSTR = uint8;
	using VOL = uint8;
	using VOLCMD = VolumeCommand;
	using COMMAND = EffectCommand;
	using PARAM = uint8;

	// Defines the maximum value for column data when interpreted as 2-byte value
	// (for example volcmd and vol). The valid value range is [0, maxColumnValue].
	static constexpr int maxColumnValue = 999;

	bool operator==(const ModCommand &mc) const
	{
		return (note == mc.note)
			&& (instr == mc.instr)
			&& (volcmd == mc.volcmd)
			&& (command == mc.command)
			&& ((volcmd == VOLCMD_NONE && !IsPcNote()) || vol == mc.vol)
			&& ((command == CMD_NONE && !IsPcNote()) || param == mc.param)
			&& (extra == mc.extra);
	}
	bool operator!=(const ModCommand& mc) const { return !(*this == mc); }

	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE void SetVolumeCommand(const VolumeCommand c, const VOL v) { volcmd = c; vol = v; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE void SetVolumeCommand(const std::pair<VolumeCommand, VOL> cmd) { volcmd = cmd.first; vol = cmd.second; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE void SetVolumeCommand(const ModCommand &other) { volcmd = other.volcmd; vol = other. vol; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE void SetEffectCommand(const EffectCommand c, const PARAM p) { command = c; param = p; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE void SetEffectCommand(const std::pair<EffectCommand, PARAM> cmd) { command = cmd.first; param = cmd.second; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE void SetEffectCommand(const ModCommand &other) { command = other.command; param = other.param; }

	void Set(NOTE n, INSTR ins, uint16 volcol, uint16 effectcol) { note = n; instr = ins; SetValueVolCol(volcol); SetValueEffectCol(effectcol); }

	uint16 GetValueVolCol() const { return GetValueVolCol(volcmd, vol); }
	static uint16 GetValueVolCol(uint8 volcmd, uint8 vol) { return static_cast<uint16>(volcmd << 8) + vol; }
	void SetValueVolCol(const uint16 val) { volcmd = static_cast<VOLCMD>(val >> 8); vol = static_cast<uint8>(val & 0xFF); }

	uint16 GetValueEffectCol() const { return GetValueEffectCol(command, param); }
	static uint16 GetValueEffectCol(uint8 command, uint8 param) { return static_cast<uint16>(command << 8) + param; }
	void SetValueEffectCol(const uint16 val) { command = static_cast<COMMAND>(val >> 8); param = static_cast<uint8>(val & 0xFF); }

	// Clears modcommand.
	void Clear() { memset(this, 0, sizeof(ModCommand)); }

	// Returns true if modcommand is empty, false otherwise.
	bool IsEmpty() const
	{
		if(note != NOTE_NONE || instr != 0 || volcmd != VOLCMD_NONE || command != CMD_NONE)
			return false;
		for(const auto &effect : extra)
		{
			if(effect.first != CMD_NONE)
				return false;
		}
		return true;
	}

	// Returns true if instrument column represents plugin index.
	bool IsInstrPlug() const { return IsPcNote(); }

	// Returns true if and only if note is NOTE_PC or NOTE_PCS.
	bool IsPcNote() const { return IsPcNote(note); }
	static bool IsPcNote(NOTE note) { return note == NOTE_PC || note == NOTE_PCS; }

	// Returns true if and only if note is a valid musical note.
	bool IsNote() const { return mpt::is_in_range(note, NOTE_MIN, NOTE_MAX); }
	static bool IsNote(NOTE note) { return mpt::is_in_range(note, NOTE_MIN, NOTE_MAX); }
	// Returns true if and only if note is a valid special note.
	bool IsSpecialNote() const { return mpt::is_in_range(note, NOTE_MIN_SPECIAL, NOTE_MAX_SPECIAL); }
	static bool IsSpecialNote(NOTE note) { return mpt::is_in_range(note, NOTE_MIN_SPECIAL, NOTE_MAX_SPECIAL); }
	// Returns true if and only if note is a valid musical note or the note entry is empty.
	bool IsNoteOrEmpty() const { return note == NOTE_NONE || IsNote(); }
	static bool IsNoteOrEmpty(NOTE note) { return note == NOTE_NONE || IsNote(note); }
	// Returns true if any of the commands in this cell trigger a tone portamento.
	// Смотрит все колонки эффектов: портаменто к ноте во второй колонке тоже не даёт ноте начаться заново.
	bool IsTonePortamento() const
	{
		const auto isTonePorta = [](EffectCommand cmd) { return cmd == CMD_TONEPORTAMENTO || cmd == CMD_TONEPORTAVOL || cmd == CMD_TONEPORTA_DURATION; };
		return volcmd == VOLCMD_TONEPORTAMENTO || isTonePorta(command)
			|| std::any_of(extra.begin(), extra.end(), [&](const auto &effect) { return isTonePorta(effect.first); });
	}
	// Returns true if any commands in this cell trigger any sort of pitch slide / portamento.
	bool IsAnyPitchSlide() const;
	// Returns true if the cell contains a sliding or otherwise continuous effect command.
	bool IsContinousCommand(const CSoundFile &sndFile) const;
	bool IsContinousVolColCommand() const;
	// Returns true if the cell contains a sliding command with separate up/down nibbles.
	bool IsSlideUpDownCommand() const;
	// Returns true if the cell contains an effect command that may affect the global state of the module.
	bool IsGlobalCommand() const { return IsGlobalCommand(command, param); }
	static bool IsGlobalCommand(COMMAND command, PARAM param);
	// Returns true if the cell contains an effect command whose parameter is divided into two nibbles
	bool CommandHasTwoNibbles() const { return CommandHasTwoNibbles(command); }
	static bool CommandHasTwoNibbles(COMMAND command);
	// Returns true if the command is a regular volume slide
	bool IsNormalVolumeSlide() const { return command == CMD_VOLUMESLIDE || command == CMD_VIBRATOVOL || command == CMD_TONEPORTAVOL; }

	// Returns true if the note is inside the Amiga frequency range
	bool IsAmigaNote() const { return IsAmigaNote(note); }
	static bool IsAmigaNote(NOTE note) { return !IsNote(note) || (note >= NOTE_MIDDLEC - 12 && note < NOTE_MIDDLEC + 24); }

	static EffectType GetEffectType(COMMAND cmd);
	EffectType GetEffectType() const { return GetEffectType(command); }
	static EffectType GetVolumeEffectType(VOLCMD volcmd);
	EffectType GetVolumeEffectType() const { return GetVolumeEffectType(volcmd); }

	// Convert a complete ModCommand item from one format to another
	void Convert(MODTYPE fromType, MODTYPE toType, const CSoundFile &sndFile);
	// Convert MOD/XM Exx to S3M/IT Sxx
	void ExtendedMODtoS3MEffect();
	// Convert S3M/IT Sxx to MOD/XM Exx
	void ExtendedS3MtoMODEffect();

	// "Importance" of every FX command. Table is used for importing from formats with multiple effect columns
	// and is approximately the same as in SchismTracker.
	static size_t GetEffectWeight(COMMAND cmd);
	// Try to convert a an effect into a volume column effect. Returns converted effect on success.
	[[nodiscard]] static std::pair<VolumeCommand, VOL> ConvertToVolCommand(const EffectCommand effect, PARAM param, bool force);
	// Takes two "normal" effect commands and converts them to volume column + effect column commands. Returns the dropped command + param (CMD_NONE if nothing had to be dropped).
	std::pair<EffectCommand, PARAM> FillInTwoCommands(EffectCommand effect1, uint8 param1, EffectCommand effect2, uint8 param2, bool allowLowResOffset = false);
	// Try to combine two commands into one. Returns true on success and the combined command is placed in eff1 / param1.
	static bool CombineEffects(EffectCommand &eff1, uint8 &param1, EffectCommand &eff2, uint8 &param2);

public:
	// Сколько эффектов помещается в строку. У Furnace их до восьми, у нас
	// четыре: первый лежит в command/param, остальные в extra. Всё, что считает
	// эффекты, ходит через Effects(), GetEffect() и SetEffect(). Редактор узоров
	// держит под них колонки PatternCursor::effectColumn..paramColumn4.
	static constexpr uint8 NumEffects = 4;

	uint8 note = NOTE_NONE;
	uint8 instr = 0;
	VolumeCommand volcmd = VOLCMD_NONE;
	EffectCommand command = CMD_NONE;
	uint8 vol = 0;
	uint8 param = 0;
	std::array<std::pair<EffectCommand, uint8>, NumEffects - 1> extra{};

	static constexpr uint8 Effects() { return NumEffects; }

	std::pair<EffectCommand, uint8> GetEffect(uint8 slot) const
	{
		if(slot == 0)
			return {command, param};
		return slot <= extra.size() ? extra[slot - 1] : std::pair<EffectCommand, uint8>{CMD_NONE, uint8(0)};
	}

	bool HasPluginRamp() const
	{
		return IsPcNote() && std::any_of(extra.begin(), extra.end(), [](const auto &effect) { return effect.first == CMD_PC_RAMP; });
	}

	void SetEffect(uint8 slot, EffectCommand cmd, uint8 value)
	{
		if(slot == 0)
		{
			command = cmd;
			param = value;
		} else if(slot <= extra.size())
		{
			extra[slot - 1] = {cmd, value};
		}
	}

	// Первый свободный слот эффекта, или NumEffects, если все заняты.
	uint8 FreeEffectSlot() const
	{
		if(command == CMD_NONE)
			return 0;
		for(uint8 i = 0; i < extra.size(); i++)
		{
			if(extra[i].first == CMD_NONE)
				return static_cast<uint8>(i + 1);
		}
		return NumEffects;
	}
};

OPENMPT_NAMESPACE_END
