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

#include <algorithm>
#include <atomic>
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

// Усы точки, как у пера в редакторах кривых: откуда линия приходит и куда уходит. Отсчитываются от самой точки: тики и единицы значения.
struct Pen
{
	float inTime = 0.0f, inValue = 0.0f;    // влево, время не больше нуля
	float outTime = 0.0f, outValue = 0.0f;  // вправо, время не меньше нуля
	bool on = false;                        // иначе усы считаются сами или их нет

	bool HasIn() const { return inTime != 0.0f || inValue != 0.0f; }
	bool HasOut() const { return outTime != 0.0f || outValue != 0.0f; }
	void Scale(double time, double value);
	bool operator==(const Pen &o) const { return on == o.on && (!on || (inTime == o.inTime && inValue == o.inValue && outTime == o.outTime && outValue == o.outValue)); }
};

// Точка кривой высоты: время от начала ноты, полутоны от её высоты.
struct Bend
{
	int32 time = 0;
	float value = 0.0f;  // -MaxBend..MaxBend
	float curve = 0.0f;  // как у точки графа
	// До следующей точки — плавно, без изломов. В файле вместо curve стоит NaN: старые сборки читают его как прямую.
	bool smooth = false;
	Pen pen;

	bool operator==(const Bend &o) const { return time == o.time && value == o.value && curve == o.curve && smooth == o.smooth && pen == o.pen; }
};

enum class Slide : uint8
{
	None = 0,
	Glide,   // нота начинается заново, но подъезжает с высоты предыдущей
	Legato,  // предыдущая нота продолжает звучать и переезжает на эту высоту
};

// Чем нота кончается.
enum class Ending : uint8
{
	Off = 0,  // клавиша отпущена: у инструмента играет отпускание
	Fade,     // только затухание инструмента (Note Fade)
	Cut,      // сразу тишина
};

inline constexpr float MaxBend = 60.0f;
inline constexpr size_t MaxBends = 1000;
inline constexpr size_t MaxCommands = 1000;

// Команда паттерна, у которой нет своего поля в ноте: параметры голоса чипа, начало сэмпла.
struct Command
{
	int32 time = Setup;  // тики от начала ноты
	uint8 command = 0;   // EffectCommand
	uint16 param = 0;
	bool IsShift() const;  // громкость или панорама внутри ноты

	// Настройка голоса, пока он ещё не зазвучал. Нота, которая продолжает звук прошлой, её не повторяет.
	static constexpr int32 Setup = -1;
	bool operator==(const Command &o) const { return time == o.time && command == o.command && param == o.param; }
};

struct Note
{
	int32 start = 0, length = TicksPerBeat;  // в тиках от начала партии
	uint8 note = NOTE_MIDDLEC;
	uint8 volume = 100;                      // 0..MaxVolume
	int8 pan = 0;                            // -64..64, 0 — как у инструмента
	int16 fine = 0;                          // центы
	uint16 instrument = 0;                   // 0 — инструмент партии
	Slide slide = Slide::None;
	int32 glide = TicksPerBeat / 4;          // сколько длится переезд
	uint16 vibrato = 0;                      // глубина, центы
	uint8 vibratoSpeed = 55;                 // десятые доли герца
	int32 vibratoDelay = 0;                  // тики
	int8 arp1 = 0, arp2 = 0;                 // полутоны; оба ноля — без арпеджио
	uint8 arpSpeed = 1;                      // тиков песни на шаг
	Ending ending = Ending::Off;
	uint8 line = 0;                          // голос внутри партии: слайд и легато идут от прошлой ноты того же голоса; 0 — любого
	std::vector<Bend> bend;
	std::vector<Command> commands;           // по времени; CMD_VOLUME8 — доля громкости ноты с этого места, 256 — вся; CMD_VOLUME — громкость канала при полной громкости ноты вместо громкости сэмпла

