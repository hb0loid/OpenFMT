/*
 * Snd_defs.h
 * ----------
 * Purpose: Basic definitions of data types, enums, etc. for the playback engine core.
 * Notes  : (currently none)
 * Authors: Olivier Lapicque
 *          OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "openmpt/base/FlagSet.hpp"


OPENMPT_NAMESPACE_BEGIN


using ROWINDEX = uint32;
inline constexpr ROWINDEX ROWINDEX_INVALID = uint32_max;
using CHANNELINDEX = uint16;
inline constexpr CHANNELINDEX CHANNELINDEX_INVALID = uint16_max;
using ORDERINDEX = uint16;
inline constexpr ORDERINDEX ORDERINDEX_INVALID = uint16_max;
inline constexpr ORDERINDEX ORDERINDEX_MAX = uint16_max - 1;
using PATTERNINDEX = uint16;
inline constexpr PATTERNINDEX PATTERNINDEX_INVALID = uint16_max;   // "---" in order list
inline constexpr PATTERNINDEX PATTERNINDEX_SKIP = uint16_max - 1;  // "+++" in order list
using PLUGINDEX = uint8;
inline constexpr PLUGINDEX PLUGINDEX_INVALID = uint8_max;
using SAMPLEINDEX = uint16;
inline constexpr SAMPLEINDEX SAMPLEINDEX_INVALID = uint16_max;
using INSTRUMENTINDEX = uint16;
inline constexpr INSTRUMENTINDEX INSTRUMENTINDEX_INVALID = uint16_max;
using SEQUENCEINDEX = uint8;
inline constexpr SEQUENCEINDEX SEQUENCEINDEX_INVALID = uint8_max;

using SmpLength = uint32;


inline constexpr SmpLength MAX_SAMPLE_LENGTH = 0x10000000; // Sample length in frames. Sample size in bytes can be more than this (= 256 MB).

inline constexpr ROWINDEX MAX_ROWS_PER_MEASURE     = 65536;
inline constexpr ROWINDEX MAX_ROWS_PER_BEAT        = 65536;
inline constexpr ROWINDEX DEFAULT_ROWS_PER_BEAT    = 4;
inline constexpr ROWINDEX DEFAULT_ROWS_PER_MEASURE = 16;

inline constexpr ROWINDEX MAX_PATTERN_ROWS       = 4096;
inline constexpr ORDERINDEX MAX_ORDERS           = ORDERINDEX_MAX + 1;
inline constexpr PATTERNINDEX MAX_PATTERNS       = 4000;
inline constexpr SAMPLEINDEX MAX_SAMPLES         = 4000;
inline constexpr INSTRUMENTINDEX MAX_INSTRUMENTS = 256;
inline constexpr PLUGINDEX MAX_MIXPLUGINS        = 250;
inline constexpr size_t MaxSendBuses = MAX_MIXPLUGINS;

inline constexpr SEQUENCEINDEX MAX_SEQUENCES     = 50;

inline constexpr CHANNELINDEX MAX_BASECHANNELS   = 192; // Maximum pattern channels.
inline constexpr CHANNELINDEX MAX_CHANNELS       = 256; // Maximum number of mixing channels.

enum { FREQ_FRACBITS = 4 }; // Number of fractional bits in return value of CSoundFile::GetFreqFromPeriod()

using samplecount_t = uint32;  // Number of rendered samples

using PlugParamIndex = uint32;
using PlugParamValue = float;

// String lengths (including trailing null char)
enum
{
	MAX_SAMPLENAME         = 32,
	MAX_SAMPLEFILENAME     = 22,
	MAX_INSTRUMENTNAME     = 32,
	MAX_INSTRUMENTFILENAME = 32,
	MAX_PATTERNNAME        = 32,
	MAX_CHANNELNAME        = 20,
};

enum MODTYPE
{
	MOD_TYPE_NONE = 0x00,
	MOD_TYPE_MOD  = 0x01,
	MOD_TYPE_S3M  = 0x02,
	MOD_TYPE_XM   = 0x04,
	MOD_TYPE_MED  = 0x08,
	MOD_TYPE_MTM  = 0x10,
	MOD_TYPE_IT   = 0x20,
	MOD_TYPE_669  = 0x40,
	MOD_TYPE_ULT  = 0x80,
	MOD_TYPE_STM  = 0x100,
	MOD_TYPE_FAR  = 0x200,
	MOD_TYPE_DTM  = 0x400,
	MOD_TYPE_AMF  = 0x800,
	MOD_TYPE_AMS  = 0x1000,
	MOD_TYPE_DSM  = 0x2000,
	MOD_TYPE_MDL  = 0x4000,
	MOD_TYPE_OKT  = 0x8000,
	MOD_TYPE_MID  = 0x10000,
	MOD_TYPE_DMF  = 0x20000,
	MOD_TYPE_PTM  = 0x40000,
	MOD_TYPE_DBM  = 0x80000,
	MOD_TYPE_MT2  = 0x100000,
	MOD_TYPE_AMF0 = 0x200000,
	MOD_TYPE_PSM  = 0x400000,
	MOD_TYPE_J2B  = 0x800000,
	MOD_TYPE_MPT  = 0x1000000,
	MOD_TYPE_IMF  = 0x2000000,
	MOD_TYPE_DIGI = 0x4000000,
	MOD_TYPE_STP  = 0x8000000,
	MOD_TYPE_PLM  = 0x10000000,
	MOD_TYPE_SFX  = 0x20000000,

	MOD_TYPE_MOD_PC = MOD_TYPE_MOD | MOD_TYPE_XM,
	MOD_TYPE_FMT = MOD_TYPE_MPT | MOD_TYPE_XM,  // OpenFMT song: MPTM inside (GetType() stays MOD_TYPE_MPT), only for choosing the format
};
DECLARE_FLAGSET(MODTYPE)


enum class ModContainerType
{
	None,
	UMX,
	XPK,
	PP20,
	MMCMP,
	WAV,      // WAV as module
	UAX,      // Unreal sample set as module
	Generic,  // Generic CUnarchiver container
};


enum class AutoSlideCommand
{
	TonePortamento,
	TonePortamentoWithDuration,
	PortamentoUp,
	PortamentoDown,
	FinePortamentoUp,
	FinePortamentoDown,
	PortamentoFC,
	FineVolumeSlideUp,
	FineVolumeSlideDown,
	VolumeDownETX,
	VolumeSlideSTK,
	VolumeDownWithDuration,
	GlobalVolumeSlide,
	Vibrato,
	Tremolo,
	NumCommands
};


// Module channel / sample flags
enum ChannelFlags : uint32
{
	// Sample Flags
	CHN_16BIT           = 0x01,        // 16-bit sample
	CHN_LOOP            = 0x02,        // Looped sample
	CHN_PINGPONGLOOP    = 0x04,        // Bidi-looped sample
	CHN_SUSTAINLOOP     = 0x08,        // Sample with sustain loop
	CHN_PINGPONGSUSTAIN = 0x10,        // Sample with bidi sustain loop
	CHN_PANNING         = 0x20,        // Sample with forced panning
	CHN_STEREO          = 0x40,        // Stereo sample
	CHN_REVERSE         = 0x80,        // Start sample playback from sample / loop end (Velvet Studio feature)
	CHN_SURROUND        = 0x100,       // Use surround channel
	CHN_ADLIB           = 0x200,       // Adlib / OPL instrument is active on this channel

	// Channel Flags
	CHN_PINGPONGFLAG    = 0x80,        // When flag is on, sample is processed backwards - this is intentionally the same flag as CHN_REVERSE.
	CHN_MUTE            = 0x400,       // Muted channel
	CHN_KEYOFF          = 0x800,       // Exit sustain
	CHN_NOTEFADE        = 0x1000,      // Fade note (instrument mode)
	CHN_WRAPPED_LOOP    = 0x2000,      // Loop just wrapped around to loop start (required for correct interpolation around loop points)
	CHN_AMIGAFILTER     = 0x4000,      // Apply Amiga low-pass filter
	CHN_FILTER          = 0x8000,      // Apply resonant filter on sample
	CHN_VOLUMERAMP      = 0x10000,     // Apply volume ramping
	CHN_VIBRATO         = 0x20000,     // Apply vibrato
	CHN_TREMOLO         = 0x40000,     // Apply tremolo
	CHN_PORTAMENTO      = 0x80000,     // Apply portamento
	CHN_GLISSANDO       = 0x100000,    // Glissando (force portamento to semitones) mode
	CHN_FASTVOLRAMP     = 0x200000,    // Force usage of global ramping settings instead of ramping over the complete render buffer length
	CHN_EXTRALOUD       = 0x400000,    // Force sample to play at 0dB
	CHN_REVERB          = 0x800000,    // Apply reverb on this channel
	CHN_NOREVERB        = 0x1000000,   // Disable reverb on this channel
	CHN_NOFX            = 0x2000000,   // Dry channel (no plugins)
	CHN_SYNCMUTE        = 0x4000000,   // Keep sample sync on mute

	// Sample flags (only present in ModSample::uFlags, may overlap with CHN_CHANNELFLAGS)
	SMP_MODIFIED        = 0x2000,      // Sample data has been edited in the tracker
	SMP_KEEPONDISK      = 0x4000,      // Sample is not saved to file, data is restored from original sample file
	SMP_NODEFAULTVOLUME = 0x8000,      // Ignore default volume setting
};
DECLARE_FLAGSET(ChannelFlags)

inline constexpr ChannelFlags CHN_SAMPLEFLAGS = (CHN_16BIT | CHN_LOOP | CHN_PINGPONGLOOP | CHN_SUSTAINLOOP | CHN_PINGPONGSUSTAIN | CHN_PANNING | CHN_STEREO | CHN_PINGPONGFLAG | CHN_REVERSE | CHN_SURROUND | CHN_ADLIB).as_enum();
inline constexpr ChannelFlags CHN_CHANNELFLAGS = (~CHN_SAMPLEFLAGS | CHN_SURROUND).as_enum();

// Sample flags fit into the first 16 bits, and with the current memory layout, storing them as a 16-bit integer packs struct ModSample nicely.
using SampleFlags = FlagSet<ChannelFlags, uint16>;


// Instrument envelope-specific flags
enum EnvelopeFlags : uint8
{
	ENV_ENABLED = 0x01, // env is enabled
	ENV_LOOP    = 0x02, // env loop
	ENV_SUSTAIN = 0x04, // env sustain
	ENV_CARRY   = 0x08, // env carry
	ENV_FILTER  = 0x10, // filter env enabled (this has to be combined with ENV_ENABLED in the pitch envelope's flags)
};
DECLARE_FLAGSET(EnvelopeFlags)


// Envelope value boundaries
inline constexpr uint8 ENVELOPE_MIN = 0;     // Vertical min value of a point
inline constexpr uint8 ENVELOPE_MID = 32;    // Vertical middle line
inline constexpr uint8 ENVELOPE_MAX = 64;    // Vertical max value of a point
inline constexpr uint8 MAX_ENVPOINTS = 240;  // Maximum length of each instrument envelope


// Instrument-specific flags
enum InstrumentFlags : uint8
{
	INS_SETPANNING = 0x01, // Panning enabled
	INS_MUTE       = 0x02, // Instrument is muted
};
DECLARE_FLAGSET(InstrumentFlags)


// envelope types in instrument editor
enum EnvelopeType : uint8
{
	ENV_VOLUME = 0,
	ENV_PANNING,
	ENV_PITCH,

	ENV_MAXTYPES
};

// Filter Modes
enum class FilterMode : uint8
{
	Unchanged = 0xFF,
	LowPass   = 0,
	HighPass  = 1,
};


// NNA types (New Note Action)
enum class NewNoteAction : uint8
{
	NoteCut  = 0,
	Continue = 1,
	NoteOff  = 2,
	NoteFade = 3,
};

// DCT types (Duplicate Check Types)
enum class DuplicateCheckType : uint8
{
	None       = 0,
	Note       = 1,
	Sample     = 2,
	Instrument = 3,
	Plugin     = 4,
};

// DNA types (Duplicate Note Action)
enum class DuplicateNoteAction : uint8
{
	NoteCut  = 0,
	NoteOff  = 1,
	NoteFade = 2,
};


enum PlayFlags : uint16
{
	SONG_PATTERNLOOP     =  0x01,  // Loop current pattern (pattern editor)
	SONG_STEP            =  0x02,  // Song is in "step" mode (pattern editor)
	SONG_PAUSED          =  0x04,  // Song is paused (no tick processing, just rendering audio)
	SONG_FADINGSONG      =  0x08,  // Song is fading out
	SONG_ENDREACHED      =  0x10,  // Song is finished
	SONG_FIRSTTICK       =  0x20,  // Is set when the current tick is the first tick of the row
	SONG_MPTFILTERMODE   =  0x40,  // Local filter mode (reset filter on each note)
	SONG_SURROUNDPAN     =  0x80,  // Pan in the rear channels
	SONG_POSJUMP         = 0x100,  // Position jump encountered
	SONG_BREAKTOROW      = 0x200,  // Break to row command encountered
	SONG_POSITIONCHANGED = 0x400,  // Report to plugins that we jumped around in the module
};
DECLARE_FLAGSET(PlayFlags)


enum SongFlags
{
	SONG_FASTPORTAS          =     0x01,  // Portamentos are executed on every tick
	SONG_FASTVOLSLIDES       =     0x02,  // Old Scream Tracker 3.0 volume slides (executed on every tick)
	SONG_ITOLDEFFECTS        =     0x04,  // Old Impulse Tracker effect implementations
	SONG_ITCOMPATGXX         =     0x08,  // IT "Compatible Gxx" (IT's flag to behave more like other trackers w/r/t portamento effects)
	SONG_LINEARSLIDES        =     0x10,  // Linear slides vs. Amiga slides
	SONG_EXFILTERRANGE       =     0x20,  // Cutoff Filter has double frequency range (up to ~10Khz)
	SONG_AMIGALIMITS         =     0x40,  // Enforce amiga frequency limits
	SONG_S3MOLDVIBRATO       =     0x80,  // ScreamTracker 2 vibrato in S3M files
	SONG_PT_MODE             =    0x100,  // ProTracker 1/2 playback mode
	SONG_ISAMIGA             =    0x200,  // Is an Amiga module and thus qualifies to be played using the Paula BLEP resampler
	SONG_IMPORTED            =    0x400,  // Song type does not represent actual module format / was imported from a different format (OpenMPT)
	SONG_PLAYALLSONGS        =    0x800,  // Play all subsongs consecutively (libopenmpt)
	SONG_AUTO_TONEPORTA      =   0x1000,  // Tone portamento command is continued automatically
	SONG_AUTO_TONEPORTA_CONT =   0x2000,  // Auto tone portamento is not interruped by a tone portamento with parameter 0
	SONG_AUTO_GLOBALVOL      =   0x4000,  // Global volume slide command is continued automatically
	SONG_AUTO_VIBRATO        =   0x8000,  // Vibrato command is continued automatically
	SONG_AUTO_TREMOLO        = 0x1'8000,  // Tremolo command is continued automatically
	SONG_AUTO_VOLSLIDE_STK   = 0x2'0000,  // Automatic volume slide command is interpreted like in STK files (rather than like in STP files)
	SONG_FORMAT_NO_VOLCOL    = 0x4'0000,  // The original (imported) format has no volume column, so it can be hidden in the pattern editor.
};
DECLARE_FLAGSET(SongFlags)


// Global Options (Renderer)
#ifndef NO_AGC
#define SNDDSP_AGC            0x40     // Automatic gain control
#endif // ~NO_AGC
#ifndef NO_DSP
#define SNDDSP_MEGABASS       0x02     // Bass expansion
#define SNDDSP_SURROUND       0x08     // Surround mix
#define SNDDSP_BITCRUSH       0x01
#endif // NO_DSP
#ifndef NO_REVERB
#define SNDDSP_REVERB         0x20     // Apply reverb
#endif // NO_REVERB
#ifndef NO_EQ
#define SNDDSP_EQ             0x80     // Apply EQ
#endif // NO_EQ

#define SNDMIX_SOFTPANNING    0x10     // Soft panning mode (this is forced with mixmode RC3 and later)

// Misc Flags (can safely be turned on or off)
#define SNDMIX_MAXDEFAULTPAN  0x80000  // Currently unused (should be used by Amiga MOD loaders)
#define SNDMIX_MUTECHNMODE    0x100000 // Notes are not played on muted channels


inline constexpr uint32 MAX_GLOBAL_VOLUME = 256;
inline constexpr uint32 MAX_PREAMP = 2000;

// When to execute a position override event
enum class OrderTransitionMode : uint8
{
	AtPatternEnd,
	AtMeasureEnd,
	AtBeatEnd,
	AtRowEnd,
};


// Resampling modes
enum ResamplingMode : uint8
{
	// ATTENTION: Do not change ANY of these values, as they get written out to files in per instrument interpolation settings
	// and old files have these exact values in them which should not change meaning.
	SRCMODE_NEAREST   = 0,  // 1 tap, no AA
	SRCMODE_LINEAR    = 1,  // 2 tap, no AA
	SRCMODE_CUBIC     = 2,  // 4 tap, no AA
	SRCMODE_SINC8     = 4,  // 8 tap, no AA   (yes, index 4) (XMMS-ModPlug)
	SRCMODE_SINC8LP   = 3,  // 8 tap, with AA (yes, index 3) (Polyphase)

	SRCMODE_DEFAULT   = 5,  // Only used for instrument settings, not used inside the mixer

	SRCMODE_GAUSS     = 6,  // 4 tap, Gaussian table of the SNES S-DSP

	SRCMODE_AMIGA  = 0xFF,  // Not explicitely user-selectable
};

namespace Resampling
{

enum class AmigaFilter
{
	Off        = 0,
	A500       = 1,
	A1200      = 2,
	Unfiltered = 3,
};

inline std::array<ResamplingMode, 6> AllModes() noexcept { return { { SRCMODE_NEAREST, SRCMODE_LINEAR, SRCMODE_CUBIC, SRCMODE_SINC8, SRCMODE_SINC8LP, SRCMODE_GAUSS } }; }

inline std::array<ResamplingMode, 6> AllModesWithDefault() noexcept { return { { SRCMODE_NEAREST, SRCMODE_LINEAR, SRCMODE_CUBIC, SRCMODE_SINC8, SRCMODE_SINC8LP, SRCMODE_DEFAULT } }; }

constexpr ResamplingMode Default() noexcept { return SRCMODE_SINC8LP; }

constexpr bool IsKnownMode(int mode) noexcept { return ((mode >= 0) && (mode < SRCMODE_DEFAULT)) || (mode == SRCMODE_GAUSS); }

constexpr ResamplingMode ToKnownMode(int mode) noexcept
{
	return Resampling::IsKnownMode(mode) ? static_cast<ResamplingMode>(mode)
		: (mode == SRCMODE_AMIGA) ? SRCMODE_LINEAR
		: Resampling::Default();
}

constexpr int Length(ResamplingMode mode) noexcept
{
	return mode == SRCMODE_NEAREST ? 1
		: mode == SRCMODE_LINEAR ? 2
		: mode == SRCMODE_CUBIC ? 4
		: mode == SRCMODE_GAUSS ? 4
		: mode == SRCMODE_SINC8 ? 8
		: mode == SRCMODE_SINC8LP ? 8
		: 0;
}

constexpr bool HasAA(ResamplingMode mode) noexcept { return (mode == SRCMODE_SINC8LP); }

constexpr ResamplingMode AddAA(ResamplingMode mode) noexcept { return (mode == SRCMODE_SINC8) ? SRCMODE_SINC8LP : mode; }

constexpr ResamplingMode RemoveAA(ResamplingMode mode) noexcept { return (mode == SRCMODE_SINC8LP) ? SRCMODE_SINC8 : mode; }

}



// Release node defines
#define ENV_RELEASE_NODE_UNSET	0xFF
#define NOT_YET_RELEASED		(-1)
static_assert(ENV_RELEASE_NODE_UNSET > MAX_ENVPOINTS);


enum PluginPriority
{
	ChannelOnly,
	InstrumentOnly,
	PrioritiseInstrument,
	PrioritiseChannel,
};

enum PluginMutePriority
{
	EvenIfMuted,
	RespectMutes,
};

// Plugin velocity handling options
enum PlugVelocityHandling : uint8
{
	PLUGIN_VELOCITYHANDLING_CHANNEL = 0,
	PLUGIN_VELOCITYHANDLING_VOLUME
};

// Plugin volumecommand handling options
enum PlugVolumeHandling : uint8
{
	PLUGIN_VOLUMEHANDLING_MIDI = 0,
	PLUGIN_VOLUMEHANDLING_DRYWET,
	PLUGIN_VOLUMEHANDLING_IGNORE,
	PLUGIN_VOLUMEHANDLING_CUSTOM,
	PLUGIN_VOLUMEHANDLING_MAX,
};

enum MidiChannel : uint8
{
	MidiNoChannel		= 0,
	MidiFirstChannel	= 1,
	MidiLastChannel		= 16,
	MidiMappedChannel	= 17,
};


// Vibrato Types
enum VibratoType : uint8
{
	VIB_SINE = 0,
	VIB_SQUARE,
	VIB_RAMP_UP,
	VIB_RAMP_DOWN,
	VIB_RANDOM
};


// Tracker-specific playback behaviour
// Note: The index of every flag has to be fixed, so do not remove flags. Always add new flags at the end!
enum PlayBehaviour
{
	MSF_COMPATIBLE_PLAY,            // No-op - only used during loading (Old general compatibility flag for IT/MPT/XM)
	kMPTOldSwingBehaviour,          // MPT 1.16 swing behaviour (IT/MPT, deprecated)
	kMIDICCBugEmulation,            // Emulate broken volume MIDI CC behaviour (IT/MPT/XM, deprecated)
	kOldMIDIPitchBends,             // Old VST MIDI pitch bend behaviour (IT/MPT/XM, deprecated)
	kFT2VolumeRamping,              // Smooth volume ramping like in FT2 (XM)
	kMODVBlankTiming,               // F21 and above set speed instead of tempo
	kSlidesAtSpeed1,                // Execute normal slides at speed 1 as if they were fine slides
	kPeriodsAreHertz,               // Compute note frequency in Hertz rather than periods
	kTempoClamp,                    // Clamp tempo to 32-255 range.
	kPerChannelGlobalVolSlide,      // Global volume slide memory is per-channel
	kPanOverride,                   // Panning commands override surround and random pan variation

	kITInstrWithoutNote,            // Avoid instrument handling if there is no note
	kITVolColFinePortamento,        // Volume column portamento never does fine portamento
	kITArpeggio,                    // IT arpeggio algorithm
	kITOutOfRangeDelay,             // Out-of-range delay command behaviour in IT
	kITPortaMemoryShare,            // Gxx shares memory with Exx and Fxx
	kITPatternLoopTargetReset,      // After finishing a pattern loop, set the pattern loop target to the next row
	kITFT2PatternLoop,              // Nested pattern loop behaviour
	kITPingPongNoReset,             // Don't reset ping pong direction with instrument numbers
	kITEnvelopeReset,               // IT envelope reset behaviour
	kITClearOldNoteAfterCut,        // Forget the previous note after cutting it
	kITVibratoTremoloPanbrello,     // More IT-like Hxx / hx, Rxx, Yxx and autovibrato handling, including more precise LUTs
	kITTremor,                      // Ixx behaves like in IT
	kITRetrigger,                   // Qxx behaves like in IT
	kITMultiSampleBehaviour,        // Properly update C-5 frequency when changing in multisampled instrument
	kITPortaTargetReached,          // Clear portamento target after it has been reached
	kITPatternLoopBreak,            // Don't reset loop count on pattern break.
	kITOffset,                      // IT-style Oxx edge case handling
	kITSwingBehaviour,              // IT's swing behaviour
	kITNNAReset,                    // NNA is reset on every note change, not every instrument change
	kITSCxStopsSample,              // SCx really stops the sample and does not just mute it
	kITEnvelopePositionHandling,    // IT-style envelope position advance + enable/disable behaviour
	kITPortamentoInstrument,        // No sample changes during portamento with Compatible Gxx enabled, instrument envelope reset with portamento
	kITPingPongMode,                // Don't repeat last sample point in ping pong loop, like IT's software mixer
	kITRealNoteMapping,             // Use triggered note rather than translated note for PPS and other effects
	kITHighOffsetNoRetrig,          // SAx should not apply an offset effect to a note next to it
	kITFilterBehaviour,             // User IT's filter coefficients (unless extended filter range is used)
	kITNoSurroundPan,               // Panning and surround are mutually exclusive
	kITShortSampleRetrig,           // Don't retrigger already stopped channels
	kITPortaNoNote,                 // Don't apply any portamento if no previous note is playing
	kITFT2DontResetNoteOffOnPorta,  // Only reset note-off status on portamento in IT Compatible Gxx mode
	kITVolColMemory,                // IT volume column effects share their memory with the effect column
	kITPortamentoSwapResetsPos,     // Portamento with sample swap plays the new sample from the beginning
	kITEmptyNoteMapSlot,            // IT ignores instrument note map entries with no note completely
	kITFirstTickHandling,           // IT-style first tick handling
	kITSampleAndHoldPanbrello,      // IT-style sample&hold panbrello waveform
	kITClearPortaTarget,            // New notes reset portamento target in IT
	kITPanbrelloHold,               // Don't reset panbrello effect until next note or panning effect
	kITPanningReset,                // Sample and instrument panning is only applied on note change, not instrument change
	kITPatternLoopWithJumpsOld,     // Bxx on the same row as SBx terminates the loop in IT (old implementation of kITPatternLoopWithJumps)
	kITInstrWithNoteOff,            // Instrument number with note-off recalls default volume

	kFT2Arpeggio,                   // FT2 arpeggio algorithm
	kFT2Retrigger,                  // Rxx behaves like in FT2
	kFT2VolColVibrato,              // Vibrato depth in volume column does not actually execute the vibrato effect
	kFT2PortaNoNote,                // Don't play portamento-ed note if no previous note is playing
	kFT2KeyOff,                     // FT2-style Kxx handling
	kFT2PanSlide,                   // Volume-column pan slides should be handled like fine slides
	kFT2ST3OffsetOutOfRange,        // Offset past sample end stops the note
	kFT2RestrictXCommand,           // Don't allow MPT extensions to Xxx command in XM
	kFT2RetrigWithNoteDelay,        // Retrigger envelopes if there is a note delay with no note
	kFT2SetPanEnvPos,               // Lxx only sets the pan env position if the volume envelope's sustain flag is set
	kFT2PortaIgnoreInstr,           // Portamento plus instrument number applies the volume settings of the new sample, but not the new sample itself.
	kFT2VolColMemory,               // No volume column memory in FT2
	kFT2LoopE60Restart,             // Next pattern starts on the same row as the last E60 command
	kFT2ProcessSilentChannels,      // Keep processing silent channels for later 3xx pickup
	kFT2ReloadSampleSettings,       // Reload sample settings even if a note-off is placed next to an instrument number
	kFT2PortaDelay,                 // Portamento with note delay next to it is ignored in FT2
	kFT2Transpose,                  // Out-of-range transposed notes in FT2
	kFT2PatternLoopWithJumps,       // Bxx or Dxx on the same row as E6x terminates the loop in FT2
	kFT2PortaTargetNoReset,         // Portamento target is not reset with new notes in FT2
	kFT2EnvelopeEscape,             // FT2 sustain point at end of envelope
	kFT2Tremor,                     // Txx behaves like in FT2
	kFT2OutOfRangeDelay,            // Out-of-range delay command behaviour in FT2
	kFT2Periods,                    // Use FT2's broken period handling
	kFT2PanWithDelayedNoteOff,      // Pan command with delayed note-off
	kFT2VolColDelay,                // FT2-style volume column handling if there is a note delay
	kFT2FinetunePrecision,          // Only take the upper 4 bits of sample finetune.

	kST3NoMutedChannels,            // Don't process any effects on muted S3M channels
	kST3EffectMemory,               // Most effects share the same memory in ST3
	kST3PortaSampleChange,          // Portamento plus instrument number applies the volume settings of the new sample, but not the new sample itself (GUS behaviour).
	kST3VibratoMemory,              // Do not remember vibrato type in effect memory
	kST3LimitPeriod,                // Cut note instead of limiting  final period (ModPlug Tracker style)
	KST3PortaAfterArpeggio,         // Portamento after arpeggio continues at the note where the arpeggio left off

	kMODOneShotLoops,               // Allow ProTracker-like oneshot loops
	kMODIgnorePanning,              // Do not process any panning commands
	kMODSampleSwap,                 // On-the-fly sample swapping

	kFT2NoteOffFlags,               // Set and reset the correct fade/key-off flags with note-off and instrument number after note-off
	kITMultiSampleInstrumentNumber, // After portamento to different sample within multi-sampled instrument, lone instrument numbers in patterns always recall the new sample's default settings
	kRowDelayWithNoteDelay,         // Retrigger note delays on every reptition of a row
	kFT2MODTremoloRampWaveform,     // FT2-/ProTracker-compatible tremolo ramp down / triangle waveform
	kFT2PortaUpDownMemory,          // Portamento up and down have separate memory

	kMODOutOfRangeNoteDelay,        // ProTracker behaviour for out-of-range note delays
	kMODTempoOnSecondTick,          // ProTracker sets tempo after the first tick

	kFT2PanSustainRelease,          // If the sustain point of a panning envelope is reached before key-off, FT2 does not escape it anymore
	kLegacyReleaseNode,             // Legacy release node volume processing
	kOPLBeatingOscillators,         // Emulate beating FM oscillators from CDFM / Composer 670
	kST3OffsetWithoutInstrument,    // Note without instrument uses same offset as previous note
	kReleaseNodePastSustainBug,     // OpenMPT 1.23.01.02 / r4009 broke release nodes past the sustain point, fixed in OpenMPT 1.28
	kFT2NoteDelayWithoutInstr,      // Sometime between OpenMPT 1.18.03.00 and 1.19.01.00, delayed instrument-less notes in XM started recalling the default sample volume and panning
	kOPLFlexibleNoteOff,            // Full control after note-off over OPL voices, ^^^ sends note cut instead of just note-off
	kITInstrWithNoteOffOldEffects,  // Instrument number with note-off recalls default volume - special cases with Old Effects enabled
	kMIDIVolumeOnNoteOffBug,        // Update MIDI channel volume on note-off (legacy bug emulation)
	kITDoNotOverrideChannelPan,     // Sample / instrument pan does not override channel pan for following samples / instruments that are not panned
	kITPatternLoopWithJumps,        // Bxx right of SBx terminates the loop in IT
	kITDCTBehaviour,                // DCT="Sample" requires sample instrument, DCT="Note" checks old pattern note against new pattern note (previously was checking old pattern note against new translated note)
	kOPLwithNNA,                    // NNA note-off / fade are applied to OPL channels
	kST3RetrigAfterNoteCut,         // Qxy does not retrigger note after it has been cut with ^^^ or SCx
	kST3SampleSwap,                 // On-the-fly sample swapping (SoundBlaster behaviour)
	kOPLRealRetrig,                 // Retrigger effect (Qxy) restarts OPL notes
	kOPLNoResetAtEnvelopeEnd,       // Do not reset OPL channel status at end of envelope (OpenMPT 1.28 inconsistency with samples)
	kOPLNoteStopWith0Hz,            // Set note frequency to 0 Hz to "stop" OPL notes
	kOPLNoteOffOnNoteChange,        // Send note-off events for old note on every note change
	kFT2PortaResetDirection,        // Reset portamento direction when reaching portamento target from below
	kApplyUpperPeriodLimit,         // Enforce m_nMaxPeriod
	kApplyOffsetWithoutNote,        // Offset commands even work when there's no note next to them (e.g. DMF, MDL, PLM formats)
	kITPitchPanSeparation,          // Pitch/Pan Separation can be overridden by panning commands (this also fixes a bug where any "special" notes affect PPS)
	kImprecisePingPongLoops,        // Use old (less precise) ping-pong overshoot calculation
	kPluginIgnoreTonePortamento,    // Use old tone portamento behaviour for plugins (XM: no plugin pitch slides with commands E1x/E2x/X1x/X2x)
	kST3TonePortaWithAdlibNote,     // Adlib note next to tone portamento is delayed until next row
	kITResetFilterOnPortaSmpChange, // Filter is reset on portamento if sample is swapped
	kITInitialNoteMemory,           // Initial "last note memory" for each channel is C-0 and not "no note"
	kPluginDefaultProgramAndBank1,  // Default program and bank is set to 1 for plugins, so if an instrument is set to either of those, the program / bank change event is not sent to the plugin
	kITNoSustainOnPortamento,       // Do not re-enable sustain loop on portamento, even when switching between samples
	kITEmptyNoteMapSlotIgnoreCell,  // IT ignores the entire pattern cell when trying to play an unmapped note of an instrument
	kITOffsetWithInstrNumber,       // IT applies offset commands even if just an instrument number without note is present
	kContinueSampleWithoutInstr,    // FTM: A note without instrument number continues looped samples with the new pitch instead of retriggering them
	kMIDINotesFromChannelPlugin,    // Behaviour before OpenMPT 1.26: Channel plugin can be used to send MIDI notes
	kITDoublePortamentoSlides,      // IT only reads parameters once per row, so if two commands sharing effect parameters are found in the two effect columns, they influence each other
	kS3MIgnoreCombinedFineSlides,   // S3M commands Kxy and Lxy ignore fine slides
	kFT2AutoVibratoAbortSweep,      // Key-off before auto-vibrato sweep-in is complete resets auto-vibrato depth
	kLegacyPPQpos,                  // Report fake PPQ position to VST plugins
	kLegacyPluginNNABehaviour,      // Plugin notes with NNA=continue are affected by note-offs etc.
	kITCarryAfterNoteOff,           // Envelope Carry continues to function as normal even after note-off
	kFT2OffsetMemoryRequiresNote,   // Offset memory is only updated when offset command is next to a note
	kITNoteCutWithPorta,            // Note Cut (SCx) resets note frequency and interacts with tone portamento with row delay
	kITVolColNoSlidePropagation,    // Don't propagate volume command c/d parameter to regular command D memory
	kITStoppedFilterEnvAtStart,     // Stopped filter envelope is still applied even when its first tick has not been processed yet
	kITCompatGxxCarryPortaWithIns,  // Envelope Carry quirk in Compatible Gxx mode with portamento and instrument number

	// Подстройка высоты у Furnace (E5xx) — состояние канала: она держится
	// до следующего E5xx, а не до следующей ноты, как у IT.
	kFurnacePersistentFinetune,
	// Дробная часть длины тика не отбрасывается, а копится от тика к тику.
	// Иначе песня с частотой, не кратной частоте вывода, уходит вперёд.
	kExactTickDuration,

	// Add new play behaviours here.

	kMaxPlayBehaviours,
};


// Tempo swing determines how much every row in modern tempo mode contributes to a beat.
class TempoSwing : public std::vector<uint32>
{
public:
	static constexpr uint32 Unity = 1u << 24;
	// Normalize the tempo swing coefficients so that they add up to exactly the specified tempo again
	void Normalize();
	void resize(size_type newSize, value_type val = Unity) { std::vector<uint32>::resize(newSize, val); Normalize(); }

	static void Serialize(std::ostream &oStrm, const TempoSwing &swing);
	static void Deserialize(std::istream &iStrm, TempoSwing &swing, const size_t);
};


// Sample position and sample position increment value
struct SamplePosition
{
	using value_t = int64;
	using unsigned_value_t = uint64;

protected:
	value_t v = 0;

public:
	static constexpr uint32 fractMax = 0xFFFFFFFFu;

	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr SamplePosition() { }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr explicit SamplePosition(value_t pos) : v(pos) { }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr SamplePosition(int32 intPart, uint32 fractPart) : v((static_cast<value_t>(intPart) * (1ll << 32)) | fractPart) { }
	static SamplePosition Ratio(uint32 dividend, uint32 divisor) { return SamplePosition((static_cast<int64>(dividend) << 32) / divisor); }
	static SamplePosition FromDouble(double pos) { return SamplePosition(static_cast<value_t>(pos * 4294967296.0)); }
	double ToDouble() const { return static_cast<double>(v) / 4294967296.0; }

	// Set integer and fractional part
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr SamplePosition &Set(int32 intPart, uint32 fractPart = 0) { v = (static_cast<int64>(intPart) << 32) | fractPart; return *this; }
	// Set integer part, keep fractional part
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr SamplePosition &SetInt(int32 intPart) { v = (static_cast<value_t>(intPart) << 32) | GetFract(); return *this; }
	// Get integer part (as sample length / position)
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr SmpLength GetUInt() const { return static_cast<SmpLength>(static_cast<unsigned_value_t>(v) >> 32); }
	// Get integer part
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr int32 GetInt() const { return static_cast<int32>(static_cast<unsigned_value_t>(v) >> 32); }
	// Get fractional part
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr uint32 GetFract() const { return static_cast<uint32>(v); }
	// Get the inverted fractional part
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr SamplePosition GetInvertedFract() const { return SamplePosition(0x100000000ll - GetFract()); }
	// Get the raw fixed-point value
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr int64 GetRaw() const { return v; }
	// Negate the current value
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr SamplePosition &Negate() { v = -v; return *this; }
	// Multiply and divide by given integer scalars
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr SamplePosition &MulDiv(uint32 mul, uint32 div) { v = (v * mul) / div; return *this; }
	// Removes the integer part, only keeping fractions
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr SamplePosition &RemoveInt() { v &= fractMax; return *this; }
	// Check if value is 1.0
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr bool IsUnity() const { return v == 0x100000000ll; }
	// Check if value is 0
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr bool IsZero() const { return v == 0; }
	// Check if value is > 0
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr bool IsPositive() const { return v > 0; }
	// Check if value is < 0
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr bool IsNegative() const { return v < 0; }

	// Addition / subtraction of another fixed-point number
	SamplePosition operator+ (const SamplePosition &other) const { return SamplePosition(v + other.v); }
	SamplePosition operator- (const SamplePosition &other) const { return SamplePosition(v - other.v); }
	void operator+= (const SamplePosition &other) { v += other.v; }
	void operator-= (const SamplePosition &other) { v -= other.v; }

	// Multiplication with integer scalar
	template<typename T>
	SamplePosition operator* (T other) const { return SamplePosition(static_cast<value_t>(v * other)); }
	template<typename T>
	void operator*= (T other) { v = static_cast<value_t>(v *other); }

	// Division by other fractional point number; returns scalar
	value_t operator/ (SamplePosition other) const { return v / other.v; }
	// Division by scalar; returns fractional point number
	SamplePosition operator/ (int div) const { return SamplePosition(v / div); }

	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr bool operator==(const SamplePosition &other) const { return v == other.v; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr bool operator!=(const SamplePosition &other) const { return v != other.v; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr bool operator<=(const SamplePosition &other) const { return v <= other.v; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr bool operator>=(const SamplePosition &other) const { return v >= other.v; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr bool operator<(const SamplePosition &other) const { return v < other.v; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr bool operator>(const SamplePosition &other) const { return v > other.v; }
};


// Aaaand another fixed-point type, e.g. used for fractional tempos
// Note that this doesn't use classical bit shifting for the fixed point part.
// This is mostly for the clarity of stored values and to be able to represent any value .0000 to .9999 properly.
// For easier debugging, use the Debugger Visualizers available in build/vs/debug/
// to easily display the stored values.
template <std::size_t FFact, typename T>
struct FPInt
{
protected:
	T v;
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr FPInt(T rawValue) : v(rawValue) { }

public:
	enum : T { fractFact = static_cast<T>(FFact) };
	using store_t = T;

	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr FPInt() : v(0) { }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr FPInt(T intPart, T fractPart) : v((intPart * fractFact) + (fractPart % fractFact)) { }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr explicit FPInt(float f) : v(mpt::saturate_round<T>(f * float(fractFact))) { }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr explicit FPInt(double f) : v(mpt::saturate_round<T>(f * double(fractFact))) { }

	// Set integer and fractional part
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr FPInt<fractFact, T> &Set(T intPart, T fractPart = 0) { v = (intPart * fractFact) + (fractPart % fractFact); return *this; }
	// Set raw internal representation directly
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr FPInt<fractFact, T> &SetRaw(T value) { v = value; return *this; }
	// Retrieve the integer part of the stored value
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr T GetInt() const { return v / fractFact; }
	// Retrieve the fractional part of the stored value
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr T GetFract() const { return v % fractFact; }
	// Retrieve the raw internal representation of the stored value
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr T GetRaw() const { return v; }
	// Formats the stored value as a floating-point value
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr double ToDouble() const { return v / double(fractFact); }

	MPT_ATTR_ALWAYSINLINE friend MPT_INLINE_FORCE constexpr FPInt<fractFact, T> operator+ (const FPInt<fractFact, T> &a, const FPInt<fractFact, T> &b) noexcept { return FPInt<fractFact, T>(a.v + b.v); }
	MPT_ATTR_ALWAYSINLINE friend MPT_INLINE_FORCE constexpr FPInt<fractFact, T> operator- (const FPInt<fractFact, T> &a, const FPInt<fractFact, T> &b) noexcept { return FPInt<fractFact, T>(a.v - b.v); }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr FPInt<fractFact, T> operator+= (const FPInt<fractFact, T> &other) noexcept { v += other.v; return *this; }
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE constexpr FPInt<fractFact, T> operator-= (const FPInt<fractFact, T> &other) noexcept { v -= other.v; return *this; }

	MPT_ATTR_ALWAYSINLINE friend MPT_INLINE_FORCE constexpr bool operator== (const FPInt<fractFact, T> &a, const FPInt<fractFact, T> &b) noexcept { return a.v == b.v; }
	MPT_ATTR_ALWAYSINLINE friend MPT_INLINE_FORCE constexpr bool operator!= (const FPInt<fractFact, T> &a, const FPInt<fractFact, T> &b) noexcept { return a.v != b.v; }
	MPT_ATTR_ALWAYSINLINE friend MPT_INLINE_FORCE constexpr bool operator<= (const FPInt<fractFact, T> &a, const FPInt<fractFact, T> &b) noexcept { return a.v <= b.v; }
	MPT_ATTR_ALWAYSINLINE friend MPT_INLINE_FORCE constexpr bool operator>= (const FPInt<fractFact, T> &a, const FPInt<fractFact, T> &b) noexcept { return a.v >= b.v; }
	MPT_ATTR_ALWAYSINLINE friend MPT_INLINE_FORCE constexpr bool operator< (const FPInt<fractFact, T> &a, const FPInt<fractFact, T> &b) noexcept { return a.v < b.v; }
	MPT_ATTR_ALWAYSINLINE friend MPT_INLINE_FORCE constexpr bool operator> (const FPInt<fractFact, T> &a, const FPInt<fractFact, T> &b) noexcept { return a.v > b.v; }
};

using TEMPO = FPInt<10000, uint32>;

using OPLPatch = std::array<uint8, 12>;
// Байт 11 патча OPL (в S3M не используется): отпускание ноты как у YM2413.
// Несущая гаснет со скоростью 5 при флаге SUS, у затухающего тембра (EG-TYP 0)
// со скоростью 7, иначе со своей RR; модулятор после отпускания замирает.
inline constexpr uint8 OPLReleaseOPLL = 0x80, OPLReleaseOPLLSustain = 0xC0;
// Флаг того же байта: громкость канала как у Furnace с newVolumeScaling —
// шаг громкости равен шагу Total Level (0,75 дБ), а не доле амплитуды.
inline constexpr uint8 OPLFurnaceLogVolume = 0x20;
// Скорость отпускания каждого оператора OPL, записываемая в чип вместе со
// снятием клавиши (0–15). Нужна голосам со вторым спадом YM: до отпускания
// место RR занимает он. OPLReleaseKeep — оператор отпускается со своей RR.
// Пятый байт — ослабление выходных операторов шагами Total Level (0,75 дБ)
// поверх громкости канала: на него голос тише своего патча при любой громкости.
using OPLVoiceExtra = std::array<uint8, 5>;
inline constexpr uint8 OPLReleaseKeep = 0xFF;
inline constexpr OPLVoiceExtra NoOPLVoiceExtra = {OPLReleaseKeep, OPLReleaseKeep, OPLReleaseKeep, OPLReleaseKeep, 0};
// Algorithm/feedback register followed by seven operator registers per operator.
// Operator order is 1, 2, 3, 4, independent of the chip's register ordering.
struct PSGSequence
{
	std::vector<int32> values;
	uint8 loop = 255, release = 255, delay = 0, speed = 1;
	bool relative = false, instantRelease = false;
};

// Положение в макросе по тикам (как у Furnace): общая часть движков PSG, AY и OPL.
struct PSGMacroState
{
	size_t next = 0;
	uint8 wait = 0;
	int32 value = 0;

	// Макрос доиграл и держит последнее значение, без цикла и ожидания отпускания.
	bool Ended(const PSGSequence &seq, bool released) const
	{
		return !seq.values.empty() && next >= seq.values.size() && (released || seq.release >= seq.values.size());
	}

	bool Tick(const PSGSequence &seq, bool released)
	{
		if(wait)
		{
			wait--;
			return false;
		}
		if(next >= seq.values.size())
			return false;
		if(!released && seq.release < seq.values.size() && next > seq.release)
		{
			if(seq.loop >= next)
				return false;
			next = seq.loop;
		}
		value = seq.values[next++];
		wait = seq.speed - 1;
		if(next == seq.values.size() && seq.loop < next
			&& (seq.release >= seq.values.size() || seq.loop > seq.release))
			next = seq.loop;
		return true;
	}
};

struct OFM8Patch;  // OFM8Patch.h

struct PSGPatch
{
	enum Macro { Volume, Arpeggio, Duty, Pitch, Reset, Count };
	std::array<PSGSequence, Count> macros;
	uint16 mixGain = 256;  // 8.8 fixed point
	uint8 lane = 0, chip = 0;
	bool easyPitch = true, resetNoise = true, furnacePitch = false;
	// Шум, тактуемый периодом третьего тона, доходит до 111 кГц — это период 1.
	// Нотой такую частоту не выразить: при сдвиге Furnace потолок нот даёт
	// вчетверо меньше, и вся шумовая партия уезжала на октаву вниз. Этот флаг
	// поднимает шкалу шума ещё на три с половиной октавы: тогда в ноты влезает
	// весь диапазон железа, периоды от 1 до 1023, и ни один край не обрезается.
	bool fastNoise = false;
	static constexpr uint32 SNClock = 3579545, AYDefaultClock = 1789773;
	// Период регистра тона при высоте канала в 1 Гц.
	double PeriodAtOneHertz() const;
	// AY-3-8910 / YM2149 (SSG, в том числе в YM2608). Тогда Duty — период шума
	// (0–31), голоса 0–2, а шум и огибающая общие на чип. Режим голоса: биты
	// 1 — тон, 2 — шум, 4 — огибающая; макрос ayMode, иначе ayDefaultMode.
	bool ay = false, ayYM = true;  // ayYM — 32 ступени огибающей (YM2149), иначе 16
	uint32 ayClock = 0;
	uint8 ayDefaultMode = 1;
	uint8 ayEnvShape = 0xFF;  // Форма огибающей на ноте; 0xFF — нота её не трогает
	PSGSequence ayMode;
	// Огибающая так, как её ведёт Furnace: макросы формы, числителя и знаменателя
	// авто-периода (период огибающей = период тона * знаменатель / числитель / 16)
	// и самого периода. ayAuto — авто-период, пока макросов нет; ayFullEnvelope —
	// на огибающей громкость канала не слышна, как у самого чипа.
	enum AYEnvelopeMacro { EnvShape, EnvNumerator, EnvDenominator, EnvPeriod, EnvCount };
	std::array<PSGSequence, EnvCount> ayEnvelope;
	uint8 ayAutoNum = 0, ayAutoDen = 0;
	bool ayFullEnvelope = false;
	bool AYEnvelopes() const
	{
		return ayAutoNum || ayAutoDen || ayFullEnvelope || std::any_of(ayEnvelope.begin(), ayEnvelope.end(), [](const PSGSequence &seq) { return !seq.values.empty(); });
	}
	// Поведение трекеров ZX (Vortex Tracker / ProTracker 3):
	// ayVolumeTable — громкость канала и макроса не складываются, а берутся из
	//   таблицы громкость×уровень: 0 — сложение (Furnace), 1 — PT 3.3–3.4, 2 — PT 3.5+, 3 — PT 2;
	// ayPeriodPitch — макрос высоты в единицах периода тона, а не в 1/128 полутона;
	// ayNoiseRelative — макрос шума прибавляется к периоду из команды шума;
	// ayNoteTable — периоды нот от C-1 (как таблица нот трекера), пусто — равномерный строй.
	uint8 ayVolumeTable = 0;
	bool ayPeriodPitch = false, ayNoiseRelative = false;
	std::vector<uint16> ayNoteTable;
	bool AYExtended() const { return ayVolumeTable || ayPeriodPitch || ayNoiseRelative || !ayNoteTable.empty(); }
	// Период тона по таблице нот для частоты в шкале движка AY (миллигерцы,
	// удвоенные: C-1 = 32703,2). Между нотами (слайды) — по геометрии соседних.
	// Таблицы нет — 0.
	double AYTablePeriod(double frequency) const
	{
		const size_t notes = ayNoteTable.size();
		if(notes < 2 || !(frequency > 0.0))
			return 0.0;
		double index = 12.0 * std::log2(frequency / 32703.2);
		index = std::min(std::max(index, 0.0), static_cast<double>(notes - 1));
		const size_t low = std::min(static_cast<size_t>(index), notes - 2);
		const double frac = index - static_cast<double>(low);
		const double a = std::max<uint16>(ayNoteTable[low], 1), b = std::max<uint16>(ayNoteTable[low + 1], 1);
		return (frac < 1.0 / 256.0) ? a : (frac > 255.0 / 256.0) ? b : a * std::pow(b / a, frac);
	}
};
// На сколько полутонов флаг fastNoise поднимает шкалу шума. Выбрано так, чтобы
// с обоих концов оставался запас: 38 полутонов — наименьшее, при котором
// проходит период 1, а 44 — наибольшее, при котором проходит период 1023.
inline constexpr int PSGFastNoiseShift = 42;

inline double PSGPatch::PeriodAtOneHertz() const
{
	if(ay)
		return (ayClock ? ayClock : AYDefaultClock) / (16.0 * 2.0);
	return SNClock / (32.0 * (fastNoise ? std::exp2(PSGFastNoiseShift / 12.0) : furnacePitch ? 4.0 : 1.0));
}

// Громкость каждого чипа отдельно, 8.8 с единицей в ChipVolumeUnity. Furnace
// хранит её для каждой микросхемы песни, поэтому у синтов больше не один общий
// множитель на всех. PCM-чипы сюда не входят: их партии идут через обычный
// микшер сэмплов.
enum ChipKind : uint8
{
	ChipOPL,
	ChipOPN2,
	ChipOPM,
	ChipPSG,
	ChipOPZ,  // YM2414: громкость хранится отдельно от FCHV, там места на четыре чипа
	ChipOFM8,  // Свой синтезатор OpenFMT
	ChipKinds,
};
inline constexpr uint16 ChipVolumeUnity = 256;

using OPN2Patch = std::array<uint8, 1 + 4 * 7>;

// Часть патча YM2414 (OPZ) сверх раскладки YM2151: по логическому оператору
// 1..4 байт (форма волны << 4) | тонкий множитель, затем (сдвиг огибающей << 6) |
// скорость «реверба». Все нули — обычный синус, как у YM2151.
using OPZExtra = std::array<uint8, 8>;
// YM2414: оператор с фиксированной частотой, идущий за нотой (как у Furnace при
// EGT + SUS и макросах оператора). По 4 байта на оператор: режим (OPZTrackOff,
// OPZTrackNote — нота канала плюс сдвиг в полутонах, OPZTrackFixedNote — своя
// нота, 57 = ля 440 Гц), нота (int8), высота в 1/128 полутона (int16 LE).
using OPZTrack = std::array<uint8, 16>;
enum OPZTrackMode : uint8 { OPZTrackOff = 0, OPZTrackNote = 1, OPZTrackFixedNote = 2 };

// Converted OPL control response: flags (enabled, additive, source-modulator
// mask) and original source TL for each YM operator (0xFF = unused, or a modulator that ignores cutoff).
// FMOplVolumeLog: channel volume is added to TL (OPLFurnaceLogVolume source).
using FMOplVolume = std::array<uint8, 5>;
inline constexpr uint8 FMOplVolumeLog = 0x20;
inline bool HasOplVolume(const FMOplVolume &v)
{
	if(!(v[0] & 0x80) || (v[0] & 0x40))
		return false;
	for(size_t i = 1; i < v.size(); i++)
		if(v[i] > 63 && v[i] != 0xFF)
			return false;
	return true;
}

// Converted OPL KSL: four modes, original-pitch octave shift, then four
// signed little-endian corrections in 0.1875 dB units relative to patch TL.
using FMOplKsl = std::array<uint8, 13>;
inline bool HasOplKsl(const FMOplKsl &v)
{
	bool enabled = false;
	for(size_t op = 0; op < 4; op++)
	{
		if(v[op] > 3) return false;
		enabled |= v[op] != 0;
	}
	return enabled && v[4] <= 3;
}
// OPL KSL attenuation in 0.1875 dB units for a KSL mode (0-3) and channel frequency.
inline uint8 OplKslAttenuation(uint8 mode, uint32 milliHertz)
{
	constexpr uint32 thresholds[] = {48503, 97006, 194013, 388026, 776053, 1552107, 3104215};
	uint8 block = 0;
	while(block < 7 && milliHertz > thresholds[block])
		block++;
	const uint32 fnum = milliHertz > 6208431 ? 1023 : static_cast<uint32>(((static_cast<uint64>(milliHertz) << (20 - block)) + 24858000) / 49716000);
	constexpr int top[] = {0, 96, 128, 148, 160, 172, 180, 188, 192, 200, 204, 208, 212, 216, 220, 224};
	constexpr uint8 shifts[] = {8, 1, 2, 0};
	const uint32 index = fnum >> 6;
	const int raw = top[index < 15 ? index : 15] - (7 - block) * 32;
	return static_cast<uint8>(raw <= 0 ? 0 : raw >> shifts[mode & 3]);
}
inline int OplKslOffset(const FMOplKsl &v, size_t op)
{
	const int raw = v[5 + op * 2] | (v[6 + op * 2] << 8);
	return raw >= 32768 ? raw - 65536 : raw;
}

// LFO инструмента YM2612 / YM2151. Чувствительность канала (AMS, FMS/PMS)
// у чипа своя на каждый канал, поэтому живёт в инструменте. Сам LFO общий на
// весь чип: по умолчанию он такой же, как у Furnace после сброса, а инструмент
// может задать его сам (флаг FMLfoSetChip) — тогда LFO меняется при его ноте.
enum FMLfoField : uint8
{
	FMLfoAMS = 0,    // 0-3
	FMLfoFMS,        // 0-7 (у YM2151 это PMS)
	FMLfoFlags,      // бит 0: инструмент задаёт LFO чипа
	FMLfoRate,       // YM2612: 0-7; YM2151: LFRQ 0-255
	FMLfoAMD,        // YM2151: 0-127
	FMLfoPMD,        // YM2151: 0-127
	FMLfoWave,       // YM2151: 0 пила, 1 меандр, 2 треугольник, 3 шум
	FMLfoFields
};
inline constexpr uint8 FMLfoSetChip = 0x01;
// A separately converted OPM instrument retains YM2612 pattern-command units.
inline constexpr uint8 FMLfoFollowOPN2 = 0x02;
// Furnace CH3 uses a seven-bit volume before the operator's own TL.
inline constexpr uint8 FMLfoExt3FullVolume = 0x04, FMLfoExt3LinearVolume = 0x08, FMLfoExt3CeilVolume = 0x80;
// У обычного голоса те же биты значат «громкость множит уровень оператора»:
// уровень = 127 - (127 - TL) * громкость / 127, как у DefleMask и у песен Furnace
// без newVolumeScaling. Без них громкость вычитается шагами TL.
inline constexpr uint8 FMLfoLinearVolume = FMLfoExt3LinearVolume, FMLfoCeilVolume = FMLfoExt3CeilVolume;
// Биты 4–6: оператор расширенного канала 3 YM2612 (1–4), 0 — обычный голос.
// Нота такого инструмента играет один оператор третьего голоса чипа (режим
// CH3 special, как система Genesis Extended у Furnace).
// In an FM depth command, either component can retain its current value.
inline constexpr uint8 FMLfoKeepAMS = 0x40, FMLfoKeepFMS = 0x80;
// Значение 5 — канал таймера CSM: его нота перезапускает операторы третьего
// голоса со своей частотой, сам он не звучит.
inline constexpr uint8 FMLfoExt3Shift = 4, FMLfoExt3Mask = 0x70, FMLfoExt3CSM = 5;
// У обычного голоса FMLfoExt3FullVolume значит «громкость ноты и огибающая вычитаются
// по отдельности», как громкость и её макрос у Furnace: потери складываются в шагах TL.
// 64 шкалы громкости — 64 шага, 64 шкалы огибающей — 127 шагов, ноль — тишина. Без
// бита множатся сами числа.
constexpr bool IsFMSumVolume(uint8 flags) { return (flags & (FMLfoExt3FullVolume | FMLfoExt3Mask)) == FMLfoExt3FullVolume; }
constexpr bool IsFMLinearVolume(uint8 flags) { return (flags & (FMLfoLinearVolume | FMLfoExt3FullVolume | FMLfoExt3Mask)) == FMLfoLinearVolume; }
struct FMLevelMacro
{
	enum Mode : uint8 { Sequence, ADSR, LFO };
	std::vector<uint16> values;
	Mode mode = Sequence;
	uint8 loop = 255, release = 255, delay = 0, speed = 1;
	bool instantRelease = false;
};

// Макрос инструмента YM, как у Furnace: каждый тик меняет что-то одно в голосе
// или в чипе. Арпеджио, высота и сброс фазы в виде последовательностей живут
// отдельно (ModSample::fmMacros), здесь — всё остальное.
struct FMMacro
{
	// Макросы канала под номерами Furnace; макросы операторов 1–4 —
	// OperatorBase + оператор * OperatorStep + Operator.
	enum Target : uint8
	{
		Volume = 0, Arpeggio = 1, Noise = 2, LfoWave = 3, Pitch = 4, LfoAMD = 5, LfoPMD = 6, LfoRate = 7,
		Algorithm = 8, Feedback = 9, FMS = 10, AMS = 11, Pan = 12, KeyMask = 15,
		Lfo2AMD = 16, Lfo2PMD = 17, Lfo2Rate = 18, Lfo2Wave = 19,
		OperatorBase = 32, OperatorStep = 32,
	};
	// Последние три — у операторов YM2414 с фиксированной частотой: младшие
	// биты частоты, а у идущих за нотой — своё арпеджио и своя высота.
	enum Operator : uint8 { AM, AR, DR, MULT, RR, SL, TL, DT2, RS, DT, D2R, SSG, OpFnum = 20, OpArpeggio = 21, OpPitch = 22 };

	std::vector<int32> values;
	FMLevelMacro::Mode mode = FMLevelMacro::Sequence;
	uint8 target = 0;
	uint8 loop = 255, release = 255, delay = 0, speed = 1;
	bool instantRelease = false;
	bool relative = false;  // Высота копится от тика к тику

	static constexpr uint8 ForOperator(size_t op, uint8 what) { return static_cast<uint8>(OperatorBase + op * OperatorStep + what); }
	// Сколько значений нужно макросу такого вида.
	static constexpr size_t MinLength(uint8 mode) { return mode == FMLevelMacro::LFO ? 14 : mode == FMLevelMacro::ADSR ? 9 : 1; }
};
struct FMMacroSet
{
	std::vector<FMMacro> macros;
	bool keepLevels = false;  // Смена алгоритма макросом не пересчитывает уровни операторов
};

// Положение в макросе Furnace (macroInt.cpp): общий ход для макроса TL
// третьего канала YM2612 и для макросов инструмента YM.
struct FurnaceMacroState
{
	int32 position = 0;
	uint16 wait = 0;
	uint8 stage = 0;
	bool first = true;

	// Шаг на тик. true — у макроса новое значение. limit — потолок границ ADSR и LFO.
	template<typename TMacro>
	bool Tick(const TMacro &macro, bool released, int32 &value, int32 limit = int32_max)
	{
		const auto &v = macro.values;
		if(macro.mode == FMLevelMacro::Sequence)
		{
			if(released && macro.instantRelease && position < macro.release && macro.release < v.size())
			{
				position = macro.release;
				wait = 0;
			}
		} else if(macro.mode == FMLevelMacro::ADSR && released && stage < 3)
		{
			stage = 3;
			wait = 0;
		}
		if(wait)
		{
			--wait;
			return false;
		}
		const bool start = first;
		first = false;
		wait = start && macro.delay ? macro.delay : macro.speed - 1;
		if(macro.mode == FMLevelMacro::Sequence)
		{
			if(static_cast<size_t>(position) >= v.size())
				return false;
			value = v[position++];
			if(!released && position > macro.release)
				position = macro.loop < macro.release ? macro.loop : macro.release;
			if(static_cast<size_t>(position) == v.size() && macro.loop < v.size() && (macro.loop >= macro.release || macro.release >= v.size()))
				position = macro.loop;
			return true;
		}
		// Furnace's INFO-era macros advance a normalized phase, independent of the value span.
		const int32 low = std::min(static_cast<int32>(v[0]), limit);
		const int32 high = std::min(static_cast<int32>(v[1]), limit);
		const int64 span = std::abs(static_cast<int64>(high) - low) + 1;
		const auto interpolate = [&](int32 phase, int32 range) {
			const int64 offset = phase * span / range;
			value = static_cast<int32>(std::clamp<int64>(low <= high ? low + offset : low - offset, std::min(low, high), std::max(low, high)));
			return true;
		};
		if(macro.mode == FMLevelMacro::ADSR)
		{
			const int32 sustain = std::clamp(static_cast<int32>(v[5]), 0, 255);
			switch(stage)
			{
			case 0:
				position += v[2];
				if(position >= 255)
				{
					position = 255;
					stage = 1;
					wait = static_cast<uint16>(v[3]);
				}
				break;
			case 1:
				position -= v[4];
				if(position <= sustain)
				{
					position = sustain;
					stage = 2;
					wait = static_cast<uint16>(v[6]);
				}
				break;
			case 2:
			case 3:
				position -= v[stage == 2 ? 7 : 8];
				if(position <= 0)
				{
					position = 0;
					stage = 4;
				}
				break;
			default: return false;
			}
			return interpolate(position, 256);
		}

		position = ((start ? v[13] : position) + v[11]) & 1023;
		switch(v[12] & 3)
		{
		case 0: return interpolate((position & 512) ? position ^ 1023 : position, 512);
		case 1: return interpolate(position, 1024);
		case 2: value = (position & 512) ? high : low; return true;
		default: return false;
		}
	}
};
// Выход YM2612 у песни. Обычный — 9 бит без искажений, как у YM3438. У первых
// YM2612 ЦАП отрицательные отсчёты сдвигает вниз, остальные вверх: тихие ноты
// громче и грязнее. У YMF276 ЦАП внешний, 14 бит: тихие ноты чище.
enum class FMDac : uint8 { YM3438 = 0, YM2612 = 1, YMF276 = 2 };

using FMLfo = std::array<uint8, FMLfoFields>;
inline constexpr FMLfo DefaultFMLfo = {0, 0, 0, 0, 0x7F, 0x7F, 0};
inline constexpr OPN2Patch DefaultOPN2Patch = {
  0x20,
  0x01, 32, 0x1F, 0x0C, 0x03, 0x48, 0,
  0x01, 24, 0x1F, 0x0C, 0x04, 0x48, 0,
  0x02, 32, 0x1F, 0x0E, 0x04, 0x48, 0,
  0x01,  8, 0x1F, 0x0A, 0x03, 0x38, 0,
};

OPENMPT_NAMESPACE_END
