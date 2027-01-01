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
#include "OFM8.h"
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
	if(m_ofm8)
		m_ofm8->SetSampleRate(sampleRate);
	if(m_opn2)
		m_opn2->SetSampleRate(sampleRate);
	if(m_opl == nullptr)
		m_opl = std::make_unique<Opal>(sampleRate);
	else
		m_opl->SetSampleRate(sampleRate);
	for(auto &chip : m_moreOpl)
	{
		if(chip)
			chip->SetSampleRate(sampleRate);
	}
	Reset();
}


void OPL::Mix(int32 *target, size_t count, uint32 volumeFactorQ16, const ModChannel *channels, const uint16 *chipVolume, ChannelScopes *scopes, const ChipRoute *route)
{
	if(m_psg)
		m_psg->Mix(target, count, volumeFactorQ16, channels, chipVolume[ChipPSG], m_gain.data(), scopes, route);
	if(m_ay)
		m_ay->Mix(target, count, volumeFactorQ16, channels, chipVolume[ChipPSG], m_gain.data(), scopes, route);
	if(m_ofm8)
		m_ofm8->Mix(target, count, volumeFactorQ16, channels, chipVolume[ChipOFM8], scopes, route);
	if(m_opn2)
		m_opn2->Mix(target, count, volumeFactorQ16, chipVolume, scopes, route);
	m_songFrames += count;
	if(!m_isActive)
		return;

	// This factor causes a sample voice to be more or less as loud as an OPL voice
	const int32 factor = Util::muldiv_unsigned(volumeFactorQ16, 6169 * chipVolume[ChipOPL] / ChipVolumeUnity, (1 << 16));
	for(size_t i = 0; i < count; i++)
	{
		int32 mainL = 0, mainR = 0;
		for(size_t chip = 0; chip < OPL_MAX_CHIPS; chip++)
		{
			Opal *opl = OplChip(chip);
			if(!opl)
				break;
			int16 l, r;
			opl->Sample(&l, &r);
			mainL += l;
			mainR += r;
		}
		if(route != nullptr)
		{
			// Голос канала с плагином — во вход плагина, из общего выхода вычесть.
			for(uint8 oplCh = 0; oplCh < OPL_ALL_CHANNELS; oplCh++)
			{
				const CHANNELINDEX chn = m_OPLtoChan[oplCh];
				const Opal *opl = OplChip(oplCh / OPL_CHANNELS);
				if(!opl || !route->Routed(chn))
					continue;
				int32_t cl, cr;
				opl->ChannelSample(oplCh % OPL_CHANNELS, cl, cr);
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
			for(uint8 oplCh = 0; oplCh < OPL_ALL_CHANNELS; oplCh++)
			{
				const CHANNELINDEX chn = m_OPLtoChan[oplCh];
				const Opal *opl = OplChip(oplCh / OPL_CHANNELS);
				if(!opl || chn == CHANNELINDEX_INVALID)
					continue;
				int32_t left, right;
				opl->ChannelSample(oplCh % OPL_CHANNELS, left, right);
				scopes->Add(chn, i, static_cast<float>(left * static_cast<double>(factor) / 134217728.0), static_cast<float>(right * static_cast<double>(factor) / 134217728.0));
			}
		}
	}
}


OPL::Register OPL::ChannelToRegister(uint8 oplCh)
{
	const Register chip = static_cast<Register>((oplCh / OPL_CHANNELS) << 9);
	oplCh %= OPL_CHANNELS;
	if(oplCh < 9)
		return static_cast<Register>(oplCh | chip);
	else
		return static_cast<Register>((oplCh - 9) | 0x100 | chip);
}


// Translate a channel's first operator address into a register
OPL::Register OPL::OperatorToRegister(uint8 oplCh)
{
	static constexpr uint8 OPLChannelToOperator[] = { 0, 1, 2, 8, 9, 10, 16, 17, 18 };
	const Register chip = static_cast<Register>((oplCh / OPL_CHANNELS) << 9);
	oplCh %= OPL_CHANNELS;
	if(oplCh < 9)
		return static_cast<Register>(OPLChannelToOperator[oplCh] | chip);
	else
		return static_cast<Register>(OPLChannelToOperator[oplCh - 9] | 0x100 | chip);
}


uint8 OPL::GetVoice(CHANNELINDEX c) const
{
	if((m_ChanToOPL[c] & OPL_CHANNEL_CUT) || m_ChanToOPL[c] == OPL_CHANNEL_INVALID)
		return OPL_CHANNEL_INVALID;
	return m_ChanToOPL[c] & OPL_CHANNEL_MASK;
}


uint8 OPL::AllocateVoice(CHANNELINDEX c, bool fourOp)
{
	if(fourOp)
	{
		if(const uint8 pair = AllocatePair(c); pair != OPL_CHANNEL_INVALID)
			return pair;
	}
	// Голос в два оператора не может жить в половине пары: пару распускаем.
	const auto claim = [this, c](uint8 oplCh)
	{
		if(m_fourOp[oplCh])
			SetFourOp(c, oplCh, false);
		else if(IsPairSecondary(oplCh))
			SetFourOp(c, static_cast<uint8>(oplCh - 3), false);
	};
	// Can we re-use a previous channel?
	if(auto oplCh = m_ChanToOPL[c]; oplCh != OPL_CHANNEL_INVALID)
	{
		if(!(m_ChanToOPL[c] & OPL_CHANNEL_CUT))
		{
			claim(oplCh);
			return oplCh;
		}
		// Check re-use hint
		oplCh &= OPL_CHANNEL_MASK;
		if(m_OPLtoChan[oplCh] == CHANNELINDEX_INVALID || m_OPLtoChan[oplCh] == c)
		{
			claim(oplCh);
			m_OPLtoChan[oplCh] = c;
			m_ChanToOPL[c] = oplCh;
			return oplCh;
		}
	}
	// Search for unused channel or channel with released note
	uint8 releasedChn = OPL_CHANNEL_INVALID, releasedCutChn = OPL_CHANNEL_INVALID;
	for(uint8 oplCh = 0; oplCh < OplVoices(); oplCh++)
	{
		// Вторая половина пары звучит и отпускается вместе с первой.
		const uint8 keyCh = IsPairSecondary(oplCh) ? static_cast<uint8>(oplCh - 3) : oplCh;
		if(m_OPLtoChan[oplCh] == CHANNELINDEX_INVALID)
		{
			claim(oplCh);
			m_OPLtoChan[oplCh] = c;
			m_ChanToOPL[c] = oplCh;
			return oplCh;
		} else if(!(m_KeyOnBlock[keyCh] & KEYON_BIT))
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
		if(IsPairSecondary(releasedChn))
		{
			// Хозяин пары остаётся с первой половиной, отпущенной.
			claim(releasedChn);
		} else
		{
			claim(releasedChn);
			// Replacing a same-tick reservation also loses a note, even before key-on.
			if(m_voicePending[releasedChn]) m_voiceOverflow = true;
			m_voiceLost[m_OPLtoChan[releasedChn]] = true;
			m_ChanToOPL[m_OPLtoChan[releasedChn]] = OPL_CHANNEL_INVALID;
		}
		m_OPLtoChan[releasedChn] = c;
		m_ChanToOPL[c] = releasedChn;
	} else
	{
		m_voiceOverflow = true;  // All OPL voices are keyed; the new note is dropped.
	}
	return GetVoice(c);
}


// Пара каналов OPL3 под голос в четыре оператора. Берётся пара, где меньше
// всего приходится обрывать: свободные каналы, потом отпущенные ноты.
// Звучащие ноты ради пары не обрываются — тогда голос пойдёт в два оператора.
uint8 OPL::AllocatePair(CHANNELINDEX c)
{
	const uint8 current = GetVoice(c);
	const uint8 hint = (m_ChanToOPL[c] != OPL_CHANNEL_INVALID) ? (m_ChanToOPL[c] & OPL_CHANNEL_MASK) : OPL_CHANNEL_INVALID;
	uint8 best = OPL_CHANNEL_INVALID;
	int bestCost = 1000;
	for(uint8 p = 0; p < OplVoices(); p++)
	{
		if(!CanPair(p))
			continue;
		int cost = 0;
		for(const uint8 ch : {p, static_cast<uint8>(p + 3)})
		{
			const CHANNELINDEX owner = m_OPLtoChan[ch];
			const uint8 keyCh = IsPairSecondary(ch) ? p : ch;
			if(owner == CHANNELINDEX_INVALID || owner == c)
				continue;
			if(m_KeyOnBlock[keyCh] & KEYON_BIT)
				cost += 100;
			else
				cost += (m_ChanToOPL[owner] & OPL_CHANNEL_CUT) ? 1 : 2;
		}
		if(p == current || p == hint)
			cost--;
		if(cost < bestCost)
		{
			bestCost = cost;
			best = p;
		}
	}
	if(best == OPL_CHANNEL_INVALID || bestCost >= 100)
		return OPL_CHANNEL_INVALID;

	// Прежний голос этого канала трекера в другом месте — отпустить.
	if(current != OPL_CHANNEL_INVALID && current != best)
	{
		if(m_KeyOnBlock[current] & KEYON_BIT)
		{
			m_KeyOnBlock[current] &= ~KEYON_BIT;
			Port(c, KEYON_BLOCK | ChannelToRegister(current), m_KeyOnBlock[current]);
		}
		if(m_fourOp[current])
			SetFourOp(c, current, false);
		m_OPLtoChan[current] = CHANNELINDEX_INVALID;
	}
	for(const uint8 ch : {best, static_cast<uint8>(best + 3)})
	{
		const CHANNELINDEX owner = m_OPLtoChan[ch];
		if(owner == CHANNELINDEX_INVALID || owner == c)
			continue;
		if(m_voicePending[ch]) m_voiceOverflow = true;
		if(GetVoice(owner) == ch || (m_ChanToOPL[owner] & OPL_CHANNEL_MASK) == ch)
		{
			m_voiceLost[owner] = true;
			m_ChanToOPL[owner] = OPL_CHANNEL_INVALID;
		}
		m_OPLtoChan[ch] = CHANNELINDEX_INVALID;
	}
	// Второй канал отпущенным звучать не должен: его ключ ведёт первый.
	const uint8 second = static_cast<uint8>(best + 3);
	if(m_KeyOnBlock[second] & KEYON_BIT)
	{
		m_KeyOnBlock[second] = 0;
		Port(c, KEYON_BLOCK | ChannelToRegister(second), 0);
	}
	m_OPLtoChan[best] = c;
	m_OPLtoChan[second] = c;
	m_ChanToOPL[c] = best;
	SetFourOp(c, best, true);
	return best;
}


void OPL::SetFourOp(CHANNELINDEX c, uint8 primary, bool enable)
{
	const uint8 second = static_cast<uint8>(primary + 3);
	if(m_fourOp[primary] == enable)
		return;
	m_fourOp[primary] = enable;
	if(!enable)
	{
		// Вторая половина снова свой канал: ключ снять, чтобы не зазвучала
		// сама по себе, и отдать её.
		m_KeyOnBlock[second] = 0;
		Port(c, KEYON_BLOCK | ChannelToRegister(second), 0);
		if(m_OPLtoChan[second] == m_OPLtoChan[primary])
			m_OPLtoChan[second] = CHANNELINDEX_INVALID;
	}
	const uint8 chip = static_cast<uint8>(primary / OPL_CHANNELS), local = static_cast<uint8>(primary % OPL_CHANNELS);
	const uint8 bit = static_cast<uint8>(1u << (local < 9 ? local : local - 6));
	uint8 &mask = m_fourOpMask[chip];
	mask = static_cast<uint8>(enable ? (mask | bit) : (mask & ~bit));
	Port(c, static_cast<Register>(0x104 | (chip << 9)), mask);
}


void OPL::MoveChannel(CHANNELINDEX from, CHANNELINDEX to)
{
	if(from < MAX_CHANNELS && to < MAX_CHANNELS)
	{
		for(auto *gains : {&m_trackGain, &m_linearGain, &m_gain})
			(*gains)[to] = std::exchange((*gains)[from], 1.0f);
		m_fade[to] = std::exchange(m_fade[from], uint8(0));
	}
	if(m_psg && m_psg->MoveChannel(from, to))
		return;
	if(m_ay && m_ay->MoveChannel(from, to))
		return;
	m_macros[to] = std::move(m_macros[from]);
	m_macros[from] = {};
	if(m_ofm8 && m_ofm8->MoveChannel(from, to))
		return;
	if(m_opn2 && m_opn2->MoveChannel(from, to))
		return;
	uint8 oplCh = GetVoice(from);
	if(oplCh == OPL_CHANNEL_INVALID)
		return;
	m_OPLtoChan[oplCh] = to;
	if(m_fourOp[oplCh])
		m_OPLtoChan[oplCh + 3] = to;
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
	m_macros[c].released = true;
	if(m_ofm8 && m_ofm8->NoteOff(c))
		return;
	if(m_opn2 && m_opn2->NoteOff(c))
		return;
	uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID || m_opl == nullptr)
		return;
	m_voicePending[oplCh] = false;
	if(!(m_KeyOnBlock[oplCh] & KEYON_BIT))
		return;
	if(const auto &patch = m_Patches[oplCh]; patch[11] & OPLReleaseOPLL)
	{
		const OPL::Register modulator = OperatorToRegister(oplCh), carrier = modulator + 3;
		const uint8 rate = ((patch[11] & OPLReleaseOPLLSustain) == OPLReleaseOPLLSustain) ? 5 : ((patch[1] & 0x20) ? (patch[7] & 0x0F) : 7);
		Port(c, SUSTAIN_RELEASE | modulator, patch[6] & 0xF0);
		Port(c, SUSTAIN_RELEASE | carrier, static_cast<uint8>((patch[7] & 0xF0) | rate));
	}
	WriteRelease(c, oplCh, true);
	m_KeyOnBlock[oplCh] &= ~KEYON_BIT;
	Port(c, KEYON_BLOCK | ChannelToRegister(oplCh), m_KeyOnBlock[oplCh]);
}


