/*
 * Timeline.h
 * ----------
 * Purpose: Song timeline: piano roll parts placed next to the pattern track.
 * Notes  : The pattern track is the order list itself. Positions count beats
 *          as they are played, so speed, breaks and pattern loops are respected.
 * Authors: OpenFMT contributors
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "Snd_defs.h"
#include "modcommand.h"

#include <iosfwd>
#include <string>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace Timeline
{

inline constexpr int32 TicksPerBeat = 960;
inline constexpr uint8 MaxVolume = 128;
inline constexpr double NoPosition = -1e12;  // строка вне основной песни: сегменты молчат
inline constexpr size_t MaxTracks = 256, MaxParts = 65535, MaxClips = 65535, MaxNotes = 1000000;

struct Note
{
	int32 start = 0, length = TicksPerBeat;  // в тиках от начала партии
	uint8 note = NOTE_MIDDLEC;
	uint8 volume = 100;                      // 0..MaxVolume

	bool operator==(const Note &o) const { return start == o.start && length == o.length && note == o.note && volume == o.volume; }
};

// Ноты одного инструмента. Несколько сегментов могут показывать одну партию.
struct Part
{
	std::string name;  // UTF-8
	INSTRUMENTINDEX instrument = 0;
	int32 length = 4 * TicksPerBeat;
	std::vector<Note> notes;

	bool operator==(const Part &o) const { return name == o.name && instrument == o.instrument && length == o.length && notes == o.notes; }
};

// Сегмент на дорожке: окно в партию, которая повторяется по своей длине.
struct Clip
{
	uint16 part = 0, track = 0;
	int32 start = 0, length = 0, offset = 0;

	bool operator==(const Clip &o) const { return part == o.part && track == o.track && start == o.start && length == o.length && offset == o.offset; }
};

struct Track
{
	std::string name;  // UTF-8
	bool mute = false, solo = false;

	bool operator==(const Track &o) const { return name == o.name && mute == o.mute && solo == o.solo; }
};

struct Data
{
	std::vector<Track> tracks;
	std::vector<Part> parts;
	std::vector<Clip> clips;

	bool operator==(const Data &o) const { return tracks == o.tracks && parts == o.parts && clips == o.clips; }
	bool operator!=(const Data &o) const { return !(*this == o); }

	bool Empty() const { return tracks.empty() && parts.empty() && clips.empty(); }
	bool IsAudible(size_t track) const;
	bool UsesInstrument(INSTRUMENTINDEX instr) const;
	// newIndex[старый] = новый номер, 0 — инструмент удалён (его ноты молчат).
	void RemapInstruments(const std::vector<INSTRUMENTINDEX> &newIndex);
	// Убирает партии без сегментов и исправляет недопустимые значения.
	void Normalize();
};

void Write(std::ostream &f, const Data &data);
void Read(std::istream &f, Data &data, const std::size_t size);

// Где на таймлайне звучит каждая сыгранная строка песни.
struct RowPos
{
	double beat = 0;
	ORDERINDEX order = 0;
	ROWINDEX row = 0;
	ROWINDEX rowsPerBeat = 4;
};

// Звучащая нота сегмента.
struct Voice
{
	double end = 0;
	uint32 id = 0;
	CHANNELINDEX channel = 0;
	INSTRUMENTINDEX instrument = 0;
	PLUGINDEX plugin = 0;
	uint16 track = 0;
	uint8 midiNote = NOTE_NONE;
};

}  // namespace Timeline

OPENMPT_NAMESPACE_END