	bool operator==(const Note &o) const
	{
		return start == o.start && length == o.length && note == o.note && volume == o.volume && IsLike(o);
	}
	// То же звучание, без учёта места, высоты и громкости.
	bool IsLike(const Note &o) const
	{
		return pan == o.pan && fine == o.fine && instrument == o.instrument && slide == o.slide && glide == o.glide && vibrato == o.vibrato && vibratoSpeed == o.vibratoSpeed
			&& vibratoDelay == o.vibratoDelay && arp1 == o.arp1 && arp2 == o.arp2 && arpSpeed == o.arpSpeed && ending == o.ending && line == o.line && bend == o.bend && commands == o.commands;
	}
	bool IsPlain() const { return IsLike(Note{}); }
	bool HasArp() const { return arp1 != 0 || arp2 != 0; }
	// Кривая высоты в этом месте, полутоны.
	float BendAt(double time) const;
	// Плавная кривая или прямые между точками. Плавная теряет короткие полки между строками слайда.
	void SmoothBend(bool on);
	// Слайд из паттерна, прерывистый из-за строк, — в одну линию.
	void TidySlides();
	// Точки дальше конца ноты ведут высоту её затухания.
	bool HasShifts() const { return std::any_of(commands.begin(), commands.end(), [](const Command &c) { return c.IsShift(); }); }
	bool HasTail() const { return !bend.empty() && bend.back().time > length; }
	int32 PitchEnd() const { return HasTail() ? bend.back().time : length; }
	std::vector<Bend> CutBend(int32 from, int32 to) const;  // кусок кривой, время — от его начала
	Note Piece(int32 from, int32 to) const;                  // кусок ноты со своей частью кривой и команд
	void Stretch(double factor);                              // всё, что внутри ноты: длина, кривая, команды, переезд
	bool HasSmoothBend() const { return !bend.empty() && std::all_of(bend.begin(), bend.end(), [](const Bend &b) { return b.smooth && !b.pen.on; }); }
	// Сдвиг высоты в центах. keepNote: подстройка не переходит в соседнюю ноту (у барабана нота — это его строка).
	// false — такой высоты нет, нота не изменилась.
	bool Transpose(int cents, bool keepNote = false);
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
	FMVibrato,       // LFO инструмента FM: глубина вибрато, тремоло и скорость
	FMTremolo,
	FMLfoSpeed,
};

enum AudioFlags : uint32
{
	AudioFit = 1,      // длина партии в долях — это весь сэмпл: скорость и высота идут за темпом
	AudioStretch = 2,  // высота не зависит от скорости: сэмпл растягивается
	AudioHigh = 4,     // растягивает медленный, но более чёткий алгоритм: считается заранее
	AudioSmooth = 8,   // то же, но ровный: без провалов и грязи, атаки мягче
	AudioMethods = AudioHigh | AudioSmooth,
	AudioReverse = 16,  // задом наперёд: место в записи отсчитывается от её конца
};

// Target::param у партии с нотами
enum NoteFlags : uint32
{
	NotesExact = 1,  // ноты сэмплов начинаются на своём отсчёте, а не на ближайшем тике: так играет разрезанная запись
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
	bool IsLfo() const { return type >= TargetType::FMVibrato && type <= TargetType::FMLfoSpeed; }
	bool IsInstrument() const { return (type >= TargetType::InstrumentVolume && type <= TargetType::FMLevel) || IsLfo(); }
	bool IsVoice() const { return (type >= TargetType::InstrumentCutoff && type <= TargetType::FMLevel) || IsLfo(); }  // меняет сам голос, а не микшер
	bool IsAudio() const { return type == TargetType::Audio; }
	bool IsPattern() const { return type == TargetType::Pattern; }
	bool IsTrack() const { return type == TargetType::TrackVolume || type == TargetType::TrackPan; }
};

// Уровень оператора FM в самом инструменте — ослабление, как в командах 12xx–15xx; -1 — оператора нет.
int FMLevel(const ModSample &sample, uint32 op);
int FMLevelRange(const ModSample &sample);