// Голоса со вторым спадом YM держат его в RR, пока нажата клавиша, а при
// отпускании получают настоящую RR. Следующее нажатие возвращает прежнюю.
void OPL::WriteRelease(CHANNELINDEX c, uint8 oplCh, bool released)
{
	if(m_releaseWritten[oplCh] == released)
		return;
	m_releaseWritten[oplCh] = released;
	const uint8 ops = m_fourOp[oplCh] ? 4 : 2;
	for(uint8 op = 0; op < ops; op++)
	{
		const uint8 release = m_release[oplCh][op];
		if(release > 15)
			continue;
		const uint8 channel = static_cast<uint8>(op < 2 ? oplCh : oplCh + 3);
		const uint8 value = m_Patches[channel][6 + (op & 1)];
		Port(c, SUSTAIN_RELEASE | static_cast<Register>(OperatorToRegister(channel) + (op & 1) * 3), released ? static_cast<uint8>((value & SUSTAIN_MASK) | release) : value);
	}
}


void OPL::UpdateOperatorMute(uint8 oplCh)
{
	const uint8 mute = m_editorMute[oplCh] | m_volumeMute[oplCh];
	for(uint8 op = 0; op < (m_fourOp[oplCh] ? 4 : 2); op++)
	{
		// Вторая половина голоса в четыре оператора — через три канала.
		const uint8 voice = static_cast<uint8>(oplCh + (op >= 2 ? 3 : 0));
		if(Opal *opl = OplChip(voice / OPL_CHANNELS))
			opl->MuteOperator(voice % OPL_CHANNELS, op & 1, (mute >> op) & 1);
	}
}


