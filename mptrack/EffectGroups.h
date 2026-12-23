/*
 * EffectGroups.h
 * --------------
 * Purpose: Sections of the effect list
 * Notes  : Без типов Windows: по разделам красит эффекты и окно под Linux (папка qt).
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "../soundlib/modcommand.h"

OPENMPT_NAMESPACE_BEGIN

namespace EffectGroups
{

// Разделы списка эффектов: в окнах эффекты идут по ним, а не одной кучей.
enum class EffectGroup : uint8
{
	Pitch, Volume, Notes, Song, Control, Macros,
	PSG, SSG, FM, FMExt, OPL, FamiTracker,
	Other,
	NumGroups
};


// Раздел по одной команде, без учёта параметра (для Exy/Sxy/X+xy — общий).
inline EffectGroup GroupOfCommand(EffectCommand command)
{
	switch(command)
	{
	case CMD_ARPEGGIO:
	case CMD_PORTAMENTOUP:
	case CMD_PORTAMENTODOWN:
	case CMD_TONEPORTAMENTO:
	case CMD_VIBRATO:
	case CMD_FINEVIBRATO:
	case CMD_TONEPORTAVOL:
	case CMD_VIBRATOVOL:
	case CMD_NOTESLIDEUP:
	case CMD_NOTESLIDEDOWN:
	case CMD_NOTESLIDEUPRETRIG:
	case CMD_NOTESLIDEDOWNRETRIG:
	case CMD_FINETUNE:
	case CMD_FINETUNE_SMOOTH:
	case CMD_ARP_SPEED:
	case CMD_HMN_MEGA_ARP:
	case CMD_AUTO_PORTAUP:
	case CMD_AUTO_PORTADOWN:
	case CMD_AUTO_PORTAUP_FINE:
	case CMD_AUTO_PORTADOWN_FINE:
	case CMD_AUTO_PORTAMENTO_FC:
	case CMD_TONEPORTA_DURATION:
		return EffectGroup::Pitch;
	case CMD_VOLUME:
	case CMD_VOLUME8:
	case CMD_VOLUMESLIDE:
	case CMD_TREMOLO:
	case CMD_TREMOR:
	case CMD_CHANNELVOLUME:
	case CMD_CHANNELVOLSLIDE:
	case CMD_GLOBALVOLUME:
	case CMD_GLOBALVOLSLIDE:
	case CMD_PANNING8:
	case CMD_PANNINGSLIDE:
	case CMD_PANBRELLO:
	case CMD_AUTO_VOLUMESLIDE:
	case CMD_VOLUMEDOWN_DURATION:
	case CMD_VOLUMEDOWN_ETX:
		return EffectGroup::Volume;
	case CMD_OFFSET:
	case CMD_OFFSETPERCENTAGE:
	case CMD_REVERSEOFFSET:
	case CMD_DIGIREVERSESAMPLE:
	case CMD_RETRIG:
	case CMD_KEYOFF:
	case CMD_DELAYCUT:
	case CMD_SETENVPOSITION:
		return EffectGroup::Notes;
	case CMD_SPEED:
	case CMD_TEMPO:
	case CMD_POSITIONJUMP:
	case CMD_PATTERNBREAK:
		return EffectGroup::Song;
	case CMD_MIDI:
	case CMD_SMOOTHMIDI:
		return EffectGroup::Macros;
	case CMD_DBMECHO:
	case CMD_MED_SYNTH_JUMP:
		return EffectGroup::Control;
	case CMD_PSG_NOISE:
		return EffectGroup::PSG;
	case CMD_SSG_MIX:
	case CMD_SSG_NOISE:
	case CMD_SSG_ENV_SHAPE:
	case CMD_SSG_ENV_HI:
	case CMD_SSG_ENV_LO:
		return EffectGroup::SSG;
	case CMD_FM_LEVEL1:
	case CMD_FM_LEVEL2:
	case CMD_FM_LEVEL3:
	case CMD_FM_LEVEL4:
	case CMD_FM_LFO_DEPTH:
	case CMD_FM_LFO_SPEED:
	case CMD_FM_KEYOFF:
	case CMD_FM_OPM_LFO:
	case CMD_FM_NOISE:
		return EffectGroup::FM;
	case CMD_FM_EXT_DECAY:
	case CMD_FM_EXT_DECAY2:
	case CMD_FM_EXT_VOLUME:
	case CMD_FM_EXT_MACRO_RELEASE:
		return EffectGroup::FMExt;
	case CMD_OPL:
		return EffectGroup::OPL;
	case CMD_FT_SPEED:
	case CMD_FT_GROOVE:
	case CMD_FT_HALT:
	case CMD_FT_VOLUME:
	case CMD_FT_SWEEPUP:
	case CMD_FT_SWEEPDOWN:
	case CMD_FT_MODSPEEDLO:
	case CMD_FT_DELAY:
	case CMD_FT_DAC:
	case CMD_FT_DUTY:
	case CMD_FT_NOTECUT:
	case CMD_FT_SLIDEUP:
	case CMD_FT_SLIDEDOWN:
	case CMD_FT_RELEASE:
	case CMD_FT_DELAYVOL:
	case CMD_FT_TRANSPOSE:
	case CMD_FT_DPCMPITCH:
	case CMD_FT_TARGETVOL:
	case CMD_FT_HARMONIC:
	case CMD_FT_PHASERESET:
	case CMD_FT_PITCH:
		return EffectGroup::FamiTracker;
	default:
		return EffectGroup::Other;
	}
}

}  // namespace EffectGroups

OPENMPT_NAMESPACE_END
