/*
 * Timeline.cpp
 * ------------
 * Purpose: Song timeline: data, storage and playback of piano roll parts.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "Timeline.h"
#include "Sndfile.h"
#include "OPL.h"
#include "plugins/PlugInterface.h"
#include "mpt/io/io.hpp"
#include "mpt/io/io_stdstream.hpp"
#include "../common/FileReader.h"

#include <cmath>
#include <istream>
#include <limits>
#include <ostream>

OPENMPT_NAMESPACE_BEGIN

namespace Timeline
{

bool Data::IsAudible(size_t track) const
{
	if(track >= tracks.size() || tracks[track].mute)
		return false;
	return tracks[track].solo || std::none_of(tracks.begin(), tracks.end(), [](const Track &t) { return t.solo; });
}


bool Data::UsesInstrument(INSTRUMENTINDEX instr) const
{
	return std::any_of(parts.begin(), parts.end(), [instr](const Part &p) { return p.instrument == instr; });
}


void Data::RemapInstruments(const std::vector<INSTRUMENTINDEX> &newIndex)
{
	for(Part &part : parts)
	{
		if(part.instrument < newIndex.size())
			part.instrument = newIndex[part.instrument];
	}
}


void Data::Normalize()
{
	constexpr int32 maxTime = int32_max / 4;
	if(tracks.size() > MaxTracks)
		tracks.resize(MaxTracks);
	clips.erase(std::remove_if(clips.begin(), clips.end(), [&](const Clip &c)
		{ return c.part >= parts.size() || c.track >= tracks.size() || c.length <= 0 || c.start < 0 || c.start > maxTime || c.length > maxTime; }), clips.end());

	std::vector<bool> used(parts.size(), false);
	for(const Clip &clip : clips)
		used[clip.part] = true;
	std::vector<uint16> remap(parts.size(), 0);
	size_t count = 0;
	for(size_t i = 0; i < parts.size(); i++)
	{
		if(!used[i])
			continue;
		remap[i] = static_cast<uint16>(count);
		if(count != i)
			parts[count] = std::move(parts[i]);
		count++;
	}
	parts.resize(count);

	for(Part &part : parts)
	{
		part.length = std::clamp(part.length, int32(1), maxTime);
		part.notes.erase(std::remove_if(part.notes.begin(), part.notes.end(), [](const Note &n)
			{ return n.start < 0 || n.start > maxTime || n.length <= 0 || n.note < NOTE_MIN || n.note > NOTE_MAX; }), part.notes.end());
		for(Note &note : part.notes)
		{
			note.length = std::min(note.length, maxTime);
			note.volume = std::min(note.volume, MaxVolume);
		}
		std::sort(part.notes.begin(), part.notes.end(), [](const Note &a, const Note &b)
			{ return a.start != b.start ? a.start < b.start : a.note < b.note; });
	}
	for(Clip &clip : clips)
	{
		clip.part = remap[clip.part];
		clip.offset = ((clip.offset % parts[clip.part].length) + parts[clip.part].length) % parts[clip.part].length;
	}
}


// Каждая запись хранит свою длину: новые поля дописываются в конец, а
// старая версия их пропускает.
static void WriteRecord(std::ostream &f, const std::string &record)
{
	mpt::IO::WriteIntLE<uint32>(f, mpt::saturate_cast<uint32>(record.size()));
	mpt::IO::WriteRaw(f, mpt::as_span(record));
}


static void WriteText(std::ostream &f, const std::string &text)
{
	const uint16 length = static_cast<uint16>(std::min(text.size(), size_t(1000)));
	mpt::IO::WriteIntLE<uint16>(f, length);
	mpt::IO::WriteRaw(f, mpt::as_span(text).first(length));
}


void Write(std::ostream &f, const Data &data)
{
	mpt::IO::WriteIntLE<uint16>(f, 1);  // версия
	mpt::IO::WriteIntLE<uint32>(f, static_cast<uint32>(data.tracks.size()));
	mpt::IO::WriteIntLE<uint32>(f, static_cast<uint32>(data.parts.size()));
	mpt::IO::WriteIntLE<uint32>(f, static_cast<uint32>(data.clips.size()));
	for(const Track &track : data.tracks)
	{
		std::ostringstream r;
		mpt::IO::WriteIntLE<uint8>(r, (track.mute ? 1 : 0) | (track.solo ? 2 : 0));
		WriteText(r, track.name);
		WriteRecord(f, r.str());
	}
	for(const Part &part : data.parts)
	{
		std::ostringstream r;
		mpt::IO::WriteIntLE<uint16>(r, part.instrument);
		mpt::IO::WriteIntLE<int32>(r, part.length);
		WriteText(r, part.name);
		mpt::IO::WriteIntLE<uint32>(r, static_cast<uint32>(part.notes.size()));
		mpt::IO::WriteIntLE<uint8>(r, 10);  // байт на ноту
		for(const Note &note : part.notes)
		{
			mpt::IO::WriteIntLE<int32>(r, note.start);
			mpt::IO::WriteIntLE<int32>(r, note.length);
			mpt::IO::WriteIntLE<uint8>(r, note.note);
			mpt::IO::WriteIntLE<uint8>(r, note.volume);
		}
		WriteRecord(f, r.str());
	}
	for(const Clip &clip : data.clips)
	{
		std::ostringstream r;
		mpt::IO::WriteIntLE<uint8>(r, 0);  // вид сегмента: ноты
		mpt::IO::WriteIntLE<uint16>(r, clip.part);
		mpt::IO::WriteIntLE<uint16>(r, clip.track);
		mpt::IO::WriteIntLE<int32>(r, clip.start);
		mpt::IO::WriteIntLE<int32>(r, clip.length);
		mpt::IO::WriteIntLE<int32>(r, clip.offset);
		WriteRecord(f, r.str());
	}
}


static std::string ReadText(FileReader &file)
{
	std::string text;
	const uint16 length = file.ReadUint16LE();
	file.ReadString<mpt::String::maybeNullTerminated>(text, length);
	return text;
}


void Read(std::istream &f, Data &data, const std::size_t size)
{
	data = {};
	// Размер пришёл из файла: в испорченном он бывает любым.
	const auto start = f.tellg();
	f.seekg(0, std::ios::end);
	const auto end = f.tellg();
	f.seekg(start);
	if(!f || end < start)
		return;
	std::string raw(static_cast<size_t>(std::min<uint64>(size, static_cast<uint64>(end - start))), '\0');
	f.read(raw.data(), static_cast<std::streamsize>(size));
	raw.resize(static_cast<size_t>(f.gcount()));
	FileReader file{mpt::byte_cast<mpt::const_byte_span>(mpt::as_span(raw))};
	if(file.ReadUint16LE() != 1)
		return;
	const uint32 tracks = file.ReadUint32LE(), parts = file.ReadUint32LE(), clips = file.ReadUint32LE();
	if(tracks > MaxTracks || parts > MaxParts || clips > MaxClips)
		return;
	for(uint32 i = 0; i < tracks && file.CanRead(4); i++)
	{
		FileReader r = file.ReadChunk(file.ReadUint32LE());
		Track track;
		const uint8 flags = r.ReadUint8();
		track.mute = (flags & 1) != 0;
		track.solo = (flags & 2) != 0;
		track.name = ReadText(r);
		data.tracks.push_back(std::move(track));
	}
	for(uint32 i = 0; i < parts && file.CanRead(4); i++)
	{
		FileReader r = file.ReadChunk(file.ReadUint32LE());
		Part part;
		part.instrument = r.ReadUint16LE();
		part.length = r.ReadInt32LE();
		part.name = ReadText(r);
		const uint32 notes = r.ReadUint32LE();
		const uint8 noteSize = r.ReadUint8();
		if(noteSize >= 10 && notes <= MaxNotes && r.CanRead(static_cast<size_t>(notes) * noteSize))
		{
			part.notes.reserve(notes);
			for(uint32 n = 0; n < notes; n++)
			{
				Note note;
				note.start = r.ReadInt32LE();
				note.length = r.ReadInt32LE();
				note.note = r.ReadUint8();
				note.volume = r.ReadUint8();
				r.Skip(noteSize - 10);
				part.notes.push_back(note);
			}
		}
		data.parts.push_back(std::move(part));
	}
	for(uint32 i = 0; i < clips && file.CanRead(4); i++)
	{
		FileReader r = file.ReadChunk(file.ReadUint32LE());
		if(r.ReadUint8() != 0)
			continue;
		Clip clip;
		clip.part = r.ReadUint16LE();
		clip.track = r.ReadUint16LE();
		clip.start = r.ReadInt32LE();
		clip.length = r.ReadInt32LE();
		clip.offset = r.ReadInt32LE();
		data.clips.push_back(clip);
	}
	data.Normalize();
}

}  // namespace Timeline


void CSoundFile::TimelineNoteOff(const Timeline::Voice &voice)
{
	// Плагину note off нужен всегда, даже если канал уже заняли другой нотой.
	if(voice.plugin && voice.plugin <= MAX_MIXPLUGINS && voice.instrument <= GetNumInstruments() && Instruments[voice.instrument])
	{
		if(IMixPlugin *plugin = m_MixPlugins[voice.plugin - 1].pMixPlugin; plugin)
			plugin->MidiCommand(*Instruments[voice.instrument], static_cast<uint16>(voice.midiNote | IMixPlugin::MIDI_NOTE_OFF), 0, voice.channel);
	}
	ModChannel &chn = m_PlayState.Chn[voice.channel];
	if(chn.timelineVoice != voice.id)
		return;
	chn.timelineVoice = 0;
	chn.lastMidiNoteWithoutArp = NOTE_NONE;
	KeyOff(chn);
	// Сэмпл без петли доигрывает до конца (удары не обрываются по длине ноты),
	// а с петлёй и без затухания иначе звучал бы вечно.
	if(!chn.pModInstrument)
	{
		chn.dwFlags.reset(CHN_LOOP | CHN_PINGPONGFLAG);
	} else if(!chn.pModInstrument->nFadeOut && chn.dwFlags[CHN_LOOP])
	{
		const auto &env = chn.pModInstrument->VolEnv;
		if(!chn.VolEnv.flags[ENV_ENABLED] || env.empty() || env.back().value != 0 || chn.VolEnv.flags[ENV_LOOP])
			chn.nFadeOutVol = 0;
	}
	if(chn.dwFlags[CHN_ADLIB] && m_opl)
		m_opl->NoteOff(voice.channel);
}


void CSoundFile::TimelineNoteOn(const Timeline::Note &note, INSTRUMENTINDEX instr, uint16 track, double end)
{
	const ModInstrument *ins = nullptr;
	if(GetNumInstruments())
	{
		if(instr < 1 || instr > GetNumInstruments() || !Instruments[instr] || Instruments[instr]->dwFlags[INS_MUTE])
			return;
		ins = Instruments[instr];
	} else if(instr < 1 || instr > GetNumSamples() || GetSample(instr).uFlags[CHN_MUTE])
	{
		return;
	}

	// Свободный канал берём с конца: с начала их занимают NNA паттернов.
	CHANNELINDEX channel = CHANNELINDEX_INVALID;
	for(CHANNELINDEX i = static_cast<CHANNELINDEX>(m_PlayState.Chn.size()); i-- > GetNumChannels();)
	{
		const ModChannel &c = m_PlayState.Chn[i];
		if(!c.nLength && !c.timelineVoice && !c.isPreviewNote && (!c.HasMIDIOutput() || c.dwFlags[CHN_KEYOFF | CHN_NOTEFADE] || c.lastMidiNoteWithoutArp == NOTE_NONE))
		{
			channel = i;
			break;
		}
	}
	if(channel == CHANNELINDEX_INVALID)
		channel = GetNNAChannel(CHANNELINDEX_INVALID);
	if(channel == CHANNELINDEX_INVALID || channel < GetNumChannels())
		return;

	ModChannel &chn = m_PlayState.Chn[channel];
	if(chn.timelineVoice)
	{
		// Отобрали канал у другой ноты таймлайна.
		const auto old = std::find_if(m_timelineVoices.begin(), m_timelineVoices.end(), [&](const auto &v) { return v.id == chn.timelineVoice; });
		if(old != m_timelineVoices.end())
		{
			TimelineNoteOff(*old);
			m_timelineVoices.erase(old);
		}
	}
	StopOldNNA(chn, channel);
	chn.Reset(ModChannel::resetTotal, *this, CHANNELINDEX_INVALID, CHN_MUTE);
	chn.nNewNote = chn.nLastNote = note.note;
	chn.nVolume = 256;
	chn.ResetEnvelopes();
	InstrumentChange(m_PlayState, channel, instr);
	chn.nFadeOutVol = 0x10000;
	chn.nMasterChn = 0;
	if(chn.dwFlags[CHN_ADLIB] && chn.pModSample && m_opl)
		m_opl->Patch(channel, *chn.pModSample);
	NoteChange(chn, note.note, false, true, true, channel);
	// Громкость ноты умножает громкость сэмпла по умолчанию.
	chn.nVolume = chn.nVolume * note.volume / Timeline::MaxVolume;
	chn.nnaChannelAge = 0;

	Timeline::Voice voice;
	voice.end = end;
	if(!++m_timelineVoiceId)
		m_timelineVoiceId = 1;
	voice.id = chn.timelineVoice = m_timelineVoiceId;
	voice.channel = channel;
	voice.instrument = instr;
	voice.track = track;
	if(ins && ins->HasValidMIDIChannel() && ins->nMixPlug > 0 && ins->nMixPlug <= MAX_MIXPLUGINS)
	{
		if(IMixPlugin *plugin = m_MixPlugins[ins->nMixPlug - 1].pMixPlugin; plugin)
		{
			voice.plugin = ins->nMixPlug;
			voice.midiNote = ins->NoteMap[note.note - NOTE_MIN];
			plugin->MidiCommand(*ins, voice.midiNote, static_cast<uint16>(note.volume * 256 / Timeline::MaxVolume), channel);
		}
	}
	m_timelineVoices.push_back(voice);
}


void CSoundFile::StopTimelineNotes()
{
	for(const auto &voice : m_timelineVoices)
		TimelineNoteOff(voice);
	m_timelineVoices.clear();
	m_timelineExpected = -1.0;
}


// Один тик: отпускает кончившиеся ноты и начинает те, что попали в него.
void CSoundFile::ProcessTimeline()
{
	constexpr double epsilon = 1e-6;
	if(m_PlayState.m_flags[SONG_PAUSED] || m_timeline.clips.empty() || m_timelineSilent || Order.GetCurrentSequenceIndex() != 0)
	{
		if(!m_timelineVoices.empty())
			StopTimelineNotes();
		m_timelineExpected = -1.0;
		return;
	}
	if(std::isnan(m_PlayState.m_timelinePos))
	{
		// Песня перескочила (повтор, очередь порядка): узнаём место прогоном.
		const auto target = GetLength(eNoAdjust, GetLengthTarget(m_PlayState.m_nCurrentOrder, m_PlayState.m_nRow)).back();
		m_PlayState.m_timelinePos = target.targetReached ? target.beats : Timeline::NoPosition;
		if(target.targetReached)
			m_PlayState.m_timelinePos += static_cast<double>(m_PlayState.m_nTickCount) / (std::max(m_PlayState.m_nCurrentRowsPerBeat, ROWINDEX(1)) * m_PlayState.TicksOnRow());
		m_PlayState.m_timelinePatternPos = target.targetReached ? target.patternBeats : Timeline::NoPosition;
	}
	const double now = m_PlayState.m_timelinePos;
	const ROWINDEX rowsPerBeat = m_PlayState.m_nCurrentRowsPerBeat ? m_PlayState.m_nCurrentRowsPerBeat : DEFAULT_ROWS_PER_BEAT;
	const double next = now + 1.0 / (rowsPerBeat * std::max(m_PlayState.TicksOnRow(), uint32(1)));

	const bool jumped = std::abs(now - m_timelineExpected) > epsilon;
	if(jumped)
		StopTimelineNotes();
	m_timelineExpected = next;

	for(size_t i = 0; i < m_timelineVoices.size();)
	{
		if(m_timelineVoices[i].end < next - epsilon || !m_timeline.IsAudible(m_timelineVoices[i].track))
		{
			TimelineNoteOff(m_timelineVoices[i]);
			m_timelineVoices.erase(m_timelineVoices.begin() + i);
		} else
		{
			i++;
		}
	}
	if(now < -epsilon)
		return;

	constexpr double beat = Timeline::TicksPerBeat;
	const double from = now * beat, to = next * beat, margin = epsilon * beat;
	for(const auto &clip : m_timeline.clips)
	{
		const double clipEnd = static_cast<double>(clip.start) + clip.length;
		if(clip.start >= to - margin || clipEnd <= from + margin || !m_timeline.IsAudible(clip.track))
			continue;
		const auto &part = m_timeline.parts[clip.part];
		const double origin = static_cast<double>(clip.start) - clip.offset;
		const int64 lastLoop = static_cast<int64>(std::floor((to - origin) / part.length));
		int64 firstLoop = std::max(int64(0), static_cast<int64>(std::floor((from - margin - origin) / part.length)));
		if(jumped && firstLoop > 0)
		{
			// Длинная нота могла начаться в прошлых повторах партии.
			int32 longest = 0;
			for(const auto &note : part.notes)
				longest = std::max(longest, note.length);
			firstLoop = std::max(int64(0), firstLoop - longest / part.length - 1);
		}
		for(int64 loop = firstLoop; loop <= lastLoop; loop++)
		{
			const double base = origin + static_cast<double>(loop) * part.length;
			for(const auto &note : part.notes)
			{
				if(note.start >= part.length)
					break;
				const double start = base + note.start;
				if(start >= to - margin)
					break;
				const double end = std::min(start + note.length, clipEnd);
				if(start < clip.start - margin || start >= clipEnd - margin)
					continue;
				// После перехода играют и ноты, которые уже должны звучать.
				if(start >= from - margin || (jumped && end > from + margin))
					TimelineNoteOn(note, part.instrument, clip.track, end / beat);
			}
		}
	}
}


OPENMPT_NAMESPACE_END