void OPL::NoteCut(CHANNELINDEX c, bool unassign)
{
	m_voiceLost[c] = false;
	m_macros[c].keyed = false;
	if(m_psg && m_psg->NoteCut(c, unassign))
		return;
	if(m_ay && m_ay->NoteCut(c, unassign))
		return;
	if(m_ofm8 && m_ofm8->NoteCut(c, unassign))
		return;
	if(m_opn2 && m_opn2->NoteCut(c, unassign))
		return;
	uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID)
		return;
	NoteOff(c);
	Volume(c, 0, false);
	if(unassign)
	{
		m_OPLtoChan[oplCh] = CHANNELINDEX_INVALID;
		if(m_fourOp[oplCh])
			m_OPLtoChan[oplCh + 3] = CHANNELINDEX_INVALID;
		m_ChanToOPL[c] |= OPL_CHANNEL_CUT;
	}
}


void OPL::Frequency(CHANNELINDEX c, uint32 milliHertz, bool keyOff, bool beatingOscillators)
{
	if(m_psg && m_psg->Frequency(c, milliHertz, keyOff))
		return;
	if(m_ay && m_ay->Frequency(c, milliHertz, keyOff))
		return;
	if(m_ofm8 && m_ofm8->HasChannel(c))
	{
		bool restart = false;
		if(m_macros[c].Active() && milliHertz)
			milliHertz = ApplyMacros(c, milliHertz, keyOff, restart);
		m_ofm8->Frequency(c, milliHertz, keyOff, restart);
		return;
	}
	if(m_opn2 && m_opn2->HasChannel(c))
	{
		bool restart = false;
		uint32 trackMilliHertz = 0;
		if(m_macros[c].Active() && milliHertz)
		{
			trackMilliHertz = milliHertz;
			milliHertz = ApplyMacros(c, milliHertz, keyOff, restart);
		}
		if(restart && !keyOff)
			m_opn2->Frequency(c, milliHertz, true, trackMilliHertz);
		if(m_opn2->Frequency(c, milliHertz, keyOff, trackMilliHertz))
			return;
	}
	uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID)
	{
		// NoteChange may release a reservation before mixer key-on. Only report
		// its reuse if the displaced channel still requests an active note.
		if(m_voiceLost[c] && milliHertz && !keyOff) m_voiceOverflow = true;
		return;
	}
	if(m_opl == nullptr) return;

	bool restart = false;
	if(m_macros[c].Active() && milliHertz)
		milliHertz = ApplyMacros(c, milliHertz, keyOff, restart);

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
		// Лог YM2413: октава и F-number — как у драйвера, от них зависит скорость
		// огибающей. Порог в единицах YM2612, у OPL число вдвое меньше.
		if(const uint8 release = m_Patches[oplCh][11]; m_fmFnumFloor != 1024 && (release & OPLReleaseOPLL))
		{
			while(fnum >= m_fmFnumFloor && block < 7)
			{
				block++;
				fnum = static_cast<uint16>(Util::muldivr_unsigned(milliHertz, 1 << (20 - block), OPL_BASERATE * 1000));
			}
		}
	}

	// Evil CDFM hack! Composer 670 slightly detunes each note based on the OPL channel number modulo 4.
	// We allocate our OPL channels dynamically, which would result in slightly different beating characteristics,
	// but we can just take the pattern channel number instead, as the pattern channel layout is always identical.
	if(beatingOscillators)
		fnum = std::min(static_cast<uint16>(fnum + (c & 3)), uint16(1023));

	fnum |= (block << 10);

	OPL::Register channel = ChannelToRegister(oplCh);
	// Сброс фазы макросом: ключ снимается и сразу ставится снова.
	if(restart && !keyOff && (m_KeyOnBlock[oplCh] & KEYON_BIT))
		Port(c, KEYON_BLOCK | channel, m_KeyOnBlock[oplCh] & ~KEYON_BIT);
	if(!keyOff && (restart || !(m_KeyOnBlock[oplCh] & KEYON_BIT)))
		m_strike[oplCh] = ++m_strikes;
	WriteRelease(c, oplCh, keyOff);
	m_KeyOnBlock[oplCh] = static_cast<uint8>((keyOff ? 0 : KEYON_BIT) | (fnum >> 8));  // Key on bit + Octave (block) + F-number high 2 bits
	Port(c, FNUM_LOW    | channel, fnum & 0xFFu);                                      // F-Number low 8 bits
	Port(c, KEYON_BLOCK | channel, m_KeyOnBlock[oplCh]);

	m_isActive = true;
}


