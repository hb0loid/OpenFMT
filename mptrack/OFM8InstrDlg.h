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
#include "../soundlib/OFM8Patch.h"

#include <memory>
#include <utility>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

class OFM8InstrDlg : public CWnd
{
public:
	OFM8InstrDlg(CWnd &parent);
	~OFM8InstrDlg();
	void SetEnabled(bool enabled);
	void SetPatch(std::shared_ptr<const OFM8Patch> &patch, uint8 &opMute);
	// Колесо над значением меняет его; вызывает вид сэмпла, когда курсор над редактором.
	bool WheelStep(short delta, CPoint screenPoint);
	CSize GetMinimumSize() const;
	CSize GetPreferredSize() const;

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
	enum class Kind : uint8 { None, Operator, Voice, Input, Output, Pan, Mute, Solo, Random, Init };
	struct Cell
	{
		Kind kind = Kind::None;
		int op = 0, row = 0;  // Input: op — кого модулируют, row — кто
		CRect rect{0, 0, 0, 0};
		bool operator==(const Cell &other) const { return kind == other.kind && op == other.op && row == other.row; }
		// Значение патча, а не кнопка.
		bool IsValue() const { return kind >= Kind::Operator && kind <= Kind::Pan; }
	};
	struct Range { int low, high; bool inverted; };
	using ChoiceList = std::vector<std::pair<int, const TCHAR *>>;

	CWnd &m_parent;
	std::shared_ptr<const OFM8Patch> *m_holder = nullptr;
	uint8 *m_opMute = nullptr;
	uint8 m_muteBits = 0, m_soloBits = 0;
	OFM8Patch m_patch;
	std::vector<Cell> m_cells;
	CFont m_font, m_boldFont;
	CSize m_layoutSize{0, 0};
	int m_rowHeight = 17, m_labelWidth = 80, m_columnWidth = 60, m_margin = 4;
	int m_pictureTop = 0, m_tableTop = 0, m_hintTop = 0;
	int m_matrixLeft = 0, m_matrixTop = 0, m_matrixLabel = 0, m_matrixColumn = 0, m_voiceTop = 0;
	Cell m_hover, m_drag, m_undoCell;
	CPoint m_dragPoint;
	bool m_dragging = false, m_dragUndo = false, m_tracking = false;
	DWORD m_undoTime = 0;
	CEdit m_edit;
	Cell m_editCell;

	void Layout();
	Cell CellAt(CPoint point) const;
	void Paint(CDC &dc, const CRect &client);
	void DrawWave(CDC &dc, const CRect &rect, const OFM8Patch::Operator &op) const;
	void DrawEnvelope(CDC &dc, const CRect &rect, const OFM8Patch::Operator &op) const;

	// Значение клетки целым числом — в единицах патча.
	int GetValue(const Cell &cell) const;
	void StoreValue(const Cell &cell, int value);
	Range GetRange(const Cell &cell) const;
	int StepValue(const Cell &cell, int steps, bool fine) const;
	static ChoiceList Choices(const Cell &cell);
	static bool IsToggle(const Cell &cell);
	CString ValueText(const Cell &cell) const;
	CString HintText(const Cell &cell) const;
	bool ParseText(const Cell &cell, CString text, int &value) const;

	void PrepareUndo();
	void Change(const Cell &cell, int value);
	void Commit();
	void ShowChoices(const Cell &cell);
	void StartEdit(const Cell &cell);
	void FinishEdit(bool store);
	void ApplyMute();
	void Randomize();

	BOOL PreTranslateMessage(MSG *msg) override;
	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint point);
	afx_msg void OnLButtonUp(UINT flags, CPoint point);
	afx_msg void OnRButtonDown(UINT flags, CPoint point);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg void OnMouseLeave();
	afx_msg void OnCaptureChanged(CWnd *wnd);
	afx_msg void OnEditKillFocus() { FinishEdit(true); }
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