// LFO инструмента: value — как задано в нём самом, меньше нуля — такого нет. У своего синтезатора это
// центы, децибелы и герцы, у чипов — их же ступени (steps).
struct FMLfoParam { double value = -1, high = 0; bool steps = false; };
FMLfoParam FMLfoOf(const ModSample &sample, TargetType type);

// Точка графа. curve и hold — про линию от неё до следующей.
struct Point
{
	int32 time = 0;
	float value = 0.0f;  // 0..1
	float curve = 0.0f;  // -1..1: 0 — прямая, больше — медленный старт, меньше — быстрый
	bool hold = false;   // стоять до следующей точки
	bool smooth = false; // до следующей точки — плавно, как у кривой высоты; старые сборки читают как прямую
	Pen pen;

	bool operator==(const Point &o) const { return time == o.time && value == o.value && curve == o.curve && hold == o.hold && smooth == o.smooth && pen == o.pen; }
};

// Общее для графов и кривых высоты; line — точки по времени.
// Усы точки: заданные, а у плавной линии — те, по которым она идёт сама. automatic — какими они были бы у плавной.
template<typename T> Pen PenOf(const std::vector<T> &line, size_t index, bool automatic = false);
// Идёт ли отрезок по усам, а не по прямой, изгибу или плавной линии.
template<typename T> bool IsPenned(const T &a, const T &b);
// Новая точка на самой линии между точками index и index + 1: линия не меняется.
template<typename T> void InsertOnLine(std::vector<T> &line, size_t index, int32 time);
enum class Pull { Both, Turn, One };  // второй ус: такой же в другую сторону; поворачивается, если точка была гладкой; не меняется
// Тянет ус точки в (time, value) от неё. aspect — во сколько раз тик на экране длиннее единицы значения.
template<typename T> void PullPen(std::vector<T> &line, size_t index, bool out, double time, double value, Pull pull, double aspect, float low, float high);
// Значение стоит от from до to, остальная линия не меняется. to = int32_max — до конца.
void HoldValue(std::vector<Point> &line, int32 from, int32 to, float value);
// Выгибает отрезок, сдвигая усы на обоих концах: середина уходит примерно на value.
void BendLine(std::vector<Point> &line, size_t index, float value);


// Ноты одного инструмента, граф одного параметра или сэмпл. Несколько сегментов могут показывать одну партию.
// Строка вида для барабанов: чем и какой нотой играет удар.
struct DrumRow
{
	INSTRUMENTINDEX instrument = 0;
	uint8 note = NOTE_MIDDLEC;

	bool operator==(const DrumRow &o) const { return instrument == o.instrument && note == o.note; }
	bool operator!=(const DrumRow &o) const { return !(*this == o); }
};

struct Part
{
	std::string name;  // UTF-8
	INSTRUMENTINDEX instrument = 0;
	int32 length = 4 * TicksPerBeat;
	std::vector<Note> notes;
	Target target;
	std::vector<Point> points;
	std::vector<DrumRow> drums;        // не пусто — партия открывается барабанными строками, здесь есть каждая её нота
	// Строки под клавишами пианино. Без ноты — сэмпл партии: строка выбирает, чем сыграна мелодия.
	// С нотой — удар: ноты этого инструмента стоят в строке, а не на клавишах.
	std::vector<DrumRow> strip;
	float low = 60.0f, high = 240.0f;  // BPM, только у темпа
	float pitch = 0.0f;                // полутоны, только у сэмпла: без растяжения меняет и скорость
	float speed = 1.0f;                // скорость растянутого сэмпла, когда он не подогнан под доли