// Макросы Furnace на тик: арпеджио (полутоны или фиксированная нота), высота
// в 1/128 полутона, сброс фазы. Начинаются заново с каждой новой нотой —
// после смены патча или обрыва голоса; после отпускания идут дальше.
uint32 OPL::ApplyMacros(CHANNELINDEX c, uint32 milliHertz, bool keyOff, bool &restart)
{
	auto &voice = m_macros[c];
	restart = false;
	if(keyOff)
		voice.released = true;
	const bool triggered = !keyOff && !voice.keyed;
	if(triggered)
	{
		voice.keyed = true;
		voice.released = false;
		voice.state = {};
		voice.setState.assign(voice.set ? voice.set->macros.size() : 0, {});
		voice.arpeggio = voice.pitchOffset = 0;
		voice.opArpeggio.fill(0);
		voice.opPitch.fill(0);
	}
	if(!voice.keyed)
		return milliHertz;

	const auto addPitch = [](int32 &pitch, int32 value, bool relative)
	{
		pitch = static_cast<int32>(std::clamp<int64>(static_cast<int64>(value) + (relative ? pitch : 0), -131071, 131071));
	};
	if(voice.patch)
	{
		const PSGPatch &patch = *voice.patch;
		static constexpr PSGPatch::Macro used[] = {PSGPatch::Arpeggio, PSGPatch::Pitch, PSGPatch::Reset};
		std::array<bool, PSGPatch::Count> changed{};
		for(auto i : used)
		{
			changed[i] = voice.state[i].Tick(patch.macros[i], voice.released);
			// Задержка макроса у Furnace — это сколько тиков держится первое значение.
			if(triggered && changed[i] && patch.macros[i].delay)
				voice.state[i].wait = patch.macros[i].delay;
		}
		if(changed[PSGPatch::Arpeggio])
			voice.arpeggio = voice.state[PSGPatch::Arpeggio].value;
		if(changed[PSGPatch::Pitch])
			addPitch(voice.pitchOffset, voice.state[PSGPatch::Pitch].value, patch.macros[PSGPatch::Pitch].relative);
		restart = voice.restarted = !triggered && changed[PSGPatch::Reset] && voice.state[PSGPatch::Reset].value == 1;
	}

	uint8 opArpeggio = 0, opPitch = 0;  // У каких операторов в этом тике новое значение
	for(size_t i = 0; voice.set && i < voice.setState.size() && i < voice.set->macros.size(); i++)
	{
		const FMMacro &macro = voice.set->macros[i];
		int32 value = 0;
		const int32 limit = macro.target == FMMacro::Volume ? 127 : int32_max;
		if(!voice.setState[i].Tick(macro, voice.released, value, limit))
			continue;
		const size_t op = (macro.target - FMMacro::OperatorBase) / FMMacro::OperatorStep;
		const uint8 what = macro.target % FMMacro::OperatorStep;
		if(macro.target == FMMacro::Arpeggio)
		{
			voice.arpeggio = value;
		} else if(macro.target == FMMacro::Pitch)
		{
			addPitch(voice.pitchOffset, value, macro.relative);
		} else if(macro.target >= FMMacro::OperatorBase && op < 4 && what == FMMacro::OpArpeggio)
		{
			voice.opArpeggio[op] = value;
			opArpeggio |= 1u << op;
		} else if(macro.target >= FMMacro::OperatorBase && op < 4 && what == FMMacro::OpPitch)
		{
			addPitch(voice.opPitch[op], value, macro.relative);
			opPitch |= 1u << op;
		} else if(m_ofm8 && m_ofm8->HasChannel(c))
		{
			m_ofm8->ApplyMacro(c, macro.target, value);
		} else if(m_opn2)
		{
			// После отпускания маска операторов ключ не трогает.
			if(macro.target != FMMacro::KeyMask || !voice.released)
				m_opn2->ApplyMacro(c, macro.target, value, voice.set->keepLevels);
		}
	}

	// Арпеджио — полутоны от ноты или своя нота (бит 30), высота — в 1/128 полутона.
	const auto frequency = [milliHertz](int32 arpeggio, int32 pitch)
	{
		const bool fixed = ((arpeggio < 0) != ((arpeggio & 0x40000000) != 0));
		const int32 semitones = std::clamp(fixed ? (arpeggio ^ 0x40000000) : arpeggio, -128, 180);
		return (fixed ? 16351.6 : static_cast<double>(milliHertz)) * std::exp2((semitones + pitch / 128.0) / 12.0);
	};
	for(uint8 op = 0; op < 4 && (opArpeggio | opPitch); op++)
	{
		// Чего у оператора в этом тике нет, то он берёт у канала (tx81z.cpp).
		const uint8 bit = 1u << op;
		if(!((opArpeggio | opPitch) & bit))
			continue;
		const double hz = frequency((opArpeggio & bit) ? voice.opArpeggio[op] : voice.arpeggio, (opPitch & bit) ? voice.opPitch[op] : voice.pitchOffset) / 1000.0;
		if(m_ofm8 && m_ofm8->HasChannel(c))
			m_ofm8->OperatorFrequency(c, op, hz);
		else if(m_opn2)
			m_opn2->OperatorFrequency(c, op, hz);
	}
	return static_cast<uint32>(std::clamp(std::lround(frequency(voice.arpeggio, voice.pitchOffset)), 1l, 0x7FFFFFFFl));
}


void OPL::SetMacros(CHANNELINDEX c, const ModSample &sample)
{
	m_macros[c].patch = sample.fmMacros;
	m_macros[c].set = sample.fmMacroSet;
	m_macros[c].keyed = false;
}


