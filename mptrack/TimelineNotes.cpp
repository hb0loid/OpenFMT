/*
 * TimelineNotes.cpp
 * -----------------
 * Purpose: Timeline window: toolbar, instrument list, track headers, note editor (slides, pitch curves, note lanes) and songs without patterns.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineTab.h"
#include "TempoDetect.h"
#include <numeric>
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
#include "View_tre.h"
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
		tool.menu = id == ToolSnap || id == ToolBar || id == ToolScale || id == ToolTrack;
		const int w = HasIcon(id) ? S(32) : width ? S(width) : dc.GetTextExtent(tool.text).cx + S(tool.menu ? 30 : 20);
		tool.rect = CRect(x, bar.top + S(4), x + w, bar.bottom - S(4));
		x = tool.rect.right + S(HasIcon(id) ? 2 : 4);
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
	if(const CRect clock = ClockRect(); !clock.IsRectEmpty())
	{
		Tool time;
		time.id = ToolTime;
		time.rect = clock;
		m_tools.push_back(time);
	} else
	{
		add(ToolTime, {}, _T(""), false, 124);
	}
	x += S(8);
	add(ToolFollow, _T("Follow"), _T("The view follows the playing position (F)"), m_follow);
	add(ToolRipple, _T("Ripple"), _T("Deleting, inserting, moving and resizing a segment also moves the following segments of the track (R)"), m_ripple);
	add(ToolKeys, _T("Keyboard"), _T("Letters and MIDI keys enter notes: step by step, or live while the song plays (K, Esc)"), m_keys);
	x += S(8);
	add(ToolSnap, text, _T("Grid step. Hold Alt to ignore the grid"));
	// Кнопки справа важнее: темп и размер в узком окне уступают им место
	const int right = static_cast<int>(bar.right) - S(6 + 32 * 2 + 2 * 2 + 26) - S(8);
	const auto fits = [&]()
	{
		if(x <= right || m_tools.empty())
			return;
		x = m_tools.back().rect.left;
		m_tools.pop_back();
	};
	add(ToolTempo, Number(sndFile.Order(0).GetDefaultTempo().ToDouble()) + _T(" BPM"), _T("Tempo at the start of the song. The wheel changes it too. Right-click: find it from a recording"));
	fits();
	text.Format(_T("%d/4"), static_cast<int>(std::lround(BeatsPerBar())));
	add(ToolBar, text, _T("Beats per bar"));
	fits();
	if(Full())
	{
		// Дорожка открытого сегмента: у развёрнутого редактора её самой не видно.
		const size_t track = Data().clips[m_current].track;
		const Timeline::Track values = track < Data().tracks.size() ? Data().tracks[track] : Timeline::Track{};
		const CString name = TrackName(track);
		x += S(8);
		add(ToolTrack, {}, _T("Track of this segment. Click: open another one at the same place (PgUp, PgDn)"), false, std::clamp(MulDiv(dc.GetTextExtent(name).cx, 100, S(100)) + 32, 60, 200));
		m_tools.back().text = name;  // имя от пользователя не переводится
		fits();
		add(ToolMute, {}, _T("Mute this track"), values.mute, 26);
		m_tools.back().text = _T("M");
		fits();
		add(ToolSolo, {}, _T("Solo this track. Ctrl+click: only this one"), values.solo, 26);
		m_tools.back().text = _T("S");
		fits();
	}
	// Что показывать — у правого края.
	x = std::max(x + S(8), static_cast<int>(bar.right) - S(6 + 32 * 2 + 2 * 2 + 26));
	add(ToolInstruments, _T("Instruments"), _T("Show the instrument list"), ListShown());
	add(ToolPatterns, _T("Pattern Track"), _T("Off: the song has no patterns, its length follows the segments"), !Free());
	add(ToolHelp, _T("?"), _T("Mouse and keys"), false, 26);

	if(!HasEditor())
	{
		dc.SelectObject(oldFont);
		return;
	}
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
		add(ToolSlide, slides[static_cast<int>(slide)], _T("How the note comes from the previous one: selected notes or new ones (Shift+L)"), slide != Slide::None && !IsDrums(), 0, !IsDrums());
		add(ToolPitch, _T("Pitch Curve"), _T("Draw pitch over the notes: click adds a point, the right button erases (P)"), PitchMode(), 0, !IsDrums());
		add(ToolNote, _T("Note..."), _T("Everything about the selected notes: instrument, pan, vibrato, arpeggio (Enter)"), false, 0, !m_notes.empty());
		add(ToolGhosts, _T("Other Parts"), _T("Show the notes of other segments playing here (G). Right-click: transparency"), m_ghosts && !IsDrums(), 0, !IsDrums());
		add(ToolDrums, _T("Drums"), _T("A row for every drum instead of piano keys (D)"), IsDrums());
		x += S(6);
		if(!IsDrums())
			add(ToolScale, ScaleText(), _T("Scale of the song: rows outside it are darker. The menu can find it from the notes and keep new notes in it"));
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
	case ToolScale: ScaleMenu(); break;
	case ToolTrack: TrackListMenu(); break;
	case ToolMute: ToggleFlag(Data().clips[m_current].track, TrackPart::Mute); break;
	case ToolSolo:
		if(Key(VK_CONTROL))
			SoloOnly(Data().clips[m_current].track);
		else
			ToggleFlag(Data().clips[m_current].track, TrackPart::Solo);
		break;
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
		{
			auto *main = CMainFrame::GetMainFrame();
			auto &bar = main->GetTreeBar();
			const bool shown = ListShown();
			if(!bar.IsVisible())
				main->SendMessage(WM_COMMAND, IDD_TREEVIEW);
			bar.m_pModTree->ShowInstruments(!shown);
		}
		break;
	case ToolHelp: ShowHelp(); break;
	case ToolKeys: SetKeys(!m_keys); break;
	case ToolSlide:
		SetSlide(static_cast<Slide>((static_cast<int>(m_notes.empty() ? m_newSlide : m_notes.front().slide) + 1) % 3));
		break;
	case ToolPitch: m_pitchMode = !m_pitchMode; break;
	case ToolNote: EditNotes(); break;
	case ToolGhosts: m_ghosts = !m_ghosts; break;
	case ToolDrums: ToggleDrums(); break;
	case ToolFull: ClickFull(); break;
	}
	if(m_hWnd)
		Redraw();
	return true;
}


// Записи на дорожках звучат в своём темпе: их края остаются на тех же местах записи, а не тянутся за сеткой.
void CTimelineWnd::SetTempo(double bpm, bool exact)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	const TEMPO tempo{std::clamp(bpm, 32.0, 1000.0)}, was = sndFile.Order(0).GetDefaultTempo();
	const bool wasExact = sndFile.m_playBehaviour[kExactTickDuration];
	exact |= wasExact;
	if(tempo == was && exact == wasExact)
		return;
	const auto &data = Data();
	const auto isRecording = [&](const Timeline::Clip &clip) { return PartSample(data.parts[clip.part]) && !data.parts[clip.part].FitsBeats(); };
	const bool resize = !HasTempoGraph() && std::any_of(data.clips.begin(), data.clips.end(), isRecording);
	if(resize)
	{
		if(m_undo.empty() || !m_undo.back().tempo || !m_redo.empty())
		{
			m_undo.push_back(Data());
			m_undo.back().tempo = was;
			m_undo.back().exact = wasExact;
			if(m_undo.size() > MaxUndo)
				m_undo.erase(m_undo.begin());
			m_redo.clear();
		}
		if(m_rebuildIn > 0)
			Rebuild();
	}
	std::vector<double> ends(data.clips.size(), 0.0);
	if(resize)
		for(size_t i = 0; i < ends.size(); i++)
			if(const auto &clip = data.clips[i]; isRecording(clip))
				ends[i] = SourceAt(data.parts[clip.part], clip, clip.length);
	ApplyTempo(tempo, exact);
	if(resize)
	{
		m_rebuildIn = 0;
		Rebuild();
		Timeline::Data result = Data();
		std::vector<size_t> sorted(ends.size());
		std::iota(sorted.begin(), sorted.end(), size_t(0));
		std::stable_sort(sorted.begin(), sorted.end(), [&](size_t a, size_t b) { return std::tie(data.clips[a].track, data.clips[a].start) < std::tie(data.clips[b].track, data.clips[b].start); });
		for(size_t n = 0; n < sorted.size(); n++)
		{
			const size_t i = sorted[n];
			const auto &old = data.clips[i];
			if(!isRecording(old))
				continue;
			auto &clip = result.clips[i];
			// Разрезанная запись остаётся целой: куски, стоявшие встык, встык и стоят.
			if(n > 0)
			{
				const size_t p = sorted[n - 1];
				const auto &before = data.clips[p];
				if(before.track == old.track && isRecording(before) && data.parts[before.part].target == data.parts[old.part].target && std::abs(before.start + before.length - old.start) <= 1
					&& std::abs(ends[p] - old.source) <= PartSample(data.parts[old.part])->nC5Speed * 0.005)
					clip.start = result.clips[p].start + result.clips[p].length;
			}
			const auto &part = result.parts[clip.part];
			const double length = TicksAt(part, clip, ends[i]);
			clip.length = std::max(int32(1), static_cast<int32>(std::lround(length)));
			if(ends[i] >= PartSample(part)->nLength - 1.0)
				clip.length = std::max(int32(1), static_cast<int32>(std::ceil(length)));
			const double ratio = static_cast<double>(clip.length) / std::max(old.length, int32(1));
			clip.fadeIn = static_cast<int32>(std::lround(old.fadeIn * ratio));
			clip.fadeOut = static_cast<int32>(std::lround(old.fadeOut * ratio));
		}
		// Соседа, стоявшего отдельно, запись не накрывает.
		for(size_t n = 0; n + 1 < sorted.size(); n++)
		{
			const auto &old = data.clips[sorted[n]], &next = data.clips[sorted[n + 1]];
			auto &clip = result.clips[sorted[n]];
			if(const int32 room = result.clips[sorted[n + 1]].start - clip.start; isRecording(old) && old.track == next.track && old.start + old.length <= next.start && room > 0 && clip.length > room)
				clip.length = room;
		}
		result.Normalize();
		{
			CriticalSection cs;
			sndFile.SwapTimeline(result);
		}
		Rebuild();
	}
	Redraw();
}


// Классический темп считает тик целым числом отсчётов: 140 играют как 140,09, и длинная запись уходит от сетки.
bool CTimelineWnd::ExactTempo() const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	return sndFile.m_nTempoMode == TempoMode::Modern || sndFile.m_playBehaviour[kExactTickDuration];
}


void CTimelineWnd::ApplyTempo(TEMPO tempo, bool exact)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	{
		CriticalSection cs;
		// Играющая песня подхватывает новый темп, если его никто не менял по ходу.
		if(sndFile.m_PlayState.m_nMusicTempo == sndFile.Order(0).GetDefaultTempo())
			sndFile.m_PlayState.m_nMusicTempo = tempo;
		sndFile.Order(0).SetDefaultTempo(tempo);
		sndFile.m_playBehaviour.set(kExactTickDuration, exact);
	}
	m_doc.SetModified();
	m_doc.UpdateAllViews(nullptr, SequenceHint().Data());
}


bool CTimelineWnd::HasTempoGraph() const
{
	return std::any_of(Data().clips.begin(), Data().clips.end(), [&](const auto &clip) { return Data().parts[clip.part].target.type == Timeline::TargetType::Tempo; });
}


// Долей в минуту на самом деле: темп трекера равен им только при шести тиках на строку и четырёх строках на долю.
double CTimelineWnd::BeatsPerMinute() const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const auto &order = sndFile.Order(0);
	return 60000.0 / std::max(1.0, sndFile.GetRowDuration(order.GetDefaultTempo(), order.GetDefaultSpeed()) * std::max(sndFile.m_nDefaultRowsPerBeat, ROWINDEX(1)));
}


bool CTimelineWnd::CanDetectTempo(int clip) const
{
	if(clip < 0 || clip >= static_cast<int>(Data().clips.size()) || HasTempoGraph())
		return false;
	const auto &part = Data().parts[Data().clips[clip].part];
	return PartSample(part) && !part.FitsBeats();
}


// Запись, по которой искать темп: выбранная, а без неё — самая длинная.
int CTimelineWnd::TempoClip() const
{
	if(CanDetectTempo(m_current))
		return m_current;
	int best = -1;
	for(int i = 0; i < static_cast<int>(Data().clips.size()); i++)
		if(CanDetectTempo(i) && (best < 0 || Data().clips[i].length > Data().clips[best].length))
			best = i;
	return best;
}


void CTimelineWnd::TempoMenu()
{
	const int clip = TempoClip();
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (clip >= 0 ? 0 : MF_GRAYED), 1, _T("&Detect from the Recording..."));
	// Ниже — только песни с классическим темпом: современный точен всегда.
	const bool canChange = m_doc.GetSoundFile().m_nTempoMode != TempoMode::Modern && m_doc.GetModType() == MOD_TYPE_MPT && !m_doc.GetSoundFile().m_famiTracker;
	menu.AppendMenu(MF_STRING | (ExactTempo() ? MF_CHECKED : 0) | (canChange ? 0 : MF_GRAYED), 2, _T("&Exact Tempo, without Rounding"));
	const CPoint at = ScreenPos(CPoint(ToolRect(ToolTempo).left, ToolRect(ToolTempo).bottom));
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	if(id == 1)
		DetectClipTempo(clip, at);
	if(id == 2)
	{
		ApplyTempo(m_doc.GetSoundFile().Order(0).GetDefaultTempo(), !ExactTempo());
		Rebuild();
		Redraw();
	}
}


void CTimelineWnd::DetectClipTempo(int index, CPoint at)
{
	if(!CanDetectTempo(index))
		return;
	DetectedTempo found;
	{
		CWaitCursor wait;
		const auto &clip = Data().clips[index];
		const auto &part = Data().parts[clip.part];
		const ModSample &sample = *PartSample(part);
		const double rate = std::max(1.0, part.AudioRate(sample, 1.0));
		const size_t from = std::min<size_t>(clip.source, sample.nLength);
		size_t to = static_cast<size_t>(std::clamp(SourceAt(part, clip, clip.length), static_cast<double>(from), static_cast<double>(sample.nLength)));
		// Короткий кусок слушаем вместе с тем, что за его краем.
		if(to - from < rate * 20)
			to = sample.nLength;
		const int channels = sample.GetNumChannels();
		const bool wide = sample.uFlags[CHN_16BIT], reverse = part.IsReversed();
		found = DetectTempo(to - from, rate, [&](size_t i)
		{
			const size_t frame = (reverse ? sample.nLength - 1 - (from + i) : from + i) * channels;
			float value = 0;
			for(int c = 0; c < channels; c++)
				value += wide ? sample.sample16()[frame + c] / 32768.0f : sample.sample8()[frame + c] / 128.0f;
			return value / channels;
		});
	}
	if(!(found.bpm > 0))
	{
		Reporting::Information(_T("No steady beat was found in this recording."), _T("Timeline"), this);
		return;
	}
	// Вдвое быстрее и вдвое медленнее — тоже верный счёт, выбирает автор.
	const double tempos[] = {found.bpm, found.bpm / 2, found.bpm * 2};
	CMenu menu;
	menu.CreatePopupMenu();
	for(int i = 0; i < 3; i++)
	{
		CString text;
		text.Format(Lang::Tr(_T("Song Tempo: %s BPM")), Number(std::round(tempos[i] * 100) / 100).GetString());
		menu.AppendMenu(MF_STRING, i + 1, text);
		if(!i)
			menu.AppendMenu(MF_SEPARATOR);
	}
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	if(id < 1 || index >= static_cast<int>(Data().clips.size()))
		return;
	const double bpm = tempos[id - 1];
	const size_t steps = m_undo.size();
	SetTempo(m_doc.GetSoundFile().Order(0).GetDefaultTempo().ToDouble() * bpm / BeatsPerMinute(), !ExactTempo());
	const bool changed = m_undo.size() > steps || (!m_undo.empty() && m_undo.back().tempo);
	// Доли записи — на сетку. Вместе с ней едет всё выделенное.
	const auto &clip = Data().clips[index];
	const double beat = clip.start / Beat + found.offset * bpm / 60;
	int32 shift = static_cast<int32>(std::lround((std::round(beat) - beat) * Beat));
	std::set<size_t> moved = m_clips;
	if(!moved.count(index))
		moved = {static_cast<size_t>(index)};
	int32 first = clip.start;
	for(const size_t i : moved)
		first = std::min(first, Data().clips[i].start);
	while(first + shift < 0)
		shift += Timeline::TicksPerBeat;
	if(shift)
	{
		const size_t before = m_undo.size();
		Change([&](Timeline::Data &data)
		{
			for(const size_t i : moved)
				data.clips[i].start += shift;
		});
		if(changed && m_undo.size() == before + 1)
			m_undo.back().joined = true;
	}
	UpdateScrollBar();
}


////////////////////////////////////////////////////////////////////////////////
// Инструмент новых нот

CString CTimelineWnd::ItemName(int item, bool samples) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(samples || !sndFile.GetNumInstruments())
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


INSTRUMENTINDEX CTimelineWnd::PenInstrument() const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const int count = sndFile.GetNumInstruments() ? sndFile.GetNumInstruments() : sndFile.GetNumSamples();
	if(m_pen && m_pen <= count && (!sndFile.GetNumInstruments() || sndFile.Instruments[m_pen]))
		return m_pen;
	const auto *part = CurrentPart();
	return part && IsNotes() ? part->instrument : INSTRUMENTINDEX(0);
}


// Инструменты песни на виду: они в дереве боковой панели главного окна.
bool CTimelineWnd::ListShown() const
{
	auto &bar = CMainFrame::GetMainFrame()->GetTreeBar();
	return bar.IsVisible() && bar.m_pModTree->Timeline() == this && bar.m_pModTree->InstrumentsShown();
}


// Выбранный инструмент получают выделенные ноты, а дальше им ставятся новые.
void CTimelineWnd::PickInstrument(INSTRUMENTINDEX instrument)
{
	if(m_drag != Drag::None)
		return;
	const bool hidden = KeysHidden();
	m_pen = instrument;
	uint8 heard = NOTE_MIDDLEC;
	const auto &rows = IsDrums() ? CurrentPart()->drums : m_strip;
	if(const auto row = std::find_if(rows.begin(), rows.end(), [&](const auto &r) { return r.instrument == instrument; }); row != rows.end())
		heard = row->note;
	// Только что поставленная нота тоже выделена, но её меняли бы не нарочно.
	if(HasEditor() && IsNotes() && m_noteWasThere && !m_notes.empty() && EnsureFormat())
	{
		m_before = Data();
		m_notesBefore = m_notes;
		ChangeSample(m_notesBefore, instrument);
		FinishEdit();
		heard = m_notes.front().note;
	}
	UpdateStrip();
	if(hidden && !KeysHidden())
		ScrollToNotes();
	Preview(heard, instrument);
	Redraw();
}


void CTimelineWnd::DragItem(int item, bool sample, CPoint screen)
{
	if(m_drag != Drag::None)
		return;
	ScreenToClient(&screen);
	m_dragItem = item;
	m_dragSample = sample;
	StartDrag(Drag::Palette, screen);
	Redraw();
}


// Отпустили над дорожкой: новый сегмент; над сегментом нот — его инструмент.
void CTimelineWnd::DropItem(CPoint point)
{
	if(!Client().PtInRect(point))
		return;
	const auto instrument = static_cast<INSTRUMENTINDEX>(m_dragItem);
	if(IsNotes() && HasEditor() && !m_dragSample && point.y >= NoteRuler().top)
		return IsDrums() ? AddDrums(instrument) : AddStrip(instrument, OverStrip(point) || KitRows(instrument).size() > 1);
	if(Tracks().PtInRect(point))
		DropInstrument(TrackAt(point.y), point, m_dragItem, m_dragSample);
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
		Change([&](Timeline::Data &data) { data.parts[index].ReplaceInstrument(m_pen); });
		SelectClip(clip);
		return;
	}
	if(track < static_cast<int>(Timeline::MaxTracks))
		CreateClip(track, XBeat(point.x));
}


// Начало меню инструмента в боковой панели; остальное дописывает дерево.
void CTimelineWnd::ItemMenu(HMENU menu, INSTRUMENTINDEX instrument)
{
	if(m_drag != Drag::None)
		return;
	m_pen = instrument;
	UpdateStrip();
	Redraw();
	const bool editor = HasEditor() && IsNotes(), hits = Timeline::Part::IsHit(m_strip, instrument);
	const auto add = [&](bool can, UINT id, const TCHAR *text) { ::AppendMenu(menu, MF_STRING | (can ? 0 : MF_GRAYED), id, text); };
	add(editor && !m_notes.empty(), ID_MODTREE_USE_NOTES, _T("Use for &Selected Notes"));
	add(IsNotes(), ID_MODTREE_USE_SEGMENT, _T("Use for the &Whole Segment"));
	add(editor && UsesInstrument(instrument), ID_MODTREE_SELECT_NOTES, _T("&Select Notes"));
	add(editor && !IsDrums(), ID_MODTREE_HITS, hits ? _T("&Keys for All Notes") : _T("&Drum with Its Own Hits"));
	::AppendMenu(menu, MF_SEPARATOR, 0, nullptr);
}


void CTimelineWnd::ItemCommand(UINT id, INSTRUMENTINDEX instrument)
{
	if(m_drag != Drag::None)
		return;
	switch(id)
	{
	case ID_MODTREE_USE_NOTES:
		if(!m_notes.empty() && EnsureFormat())
		{
			m_before = Data();
			m_notesBefore = m_notes;
			ChangeSample(m_notesBefore, instrument);
			FinishEdit();
		}
		break;
	case ID_MODTREE_USE_SEGMENT: SetInstrument(instrument); break;
	case ID_MODTREE_SELECT_NOTES:
		if(!CurrentPart())
			break;
		ClearSelection();
		for(const auto &note : CurrentPart()->notes)
			if(CurrentPart()->InstrumentOf(note) == instrument)
				m_notes.push_back(note);
		m_noteWasThere = true;
		Redraw();
		break;
	case ID_MODTREE_HITS: Timeline::Part::IsHit(m_strip, instrument) ? SetKeys(instrument) : SetHits(instrument); break;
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
	const int row = all >= S(49) ? y + S(5) : y + (all - S(18)) / 2;
	if(all < S(49) && (part == TrackPart::Volume || part == TrackPart::Level || part == TrackPart::Pan))
		return {};
	switch(part)
	{
	case TrackPart::Name: return CRect(folder ? S(23) : left, row - S(2), right - S(74), row + S(20));
	case TrackPart::Fold: return folder ? CRect(S(5), row, S(22), row + S(18)) : CRect();
	case TrackPart::Effects: return CRect(right - S(70), row, right - S(49), row + S(18));
	case TrackPart::Mute: return CRect(right - S(47), row, right - S(27), row + S(18));
	case TrackPart::Solo: return CRect(right - S(25), row, right - S(5), row + S(18));
	case TrackPart::Volume: return CRect(left - S(2), y + S(25), S(112), y + S(39));
	case TrackPart::Level: return CRect(S(113), y + S(24), S(149), y + S(40));
	case TrackPart::Pan: return CRect(S(150), y + S(25), right - S(4), y + S(39));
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
	for(const auto part : {TrackPart::Fold, TrackPart::Effects, TrackPart::Mute, TrackPart::Solo, TrackPart::Volume, TrackPart::Level, TrackPart::Pan})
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
	return CRect(volume.left + S(2), volume.bottom + S(2), HeaderWidth() - S(5), volume.bottom + S(2) + 2 * S(3) + 1);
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
		RoundBox(dc, r, muted ? RGB(176, 74, 66) : Button, Panel, S(4));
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
			const COLORREF back = moving ? RGB(50, 56, 68) : TrackSelected(t) ? RGB(41, 45, 54) : folder >= 0 ? RGB(28, 30, 36) : Panel;
			if(back != Panel)
				dc.FillSolidRect(all, back);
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
				RoundBox(dc, r, color ? color : Button, back, S(4));
				DrawText(dc, text, r, color ? White : exists ? Text : Dim, DT_CENTER);
			};
			button(TrackPart::Effects, _T("FX"), t == m_effectsTrack ? RGB(92, 108, 138) : track.plugin ? RGB(58, 118, 150) : 0);
			button(TrackPart::Mute, _T("M"), track.mute ? RGB(176, 74, 66) : 0);
			button(TrackPart::Solo, _T("S"), track.solo ? RGB(186, 152, 52) : 0);
			dc.FillSolidRect(0, all.bottom - 1, header.right, 1, Line);
			if(TrackRect(t, TrackPart::Volume).IsRectEmpty())
				continue;
			DrawTrackFaders(dc, t, back);
			if(const CRect meter = MeterRect(t); exists)
			{
				const int height = (meter.Height() - 1) / 2;
				dc.FillSolidRect(meter.left, meter.top, meter.Width(), height, RGB(24, 26, 31));
				dc.FillSolidRect(meter.left, meter.top + height + 1, meter.Width(), height, RGB(24, 26, 31));
			}
		}
	}
	dc.FillSolidRect(header.right - 1, header.top, 1, header.Height(), Bar);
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
	if(const int index = PitchMode() && !OverStrip(point) ? BendNoteAt(point) : NoteAt(point); index >= 0 && !NoteSelected(CurrentPart()->notes[index]))
	{
		m_notes.assign(1, CurrentPart()->notes[index]);
		Redraw();
	}
	const UINT some = m_notes.empty() ? MF_GRAYED : 0;
	const bool smooth = !m_notes.empty() && std::all_of(m_notes.begin(), m_notes.end(), [](const auto &n) { return n.bend.empty() || n.HasSmoothBend(); });
	const auto slide = [&](Slide s) { return !m_notes.empty() && m_notes.front().slide == s ? MF_CHECKED : 0; };
	const bool bends = std::any_of(m_notes.begin(), m_notes.end(), [](const auto &n) { return !n.bend.empty(); });
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | some, 1, _T("&Properties...\tEnter"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | some | slide(Slide::None), 2, _T("&No Slide"));
	menu.AppendMenu(MF_STRING | some | slide(Slide::Glide), 3, _T("&Glide from the Previous Note\tShift+L"));
	menu.AppendMenu(MF_STRING | some | slide(Slide::Legato), 4, _T("&Legato\tL"));
	menu.AppendMenu(MF_STRING | (bends ? smooth ? MF_CHECKED : 0 : MF_GRAYED), 10, _T("S&mooth Pitch Curve"));
	menu.AppendMenu(MF_STRING | (bends ? 0 : MF_GRAYED), 5, _T("&Clear Pitch Curve"));
	menu.AppendMenu(MF_STRING | (bends ? 0 : MF_GRAYED), 11, _T("C&opy Pitch Curve"));
	menu.AppendMenu(MF_STRING | (m_bendClipboard.empty() ? MF_GRAYED : some), 12, _T("Paste P&itch Curve"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | some, 13, _T("Duplicate"));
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
	case 11: m_bendClipboard = std::find_if(m_notes.begin(), m_notes.end(), [](const auto &n) { return !n.bend.empty(); })->bend; break;
	case 12:
		ModifyNotes([this](Timeline::Note &n)
		{
			// Нота короче — кривая обрывается вместе с ней.
			n.bend = m_bendClipboard;
			if(n.bend.back().time > n.length)
				n.bend = n.CutBend(0, n.length);
		});
		break;
	case 13: DuplicateNotes(); break;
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
	case 10: ModifyNotes([smooth](Timeline::Note &n) { n.SmoothBend(!smooth); }); break;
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


// Прямая от места щелчка до мыши: ровное нарастание или спад. Если под ней есть выделенные ноты — только они.
void CTimelineWnd::LaneLine(CPoint point)
{
	const CRect area = VolumeArea();
	const CPoint from = m_dragFrom.x <= point.x ? m_dragFrom : point, to = m_dragFrom.x <= point.x ? point : m_dragFrom;
	const uint16 index = m_before.clips[m_currentBefore].part;
	const auto under = [&](const Timeline::Note &n) { const int x = NoteX(n.start) + S(1); return x >= from.x - S(4) && x <= to.x + S(4); };
	const bool anySelected = std::any_of(m_notesBefore.begin(), m_notesBefore.end(), under);
	std::vector<Timeline::Note> selected;
	Live([&](Timeline::Data &data)
	{
		for(auto &n : data.parts[index].notes)
		{
			const bool was = std::find(m_notesBefore.begin(), m_notesBefore.end(), n) != m_notesBefore.end();
			if(under(n) && (was || !anySelected))
			{
				const double part = to.x > from.x ? std::clamp((NoteX(n.start) + S(1) - from.x) / static_cast<double>(to.x - from.x), 0.0, 1.0) : 1.0;
				SetLaneValue(n, (area.bottom - (from.y + (to.y - from.y) * part)) / std::max<int>(1, area.Height() - S(6)));
			}
			if(was)
				selected.push_back(n);
		}
	});
	m_notes = std::move(selected);
}


CRect CTimelineWnd::NoteFrame() const
{
	if(m_notes.size() < 2 || PitchMode() || !IsNotes() || std::any_of(m_notes.begin(), m_notes.end(), [&](const auto &n) { return IsHit(n); }))
		return {};
	CRect r = NoteRect(m_notes.front());
	for(const auto &n : m_notes)
	{
		const CRect note = NoteRect(n);
		r = CRect(std::min(r.left, note.left), std::min(r.top, note.top), std::max(r.right, note.right), std::max(r.bottom, note.bottom));
	}
	r.InflateRect(S(8), S(4));
	return r;
}


CRect CTimelineWnd::NoteGrip(const CRect &frame, Side side) const
{
	const CRect area = NoteArea();
	if(frame.IsRectEmpty() || (side != Side::Left && side != Side::Right) || frame.bottom <= area.top || frame.top >= area.bottom)
		return {};
	const int x = side == Side::Left ? frame.left : frame.right, y = (std::max(frame.top, area.top) + std::min(frame.bottom, area.bottom)) / 2;
	if(x < area.left - S(10) || x > area.right)
		return {};
	const int shown = std::max<int>(x, area.left + S(4));
	return CRect(shown - S(3), y - S(9), shown + S(3), y + S(9));
}


CTimelineWnd::Side CTimelineWnd::NoteGripAt(CPoint point) const
{
	const CRect frame = NoteFrame();
	for(const Side side : {Side::Left, Side::Right})
	{
		CRect r = NoteGrip(frame, side);
		if(r.IsRectEmpty())
			continue;
		r.InflateRect(S(2), S(3));
		if(r.PtInRect(point))
			return side;
	}
	return Side::None;
}


// Противоположный край стоит на месте. Концы нот считаются отдельно, чтобы между соседними не появлялись щели.
void CTimelineWnd::ScaleNotes(CPoint point)
{
	if(m_notesBefore.empty())
		return;
	int32 from = int32_max, to = 0;
	for(const auto &n : m_notesBefore)
	{
		from = std::min(from, n.start);
		to = std::max(to, n.start + n.length);
	}
	const int32 oldFrom = from, oldTo = to, snap = Snap();
	const double moved = (point.x - m_dragFrom.x) / m_notePxPerBeat * Beat;
	if(std::abs(point.x - m_dragFrom.x) >= S(3))
	{
		if(m_scaleSide == Side::Left)
			from = std::clamp(Round(from + moved, snap), int32(0), std::max(to - std::max(snap, int32(1)), int32(0)));
		else
			to = std::max(Round(to + moved, snap), from + std::max(snap, int32(1)));
	}
	const double k = (static_cast<double>(to) - from) / std::max(oldTo - oldFrom, int32(1));
	const auto place = [&](int32 v) { return from + static_cast<int32>(std::llround((static_cast<double>(v) - oldFrom) * k)); };
	std::vector<Timeline::Note> result;
	for(auto n : m_notesBefore)
	{
		if(from != oldFrom || to != oldTo)
		{
			const int32 start = place(n.start), end = place(n.start + n.length);
			n.Stretch(k);
			n.start = start;
			n.length = std::max(end - start, int32(1));
		}
		result.push_back(std::move(n));
	}
	const uint16 index = m_before.clips[m_currentBefore].part;
	Live([&](Timeline::Data &data)
	{
		auto &notes = data.parts[index].notes;
		for(const auto &n : m_notesBefore)
			if(const auto it = std::find(notes.begin(), notes.end(), n); it != notes.end())
				notes.erase(it);
		notes.insert(notes.end(), result.begin(), result.end());
		GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
	});
	m_notes = std::move(result);
}


void CTimelineWnd::DrawNoteFrame(CDC &dc)
{
	const CRect frame = NoteFrame();
	if(frame.IsRectEmpty() || (m_drag != Drag::None && m_drag != Drag::NoteScale))
		return;
	const CRect area = NoteArea();
	Clip clip(dc, area);
	Frame(dc, frame, RGB(96, 104, 122));
	for(const Side side : {Side::Left, Side::Right})
	{
		const CRect grip = NoteGrip(frame, side);
		if(grip.IsRectEmpty())
			continue;
		const bool hot = m_drag == Drag::NoteScale ? m_scaleSide == side : NoteGripAt(m_mouse) == side;
		RoundBox(dc, grip, hot ? RGB(255, 206, 84) : RGB(222, 226, 234), RGB(29, 31, 37), S(3));
	}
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
		if(IsHit(n))
			continue;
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
		if(IsHit(n))
			continue;
		if(time > static_cast<double>(n.start) + n.PitchEnd())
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
	const bool still = std::abs(point.y - m_dragFrom.y) < S(6), onLine = std::abs(PitchY(before.note + before.BendAt(XNote(m_dragFrom.x) - before.start)) - m_dragFrom.y) <= S(6);
	const bool free = Key(VK_MENU);
	Timeline::Bend bend;
	if(m_bendPoint >= 0)
	{
		bend = before.bend[m_bendPoint];
	} else
	{
		// Новая точка ведёт линию так же, как она шла здесь; у ноты без кривой — плавно.
		const auto next = std::upper_bound(before.bend.begin(), before.bend.end(), XNote(m_dragFrom.x) - before.start, [](double t, const auto &b) { return t < b.time; });
		bend.smooth = before.bend.empty() || (next == before.bend.begin() ? *next : *(next - 1)).smooth;
	}
	if(m_bendPoint < 0 || std::abs(point.x - m_dragFrom.x) >= S(3) || std::abs(point.y - m_dragFrom.y) >= S(3))
	{
		bend.time = std::clamp(Round(XNote(point.x), Snap()) - before.start, int32(0), m_bendPoint >= 0 ? before.length + 16 * static_cast<int32>(Beat) : before.PitchEnd());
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
		const size_t at = std::lower_bound(n.bend.begin(), n.bend.end(), bend.time, [](const auto &b, int32 t) { return b.time < t; }) - n.bend.begin();
		if(m_bendPoint < 0 && at > 0 && at < n.bend.size() && Timeline::IsPenned(n.bend[at - 1], n.bend[at]))
		{
			// Точка на кривой с усами режет её как перо: форма остаётся, пока точку не увели.
			Timeline::InsertOnLine(n.bend, at - 1, bend.time);
			if(!still || !onLine)
				n.bend[at].value = bend.value;
			m_bendNow.value = n.bend[at].value;
		} else
		{
			n.bend.insert(n.bend.begin() + at, bend);
		}
		result = n;
	});
	m_notes.assign(1, result);
	m_bends = {{result.start, result.note, bend.time}};
	MarkPen(result, bend.time);
}


////////////////////////////////////////////////////////////////////////////////
// Выбранные точки кривых высоты

bool CTimelineWnd::OnBendLine(CPoint point) const
{
	const int at = BendNoteAt(point);
	if(at < 0)
		return false;
	const auto &part = *CurrentPart();
	const auto &n = part.notes[at];
	return std::abs(PitchY(PitchOf(n, SlideFrom(part, at), XNote(point.x) - n.start)) - point.y) <= S(6);
}


// Нажатие в режиме высоты: выбор точек. false — обычная правка одной точки или новая точка на линии.
bool CTimelineWnd::BendClickAt(CPoint point, bool shift)
{
	m_clickAdds = m_clickDrops = false;
	if(const auto [note, bend] = BendPointAt(point); note >= 0)
	{
		const auto &n = CurrentPart()->notes[note];
		const std::tuple<int32, int, int32> at{n.start, n.note, n.bend[bend].time};
		m_clickDrops = shift && m_bends.count(at);
		if(shift)
			m_bends.insert(at);
		else if(!m_bends.count(at))
			m_bends = {at};
		if((m_bends.size() < 2 && !shift) || !EnsureFormat())
			return false;
		m_bendNote = note;
		m_bendNow = n.bend[bend];
		StartDrag(Drag::BendMove, point);
		Redraw();
		return true;
	}
	if(!shift && OnBendLine(point))
		return false;
	m_clickAdds = !shift && m_bends.size() < 2;
	if(!shift)
		m_bends.clear();
	StartDrag(Drag::BendSelect, point);
	Redraw();
	return true;
}


// Щелчок мимо линии: точка там, где нажали. Дальше — как если бы её поставили и отпустили.
void CTimelineWnd::PlacePoint()
{
	const Drag drag = std::exchange(m_drag, Drag::None);
	const CPoint at = m_dragFrom;
	if(drag == Drag::PointSelect)
	{
		const LaneScope lane(*this, m_laneDrag);
		return AddPoint(at);
	}
	m_bendPoint = -1;
	m_bendNote = BendNoteAt(at);
	if(m_bendNote < 0 || !EnsureFormat())
		return;
	m_notes.assign(1, CurrentPart()->notes[m_bendNote]);
	StartDrag(Drag::Bend, at);
	DragBend(at);
}


void CTimelineWnd::SelectBends(CPoint point)
{
	if(!m_selecting && std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4))
		return;
	m_selecting = true;
	CRect box(m_dragFrom, point);
	box.NormalizeRect();
	box.InflateRect(S(3), S(3));
	m_bends = m_bendsBefore;
	for(const auto &n : CurrentPart()->notes)
		for(const auto &b : n.bend)
			if(!IsHit(n) && box.PtInRect(CPoint(NoteX(static_cast<double>(n.start) + b.time), static_cast<int>(std::lround(PitchY(n.note + b.value))))))
				m_bends.insert({n.start, n.note, b.time});
	Redraw();
}


// Сдвиг выбранных точек. Порядок точек у каждой ноты остаётся, поэтому сдвиг по времени общий и только до соседей.
void CTimelineWnd::ShiftBends(Timeline::Data &data, uint16 index, const BendSet &chosen, int32 time, float value)
{
	auto &notes = data.parts[index].notes;
	const auto picked = [&](const Timeline::Note &n, size_t i) { return i < n.bend.size() && !IsHit(n) && chosen.count({n.start, n.note, n.bend[i].time}) != 0; };
	int32 low = int32_min, high = int32_max;
	for(const auto &n : notes)
	{
		for(size_t i = 0; i < n.bend.size(); i++)
		{
			if(!picked(n, i))
				continue;
			const int32 at = n.bend[i].time;
			low = std::max(low, i == 0 ? -at : picked(n, i - 1) ? int32_min : n.bend[i - 1].time + 1 - at);
			high = std::min(high, i + 1 == n.bend.size() ? std::max(n.length + 16 * static_cast<int32>(Beat) - at, int32(0)) : picked(n, i + 1) ? int32_max : n.bend[i + 1].time - 1 - at);
		}
	}
	time = std::clamp(time, std::min(low, int32(0)), std::max(high, int32(0)));
	m_bends.clear();
	for(auto &n : notes)
	{
		std::vector<size_t> own;
		for(size_t i = 0; i < n.bend.size(); i++)
			if(picked(n, i))
				own.push_back(i);
		if(own.empty())
			continue;
		const auto selected = std::find(m_notes.begin(), m_notes.end(), n);
		for(size_t i : own)
		{
			auto &b = n.bend[i];
			b.time += time;
			b.value = std::clamp(b.value + value, -static_cast<float>(Timeline::MaxBend), static_cast<float>(Timeline::MaxBend));
			m_bends.insert({n.start, n.note, b.time});
		}
		if(selected != m_notes.end())
			*selected = n;
	}
}


// После отмены: у ноты столько же точек — выбраны те же по порядку, иначе — оставшиеся на своих местах.
void CTimelineWnd::KeepBends(const Timeline::Part &before, const BendSet &chosen)
{
	for(const auto &n : Data().parts[Data().clips[m_current].part].notes)
	{
		if(IsHit(n))
			continue;
		const auto old = std::find_if(before.notes.begin(), before.notes.end(), [&](const auto &o) { return o.start == n.start && o.note == n.note; });
		const bool same = old != before.notes.end() && old->bend.size() == n.bend.size();
		for(size_t i = 0; i < n.bend.size(); i++)
			if(chosen.count({n.start, n.note, same ? old->bend[i].time : n.bend[i].time}))
				m_bends.insert({n.start, n.note, n.bend[i].time});
	}
}


void CTimelineWnd::DragBends(CPoint point)
{
	const uint16 index = m_before.clips[m_currentBefore].part;
	const auto &notes = m_before.parts[index].notes;
	if(m_bendNote < 0 || m_bendNote >= static_cast<int>(notes.size()))
		return;
	const auto &note = notes[m_bendNote];
	const auto grabbed = std::find_if(note.bend.begin(), note.bend.end(), [&](const auto &b) { return std::abs(NoteX(static_cast<double>(note.start) + b.time) - m_dragFrom.x) <= S(6) && std::abs(PitchY(note.note + b.value) - m_dragFrom.y) <= S(6); });
	if(grabbed == note.bend.end())
		return;
	int moveX = point.x - m_dragFrom.x, moveY = point.y - m_dragFrom.y;
	if(std::abs(moveX) < S(3))
		moveX = 0;
	if(std::abs(moveY) < S(3))
		moveY = 0;
	if(Key(VK_SHIFT))
		(std::abs(moveX) > std::abs(moveY) ? moveY : moveX) = 0;
	const int32 dx = moveX ? Round(note.start + grabbed->time + moveX / m_notePxPerBeat * Beat, Snap()) - note.start - grabbed->time : 0;
	float dy = 0;
	if(moveY)
	{
		// Взятая точка встаёт на полутон, с Alt — между ними; остальные едут на столько же.
		const double value = grabbed->value - static_cast<double>(moveY) / KeyHeight();
		dy = static_cast<float>((Key(VK_MENU) ? std::round(value * 100) / 100 : std::round(value)) - grabbed->value);
	}
	m_notes = m_notesBefore;
	Live([&](Timeline::Data &data) { ShiftBends(data, index, m_bendsBefore, dx, dy); });
	m_bendNow = *grabbed;
	m_bendNow.value = std::clamp(grabbed->value + dy, -static_cast<float>(Timeline::MaxBend), static_cast<float>(Timeline::MaxBend));
}


void CTimelineWnd::NudgeBends(int32 time, float value)
{
	const uint16 index = Data().clips[m_current].part;
	const BendSet chosen = m_bends;
	Change([&](Timeline::Data &data) { ShiftBends(data, index, chosen, time, value); });
	Redraw();
}


void CTimelineWnd::DeleteBends()
{
	const uint16 index = Data().clips[m_current].part;
	const BendSet chosen = std::exchange(m_bends, {});
	Change([&](Timeline::Data &data)
	{
		for(auto &n : data.parts[index].notes)
		{
			if(IsHit(n) || n.bend.empty())
				continue;
			const auto selected = std::find(m_notes.begin(), m_notes.end(), n);
			std::erase_if(n.bend, [&](const auto &b) { return chosen.count({n.start, n.note, b.time}) != 0; });
			if(selected != m_notes.end())
				*selected = n;
		}
	});
	Redraw();
}


// Точки — от плейхеда, каждая той ноте, которая там звучит; где ноты нет, точки не будет.
void CTimelineWnd::PasteBends()
{
	const auto at = PasteTime();
	if(!at || !PitchMode() || !IsNotes())
		return;
	const uint16 index = Data().clips[m_current].part;
	m_bends.clear();
	Change([&](Timeline::Data &data)
	{
		auto &notes = data.parts[index].notes;
		for(const auto &[offset, bend] : m_bendPointClipboard)
		{
			const int32 time = *at + offset;
			Timeline::Note *to = nullptr;
			for(auto &n : notes)
				if(!IsHit(n) && n.start <= time && time <= n.start + n.length && (!to || n.start >= to->start))
					to = &n;
			if(!to)
				continue;
			const auto selected = std::find(m_notes.begin(), m_notes.end(), *to);
			auto pasted = bend;
			pasted.time = time - to->start;
			std::erase_if(to->bend, [&](const auto &b) { return b.time == pasted.time; });
			to->bend.insert(std::lower_bound(to->bend.begin(), to->bend.end(), pasted.time, [](const auto &b, int32 t) { return b.time < t; }), pasted);
			m_bends.insert({to->start, to->note, pasted.time});
			if(selected != m_notes.end())
				*selected = *to;
		}
	});
	Redraw();
}


// Ус пера с головкой на конце.
void CTimelineWnd::DrawPen(CDC &dc, float x, float y, float toX, float toY)
{
	const float size = static_cast<float>(S(4));
	if(std::max(std::abs(toX - x), std::abs(toY - y)) < S(8))
		return;
	Gdiplus::Graphics g(dc.m_hDC);
	g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	Gdiplus::Pen shade(Gdiplus::Color(150, 12, 13, 16), static_cast<float>(S(3))), line(Gdiplus::Color(220, 255, 255, 255), static_cast<float>(S(1)));
	Gdiplus::SolidBrush brush(Gdiplus::Color(255, 255, 206, 84));
	Gdiplus::Pen edge(Gdiplus::Color(255, 20, 22, 26), static_cast<float>(S(1)));
	g.DrawLine(&shade, x, y, toX, toY);
	g.DrawLine(&line, x, y, toX, toY);
	g.FillEllipse(&brush, toX - size, toY - size, size * 2, size * 2);
	g.DrawEllipse(&edge, toX - size, toY - size, size * 2, size * 2);
}


// Усы видны у точки, которую трогали последней.
void CTimelineWnd::MarkPen(const Timeline::Note &note, int32 time)
{
	m_penStart = note.start;
	m_penNote = note.note;
	const auto at = std::find_if(note.bend.begin(), note.bend.end(), [time](const auto &b) { return b.time == time; });
	m_penBend = at != note.bend.end() ? static_cast<int>(at - note.bend.begin()) : -1;
}


const Timeline::Note *CTimelineWnd::PenNote() const
{
	if(!PitchMode() || m_notes.size() != 1)
		return nullptr;
	const auto &n = m_notes.front();
	return m_penBend >= 0 && n.start == m_penStart && n.note == m_penNote && m_penBend < static_cast<int>(n.bend.size()) && !IsHit(n) ? &n : nullptr;
}


std::pair<int, bool> CTimelineWnd::BendPenAt(CPoint point) const
{
	const auto *part = CurrentPart();
	const auto *n = PenNote();
	if(!n || !part || !NoteArea().PtInRect(point))
		return {-1, false};
	const auto index = std::find(part->notes.begin(), part->notes.end(), *n);
	if(index == part->notes.end())
		return {-1, false};
	const auto &b = n->bend[m_penBend];
	const auto pen = Timeline::PenOf(n->bend, m_penBend);
	const double x = NoteX(static_cast<double>(n->start) + b.time), y = PitchY(n->note + b.value);
	for(const bool out : {true, false})
	{
		const double endX = NoteX(static_cast<double>(n->start) + b.time + (out ? pen.outTime : pen.inTime)), endY = PitchY(n->note + b.value + (out ? pen.outValue : pen.inValue));
		if(std::max(std::abs(endX - x), std::abs(endY - y)) >= S(8) && std::max(std::abs(endX - point.x), std::abs(endY - point.y)) <= S(6))
			return {static_cast<int>(index - part->notes.begin()), out};
	}
	return {-1, false};
}


bool CTimelineWnd::ClickBendPen(CPoint point, bool ctrl)
{
	const auto [note, bend] = BendPointAt(point);
	const auto pen = note < 0 ? BendPenAt(point) : std::pair<int, bool>{-1, false};
	if(pen.first < 0 && !(ctrl && note >= 0))
		return false;
	if(!EnsureFormat())
		return true;
	m_penNew = note >= 0;
	m_penOut = pen.second;
	m_penMoved = false;
	m_bendNote = m_penNew ? note : pen.first;
	m_bendPoint = m_penNew ? bend : m_penBend;
	const auto &n = CurrentPart()->notes[m_bendNote];
	m_notes.assign(1, n);
	m_bends = {{n.start, n.note, n.bend[m_bendPoint].time}};
	MarkPen(n, n.bend[m_bendPoint].time);
	StartDrag(Drag::BendPen, point);
	Redraw();
	return true;
}


void CTimelineWnd::DragBendPen(CPoint point)
{
	if(!m_penMoved && std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4))
		return;
	const uint16 index = m_before.clips[m_currentBefore].part;
	const auto &before = m_before.parts[index].notes[m_bendNote];
	const auto &b = before.bend[m_bendPoint];
	if(m_penNew)
		m_penOut = point.x >= NoteX(static_cast<double>(before.start) + b.time);
	m_penMoved = true;
	const double time = XNote(point.x) - before.start - b.time, value = Key(VK_SHIFT) ? 0.0 : YPitch(point.y) - before.note - b.value;
	const auto pull = m_penNew ? Timeline::Pull::Both : Key(VK_CONTROL) ? Timeline::Pull::One : Timeline::Pull::Turn;
	Timeline::Note result;
	Live([&](Timeline::Data &data)
	{
		auto &n = data.parts[index].notes[m_bendNote];
		Timeline::PullPen(n.bend, m_bendPoint, m_penOut, time, value, pull, PenAspect(), -Timeline::MaxBend, Timeline::MaxBend);
		result = n;
	});
	m_notes.assign(1, result);
}


void CTimelineWnd::ToggleBendPen()
{
	if(!PenNote())
		return;
	const size_t at = m_penBend;
	ModifyNotes([at](Timeline::Note &n)
	{
		const auto now = Timeline::PenOf(n.bend, at);
		n.bend[at].pen = now.HasIn() || now.HasOut() ? Timeline::Pen{} : Timeline::PenOf(n.bend, at, true);
		n.bend[at].pen.on = true;
	});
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
	const auto &rows = IsDrums() ? CurrentPart()->drums : m_strip;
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
	if(on && !m_strip.empty())
	{
		rows = m_strip;
	} else if(on && CurrentPart()->instrument)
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
	menu.AppendMenu(MF_STRING, 10, _T("&Keys for All Notes"));
	menu.AppendMenu(MF_SEPARATOR);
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
	case 10: return SetKeys(row.instrument);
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

// Участки ноты с одной громкостью (или панорамой): от, до, значение.
template<typename F>
static void EachShift(const Timeline::Note &note, uint8 command, int value, F &&draw)
{
	double from = 0;
	for(const auto &c : note.commands)
	{
		if(c.command != command || c.time >= note.length)
			continue;
		if(c.time > from)
		{
			draw(from, static_cast<double>(c.time), value);
			from = c.time;
		}
		value = c.param;
	}
	draw(from, static_cast<double>(note.length), value);
}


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
	// Layout is fixed for this drawing pass. Avoid walking the window layout for each note and pitch sample.
	const bool drums = IsDrums();
	const int keyHeight = KeyHeight();
	const auto noteX = [&](double ticks)
	{
		return static_cast<int>(std::clamp(std::floor(ticks / Beat * m_notePxPerBeat) + ruler.left - m_noteScrollX, -1e8, 1e8));
	};
	const auto xNote = [&](int x) { return (x - ruler.left + m_noteScrollX) / m_notePxPerBeat * Beat; };
	const auto rowY = [&](int row) { return area.top + row * keyHeight - m_noteScrollY; };
	const auto noteY = [&](int note) { return rowY(NOTE_MAX - note); };
	const auto pitchY = [&](double pitch) { return area.top + (NOTE_MAX - pitch + 0.5) * keyHeight - m_noteScrollY; };
	// The upper strip draws hit notes separately.
	const auto noteRect = [&](const Timeline::Note &note)
	{
		const int x = noteX(note.start);
		const int y = rowY(RowOf(note)) + static_cast<int>(std::lround(Rise(&note) * keyHeight));
		return CRect(x, y, std::max(x + 4, noteX(static_cast<double>(note.start) + note.length)), y + keyHeight);
	};
	const COLORREF own = Color(part.instrument);
	DrawEditorName(dc, InstrumentName(part.instrument), own, Text);
	CRect hint = bar;
	hint.left = std::max(ToolRect(ToolDrums).right, ToolRect(ToolScale).right) + S(12);
	hint.right -= S(8);
	if(NeedsPatterns(part.instrument))
		DrawText(dc, _T("FamiTracker instruments sound only in patterns. Pick another instrument or a sample."), hint, RGB(222, 110, 98), DT_RIGHT);

	const int keys = ruler.left, left = EditorLeft();
	dc.FillSolidRect(ruler, Panel);
	const int scale = data.song.scale;
	const auto black = [](int n) { const int pc = (n - NOTE_MIN) % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; };
	{
		Clip clip(dc, CRect(area.left, ruler.top, area.right, lane.bottom));
		dc.FillSolidRect(area, RGB(26, 28, 33));
		for(int i = 0; drums && i < RowCount(); i++)
			if(const int y = rowY(i); y < area.bottom && y + keyHeight > area.top)
				dc.FillSolidRect(area.left, y, area.Width(), keyHeight - 1, i % 2 ? RGB(30, 32, 38) : RGB(35, 38, 44));
		for(int n = drums ? NOTE_MAX + 1 : NOTE_MIN; n <= NOTE_MAX; n++)
		{
			const int y = noteY(n), pc = (n - NOTE_MIN) % 12;
			if(y + keyHeight < area.top || y > area.bottom)
				continue;
			dc.FillSolidRect(area.left, std::max<int>(y, area.top), area.Width(), keyHeight, !scale ? (black(n) ? RGB(26, 28, 33) : RGB(33, 36, 42)) : pc == scale >> 12 ? RGB(42, 48, 62) : InScale(n) ? RGB(34, 37, 44) : RGB(22, 23, 27));
			if(pc == 0 || pc == 5)
				dc.FillSolidRect(area.left, y + keyHeight - 1, area.Width(), 1, pc == 0 ? Bar : Line);
		}
		if(KeysHidden())
			dc.FillSolidRect(CRect(area.left, ruler.bottom, area.right, lane.top), RGB(26, 28, 33));
		DrawStripRows(dc);
		dc.FillSolidRect(lane, RGB(26, 28, 33));
		dc.FillSolidRect(lane.left, lane.top, lane.Width(), 1, Bar);
		DrawTimeGrid(dc, CRect(area.left, ruler.bottom, area.right, lane.top), lane.bottom);
		if(!IsLaneParam() && (m_lane == Lane::Pan || m_lane == Lane::Fine))
			dc.FillSolidRect(lane.left, lane.bottom - (lane.Height() - S(6)) / 2, lane.Width(), 1, Bar);
	}
	// Ноты других сегментов, звучащие в это же время
	if(m_ghosts && !drums)
	{
		Clip clip(dc, area);
		const int solid = 100 - std::clamp(static_cast<int>(TrackerSettings::Instance().timelineGhosts), 0, 95);
		int shown = -1;
		COLORREF color = 0, start0 = 0;
		EachGhost(xNote(area.left), xNote(area.right), [&](int clip, const Timeline::Note &n, double start, double end)
		{
			if(const int instrument = data.parts[data.clips[clip].part].InstrumentOf(n); instrument != shown)
			{
				shown = instrument;
				const COLORREF own = Color(static_cast<INSTRUMENTINDEX>(instrument));
				color = Mix(own, RGB(30, 32, 38), solid);
				start0 = Mix(own, RGB(30, 32, 38), std::min(100, solid + 30));
			}
			const int y = noteY(n.note), x0 = noteX(start), x1 = noteX(end);
			if(y + keyHeight > area.top && y < area.bottom)
			{
				dc.FillSolidRect(x0, y + 2, std::max(2, x1 - x0 - 1), keyHeight - 4, color);
				if(x1 - x0 > 3)
					dc.FillSolidRect(x0, y + 2, 1, keyHeight - 4, start0);
			}
		});
	}
	const double tempoBeat = std::max(0.05, m_rows.empty() ? 0.5 : Timeline::BeatToTime(m_rows, current.start / Beat + 1) - Timeline::BeatToTime(m_rows, current.start / Beat));
	{
		Clip clip(dc, area);
		const bool named = keyHeight >= dc.GetTextExtent(_T("C")).cy;
		for(const auto &note : m_notesGone)
		{
			if(IsHit(note))
				continue;
			CRect r = noteRect(note);
			r.DeflateRect(0, 1, 1, 1);
			if(CRect seen; seen.IntersectRect(r, area))
				RoundBox(dc, r, Mix(Color(part.InstrumentOf(note)), RGB(30, 32, 38), static_cast<int>(ItemsLeft() * 80)), Back, S(3));
		}
		for(const auto &note : part.notes)
		{
			if(IsHit(note))
				continue;
			const CRect r = noteRect(note);
			if(r.right < area.left || r.left > area.right)
				continue;
			const bool selected = NoteSelected(note);
			const COLORREF color = Color(part.InstrumentOf(note));
			const COLORREF body = Mix(color, Back, (PitchMode() ? 25 : 45) + (PitchMode() ? 25 : 55) * note.volume / Timeline::MaxVolume);
			for(const int arp : {static_cast<int>(note.arp1), static_cast<int>(note.arp2)})
				if(arp && !drums)
					dc.FillSolidRect(r.left, noteY(note.note + arp) + keyHeight / 2 - 1, r.Width() - 1, S(2), Mix(body, Back, 60));
			if(r.bottom < area.top || r.top > area.bottom)
				continue;
			// Тёмный край отделяет ноту от соседней той же высоты и от лежащей под ней.
			CRect shape(r.left, r.top + 1, r.right - 1, r.bottom - 1);
			if(selected || r.Width() > S(5))
			{
				const COLORREF edge = selected ? White : Mix(body, RGB(0, 0, 0), 50);
				RoundBox(dc, shape, edge, Back, S(3));
				shape.DeflateRect(1, 1);
				RoundBox(dc, shape, body, edge, S(2));
			} else
			{
				dc.FillSolidRect(shape, body);
			}
			// Громкость внутри ноты: над линией тело темнее.
			if(r.Width() > S(5) && note.HasShifts())
			{
				const COLORREF quiet = Mix(body, Back, 55);
				EachShift(note, CMD_VOLUME8, 256, [&](double from, double to, int share)
				{
					const int x0 = std::max<int>(noteX(note.start + from), shape.left), x1 = std::min<int>(noteX(note.start + to), shape.right);
					if(const int empty = shape.Height() * (256 - share) / 256; empty > 0 && x1 > x0)
						dc.FillSolidRect(x0, shape.top, x1 - x0, empty, quiet);
				});
			}
			if(r.Width() > S(26) && !drums && named)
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
		for(size_t i = 0; i < part.notes.size() && !drums; i++)
		{
			const auto &note = part.notes[i];
			if(IsHit(note) || (note.slide == Slide::None && note.bend.empty() && !note.vibrato && !note.fine))
				continue;
			const int x0 = noteX(note.start), x1 = noteX(static_cast<double>(note.start) + note.PitchEnd());
			if(x1 < area.left || x0 > area.right)
				continue;
			const double from = SlideFrom(part, i);
			line.clear();
			for(int x = std::max<int>(x0, area.left - 2); x <= std::min<int>(x1, area.right + 2); x++)
			{
				const double time = std::clamp(xNote(x) - note.start, 0.0, static_cast<double>(note.PitchEnd()));
				double pitch = PitchOf(note, from, time) - Rise(&note);
				if(note.vibrato && time >= note.vibratoDelay)
					pitch += std::sin((time - note.vibratoDelay) / Beat * tempoBeat * note.vibratoSpeed / 10.0 * 6.283185307) * note.vibrato / 100.0;
				line.push_back(Gdiplus::PointF(static_cast<float>(x), static_cast<float>(pitchY(pitch))));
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
				const float y = static_cast<float>(pitchY(PitchOf(note, from, 0) - Rise(&note))), size = static_cast<float>(S(3));
				Gdiplus::SolidBrush brush(Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)));
				if(note.slide == Slide::Legato)
					g.FillEllipse(&brush, x0 - size, y - size, size * 2, size * 2);
				else
					g.FillRectangle(&brush, x0 - 1.0f, y - size, size, size * 2);
			}
		}
		if(const auto *n = PenNote())
		{
			Clip clip(dc, area);
			const auto &b = n->bend[m_penBend];
			const auto pen = Timeline::PenOf(n->bend, m_penBend);
			const double time = static_cast<double>(n->start) + b.time, pitch = n->note + b.value;
			const float x = static_cast<float>(noteX(time)), y = static_cast<float>(pitchY(pitch));
			if(pen.HasOut())
				DrawPen(dc, x, y, static_cast<float>(noteX(time + pen.outTime)), static_cast<float>(pitchY(pitch + pen.outValue)));
			if(pen.HasIn())
				DrawPen(dc, x, y, static_cast<float>(noteX(time + pen.inTime)), static_cast<float>(pitchY(pitch + pen.inValue)));
		}
		if(PitchMode())
		{
			for(const auto &note : part.notes)
			{
				if(IsHit(note))
					continue;
				const bool selected = NoteSelected(note);
				for(const auto &b : note.bend)
				{
					const float x = static_cast<float>(noteX(static_cast<double>(note.start) + b.time)), y = static_cast<float>(pitchY(note.note + b.value - Rise(&note))), size = static_cast<float>(S(4));
					if(x < area.left - 10 || x > area.right + 10)
						continue;
					const COLORREF c = m_bends.count({note.start, note.note, b.time}) ? RGB(255, 206, 84) : selected ? White : Color(part.InstrumentOf(note));
					Gdiplus::SolidBrush brush(Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)));
					Gdiplus::Pen edge(Gdiplus::Color(255, 16, 18, 22), 1.5f);
					g.FillEllipse(&brush, x - size, y - size, size * 2, size * 2);
					g.DrawEllipse(&edge, x - size, y - size, size * 2, size * 2);
				}
			}
		}
	}
	DrawNoteFrame(dc);
	if(IsLaneBars())
	{
		DrawBars(dc, lane);
	} else if(IsLaneGraph())
	{
		DrawLane(dc, lane);
	} else
	{
		Clip clip(dc, lane);
		const int height = lane.Height() - S(6), middle = lane.bottom - height / 2;
		const bool centred = m_lane == Lane::Pan || m_lane == Lane::Fine;
		for(const auto &note : part.notes)
		{
			const int x = noteX(note.start), y = lane.bottom - static_cast<int>(height * LaneValue(note));
			const COLORREF c = NoteSelected(note) ? White : Color(part.InstrumentOf(note));
			// Перемены внутри ноты — ступеньками.
			if((m_lane == Lane::Volume || (m_lane == Lane::Pan && !note.pan)) && note.HasShifts() && x <= lane.right && noteX(static_cast<double>(note.start) + note.length) >= lane.left)
			{
				const bool volume = m_lane == Lane::Volume;
				EachShift(note, volume ? CMD_VOLUME8 : CMD_PANNING8, volume ? 256 : 128, [&](double from, double to, int value)
				{
					const double shown = volume ? LaneValue(note) * value / 256.0 : value / 256.0;
					const int x0 = std::max<int>(noteX(note.start + from), lane.left), x1 = std::min<int>(noteX(note.start + to), lane.right), top = lane.bottom - static_cast<int>(height * shown);
					if(x1 <= x0)
						return;
					const int base = centred ? middle : static_cast<int>(lane.bottom);
					dc.FillSolidRect(x0, std::min(top, base), x1 - x0, std::abs(base - top), Mix(c, RGB(26, 28, 33), 22));
					dc.FillSolidRect(x0, top, x1 - x0, S(2), Mix(c, Back, 70));
				});
			}
			if(x < lane.left - S(10) || x > lane.right)
				continue;
			// Стебель и головка: за неё и тянут.
			const int from = centred ? middle : static_cast<int>(lane.bottom);
			dc.FillSolidRect(x, std::min(y, from), S(2), std::max(1, std::abs(y - from)), Mix(c, Back, 62));
			RoundBox(dc, CRect(x - S(3), y - S(4), x - S(3) + S(8), y - S(4) + S(8)), c, RGB(26, 28, 33), S(4));
		}
		if(m_drag == Drag::Volume && m_laneLine)
		{
			CPen pen(PS_SOLID, S(1), RGB(255, 206, 84));
			auto *old = dc.SelectObject(&pen);
			dc.MoveTo(m_dragFrom);
			dc.LineTo(m_dragTo);
			dc.SelectObject(old);
		}
	}
	for(const bool above : {true, false})
	{
		const CRect box = AwayArrow(above);
		if(box.IsRectEmpty())
			continue;
		const bool hot = m_drag == Drag::None && box.PtInRect(m_mouse);
		Fill(dc, box, hot ? Mix(own, Button, 40) : Button);
		const int half = S(5), x = box.CenterPoint().x, y = box.CenterPoint().y + (above ? -half / 2 : half / 2);
		for(int i = 0; i < half; i++)
			dc.FillSolidRect(x - i, above ? y + i : y - i, i * 2 + 1, 1, hot ? White : own);
	}
	DrawScroll(dc, true);
	DrawKeys(dc);
	DrawStrip(dc);
	// Что в полосе снизу: щелчок открывает список.
	dc.FillSolidRect(CRect(left, lane.top, keys, lane.bottom), Panel);
	const CRect name(left + S(2), lane.top + S(3), keys - S(2), lane.top + S(21));
	Fill(dc, name, Button);
	const CString shown = IsLaneParam() ? TargetParamName(LaneTarget()) : Lang::Tr(CString(LaneName(m_lane)));
	DrawName(dc, shown, CRect(name.left + S(3), name.top, name.right - S(11), name.bottom), Text);
	for(int i = 0; i < S(4); i++)
		dc.FillSolidRect(name.right - S(10) + i, name.CenterPoint().y - S(2) + i, S(8) - i * 2, 1, Text);
	// За верхний край полосу тянут.
	dc.FillSolidRect(CRect(left, lane.top, lane.right, lane.top + S(2)), Bar);
	for(int i = -2; i <= 2; i++)
		dc.FillSolidRect(CRect(CPoint((lane.left + lane.right) / 2 + i * S(6) - S(1), lane.top - S(1)), CSize(S(3), S(3))), m_drag == Drag::LaneSplit ? White : Dim);
	if(IsLaneParam())
	{
		if(const CRect bars = LaneBarsButton(); !bars.IsRectEmpty())
		{
			Fill(dc, bars, m_laneBars ? ButtonOn : Button);
			DrawText(dc, _T("By Notes"), bars, Text, DT_CENTER);
		}
		if(const CRect draw = LaneDrawButton(); !draw.IsRectEmpty())
		{
			Fill(dc, draw, m_drawMode ? ButtonOn : Button);
			DrawText(dc, _T("Draw"), draw, Text, DT_CENTER);
		}
	} else if(!m_notes.empty() && lane.Height() > S(40))
		DrawText(dc, LaneText(m_notes.front()), CRect(left, lane.top + S(22), keys - S(4), lane.top + S(40)), Dim, DT_RIGHT);
	dc.FillSolidRect(CRect(left, ruler.top, keys, ruler.bottom), Panel);
	if(m_drag == Drag::Bend || (m_drag == Drag::BendMove && Data() != m_before))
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


// Прозрачность нот других сегментов
void CTimelineWnd::GhostMenu()
{
	auto &settings = TrackerSettings::Instance();
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | MF_GRAYED, 0, _T("Transparency"));
	menu.AppendMenu(MF_SEPARATOR);
	for(const int level : {90, 75, 60, 45, 30})
	{
		CString text;
		text.Format(_T("%d%%"), level);
		menu.AppendMenu(MF_STRING | (level == settings.timelineGhosts ? MF_CHECKED : 0), level, text);
	}
	const CPoint at = ScreenPos(CPoint(ToolRect(ToolGhosts).left, ToolRect(ToolGhosts).bottom));
	const int level = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	if(!level)
		return;
	settings.timelineGhosts = level;
	m_ghosts = true;
	Redraw();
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
	if(PastEnd(at))
		note.start = Round(EditorTicks(at), 1);
	else if(at < clip.start + clip.length)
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
	if(const int row = RowOf(note), y = RowY(row); !IsHit(note) && (y < area.top || y + KeyHeight() > area.bottom))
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
	const bool past = PastEnd(now);
	m_playFrom = std::max(to, 0) / static_cast<double>(Beat);
	if(past && to - PassStart(m_pastPass) >= CurrentPart()->length)
		m_pastAt = to;
	else if(past)
		m_pastClip = -1;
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


// В паттернах нет ни ноты: терять в них нечего.
bool CTimelineWnd::PatternsEmpty() const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(sndFile.m_famiTracker || sndFile.GetType() != MOD_TYPE_MPT || sndFile.Order.GetNumSequences() != 1)
		return false;
	return std::all_of(sndFile.Order(0).begin(), sndFile.Order(0).end(), [&](PATTERNINDEX pat) { return !sndFile.Patterns.IsValidPat(pat) || sndFile.Patterns.IsPatternEmpty(pat); });
}


// Длину песни ведут сегменты; прежний порядок остаётся для отмены.
void CTimelineWnd::LeavePatterns(Timeline::Data &data) const
{
	const auto &order = m_doc.GetSoundFile().Order(0);
	auto &song = data.song;
	song.free = true;
	song.order.assign(order.begin(), order.end());
	song.muted.clear();
	for(ORDERINDEX ord = 0; ord < order.GetLength(); ord++)
		song.muted.push_back(order.IsMuted(ord));
	song.restart = order.GetRestartPos();
	song.end = song.loop = 0;
}


// 0 — по последнему сегменту
void CTimelineWnd::SetSongEnd(int32 ticks)
{
	if(Free())
		return Change([&](Timeline::Data &data) { data.song.end = ticks; });
	if(!PatternsEmpty())
		return GrowOrder((ticks ? ticks : Data().LastEnd()) / Beat);
	Change([&](Timeline::Data &data)
	{
		LeavePatterns(data);
		data.song.end = ticks;
	});
}


// В песню без паттернов стали писать паттерны. Ноты остаются в том такте, где их ввели, остальные такты получают
// свои паттерны: одинаковые номера сыграли бы их везде.
void CTimelineWnd::KeepTypedPatterns()
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	ROWINDEX row = 0;
	PATTERNINDEX pattern = 0;
	ORDERINDEX place = ORDERINDEX_INVALID;
	m_doc.GetEditPosition(row, pattern, place);
	{
		CriticalSection cs;
		auto &order = sndFile.Order(0);
		std::set<PATTERNINDEX> typed;
		for(const PATTERNINDEX pat : order)
			if(sndFile.Patterns.IsValidPat(pat) && sndFile.Patterns[pat].GetName() == "Timeline" && !sndFile.Patterns.IsPatternEmpty(pat))
				typed.insert(pat);
		std::set<PATTERNINDEX> used;
		if(place < order.GetLength() && typed.count(order[place]))
			used.insert(order[place]);
		else
			place = ORDERINDEX_INVALID;
		for(ORDERINDEX ord = 0; ord < order.GetLength(); ord++)
		{
			const PATTERNINDEX pat = order[ord];
			if(ord == place || !sndFile.Patterns.IsValidPat(pat) || used.insert(pat).second)
				continue;
			if(const PATTERNINDEX added = sndFile.Patterns.InsertAny(sndFile.Patterns[pat].GetNumRows()); added != PATTERNINDEX_INVALID)
				order[ord] = added;
		}
		for(const PATTERNINDEX pat : typed)
			sndFile.Patterns[pat].SetName("");
		const uint16 scale = sndFile.m_timeline.song.scale;
		sndFile.m_timeline.song = {};
		sndFile.m_timeline.song.scale = scale;
	}
	m_keepPatterns = true;
	m_doc.SetModified();
	m_doc.UpdateAllViews(nullptr, SequenceHint().Data());
	m_doc.UpdateAllViews(nullptr, PatternHint().Names());
}


// Порядок таких песен всегда выводится из таймлайна.
bool CTimelineWnd::BuildOrder()
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	if(!Free() || sndFile.Order.GetNumSequences() < 1)
		return false;
	if(sndFile.HasTypedTimelinePattern())
	{
		KeepTypedPatterns();
		return true;
	}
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
	m_keepPatterns = !free;
	Change([&](Timeline::Data &data)
	{
		data.song.free = free;
		if(!free)
			return;
		LeavePatterns(data);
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
	for(auto &run : runs)
		run.reused = std::count_if(runs.begin(), runs.end(), [&](const auto &r) { return r.pat == run.pat; }) > 1;
	return runs;
}


// Строки, которые играет порядок песни: с переходами, повторами и обрывами паттернов.
// Места не из orders тоже идут в счёт: от них зависят инструмент, громкость и скорость дальше.
std::vector<CTimelineWnd::PatternRun> CTimelineWnd::SongRuns(const std::set<ORDERINDEX> &orders) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const auto &sequence = sndFile.Order(0);
	std::vector<PatternRun> runs;
	std::map<PATTERNINDEX, std::set<ORDERINDEX>> places;
	for(const auto &row : m_rows)
		places[sequence[row.order]].insert(row.order);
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
		run.reused = places[pat].size() > 1;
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
// громкость и панорама под звучащей нотой меняются внутри неё, вибрато и арпеджио — связанная нота, слайды — кривая высоты.
// Канал идёт одним сегментом; паттерн, который в песне повторяется, — своим, чтобы повторы остались связанными.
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
	int tail = -1;        // отпущенная: слайды ещё ведут её затухание
	double pitch = 0;     // её отклонение, полутоны
	double target = 0;    // куда едет портаменто
	std::vector<std::tuple<PATTERNINDEX, int32, int32>> key;
	State before;
	std::vector<std::tuple<std::vector<std::tuple<PATTERNINDEX, int32, int32>>, State, uint16>> made;  // повторы остаются связанными

	// Громкость и панорама внутри ноты, время — от начала сегмента.
	struct Shift
	{
		size_t note;
		int32 time;
		uint8 volume;
		int8 pan;
	};
	std::vector<Shift> shifts;
	uint8 heardVolume = 0;  // что звучит у ноты last
	int8 heardPan = 0;
	int32 sounded = 0;      // конец последнего паттерна, где у канала было что играть

	std::vector<size_t> endless;  // NNA Continue: звучат, пока не кончатся сами
	const auto cut = [&](int32 time, Ending ending = Ending::Off)
	{
		if(last >= 0)
		{
			part.notes[last].length = std::max(int32(1), time - part.notes[last].start);
			part.notes[last].ending = ending;
			tail = ending == Ending::Cut ? -1 : last;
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
		const int32 end = std::min(pass.end, sounded);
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
			for(auto &n : part.notes)
				n.TidySlides();
			// Нота берёт самую большую свою громкость, перемены — доли от неё.
			for(size_t i = 0; i < shifts.size();)
			{
				size_t to = i;
				auto &n = part.notes[shifts[i].note];
				const uint8 volume = n.volume;
				const int8 pan = n.pan;
				bool panned = false;
				for(; to < shifts.size() && shifts[to].note == shifts[i].note; to++)
				{
					n.volume = std::max(n.volume, shifts[to].volume);
					panned |= shifts[to].pan != pan;
				}
				const auto share = [&](uint8 v) { return static_cast<uint16>(n.volume ? (v * 256 + n.volume / 2) / n.volume : 256); };
				const auto side = [](int p) { return static_cast<uint16>(std::min(128 + p * 2, 255)); };
				if(volume != n.volume)
					n.commands.push_back({Timeline::Command::Setup, CMD_VOLUME8, share(volume)});
				if(panned && pan)
					n.commands.push_back({0, CMD_PANNING8, side(pan)});
				if(panned)
					n.pan = 0;
				uint8 lastVolume = volume;
				int8 lastPan = pan;
				for(; i < to; i++)
				{
					const int32 time = shifts[i].time - n.start;
					if(std::exchange(lastVolume, shifts[i].volume) != shifts[i].volume)
						n.commands.push_back({time, CMD_VOLUME8, share(shifts[i].volume)});
					if(std::exchange(lastPan, shifts[i].pan) != shifts[i].pan)
						n.commands.push_back({time, CMD_PANNING8, side(shifts[i].pan)});
				}
				std::stable_sort(n.commands.begin(), n.commands.end(), [](const auto &a, const auto &b) { return a.time < b.time; });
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
		// Повторяющийся паттерн — отдельный сегмент, если через его границу не тянется нота. Остальные идут подряд одним.
		const bool apart = p > 0 && (pass.reused || passes[p - 1].reused) && (last < 0 || restarts(pass));
		if(p == 0 || !pass.joined || part.notes.empty() || pass.mute != passes[p - 1].mute || pass.silent != passes[p - 1].silent || apart)
		{
			if(p > 0)
				finish(passes[p - 1]);
			part = {};
			key.clear();
			shifts.clear();
			origin = pass.start;
			last = tail = -1;
			before = state;
		}
		key.emplace_back(pass.pat, pass.skip, pass.end - pass.start);
		const size_t had = part.notes.size();
		const bool held = last >= 0;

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

			const auto loudness = [&]() { return static_cast<uint8>(std::clamp(state.volume * state.channelVolume * Timeline::MaxVolume / (startVolume * 256), 0, static_cast<int>(Timeline::MaxVolume))); };
			// Что должно звучать с этого места.
			const auto apply = [&](Timeline::Note &note)
			{
				note.volume = loudness();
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
					shifts.erase(std::remove_if(shifts.begin(), shifts.end(), [&](const auto &s) { return s.note == static_cast<size_t>(last); }), shifts.end());
					heardVolume = note.volume;
					heardPan = note.pan;
					return;
				}
				cut(time);
				const bool centred = heardPan != 0;
				Timeline::Note note;
				note.start = time;
				note.note = key;
				note.instrument = instr;
				note.slide = Slide::Legato;
				note.glide = 0;
				apply(note);
				setup(note);
				if(!note.pan && centred)
					note.commands.push_back({0, CMD_PANNING8, 128});
				pitch = offset;
				if(pitch != 0)
					note.bend.push_back({0, static_cast<float>(pitch), 0.0f});
				tail = -1;
				heardVolume = note.volume;
				heardPan = note.pan;
				last = static_cast<int>(part.notes.size());
				part.notes.push_back(std::move(note));
			};
			const auto shift = [&](int32 time, const Timeline::Note &wanted)
			{
				if(wanted.volume == heardVolume && wanted.pan == heardPan)
					return;
				if(static_cast<size_t>(std::count_if(shifts.begin(), shifts.end(), [&](const auto &s) { return s.note == static_cast<size_t>(last); })) >= Timeline::MaxCommands / 3)
					return continueNote(time, part.notes[last].note, pitch);
				heardVolume = wanted.volume;
				heardPan = wanted.pan;
				shifts.push_back({static_cast<size_t>(last), time, heardVolume, heardPan});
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
				tail = -1;
				heardVolume = note.volume;
				heardPan = note.pan;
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
				auto &note = part.notes[last];
				if(note.start >= now)
				{
					continueNote(now, note.note, pitch);
				} else
				{
					// Вибрато, которое началось позже ноты, — её же, с задержкой.
					if(!note.vibrato && wanted.vibrato)
					{
						note.vibrato = wanted.vibrato;
						note.vibratoSpeed = wanted.vibratoSpeed;
						note.vibratoDelay = wanted.vibratoDelay = now - note.start;
					}
					auto same = wanted;
					same.volume = note.volume;
					same.pan = note.pan;
					if(same == note)
						shift(now, wanted);
					else
						continueNote(now, note.note, pitch);
				}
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
			}
			if(const int sliding = last >= 0 ? last : tail; sliding >= 0)
			{
				auto &note = part.notes[sliding];
				const auto bend = [&](int32 time)
				{
					if(note.bend.empty() && pitch != 0 && time > note.start)
						note.bend.push_back({0, 0.0f, 0.0f});
					const Timeline::Bend point{std::max(time - note.start, int32(0)), static_cast<float>(std::clamp(pitch, -static_cast<double>(Timeline::MaxBend), static_cast<double>(Timeline::MaxBend))), 0.0f};
					if(!note.bend.empty() && note.bend.back().time == point.time)
						note.bend.back() = point;
					else if(note.bend.size() < Timeline::MaxBends)
					{
						// Слайд через несколько строк — одна прямая, а не точка на каждой строке
						while(note.bend.size() >= 2)
						{
							const auto &a = *(note.bend.end() - 2), &b = note.bend.back();
							if(b.time <= a.time || std::abs(a.value + (point.value - a.value) * (b.time - a.time) / (point.time - a.time) - b.value) > 0.02f)
								break;
							note.bend.pop_back();
						}
						note.bend.push_back(point);
					}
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
					// Первый тик строки слайд стоит, но он и дальше идёт ступеньками по тику: прямая отстоит от них не больше чем на такую ступеньку.
					const int32 start = std::max(slideFrom, when);
					bend(when);
					pitch = to;
					bend(start + std::max(int32(1), static_cast<int32>(std::lround((next - start) * part_))));
				}
				if(noteCut >= 0 && noteCut < 1.0)
				{
					cut(at(r + noteCut), Ending::Cut);
					tail = -1;
					state.volume = 0;
				}
			}
			if(volumeSlide)
			{
				// По ступеньке на тик, на первом тике громкость стоит.
				for(uint32 tick = 1; tick < state.speed; tick++)
				{
					state.volume = std::clamp(state.volume + volumeSlide, 0, 256);
					const int32 time = at(r + tick / speed);
					if(last < 0 || time >= next || time <= part.notes[last].start)
						continue;
					Timeline::Note wanted = part.notes[last];
					wanted.pan = heardPan;
					wanted.volume = loudness();
					shift(time, wanted);
				}
			}
		}
		if(held || part.notes.size() > had)
			sounded = pass.end;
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
	if(PastEnd(song))
		return m_pastPass;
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
	if(const int32 past = Round(from + ticks, snap); past - from >= length)
		return std::max(past, int32(0)) / Beat;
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


void CTimelineWnd::SeekNote(int x, bool play)
{
	m_pastClip = -1;
	const double beat = NoteCursorBeat(x);
	SeekTo(beat, play);
	const auto &clip = Data().clips[m_current];
	const auto &part = *CurrentPart();
	if(part.IsAudio() || static_cast<double>(clip.offset) + clip.length <= part.length || XNote(x) + Snap() < part.length || beat * Beat - PassStart(m_seekPass) < part.length)
		return;
	m_pastClip = m_current;
	m_pastPass = m_seekPass;
	m_pastAt = m_playFrom * Beat;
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


void CTimelineWnd::ShowEditorTab(bool on)
{
	if(m_drag == Drag::None)
		ShowFull(on);
	m_tabState = -1;
	UpdateTab();
	Redraw();
}


void CTimelineWnd::UpdateTab()
{
	m_fullTab = CurrentPart() && (m_fullTab || m_full);
	const int state = m_fullTab ? (m_full ? 2 : 1) + (IsNotes() ? 4 : 0) : 0;
	if(state == m_tabState)
		return;
	m_tabState = state;
	if(const auto *view = dynamic_cast<const CViewTimeline *>(GetParent()))
		view->EditorTab(state);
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
			// Удары стоят отдельно, их высота не в счёт.
			int low = NOTE_MAX, high = NOTE_MIN;
			for(const auto &n : CurrentPart()->notes)
				if(!IsHit(n))
					low = std::min<int>(low, n.note), high = std::max<int>(high, n.note);
			if(low > high)
				low = high = NOTE_MIDDLEC;
			m_keyHeight = std::clamp(static_cast<double>(NoteArea().Height()) / (high - low + 7) / (S(100) / 100.0), 14.0, 22.0);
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
		if(!m_editor)
		{
			// Правок невидимых нот быть не должно; масштаб волны подберётся, когда редактор откроют.
			ClearSelection();
			m_fitEditor = whole;
		} else if(whole)
			ZoomToFit(true);
		else if(part && IsNotes())
			m_noteScrollY = static_cast<int>(middle * KeyHeight()) - NoteArea().Height() / 2;
	}
	ClampScroll();
	UpdateTab();
}


// Редактор под дорожками
void CTimelineWnd::ShowEditor(bool on)
{
	if(on == m_editor)
		return;
	m_editor = on;
	if(on)
	{
		ScrollToNotes();
		FitEditor();
	} else
	{
		ClearSelection();
	}
	ClampScroll();
}

OPENMPT_NAMESPACE_END
