/*
 * OPL.cpp
 * -------
 * Purpose: Translate data coming from OpenMPT's mixer into OPL commands to be sent to the Opal emulator.
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 *          Schism Tracker contributors (bisqwit, JosepMa, Malvineous, code relicensed from GPL to BSD with permission)
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "OPL.h"
#include "ChannelScopes.h"
#include "OPN2.h"
#include "SN76489.h"
#include "AY8910.h"
#include "ModSample.h"
#include "../common/misc_util.h"

#include <cstdint>
#include <cstring>
#if MPT_COMPILER_GCC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#endif
#include "opal.h"
#if MPT_COMPILER_GCC
#pragma GCC diagnostic pop
#endif

OPENMPT_NAMESPACE_BEGIN

OPL::OPL(uint32 sampleRate)
{
	Initialize(sampleRate);
}


OPL::OPL(IRegisterLogger &logger)
	: m_logger{&logger}
{
	Initialize(OPL_BASERATE);
}


OPL::~OPL()
{
	// This destructor is put here so that we can forward-declare the Opal emulator class.
}


void OPL::Initialize(uint32 sampleRate)
{
	m_sampleRate = sampleRate;
	if(m_psg)
		m_psg->SetSampleRate(sampleRate);
	if(m_ay)
		m_ay->SetSampleRate(sampleRate);
	if(m_opn2)
		m_opn2->SetSampleRate(sampleRate);
	if(m_opl == nullptr)
		m_opl = std::make_unique<Opal>(sampleRate);
	else
		m_opl->SetSampleRate(sampleRate);
	Reset();
}


void OPL::Mix(int32 *target, size_t count, uint32 volumeFactorQ16, const ModChannel *channels, const uint16 *chipVolume, ChannelScopes *scopes, const ChipRoute *route)
{
	if(m_psg)
		m_psg->Mix(target, count, volumeFactorQ16, channels, chipVolume[ChipPSG], scopes, route);
	if(m_ay)
		m_ay->Mix(target, count, volumeFactorQ16, channels, chipVolume[ChipPSG], scopes, route);
	if(m_opn2)
		m_opn2->Mix(target, count, volumeFactorQ16, chipVolume, scopes, route);
	m_songFrames += count;
	if(!m_isActive)
		return;

	// This factor causes a sample voice to be more or less as loud as an OPL voice
	const int32 factor = Util::muldiv_unsigned(volumeFactorQ16, 6169 * chipVolume[ChipOPL] / ChipVolumeUnity, (1 << 16));
	for(size_t i = 0; i < count; i++)
	{
		int16 l, r;
		m_opl->Sample(&l, &r);
		int32 mainL = l, mainR = r;
		if(route != nullptr)
		{
			// Голос канала с плагином — во вход плагина, из общего выхода вычесть.
			for(uint8 oplCh = 0; oplCh < OPL_CHANNELS; oplCh++)
			{
				const CHANNELINDEX chn = m_OPLtoChan[oplCh];
				if(!route->Routed(chn))
					continue;
				int32_t cl, cr;
				m_opl->ChannelSample(oplCh, cl, cr);
				int32 *dest = route->For(chn) + 2 * i;
				dest[0] += cl * factor;
				dest[1] += cr * factor;
				mainL -= cl;
				mainR -= cr;
			}
		}
		target[0] += mainL * factor;
		target[1] += mainR * factor;
		target += 2;
		if(scopes != nullptr)
		{
			// Голос OPL — канал трекера, которому он сейчас отдан. Единицы те
			// же, что у остальных осциллографов: вклад в выход, к единице.
			for(uint8 oplCh = 0; oplCh < OPL_CHANNELS; oplCh++)
			{
				const CHANNELINDEX chn = m_OPLtoChan[oplCh];
				if(chn != CHANNELINDEX_INVALID)
					scopes->Add(chn, i, static_cast<float>(m_opl->ChannelScope(oplCh) * static_cast<double>(factor) / 134217728.0));
			}
		}
	}
}


OPL::Register OPL::ChannelToRegister(uint8 oplCh)
{
	if(oplCh < 9)
		return oplCh;
	else
		return (oplCh - 9) | 0x100;
}


// Translate a channel's first operator address into a register
OPL::Register OPL::OperatorToRegister(uint8 oplCh)
{
	static constexpr uint8 OPLChannelToOperator[] = { 0, 1, 2, 8, 9, 10, 16, 17, 18 };
	if(oplCh < 9)
		return OPLChannelToOperator[oplCh];
	else
		return OPLChannelToOperator[oplCh - 9] | 0x100;
}


uint8 OPL::GetVoice(CHANNELINDEX c) const
{
	if((m_ChanToOPL[c] & OPL_CHANNEL_CUT) || m_ChanToOPL[c] == OPL_CHANNEL_INVALID)
		return OPL_CHANNEL_INVALID;
	return m_ChanToOPL[c] & OPL_CHANNEL_MASK;
}


uint8 OPL::AllocateVoice(CHANNELINDEX c)
{
	// Can we re-use a previous channel?
	if(auto oplCh = m_ChanToOPL[c]; oplCh != OPL_CHANNEL_INVALID)
	{
		if(!(m_ChanToOPL[c] & OPL_CHANNEL_CUT))
			return oplCh;
		// Check re-use hint
		oplCh &= OPL_CHANNEL_MASK;
		if(m_OPLtoChan[oplCh] == CHANNELINDEX_INVALID || m_OPLtoChan[oplCh] == c)
		{
			m_OPLtoChan[oplCh] = c;
			m_ChanToOPL[c] = oplCh;
			return oplCh;
		}
	}
	// Search for unused channel or channel with released note
	uint8 releasedChn = OPL_CHANNEL_INVALID, releasedCutChn = OPL_CHANNEL_INVALID;
	for(uint8 oplCh = 0; oplCh < OPL_CHANNELS; oplCh++)
	{
		if(m_OPLtoChan[oplCh] == CHANNELINDEX_INVALID)
		{
			m_OPLtoChan[oplCh] = c;
			m_ChanToOPL[c] = oplCh;
			return oplCh;
		} else if(!(m_KeyOnBlock[oplCh] & KEYON_BIT))
		{
			releasedChn = oplCh;
			if(m_ChanToOPL[m_OPLtoChan[oplCh]] & OPL_CHANNEL_CUT)
				releasedCutChn = oplCh;
		}
	}
	if(releasedChn != OPL_CHANNEL_INVALID)
	{
		// Prefer channel that has been marked as cut over channel that has just been released
		if(releasedCutChn != OPL_CHANNEL_INVALID)
			releasedChn = releasedCutChn;
		// Replacing a same-tick reservation also loses a note, even before key-on.
		if(m_voicePending[releasedChn]) m_voiceOverflow = true;
		m_voiceLost[m_OPLtoChan[releasedChn]] = true;
		m_ChanToOPL[m_OPLtoChan[releasedChn]] = OPL_CHANNEL_INVALID;
		m_OPLtoChan[releasedChn] = c;
		m_ChanToOPL[c] = releasedChn;
	} else
	{
		m_voiceOverflow = true;  // All 18 OPL voices are keyed; the new note is dropped.
	}
	return GetVoice(c);
}


void OPL::MoveChannel(CHANNELINDEX from, CHANNELINDEX to)
{
	if(m_psg && m_psg->MoveChannel(from, to))
		return;
	if(m_ay && m_ay->MoveChannel(from, to))
		return;
	if(m_opn2 && m_opn2->MoveChannel(from, to))
		return;
	uint8 oplCh = GetVoice(from);
	if(oplCh == OPL_CHANNEL_INVALID)
		return;
	m_OPLtoChan[oplCh] = to;
	m_ChanToOPL[from] = OPL_CHANNEL_INVALID;
	m_ChanToOPL[to] = oplCh;
	if(m_logger)
		m_logger->MoveChannel(from, to);
}


void OPL::NoteOff(CHANNELINDEX c)
{
	if(m_psg && m_psg->NoteOff(c))
		return;
	if(m_ay && m_ay->NoteOff(c))
		return;
	if(m_opn2 && m_opn2->NoteOff(c))
		return;
	uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID || m_opl == nullptr)
		return;
	m_voicePending[oplCh] = false;
	if(!(m_KeyOnBlock[oplCh] & KEYON_BIT))
		return;
	if(const auto &patch = m_Patches[oplCh]; patch[11] == OPLReleaseOPLL || patch[11] == OPLReleaseOPLLSustain)
	{
		const OPL::Register modulator = OperatorToRegister(oplCh), carrier = modulator + 3;
		const uint8 rate = (patch[11] == OPLReleaseOPLLSustain) ? 5 : ((patch[1] & 0x20) ? (patch[7] & 0x0F) : 7);
		Port(c, SUSTAIN_RELEASE | modulator, patch[6] & 0xF0);
		Port(c, SUSTAIN_RELEASE | carrier, static_cast<uint8>((patch[7] & 0xF0) | rate));
	}
	m_KeyOnBlock[oplCh] &= ~KEYON_BIT;
	Port(c, KEYON_BLOCK | ChannelToRegister(oplCh), m_KeyOnBlock[oplCh]);
}


void OPL::NoteCut(CHANNELINDEX c, bool unassign)
{
	m_voiceLost[c] = false;
	if(m_psg && m_psg->NoteCut(c, unassign))
		return;
	if(m_ay && m_ay->NoteCut(c, unassign))
		return;
	if(m_opn2 && m_opn2->NoteCut(c, unassign))
		return;
	uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID)
		return;
	NoteOff(c);
	Volume(c, 0, false);  // Note that a volume of 0 is not complete silence; the release portion of the sound will still be heard at -48dB
	if(unassign)
	{
		m_OPLtoChan[oplCh] = CHANNELINDEX_INVALID;
		m_ChanToOPL[c] |= OPL_CHANNEL_CUT;
	}
}


void OPL::Frequency(CHANNELINDEX c, uint32 milliHertz, bool keyOff, bool beatingOscillators)
{
	if(m_psg && m_psg->Frequency(c, milliHertz, keyOff))
		return;
	if(m_ay && m_ay->Frequency(c, milliHertz, keyOff))
		return;
	if(m_opn2 && m_opn2->Frequency(c, milliHertz, keyOff))
		return;
	uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID)
	{
		// NoteChange may release a reservation before mixer key-on. Only report
		// its reuse if the displaced channel still requests an active note.
		if(m_voiceLost[c] && milliHertz && !keyOff) m_voiceOverflow = true;
		return;
	}
	if(m_opl == nullptr) return;

	m_voicePending[oplCh] = false;
	uint16 fnum = 1023;
	uint8 block = 7;
	if(milliHertz <= 6208431)
	{
		if(milliHertz > 3104215) block = 7;
		else if(milliHertz > 1552107) block = 6;
		else if(milliHertz > 776053) block = 5;
		else if(milliHertz > 388026) block = 4;
		else if(milliHertz > 194013) block = 3;
		else if(milliHertz > 97006) block = 2;
		else if(milliHertz > 48503) block = 1;
		else block = 0;

		fnum = static_cast<uint16>(Util::muldivr_unsigned(milliHertz, 1 << (20 - block), OPL_BASERATE * 1000));
		MPT_ASSERT(fnum < 1024);
	}

	// Evil CDFM hack! Composer 670 slightly detunes each note based on the OPL channel number modulo 4.
	// We allocate our OPL channels dynamically, which would result in slightly different beating characteristics,
	// but we can just take the pattern channel number instead, as the pattern channel layout is always identical.
	if(beatingOscillators)
		fnum = std::min(static_cast<uint16>(fnum + (c & 3)), uint16(1023));

	fnum |= (block << 10);

	OPL::Register channel = ChannelToRegister(oplCh);
	m_KeyOnBlock[oplCh] = static_cast<uint8>((keyOff ? 0 : KEYON_BIT) | (fnum >> 8));  // Key on bit + Octave (block) + F-number high 2 bits
	Port(c, FNUM_LOW    | channel, fnum & 0xFFu);                                      // F-Number low 8 bits
	Port(c, KEYON_BLOCK | channel, m_KeyOnBlock[oplCh]);

	m_isActive = true;
}


uint8 OPL::CalcVolume(uint8 trackerVol, uint8 kslVolume)
{
	if(trackerVol >= 63u)
		return kslVolume;
	if(trackerVol > 0)
		trackerVol++;
	return static_cast<uint8>((kslVolume & KSL_MASK) | (63u - ((63u - (kslVolume & TOTAL_LEVEL_MASK)) * trackerVol) / 64u));
}


void OPL::Volume(CHANNELINDEX c, uint8 vol, bool applyToModulator)
{
	if(m_psg && m_psg->Volume(c, vol, applyToModulator))
		return;
	if(m_ay && m_ay->Volume(c, vol, applyToModulator))
		return;
	if(m_opn2 && m_opn2->Volume(c, vol, applyToModulator))
		return;
	uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID || m_opl == nullptr)
		return;

	const auto &patch = m_Patches[oplCh];
	const OPL::Register modulator = OperatorToRegister(oplCh), carrier = modulator + 3;
	if((patch[10] & CONNECTION_BIT) || applyToModulator)
	{
		// Set volume of both operators in additive mode
		Port(c, KSL_LEVEL + modulator, CalcVolume(vol, patch[2]));
	}
	if(!applyToModulator)
	{
		Port(c, KSL_LEVEL + carrier, CalcVolume(vol, patch[3]));
	}
}


void OPL::SetFMChipCount(uint8 opn2, uint8 opm, uint8 psg)
{
	m_fmChipCount = {opn2, opm, psg};
	if(m_psg)
		m_psg->SetChipCount(psg);
	if(m_ay)
		m_ay->SetChipCount(psg);
	if(m_opn2)
	{
		m_opn2->SetChipCount(false, opn2);
		m_opn2->SetChipCount(true, opm);
	}
}


int8 OPL::Pan(CHANNELINDEX c, int32 pan)
{
	if(m_psg && m_psg->Pan(c, pan))
		return static_cast<int8>(pan <= 84 ? -1 : pan >= 171 ? 1 : 0);
	if(m_ay && m_ay->Pan(c, pan))
		return static_cast<int8>(pan <= 84 ? -1 : pan >= 171 ? 1 : 0);
	if(m_opn2)
	{
		int8 panning = 0;
		if(m_opn2->Pan(c, pan, panning))
			return panning;
	}
	uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID || m_opl == nullptr)
		return 0;

	const auto &patch = m_Patches[oplCh];
	uint8 fbConn = patch[10] & ~STEREO_BITS;
	// OPL3 only knows hard left, center and right, so we need to translate our
	// continuous panning range into one of those three states.
	// 0...84 = left, 85...170 = center, 171...256 = right
	if(pan <= 170)
		fbConn |= VOICE_TO_LEFT;
	if(pan >= 85)
		fbConn |= VOICE_TO_RIGHT;

	Port(c, FEEDBACK_CONNECTION | ChannelToRegister(oplCh), fbConn);
	return static_cast<int8>(((fbConn & VOICE_TO_LEFT) ? -1 : 0) + ((fbConn & VOICE_TO_RIGHT) ? 1 : 0));
}


void OPL::Patch(CHANNELINDEX c, const OPLPatch &patch)
{
	uint8 oplCh = AllocateVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID || m_opl == nullptr)
		return;

	m_voiceLost[c] = false;
	m_voicePending[oplCh] = true;
	m_Patches[oplCh] = patch;

	const OPL::Register modulator = OperatorToRegister(oplCh), carrier = modulator + 3;
	for(uint8 op = 0; op < 2; op++)
	{
		const auto opReg = op ? carrier : modulator;
		Port(c, AM_VIB          | opReg, patch[0 + op]);
		Port(c, KSL_LEVEL       | opReg, patch[2 + op]);
		Port(c, ATTACK_DECAY    | opReg, patch[4 + op]);
		Port(c, SUSTAIN_RELEASE | opReg, patch[6 + op]);
		Port(c, WAVE_SELECT     | opReg, patch[8 + op]);
	}

	Port(c, FEEDBACK_CONNECTION | ChannelToRegister(oplCh), patch[10]);
}


void OPL::SetFMFnumFloor(uint16 floor)
{
	m_fmFnumFloor = floor;
	if(m_opn2)
		m_opn2->SetFnumFloor(floor);
}

void OPL::Patch(CHANNELINDEX c, const ModSample &sample)
{
	if(sample.psg && sample.psg->ay)
	{
		if(m_logger)
			return;
		if(m_psg)
			m_psg->NoteCut(c, true);
		if(!m_ay)
			m_ay = std::make_unique<AY8910>(m_sampleRate);
		m_ay->SetChipCount(m_fmChipCount[2]);
		if(!m_ay->HasChannel(c))
			NoteCut(c);
		m_ay->Patch(c, sample.psg);
		return;
	}
	if(m_ay)
		m_ay->NoteCut(c, true);
	if(sample.psg)
	{
		if(m_logger)
			return;
		if(!m_psg)
			m_psg = std::make_unique<SN76489>(m_sampleRate);
		m_psg->SetChipCount(m_fmChipCount[2]);
		if(!m_psg->HasChannel(c))
			NoteCut(c);
		m_psg->Patch(c, sample.psg);
		return;
	}
	if(m_psg)
		m_psg->NoteCut(c, true);
	if(sample.isOPN2)
	{
		if(m_logger)
			return;
		if(!m_opn2)
			m_opn2 = std::make_unique<OPN2>(m_sampleRate, m_songFrames);
		m_opn2->SetFnumFloor(m_fmFnumFloor);
		m_opn2->SetChipCount(false, m_fmChipCount[0]);
		m_opn2->SetChipCount(true, m_fmChipCount[1]);
		if(GetVoice(c) != OPL_CHANNEL_INVALID)
		{
			// Stop an OPL voice before assigning this tracker channel to OPN2.
			if(!m_opn2->HasChannel(c))
				NoteCut(c);
		}
		m_opn2->Patch(c, sample);
	} else
	{
		if(m_opn2)
			m_opn2->NoteCut(c, true);
		Patch(c, sample.adlib);
	}
}


bool OPL::IsActive(CHANNELINDEX c) const
{
	return (m_psg && m_psg->HasChannel(c)) || (m_ay && m_ay->HasChannel(c)) || (m_opn2 && m_opn2->HasChannel(c)) || GetVoice(c) != OPL_CHANNEL_INVALID;
}


// The per-channel update in Sndmix is skipped for muted channels, so a chip that shares
// one instance between its channels has to be told about the mute explicitly.
// The OPL keeps its upstream behaviour, and the PSG is still silenced while mixing.
void OPL::MuteVoice(CHANNELINDEX c, bool muted)
{
	if(m_opn2)
		m_opn2->Mute(c, muted);
}


bool OPL::HasExtFMEffects(CHANNELINDEX c)
{
	return m_opn2 && m_opn2->HasExtEffects(c);
}


void OPL::FMOperatorLevel(CHANNELINDEX c, uint8 op, uint8 level)
{
	if(m_opn2)
		m_opn2->OperatorLevel(c, op, level);
}


void OPL::FMExtOperatorDecay(CHANNELINDEX c, uint8 op, uint8 rate, bool second)
{
	if(m_opn2)
		m_opn2->ExtOperatorDecay(c, op, rate, second);
}


void OPL::FMLfoDepth(CHANNELINDEX c, uint8 depth)
{
	if(m_opn2)
		m_opn2->LfoDepth(c, depth);
}


void OPL::FMLfoSpeed(uint8 speed)
{
	// Команда обычно стоит раньше первой ноты, чипа тогда ещё нет.
	if(m_logger)
		return;
	if(!m_opn2)
		m_opn2 = std::make_unique<OPN2>(m_sampleRate, m_songFrames);
	m_opn2->LfoSpeed(speed);
}


void OPL::FMOpmLfo(uint8 rate)
{
	if(m_logger)
		return;
	if(!m_opn2)
		m_opn2 = std::make_unique<OPN2>(m_sampleRate, m_songFrames);
	m_opn2->OpmLfo(rate);
}


void OPL::FMSongClock(uint64 frames)
{
	m_songFrames = frames;
	if(m_opn2)
		m_opn2->SongClock(frames);
}


void OPL::FMLfoCounter(uint32 counter)
{
	if(m_opn2)
		m_opn2->LfoCounter(counter);
}


uint32 OPL::FMLfoAdvance(uint32 counter, uint8 speed, double seconds)
{
	if(seconds <= 0.0)
		return (speed & 0x30) ? counter : 0;
	return OPN2::LfoAdvance(counter, speed, static_cast<uint64>(seconds * OPN2::OPN2SampleRate + 0.5));
}


void OPL::PSGNoiseMode(CHANNELINDEX c, uint8 mode)
{
	if(m_psg)
		m_psg->NoiseMode(c, mode);
}


void OPL::SSGMode(CHANNELINDEX c, uint8 mode)
{
	if(m_ay)
		m_ay->Mode(c, mode);
}


void OPL::AYPeriodSlide(CHANNELINDEX c, int32 offset)
{
	if(m_ay)
		m_ay->PeriodSlide(c, offset);
}


void OPL::SSGNoise(CHANNELINDEX c, uint8 period)
{
	if(m_ay)
		m_ay->NoisePeriod(c, period);
}


void OPL::SSGEnvelopeShape(CHANNELINDEX c, uint8 shape)
{
	if(m_ay)
		m_ay->EnvelopeShape(c, shape);
}


void OPL::SSGEnvelopePeriod(CHANNELINDEX c, uint8 value, bool high)
{
	if(m_ay)
		m_ay->EnvelopePeriod(c, value, high);
}


bool OPL::HasChipVoiceOverflow() const
{
	if(m_voiceOverflow) return true;
	if(m_psg && m_psg->GetVoiceSteals() != 0) return true;
	if(m_ay && m_ay->GetVoiceSteals() != 0) return true;
	if(!m_opn2) return false;
	const auto &steals = m_opn2->GetVoiceSteals();
	return steals[0] != 0 || steals[1] != 0;
}


void OPL::Reset()
{
	m_voiceOverflow = false;
	m_voicePending.fill(false);
	m_voiceLost.fill(false);
	m_songFrames = 0;
	if(m_psg)
		m_psg->Reset();
	if(m_ay)
		m_ay->Reset();
	if(m_opn2)
		m_opn2->Reset();
	if(m_isActive)
	{
		for(CHANNELINDEX chn = 0; chn < MAX_CHANNELS; chn++)
		{
			NoteCut(chn);
		}
		m_isActive = false;
	}

	m_KeyOnBlock.fill(0);
	m_OPLtoChan.fill(CHANNELINDEX_INVALID);
	m_ChanToOPL.fill(OPL_CHANNEL_INVALID);

	Port(CHANNELINDEX_INVALID, 0x105, 1);  // Enable OPL3
	Port(CHANNELINDEX_INVALID, 0x104, 0);  // No 4-op voices
}


void OPL::Port(CHANNELINDEX c, OPL::Register reg, OPL::Value value)
{
	if(!m_logger)
		m_opl->Port(reg, value);
	else
		m_logger->Port(c, reg, value);
}


std::vector<OPL::Register> OPL::AllVoiceRegisters(uint8 oplCh)
{
	static constexpr uint8 opRegisters[] = {AM_VIB, KSL_LEVEL, ATTACK_DECAY, SUSTAIN_RELEASE, WAVE_SELECT};
	static constexpr uint8 chnRegisters[] = {FNUM_LOW, KEYON_BLOCK, FEEDBACK_CONNECTION};
	std::vector<OPL::Register> result;
	uint8 minVoice = 0, maxVoice = OPL_CHANNELS;
	if(oplCh < OPL_CHANNELS)
	{
		minVoice = oplCh;
		maxVoice = oplCh + 1;
	}
	result.reserve(13 * (maxVoice - minVoice));
	for(uint8 voice = minVoice; voice < maxVoice; voice++)
	{
		const Register opBaseReg = OperatorToRegister(voice);
		for(uint8 opReg : opRegisters)
		{
			for(uint8 op = 0; op <= 3; op += 3)
			{
				result.push_back(opReg | (opBaseReg + op));
				MPT_ASSERT(RegisterToVoice(result.back()) == voice);
			}
		}
		const Register chnBaseReg = ChannelToRegister(voice);
		for(uint8 chnReg : chnRegisters)
		{
			result.push_back(chnReg | chnBaseReg);
			MPT_ASSERT(RegisterToVoice(result.back()) == voice);
		}
	}
	return result;
}


uint8 OPL::RegisterToVoice(OPL::Register reg)
{
	const OPL::Register regLo = reg & 0xE0;
	const uint8 baseCh = (reg > 0xFF) ? 9 : 0;
	if(reg == TREMOLO_VIBRATO_DEPTH)
		return 0xFF;
	if(regLo >= FNUM_LOW && regLo <= FEEDBACK_CONNECTION)
		return baseCh + static_cast<uint8>(reg & 0x0F);
	if(regLo >= AM_VIB && regLo <= WAVE_SELECT)
		return static_cast<uint8>(baseCh + (reg & 0x07) % 3u + ((reg & 0x1F) >> 3) * 3);
	return 0xFF;
}


OPL::Register OPL::StripVoiceFromRegister(OPL::Register reg)
{
	const OPL::Register regLo = reg & 0xE0;
	if(reg == TREMOLO_VIBRATO_DEPTH)
		return reg;
	if(regLo >= FNUM_LOW && regLo <= FEEDBACK_CONNECTION)
		return (reg & 0xF0);
	if(regLo >= AM_VIB && regLo <= WAVE_SELECT)
		return static_cast<OPL::Register>(regLo + ((reg & 0x07) >= 3 ? 3 : 0));
	return reg;
}


OPENMPT_NAMESPACE_END