uint8 OPL::CalcVolume(uint8 trackerVol, uint8 kslVolume)
{
	if(trackerVol >= 63u)
		return kslVolume;
	if(trackerVol > 0)
		trackerVol++;
	return static_cast<uint8>((kslVolume & KSL_MASK) | (63u - ((63u - (kslVolume & TOTAL_LEVEL_MASK)) * trackerVol) / 64u));
}


void OPL::LinearVolume(CHANNELINDEX c, float gain)
{
	// Уровень голоса PSG при этом не меняется, а знать о смене громкости ему надо.
	if(c < MAX_CHANNELS && gain != m_linearGain[c])
	{
		if(m_psg)
			m_psg->LevelChanged(c);
		if(m_ay)
			m_ay->LevelChanged(c);
	}
	SetGain(c, m_linearGain, gain);
}


void OPL::SetGain(CHANNELINDEX c, std::array<float, MAX_CHANNELS> &part, float gain)
{
	if(c >= MAX_CHANNELS || (gain == 1.0f && part[c] == 1.0f))
		return;
	part[c] = gain;
	gain = m_gain[c] = m_trackGain[c] * m_linearGain[c];
	// PSG и AY берут множитель сами при микшировании: их шаг в 2–3 дБ для него груб.
	if((m_psg && m_psg->HasChannel(c)) || (m_ay && m_ay->HasChannel(c)))
		return;
	// Шаг TL — 0,75 дБ.
	const uint8 steps = gain > 0.0f ? static_cast<uint8>(std::clamp(std::lround(-20.0f * std::log10(gain) / 0.7525f), 0l, static_cast<long>(MuteFade))) : MuteFade;
	m_fade[c] = steps;
	if(m_ofm8 && m_ofm8->Fade(c, gain))
		return;
	if(m_opn2)
		m_opn2->Fade(c, steps);
}


void OPL::Volume(CHANNELINDEX c, uint8 vol, bool applyToModulator, uint8 fmLoss)
{
	if(m_psg && m_psg->Volume(c, vol, applyToModulator))
		return;
	if(m_ay && m_ay->Volume(c, vol, applyToModulator))
		return;
	if(m_ofm8 && m_ofm8->Volume(c, vol, applyToModulator))
		return;
	if(m_opn2 && m_opn2->Volume(c, vol, applyToModulator, fmLoss))
		return;
	uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID || m_opl == nullptr)
		return;

	const auto &patch = m_Patches[oplCh];
	const OPL::Register modulator = OperatorToRegister(oplCh), carrier = modulator + 3;
	// Furnace (newVolumeScaling): ослабление громкостью прибавляется к TL оператора.
	const bool logVolume = (patch[11] & OPLFurnaceLogVolume) && !applyToModulator;
	const unsigned attenuation = applyToModulator ? 0 : m_release[oplCh][4] + m_fade[c];
	const auto level = [&](uint8 kslVolume) -> uint8
	{
		if(!logVolume)
		{
			const uint8 scaled = CalcVolume(vol, kslVolume);
			return static_cast<uint8>((scaled & KSL_MASK) | std::min((scaled & TOTAL_LEVEL_MASK) + attenuation, 63u));
		}
		const unsigned tl = (kslVolume & TOTAL_LEVEL_MASK) + (63u - std::min<unsigned>(vol, 63u)) + attenuation;
		return static_cast<uint8>((kslVolume & KSL_MASK) | std::min(tl, 63u));
	};
	// Регистр громкости ослабляет самое большее на 48 дБ: нулевая громкость
	// глушит выходные операторы совсем.
	const auto muteOutputs = [&](uint8 outputs)
	{
		if(applyToModulator)
			return;
		const uint8 mute = (vol && m_fade[c] < MuteFade) ? uint8(0) : outputs;
		if(mute == m_volumeMute[oplCh])
			return;
		m_volumeMute[oplCh] = mute;
		UpdateOperatorMute(oplCh);
	};
	if(m_fourOp[oplCh])
	{
		// Четыре оператора: громкость — выходным операторам алгоритма
		// (isOutputL у Furnace), бит соединения у каждой половины пары свой.
		static constexpr bool Output[4][4] =
		{
			{false, false, false, true},
			{true, false, false, true},
			{false, true, false, true},
			{true, false, true, true},
		};
		const auto &pair = m_Patches[oplCh + 3];
		const uint8 alg = static_cast<uint8>((patch[10] & CONNECTION_BIT) | ((pair[10] & CONNECTION_BIT) << 1));
		const OPL::Register second = OperatorToRegister(static_cast<uint8>(oplCh + 3));
		const OPL::Register regs[4] = {modulator, carrier, second, static_cast<OPL::Register>(second + 3)};
		const uint8 levels[4] = {patch[2], patch[3], pair[2], pair[3]};
		muteOutputs(static_cast<uint8>(Output[alg][0] | (Output[alg][1] << 1) | (Output[alg][2] << 2) | (Output[alg][3] << 3)));
		for(uint8 op = 0; op < 4; op++)
		{
			if(Output[alg][op] || applyToModulator)
				Port(c, KSL_LEVEL + regs[op], level(levels[op]));
		}
		return;
	}
	muteOutputs((patch[10] & CONNECTION_BIT) ? 0x03 : 0x02);
	if((patch[10] & CONNECTION_BIT) || applyToModulator)
	{
		// Set volume of both operators in additive mode
		Port(c, KSL_LEVEL + modulator, level(patch[2]));
	}
	if(!applyToModulator)
	{
		Port(c, KSL_LEVEL + carrier, level(patch[3]));
	}
}


