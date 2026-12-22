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
#include <memory>
#include <string>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

struct ModSample;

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

// Чем управляет граф. Числа хранятся в файле.
enum class TargetType : uint8
{
	Notes = 0,       // не граф, а ноты
	Removed = 1,     // цель удалили из песни
	Tempo,           // значение 0..1 — от low до high, BPM
	MasterVolume,
	PluginParam,     // index — слот с нуля, param — номер параметра
	PluginVolume,
	PluginPan,
	PluginMix,       // 1 — только обработанный звук
	ChannelVolume,   // index — канал с нуля
	ChannelPan,
	InstrumentVolume,  // index — инструмент (или сэмпл) с единицы
	InstrumentPan,
	InstrumentCutoff,
	InstrumentResonance,
	FMLevel,         // param — оператор с нуля
	Audio,           // не граф: партия — сэмпл index, param — флаги AudioFlags
	TrackVolume,     // index — дорожка таймлайна с нуля
	TrackPan,
	Pattern,         // не граф: партия — паттерн index целиком
};

enum AudioFlags : uint32
{
	AudioFit = 1,      // длина партии в долях — это весь сэмпл: скорость и высота идут за темпом
	AudioStretch = 2,  // высота не зависит от скорости: сэмпл растягивается
	AudioHigh = 4,     // растягивает медленный, но более чёткий алгоритм: считается заранее
};

struct Target
{
	TargetType type = TargetType::Notes;
	uint16 index = 0;
	uint32 param = 0;

	bool operator==(const Target &o) const { return type == o.type && index == o.index && param == o.param; }
	bool operator!=(const Target &o) const { return !(*this == o); }
	bool IsPlugin() const { return type >= TargetType::PluginParam && type <= TargetType::PluginMix; }
	bool IsChannel() const { return type == TargetType::ChannelVolume || type == TargetType::ChannelPan; }
	bool IsInstrument() const { return type >= TargetType::InstrumentVolume && type <= TargetType::FMLevel; }
	bool IsAudio() const { return type == TargetType::Audio; }
	bool IsPattern() const { return type == TargetType::Pattern; }
	bool IsTrack() const { return type == TargetType::TrackVolume || type == TargetType::TrackPan; }
};

// Уровень оператора FM в самом инструменте — ослабление, как в командах 12xx–15xx; -1 — оператора нет.
int FMLevel(const ModSample &sample, uint32 op);
int FMLevelRange(const ModSample &sample);

// Точка графа. curve и hold — про линию от неё до следующей.
struct Point
{
	int32 time = 0;
	float value = 0.0f;  // 0..1
	float curve = 0.0f;  // -1..1: 0 — прямая, больше — медленный старт, меньше — быстрый
	bool hold = false;   // стоять до следующей точки

	bool operator==(const Point &o) const { return time == o.time && value == o.value && curve == o.curve && hold == o.hold; }
};

// Ноты одного инструмента, граф одного параметра или сэмпл. Несколько сегментов могут показывать одну партию.
struct Part
{
	std::string name;  // UTF-8
	INSTRUMENTINDEX instrument = 0;
	int32 length = 4 * TicksPerBeat;
	std::vector<Note> notes;
	Target target;
	std::vector<Point> points;
	float low = 60.0f, high = 240.0f;  // BPM, только у темпа
	float pitch = 0.0f;                // полутоны, только у сэмпла: без растяжения меняет и скорость
	float speed = 1.0f;                // скорость растянутого сэмпла, когда он не подогнан под доли

	bool IsGraph() const { return target.type != TargetType::Notes && target.type != TargetType::Audio && target.type != TargetType::Pattern; }
	bool IsAudio() const { return target.IsAudio(); }
	bool IsPattern() const { return target.IsPattern(); }
	bool FitsBeats() const { return IsAudio() && (target.param & AudioFit); }
	bool KeepsPitch() const { return IsAudio() && (target.param & AudioStretch); }
	// Нужен ли сам алгоритм: со своей скоростью и высотой сэмпл играет как есть.
	bool IsStretched() const { return KeepsPitch() && (FitsBeats() || pitch != 0.0f || speed != 1.0f); }
	bool IsRendered() const { return IsStretched() && (target.param & AudioHigh); }
	// Отсчётов сэмпла за секунду. secondsPerBeat нужен, когда сэмпл идёт за темпом.
	double AudioRate(const ModSample &sample, double secondsPerBeat) const;
	// Значение графа; before — сразу перед этим местом (у скачка оно другое).
	float Value(double time, bool before = false) const;
	static float Shape(double x, float curve);