	bool IsGraph() const { return target.type != TargetType::Notes && target.type != TargetType::Audio && target.type != TargetType::Pattern; }
	bool IsAudio() const { return target.IsAudio(); }
	bool IsPattern() const { return target.IsPattern(); }
	bool IsExact() const { return target.type == TargetType::Notes && (target.param & NotesExact); }
	bool FitsBeats() const { return IsAudio() && (target.param & AudioFit); }
	bool KeepsPitch() const { return IsAudio() && (target.param & AudioStretch); }
	// Нужен ли сам алгоритм: со своей скоростью и высотой сэмпл играет как есть.
	bool IsStretched() const { return KeepsPitch() && (FitsBeats() || pitch != 0.0f || speed != 1.0f); }
	bool IsRendered() const { return IsStretched() && (target.param & AudioMethods); }
	bool IsSmooth() const { return (target.param & AudioMethods) == AudioSmooth; }
	bool IsReversed() const { return IsAudio() && (target.param & AudioReverse); }
	// Отсчётов сэмпла за секунду. secondsPerBeat нужен, когда сэмпл идёт за темпом.
	double AudioRate(const ModSample &sample, double secondsPerBeat) const;
	DrumRow RowOf(const Note &note) const { return {InstrumentOf(note), note.note}; }
	void SetRow(Note &note, const DrumRow &row) const { note.note = row.note; note.instrument = row.instrument == instrument ? INSTRUMENTINDEX(0) : row.instrument; }
	void CompleteDrums();
	void CompleteStrip();
	// Что показать: своё или, если ничего не задано, все инструменты партии, когда их несколько.
	std::vector<DrumRow> StripRows() const;
	std::vector<DrumRow> AutoStrip() const;
	static bool IsHit(const std::vector<DrumRow> &rows, INSTRUMENTINDEX instr) { return std::any_of(rows.begin(), rows.end(), [instr](const DrumRow &row) { return row.instrument == instr && row.note != NOTE_NONE; }); }
	void ReplaceInstrument(INSTRUMENTINDEX instr);  // инструмент партии, вместе со строками
	INSTRUMENTINDEX InstrumentOf(const Note &note) const { return note.instrument ? static_cast<INSTRUMENTINDEX>(note.instrument) : instrument; }
	bool UsesInstrument(INSTRUMENTINDEX instr) const;
	// С какой ноты переезжает эта: последняя перед ней на том же инструменте, у аккорда — соответствующая по высоте. -1 — такой нет.
	int Previous(size_t index) const;
	// Значение графа; before — сразу перед этим местом (у скачка оно другое).
	float Value(double time, bool before = false) const;
	// Заменяет граф на протяжении line, остальное остаётся как было.
	void Overwrite(const std::vector<Point> &line);
	static float Shape(double x, float curve);

	bool operator==(const Part &o) const { return name == o.name && instrument == o.instrument && length == o.length && notes == o.notes && target == o.target && points == o.points && drums == o.drums && strip == o.strip && low == o.low && high == o.high && pitch == o.pitch && speed == o.speed; }
};

// Наложение сэмплов на одной дорожке: один уходит, другой приходит.
struct Crossfade
{
	const struct Clip *before = nullptr, *after = nullptr;  // с кем
	double in = 0, out = 0;                                 // длина, тики
	bool inLinear = false, outLinear = false;               // та же запись с того же места: складываются отсчёты, а не мощности
};

// Форма нарастания; спад — она же задом наперёд.
enum class FadeShape : uint8
{
	Auto,    // свой фейд — прямая, наложение — по тому, что наложено
	Linear,
	Fast,
	Slow,
	Smooth,
	Sharp,
	Count
};

double FadeCurve(double x, FadeShape shape);

inline constexpr size_t MaxTakes = 32;
inline constexpr float MaxBoost = 1000.0f;

// Сегмент на дорожке: окно в партию, которая повторяется по своей длине.
struct Clip
{
	uint16 part = 0, track = 0;
	int32 start = 0, length = 0, offset = 0;
	// Только у сэмплов
	uint32 source = 0;               // с какого отсчёта играть
	float volume = 1.0f;             // 0..1
	float boost = 1.0f;              // нормализация: во сколько раз громче самой записи, 1..MaxBoost
	int32 fadeIn = 0, fadeOut = 0;   // тики
	FadeShape inShape = FadeShape::Auto, outShape = FadeShape::Auto;  // и у фейда, и у наложения на этом краю
	uint16 group = 0;                // сегменты одной группы редактор выделяет вместе; 0 — сам по себе
	std::vector<uint16> takes;       // дубли: партии, из которых звучит одна; пусто — вариант единственный
	uint8 take = 0;                  // какая из них part
	bool mute = false;               // у любого вида: сегмент стоит на месте, но не звучит и ничем не управляет