void OPL::SetFMChipCount(uint8 opn2, uint8 opm, uint8 psg, uint8 opl)
{
	// Регистровый журнал (VGM, S3M) пишется для одного чипа.
	m_oplCount = m_logger ? uint8(1) : std::clamp<uint8>(opl, 1, OPL_MAX_CHIPS);
	for(uint8 chip = 1; chip < m_oplCount; chip++)
	{
		if(m_moreOpl[chip - 1])
			continue;
		m_moreOpl[chip - 1] = std::make_unique<Opal>(m_sampleRate);
		const auto bank = static_cast<Register>(chip << 9);
		Port(CHANNELINDEX_INVALID, bank | 0x105, 1);
		Port(CHANNELINDEX_INVALID, bank | 0x104, 0);
		Port(CHANNELINDEX_INVALID, bank | TREMOLO_VIBRATO_DEPTH, m_depth);
	}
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


bool OPL::HasSmoothPan(CHANNELINDEX c) const
{
	return m_ofm8 && m_ofm8->HasChannel(c);
}


int8 OPL::Pan(CHANNELINDEX c, int32 pan)
{
	if(m_ofm8 && m_ofm8->Pan(c, pan))
		return static_cast<int8>(pan <= 84 ? -1 : pan >= 171 ? 1 : 0);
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
	if(m_fourOp[oplCh])
	{
		const uint8 pairConn = static_cast<uint8>((m_Patches[oplCh + 3][10] & ~STEREO_BITS) | (fbConn & STEREO_BITS));
		Port(c, FEEDBACK_CONNECTION | ChannelToRegister(static_cast<uint8>(oplCh + 3)), pairConn);
	}
	return static_cast<int8>(((fbConn & VOICE_TO_LEFT) ? -1 : 0) + ((fbConn & VOICE_TO_RIGHT) ? 1 : 0));
}


void OPL::Patch(CHANNELINDEX c, const OPLPatch &patch, const OPLPatch *pair, const OPLVoiceExtra &release, uint8 opMute)
{
	uint8 oplCh = AllocateVoice(c, pair != nullptr);
	if(oplCh == OPL_CHANNEL_INVALID || m_opl == nullptr)
		return;

	m_voiceLost[c] = false;
	m_voicePending[oplCh] = true;
	m_Patches[oplCh] = patch;
	m_release[oplCh] = release;
	m_releaseWritten[oplCh] = false;
	m_editorMute[oplCh] = opMute;
	m_volumeMute[oplCh] = 0;
	UpdateOperatorMute(oplCh);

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

	if(pair != nullptr && m_fourOp[oplCh])
	{
		const uint8 second = static_cast<uint8>(oplCh + 3);
		m_Patches[second] = *pair;
		const OPL::Register mod2 = OperatorToRegister(second), car2 = mod2 + 3;
		for(uint8 op = 0; op < 2; op++)
		{
			const auto opReg = op ? car2 : mod2;
			Port(c, AM_VIB          | opReg, (*pair)[0 + op]);
			Port(c, KSL_LEVEL       | opReg, (*pair)[2 + op]);
			Port(c, ATTACK_DECAY    | opReg, (*pair)[4 + op]);
			Port(c, SUSTAIN_RELEASE | opReg, (*pair)[6 + op]);
			Port(c, WAVE_SELECT     | opReg, (*pair)[8 + op]);
		}
		Port(c, FEEDBACK_CONNECTION | ChannelToRegister(second), (*pair)[10]);
	}
}


void OPL::SetFMFnumFloor(uint16 floor)
{
	m_fmFnumFloor = floor;
	if(m_opn2)
		m_opn2->SetFnumFloor(floor);
}

void OPL::SetFMLongReset(bool longReset)
{
	m_fmLongReset = longReset;
	if(m_opn2)
		m_opn2->SetLongReset(longReset);
}

void OPL::SetFMDac(FMDac dac)
{
	m_fmDac = dac;
	if(m_opn2)
		m_opn2->SetDac(dac);
}

void OPL::Patch(CHANNELINDEX c, const ModSample &sample)
{
	// Другой чип в канале — правки эффектов OPL к нему не относятся.
	if((sample.psg || sample.isOPN2 || sample.ofm8) && c < MAX_CHANNELS)
		m_chanPatch[c].sample = nullptr;
	if(sample.ofm8)
	{
		if(m_logger || c >= MAX_CHANNELS)
			return;
		if(!m_ofm8)
			m_ofm8 = std::make_unique<OFM8>(m_sampleRate, m_songFrames);
		if(!m_ofm8->HasChannel(c))
			NoteCut(c);
		SetMacros(c, sample);
		m_ofm8->Patch(c, sample.ofm8, sample.fmOpMute);
		return;
	}
	if(m_ofm8)
		m_ofm8->NoteCut(c, true);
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
		m_opn2->SetDac(m_fmDac);
		m_opn2->SetLongReset(m_fmLongReset);
		m_opn2->SetChipCount(false, m_fmChipCount[0]);
		m_opn2->SetChipCount(true, m_fmChipCount[1]);
		if(GetVoice(c) != OPL_CHANNEL_INVALID)
		{
			// Stop an OPL voice before assigning this tracker channel to OPN2.
			if(!m_opn2->HasChannel(c))
				NoteCut(c);
		}
		SetMacros(c, sample);
		m_opn2->Patch(c, sample);
	} else
	{
		if(m_opn2)
			m_opn2->NoteCut(c, true);
		SetMacros(c, sample);
		auto &state = m_chanPatch[c];
		const bool fourOp = sample.oplPair != nullptr;
		const OPLPatch pair = fourOp ? *sample.oplPair : OPLPatch{};
		if(state.sample != &sample || state.fourOp != fourOp || state.base[0] != sample.adlib || state.base[1] != pair)
		{
			state.sample = &sample;
			state.fourOp = fourOp;
			state.base = {sample.adlib, pair};
			state.cur = state.base;
		}
		Patch(c, state.cur[0], fourOp ? &state.cur[1] : nullptr, sample.oplExtra, sample.fmOpMute);
	}
}


bool OPL::IsActive(CHANNELINDEX c) const
{
	return (m_ofm8 && m_ofm8->HasChannel(c)) || (m_psg && m_psg->HasChannel(c)) || (m_ay && m_ay->HasChannel(c)) || (m_opn2 && m_opn2->HasChannel(c)) || GetVoice(c) != OPL_CHANNEL_INVALID;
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
	if(m_ofm8 && m_ofm8->OperatorLevel(c, op, level))
		return;
	if(m_opn2)
		m_opn2->OperatorLevel(c, op, level);
	if(c < MAX_CHANNELS && m_chanPatch[c].sample && !(m_opn2 && m_opn2->HasChannel(c)))
		OPLOperatorParam(c, OPLField::Level, static_cast<int8>(op), std::min<uint8>(level, 63));
}


// Слышен ли оператор голоса: его уровнем ведает громкость, а не тембр.
bool OPL::IsOutput(uint8 oplCh, uint8 op) const
{
	const bool first = (m_Patches[oplCh][10] & CONNECTION_BIT) != 0;
	if(!m_fourOp[oplCh])
		return op == 1 || (op == 0 && first);
	const bool second = (m_Patches[oplCh + 3][10] & CONNECTION_BIT) != 0;
	switch(op)
	{
	case 0: return first;
	case 1: return second && !first;
	case 2: return second && first;
	default: return true;
	}
}


