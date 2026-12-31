/*
 * KeyZones.h
 * ----------
 * Purpose: Instrument tab, lower panel: which sample plays on which key, as coloured bars above one large keyboard.
 * Notes  : Это только вид на карту инструмента (Keyboard и NoteMap): полосы каждый раз выводятся из неё.
 *          Полоса — соседние клавиши с одним сэмплом и одним правилом высоты: либо сдвиг на
 *          полутоны, либо одна нота на всех. Карта, где правило меняется от клавиши к клавише,
 *          честно распадается на полосы в одну клавишу.
 * Authors: OpenFMT contributors
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "../soundlib/ModInstrument.h"

#include <array>
#include <bitset>
#include <map>
#include <set>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

class CViewInstrument;
class CModDoc;
class CSoundFile;

class CKeyZonesWnd : public CWnd
{
public:
	static constexpr int NumKeys = 128;
	// Ноты клавиш до того, как им задали одну высоту: «по клавишам» возвращает их.
	using OldNotes = std::map<INSTRUMENTINDEX, std::array<uint8, NumKeys>>;

	explicit CKeyZonesWnd(CViewInstrument &view);
	bool Open();
	void Refresh();                          // инструмент или сэмплы изменились
	void SetInstrument(INSTRUMENTINDEX ins);
	bool Command(WPARAM command);            // клавиши «Instrument Note Map»
	void ContextMenu();
	void Zoom(int steps);
	void Scroll(int steps);
	OldNotes &Before() { return m_before; }

	HRESULT get_accName(VARIANT varChild, BSTR *pszName) override;

protected:
	struct Zone
	{
		int first = 0, last = 0;             // клавиши, с нуля
		SAMPLEINDEX sample = 0;
		bool fixed = false;                  // одна нота на всех клавишах
		int value = 0;                       // эта нота, иначе сдвиг в полутонах
	};
	enum class Hit { None, Name, ByKeys, OnePitch, Minus, Value, Plus, Border, Bar, Key };
	struct Spot
	{
		Hit hit = Hit::None;
		int key = -1;                        // у границы — первая клавиша правой полосы
		bool operator==(const Spot &other) const { return hit == other.hit && key == other.key; }
	};

	CModDoc *Doc() const;
	ModInstrument *Instrument() const;
	bool FixedNotes() const;                 // в XM у карты нот нет
	int FirstKey() const;
	int LastKey() const;
	std::vector<Zone> Zones() const;
	Zone ZoneAt(int key) const;
	bool HasRange() const { return m_from >= 0; }
	bool InRange(int key) const { return HasRange() && key >= m_from && key <= m_to; }
	std::vector<Zone> Chosen() const;        // выделенные клавиши кусками полос, без выделения — вся полоса
	Zone Selected() const;                   // они же целиком: первый сэмпл и его высота
	static bool ByNote(const Zone &zone) { return zone.fixed || zone.first == zone.last; }          // высота показана нотой, а не сдвигом
	static int Shown(const Zone &zone) { return (zone.fixed || !ByNote(zone)) ? zone.value : zone.first + NOTE_MIN + zone.value; }
	static uint8 NoteOf(const Zone &zone, int key, int lowest, int highest);
	CString SampleName(SAMPLEINDEX sample) const;
	CString NoteName(int note) const;

	int S(int pixels) const;
	CRect Header() const;
	CRect Bars() const;
	CRect Keys() const;
	int Content() const;                     // ширина всех клавиш при этом увеличении
	int KeyX(int key) const;
	int XKey(int x) const;
	int BlackHeight() const { return Keys().Height() * 62 / 100; }
	CRect HeaderRect(Hit hit) const;
	Spot At(CPoint point) const;
	void Layout();
	void Draw(CDC &dc);
	void DrawHeader(CDC &dc);
	void DrawBar(CDC &dc, const Zone &zone, bool selected);
	void DrawWave(CDC &dc, const CRect &rect, SAMPLEINDEX sample, COLORREF color);
	void DrawKeys(CDC &dc, const std::vector<Zone> &zones);

	void Select(int key);
	void SelectRange(int key);               // от m_anchor до этой клавиши
	void SelectNeighbour(int direction);
	void Changed();
	template<typename Fn> bool Edit(const char *description, Fn fn);
	void SetSample(SAMPLEINDEX sample);
	void SetOnePitch(bool onePitch);
	void SetValue(int value);
	void SetRoot(int key);                   // по клавишам, и на этой звучит исходная высота
	void MoveBorder(const std::vector<Zone> &zones, size_t right, int key);
	void TransposeMap(int amount);
	void TransposeSamples();
	void Remove(bool all);
	void Place(const Spot &spot, const std::vector<SAMPLEINDEX> &samples);
	bool PlaceInstrument(const Spot &spot, const ModInstrument &source);
	template<typename Fn> bool Import(const Spot &spot, Fn load);
	bool Empty() const;                      // ни на одной клавише нет сэмпла
	Spot DropSpot(CPoint point) const;
	bool EnsureInstrument();
	bool DropAll(const Spot &spot, const std::vector<mpt::PathString> &files);
	std::pair<int, int> DropRange(const Spot &spot, size_t count) const;
	void SampleMenu(CPoint point);
	void ValueMenu(CPoint point);
	void Menu(CPoint point, const Spot &spot);
	void PressKey(int key);
	void SetHover(const Spot &spot);
	void SetDrop(const Spot &spot);
	void ScrollTo(int position);

	afx_msg int OnCreate(LPCREATESTRUCT cs);
	afx_msg void OnDestroy();
	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnHScroll(UINT code, UINT pos, CScrollBar *bar);
	afx_msg void OnTimer(UINT_PTR id);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg void OnMouseLeave();
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint point);
	afx_msg void OnLButtonUp(UINT flags, CPoint point);
	afx_msg void OnRButtonUp(UINT flags, CPoint point);
	afx_msg void OnCaptureChanged(CWnd *wnd);
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint point);
	afx_msg BOOL OnSetCursor(CWnd *wnd, UINT hit, UINT message);
	afx_msg void OnDropFiles(HDROP drop);
	afx_msg LRESULT OnDragonDropping(WPARAM drop, LPARAM lParam);
	afx_msg LRESULT OnCustomKeyMsg(WPARAM wParam, LPARAM lParam);
	BOOL PreTranslateMessage(MSG *msg) override;
	DECLARE_MESSAGE_MAP()

	CViewInstrument &m_view;
	INSTRUMENTINDEX m_instrument = 0;
	OldNotes m_before;
	int m_key = NOTE_MIDDLEC - NOTE_MIN;     // выбрана полоса, где лежит эта клавиша
	int m_from = -1, m_to = -1;              // выделенные клавиши, -1 — выбрана полоса
	int m_anchor = NOTE_MIDDLEC - NOTE_MIN, m_head = NOTE_MIDDLEC - NOTE_MIN;
	bool m_selecting = false, m_moved = false;
	CPoint m_down;
	int m_pressed = -1;                      // звучащая под мышью
	double m_zoom = 1;
	int m_scroll = 0;
	Spot m_hover;
	bool m_tracking = false;
	Spot m_drop;
	std::bitset<NumKeys> m_playing;

	// Граница под мышью. Карта каждый раз считается от начальной: вернули границу — вернулось всё.
	bool m_dragging = false, m_dragChanged = false;
	size_t m_dragZone = 0;
	std::vector<Zone> m_dragZones;
	std::array<uint8, NumKeys> m_dragNotes{};
	std::array<SAMPLEINDEX, NumKeys> m_dragSamples{};
};

OPENMPT_NAMESPACE_END