	// Громкость в этом месте с учётом фейдов.
	float Gain(double time, const Crossfade &cross) const;

	bool operator==(const Clip &o) const { return part == o.part && track == o.track && start == o.start && length == o.length && offset == o.offset && source == o.source && volume == o.volume && boost == o.boost && fadeIn == o.fadeIn && fadeOut == o.fadeOut && inShape == o.inShape && outShape == o.outShape && group == o.group && takes == o.takes && take == o.take && mute == o.mute; }
};

struct Track
{
	// Своя у каждой новой дорожки, у копий в отмене — та же: по ней дорожку узнают после перестановки. В файл не пишется.
	static uint32 NewID() { static std::atomic<uint32> last{0}; return ++last; }
	uint32 id = NewID();
	std::string name;  // UTF-8
	bool mute = false, solo = false;
	PLUGINDEX plugin = 0;  // первый эффект дорожки: слот с единицы, дальше — по связям слотов
	float volume = 1.0f;   // 0..MaxTrackVolume
	float pan = 0.0f;      // -1..1
	uint32 color = 0;      // 0x01BBGGRR; 0 — у сегментов цвет их инструментов
	bool nested = false;   // лежит в папке: ближайшей невложенной дорожке выше
	bool folded = false;   // папка свёрнута; это лишь вид, правкой не считается
	uint16 height = 100;   // высота на экране, проценты от общей; тоже лишь вид

	bool operator==(const Track &o) const { return color == o.color && nested == o.nested && name == o.name && mute == o.mute && solo == o.solo && plugin == o.plugin && volume == o.volume && pan == o.pan; }
};

inline constexpr float MaxTrackVolume = 2.0f;
inline constexpr uint16 MinTrackHeight = 10, MaxTrackHeight = 1500;

// Песня без паттернов: порядок из пустых паттернов строится сам, по длине таймлайна.
struct Song
{
	bool free = false;
	int32 end = 0;    // тики; 0 — по последнему сегменту, до целого такта
	int32 loop = 0;   // куда возвращается песня, тики
	uint16 scale = 0;  // тональность: 12 бит ступеней от тоники, старшие 4 — тоника от до; 0 — не задана
	std::vector<PATTERNINDEX> order;  // прежний порядок: в файл не пишется, нужен отмене
	std::vector<bool> muted;          // и его заглушённые места
	ORDERINDEX restart = 0;
	int32 volume = -1, volumeBefore = -1;  // общая громкость песни без паттернов и прежняя — тоже для отмены

	bool operator==(const Song &o) const { return free == o.free && end == o.end && loop == o.loop && scale == o.scale && order == o.order && restart == o.restart && volume == o.volume && volumeBefore == o.volumeBefore; }
};

// Метка на линейке: место в песне и его имя.
struct Marker
{
	int32 time = 0;    // тики
	std::string name;  // UTF-8, бывает пустым

	bool operator==(const Marker &o) const { return time == o.time && name == o.name; }
};

inline constexpr size_t MaxMarkers = 1000;

// Участок, который редактор играет по кругу. Живёт, пока песня открыта: ни файл, ни экспорт, ни отмена о нём не знают.
struct Region
{
	int32 from = 0, to = 0;  // тики; to <= from — участка нет
	bool on = false;
	// Где он в песне: строка, с которой песня продолжается, и его границы в долях. INVALID — играть нечего.
	ORDERINDEX order = ORDERINDEX_INVALID;
	ROWINDEX row = 0;
	double start = 0, end = 0;

	bool Exists() const { return to > from; }
	bool IsPlayable() const { return on && order != ORDERINDEX_INVALID && end > start; }
};