void OPL::OPLOperatorParam(CHANNELINDEX c, OPLField field, int8 op, uint8 value)
{
	if(c >= MAX_CHANNELS || !m_chanPatch[c].sample)
		return;
	auto &state = m_chanPatch[c];
	const uint8 ops = state.fourOp ? 4 : 2;
	if(op >= ops)
		return;
	const auto setBit = [](uint8 &reg, uint8 bit, uint8 on) { reg = static_cast<uint8>(on ? (reg | bit) : (reg & ~bit)); };
	const uint8 oplCh = GetVoice(c);
	const bool voice = oplCh != OPL_CHANNEL_INVALID && m_opl != nullptr;
	for(uint8 slot = 0; slot < ops; slot++)
	{
		if(op >= 0 && slot != op)
			continue;
		OPLPatch &patch = state.cur[slot >> 1];
		const uint8 k = slot & 1;
		Register reg = 0;
		uint8 index = 0;
		switch(field)
		{
		case OPLField::Mult: patch[0 + k] = static_cast<uint8>((patch[0 + k] & 0xF0) | (value & 15)); reg = AM_VIB; index = 0; break;
		case OPLField::AM: setBit(patch[0 + k], TREMOLO_ON, value & 1); reg = AM_VIB; index = 0; break;
		case OPLField::Vib: setBit(patch[0 + k], VIBRATO_ON, value & 1); reg = AM_VIB; index = 0; break;
		case OPLField::Sustain: setBit(patch[0 + k], SUSTAIN_ON, value & 1); reg = AM_VIB; index = 0; break;
		case OPLField::KSR: setBit(patch[0 + k], KSR, value & 1); reg = AM_VIB; index = 0; break;
		// Уровень и KSL выходных операторов запишет следующий тик громкости.
		case OPLField::KSL: patch[2 + k] = static_cast<uint8>(((value & 3) << 6) | (patch[2 + k] & TOTAL_LEVEL_MASK)); break;
		case OPLField::Level: patch[2 + k] = static_cast<uint8>((patch[2 + k] & KSL_MASK) | (value & TOTAL_LEVEL_MASK)); break;
		case OPLField::Attack: patch[4 + k] = static_cast<uint8>(((value & 15) << 4) | (patch[4 + k] & DECAY_MASK)); reg = ATTACK_DECAY; index = 4; break;
		case OPLField::Decay: patch[4 + k] = static_cast<uint8>((patch[4 + k] & ATTACK_MASK) | (value & 15)); reg = ATTACK_DECAY; index = 4; break;
		case OPLField::SustainLevel: patch[6 + k] = static_cast<uint8>(((value & 15) << 4) | (patch[6 + k] & RELEASE_MASK)); reg = SUSTAIN_RELEASE; index = 6; break;
		case OPLField::Release: patch[6 + k] = static_cast<uint8>((patch[6 + k] & SUSTAIN_MASK) | (value & 15)); reg = SUSTAIN_RELEASE; index = 6; break;
		case OPLField::Wave: patch[8 + k] = static_cast<uint8>(value & 7); reg = WAVE_SELECT; index = 8; break;
		}
		if(!voice || (slot >= 2 && !m_fourOp[oplCh]))
			continue;
		const uint8 target = static_cast<uint8>(slot >= 2 ? oplCh + 3 : oplCh);
		m_Patches[target] = patch;
		if(reg)
			Port(c, reg | (OperatorToRegister(target) + (k ? 3 : 0)), patch[index + k]);
		else if(!IsOutput(oplCh, slot))
			Port(c, KSL_LEVEL | (OperatorToRegister(target) + (k ? 3 : 0)), patch[2 + k]);
	}
}


bool OPL::FMVoiceParam(CHANNELINDEX c, uint8 field, uint8 op, uint8 value)
{
	if(!m_opn2 || !m_opn2->HasChannel(c))
		return false;
	m_opn2->VoiceParam(c, field, op, value);
	return true;
}


void OPL::OPLChannelParam(CHANNELINDEX c, uint8 what, uint8 value)
{
	if(what < 2)
	{
		if(m_opl == nullptr)
			return;
		const uint8 bit = what == 0 ? 0x80 : 0x40;
		m_depth = static_cast<uint8>((value & 1) ? (m_depth | bit) : (m_depth & ~bit));
		for(size_t chip = 0; chip < OPL_MAX_CHIPS && OplChip(chip); chip++)
			Port(c, static_cast<Register>(TREMOLO_VIBRATO_DEPTH | (chip << 9)), m_depth);
		return;
	}
	if(what != 2 || c >= MAX_CHANNELS || !m_chanPatch[c].sample)
		return;
	auto &state = m_chanPatch[c];
	for(auto &patch : state.cur)
		patch[10] = static_cast<uint8>((patch[10] & ~FEEDBACK_MASK) | ((value & 7) << 1));
	// Регистр C0 со стороной панорамы перепишет следующий тик (Pan).
	if(const uint8 oplCh = GetVoice(c); oplCh != OPL_CHANNEL_INVALID)
	{
		m_Patches[oplCh] = state.cur[0];
		if(m_fourOp[oplCh])
			m_Patches[oplCh + 3] = state.cur[1];
	}
}


void OPL::FMExtOperatorDecay(CHANNELINDEX c, uint8 op, uint8 rate, bool second)
{
	if(m_opn2)
		m_opn2->ExtOperatorDecay(c, op, rate, second);
}


void OPL::FMLfoDepth(CHANNELINDEX c, uint8 depth)
{
	if(m_ofm8 && m_ofm8->LfoDepth(c, depth))
		return;
	if(m_opn2)
		m_opn2->LfoDepth(c, depth);
}


void OPL::FMInstrumentLfo(CHANNELINDEX c, uint8 what, uint16 value)
{
	if(m_ofm8 && m_ofm8->InstrumentLfo(c, what, value))
		return;
	if(m_opn2 && what == 2)
		m_opn2->LfoRate(c, static_cast<uint8>(std::min<uint16>(value, 255)));
}


void OPL::FMLfoSpeed(uint8 speed)
{
	// Команда обычно стоит раньше первой ноты, чипа тогда ещё нет.
	if(m_logger)
		return;
	if(!m_opn2)
		m_opn2 = std::make_unique<OPN2>(m_sampleRate, m_songFrames);
	m_opn2->LfoSpeed(speed);
	if(!m_ofm8)
		m_ofm8 = std::make_unique<OFM8>(m_sampleRate, m_songFrames);
	m_ofm8->LfoSpeed(speed);
}