	bool operator==(const Part &o) const { return name == o.name && instrument == o.instrument && length == o.length && notes == o.notes && target == o.target && points == o.points && low == o.low && high == o.high && pitch == o.pitch && speed == o.speed; }
};

// Наложение сэмплов на одной дорожке: один уходит, другой приходит.
struct Crossfade
{
	const struct Clip *before = nullptr, *after = nullptr;  // с кем
	double in = 0, out = 0;                                 // длина, тики
	bool inLinear = false, outLinear = false;               // та же запись с того же места: складываются отсчёты, а не мощности
};

// Сегмент на дорожке: окно в партию, которая повторяется по своей длине.
struct Clip
{
	uint16 part = 0, track = 0;
	int32 start = 0, length = 0, offset = 0;
	// Только у сэмплов
	uint32 source = 0;               // с какого отсчёта играть
	float volume = 1.0f;             // 0..1
	int32 fadeIn = 0, fadeOut = 0;   // тики

	// Громкость в этом месте с учётом фейдов.
	float Gain(double time, const Crossfade &cross) const;

	bool operator==(const Clip &o) const { return part == o.part && track == o.track && start == o.start && length == o.length && offset == o.offset && source == o.source && volume == o.volume && fadeIn == o.fadeIn && fadeOut == o.fadeOut; }
};

struct Track
{
	std::string name;  // UTF-8
	bool mute = false, solo = false;
	PLUGINDEX plugin = 0;  // первый эффект дорожки: слот с единицы, дальше — по связям слотов

	bool operator==(const Track &o) const { return name == o.name && mute == o.mute && solo == o.solo && plugin == o.plugin; }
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
	bool UsesSample(SAMPLEINDEX sample) const;
	Crossfade CrossfadeOf(const Clip &clip) const;
	// Паттерн-сегмент дорожки в этом месте: последний начавшийся.
	const Clip *PatternAt(size_t track, double time) const;
	// newIndex[старый] = новый номер, 0 — инструмент удалён (его ноты молчат).
	void RemapInstruments(const std::vector<INSTRUMENTINDEX> &newIndex);
	// Меняет цели графов; fn возвращает новый номер или -1, если цели больше нет.
	template<typename Fn>
	void RemapTargets(bool (Target::*kind)() const, Fn fn)
	{
		for(Part &part : parts)
		{
			if(!(part.target.*kind)())
				continue;
			if(const int index = fn(part.target.index); index >= 0)
				part.target.index = static_cast<uint16>(index);
			else
				part.target = {TargetType::Removed};
		}
	}
	// Граф цели в этом месте: последний начавшийся сегмент, после конца он держит последнее значение.
	// Дорожки с Mute не управляют ничем.
	const Clip *GraphAt(const Target &target, double time) const;
	float ClipValue(const Clip &clip, double time, bool before = false) const;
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
	double time = 0;  // секунды от начала песни
};

// Секунды и доли по сыгранным строкам; за концом песни темп последней строки.
double BeatToTime(const std::vector<RowPos> &rows, double beat);
double TimeToBeat(const std::vector<RowPos> &rows, double time);

class Stretcher;
class Render;
class Renderer;

// Сегменты одной записи с одинаковой скоростью и высотой играют из одного готового растяжения.
struct RenderUse
{
	SAMPLEINDEX sample = 0;
	bool fit = false;
	float pitch = 0, speed = 1;
	int32 length = 0;      // доли всей записи, только у fit
	double origin = 0;     // тик, на который попадает начало записи
	bool steady = true;    // темп на всём протяжении один, и место в песне не важно
	bool stale = false;    // песня играет не с тем темпом, на который рассчитано
	std::shared_ptr<Render> render;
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
	bool audio = false;  // сэмпл: чей это сегмент
	uint16 part = 0;
	int32 start = 0;
	uint32 source = 0;
	double place = 0;  // с какого отсчёта начали
	std::shared_ptr<Stretcher> stretch;
};

}  // namespace Timeline

OPENMPT_NAMESPACE_END
