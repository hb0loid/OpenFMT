/*
 * OFM8InstrDlg.h
 * --------------
 * Purpose: Editor for OFM8 instruments (OpenFMT's own eight-operator FM synthesizer)
 * Notes  : Окно рисует себя само: у голоса больше двухсот значений, и столько
 *          отдельных элементов Windows создавались бы и обновлялись заметно долго.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "OPLInstrDlg.h"
#include "../soundlib/OFM8Patch.h"

#include <chrono>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace RandomSound { struct Browser; }

class OFM8InstrDlg : public CWnd
{
public:
	OFM8InstrDlg(CWnd &parent);
	~OFM8InstrDlg();
	void SetEnabled(bool enabled);
	void SetPatch(std::shared_ptr<const OFM8Patch> &patch, uint8 &opMute);
	// Громкость операторов прямо сейчас (OFM8::GetActivity): схема светится; states —
	// где их огибающие.
	void SetActivity(const std::array<uint8, OFM8Patch::Operators> &activity, const FMOperatorStates &states);
	// Колесо над значением меняет его; вызывает вид сэмпла, когда курсор над редактором.
	bool WheelStep(short delta, CPoint screenPoint, bool shift);
	CSize GetMinimumSize() const;
	CSize GetPreferredSize() const;
	// Размер изменился сам (открыли или закрыли Advanced).
	std::function<void()> m_resized;
	// Время огибающей на ноте C-5: атаки и спада на units делений (полный размах — 1023).
	static double AttackTime(uint8 rate);
	static double RateTime(uint8 rate, double units);

protected:
	static constexpr int Ops = static_cast<int>(OFM8Patch::Operators);
	enum Row
	{
		RowWave, RowFreqMode, RowRatio, RowDetune, RowBeat, RowLevel,
		RowAttack, RowDecay, RowSustain, RowSustainRate, RowRelease, RowReverb,
		RowRateScale, RowLevelScale, RowEnvShape, RowEnvShift, RowVibrato, RowTremolo, RowVolume,
		NumRows
	};
	enum VoiceRow
	{
		VoiceGain, VoiceVolumeLaw, VoiceClock, VoiceStepped, VoiceClip,
		VoicePitchWave, VoicePitchRate, VoicePitchDepth, VoiceAmpWave, VoiceAmpRate, VoiceAmpDepth, VoiceKeySync, VoiceLfoUnits,
		NumVoiceRows
	};
	enum class Kind : uint8 { None, Operator, Voice, Input, Output, Pan, Mute, Solo, Lock, Copy, Paste, Random, RandomKind, RandomMix, Init, Arrange, Advanced };
	// Link — клетка таблицы связей, Wave — картинка формы волны.
	enum class Style : uint8 { Button, Slider, Choice, Check, Link, Wave };
	struct Cell
	{
		Kind kind = Kind::None;
		int op = 0, row = 0;  // Input: op — кого модулируют, row — кто
		Style style = Style::Button;
		int wave = 0;  // Wave: какую форму выбирает
		CRect rect{0, 0, 0, 0}, control{0, 0, 0, 0}, value{0, 0, 0, 0};  // вся строка, ползунок или поле, значение
		const TCHAR *label = nullptr;
		bool operator==(const Cell &other) const { return kind == other.kind && op == other.op && row == other.row && wave == other.wave; }
		// Значение патча, а не кнопка.
		bool IsValue() const { return kind >= Kind::Operator && kind <= Kind::Pan; }
	};
	struct Range { int low, high; bool inverted; };
	using ChoiceList = std::vector<std::pair<int, const TCHAR *>>;

	CWnd &m_parent;
	std::shared_ptr<const OFM8Patch> *m_holder = nullptr;
	uint8 *m_opMute = nullptr;
	uint8 m_muteBits = 0, m_soloBits = 0;
	// Правая кнопка зажата после соло/мьюта узла: задетые узлы получают то же.
	bool m_rightPaint = false, m_rightMute = false, m_rightOn = false;
	uint8 m_rightDone = 0;
	std::array<float, OFM8Patch::Operators> m_activity{};
	std::chrono::steady_clock::time_point m_lastActivity{};
	OFM8Patch m_patch;
	std::vector<Cell> m_cells;
	struct Graph;
	struct Geometry;
	FMEnvelopeView m_envelope;
	CRect m_graphRect, m_operatorFrame, m_voiceFrame, m_linkFrame, m_hintRect;
	double m_unit = 1.6;  // единица диалога в пикселях, без растяжения
	double m_scaleX = 1.0, m_scaleY = 1.0;
	int m_textHeight = 13;
	int m_selected = 0;
	static inline bool m_showAdvanced = false;
	// Связь на схеме: to — кого меняет, −1 — выход; меньше — конец не закреплён.
	struct Wire
	{
		int from = -1, to = -2;
		bool operator==(const Wire &) const = default;
		explicit operator bool() const { return from >= 0 && to >= -1; }
	};
	// Что на схеме под мышью.
	struct Spot
	{
		enum Type : uint8 { Nothing, Node, Lock, Input, Output, Link } type = Nothing;
		int op = -1;  // Input: −1 — вход Out
		Wire wire;
		bool operator==(const Spot &) const = default;
	};
	enum class Drag : uint8 { None, Move, Wire, Frame, Copy };  // Copy — с Ctrl или Shift на другой оператор
	Spot m_spot;
	Drag m_graphDrag = Drag::None;
	FMOperatorStates m_states;
	GpuPicture m_canvas;
	std::array<FMEnvelopeShape, OFM8Patch::Operators> m_envelopes;  // рисунки в узлах
	std::array<int, OFM8Patch::Operators> m_positions{};            // где на них ноты, в шестнадцатых долях пикселя
	uint8 m_group = 0;       // выделенные вместе операторы
	uint8 m_frameKeep = 0;   // Frame: к чему добавляет рамка (Shift или Ctrl)
	bool m_copySwap = false;  // Copy: поменять местами (Shift), а не скопировать
	bool m_graphMoved = false;  // мышь ушла с места нажатия
	int m_dragOp = -1;          // Move: кого двигают
	Wire m_dragWire;            // Wire: закреплённый конец
	Wire m_loose;               // связь, которую сняли со входа и ещё не отпустили
	CPoint m_graphStart, m_graphPoint, m_graphGrab;
	Cell m_hover, m_drag, m_undoCell;
	CPoint m_dragPoint;
	int m_dragGrab = 0;
	bool m_dragSlider = false;
	bool m_dragging = false, m_dragUndo = false, m_tracking = false;
	DWORD m_undoTime = 0;
	CEdit m_edit;
	Cell m_editCell;

	void Layout();
	void UpdateUnit();
	LRESULT OnDPIChanged(WPARAM, LPARAM);
	Cell CellAt(CPoint point) const;
	void Paint(CDC &dc, const CRect &client);
	void PaintGraph(CDC &dc);
	void PaintCell(CDC &dc, const Cell &cell);
	static Graph Arrange(const std::array<uint8, Ops> &targets, uint8 heard);
	Geometry GetGeometry() const;
	// Притянуть место оператора к ряду, столбцу или шагу соседей; skip — кого не учитывать.
	void Snap(Geometry &geo, float &atX, float &atY, uint8 skip) const;
	std::array<uint8, Ops> Targets() const;
	uint8 HeardMask() const;
	// Операторы, соединённые с выходом, даже если их громкость на нуле.
	uint8 PlacedMask() const;
	// Операторы, на которых скажется действие над op: вся группа, если он в ней.
	uint8 GroupOf(int op) const { return ((m_group >> op) & 1) ? m_group : static_cast<uint8>(1u << op); }
	uint8 FramedMask(const Geometry &geo) const;
	uint8 MutedMask() const { return m_soloBits ? static_cast<uint8>(~m_soloBits) : m_muteBits; }
	Spot SpotAt(const Geometry &geo, CPoint point) const;
	bool IsFree(int op) const;  // ни с кем не соединён, петля на себя не в счёт
	// Связь, в которую встанет свободный оператор, если его отпустить.
	Wire InsertAt(const Geometry &geo) const;
	Wire DropWire(const Geometry &geo) const;
	// Провод отпустят на пустом месте: там встанет свободный оператор. op < 0 — не встанет.
	struct Sprout;
	Sprout GetSprout(Geometry &geo) const;
	int FreeOperator() const;
	Cell WireCell(const Geometry &geo, const Wire &wire) const;
	uint8 &Link(const Wire &wire) { return wire.to < 0 ? m_patch.ops[wire.from].output : m_patch.ops[wire.to].input[wire.from]; }
	uint8 Link(const Wire &wire) const { return wire.to < 0 ? m_patch.ops[wire.from].output : m_patch.ops[wire.to].input[wire.from]; }
	bool IsArranged() const;  // операторы расставляет редактор
	void KeepPlaces();
	void SetPlace(const Geometry &geo, int op);
	void FinishGraphDrag(CPoint point);
	void Select(int op);
	void SelectPlaced();
	void WakeOperator(const Wire &wire);
	void SetLink(const Wire &wire, uint8 strength);
	void ToggleOperator(int op, bool mute);
	void ToggleLock(int op);
	// Звук оператора без связей с другими и места на схеме.
	struct OperatorSound
	{
		OFM8Patch::Operator settings;
		uint8 feedback = 0;
	};
	static inline std::unique_ptr<const OperatorSound> m_copied;  // общий для всех песен
	OperatorSound GetSound(int op) const { return {m_patch.ops[op], m_patch.ops[op].input[op]}; }
	void SetSound(int op, const OperatorSound &sound);
	void PasteOperator();
public:
	// Узлы: Ctrl+C / Ctrl+X / Ctrl+V / Delete / Ctrl+A из вида. false — не наше, пусть обработает вид.
	bool NodeCommand(int command);
protected:
	struct NodeClip
	{
		std::array<OFM8Patch::Operator, OFM8Patch::Operators> ops{};
		uint8 mask = 0;
	};
	static inline std::unique_ptr<const NodeClip> m_nodeClip;  // общий для всех песен
	void CopyNodes();
	bool DeleteNodes();
	bool PasteNodes();
	int CopyTarget(const Geometry &geo) const;
	void ToggleGroup(int op);
	void ShowEnvelope();
	double SliderPosition(const Cell &cell, int value) const;
	int SliderValue(const Cell &cell, double position, bool fine) const;
	CRect ThumbRect(const Cell &cell) const;

	// Значение клетки целым числом — в единицах патча.
	int GetValue(const Cell &cell) const;
	void StoreValue(const Cell &cell, int value);
	Range GetRange(const Cell &cell) const;
	int StepValue(const Cell &cell, int steps, bool fine) const;
	static ChoiceList Choices(const Cell &cell);
	static bool IsToggle(const Cell &cell);
	CString ValueText(const Cell &cell) const;
	CString HintText(const Cell &cell) const;
	CString GraphHintText() const;
	bool ParseText(const Cell &cell, CString text, int &value) const;

	void PrepareUndo();
	void Change(const Cell &cell, int value);
	void Commit();
	void ShowChoices(const Cell &cell);
	void StartEdit(const Cell &cell);
	void FinishEdit(bool store);
	void ApplyMute();
	RandomSound::Browser RandomBrowser();
	void Randomize();
	static OFM8Patch RandomWild();

	BOOL PreTranslateMessage(MSG *msg) override;
	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint point);
	afx_msg void OnLButtonUp(UINT flags, CPoint point);
	afx_msg void OnRButtonDown(UINT flags, CPoint point);
	afx_msg BOOL OnSetCursor(CWnd *wnd, UINT hitTest, UINT message);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg void OnMouseLeave();
	afx_msg void OnCaptureChanged(CWnd *wnd);
	afx_msg void OnEditKillFocus() { FinishEdit(true); }
	// Скрытое поле может снова получить фокус: Windows возвращает его окну,
	// где он был при переключении программ. Тогда клавиши (ноты, Ctrl+Z)
	// уходили в невидимое поле. Не во время правки фокус сразу отдаётся виду.
	afx_msg void OnEditSetFocus() { if(!m_editCell.IsValue()) m_parent.SetFocus(); }
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