struct Data
{
	std::vector<Track> tracks;
	std::vector<Part> parts;
	std::vector<Clip> clips;
	std::vector<Marker> markers;  // по порядку
	Song song;

	bool operator==(const Data &o) const { return tracks == o.tracks && parts == o.parts && clips == o.clips && markers == o.markers && song == o.song; }
	bool operator!=(const Data &o) const { return !(*this == o); }

	bool Empty() const { return tracks.empty() && parts.empty() && clips.empty() && markers.empty() && !song.free; }
	bool IsAudible(size_t track) const;
	// Папка дорожки или -1.
	int Folder(size_t track) const;
	bool IsFolder(size_t track) const { return track + 1 < tracks.size() && !tracks[track].nested && tracks[track + 1].nested; }
	// Конец папки вместе с вложенными дорожками; у обычной дорожки — следующая за ней.
	size_t GroupEnd(size_t track) const;
	bool IsMuted(size_t track) const;
	bool IsHidden(size_t track) const { const int folder = Folder(track); return folder >= 0 && tracks[folder].folded; }
	// Сама ли это дорожка или её папка.
	bool IsWithin(size_t track, size_t outer) const { return track == outer || (track < tracks.size() && Folder(track) == static_cast<int>(outer)); }
	// Громкость и панорама вместе с папкой.
	std::pair<float, float> Gain(size_t track) const;
	// Первый эффект, в который идёт звук дорожки: свой или папки.
	PLUGINDEX EffectStart(size_t track) const;
	// Новый порядок дорожек: на каком месте какая из прежних.
	void ReorderTracks(const std::vector<int> &order);
	void InsertTracks(size_t at, const std::vector<Track> &added);
	bool UsesInstrument(INSTRUMENTINDEX instr) const;
	// Конец последнего звучащего сегмента, тики.
	int32 LastEnd() const;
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
	// Записывает движение в граф цели; time точек — тики песни. Графа нет — он появляется с начала песни, до движения в нём before.
	void RecordGraph(const Target &target, float before, std::vector<Point> line, int32 bar);
	// Граф начинается не с начала песни — до него ставит сегмент с этим значением.
	void CoverStart(const Target &target, float value);
	uint16 NewGroup() const;
	// Копии — сегменты с этого номера — становятся своими группами.
	void Regroup(size_t from);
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
	int32 volume = -1, volumeEnd = -1;  // общая громкость в начале и в конце строки, 0..256; -1 — не считалась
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
	bool smooth = false;   // алгоритм
	bool reverse = false;
	float pitch = 0, speed = 1;
	int32 length = 0;      // доли всей записи, только у fit
	double origin = 0;     // тик, на который попадает начало записи
	bool steady = true;    // темп на всём протяжении один, и место в песне не важно
	bool stale = false;    // песня играет не с тем темпом, на который рассчитано
	std::shared_ptr<Render> render;
};

// Как голос читает запись.
enum class Reading : uint8
{
	Direct,     // прямо из сэмпла
	Window,     // через буфер на один тик: задом наперёд или громче
	Stretched,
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
	Reading reading = Reading::Direct;
	bool reverse = false;
	float boost = 1.0f;
	// Нота: высота считается на каждом тике от той, с которой начался звук канала.
	Note expression;
	double begin = 0;     // начало, тики таймлайна
	size_t commands = 0;  // сколько команд ноты уже выполнено
	uint8 base = 0;       // нота, на которой начался звук
	float from = 0.0f;    // откуда едет, полутоны от expression.note
	int level = 256;      // громкость канала при полной громкости ноты
	int share = 256;      // CMD_VOLUME8: какая доля громкости ноты звучит сейчас
	double phase = 0;     // вибрато, периоды
	uint32 ticks = 0;
	int32 bent = -1;      // последнее значение колеса у плагина
	std::shared_ptr<Stretcher> stretch;
};

}  // namespace Timeline

OPENMPT_NAMESPACE_END