void OPL::FMOpmLfo(uint8 rate)
{
	if(m_logger)
		return;
	if(!m_opn2)
		m_opn2 = std::make_unique<OPN2>(m_sampleRate, m_songFrames);
	m_opn2->OpmLfo(rate);
	if(!m_ofm8)
		m_ofm8 = std::make_unique<OFM8>(m_sampleRate, m_songFrames);
	m_ofm8->OpmLfo(rate);
}


void OPL::FMNoise(CHANNELINDEX c, uint8 value)
{
	if(m_logger)
		return;
	if(!m_opn2)
		m_opn2 = std::make_unique<OPN2>(m_sampleRate, m_songFrames);
	m_opn2->Noise(c, value);
}


void OPL::FMSongClock(uint64 frames)
{
	m_songFrames = frames;
	if(m_opn2)
		m_opn2->SongClock(frames);
	if(m_ofm8)
		m_ofm8->SongClock(frames);
	for(size_t chip = 0; chip < OPL_MAX_CHIPS && OplChip(chip); chip++)
		OplChip(chip)->SetClock(frames * OPL_BASERATE / m_sampleRate);
}


void OPL::SkipAhead(CHANNELINDEX c, uint32 milliHertz, bool beatingOscillators, uint64 frames, uint32 ticks, bool more)
{
	if(m_logger)
		return;
	// Макросы шагают раз в тик. Нажатие ноты уже сделало первый шаг, а тот, что придётся
	// на первый тик игры, сделает он сам. Через минуту макросы или доиграли, или ходят по кругу.
	if(m_macros[c].Active() || (m_psg && m_psg->HasChannel(c)) || (m_ay && m_ay->HasChannel(c)))
	{
		constexpr uint32 MaxTicks = 4096;
		uint32 strike = 0;  // Тик последней атаки: макрос может повторить её посреди ноты
		for(uint32 tick = 1; tick < std::min(ticks, MaxTicks); tick++)
		{
			m_macros[c].restarted = false;
			Frequency(c, milliHertz, false, beatingOscillators);
			if(m_macros[c].restarted)
				strike = tick;
		}
		if(strike)
			frames = frames * (ticks - strike) / ticks;
	}

	if((m_psg && m_psg->SkipAhead(c, frames)) || (m_ay && m_ay->SkipAhead(c, frames))
		|| (m_ofm8 && m_ofm8->SkipAhead(c, frames)) || (m_opn2 && m_opn2->SkipAhead(c, frames, more)))
		return;
	const uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID)
		return;
	const auto samplesAt = [this](uint64 frame) { return frame * OPL_BASERATE / m_sampleRate; };
	const uint64 samples = samplesAt(m_songFrames) - samplesAt(m_songFrames - std::min(frames, m_songFrames));
	if(Opal *opl = OplChip(oplCh / OPL_CHANNELS))
		opl->SkipChannel(oplCh % OPL_CHANNELS, static_cast<uint32>(std::min<uint64>(samples, uint32_max)));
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


void OPL::PSGFurnaceState(CHANNELINDEX c, uint32 baseMilliHertz, bool directVolume)
{
	if(m_psg)
		m_psg->FurnaceState(c, baseMilliHertz, directVolume);
	if(m_ay)
		m_ay->FurnaceState(c, directVolume);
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


void OPL::GetOperatorStates(CHANNELINDEX c, FMOperatorStates &states) const
{
	if(m_ofm8)
		m_ofm8->GetOperatorStates(c, states);
	if(m_opn2)
		m_opn2->GetOperatorStates(c, states);
	const uint8 oplCh = GetVoice(c);
	if(oplCh == OPL_CHANNEL_INVALID)
		return;
	for(uint8 op = 0; op < (m_fourOp[oplCh] ? 4 : 2); op++)
	{
		const uint8 voice = static_cast<uint8>(oplCh + (op >= 2 ? 3 : 0));
		const Opal *opl = OplChip(voice / OPL_CHANNELS);
		if(!opl)
			continue;
		int stage = 0, level = 0, total = 0;
		opl->OperatorState(voice % OPL_CHANNELS, op & 1, stage, level, total);
		FMOperatorState state;
		state.strike = m_strike[oplCh];
		state.envelope = static_cast<uint16>(std::clamp(level, 0, 0x1FF) * 2);
		if(stage >= 0)
			state.stage = static_cast<FMOperatorState::Stage>(FMOperatorState::Attack + stage);
		state.SetLoudness(total * 2);
		states[op].Merge(state);
	}
}


void OPL::GetOFM8Activity(CHANNELINDEX c, std::array<uint8, 8> &activity) const
{
	if(m_ofm8)
		m_ofm8->GetActivity(c, activity);
}


bool OPL::HasChipVoiceOverflow() const
{
	if(m_voiceOverflow) return true;
	if(m_psg && m_psg->GetVoiceSteals() != 0) return true;
	if(m_ay && m_ay->GetVoiceSteals() != 0) return true;
	if(!m_opn2) return false;
	const auto &steals = m_opn2->GetVoiceSteals();
	return std::any_of(steals.begin(), steals.end(), [](uint32 s) { return s != 0; });
}


void OPL::Reset()
{
	m_voiceOverflow = false;
	m_voicePending.fill(false);
	m_voiceLost.fill(false);
	m_fade.fill(0);
	m_trackGain.fill(1.0f);
	m_linearGain.fill(1.0f);
	m_gain.fill(1.0f);
	m_songFrames = 0;
	if(m_psg)
		m_psg->Reset();
	if(m_ay)
		m_ay->Reset();
	if(m_ofm8)
		m_ofm8->Reset();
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
	m_fourOp.fill(false);
	m_fourOpMask.fill(0);
	m_depth = 0;
	m_chanPatch.fill({});
	m_OPLtoChan.fill(CHANNELINDEX_INVALID);
	m_ChanToOPL.fill(OPL_CHANNEL_INVALID);

	for(size_t chip = 0; chip < OPL_MAX_CHIPS && OplChip(chip); chip++)
	{
		const auto bank = static_cast<Register>(chip << 9);
		Port(CHANNELINDEX_INVALID, bank | 0x105, 1);  // Enable OPL3
		Port(CHANNELINDEX_INVALID, bank | 0x104, 0);  // No 4-op voices
		Port(CHANNELINDEX_INVALID, bank | TREMOLO_VIBRATO_DEPTH, 0);
	}
}


void OPL::Port(CHANNELINDEX c, OPL::Register reg, OPL::Value value)
{
	if(!m_logger)
	{
		if(Opal *opl = OplChip(reg >> 9))
			opl->Port(reg & 0x1FF, value);
	}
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
