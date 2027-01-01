/*
 * TimelineWnd.h
 * -------------
 * Purpose: The timeline (Timeline tab of a song): the pattern track, piano roll segments and their note editor.
 * Authors: OpenFMT contributors
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "../soundlib/ModSample.h"
#include "../soundlib/Timeline.h"
#include "PluginChainCtrl.h"
#include "SmoothWave.h"

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <thread>
#include <unordered_map>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

class CModDoc;

class CTimelineWnd : public CWnd
{
	friend class CModTree;  // инструменты песни в боковой панели
public:
	explicit CTimelineWnd(CModDoc &doc) : m_doc{doc} { }
	bool Open(CWnd &parent);
	// Общие с другими окнами цвет инструмента или сэмпла и загрузка записи в свободный слот:
	// 0 — не вышло, без окна report об этом молчит.
	static COLORREF Color(INSTRUMENTINDEX ins);
	static SAMPLEINDEX LoadSample(CModDoc &doc, const mpt::PathString &path, CWnd *report);
	// Вкладку закрыли: запись, предпрослушивание и нажатые клавиши отпускаются.
	void TabHidden();
	void TabShown();
	bool PlayFromCursor();  // песню могли менять на других вкладках
	void EditCommand(UINT id);  // команды меню «Правка»
	void ShowEditorTab(bool on);  // выбрали вкладку редактора или дорожек
	// Песня изменилась: пересчитать длины кубиков (не сразу, чтобы не мешать вводу).
	void SongChanged();
	void SamplesChanged() { m_peaks.clear(); Redraw(); }

protected:
	enum class Drag { None, Pan, PanEditor, Split, Seek, ClipMove, ClipStretch, ClipRight, ClipLeft, ClipFadeIn, ClipFadeOut, ClipSelect, NoteMove, NoteRight, NoteErase, NoteSelect, Volume, Keys, PointMove, PointCurve, PointPen, BendPen, PointScale, NoteScale, PointErase, PointSelect, PointDraw, FadeIn, FadeOut, ClipVolume, Block, Palette, TrackVolume, TrackPan, TrackFlag, TrackMove, Bend, BendErase, StripPaint, StripName, LaneReset, LaneSplit, SongEnd, SongLoop, LoopNew, LoopFrom, LoopTo, LoopMove, MarkMove, ClipSlip, ClipLevel, Overview, OverviewFrom, OverviewTo, SeekNote, Scroll, Zoom, TrackHeight, PartEnd, BendMove, BendSelect, Bars, BarsReset };
	enum class Lane { Volume, Pan, Fine, Glide, Vibrato, VibratoSpeed, Count };  // полоса под нотами
	enum class TrackPart { None, Fold, Name, Effects, Mute, Solo, Volume, Level, Pan };
	enum ToolID { ToolPlay = 1, ToolStop, ToolTime, ToolFollow, ToolSnap, ToolTempo, ToolBar, ToolInstruments, ToolPatterns, ToolHelp, ToolSlide, ToolPitch, ToolNote, ToolGhosts, ToolKeys, ToolRecord, ToolDrums, ToolLoop, ToolMarks, ToolRuler, ToolRipple, ToolOverview, ToolStrip, ToolFull, ToolNoteRuler, ToolZoom, ToolVolume, ToolPan, ToolScale, ToolTrack, ToolMute, ToolSolo };
	struct Tool
	{
		int id = 0;
		CRect rect;
		CString text, hint;
		bool on = false, enabled = true, menu = false;
	};
	// Кубик паттерна: ширина — сколько он звучит на самом деле.
	struct Block
	{
		ORDERINDEX order = 0;
		double start = 0, end = 0;
	};

	CModDoc &m_doc;
	PluginChainCtrl m_effects;
	int m_effectsTrack = -1;
	CString m_effectsNote;
	bool m_effectsMove = false;  // щелчок по подписи переносит эффекты после синтов

	std::vector<Timeline::RowPos> m_rows;
	std::vector<Block> m_blocks;
	double m_songEnd = 0;      // в долях
	double m_loopTo = -1;      // куда возвращается песня, -1 — просто конец
	int m_rebuildIn = 0;
	uint32 m_renderState = 0;

	// Вид
	double m_pxPerBeat = 24, m_notePxPerBeat = 96;
	double m_notePxKept = 0;   // масштаб нот, пока в редакторе сэмпл или паттерн
	bool m_fitEditor = false;  // окно ещё без размера: подогнать, когда появится
	int m_scrollX = 0, m_scrollY = 0, m_noteScrollX = 0, m_noteScrollY = -1;
	bool m_editor = false;     // редактор под дорожками; закрыт — только во всё окно
	int m_split = -1;          // высота верхней части
	int m_mouseMark = -1, m_mouseEditor = 0;
	double m_trackHeight = 50, m_keyHeight = 14, m_drumHeight = 20;  // до масштаба экрана
	int32 m_snap = 0;          // тики; 0 — строка паттерна, 1 — свободно
	bool m_magnet = true;      // края сегментов, метки и курсор притягивают
	bool m_keepPatterns = false;  // полосу паттернов вернули сами: пустая она больше не прячется
	bool m_ripple = false;     // правка сегмента двигает всё, что стоит на дорожке за ним
	std::set<size_t> Followers(const std::set<size_t> &edited) const;
	void Ripple(Timeline::Data &data, const std::set<size_t> &edited, bool byStart) const;
	int32 m_stuck = -1;        // к чему прилипло то, что тянут, тики; -1 — ни к чему
	bool m_follow = true;
	double m_cursor = -1, m_playFrom = 0;  // доли; m_playFrom — место начала игры
	bool m_playing = false;
	bool m_followNotes = true;  // редактор едет за курсором, пока его не прокрутили руками
	int64 m_seekPass = 0, m_shownPass = 0;  // какой повтор партии открыт: пока тянут курсор и на линейке
	std::vector<Timeline::DrumRow> m_strip;    // строки ударов
	std::vector<INSTRUMENTINDEX> m_voices;     // сэмплы, которыми играют клавиши
	std::vector<Timeline::Note> m_painted;     // ноты, по которым провели, какими они были
	CPoint m_paintLast;
	bool m_paintMoved = false;
	std::vector<Timeline::Note> m_notesHeld;   // выделенное до щелчка с Ctrl
	bool m_selecting = false;                  // рамка выделения уже растянута
	int m_stripScroll = 0;
	bool m_stripDrag = false;                // взялись внутри строк
	int m_hoverRow = -1;        // клавиша напротив мыши
	int m_hoverTrack = -1;      // чей ползунок под мышью
	CPoint m_mouse;
	// Ползунок, который тянут: место без округления и последняя точка мыши.
	double m_fader = 0;
	int m_faderX = 0;
	uint64 m_faderWheeled = 0, m_wheelScrolled = 0;
	// Подсказка у кнопки и в строке состояния.
	uint64 m_hoverSince = 0;
	int m_tip = 0;
	CString m_hintShown;
	CFont m_clockFont;
	int m_clockFontFor = 0;
	bool m_scrollNotes = false;  // чью полосу прокрутки тянут
	// Редактор во всё окно и то, что вернётся при выходе.
	TrackPart m_flag = TrackPart::None;  // M или S протягивают по дорожкам
	bool m_flagOn = false;
	int m_flagY = 0;
	std::set<size_t> m_flagged;
	bool m_full = false;
	bool m_fullTab = false;  // редактор открывали во всё окно: у него есть вкладка
	int m_tabState = -1;     // что уже показывают вкладки
	double m_fullPx = 0, m_fullKey = 0;
	ULONGLONG m_fullChanged = 0;
	double m_overviewEnd = 0, m_overviewFrom = 0, m_overviewTo = 0;  // пока тянут обзорную полосу
	bool m_overviewShown = true;
	int m_overviewCursor = 0;  // где в ней нарисован курсор
	ULONGLONG m_overviewDrawn = 0;
	uint64 m_autoScrolled = 0;

	// Волна: минимум и максимум по блокам отсчётов.
	struct Peaks
	{
		const void *data = nullptr;
		SmpLength length = 0;
		std::vector<std::pair<float, float>> blocks;
	};
	mutable std::map<SAMPLEINDEX, Peaks> m_peaks;

	// Правка
	std::set<size_t> m_clips;  // выбранные сегменты
	int m_current = -1;        // сегмент, открытый в редакторе нот
	std::vector<Timeline::Note> m_notes, m_noteClipboard;  // выбранные ноты (по значению)
	std::set<size_t> m_points, m_pointsBefore;  // выбранные точки графа
	std::vector<Timeline::Point> m_pointClipboard;
	size_t m_dragPoint = 0;
	PATTERNINDEX m_dragPattern = PATTERNINDEX_INVALID;  // кубик, который тянут на дорожку
	double m_dragBeat = 0;                              // за какую его долю взялись
	// Песня как список паттернов: для отмены и буфера.
	struct OrderState
	{
		struct Item
		{
			PATTERNINDEX pattern = PATTERNINDEX_INVALID;
			bool muted = false;
			bool operator==(const Item &) const = default;
		};
		std::vector<Item> items;
		ORDERINDEX restart = 0;
		bool operator==(const OrderState &) const = default;
	};
	struct OrderStep
	{
		OrderState was, now;
	};
	struct OrderItem
	{
		PATTERNINDEX pattern = PATTERNINDEX_INVALID;
		bool muted = false;
		int from = -1;
	};
	std::set<ORDERINDEX> m_orders;  // выделенные паттерны полосы — места в порядке
	OrderState m_ordersOf;          // порядок, к которому относится выделение
	std::vector<OrderState::Item> m_orderClipboard;
	ORDERINDEX m_orderAnchor = 0, m_dragOrder = 0;
	bool m_blockWasThere = false;   // взятый паттерн уже был выделен
	std::vector<Timeline::Clip> m_clipClipboard;
	std::vector<Timeline::Part> m_partClipboard;
	Drag m_drag = Drag::None;
	CPoint m_dragFrom, m_dragTo;
	int m_panX = 0, m_panY = 0;
	bool m_dragCopy = false, m_stretchLeft = false;
	Timeline::Data m_before;
	std::set<size_t> m_clipsBefore;
	std::vector<Timeline::Note> m_notesBefore;
	int m_currentBefore = -1;
	Timeline::Note m_dragNote;
	int32 m_newLength = 0;
	uint8 m_newVolume = 100;
	// Обрезка меняет сами сэмплы: прежние лежат рядом с правкой и при отмене меняются с нынешними местами.
	struct StoredSample
	{
		SAMPLEINDEX index = 0;
		ModSample sample{};
		std::string name;
		const void *expected = nullptr;  // что должно лежать в слоте сейчас: по этому сэмпл находится и после перестановки
		~StoredSample() { sample.FreeSample(); }
	};
	struct Step : Timeline::Data
	{
		std::vector<std::shared_ptr<StoredSample>> samples;
		std::optional<OrderStep> order;  // правка порядка паттернов, а не таймлайна
		std::optional<TEMPO> tempo;      // темп песни был таким
		bool exact = false;              // и шёл без округления
		bool joined = false;             // отменяется и возвращается вместе со следующей в той же стопке
		Step() = default;
		Step(Timeline::Data data) : Timeline::Data(std::move(data)) { }
	};
	std::vector<Step> m_undo, m_redo;
public:
	void ReplaceData(Timeline::Data data);  // правка извне: отменяется здесь же
protected:
	static constexpr size_t MaxUndo = 200;
	Timeline::Region m_newLoop, m_loopBefore;  // участок для петли, пока его тянут, и каким он был
	bool m_loopDragged = false;
	int m_mark = -1;       // метка, которую тянут
	int m_renaming = -1;   // метка, которой пишут имя
	CEdit m_rename;
	uint64 m_stepped = 0;      // то же для инструмента
	uint64 m_transposed = 0;   // когда сдвигали высоту: быстрые нажатия подряд — одна отмена
	uint64 m_valued = 0;       // то же для значений полосы
	std::vector<Timeline::Note> m_valueBase;  // какими выделенные ноты были до прокрутки
	Lane m_valueLane = Lane::Volume;
	int m_valueShift = 0;
	int m_pitchWheel = 0;      // недокрученный щелчок колеса

	// Кнопки: раскладка считается вместе с рисованием слоя.
	std::vector<Tool> m_tools;
	int m_hover = 0;
	// Инструмент или сэмпл, который несут из списка в боковой панели
	int m_dragItem = 0;
	bool m_dragSample = false;
	INSTRUMENTINDEX m_pen = 0;  // инструмент новых нот
	// Ноты
	Lane m_lane = Lane::Volume;
	// Полоса под нотами может показывать и граф. Его сегмент лежит на своей дорожке, а правится здесь
	// теми же действиями: на время действия он становится текущим сегментом (SwapLane).
	static constexpr int DefaultLaneHeight = 66;
	int m_laneHeight = DefaultLaneHeight;  // до масштаба экрана
	Timeline::Target m_laneTarget;         // Notes — полоса про сами ноты
	bool m_laneFollows = false;            // параметр дорожки или инструмента того сегмента, что открыт
	bool m_inLane = false, m_laneDrag = false;
	int m_laneClip = -1;
	int64 m_lanePass = 0;                  // повтор графа под мышью
	double m_laneOrigin = 0;               // место песни, с которого идут показанные ноты
	int m_laneShift = 0;
	std::set<size_t> m_lanePoints;         // выбранные точки графа полосы
	bool m_laneBars = false;               // вместо линии — столбик у каждой ноты
	struct NoteBar { int32 start, end, next; bool selected; };  // ноты, начатые вместе; next — начало следующих
	int m_barHot = -1, m_barFrom = 0, m_barGrab = 0;
	std::vector<float> m_barBase;          // значения до прокрутки колесом
	size_t m_laneUndo = 0;                 // граф только что создан: первая правка отменяется вместе с ним
	bool m_pitchMode = false, m_drawMode = false, m_strokeStraight = false, m_ghosts = true;
	std::vector<Timeline::Point> m_stroke;  // нарисованное за это движение, по времени
	Timeline::Point m_strokeFrom, m_strokeLast;
	Timeline::Slide m_newSlide = Timeline::Slide::None;
	int m_bendNote = 0, m_bendPoint = -1;
	// Выбранные точки кривых высоты: начало ноты, её высота и место точки в ней. Номера нот после правок другие.
	using BendSet = std::set<std::tuple<int32, int, int32>>;
	BendSet m_bends, m_bendsBefore;
	std::vector<std::pair<int32, Timeline::Bend>> m_bendPointClipboard;  // время от первой точки
	// Щелчок по пустому месту ставит точку, движение тянет рамку; с Shift щелчок по выбранной точке убирает её.
	bool m_clickAdds = false, m_clickDrops = false;
	Timeline::Bend m_bendNow;
	// Перо: у какой точки какой ус тянут.
	bool m_penOut = true;    // правый
	bool m_penNew = false;   // тянут из самой точки: оба уса сразу
	bool m_penMoved = false;
	int32 m_penStart = -1;   // нота и точка её кривой, у которой видны усы
	int m_penNote = 0, m_penBend = -1;
	bool m_noteWasThere = false;
	int m_dragFromTrack = 0, m_dragTrack = 0, m_dragAt = 0;

	// Предпрослушивание
	uint8 m_heardNote = NOTE_NONE;
	INSTRUMENTINDEX m_heardInstr = 0;
	CHANNELINDEX m_heardChannel = CHANNELINDEX_INVALID;

	// Ввод с клавиатуры: буквы — пианино, раскладка нот та же, что в паттернах.
	struct Held
	{
		uint8 note = NOTE_NONE, volume = 0;
		INSTRUMENTINDEX instrument = 0;
		CHANNELINDEX channel = CHANNELINDEX_INVALID;
		double beat = -1;  // где песня играла при нажатии, -1 — стояла
		double last = -1;  // докуда доиграла с тех пор
	};
	bool m_keys = false, m_chord = false;  // m_chord — шаг ждёт, пока отпустят весь аккорд
	int32 m_chordLength = 0;
	std::map<int, Held> m_held;            // код клавиши, от 256 — нота MIDI

	// Запись: отсчёт, новые ноты поверх старых или вместо них.
	struct Take
	{
		int32 start = -1;                            // начало первой ноты этого прохода, тики песни
		std::vector<std::pair<int32, Timeline::DrumRow>> notes;  // что в нём сыграно
		std::set<int> clips;                         // сегменты, куда этот проход уже писал
	};
	// Ручка, которую крутят во время записи.
	struct Knob
	{
		Timeline::Target target;
		float before = 0, last = 0;                        // до движения и сейчас
		std::vector<std::vector<Timeline::Point>> passes;  // тики песни; новый проход — песня вернулась назад
		uint64 moved = 0, rest = 0;                        // когда двигали, мс
		size_t restPass = 0;                               // и где это было
		int32 restTime = 0;
		Timeline::Point steady;                            // последнее место с тем же значением
		uint64 changed = 0;
		void End()
		{
			if(!passes.back().empty() && steady.time > passes.back().back().time)
				passes.back().push_back(steady);
		}
	};
	std::vector<Knob> m_knobs;
	std::map<std::pair<PLUGINDEX, uint32>, float> m_knobStart;
	bool RecordsKnobs() const;
	void StartKnobs();
	float KnobValue(const Timeline::Target &target) const;
	Knob &TouchKnob(const Timeline::Target &target, float before);
	bool MovedByGraph(const Timeline::Target &target, float value) const;
	void RecordKnobs(double cursor);
	void FinishKnobs(bool all);
	void FinishTrackKnob();
	void ReleaseKnob(const Knob &knob);
	void ApplyKnob(Timeline::Data &data, const Knob &knob) const;

	static constexpr int TakeItems = 100;
	bool CanTake(size_t clip) const;
	static bool AddTake(Timeline::Data &data, size_t index, bool copy);
	void NewTake(bool copy);
	void SelectTake(int take, int step = 0);
	void DropTakes(bool others);
	void AppendTakes(CMenu &menu, const Timeline::Clip &clip) const;
	bool m_recording = false;
	int m_countShown = 0;      // доля отсчёта на часах
	Take m_take;

	// Индикаторы уровня дорожек: что показано сейчас, дБ. Меряет микшер, только пока таймлайн видно.
	std::vector<std::array<float, 2>> m_levels;
	std::vector<std::array<float, 2>> m_levelPeaks;  // пики с начала игры
	std::vector<std::array<int, 2>> m_peakHold;      // сколько кадров пику ещё стоять
	bool m_metering = false, m_wasMetering = false;
	void SetMetering(bool on);
	void UpdateLevels();
	void DrawLevels(CDC &dc);
	CRect MeterRect(int track) const;
	bool TrackSelected(int track) const;

	// Отрисовка: слой без курсора перерисовывается только при изменениях.
	bool m_dirty = true;
	bool m_editorMoved = false;  // Едет только редактор: дорожки заново не нужны
	bool m_scrolled = false;  // Песня уехала следом за курсором: заново нужны только дорожки
	CBitmap m_layer, m_frame;
	CDC m_layerDC, m_frameDC;
	CSize m_bufferSize;
	std::thread m_frameThread;
	std::atomic<bool> m_frameRun{false}, m_framePending{false}, m_frameLate{false};

	const Timeline::Data &Data() const;
	const Timeline::Part *CurrentPart() const;
	int S(int pixels) const;
	int32 Snap() const;
	int32 SnapClip() const;
	int32 SnapShift(double moved, std::initializer_list<int32> edges, int32 step, const std::set<size_t> &own, bool loop = true);
	int32 SnapTo(double ticks, bool loop = true);
	static int32 Round(double ticks, int32 step);
	double BeatsPerBar() const;
	int TrackCount() const;
	// Высота дорожки и её верх от начала списка, в точках; дорожки свёрнутых папок места не занимают.
	int TrackHeight(int track) const { return TrackHeight(track, Data()); }
	int TrackHeight(int track, const Timeline::Data &data) const;
	int TrackTop(int track) const;
	int TracksHeight() const { return TrackTop(TrackCount()); }
	int TrackAt(int y, const Timeline::Data &data) const;
	int TrackEdgeAt(CPoint point) const;
	void SetTrackHeight(int track, double percent);
	void MarkMouse(CPoint point);
	afx_msg void OnMouseLeave();
	int TrackAt(int y) const;
	CString InstrumentName(INSTRUMENTINDEX ins) const;
	CString InstrumentKind(INSTRUMENTINDEX ins) const;
	static CString InstrumentKind(const CSoundFile &sndFile, INSTRUMENTINDEX ins);
	static CString SampleKind(const CSoundFile &sndFile, SAMPLEINDEX smp);
	static SAMPLEINDEX InstrumentSample(const CSoundFile &sndFile, INSTRUMENTINDEX ins);
	SAMPLEINDEX InstrumentSample(INSTRUMENTINDEX ins) const;
	INSTRUMENTINDEX DefaultInstrument() const;

	CRect Client() const;  // без обзорной полосы
	CRect Toolbar() const;
	CRect Marks() const;
	CRect Ruler() const;
	CRect PatternTrack() const;
	CRect Tracks() const;
	CRect Splitter() const;
	CRect EditorBar() const;
	CRect InstrumentButton() const;
	CRect NoteRuler() const;
	CRect NoteArea() const;
	CRect VolumeArea() const;
	// Сверху строки ударов, под ними клавиши. Без нот для клавиш их нет, удары занимают всё место.
	CRect StripArea() const;
	int StripHeight() const;
	int StripRow() const { return S(static_cast<int>(std::lround(m_drumHeight))); }
	int StripY(int row) const { return static_cast<int>(StripArea().top) + row * StripRow() - m_stripScroll; }
	bool KeysHidden() const;
	std::vector<Timeline::DrumRow> AllRows() const;
	int StripScrollMax() const;
	int StripRowAt(int y) const;  // -1 — не строка
	bool OverStrip(CPoint point) const;  // вместе с названиями
	void UpdateStrip();
	void KeepStrip(Timeline::Data &data) const;
	bool IsHit(const Timeline::Note &note) const { return !m_strip.empty() && Timeline::Part::IsHit(m_strip, CurrentPart()->InstrumentOf(note)); }
	void DrawStrip(CDC &dc);
	void DrawStripRows(CDC &dc);
	void ChangeSample(const std::vector<Timeline::Note> &notes, INSTRUMENTINDEX to);
	void StartPaint(CPoint point);
	void PaintNotes(CPoint point);
	void AddStrip(INSTRUMENTINDEX instrument, bool hits);
	void StripMenu(CPoint point, Timeline::DrumRow row);
	void SetKeys(INSTRUMENTINDEX instrument);
	void SetHits(INSTRUMENTINDEX instrument);
	void ToggleNote(const Timeline::Note &note);
	bool UsesInstrument(INSTRUMENTINDEX instrument) const;
	void PlayStripRow(int row);
	int TrackHeight() const { return S(static_cast<int>(std::lround(m_trackHeight))); }
	int KeyHeight() const { return S(static_cast<int>(std::lround(IsDrums() ? m_drumHeight : m_keyHeight))); }
	bool Full() const { return m_full && CurrentPart(); }
	void ShowFull(bool on);
	// Другая партия на том же месте песни
	std::vector<int> ClipsInView() const;
	void OpenClip(int index);
	std::pair<double, double> SongInView() const;
	// Запись и паттерн открываются целиком: место песни, с которого к ним перешли, помнится отдельно
	std::pair<double, double> m_viewKept;
	int m_viewKeptFor = -1;
	void StepClip(int step);
	void TrackListMenu();
	int GhostAt(CPoint point) const;  // сегмент прозрачной ноты под мышью или -1
	void EachGhost(double from, double to, const std::function<void(int, const Timeline::Note &, double, double)> &fn) const;
	void GrabFlag(CPoint point, int track, TrackPart part);
	void DragFlag(CPoint point);
	void SoloOnly(int track);
	void ToggleFlag(int track, TrackPart part);
	void UpdateTab();
	bool HasEditor() const { return m_editor || Full(); }
	void ShowEditor(bool on);
	void ClickFull();
	bool HasRows() const { return IsNotes(); }  // есть ли в редакторе что прокручивать вверх и вниз
	int KeysWidth() const { return S(IsDrums() ? 150 : IsNotes() ? 116 : 60); }
	int HeaderWidth() const { return S(204); }
	static double FaderPos(double value, bool pan);
	static double FaderValue(double pos, bool pan);
	int FaderX(const CRect &r, double pos) const;
	void DrawFader(CDC &dc, const CRect &r, double pos, double zero, double tick, COLORREF color, COLORREF back, bool exists, bool hot) const;
	void DrawTrackFaders(CDC &dc, int track, COLORREF back);
	void GrabFader(CPoint point, bool pan, bool jump);
	void SetFader();
	CString FaderText() const;
	void EditTrackLevel(int track);
	bool WheelFader(CPoint point, UINT flags, short delta);
	// Масштаб: −1 и 1 — кнопки, 0 — сам ползунок.
	CRect ZoomRect(int part) const;
	std::pair<double, double> ZoomRange() const;
	double ZoomPos() const;
	void SetZoom(double pos);
	bool ClickZoom(CPoint point);
	void DragZoom(CPoint point);
	void DrawZoom(CDC &dc);
	static bool HasIcon(int tool);
	void DrawIcon(CDC &dc, const Tool &tool) const;
	void DrawArrow(CDC &dc, CPoint at) const;
	void DrawEditorName(CDC &dc, const CString &name, COLORREF color, COLORREF ink);
	CRect ClockRect() const;
	CString HintText() const;
	void UpdateHints();
	const Tool *FindTool(int id) const;
	void DrawTip(CDC &dc);
	int EditorLeft() const { return 0; }
	// Эффекты дорожки: список открывается рядом с её заголовком.
	void ToggleEffects(int track);
	void CloseEffects();
	void PlaceEffects();
	void DrawEffects(CDC &dc);
	CRect EffectsNote() const;
	int BeatX(double beat) const;
	double XBeat(int x) const;
	int NoteX(double ticks) const;
	double XNote(int x) const;
	// Место песни в открытой партии и обратно. Партия может повторяться внутри сегмента.
	int64 PartPass(double song) const;
	double PassStart(int64 pass) const;
	// Курсор поставлен в редакторе за конец повторяющейся партии: он там и стоит, хотя песня в этом месте уже играет следующий повтор.
	int m_pastClip = -1;
	int64 m_pastPass = 0;
	double m_pastAt = 0;
	bool PastEnd(double song) const { return m_pastClip >= 0 && m_pastClip == m_current && m_cursor < 0 && std::abs(song - m_pastAt) < 0.5; }
	void SeekNote(int x, bool play);
	// Конец партии в редакторе — красная линия — тянется мышью.
	bool PartEndAt(CPoint point) const;
	static int32 ShortestPart(const Timeline::Data &data, uint16 index);
	static void ResizePart(Timeline::Data &data, uint16 index, int32 length);
	CRect EditorStrip() const;
	void ClampView();
	void FrameDone();
	double EditorTicks(double song) const { return song - PassStart(PartPass(song)); }
	int64 ShownPass() const;
	double NoteCursorBeat(int x) const;
	void ShowNoteCursor(double beat);
	void FollowNotes(double was, double now);
	void DrawNoteCursor(CDC &dc);
	struct SongBar { double beat; int number; };
	std::vector<SongBar> SongBars(double from, double to) const;
	// Полосы прокрутки вверх-вниз; пусто, если прокручивать нечего.
	CRect ScrollRail(bool notes) const;
	CRect ScrollThumb(bool notes) const;
	void DrawScroll(CDC &dc, bool notes);
	void DragScroll(CPoint point);
	// Строки сверху вниз: клавиши пианино или барабаны.
	bool IsDrums() const { return IsNotes() && !CurrentPart()->drums.empty(); }
	bool PitchMode() const { return m_pitchMode && !IsDrums(); }
	int RowCount() const;
	int RowOf(const Timeline::Note &note) const;
	void SetRow(Timeline::Note &note, int row) const;
	int RowAt(int y) const;                       // не выходит за крайние
	int RowY(int row) const;
	int MaxNoteScroll() const;
	int NoteY(int note) const;
	int YNote(int y) const;
	CRect ClipRect(const Timeline::Clip &clip) const;
	CRect NoteRect(const Timeline::Note &note) const;
	// Графы
	bool IsGraph() const { const auto *part = CurrentPart(); return part && part->IsGraph(); }
	CRect GraphArea() const;
	CRect DrawButton() const;
	CRect HoldButton() const;
	CRect SmoothButton() const;
	CRect RangeButton() const;
	CRect GraphButton(size_t index) const;
	CRect EditorButton(const std::vector<std::vector<const TCHAR *>> &buttons, size_t index) const;
	int ValueY(double value) const;
	float ExactY(double value) const;
	double YValue(int y) const;
	CPoint PointPos(const Timeline::Point &point) const { return CPoint(NoteX(point.time), ValueY(point.value)); }
	int PointAt(CPoint point) const;
	std::pair<int, bool> PenAt(CPoint point) const;  // ус под мышью: точка и правый ли
	double PenAspect() const;
	void DragPen(CPoint point);
	void TogglePen();
	void StraightLine(size_t index);
	// Готовые формы и отражение: у выбранных точек, а если их меньше двух — у всего графа.
	enum class Wave { Sine, Triangle, SawUp, SawDown, Square, Pump, Random, Count };
	std::pair<size_t, size_t> PointRange() const;
	void ApplyWave(Wave wave, double beats);
	void FlipPoints(bool time);
	// Рамка вокруг выбранных точек: слева, сверху, справа и снизу за неё тянут.
	enum class Side { Left, Top, Right, Bottom, None };
	Side m_scaleSide = Side::None;
	bool PensShown() const { return m_points.size() <= 8; }
	CRect PointFrame() const;
	// То же у выделенных нот, только по времени.
	CRect NoteFrame() const;
	CRect NoteGrip(const CRect &frame, Side side) const;
	Side NoteGripAt(CPoint point) const;
	void ScaleNotes(CPoint point);
	void DrawNoteFrame(CDC &dc);
	bool m_laneLine = false;  // Shift в полосе значений: прямая
	void LaneLine(CPoint point);
	std::vector<Timeline::Bend> m_bendClipboard;
	void KeepSelection(const Timeline::Part &before, const std::vector<Timeline::Note> &notes, const std::set<size_t> &points, std::set<size_t> &selected);
	CRect FrameGrip(const CRect &frame, Side side) const;
	Side FrameAt(CPoint point) const;
	void ScalePoints(CPoint point);
	void DrawPointFrame(CDC &dc, const CRect &area);
	bool LaneSelected() const;
	void DrawPen(CDC &dc, float x, float y, float toX, float toY);
	int CurveAt(CPoint point) const;  // ручка изгиба посередине линии: номер её первой точки
	bool TargetExists(const Timeline::Target &target) const;
	const ModSample *TargetSample(uint16 index) const;
	CString TrackName(size_t index) const;
	CString TargetObjectName(const Timeline::Target &target) const;
	CString TargetParamName(const Timeline::Target &target) const;
	CString TargetName(const Timeline::Target &target) const;
	float TargetValue(const Timeline::Target &target) const;
	// Концы шкалы в единицах цели: что показано при 0 и при 1.
	struct Scale { double low = 0, high = 100; CString unit = _T("%"); };
	Scale TargetScale(const Timeline::Part &part) const;
	CString ValueText(const Timeline::Part &part, float value) const;
	bool ChooseTarget(Timeline::Target &target, int track = -1);
	void CreateGraph(int track, double beat, const Timeline::Target &target);
	void ChangeTarget();
	void AddPoint(CPoint point);
	void DrawPoints(CPoint point);
	void AddStroke(const Timeline::Point &now);
	void FinishDrawing();
	std::vector<Timeline::Point> DrawnPoints(const Timeline::Part &part, bool simple) const;
	std::vector<Timeline::Point> Simplify(const std::vector<Timeline::Point> &line, double tolerance) const;
	void MovePoints(CPoint point);
	void NudgePoints(int32 time, float value);
	void EditPoint(size_t index);
	void ToggleHold();
	bool IsSmoothGraph() const;
	void ToggleSmooth();
	void GraphMenu(CPoint point);
	void EditRange();
	void DrawGraph(CDC &dc);
	void DrawGraphLine(CDC &dc, const CRect &area, int from, int to, COLORREF back);
	void ClickGraph(CPoint point, bool ctrl, bool shift);
	Timeline::Part NewGraph(const Timeline::Target &target) const;
	void DrawTicks(CDC &dc, const CRect &ruler, int x, int level) const;
	void DrawTimeGrid(CDC &dc, const CRect &area, int bottom);
	// Сэмплы
	bool IsAudio() const { const auto *part = CurrentPart(); return part && part->IsAudio(); }
	const ModSample *PartSample(const Timeline::Part &part) const;
	CString PartName(const Timeline::Part &part) const;
	COLORREF PartColor(const Timeline::Part &part) const;
	COLORREF ClipColor(const Timeline::Clip &clip) const;
	// Отсчёт сэмпла в этом месте сегмента (тики от его начала) и обратно.
	double SourceAt(const Timeline::Part &part, const Timeline::Clip &clip, double ticks) const;
	double TicksAt(const Timeline::Part &part, const Timeline::Clip &clip, double source) const;
	std::pair<float, float> SampleRange(SAMPLEINDEX index, double from, double to) const;
	void DrawWave(CDC &dc, const CRect &area, const Timeline::Part &part, const Timeline::Clip &clip, const std::function<double(int)> &ticks, COLORREF color, bool plain = false) const;
	void DrawAudio(CDC &dc);
	CRect FitButton() const;
	CRect PitchButton() const;
	CRect KeepButton() const;
	CRect SpeedButton() const;
	CRect MethodButton() const;
	CRect LevelButton() const;
	CRect AudioButton(size_t index) const;
	// Наложение на соседей по дорожке — как его услышит движок.
	Timeline::Crossfade CrossfadeOf(const Timeline::Clip &clip) const;
	Drag AudioDragAt(CPoint point) const;
	Drag ClipFadeAt(size_t index, CPoint point) const;  // ручка фейда на верхнем углу сегмента
	// Кривые под мышью: спад левого сегмента и нарастание правого, -1 — нет.
	struct FadeSpot { int out = -1, in = -1; };
	FadeSpot FadeAt(CPoint point) const;
	void FadeMenu(const FadeSpot &spot, CPoint point);
	void CreateAudio(int track, double beat, SAMPLEINDEX sample);
	void AddAudioFiles(int track, double beat, const std::vector<mpt::PathString> &files);
	// Меняет скорость партии так, что её сегменты по-прежнему играют тот же кусок сэмпла.
	void Retime(Timeline::Data &data, uint16 part, const std::function<void(Timeline::Part &)> &fn) const;
	void SetPitch(double semitones);
	// Высота выделенного: нот редактора или целых сегментов. Своей высоты у графов и паттернов нет.
	bool CanTranspose(bool notes) const;
	void Transpose(int cents, bool notes);
	void StepInstrument(int by);
	void StepValue(int by);
	void StepChange(uint64 &last, Timeline::Data result);
	void EditPitch();
	void EditFit();
	void ToggleKeep();
	void MethodMenu();
	uint32 RenderState() const;
	void EditSpeed();
	void EditLevel();
	void SampleMenu();
	void AppendSamples(CMenu &menu, UINT first, SAMPLEINDEX current) const;
	// Паттерны на дорожках
	bool IsPattern() const { const auto *part = CurrentPart(); return part && part->IsPattern(); }
	int32 PatternLength(PATTERNINDEX pat) const;
	CString PatternName(PATTERNINDEX pat) const;
	CRect PatternButton() const;
	COLORREF PatternColor(PATTERNINDEX pat) const;
	// Ноты паттерна в тиках; volume — номер канала.
	std::vector<Timeline::Note> PatternNotes(PATTERNINDEX pat) const;
	void CreatePattern(int track, double beat, PATTERNINDEX pat);
	int BlockTrack(CPoint point) const;  // куда ляжет кубик, -1 — мимо
	double BlockBeat(CPoint point) const;
	void EditPattern(const Timeline::Part &part);
	void PatternListMenu();
	void AppendPatterns(CMenu &menu, UINT first, PATTERNINDEX current) const;
	void DrawPattern(CDC &dc);
	void ClearSelection() { m_notes.clear(); m_bends.clear(); m_points.clear(); m_lanePoints.clear(); m_orders.clear(); }
	int ClipAt(CPoint point) const;
	int NoteAt(CPoint point) const;
	bool NoteSelected(const Timeline::Note &note) const;

	bool EnsureFormat();
	void Change(const std::function<void(Timeline::Data &)> &fn);
	void StartDrag(Drag drag, CPoint point);
	void Live(const std::function<void(Timeline::Data &)> &fn);

	// Движение: вид доезжает до места, ноты и сегменты переезжают.
	struct Axes
	{
		double zoom = 0, x = 0, height = 0, y = 0;
		bool operator==(const Axes &o) const { return zoom == o.zoom && x == o.x && height == o.height && y == o.y; }
	};
	struct View
	{
		Axes tracks, notes;
		double strip = 0;
		bool operator==(const View &o) const { return tracks == o.tracks && notes == o.notes && strip == o.strip; }
	};
	struct ShownClip { double start = 0, length = 0, track = 0; };
	using ShownNote = std::array<double, 9>;  // начало, длина, строка, громкость, панорама, центы, переезд, вибрато, его скорость
	View m_viewGoal, m_viewShown, m_viewExact;  // куда едет, что на экране и то же без округления
	bool m_gliding = false;
	int m_glideDepth = 0;
	double m_glideLeft = 1;
	std::chrono::steady_clock::time_point m_glideTime, m_followTime, m_moveTime;
	bool m_moving = false;
	std::vector<ShownNote> m_noteFrom;          // откуда едут ноты открытой партии и сегменты, по их номерам
	std::vector<ShownClip> m_clipFrom;
	std::vector<Timeline::Note> m_notesGone;    // удалённые, пока не растаяли
	std::unique_ptr<Timeline::Data> m_drawn;    // копия для рисования
	const Timeline::Data *m_drawing = nullptr;
	std::unordered_map<const void *, double> m_rise;
	bool IsSmooth() const;
	View GetView() const;
	void SetView(const View &view);
	void Glide(const std::function<void()> &change);
	void StepGlide();
	void FollowTo(int target);
	double ItemsLeft() const;
	static int32 Between(double from, int32 to, double left);
	ShownNote PlaceOf(const Timeline::Note &n) const;
	void MoveFrom(const Timeline::Data &was, int wasCurrent);
	void StepItems();
	void StopItems();
	void DrawMoving(const std::function<void()> &draw);
	double Rise(const void *item) const;
	void HandleWheel(UINT flags, short delta, CPoint point);
	void FinishEdit();
	void Restore(std::vector<Step> &from, std::vector<Step> &to);
	void SwapSamples(std::vector<std::shared_ptr<StoredSample>> &samples);
	static void EnsureTracks(Timeline::Data &data, size_t count);
	static void GrowPart(Timeline::Data &data, uint16 part, int32 bar);
	static void GrowTail(Timeline::Data &data, uint16 part, int32 end, int32 bar);
	void SelectClip(int index);
	void ScrollToNotes();
	// Ноты выше или ниже видимых строк: стрелка у края, щелчок прокручивает к ближайшей
	CRect AwayArrow(bool above, int *row = nullptr) const;
	void FitEditor();
	void CreateClip(int track, double beat);
	void DeleteSelection();
	void DuplicateClips(int times = 1);
	void MakeUnique();
	void SplitClips(const std::set<size_t> &clips, int32 at);
	void SplitAtCursor(bool all = false);
	bool CutClip(Timeline::Data &data, size_t index, int32 at) const;
	void DeleteAndClose();
	void CutTime(int32 from, int32 to);
	void InsertTime(int32 from, int32 length);
	// Часть песни целиком, на всех дорожках вместе с метками.
	bool CutAll(Timeline::Data &data, std::initializer_list<int32> times) const;
	void RepeatPart(int32 from, int32 to);
	void SwapParts(int32 from, int32 middle, int32 to);
	void SelectPart(int32 from, int32 to);
	void MuteClips();
	// Полоса паттернов (TimelineOrder.cpp)
	OrderState OrderNow() const;
	void SetOrder(const OrderState &state, const std::vector<ORDERINDEX> &moved);
	bool ChangeOrder(std::vector<OrderItem> items);
	void RestorePatterns(std::vector<Step> &from, std::vector<Step> &to);
	std::vector<OrderItem> OrderItems() const;
	bool CanEditOrder() const;
	bool CanSelectBlocks() const;
	void SelectBlocks(std::set<ORDERINDEX> orders);
	void CheckBlocks();
	void ClickPatterns(CPoint point, bool ctrl, bool shift);
	bool BlockMoved(CPoint point) const;
	std::pair<int, double> BlockDrop(CPoint point) const;
	void DropBlocks(CPoint point, bool ctrl, bool shift);
	void MoveBlocks(int at, bool copy);
	void DeleteBlocks();
	void InsertBlocks(const std::vector<OrderState::Item> &blocks, int times = 1);
	void MakeBlocksUnique();
	std::vector<OrderState::Item> SelectedBlocks() const;
	void MuteBlocks(const std::set<ORDERINDEX> &orders);
	std::set<ORDERINDEX> AllBlocks() const;
	bool AllMuted() const;
	CRect PatternMute() const;
	std::pair<int32, int32> BlockRange() const;
	void Outline(CDC &dc, const CRect &r) const;
	bool CanMuteBlocks() const;
	const Block *BlockAt(double beat) const;
	void SlipClips(CPoint point);
	int LevelY(const Timeline::Clip &clip) const;
	Drag ClipLevelAt(size_t index, CPoint point) const;
	void DragLevel(CPoint point);
	void JumpToEdge(bool forward);
	void ZoomToSelection();
	void DuplicateTrack(int track);
	void FoldTrack(int track);
	void ChangeFolder(int track, int command);
	void OrderFolders();
	void AlignClips();
	bool CanGlue() const;
	void GlueClips();
	// Места разреза в записи, по порядку; второе — где начинается кусок тишины, который выбросить.
	std::vector<std::pair<double, bool>> FindSilence(const Timeline::Part &part, const Timeline::Clip &clip) const;
	std::vector<std::pair<double, bool>> FindAttacks(const Timeline::Part &part, const Timeline::Clip &clip, int sensitivity) const;
	void ClipToKit(int index, int sensitivity);
	void SplitBySound(int sensitivity);  // 0 — по тишине, 1..3 — по ударам
	bool SampleUsedOutside(SAMPLEINDEX sample) const;
	void TrimSamples();
	void StretchClip(Timeline::Data &data, size_t index, double ratio) const;
	void Stretch(double factor);
	void SetInstrument(INSTRUMENTINDEX ins);
	void Copy();
	void Paste();
	std::optional<int32> PasteTime() const;  // плейхед во времени открытой партии
	void AfterPaste(int32 length);           // стоящий плейхед встаёт за вставленным
	void Preview(uint8 note, INSTRUMENTINDEX ins = 0);
	void PreviewOff();
	// Как нота дорожки открытого сегмента. volume: 0..100.
	void AsOnTrack(struct PlayNoteParam &params, int volume) const;
	void SetKeys(bool on);
	int KeyNote(UINT key) const;
	int KeyIndex(UINT key) const;  // какая по счёту клавиша пианино, -1 — не она
	void KeyDown(int id, uint8 note, int volume, INSTRUMENTINDEX instrument = 0);
	void KeyUp(int id);
	bool NeedsPatterns(INSTRUMENTINDEX instrument) const;
	void RecordNote(const Held &key);
	void FollowKeys(double cursor);
	void ReleaseKeys();
	bool AddNote(int32 at, int32 length, const Held &key, bool live = false);
	double PressBeat() const;
	double CountIn() const;
	void Record();
	void StopRecording();
	void ExtendSong(double beat);
	void RecordMenu();
	void GhostMenu();
	void StepBack();
	void LengthenChord();
	void MoveCursor(int32 ticks);
	void ShowCursor(double beat);
	bool OverEditor() const;
	static constexpr double ClosestZoom = 4000.0;
	double FarthestZoom() const { return std::clamp(Ruler().Width() / (2.0 * std::max(m_songEnd, 1.0)), 0.25, 24.0); }  // вся песня в половину окна
	void ZoomTime(bool editor, int x, double steps);
	void ZoomHeight(bool editor, int y, double steps);
	void ClampScroll();

	void Rebuild();
	double PlayBeat() const;
	void SeekTo(double beat, bool play);
	void TogglePlay();
	void UpdateScrollBar();
	void Redraw();
	void DrawLayer(CDC &dc);
	void DrawTracks(CDC &dc);
	CRect TracksStrip() const;
	void DrawEditor(CDC &dc);
	void DrawText(CDC &dc, const CString &text, CRect rect, COLORREF color, UINT align = DT_LEFT);
	void DrawName(CDC &dc, const CString &text, CRect rect, COLORREF color, UINT align = DT_LEFT);
	void ClipMenu(int clip, CPoint point);
	void TrackMenu(int track, CPoint point);
	void PatternMenu(CPoint point);
	void SnapMenu();
	void ScaleMenu();
	CString ScaleText() const;
	uint16 FindScale() const;  // по нотам песни; 0 — не по чему судить
	bool InScale(int note) const;
	int FitScale(int note, int direction = 0) const;  // ближайшая нота тональности, с direction — только в ту сторону
	bool KeepsScale() const;
	void DuplicateNotes();
	static int32 PasteLength(int32 span, int32 snap);
	void SelectRow(int row, bool add);
	void InstrumentMenu();
	void RenameTrack(int track);

	// TimelineNotes.cpp
	bool IsNotes() const { const auto *part = CurrentPart(); return part && part->target.type == Timeline::TargetType::Notes; }
	void LayoutTools();
	const Tool *ToolAt(CPoint point) const;
	CRect ToolRect(int id) const;
	void DrawTools(CDC &dc);
	void DrawTime(CDC &dc);
	bool ClickTool(CPoint point);
	void ShowHelp();
	void SetTempo(double bpm, bool exact = false);
	void ApplyTempo(TEMPO tempo, bool exact);
	bool ExactTempo() const;
	bool HasTempoGraph() const;
	double BeatsPerMinute() const;
	int TempoClip() const;
	bool CanDetectTempo(int clip) const;
	void DetectClipTempo(int clip, CPoint at);
	void TempoMenu();
	CString ItemName(int item, bool samples) const;
	bool ListShown() const;
	INSTRUMENTINDEX PenInstrument() const;
	void PickInstrument(INSTRUMENTINDEX instrument);
	void DragItem(int item, bool sample, CPoint screen);
	void DropItem(CPoint point);
	void DropInstrument(int track, CPoint point, int item, bool sample);
	void ItemMenu(HMENU menu, INSTRUMENTINDEX instrument);
	void ItemCommand(UINT id, INSTRUMENTINDEX instrument);
	CRect TrackRect(int track, TrackPart part) const;
	TrackPart TrackHit(CPoint point, int &track) const;
	void DrawHeaders(CDC &dc);
	void DragTrackValue(CPoint point);
	void DragTrackMove(CPoint point);
	void ModifyNotes(const std::function<void(Timeline::Note &)> &fn);
	void SetSlide(Timeline::Slide slide);
	void EditNotes();
	void Quantize();
	void NoteMenu(CPoint point);
	double LaneValue(const Timeline::Note &note) const;
	void SetLaneValue(Timeline::Note &note, double value) const;
	CString LaneText(const Timeline::Note &note) const;
	static const TCHAR *LaneName(Lane lane);
	void LaneMenu();
	struct LaneScope
	{
		CTimelineWnd *wnd;
		LaneScope(CTimelineWnd &w, bool enter) : wnd(enter && !w.m_inLane && w.m_laneClip >= 0 && w.m_laneClip < static_cast<int>(w.Data().clips.size()) ? &w : nullptr) { if(wnd) wnd->SwapLane(); }
		~LaneScope() { if(wnd) wnd->SwapLane(); }
		LaneScope(const LaneScope &) = delete;
		LaneScope &operator=(const LaneScope &) = delete;
	};
	void SwapLane();
	bool IsLaneParam() const { return IsNotes() && m_laneTarget.type != Timeline::TargetType::Notes; }
	bool IsLaneGraph() const { return IsLaneParam() && !m_laneBars; }
	bool IsLaneBars() const { return IsLaneParam() && m_laneBars; }
	CRect LaneBarsButton() const;
	void ToggleBars();
	std::vector<NoteBar> Bars() const;
	int BarAt(const std::vector<NoteBar> &bars, int x) const;
	int BarY(double value) const;
	const Timeline::Clip *BarGraph(const Timeline::Data &data, const NoteBar &bar) const;
	float BarValue(const NoteBar &bar) const;
	float BarRest() const;
	bool NeedBarGraph(const NoteBar &bar);
	void SetBar(Timeline::Data &data, const NoteBar &bar, float value) const;
	void ClickBars(CPoint point, bool reset, bool line);
	void DragBars(CPoint point);
	void FinishBars();
	void EditBar(CPoint point);
	void StepBars(int by);
	void DrawBars(CDC &dc, const CRect &lane);
	bool LaneCentred() const;
	static COLORREF GraphColor(const Timeline::Target &target);
	Timeline::Target LaneTarget() const;
	INSTRUMENTINDEX LaneInstrument() const;
	CRect LaneSplitter() const;
	CRect LaneDrawButton() const;
	int LaneHeight() const;
	bool FindLane(int x);
	bool CreateLane(int x);
	void ClickLane(UINT flags, CPoint point, bool erase);
	void FinishLane(Drag drag);
	bool EditLanePoint(CPoint point);
	bool LaneKey(UINT key, bool shift);
	LPCTSTR LaneCursor(CPoint point);
	void DrawLane(CDC &dc, const CRect &lane);
	void DragLane(CPoint point);
	double PitchY(double note) const;
	double YPitch(int y) const;
	std::pair<int, int> BendPointAt(CPoint point) const;  // нота и точка её кривой
	int BendNoteAt(CPoint point) const;
	void DragBend(CPoint point);
	void DragBends(CPoint point);
	void ShiftBends(Timeline::Data &data, uint16 index, const BendSet &chosen, int32 time, float value);
	void NudgeBends(int32 time, float value);
	void SelectBends(CPoint point);
	void DeleteBends();
	void PasteBends();
	void KeepBends(const Timeline::Part &before, const BendSet &chosen);
	bool BendsChosen() const { return PitchMode() && IsNotes() && !m_bends.empty(); }
	bool OnBendLine(CPoint point) const;
	bool BendClickAt(CPoint point, bool shift);
	void PlacePoint();
	void MarkPen(const Timeline::Note &note, int32 time);
	const Timeline::Note *PenNote() const;
	std::pair<int, bool> BendPenAt(CPoint point) const;
	bool ClickBendPen(CPoint point, bool ctrl);
	void DragBendPen(CPoint point);
	void ToggleBendPen();
	void EraseBend(CPoint point);
	void DrawNotes(CDC &dc);
	void DrawKeys(CDC &dc);
	// Вид для барабанов
	std::vector<Timeline::DrumRow> KitRows(INSTRUMENTINDEX instrument) const;
	CString DrumName(const Timeline::DrumRow &row) const;
	void ToggleDrums();
	void AddDrums(INSTRUMENTINDEX instrument);
	void DrumMenu(CPoint point);
	void PreviewRow(int row);
	int ChooseInstrument(CPoint at, INSTRUMENTINDEX current);
	// Песня без паттернов
	bool Free() const;
	bool BuildOrder();
	void SetFree(bool free);
	bool PatternsEmpty() const;
	void LeavePatterns(Timeline::Data &data) const;
	void KeepTypedPatterns();
	void SetSongEnd(int32 ticks);
	void GrowOrder(double beat);
	void RestoreOrder(const Timeline::Song &was);
	void RestoreVolume(const Timeline::Song &was);
	// TimelineMarks.cpp: линейка и петля по участку
	bool CanLoop() const;
	double CursorBeat(int x) const;
	void ClickRuler(CPoint point);
	Drag MarkerAt(CPoint point) const;
	void DragMarker(CPoint point);
	void RulerMenu(CPoint point);
	const Timeline::Region &Loop() const;
	Drag LoopAt(CPoint point) const;
	void DragLoop(CPoint point);
	void FinishLoop(Drag drag, CPoint point);
	void SetLoop(int32 from, int32 to, bool on);
	void GoToLoop();
	void ToggleLoop();
	void LoopSelection();
	void LoopEdge(bool start);
	int FollowScroll(double cursor) const;
	void DrawLoop(CDC &dc, bool behind);
	CRect MarkRect(size_t index) const;
	CString EndText() const;
	CRect EndFlag() const;
	int TextWidth(const CString &text) const;
	mutable std::map<CString, int> m_textWidths;
	mutable int m_textWidthsAt = 0;
	CString MarkText(size_t index) const;
	int MarkAt(CPoint point) const;
	void AddMark(int32 time, bool rename);
	void DragMark(CPoint point);
	void GoToMark(int index);
	void NextMark(bool forward);
	void RenameMark(int index);
	void PlaceRename();
	void FinishRename(bool keep);
	afx_msg void OnRenameDone() { FinishRename(true); }
	void MarkMenu(int index, CPoint point);
	void DrawMarks(CDC &dc);
	// TimelineTools.cpp
	CRect OverviewRow() const;  // полоса вместе с подписью
	CRect Overview() const;
	void OverviewMenu(CPoint point);
	bool CanMerge() const;
	void MergeClips();
	double ContentEnd() const;
	double OverviewEnd() const;
	int OverviewX(double beat) const;
	double OverviewBeat(int x) const;
	CRect OverviewView() const;
	Drag OverviewAt(CPoint point) const;
	void ClickOverview(CPoint point);
	void DragOverview(CPoint point);
	void DrawOverview(CDC &dc);
	void DrawOverviewView(CDC &dc);
	void AutoScroll();
	CString PositionText(double ticks) const;
	CString DragText() const;
	void DrawDragText(CDC &dc);
	void RepeatClips();
	void SelectLike(int index, int command);
	void ReplaceNotes(std::vector<Timeline::Note> result);
	bool SwapNotes(const std::vector<Timeline::Note> &before, const std::vector<Timeline::Note> &after);
	enum class NoteCut { Split, Start, End };
	void CutNotes(NoteCut cut, bool all = false);
	void AppendNoteTools(CMenu &menu);
	void NoteTool(int command);
	// TimelineClips.cpp: края сегментов и группы
	void MoveStart(const Timeline::Part &part, Timeline::Clip &clip, int32 delta) const;
	void MoveEnd(const Timeline::Part &part, Timeline::Clip &clip, int32 length) const;
	void TrimToCursor(bool start);
	void ReverseClips(bool reverse);
	float ClipPeak(const Timeline::Part &part, const Timeline::Clip &clip) const;
	void NormalizeClips(bool normalize);
	void SelectGroups();
	void GroupClips(bool group);
	void LimitToEdge(int index, bool left);
	void DrawGroup(CDC &dc, const CRect &r, uint16 group) const;
	void PatternToNotes();
	// Подряд сыгранные строки одного паттерна.
	struct PatternRun
	{
		PATTERNINDEX pat = 0;
		ROWINDEX first = 0, last = 0;
		int32 start = 0, end = 0, skip = 0;  // на таймлайне; skip — сколько паттерна осталось слева
		double row = 0;                      // тиков в строке
		bool joined = false;                 // продолжает предыдущий
		bool reused = false;                 // паттерн стоит в песне не один раз
		bool mute = false;
		bool silent = false;                 // только ведёт состояние канала
	};
	std::vector<PatternRun> ClipRuns(const Timeline::Data &data, const std::vector<size_t> &clips) const;
	std::vector<PatternRun> SongRuns(const std::set<ORDERINDEX> &orders) const;
	bool RunsToTracks(Timeline::Data &data, const std::vector<PatternRun> &runs, int from) const;
	bool ChannelToNotes(Timeline::Data &data, const std::vector<PatternRun> &passes, CHANNELINDEX chn, uint16 track) const;
	void BlocksToTracks(std::set<ORDERINDEX> orders);
	void NoRoom();
	void ZoomToFit(bool editor);
	CPoint ScreenPos(CPoint point) const { ClientToScreen(&point); return point; }
	bool OnKey(UINT key);
	void SelectAll(bool notes);

	BOOL PreTranslateMessage(MSG *msg) override;
	void PostNcDestroy() override;
	afx_msg int OnCreate(LPCREATESTRUCT cs);
	afx_msg void OnDestroy();
	afx_msg LRESULT OnFrame(WPARAM, LPARAM);
	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnMouseHWheel(UINT flags, short delta, CPoint point);
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint point);
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint point);
	afx_msg void OnLButtonUp(UINT flags, CPoint point);
	afx_msg void OnRButtonDown(UINT flags, CPoint point);
	afx_msg void OnRButtonUp(UINT flags, CPoint point);
	afx_msg void OnMButtonDown(UINT flags, CPoint point);
	afx_msg void OnMButtonUp(UINT flags, CPoint point);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg void OnCaptureChanged(CWnd *wnd);
	afx_msg void OnDropFiles(HDROP drop);
	afx_msg void OnKillFocus(CWnd *next);
	afx_msg LRESULT OnMidiMsg(WPARAM midiData, LPARAM);
	afx_msg LRESULT OnDragonDropping(WPARAM drop, LPARAM info);
	afx_msg BOOL OnSetCursor(CWnd *wnd, UINT hit, UINT message);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
