/*
 * FamiTracker.h
 * -------------
 * Purpose: FamiTracker / 0CC / Dn-FamiTracker playback for imported modules.
 * Notes  : Песня FamiTracker лежит в обычных узорах и инструментах OpenMPT, но
 *          играет её не движок OpenMPT, а перенесённый сюда драйвер
 *          Dn-FamiTracker 0.5.0.2: обработчики каналов (ChannelHandler,
 *          Channels2A03), макросы инструментов (SeqInstHandler) и ядро 2A03 из
 *          nsfplay. У FamiTracker один и тот же период канала меняют и макросы
 *          (арпеджио ставит его по ноте, макрос высоты прибавляет), и эффекты
 *          (слайды, вибрато), поэтому состояние канала держится здесь целиком.
 *          Движок OpenMPT отдаёт строку на первом тике и зовёт Tick() каждый тик.
 *          Код драйвера — FamiTracker (C) 2005-2020 Jonathan Liss, 0CC-FamiTracker
 *          (C) 2014-2018 HertzDevil, Dn-FamiTracker (C) 2020-2024 D.P.C.M.,
 *          GPL-2.0-or-later.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "BlipKernel.h"
#include "ChannelScopes.h"
#include "ModChannel.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace FamiTracker
{

inline constexpr int NoteCount = 96;
inline constexpr int MaxInstruments = 64;
inline constexpr int HoldInstrument = 0xFF;
inline constexpr int MaxVolume = 0x10;
inline constexpr int MaxEffectColumns = 4;
inline constexpr int VolColumnShift = 3;
inline constexpr int VolColumnMax = 0x7F;
inline constexpr int EchoBufferLength = 3;
inline constexpr uint32 ClockNTSC = 1789773;

// Порядок эффектов — как внутри 0CC и Dn (файлы FT 0.5.0+ переставлены при чтении).
enum Effect : uint8
{
	EF_NONE = 0, EF_SPEED, EF_JUMP, EF_SKIP, EF_HALT, EF_VOLUME, EF_PORTAMENTO, EF_PORTAOFF,
	EF_SWEEPUP, EF_SWEEPDOWN, EF_ARPEGGIO, EF_VIBRATO, EF_TREMOLO, EF_PITCH, EF_DELAY, EF_DAC,
	EF_PORTA_UP, EF_PORTA_DOWN, EF_DUTY_CYCLE, EF_SAMPLE_OFFSET, EF_SLIDE_UP, EF_SLIDE_DOWN,
	EF_VOLUME_SLIDE, EF_NOTE_CUT, EF_RETRIGGER, EF_DELAYED_VOLUME, EF_FDS_MOD_DEPTH,
	EF_FDS_MOD_SPEED_HI, EF_FDS_MOD_SPEED_LO, EF_DPCM_PITCH, EF_SUNSOFT_ENV_TYPE,
	EF_SUNSOFT_ENV_HI, EF_SUNSOFT_ENV_LO, EF_SUNSOFT_NOISE, EF_VRC7_PORT, EF_VRC7_WRITE,
	EF_NOTE_RELEASE, EF_GROOVE, EF_TRANSPOSE, EF_N163_WAVE_BUFFER, EF_FDS_VOLUME,
	EF_FDS_MOD_BIAS, EF_PHASE_RESET, EF_HARMONIC, EF_TARGET_VOLUME_SLIDE,
	EF_COUNT
};

// Как note_t у FT: 13 — отпускание («===» в тексте FT), 14 — обрыв («---»).
enum Note : uint8 { NONE = 0, NOTE_C = 1, NOTE_B = 12, RELEASE = 13, HALT = 14, ECHO = 15 };

enum SeqType { SEQ_VOLUME, SEQ_ARPEGGIO, SEQ_PITCH, SEQ_HIPITCH, SEQ_DUTYCYCLE, SEQ_COUNT };
enum ArpSetting { SETTING_ARP_ABSOLUTE, SETTING_ARP_FIXED, SETTING_ARP_RELATIVE, SETTING_ARP_SCHEME };
enum PitchSetting { SETTING_PITCH_RELATIVE, SETTING_PITCH_ABSOLUTE };
inline constexpr int ArpSchemeMax = 36;

enum InstType : uint8 { INST_NONE = 0, INST_2A03 = 1, INST_VRC6, INST_VRC7, INST_FDS, INST_N163, INST_S5B };

// Биты расширений (SNDCHIP_*).
inline constexpr uint8 ChipVRC6 = 1, ChipVRC7 = 2, ChipFDS = 4, ChipMMC5 = 8, ChipN163 = 16, ChipS5B = 32;
// Режимы канала 5B в старших битах скважности (S5B_MODE_*).
inline constexpr int S5BModeEnvelope = 0x20, S5BModeSquare = 0x40, S5BModeNoise = 0x80;
inline constexpr int SettingVolume64Steps = 1;

// Каналы в порядке FamiTracker (CHANID_*).
enum ChannelID : uint8
{
	CH_SQUARE1, CH_SQUARE2, CH_TRIANGLE, CH_NOISE, CH_DPCM,
	CH_N163_1, CH_N163_2, CH_N163_3, CH_N163_4, CH_N163_5, CH_N163_6, CH_N163_7, CH_N163_8,
	CH_FDS,
	// Дальше — в порядке добавления, а не как у FT: номера уже записаны в .mptm.
	CH_VRC6_PULSE1, CH_VRC6_PULSE2, CH_VRC6_SAWTOOTH,
	CH_MMC5_SQUARE1, CH_MMC5_SQUARE2,
	CH_S5B_1, CH_S5B_2, CH_S5B_3,
	CH_VRC7_1, CH_VRC7_2, CH_VRC7_3, CH_VRC7_4, CH_VRC7_5, CH_VRC7_6,
	CH_COUNT,
	CH_COUNT2A03 = CH_N163_1,
};
inline constexpr int N163MaxWaveSize = 240, N163MaxWaveCount = 64;

inline int MidiNote(int octave, int note) { return octave * 12 + note - 1; }
inline int NoteOf(int midi) { return (midi % 12 + 12) % 12 + 1; }
inline int OctaveOf(int midi) { int x = midi / 12; if(midi < 0 && (midi % 12)) --x; return x; }

struct Sequence
{
	std::vector<int8> items;
	int loop = -1, release = -1, setting = 0;
};

struct DSample
{
	std::string name;
	std::vector<uint8> data;
};

struct DPCMKey
{
	uint8 sample = 0;  // 1-based, 0 — нет
	uint8 pitch = 0;   // бит 7 — петля
	int8 delta = -1;
};

struct Instrument
{
	InstType type = INST_NONE;
	std::array<std::shared_ptr<const Sequence>, SEQ_COUNT> seq{};
	std::array<std::array<DPCMKey, 12>, 8> keys{};
	std::vector<std::shared_ptr<const DSample>> samples;  // все сэмплы песни, по номеру
	// N163
	int waveSize = 32, wavePos = 0;
	std::vector<std::array<int8, N163MaxWaveSize>> waves;
	// FDS: волна, таблица модуляции, скорость, глубина и задержка модуляции
	std::array<int8, 64> fdsWave{};
	std::array<int8, 32> fdsMod{};
	int modSpeed = 0, modDepth = 0, modDelay = 0;
	// VRC7: встроенный патч (0 — свой) и 8 регистров своего патча (по умолчанию — синус, как у Dn)
	int vrc7Patch = 0;
	std::array<uint8, 8> vrc7Regs{0x01, 0x21, 0x00, 0x00, 0x00, 0xF0, 0x00, 0x0F};
};

struct ChanNote
{
	uint8 note = NONE, octave = 0, instrument = MaxInstruments, vol = MaxVolume;
	std::array<uint8, MaxEffectColumns> effNumber{}, effParam{};
	std::shared_ptr<const Instrument> inst;  // инструмент ячейки, если он есть в песне
};

// Таблицы периодов и вибрато — как CSoundGen::DocumentPropertiesChanged.
struct Tables
{
	std::array<uint32, NoteCount> ntsc{}, n163{}, fds{}, saw{}, s5b{};
	std::array<uint32, 12> vrc7{};  // F-number ноты в октаве (CDetuneVRC7)
	std::array<int, 256> vibrato{};
	bool newVibrato = true;

	void Setup(bool newVibratoStyle, int n163Channels, int semitone = 0, int cent = 0);
};

class APU;

// Общие регистры 5B (статические поля CChannelHandlerS5B): шум, режимы, огибающая.
struct S5BShared
{
	int modes = 0, noiseFreq = 0, noisePrev = -1, defaultNoise = 0;
	unsigned char envFreqHi = 0, envFreqLo = 0;
	bool envTrigger = false;
	int envType = 0;
};

// Общий свой патч VRC7 (статические поля CChannelHandlerVRC7) и запись в него эффектами Hxx/Ixx.
struct VRC7Shared
{
	bool regsDirty = false;
	uint8 patchFlag = 0;
	std::array<uint8, 8> patchRegs{};
};

// Порт CChannelHandler со всеми подклассами 2A03 и CSeqInstHandler.
class Channel
{
public:
	Channel(ChannelID id, int maxPeriod, int maxVolume) : m_id(id), m_iMaxPeriod(maxPeriod), m_iMaxVolume(maxVolume) {}
	virtual ~Channel() = default;

	void Init(APU *apu, const Tables *tables) { m_apu = apu; m_tables = tables; m_bNewVibratoMode = tables->newVibrato; }
	void PlayNote(ChanNote note, int effColumns);
	virtual void SetChannelCount(int) {}
	void ProcessChannel();
	virtual void RefreshChannel() = 0;
	void FinishTick() { m_bTrigger = false; }
	virtual void ResetChannel();
	ChannelID ID() const { return m_id; }

protected:
	// --- CChannelHandler ---
	virtual void HandleNoteData(ChanNote &note, int effColumns);
	virtual bool HandleEffect(uint8 effCmd, uint8 effParam);
	virtual void HandleEmptyNote() = 0;
	virtual void HandleCut() = 0;
	virtual void HandleRelease() = 0;
	virtual void HandleNote(int note, int octave);
	virtual void SetupSlide();
	virtual bool CreateInstHandler(InstType type);
	virtual int TriggerNote(int note);
	virtual int LimitPeriod(int period) const { return LimitRawPeriod(period); }
	virtual int LimitRawPeriod(int period) const { return std::min(std::max(period, 0), m_iMaxPeriod); }
	virtual int ConvertDuty(int duty) const { return duty; }
	virtual void ClearRegisters() = 0;
	virtual int CalculatePeriod() const;

	bool HandleDelay(ChanNote &note, int effColumns);
	virtual bool HandleInstrument(bool trigger, bool newInstrument);
	void WriteEchoBuffer(const ChanNote &note, int pos, int effColumns);
	virtual int RunNote(int octave, int note);
	void CutNote();
	void ReleaseNote();
	int GetVibrato() const;
	int GetTremolo() const;
	int GetFinePitch() const { return 0x80 - m_iFinePitch; }
	int LimitVolume(int volume) const;
	void WriteRegister(uint16 reg, uint8 value);

	void UpdateDelay();
	void UpdateNoteCut();
	virtual void UpdateNoteRelease();
	void UpdateNoteVolume();
	void UpdateTranspose();
	void UpdateVolumeSlide();
	void UpdateTargetVolumeSlide();
	void UpdateVibratoTremolo();
	void UpdateEffects();

public:
	// --- CChannelHandlerInterface (для макросов) ---
	void SetPeriod(int period) { m_iPeriod = LimitPeriod(period); }
	int GetPeriod() const { return m_iPeriod; }
	void SetNote(int note) { m_iNote = note; }
	int GetNote() const { return m_iNote; }
	void SetVolume(int volume) { m_iInstVolume = volume; }
	void SetDutyPeriod(int duty) { m_iDutyPeriod = ConvertDuty(duty); }
	unsigned char GetArpParam() const { return m_iEffect == EF_ARPEGGIO ? m_iEffectParam : 0; }
	bool IsActive() const { return m_bGate; }
	bool IsReleasing() const { return m_bRelease; }
	int DoTriggerNote(int note) { return TriggerNote(note); }
	int GetDutyPeriod() const { return m_iDutyPeriod; }

	// N163
	virtual void SetWaveLength(int) {}
	virtual void SetWavePosition(int) {}
	virtual void SetWaveCount(int) {}
	virtual void FillWaveRAM(const uint8 *, int) {}
	// FDS
	virtual void SetFMSpeed(int) {}
	virtual void SetFMDepth(int) {}
	virtual void SetFMDelay(int) {}
	virtual void FillFDSWave(const int8 *) {}
	virtual void FillFDSModTable(const int8 *) {}

	// DPCM
	virtual void WriteDCOffset(unsigned char) {}
	virtual void SetLoopOffset(unsigned char) {}
	virtual void PlaySample(const DSample &, int) {}
	// 5B
	virtual void SetNoiseFreq(int) {}
	void SetS5BShared(S5BShared *shared) { m_s5b = shared; }
	// VRC7
	virtual void SetPatch(int) {}
	virtual void SetCustomReg(size_t, uint8) {}
	void SetVRC7Shared(VRC7Shared *shared) { m_vrc7 = shared; }

protected:
	// --- CSeqInstHandler / CInstHandlerDPCM ---
	struct InstHandler
	{
		enum State { SEQ_STATE_DISABLED, SEQ_STATE_RUNNING, SEQ_STATE_END, SEQ_STATE_HALT };
		bool dpcm = false, n163 = false, fds = false, s5b = false, sawtooth = false;
		bool ignoreDuty = false;  // CSeqInstHandlerSawtooth: громкость в 64 шага
		bool vrc7 = false, vrc7Update = false;  // CInstHandlerVRC7: без макросов, только патч
		int defaultVolume = 0x0F, defaultDuty = 0;
		// CSeqInstHandlerN163: волна, записанная в RAM чипа, и прошлая.
		std::array<uint8, N163MaxWaveSize / 2> waveCurrent{}, wavePrevious{};
		bool forceUpdate = false;
		std::shared_ptr<const Instrument> instrument;
		std::array<const Sequence *, SEQ_COUNT> sequence{};
		std::array<State, SEQ_COUNT> seqState{};
		std::array<int, SEQ_COUNT> seqPointer{};
		int volume = 0x0F, noteOffset = 0, pitchOffset = 0, dutyParam = 0;
	};
	void InstLoad(std::shared_ptr<const Instrument> inst);
	void InstTrigger();
	void InstRelease();
	void InstUpdate();
	void ProcessSequence(int index, int setting, int value);
	void UpdateWave();
	void UpdateFDSTables();
	virtual int CalculateVolume() const;
	int CalculateFrequency(bool multiplyByHarmonic) const;

	ChannelID m_id;
	APU *m_apu = nullptr;
	S5BShared *m_s5b = nullptr;
	VRC7Shared *m_vrc7 = nullptr;
	const Tables *m_tables = nullptr;
	const uint32 *m_pNoteLookupTable = nullptr;
	std::unique_ptr<InstHandler> m_pInstHandler;
	InstType m_iInstTypeCurrent = INST_NONE;
	std::shared_ptr<const Instrument> m_pInstrument;  // инструмент по номеру m_iInstrument
	int m_iInstrument = 0;
	int m_iNote = 0, m_iPeriod = 0, m_iInstVolume = 0, m_iVolume = VolColumnMax, m_iDefaultVolume = 0;
	int m_iDefaultDuty = 0, m_iDutyPeriod = 0;
	int m_iMaxPeriod, m_iMaxVolume;
	bool m_bGate = false, m_bRelease = false, m_bTrigger = false, m_bForceReload = false;
	bool m_bNewVibratoMode = true;
	uint8 m_iEffect = EF_NONE;
	unsigned char m_iEffectParam = 0;
	int m_iPortaSpeed = 0, m_iPortaTo = 0, m_iArpState = 0;
	int m_iVibratoDepth = 0, m_iVibratoSpeed = 0, m_iVibratoPhase = 0;
	int m_iTremoloDepth = 0, m_iTremoloSpeed = 0, m_iTremoloPhase = 0;
	unsigned char m_iFinePitch = 0x80;
	int m_iVolSlide = 0, m_iVolSlideTarget = -1;
	bool m_bDelayEnabled = false;
	unsigned char m_cDelayCounter = 0;
	int m_iDelayEffColumns = 0;
	ChanNote m_cnDelayed;
	int m_iNoteCut = 0, m_iNoteRelease = 0, m_iNoteVolume = -1, m_iNewVolume = 0;
	int m_iTranspose = 0, m_iTransposeTarget = 0;
	bool m_bTransposeDown = false;
	int m_iHarmonic = 1;
	std::array<int, EchoBufferLength + 1> m_iEchoBuffer{};
};

// CChannelHandler2A03
class Channel2A03 : public Channel
{
public:
	using Channel::Channel;
	void ResetChannel() override;
protected:
	void HandleNoteData(ChanNote &note, int effColumns) override;
	bool HandleEffect(uint8 effNum, uint8 effParam) override;
	void HandleEmptyNote() override {}
	void HandleCut() override { CutNote(); }
	void HandleRelease() override { if(!m_bRelease) ReleaseNote(); }
	bool CreateInstHandler(InstType type) override;

	bool m_bHardwareEnvelope = false, m_bEnvelopeLoop = true, m_bResetEnvelope = false;
	int m_iLengthCounter = 1;
};

class Square2A03 final : public Channel2A03
{
public:
	explicit Square2A03(ChannelID id) : Channel2A03(id, 0x7FF, 0x0F) {}
	void RefreshChannel() override;
protected:
	void HandleNoteData(ChanNote &note, int effColumns) override;
	bool HandleEffect(uint8 effNum, uint8 effParam) override;
	void HandleEmptyNote() override { if(m_bSweeping) m_cSweep = static_cast<unsigned char>(m_iSweep); }
	void HandleNote(int note, int octave) override;
	void ClearRegisters() override;
	int ConvertDuty(int duty) const override;
	void ResetPhase();
	int Address() const { return 0x4000 + (m_id - CH_SQUARE1) * 4; }

	unsigned char m_cSweep = 0;
	bool m_bSweeping = false;
	int m_iSweep = 0;
	int m_iLastPeriod = 0xFFFF;
};

class Triangle2A03 final : public Channel2A03
{
public:
	Triangle2A03() : Channel2A03(CH_TRIANGLE, 0x7FF, 0x0F) {}
	void RefreshChannel() override;
	void ResetChannel() override { Channel2A03::ResetChannel(); m_iLinearCounter = -1; }
protected:
	bool HandleEffect(uint8 effNum, uint8 effParam) override;
	void ClearRegisters() override;
	int m_iLinearCounter = -1;
};

class Noise2A03 final : public Channel2A03
{
public:
	Noise2A03() : Channel2A03(CH_NOISE, 0x7FF, 0x0F) {}
	void RefreshChannel() override;
protected:
	void HandleNote(int note, int octave) override;
	void SetupSlide() override;
	int LimitPeriod(int period) const override { return period; }
	int LimitRawPeriod(int period) const override { return period; }
	int TriggerNote(int note) override { return note | 0x100; }
	void ClearRegisters() override;
};

class DPCM2A03 final : public Channel
{
public:
	DPCM2A03() : Channel(CH_DPCM, 0xF, 0x3F) {}
	void RefreshChannel() override;
	void WriteDCOffset(unsigned char delta) override { if(delta != 255 && m_cDAC == 255) m_cDAC = delta; }
	void SetLoopOffset(unsigned char loop) override { m_iLoopOffset = loop; }
	void PlaySample(const DSample &sample, int pitch) override;
	void ResetChannel() override { Channel::ResetChannel(); }
protected:
	void HandleNoteData(ChanNote &note, int effColumns) override;
	bool HandleEffect(uint8 effNum, uint8 effParam) override;
	void HandleEmptyNote() override {}
	void HandleCut() override { CutNote(); }
	void HandleRelease() override { m_bRelease = true; }
	void HandleNote(int note, int octave) override;
	bool CreateInstHandler(InstType type) override;
	void ClearRegisters() override;
	void TriggerSample() { m_bEnabled = true; m_bTriggerSample = true; QueueSample(); }
	void QueueSample() { m_iRetriggerCtr = m_iRetriggerPeriod ? m_iRetriggerPeriod + 1 : 0; }

	bool m_bEnabled = false, m_bTriggerSample = false;
	unsigned char m_cDAC = 255;
	int m_iRetriggerPeriod = 0, m_iRetriggerCtr = 0;
	int m_iCustomPitch = -1, m_iOffset = 0, m_iSampleLength = 0, m_iLoopOffset = 0, m_iLoopLength = 0, m_iLoop = 0;
};

// CChannelHandlerN163
class N163Channel final : public Channel
{
public:
	explicit N163Channel(ChannelID id) : Channel(id, 0xFFFF, 0x0F) {}
	void RefreshChannel() override;
	void ResetChannel() override;
	void SetChannelCount(int count) override { m_iChannels = count; }
	void SetWaveLength(int length) override { m_iWaveLen = length; }
	void SetWavePosition(int pos) override { m_iWavePosOld = pos; }
	void SetWaveCount(int count) override { m_iWaveCount = count; }
	void FillWaveRAM(const uint8 *buffer, int count) override;
protected:
	bool HandleEffect(uint8 effNum, uint8 effParam) override;
	bool HandleInstrument(bool trigger, bool newInstrument) override;
	void HandleEmptyNote() override {}
	void HandleCut() override { CutNote(); m_iNote = 0; m_bRelease = false; }
	void HandleRelease() override { if(!m_bRelease) ReleaseNote(); }
	void HandleNote(int note, int octave) override { Channel::HandleNote(note, octave); m_bLoadWave = false; }
	bool CreateInstHandler(InstType type) override;
	void SetupSlide() override;
	int ConvertDuty(int duty) const override;
	void ClearRegisters() override;
	int CalculatePeriod() const override;
	int Index() const { return m_id - CH_N163_1; }
	void WriteReg(int reg, int value);
	void SetAddress(int addr, bool autoInc);
	void WriteData(int data);
	void WriteData(int addr, int data);

	bool m_bDisableLoad = false, m_bResetPhase = false, m_bLoadWave = false;
	int m_iWaveLen = 4, m_iWavePos = 0, m_iWavePosOld = 0, m_iWaveCount = 0, m_iChannels = 1;
};

// CChannelHandlerFDS
class FDSChannel final : public Channel
{
public:
	FDSChannel() : Channel(CH_FDS, 0xFFF, 32) {}
	void RefreshChannel() override;
	void ResetChannel() override { m_pNoteLookupTable = m_tables->fds.data(); Channel::ResetChannel(); }
	void SetFMSpeed(int speed) override { m_iModulationSpeed = speed; }
	void SetFMDepth(int depth) override { m_iModulationDepth = depth; }
	void SetFMDelay(int delay) override { m_iModulationDelay = delay; }
	void FillFDSWave(const int8 *buffer) override;
	void FillFDSModTable(const int8 *buffer) override;
protected:
	void HandleNoteData(ChanNote &note, int effColumns) override;
	bool HandleEffect(uint8 effNum, uint8 effParam) override;
	void HandleEmptyNote() override {}
	void HandleCut() override { CutNote(); }
	void HandleRelease() override { if(!m_bRelease) ReleaseNote(); }
	bool CreateInstHandler(InstType type) override;
	int CalculateVolume() const override;
	int CalculatePeriod() const override { return CalculateFrequency(true); }
	void ClearRegisters() override;
	void WriteModTable();

	std::array<int8, 32> m_iModTable{};
	std::array<int8, 64> m_iWaveTable{};
	int m_iModulationSpeed = 0, m_iModulationDepth = 0, m_iModulationDelay = 0, m_iModulationOffset = 0;
	int m_iEffModDepth = -1, m_iEffModSpeedHi = -1, m_iEffModSpeedLo = -1;
	bool m_bAutoModulation = false, m_bVolModTrigger = false;
	int m_iVolModMode = 0, m_iVolModRate = 0;
};

// CChannelHandlerVRC6: два импульса и пила.
class VRC6Channel : public Channel
{
public:
	VRC6Channel(ChannelID id, int maxVolume) : Channel(id, 0xFFF, maxVolume) {}
	void ResetChannel() override;
protected:
	bool HandleEffect(uint8 effNum, uint8 effParam) override;
	void HandleEmptyNote() override {}
	void HandleCut() override { CutNote(); }
	void HandleRelease() override { if(!m_bRelease) ReleaseNote(); }
	bool CreateInstHandler(InstType type) override;
	void ClearRegisters() override;
	uint16 Address() const { return static_cast<uint16>(((m_id - CH_VRC6_PULSE1) << 12) + 0x9000); }
};

class VRC6Pulse final : public VRC6Channel
{
public:
	explicit VRC6Pulse(ChannelID id) : VRC6Channel(id, 0x0F) {}
	void RefreshChannel() override;
protected:
	int ConvertDuty(int duty) const override;
};

class VRC6Sawtooth final : public VRC6Channel
{
public:
	VRC6Sawtooth() : VRC6Channel(CH_VRC6_SAWTOOTH, 0x3F) {}
	void RefreshChannel() override;
protected:
	bool CreateInstHandler(InstType type) override;
	int CalculateVolume() const override;
};

// CChannelHandlerMMC5: как меандр 2A03, без свипа.
class MMC5Square final : public Channel2A03
{
public:
	explicit MMC5Square(ChannelID id) : Channel2A03(id, 0x7FF, 0x0F) {}
	void RefreshChannel() override;
protected:
	bool HandleEffect(uint8 effNum, uint8 effParam) override;
	int ConvertDuty(int duty) const override;
	void ClearRegisters() override;
	void ResetPhase();
	int Address() const { return 0x5000 + 4 * (m_id - CH_MMC5_SQUARE1); }
	int m_iLastPeriod = 0xFFFF;
};

// CChannelHandlerS5B
class S5BChannel final : public Channel
{
public:
	explicit S5BChannel(ChannelID id) : Channel(id, 0xFFF, 0x0F) {}
	void RefreshChannel() override;
	void ResetChannel() override;
	void SetNoiseFreq(int pitch) override { m_s5b->noiseFreq = pitch; }
protected:
	bool HandleEffect(uint8 effNum, uint8 effParam) override;
	void HandleEmptyNote() override {}
	void HandleCut() override { CutNote(); m_iDutyPeriod = S5BModeSquare; m_iNote = 0; }
	void HandleRelease() override { if(!m_bRelease) ReleaseNote(); }
	void HandleNote(int note, int octave) override;
	bool CreateInstHandler(InstType type) override;
	int CalculateVolume() const override;
	int ConvertDuty(int duty) const override;
	void ClearRegisters() override;
	void WriteReg(int reg, int value);
	void SetMode(int square, int noise);
	void UpdateAutoEnvelope(int period);
	void UpdateRegs();
	int Index() const { return m_id - CH_S5B_1; }

	bool m_bEnvelopeEnabled = false, m_bUpdate = false;
	int m_iAutoEnvelopeShift = 0;
};

// CChannelHandlerVRC7 / CVRC7Channel
class VRC7Channel final : public Channel
{
public:
	explicit VRC7Channel(ChannelID id) : Channel(id, (1 << 11) - 1, 15) {}
	void RefreshChannel() override;
	void ResetChannel() override { m_pNoteLookupTable = m_tables->vrc7.data(); Channel::ResetChannel(); }
	void SetPatch(int patch) override { m_iDutyPeriod = patch; }
	void SetCustomReg(size_t index, uint8 value) override;
protected:
	enum Command { CMD_NONE, CMD_NOTE_ON, CMD_NOTE_TRIGGER, CMD_NOTE_OFF, CMD_NOTE_HALT, CMD_NOTE_RELEASE };
	void HandleNoteData(ChanNote &note, int effColumns) override;
	bool HandleEffect(uint8 effNum, uint8 effParam) override;
	void HandleEmptyNote() override {}
	void HandleCut() override;
	void HandleRelease() override;
	void HandleNote(int note, int octave) override;
	int RunNote(int octave, int note) override;
	bool CreateInstHandler(InstType type) override;
	void SetupSlide() override;
	int CalculateVolume() const override;
	int CalculatePeriod() const override;
	void UpdateNoteRelease() override;
	int TriggerNote(int note) override;
	void ClearRegisters() override;
	void CorrectOctave();
	int GetFnum(int note) const { return static_cast<int>(m_pNoteLookupTable[note % 12]) << 2; }
	void RegWrite(int reg, int value);
	int Index() const { return m_id - CH_VRC7_1; }

	Command m_iCommand = CMD_NONE;
	int m_iPatch = -1;
	bool m_bHold = false;
	int m_iTriggeredNote = 0, m_iOctave = 0, m_iOldOctave = -1, m_iCustomPort = 0;
};

// Ядро 2A03 (nsfplay, как C2A03 у Dn), N163 и FDS (Mesen), VRC6, MMC5 и 5B (как
// у Dn) и вывод на частоте микшера.
class APU
{
public:
	APU();
	~APU();
	void Reset();
	void Write(uint16 address, uint8 value);
	void SetSample(const DSample *sample);
	// Выход за count отсчётов микшера: две дорожки (меандры, TND) через Blip.
	// scopeMap: канал FT -> канал OpenMPT для осциллографов (CHANNELINDEX_INVALID — не показывать).
	using ScopeMap = std::array<CHANNELINDEX, CH_COUNT>;
	void Render(int32 *target, size_t count, double gain, uint32 rate, ChannelScopes *scopes = nullptr, const ScopeMap *scopeMap = nullptr);
	void SetMask(int mask);
	void Advance(size_t count, uint32 rate);
	void SetExpansion(uint8 expansion) { m_expansion = expansion; }
	// Патчи VRC7: встроенные VRC7 (как у Dn по умолчанию) или свои 19 × 8 байт для YM2413 (PARAMS_EMU).
	void SetOPLL(bool external, const std::array<uint8, 19 * 8> &patches) { m_externalOPLL = external; m_opllPatches = patches; }

private:
	void MixExpansion(int lane, int slot, int channel, int32 level, double position);
	void RenderScopes(ChannelScopes &scopes, const ScopeMap &scopeMap, size_t index, double gain, double dcCoef,
		double unit2A03, double unitN163, double unitFDS, double unitVRC6, double unitMMC5, double unitS5B);
	void RunExpansions(uint32 total, double clocksPerSample, bool render);

	// Ядро nsfplay; его заголовки объявляют макросы (External, INLINE),
	// поэтому они видны только в FamiTracker.cpp.
	struct Core;
	std::unique_ptr<Core> m_core;
	Blip::Lane m_lanes[7];  // меандры, TND, N163, FDS, VRC6, MMC5, 5B
	int32 m_level[4]{};
	int m_mask = 0;
	double m_fdsLowPass = 0.0;
	bool m_fdsMute = false;
	double m_clockFraction = 0.0;
	double m_dc[2]{};
	bool m_dcPending = true;
	double m_n163LowPass = 0.0;
	std::array<double, CH_COUNT> m_scopeDC{};  // убранная постоянная по каналам для осциллографов
	uint8 m_expansion = 0;
	int m_n163Mask = 0;
	bool m_externalOPLL = false;
	std::array<uint8, 19 * 8> m_opllPatches{};
};

// Все каналы песни и ядро.
class Chip
{
public:
	Chip();
	void Reset(bool newVibrato, uint8 expansion, int n163Channels);
	void SetOPLL(bool external, const std::array<uint8, 19 * 8> &patches) { m_apu.SetOPLL(external, patches); }
	Channel *Get(ChannelID id) { return m_channels[id].get(); }
	bool Active(ChannelID id) const;
	// Тик драйвера: эффекты и макросы, затем регистры (UpdateChannels + UpdateAPU).
	void Tick();
	APU &Apu() { return m_apu; }

private:
	Tables m_tables;
	APU m_apu;
	std::array<std::unique_ptr<Channel>, CH_COUNT> m_channels;
	S5BShared m_s5b;
	VRC7Shared m_vrc7;
	uint8 m_expansion = 0;
	int m_n163Channels = 0;
};

// Что движку нужно знать о песне FamiTracker сверх узоров.
struct Song
{
	uint32 frameRate = 60;   // тиков в секунду (FRAMERATE, 0 — NTSC 60)
	int splitPoint = 32;     // Fxx ниже — скорость, от неё — темп
	bool newVibrato = true;
	uint8 expansion = 0;
	int speed = 6, tempo = 150;
	bool useGroove = false;
	std::array<std::vector<uint8>, 32> grooves;
	int n163Channels = 0;
	std::array<std::shared_ptr<const Instrument>, MaxInstruments> instruments;
	std::vector<int8> channelMap;  // канал OpenMPT -> ChannelID, -1 — не канал FT
	std::vector<std::shared_ptr<const DSample>> samples;
	// VRC7 как YM2413 со своими патчами (блок PARAMS_EMU у Dn)
	bool externalOPLL = false;
	std::array<uint8, 19 * 8> opllPatches{};
};

// Громкость FT 0-15 <-> колонка громкости OpenMPT 0-64 (взаимно однозначно).
inline uint8 VolumeToMPT(int v) { return static_cast<uint8>((v * 64 + 7) / 15); }
inline uint8 VolumeFromMPT(int v) { return static_cast<uint8>(std::min(15, (v * 15 + 32) / 64)); }

// Буквы эффектов FamiTracker для команд OpenMPT, которыми играет песня FT:
// ими песня FT показывается и набирается в редакторе.
struct EffectLetter { EffectCommand command; char letter; };
inline constexpr EffectLetter EffectLetters[] =
{
	{CMD_ARPEGGIO, '0'}, {CMD_PORTAMENTOUP, '1'}, {CMD_PORTAMENTODOWN, '2'}, {CMD_TONEPORTAMENTO, '3'},
	{CMD_VIBRATO, '4'}, {CMD_TREMOLO, '7'}, {CMD_FT_PHASERESET, '='}, {CMD_VOLUMESLIDE, 'A'},
	{CMD_POSITIONJUMP, 'B'}, {CMD_FT_HALT, 'C'}, {CMD_PATTERNBREAK, 'D'}, {CMD_FT_VOLUME, 'E'},
	{CMD_SPEED, 'F'}, {CMD_TEMPO, 'F'}, {CMD_FT_DELAY, 'G'}, {CMD_FT_SWEEPUP, 'H'}, {CMD_FT_SWEEPDOWN, 'I'},
	{CMD_FT_MODSPEEDLO, 'J'}, {CMD_FT_HARMONIC, 'K'}, {CMD_KEYOFF, 'L'}, {CMD_FT_DELAYVOL, 'M'},
	{CMD_FT_TARGETVOL, 'N'}, {CMD_FT_GROOVE, 'O'}, {CMD_FT_PITCH, 'P'}, {CMD_FT_SLIDEUP, 'Q'},
	{CMD_FT_SLIDEDOWN, 'R'}, {CMD_FT_NOTECUT, 'S'}, {CMD_FT_TRANSPOSE, 'T'}, {CMD_FT_DUTY, 'V'},
	{CMD_FT_DPCMPITCH, 'W'}, {CMD_RETRIG, 'X'}, {CMD_OFFSET, 'Y'}, {CMD_FT_DAC, 'Z'},
	// Прежние коды Fxx и Lxx: так их писали первые сборки, файлы с ними играют.
	{CMD_FT_SPEED, 'F'}, {CMD_FT_RELEASE, 'L'},
};
inline char LetterOfEffect(EffectCommand command)
{
	for(const auto &e : EffectLetters)
		if(e.command == command)
			return e.letter;
	return 0;
}
inline EffectCommand EffectOfLetter(char letter)
{
	for(const auto &e : EffectLetters)
		if(e.letter == letter)
			return e.command;
	return CMD_NONE;
}

// Fxx у FT: ниже точки раздела — скорость (Axx OpenMPT), от неё — темп (Txx).
// Без темпа (темп 0) любое Fxx — скорость.
inline EffectCommand SpeedCommand(const Song &song, uint8 param)
{
	return (song.tempo && param >= song.splitPoint) ? CMD_TEMPO : CMD_SPEED;
}

// Песня FT в .mptm: всё, что драйверу нужно кроме узоров, одним блоком байт.
std::string SerializeSong(const Song &song);
std::shared_ptr<Song> DeserializeSong(const std::string &data);  // nullptr — блок испорчен

// Инструмент FamiTracker в файле .fti (версии 2.0-2.4, как у Dn). У 2A03 в файле
// лежат и сэмплы DPCM: номера клавиш в inst->keys указывают на fileIndex + 1.
struct FTIFile
{
	std::string name;
	std::shared_ptr<Instrument> inst;
	struct Sample { int fileIndex; std::shared_ptr<DSample> sample; };
	std::vector<Sample> samples;
};
// Пустая строка — прочитано; иначе текст ошибки.
std::string ReadFTI(const std::string &data, FTIFile &result);
// samples — сэмплы песни (номер клавиши = индекс + 1); VRC7 не пишется (пустой результат).
std::string WriteFTI(const Instrument &inst, const std::string &name, const std::vector<std::shared_ptr<const DSample>> &samples);
// Самый длинный сэмпл DPCM, который чип может проиграть (длина 255 × 16 + 1).
inline constexpr size_t MaxDPCMSampleSize = 0x0FF1;
inline constexpr size_t MaxDPCMSamples = 64;

}  // namespace FamiTracker

OPENMPT_NAMESPACE_END
