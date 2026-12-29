/*
 * TimelineNotes.cpp
 * -----------------
 * Purpose: Timeline window: toolbar, instrument list, track headers, note editor (slides, pitch curves, note lanes) and songs without patterns.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "dlg_misc.h"
#include "HighDPISupport.h"
#include "InputHandler.h"
#include "Lang.h"
#include "Mainfrm.h"
#include "MouseConfigDlg.h"
#include "Moddoc.h"
#include "Mptrack.h"
#include "Reporting.h"
#include "TrackerSettings.h"
#include "resource.h"
#include "UpdateHints.h"
#include "../soundlib/FamiTracker.h"
#include "../soundlib/MIDIEvents.h"
#include "../soundlib/mod_specifications.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include <atlbase.h>
#if MPT_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4458)  // declaration of 'x' hides class member
#endif
#ifdef OPENFMT_QT
#include "../shell/qt/vector.h"
#else
#include <gdiplus.h>
#endif
#if MPT_COMPILER_MSVC
#pragma warning(pop)
#endif

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;
using Timeline::Slide;
using Timeline::Ending;

namespace
{
constexpr UINT SearchID = 0x51;

CString Number(double value)
{
	CString s;
	s.Format(_T("%.4g"), value);
	return s;
}

// Свойства выделенных нот. Пустое поле — у нот по-разному, и оно не меняется.
class NoteDialog : public DialogBase
{
public:
	NoteDialog(CWnd *parent, std::vector<Timeline::Note> &notes, std::vector<std::pair<int, CString>> instruments)
		: DialogBase{IDD_TIMELINE_NOTE, parent}, m_notes{notes}, m_instruments{std::move(instruments)} { }

protected:
	struct Field
	{
		int id;
		double low, high;
		std::function<double(const Timeline::Note &)> get;
		std::function<void(Timeline::Note &, double)> set;
	};
	std::vector<Field> Fields() const
	{
		using N = Timeline::Note;
		return {
			{IDC_EDIT1, 0, 100, [](const N &n) { return n.volume * 100.0 / Timeline::MaxVolume; }, [](N &n, double v) { n.volume = static_cast<uint8>(std::lround(v * Timeline::MaxVolume / 100)); }},
			{IDC_EDIT2, -100, 100, [](const N &n) { return n.pan * 100.0 / 64; }, [](N &n, double v) { n.pan = static_cast<int8>(std::lround(v * 64 / 100)); }},
			{IDC_EDIT3, -1200, 1200, [](const N &n) { return n.fine; }, [](N &n, double v) { n.fine = static_cast<int16>(std::lround(v)); }},
			{IDC_EDIT4, 0, 1000, [](const N &n) { return n.glide / Beat; }, [](N &n, double v) { n.glide = static_cast<int32>(std::lround(v * Beat)); }},
			{IDC_EDIT5, 0, 1200, [](const N &n) { return n.vibrato; }, [](N &n, double v) { n.vibrato = static_cast<uint16>(std::lround(v)); }},
			{IDC_EDIT6, 0.1, 25.5, [](const N &n) { return n.vibratoSpeed / 10.0; }, [](N &n, double v) { n.vibratoSpeed = static_cast<uint8>(std::lround(v * 10)); }},
			{IDC_EDIT7, 0, 1000, [](const N &n) { return n.vibratoDelay / Beat; }, [](N &n, double v) { n.vibratoDelay = static_cast<int32>(std::lround(v * Beat)); }},
			{IDC_EDIT8, -60, 60, [](const N &n) { return n.arp1; }, [](N &n, double v) { n.arp1 = static_cast<int8>(std::lround(v)); }},
			{IDC_EDIT9, -60, 60, [](const N &n) { return n.arp2; }, [](N &n, double v) { n.arp2 = static_cast<int8>(std::lround(v)); }},
			{IDC_EDIT10, 1, 255, [](const N &n) { return n.arpSpeed; }, [](N &n, double v) { n.arpSpeed = static_cast<uint8>(std::lround(v)); }},
		};
	}

	BOOL OnInitDialog() override
	{
		DialogBase::OnInitDialog();
		for(const auto &f : Fields())
		{
			const CString text = Number(f.get(m_notes.front()));
			if(std::all_of(m_notes.begin(), m_notes.end(), [&](const auto &n) { return Number(f.get(n)) == text; }))
				SetDlgItemText(f.id, text);
		}
		auto &ins = *static_cast<CComboBox *>(GetDlgItem(IDC_COMBO1)), &slide = *static_cast<CComboBox *>(GetDlgItem(IDC_COMBO2)), &ending = *static_cast<CComboBox *>(GetDlgItem(IDC_COMBO3));
		const auto same = [&](auto field) { return std::all_of(m_notes.begin(), m_notes.end(), [&](const auto &n) { return n.*field == m_notes.front().*field; }); };
		for(const auto &[index, name] : m_instruments)
		{
			const int row = ins.AddString(name);
			ins.SetItemData(row, index);
			if(index == m_notes.front().instrument && same(&Timeline::Note::instrument))
				ins.SetCurSel(row);
		}
		for(const TCHAR *name : {_T("No slide"), _T("Glide: new attack, slides from the previous note"), _T("Legato: the previous note goes on")})
			slide.AddString(Lang::Tr(name));
		if(same(&Timeline::Note::slide))
			slide.SetCurSel(static_cast<int>(m_notes.front().slide));
		for(const TCHAR *name : {_T("Note Off"), _T("Note Fade"), _T("Note Cut")})
			ending.AddString(Lang::Tr(name));
		if(same(&Timeline::Note::ending))
			ending.SetCurSel(static_cast<int>(m_notes.front().ending));
		GetDlgItem(IDC_CHECK1)->EnableWindow(std::any_of(m_notes.begin(), m_notes.end(), [](const auto &n) { return !n.bend.empty(); }));
		return TRUE;
	}

	void OnOK() override
	{
		for(const auto &f : Fields())
		{
			CString text;
			GetDlgItemText(f.id, text);
			text.Trim();
			text.Replace(_T(','), _T('.'));
			// Нетронутое поле не округляет то, что в нём показано.
			if(text.IsEmpty() || text == Number(f.get(m_notes.front())))
			{
				const bool same = std::all_of(m_notes.begin(), m_notes.end(), [&](const auto &n) { return Number(f.get(n)) == text; });
				if(text.IsEmpty() || same)
					continue;
			}
			TCHAR *end = nullptr;
			const double value = _tcstod(text, &end);
			if(end == text.GetString() || *end || !std::isfinite(value))
			{
				GetDlgItem(f.id)->SetFocus();
				static_cast<CEdit *>(GetDlgItem(f.id))->SetSel(0, -1);
				MessageBeep(MB_ICONWARNING);
				return;
			}
			for(auto &n : m_notes)
				f.set(n, std::clamp(value, f.low, f.high));
		}
		const auto &ins = *static_cast<CComboBox *>(GetDlgItem(IDC_COMBO1)), &slide = *static_cast<CComboBox *>(GetDlgItem(IDC_COMBO2));
		if(const int row = ins.GetCurSel(); row >= 0)
			for(auto &n : m_notes)
				n.instrument = static_cast<uint16>(ins.GetItemData(row));
		if(const int row = slide.GetCurSel(); row >= 0)
			for(auto &n : m_notes)
				n.slide = static_cast<Slide>(row);
		if(const int row = static_cast<CComboBox *>(GetDlgItem(IDC_COMBO3))->GetCurSel(); row >= 0)
			for(auto &n : m_notes)
				n.ending = static_cast<Ending>(row);
		if(IsDlgButtonChecked(IDC_CHECK1))
			for(auto &n : m_notes)
				n.bend.clear();
		DialogBase::OnOK();
	}

	std::vector<Timeline::Note> &m_notes;
	std::vector<std::pair<int, CString>> m_instruments;
};
}  // namespace


////////////////////////////////////////////////////////////////////////////////
// Кнопки

void CTimelineWnd::LayoutTools()
{
	CClientDC dc(this);
	auto *oldFont = dc.SelectObject(CMainFrame::GetGUIFont());
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	m_tools.clear();
	CRect bar = Toolbar();
	int x = bar.left + S(6);
	const auto add = [&](int id, const CString &text, const TCHAR *hint, bool on = false, int width = 0, bool enabled = true)
	{
		Tool tool;
		tool.id = id;
		tool.text = Lang::Tr(text);
		tool.hint = hint;
		tool.on = on;
		tool.enabled = enabled;
		const int w = width ? S(width) : dc.GetTextExtent(tool.text).cx + S(20);
		tool.rect = CRect(x, bar.top + S(4), x + w, bar.bottom - S(4));
		x = tool.rect.right + S(4);
		m_tools.push_back(tool);
	};
	CString text = _T("Snap: ");
	if(m_snap == 0)
		text += _T("Row");
	else if(m_snap == 1)
		text += _T("Off");
	else if(m_snap == Timeline::TicksPerBeat)
		text += _T("Beat");
	else
		text.AppendFormat(_T("Beat/%d"), Timeline::TicksPerBeat / m_snap);
	add(ToolPlay, {}, _T("Play or pause (Space)"), m_playing || m_countShown > 0, 36);
	add(ToolStop, {}, _T("Stop"), false, 32);
	add(ToolRecord, {}, _T("Record notes and knobs (Ctrl+R). Right-click: count-in and options"), m_recording, 32);
	if(CanLoop())
		add(ToolLoop, {}, _T("Loop playback: drag along the strip above the ruler to choose the part (Q)"), Loop().Exists() && Loop().on, 32);
	add(ToolTime, {}, _T("Bar, beat and time"), false, 124);
	x += S(6);
	add(ToolFollow, _T("Follow"), _T("The view follows the playing position (F)"), m_follow);
	add(ToolSnap, text, _T("Grid step. Hold Alt to ignore the grid"));
	add(ToolRipple, _T("Ripple"), _T("Deleting, inserting, moving and resizing a segment also moves the following segments of the track (R)"), m_ripple);
	x += S(6);
	add(ToolTempo, Number(sndFile.Order(0).GetDefaultTempo().ToDouble()) + _T(" BPM"), _T("Tempo at the start of the song. The wheel changes it too"));
	text.Format(_T("%d/4"), static_cast<int>(std::lround(BeatsPerBar())));
	add(ToolBar, text, _T("Beats per bar"));
	x += S(6);
	add(ToolInstruments, _T("Instruments"), _T("Show the instrument list"), m_palette);
	add(ToolPatterns, _T("Pattern Track"), _T("Off: the song has no patterns, its length follows the segments"), !Free());
	add(ToolKeys, _T("Keyboard"), _T("Letters and MIDI keys enter notes: step by step, or live while the song plays (K, Esc)"), m_keys);
	add(ToolHelp, _T("?"), _T("Mouse and keys"), false, 26);

	if(CurrentPart())
	{
		Tool full;
		full.id = ToolFull;
		full.hint = _T("The editor on the whole window and back (E). The same: double-click a segment or the bar numbers");
		full.on = Full();
		full.rect = InstrumentButton();
		full.rect.right = full.rect.left - S(6);
		full.rect.left = EditorBar().left + S(6);
		m_tools.push_back(full);
	}
	if(IsNotes())
	{
		bar = EditorBar();
		x = InstrumentButton().right + S(6);
		static constexpr const TCHAR *slides[] = {_T("Slide: Off"), _T("Slide: Glide"), _T("Slide: Legato")};
		const Slide slide = m_notes.empty() ? m_newSlide : m_notes.front().slide;
		add(ToolSlide, slides[static_cast<int>(slide)], _T("How the note comes from the previous one: selected notes or new ones (S)"), slide != Slide::None && !IsDrums(), 0, !IsDrums());
		add(ToolPitch, _T("Pitch Curve"), _T("Draw pitch over the notes: click adds a point, the right button erases (P)"), PitchMode(), 0, !IsDrums());
		add(ToolPitchDraw, _T("Draw"), _T("Draw the pitch of a note by hand, with Shift: a straight line (Shift+P)"), PitchMode() && m_pitchDraw, 0, !IsDrums());
		add(ToolNote, _T("Note..."), _T("Everything about the selected notes: instrument, pan, vibrato, arpeggio (Enter)"), false, 0, !m_notes.empty());
		add(ToolGhosts, _T("Other Parts"), _T("Show the notes of other segments playing here (G)"), m_ghosts && !IsDrums(), 0, !IsDrums());
		add(ToolDrums, _T("Drums"), _T("A row for every drum instead of piano keys (D)"), IsDrums());
	}
	dc.SelectObject(oldFont);
}


const CTimelineWnd::Tool *CTimelineWnd::ToolAt(CPoint point) const
{
	for(const auto &tool : m_tools)
		if(tool.rect.PtInRect(point))
			return &tool;
	return nullptr;
}


CRect CTimelineWnd::ToolRect(int id) const
{
	for(const auto &tool : m_tools)
		if(tool.id == id)
			return tool.rect;
	return {};
}


void CTimelineWnd::DrawTools(CDC &dc)
{
	for(const auto &tool : m_tools)
	{
		const CRect &r = tool.rect;
		if(tool.id == ToolTime)
		{
			Fill(dc, r, RGB(20, 22, 26));
			continue;
		}
		const COLORREF back = tool.on ? ButtonOn : tool.id == m_hover && tool.enabled ? ButtonHot : Button;
		Fill(dc, r, back);
		const CPoint c = r.CenterPoint();
		if(tool.id == ToolPlay && !tool.on)
		{
			for(int i = 0; i < S(10); i++)
				dc.FillSolidRect(c.x - S(4) + i, c.y - S(6) + i * S(6) / S(10), 1, 2 * (S(6) - i * S(6) / S(10)) + 1, RGB(130, 210, 140));
		} else if(tool.id == ToolPlay)
		{
			dc.FillSolidRect(c.x - S(5), c.y - S(6), S(4), S(12), White);
			dc.FillSolidRect(c.x + S(1), c.y - S(6), S(4), S(12), White);
		} else if(tool.id == ToolStop)
		{
			dc.FillSolidRect(c.x - S(5), c.y - S(5), S(10), S(10), Text);
		} else if(tool.id == ToolRecord)
		{
			Gdiplus::Graphics g(dc);
			g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
			const Gdiplus::SolidBrush brush(tool.on ? Gdiplus::Color(255, 255, 255) : Gdiplus::Color(222, 90, 80));
			g.FillEllipse(&brush, static_cast<int>(c.x) - S(6), static_cast<int>(c.y) - S(6), S(12), S(12));
		} else if(tool.id == ToolFull)
		{
			// Развернуть вверх или вернуть вниз.
			Gdiplus::Graphics g(dc);
			g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
			const COLORREF color = tool.on ? White : Text;
			const Gdiplus::Pen pen(Gdiplus::Color(GetRValue(color), GetGValue(color), GetBValue(color)), static_cast<float>(S(2)));
			const float x = static_cast<float>(c.x), y = static_cast<float>(c.y), w = static_cast<float>(S(5)), h = static_cast<float>(tool.on ? S(3) : -S(3));
			const Gdiplus::PointF arrow[]{{x - w, y - h / 2}, {x, y + h}, {x + w, y - h / 2}};
			g.DrawLines(&pen, arrow, 3);
			const float line = tool.on ? y + S(6) : y - S(6);
			g.DrawLine(&pen, x - w, line, x + w, line);
		} else if(tool.id == ToolLoop)
		{
			// Круг со стрелкой.
			Gdiplus::Graphics g(dc);
			g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
			const Gdiplus::Color color = tool.on ? Gdiplus::Color(255, 255, 255) : Gdiplus::Color(GetRValue(Text), GetGValue(Text), GetBValue(Text));
			const Gdiplus::Pen pen(color, static_cast<float>(S(2)));
			const Gdiplus::SolidBrush brush(color);
			const float x = static_cast<float>(c.x), y = static_cast<float>(c.y), r1 = static_cast<float>(S(6)), a1 = static_cast<float>(S(4));
			g.DrawArc(&pen, x - r1, y - r1, r1 * 2, r1 * 2, -30.0f, 290.0f);
			const Gdiplus::PointF tip[]{{x - a1 * 0.2f, y - r1 - a1}, {x + a1, y - r1}, {x - a1 * 0.2f, y - r1 + a1}};
			g.FillPolygon(&brush, tip, 3);
		} else
		{
			DrawText(dc, tool.text, r, tool.enabled ? Text : Dim, DT_CENTER);
		}
	}
	// Подсказка: о том, что под мышью, иначе — о главном.
	CRect hint = Toolbar();
	hint.left = ToolRect(ToolHelp).right + S(12);
	hint.right -= S(8);
	const CString *text = nullptr;
	for(const auto &tool : m_tools)
		if(tool.id == m_hover)
			text = &tool.hint;
	if(text)
		DrawText(dc, *text, hint, Text, DT_RIGHT);
	else if(m_hover == ToolRuler)
		DrawHint(dc, _T("Click or drag: move the cursor.  Drag the strip above: loop this part.  Right-click: menu."), hint, Text);
	else if(m_hover == ToolNoteRuler)
		DrawHint(dc, _T("Click or drag: move the cursor.  Double-click: the editor on the whole window and back."), hint, Text);
	else if(m_hover == ToolMarks)
		DrawHint(dc, _T("Drag: loop this part.  M: marker at the cursor.  Double-click a marker: name.  Right-click: menu."), hint, Text);
	else if(m_hover == ToolStrip)
		DrawHint(dc, _T("Drag patterns: move them, with Ctrl: copy, or drag them onto a track.  Shift+click, Ctrl+click: select several.  Double-click: open."), hint, Text);
	else if(m_hover == ToolOverview)
		DrawHint(dc, _T("The whole song.  Drag: scroll.  Drag an edge of the frame: zoom.  Double-click: show everything."), hint, Text);
	else if(m_keys)
		DrawText(dc, _T("Letters and MIDI keys enter notes: step by step, or live while the song plays (K, Esc)"), hint, Dim, DT_RIGHT);
	else if(Full())
		DrawHint(dc, Lang::Tr(_T("Esc: back to the tracks.")) + _T("  ") + Wheel::Describe(Wheel::Place::Notes), hint, Dim);
	else
		DrawHint(dc, _T("Double-click a track: new segment.  Drag an instrument, a sample or an audio file onto a track.  Right-click: menu."), hint, Dim);
}


// Поверх слоя, на каждом кадре.
void CTimelineWnd::DrawTime(CDC &dc)
{
	const CRect r = ToolRect(ToolTime);
	if(r.IsRectEmpty())
		return;
	const double beat = m_cursor >= 0 ? m_cursor : m_playFrom, bar = BeatsPerBar();
	const double seconds = m_rows.empty() ? 0.0 : Timeline::BeatToTime(m_rows, beat);
	const int ms = static_cast<int>(std::max(0.0, seconds) * 10);
	CString text;
	text.Format(_T("%d.%d   %d:%02d.%d"), static_cast<int>(beat / bar) + 1, static_cast<int>(std::fmod(beat, bar)) + 1, ms / 600, ms / 10 % 60, ms % 10);
	if(m_countShown > 0)
		text.Format(_T("- %d -"), m_countShown);
	auto *old = dc.SelectObject(CMainFrame::GetGUIFont());
	dc.SetBkMode(TRANSPARENT);
	DrawText(dc, text, r, m_recording ? RGB(240, 110, 100) : m_playing ? Accent : Text, DT_CENTER);
	dc.SelectObject(old);
}


bool CTimelineWnd::ClickTool(CPoint point)
{
	const auto *tool = ToolAt(point);
	if(!tool)
		return false;
	if(!tool->enabled)
		return true;
	const CPoint at = ScreenPos(CPoint(tool->rect.left, tool->rect.bottom));
	switch(tool->id)
	{
	case ToolPlay: TogglePlay(); break;
	case ToolStop:
		m_doc.OnPlayerStop();
		StopRecording();
		break;
	case ToolRecord: Record(); break;
	case ToolLoop: ToggleLoop(); break;
	case ToolFollow: m_follow = !m_follow; break;
	case ToolSnap: SnapMenu(); break;
	case ToolRipple: m_ripple = !m_ripple; break;
	case ToolTempo:
		{
			CInputDlg dlg(this, _T("Tempo at the start of the song, BPM:"), 32.0, 1000.0, m_doc.GetSoundFile().Order(0).GetDefaultTempo().ToDouble());
			if(dlg.DoModal() == IDOK)
				SetTempo(dlg.resultAsDouble);
		}
		break;
	case ToolBar:
		{
			CMenu menu;
			menu.CreatePopupMenu();
			for(int i = 1; i <= 12; i++)
				menu.AppendMenu(MF_STRING | (i == std::lround(BeatsPerBar()) ? MF_CHECKED : 0), i, MPT_CFORMAT("{}/4")(i));
			if(const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this); id)
			{
				CSoundFile &sndFile = m_doc.GetSoundFile();
				{
					CriticalSection cs;
					sndFile.m_nDefaultRowsPerBeat = std::max(sndFile.m_nDefaultRowsPerBeat, ROWINDEX(1));
					sndFile.m_nDefaultRowsPerMeasure = sndFile.m_nDefaultRowsPerBeat * id;
				}
				m_doc.SetModified();
				m_doc.UpdateAllViews(nullptr, PatternHint().Data());
				Rebuild();
			}
		}
		break;
	case ToolPatterns: SetFree(!Free()); break;
	case ToolInstruments:
		m_palette = !m_palette;
		PlacePalette();
		break;
	case ToolHelp: ShowHelp(); break;
	case ToolKeys: SetKeys(!m_keys); break;
	case ToolSlide:
		SetSlide(static_cast<Slide>((static_cast<int>(m_notes.empty() ? m_newSlide : m_notes.front().slide) + 1) % 3));
		break;
	case ToolPitch: m_pitchMode = !m_pitchMode; break;
	case ToolPitchDraw: TogglePitchDraw(); break;
	case ToolNote: EditNotes(); break;
	case ToolGhosts: m_ghosts = !m_ghosts; break;
	case ToolDrums: ToggleDrums(); break;
	case ToolFull: ClickFull(); break;
	}
	if(m_hWnd)
		Redraw();
	return true;
}


void CTimelineWnd::SetTempo(double bpm)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	const TEMPO tempo{std::clamp(bpm, 32.0, 1000.0)};
	if(tempo == sndFile.Order(0).GetDefaultTempo())
		return;
	{
		CriticalSection cs;
		// Играющая песня подхватывает новый темп, если его никто не менял по ходу.
		if(sndFile.m_PlayState.m_nMusicTempo == sndFile.Order(0).GetDefaultTempo())
			sndFile.m_PlayState.m_nMusicTempo = tempo;
		sndFile.Order(0).SetDefaultTempo(tempo);
	}
	m_doc.SetModified();
	m_doc.UpdateAllViews(nullptr, SequenceHint().Data());
	Redraw();
}


////////////////////////////////////////////////////////////////////////////////
// Список инструментов

CRect CTimelineWnd::Palette() const
{
	CRect r = Client();
	r.top = Splitter().bottom;
	r.right = r.left + EditorLeft();
	return r;
}


CRect CTimelineWnd::PaletteTab(int tab) const
{
	const CRect r = Palette();
	const int half = r.Width() / 2;
	return CRect(r.left + S(4) + tab * (half - S(3)), r.top + S(4), r.left + S(4) + (tab + 1) * (half - S(3)) - S(2), r.top + S(24));
}


CRect CTimelineWnd::PaletteList() const
{
	CRect r = Palette();
	r.top = std::min<int>(r.bottom, r.top + S(52));
	return r;
}


void CTimelineWnd::PlacePalette()
{
	if(!m_search.m_hWnd)
		return;
	const CRect r = Palette();
	const bool show = m_palette && r.Height() > S(80);
	if(show)
		m_search.SetWindowPos(nullptr, r.left + S(6), r.top + S(29), r.Width() - S(12), S(19), SWP_NOZORDER | SWP_NOACTIVATE);
	m_search.ShowWindow(show ? SW_SHOWNA : SW_HIDE);
	m_paletteScroll = std::clamp(m_paletteScroll, 0, std::max(0, static_cast<int>(PaletteItems().size()) * PaletteRow() - static_cast<int>(PaletteList().Height())));
}


std::vector<int> CTimelineWnd::PaletteItems() const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const bool samples = m_paletteTab == 1 || !sndFile.GetNumInstruments();
	CString text;
	if(m_search.m_hWnd)
		m_search.GetWindowText(text);
	const Search search{text};
	std::vector<int> items;
	const int count = samples ? sndFile.GetNumSamples() : sndFile.GetNumInstruments();
	for(int i = 1; i <= count; i++)
	{
		if(samples ? (!sndFile.GetSample(static_cast<SAMPLEINDEX>(i)).HasSampleData() && !sndFile.GetSample(static_cast<SAMPLEINDEX>(i)).uFlags[CHN_ADLIB]) : !sndFile.Instruments[i])
			continue;
		if(search.Finds(PaletteName(i)))
			items.push_back(i);
	}
	return items;
}


CString CTimelineWnd::PaletteName(int item) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(m_paletteTab == 1 || !sndFile.GetNumInstruments())
	{
		CString s;
		s.Format(_T("%02d: "), item);
		CString name = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.GetSampleName(static_cast<SAMPLEINDEX>(item)));
		if(name.Trim().IsEmpty() && !sndFile.GetNumInstruments())
			name = InstrumentKind(static_cast<INSTRUMENTINDEX>(item));
		else if(name.IsEmpty())
			name = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.GetSample(static_cast<SAMPLEINDEX>(item)).filename);
		return s + name;
	}
	return InstrumentName(static_cast<INSTRUMENTINDEX>(item));
}


int CTimelineWnd::PaletteItemAt(CPoint point) const
{
	if(!m_palette || !PaletteList().PtInRect(point))
		return 0;
	const auto items = PaletteItems();
	const int row = (point.y - PaletteList().top + m_paletteScroll) / PaletteRow();
	return row >= 0 && row < static_cast<int>(items.size()) ? items[row] : 0;
}


void CTimelineWnd::DrawPalette(CDC &dc)
{
	if(!m_palette)
		return;
	const CRect all = Palette(), list = PaletteList();
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	dc.FillSolidRect(all, Panel);
	for(int tab = 0; tab < 2; tab++)
	{
		const CRect r = PaletteTab(tab);
		Fill(dc, r, tab == m_paletteTab ? ButtonOn : Button);
		DrawText(dc, tab ? _T("Samples") : _T("Instruments"), r, tab == m_paletteTab ? White : Text, DT_CENTER);
	}
	Clip clip(dc, list);
	dc.FillSolidRect(list, RGB(26, 28, 33));
	const auto items = PaletteItems();
	const bool instruments = m_paletteTab == 0;
	const INSTRUMENTINDEX pen = PenInstrument();
	int y = list.top - m_paletteScroll;
	for(const int item : items)
	{
		const CRect r(list.left, y, list.right - 1, y + PaletteRow());
		y += PaletteRow();
		if(r.bottom <= list.top || r.top >= list.bottom)
			continue;
		const bool selected = instruments && item == pen;
		const COLORREF color = instruments ? Color(static_cast<INSTRUMENTINDEX>(item)) : RGB(120, 150, 160);
		if(selected)
			dc.FillSolidRect(r, Mix(color, Back, 34));
		dc.FillSolidRect(r.left, r.top + 1, selected ? S(7) : S(4), r.Height() - 2, color);
		const bool plugin = instruments && item <= sndFile.GetNumInstruments() && sndFile.Instruments[item]->nMixPlug;
		DrawName(dc, PaletteName(item), CRect(r.left + S(12), r.top, r.right - (plugin ? S(26) : S(4)), r.bottom), selected ? White : Text);
		if(plugin)
			DrawText(dc, _T("FX"), CRect(r.right - S(24), r.top, r.right - S(6), r.bottom), RGB(110, 176, 208), DT_RIGHT);
	}
	if(items.empty())
		DrawText(dc, sndFile.GetNumSamples() || sndFile.GetNumInstruments() ? _T("Nothing found") : _T("No instruments yet"), CRect(list.left, list.top, list.right, list.top + S(40)), Dim, DT_CENTER);
	const int height = static_cast<int>(items.size()) * PaletteRow();
	if(height > list.Height() && list.Height() > 0)
	{
		const int size = std::max(S(20), MulDiv(list.Height(), list.Height(), height));
		dc.FillSolidRect(list.right - S(4), list.top + MulDiv(m_paletteScroll, list.Height() - size, height - list.Height()), S(3), size, RGB(86, 92, 106));
	}
	dc.FillSolidRect(all.right - 1, all.top, 1, all.Height(), Bar);
}


INSTRUMENTINDEX CTimelineWnd::PenInstrument() const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const int count = sndFile.GetNumInstruments() ? sndFile.GetNumInstruments() : sndFile.GetNumSamples();
	if(m_pen && m_pen <= count && (!sndFile.GetNumInstruments() || sndFile.Instruments[m_pen]))
		return m_pen;
	const auto *part = CurrentPart();
	return part && IsNotes() ? part->instrument : INSTRUMENTINDEX(0);
}


void CTimelineWnd::ClickPalette(CPoint point, bool twice)
{
	for(int tab = 0; tab < 2; tab++)
	{
		if(PaletteTab(tab).PtInRect(point))
		{
			m_paletteTab = tab;
			m_paletteScroll = 0;
			return Redraw();
		}
	}
	const int item = PaletteItemAt(point);
	if(!item)
		return;
	m_dragItem = item;
	if(m_paletteTab == 0)
	{
		m_pen = static_cast<INSTRUMENTINDEX>(item);
		if(twice && IsDrums())
			return AddDrums(m_pen);
		if(twice && IsNotes())
			SetInstrument(m_pen);
	}
	StartDrag(Drag::Palette, point);
	Preview(NOTE_MIDDLEC, m_paletteTab == 0 ? m_pen : INSTRUMENTINDEX(0));
	Redraw();
}


// Отпустили над дорожкой: новый сегмент; над сегментом нот — его инструмент.
void CTimelineWnd::DropPalette(CPoint point)
{
	const CRect tracks = Tracks();
	if(IsDrums() && m_paletteTab == 0 && point.x >= EditorLeft() && point.y >= NoteRuler().top)
		return AddDrums(static_cast<INSTRUMENTINDEX>(m_dragItem));
	if(!tracks.PtInRect(point))
		return;
	DropInstrument(TrackAt(point.y), point, m_dragItem, m_paletteTab == 1);
}


void CTimelineWnd::DropInstrument(int track, CPoint point, int item, bool sample)
{
	if(sample)
		return CreateAudio(track, XBeat(point.x), static_cast<SAMPLEINDEX>(item));
	m_pen = static_cast<INSTRUMENTINDEX>(item);
	if(const int clip = ClipAt(point); clip >= 0)
	{
		const uint16 index = Data().clips[clip].part;
		if(Data().parts[index].target.type != Timeline::TargetType::Notes)
			return;
		Change([&](Timeline::Data &data) { data.parts[index].instrument = m_pen; });
		SelectClip(clip);
		return;
	}
	if(track < static_cast<int>(Timeline::MaxTracks))
		CreateClip(track, XBeat(point.x));
}


void CTimelineWnd::PaletteMenu(CPoint point)
{
	const int item = PaletteItemAt(point);
	if(!item || m_paletteTab != 0)
		return;
	m_pen = static_cast<INSTRUMENTINDEX>(item);
	Redraw();
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (IsNotes() && !m_notes.empty() ? 0 : MF_GRAYED), 1, _T("Use for &Selected Notes"));
	menu.AppendMenu(MF_STRING | (IsNotes() ? 0 : MF_GRAYED), 2, _T("Use for the &Whole Segment"));
	menu.AppendMenu(MF_STRING, 3, _T("&Edit Instrument"));
	const CPoint at = ScreenPos(point);
	switch(menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this))
	{
	case 1:
		{
			const INSTRUMENTINDEX own = CurrentPart()->instrument, ins = m_pen;
			ModifyNotes([&](Timeline::Note &n) { n.instrument = ins == own ? INSTRUMENTINDEX(0) : ins; });
		}
		break;
	case 2: SetInstrument(m_pen); break;
	case 3:
		if(m_doc.GetNumInstruments())
			m_doc.ViewInstrument(m_pen);
		else
			m_doc.ViewSample(static_cast<SAMPLEINDEX>(m_pen));
		break;
	}
}


////////////////////////////////////////////////////////////////////////////////
// Заголовки дорожек

CRect CTimelineWnd::TrackRect(int track, TrackPart part) const
{
	if(Data().IsHidden(track))
		return {};
	const int all = TrackHeight(), y = Tracks().top + TrackRow(track) * all - m_scrollY, right = HeaderWidth();
	const bool folder = Data().IsFolder(track);
	const int left = Data().Folder(track) >= 0 ? S(20) : S(10);
	// На низкой дорожке кнопки стоят посередине, а громкость и панорама не помещаются.
	const int row = all >= S(46) ? y + S(5) : y + (all - S(18)) / 2;
	if(all < S(46) && (part == TrackPart::Volume || part == TrackPart::Pan))
		return {};
	switch(part)
	{
	case TrackPart::Name: return CRect(folder ? S(23) : left, row - S(2), right - S(74), row + S(20));
	case TrackPart::Fold: return folder ? CRect(S(5), row, S(22), row + S(18)) : CRect();
	case TrackPart::Effects: return CRect(right - S(70), row, right - S(49), row + S(18));
	case TrackPart::Mute: return CRect(right - S(47), row, right - S(27), row + S(18));
	case TrackPart::Solo: return CRect(right - S(25), row, right - S(5), row + S(18));
	case TrackPart::Volume: return CRect(left, y + S(27), S(122), y + S(41));
	case TrackPart::Pan: return CRect(S(128), y + S(27), right - S(5), y + S(41));
	default: return CRect(0, y, right, y + all);
	}
}


CTimelineWnd::TrackPart CTimelineWnd::TrackHit(CPoint point, int &track) const
{
	const CRect tracks = Tracks();
	track = -1;
	if(point.x < 0 || point.x >= tracks.left || point.y < tracks.top || point.y >= tracks.bottom)
		return TrackPart::None;
	track = TrackAt(point.y);
	if(track >= TrackCount())
		return TrackPart::None;
	for(const auto part : {TrackPart::Fold, TrackPart::Effects, TrackPart::Mute, TrackPart::Solo, TrackPart::Volume, TrackPart::Pan})
		if(TrackRect(track, part).PtInRect(point))
			return part;
	return TrackPart::Name;
}


// Имя от пользователя не переводится. Данное самой программой лежит в песне по-английски, а видно на языке окна.
CString CTimelineWnd::TrackName(size_t index) const
{
	const auto &tracks = Data().tracks;
	if(index >= tracks.size() || tracks[index].name.empty())
		return Lang::Tr(MPT_CFORMAT("Track {}")(index + 1));
	const CString name = mpt::ToCString(mpt::Charset::UTF8, tracks[index].name), number = name.Left(8) == _T("Channel ") ? name.Mid(8) : CString{};
	const bool own = name == _T("Patterns") || (!number.IsEmpty() && number.SpanIncluding(_T("0123456789")) == number);
	return own ? Lang::Tr(name) : name;
}


// Две тонкие полоски под громкостью и панорамой: левая сторона и правая.
CRect CTimelineWnd::MeterRect(int track) const
{
	const CRect volume = TrackRect(track, TrackPart::Volume);
	if(volume.IsRectEmpty())
		return {};
	return CRect(volume.left, volume.bottom + S(2), HeaderWidth() - S(5), volume.bottom + S(2) + 2 * std::max(S(2), 2) + 1);
}


bool CTimelineWnd::TrackSelected(int track) const
{
	const auto &clips = Data().clips;
	return std::any_of(m_clips.begin(), m_clips.end(), [&](size_t i) { return i < clips.size() && clips[i].track == track; });
}


void CTimelineWnd::SetMetering(bool on)
{
	if(on == m_metering)
		return;
	auto *main = CMainFrame::GetMainFrame();
	if(!main)
		return;
	m_metering = on;
	on ? main->GetChannelScopes().AddUser() : main->GetChannelScopes().RemoveUser();
	m_levels.clear();
	m_levelPeaks.clear();
	m_peakHold.clear();
}


// Шкала индикатора: от −54 до +6 дБ.
static int LevelX(const CRect &r, float level) { return r.left + static_cast<int>((level + 54.0f) / 60.0f * r.Width()); }


void CTimelineWnd::UpdateLevels()
{
	constexpr float Lowest = -54.0f;
	SetMetering(true);
	auto *main = CMainFrame::GetMainFrame();
	if(!main || !m_metering)
		return;
	const bool playing = main->GetModPlaying() == &m_doc && m_cursor >= 0;
	m_levels.resize(Data().tracks.size(), {Lowest, Lowest});
	m_peakHold.resize(m_levels.size());
	m_levelPeaks.resize(m_levels.size(), {Lowest, Lowest});
	// Новая игра — пики с начала; после остановки они остаются видны.
	if(playing && !m_wasMetering)
	{
		std::fill(m_levelPeaks.begin(), m_levelPeaks.end(), std::array<float, 2>{Lowest, Lowest});
		InvalidateRect(CRect(0, Tracks().top, HeaderWidth(), Tracks().bottom), FALSE);
	}
	m_wasMetering = playing;
	const CRect tracks = Tracks();
	const double heard = main->HeardStreamPosition();
	for(size_t t = 0; t < m_levels.size(); t++)
	{
		const auto before = m_levels[t], peaksBefore = m_levelPeaks[t];
		const auto peak = [&]
		{
			std::array<float, 2> level{};
			// Эффекты папки слышат и вложенные дорожки, а без эффектов её уровень — громчайшая из них.
			for(size_t i = t; playing && i < (Data().tracks[t].plugin ? t + 1 : Data().GroupEnd(t)); i++)
			{
				const auto one = main->GetChannelScopes().TrackPeak(static_cast<uint32>(i), heard);
				level = {std::max(level[0], one[0]), std::max(level[1], one[1])};
			}
			return level;
		}();
		for(size_t side = 0; side < 2; side++)
		{
			const float now = std::clamp(20.0f * std::log10(std::max(peak[side], 1e-6f)), Lowest, 6.0f);
			m_levels[t][side] = std::max(now, playing ? before[side] - 0.7f : Lowest);
			auto &top = m_levelPeaks[t][side];
			if(now >= top)
			{
				top = now;
				m_peakHold[t][side] = 180;
			} else if(playing && top <= 0.0f && --m_peakHold[t][side] < 0)
			{
				// Перегрузка (выше 0 дБ) остаётся до следующего пуска, обычный пик — полторы секунды.
				top = std::max(top - 0.35f, m_levels[t][side]);
			}
		}
		CRect r = MeterRect(static_cast<int>(t));
		// Перерисовывать незачем, пока на экране не сдвинулась ни одна точка.
		const auto at = [&](float level) { return LevelX(r, level); };
		bool moved = false;
		for(size_t side = 0; side < 2; side++)
			moved |= at(before[side]) != at(m_levels[t][side]) || at(peaksBefore[side]) != at(m_levelPeaks[t][side]);
		if(moved && r.IntersectRect(r, tracks | CRect(0, tracks.top, HeaderWidth(), tracks.bottom)))
			InvalidateRect(r, FALSE);
	}
}


void CTimelineWnd::DrawLevels(CDC &dc)
{
	const CRect tracks = Tracks();
	Clip clip(dc, CRect(0, tracks.top, HeaderWidth() - 1, tracks.bottom));
	for(size_t t = 0; t < m_levels.size() && t < Data().tracks.size(); t++)
	{
		const CRect r = MeterRect(static_cast<int>(t));
		if(r.IsRectEmpty() || r.bottom <= tracks.top || r.top >= tracks.bottom)
			continue;
		const int height = (r.Height() - 1) / 2;
		const auto at = [&](float level) { return LevelX(r, level); };
		for(int side = 0; side < 2; side++)
		{
			const int y = r.top + side * (height + 1), end = at(m_levels[t][side]);
			if(const float top = t < m_levelPeaks.size() ? m_levelPeaks[t][side] : -54.0f; top > -53.0f)
				dc.FillSolidRect(std::min<int>(at(top), r.right - S(2)), y, S(2), height, top > 0.0f ? RGB(255, 96, 80) : RGB(196, 204, 214));
			const struct { float from; COLORREF color; } zones[] = {{-54.0f, RGB(78, 178, 104)}, {-12.0f, RGB(214, 190, 82)}, {0.0f, RGB(222, 86, 74)}};
			for(size_t z = 0; z < std::size(zones); z++)
			{
				const int left = at(zones[z].from), right = std::min<int>(end, z + 1 < std::size(zones) ? at(zones[z + 1].from) : r.right);
				if(left < right)
					dc.FillSolidRect(left, y, right - left, height, zones[z].color);
			}
		}
	}
}


void CTimelineWnd::DrawHeaders(CDC &dc)
{
	const auto &data = Data();
	const CRect patterns = PatternTrack(), tracks = Tracks(), header(0, Marks().top, HeaderWidth(), tracks.bottom);
	dc.FillSolidRect(header, Panel);
	if(!Free())
		DrawText(dc, _T("Patterns"), CRect(S(10), patterns.top, header.right, patterns.bottom), Text);
	if(const CRect r = PatternMute(); !r.IsRectEmpty())
	{
		const bool muted = AllMuted();
		Fill(dc, r, muted ? RGB(176, 74, 66) : Button);
		DrawText(dc, _T("M"), r, muted ? White : Text, DT_CENTER);
	}
	{
		Clip clip(dc, CRect(0, tracks.top, header.right, tracks.bottom));
		for(int t = 0; t < TrackCount(); t++)
		{
			const CRect all = TrackRect(t, TrackPart::None);
			if(all.bottom <= tracks.top || all.top >= tracks.bottom)
				continue;
			const bool exists = t < static_cast<int>(data.tracks.size());
			const Timeline::Track track = exists ? data.tracks[t] : Timeline::Track{};
			const bool moving = m_drag == Drag::TrackMove && m_dragAt == t && m_dragAt != m_dragFromTrack;
			const int folder = data.Folder(t);
			if(moving)
				dc.FillSolidRect(all, RGB(50, 56, 68));
			else if(TrackSelected(t))
				dc.FillSolidRect(all, RGB(41, 45, 54));
			else if(folder >= 0)
				dc.FillSolidRect(all, RGB(28, 30, 36));
			// Вложенную дорожку слева обводит полоса её папки.
			const int strip = folder >= 0 ? S(10) : 0;
			if(folder >= 0 || data.IsFolder(t))
			{
				const uint32 color = data.tracks[folder >= 0 ? folder : t].color;
				dc.FillSolidRect(0, all.top + (folder >= 0 ? 0 : 1), S(4), all.Height() - 1, color ? color & 0xFFFFFF : RGB(84, 92, 110));
			}
			// Полоска — цвет дорожки, а без него — первого сегмента.
			if(track.color)
				dc.FillSolidRect(strip, all.top + 1, S(4), all.Height() - 2, track.color & 0xFFFFFF);
			for(const auto &c : data.clips)
			{
				if(!track.color && c.track == t && !data.IsFolder(t))
				{
					dc.FillSolidRect(strip, all.top + 1, S(4), all.Height() - 2, ClipColor(c));
					break;
				}
			}
			DrawName(dc, TrackName(t), TrackRect(t, TrackPart::Name), exists ? Text : Dim);
			if(const CRect fold = TrackRect(t, TrackPart::Fold); !fold.IsRectEmpty())
			{
				const float x = static_cast<float>(fold.CenterPoint().x), y = static_cast<float>(fold.CenterPoint().y), a = static_cast<float>(S(4)), b = a * 0.6f;
				const Gdiplus::PointF down[] = {{x - a, y - b}, {x + a, y - b}, {x, y + b}}, right[] = {{x - b, y - a}, {x + b, y}, {x - b, y + a}};
				Gdiplus::Graphics g(dc.m_hDC);
				g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
				Gdiplus::SolidBrush brush(Gdiplus::Color(255, 176, 184, 200));
				g.FillPolygon(&brush, track.folded ? right : down, 3);
			}
			const auto button = [&](TrackPart part, const TCHAR *text, COLORREF color)
			{
				const CRect r = TrackRect(t, part);
				Fill(dc, r, color ? color : Button);
				DrawText(dc, text, r, color ? White : exists ? Text : Dim, DT_CENTER);
			};
			button(TrackPart::Effects, _T("FX"), t == m_effectsTrack ? RGB(92, 108, 138) : track.plugin ? RGB(58, 118, 150) : 0);
			button(TrackPart::Mute, _T("M"), track.mute ? RGB(176, 74, 66) : 0);
			button(TrackPart::Solo, _T("S"), track.solo ? RGB(186, 152, 52) : 0);
			dc.FillSolidRect(0, all.bottom - 1, header.right, 1, Line);
			const CRect volume = TrackRect(t, TrackPart::Volume), pan = TrackRect(t, TrackPart::Pan);
			if(volume.IsRectEmpty())
				continue;
			const COLORREF level = exists ? RGB(56, 92, 130) : RGB(46, 50, 59);
			Fill(dc, volume, RGB(24, 26, 31));
			// Край заливки ярче: он и есть ползунок. Середина отмечена рисками сверху и снизу, чтобы не перечёркивать цифры.
			const COLORREF edge = exists ? RGB(120, 176, 232) : RGB(74, 80, 92);
			const auto notches = [&](const CRect &r)
			{
				dc.FillSolidRect(r.CenterPoint().x, r.top, 1, S(2), RGB(104, 112, 128));
				dc.FillSolidRect(r.CenterPoint().x, r.bottom - S(2), 1, S(2), RGB(104, 112, 128));
			};
			const int filled = static_cast<int>((volume.Width() - 2) * track.volume / Timeline::MaxTrackVolume);
			{
				Clip inner(dc, CRect(volume.left, volume.top, volume.left + 1 + filled, volume.bottom));
				Fill(dc, volume, level);
			}
			notches(volume);
			dc.FillSolidRect(std::max<int>(volume.left + 1 + filled - S(2), volume.left), volume.top + 1, S(2), volume.Height() - 2, edge);
			Fill(dc, pan, RGB(24, 26, 31));
			const int middle = pan.CenterPoint().x, x = middle + static_cast<int>((pan.Width() / 2 - 2) * track.pan);
			if(x != middle)
				dc.FillSolidRect(std::min(middle, x), pan.top + 1, std::abs(x - middle), pan.Height() - 2, level);
			if(!exists || x != middle)
				notches(pan);
			if(x != middle)
				dc.FillSolidRect(x - S(1), pan.top + 1, S(2), pan.Height() - 2, edge);
			if(const CRect meter = MeterRect(t); exists)
			{
				const int height = (meter.Height() - 1) / 2;
				dc.FillSolidRect(meter.left, meter.top, meter.Width(), height, RGB(24, 26, 31));
				dc.FillSolidRect(meter.left, meter.top + height + 1, meter.Width(), height, RGB(24, 26, 31));
			}
			if(exists)
			{
				CString text;
				text.Format(_T("%d%%"), static_cast<int>(std::lround(track.volume * 100)));
				DrawText(dc, text, CRect(volume.left, volume.top, volume.right - S(5), volume.bottom), Text, DT_RIGHT);
				const int side = static_cast<int>(std::lround(track.pan * 100));
				if(side)
					text.Format(side < 0 ? _T("L%d") : _T("R%d"), std::abs(side));
				DrawText(dc, side ? text : CString(_T("C")), pan, side ? Text : Dim, DT_CENTER);
			}
		}
	}
	dc.FillSolidRect(header.right - 1, header.top, 1, header.Height(), Bar);
}


void CTimelineWnd::DragTrackValue(CPoint point)
{
	const bool pan = m_drag == Drag::TrackPan;
	const CRect r = TrackRect(m_dragFromTrack, pan ? TrackPart::Pan : TrackPart::Volume);
	double at = std::clamp((point.x - r.left) / static_cast<double>(std::max<int>(1, r.Width())), 0.0, 1.0);
	// Середина (100 % или центр) цепляется, если не держать Alt.
	if(!Key(VK_MENU) && std::abs(at - 0.5) * r.Width() < S(4))
		at = 0.5;
	Live([&](Timeline::Data &data)
	{
		EnsureTracks(data, m_dragFromTrack + 1);
		auto &track = data.tracks[m_dragFromTrack];
		if(pan)
			track.pan = static_cast<float>(std::round((at * 2 - 1) * 100) / 100);
		else
			track.volume = static_cast<float>(std::round(at * Timeline::MaxTrackVolume * 100) / 100);
	});
	if(RecordsKnobs() && PlayBeat() >= 0)
	{
		const size_t track = m_dragFromTrack;
		const float volume = track < m_before.tracks.size() ? m_before.tracks[track].volume : 1.0f, side = track < m_before.tracks.size() ? m_before.tracks[track].pan : 0.0f;
		TouchKnob({pan ? Timeline::TargetType::TrackPan : Timeline::TargetType::TrackVolume, static_cast<uint16>(track)}, pan ? side : volume);
	}
}


void CTimelineWnd::DragTrackMove(CPoint point)
{
	const int from = m_dragFromTrack;
	const int to = std::clamp(RowTrack((static_cast<int>(point.y - Tracks().top) + m_scrollY) / TrackHeight(), m_before), 0, TrackCount() - 1);
	if(to == m_dragTrack || std::abs(point.y - m_dragFrom.y) < S(4))
		return;
	m_dragTrack = to;
	m_dragAt = from;
	Live([&](Timeline::Data &data)
	{
		if(from == to)
			return;
		EnsureTracks(data, std::max(from, to) + 1);
		auto &tracks = data.tracks;
		const int count = static_cast<int>(data.GroupEnd(from)) - from, folder = data.Folder(from);
		if(to >= from && to < from + count)
			return;
		// Свёрнутую папку перешагивают целиком.
		const int over = from < to && tracks[to].folded ? static_cast<int>(data.GroupEnd(to)) - 1 : to;
		std::vector<int> order;
		for(int t = 0; t < static_cast<int>(tracks.size()); t++)
			if(t < from || t >= from + count)
				order.push_back(t);
		int at = from < to ? over - count + 1 : to;
		const auto nested = [&](int i) { return i < static_cast<int>(order.size()) && tracks[order[i]].nested; };
		if(count > 1)
		{
			// Папка в папку не ложится.
			while(nested(at))
				at++;
		} else
		{
			// Между дорожками папки — значит в неё; под последней остаётся только та, что уже была внутри.
			const int above = at > 0 ? order[at - 1] : -1;
			tracks[from].nested = nested(at) || (folder >= 0 && above >= 0 && data.IsWithin(above, folder));
		}
		for(int i = 0; i < count; i++)
			order.insert(order.begin() + at + i, from + i);
		m_dragAt = at;
		data.ReorderTracks(order);
	});
}


////////////////////////////////////////////////////////////////////////////////
// Ноты

void CTimelineWnd::ModifyNotes(const std::function<void(Timeline::Note &)> &fn)
{
	if(m_notes.empty() || !IsNotes())
		return;
	auto result = m_notes;
	for(auto &n : result)
		fn(n);
	ReplaceNotes(std::move(result));
}


void CTimelineWnd::SetSlide(Slide slide)
{
	if(m_notes.empty())
		m_newSlide = slide;
	else
		ModifyNotes([slide](Timeline::Note &n) { n.slide = slide; });
	Redraw();
}


void CTimelineWnd::EditNotes()
{
	if(m_notes.empty() || !IsNotes())
		return;
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	std::vector<std::pair<int, CString>> instruments;
	instruments.emplace_back(0, Lang::Tr(_T("As in the segment")));
	const int count = sndFile.GetNumInstruments() ? sndFile.GetNumInstruments() : sndFile.GetNumSamples();
	for(int i = 1; i <= count; i++)
		if(!sndFile.GetNumInstruments() || sndFile.Instruments[i])
			instruments.emplace_back(i, InstrumentName(static_cast<INSTRUMENTINDEX>(i)));
	auto notes = m_notes;
	NoteDialog dialog(this, notes, std::move(instruments));
	if(dialog.DoModal() != IDOK)
		return;
	size_t i = 0;
	ModifyNotes([&](Timeline::Note &n) { n = notes[i++]; });
}


void CTimelineWnd::Quantize()
{
	const int32 snap = Snap();
	ModifyNotes([snap](Timeline::Note &n) { n.start = Round(n.start, snap); });
}


void CTimelineWnd::NoteMenu(CPoint point)
{
	if(const int index = NoteAt(point); index >= 0 && !NoteSelected(CurrentPart()->notes[index]))
	{
		m_notes.assign(1, CurrentPart()->notes[index]);
		Redraw();
	}
	const UINT some = m_notes.empty() ? MF_GRAYED : 0;
	const auto slide = [&](Slide s) { return !m_notes.empty() && m_notes.front().slide == s ? MF_CHECKED : 0; };
	const bool bends = std::any_of(m_notes.begin(), m_notes.end(), [](const auto &n) { return !n.bend.empty(); });
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | some, 1, _T("&Properties...\tEnter"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | some | slide(Slide::None), 2, _T("&No Slide"));
	menu.AppendMenu(MF_STRING | some | slide(Slide::Glide), 3, _T("&Glide from the Previous Note\tS"));
	menu.AppendMenu(MF_STRING | some | slide(Slide::Legato), 4, _T("&Legato\tL"));
	menu.AppendMenu(MF_STRING | (bends ? 0 : MF_GRAYED), 5, _T("&Clear Pitch Curve"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | some, 6, _T("&Quantize\tQ"));
	menu.AppendMenu(MF_STRING | (IsDrums() ? MF_GRAYED : some), 7, _T("Octave &Up\tShift+Up"));
	menu.AppendMenu(MF_STRING | (IsDrums() ? MF_GRAYED : some), 8, _T("Octave &Down\tShift+Down"));
	AppendNoteTools(menu);
	menu.AppendMenu(MF_STRING | some, 9, _T("D&elete\tDel"));
	const CPoint at = ScreenPos(point);
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	switch(id)
	{
	case 1: EditNotes(); break;
	case 2:
	case 3:
	case 4: SetSlide(static_cast<Slide>(id - 2)); break;
	case 5: ModifyNotes([](Timeline::Note &n) { n.bend.clear(); }); break;
	case 6: Quantize(); break;
	case 7:
	case 8:
		{
			const int shift = id == 7 ? 12 : -12;
			if(std::all_of(m_notes.begin(), m_notes.end(), [&](const auto &n) { return n.note + shift >= NOTE_MIN && n.note + shift <= NOTE_MAX; }))
				ModifyNotes([shift](Timeline::Note &n) { n.note = static_cast<uint8>(n.note + shift); });
		}
		break;
	case 9: DeleteSelection(); break;
	default: NoteTool(id); break;
	}
}


// Полоса под нотами.
double CTimelineWnd::LaneValue(const Timeline::Note &note) const
{
	double v = 0;
	switch(m_lane)
	{
	case Lane::Volume: v = note.volume / static_cast<double>(Timeline::MaxVolume); break;
	case Lane::Pan: v = (note.pan + 64) / 128.0; break;
	case Lane::Fine: v = (note.fine + 100) / 200.0; break;
	case Lane::Glide: v = note.slide == Slide::None ? 0 : note.glide / (Beat * 2); break;
	case Lane::Vibrato: v = note.vibrato / 200.0; break;
	case Lane::VibratoSpeed: v = note.vibratoSpeed / 120.0; break;
	default: break;
	}
	return std::clamp(v, 0.0, 1.0);
}


void CTimelineWnd::SetLaneValue(Timeline::Note &note, double value) const
{
	value = std::clamp(value, 0.0, 1.0);
	const auto to = [value](double scale, double shift = 0) { return static_cast<int>(std::lround(value * scale + shift)); };
	switch(m_lane)
	{
	case Lane::Volume: note.volume = static_cast<uint8>(std::max(1, to(Timeline::MaxVolume))); break;
	case Lane::Pan: note.pan = static_cast<int8>(std::abs(value - 0.5) < 0.04 ? 0 : to(128, -64)); break;
	case Lane::Fine: note.fine = static_cast<int16>(std::abs(value - 0.5) < 0.04 ? 0 : to(200, -100)); break;
	case Lane::Glide:
		note.glide = to(Beat * 2);
		if(note.slide == Slide::None && note.glide > 0)
			note.slide = Slide::Glide;
		break;
	case Lane::Vibrato: note.vibrato = static_cast<uint16>(to(200)); break;
	case Lane::VibratoSpeed: note.vibratoSpeed = static_cast<uint8>(std::max(1, to(120))); break;
	default: break;
	}
}


CString CTimelineWnd::LaneText(const Timeline::Note &note) const
{
	CString s;
	switch(m_lane)
	{
	case Lane::Volume: s.Format(_T("%d%%"), static_cast<int>(std::lround(note.volume * 100.0 / Timeline::MaxVolume))); break;
	case Lane::Pan: s.Format(_T("%+d%%"), static_cast<int>(std::lround(note.pan * 100.0 / 64))); break;
	case Lane::Fine: s.Format(_T("%+d ct"), note.fine); break;
	case Lane::Glide: s = Number(note.glide / Beat); break;
	case Lane::Vibrato: s.Format(_T("%d ct"), note.vibrato); break;
	case Lane::VibratoSpeed: s.Format(_T("%.1f Hz"), note.vibratoSpeed / 10.0); break;
	default: break;
	}
	return s;
}


const TCHAR *CTimelineWnd::LaneName(Lane lane)
{
	static constexpr const TCHAR *names[] = {_T("Volume"), _T("Pan"), _T("Fine Pitch"), _T("Glide Time"), _T("Vibrato"), _T("Vib. Speed")};
	return names[static_cast<int>(lane)];
}


void CTimelineWnd::DragLane(CPoint point)
{
	const CRect area = VolumeArea();
	const double value = static_cast<double>(area.bottom - point.y) / std::max<int>(1, area.Height() - S(6));
	CriticalSection cs;
	auto &data = m_doc.GetSoundFile().m_timeline;
	auto &notes = data.parts[data.clips[m_current].part].notes;
	// Аккорд: меняется выделенное, если выделение есть под мышью.
	int nearest = S(8);
	bool anySelected = false;
	for(const auto &n : notes)
		nearest = std::min(nearest, std::abs(NoteX(n.start) + S(1) - static_cast<int>(point.x)));
	if(nearest >= S(8))
		return;
	const auto under = [&](const Timeline::Note &n) { return std::abs(NoteX(n.start) + S(1) - static_cast<int>(point.x)) == nearest; };
	for(const auto &n : notes)
		anySelected |= under(n) && NoteSelected(n);
	for(auto &n : notes)
	{
		if(!under(n))
			continue;
		const auto selected = std::find(m_notes.begin(), m_notes.end(), n);
		if(anySelected && selected == m_notes.end())
			continue;
		if(m_drag == Drag::LaneReset)
		{
			const Timeline::Note plain;
			switch(m_lane)
			{
			case Lane::Pan: n.pan = 0; break;
			case Lane::Fine: n.fine = 0; break;
			case Lane::Glide: n.slide = Slide::None; n.glide = plain.glide; break;
			case Lane::Vibrato: n.vibrato = 0; break;
			case Lane::VibratoSpeed: n.vibratoSpeed = plain.vibratoSpeed; break;
			default: n.volume = plain.volume; break;
			}
		} else
		{
			SetLaneValue(n, value);
		}
		if(selected != m_notes.end())
			*selected = n;
		if(m_lane == Lane::Volume)
			m_newVolume = n.volume;
	}
	Redraw();
}


////////////////////////////////////////////////////////////////////////////////
// Кривая высоты

double CTimelineWnd::PitchY(double note) const { return NoteArea().top + (NOTE_MAX - note + 0.5) * KeyHeight() - m_noteScrollY; }
double CTimelineWnd::YPitch(int y) const { return NOTE_MAX + 0.5 - static_cast<double>(y - NoteArea().top + m_noteScrollY) / KeyHeight(); }


// Высота ноты в этом месте вместе с переездом от предыдущей; from — его начало, полутоны.
static double PitchOf(const Timeline::Note &n, double from, double time)
{
	double pitch = n.note + n.fine / 100.0 + n.BendAt(time);
	if(n.slide != Slide::None && time < n.glide)
		pitch += from * (1.0 - time / n.glide);
	return pitch;
}


static double SlideFrom(const Timeline::Part &part, size_t index)
{
	const auto &n = part.notes[index];
	const int previous = n.slide != Slide::None ? part.Previous(index) : -1;
	if(previous < 0)
		return 0;
	const auto &p = part.notes[previous];
	return static_cast<double>(p.note) - n.note + p.BendAt(std::min(p.length, n.start - p.start));
}


std::pair<int, int> CTimelineWnd::BendPointAt(CPoint point) const
{
	const auto *part = CurrentPart();
	if(!part || !NoteArea().PtInRect(point))
		return {-1, -1};
	for(int i = static_cast<int>(part->notes.size()) - 1; i >= 0; i--)
	{
		const auto &n = part->notes[i];
		for(int k = static_cast<int>(n.bend.size()) - 1; k >= 0; k--)
			if(std::abs(NoteX(static_cast<double>(n.start) + n.bend[k].time) - point.x) <= S(6) && std::abs(PitchY(n.note + n.bend[k].value) - point.y) <= S(6))
				return {i, k};
	}
	return {-1, -1};
}


// Нота, чья высота в этом месте ближе всего к мыши; сначала — среди выделенных.
int CTimelineWnd::BendNoteAt(CPoint point) const
{
	const auto *part = CurrentPart();
	if(!part || !NoteArea().PtInRect(point))
		return -1;
	const double time = XNote(point.x), pitch = YPitch(point.y);
	int best = -1;
	double distance = 1e9;
	for(size_t i = 0; i < part->notes.size(); i++)
	{
		const auto &n = part->notes[i];
		if(n.start > time)
			break;
		if(time > static_cast<double>(n.start) + n.length)
			continue;
		const double d = std::abs(PitchOf(n, SlideFrom(*part, i), time - n.start) - pitch) + (NoteSelected(n) || m_notes.empty() ? 0 : 1000);
		if(d < distance)
		{
			distance = d;
			best = static_cast<int>(i);
		}
	}
	return best;
}


void CTimelineWnd::DragBend(CPoint point)
{
	const auto &before = m_before.parts[m_before.clips[m_currentBefore].part].notes[m_bendNote];
	const bool free = Key(VK_MENU);
	Timeline::Bend bend;
	if(m_bendPoint >= 0)
		bend = before.bend[m_bendPoint];
	if(m_bendPoint < 0 || std::abs(point.x - m_dragFrom.x) >= S(3) || std::abs(point.y - m_dragFrom.y) >= S(3))
	{
		bend.time = std::clamp(Round(XNote(point.x), Snap()) - before.start, int32(0), before.length);
		const double value = YPitch(point.y) - before.note;
		bend.value = static_cast<float>(std::clamp(free ? std::round(value * 100) / 100 : std::round(value), -static_cast<double>(Timeline::MaxBend), static_cast<double>(Timeline::MaxBend)));
	}
	m_bendNow = bend;
	Timeline::Note result;
	Live([&](Timeline::Data &data)
	{
		auto &n = data.parts[data.clips[m_currentBefore].part].notes[m_bendNote];
		if(m_bendPoint >= 0)
			n.bend.erase(n.bend.begin() + m_bendPoint);
		// Точка на том же месте — заменяется.
		n.bend.erase(std::remove_if(n.bend.begin(), n.bend.end(), [&](const auto &b) { return b.time == bend.time; }), n.bend.end());
		n.bend.push_back(bend);
		std::stable_sort(n.bend.begin(), n.bend.end(), [](const auto &a, const auto &b) { return a.time < b.time; });
		result = n;
	});
	m_notes.assign(1, result);
}


void CTimelineWnd::TogglePitchDraw()
{
	m_pitchDraw = !m_pitchMode || !m_pitchDraw;
	m_pitchMode = true;
	Redraw();
}


// Рисуется высота одной ноты: той, на которой линия началась. Дальше её концов линия не идёт.
void CTimelineWnd::DrawBend(CPoint point)
{
	if(m_bendNote < 0)
		m_bendNote = BendNoteAt(point);
	if(m_bendNote < 0)
		return;
	const uint16 index = m_before.clips[m_currentBefore].part;
	const auto &before = m_before.parts[index].notes[m_bendNote];
	Timeline::Point now;
	now.time = std::clamp(Round(XNote(point.x), 1) - before.start, int32(0), before.length);
	const double limit = Timeline::MaxBend;
	now.value = static_cast<float>(std::clamp(std::round((YPitch(point.y) - before.note) * 100) / 100, -limit, limit));
	m_bendNow = {now.time, now.value, 0.0f};
	AddStroke(now);

	// Кривая ноты — тот же граф, только в полутонах и от нуля.
	Timeline::Part line;
	if(before.bend.empty() || before.bend.front().time > 0)
		line.points.push_back({});
	for(const auto &b : before.bend)
	{
		Timeline::Point p;
		p.time = b.time;
		p.value = b.value;
		p.curve = b.curve;
		line.points.push_back(p);
	}
	Timeline::Note result;
	Live([&](Timeline::Data &data)
	{
		auto &n = data.parts[index].notes[m_bendNote];
		n.bend.clear();
		for(const auto &p : DrawnPoints(line, true))
			n.bend.push_back({p.time, p.value, p.curve});
		result = n;
	});
	m_notes.assign(1, result);
}


void CTimelineWnd::EraseBend(CPoint point)
{
	const auto [index, at] = BendPointAt(point);
	if(index < 0)
		return;
	CriticalSection cs;
	auto &data = m_doc.GetSoundFile().m_timeline;
	auto &n = data.parts[data.clips[m_current].part].notes[index];
	n.bend.erase(n.bend.begin() + at);
	m_notes.assign(1, n);
	Redraw();
}


////////////////////////////////////////////////////////////////////////////////
// Вид для барабанов: строка на удар

// Набор — инструмент, где отдельные клавиши играют свои сэмплы без пересчёта высоты. Иначе хватит одной строки.
std::vector<Timeline::DrumRow> CTimelineWnd::KitRows(INSTRUMENTINDEX instrument) const
{
	std::vector<Timeline::DrumRow> rows;
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const ModInstrument *ins = sndFile.GetNumInstruments() && instrument <= sndFile.GetNumInstruments() ? sndFile.Instruments[instrument] : nullptr;
	std::set<SAMPLEINDEX> known;
	for(int i = 0; ins && i < static_cast<int>(ins->Keyboard.size()); i++)
	{
		const SAMPLEINDEX smp = ins->Keyboard[i];
		if(!smp || smp > sndFile.GetNumSamples() || known.count(smp) || !(sndFile.GetSample(smp).HasSampleData() || sndFile.GetSample(smp).uFlags[CHN_ADLIB]))
			continue;
		const auto melodic = [&](int a) { return a >= 0 && a + 1 < static_cast<int>(ins->Keyboard.size()) && ins->Keyboard[a] == smp && ins->Keyboard[a + 1] == smp && ins->NoteMap[a + 1] == ins->NoteMap[a] + 1; };
		if(melodic(i) || melodic(i - 1))
			continue;
		known.insert(smp);
		rows.push_back({instrument, static_cast<uint8>(NOTE_MIN + i)});
	}
	if(rows.size() < 2)
		rows.assign(1, {instrument, NOTE_MIDDLEC});
	return rows;
}


CString CTimelineWnd::DrumName(const Timeline::DrumRow &row) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const auto &rows = CurrentPart()->drums;
	const auto sample = [&](const Timeline::DrumRow &r) { return sndFile.GetNumInstruments() && r.instrument <= sndFile.GetNumInstruments() && sndFile.Instruments[r.instrument] ? sndFile.Instruments[r.instrument]->Keyboard[r.note - NOTE_MIN] : SAMPLEINDEX(0); };
	const bool shared = std::any_of(rows.begin(), rows.end(), [&](const auto &r) { return r != row && r.instrument == row.instrument; });
	if(!shared)
		return InstrumentName(row.instrument);
	const SAMPLEINDEX smp = sample(row);
	const bool pitches = std::any_of(rows.begin(), rows.end(), [&](const auto &r) { return r != row && r.instrument == row.instrument && sample(r) == smp; });
	CString name = smp ? mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.GetSampleName(smp)) : CString();
	if(name.IsEmpty())
		name = InstrumentName(row.instrument);
	if(pitches || !smp)
		name = mpt::ToCString(sndFile.GetNoteName(static_cast<ModCommand::NOTE>(row.note))) + _T("  ") + name;
	return name;
}


void CTimelineWnd::ToggleDrums()
{
	if(!IsNotes())
		return;
	const uint16 index = Data().clips[m_current].part;
	const bool on = CurrentPart()->drums.empty();
	std::vector<Timeline::DrumRow> rows;
	if(on && CurrentPart()->instrument)
	{
		rows = KitRows(CurrentPart()->instrument);
		// Не набор: строка нужна, только если играть больше нечего.
		if(rows.size() == 1 && !CurrentPart()->notes.empty())
			rows.assign(1, CurrentPart()->RowOf(CurrentPart()->notes.front()));
	}
	if(on && rows.empty())
		rows = KitRows(DefaultInstrument());
	Change([&](Timeline::Data &data) { data.parts[index].drums = rows; });
	ClearSelection();
	ScrollToNotes();
	Redraw();
}


void CTimelineWnd::AddDrums(INSTRUMENTINDEX instrument)
{
	if(!IsDrums() || !instrument)
		return;
	const uint16 index = Data().clips[m_current].part;
	const auto rows = KitRows(instrument);
	Change([&](Timeline::Data &data) { data.parts[index].drums.insert(data.parts[index].drums.end(), rows.begin(), rows.end()); });
	m_noteScrollY = MaxNoteScroll();
	Redraw();
}


void CTimelineWnd::PreviewRow(int row)
{
	if(IsDrums())
		Preview(CurrentPart()->drums[row].note, CurrentPart()->drums[row].instrument);
	else
		Preview(static_cast<uint8>(NOTE_MAX - row));
}


void CTimelineWnd::DrumMenu(CPoint point)
{
	const int index = RowAt(point.y);
	const auto row = CurrentPart()->drums[index];
	const uint16 p = Data().clips[m_current].part;
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING, 1, _T("Change &Instrument..."));
	menu.AppendMenu(MF_STRING | (row.note < NOTE_MAX ? 0 : MF_GRAYED), 2, _T("Semitone Up"));
	menu.AppendMenu(MF_STRING | (row.note > NOTE_MIN ? 0 : MF_GRAYED), 3, _T("Semitone Down"));
	menu.AppendMenu(MF_STRING | (row.note + 12 <= NOTE_MAX ? 0 : MF_GRAYED), 4, _T("Octave Up"));
	menu.AppendMenu(MF_STRING | (row.note - 12 >= NOTE_MIN ? 0 : MF_GRAYED), 5, _T("Octave Down"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (index > 0 ? 0 : MF_GRAYED), 6, _T("Move Up"));
	menu.AppendMenu(MF_STRING | (index + 1 < RowCount() ? 0 : MF_GRAYED), 7, _T("Move Down"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, 8, _T("&Select Notes"));
	menu.AppendMenu(MF_STRING, 9, _T("&Delete the Row and Its Notes"));
	const CPoint at = ScreenPos(point);
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	auto to = row;
	switch(id)
	{
	case 0: return;
	case 1:
		if(const int instrument = ChooseInstrument(at, row.instrument); instrument)
			to.instrument = static_cast<INSTRUMENTINDEX>(instrument);
		break;
	case 2: to.note++; break;
	case 3: to.note--; break;
	case 4: to.note += 12; break;
	case 5: to.note -= 12; break;
	case 6:
	case 7:
		Change([&](Timeline::Data &data) { std::swap(data.parts[p].drums[index], data.parts[p].drums[index + (id == 6 ? -1 : 1)]); });
		return;
	case 8:
		ClearSelection();
		for(const auto &note : CurrentPart()->notes)
			if(CurrentPart()->RowOf(note) == row)
				m_notes.push_back(note);
		return Redraw();
	case 9:
		ClearSelection();
		Change([&](Timeline::Data &data)
		{
			auto &part = data.parts[p];
			part.notes.erase(std::remove_if(part.notes.begin(), part.notes.end(), [&](const auto &n) { return part.RowOf(n) == row; }), part.notes.end());
			part.drums.erase(part.drums.begin() + index);
		});
		return;
	}
	if(to == row)
		return;
	ClearSelection();
	Change([&](Timeline::Data &data)
	{
		auto &part = data.parts[p];
		for(auto &n : part.notes)
			if(part.RowOf(n) == row)
				part.SetRow(n, to);
		part.drums[index] = to;
	});
	if(id < 6)
	{
		Preview(to.note, to.instrument);
		PreviewOff();
	}
}


////////////////////////////////////////////////////////////////////////////////
// Рисование нот

void CTimelineWnd::DrawKeys(CDC &dc)
{
	const CRect area = NoteArea();
	const int keys = area.left, left = EditorLeft();
	Clip clip(dc, CRect(left, area.top, keys, area.bottom));
	if(IsDrums())
	{
		const auto &rows = CurrentPart()->drums;
		dc.FillSolidRect(left, area.top, keys - left, area.Height(), Panel);
		for(int i = 0; i < static_cast<int>(rows.size()); i++)
		{
			const CRect r(left, RowY(i), keys, RowY(i + 1) - 1);
			if(r.bottom < area.top || r.top > area.bottom)
				continue;
			const bool lit = rows[i].note == m_heardNote && rows[i].instrument == m_heardInstr;
			dc.FillSolidRect(r, lit ? ButtonOn : Button);
			dc.FillSolidRect(r.left, r.top, S(4), r.Height(), Color(rows[i].instrument));
			DrawName(dc, DrumName(rows[i]), CRect(r.left + S(9), r.top, r.right - S(3), r.bottom), Text);
		}
		DrawText(dc, _T("+ Add a drum"), CRect(left + S(9), RowY(RowCount()), keys - S(3), RowY(RowCount() + 1)), Dim);
		return;
	}
	const COLORREF own = Color(CurrentPart()->instrument);
	for(int n = NOTE_MIN; n <= NOTE_MAX; n++)
	{
		const int y = NoteY(n), pc = (n - NOTE_MIN) % 12;
		if(y + KeyHeight() < area.top || y > area.bottom)
			continue;
		const bool dark = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10, lit = n == m_heardNote;
		dc.FillSolidRect(left, y, keys - left, KeyHeight(), lit && !dark ? own : RGB(214, 216, 222));
		if(dark)
			dc.FillSolidRect(left, y, (keys - left) * 3 / 5, KeyHeight(), lit ? own : RGB(34, 36, 42));
		if(pc == 0 || pc == 5)
			dc.FillSolidRect(left, y + KeyHeight() - 1, keys - left, 1, RGB(120, 120, 128));
		else if(dark)
			dc.FillSolidRect(left + (keys - left) * 3 / 5, y + KeyHeight() / 2, keys - left - (keys - left) * 3 / 5, 1, RGB(150, 152, 160));
		if(pc == 0 && KeyHeight() >= S(7))
			DrawText(dc, mpt::ToCString(m_doc.GetSoundFile().GetNoteName(static_cast<ModCommand::NOTE>(n))), CRect(left, y, keys - S(3), y + KeyHeight()), RGB(60, 60, 70), DT_RIGHT);
	}
}


void CTimelineWnd::DrawNotes(CDC &dc)
{
	const auto &data = Data();
	const auto &current = data.clips[m_current];
	const auto &part = data.parts[current.part];
	const CRect bar = EditorBar(), ruler = NoteRuler(), area = NoteArea(), lane = VolumeArea(), ins = InstrumentButton();
	const COLORREF own = Color(part.instrument);
	Fill(dc, ins, Button);
	dc.FillSolidRect(ins.left, ins.top + 1, S(4), ins.Height() - 2, own);
	DrawName(dc, InstrumentName(part.instrument), CRect(ins.left + S(10), ins.top, ins.right - S(4), ins.bottom), Text);
	CRect hint = bar;
	hint.left = ToolRect(ToolDrums).right + S(12);
	hint.right -= S(8);
	if(NeedsPatterns(part.instrument))
		DrawText(dc, _T("FamiTracker instruments sound only in patterns. Pick another instrument or a sample."), hint, RGB(222, 110, 98), DT_RIGHT);
	else
		DrawHint(dc, PitchMode() ? (m_pitchDraw ? _T("Drag: draw.  Shift: straight line.  Right button: erase.  Ctrl+drag: select.") : _T("Click over a note: add a point.  Drag: move.  Right button: erase.  Alt: between semitones.  Ctrl+drag: select notes."))
: IsDrums() ? _T("Click: add a hit.  Right button: erase.  Right-click a name: its instrument, pitch and place.")
		: _T("Click: add a note.  Right button: erase.  Ctrl+drag: select.  Shift+drag: copy.  Ctrl+right-click: menu."), hint, Dim);

	const int keys = ruler.left, left = EditorLeft();
	dc.FillSolidRect(ruler, Panel);
	const auto black = [](int n) { const int pc = (n - NOTE_MIN) % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; };
	{
		Clip clip(dc, CRect(area.left, ruler.top, area.right, lane.bottom));
		dc.FillSolidRect(area, RGB(26, 28, 33));
		for(int i = 0; IsDrums() && i < RowCount(); i++)
			if(const int y = RowY(i); y < area.bottom && y + KeyHeight() > area.top)
				dc.FillSolidRect(area.left, y, area.Width(), KeyHeight() - 1, i % 2 ? RGB(30, 32, 38) : RGB(35, 38, 44));
		for(int n = IsDrums() ? NOTE_MAX + 1 : NOTE_MIN; n <= NOTE_MAX; n++)
		{
			const int y = NoteY(n), pc = (n - NOTE_MIN) % 12;
			if(y + KeyHeight() < area.top || y > area.bottom)
				continue;
			dc.FillSolidRect(area.left, std::max<int>(y, area.top), area.Width(), KeyHeight(), black(n) ? RGB(26, 28, 33) : RGB(33, 36, 42));
			if(pc == 0 || pc == 5)
				dc.FillSolidRect(area.left, y + KeyHeight() - 1, area.Width(), 1, pc == 0 ? Bar : Line);
		}
		dc.FillSolidRect(lane, RGB(26, 28, 33));
		dc.FillSolidRect(lane.left, lane.top, lane.Width(), 1, Bar);
		DrawTimeGrid(dc, area, lane.bottom);
		if(!IsLaneGraph() && (m_lane == Lane::Pan || m_lane == Lane::Fine))
			dc.FillSolidRect(lane.left, lane.bottom - (lane.Height() - S(6)) / 2, lane.Width(), 1, Bar);
	}
	// Ноты других сегментов, звучащие в это же время.
	if(m_ghosts && !IsDrums())
	{
		Clip clip(dc, area);
		for(const auto &c : data.clips)
		{
			const auto &other = data.parts[c.part];
			if(c.part == current.part || !other.drums.empty() || other.notes.empty() || other.target.type != Timeline::TargetType::Notes || c.start >= current.start + current.length || c.start + c.length <= current.start)
				continue;
			const double shift = static_cast<double>(c.start) - c.offset - current.start + current.offset;
			const double from = std::max<double>(XNote(area.left), c.start - current.start + current.offset), to = std::min<double>(XNote(area.right), static_cast<double>(c.start) + c.length - current.start + current.offset);
			const COLORREF color = Mix(Color(other.instrument), RGB(30, 32, 38), 26), start0 = Mix(Color(other.instrument), RGB(30, 32, 38), 55);
			for(int64 loop = std::max(int64(0), static_cast<int64>(std::floor((from - shift) / other.length)) - 1); shift + static_cast<double>(loop) * other.length < to; loop++)
			{
				for(const auto &n : other.notes)
				{
					const double start = shift + static_cast<double>(loop) * other.length + n.start;
					if(n.start >= other.length || start < from - n.length || start < c.start - current.start + current.offset || start >= to)
						continue;
					const int y = NoteY(n.note), x0 = NoteX(start), x1 = NoteX(std::min(start + n.length, to));
					if(y + KeyHeight() > area.top && y < area.bottom)
					{
						dc.FillSolidRect(x0, y + 2, std::max(2, x1 - x0 - 1), KeyHeight() - 4, color);
						if(x1 - x0 > 3)
							dc.FillSolidRect(x0, y + 2, 1, KeyHeight() - 4, start0);
					}
				}
			}
		}
	}
	const double tempoBeat = std::max(0.05, m_rows.empty() ? 0.5 : Timeline::BeatToTime(m_rows, current.start / Beat + 1) - Timeline::BeatToTime(m_rows, current.start / Beat));
	{
		Clip clip(dc, area);
		const bool named = KeyHeight() >= dc.GetTextExtent(_T("C")).cy;
		for(const auto &note : part.notes)
		{
			const CRect r = NoteRect(note);
			if(r.right < area.left || r.left > area.right)
				continue;
			const bool selected = NoteSelected(note);
			const COLORREF color = Color(part.InstrumentOf(note));
			const COLORREF body = Mix(color, Back, (PitchMode() ? 25 : 45) + (PitchMode() ? 25 : 55) * note.volume / Timeline::MaxVolume);
			for(const int arp : {static_cast<int>(note.arp1), static_cast<int>(note.arp2)})
				if(arp && !IsDrums())
					dc.FillSolidRect(r.left, NoteY(note.note + arp) + KeyHeight() / 2 - 1, r.Width() - 1, S(2), Mix(body, Back, 60));
			if(r.bottom < area.top || r.top > area.bottom)
				continue;
			Fill(dc, CRect(r.left, r.top + 1, r.right - 1, r.bottom - 1), body);
			// Тёмный край отделяет ноту от соседней той же высоты и от лежащей под ней.
			if(selected || r.Width() > S(5))
				Frame(dc, CRect(r.left, r.top + 1, r.right - 1, r.bottom - 1), selected ? White : Mix(body, RGB(0, 0, 0), 50), 1);
			if(r.Width() > S(26) && !IsDrums() && named)
			{
				CString text = mpt::ToCString(m_doc.GetSoundFile().GetNoteName(note.note));
				if(note.instrument && r.Width() > S(56))
					text.AppendFormat(_T("  %02d"), note.instrument);
				DrawText(dc, text, CRect(r.left + S(4), r.top, r.right, r.bottom), Ink(body));
			}
		}
		// Линии высоты: слайды, кривые, вибрато.
		Gdiplus::Graphics g(dc.m_hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		g.SetClip(Gdiplus::Rect(area.left, area.top, area.Width(), area.Height()));
		std::vector<Gdiplus::PointF> line;
		for(size_t i = 0; i < part.notes.size() && !IsDrums(); i++)
		{
			const auto &note = part.notes[i];
			if(note.slide == Slide::None && note.bend.empty() && !note.vibrato && !note.fine)
				continue;
			const int x0 = NoteX(note.start), x1 = NoteX(static_cast<double>(note.start) + note.length);
			if(x1 < area.left || x0 > area.right)
				continue;
			const double from = SlideFrom(part, i);
			line.clear();
			for(int x = std::max<int>(x0, area.left - 2); x <= std::min<int>(x1, area.right + 2); x++)
			{
				const double time = std::clamp(XNote(x) - note.start, 0.0, static_cast<double>(note.length));
				double pitch = PitchOf(note, from, time);
				if(note.vibrato && time >= note.vibratoDelay)
					pitch += std::sin((time - note.vibratoDelay) / Beat * tempoBeat * note.vibratoSpeed / 10.0 * 6.283185307) * note.vibrato / 100.0;
				line.push_back(Gdiplus::PointF(static_cast<float>(x), static_cast<float>(PitchY(pitch))));
			}
			if(line.size() < 2)
				continue;
			const bool selected = NoteSelected(note);
			const COLORREF c = Mix(Color(part.InstrumentOf(note)), White, selected ? 20 : 55);
			Gdiplus::Pen shade(Gdiplus::Color(150, 12, 13, 16), static_cast<float>(S(4))), pen(Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)), S(3) / 2.0f);
			g.DrawLines(&shade, line.data(), static_cast<int>(line.size()));
			g.DrawLines(&pen, line.data(), static_cast<int>(line.size()));
			// Легато начинается прямо с предыдущей ноты, глайд — с новой атаки.
			if(note.slide != Slide::None && x0 >= area.left)
			{
				const float y = static_cast<float>(PitchY(PitchOf(note, from, 0))), size = static_cast<float>(S(3));
				Gdiplus::SolidBrush brush(Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)));
				if(note.slide == Slide::Legato)
					g.FillEllipse(&brush, x0 - size, y - size, size * 2, size * 2);
				else
					g.FillRectangle(&brush, x0 - 1.0f, y - size, size, size * 2);
			}
		}
		if(PitchMode())
		{
			for(const auto &note : part.notes)
			{
				const bool selected = NoteSelected(note);
				for(const auto &b : note.bend)
				{
					const float x = static_cast<float>(NoteX(static_cast<double>(note.start) + b.time)), y = static_cast<float>(PitchY(note.note + b.value)), size = static_cast<float>(S(4));
					if(x < area.left - 10 || x > area.right + 10)
						continue;
					const COLORREF c = selected ? White : Color(part.InstrumentOf(note));
					Gdiplus::SolidBrush brush(Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)));
					Gdiplus::Pen edge(Gdiplus::Color(255, 16, 18, 22), 1.5f);
					g.FillEllipse(&brush, x - size, y - size, size * 2, size * 2);
					g.DrawEllipse(&edge, x - size, y - size, size * 2, size * 2);
				}
			}
		}
	}
	if(IsLaneGraph())
	{
		DrawLane(dc, lane);
	} else
	{
		Clip clip(dc, lane);
		const int height = lane.Height() - S(6), middle = lane.bottom - height / 2;
		const bool centred = m_lane == Lane::Pan || m_lane == Lane::Fine;
		for(const auto &note : part.notes)
		{
			const int x = NoteX(note.start), y = lane.bottom - static_cast<int>(height * LaneValue(note));
			if(x < lane.left - S(10) || x > lane.right)
				continue;
			const COLORREF c = NoteSelected(note) ? White : Color(part.InstrumentOf(note));
			if(centred)
				dc.FillSolidRect(x, std::min(y, middle), S(3), std::max(1, std::abs(y - middle)), c);
			else
				dc.FillSolidRect(x, y, S(3), lane.bottom - y, c);
			dc.FillSolidRect(x, y - 1, S(8), 3, c);
		}
	}
	DrawScroll(dc, true);
	DrawKeys(dc);
	// Что в полосе снизу: щелчок открывает список.
	dc.FillSolidRect(CRect(left, lane.top, keys, lane.bottom), Panel);
	const CRect name(left + S(2), lane.top + S(3), keys - S(2), lane.top + S(21));
	Fill(dc, name, Button);
	const CString shown = IsLaneGraph() ? TargetParamName(LaneTarget()) : Lang::Tr(CString(LaneName(m_lane)));
	DrawName(dc, shown, CRect(name.left + S(3), name.top, name.right - S(11), name.bottom), Text);
	for(int i = 0; i < S(4); i++)
		dc.FillSolidRect(name.right - S(10) + i, name.CenterPoint().y - S(2) + i, S(8) - i * 2, 1, Text);
	// За верхний край полосу тянут.
	dc.FillSolidRect(CRect(left, lane.top, lane.right, lane.top + S(2)), Bar);
	for(int i = -2; i <= 2; i++)
		dc.FillSolidRect(CRect(CPoint((lane.left + lane.right) / 2 + i * S(6) - S(1), lane.top - S(1)), CSize(S(3), S(3))), m_drag == Drag::LaneSplit ? White : Dim);
	if(IsLaneGraph())
	{
		if(const CRect draw = LaneDrawButton(); !draw.IsRectEmpty())
		{
			Fill(dc, draw, m_drawMode ? ButtonOn : Button);
			DrawText(dc, _T("Draw"), draw, Text, DT_CENTER);
		}
	} else if(!m_notes.empty() && lane.Height() > S(40))
		DrawText(dc, LaneText(m_notes.front()), CRect(left, lane.top + S(22), keys - S(4), lane.top + S(40)), Dim, DT_RIGHT);
	dc.FillSolidRect(CRect(left, ruler.top, keys, ruler.bottom), Panel);
	if(m_drag == Drag::Bend || (m_drag == Drag::BendDraw && m_bendNote >= 0))
	{
		CString text;
		text.Format(_T("%+.4g"), m_bendNow.value);
		const CRect r(m_dragTo.x + S(12), m_dragTo.y - S(24), m_dragTo.x + S(62), m_dragTo.y - S(6));
		Fill(dc, r, RGB(12, 13, 16));
		DrawText(dc, text, r, White, DT_CENTER);
	}
}


////////////////////////////////////////////////////////////////////////////////
// Ноты с клавиатуры и MIDI

void CTimelineWnd::SetKeys(bool on)
{
	if(!on)
		StopRecording();
	ReleaseKeys();
	m_keys = on;
	m_chord = false;
	if(on)
		ClearSelection();
	Redraw();
}


// Инструменты FamiTracker играет сам чип по паттернам: нотам таймлайна он голосов не даёт.
bool CTimelineWnd::NeedsPatterns(INSTRUMENTINDEX instrument) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(!sndFile.m_famiTracker || !instrument)
		return false;
	SAMPLEINDEX sample = instrument;
	if(sndFile.GetNumInstruments())
	{
		if(instrument > sndFile.GetNumInstruments() || !sndFile.Instruments[instrument])
			return false;
		sample = sndFile.Instruments[instrument]->Keyboard[NOTE_MIDDLEC - NOTE_MIN];
	}
	return sample >= 1 && sample <= FamiTracker::MaxInstruments && sndFile.m_famiTracker->instruments[sample - 1];
}


// Нота этой клавиши в раскладке редактора паттернов.
int CTimelineWnd::KeyIndex(UINT key) const
{
	const auto &commands = *CMainFrame::GetInputHandler()->m_activeCommandSet;
	for(int i = 0; i <= kcCommandSetNumNotes; i++)
	{
		const auto command = static_cast<CommandID>(kcVPStartNotes + i);
		for(int k = 0; k < commands.GetKeyListSize(command); k++)
			if(const auto combination = commands.GetKey(command, k); combination.KeyCode() == key && combination.Modifier() == ModNone)
				return i;
	}
	return -1;
}


int CTimelineWnd::KeyNote(UINT key) const
{
	const int index = KeyIndex(key);
	return index < 0 ? static_cast<int>(NOTE_NONE) : std::clamp(static_cast<int>(m_doc.GetNoteWithBaseOctave(index, DefaultInstrument())), static_cast<int>(NOTE_MIN), static_cast<int>(NOTE_MAX));
}


// volume: 0..256, -1 — громкость новых нот.
void CTimelineWnd::KeyDown(int id, uint8 note, int volume, INSTRUMENTINDEX instrument)
{
	Held key;
	key.note = note;
	key.instrument = instrument ? instrument : DefaultInstrument();
	key.volume = volume < 0 ? m_newVolume : static_cast<uint8>(std::clamp((volume * 100 + 128) / 256, 1, 100));
	if(!key.instrument || m_held.count(id))
		return;
	PlayNoteParam params{note};
	if(m_doc.GetNumInstruments())
		params.Instrument(key.instrument);
	else
		params.Sample(static_cast<SAMPLEINDEX>(key.instrument));
	if(volume >= 0)
		params.Volume(volume);
	key.channel = m_doc.PlayNote(params);
	key.beat = key.last = m_keys ? PressBeat() : -1;
	if(m_keys && key.beat < 0 && CountIn() < 0 && m_drag == Drag::None)
	{
		if(!m_chord)
			m_chordLength = Snap();
		m_chord |= AddNote(Round(m_playFrom * Beat, 1), m_chordLength, key);
	}
	m_held.emplace(id, key);
}


void CTimelineWnd::KeyUp(int id)
{
	const auto it = m_held.find(id);
	if(it == m_held.end())
		return;
	Held key = it->second;
	m_held.erase(it);
	m_doc.NoteOff(key.note, false, key.instrument, key.channel);
	if(key.beat >= 0)
	{
		key.last = std::max(key.last, PlayBeat());
		RecordNote(key);
	}
	if(m_chord && m_held.empty())
	{
		m_chord = false;
		m_playFrom += (m_chordLength - Snap()) / static_cast<double>(Beat);
		MoveCursor(Snap());
	}
}


double CTimelineWnd::CountIn() const
{
	return CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc ? m_doc.GetSoundFile().GetCountIn() : -1.0;
}


// Где песня в момент нажатия. Клавиша, взятая чуть раньше конца отсчёта, — это первая доля.
double CTimelineWnd::PressBeat() const
{
	const double beat = PlayBeat();
	if(beat >= 0 || !m_recording)
		return beat;
	const double left = CountIn();
	const bool running = left < 0 && CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc && !m_doc.GetSoundFile().m_PlayState.m_flags[SONG_PAUSED];
	return running || (left >= 0 && left <= 0.5) ? m_playFrom : -1;
}


void CTimelineWnd::Record()
{
	if(m_drag != Drag::None || !EnsureFormat())
		return;
	if(m_recording)
	{
		m_doc.OnPlayerPause();
		StopRecording();
		return;
	}
	if(!m_keys)
		SetKeys(true);
	if(CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc && !m_doc.GetSoundFile().m_PlayState.m_flags[SONG_PAUSED])
	{
		// Песня уже играет: запись включается на ходу.
		m_recording = true;
		m_take = {};
		StartKnobs();
		ExtendSong(m_cursor);
		return Redraw();
	}
	m_recording = true;
	m_take = {};
	StartKnobs();
	ExtendSong(m_playFrom);
	SeekTo(m_playFrom, true);
	const int perBar = std::max(static_cast<int>(std::lround(BeatsPerBar())), 1);
	CSoundFile::CountIn countIn;
	countIn.beats = std::clamp(static_cast<int>(TrackerSettings::Instance().timelineCountIn), 0, 4) * perBar;
	countIn.perBar = perBar;
	countIn.first = static_cast<int>(m_playFrom + 1e-6) % perBar;
	countIn.seconds = Timeline::BeatToTime(m_rows, m_playFrom + 1) - Timeline::BeatToTime(m_rows, m_playFrom);
	if(!(countIn.seconds > 0.01 && countIn.seconds < 10))
		countIn.seconds = 60.0 / m_doc.GetSoundFile().Order(0).GetDefaultTempo().ToDouble();
	CMainFrame::GetMainFrame()->SetCountIn(countIn);
	m_doc.OnPlayerPlay();
	Redraw();
}


void CTimelineWnd::StopRecording()
{
	if(!m_recording)
		return;
	FollowKeys(-1);
	m_recording = false;
	m_take = {};
	m_doc.CollectTouched(false);
	if(m_drag == Drag::None)
		FinishKnobs(true);
	if(std::exchange(m_doc.GetSoundFile().m_timelineRecordEnd, 0) && BuildOrder())
		Rebuild();
	Redraw();
}


// Песня без паттернов и без своего конца растёт перед записью, иначе повторялась бы под руками.
void CTimelineWnd::ExtendSong(double beat)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	const double bar = BeatsPerBar();
	if(!Free() || Data().song.end || !TrackerSettings::Instance().timelineExtendSong || beat < 0 || m_songEnd - beat > bar)
		return;
	sndFile.m_timelineRecordEnd = Round((beat + bar * 4) * Beat, 1);
	if(BuildOrder())
		Rebuild();
}


void CTimelineWnd::RecordMenu()
{
	auto &settings = TrackerSettings::Instance();
	const int count = settings.timelineCountIn;
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (count == 0 ? MF_CHECKED : 0), 1, _T("No Count-In"));
	menu.AppendMenu(MF_STRING | (count == 1 ? MF_CHECKED : 0), 2, _T("Count-In: 1 Bar"));
	menu.AppendMenu(MF_STRING | (count == 2 ? MF_CHECKED : 0), 3, _T("Count-In: 2 Bars"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (settings.metronomeEnabled ? MF_CHECKED : 0), 4, _T("Metronome"));
	menu.AppendMenu(MF_STRING | (settings.timelineReplaceNotes ? MF_CHECKED : 0), 5, _T("Replace Old Notes"));
	menu.AppendMenu(MF_STRING | (settings.timelineRecordTakes ? MF_CHECKED : 0), 7, _T("Every Pass Is a New Take"));
	menu.AppendMenu(MF_STRING | (settings.timelineRecordKnobs ? MF_CHECKED : 0), 8, _T("Record Knobs into Graphs"));
	menu.AppendMenu(MF_STRING | (settings.timelineExtendSong ? MF_CHECKED : 0), 6, _T("Extend the Song While Recording"));
	const CPoint at = ScreenPos(CPoint(ToolRect(ToolRecord).left, ToolRect(ToolRecord).bottom));
	switch(const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this); id)
	{
	case 1: case 2: case 3: settings.timelineCountIn = id - 1; break;
	case 4:
		settings.metronomeEnabled = !settings.metronomeEnabled;
		CMainFrame::GetMainFrame()->UpdateMetronomeSamples();
		break;
	case 5:
		settings.timelineReplaceNotes = !settings.timelineReplaceNotes;
		settings.timelineRecordTakes = false;
		break;
	case 7:
		settings.timelineRecordTakes = !settings.timelineRecordTakes;
		settings.timelineReplaceNotes = false;
		break;
	case 8: settings.timelineRecordKnobs = !settings.timelineRecordKnobs; break;
	case 6: settings.timelineExtendSong = !settings.timelineExtendSong; break;
	}
}


// Живая запись: начало и длина — по сетке.
void CTimelineWnd::RecordNote(const Held &key)
{
	if(!m_keys || m_drag != Drag::None)
		return;
	const int32 snap = Snap();
	AddNote(Round(key.beat * Beat, snap), std::max(snap, Round((key.last - key.beat) * Beat, snap)), key, true);
}


// Песня прыгнула назад по петле или остановилась: зажатая нота кончается там, где это случилось.
void CTimelineWnd::FollowKeys(double cursor)
{
	std::vector<Held> ended;
	for(auto &[id, key] : m_held)
	{
		if(key.beat < 0)
			continue;
		if(cursor >= key.last - 0.25)
		{
			key.last = std::max(key.last, cursor);
			continue;
		}
		ended.push_back(key);
		key.beat = -1;
	}
	for(const Held &key : ended)
		RecordNote(key);
}


void CTimelineWnd::ReleaseKeys()
{
	for(const auto &[id, key] : m_held)
		m_doc.NoteOff(key.note, false, key.instrument, key.channel);
	m_held.clear();
	m_chord = false;
}


// Нота ложится в открытый сегмент; если место не его — рядом появляется новый.
bool CTimelineWnd::AddNote(int32 at, int32 length, const Held &key, bool live)
{
	if(!EnsureFormat())
		return false;
	ClearSelection();
	const int32 bar = Round(BeatsPerBar() * Beat, 1);
	at = std::max(at, 0);
	const auto fits = [&]
	{
		if(!IsNotes())
			return false;
		const auto &clip = Data().clips[m_current];
		return at >= clip.start && at < clip.start + clip.length + (clip.length == CurrentPart()->length && clip.offset == 0 ? bar : 0);
	};
	if(!fits())
	{
		int track = 0;
		if(IsNotes())
			track = Data().clips[m_current].track;
		else
			while(std::any_of(Data().clips.begin(), Data().clips.end(), [&](const auto &clip) { return clip.track == track; }))
				track++;
		// Сегмент этой же дорожки, который уже лежит в этом месте.
		const auto &clips = Data().clips;
		const auto here = std::find_if(clips.begin(), clips.end(), [&](const auto &clip) { return clip.track == track && at >= clip.start && at < clip.start + clip.length && Data().parts[clip.part].target.type == Timeline::TargetType::Notes; });
		const INSTRUMENTINDEX pen = m_pen;
		if(here != clips.end())
			SelectClip(static_cast<int>(std::distance(clips.begin(), here)));
		else if(track < static_cast<int>(Timeline::MaxTracks))
			CreateClip(track, static_cast<double>(at / bar * bar) / Beat);
		m_pen = pen;
		if(!fits())
			return false;
	}
	const auto &clip = Data().clips[m_current];
	uint16 index = clip.part;
	const auto &part = Data().parts[index];
	Timeline::Note note;
	note.start = at - clip.start + clip.offset;
	if(at < clip.start + clip.length)
		note.start %= part.length;
	note.length = length;
	note.note = key.note;
	note.volume = key.volume;
	note.slide = IsDrums() ? Timeline::Slide::None : m_newSlide;
	if(part.instrument && part.instrument != key.instrument)
		note.instrument = key.instrument;
	const bool newTake = live && TrackerSettings::Instance().timelineRecordTakes && m_take.clips.insert(m_current).second && !part.notes.empty();
	const bool replace = live && !TrackerSettings::Instance().timelineRecordTakes && TrackerSettings::Instance().timelineReplaceNotes;
	if(live)
	{
		m_take.start = m_take.start < 0 ? at : std::min(m_take.start, at);
		m_take.notes.emplace_back(at, part.RowOf(note));
	}
	// Начало прохода в тиках партии: партия могла повториться, стираем только в этом повторе.
	const int32 repeat = at - note.start, from = std::max(m_take.start - repeat, 0), to = note.start + note.length;
	Change([&](Timeline::Data &data)
	{
		if(newTake && AddTake(data, m_current, false))
			index = data.clips[m_current].part;
		auto &target = data.parts[index];
		if(!target.instrument)
			target.instrument = key.instrument;
		auto &notes = target.notes;
		notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const auto &n) { return n.start == note.start && target.RowOf(n) == target.RowOf(note); }), notes.end());
		if(replace)
		{
			const auto own = [&](const auto &n) { return std::find(m_take.notes.begin(), m_take.notes.end(), std::pair{repeat + n.start, target.RowOf(n)}) != m_take.notes.end(); };
			notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const auto &n) { return n.start >= from && n.start < to && !own(n); }), notes.end());
			// Старая нота, которая тянется сюда, кончается там, где начинается новое.
			for(auto &n : notes)
				if(n.start < from && n.start + n.length > from && !own(n))
					n.length = from - n.start;
		}
		notes.push_back(note);
		GrowPart(data, index, bar);
		GrowTail(data, index, note.start + note.length, bar);
	});
	// Новая нота всегда на виду.
	const CRect area = NoteArea();
	if(const int row = RowOf(note), y = RowY(row); y < area.top || y + KeyHeight() > area.bottom)
		m_noteScrollY = std::clamp(row * KeyHeight() - static_cast<int>(area.Height()) / 2, 0, MaxNoteScroll());
	if(const int x = NoteX(note.start); x < area.left || x > area.right - S(40))
		m_noteScrollX = std::max(0, m_noteScrollX + x - static_cast<int>(area.left) - static_cast<int>(area.Width()) / 4);
	Redraw();
	return true;
}


// Пока аккорд держат, стрелка вправо удлиняет его ещё на шаг.
void CTimelineWnd::LengthenChord()
{
	if(!IsNotes())
		return;
	m_chordLength += Snap();
	const auto &clip = Data().clips[m_current];
	const uint16 index = clip.part;
	const int32 start = (Round(m_playFrom * Beat, 1) - clip.start + clip.offset) % Data().parts[index].length;
	Change([&](Timeline::Data &data)
	{
		for(auto &note : data.parts[index].notes)
			if(note.start == start && std::any_of(m_held.begin(), m_held.end(), [&](const auto &held) { return held.second.note == note.note; }))
				note.length = m_chordLength;
		GrowTail(data, index, start + m_chordLength, Round(BeatsPerBar() * Beat, 1));
	});
}


// Шаг назад стирает то, что на нём введено.
void CTimelineWnd::StepBack()
{
	if(!m_keys || m_cursor >= 0)
		return;
	const int32 end = Round(m_playFrom * Beat, 1);
	MoveCursor(-Snap());
	if(!IsNotes())
		return;
	const auto &clip = Data().clips[m_current];
	const uint16 index = clip.part;
	const int32 length = Data().parts[index].length, from = Round(m_playFrom * Beat, 1) - clip.start;
	if(from < 0 || from >= clip.length)
		return;
	const int32 start = (from + clip.offset) % length, stop = start + end - clip.start - from;
	Change([&](Timeline::Data &data)
	{
		auto &notes = data.parts[index].notes;
		notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const auto &n) { return n.start >= start && n.start < stop; }), notes.end());
	});
}


void CTimelineWnd::MoveCursor(int32 ticks)
{
	const int32 step = std::max(std::abs(ticks), 1), now = Round(m_playFrom * Beat, 1);
	// Курсор не на сетке сначала встаёт на неё.
	const int32 to = ticks > 0 ? (now / step + 1) * step : (now + step - 1) / step * step - step;
	m_playFrom = std::max(to, 0) / static_cast<double>(Beat);
	ShowCursor(m_playFrom);
}


// Место, которого не видно, въезжает в окно.
void CTimelineWnd::ShowCursor(double beat)
{
	const CRect tracks = Tracks();
	if(const int x = BeatX(beat); x < tracks.left || x > tracks.right - S(20))
	{
		m_scrollX = std::max(0, m_scrollX + x - static_cast<int>(tracks.left) - static_cast<int>(tracks.Width()) / 3);
		UpdateScrollBar();
	}
	ShowNoteCursor(beat);
	Redraw();
}


void CTimelineWnd::OnKillFocus(CWnd *next)
{
	CWnd::OnKillFocus(next);
	if(!next || !IsChild(next))
		ReleaseKeys();
}


LRESULT CTimelineWnd::OnMidiMsg(WPARAM midiData, LPARAM)
{
	const uint32 data = static_cast<uint32>(midiData);
	if(CMainFrame::GetInputHandler()->HandleMIDIMessage(kCtxAllContexts, data) != kcNull)
		return 1;
	const auto event = MIDIEvents::GetTypeFromEvent(data);
	if(event != MIDIEvents::evNoteOn && event != MIDIEvents::evNoteOff)
		return 0;
	// Пока открыто меню или диалог, ноты не должны менять то, с чем они работают.
	GUITHREADINFO info{};
	info.cbSize = sizeof(info);
	if(!GetTopLevelParent()->IsWindowEnabled() || (::GetGUIThreadInfo(::GetCurrentThreadId(), &info) && (info.flags & GUI_INMENUMODE)))
	{
		ReleaseKeys();
		return 0;
	}
	const uint8 key = MIDIEvents::GetDataByte1FromEvent(data);
	KeyUp(256 + key);
	if(event == MIDIEvents::evNoteOn && MIDIEvents::GetDataByte2FromEvent(data))
	{
		const auto note = static_cast<uint8>(std::min(key + NOTE_MIN, static_cast<int>(NOTE_MAX)));
		INSTRUMENTINDEX instrument = 0;
		// Нота, у которой есть своя строка барабанов, играет её инструментом.
		if(IsDrums())
			for(const auto &row : CurrentPart()->drums)
				if(row.note == note && (!instrument || row.instrument == DefaultInstrument()))
					instrument = row.instrument;
		KeyDown(256 + key, note, CMainFrame::ApplyVolumeRelatedSettings(data, 127), instrument);
	}
	return 1;
}


////////////////////////////////////////////////////////////////////////////////
// Песня без паттернов

bool CTimelineWnd::Free() const { return Data().song.free; }


// Порядок таких песен всегда выводится из таймлайна.
bool CTimelineWnd::BuildOrder()
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	if(!Free() || sndFile.Order.GetNumSequences() < 1)
		return false;
	bool changed;
	{
		CriticalSection cs;
		changed = sndFile.BuildTimelineOrder();
	}
	if(changed)
	{
		m_doc.UpdateAllViews(nullptr, SequenceHint().Data());
		m_doc.UpdateAllViews(nullptr, PatternHint().Names());
	}
	return changed;
}


void CTimelineWnd::SetFree(bool free)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	if(free == Free() || !EnsureFormat())
		return;
	if(sndFile.m_famiTracker)
	{
		Reporting::Information(_T("FamiTracker songs always play their patterns."), _T("Timeline"), this);
		return;
	}
	Rebuild();
	const auto blocks = m_blocks;
	const auto rows = m_rows;
	const Timeline::Song was = Data().song;
	std::vector<Timeline::RowPos> volumes;
	{
		GetLengthTarget target;
		target.sequence = 0;
		target.rows = &volumes;
		target.globalVolume = true;
		sndFile.GetLength(eNoAdjust, target);
	}
	Change([&](Timeline::Data &data)
	{
		data.song.free = free;
		if(!free)
			return;
		data.song.order.assign(sndFile.Order(0).begin(), sndFile.Order(0).end());
		data.song.muted.clear();
		for(ORDERINDEX ord = 0; ord < sndFile.Order(0).GetLength(); ord++)
			data.song.muted.push_back(sndFile.Order(0).IsMuted(ord));
		data.song.restart = sndFile.Order(0).GetRestartPos();
		data.song.end = 0;
		data.song.loop = 0;
		// Музыка из паттернов переезжает на дорожку целиком.
		int32 last = 0;
		std::map<PATTERNINDEX, uint16> parts;
		const auto track = static_cast<uint16>(std::min(data.tracks.size(), Timeline::MaxTracks - 1));
		for(const auto &block : blocks)
		{
			const PATTERNINDEX pat = sndFile.Order(0)[block.order];
			last = Round(block.end * Beat, 1);
			if(!sndFile.Patterns.IsValidPat(pat) || sndFile.Patterns.IsPatternEmpty(pat) || data.clips.size() >= Timeline::MaxClips)
				continue;
			auto it = parts.find(pat);
			if(it == parts.end())
			{
				const Timeline::Target target{Timeline::TargetType::Pattern, pat};
				const auto found = std::find_if(data.parts.begin(), data.parts.end(), [&](const auto &p) { return p.target == target; });
				it = parts.emplace(pat, static_cast<uint16>(std::distance(data.parts.begin(), found))).first;
				if(found == data.parts.end())
				{
					if(data.parts.size() >= Timeline::MaxParts)
						return;
					Timeline::Part part;
					part.target = target;
					part.length = PatternLength(pat);
					data.parts.push_back(part);
				}
			}
			const auto row = std::find_if(rows.begin(), rows.end(), [&](const auto &r) { return r.order == block.order && std::abs(r.beat - block.start) < 1e-6; });
			Timeline::Clip clip;
			clip.part = it->second;
			clip.track = track;
			clip.start = Round(block.start * Beat, 1);
			clip.length = std::max(int32(1), last - clip.start);
			clip.mute = sndFile.Order(0).IsMuted(block.order);
			clip.offset = row == rows.end() ? 0 : Round(row->row * Beat / std::max(row->rowsPerBeat, ROWINDEX(1)), 1);
			data.clips.push_back(clip);
		}
		if(parts.empty())
			return;
		EnsureTracks(data, track + 1);
		if(data.tracks[track].name.empty())
			data.tracks[track].name = "Patterns";
		data.song.end = last;
		if(m_loopTo > 0)
			data.song.loop = Round(m_loopTo * Beat, 1);
		// Общая громкость из команд — тоже граф. Громкость песни поднимается до самой громкой команды: граф только убавляет.
		int32 loudest = static_cast<int32>(sndFile.m_nDefaultGlobalVolume);
		bool moves = false;
		for(const auto &row : volumes)
		{
			moves |= row.volume != static_cast<int32>(sndFile.m_nDefaultGlobalVolume) || row.volumeEnd != row.volume;
			loudest = std::max({loudest, row.volume, row.volumeEnd});
		}
		if(moves && loudest > 0 && data.parts.size() < Timeline::MaxParts && data.clips.size() < Timeline::MaxClips && data.tracks.size() < Timeline::MaxTracks
		   && std::none_of(data.parts.begin(), data.parts.end(), [](const auto &p) { return p.target.type == Timeline::TargetType::MasterVolume; }))
		{
			Timeline::Part part;
			part.target = {Timeline::TargetType::MasterVolume, 0};
			part.length = last;
			int32 level = -1;
			const auto add = [&](double beat, int32 volume, bool hold)
			{
				const int32 time = std::min(Round(beat * Beat, 1), last - 1);
				if(!part.points.empty() && part.points.back().time == time)
					part.points.pop_back();
				Timeline::Point point;
				point.time = time;
				point.value = static_cast<float>(volume) / loudest;
				point.hold = hold;
				part.points.push_back(point);
			};
			for(size_t i = 0; i < volumes.size(); i++)
			{
				const auto &row = volumes[i];
				const bool slides = row.volumeEnd != row.volume;
				if(row.volume != level || slides || (i && volumes[i - 1].volumeEnd != volumes[i - 1].volume))
					add(row.beat, row.volume, !slides);
				level = row.volumeEnd;
				if(slides && i + 1 == volumes.size())
					add(row.beat + 1.0 / row.rowsPerBeat, level, true);
			}
			// Точки на прямой между соседями ничего не меняют.
			for(size_t i = 1; i + 1 < part.points.size();)
			{
				const auto &a = part.points[i - 1], &b = part.points[i], &c = part.points[i + 1];
				if(!a.hold && !b.hold && std::abs(a.value + (c.value - a.value) * (b.time - a.time) / (c.time - a.time) - b.value) < 1e-4f)
					part.points.erase(part.points.begin() + i);
				else
					i++;
			}
			if(part.points.size() <= Timeline::MaxNotes)
			{
				Timeline::Clip clip;
				clip.part = static_cast<uint16>(data.parts.size());
				clip.track = static_cast<uint16>(data.tracks.size());
				clip.length = last;
				data.tracks.push_back({});
				data.parts.push_back(part);
				data.clips.push_back(clip);
				data.song.volume = loudest;
				data.song.volumeBefore = sndFile.m_nDefaultGlobalVolume;
			}
		}
		// Смены темпа и скорости становятся графом темпа.
		if(std::any_of(data.parts.begin(), data.parts.end(), [](const auto &p) { return p.target.type == Timeline::TargetType::Tempo; }) || rows.size() < 2)
			return;
		const auto &order = sndFile.Order(0);
		const double tempo = order.GetDefaultTempo().ToDouble(), beat = sndFile.GetRowDuration(order.GetDefaultTempo(), order.GetDefaultSpeed()) / 1000.0 * std::max(sndFile.m_nDefaultRowsPerBeat, ROWINDEX(1));
		std::vector<std::pair<int32, double>> tempos;
		for(size_t i = 0; i + 1 < rows.size(); i++)
		{
			const double beats = rows[i + 1].beat - rows[i].beat, seconds = rows[i + 1].time - rows[i].time;
			if(beats <= 0 || seconds <= 0)
				continue;
			const double bpm = tempo * beat * beats / seconds;
			if(tempos.empty() || std::abs(bpm / tempos.back().second - 1) > 0.0005)
				tempos.emplace_back(Round(rows[i].beat * Beat, 1), bpm);
		}
		if(tempos.empty() || (tempos.size() == 1 && std::abs(tempos.front().second / tempo - 1) < 0.004) || data.parts.size() >= Timeline::MaxParts || data.clips.size() >= Timeline::MaxClips || data.tracks.size() >= Timeline::MaxTracks)
			return;
		Timeline::Part part;
		part.target = {Timeline::TargetType::Tempo, 0};
		part.length = last;
		const auto [low, high] = std::minmax_element(tempos.begin(), tempos.end(), [](const auto &a, const auto &b) { return a.second < b.second; });
		part.low = static_cast<float>(std::clamp(std::floor(low->second), 32.0, 999.0));
		part.high = static_cast<float>(std::clamp(std::ceil(high->second), part.low + 1.0, 1000.0));
		for(const auto &[time, bpm] : tempos)
		{
			Timeline::Point point;
			point.time = time;
			point.value = static_cast<float>((bpm - part.low) / (part.high - part.low));
			point.hold = true;
			part.points.push_back(point);
		}
		Timeline::Clip clip;
		clip.part = static_cast<uint16>(data.parts.size());
		clip.track = static_cast<uint16>(data.tracks.size());
		clip.length = last;
		data.tracks.push_back({});
		data.parts.push_back(part);
		data.clips.push_back(clip);
	});
	RestoreVolume(was);
	Rebuild();
	PlacePalette();
	PlaceEffects();
}


// Громкость песни меняется вместе с графом, в который ушли её команды.
void CTimelineWnd::RestoreVolume(const Timeline::Song &was)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	const Timeline::Song &now = Data().song;
	if(now.volume == was.volume)
		return;
	const int32 volume = now.volume >= 0 ? now.volume : was.volumeBefore;
	if(volume < 0 || volume == static_cast<int32>(sndFile.m_nDefaultGlobalVolume))
		return;
	{
		CriticalSection cs;
		sndFile.m_nDefaultGlobalVolume = volume;
		sndFile.m_PlayState.m_nGlobalVolume = volume;
	}
	m_doc.UpdateAllViews(nullptr, GeneralHint().General());
}


// Отмена и возврат переключают и порядок песни.
void CTimelineWnd::RestoreOrder(const Timeline::Song &was)
{
	// Прежний порядок нужен, только если отменяется сам перевод: иначе паттерны уже лежат на дорожке и зазвучали бы дважды.
	if(was.free && !Free() && !was.order.empty() && was.order != Data().song.order)
	{
		CSoundFile &sndFile = m_doc.GetSoundFile();
		{
			CriticalSection cs;
			auto &order = sndFile.Order(0);
			order.resize(0);
			for(const PATTERNINDEX pat : was.order)
				order.push_back(pat);
			for(size_t i = 0; i < was.muted.size(); i++)
				order.SetMuted(static_cast<ORDERINDEX>(i), was.muted[i]);
			order.SetRestartPos(was.restart);
		}
		m_doc.UpdateAllViews(nullptr, SequenceHint().Data());
	}
	RestoreVolume(was);
	if(was.free || Free())
		Rebuild();
	PlacePalette();
}


// Строки паттернов, которые играет сегмент на дорожке.
std::vector<CTimelineWnd::PatternRun> CTimelineWnd::ClipRuns(const Timeline::Data &data, const std::vector<size_t> &clips) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const double row = Beat / std::max(sndFile.m_nDefaultRowsPerBeat, ROWINDEX(1));
	std::vector<PatternRun> runs;
	for(const size_t i : clips)
	{
		const auto &clip = data.clips[i];
		const auto &part = data.parts[clip.part];
		const PATTERNINDEX pat = static_cast<PATTERNINDEX>(part.target.index);
		const int32 length = std::max(part.length, int32(1)), clipEnd = clip.start + clip.length;
		int32 at = clip.start, skip = clip.offset % length;
		while(at < clipEnd)
		{
			PatternRun run;
			run.pat = pat;
			run.skip = skip;
			run.start = at;
			run.end = std::min(clipEnd, at + length - skip);
			run.row = row;
			run.first = static_cast<ROWINDEX>(std::ceil(skip / row - 1e-3));
			run.last = std::min(sndFile.Patterns[pat].GetNumRows(), static_cast<ROWINDEX>(std::ceil((skip + run.end - run.start) / row - 1e-3)));
			run.joined = !runs.empty() && runs.back().end == at;
			run.mute = clip.mute;
			runs.push_back(run);
			at = run.end;
			skip = 0;
		}
	}
	return runs;
}


// Строки, которые играет порядок песни: с переходами, повторами и обрывами паттернов.
// Места не из orders тоже идут в счёт: от них зависят инструмент, громкость и скорость дальше.
std::vector<CTimelineWnd::PatternRun> CTimelineWnd::SongRuns(const std::set<ORDERINDEX> &orders) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const auto &sequence = sndFile.Order(0);
	std::vector<PatternRun> runs;
	for(size_t i = 0; i < m_rows.size(); i++)
	{
		const auto &row = m_rows[i];
		const PATTERNINDEX pat = sequence[row.order];
		if(!sndFile.Patterns.IsValidPat(pat) || row.row >= sndFile.Patterns[pat].GetNumRows())
			continue;
		const double ticks = Beat / std::max(row.rowsPerBeat, ROWINDEX(1));
		const int32 start = Round(row.beat * Beat, 1), end = Round(row.beat * Beat + ticks, 1);
		if(!runs.empty() && i && m_rows[i - 1].order == row.order && runs.back().last == row.row && runs.back().end == start)
		{
			runs.back().last++;
			runs.back().end = end;
			continue;
		}
		PatternRun run;
		run.pat = pat;
		run.first = row.row;
		run.last = row.row + 1;
		run.start = start;
		run.end = end;
		run.skip = Round(row.row * ticks, 1);
		run.row = ticks;
		run.joined = !runs.empty() && runs.back().end == start;
		run.mute = sequence.IsMuted(row.order);
		run.silent = !orders.count(row.order);
		runs.push_back(run);
	}
	return runs;
}


// Есть ли на канале голоса чипов. Громкость канала для них — команда чипу, а не множитель готового звука.
static bool HasChipVoices(const CSoundFile &sndFile, CHANNELINDEX chn)
{
	const auto isChip = [&](SAMPLEINDEX smp) { return smp && smp <= sndFile.GetNumSamples() && sndFile.GetSample(smp).uFlags[CHN_ADLIB]; };
	std::set<ModCommand::INSTR> known;
	for(PATTERNINDEX pat = 0; pat < sndFile.Patterns.Size(); pat++)
	{
		if(!sndFile.Patterns.IsValidPat(pat))
			continue;
		for(ROWINDEX row = 0; row < sndFile.Patterns[pat].GetNumRows(); row++)
		{
			const auto instr = sndFile.Patterns[pat].GetpModCommand(row, chn)->instr;
			if(!instr || !known.insert(instr).second)
				continue;
			if(!sndFile.GetNumInstruments())
			{
				if(isChip(instr))
					return true;
			} else if(instr <= sndFile.GetNumInstruments() && sndFile.Instruments[instr])
			{
				const auto &keys = sndFile.Instruments[instr]->Keyboard;
				if(std::any_of(std::begin(keys), std::end(keys), isChip))
					return true;
			}
		}
	}
	return false;
}


// Каждому каналу со своими нотами — дорожка с громкостью, панорамой и эффектами канала.
// from — дорожка, с которой паттерны уходят, или -1. false — на таймлайне не хватило места.
bool CTimelineWnd::RunsToTracks(Timeline::Data &data, const std::vector<PatternRun> &runs, int from) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const size_t first = data.tracks.size();
	const auto gain = from >= 0 ? data.Gain(from) : std::pair{1.0f, 0.0f};
	std::vector<bool> taken(first, false);
	for(CHANNELINDEX chn = 0; chn < sndFile.GetNumChannels(); chn++)
	{
		const auto &settings = sndFile.ChnSettings[chn];
		const size_t before = data.clips.size();
		const uint16 added = static_cast<uint16>(data.tracks.size());
		if(!ChannelToNotes(data, runs, chn, added))
			return false;
		if(data.clips.size() == before)
			continue;
		Timeline::Track track;
		track.name = settings.szName.empty() ? mpt::ToCharset(mpt::Charset::UTF8, MPT_UFORMAT("Channel {}")(chn + 1)) : mpt::ToCharset(mpt::Charset::UTF8, sndFile.GetCharsetInternal(), std::string(settings.szName));
		track.volume = (HasChipVoices(sndFile, chn) ? 1.0f : std::clamp(settings.nVolume / 64.0f, 0.0f, 1.0f)) * gain.first;
		track.pan = gain.second;
		track.mute = settings.dwFlags[CHN_MUTE] || (from >= 0 && data.IsMuted(from));
		track.plugin = settings.dwFlags[CHN_NOFX] ? PLUGINDEX(0) : settings.nMixPlugin;
		if(!track.plugin && from >= 0)
			track.plugin = data.EffectStart(from);
		// Остальное разложили раньше — та же дорожка и подойдёт, если место на ней свободно.
		size_t to = 0;
		for(; to < first; to++)
		{
			auto same = data.tracks[to];
			same.color = 0;
			same.folded = false;
			if(!taken[to] && static_cast<int>(to) != from && same == track && std::none_of(data.clips.begin(), data.clips.begin() + before, [&](const auto &old)
				{ return old.track == to && std::any_of(data.clips.begin() + before, data.clips.end(), [&](const auto &c) { return c.start < old.start + old.length && old.start < c.start + c.length; }); }))
				break;
		}
		if(to < first)
		{
			taken[to] = true;
			for(size_t i = before; i < data.clips.size(); i++)
				data.clips[i].track = static_cast<uint16>(to);
			continue;
		}
		if(data.tracks.size() >= Timeline::MaxTracks)
			return false;
		data.tracks.push_back(track);
	}
	return true;
}


void CTimelineWnd::NoRoom()
{
	Reporting::Error(_T("There is not enough room on the timeline."), _T("Timeline"), this);
}


// Паттерн на дорожке становится сегментами нот: по одному на канал.
void CTimelineWnd::PatternToNotes()
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	std::map<uint16, std::vector<size_t>> selected;  // по дорожкам
	for(size_t i : m_clips)
		if(const auto &part = Data().parts[Data().clips[i].part]; part.IsPattern() && sndFile.Patterns.IsValidPat(static_cast<PATTERNINDEX>(part.target.index)))
			selected[Data().clips[i].track].push_back(i);
	if(selected.empty())
		return;
	Timeline::Data result = Data();
	std::vector<size_t> done;
	for(auto &[from, clips] : selected)
	{
		std::sort(clips.begin(), clips.end(), [&](size_t a, size_t b) { return result.clips[a].start < result.clips[b].start; });
		if(!RunsToTracks(result, ClipRuns(result, clips), from))
			return NoRoom();
		done.insert(done.end(), clips.begin(), clips.end());
	}
	std::sort(done.begin(), done.end());
	for(auto it = done.rbegin(); it != done.rend(); ++it)
		result.clips.erase(result.clips.begin() + *it);
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	Change([&](Timeline::Data &data) { data = std::move(result); });
}


// Паттерны песни раскладываются на дорожки, а сами глушатся: темп, переходы и общую громкость ведут по-прежнему они.
void CTimelineWnd::BlocksToTracks(std::set<ORDERINDEX> orders)
{
	if(m_doc.GetSoundFile().m_famiTracker || Free() || orders.empty() || !EnsureFormat())
		return;
	Rebuild();
	Timeline::Data result = Data();
	if(!RunsToTracks(result, SongRuns(orders), -1))
		return NoRoom();
	if(result == Data())
	{
		Reporting::Information(_T("There are no notes in these patterns."), _T("Timeline"), this);
		return;
	}
	m_clips.clear();
	ClearSelection();
	m_current = -1;
	Change([&](Timeline::Data &data) { data = std::move(result); });
	auto items = OrderItems();
	for(const ORDERINDEX order : orders)
		if(order < items.size())
			items[order].muted = true;
	if(ChangeOrder(std::move(items)))
		m_undo.back().joined = true;
	m_orders.clear();
	PlaceEffects();
	Redraw();
}


// Канал паттернов как ноты. Идёт по строкам и ведёт состояние канала, как это делает проигрыватель:
// смена громкости, панорамы, вибрато и арпеджио под звучащей нотой — связанная нота, слайды — кривая высоты.
bool CTimelineWnd::ChannelToNotes(Timeline::Data &data, const std::vector<PatternRun> &passes, CHANNELINDEX chn, uint16 track) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	using Pass = PatternRun;
	bool fits = true;

	struct State
	{
		INSTRUMENTINDEX instr = 0;
		int volume = 256, pan = 0;
		uint8 slideMem = 0, portaMem = 0, toneMem = 0, vibratoMem = 0, arpMem = 0;
		uint32 speed = 6;
		int channelVolume = 64;
		uint16 offsetMem = 0, offsetHigh = 0;
		std::map<uint16, uint16> chip;       // параметры голоса чипа, которые держатся до другого инструмента
		const ModSample *chipOwner = nullptr;
		bool operator==(const State &o) const
		{
			return std::tie(instr, volume, pan, slideMem, portaMem, toneMem, vibratoMem, arpMem, speed, channelVolume, offsetMem, offsetHigh, chip, chipOwner)
				== std::tie(o.instr, o.volume, o.pan, o.slideMem, o.portaMem, o.toneMem, o.vibratoMem, o.arpMem, o.speed, o.channelVolume, o.offsetMem, o.offsetHigh, o.chip, o.chipOwner);
		}
	} state;
	// Половины — вверх: так у чипов с тремя положениями сторона остаётся той же.
	const auto toPan = [](int pan) { return std::clamp((pan + 1) / 2 - 64, -64, 64); };
	const int channelPan = toPan(sndFile.ChnSettings[chn].nPan);
	state.pan = channelPan;
	const int startVolume = HasChipVoices(sndFile, chn) ? 64 : std::max<int>(sndFile.ChnSettings[chn].nVolume, 1);
	state.channelVolume = sndFile.ChnSettings[chn].nVolume;
	state.speed = std::max(sndFile.Order(0).GetDefaultSpeed(), uint32(1));
	const bool oldEffects = sndFile.m_SongFlags[SONG_ITOLDEFFECTS];
	const double ticksPerSecond = sndFile.Order(0).GetDefaultTempo().ToDouble() / 2.5;

	const auto sampleOf = [&](INSTRUMENTINDEX instr, uint8 note) -> const ModSample *
	{
		SAMPLEINDEX smp = static_cast<SAMPLEINDEX>(instr);
		if(sndFile.GetNumInstruments())
			smp = instr <= sndFile.GetNumInstruments() && sndFile.Instruments[instr] ? sndFile.Instruments[instr]->Keyboard[note - NOTE_MIN] : SAMPLEINDEX(0);
		return smp >= 1 && smp <= sndFile.GetNumSamples() ? &sndFile.GetSample(smp) : nullptr;
	};
	// Первая же строка обрывает или перебивает тянущуюся ноту?
	const auto restarts = [&](const Pass &pass)
	{
		if(pass.first >= pass.last || pass.skip)
			return false;
		const ModCommand &m = *sndFile.Patterns[pass.pat].GetpModCommand(pass.first, chn);
		if(m.IsPcNote() || m.note == NOTE_NONE || m.IsTonePortamento())
			return false;
		for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
			if(const auto [command, param] = m.GetEffect(slot); (command == CMD_S3MCMDEX || command == CMD_MODCMDEX) && (param & 0xF0) == 0xD0)
				return false;
		return true;
	};

	Timeline::Part part;
	int32 origin = 0;
	int last = -1;        // звучащая нота
	double pitch = 0;     // её отклонение, полутоны
	double target = 0;    // куда едет портаменто
	std::vector<std::tuple<PATTERNINDEX, int32, int32>> key;
	State before;
	std::vector<std::tuple<std::vector<std::tuple<PATTERNINDEX, int32, int32>>, State, uint16>> made;  // повторы остаются связанными

	std::vector<size_t> endless;  // NNA Continue: звучат, пока не кончатся сами
	const auto cut = [&](int32 time, Ending ending = Ending::Off)
	{
		if(last >= 0)
		{
			part.notes[last].length = std::max(int32(1), time - part.notes[last].start);
			part.notes[last].ending = ending;
		}
		last = -1;
	};
	// Новая нота поверх звучащей: что делать со старой, решает NNA её инструмента.
	const auto replace = [&](int32 time)
	{
		if(last < 0)
			return;
		const INSTRUMENTINDEX old = part.notes[last].instrument;
		const ModInstrument *ins = sndFile.GetNumInstruments() && old <= sndFile.GetNumInstruments() ? sndFile.Instruments[old] : nullptr;
		const auto nna = ins ? ins->nNNA : NewNoteAction::NoteCut;
		if(nna == NewNoteAction::Continue)
			endless.push_back(static_cast<size_t>(last));
		// Тот же инструмент обрывает свой хвост сам.
		cut(time, nna == NewNoteAction::NoteFade ? Ending::Fade : nna == NewNoteAction::NoteCut && old != state.instr ? Ending::Cut : Ending::Off);
	};
	const auto finish = [&](const Pass &pass)
	{
		const int32 end = pass.end;
		cut(end - origin);
		for(const size_t i : endless)
			part.notes[i].length = std::max(int32(1), end - origin - part.notes[i].start);
		endless.clear();
		if(part.notes.empty() || pass.silent)
			return;
		if(data.clips.size() >= Timeline::MaxClips)
		{
			fits = false;
			return;
		}
		Timeline::Clip clip;
		clip.track = track;
		clip.mute = pass.mute;
		clip.start = origin;
		clip.length = end - origin;
		const auto same = std::find_if(made.begin(), made.end(), [&](const auto &m) { return std::get<0>(m) == key && std::get<1>(m) == before; });
		if(same != made.end())
		{
			clip.part = std::get<2>(*same);
		} else
		{
			if(data.parts.size() >= Timeline::MaxParts)
			{
				fits = false;
				return;
			}
			// Самый частый инструмент — инструмент сегмента, остальные ноты хранят свой.
			std::map<uint16, int> uses;
			for(const auto &n : part.notes)
				uses[n.instrument]++;
			part.instrument = static_cast<INSTRUMENTINDEX>(std::max_element(uses.begin(), uses.end(), [](const auto &a, const auto &b) { return a.second < b.second; })->first);
			// Громкость записана от полной. Где инструмент не звучит громче своего сэмпла, она становится долей от его громкости.
			for(const auto &[instr, count] : uses)
			{
				const auto level = [&](const Timeline::Note &n)
				{
					const ModSample *sample = sampleOf(static_cast<INSTRUMENTINDEX>(n.instrument), n.note);
					return sample ? static_cast<int>(sample->nVolume) : 256;
				};
				if(!std::all_of(part.notes.begin(), part.notes.end(), [&, instr = instr](const auto &n) { return n.instrument != instr || (level(n) > 0 && n.volume * 256 / Timeline::MaxVolume <= level(n)); }))
					continue;
				for(auto &n : part.notes)
				{
					if(n.instrument != instr)
						continue;
					n.volume = static_cast<uint8>(std::min<int>((n.volume * 256 + level(n) / 2) / level(n), Timeline::MaxVolume));
					n.commands.erase(std::remove_if(n.commands.begin(), n.commands.end(), [](const auto &c) { return c.command == CMD_VOLUME; }), n.commands.end());
				}
			}
			for(auto &n : part.notes)
				if(n.instrument == part.instrument)
					n.instrument = 0;
			part.length = clip.length;
			clip.part = static_cast<uint16>(data.parts.size());
			data.parts.push_back(part);
			made.emplace_back(key, before, clip.part);
		}
		data.clips.push_back(clip);
	};

	for(size_t p = 0; p < passes.size(); p++)
	{
		const Pass &pass = passes[p];
		const auto &pattern = sndFile.Patterns[pass.pat];
		const double row = pass.row;
		// Нота тянется через границу — сегмент продолжается, иначе начинается новый.
		if(p == 0 || !pass.joined || last < 0 || pass.mute != passes[p - 1].mute || pass.silent != passes[p - 1].silent || restarts(pass))
		{
			if(p > 0)
				finish(passes[p - 1]);
			part = {};
			key.clear();
			origin = pass.start;
			last = -1;
			before = state;
		}
		key.emplace_back(pass.pat, pass.skip, pass.end - pass.start);

		for(ROWINDEX r = pass.first; r < pass.last; r++)
		{
			for(CHANNELINDEX c = 0; c < pattern.GetNumChannels(); c++)
			{
				const ModCommand &other = *pattern.GetpModCommand(r, c);
				for(uint8 slot = 0; slot < ModCommand::Effects() && !other.IsPcNote(); slot++)
					if(const auto [command, param] = other.GetEffect(slot); command == CMD_SPEED && param)
						state.speed = param;
			}
			const ModCommand &m = *pattern.GetpModCommand(r, chn);
			const double speed = state.speed;
			const auto at = [&](double rows) { return static_cast<int32>(std::lround(pass.start - origin - pass.skip + rows * row)); };
			const int32 now = at(r), next = std::min(at(r + 1), pass.end - origin), slideFrom = std::min(at(r + 1.0 / speed), next - 1);
			if(m.IsPcNote())
				continue;

			double delay = 0, noteCut = -1, semitones = 0, fineSemitones = 0;
			int volumeSlide = 0, fineVolume = 0;
			bool tone = false;
			uint8 toneSpeed = 0;
			int vibrato = 0, vibratoSpeed = 0, arp = 0;
			int newVolume = -1, newPan = 1000;
			std::vector<Timeline::Command> chip;  // время — в тиках строки
			int offset = -1;
			const auto slideVolume = [&](uint8 param)
			{
				if(param)
					state.slideMem = param;
				const uint8 v = state.slideMem, up = v >> 4, down = v & 0x0F;
				if(down == 0x0F && up)
					fineVolume += up * 4;
				else if(up == 0x0F && down)
					fineVolume -= down * 4;
				else
					volumeSlide += (up ? up : -static_cast<int>(down)) * 4;
			};
			const auto portamento = [&](uint8 param, int sign)
			{
				if(param)
					state.portaMem = param;
				const uint8 v = state.portaMem;
				if(v >= 0xF0)
					fineSemitones += sign * (v & 0x0F) / 16.0;
				else if(v >= 0xE0)
					fineSemitones += sign * (v & 0x0F) / 64.0;
				else
					semitones += sign * v * (speed - 1) / 16.0;
			};
			const auto wobble = [&](uint8 param, double unit)
			{
				if(param & 0x0F)
					state.vibratoMem = (state.vibratoMem & 0xF0) | (param & 0x0F);
				if(param & 0xF0)
					state.vibratoMem = (state.vibratoMem & 0x0F) | (param & 0xF0);
				vibrato = static_cast<int>(std::lround((state.vibratoMem & 0x0F) * unit * (oldEffects ? 2 : 1)));
				vibratoSpeed = state.vibratoMem >> 4;
			};
			for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
			{
				const auto [command, param] = m.GetEffect(slot);
				switch(command)
				{
				case CMD_VOLUME: newVolume = std::min<int>(param, 64) * 4; break;
				case CMD_VOLUME8: newVolume = param; break;
				case CMD_CHANNELVOLUME:
					if(param <= 64)
						state.channelVolume = param;
					break;
				case CMD_OFFSET:
					if(param)
						state.offsetMem = param;
					offset = state.offsetMem | state.offsetHigh;
					break;
				case CMD_FM_LEVEL1:
				case CMD_FM_LEVEL2:
				case CMD_FM_LEVEL3:
				case CMD_FM_LEVEL4:
				case CMD_FM_LFO_DEPTH:
				case CMD_PSG_NOISE:
				case CMD_SSG_MIX:
				case CMD_SSG_NOISE:
				case CMD_SSG_ENV_SHAPE:
				case CMD_SSG_ENV_HI:
				case CMD_SSG_ENV_LO: chip.push_back({0, static_cast<uint8>(command), param}); break;
				case CMD_FM_KEYOFF: chip.push_back({param, static_cast<uint8>(command), 0}); break;
				case CMD_OPL:
					if(uint32 extended = 0; true)
					{
						const uint32 full = sndFile.CalculateXParam(pass.pat, r, chn, &extended, slot);
						if(extended)
							chip.push_back({0, static_cast<uint8>(command), static_cast<uint16>(full)});
					}
					break;
				case CMD_PANNING8: newPan = toPan(param == 0xFF ? 256 : param); break;
				case CMD_VOLUMESLIDE: slideVolume(param); break;
				case CMD_PORTAMENTOUP: portamento(param, 1); break;
				case CMD_PORTAMENTODOWN: portamento(param, -1); break;
				case CMD_TONEPORTAMENTO:
					if(param)
						state.toneMem = param;
					tone = true;
					toneSpeed = state.toneMem;
					break;
				case CMD_TONEPORTAVOL:
					tone = true;
					toneSpeed = state.toneMem;
					slideVolume(param);
					break;
				case CMD_VIBRATO: wobble(param, 6.25); break;
				case CMD_FINEVIBRATO: wobble(param, 6.25 / 4); break;
				case CMD_VIBRATOVOL:
					wobble(0, 6.25);
					slideVolume(param);
					break;
				case CMD_ARPEGGIO:
					if(param)
						state.arpMem = param;
					arp = state.arpMem;
					break;
				case CMD_S3MCMDEX:
				case CMD_MODCMDEX:
					if((param & 0xF0) == 0xD0)
						delay = (param & 0x0F) / speed;
					else if((param & 0xF0) == 0xC0)
						noteCut = std::max(param & 0x0F, 1) / speed;
					else if((param & 0xF0) == 0xA0 && command == CMD_S3MCMDEX)
						state.offsetHigh = static_cast<uint16>((param & 0x0F) << 8);
					else if((param & 0xF0) == 0x80)
						newPan = toPan(((param & 0x0F) * 256 + 8) / 15);
					break;
				default: break;
				}
			}
			switch(m.volcmd)
			{
			case VOLCMD_VOLUME: newVolume = std::min<int>(m.vol, 64) * 4; break;
			case VOLCMD_PANNING: newPan = std::min<int>(m.vol, 64) * 2 - 64; break;
			case VOLCMD_VOLSLIDEUP: volumeSlide += m.vol * 4; break;
			case VOLCMD_VOLSLIDEDOWN: volumeSlide -= m.vol * 4; break;
			case VOLCMD_FINEVOLUP: fineVolume += m.vol * 4; break;
			case VOLCMD_FINEVOLDOWN: fineVolume -= m.vol * 4; break;
			case VOLCMD_PORTAUP: semitones += m.vol * 4 * (speed - 1) / 16.0; break;
			case VOLCMD_PORTADOWN: semitones -= m.vol * 4 * (speed - 1) / 16.0; break;
			case VOLCMD_VIBRATODEPTH: wobble(m.vol & 0x0F, 6.25); break;
			case VOLCMD_TONEPORTAMENTO:
				tone = true;
				if(m.vol)
					state.toneMem = static_cast<uint8>(std::min(m.vol * 16, 255));
				toneSpeed = state.toneMem;
				break;
			default: break;
			}

			// Задержка дольше строки не звучит вовсе.
			const bool heard = delay < 1.0;
			const int32 when = std::clamp(at(r + (heard ? delay : 0)), now, next - 1);
			const bool isNote = m.IsNote() && heard, slides = isNote && tone && last >= 0;
			const INSTRUMENTINDEX wasInstr = state.instr;
			if(m.instr && heard && !(slides && !sampleOf(m.instr, m.note)))
				state.instr = m.instr;
			const uint8 played = isNote ? m.note : last >= 0 ? part.notes[last].note : static_cast<uint8>(NOTE_MIDDLEC);
			const ModSample *sample = state.instr ? sampleOf(state.instr, played) : nullptr;
			if(m.instr && heard && sample)
			{
				state.volume = sample->nVolume;
				if(isNote && !slides)
				{
					const ModInstrument *ins = sndFile.GetNumInstruments() ? sndFile.Instruments[state.instr] : nullptr;
					if(ins && ins->dwFlags[INS_SETPANNING])
						state.pan = toPan(ins->nPan);
					if(sample->uFlags[CHN_PANNING])
						state.pan = toPan(sample->nPan);
				}
			}
			if(newVolume >= 0)
				state.volume = newVolume;
			state.volume = std::clamp(state.volume + fineVolume, 0, 256);
			if(newPan != 1000)
				state.pan = std::clamp(newPan, -64, 64);

			// Параметры чипа держатся, пока у канала тот же сэмпл; громкость LFO и режим голоса — до следующей ноты.
			if(sample && sample != state.chipOwner && (isNote || (m.instr && heard)))
			{
				state.chip.clear();
				state.chipOwner = sample;
			}
			const auto holds = [](uint8 command) { return (command >= CMD_FM_LEVEL1 && command <= CMD_FM_LEVEL4) || command == CMD_OPL || command == CMD_PSG_NOISE; };
			for(const auto &c : chip)
				if(holds(c.command))
					state.chip[static_cast<uint16>(c.command << 8 | (c.command == CMD_OPL ? c.param >> 8 : 0))] = c.param;
			const auto setup = [&](Timeline::Note &note)
			{
				if(sample && sample->nVolume < 256)
					note.commands.push_back({Timeline::Command::Setup, CMD_VOLUME, 256});
				const ModInstrument *ins = sndFile.GetNumInstruments() && note.instrument <= sndFile.GetNumInstruments() ? sndFile.Instruments[note.instrument] : nullptr;
				if(!note.pan && ((ins && ins->dwFlags[INS_SETPANNING]) || (sample && sample->uFlags[CHN_PANNING])))
					note.commands.push_back({Timeline::Command::Setup, CMD_PANNING8, 128});
				for(const auto &[id, param] : state.chip)
					note.commands.push_back({Timeline::Command::Setup, static_cast<uint8>(id >> 8), param});
			};

			if(m.note >= NOTE_MIN_SPECIAL && !m.IsNote() && heard)
				cut(when, m.note == NOTE_NOTECUT ? Ending::Cut : m.note == NOTE_FADE ? Ending::Fade : Ending::Off);

			// Что должно звучать с этого места.
			const auto apply = [&](Timeline::Note &note)
			{
				note.volume = static_cast<uint8>(std::clamp(state.volume * state.channelVolume * Timeline::MaxVolume / (startVolume * 256), 0, static_cast<int>(Timeline::MaxVolume)));
				note.pan = static_cast<int8>(state.pan);
				note.vibrato = static_cast<uint16>(vibratoSpeed ? vibrato : 0);
				note.vibratoSpeed = note.vibrato ? static_cast<uint8>(std::clamp(vibratoSpeed * ticksPerSecond / 64 * 10, 1.0, 255.0)) : Timeline::Note{}.vibratoSpeed;
				note.arp1 = static_cast<int8>(arp >> 4);
				note.arp2 = static_cast<int8>(arp & 0x0F);
			};
			// Продолжение звучащей ноты с другими свойствами.
			const auto continueNote = [&](int32 time, uint8 key, double offset)
			{
				const INSTRUMENTINDEX instr = part.notes[last].instrument;
				if(part.notes[last].start >= time)
				{
					auto &note = part.notes[last];
					apply(note);
					return;
				}
				cut(time);
				Timeline::Note note;
				note.start = time;
				note.note = key;
				note.instrument = instr;
				note.slide = Slide::Legato;
				note.glide = 0;
				apply(note);
				setup(note);
				if(!note.pan && part.notes[last].pan)
					note.commands.push_back({0, CMD_PANNING8, 128});
				pitch = offset;
				if(pitch != 0)
					note.bend.push_back({0, static_cast<float>(pitch), 0.0f});
				last = static_cast<int>(part.notes.size());
				part.notes.push_back(std::move(note));
			};
			if(isNote && state.instr && !slides)
			{
				replace(when);
				Timeline::Note note;
				note.start = when;
				note.note = m.note;
				note.instrument = state.instr;
				apply(note);
				setup(note);
				if(offset > 0)
					note.commands.push_back({Timeline::Command::Setup, CMD_OFFSET, static_cast<uint16>(offset)});
				pitch = target = 0;
				last = static_cast<int>(part.notes.size());
				part.notes.push_back(std::move(note));
			} else if(slides)
			{
				state.instr = m.instr ? wasInstr : state.instr;
				const double offset = pitch + part.notes[last].note - m.note;
				continueNote(when, m.note, offset);
				target = 0;
			} else if(last >= 0)
			{
				Timeline::Note wanted = part.notes[last];
				apply(wanted);
				if(!(wanted == part.notes[last]))
					continueNote(now, part.notes[last].note, pitch);
			}

			if(last >= 0)
			{
				auto &note = part.notes[last];
				for(const auto &c : chip)
				{
					// Новая нота уже начинается с того, что держится.
					if(!holds(c.command) || !isNote || slides)
						note.commands.push_back({std::max(at(r + c.time / speed) - note.start, int32(0)), c.command, c.param});
				}
				const auto bend = [&](int32 time)
				{
					if(note.bend.empty() && pitch != 0 && time > note.start)
						note.bend.push_back({0, 0.0f, 0.0f});
					const Timeline::Bend point{std::max(time - note.start, int32(0)), static_cast<float>(std::clamp(pitch, -static_cast<double>(Timeline::MaxBend), static_cast<double>(Timeline::MaxBend))), 0.0f};
					if(!note.bend.empty() && note.bend.back().time == point.time)
						note.bend.back() = point;
					else if(note.bend.size() < Timeline::MaxBends)
						note.bend.push_back(point);
				};
				if(fineSemitones != 0)
				{
					bend(std::max(when - 1, note.start));
					pitch += fineSemitones;
					bend(when);
				}
				double to = pitch + semitones;
				if(tone && toneSpeed)
				{
					const double step = toneSpeed * (speed - 1) / 16.0;
					to = to < target ? std::min(to + step, target) : std::max(to - step, target);
				}
				if(to != pitch)
				{
					const double part_ = tone && toneSpeed && speed > 1 ? std::min(1.0, std::abs(to - pitch) / (toneSpeed * (speed - 1) / 16.0)) : 1.0;
					const int32 from = std::max(slideFrom, when);
					bend(from);
					pitch = to;
					bend(from + std::max(int32(1), static_cast<int32>(std::lround((next - from) * part_))));
				}
				if(noteCut >= 0 && noteCut < 1.0)
				{
					cut(at(r + noteCut), Ending::Cut);
					state.volume = 0;
				}
			}
			if(volumeSlide)
			{
				// Внутри строки — одной ступенькой посередине, дальше уже новая громкость.
				const int after = std::clamp(state.volume + static_cast<int>(volumeSlide * (speed - 1)), 0, 256);
				if(last >= 0 && after != state.volume && next - now > 2)
				{
					state.volume = (state.volume + after) / 2;
					const double here = part.notes[last].BendAt((now + next) / 2 - part.notes[last].start), finalPitch = pitch;
					if(here == finalPitch)
						continueNote((now + next) / 2, part.notes[last].note, pitch);
				}
				state.volume = after;
			}
		}
	}
	if(!passes.empty())
		finish(passes.back());
	return fits;
}


void CTimelineWnd::ZoomToFit(bool editor)
{
	if(editor && CurrentPart())
	{
		const double beats = (IsAudio() ? Data().clips[m_current].length : CurrentPart()->length) / Beat;
		m_notePxPerBeat = std::clamp(NoteRuler().Width() / std::max(beats * 1.03, 0.1), 4.0, 4000.0);
		m_noteScrollX = 0;
		ScrollToNotes();
	} else
	{
		m_pxPerBeat = std::clamp(Ruler().Width() / std::max(ContentEnd() * 1.05, 1.0), 0.25, 400.0);
		m_scrollX = 0;
		UpdateScrollBar();
	}
	Redraw();
}


////////////////////////////////////////////////////////////////////////////////
// Курсор песни в открытой партии

int64 CTimelineWnd::PartPass(double song) const
{
	const auto &clip = Data().clips[m_current];
	const auto &part = *CurrentPart();
	if(part.IsAudio() || part.length <= 0)
		return 0;
	return static_cast<int64>(std::floor((std::clamp(song - clip.start, 0.0, std::max(clip.length - 1.0, 0.0)) + clip.offset) / part.length));
}


double CTimelineWnd::PassStart(int64 pass) const
{
	const auto &clip = Data().clips[m_current];
	const auto &part = *CurrentPart();
	return part.IsAudio() ? clip.start : static_cast<double>(clip.start) - clip.offset + static_cast<double>(pass) * part.length;
}


int64 CTimelineWnd::ShownPass() const
{
	return m_drag == Drag::SeekNote ? m_seekPass : PartPass((m_cursor >= 0 ? m_cursor : m_playFrom) * Beat);
}


// Место песни под мышью на линейке редактора.
double CTimelineWnd::NoteCursorBeat(int x) const
{
	const auto &clip = Data().clips[m_current];
	const auto &part = *CurrentPart();
	const double length = part.length, ticks = std::max(XNote(x), 0.0);
	const int32 snap = Snap();
	double from = PassStart(m_seekPass);
	if(part.IsAudio() || static_cast<double>(clip.offset) + clip.length <= length)
		return std::max(Round(from + ticks, snap), int32(0)) / Beat;
	// Партия повторяется: место остаётся в том же повторе, а не звучащее в нём берётся в соседнем.
	const double inside = std::min(ticks, length - 1);
	if(from + inside < clip.start)
		from += length;
	else if(from + inside >= static_cast<double>(clip.start) + clip.length)
		from -= length;
	int32 time = Round(from + inside, snap);
	if(time >= from + length)
		time -= snap;
	return std::max(time, int32(0)) / Beat;
}


void CTimelineWnd::ShowNoteCursor(double beat)
{
	if(!CurrentPart())
		return;
	const auto &clip = Data().clips[m_current];
	const double song = beat * Beat;
	if(song < clip.start || song > static_cast<double>(clip.start) + clip.length)
		return;
	const CRect ruler = NoteRuler();
	const double ticks = EditorTicks(song);
	if(const int x = NoteX(ticks); x >= ruler.left && x < ruler.right - S(20))
		return;
	m_noteScrollX = std::max(0, static_cast<int>(ticks / Beat * m_notePxPerBeat) - static_cast<int>(ruler.Width()) / 10);
	Redraw();
}


// Редактор листается страницами: ноты стоят на месте, пока курсор до края не дошёл.
void CTimelineWnd::FollowNotes(double was, double now)
{
	if(!CurrentPart())
		return;
	const auto &clips = Data().clips;
	const auto &clip = clips[m_current];
	const auto inside = [](const Timeline::Clip &c, double beat) { return beat * Beat >= c.start && beat * Beat < static_cast<double>(c.start) + c.length; };
	if(!inside(clip, now))
	{
		// Во всё окно соседей не видно: за сегментом открывается следующий на той же дорожке.
		if(!Full() || !IsNotes() || !m_notes.empty() || m_keys || m_recording || !m_followNotes || now < was || !inside(clip, was))
			return;
		for(size_t i = 0; i < clips.size(); i++)
		{
			const auto &part = Data().parts[clips[i].part];
			if(clips[i].track != clip.track || !inside(clips[i], now) || part.target.type != Timeline::TargetType::Notes || part.IsAudio() || part.IsPattern())
				continue;
			SelectClip(static_cast<int>(i));
			ShowNoteCursor(now);
			return;
		}
		return;
	}
	const CRect ruler = NoteRuler();
	if(const int x = NoteX(EditorTicks(now * Beat)); x >= ruler.left && x < ruler.right - S(20))
		m_followNotes = true;
	else if(m_followNotes)
		ShowNoteCursor(now);
}


void CTimelineWnd::DrawNoteCursor(CDC &dc)
{
	if(!CurrentPart())
		return;
	const CRect ruler = NoteRuler();
	const int bottom = Client().bottom;
	const auto line = [&](double beat, COLORREF color)
	{
		const int x = NoteX(EditorTicks(beat * Beat));
		if(x < ruler.left || x >= ruler.right)
		{
			// Курсор за краем: стрелка в его сторону.
			const bool left = x < ruler.left;
			for(int i = 0; i < S(6); i++)
				dc.FillSolidRect(left ? ruler.left + S(2) + i : ruler.right - S(3) - i, ruler.CenterPoint().y - i, 1, 2 * i + 1, color);
			return;
		}
		dc.FillSolidRect(x, ruler.top, 2, bottom - ruler.top, color);
		for(int i = 0; i < S(7); i++)
			dc.FillSolidRect(std::max<int>(ruler.left, x + 1 - (S(7) - 1 - i)), ruler.top + i, 2 * (S(7) - 1 - i) + 1, 1, color);
	};
	line(m_playFrom, m_cursor >= 0 ? RGB(120, 110, 70) : Accent);
	if(m_cursor >= 0)
		line(m_cursor, White);
	// Клавиша напротив мыши — с именем.
	if(const CRect area = NoteArea(); m_hoverRow >= 0 && IsNotes() && !IsDrums() && area.Height() > S(20))
	{
		auto *oldFont = dc.SelectObject(CMainFrame::GetGUIFont());
		dc.SetBkMode(TRANSPARENT);
		CRect r(area.left - S(34), RowY(m_hoverRow), area.left, RowY(m_hoverRow) + KeyHeight());
		if(r.Height() < S(14))
			r.InflateRect(0, (S(14) - r.Height() + 1) / 2);
		r.OffsetRect(0, std::max<int>(0, area.top - r.top) - std::max<int>(0, r.bottom - area.bottom));
		dc.FillSolidRect(r, Accent);
		DrawName(dc, mpt::ToCString(m_doc.GetSoundFile().GetNoteName(static_cast<ModCommand::NOTE>(NOTE_MAX - m_hoverRow))), r, Ink(Accent), DT_CENTER);
		dc.SelectObject(oldFont);
	}
}


////////////////////////////////////////////////////////////////////////////////
// Полосы прокрутки

CRect CTimelineWnd::ScrollRail(bool notes) const
{
	CRect r = notes ? NoteArea() : Tracks();
	if(r.Height() < S(40) || (notes ? !HasRows() || MaxNoteScroll() <= 0 : TrackRows() * TrackHeight() <= r.Height()))
		return {};
	r.left = r.right - S(11);
	return r;
}


CRect CTimelineWnd::ScrollThumb(bool notes) const
{
	CRect r = ScrollRail(notes);
	if(r.IsRectEmpty())
		return r;
	const int height = r.Height(), most = notes ? MaxNoteScroll() : TrackRows() * TrackHeight() - height;
	const int size = std::max(S(24), MulDiv(height, height, height + most));
	r.top += MulDiv(std::clamp(notes ? m_noteScrollY : m_scrollY, 0, most), height - size, most);
	r.bottom = r.top + size;
	return r;
}


void CTimelineWnd::DrawScroll(CDC &dc, bool notes)
{
	const CRect rail = ScrollRail(notes);
	if(rail.IsRectEmpty())
		return;
	dc.FillSolidRect(rail, Back);
	CRect thumb = ScrollThumb(notes);
	thumb.DeflateRect(S(2), S(1));
	Fill(dc, thumb, RGB(88, 94, 108));
}


void CTimelineWnd::DragScroll(CPoint point)
{
	const CRect rail = ScrollRail(m_scrollNotes);
	if(rail.IsRectEmpty())
		return;
	const int most = m_scrollNotes ? MaxNoteScroll() : TrackRows() * TrackHeight() - rail.Height();
	(m_scrollNotes ? m_noteScrollY : m_scrollY) = m_panY + MulDiv(point.y - m_dragFrom.y, most, std::max<int>(1, rail.Height() - ScrollThumb(m_scrollNotes).Height()));
	ClampScroll();
}


////////////////////////////////////////////////////////////////////////////////
// Редактор во всё окно

void CTimelineWnd::ClickFull()
{
	ShowFull(!m_full);
	m_fullChanged = ::GetTickCount64();
}


void CTimelineWnd::ShowFull(bool on)
{
	if(on == m_full || (on && !CurrentPart()))
		return;
	if(on)
	{
		CloseEffects();
		FinishRename(true);
		m_orders.clear();
		m_fullPx = m_notePxKept > 0 ? m_notePxKept : m_notePxPerBeat;
		m_fullKey = m_keyHeight;
		m_full = true;
		if(IsNotes() && !IsDrums() && !CurrentPart()->notes.empty())
		{
			// Все ноты партии по высоте, если строки при этом не слишком мелкие или крупные.
			const auto &notes = CurrentPart()->notes;
			const auto [low, high] = std::minmax_element(notes.begin(), notes.end(), [](const auto &a, const auto &b) { return a.note < b.note; });
			m_keyHeight = std::clamp(static_cast<double>(NoteArea().Height()) / (high->note - low->note + 7) / (S(100) / 100.0), 14.0, 22.0);
		}
		ZoomToFit(true);
		if(IsNotes())
			m_notePxPerBeat = std::clamp(m_notePxPerBeat, static_cast<double>(S(28)), static_cast<double>(S(160)));
		m_followNotes = true;
		ShowNoteCursor(m_cursor >= 0 ? m_cursor : m_playFrom);
	} else
	{
		const bool part = CurrentPart() != nullptr, whole = part && (IsAudio() || IsPattern());
		const double left = part ? XNote(NoteRuler().left) / Beat : 0.0, middle = part && IsNotes() ? static_cast<double>(m_noteScrollY + NoteArea().Height() / 2) / KeyHeight() : 0.0;
		m_full = false;
		m_keyHeight = m_fullKey;
		m_notePxPerBeat = m_fullPx;
		m_notePxKept = whole ? m_fullPx : 0.0;
		m_noteScrollX = std::max(0, static_cast<int>(left * m_notePxPerBeat));
		if(whole)
			ZoomToFit(true);
		else if(part && IsNotes())
			m_noteScrollY = static_cast<int>(middle * KeyHeight()) - NoteArea().Height() / 2;
	}
	PlacePalette();
	ClampScroll();
}

OPENMPT_NAMESPACE_END
