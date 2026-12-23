/*
 * FamiTracker.cpp
 * ---------------
 * Purpose: FamiTracker / 0CC / Dn-FamiTracker playback (driver port, 2A03).
 * Notes  : Перенос из Dn-FamiTracker 0.5.0.2: ChannelHandler.cpp,
 *          Channels2A03.cpp, SeqInstHandler.cpp, InstHandlerDPCM.cpp,
 *          ChannelsN163.cpp, SeqInstHandlerN163.cpp, ChannelsFDS.cpp,
 *          SeqInstHandlerFDS.cpp, SoundGen.cpp (таблицы), APU/2A03.cpp,
 *          APU/N163.cpp, APU/FDS.cpp. FamiTracker (C) 2005-2020
 *          Jonathan Liss, 0CC-FamiTracker (C) 2014-2018 HertzDevil,
 *          Dn-FamiTracker (C) 2020-2024 D.P.C.M., GPL-2.0-or-later.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "FamiTracker.h"

#include <cmath>
#include <cstring>

#include "../include/nsfplay/xgm/devices/Sound/nes_apu.h"
#include "../include/nsfplay/xgm/devices/Sound/nes_dmc.h"
#undef External
#include "../include/mesen/Namco163Audio.h"
#include "../include/mesen/FdsAudio.h"
#include "../include/emu2413/emu2413.h"

OPENMPT_NAMESPACE_BEGIN

namespace FamiTracker
{

void Tables::Setup(bool newVibratoStyle, int n163Channels, int semitone, int cent)
{
	newVibrato = newVibratoStyle;
	const double a440 = 45. - semitone - cent / 100.;
	for(int i = 0; i < NoteCount; ++i)
	{
		const double freq = 440.0 * std::pow(2.0, (i - a440) / 12.0);
		ntsc[i] = static_cast<uint32>(std::lround((ClockNTSC / (freq * 16.0)) - 1.0));
		// CDetuneN163: period = freq * 15 * 65536 * 4 * channels / clock, не выше 0xFFFF.
		const long n = std::lround((freq * 15.0 * 262144.0 * std::max(n163Channels, 1)) / ClockNTSC);
		n163[i] = static_cast<uint32>(std::min(n, 0xFFFFL));
		// CDetuneFDS (TRANSPOSE_FDS): period = freq * 65536 * 16 / clock.
		fds[i] = static_cast<uint32>(std::lround((freq * 65536.0 * 16.0) / ClockNTSC));
		// CDetuneSaw: period = clock / (14 * freq) - 1; CDetuneS5B: clock / (16 * freq).
		saw[i] = static_cast<uint32>(std::lround((ClockNTSC / (freq * 14.0)) - 1.0));
		s5b[i] = static_cast<uint32>(std::lround(ClockNTSC / (freq * 16.0)));
		// CDetuneVRC7: F-number в октаве 1 = freq * 2^18 / (3579545 / 72).
		if(i < 12)
			vrc7[i] = static_cast<uint32>(std::lround(freq * 262144.0 / (3579545.0 / 72.0)));
	}
	static constexpr double NewDepth[] = {1.0, 1.5, 2.5, 4.0, 5.0, 7.0, 10.0, 12.0, 14.0, 17.0, 22.0, 30.0, 44.0, 64.0, 96.0, 128.0};
	static constexpr double OldDepth[] = {1.0, 1.0, 2.0, 3.0, 4.0, 7.0, 8.0, 15.0, 16.0, 31.0, 32.0, 63.0, 64.0, 127.0, 128.0, 255.0};
	for(int i = 0; i < 16; ++i)
	{
		for(int j = 0; j < 16; ++j)
		{
			const double angle = (double(j) / 16.0) * (3.1415 / 2.0);
			vibrato[i * 16 + j] = newVibrato ? int(std::sin(angle) * NewDepth[i]) : int((double(j * OldDepth[i]) / 16.0) + 1);
		}
	}
}


//////////////////////////////////////////////////////////////////////////////
// CChannelHandler

void Channel::ResetChannel()
{
	m_iInstrument = MaxInstruments;
	m_iInstTypeCurrent = INST_NONE;
	m_pInstHandler.reset();
	m_pInstrument.reset();
	m_iVolume = VolColumnMax;
	m_iDefaultVolume = (VolColumnMax >> VolColumnShift) << VolColumnShift;
	m_iDefaultDuty = 0;
	m_iDutyPeriod = 0;
	m_iInstVolume = 0;
	m_iNote = 0;
	m_iPeriod = 0;
	m_iEffect = EF_NONE;
	m_iEffectParam = 0;
	m_iPortaSpeed = 0;
	m_iPortaTo = 0;
	m_iArpState = 0;
	m_iVibratoSpeed = 0;
	m_iVibratoPhase = !m_bNewVibratoMode ? 48 : 0;
	m_iTremoloSpeed = 0;
	m_iTremoloPhase = 0;
	m_iFinePitch = 0x80;
	m_iVolSlide = 0;
	m_iVolSlideTarget = -1;
	m_bDelayEnabled = false;
	m_iNoteCut = 0;
	m_iNoteRelease = 0;
	m_iNoteVolume = -1;
	m_iNewVolume = m_iDefaultVolume;
	m_iTranspose = 0;
	m_bTransposeDown = false;
	m_iTransposeTarget = 0;
	m_iHarmonic = 1;
	m_iVibratoDepth = 0;
	m_iTremoloDepth = 0;
	m_iEchoBuffer.fill(-1);  // ECHO_BUFFER_NONE
	m_bTrigger = false;
	m_bRelease = false;
	m_bGate = false;
	ClearRegisters();
}


void Channel::WriteRegister(uint16 reg, uint8 value)
{
	m_apu->Write(reg, value);
}


void Channel::PlayNote(ChanNote note, int effColumns)
{
	// Глобальные эффекты (Fxx, Bxx, Dxx, Cxx, Oxx) исполняет движок OpenMPT;
	// у FamiTracker они убираются из ячейки ещё до задержки Gxx.
	for(int i = 0; i < effColumns; ++i)
	{
		switch(note.effNumber[i])
		{
		case EF_SPEED: case EF_GROOVE: case EF_JUMP: case EF_SKIP: case EF_HALT:
			note.effNumber[i] = EF_NONE;
			note.effParam[i] = 0;
			break;
		}
	}
	if(HandleDelay(note, effColumns))
		return;
	HandleNoteData(note, effColumns);
}


void Channel::WriteEchoBuffer(const ChanNote &note, int pos, int effColumns)
{
	constexpr int EchoNone = -1, EchoHalt = -2, EchoEcho = -3;
	if(pos < 0 || pos > EchoBufferLength)
		return;
	int value;
	switch(note.note)
	{
	case NONE: value = EchoNone; break;
	case HALT: value = EchoHalt; break;
	case ECHO: value = EchoEcho + note.octave; break;
	default:
		value = MidiNote(note.octave, note.note);
		for(int i = effColumns - 1; i >= 0; i--)
		{
			const int param = note.effParam[i] & 0x0F;
			if(note.effNumber[i] == EF_SLIDE_UP)
			{
				value += param;
				break;
			} else if(note.effNumber[i] == EF_SLIDE_DOWN)
			{
				value -= param;
				break;
			} else if(note.effNumber[i] == EF_TRANSPOSE)
			{
				if(note.effParam[i] & 0x80)
					value -= param;
				else
					value += param;
				break;
			}
		}
		value = std::max(std::min(value, NoteCount - 1), 0);
	}
	m_iEchoBuffer[pos] = value;
}


void Channel::HandleNoteData(ChanNote &note, int effColumns)
{
	constexpr int EchoNone = -1, EchoHalt = -2;
	const int lastInstrument = m_iInstrument;
	int instrument = note.instrument;
	const bool trigger = (note.note != NONE) && (note.note != HALT) && (note.note != RELEASE) && instrument != HoldInstrument;
	bool pushNone = false;
	bool handledTargetVolumeSlide = false;

	if(note.note == ECHO && note.octave <= EchoBufferLength)
	{
		const int newNote = m_iEchoBuffer[note.octave];
		if(newNote == EchoNone)
		{
			note.note = NONE;
			pushNone = true;
		} else if(newNote == EchoHalt)
		{
			note.note = HALT;
		} else if(newNote >= 0)
		{
			note.note = static_cast<uint8>(NoteOf(newNote));
			note.octave = static_cast<uint8>(OctaveOf(newNote));
		}
	}
	if((note.note != RELEASE && note.note != NONE) || pushNone)
	{
		for(int i = EchoBufferLength; i > 0; i--)
			m_iEchoBuffer[i] = m_iEchoBuffer[i - 1];
		WriteEchoBuffer(note, 0, effColumns);
	}

	if(note.note != NONE)
	{
		m_iNoteCut = 0;
		m_iNoteRelease = 0;
		if(trigger && m_iNoteVolume == 0 && !m_iVolSlide)
		{
			m_iVolume = m_iDefaultVolume;
			m_iNoteVolume = -1;
		}
		m_iTranspose = 0;
	}

	if(trigger && (m_iEffect == EF_SLIDE_UP || m_iEffect == EF_SLIDE_DOWN))
		m_iEffect = EF_NONE;

	for(int n = 0; n < effColumns; n++)
	{
		const uint8 effNum = note.effNumber[n];
		const uint8 effParam = note.effParam[n];
		HandleEffect(effNum, effParam);
		if(effNum == EF_VOLUME_SLIDE && !effParam && trigger && m_iNoteVolume == 0)
		{
			m_iVolume = m_iDefaultVolume;
			m_iNoteVolume = -1;
		} else if(effNum == EF_TARGET_VOLUME_SLIDE)
		{
			handledTargetVolumeSlide = true;
		}
	}

	if(note.vol < MaxVolume)
	{
		m_iVolume = note.vol << VolColumnShift;
		m_iDefaultVolume = m_iVolume;
		if(!handledTargetVolumeSlide && m_iVolSlideTarget >= 0)
		{
			m_iVolSlide = 0x00;
			m_iVolSlideTarget = -1;
		}
	}

	if(note.note == HALT || note.note == RELEASE)
		instrument = MaxInstruments;
	if(instrument != MaxInstruments && instrument != HoldInstrument)
	{
		m_iInstrument = instrument;
		m_pInstrument = note.inst;
	}
	const bool newInstrument = (m_iInstrument != lastInstrument && m_iInstrument != HoldInstrument)
		|| (m_iInstrument == MaxInstruments) || m_bForceReload;

	switch(note.note)
	{
	case NONE: case HALT: case RELEASE: break;
	default: m_iNote = RunNote(note.octave, note.note);
	}

	switch(note.note)
	{
	case NONE: HandleEmptyNote(); break;
	case HALT: m_bRelease = false; HandleCut(); break;
	case RELEASE: HandleRelease(); break;
	default: HandleNote(note.note, note.octave); break;
	}

	if(trigger && (m_iEffect == EF_SLIDE_DOWN || m_iEffect == EF_SLIDE_UP))
		SetupSlide();

	if((newInstrument || trigger) && m_iInstrument != MaxInstruments)
		HandleInstrument(trigger, newInstrument);
	m_bForceReload = false;
}


bool Channel::HandleInstrument(bool trigger, bool newInstrument)
{
	if(!m_pInstrument)
		return false;
	const InstType instType = m_pInstrument->type;
	if(newInstrument)
		CreateInstHandler(instType);
	m_iInstTypeCurrent = instType;
	if(!m_pInstHandler)
		return false;
	if(newInstrument)
		InstLoad(m_pInstrument);
	if(trigger || m_bForceReload)
		InstTrigger();
	return true;
}


bool Channel::CreateInstHandler(InstType)
{
	return false;
}


int Channel::TriggerNote(int note)
{
	note = std::min(note, NoteCount - 1);
	note = std::max(note, 0);
	if(!m_pNoteLookupTable)
		return note;
	return static_cast<int>(m_pNoteLookupTable[note]);
}


void Channel::CutNote()
{
	m_bGate = false;
	m_iPeriod = 0;
	m_iPortaTo = 0;
}


void Channel::ReleaseNote()
{
	if(m_pInstHandler)
		InstRelease();
	m_bRelease = true;
}


int Channel::RunNote(int octave, int note)
{
	const int newNote = MidiNote(octave, note);
	const int nesFreq = TriggerNote(newNote);
	if(m_iPortaSpeed > 0 && m_iEffect == EF_PORTAMENTO && m_bGate)
	{
		if(m_iPeriod == 0)
			m_iPeriod = nesFreq;
		m_iPortaTo = nesFreq;
	} else
	{
		m_iPeriod = nesFreq;
	}
	m_bGate = true;
	return newNote;
}


void Channel::HandleNote(int, int)
{
	m_iDutyPeriod = m_iDefaultDuty;
	m_bTrigger = true;
	m_bRelease = false;
}


void Channel::SetupSlide()
{
	const auto slideSpeed = [](int x) { return ((x & 0xF0) >> 3) + 1; };
	switch(m_iEffect)
	{
	case EF_PORTAMENTO:
		m_iPortaSpeed = m_iEffectParam;
		if(m_bGate)
			m_iPortaTo = TriggerNote(m_iNote);
		break;
	case EF_SLIDE_UP:
		m_iNote = m_iNote + (m_iEffectParam & 0xF);
		m_iPortaSpeed = slideSpeed(m_iEffectParam);
		m_iPortaTo = TriggerNote(m_iNote);
		break;
	case EF_SLIDE_DOWN:
		m_iNote = m_iNote - (m_iEffectParam & 0xF);
		m_iPortaSpeed = slideSpeed(m_iEffectParam);
		m_iPortaTo = TriggerNote(m_iNote);
		break;
	}
}


bool Channel::HandleEffect(uint8 effCmd, uint8 effParam)
{
	switch(effCmd)
	{
	case EF_PORTAMENTO:
		m_iEffectParam = effParam;
		m_iEffect = EF_PORTAMENTO;
		SetupSlide();
		if(!effParam)
			m_iPortaTo = 0;
		break;
	case EF_VIBRATO:
		m_iVibratoDepth = (effParam & 0x0F) << 4;
		m_iVibratoSpeed = effParam >> 4;
		if(!effParam)
			m_iVibratoPhase = !m_bNewVibratoMode ? 48 : 0;
		break;
	case EF_TREMOLO:
		m_iTremoloDepth = (effParam & 0x0F) << 4;
		m_iTremoloSpeed = effParam >> 4;
		if(!effParam)
			m_iTremoloPhase = 0;
		break;
	case EF_ARPEGGIO:
		m_iEffectParam = effParam;
		m_iEffect = EF_ARPEGGIO;
		break;
	case EF_PITCH:
		m_iFinePitch = effParam;
		break;
	case EF_PORTA_DOWN:
		m_iPortaSpeed = effParam;
		m_iEffectParam = effParam;
		m_iEffect = EF_PORTA_DOWN;
		break;
	case EF_PORTA_UP:
		m_iPortaSpeed = effParam;
		m_iEffectParam = effParam;
		m_iEffect = EF_PORTA_UP;
		break;
	case EF_SLIDE_UP:
		m_iEffectParam = effParam;
		m_iEffect = EF_SLIDE_UP;
		SetupSlide();
		break;
	case EF_SLIDE_DOWN:
		m_iEffectParam = effParam;
		m_iEffect = EF_SLIDE_DOWN;
		SetupSlide();
		break;
	case EF_VOLUME_SLIDE:
		m_iVolSlide = effParam;
		m_iVolSlideTarget = -1;
		if(!effParam)
			m_iDefaultVolume = m_iVolume;
		break;
	case EF_NOTE_CUT:
		if(effParam >= 0x80)
			return false;
		m_iNoteCut = effParam + 1;
		break;
	case EF_NOTE_RELEASE:
		if(effParam >= 0x80)
			return false;
		m_iNoteRelease = effParam + 1;
		break;
	case EF_DELAYED_VOLUME:
		if(!(effParam >> 4) || !(effParam & 0xF))
			break;
		m_iNoteVolume = (effParam >> 4) + 1;
		m_iNewVolume = (effParam & 0x0F) << VolColumnShift;
		break;
	case EF_TRANSPOSE:
		m_iTranspose = ((effParam & 0x70) >> 4) + 1;
		m_iTransposeTarget = effParam & 0x0F;
		m_bTransposeDown = (effParam & 0x80) != 0;
		break;
	case EF_HARMONIC:
		m_iHarmonic = effParam;
		break;
	case EF_TARGET_VOLUME_SLIDE:
		if(effParam)
		{
			m_iVolSlide = (effParam & 0xF0) >> 4;
			m_iVolSlideTarget = (effParam & 0x0F) << VolColumnShift;
		} else
		{
			m_iVolSlide = 0x00;
			m_iVolSlideTarget = -1;
			m_iDefaultVolume = m_iVolume;
		}
		break;
	default:
		return false;
	}
	return true;
}


bool Channel::HandleDelay(ChanNote &note, int effColumns)
{
	if(m_bDelayEnabled)
	{
		m_bDelayEnabled = false;
		HandleNoteData(m_cnDelayed, m_iDelayEffColumns);
	}
	for(int i = 0; i < effColumns; ++i)
	{
		if(note.effNumber[i] == EF_DELAY && note.effParam[i] > 0)
		{
			m_bDelayEnabled = true;
			m_cDelayCounter = note.effParam[i];
			m_iDelayEffColumns = effColumns;
			for(int j = 0; j < effColumns; ++j)
			{
				if(note.effNumber[j] == EF_DELAY)
				{
					note.effNumber[j] = EF_NONE;
					note.effParam[j] = 0;
				}
			}
			m_cnDelayed = note;
			return true;
		}
	}
	return false;
}


void Channel::UpdateNoteCut()
{
	if(m_iNoteCut > 0 && !--m_iNoteCut)
		HandleCut();
}


void Channel::UpdateNoteRelease()
{
	if(m_iNoteRelease > 0 && !--m_iNoteRelease)
	{
		HandleRelease();
		ReleaseNote();
	}
}


void Channel::UpdateNoteVolume()
{
	if(m_iNoteVolume > 0 && !--m_iNoteVolume)
	{
		m_iVolume = m_iNewVolume;
		if(m_iVolSlideTarget >= 0)
		{
			m_iVolSlideTarget = -1;
			m_iVolSlide = 0x00;
		}
	}
}


void Channel::UpdateTranspose()
{
	if(m_iTranspose > 0 && !--m_iTranspose)
	{
		SetNote(m_iNote + m_iTransposeTarget * (m_bTransposeDown ? -1 : 1));
		SetPeriod(TriggerNote(m_iNote));
	}
}


void Channel::UpdateDelay()
{
	if(m_bDelayEnabled)
	{
		if(!m_cDelayCounter)
		{
			m_bDelayEnabled = false;
			PlayNote(m_cnDelayed, m_iDelayEffColumns);
		} else
		{
			m_cDelayCounter--;
		}
	}
}


void Channel::UpdateVolumeSlide()
{
	m_iVolume -= (m_iVolSlide & 0x0F);
	if(m_iVolume < 0)
		m_iVolume = 0;
	m_iVolume += (m_iVolSlide & 0xF0) >> 4;
	if(m_iVolume > VolColumnMax)
		m_iVolume = VolColumnMax;
}


void Channel::UpdateTargetVolumeSlide()
{
	if(m_iVolume > m_iVolSlideTarget)
	{
		m_iVolume -= (m_iVolSlide & 0x0F);
		if(m_iVolume <= m_iVolSlideTarget)
		{
			m_iVolume = m_iVolSlideTarget;
			m_iVolSlide = 0x00;
			m_iVolSlideTarget = -1;
		}
	} else
	{
		m_iVolume += (m_iVolSlide & 0x0F);
		if(m_iVolume >= m_iVolSlideTarget)
		{
			m_iVolume = m_iVolSlideTarget;
			m_iVolSlide = 0x00;
			m_iVolSlideTarget = -1;
		}
	}
}


void Channel::UpdateVibratoTremolo()
{
	m_iVibratoPhase = (m_iVibratoPhase + m_iVibratoSpeed) & 63;
	m_iTremoloPhase = (m_iTremoloPhase + m_iTremoloSpeed) & 63;
}


void Channel::UpdateEffects()
{
	switch(m_iEffect)
	{
	case EF_ARPEGGIO:
		if(m_iEffectParam != 0)
		{
			switch(m_iArpState)
			{
			case 0:
				SetPeriod(TriggerNote(m_iNote));
				break;
			case 1:
				SetPeriod(TriggerNote(m_iNote + (m_iEffectParam >> 4)));
				if((m_iEffectParam & 0x0F) == 0)
					++m_iArpState;
				break;
			case 2:
				SetPeriod(TriggerNote(m_iNote + (m_iEffectParam & 0x0F)));
				break;
			}
			m_iArpState = (m_iArpState + 1) % 3;
		}
		break;
	case EF_PORTAMENTO:
	case EF_SLIDE_UP:
	case EF_SLIDE_DOWN:
		if(m_iPortaSpeed > 0 && m_iPortaTo)
		{
			if(m_iPeriod > m_iPortaTo)
			{
				SetPeriod(GetPeriod() - m_iPortaSpeed);
				if(m_iPeriod <= m_iPortaTo)
				{
					SetPeriod(m_iPortaTo);
					if(m_iEffect != EF_PORTAMENTO)
					{
						m_iPortaTo = 0;
						m_iPortaSpeed = 0;
						m_iEffect = EF_NONE;
					}
				}
			} else if(m_iPeriod < m_iPortaTo)
			{
				SetPeriod(GetPeriod() + m_iPortaSpeed);
				if(m_iPeriod >= m_iPortaTo)
				{
					SetPeriod(m_iPortaTo);
					if(m_iEffect != EF_PORTAMENTO)
					{
						m_iPortaTo = 0;
						m_iPortaSpeed = 0;
						m_iEffect = EF_NONE;
					}
				}
			}
		}
		break;
	// Линейной высоты в наших песнях нет: вверх — период меньше.
	case EF_PORTA_DOWN:
		SetPeriod(GetPeriod() + m_iPortaSpeed);
		break;
	case EF_PORTA_UP:
		SetPeriod(GetPeriod() - m_iPortaSpeed);
		break;
	}
}


void Channel::ProcessChannel()
{
	UpdateDelay();
	UpdateNoteCut();
	UpdateNoteRelease();
	UpdateNoteVolume();
	UpdateTranspose();
	if(m_iVolSlideTarget < 0)
		UpdateVolumeSlide();
	else
		UpdateTargetVolumeSlide();
	UpdateVibratoTremolo();
	UpdateEffects();
	if(m_pInstHandler)
		InstUpdate();
}


int Channel::GetVibrato() const
{
	const auto &table = m_tables->vibrato;
	int vibFreq = 0;
	if((m_iVibratoPhase & 0xF0) == 0x00)
		vibFreq = table[m_iVibratoDepth + m_iVibratoPhase];
	else if((m_iVibratoPhase & 0xF0) == 0x10)
		vibFreq = table[m_iVibratoDepth + 15 - (m_iVibratoPhase - 16)];
	else if((m_iVibratoPhase & 0xF0) == 0x20)
		vibFreq = -table[m_iVibratoDepth + (m_iVibratoPhase - 32)];
	else if((m_iVibratoPhase & 0xF0) == 0x30)
		vibFreq = -table[m_iVibratoDepth + 15 - (m_iVibratoPhase - 48)];
	if(!m_bNewVibratoMode)
	{
		vibFreq += table[m_iVibratoDepth + 15] + 1;
		vibFreq >>= 1;
	}
	return vibFreq;
}


int Channel::GetTremolo() const
{
	const auto &table = m_tables->vibrato;
	int tremVol = 0;
	const int phase = m_iTremoloPhase >> 1;
	if((phase & 0xF0) == 0x00)
		tremVol = table[m_iTremoloDepth + phase];
	else if((phase & 0xF0) == 0x10)
		tremVol = table[m_iTremoloDepth + 15 - (phase - 16)];
	return (tremVol >> 1);
}


int Channel::CalculatePeriod() const
{
	// Колесо высоты (GetPitch) — только у MIDI-клавиатуры, здесь ноль.
	const int detune = GetVibrato() - GetFinePitch();
	int period = GetPeriod() - detune;
	if(m_iHarmonic > 0)
		period /= m_iHarmonic;
	else
		period = m_iMaxPeriod;
	return LimitRawPeriod(period);
}


int Channel::CalculateVolume() const
{
	return LimitVolume((m_iInstVolume * (m_iVolume >> VolColumnShift)) / 15 - GetTremolo());
}


int Channel::LimitVolume(int volume) const
{
	if(!m_bGate)
		return 0;
	volume = std::max(0, std::min(m_iMaxVolume, volume));
	// Настройка «Cut sub-volume» по умолчанию выключена.
	if(volume == 0 && m_iInstVolume > 0 && m_iVolume > 0)
		return 1;
	return volume;
}


//////////////////////////////////////////////////////////////////////////////
// CSeqInstHandler / CInstHandlerDPCM

void Channel::InstLoad(std::shared_ptr<const Instrument> inst)
{
	auto &h = *m_pInstHandler;
	h.instrument = inst;
	if(h.vrc7)
		h.vrc7Update = true;
	if(h.dpcm || h.vrc7)
		return;
	for(int i = 0; i < SEQ_COUNT; i++)
	{
		const Sequence *seq = inst->seq[i].get();
		if(!seq)
		{
			h.seqState[i] = InstHandler::SEQ_STATE_DISABLED;
			h.seqPointer[i] = 0;
			h.sequence[i] = nullptr;
		} else if(seq != h.sequence[i] || h.seqState[i] == InstHandler::SEQ_STATE_DISABLED)
		{
			h.seqState[i] = InstHandler::SEQ_STATE_RUNNING;
			h.seqPointer[i] = 0;
			h.sequence[i] = seq;
		}
	}
	if(h.n163 && inst->type == INST_N163)
	{
		SetWaveLength(inst->waveSize);
		SetWavePosition(inst->wavePos);
		SetWaveCount(static_cast<int>(inst->waves.size()));
		h.forceUpdate = true;
	}
	if(h.fds)
		UpdateFDSTables();
}


void Channel::InstTrigger()
{
	auto &h = *m_pInstHandler;
	if(h.vrc7)
	{
		h.vrc7Update = true;
		return;
	}
	if(h.dpcm)
	{
		if(!h.instrument)
			return;
		const int val = GetNote();
		const int octave = OctaveOf(val);
		const int note = NoteOf(val) - 1;
		if(octave < 0 || octave >= 8)
			return;
		const DPCMKey &key = h.instrument->keys[octave][note];
		if(key.sample > 0 && key.sample <= h.instrument->samples.size() && h.instrument->samples[key.sample - 1])
		{
			WriteDCOffset(static_cast<unsigned char>(key.delta));
			SetLoopOffset(0);
			PlaySample(*h.instrument->samples[key.sample - 1], key.pitch);
		}
		return;
	}
	for(int i = 0; i < SEQ_COUNT; i++)
	{
		if(h.sequence[i] != nullptr)
		{
			h.seqState[i] = InstHandler::SEQ_STATE_RUNNING;
			h.seqPointer[i] = 0;
		}
	}
	h.volume = h.defaultVolume;
	h.noteOffset = 0;
	h.pitchOffset = 0;
	h.dutyParam = h.defaultDuty;
	if(IsActive())
		SetVolume(h.defaultVolume);
	if(h.sawtooth)
		h.ignoreDuty = h.sequence[SEQ_VOLUME] != nullptr && h.sequence[SEQ_VOLUME]->setting == SettingVolume64Steps;
	if(h.n163)
		h.forceUpdate = true;
	if(h.fds && h.instrument && h.instrument->type == INST_FDS)
	{
		SetFMSpeed(h.instrument->modSpeed);
		SetFMDepth(h.instrument->modDepth);
		SetFMDelay(h.instrument->modDelay);
		UpdateFDSTables();
	}
}


void Channel::InstRelease()
{
	auto &h = *m_pInstHandler;
	if(h.dpcm || h.vrc7 || IsReleasing())
		return;
	for(int i = 0; i < SEQ_COUNT; i++)
	{
		if(h.sequence[i] != nullptr && (h.seqState[i] == InstHandler::SEQ_STATE_RUNNING || h.seqState[i] == InstHandler::SEQ_STATE_END))
		{
			const int releasePoint = h.sequence[i]->release;
			if(releasePoint != -1)
			{
				h.seqPointer[i] = releasePoint;
				h.seqState[i] = InstHandler::SEQ_STATE_RUNNING;
			}
		}
	}
}


void Channel::InstUpdate()
{
	auto &h = *m_pInstHandler;
	if(h.vrc7)
	{
		// CInstHandlerVRC7::UpdateInstrument: патч и, у своего патча, его регистры.
		if(!h.vrc7Update || !h.instrument || h.instrument->type != INST_VRC7)
			return;
		SetPatch(h.instrument->vrc7Patch);
		if(!h.instrument->vrc7Patch)
		{
			for(size_t i = 0; i < 8; i++)
				SetCustomReg(i, h.instrument->vrc7Regs[i]);
		}
		h.vrc7Update = false;
		return;
	}
	if(h.dpcm)
		return;
	for(int i = 0; i < SEQ_COUNT && IsActive(); i++)
	{
		const Sequence *seq = h.sequence[i];
		if(seq == nullptr || seq->items.empty())
			continue;
		switch(h.seqState[i])
		{
		case InstHandler::SEQ_STATE_RUNNING:
		{
			ProcessSequence(i, seq->setting, seq->items[h.seqPointer[i]]);
			++h.seqPointer[i];
			const int release = seq->release;
			const int items = static_cast<int>(seq->items.size());
			const int loop = seq->loop;
			if(h.seqPointer[i] == (release + 1) || h.seqPointer[i] >= items)
			{
				if(loop != -1 && !(IsReleasing() && release != -1) && loop < release)
				{
					h.seqPointer[i] = loop;
				} else if(h.seqPointer[i] >= items)
				{
					if(loop >= release && loop != -1)
						h.seqPointer[i] = loop;
					else
						h.seqState[i] = InstHandler::SEQ_STATE_END;
				} else if(!IsReleasing())
				{
					--h.seqPointer[i];
				}
			}
			break;
		}
		case InstHandler::SEQ_STATE_END:
			if(i == SEQ_ARPEGGIO && seq->setting == SETTING_ARP_FIXED)
				SetPeriod(TriggerNote(GetNote()));
			h.seqState[i] = InstHandler::SEQ_STATE_HALT;
			break;
		case InstHandler::SEQ_STATE_HALT:
		case InstHandler::SEQ_STATE_DISABLED:
			break;
		}
	}
	if(h.n163)
	{
		if(h.instrument && h.instrument->type == INST_N163)
			UpdateWave();
		h.forceUpdate = false;
	}
	if(h.fds)
		UpdateFDSTables();
}


void Channel::UpdateWave()
{
	auto &h = *m_pInstHandler;
	const Instrument &inst = *h.instrument;
	if(inst.waves.empty())
		return;
	std::swap(h.waveCurrent, h.wavePrevious);
	int index = GetDutyPeriod() & 0xFF;
	if(index >= static_cast<int>(inst.waves.size()))
		index = static_cast<int>(inst.waves.size()) - 1;
	const int count = inst.waveSize >> 1;
	for(int i = 0; i < count; ++i)
		h.waveCurrent[i] = static_cast<uint8>(inst.waves[index][2 * i] | (inst.waves[index][2 * i + 1] << 4));
	if(memcmp(h.waveCurrent.data(), h.wavePrevious.data(), count) != 0 || h.forceUpdate)
		FillWaveRAM(h.waveCurrent.data(), count);
}


void Channel::ProcessSequence(int index, int setting, int value)
{
	switch(index)
	{
	case SEQ_VOLUME:
		SetVolume(value);
		break;
	case SEQ_ARPEGGIO:
		switch(setting)
		{
		case SETTING_ARP_ABSOLUTE:
			SetPeriod(TriggerNote(GetNote() + value));
			break;
		case SETTING_ARP_FIXED:
			SetPeriod(TriggerNote(value));
			break;
		case SETTING_ARP_RELATIVE:
			SetNote(GetNote() + value);
			SetPeriod(TriggerNote(GetNote()));
			break;
		case SETTING_ARP_SCHEME:
		{
			if(value < 0)
				value += 256;
			int lim = value % 0x40;
			const int scheme = value / 0x40;
			if(lim > ArpSchemeMax)
				lim -= 64;
			const unsigned char param = GetArpParam();
			switch(scheme)
			{
			case 0: break;
			case 1: lim += param >> 4; break;
			case 2: lim += param & 0x0F; break;
			case 3: lim -= param & 0x0F; break;
			}
			SetPeriod(TriggerNote(GetNote() + lim));
			break;
		}
		}
		break;
	case SEQ_PITCH:
		switch(setting)
		{
		case SETTING_PITCH_RELATIVE:
			SetPeriod(GetPeriod() + value);
			break;
		case SETTING_PITCH_ABSOLUTE:
			SetPeriod(TriggerNote(GetNote()) + value);
			break;
		}
		break;
	case SEQ_HIPITCH:
		SetPeriod(GetPeriod() + (value << 4));
		break;
	case SEQ_DUTYCYCLE:
		if(m_pInstHandler && m_pInstHandler->s5b)
		{
			// CSeqInstHandlerS5B: старшие три бита — режим, младшие пять — частота шума.
			SetDutyPeriod(value & 0xE0);
			if(value & S5BModeNoise)
				SetNoiseFreq(value & 0x1F);
			break;
		}
		SetDutyPeriod(value);
		break;
	}
}


//////////////////////////////////////////////////////////////////////////////
// CChannelHandler2A03

void Channel2A03::HandleNoteData(ChanNote &note, int effColumns)
{
	Channel::HandleNoteData(note, effColumns);
	if(note.note != NONE && note.note != HALT && note.note != RELEASE)
	{
		if(!m_bEnvelopeLoop || m_bHardwareEnvelope)
			m_bResetEnvelope = true;
	}
}


bool Channel2A03::HandleEffect(uint8 effNum, uint8 effParam)
{
	switch(effNum)
	{
	case EF_VOLUME:
		if(effParam < 0x20)
		{
			m_iLengthCounter = effParam;
			m_bEnvelopeLoop = false;
			m_bResetEnvelope = true;
		} else if(effParam >= 0xE0 && effParam < 0xE4)
		{
			if(!m_bEnvelopeLoop || !m_bHardwareEnvelope)
				m_bResetEnvelope = true;
			m_bHardwareEnvelope = ((effParam & 0x01) == 0x01);
			m_bEnvelopeLoop = ((effParam & 0x02) != 0x02);
		}
		break;
	case EF_DUTY_CYCLE:
		m_iDefaultDuty = m_iDutyPeriod = effParam;
		break;
	default:
		return Channel::HandleEffect(effNum, effParam);
	}
	return true;
}


bool Channel2A03::CreateInstHandler(InstType type)
{
	switch(type)
	{
	case INST_2A03: case INST_VRC6: case INST_N163: case INST_S5B: case INST_FDS:
		switch(m_iInstTypeCurrent)
		{
		case INST_2A03: case INST_VRC6: case INST_N163: case INST_S5B: case INST_FDS: break;
		default:
			m_pInstHandler = std::make_unique<InstHandler>();
			m_pInstHandler->defaultVolume = 0x0F;
			m_pInstHandler->defaultDuty = type == INST_S5B ? 0x40 : 0;
			return true;
		}
	default:
		break;
	}
	return false;
}


void Channel2A03::ResetChannel()
{
	m_pNoteLookupTable = (m_id == CH_NOISE) ? nullptr : m_tables->ntsc.data();
	Channel::ResetChannel();
	m_bEnvelopeLoop = true;
	m_bHardwareEnvelope = false;
	m_iLengthCounter = 1;
}


//////////////////////////////////////////////////////////////////////////////
// C2A03Square

void Square2A03::RefreshChannel()
{
	const int period = CalculatePeriod();
	const int volume = CalculateVolume();
	const char dutyCycle = static_cast<char>(m_iDutyPeriod & 0x03);
	const unsigned char hiFreq = static_cast<unsigned char>(period & 0xFF);
	const unsigned char loFreq = static_cast<unsigned char>(period >> 8);
	const int address = Address();

	if(m_bGate)
	{
		WriteRegister(static_cast<uint16>(address), static_cast<uint8>((dutyCycle << 6) | (m_bEnvelopeLoop << 5) | (!m_bHardwareEnvelope << 4) | volume));
	} else
	{
		WriteRegister(static_cast<uint16>(address), 0x30);
		m_iLastPeriod = 0xFFFF;
		return;
	}

	if(m_cSweep)
	{
		if(m_cSweep & 0x80)
		{
			WriteRegister(static_cast<uint16>(address + 1), m_cSweep);
			m_cSweep &= 0x7F;
			WriteRegister(0x4017, 0x80);
			WriteRegister(0x4017, 0x00);
			WriteRegister(static_cast<uint16>(address + 2), hiFreq);
			WriteRegister(static_cast<uint16>(address + 3), static_cast<uint8>(loFreq + (m_iLengthCounter << 3)));
			m_iLastPeriod = 0xFFFF;
		}
	} else
	{
		WriteRegister(static_cast<uint16>(address + 1), 0x08);
		WriteRegister(static_cast<uint16>(address + 2), hiFreq);
		if(loFreq != (m_iLastPeriod >> 8) || m_bResetEnvelope)
			WriteRegister(static_cast<uint16>(address + 3), static_cast<uint8>(loFreq + (m_iLengthCounter << 3)));
	}
	m_iLastPeriod = period;
	m_bResetEnvelope = false;
}


void Square2A03::ClearRegisters()
{
	const int address = Address();
	WriteRegister(static_cast<uint16>(address + 0), 0x30);
	WriteRegister(static_cast<uint16>(address + 1), 0x08);
	WriteRegister(static_cast<uint16>(address + 2), 0x00);
	WriteRegister(static_cast<uint16>(address + 3), 0x00);
	m_iLastPeriod = 0xFFFF;
}


void Square2A03::HandleNoteData(ChanNote &note, int effColumns)
{
	m_iSweep = 0;
	m_bSweeping = false;
	Channel2A03::HandleNoteData(note, effColumns);
}


bool Square2A03::HandleEffect(uint8 effNum, uint8 effParam)
{
	switch(effNum)
	{
	case EF_SWEEPUP:
		m_iSweep = 0x88 | (effParam & 0x77);
		m_iLastPeriod = 0xFFFF;
		m_bSweeping = true;
		break;
	case EF_SWEEPDOWN:
		m_iSweep = 0x80 | (effParam & 0x77);
		m_iLastPeriod = 0xFFFF;
		m_bSweeping = true;
		break;
	case EF_PHASE_RESET:
		if(effParam == 0)
			ResetPhase();
		break;
	default:
		return Channel2A03::HandleEffect(effNum, effParam);
	}
	return true;
}


void Square2A03::HandleNote(int note, int octave)
{
	Channel2A03::HandleNote(note, octave);
	if(!m_bSweeping && (m_cSweep != 0 || m_iSweep != 0))
	{
		m_iSweep = 0;
		m_cSweep = 0;
		m_iLastPeriod = 0xFFFF;
	} else if(m_bSweeping)
	{
		m_cSweep = static_cast<unsigned char>(m_iSweep);
		m_iLastPeriod = 0xFFFF;
	}
}


void Square2A03::ResetPhase()
{
	const int loPeriod = CalculatePeriod() >> 8;
	WriteRegister(static_cast<uint16>(Address() + 3), static_cast<uint8>(loPeriod + (m_iLengthCounter << 3)));
}


//////////////////////////////////////////////////////////////////////////////
// CTriangleChan

void Triangle2A03::RefreshChannel()
{
	const int freq = CalculatePeriod();
	const unsigned char hiFreq = static_cast<unsigned char>(freq & 0xFF);
	const unsigned char loFreq = static_cast<unsigned char>(freq >> 8);
	if(m_iInstVolume > 0 && m_iVolume > 0 && m_bGate)
	{
		WriteRegister(0x4008, static_cast<uint8>((m_bEnvelopeLoop << 7) | (m_iLinearCounter & 0x7F)));
		WriteRegister(0x400A, hiFreq);
		if(m_bEnvelopeLoop || m_bResetEnvelope)
			WriteRegister(0x400B, static_cast<uint8>(loFreq + (m_iLengthCounter << 3)));
	} else
	{
		WriteRegister(0x4008, 0);
	}
	m_bResetEnvelope = false;
}


bool Triangle2A03::HandleEffect(uint8 effNum, uint8 effParam)
{
	switch(effNum)
	{
	case EF_VOLUME:
		if(effParam < 0x20)
		{
			m_iLengthCounter = effParam;
			m_bEnvelopeLoop = false;
			m_bResetEnvelope = true;
			if(m_iLinearCounter == -1)
				m_iLinearCounter = 0x7F;
		} else if(effParam >= 0xE0 && effParam < 0xE4)
		{
			if(!m_bEnvelopeLoop)
				m_bResetEnvelope = true;
			m_bEnvelopeLoop = ((effParam & 0x01) != 0x01);
		}
		break;
	case EF_NOTE_CUT:
		if(effParam >= 0x80)
		{
			m_iLinearCounter = effParam - 0x80;
			m_bEnvelopeLoop = false;
			m_bResetEnvelope = true;
		} else
		{
			m_bEnvelopeLoop = true;
			return Channel2A03::HandleEffect(effNum, effParam);
		}
		break;
	default:
		return Channel2A03::HandleEffect(effNum, effParam);
	}
	return true;
}


void Triangle2A03::ClearRegisters()
{
	WriteRegister(0x4008, 0);
	WriteRegister(0x400A, 0);
	WriteRegister(0x400B, 0);
}


//////////////////////////////////////////////////////////////////////////////
// CNoiseChan

void Noise2A03::HandleNote(int note, int octave)
{
	Channel2A03::HandleNote(note, octave);
	const int newNote = (MidiNote(octave, note) & 0x0F) | 0x100;
	const int nesFreq = TriggerNote(newNote);
	if(m_iPortaSpeed > 0 && m_iEffect == EF_PORTAMENTO)
	{
		if(m_iPeriod == 0)
			m_iPeriod = nesFreq;
		m_iPortaTo = nesFreq;
	} else
	{
		m_iPeriod = nesFreq;
	}
	m_bGate = true;
	m_iNote = newNote;
}


void Noise2A03::SetupSlide()
{
	const auto slideSpeed = [](int x) { return ((x & 0xF0) >> 3) + 1; };
	switch(m_iEffect)
	{
	case EF_PORTAMENTO:
		m_iPortaSpeed = m_iEffectParam;
		break;
	case EF_SLIDE_UP:
		m_iNote += (m_iEffectParam & 0xF);
		m_iPortaSpeed = slideSpeed(m_iEffectParam);
		break;
	case EF_SLIDE_DOWN:
		m_iNote -= (m_iEffectParam & 0xF);
		m_iPortaSpeed = slideSpeed(m_iEffectParam);
		break;
	}
	m_iPortaTo = m_iNote;
}


void Noise2A03::RefreshChannel()
{
	int period = CalculatePeriod();
	const int volume = CalculateVolume();
	const char noiseMode = static_cast<char>((m_iDutyPeriod & 0x01) << 7);
	period = period & 0x0F;
	period ^= 0x0F;
	if(m_bGate)
	{
		WriteRegister(0x400C, static_cast<uint8>((m_bEnvelopeLoop << 5) | (!m_bHardwareEnvelope << 4) | volume));
	} else
	{
		WriteRegister(0x400C, 0x30);
		return;
	}
	WriteRegister(0x400E, static_cast<uint8>(noiseMode | period));
	if(m_bEnvelopeLoop || m_bResetEnvelope)
		WriteRegister(0x400F, static_cast<uint8>(m_iLengthCounter << 3));
	m_bResetEnvelope = false;
}


void Noise2A03::ClearRegisters()
{
	WriteRegister(0x400C, 0x30);
	WriteRegister(0x400E, 0);
	WriteRegister(0x400F, 0);
}


//////////////////////////////////////////////////////////////////////////////
// CDPCMChan

void DPCM2A03::HandleNoteData(ChanNote &note, int effColumns)
{
	m_iCustomPitch = -1;
	m_iRetriggerPeriod = 0;
	if(note.note != NONE)
	{
		m_iNoteCut = 0;
		m_iNoteRelease = 0;
	}
	Channel::HandleNoteData(note, effColumns);
}


bool DPCM2A03::HandleEffect(uint8 effNum, uint8 effParam)
{
	switch(effNum)
	{
	case EF_DAC:
		m_cDAC = effParam & 0x7F;
		break;
	case EF_SAMPLE_OFFSET:
		m_iOffset = effParam & 0x3F;
		break;
	case EF_DPCM_PITCH:
		m_iCustomPitch = effParam & 0x0F;
		break;
	case EF_RETRIGGER:
		m_iRetriggerPeriod = std::max(static_cast<int>(effParam), 1);
		if(m_iRetriggerCtr == 0)
			QueueSample();
		break;
	case EF_PHASE_RESET:
		if(effParam == 0)
			TriggerSample();
		break;
	case EF_NOTE_CUT:
	case EF_NOTE_RELEASE:
		return Channel::HandleEffect(effNum, effParam);
	default:
		return false;
	}
	return true;
}


void DPCM2A03::HandleNote(int note, int octave)
{
	Channel::HandleNote(note, octave);
	m_iNote = MidiNote(octave, note);
	TriggerNote(m_iNote);
	m_bGate = true;
}


bool DPCM2A03::CreateInstHandler(InstType type)
{
	if(type == INST_2A03 && m_iInstTypeCurrent != INST_2A03)
	{
		m_pInstHandler = std::make_unique<InstHandler>();
		m_pInstHandler->dpcm = true;
		return true;
	}
	return false;
}


void DPCM2A03::PlaySample(const DSample &sample, int pitch)
{
	const int sampleSize = static_cast<int>(sample.data.size());
	m_apu->SetSample(&sample);
	m_iPeriod = m_iCustomPitch != -1 ? m_iCustomPitch : pitch;
	m_iSampleLength = (sampleSize >> 4) - (m_iOffset << 2);
	m_iLoopLength = sampleSize - m_iLoopOffset;
	m_iLoop = (pitch & 0x80) >> 1;
	TriggerSample();
}


void DPCM2A03::RefreshChannel()
{
	if(m_cDAC != 255)
	{
		WriteRegister(0x4011, m_cDAC);
		m_cDAC = 255;
	}
	if(m_iRetriggerPeriod != 0)
	{
		m_iRetriggerCtr--;
		if(m_iRetriggerCtr == 0)
		{
			m_iRetriggerCtr = m_iRetriggerPeriod;
			m_bEnabled = true;
			m_bTriggerSample = true;
		}
	}
	if(m_bRelease)
	{
		WriteRegister(0x4015, 0x0F);
		m_bEnabled = false;
		m_bRelease = false;
	}
	if(!m_bEnabled)
		return;
	if(!m_bGate)
	{
		WriteRegister(0x4015, 0x0F);
		WriteRegister(0x4011, 0);
		m_bEnabled = false;
	} else if(m_bTriggerSample)
	{
		WriteRegister(0x4010, static_cast<uint8>((m_iPeriod & 0x0F) | m_iLoop));
		WriteRegister(0x4012, static_cast<uint8>(m_iOffset));
		WriteRegister(0x4013, static_cast<uint8>(m_iSampleLength));
		WriteRegister(0x4015, 0x0F);
		WriteRegister(0x4015, 0x1F);
		if(m_iLoopOffset > 0)
		{
			WriteRegister(0x4012, static_cast<uint8>(m_iLoopOffset));
			WriteRegister(0x4013, static_cast<uint8>(m_iLoopLength));
		}
		m_bTriggerSample = false;
	}
}


void DPCM2A03::ClearRegisters()
{
	WriteRegister(0x4015, 0x0F);
	WriteRegister(0x4010, 0);
	WriteRegister(0x4011, 0);
	WriteRegister(0x4012, 0);
	WriteRegister(0x4013, 0);
	m_iOffset = 0;
	m_cDAC = 255;
}


//////////////////////////////////////////////////////////////////////////////
// CChannelHandlerN163

namespace
{
constexpr int N163PitchSlideShift = 2;
}


void N163Channel::ResetChannel()
{
	m_pNoteLookupTable = m_tables->n163.data();
	Channel::ResetChannel();
	m_iWavePos = m_iWavePosOld = 0;
	m_iWaveLen = 4;
	m_bLoadWave = false;
}


bool N163Channel::HandleEffect(uint8 effNum, uint8 effParam)
{
	switch(effNum)
	{
	case EF_PORTA_DOWN:
		m_iPortaSpeed = effParam << N163PitchSlideShift;
		m_iEffectParam = effParam;
		m_iEffect = EF_PORTA_UP;
		break;
	case EF_PORTA_UP:
		m_iPortaSpeed = effParam << N163PitchSlideShift;
		m_iEffectParam = effParam;
		m_iEffect = EF_PORTA_DOWN;
		break;
	case EF_DUTY_CYCLE:
		m_iDefaultDuty = m_iDutyPeriod = effParam;
		m_bLoadWave = true;
		if(m_pInstHandler && m_pInstHandler->n163)
			m_pInstHandler->forceUpdate = true;
		break;
	case EF_N163_WAVE_BUFFER:
		if(effParam == 0x7F)
		{
			m_iWavePos = m_iWavePosOld;
			m_bDisableLoad = false;
		} else
		{
			m_iWavePos = effParam << 1;
			m_bDisableLoad = true;
		}
		if(m_pInstHandler && m_pInstHandler->n163)
			m_pInstHandler->forceUpdate = true;
		break;
	case EF_PHASE_RESET:
		if(effParam == 0)
			m_bResetPhase = true;
		break;
	default:
		// FrequencyChannelHandler меняет местами 1xx/2xx, но их N163 разобрал выше.
		return Channel::HandleEffect(effNum, effParam);
	}
	return true;
}


bool N163Channel::HandleInstrument(bool trigger, bool newInstrument)
{
	if(!Channel::HandleInstrument(trigger, newInstrument))
		return false;
	if(!m_bLoadWave && newInstrument)
		m_iDefaultDuty = 0;
	if(!m_bDisableLoad)
		m_iWavePos = m_iWavePosOld;
	return true;
}


bool N163Channel::CreateInstHandler(InstType type)
{
	switch(type)
	{
	case INST_2A03: case INST_VRC6: case INST_S5B: case INST_FDS:
		switch(m_iInstTypeCurrent)
		{
		case INST_2A03: case INST_VRC6: case INST_S5B: case INST_FDS: break;
		default:
			m_pInstHandler = std::make_unique<InstHandler>();
			m_pInstHandler->defaultDuty = type == INST_S5B ? 0x40 : 0;
			return true;
		}
		break;
	case INST_N163:
		if(m_iInstTypeCurrent != INST_N163)
		{
			m_pInstHandler = std::make_unique<InstHandler>();
			m_pInstHandler->n163 = true;
			return true;
		}
		break;
	default:
		break;
	}
	return false;
}


void N163Channel::SetupSlide()
{
	Channel::SetupSlide();
	m_iPortaSpeed <<= N163PitchSlideShift;
}


int N163Channel::ConvertDuty(int duty) const
{
	switch(m_iInstTypeCurrent)
	{
	case INST_2A03: case INST_VRC6: case INST_S5B:
		return -1;
	default:
		return duty;
	}
}


int N163Channel::CalculatePeriod() const
{
	const int detune = GetVibrato() - GetFinePitch();
	int frequency = GetPeriod() + (detune << 4);
	frequency *= m_iHarmonic;
	return LimitRawPeriod(frequency) << N163PitchSlideShift;
}


void N163Channel::RefreshChannel()
{
	const int channel = 7 - Index();
	const int waveSize = 256 - (m_iWaveLen >> 2);
	const int frequency = CalculatePeriod();
	int volume = CalculateVolume();
	const int base = 0x40 + channel * 8;
	if(!m_bGate)
		volume = 0;
	if(channel + m_iChannels >= 8)
	{
		WriteData(base + 7, ((m_iChannels - 1) << 4) | volume);
		if(!m_bGate)
			return;
		WriteData(base + 0, frequency & 0xFF);
		WriteData(base + 2, (frequency >> 8) & 0xFF);
		WriteData(base + 4, (waveSize << 2) | ((frequency >> 16) & 0x03));
		WriteData(base + 6, m_iWavePos);
	}
	if(m_bResetPhase)
	{
		m_bResetPhase = false;
		WriteData(base + 1, 0);
		WriteData(base + 3, 0);
		WriteData(base + 5, 0);
	}
}


void N163Channel::FillWaveRAM(const uint8 *buffer, int count)
{
	SetAddress(m_iWavePos >> 1, true);
	for(int i = 0; i < count; ++i)
		WriteData(buffer[i]);
}


void N163Channel::ClearRegisters()
{
	// Как у Dn: здесь берётся прямой номер канала, а не 7 - номер.
	const int channel = Index();
	const int base = 0x40 + channel * 8;
	for(int i = 0; i < 8; i++)
	{
		WriteReg(base + i, 0);
		WriteReg(base + i - 0x40, 0);
	}
	if(channel == 7)
		WriteReg(base + 7, (m_iChannels - 1) << 4);
	m_bDisableLoad = false;
	m_iDutyPeriod = 0;
}


void N163Channel::WriteReg(int reg, int value)
{
	WriteRegister(0xF800, static_cast<uint8>(reg));
	WriteRegister(0x4800, static_cast<uint8>(value));
}


void N163Channel::SetAddress(int addr, bool autoInc)
{
	WriteRegister(0xF800, static_cast<uint8>((autoInc ? 0x80 : 0) | (addr & 0x7F)));
}


void N163Channel::WriteData(int data)
{
	WriteRegister(0x4800, static_cast<uint8>(data));
}


void N163Channel::WriteData(int addr, int data)
{
	SetAddress(addr, false);
	WriteData(data);
}


//////////////////////////////////////////////////////////////////////////////
// FrequencyChannelHandler / CChannelHandlerFDS

int Channel::CalculateFrequency(bool multiplyByHarmonic) const
{
	int frequency = GetPeriod() + GetVibrato() - GetFinePitch();
	if(multiplyByHarmonic)
		frequency *= m_iHarmonic;
	return LimitRawPeriod(frequency);
}


void FDSChannel::HandleNoteData(ChanNote &note, int effColumns)
{
	m_iEffModDepth = -1;
	if(!m_bAutoModulation)
	{
		m_iEffModSpeedHi = -1;
		m_iEffModSpeedLo = -1;
	}
	m_bVolModTrigger = false;
	Channel::HandleNoteData(note, effColumns);
	if(note.note != NONE && note.note != HALT && note.note != RELEASE)
		m_bVolModTrigger = true;
	if(m_iEffModDepth != -1)
		m_iModulationDepth = m_iEffModDepth;
	if(m_iEffModSpeedHi != -1)
		m_iModulationSpeed = (m_iModulationSpeed & 0xFF) | (m_iEffModSpeedHi << 8);
	if(m_iEffModSpeedLo != -1)
		m_iModulationSpeed = (m_iModulationSpeed & 0xF00) | m_iEffModSpeedLo;
}


bool FDSChannel::HandleEffect(uint8 effNum, uint8 effParam)
{
	switch(effNum)
	{
	case EF_FDS_MOD_DEPTH:
		if(effParam < 0x40)
			m_iEffModDepth = effParam;
		else if(effParam >= 0x80 && m_bAutoModulation)
			m_iEffModSpeedHi = effParam - 0x80;
		break;
	case EF_FDS_MOD_SPEED_HI:
		if(effParam >= 0x10)
		{
			m_iEffModSpeedHi = effParam >> 4;
			m_iEffModSpeedLo = (effParam & 0x0F) + 1;
			m_bAutoModulation = true;
		} else
		{
			m_iEffModSpeedHi = effParam;
			if(m_bAutoModulation)
				m_iEffModSpeedLo = 0;
			m_bAutoModulation = false;
		}
		break;
	case EF_FDS_MOD_SPEED_LO:
		m_iEffModSpeedLo = effParam;
		if(m_bAutoModulation)
			m_iEffModSpeedHi = 0;
		m_bAutoModulation = false;
		break;
	case EF_FDS_VOLUME:
		if(effParam < 0x80)
		{
			m_iVolModRate = effParam & 0x3F;
			m_iVolModMode = (effParam >> 6) + 1;
		} else if(effParam == 0xE0)
		{
			m_iVolModMode = 0;
		}
		break;
	case EF_FDS_MOD_BIAS:
		m_iModulationOffset = effParam - 0x80;
		break;
	case EF_PHASE_RESET:
		if(effParam == 0)
			WriteRegister(0x4083, 0x80);
		break;
	// FrequencyChannelHandler: при нелинейной высоте 1xx и 2xx меняются местами.
	case EF_PORTA_UP:
		return Channel::HandleEffect(EF_PORTA_DOWN, effParam);
	case EF_PORTA_DOWN:
		return Channel::HandleEffect(EF_PORTA_UP, effParam);
	default:
		return Channel::HandleEffect(effNum, effParam);
	}
	return true;
}


int FDSChannel::CalculateVolume() const
{
	// Настройка «Use old FDS volume table» по умолчанию выключена.
	return LimitVolume(((m_iInstVolume + 1) * ((m_iVolume >> VolColumnShift) + 1) - 1) / 16 - GetTremolo());
}


bool FDSChannel::CreateInstHandler(InstType type)
{
	switch(type)
	{
	case INST_2A03: case INST_VRC6: case INST_N163: case INST_S5B:
		switch(m_iInstTypeCurrent)
		{
		case INST_2A03: case INST_VRC6: case INST_N163: case INST_S5B: break;
		default:
			m_pInstHandler = std::make_unique<InstHandler>();
			m_pInstHandler->defaultDuty = type == INST_S5B ? 0x40 : 0;
			return true;
		}
		break;
	case INST_FDS:
		if(m_iInstTypeCurrent != INST_FDS)
		{
			m_pInstHandler = std::make_unique<InstHandler>();
			m_pInstHandler->fds = true;
			m_pInstHandler->defaultVolume = 0x1F;
			return true;
		}
		break;
	default:
		break;
	}
	return false;
}


void FDSChannel::RefreshChannel()
{
	const unsigned char volume = static_cast<unsigned char>(CalculateVolume());
	if(!m_bGate)
	{
		WriteRegister(0x4080, static_cast<uint8>(0x80 | volume));
		return;
	}
	const int carrierFrequency = CalculatePeriod();
	const unsigned char loFreq = carrierFrequency & 0xFF;
	const unsigned char hiFreq = (carrierFrequency >> 8) & 0x0F;
	unsigned char modFreqLo = m_iModulationSpeed & 0xFF;
	unsigned char modFreqHi = (m_iModulationSpeed >> 8) & 0x0F;
	if(m_bAutoModulation)
	{
		const int fundFrequency = CalculateFrequency(false);
		int modFrequency = (m_iEffModSpeedLo ? fundFrequency * m_iEffModSpeedHi / m_iEffModSpeedLo : 0) + m_iModulationOffset;
		modFrequency = std::clamp(modFrequency, 0, 0xFFF);
		modFreqLo = modFrequency & 0xFF;
		modFreqHi = (modFrequency >> 8) & 0x0F;
	}
	if(m_iVolModMode)
	{
		if(m_bVolModTrigger)
		{
			m_bVolModTrigger = false;
			WriteRegister(0x4080, static_cast<uint8>(0x80 | volume));
		}
		WriteRegister(0x4080, static_cast<uint8>(((2 - m_iVolModMode) << 6) | m_iVolModRate));
	} else
	{
		WriteRegister(0x4080, static_cast<uint8>(0x80 | volume));
	}
	WriteRegister(0x4082, loFreq);
	WriteRegister(0x4083, hiFreq);
	if(m_bTrigger)
		WriteModTable();
	if(m_iModulationDelay == 0)
	{
		WriteRegister(0x4086, modFreqLo);
		WriteRegister(0x4087, modFreqHi);
		WriteRegister(0x4084, static_cast<uint8>(0x80 | m_iModulationDepth));
	} else
	{
		WriteRegister(0x4087, 0x80);
		m_iModulationDelay--;
	}
}


void FDSChannel::ClearRegisters()
{
	WriteRegister(0x4080, 0x80);
	WriteRegister(0x4082, 0x00);
	WriteRegister(0x4083, 0x80);
	WriteRegister(0x408A, 0xFF);
	WriteRegister(0x4086, 0x00);
	WriteRegister(0x4087, 0x00);
	WriteRegister(0x4084, 0x00);
	m_bAutoModulation = false;
	m_iModulationOffset = 0;
	m_iVolModMode = 0;
	m_iVolModRate = 0;
	m_bVolModTrigger = false;
	m_iModTable.fill(0);
	m_iWaveTable.fill(0);
}


void FDSChannel::WriteModTable()
{
	WriteRegister(0x4087, 0x80);
	for(int i = 0; i < 32; ++i)
		WriteRegister(0x4088, static_cast<uint8>(m_iModTable[i]));
	WriteRegister(0x4085, 0x00);
}


void FDSChannel::FillFDSWave(const int8 *buffer)
{
	if(memcmp(m_iWaveTable.data(), buffer, m_iWaveTable.size()))
	{
		memcpy(m_iWaveTable.data(), buffer, m_iWaveTable.size());
		WriteRegister(0x4089, 0x80);
		for(int i = 0; i < 0x40; ++i)
			WriteRegister(static_cast<uint16>(0x4040 + i), static_cast<uint8>(m_iWaveTable[i]));
		WriteRegister(0x4089, 0x00);
	}
}


void FDSChannel::FillFDSModTable(const int8 *buffer)
{
	if(memcmp(m_iModTable.data(), buffer, m_iModTable.size()))
	{
		memcpy(m_iModTable.data(), buffer, m_iModTable.size());
		WriteModTable();
	}
}


void Channel::UpdateFDSTables()
{
	const auto &inst = m_pInstHandler->instrument;
	if(!inst || inst->type != INST_FDS)
		return;
	FillFDSWave(inst->fdsWave.data());
	FillFDSModTable(inst->fdsMod.data());
}


//////////////////////////////////////////////////////////////////////////////
// CChannelHandlerVRC6 (ChannelsVRC6.cpp, SeqInstHandlerSawtooth.cpp)

namespace
{
constexpr int DutyVRC6From2A03[] = {1, 3, 7, 3};
constexpr int Duty2A03FromVRC6[] = {0, 0, 1, 1, 1, 1, 2, 2};
}  // namespace


int Square2A03::ConvertDuty(int duty) const
{
	switch(m_iInstTypeCurrent)
	{
	case INST_VRC6: return Duty2A03FromVRC6[duty & 0x07];
	case INST_S5B: return 0x02;
	default: return duty;
	}
}


void VRC6Channel::ResetChannel()
{
	m_pNoteLookupTable = (m_id == CH_VRC6_SAWTOOTH) ? m_tables->saw.data() : m_tables->ntsc.data();
	Channel::ResetChannel();
}


bool VRC6Channel::HandleEffect(uint8 effNum, uint8 effParam)
{
	switch(effNum)
	{
	case EF_DUTY_CYCLE:
		m_iDefaultDuty = m_iDutyPeriod = effParam;
		break;
	case EF_PHASE_RESET:
		if(effParam == 0)
			WriteRegister(static_cast<uint16>(Address() + 2), 0);
		break;
	default:
		return Channel::HandleEffect(effNum, effParam);
	}
	return true;
}


bool VRC6Channel::CreateInstHandler(InstType type)
{
	switch(type)
	{
	case INST_2A03: case INST_VRC6: case INST_N163: case INST_S5B: case INST_FDS:
		switch(m_iInstTypeCurrent)
		{
		case INST_2A03: case INST_VRC6: case INST_N163: case INST_S5B: case INST_FDS: break;
		default:
			m_pInstHandler = std::make_unique<InstHandler>();
			m_pInstHandler->defaultVolume = 0x0F;
			m_pInstHandler->defaultDuty = type == INST_S5B ? 0x40 : 0;
			return true;
		}
	default:
		break;
	}
	return false;
}


void VRC6Channel::ClearRegisters()
{
	const uint16 address = Address();
	WriteRegister(address, 0);
	WriteRegister(static_cast<uint16>(address + 1), 0);
	WriteRegister(static_cast<uint16>(address + 2), 0);
}


void VRC6Pulse::RefreshChannel()
{
	const uint16 address = Address();
	const unsigned int period = static_cast<unsigned int>(CalculatePeriod());
	const unsigned int volume = static_cast<unsigned int>(CalculateVolume());
	const unsigned char dutyCycle = static_cast<unsigned char>(m_iDutyPeriod << 4);
	if(!m_bGate)
	{
		WriteRegister(address, dutyCycle);
		return;
	}
	WriteRegister(address, static_cast<uint8>(dutyCycle | volume));
	WriteRegister(static_cast<uint16>(address + 1), static_cast<uint8>(period & 0xFF));
	WriteRegister(static_cast<uint16>(address + 2), static_cast<uint8>(0x80 | (period >> 8)));
}


int VRC6Pulse::ConvertDuty(int duty) const
{
	switch(m_iInstTypeCurrent)
	{
	case INST_2A03: return DutyVRC6From2A03[duty & 0x03];
	case INST_S5B: return 0x07;
	default: return duty;
	}
}


void VRC6Sawtooth::RefreshChannel()
{
	if(!m_bGate)
	{
		WriteRegister(0xB000, 0);
		return;
	}
	const unsigned int period = static_cast<unsigned int>(CalculatePeriod());
	const unsigned int volume = static_cast<unsigned int>(CalculateVolume());
	WriteRegister(0xB000, static_cast<uint8>(volume));
	WriteRegister(0xB001, static_cast<uint8>(period & 0xFF));
	WriteRegister(0xB002, static_cast<uint8>(0x80 | (period >> 8)));
}


bool VRC6Sawtooth::CreateInstHandler(InstType type)
{
	if(!VRC6Channel::CreateInstHandler(type))
		return false;
	m_pInstHandler->sawtooth = true;
	return true;
}


int VRC6Sawtooth::CalculateVolume() const
{
	if(m_pInstHandler && m_pInstHandler->ignoreDuty)
	{
		// Громкость в 64 шага; настройка «Use old FDS volume table» по умолчанию выключена.
		return LimitVolume(((m_iInstVolume + 1) * ((m_iVolume >> VolColumnShift) + 1) - 1) / 16 - GetTremolo());
	}
	return (Channel::CalculateVolume() << 1) | ((m_iDutyPeriod & 0x01) << 5);
}


//////////////////////////////////////////////////////////////////////////////
// CChannelHandlerMMC5 (ChannelsMMC5.cpp)

bool MMC5Square::HandleEffect(uint8 effNum, uint8 effParam)
{
	if(effNum == EF_PHASE_RESET)
	{
		if(effParam == 0)
			ResetPhase();
		return true;
	}
	// EF_VOLUME и EF_DUTY_CYCLE — как у 2A03.
	return Channel2A03::HandleEffect(effNum, effParam);
}


void MMC5Square::RefreshChannel()
{
	const int period = CalculatePeriod();
	const int volume = CalculateVolume();
	const int dutyCycle = m_iDutyPeriod & 0x03;
	const unsigned char hiFreq = static_cast<unsigned char>(period & 0xFF);
	const unsigned char loFreq = static_cast<unsigned char>(period >> 8);
	const int offs = Address();

	WriteRegister(0x5015, 0x03);
	if(m_bGate)
	{
		WriteRegister(static_cast<uint16>(offs), static_cast<uint8>((dutyCycle << 6) | (m_bEnvelopeLoop << 5) | (!m_bHardwareEnvelope << 4) | volume));
	} else
	{
		WriteRegister(static_cast<uint16>(offs), 0x30);
		m_iLastPeriod = 0xFFFF;
		return;
	}
	WriteRegister(static_cast<uint16>(offs + 2), hiFreq);
	if(loFreq != (m_iLastPeriod >> 8) || m_bResetEnvelope)
		WriteRegister(static_cast<uint16>(offs + 3), static_cast<uint8>(loFreq + (m_iLengthCounter << 3)));
	m_iLastPeriod = period;
	m_bResetEnvelope = false;
}


int MMC5Square::ConvertDuty(int duty) const
{
	switch(m_iInstTypeCurrent)
	{
	case INST_VRC6: return Duty2A03FromVRC6[duty & 0x07];
	case INST_S5B: return 0x02;
	default: return duty;
	}
}


void MMC5Square::ClearRegisters()
{
	// У Dn адрес здесь урезан до байта (unsigned char Offs), и запись уходит мимо
	// чипа; повторено как есть.
	const unsigned char offs = static_cast<unsigned char>(Address());
	WriteRegister(offs, 0x30);
	WriteRegister(static_cast<uint16>(offs + 2), 0);
	WriteRegister(static_cast<uint16>(offs + 3), 0);
	m_iLastPeriod = 0xFFFF;
}


void MMC5Square::ResetPhase()
{
	const int loPeriod = CalculatePeriod() >> 8;
	WriteRegister(static_cast<uint16>(Address() + 3), static_cast<uint8>(loPeriod + (m_iLengthCounter << 3)));
}


//////////////////////////////////////////////////////////////////////////////
// CChannelHandlerS5B (ChannelsS5B.cpp, SeqInstHandlerS5B.cpp)

void S5BChannel::SetMode(int square, int noise)
{
	auto &modes = m_s5b->modes;
	switch(Index())
	{
	case 0: modes &= 0x36; break;
	case 1: modes &= 0x2D; break;
	case 2: modes &= 0x1B; break;
	}
	modes |= (noise << (3 + Index())) | (square << Index());
}


void S5BChannel::UpdateAutoEnvelope(int period)
{
	if(m_bEnvelopeEnabled && m_iAutoEnvelopeShift)
	{
		if(m_iAutoEnvelopeShift > 8)
		{
			period >>= m_iAutoEnvelopeShift - 8 - 1;
			if(period & 0x01)
				++period;
			period >>= 1;
		} else if(m_iAutoEnvelopeShift < 8)
		{
			period <<= 8 - m_iAutoEnvelopeShift;
		}
		m_s5b->envFreqLo = static_cast<unsigned char>(period & 0xFF);
		m_s5b->envFreqHi = static_cast<unsigned char>(period >> 8);
	}
}


void S5BChannel::UpdateRegs()
{
	auto &s = *m_s5b;
	if(s.noiseFreq != s.noisePrev)
		WriteReg(0x06, (s.noisePrev = s.noiseFreq) ^ 0x1F);
	WriteReg(0x07, s.modes);
	WriteReg(0x0B, s.envFreqLo);
	WriteReg(0x0C, s.envFreqHi);
	if(s.envTrigger)
		WriteReg(0x0D, s.envType);
	s.envTrigger = false;
}


bool S5BChannel::HandleEffect(uint8 effNum, uint8 effParam)
{
	auto &s = *m_s5b;
	switch(effNum)
	{
	case EF_SUNSOFT_NOISE:
		s.defaultNoise = s.noiseFreq = effParam & 0x1F;
		break;
	case EF_SUNSOFT_ENV_HI:
		s.envFreqHi = effParam;
		break;
	case EF_SUNSOFT_ENV_LO:
		s.envFreqLo = effParam;
		break;
	case EF_SUNSOFT_ENV_TYPE:
		s.envTrigger = true;
		s.envType = effParam & 0x0F;
		m_bUpdate = true;
		m_bEnvelopeEnabled = effParam != 0;
		m_iAutoEnvelopeShift = effParam >> 4;
		break;
	case EF_DUTY_CYCLE:
	{
		// Vxx: биты 1, 2, 4 — меандр, шум, огибающая -> старшие биты скважности.
		int duty = 0;
		if(effParam & 1) duty |= S5BModeSquare;
		if(effParam & 2) duty |= S5BModeNoise;
		if(effParam & 4) duty |= S5BModeEnvelope;
		m_iDefaultDuty = m_iDutyPeriod = duty;
		break;
	}
	default:
		return Channel::HandleEffect(effNum, effParam);
	}
	return true;
}


void S5BChannel::HandleNote(int note, int octave)
{
	Channel::HandleNote(note, octave);
	if(m_iDefaultDuty & S5BModeNoise)
		m_s5b->noiseFreq = m_s5b->defaultNoise;
}


bool S5BChannel::CreateInstHandler(InstType type)
{
	switch(type)
	{
	case INST_2A03: case INST_VRC6: case INST_N163: case INST_S5B: case INST_FDS:
		switch(m_iInstTypeCurrent)
		{
		case INST_2A03: case INST_VRC6: case INST_N163: case INST_S5B: case INST_FDS: break;
		default:
			m_pInstHandler = std::make_unique<InstHandler>();
			m_pInstHandler->defaultVolume = 0x0F;
			m_pInstHandler->defaultDuty = type == INST_S5B ? 0x40 : 0;
			m_pInstHandler->s5b = true;
			return true;
		}
	default:
		break;
	}
	return false;
}


void S5BChannel::WriteReg(int reg, int value)
{
	WriteRegister(0xC000, static_cast<uint8>(reg));
	WriteRegister(0xE000, static_cast<uint8>(value));
}


void S5BChannel::ResetChannel()
{
	m_pNoteLookupTable = m_tables->s5b.data();
	Channel::ResetChannel();
	m_iDefaultDuty = m_iDutyPeriod = S5BModeSquare;
	auto &s = *m_s5b;
	s.defaultNoise = s.noiseFreq = 0;
	s.noisePrev = -1;
	m_bEnvelopeEnabled = false;
	m_iAutoEnvelopeShift = 0;
	s.envFreqHi = 0;
	s.envFreqLo = 0;
	s.envType = 0;
	s.envTrigger = false;
}


int S5BChannel::CalculateVolume() const
{
	return LimitVolume((m_iVolume >> VolColumnShift) + m_iInstVolume - 15 - GetTremolo());
}


int S5BChannel::ConvertDuty(int duty) const
{
	switch(m_iInstTypeCurrent)
	{
	case INST_2A03: case INST_VRC6: case INST_N163: return S5BModeSquare;
	default: return duty;
	}
}


void S5BChannel::ClearRegisters()
{
	WriteReg(8 + Index(), 0);
}


void S5BChannel::RefreshChannel()
{
	const int period = CalculatePeriod();
	const unsigned char loPeriod = static_cast<unsigned char>(period & 0xFF);
	const unsigned char hiPeriod = static_cast<unsigned char>(period >> 8);
	const int volume = CalculateVolume();
	const int noise = (m_bGate && (m_iDutyPeriod & S5BModeNoise)) ? 0 : 1;
	const int square = (m_bGate && (m_iDutyPeriod & S5BModeSquare)) ? 0 : 1;
	const int envelope = (m_bGate && (m_iDutyPeriod & S5BModeEnvelope)) ? 0x10 : 0;

	UpdateAutoEnvelope(period);
	SetMode(square, noise);
	WriteReg(Index() * 2, loPeriod);
	WriteReg(Index() * 2 + 1, hiPeriod);
	WriteReg(Index() + 8, volume | envelope);
	if(envelope && (m_bTrigger || m_bUpdate))
		m_s5b->envTrigger = true;
	m_bUpdate = false;
	if(m_id == CH_S5B_3)
		UpdateRegs();
}


//////////////////////////////////////////////////////////////////////////////
// CChannelHandlerVRC7 / CVRC7Channel (ChannelsVRC7.cpp). Высота хранится с двумя
// лишними битами (VRC7_PITCH_RESOLUTION), октава — отдельно; линейной высоты нет.

namespace
{
constexpr int OPLNoteOn = 0x10, OPLSustainOn = 0x20;
}


void VRC7Channel::SetCustomReg(size_t index, uint8 value)
{
	if(index < 8 && !(m_vrc7->patchFlag & (1 << index)))
		m_vrc7->patchRegs[index] = value;
}


void VRC7Channel::HandleNoteData(ChanNote &note, int effColumns)
{
	Channel::HandleNoteData(note, effColumns);
	if(m_iCommand == CMD_NOTE_TRIGGER && note.instrument == HoldInstrument)
		m_iCommand = CMD_NOTE_ON;
}


bool VRC7Channel::HandleEffect(uint8 effNum, uint8 effParam)
{
	switch(effNum)
	{
	case EF_DUTY_CYCLE:
		m_iPatch = effParam;
		break;
	case EF_VRC7_PORT:
		m_iCustomPort = effParam & 0x07;
		break;
	case EF_VRC7_WRITE:
		m_vrc7->patchRegs[m_iCustomPort] = effParam;
		m_vrc7->patchFlag |= 1 << m_iCustomPort;
		m_vrc7->regsDirty = true;
		break;
	// FrequencyChannelHandler: при нелинейной высоте 1xx и 2xx меняются местами.
	case EF_PORTA_UP:
		return Channel::HandleEffect(EF_PORTA_DOWN, effParam);
	case EF_PORTA_DOWN:
		return Channel::HandleEffect(EF_PORTA_UP, effParam);
	default:
		return Channel::HandleEffect(effNum, effParam);
	}
	return true;
}


void VRC7Channel::HandleCut()
{
	m_bGate = false;
	m_iCommand = CMD_NOTE_HALT;
}


void VRC7Channel::UpdateNoteRelease()
{
	if(m_iNoteRelease > 0 && !--m_iNoteRelease)
		HandleRelease();
}


void VRC7Channel::HandleRelease()
{
	if(!m_bRelease)
		m_iCommand = CMD_NOTE_RELEASE;
}


void VRC7Channel::HandleNote(int note, int octave)
{
	Channel::HandleNote(note, octave);
	m_bHold = true;
	if(m_iPortaSpeed > 0 && m_iEffect == EF_PORTAMENTO && m_iCommand != CMD_NOTE_HALT && m_iCommand != CMD_NOTE_RELEASE)
		CorrectOctave();
	else
		m_iCommand = CMD_NOTE_TRIGGER;
}


int VRC7Channel::RunNote(int octave, int note)
{
	const int newNote = MidiNote(octave, note);
	const int nesFreq = TriggerNote(newNote);
	if(m_iPortaSpeed > 0 && m_iEffect == EF_PORTAMENTO && m_bGate)
	{
		if(m_iPeriod == 0)
		{
			m_iPeriod = nesFreq;
			m_iOldOctave = m_iOctave = octave;
		}
		m_iPortaTo = nesFreq;
	} else
	{
		m_iPeriod = nesFreq;
		m_iPortaTo = 0;
		m_iOldOctave = m_iOctave = octave;
	}
	m_bGate = true;
	CorrectOctave();
	return newNote;
}


bool VRC7Channel::CreateInstHandler(InstType type)
{
	if(type != INST_VRC7)
		return false;
	if(m_iInstTypeCurrent != INST_VRC7)
	{
		m_pInstHandler = std::make_unique<InstHandler>();
		m_pInstHandler->vrc7 = true;
	}
	return true;
}


void VRC7Channel::SetupSlide()
{
	Channel::SetupSlide();
	CorrectOctave();
}


void VRC7Channel::CorrectOctave()
{
	// Период — по самой высокой из двух октав.
	if(m_iOldOctave == -1)
	{
		m_iOldOctave = m_iOctave;
		return;
	}
	const int offset = m_iOctave - m_iOldOctave;
	if(offset > 0)
	{
		m_iPeriod >>= offset;
		m_iOldOctave = m_iOctave;
	} else if(offset < 0)
	{
		m_iPortaTo >>= -offset;
		m_iOctave = m_iOldOctave;
	}
}


int VRC7Channel::TriggerNote(int note)
{
	m_iTriggeredNote = note;
	if(m_iCommand != CMD_NOTE_TRIGGER && m_iCommand != CMD_NOTE_HALT)
		m_iCommand = CMD_NOTE_ON;
	m_iOctave = note / 12;
	return GetFnum(note);
}


int VRC7Channel::CalculateVolume() const
{
	return std::clamp((m_iVolume >> VolColumnShift) - GetTremolo(), 0, 15);
}


int VRC7Channel::CalculatePeriod() const
{
	// Колесо высоты (GetPitch) — только у MIDI-клавиатуры, здесь ноль.
	const int detune = GetVibrato() - GetFinePitch();
	const int period = LimitPeriod(GetPeriod() + detune * 4);
	return LimitRawPeriod(period) >> 2;
}


void VRC7Channel::RefreshChannel()
{
	const int volume = CalculateVolume();
	const int fnum = CalculatePeriod();
	const int bnum = m_iOctave;

	if(m_iPatch != -1)
	{
		m_iDutyPeriod = m_iPatch;
		m_iPatch = -1;
	}
	// Свой патч пишется при атаке ноты с ним и после Hxx/Ixx.
	if((m_iDutyPeriod == 0 && m_iCommand == CMD_NOTE_TRIGGER) || m_vrc7->regsDirty)
	{
		for(int i = 0; i < 8; ++i)
			RegWrite(i, m_vrc7->patchRegs[i]);
	}
	m_vrc7->regsDirty = false;

	if(!m_bGate)
		m_iCommand = CMD_NOTE_HALT;

	int cmd = 0;
	switch(m_iCommand)
	{
	case CMD_NOTE_TRIGGER:
		RegWrite(0x20 + Index(), 0);
		m_iCommand = CMD_NOTE_ON;
		cmd = OPLNoteOn | OPLSustainOn;
		break;
	case CMD_NOTE_ON:
		cmd = m_bHold ? OPLNoteOn : OPLSustainOn;
		break;
	case CMD_NOTE_HALT:
		cmd = 0;
		break;
	case CMD_NOTE_RELEASE:
		cmd = OPLSustainOn;
		break;
	default:
		break;
	}

	RegWrite(0x10 + Index(), fnum & 0xFF);
	if(m_iCommand != CMD_NOTE_HALT)
		RegWrite(0x30 + Index(), ((m_iDutyPeriod << 4) | (volume ^ 0x0F)) & 0xFF);
	RegWrite(0x20 + Index(), ((fnum >> 8) & 1) | (bnum << 1) | cmd);

	if(m_id == CH_VRC7_6)
		m_vrc7->patchFlag = 0;
}


void VRC7Channel::ClearRegisters()
{
	for(int i = 0x10; i < 0x30; i += 0x10)
		RegWrite(i + Index(), 0);
	RegWrite(0x30 + Index(), 0x0F);
	m_iNote = 0;
	m_iOctave = m_iOldOctave = -1;
	m_iPatch = -1;
	m_iEffect = EF_NONE;
	m_iCommand = CMD_NOTE_HALT;
	m_iCustomPort = 0;
}


void VRC7Channel::RegWrite(int reg, int value)
{
	WriteRegister(0x9010, static_cast<uint8>(reg));
	WriteRegister(0x9030, static_cast<uint8>(value));
}


namespace
{
// Ядра VRC6, MMC5 и 5B — перенос APU/VRC6.cpp, APU/Square.cpp + APU/MMC5.cpp,
// APU/S5B.cpp из Dn. Выход канала уходит в микшер изменениями (CChannel::Mix);
// mix(value, time) получает новый уровень и такт внутри обрабатываемого куска.

struct VRC6PulseUnit
{
	int dutyCycle = 0, volume = 0, gate = 0, enabled = 0;
	int period = 0, periodLow = 0, periodHigh = 0, counter = 0, dutyCounter = 0;
	void Reset() { *this = {}; }
	template<typename F> void Write(int address, uint8 value, F &&mix)
	{
		switch(address)
		{
		case 0:
			gate = value & 0x80;
			dutyCycle = ((value & 0x70) >> 4) + 1;
			volume = value & 0x0F;
			if(gate)
				mix(-volume, 0u);
			break;
		case 1:
			periodLow = value;
			period = periodLow + (periodHigh << 8);
			break;
		case 2:
			if(!enabled)
				dutyCounter = 0;
			enabled = value & 0x80;
			periodHigh = value & 0x0F;
			period = periodLow + (periodHigh << 8);
			break;
		}
	}
	template<typename F> void Process(uint32 time, F &&mix)
	{
		if(!enabled || period == 0)
			return;
		uint32 t = 0;
		while(static_cast<int64>(time) >= counter)
		{
			time -= counter;
			t += counter;
			counter = period + 1;
			dutyCounter = (dutyCounter + 1) & 0x0F;
			mix(-((gate || dutyCounter >= dutyCycle) ? volume : 0), t);
		}
		counter -= time;
	}
};

struct VRC6SawUnit
{
	int phaseAccumulator = 0, phaseInput = 0, enabled = 0, resetReg = 0;
	int period = 0, periodLow = 0, periodHigh = 0, counter = 0;
	void Reset() { *this = {}; }
	void Write(int address, uint8 value)
	{
		switch(address)
		{
		case 0:
			phaseInput = value & 0x3F;
			break;
		case 1:
			periodLow = value;
			period = periodLow + (periodHigh << 8);
			break;
		case 2:
			if(!enabled)
			{
				resetReg = 0;
				phaseAccumulator = 0;
			}
			enabled = value & 0x80;
			periodHigh = value & 0x0F;
			period = periodLow + (periodHigh << 8);
			break;
		}
	}
	template<typename F> void Process(uint32 time, F &&mix)
	{
		if(!enabled || !period)
			return;
		uint32 t = 0;
		while(static_cast<int64>(time) >= counter)
		{
			time -= counter;
			t += counter;
			counter = period + 1;
			if(resetReg & 1)
				phaseAccumulator = (phaseAccumulator + phaseInput) & 0xFF;
			resetReg++;
			if(resetReg == 14)
			{
				phaseAccumulator = 0;
				resetReg = 0;
			}
			mix(-(phaseAccumulator >> 3), t);
		}
		counter -= time;
	}
};

constexpr uint8 LengthTable[] =
{
	0x0A, 0xFE, 0x14, 0x02, 0x28, 0x04, 0x50, 0x06, 0xA0, 0x08, 0x3C, 0x0A, 0x0E, 0x0C, 0x1A, 0x0E,
	0x0C, 0x10, 0x18, 0x12, 0x30, 0x14, 0x60, 0x16, 0xC0, 0x18, 0x48, 0x1A, 0x10, 0x1C, 0x20, 0x1E,
};

// CSquare в роли канала MMC5 (свип у MMC5 не пишется).
struct MMC5SquareUnit
{
	static constexpr uint8 DutyTable[4][16] =
	{
		{0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
		{0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
		{0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0},
		{1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1},
	};
	int dutyLength = 0, dutyCycle = 0, looping = 0, envelopeFix = 0, envelopeSpeed = 1, envelopeVolume = 0;
	int fixedVolume = 0, envelopeCounter = 1, period = 0, counter = 0, lengthCounter = 0;
	int enabled = 0, controlReg = 0;
	void Reset()
	{
		*this = {};
		Write(0, 0);
		Write(2, 0);
		Write(3, 0);
	}
	void Write(int address, uint8 value)
	{
		switch(address)
		{
		case 0:
			dutyLength = value >> 6;
			fixedVolume = value & 0x0F;
			looping = value & 0x20;
			envelopeFix = value & 0x10;
			envelopeSpeed = (value & 0x0F) + 1;
			break;
		case 2:
			period = value | (period & 0x0700);
			break;
		case 3:
			period = ((value & 0x07) << 8) | (period & 0xFF);
			lengthCounter = LengthTable[(value & 0xF8) >> 3];
			dutyCycle = 0;
			envelopeVolume = 0x0F;
			envelopeCounter = envelopeSpeed;
			if(controlReg)
				enabled = 1;
			break;
		}
	}
	void WriteControl(uint8 value)
	{
		controlReg = value & 0x01;
		if(controlReg == 0)
			enabled = 0;
	}
	template<typename F> void Process(uint32 time, F &&mix)
	{
		if(!period)
			return;
		const bool valid = period > 0 && enabled != 0 && lengthCounter > 0;
		uint32 t = 0;
		while(static_cast<int64>(time) >= counter)
		{
			time -= counter;
			t += counter;
			counter = period + 1;
			const int volume = envelopeFix ? fixedVolume : envelopeVolume;
			mix(-((valid && DutyTable[dutyLength][dutyCycle]) ? volume : 0), t);
			dutyCycle = (dutyCycle + 1) & 0x0F;
		}
		counter -= time;
	}
	void ClockSequence()
	{
		if(--envelopeCounter == 0)
		{
			envelopeCounter = envelopeSpeed;
			if(!envelopeFix)
			{
				if(looping)
					envelopeVolume = (envelopeVolume - 1) & 0x0F;
				else if(envelopeVolume > 0)
					envelopeVolume--;
			}
		}
		if(looping == 0 && lengthCounter > 0)
			--lengthCounter;
	}
};

struct S5BUnit
{
	static constexpr int32 ExpVolume[32] =
	{
		0, 1, 1, 2, 2, 3, 3, 4, 5, 6, 7, 9, 11, 13, 15, 18,
		22, 26, 31, 37, 45, 53, 63, 76, 90, 106, 127, 151, 180, 212, 255, 255,
	};
	struct Voice
	{
		uint8 volume = 0;
		uint32 period = 0, periodClock = 0;
		bool squareHigh = false, squareDisable = true, noiseDisable = true;
		uint32 TimeLeft() const { return (period < 2u || !volume) ? 0xFFFFFu : period - periodClock; }
	};
	std::array<Voice, 3> voices;
	uint8 port = 0;
	uint32 noiseState = 0xFFFF, noisePeriod = 0x1F << 5, noiseClock = 0;
	uint32 envelopePeriod = 0, envelopeClock = 0;
	int envelopeLevel = 0, envelopeShape = 0;
	bool envelopeHold = true;
	void Reset() { *this = {}; }
	void Write(uint16 address, uint8 value)
	{
		if(address == 0xC000)
			port = value & 0x0F;
		else if(address == 0xE000)
			WriteReg(port, value);
	}
	void WriteReg(uint8 reg, uint8 value)
	{
		switch(reg)
		{
		case 0x00: case 0x02: case 0x04:
			voices[reg >> 1].period = (voices[reg >> 1].period & 0xF000) | (value << 4);
			break;
		case 0x01: case 0x03: case 0x05:
			voices[reg >> 1].period = (voices[reg >> 1].period & 0x0FF0) | ((value & 0x0F) << 12);
			break;
		case 0x06:
			noisePeriod = value ? ((value & 0x1F) << 5) : 0x10;
			break;
		case 0x07:
			for(int i = 0; i < 3; ++i)
			{
				voices[i].squareDisable = (value & (1 << i)) != 0;
				voices[i].noiseDisable = (value & (1 << (i + 3))) != 0;
			}
			break;
		case 0x08: case 0x09: case 0x0A:
			voices[reg - 0x08].volume = static_cast<uint8>(value * 2);
			break;
		case 0x0B:
			envelopePeriod = (envelopePeriod & 0xFF000) | (value << 4);
			break;
		case 0x0C:
			envelopePeriod = (envelopePeriod & 0x00FF0) | (value << 12);
			break;
		case 0x0D:
			envelopeClock = 0;
			envelopeShape = value;
			envelopeHold = false;
			envelopeLevel = (value & 0x04) ? 0 : 0x1F;
			break;
		}
	}
	void RunEnvelope(uint32 time)
	{
		envelopeClock += time;
		if(envelopeClock >= envelopePeriod && envelopePeriod)
		{
			envelopeClock = 0;
			if(!envelopeHold)
			{
				envelopeLevel += (envelopeShape & 0x04) ? 1 : -1;
				envelopeLevel &= 0x3F;
			}
			if(envelopeLevel & 0x20)
			{
				if(envelopeShape & 0x08)
				{
					if((envelopeShape & 0x03) == 0x01 || (envelopeShape & 0x03) == 0x02)
						envelopeShape ^= 0x04;
					if(envelopeShape & 0x01)
						envelopeHold = true;
					envelopeLevel = (envelopeShape & 0x04) ? 0 : 0x1F;
				} else
				{
					envelopeHold = true;
					envelopeLevel = 0;
				}
			}
		}
	}
	void RunNoise(uint32 time)
	{
		noiseClock += time;
		if(noiseClock >= noisePeriod)
		{
			noiseClock = 0;
			if(noiseState & 0x01)
				noiseState ^= 0x24000;
			noiseState >>= 1;
		}
	}
	// mix(voice, value, time)
	template<typename F> void Process(uint32 time, F &&mix)
	{
		uint32 t = 0;
		while(time > 0)
		{
			uint32 run = time;
			if(envelopeClock < envelopePeriod)
				run = std::min(envelopePeriod - envelopeClock, run);
			if(noiseClock < noisePeriod)
				run = std::min(noisePeriod - noiseClock, run);
			for(const auto &v : voices)
				run = std::min(v.TimeLeft(), run);
			time -= run;
			t += run;
			RunEnvelope(run);
			RunNoise(run);
			for(auto &v : voices)
			{
				v.periodClock += run;
				if(v.periodClock >= v.period)
				{
					v.periodClock = 0;
					v.squareHigh = !v.squareHigh;
				}
			}
			for(int i = 0; i < 3; i++)
			{
				const auto &v = voices[i];
				const int level = ((v.volume & 0x20) ? envelopeLevel : v.volume) & 0x1F;
				int32 out = ExpVolume[level];
				if(!v.squareDisable && !v.squareHigh && v.period >= 2u)
					out = 0;
				if(!v.noiseDisable && !(noiseState & 0x01))
					out = 0;
				mix(i, -out, t);
			}
		}
	}
};
}  // namespace


//////////////////////////////////////////////////////////////////////////////
// APU (C2A03)

struct APU::Core
{
	struct SampleMem : xgm::IDevice
	{
		const DSample *sample = nullptr;
		void Reset() override {}
		bool Write(xgm::UINT32, xgm::UINT32, xgm::UINT32) override { return false; }
		bool Read(xgm::UINT32 adr, xgm::UINT32 &val, xgm::UINT32) override
		{
			const uint32 offset = (adr & 0xFFFF) - 0xC000;
			val = (sample && offset < sample->data.size()) ? sample->data[offset] : 0;
			return true;
		}
	};
	xgm::NES_APU apu1;
	xgm::NES_DMC apu2;
	xgm::NES_CPU cpu;
	SampleMem sampleMem;
	Namco163Audio n163;
	FdsAudio fds;
	VRC6PulseUnit vrc6Pulse[2];
	VRC6SawUnit vrc6Saw;
	MMC5SquareUnit mmc5[2];
	S5BUnit s5b;
	// Секвенсор 240 Гц (CAPU::ClockSequence) — у MMC5 огибающая и счётчик длины.
	uint32 sequencerClock = 0, sequencerNext = 0, sequencerCount = 0;
	// Последний отданный уровень каналов VRC6 (3), MMC5 (2) и 5B (3).
	std::array<int32, 8> expLevel{};
	// VRC7 (CVRC7): emu2413 на частоте вывода, адрес регистра и прошлый отсчёт.
	OPLL *opll = nullptr;
	uint32 opllRate = 0;
	uint8 vrc7Reg = 0;
	int32 vrc7Last = 0;

	Core() : opll(OPLL_new(3579545, 44100)), opllRate(44100) {}
	~Core() { if(opll) OPLL_delete(opll); }
	Core(const Core &) = delete;
	Core &operator=(const Core &) = delete;
	void SetOPLLRate(uint32 rate)
	{
		if(rate != opllRate)
		{
			OPLL_setRate(opll, rate);
			opllRate = rate;
		}
	}
	// CVRC7::EndFrame: отсчёт emu2413 × 4,6 (CVRC7::AMPLIFY), до 16 бит, среднее с прошлым.
	int32 VRC7Sample()
	{
		const int32 sample = std::clamp(static_cast<int32>(static_cast<double>(OPLL_calc(opll)) * 4.6), int32(-32768), int32(32767));
		const int32 out = (sample + vrc7Last) >> 1;
		vrc7Last = sample;
		return out;
	}
};


APU::APU() : m_core(std::make_unique<Core>())
{
	m_core->apu2.SetOption(xgm::NES_DMC::OPT_RANDOMIZE_TRI, 0);
	m_core->apu2.SetOption(xgm::NES_DMC::OPT_RANDOMIZE_NOISE, 0);
	m_core->apu1.SetClock(ClockNTSC);
	m_core->apu2.SetClock(ClockNTSC);
	m_core->apu2.SetPal(false);
	Reset();
}


APU::~APU() = default;


void APU::SetSample(const DSample *sample)
{
	m_core->sampleMem.sample = sample;
}


void APU::SetMask(int mask)
{
	m_core->apu1.SetMask(mask & 3);
	m_core->apu2.SetMask((mask >> 2) & 7);
	m_n163Mask = (mask >> CH_N163_1) & 0xFF;
	m_fdsMute = (mask >> CH_FDS) & 1;
	m_mask = mask;
}


void APU::Reset()
{
	auto &m_apu1 = m_core->apu1;
	auto &m_apu2 = m_core->apu2;
	m_apu2.SetAPU(&m_apu1);
	m_apu2.SetMemory(&m_core->sampleMem);
	m_apu2.SetCPU(&m_core->cpu);
	m_apu1.Reset();
	m_apu2.Reset();
	m_core->n163.Reset();
	// Настройка Dn «N163 multiplexing» (по умолчанию включена) на деле значит
	// N163DisableMultiplexing: каналы N163 смешиваются линейно.
	m_core->n163.SetMixing(true);
	m_core->fds.Reset();
	m_core->vrc6Pulse[0].Reset();
	m_core->vrc6Pulse[1].Reset();
	m_core->vrc6Saw.Reset();
	m_core->mmc5[0].Reset();
	m_core->mmc5[1].Reset();
	m_core->s5b.Reset();
	// CVRC7::Reset: тип чипа и патчи (по умолчанию — VRC7, набор Nuke.YKT).
	OPLL_setChipType(m_core->opll, m_externalOPLL ? 0 : 1);
	if(m_externalOPLL)
		OPLL_setPatch(m_core->opll, m_opllPatches.data());
	else
		OPLL_resetPatch(m_core->opll, 0);
	OPLL_reset(m_core->opll);
	m_core->vrc7Reg = 0;
	m_core->vrc7Last = 0;
	m_core->sequencerClock = 0;
	m_core->sequencerCount = 0;
	m_core->sequencerNext = ClockNTSC / 240;
	m_core->expLevel.fill(0);
	m_level[2] = m_level[3] = 0;
	m_fdsLowPass = 0.0;
	m_n163LowPass = 0.0;
	for(auto &lane : m_lanes)
		lane.Reset();
	m_apu2.Tick(0);
	int32 out[2];
	m_apu1.Render(out);
	m_level[0] = out[0];
	m_apu2.Render(out);
	m_level[1] = out[0];
	// Blip_Synth::center_dc у TND: исходный уровень — ноль.
	m_lanes[0].base = m_level[0];
	m_lanes[1].base = m_level[1];
	// Начальный уровень фильтра басов ставит первый Render: громкость 2A03
	// зависит от расширений.
	m_dcPending = true;
	m_dc[1] = 0.0;
	m_clockFraction = 0.0;
	m_core->sampleMem.sample = nullptr;
}


void APU::Write(uint16 address, uint8 value)
{
	// CAPU::Write: 0x4000-0x4017 — 2A03, 0x4800 и 0xE000-0xFFFF — N163.
	if(address >= 0x4000 && address <= 0x4017)
	{
		m_core->apu1.Write(address, value);
		m_core->apu2.Write(address, value);
		return;
	}
	// Остальное CAPU::Write отдаёт всем включённым расширениям: у 5B и N163
	// адрес 0xE000 общий, и запись 5B доходит до N163 так же, как у Dn.
	if((m_expansion & ChipFDS) && address >= 0x4040 && address <= 0x408A)
		m_core->fds.WriteRegister(address, value);
	if((m_expansion & ChipN163) && ((address >= 0x4800 && address <= 0x4FFF) || address >= 0xE000))
		m_core->n163.WriteRegister(address, value);
	if((m_expansion & ChipVRC6) && address >= 0x9000 && address <= 0xB002 && (address & 0x0FFF) <= 2)
	{
		const int reg = address & 3;
		if(address < 0xB000)
		{
			const int index = (address >> 12) - 9;
			m_core->vrc6Pulse[index].Write(reg, value, [&](int32 level, uint32) { MixExpansion(4, index, CH_VRC6_PULSE1 + index, level, 0.0); });
		} else
		{
			m_core->vrc6Saw.Write(reg, value);
		}
	}
	if(m_expansion & ChipMMC5)
	{
		switch(address)
		{
		case 0x5000: case 0x5002: case 0x5003: m_core->mmc5[0].Write(address & 3, value); break;
		case 0x5004: case 0x5006: case 0x5007: m_core->mmc5[1].Write(address & 3, value); break;
		case 0x5015:
			m_core->mmc5[0].WriteControl(value & 1);
			m_core->mmc5[1].WriteControl((value >> 1) & 1);
			break;
		}
	}
	if((m_expansion & ChipS5B) && (address == 0xC000 || address == 0xE000))
		m_core->s5b.Write(address, value);
	if(m_expansion & ChipVRC7)
	{
		if(address == 0x9010)
			m_core->vrc7Reg = value;
		else if(address == 0x9030)
			OPLL_writeReg(m_core->opll, m_core->vrc7Reg, value);
	}
}


void APU::MixExpansion(int lane, int slot, int channel, int32 level, double position)
{
	if(m_mask & (1 << channel))
		level = 0;
	int32 &last = m_core->expLevel[slot];
	if(level != last)
	{
		m_lanes[lane].Add(level - last, position);
		last = level;
	}
}


void APU::RunExpansions(uint32 total, double clocksPerSample, bool render)
{
	// CAPU::Process для VRC6, MMC5 и 5B за total тактов. Без render чипы только
	// тактуются (перемотка), уровни дорожек остаются прежними.
	auto &core = *m_core;
	const auto position = [clocksPerSample](uint32 t) { return std::clamp(static_cast<double>(t) / clocksPerSample, 0.0, 0.999999); };
	if(m_expansion & ChipVRC6)
	{
		for(int i = 0; i < 2; i++)
		{
			core.vrc6Pulse[i].Process(total, [&](int32 level, uint32 t)
			{
				if(render)
					MixExpansion(4, i, CH_VRC6_PULSE1 + i, level, position(t));
			});
		}
		core.vrc6Saw.Process(total, [&](int32 level, uint32 t)
		{
			if(render)
				MixExpansion(4, 2, CH_VRC6_SAWTOOTH, level, position(t));
		});
	}
	// Секвенсор 240 Гц идёт всегда; MMC5 тактуется кусками между его шагами.
	for(uint32 now = 0; now < total;)
	{
		const uint32 run = std::min(total - now, core.sequencerNext - core.sequencerClock);
		if(m_expansion & ChipMMC5)
		{
			for(int i = 0; i < 2; i++)
			{
				core.mmc5[i].Process(run, [&](int32 level, uint32 t)
				{
					if(render)
						MixExpansion(5, 3 + i, CH_MMC5_SQUARE1 + i, level, position(now + t));
				});
			}
		}
		now += run;
		core.sequencerClock += run;
		if(core.sequencerClock == core.sequencerNext)
		{
			if(++core.sequencerCount == 240)
				core.sequencerClock = core.sequencerCount = 0;
			core.sequencerNext = static_cast<uint32>(static_cast<uint64>(ClockNTSC) * (core.sequencerCount + 1) / 240);
			core.mmc5[0].ClockSequence();
			core.mmc5[1].ClockSequence();
		}
	}
	if(m_expansion & ChipS5B)
	{
		core.s5b.Process(total, [&](int voice, int32 level, uint32 t)
		{
			if(render)
				MixExpansion(6, 5 + voice, CH_S5B_1 + voice, level, position(t));
		});
	}
}


void APU::Advance(size_t count, uint32 rate)
{
	// Прогон без звука (перемотка): чипы тактуются, но сигнал не собирается.
	// Уровни дорожек не трогаем — первая настоящая ступенька после прогона
	// посчитается от них.
	auto &m_apu1 = m_core->apu1;
	auto &m_apu2 = m_core->apu2;
	const double clocksPerSample = static_cast<double>(ClockNTSC) / rate;
	m_clockFraction += clocksPerSample * count;
	const uint32 total = static_cast<uint32>(m_clockFraction);
	m_clockFraction -= total;
	uint32 now = 0;
	while(now < total)
	{
		const uint32 dclocks = std::max<uint32>(1, std::min({m_apu1.ClocksUntilLevelChange(), m_apu2.ClocksUntilLevelChange(), total - now}));
		m_apu2.TickFrameSequence(dclocks);
		m_apu1.Tick(dclocks);
		m_apu2.Tick(dclocks);
		now += dclocks;
	}
	if(m_expansion & 16)
	{
		auto &n163 = m_core->n163;
		for(now = 0; now < total;)
		{
			const uint32 skip = std::min<uint32>(n163.ClockAudioMaxSkip(), total - now);
			if(skip > 0)
			{
				n163.SkipClockAudio(skip);
				now += skip;
			}
			if(now >= total)
				break;
			n163.ClockAudio();
			now++;
		}
	}
	RunExpansions(total, clocksPerSample, false);
	if(m_expansion & ChipVRC7)
	{
		m_core->SetOPLLRate(rate);
		for(size_t i = 0; i < count; i++)
			m_core->VRC7Sample();
	}
	if(m_expansion & 4)
	{
		auto &fds = m_core->fds;
		for(now = 0; now < total;)
		{
			const uint32 skip = std::min<uint32>(fds.ClockAudioMaxSkip(), total - now);
			if(skip > 0)
			{
				fds.SkipClockAudio(skip);
				now += skip;
			}
			if(now >= total)
				break;
			fds.ClockAudio();
			now++;
		}
	}
}


// Blip_Synth_::volume_unit: громкость синтезатора становится целым множителем
// delta_factor = floor(unit * 2^30 / kernel_unit + 0.5), ядро — 32768; если
// множитель меньше 2, ядро делится пополам, а множитель удваивается. При малых
// громкостях это округление заметно: 2A03 при одном N163 (0,7 / 10000) идёт с
// множителем 2 вместо 2,29, то есть на 1,2 дБ тише формулы, при VRC6 — 3 вместо
// 2,62 (+1,2 дБ). Возвращает громкость, которую синтезатор даёт на деле.
static double BlipVolume(double unit)
{
	double factor = unit * 32768.0;
	if(factor <= 0.0)
		return 0.0;
	double scale = 1.0;
	while(factor < 2.0)
	{
		factor *= 2.0;
		scale *= 2.0;
	}
	return std::floor(factor + 0.5) / scale / 32768.0;
}


void APU::Render(int32 *target, size_t count, double gain, uint32 rate, ChannelScopes *scopes, const ScopeMap *scopeMap)
{
	auto &m_apu1 = m_core->apu1;
	auto &m_apu2 = m_core->apu2;
	auto &n163 = m_core->n163;
	const bool hasN163 = (m_expansion & 16) != 0;
	const double clocksPerSample = static_cast<double>(ClockNTSC) / rate;
	// Фильтр басов Blip_Buffer у Dn — 30 Гц, у N163 свой фильтр верхов 12 кГц.
	const double dcCoef = 1.0 - std::exp(-6.283185307179586 * 30.0 / rate);
	const double n163Alpha = 1.0 - std::exp(-6.283185307179586 * 12000.0 / rate);
	const double fdsAlpha = 1.0 - std::exp(-6.283185307179586 * 2000.0 / rate);
	// CMixer::GetAttenuation (смешивание по-старому): запас под расширения.
	double attenuation = 1.0;
	if(m_expansion & ChipVRC6) attenuation *= 0.80;
	if(m_expansion & ChipVRC7) attenuation *= 0.64;
	if(m_expansion & ChipFDS) attenuation *= 0.90;
	if(m_expansion & ChipMMC5) attenuation *= 0.83;
	if(m_expansion & ChipN163) attenuation *= 0.70;
	if(m_expansion & ChipS5B) attenuation *= 0.50;
	// Громкость каждого Blip_Synth у Dn (Volume * множитель / диапазон) после
	// округления множителя до целого — см. BlipVolume.
	const double unit2A03 = BlipVolume(attenuation / 10000.0);
	const double unitFDS = BlipVolume(attenuation * 1.122 / (256.0 * 1152.0));
	const double unitVRC6 = BlipVolume(attenuation * 3.98333 / 500.0);
	const double unitMMC5 = BlipVolume(attenuation * 1.18421 / 130.0);
	const double unitS5B = BlipVolume(attenuation / 1200.0);
	const bool hasVRC7 = (m_expansion & ChipVRC7) != 0;
	if(hasVRC7)
		m_core->SetOPLLRate(rate);
	if(m_dcPending)
	{
		m_dc[0] = (m_level[0] + m_level[1]) * unit2A03;
		m_dcPending = false;
	}
	for(size_t i = 0; i < count; i++)
	{
		m_clockFraction += clocksPerSample;
		const uint32 total = static_cast<uint32>(m_clockFraction);
		m_clockFraction -= total;
		uint32 now = 0;
		while(now < total)
		{
			const uint32 dclocks = std::max<uint32>(1, std::min({m_apu1.ClocksUntilLevelChange(), m_apu2.ClocksUntilLevelChange(), total - now}));
			m_apu2.TickFrameSequence(dclocks);
			m_apu1.Tick(dclocks);
			m_apu2.Tick(dclocks);
			int32 out[2];
			const double position = std::clamp(static_cast<double>(now) / clocksPerSample, 0.0, 0.999999);
			m_apu1.Render(out);
			if(out[0] != m_level[0])
			{
				m_lanes[0].Add(out[0] - m_level[0], position);
				m_level[0] = out[0];
			}
			m_apu2.Render(out);
			if(out[0] != m_level[1])
			{
				m_lanes[1].Add(out[0] - m_level[1], position);
				m_level[1] = out[0];
			}
			now += dclocks;
		}
		double n163Volume = 0.0;
		if(hasN163)
		{
			// CN163::Process: каждые 15 тактов чип обновляет очередной канал;
			// выход — сумма каналов, делённая на их число (Namco163Audio, линейно).
			const int channels = n163.GetNumberOfChannels();
			n163Volume = BlipVolume(((channels == 0) ? 1.3 : (1.5 + channels / 1.5)) * attenuation * 1.1 / 1600.0);
			now = 0;
			while(now < total)
			{
				const uint32 skip = std::min<uint32>(n163.ClockAudioMaxSkip(), total - now);
				if(skip > 0)
				{
					n163.SkipClockAudio(skip);
					now += skip;
				}
				if(now >= total)
					break;
				int32 out = -n163.ClockAudio();
				if(m_n163Mask)
				{
					// Заглушённые каналы не входят в сумму.
					int16_t sum = 0;
					for(int i = 7, min = 7 - channels; i >= min; i--)
					{
						if(!(m_n163Mask & (1 << (7 - i))))
							sum += n163._channelOutput[i];
					}
					sum /= (channels + 1);
					out = -sum;
				}
				if(out != m_level[2])
				{
					m_lanes[2].Add(out - m_level[2], std::clamp(static_cast<double>(now) / clocksPerSample, 0.0, 0.999999));
					m_level[2] = out;
				}
				now++;
			}
		}
		if(m_expansion & 4)
		{
			// CFDS::Process
			auto &fds = m_core->fds;
			now = 0;
			while(now < total)
			{
				const uint32 skip = std::min<uint32>(fds.ClockAudioMaxSkip(), total - now);
				if(skip > 0)
				{
					fds.SkipClockAudio(skip);
					now += skip;
				}
				if(now >= total)
					break;
				const int32 sample = static_cast<int32>(fds.ClockAudio());
				const int32 out = m_fdsMute ? 0 : sample;
				if(out != m_level[3])
				{
					m_lanes[3].Add(out - m_level[3], std::clamp(static_cast<double>(now) / clocksPerSample, 0.0, 0.999999));
					m_level[3] = out;
				}
				now++;
			}
		}
		RunExpansions(total, clocksPerSample, true);
		// Blip_Synth::volume(v, 10000): 10000 единиц выхода nsfplay — полная шкала.
		double mix = (m_lanes[0].Pop() + m_lanes[1].Pop()) * unit2A03;
		if(hasN163)
		{
			m_n163LowPass += n163Alpha * (m_lanes[2].Pop() * n163Volume - m_n163LowPass);
			mix += m_n163LowPass;
		}
		if(m_expansion & 4)
		{
			// CFDS::UpdateMixLevel: v * 1.122 на 256 * 1152, затем фильтр 2 кГц.
			m_fdsLowPass += fdsAlpha * (m_lanes[3].Pop() * unitFDS - m_fdsLowPass);
			mix += m_fdsLowPass;
		}
		// CMixer::UpdateSettings, смешивание по-старому: Blip_Synth::volume у VRC6
		// (v * 3,98333, 500), MMC5 (v * 1,18421, 130) и 5B (v, 1200).
		if(m_expansion & ChipVRC6)
			mix += m_lanes[4].Pop() * unitVRC6;
		if(m_expansion & ChipMMC5)
			mix += m_lanes[5].Pop() * unitMMC5;
		if(m_expansion & ChipS5B)
			mix += m_lanes[6].Pop() * unitS5B;
		// VRC7 идёт в Blip_Buffer готовыми 16-битными отсчётами (mix_samples),
		// без запаса под другие чипы. Отсчёт там сдвигается на 14 бит, а единица
		// громкости синтезатора — на 30: в наших единицах это отсчёт / 65536.
		if(hasVRC7)
			mix += m_core->VRC7Sample() / 65536.0;
		// Фильтр басов общего Blip_Buffer: через него идут и N163, и FDS (у FDS
		// выход беззнаковый, без фильтра он сидит на большой постоянной).
		m_dc[0] += dcCoef * (mix - m_dc[0]);
		mix -= m_dc[0];
		const int32 out = static_cast<int32>(mix * gain);
		target[2 * i] += out;
		target[2 * i + 1] += out;
		if(scopes != nullptr && scopeMap != nullptr)
			RenderScopes(*scopes, *scopeMap, i, gain, dcCoef, unit2A03, n163Volume, unitFDS, unitVRC6, unitMMC5, unitS5B);
	}
}


// Осциллографы по каналам: на смесь не влияют. Чипы смешивают каналы внутри
// себя, поэтому вклад канала берётся из его текущего уровня в тех же единицах,
// что и смесь: у 2A03 — по нелинейным таблицам nsfplay, как если бы канал
// звучал один; у N163 — доля канала в смене каналов; постоянная убирается
// тем же фильтром 30 Гц.
void APU::RenderScopes(ChannelScopes &scopes, const ScopeMap &scopeMap, size_t index, double gain, double dcCoef,
	double unit2A03, double unitN163, double unitFDS, double unitVRC6, double unitMMC5, double unitS5B)
{
	const double scale = gain / 134217728.0;
	const auto put = [&](int id, double value)
	{
		const CHANNELINDEX channel = scopeMap[id];
		if(channel == CHANNELINDEX_INVALID)
			return;
		double &dc = m_scopeDC[id];
		dc += dcCoef * (value - dc);
		const float sample = static_cast<float>((value - dc) * scale);
		scopes.Add(channel, index, sample, sample);
	};
	const auto square = [](double v) { return v > 0.0 ? 8192.0 * 95.88 / (8128.0 / v + 100.0) : 0.0; };
	const auto tnd = [](double v, double k) { return v > 0.0 ? 8192.0 * 159.79 / (100.0 + 1.0 / (v / k)) : 0.0; };
	const auto &core = *m_core;
	put(CH_SQUARE1, square(core.apu1.out[0]) * unit2A03);
	put(CH_SQUARE2, square(core.apu1.out[1]) * unit2A03);
	put(CH_TRIANGLE, tnd(core.apu2.out[0], 8227.0) * unit2A03);
	put(CH_NOISE, tnd(core.apu2.out[1], 12241.0) * unit2A03);
	put(CH_DPCM, tnd(core.apu2.out[2], 22638.0) * unit2A03);
	if(m_expansion & ChipN163)
	{
		const int channels = core.n163.GetNumberOfChannels();
		for(int k = 0; k <= channels; k++)
			put(CH_N163_1 + k, -core.n163._channelOutput[7 - k] * unitN163 / (channels + 1));
	}
	if(m_expansion & ChipFDS)
		put(CH_FDS, m_level[3] * unitFDS);
	if(m_expansion & ChipVRC6)
	{
		for(int k = 0; k < 3; k++)
			put(CH_VRC6_PULSE1 + k, core.expLevel[k] * unitVRC6);
	}
	if(m_expansion & ChipMMC5)
	{
		for(int k = 0; k < 2; k++)
			put(CH_MMC5_SQUARE1 + k, core.expLevel[3 + k] * unitMMC5);
	}
	if(m_expansion & ChipS5B)
	{
		for(int k = 0; k < 3; k++)
			put(CH_S5B_1 + k, core.expLevel[5 + k] * unitS5B);
	}
	if((m_expansion & ChipVRC7) && core.opll != nullptr)
	{
		for(int k = 0; k < 6; k++)
			put(CH_VRC7_1 + k, core.opll->ch_out[k] * 4.6 / 65536.0);
	}
}


//////////////////////////////////////////////////////////////////////////////
// Chip

Chip::Chip()
{
	m_channels[CH_SQUARE1] = std::make_unique<Square2A03>(CH_SQUARE1);
	m_channels[CH_SQUARE2] = std::make_unique<Square2A03>(CH_SQUARE2);
	m_channels[CH_TRIANGLE] = std::make_unique<Triangle2A03>();
	m_channels[CH_NOISE] = std::make_unique<Noise2A03>();
	m_channels[CH_DPCM] = std::make_unique<DPCM2A03>();
	for(int i = 0; i < 8; i++)
		m_channels[CH_N163_1 + i] = std::make_unique<N163Channel>(static_cast<ChannelID>(CH_N163_1 + i));
	m_channels[CH_FDS] = std::make_unique<FDSChannel>();
	m_channels[CH_VRC6_PULSE1] = std::make_unique<VRC6Pulse>(CH_VRC6_PULSE1);
	m_channels[CH_VRC6_PULSE2] = std::make_unique<VRC6Pulse>(CH_VRC6_PULSE2);
	m_channels[CH_VRC6_SAWTOOTH] = std::make_unique<VRC6Sawtooth>();
	m_channels[CH_MMC5_SQUARE1] = std::make_unique<MMC5Square>(CH_MMC5_SQUARE1);
	m_channels[CH_MMC5_SQUARE2] = std::make_unique<MMC5Square>(CH_MMC5_SQUARE2);
	for(int i = 0; i < 3; i++)
		m_channels[CH_S5B_1 + i] = std::make_unique<S5BChannel>(static_cast<ChannelID>(CH_S5B_1 + i));
	for(int i = 0; i < 6; i++)
		m_channels[CH_VRC7_1 + i] = std::make_unique<VRC7Channel>(static_cast<ChannelID>(CH_VRC7_1 + i));
	for(auto &channel : m_channels)
	{
		channel->SetS5BShared(&m_s5b);
		channel->SetVRC7Shared(&m_vrc7);
	}
	Reset(true, 0, 0);
}


void Chip::Reset(bool newVibrato, uint8 expansion, int n163Channels)
{
	m_expansion = expansion;
	m_n163Channels = (expansion & 16) ? std::clamp(n163Channels, 1, 8) : 0;
	m_tables.Setup(newVibrato, m_n163Channels);
	m_vrc7 = {};
	m_apu.SetExpansion(expansion);
	m_apu.Reset();
	for(auto &channel : m_channels)
	{
		channel->Init(&m_apu, &m_tables);
		channel->SetChannelCount(std::max(m_n163Channels, 1));
		channel->ResetChannel();
	}
}


bool Chip::Active(ChannelID id) const
{
	if(id < CH_N163_1)
		return true;
	if(id < CH_FDS)
		return id - CH_N163_1 < m_n163Channels;
	if(id == CH_FDS)
		return (m_expansion & ChipFDS) != 0;
	if(id >= CH_VRC6_PULSE1 && id <= CH_VRC6_SAWTOOTH)
		return (m_expansion & ChipVRC6) != 0;
	if(id >= CH_MMC5_SQUARE1 && id <= CH_MMC5_SQUARE2)
		return (m_expansion & ChipMMC5) != 0;
	if(id >= CH_S5B_1 && id <= CH_S5B_3)
		return (m_expansion & ChipS5B) != 0;
	if(id >= CH_VRC7_1 && id <= CH_VRC7_6)
		return (m_expansion & ChipVRC7) != 0;
	return false;
}


void Chip::Tick()
{
	// Порядок каналов FT (CHANID_*): от него зависит порядок записей в регистры.
	static constexpr ChannelID Order[] =
	{
		CH_SQUARE1, CH_SQUARE2, CH_TRIANGLE, CH_NOISE, CH_DPCM,
		CH_VRC6_PULSE1, CH_VRC6_PULSE2, CH_VRC6_SAWTOOTH, CH_MMC5_SQUARE1, CH_MMC5_SQUARE2,
		CH_N163_1, CH_N163_2, CH_N163_3, CH_N163_4, CH_N163_5, CH_N163_6, CH_N163_7, CH_N163_8,
		CH_FDS, CH_VRC7_1, CH_VRC7_2, CH_VRC7_3, CH_VRC7_4, CH_VRC7_5, CH_VRC7_6,
		CH_S5B_1, CH_S5B_2, CH_S5B_3,
	};
	static_assert(std::size(Order) == CH_COUNT);
	for(const ChannelID id : Order)
	{
		if(Active(id))
			m_channels[id]->ProcessChannel();
	}
	for(const ChannelID id : Order)
	{
		if(!Active(id))
			continue;
		m_channels[id]->RefreshChannel();
		m_channels[id]->FinishTick();
	}
}

// ---------------------------------------------------------------------------
// Сохранение в .mptm. Все числа little-endian; версия блока в первом байте.

namespace
{
// 2: патчи VRC7 у песни и инструментов (в конце блока).
constexpr uint8 SongDataVersion = 2;

struct Writer
{
	std::string out;
	void U8(int v) { out.push_back(static_cast<char>(static_cast<uint8>(v))); }
	void U16(int v) { U8(v); U8(v >> 8); }
	void I32(int32 v) { const auto u = static_cast<uint32>(v); U16(static_cast<int>(u & 0xFFFF)); U16(static_cast<int>(u >> 16)); }
	void Bytes(const void *p, size_t n) { out.append(static_cast<const char *>(p), n); }
};

struct Reader
{
	const std::string &in;
	size_t pos = 0;
	bool ok = true;
	bool Need(size_t n) { if(!ok || in.size() - pos < n) ok = false; return ok; }
	uint8 U8() { return Need(1) ? static_cast<uint8>(in[pos++]) : uint8(0); }
	uint16 U16() { const uint16 lo = U8(); return static_cast<uint16>(lo | (U8() << 8)); }
	int32 I32() { const uint32 lo = U16(); return static_cast<int32>(lo | (static_cast<uint32>(U16()) << 16)); }
	void Bytes(void *p, size_t n) { if(n && Need(n)) { std::memcpy(p, in.data() + pos, n); pos += n; } }
};
}  // namespace

std::string SerializeSong(const Song &song)
{
	Writer w;
	w.U8(SongDataVersion);
	w.I32(static_cast<int32>(song.frameRate));
	w.I32(song.splitPoint);
	w.U8(song.newVibrato);
	w.U8(song.expansion);
	w.I32(song.speed);
	w.I32(song.tempo);
	w.U8(song.useGroove);
	w.I32(song.n163Channels);
	for(const auto &g : song.grooves)
	{
		const size_t n = std::min<size_t>(g.size(), 255);
		w.U8(static_cast<int>(n));
		w.Bytes(g.data(), n);
	}
	w.U16(static_cast<int>(song.channelMap.size()));
	w.Bytes(song.channelMap.data(), song.channelMap.size());
	w.U16(static_cast<int>(song.samples.size()));
	for(const auto &smp : song.samples)
	{
		w.U8(smp != nullptr);
		if(!smp)
			continue;
		const size_t n = std::min<size_t>(smp->name.size(), 255);
		w.U16(static_cast<int>(n));
		w.Bytes(smp->name.data(), n);
		w.I32(static_cast<int32>(smp->data.size()));
		w.Bytes(smp->data.data(), smp->data.size());
	}
	for(const auto &inst : song.instruments)
	{
		w.U8(inst != nullptr);
		if(!inst)
			continue;
		w.U8(inst->type);
		for(const auto &seq : inst->seq)
		{
			w.U8(seq != nullptr);
			if(!seq)
				continue;
			w.U16(static_cast<int>(seq->items.size()));
			w.Bytes(seq->items.data(), seq->items.size());
			w.I32(seq->loop);
			w.I32(seq->release);
			w.I32(seq->setting);
		}
		for(const auto &octave : inst->keys)
		{
			for(const auto &key : octave)
			{
				w.U8(key.sample);
				w.U8(key.pitch);
				w.U8(key.delta);
			}
		}
		w.I32(inst->waveSize);
		w.I32(inst->wavePos);
		w.U16(static_cast<int>(inst->waves.size()));
		for(const auto &wave : inst->waves)
			w.Bytes(wave.data(), wave.size());
		w.Bytes(inst->fdsWave.data(), inst->fdsWave.size());
		w.Bytes(inst->fdsMod.data(), inst->fdsMod.size());
		w.I32(inst->modSpeed);
		w.I32(inst->modDepth);
		w.I32(inst->modDelay);
	}
	w.U8(song.externalOPLL);
	w.Bytes(song.opllPatches.data(), song.opllPatches.size());
	for(const auto &inst : song.instruments)
	{
		if(!inst)
			continue;
		w.U8(inst->vrc7Patch);
		w.Bytes(inst->vrc7Regs.data(), inst->vrc7Regs.size());
	}
	return std::move(w.out);
}

std::shared_ptr<Song> DeserializeSong(const std::string &data)
{
	Reader r{data};
	const uint8 version = r.U8();
	if(version < 1 || version > SongDataVersion)
		return nullptr;
	auto song = std::make_shared<Song>();
	song->frameRate = static_cast<uint32>(r.I32());
	song->splitPoint = r.I32();
	song->newVibrato = r.U8() != 0;
	song->expansion = r.U8();
	song->speed = r.I32();
	song->tempo = r.I32();
	song->useGroove = r.U8() != 0;
	song->n163Channels = std::clamp(r.I32(), int32(0), int32(8));
	for(auto &g : song->grooves)
	{
		g.resize(r.U8());
		r.Bytes(g.data(), g.size());
	}
	song->channelMap.resize(r.U16());
	r.Bytes(song->channelMap.data(), song->channelMap.size());
	song->samples.resize(r.U16());
	for(auto &smp : song->samples)
	{
		if(!r.U8())
			continue;
		auto s = std::make_shared<DSample>();
		s->name.resize(r.U16());
		r.Bytes(s->name.data(), s->name.size());
		const int32 size = r.I32();
		if(size < 0 || !r.Need(static_cast<size_t>(size)))
			return nullptr;
		s->data.resize(static_cast<size_t>(size));
		r.Bytes(s->data.data(), s->data.size());
		smp = std::move(s);
	}
	for(auto &inst : song->instruments)
	{
		if(!r.U8())
			continue;
		auto ins = std::make_shared<Instrument>();
		ins->type = static_cast<InstType>(r.U8());
		for(auto &seq : ins->seq)
		{
			if(!r.U8())
				continue;
			auto sq = std::make_shared<Sequence>();
			sq->items.resize(r.U16());
			r.Bytes(sq->items.data(), sq->items.size());
			sq->loop = r.I32();
			sq->release = r.I32();
			sq->setting = r.I32();
			seq = std::move(sq);
		}
		for(auto &octave : ins->keys)
		{
			for(auto &key : octave)
			{
				key.sample = r.U8();
				key.pitch = r.U8();
				key.delta = static_cast<int8>(r.U8());
			}
		}
		ins->samples = song->samples;
		ins->waveSize = r.I32();
		ins->wavePos = r.I32();
		const uint16 waves = r.U16();
		if(waves > N163MaxWaveCount)
			return nullptr;
		ins->waves.resize(waves);
		for(auto &wave : ins->waves)
			r.Bytes(wave.data(), wave.size());
		r.Bytes(ins->fdsWave.data(), ins->fdsWave.size());
		r.Bytes(ins->fdsMod.data(), ins->fdsMod.size());
		ins->modSpeed = r.I32();
		ins->modDepth = r.I32();
		ins->modDelay = r.I32();
		inst = std::move(ins);
	}
	if(version >= 2)
	{
		song->externalOPLL = r.U8() != 0;
		r.Bytes(song->opllPatches.data(), song->opllPatches.size());
		for(auto &inst : song->instruments)
		{
			if(!inst)
				continue;
			auto ins = std::const_pointer_cast<Instrument>(inst);
			ins->vrc7Patch = r.U8() & 0x0F;
			r.Bytes(ins->vrc7Regs.data(), ins->vrc7Regs.size());
		}
	}
	if(!r.ok)
		return nullptr;
	return song;
}


namespace
{
void WriteSequence(Writer &w, const Sequence *seq)
{
	const int count = seq ? static_cast<int>(seq->items.size()) : 0;
	w.I32(count);
	w.I32(seq ? seq->loop : -1);
	w.I32(seq ? seq->release : -1);
	w.I32(seq ? seq->setting : 0);
	for(int i = 0; i < count; i++)
		w.U8(seq->items[i]);
}

// Пункт последовательности после счётчика: петля, отпускание, режим, шаги.
std::shared_ptr<Sequence> ReadSequence(Reader &r, int count, bool hasRelease, bool hasSetting)
{
	auto seq = std::make_shared<Sequence>();
	const int kept = std::min(count, 252);
	seq->loop = r.I32();
	seq->release = hasRelease ? r.I32() : -1;
	seq->setting = hasSetting ? r.I32() : 0;
	for(int i = 0; i < count; i++)
	{
		const auto v = static_cast<int8>(r.U8());
		if(i < kept)
			seq->items.push_back(v);
	}
	if(seq->loop < -1 || seq->loop >= kept)
		seq->loop = -1;
	if(seq->release < -1 || seq->release >= kept)
		seq->release = -1;
	return seq;
}
}  // namespace


std::string ReadFTI(const std::string &data, FTIFile &result)
{
	if(data.size() < 7 || data.compare(0, 3, "FTI") != 0)
		return "Not a FamiTracker instrument file.";
	if(data[3] < '0' || data[3] > '9' || data[4] != '.' || data[5] < '0' || data[5] > '9')
		return "Unknown FamiTracker instrument version.";
	const int version = (data[3] - '0') * 10 + (data[5] - '0');
	if(version < 20)
		return "FamiTracker instrument files older than 2.0 are not supported.";
	if(version > 25)
		return "This FamiTracker instrument file is newer than supported.";
	Reader r{data};
	r.pos = 6;
	auto inst = std::make_shared<Instrument>();
	const uint8 type = r.U8();
	inst->type = static_cast<InstType>(type == INST_NONE ? INST_2A03 : type);
	const int nameLength = r.I32();
	if(nameLength < 0 || nameLength > 255)
		return "Broken instrument name.";
	result.name.resize(nameLength);
	r.Bytes(result.name.data(), nameLength);

	const auto readSequences = [&]() -> bool
	{
		const int count = r.U8();
		if(count > SEQ_COUNT)
			return false;
		for(int i = 0; i < count; i++)
		{
			if(r.U8() != 1)
				continue;
			const int items = r.I32();
			if(items < 0 || items > 255)
				return false;
			inst->seq[i] = ReadSequence(r, items, version > 20, version >= 22);
		}
		return r.ok;
	};

	switch(inst->type)
	{
	case INST_2A03:
	{
		if(!readSequences())
			return "Broken instrument macros.";
		const uint32 keys = static_cast<uint32>(r.I32());
		if(keys > static_cast<uint32>(NoteCount))
			return "Broken DPCM key map.";
		for(uint32 i = 0; i < keys; i++)
		{
			const uint8 index = r.U8();
			const uint8 sample = r.U8();
			const uint8 pitch = r.U8();
			const int8 delta = (version >= 24) ? static_cast<int8>(r.U8()) : int8(-1);
			if(index >= NoteCount)
				continue;
			DPCMKey &key = inst->keys[index / 12][index % 12];
			key.sample = (sample <= MaxDPCMSamples) ? sample : 0;
			key.pitch = pitch & 0x8F;
			key.delta = (delta >= -1) ? delta : int8(-1);
		}
		const uint32 count = static_cast<uint32>(r.I32());
		if(count > MaxDPCMSamples)
			return "Broken DPCM sample list.";
		for(uint32 i = 0; i < count; i++)
		{
			const int index = r.I32();
			const int length = r.I32();
			if(index < 0 || index >= static_cast<int>(MaxDPCMSamples) || length < 0 || length > 255)
				return "Broken DPCM sample.";
			auto sample = std::make_shared<DSample>();
			sample->name.resize(length);
			r.Bytes(sample->name.data(), length);
			const int size = r.I32();
			if(size < 0 || size > 0x40000)
				return "Broken DPCM sample.";
			sample->data.resize(size);
			r.Bytes(sample->data.data(), size);
			result.samples.push_back({index, std::move(sample)});
		}
		break;
	}
	case INST_VRC6:
	case INST_S5B:
		if(!readSequences())
			return "Broken instrument macros.";
		break;
	case INST_N163:
	{
		if(!readSequences())
			return "Broken instrument macros.";
		const int size = r.I32(), pos = r.I32(), count = r.I32();
		if(size < 4 || size > N163MaxWaveSize || pos < 0 || pos > 255 || count < 1 || count > N163MaxWaveCount)
			return "Broken N163 waves.";
		inst->waveSize = size;
		inst->wavePos = pos;
		inst->waves.resize(count);
		for(auto &wave : inst->waves)
		{
			for(int i = 0; i < size; i++)
				wave[i] = static_cast<int8>(r.U8() & 0x0F);
		}
		break;
	}
	case INST_FDS:
	{
		for(auto &v : inst->fdsWave)
			v = static_cast<int8>(std::min<int>(r.U8(), 63));
		for(auto &v : inst->fdsMod)
			v = static_cast<int8>(std::min<int>(r.U8(), 7));
		inst->modSpeed = std::clamp(r.I32(), 0, 4095);
		inst->modDepth = std::clamp(r.I32(), 0, 63);
		inst->modDelay = std::clamp(r.I32(), 0, 255);
		for(int i = 0; i < 3; i++)
		{
			const int items = r.I32();
			if(items < 0 || items > 255)
				return "Broken FDS macros.";
			auto seq = ReadSequence(r, items, true, true);
			if(i == SEQ_VOLUME && version <= 22)
			{
				for(auto &v : seq->items)
					v = static_cast<int8>(std::min(v * 2, 32));
			}
			if(!seq->items.empty())
				inst->seq[i] = std::move(seq);
		}
		break;
	}
	case INST_VRC7:
		// CInstrumentVRC7::LoadFile
		inst->vrc7Patch = std::clamp(r.I32(), int32(0), int32(15));
		r.Bytes(inst->vrc7Regs.data(), inst->vrc7Regs.size());
		break;
	default:
		return "Unknown instrument type.";
	}
	if(!r.ok)
		return "The instrument file is cut short.";
	result.inst = std::move(inst);
	return {};
}


std::string WriteFTI(const Instrument &inst, const std::string &name, const std::vector<std::shared_ptr<const DSample>> &samples)
{
	if(inst.type == INST_NONE)
		return {};
	Writer w;
	w.Bytes("FTI2.4", 6);
	w.U8(inst.type);
	const size_t nameLength = std::min<size_t>(name.size(), 255);
	w.I32(static_cast<int32>(nameLength));
	w.Bytes(name.data(), nameLength);

	const auto writeSequences = [&]()
	{
		w.U8(SEQ_COUNT);
		for(const auto &seq : inst.seq)
		{
			w.U8(seq ? 1 : 0);
			if(!seq)
				continue;
			w.I32(static_cast<int32>(seq->items.size()));
			w.I32(seq->loop);
			w.I32(seq->release);
			w.I32(seq->setting);
			for(int8 v : seq->items)
				w.U8(v);
		}
	};

	switch(inst.type)
	{
	case INST_2A03:
	{
		writeSequences();
		std::vector<bool> used(MaxDPCMSamples, false);
		int keys = 0;
		for(const auto &octave : inst.keys)
			for(const auto &key : octave)
				if(key.sample)
					keys++;
		w.I32(keys);
		for(int i = 0; i < NoteCount; i++)
		{
			const DPCMKey &key = inst.keys[i / 12][i % 12];
			if(!key.sample)
				continue;
			w.U8(i);
			w.U8(key.sample);
			w.U8(key.pitch);
			w.U8(key.delta);
			if(key.sample <= MaxDPCMSamples)
				used[key.sample - 1] = true;
		}
		int count = 0;
		for(size_t i = 0; i < MaxDPCMSamples; i++)
			if(used[i] && i < samples.size() && samples[i])
				count++;
		w.I32(count);
		for(size_t i = 0; i < MaxDPCMSamples; i++)
		{
			if(!used[i] || i >= samples.size() || !samples[i])
				continue;
			const DSample &sample = *samples[i];
			w.I32(static_cast<int32>(i));
			const size_t length = std::min<size_t>(sample.name.size(), 255);
			w.I32(static_cast<int32>(length));
			w.Bytes(sample.name.data(), length);
			w.I32(static_cast<int32>(sample.data.size()));
			w.Bytes(sample.data.data(), sample.data.size());
		}
		break;
	}
	case INST_N163:
		writeSequences();
		w.I32(inst.waveSize);
		w.I32(inst.wavePos);
		w.I32(static_cast<int32>(std::max<size_t>(inst.waves.size(), 1)));
		if(inst.waves.empty())
		{
			for(int i = 0; i < inst.waveSize; i++)
				w.U8(0);
		}
		for(const auto &wave : inst.waves)
			for(int i = 0; i < inst.waveSize; i++)
				w.U8(wave[i]);
		break;
	case INST_FDS:
		for(int8 v : inst.fdsWave)
			w.U8(v);
		for(int8 v : inst.fdsMod)
			w.U8(v);
		w.I32(inst.modSpeed);
		w.I32(inst.modDepth);
		w.I32(inst.modDelay);
		for(int i = 0; i < 3; i++)
			WriteSequence(w, inst.seq[i].get());
		break;
	case INST_VRC7:
		w.I32(inst.vrc7Patch);
		w.Bytes(inst.vrc7Regs.data(), inst.vrc7Regs.size());
		break;
	default:
		writeSequences();
		break;
	}
	return std::move(w.out);
}

}  // namespace FamiTracker

OPENMPT_NAMESPACE_END
