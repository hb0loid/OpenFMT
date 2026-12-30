/*
 * OPL.h
 * -----
 * Purpose: Translate data coming from OpenMPT's mixer into OPL commands to be sent to the Opal emulator.
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "Snd_defs.h"
#include "FMOperatorState.h"

OPENMPT_NAMESPACE_BEGIN

class Opal;
class OPN2;
class SN76489;
class AY8910;
class OFM8;
struct ModSample;
struct ModChannel;

class OPL
{
public:
	enum OPLRegisters : uint8
	{
		// Operators (combine with result of OperatorToRegister)
		AM_VIB          = 0x20,  // AM / VIB / EG / KSR / Multiple (0x20 to 0x35)
		KSL_LEVEL       = 0x40,  // KSL / Total level (0x40 to 0x55)
		ATTACK_DECAY    = 0x60,  // Attack rate / Decay rate (0x60 to 0x75)
		SUSTAIN_RELEASE = 0x80,  // Sustain level / Release rate (0x80 to 0x95)
		WAVE_SELECT     = 0xE0,  // Wave select (0xE0 to 0xF5)

		// Channels (combine with result of ChannelToRegister)
		FNUM_LOW            = 0xA0,  // F-number low bits (0xA0 to 0xA8)
		KEYON_BLOCK         = 0xB0,  // F-number high bits / Key on / Block (octave) (0xB0 to 0xB8)
		FEEDBACK_CONNECTION = 0xC0,  // Feedback / Connection (0xC0 to 0xC8)

		TREMOLO_VIBRATO_DEPTH = 0xBD,  // Tremolo Depth / Vibrato Depth / Percussion Mode / BD/SD/TT/CY/HH Key-On
	};

	enum OPLValues : uint8
	{
		// AM_VIB
		TREMOLO_ON       = 0x80,
		VIBRATO_ON       = 0x40,
		SUSTAIN_ON       = 0x20,
		KSR              = 0x10,  // Key scaling rate
		MULTIPLE_MASK    = 0x0F,  // Frequency multiplier

		// KSL_LEVEL
		KSL_MASK         = 0xC0,  // Envelope scaling bits
		TOTAL_LEVEL_MASK = 0x3F,  // Strength (volume) of OP

		// ATTACK_DECAY
		ATTACK_MASK      = 0xF0,
		DECAY_MASK       = 0x0F,

		// SUSTAIN_RELEASE
		SUSTAIN_MASK     = 0xF0,
		RELEASE_MASK     = 0x0F,

		// KEYON_BLOCK
		KEYON_BIT        = 0x20,

		// FEEDBACK_CONNECTION
		FEEDBACK_MASK    = 0x0E,  // Valid just for first OP of a voice
		CONNECTION_BIT   = 0x01,
		VOICE_TO_LEFT    = 0x10,
		VOICE_TO_RIGHT   = 0x20,
		STEREO_BITS      = VOICE_TO_LEFT | VOICE_TO_RIGHT,
	};

	using Register = uint16;
	using Value = uint8;

	class IRegisterLogger
	{
	public:
		virtual void Port(CHANNELINDEX c, Register reg, Value value) = 0;
		virtual void MoveChannel(CHANNELINDEX from, CHANNELINDEX to) = 0;
		virtual ~IRegisterLogger() {}
	};

	explicit OPL(uint32 sampleRate);
	explicit OPL(IRegisterLogger &logger);
	~OPL();

	void Initialize(uint32 sampleRate);
	// chipVolume — массив на ChipKinds элементов, громкость каждого чипа в 8.8.
	void Mix(int32 *buffer, size_t count, uint32 volumeFactorQ16, const ModChannel *channels, const uint16 *chipVolume, class ChannelScopes *scopes = nullptr, const struct ChipRoute *route = nullptr);

	void NoteOff(CHANNELINDEX c);
	void NoteCut(CHANNELINDEX c, bool unassign = true);
	void Frequency(CHANNELINDEX c, uint32 milliHertz, bool keyOff, bool beatingOscillators);
	void Volume(CHANNELINDEX c, uint8 vol, bool applyToModulator, uint8 fmLoss = 0);
	int8 Pan(CHANNELINDEX c, int32 pan);
	// Голос с плавной панорамой (OFM8), а не «лево / центр / право».
	bool HasSmoothPan(CHANNELINDEX c) const;
	void Patch(CHANNELINDEX c, const OPLPatch &patch, const OPLPatch *pair = nullptr, const OPLVoiceExtra &release = NoOPLVoiceExtra, uint8 opMute = 0);
	void Patch(CHANNELINDEX c, const ModSample &sample);
	// Сколько чипов YM2612 и YM2151 у песни (полифония), 1..4.
	// opl — чипов OPL3: на каждом 18 голосов, из них до 6 в четыре оператора.
	void SetFMChipCount(uint8 opn2, uint8 opm, uint8 psg = 1, uint8 opl = 1);
	void SetFMFnumFloor(uint16 floor);
	void SetFMDac(FMDac dac);
	void SetFMLongReset(bool longReset);
	bool IsActive(CHANNELINDEX c) const;
	void MoveChannel(CHANNELINDEX from, CHANNELINDEX to);
	void Reset();
	void MuteVoice(CHANNELINDEX c, bool muted);
	// Множитель 0..1 поверх громкости канала, одинаково слышный у любого чипа: громкость дорожек и графы
	// таймлайна (Fade) и громкость инструментов с линейным законом (LinearVolume). Вызывается перед Volume.
	void Fade(CHANNELINDEX c, float gain) { SetGain(c, m_trackGain, gain); }
	void LinearVolume(CHANNELINDEX c, float gain);
	void PSGNoiseMode(CHANNELINDEX c, uint8 mode);
	// AY/SSG: режим голоса, период шума, форма и период огибающей чипа.
	void SSGMode(CHANNELINDEX c, uint8 mode);
	void SSGNoise(CHANNELINDEX c, uint8 period);
	// Скольжение AY в единицах периода (патчи с ayPeriodPitch).
	void AYPeriodSlide(CHANNELINDEX c, int32 offset);
	// Высота канала PSG без вибрато и подстройки (0 — не нужна) и громкость
	// после конца макроса, как у Furnace. Ставится перед Frequency.
	void PSGFurnaceState(CHANNELINDEX c, uint32 baseMilliHertz, bool directVolume);
	void SSGEnvelopeShape(CHANNELINDEX c, uint8 shape);
	void SSGEnvelopePeriod(CHANNELINDEX c, uint8 value, bool high);
	bool HasExtFMEffects(CHANNELINDEX c);
	void FMOperatorLevel(CHANNELINDEX c, uint8 op, uint8 level);
	// Эффекты OPL Furnace: поле оператора; op — место в голосе 0–3 (у двух
	// операторов 0–1), -1 — все. Правка живёт в канале до смены инструмента.
	enum class OPLField : uint8 { Mult, Wave, Attack, Decay, SustainLevel, Release, AM, Vib, Sustain, KSR, KSL, Level };
	void OPLOperatorParam(CHANNELINDEX c, OPLField field, int8 op, uint8 value);
	// 0 — глубина AM, 1 — глубина вибрато (общие на чип), 2 — обратная связь.
	// То же для голоса YM2612, YM2151 и YM2414 (см. OPLParam). false — голос не YM.
	bool FMVoiceParam(CHANNELINDEX c, uint8 field, uint8 op, uint8 value);
	void OPLChannelParam(CHANNELINDEX c, uint8 what, uint8 value);
	void FMExtOperatorDecay(CHANNELINDEX c, uint8 op, uint8 rate, bool second);
	void FMLfoDepth(CHANNELINDEX c, uint8 depth);
	void FMInstrumentLfo(CHANNELINDEX c, uint8 what, uint16 value);  // what: 0 — вибрато, 1 — тремоло, 2 — скорость; глубины только у OFM8
	void FMLfoSpeed(uint8 speed);
	// Частота LFO YM2151 (LFRQ); 0 держит LFO в сбросе, как 1700 у Furnace.
	void FMOpmLfo(uint8 rate);
	// Шум YM2151 на канале: 0 — выключен, 1–32 — частота.
	void FMNoise(CHANNELINDEX c, uint8 value);
	// Фаза LFO YM2612 после перемотки: счётчик чипа и его ход за seconds.
	void FMLfoCounter(uint32 counter);
	// Время песни в выходных отсчётах — для общих счётчиков чипов после перемотки.
	void FMSongClock(uint64 frames);
	// Нота канала, только что нажатая после перемотки, звучит уже frames выходных отсчётов
	// и ticks тиков: макросы, огибающие и фазы голоса встают на свои места сразу, без
	// расчёта звука.
	void SkipAhead(CHANNELINDEX c, uint32 milliHertz, bool beatingOscillators, uint64 frames, uint32 ticks, bool more = false);
	static uint32 FMLfoAdvance(uint32 counter, uint8 speed, double seconds);
	bool HasChipVoiceOverflow() const;
	// Громкость операторов голоса OFM8 на канале, см. OFM8::GetActivity.
	// Где сейчас огибающие операторов голоса любого FM-чипа.
	void GetOperatorStates(CHANNELINDEX c, FMOperatorStates &states) const;
	void GetOFM8Activity(CHANNELINDEX c, std::array<uint8, 8> &activity) const;

	// A list of all registers for channels and operators if oplCh == 0xFF, otherwise all registers for the given channel and its operators
	static std::vector<Register> AllVoiceRegisters(uint8 oplCh = 0xFF);
	// Returns voice for given register, or 0xFF if it's not a voice-specific register
	static uint8 RegisterToVoice(Register reg);
	// Returns register without any voice offset, so as if it was triggering the first voice
	static Register StripVoiceFromRegister(Register reg);

protected:
	static Register ChannelToRegister(uint8 oplCh);
	static Register OperatorToRegister(uint8 oplCh);
	static uint8 CalcVolume(uint8 trackerVol, uint8 kslVolume);
	uint8 GetVoice(CHANNELINDEX c) const;
	uint8 AllocateVoice(CHANNELINDEX c, bool fourOp = false);
	// Пары OPL3 в четыре оператора: первый канал пары 0–2 или 9–11, второй — на 3 дальше.
	static bool CanPair(uint8 oplCh) { return (oplCh % 9) < 3; }
	bool IsPairSecondary(uint8 oplCh) const { return (oplCh % 9) >= 3 && (oplCh % 9) < 6 && m_fourOp[oplCh - 3]; }
	void SetFourOp(CHANNELINDEX c, uint8 primary, bool enable);
	uint8 AllocatePair(CHANNELINDEX c);
	void Port(CHANNELINDEX c, Register reg, Value value);

	enum
	{
		OPL_CHANNELS = 18,       // 9 for OPL2 or 18 for OPL3
		OPL_MAX_CHIPS = 4,
		OPL_ALL_CHANNELS = OPL_CHANNELS * OPL_MAX_CHIPS,
		OPL_CHANNEL_CUT = 0x80,  // Indicates that the channel has been cut and used as a hint to re-use the channel for the same tracker channel if possible
		OPL_CHANNEL_MASK = 0x7F,
		OPL_CHANNEL_INVALID = 0xFF,
		OPL_BASERATE = 49716,
	};

	std::unique_ptr<Opal> m_opl;
	// Второй и следующие чипы OPL3. Голос чипа n — канал n * 18 + k, его
	// регистры — с номером чипа в битах от 9-го.
	std::array<std::unique_ptr<Opal>, OPL_MAX_CHIPS - 1> m_moreOpl;
	uint8 m_oplCount = 1;
	Opal *OplChip(size_t chip) const { return chip ? m_moreOpl[chip - 1].get() : m_opl.get(); }
	uint8 OplVoices() const { return static_cast<uint8>(m_oplCount * OPL_CHANNELS); }
	std::unique_ptr<OPN2> m_opn2;
	std::array<uint8, 3> m_fmChipCount{1, 1, 1};
	uint16 m_fmFnumFloor = 1024;
	FMDac m_fmDac = FMDac::YM3438;
	bool m_fmLongReset = true;
	std::unique_ptr<SN76489> m_psg;
	std::unique_ptr<AY8910> m_ay;
	std::unique_ptr<OFM8> m_ofm8;
	uint32 m_sampleRate = OPL_BASERATE;
	uint64 m_songFrames = 0;  // Выходных отсчётов с начала песни: чип FM заводится позже
	IRegisterLogger *m_logger = nullptr;

	std::array<uint8, OPL_ALL_CHANNELS> m_KeyOnBlock;
	std::array<uint32, OPL_ALL_CHANNELS> m_strike{};
	uint32 m_strikes = 0;  // Сколько нот взято, см. FMOperatorState
	std::array<CHANNELINDEX, OPL_ALL_CHANNELS> m_OPLtoChan;
	std::array<uint8, MAX_CHANNELS> m_ChanToOPL;
	std::array<OPLPatch, OPL_ALL_CHANNELS> m_Patches;
	// Голос в четыре оператора: у первого канала пары true, патч второй
	// половины лежит в m_Patches второго канала.
	std::array<bool, OPL_ALL_CHANNELS> m_fourOp{};
	std::array<uint8, OPL_MAX_CHIPS> m_fourOpMask{};
	std::array<OPLVoiceExtra, OPL_ALL_CHANNELS> m_release{};
	std::array<bool, OPL_ALL_CHANNELS> m_releaseWritten{};
	void WriteRelease(CHANNELINDEX c, uint8 oplCh, bool released);
	// Заглушённые операторы голоса (бит 0 — оператор 1): в редакторе и нулевой громкостью.
	std::array<uint8, OPL_ALL_CHANNELS> m_editorMute{}, m_volumeMute{};
	static constexpr uint8 MuteFade = 127;
	std::array<uint8, MAX_CHANNELS> m_fade{};  // Fade и LinearVolume вместе, шаги TL
	std::array<float, MAX_CHANNELS> m_trackGain, m_linearGain, m_gain;  // m_gain — их произведение
	void SetGain(CHANNELINDEX c, std::array<float, MAX_CHANNELS> &part, float gain);
	void UpdateOperatorMute(uint8 oplCh);
	bool IsOutput(uint8 oplCh, uint8 op) const;
	uint8 m_depth = 0;  // Биты глубины AM и вибрато регистра 0xBD

	// Патч голоса в канале трекера с правками эффектов. Как у Furnace, правки
	// держатся, пока канал не сменит инструмент (сэмпл).
	struct ChannelPatch
	{
		const ModSample *sample = nullptr;
		std::array<OPLPatch, 2> base{}, cur{};
		bool fourOp = false;
	};
	std::array<ChannelPatch, MAX_CHANNELS> m_chanPatch;

	// Макросы Furnace у голосов OPL, YM и OFM8, по каналу трекера.
	struct MacroVoice
	{
		std::shared_ptr<const PSGPatch> patch;
		std::array<PSGMacroState, PSGPatch::Count> state{};
		std::shared_ptr<const FMMacroSet> set;
		std::vector<FurnaceMacroState> setState;
		bool keyed = false, released = false;
		bool restarted = false;  // На этом тике макрос начал ноту заново
		int32 arpeggio = 0, pitchOffset = 0;
		std::array<int32, 4> opArpeggio{}, opPitch{};  // Операторы YM2414 со своей высотой
		bool Active() const { return patch || set; }
	};
	std::array<MacroVoice, MAX_CHANNELS> m_macros;
	void SetMacros(CHANNELINDEX c, const ModSample &sample);
	uint32 ApplyMacros(CHANNELINDEX c, uint32 milliHertz, bool keyOff, bool &restart);

	std::array<bool, OPL_ALL_CHANNELS> m_voicePending{};
	std::array<bool, MAX_CHANNELS> m_voiceLost{};
	bool m_voiceOverflow = false;
	bool m_isActive = false;
};

OPENMPT_NAMESPACE_END
