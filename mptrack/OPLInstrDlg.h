/*
 * OPLInstrDlg.h
 * -------------
 * Purpose: Editor for OPL-based synth instruments
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "DialogBase.h"
#include "GpuLayer.h"
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <vector>
#include "../soundlib/Snd_defs.h"
#include "../soundlib/FMOperatorState.h"

OPENMPT_NAMESPACE_BEGIN

namespace RandomSound { struct Browser; }

class CSoundFile;

// Огибающая оператора: форма и где на ней звучащая нота.
class FMEnvelopeShape
{
public:
	// Возвращают true, если что-то изменилось.
	// Регистры оператора YM2612 / YM2151: AR, D1R, D1L, D2R, RR.
	bool SetEnvelope(int ar, int d1r, int d1l, int d2r, int rr, bool opm);
	// OPL: AR, DR, SL, RR 0-15 и флаг удержания (EGT).
	bool SetOPLEnvelope(int ar, int dr, int sl, int rr, bool sustainOn);
	// OFM8: скорости 0-255, уровень удержания 0-127.
	bool SetOFM8Envelope(int ar, int dr, int sl, int sr, int rr);
	void Track(const FMOperatorState &state);
	// Маленький рисунок во всю ширину: доли от 0 до 1, now — где нота, −1 — нет.
	struct Picture
	{
		std::array<float, 5> x{}, y{};
		float now = -1.0f;
	};
	Picture GetPicture() const;

protected:
	int m_ar = 31, m_d1r = 0, m_d1l = 0, m_d2r = 0, m_rr = 15;
	bool m_opm = false, m_opl = false, m_ofm8 = false, m_sustainOn = true;
	int MaxRate() const { return m_ofm8 ? 255 : m_opl ? 15 : 31; }
	int MaxRelease() const { return m_ofm8 ? 255 : 15; }
	int MaxSustain() const { return m_ofm8 ? 127 : 15; }
	FMOperatorState m_state;
	DWORD m_stageTime = 0;
	uint16 m_stageStart = 0;  // ослабление в начале стадии
	struct Layout
	{
		double x0 = 0, y0 = 0, y1 = 0, segment = 0, gap = 0, hold = 0, handle = 0;
		int textHeight = 0;
	};
	struct Times;
	Times GetTimes() const;
	// Точки графика: начало, вершина атаки, конец спада, конец удержания, конец отпускания.
	void Points(const Layout &l, double (&x)[5], double (&y)[5]) const;
	double PositionX(const Layout &l) const;
};

// Схема алгоритма YM2612 / YM2151: какие операторы кого модулируют, какие
// звучат (несущие) и где обратная связь.
class FMAlgorithmView : public CWnd
{
public:
	void Create(CWnd *parent, UINT id);
	void SetAlgorithm(int algorithm, int feedback);
	// OPL: модулятор -> несущая или оба на выход (сложение).
	void SetOPL(bool additive, int feedback);
	// OPL3 в четыре оператора: биты соединения обеих половин голоса.
	void SetOPL4(int connections, int feedback);
	// Какие операторы OPL3 слышны при таком соединении (бит 0 — оператор 1).
	static uint8 OPL4Carriers(int connections);
	int GetAlgorithm() const { return m_algorithm; }
	bool IsOPL() const { return m_opl; }
	bool IsFourOp() const { return m_fourOp; }
	// Выбранный оператор и формы волны: OPL 0-7, YM2414 с FMWaveView::OPZWaves.
	void SetSelection(int op, const std::array<uint8, 4> &waves);
	// Заглушённые операторы перечёркнуты.
	void SetMuted(uint8 mask);
	// Щелчок по оператору; новое соединение (номер алгоритма).
	std::function<void(int op)> m_selectOperator;
	std::function<void(int connections)> m_connect;
	// Правая кнопка: соло, с Shift — мьют.
	std::function<void(int op, bool mute, bool first)> m_toggleOperator;
	std::function<void(int op, int step, bool shift)> m_stepOperator;
	bool WheelStep(short delta, CPoint screenPoint, bool shift);
	// Замок от Random; копия звука оператора другому или обмен.
	std::function<void(int op)> m_toggleLock;
	std::function<void(int from, int to, bool swap)> m_copy;
	// Надписи на узле: частота, громкость и её полоска (0…1).
	struct NodeText
	{
		CString ratio, loudness;
		float level = 0.0f;
		bool silent = false;
	};
	void SetTexts(std::array<NodeText, 4> texts);
	void SetLocked(uint8 mask);
	// Что операторы делают прямо сейчас: узлы светятся, на огибающих видно место ноты.
	void SetStates(const FMOperatorStates &states);
	FMEnvelopeShape &Envelope(int op) { return m_envelopes[op]; }

protected:
	int m_algorithm = 0, m_feedback = 0;
	bool m_opl = false, m_fourOp = false;
	int m_selected = 0;
	std::array<uint8, 4> m_waves{};
	uint8 m_muted = 0, m_locked = 0;
	std::array<NodeText, 4> m_texts;
	std::array<float, 4> m_activity{};
	std::chrono::steady_clock::time_point m_lastActivity{};
	std::array<FMEnvelopeShape, 4> m_envelopes;
	std::array<int, 4> m_positions{};  // где ноты на рисунках, в шестнадцатых долях пикселя
	int m_hover = -1;  // оператор под мышью
	bool m_hoverLock = false, m_tracking = false;
	uint8 m_rightVisited = 0;
	bool m_rightMute = false;
	bool m_copying = false, m_swapping = false;  // тянут с Ctrl или Shift
	// Соединения, которые умеет чип.
	int OptionCount() const;
	const void *OptionAlgo(int index) const;
	uint8 OptionCarriers(int index) const;
	int m_dragFrom = -1;
	bool m_dragging = false;
	CPoint m_dragPoint;
	struct Geometry;
	Geometry GetGeometry() const;
	int NodeAt(const Geometry &g, CPoint point) const;
	int LockAt(const Geometry &g, CPoint point) const;
	int FindConnection(int from, int to) const;
	void PaintInteractive(CPaintDC &dc);
	afx_msg void OnPaint();
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnRButtonDown(UINT flags, CPoint point);
	afx_msg void OnRButtonUp(UINT flags, CPoint point);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg void OnLButtonUp(UINT flags, CPoint point);
	afx_msg void OnCaptureChanged(CWnd *wnd);
	afx_msg void OnMouseLeave();
	afx_msg BOOL OnSetCursor(CWnd *wnd, UINT hitTest, UINT message);
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	GpuPicture m_canvas;
	DECLARE_MESSAGE_MAP()
};

// Цвет линий схем и графиков: цвет выделения, в тёмной теме ярче.
COLORREF FMAccentColor();

// Выбор формы волны OPL и YM2414 картинками.
class FMWaveView : public CWnd
{
public:
	static constexpr int OPZWaves = 8;  // с этого номера идут формы YM2414
	void Create(CWnd *parent, UINT id);
	void SetWave(int wave, int count);
	CString Describe() const;
	std::function<void(int wave)> m_changed;

protected:
	int m_wave = 0, m_count = 8, m_hover = -1;
	CRect Cell(int index) const;
	afx_msg void OnPaint();
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	GpuPicture m_canvas;
	DECLARE_MESSAGE_MAP()
};

// Огибающая одного оператора: атака, спад до уровня удержания, удержание и
// отпускание, с длительностями в миллисекундах по моделям чипов.
class FMEnvelopeView : public CWnd, protected FMEnvelopeShape
{
public:
	void Create(CWnd *parent, UINT id);
	// Регистры оператора YM2612 / YM2151: AR, D1R, D1L, D2R, RR.
	void SetEnvelope(int ar, int d1r, int d1l, int d2r, int rr, bool opm);
	// OPL: AR, DR, SL, RR 0-15 и флаг удержания (EGT).
	void SetOPLEnvelope(int ar, int dr, int sl, int rr, bool sustainOn);
	// OFM8: скорости 0-255, уровень удержания 0-127.
	void SetOFM8Envelope(int ar, int dr, int sl, int sr, int rr);
	// Где огибающая звучащей ноты: вертикальная черта.
	void SetState(const FMOperatorState &state);
	CString Describe() const;
	// Перетаскивание точек графика: новые AR, D1R (DR), D1L (SL), D2R, RR.
	std::function<void(int ar, int d1r, int d1l, int d2r, int rr)> m_changed;
	// Перетаскивание уже что-то изменило: отмена для него записана.
	bool DragContinues() const { return m_drag >= 0 && m_dragChanged; }

protected:
	int m_drag = -1;  // 0 атака, 1 конец спада, 2 конец удержания, 3 отпускание
	int m_hover = -1;
	CPoint m_grab;  // где мышь взяла точку
	bool m_dragChanged = false;
	double m_positionX = -1.0;     // где черта, −1 — нет
	Layout GetLayout() const;
	void SetHover(int handle);
	int HandleAt(CPoint point) const;
	void DragTo(CPoint point);
	afx_msg void OnPaint();
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg void OnLButtonUp(UINT flags, CPoint point);
	afx_msg void OnCaptureChanged(CWnd *wnd);
	afx_msg void OnMouseLeave();
	afx_msg BOOL OnSetCursor(CWnd *wnd, UINT hitTest, UINT message);
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	GpuPicture m_canvas;
	DECLARE_MESSAGE_MAP()
};

class OPLInstrDlg : public DialogBase
{
	CButton m_additive, m_sustain[2], m_scaleEnv[2], m_vibrato[2], m_tremolo[2];
	CSliderCtrl m_feedback, m_attackRate[2], m_decayRate[2], m_sustainLevel[2], m_releaseRate[2], m_volume[2], m_levelScaling[2], m_freqMultiplier[2];
	CComboBox m_waveform[2];
	CSize m_windowSize;                    // размер из ресурсов при нынешнем масштабе экрана
	CSize m_createdSize, m_createdUnits;  // он же и единицы диалога при создании
	CWnd &m_parent;
	HWND m_lastFocusItem = nullptr;
	const CSoundFile &m_sndFile;
	OPLPatch *m_patch = nullptr;
	OPN2Patch *m_opn2Patch = nullptr;
	const bool m_isOPN2;
	void PrepareUndo();
	bool m_sliderDragged = false;   // ползунок тянут мышью
	bool m_sliderUndone = false;    // отмена для этого движения уже записана
	void OPN2ParamsChanged();
	void LayoutOPN2();
	void LayoutOPL();
	void OnDPIChanged() override;
	void OnConvertChip();
	void OnOPLToOPN2();
	void OnOPLToOPM();
	void OnOPLToOPZ();
	void OnYMToOPL();
	void OnToOFM8();
	// Редактор OPL показывает один оператор, выбранный на схеме (0–3). Ползунки
	// держат его половину голоса: операторы 1–2 или 3–4 (m_secondPair).
	enum OPLRow { OPLRowLevel, OPLRowFrequency, OPLRowFeedback, OPLRowAttack, OPLRowDecay, OPLRowSustain, OPLRowRelease, OPLRowKeyScale, OPLRowCount };
	int m_selectedOp = 1, m_layoutOp = -1;
	inline static bool m_showAdvanced = false;  // общее для всех открытых песен
	bool m_layoutAdvanced = false;
	enum YMRow { YMRowLevel, YMRowFrequency, YMRowDetune, YMRowFeedback, YMRowAttack, YMRowDecay, YMRowSustainLevel, YMRowSustainRate, YMRowRelease, YMRowRateScale, YMRowExtra, YMRowFine };
	static constexpr int YMRowLfo = YMRowFine + 3, YMRowCount = YMRowLfo + 7;
	// Подписи и значения строк, одни на все операторы: виден только выбранный.
	CStatic m_rowLabel[YMRowCount], m_rowValue[YMRowCount];
	class Placer;
	void CreateRows(const TCHAR *const *names, int count);
	CString LfoText(int field) const;
	FMWaveView m_waveView;
	CButton m_advancedButton;
	void OnFourOperators();
	void SetOPLConnections(int connections);
	void OnAdvanced();
	const OPLPatch &ShownPatch() const;
	void StorePatch(const OPLPatch &patch);
	void ShowOPLPatch();
	std::shared_ptr<const OPLPatch> *m_oplPair = nullptr;
	OPLVoiceExtra *m_oplExtra = nullptr;
	bool m_secondPair = false;
	CButton m_fourOpCheck;
	HWND m_operatorFrame[2]{};  // рамки модулятора и несущей
	// Десятый ряд оператора: SSG-EG у YM2612, Detune 2 у YM2151. Нарисованных
	// в ресурсах элементов для него нет, они создаются в OnInitDialog.
	CSliderCtrl m_extraSlider[4];
	CButton m_randomButton;
	CComboBox m_randomKind;
	CButton m_randomMix;
	FMAlgorithmView m_algorithmView;
	FMEnvelopeView m_envelopeView[4];
	// Прослушивание: мьют и соло операторов (не сохраняются в файл).
	CButton m_opMuteButton[4], m_opSoloButton[4];
	uint8 *m_opMute = nullptr;
	uint8 m_muteBits = 0, m_soloBits = 0;
	// Замок от Random, хранится в сэмпле.
	CButton m_lockButton, m_copyButton, m_pasteButton;
	uint8 *m_opLock = nullptr;
	uint8 LockedOperators() const;
	void ShowLocks();
	void OnToggleLock(int op);
	void OnLockButton() { OnToggleLock(m_selectedOp); }
	// Звук одного оператора; скопированный — общий для всех открытых песен.
	struct OperatorSound
	{
		enum Chip : uint8 { ChipOPL, ChipOPN2, ChipOPM, ChipOPZ } chip = ChipOPL;
		std::array<uint8, 13> data{};  // регистры оператора, у YM2414 с дополнительными
		bool operator==(const OperatorSound &) const = default;
	};
	inline static std::unique_ptr<const OperatorSound> m_copiedOPL, m_copiedYM;
	OperatorSound GetSound(int op) const;
	void SetSound(int op, const OperatorSound &sound);
	void SoundChanged();
	void OnCopyOperator();
	void OnPasteOperator();
	void CopyOperator(int from, int to, bool swap);
	CString YMFrequencyText(const OPN2Patch &patch, int op) const;
	void OnOperatorListen(UINT id);
	void ApplyOperatorListen();
	void ShowOperatorListen(uint8 *opMute);
	uint8 MutedOperators() const;
	bool m_sweepOn = false;
	void OnToggleOperator(int op, bool mute, bool first);
	void StepOperator(int op, int step, bool shift);
	// Подписи рамок (несущая / модулятор) и графики огибающих по патчу.
	void UpdateOperatorHelp(const OPN2Patch &patch);
	void UpdateOPLHelp(const OPLPatch &patch);
	// YM2612 <-> YM2151 для этого инструмента.
	CButton m_convertButton, m_toOPLButton, m_toOFM8Button;
	// OPL -> YM2612 / YM2151.
	CButton m_toOPN2Button, m_toOPMButton, m_toOPZButton;
	// LFO: флажок AM у каждого оператора и строка над операторами —
	// чувствительность канала, а также общий LFO чипа, если инструмент его задаёт.
	CButton m_amCheck[4];
	// YM2414 (OPZ): форма волны оператора, в ряду флажка AM.
	CComboBox m_opzWave[4];
	// YM2414: тонкий множитель, сдвиг огибающей, реверб (ряды под Detune 2)
	// и способ задания частоты (список в ряду AM).
	CSliderCtrl m_opzSlider[4][3];
	// Чем задана частота оператора YM2414 (OPZFrequencyMode), в ряду AM.
	CComboBox m_opzFreqMode[4];
	OPZExtra *m_opzExtra = nullptr;
	OPZTrack *m_opzTrack = nullptr;  // слежение операторов за нотой
	CSliderCtrl m_lfoSlider[7];
	CButton m_lfoSetChip;
	FMLfo *m_fmLfo = nullptr;
	bool m_isOPM = false;
	// Для чего сделана последняя раскладка YM: при смене инструмента того же размера
	// и того же чипа её не повторяем (около 150 окон).
	CSize m_layoutSize{0, 0};
	bool m_layoutOPM = false, m_layoutOPZ = false;
	enum OPZFrequencyMode { OPZRatio = 0, OPZFixedHz = 1, OPZFollowNote = 2, OPZFixedNote = 3 };
	static OPZFrequencyMode GetFrequencyMode(const OPN2Patch &patch, const OPZTrack *track, int op);
	static void ChangeFrequencyMode(int op, OPZFrequencyMode from, OPZFrequencyMode to, OPN2Patch &patch, OPZExtra &opz, OPZTrack &track);
	// Ползунки Multiplier и Detune у операторов, идущих за нотой, задают ноту и подстройку.
	void UpdateFrequencySliders(const OPN2Patch &patch);
	void UpdateLfoEnable();
	afx_msg void OnExtraClicked(UINT id);
	void CreateExtraControls();
	RandomSound::Browser RandomBrowser();
	void Randomize();
	void RandomizeWild();
	void ApplyYM(const OPN2Patch &patch, const OPZExtra &extra, const OPZTrack &track, const FMLfo &lfo);
	void ApplyOPL(OPLPatch first, OPLPatch second, const OPLVoiceExtra &extra);
	void StoreOPLVoice(OPLPatch first, OPLPatch second);
	void StoreYMVoice(const OPN2Patch &fresh, OPZExtra extra, uint8 vibrato);
	void OnRandomMix();
	void OnRandomKind();

public:
	OPLInstrDlg(CWnd &parent, const CSoundFile &sndFile, bool opn2);
	~OPLInstrDlg();
	void SetEnabled(bool enabled);
	// pair и release — вторая половина голоса OPL3 и скорости отпускания.
	void SetPatch(OPLPatch &patch, std::shared_ptr<const OPLPatch> *pair, OPLVoiceExtra *release, uint8 *opMute, uint8 *opLock);
	// opz — данные YM2414, если инструмент для него (иначе nullptr).
	void SetPatch(OPN2Patch &patch, bool opm, FMLfo &lfo, uint8 *opMute = nullptr, OPZExtra *opz = nullptr, OPZTrack *opzTrack = nullptr, uint8 *opLock = nullptr);
	bool IsOPN2() const { return m_isOPN2; }
	bool WheelStep(short delta, CPoint screenPoint, bool shift) { return m_algorithmView.WheelStep(delta, screenPoint, shift); }
	// Где огибающие звучащей ноты.
	void SetOperatorStates(const FMOperatorStates &states);
	CSize GetMinimumSize() const { return m_windowSize; }
	// Размер при масштабе 100%: компактный, как нарисован редактор OPL.
	CSize GetPreferredSize() const;

protected:
	void ParamsChanged();

	void DoDataExchange(CDataExchange *pDX) override;
	BOOL OnInitDialog() override;
	BOOL PreTranslateMessage(MSG *pMsg) override;
	CString GetToolTipText(UINT id, HWND hwnd) const override;
	void OnOK() override { }
	void OnCancel() override { }
	void OnHScroll(UINT code, UINT, CScrollBar *);
	afx_msg void OnSize(UINT type, int cx, int cy);
	LRESULT OnDragonDropping(WPARAM wParam, LPARAM lParam);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
