/*
 * TimelineWnd.cpp
 * ---------------
 * Purpose: Timeline window: the pattern track, piano roll and audio segments, automation graphs and their editor.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineTab.h"
#include "TimelineDraw.h"
#include "Lang.h"
#include "DarkUI.h"
#include "dlg_misc.h"
#include "FileDialog.h"
#include "FrameClock.h"
#include "HighDPISupport.h"
#include "LongMenu.h"
#include "Mainfrm.h"
#include "MouseConfigDlg.h"
#include "Moddoc.h"
#include "Mptrack.h"
#include "Reporting.h"
#include "resource.h"
#include "TrackerSettings.h"
#include "UpdateHints.h"
#include "View_tre.h"
#include "WindowMessages.h"
#include "../common/mptFileIO.h"
#include "../common/FileReader.h"
#include "../soundlib/Sndfile.h"
#include "../soundlib/plugins/PlugInterface.h"

#include <algorithm>
#include <cmath>
#include <map>

#include <uxtheme.h>
#include <random>

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;

namespace
{

}  // namespace


// Цвет графа не зависит от инструментов, но у каждой цели свой.
COLORREF CTimelineWnd::GraphColor(const Timeline::Target &target)
{
	const double h = std::fmod((static_cast<int>(target.type) * 7 + target.index * 3 + target.param) * 0.61803398875 + 0.4, 1.0) * 6;
	const auto channel = [h](double shift)
	{
		const double k = std::fmod(h + shift, 6.0);
		return static_cast<BYTE>(245 - 170 * std::clamp(std::min(k, 4 - k), 0.0, 1.0));
	};
	return RGB(channel(5), channel(3), channel(1));
}


BEGIN_MESSAGE_MAP(CTimelineWnd, CWnd)
	ON_WM_CREATE()
	ON_WM_DESTROY()
	ON_MESSAGE(WM_TIMELINE_FRAME, &CTimelineWnd::OnFrame)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_SIZE()
	ON_WM_MOUSEWHEEL()
	ON_WM_MOUSEHWHEEL()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_LBUTTONUP()
	ON_WM_RBUTTONDOWN()
	ON_WM_RBUTTONUP()
	ON_WM_MBUTTONDOWN()
	ON_WM_MBUTTONUP()
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_WM_CAPTURECHANGED()
	ON_WM_SETCURSOR()
	ON_WM_DROPFILES()
	ON_WM_KILLFOCUS()
	ON_MESSAGE(WM_MOD_MIDIMSG, &CTimelineWnd::OnMidiMsg)
	ON_EN_KILLFOCUS(0x52, &CTimelineWnd::OnRenameDone)
	ON_MESSAGE(WM_MOD_DRAGONDROPPING, &CTimelineWnd::OnDragonDropping)
END_MESSAGE_MAP()


bool CTimelineWnd::Open(CWnd &parent)
{
	const CString cls = AfxRegisterWndClass(CS_DBLCLKS);
	CRect rect;
	parent.GetClientRect(rect);
	return Create(cls, _T("Timeline"), WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_TABSTOP | WS_VISIBLE, rect, &parent, 1) != FALSE;
}


void CTimelineWnd::TabHidden()
{
	if(m_drag != Drag::None)
		ReleaseCapture();
	StopRecording();
	PreviewOff();
	ReleaseKeys();
	SetMetering(false);
	CMainFrame::GetMainFrame()->GetTreeBar().PostMessage(WM_MOD_FOLLOWTIMELINE);
}


void CTimelineWnd::TabShown()
{
	m_tabState = -1;  // окно песни могло смениться
	m_doc.SetWorkInTimeline(true);
	UpdateTab();
	CMainFrame::GetMainFrame()->GetTreeBar().PostMessage(WM_MOD_FOLLOWTIMELINE);
	if(m_rebuildIn > 0 && m_drag == Drag::None)
	{
		m_rebuildIn = 0;
		Rebuild();
	}
}


void CTimelineWnd::EditCommand(UINT id)
{
	if(m_drag != Drag::None)
		return;
	switch(id)
	{
	case ID_EDIT_UNDO: Restore(m_undo, m_redo); break;
	case ID_EDIT_REDO: Restore(m_redo, m_undo); break;
	case ID_EDIT_CUT: Copy(); LaneSelected() ? static_cast<void>(LaneKey(VK_DELETE, false)) : DeleteSelection(); break;
	case ID_EDIT_COPY: Copy(); break;
	case ID_EDIT_PASTE: Paste(); break;
	case ID_EDIT_SELECT_ALL: SelectAll(OverEditor()); break;
	}
}


int CTimelineWnd::OnCreate(LPCREATESTRUCT cs)
{
	if(CWnd::OnCreate(cs) == -1)
		return -1;
	if(DarkUI::Enabled())
		SetWindowTheme(m_hWnd, L"DarkMode_Explorer", nullptr);  // полоса прокрутки
	DragAcceptFiles();
	m_laneBars = TrackerSettings::Instance().timelineLaneBars;
	m_laneHeight = std::clamp(static_cast<int>(TrackerSettings::Instance().timelineLaneHeight), 24, 2000);
	m_editor = TrackerSettings::Instance().timelineEditor;
	Rebuild();
	if(!Data().clips.empty())
		SelectClip(0);
	m_frameRun = true;
	m_frameThread = std::thread([this, hwnd = m_hWnd]
	{
		FrameClock clock{83333};
		int waited = 0;
		while(m_frameRun)
		{
			clock.Wait(hwnd);
			if(m_framePending && ++waited < 30)
			{
				m_frameLate = true;
				continue;
			}
			waited = 0;
			m_framePending = true;
			if(m_frameRun)
				::PostMessage(hwnd, WM_TIMELINE_FRAME, 0, 0);
		}
	});
	return 0;
}


void CTimelineWnd::OnDestroy()
{
	PreviewOff();
	ReleaseKeys();
	SetMetering(false);
	if(auto *main = CMainFrame::GetMainFrame(); main && main->GetTreeBar().m_hWnd)
		main->GetTreeBar().FollowTimeline(this);
	if(auto &sndFile = m_doc.GetSoundFile(); std::exchange(sndFile.m_timelineRecordEnd, 0))
	{
		CriticalSection cs;
		sndFile.BuildTimelineOrder();
	}
	m_frameRun = false;
	if(m_frameThread.joinable())
		m_frameThread.join();
	CWnd::OnDestroy();
}


void CTimelineWnd::PostNcDestroy()
{
	m_doc.TimelineClosed();
	delete this;
}


////////////////////////////////////////////////////////////////////////////////
// Данные и раскладка

const Timeline::Data &CTimelineWnd::Data() const { return m_drawing ? *m_drawing : m_doc.GetSoundFile().m_timeline; }


const Timeline::Part *CTimelineWnd::CurrentPart() const
{
	const auto &data = Data();
	return (m_current >= 0 && m_current < static_cast<int>(data.clips.size())) ? &data.parts[data.clips[m_current].part] : nullptr;
}


int CTimelineWnd::S(int pixels) const { return HighDPISupport::ScalePixels(pixels, m_hWnd); }


int32 CTimelineWnd::Snap() const
{
	if(Key(VK_MENU))
		return 1;
	if(m_snap > 0)
		return m_snap;
	return std::max(int32(1), Timeline::TicksPerBeat / static_cast<int32>(std::max(m_doc.GetSoundFile().m_nDefaultRowsPerBeat, ROWINDEX(1))));
}


// Сегменты ставятся по долям, даже когда ноты — мельче.
int32 CTimelineWnd::SnapClip() const
{
	// Крупно — и по строкам: сетка такая, какая видна.
	return (Key(VK_MENU) || m_snap == 1 || Snap() / Beat * m_pxPerBeat >= S(12)) ? Snap() : std::max(Snap(), Timeline::TicksPerBeat);
}


int32 CTimelineWnd::Round(double ticks, int32 step)
{
	return static_cast<int32>(std::llround(std::clamp(ticks, -1e9, 1e9) / step)) * step;
}


double CTimelineWnd::BeatsPerBar() const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const double rpb = std::max(sndFile.m_nDefaultRowsPerBeat, ROWINDEX(1));
	return std::max(sndFile.m_nDefaultRowsPerMeasure / rpb, 1.0);
}


int CTimelineWnd::TrackHeight(int track, const Timeline::Data &data) const
{
	if(track < 0 || track >= static_cast<int>(data.tracks.size()) || data.tracks[track].height == 100)
		return TrackHeight();
	return S(static_cast<int>(std::lround(std::clamp(m_trackHeight * data.tracks[track].height / 100.0, 22.0, 300.0))));
}


int CTimelineWnd::TrackTop(int track) const
{
	const auto &data = Data();
	const int listed = std::min(track, static_cast<int>(data.tracks.size()));
	int top = (track - listed) * TrackHeight();
	for(int t = 0; t < listed; t++)
		top += data.IsHidden(t) ? 0 : TrackHeight(t, data);
	return top;
}


int CTimelineWnd::TrackAt(int y, const Timeline::Data &data) const
{
	int rest = y - Tracks().top + m_scrollY;
	if(rest < 0)
		return -1;
	const int listed = static_cast<int>(data.tracks.size());
	for(int t = 0; t < listed; t++)
	{
		if(data.IsHidden(t))
			continue;
		rest -= TrackHeight(t, data);
		if(rest < 0)
			return t;
	}
	return listed + rest / TrackHeight();
}


int CTimelineWnd::TrackAt(int y) const { return TrackAt(y, Data()); }


// Дорожка, за нижний край которой можно взяться в столбце имён.
int CTimelineWnd::TrackEdgeAt(CPoint point) const
{
	const CRect tracks = Tracks();
	if(point.x < 0 || point.x >= tracks.left || point.y < tracks.top || point.y >= tracks.bottom)
		return -1;
	const int track = TrackAt(point.y - S(3));
	if(track < 0 || track >= static_cast<int>(Data().tracks.size()))
		return -1;
	return std::abs(static_cast<int>(point.y) - (static_cast<int>(tracks.top) + TrackTop(track) + TrackHeight(track) - m_scrollY)) <= S(2) ? track : -1;
}


// Это вид, а не правка: в отмену не попадает, но сохраняется с песней.
void CTimelineWnd::SetTrackHeight(int track, double percent)
{
	if(track < 0 || track >= static_cast<int>(Data().tracks.size()))
		return;
	const uint16 height = static_cast<uint16>(std::clamp<long>(std::lround(percent), Timeline::MinTrackHeight, Timeline::MaxTrackHeight));
	{
		CriticalSection cs;
		m_doc.GetSoundFile().m_timeline.tracks[track].height = height;
	}
	ClampScroll();
}


int CTimelineWnd::TrackCount() const { return std::min(std::max(static_cast<int>(Data().tracks.size()) + 1, 4), static_cast<int>(Timeline::MaxTracks)); }


CString CTimelineWnd::InstrumentName(INSTRUMENTINDEX ins) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(!ins || ins > std::max<int>(sndFile.GetNumInstruments(), sndFile.GetNumInstruments() ? 0 : sndFile.GetNumSamples()))
		return Lang::Tr(_T("(no instrument)"));
	CString s;
	s.Format(_T("%02d: "), ins);
	CString name = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.GetNumInstruments() ? sndFile.GetInstrumentName(ins) : sndFile.GetSampleName(static_cast<SAMPLEINDEX>(ins)));
	// Инструмент без имени узнаётся по своему сэмплу.
	if(name.Trim().IsEmpty() && sndFile.GetNumInstruments() && sndFile.Instruments[ins])
		if(const SAMPLEINDEX smp = InstrumentSample(ins))
			name = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.GetSampleName(smp));
	return s + (name.Trim().IsEmpty() ? InstrumentKind(ins) : name);
}


// Сэмпл средней октавы, а если там пусто — первый назначенный. 0 — нет ни одного.
SAMPLEINDEX CTimelineWnd::InstrumentSample(INSTRUMENTINDEX ins) const { return InstrumentSample(m_doc.GetSoundFile(), ins); }

SAMPLEINDEX CTimelineWnd::InstrumentSample(const CSoundFile &sndFile, INSTRUMENTINDEX ins)
{
	if(!sndFile.GetNumInstruments())
		return ins <= sndFile.GetNumSamples() ? static_cast<SAMPLEINDEX>(ins) : SAMPLEINDEX(0);
	const ModInstrument *instrument = sndFile.Instruments[ins];
	if(!instrument)
		return 0;
	const auto valid = [&](SAMPLEINDEX smp) { return smp && smp <= sndFile.GetNumSamples(); };
	if(const SAMPLEINDEX smp = instrument->Keyboard[NOTE_MIDDLEC - NOTE_MIN]; valid(smp))
		return smp;
	const auto found = std::find_if(instrument->Keyboard.begin(), instrument->Keyboard.end(), valid);
	return found != instrument->Keyboard.end() ? *found : SAMPLEINDEX(0);
}


// Чем звучит инструмент без имени: плагин, чип или файл сэмпла.
CString CTimelineWnd::InstrumentKind(INSTRUMENTINDEX ins) const { return InstrumentKind(m_doc.GetSoundFile(), ins); }

CString CTimelineWnd::InstrumentKind(const CSoundFile &sndFile, INSTRUMENTINDEX ins)
{
	if(const ModInstrument *instrument = sndFile.GetNumInstruments() ? sndFile.Instruments[ins] : nullptr)
		if(const PLUGINDEX plugin = instrument->nMixPlug; plugin && plugin <= MAX_MIXPLUGINS && sndFile.m_MixPlugins[plugin - 1].IsValidPlugin())
			return mpt::ToCString(sndFile.m_MixPlugins[plugin - 1].GetName());
	const SAMPLEINDEX smp = InstrumentSample(sndFile, ins);
	return smp ? SampleKind(sndFile, smp) : CString{};
}


CString CTimelineWnd::SampleKind(const CSoundFile &sndFile, SAMPLEINDEX smp)
{
	const ModSample &sample = sndFile.GetSample(smp);
	if(sample.isOPN2)
		return sample.isOPZ ? _T("YM2414") : sample.isOPM ? _T("YM2151") : _T("YM2612");
	if(sample.psg)
		return sample.psg->ay ? _T("AY") : _T("SN76489");
	if(sample.ofm8)
		return _T("OFM8");
	if(sample.uFlags[CHN_ADLIB])
		return _T("OPL");
	CString name = mpt::ToCString(sndFile.GetCharsetInternal(), sample.filename);
	if(name.Trim().IsEmpty())
		name = Lang::Tr(MPT_CFORMAT("Sample {}")(smp));
	return name;
}


INSTRUMENTINDEX CTimelineWnd::DefaultInstrument() const
{
	if(const INSTRUMENTINDEX pen = PenInstrument())
		return pen;
	if(const auto *part = CurrentPart(); part && part->instrument)
		return part->instrument;
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	return (sndFile.GetNumInstruments() || sndFile.GetNumSamples()) ? 1 : 0;
}


COLORREF CTimelineWnd::Color(INSTRUMENTINDEX ins)
{
	// Соседние номера — далёкие оттенки.
	const double h = std::fmod(ins * 0.61803398875 + 0.13, 1.0) * 6;
	const auto channel = [h](double shift)
	{
		const double k = std::fmod(h + shift, 6.0);
		return static_cast<BYTE>(235 - 125 * std::clamp(std::min(k, 4 - k), 0.0, 1.0));
	};
	return RGB(channel(5), channel(3), channel(1));
}


CRect CTimelineWnd::Client() const
{
	CRect r;
	GetClientRect(r);
	r.bottom = OverviewRow().top;
	return r;
}

CRect CTimelineWnd::Toolbar() const { CRect r = Client(); r.bottom = r.top + S(34); return r; }
CRect CTimelineWnd::PatternTrack() const { CRect r = Ruler(); r.top = r.bottom; r.bottom = r.top + (Free() || Full() ? 0 : AllMuted() ? S(22) : S(44)); return r; }
CRect CTimelineWnd::Splitter() const
{
	const CRect client = Client();
	if(Full())
		return CRect(client.left, Toolbar().bottom, client.right, Toolbar().bottom);
	if(!m_editor)
		return CRect(client.left, client.bottom - S(6), client.right, client.bottom);
	const int top = PatternTrack().bottom, low = top + S(40), high = std::max<int>(low, client.bottom - S(190));
	const int y = std::clamp(m_split < 0 ? top + std::min(S(50) * 6, static_cast<int>(client.bottom - top) * 2 / 5) : m_split, low, high);
	return CRect(client.left, y, client.right, y + S(6));
}
// Всё, что едет вместе с песней: метки, линейка, паттерны и дорожки во всю ширину окна.
CRect CTimelineWnd::TracksStrip() const { CRect r = Client(); r.right = Marks().right; r.top = Toolbar().bottom; r.bottom = Tracks().bottom; return r; }
CRect CTimelineWnd::EditorStrip() const { CRect r = Client(); r.top = Splitter().bottom; return r; }
CRect CTimelineWnd::Tracks() const { CRect r = PatternTrack(); r.top = r.bottom; r.bottom = Splitter().top; return r; }
// Пока редактор закрыт, все его части пустые.
CRect CTimelineWnd::EditorBar() const { CRect r = Client(); if(!HasEditor()) return CRect(r.left, r.bottom, r.left, r.bottom); r.top = Splitter().bottom; r.bottom = r.top + S(30); r.left += EditorLeft(); return r; }
CRect CTimelineWnd::InstrumentButton() const
{
	CRect r = EditorBar();
	if(!HasEditor())
		return r;
	r.DeflateRect(S(6), S(3));
	r.left += S(32);
	// В узком окне место у списка забирают кнопки нот справа от него
	const int tools = IsNotes() ? S(6) + S(34) * (PitchMode() ? 6 : 5) : 0;
	r.right = std::min<int>(r.right, r.left + std::clamp(r.Width() - tools, S(70), S(200)));
	return r;
}
CRect CTimelineWnd::NoteRuler() const { CRect r = EditorBar(); if(!HasEditor()) return r; r.top = r.bottom; r.bottom = r.top + S(20); r.left += KeysWidth(); return r; }
CRect CTimelineWnd::VolumeArea() const { CRect r = Client(); if(!HasEditor()) return EditorBar(); r.left += EditorLeft() + KeysWidth(); r.top = std::max<int>(NoteRuler().bottom + S(40), r.bottom - S(m_laneHeight)); return r; }
CRect CTimelineWnd::NoteArea() const { CRect r = NoteRuler(); r.bottom = VolumeArea().top; r.top = KeysHidden() ? r.bottom : StripArea().bottom + (m_strip.empty() ? 0 : S(3)); return r; }

int CTimelineWnd::BeatX(double beat) const { return static_cast<int>(std::clamp(std::floor(beat * m_pxPerBeat) + Ruler().left - m_scrollX, -1e8, 1e8)); }
double CTimelineWnd::XBeat(int x) const { return (x - Ruler().left + m_scrollX) / m_pxPerBeat; }
int CTimelineWnd::NoteX(double ticks) const { return static_cast<int>(std::clamp(std::floor(ticks / Beat * m_notePxPerBeat) + NoteRuler().left - m_noteScrollX, -1e8, 1e8)); }
double CTimelineWnd::XNote(int x) const { return (x - NoteRuler().left + m_noteScrollX) / m_notePxPerBeat * Beat; }
int CTimelineWnd::RowCount() const { return IsDrums() ? static_cast<int>(CurrentPart()->drums.size()) : NOTE_MAX - NOTE_MIN + 1; }
int CTimelineWnd::RowY(int row) const { return NoteArea().top + row * KeyHeight() - m_noteScrollY; }
int CTimelineWnd::RowAt(int y) const { return std::clamp((y - static_cast<int>(NoteArea().top) + m_noteScrollY) / KeyHeight(), 0, RowCount() - 1); }
// У барабанов внизу есть место для кнопки новой строки.
int CTimelineWnd::MaxNoteScroll() const { return std::max(0, (RowCount() + (IsDrums() ? 1 : 0)) * KeyHeight() - static_cast<int>(NoteArea().Height())); }


int CTimelineWnd::RowOf(const Timeline::Note &note) const
{
	if(!IsDrums())
		return NOTE_MAX - note.note;
	const auto &part = *CurrentPart();
	const auto it = std::find(part.drums.begin(), part.drums.end(), part.RowOf(note));
	return static_cast<int>(std::distance(part.drums.begin(), it));
}


void CTimelineWnd::SetRow(Timeline::Note &note, int row) const
{
	if(IsDrums())
		CurrentPart()->SetRow(note, CurrentPart()->drums[row]);
	else
		note.note = static_cast<uint8>(NOTE_MAX - row);
}


int CTimelineWnd::NoteY(int note) const { return NoteArea().top + (NOTE_MAX - note) * KeyHeight() - m_noteScrollY; }
int CTimelineWnd::YNote(int y) const { return std::clamp(static_cast<int>(NOTE_MAX - (y - NoteArea().top + m_noteScrollY) / KeyHeight()), static_cast<int>(NOTE_MIN), static_cast<int>(NOTE_MAX)); }


CRect CTimelineWnd::ClipRect(const Timeline::Clip &clip) const
{
	if(Data().IsHidden(clip.track))
		return {};
	const int y = Tracks().top + TrackTop(clip.track) - m_scrollY + static_cast<int>(std::lround(Rise(&clip) * TrackHeight()));
	const int left = BeatX(clip.start / Beat);
	return CRect(left, y + 1, std::max(left + 3, BeatX((static_cast<double>(clip.start) + clip.length) / Beat)), y + TrackHeight(clip.track) - 1);
}


CRect CTimelineWnd::NoteRect(const Timeline::Note &note) const
{
	const int left = NoteX(note.start);
	if(IsHit(note))
	{
		const auto it = std::find(m_strip.begin(), m_strip.end(), CurrentPart()->RowOf(note));
		if(it == m_strip.end())
			return {};
		const int top = StripY(static_cast<int>(std::distance(m_strip.begin(), it)));
		return CRect(left, top, std::max(left + 4, NoteX(static_cast<double>(note.start) + note.length)), top + StripRow());
	}
	const int y = RowY(RowOf(note)) + static_cast<int>(std::lround(Rise(&note) * KeyHeight()));
	return CRect(left, y, std::max(left + 4, NoteX(static_cast<double>(note.start) + note.length)), y + KeyHeight());
}


int CTimelineWnd::ClipAt(CPoint point) const
{
	if(!Tracks().PtInRect(point))
		return -1;
	const auto &clips = Data().clips;
	int top = -1;
	for(int i = static_cast<int>(clips.size()) - 1; i >= 0; i--)
	{
		const CRect r = ClipRect(clips[i]);
		if(!r.PtInRect(point))
			continue;
		// Край сегмента, лежащего под другим, тоже можно взять.
		const int edge = std::min(S(6), static_cast<int>(r.Width()) / 4);
		if(point.x >= r.right - edge || point.x < r.left + edge)
			return i;
		if(top < 0)
			top = i;
	}
	return top;
}


int CTimelineWnd::NoteAt(CPoint point) const
{
	const auto *part = CurrentPart();
	const bool strip = part && StripRowAt(point.y) >= 0 && StripArea().PtInRect(point);
	if(!part || (!strip && !NoteArea().PtInRect(point)))
		return -1;
	for(int i = static_cast<int>(part->notes.size()) - 1; i >= 0; i--)
		if(IsHit(part->notes[i]) == strip && NoteRect(part->notes[i]).PtInRect(point))
			return i;
	return -1;
}


bool CTimelineWnd::NoteSelected(const Timeline::Note &note) const { return std::find(m_notes.begin(), m_notes.end(), note) != m_notes.end(); }


////////////////////////////////////////////////////////////////////////////////
// Правка

// Таймлайн хранится только в .fmt, а он — это MPTM.
bool CTimelineWnd::EnsureFormat()
{
	if(m_doc.GetSoundFile().GetType() == MOD_TYPE_MPT)
		return true;
	if(Reporting::Confirm(_T("Timeline segments need the OpenFMT song format (.fmt).\nConvert this module?"), _T("Timeline"), false, false, this) != cnfYes)
		return false;
	if(!m_doc.ChangeModType(MOD_TYPE_FMT))
		return false;
	Rebuild();
	return true;
}


void CTimelineWnd::Change(const std::function<void(Timeline::Data &)> &fn)
{
	if(!EnsureFormat())
		return;
	m_before = Data();
	Live(fn);
	FinishEdit();
}


void CTimelineWnd::StartDrag(Drag drag, CPoint point)
{
	m_drag = drag;
	m_stuck = -1;
	m_dragFrom = m_dragTo = point;
	m_stripDrag = OverStrip(point);
	m_selecting = false;
	m_before = Data();
	m_clipsBefore = m_clips;
	m_notesBefore = m_notes;
	m_pointsBefore = m_points;
	m_bendsBefore = m_bends;
	m_currentBefore = m_current;
	SetCapture();
}


// Состояние всегда строится заново от начала действия: движение назад ничего не теряет.
void CTimelineWnd::Live(const std::function<void(Timeline::Data &)> &fn)
{
	Timeline::Data data = m_before;
	fn(data);
	KeepStrip(data);
	data.Normalize();
	{
		CriticalSection cs;
		m_doc.GetSoundFile().SwapTimeline(data);
	}
	UpdateStrip();
	MoveFrom(data, m_current);
	Redraw();
}


void CTimelineWnd::ReplaceData(Timeline::Data data)
{
	m_before = Data();
	Live([&](Timeline::Data &d) { d = std::move(data); });
	FinishEdit();
}


void CTimelineWnd::FinishEdit()
{
	m_stuck = -1;
	m_transposed = m_stepped = m_valued = 0;
	if(Data() != m_before)
	{
		// Паттерны пустые, а сегменты в них уже не помещаются: длину песни дальше ведут сегменты.
		if(!m_keepPatterns && !Free() && !m_before.song.free && Data().LastEnd() > Round(m_songEnd * Beat, 1) && PatternsEmpty())
		{
			CriticalSection cs;
			LeavePatterns(m_doc.GetSoundFile().m_timeline);
		}
		m_undo.push_back(std::move(m_before));
		if(m_undo.size() > MaxUndo)
			m_undo.erase(m_undo.begin());
		m_redo.clear();
		m_doc.SetModified();
		SongChanged();
	}
	m_before = {};
	if(Free())
		Rebuild();
	if(m_current >= static_cast<int>(Data().clips.size()))
		m_current = -1;
	const auto *part = CurrentPart();
	m_points.erase(m_points.lower_bound(part ? part->points.size() : 0), m_points.end());
	Redraw();
}


// Сэмплы песни и отложенные меняются местами, поэтому отмена и повтор — одно и то же действие.
void CTimelineWnd::SwapSamples(std::vector<std::shared_ptr<StoredSample>> &samples)
{
	if(samples.empty())
		return;
	auto &sndFile = m_doc.GetSoundFile();
	for(auto &stored : samples)
	{
		{
			CriticalSection cs;
			for(SAMPLEINDEX i = 1; i <= sndFile.GetNumSamples() && sndFile.GetSample(std::min(stored->index, sndFile.GetNumSamples())).samplev() != stored->expected; i++)
				if(sndFile.GetSample(i).samplev() == stored->expected)
					stored->index = i;
			if(stored->index > sndFile.GetNumSamples())
				continue;
			auto &sample = sndFile.GetSample(stored->index);
			for(auto &chn : sndFile.m_PlayState.Chn)
			{
				if(chn.pModSample != &sample && chn.pCurrentSample != sample.samplev())
					continue;
				chn.nLength = 0;
				chn.pCurrentSample = nullptr;
			}
			std::swap(sample, stored->sample);
			std::string name = sndFile.m_szNames[stored->index];
			sndFile.m_szNames[stored->index] = stored->name;
			stored->name = std::move(name);
			stored->expected = sample.samplev();
			sndFile.TimelineSamplesChanged();
		}
		// Правки сэмпла помнят его прежние отсчёты.
		m_doc.GetSampleUndo().ClearUndo(stored->index);
		m_doc.UpdateAllViews(nullptr, SampleHint(stored->index).Info().Data().Names());
	}
}


void CTimelineWnd::Restore(std::vector<Step> &from, std::vector<Step> &to)
{
	if(m_drag != Drag::None)
		return;
	if(!from.empty() && from.back().joined)
	{
		from.back().joined = false;
		const size_t before = to.size();
		Restore(from, to);
		Restore(from, to);
		if(to.size() == before + 2)
			to.back().joined = true;
		return;
	}
	while(!from.empty() && from.back().order && !(from.back().order->now == OrderNow()))
		from.pop_back();
	if(from.empty())
		return;
	if(from.back().order)
		return RestorePatterns(from, to);
	m_transposed = m_stepped = m_valued = 0;
	to.push_back(Data());
	to.back().samples = std::move(from.back().samples);
	SwapSamples(to.back().samples);
	const Timeline::Song was = Data().song;
	const auto tempo = from.back().tempo;
	const bool exact = from.back().exact;
	if(tempo)
	{
		to.back().tempo = m_doc.GetSoundFile().Order(0).GetDefaultTempo();
		to.back().exact = m_doc.GetSoundFile().m_playBehaviour[kExactTickDuration];
		ApplyTempo(*tempo, exact);
	}
	{
		CriticalSection cs;
		// Эффекты живут в слотах плагинов, и отмена правок таймлайна их не касается.
		auto &tracks = from.back().tracks;
		const auto &now = Data().tracks;
		const auto &plugins = m_doc.GetSoundFile().m_MixPlugins;
		for(auto &track : tracks)
		{
			if(const auto same = std::find_if(now.begin(), now.end(), [&](const auto &t) { return t.id == track.id; }); same != now.end())
			{
				track.plugin = same->plugin;
				track.folded = same->folded;
				track.height = same->height;
			} else if(track.plugin && !plugins[track.plugin - 1].IsValidPlugin())
			{
				track.plugin = 0;
			}
		}
		m_doc.GetSoundFile().SwapTimeline(from.back());
	}
	from.pop_back();
	// Сегменты на своих местах — выделение остаётся. Иначе номера сдвинулись: открытый сегмент ищется
	// по месту в песне.
	const auto notes = m_notes;
	const auto points = m_points, lanePoints = m_lanePoints;
	const auto bends = m_bends;
	const int open = m_current, lane = m_laneClip;
	ClearSelection();
	if(const auto &before = to.back().clips; Data().clips.size() != before.size())
	{
		m_clips.clear();
		const int old = std::exchange(m_current, -1);
		if(old >= 0 && old < static_cast<int>(before.size()))
		{
			for(size_t i = 0; i < Data().clips.size() && m_current < 0; i++)
				if(Data().clips[i].track == before[old].track && Data().clips[i].start == before[old].start)
					m_current = static_cast<int>(i);
		}
		if(m_current >= 0)
			m_clips.insert(m_current);
	} else if(m_current >= static_cast<int>(Data().clips.size()))
	{
		m_current = -1;
	} else
	{
		// Выделенное остаётся выделенным, даже если отмена его изменила. Само ничего не выделяется.
		if(open >= 0 && open == m_current && Data().clips[open].part == to.back().clips[open].part)
		{
			KeepSelection(to.back().parts[Data().clips[open].part], notes, points, m_points);
			KeepBends(to.back().parts[Data().clips[open].part], bends);
		}
		if(lane >= 0 && lane < static_cast<int>(Data().clips.size()) && !lanePoints.empty() && Data().clips[lane].part == to.back().clips[lane].part)
		{
			m_laneClip = lane;
			KeepSelection(to.back().parts[Data().clips[lane].part], {}, lanePoints, m_lanePoints);
		}
	}
	m_doc.SetModified();
	SongChanged();
	RestoreOrder(was);
	if(tempo)
		Rebuild();
	MoveFrom(to.back(), open);
	Redraw();
}


void CTimelineWnd::KeepSelection(const Timeline::Part &before, const std::vector<Timeline::Note> &notes, const std::set<size_t> &points, std::set<size_t> &selected)
{
	const auto &part = Data().parts[Data().clips[&selected == &m_lanePoints ? m_laneClip : m_current].part];
	if(part.target != before.target || (part.IsGraph() ? points.empty() : notes.empty()))
		return;
	if(part.IsGraph())
	{
		for(size_t i = 0; i < part.points.size(); i++)
			if(part.points.size() == before.points.size() ? points.count(i) != 0 : std::find(before.points.begin(), before.points.end(), part.points[i]) == before.points.end())
				selected.insert(i);
		return;
	}
	const auto has = [](const std::vector<Timeline::Note> &list, const Timeline::Note &n) { return std::find(list.begin(), list.end(), n) != list.end(); };
	const bool changed = std::any_of(notes.begin(), notes.end(), [&](const auto &n) { return !has(part.notes, n); });
	for(const auto &n : part.notes)
		if(has(notes, n) || (changed && !has(before.notes, n)))
			m_notes.push_back(n);
}


void CTimelineWnd::EnsureTracks(Timeline::Data &data, size_t count)
{
	while(data.tracks.size() < std::min(count, Timeline::MaxTracks))
		data.tracks.push_back({});
}


// Ноты вышли за конец партии: партия растёт до целого такта, а вместе с ней —
// сегменты, показывавшие её целиком.
void CTimelineWnd::GrowPart(Timeline::Data &data, uint16 index, int32 bar)
{
	auto &part = data.parts[index];
	int32 end = 0;
	for(const auto &note : part.notes)
		end = std::max(end, note.start + 1);
	for(const auto &point : part.points)
		end = std::max(end, point.time);
	if(end <= part.length)
		return;
	const int32 length = (end + bar - 1) / bar * bar;
	for(auto &clip : data.clips)
		if(clip.part == index && clip.offset == 0 && clip.length == part.length)
			clip.length = length;
	part.length = length;
}


// Короче этого партия не бывает: в ней остаются начала всех нот и точек.
int32 CTimelineWnd::ShortestPart(const Timeline::Data &data, uint16 index)
{
	const auto &part = data.parts[index];
	int32 low = 1;
	for(const auto &note : part.notes)
		low = std::max(low, note.start + 1);
	for(const auto &point : part.points)
		low = std::max(low, point.time);
	for(const auto &clip : data.clips)
		if(clip.part == index && clip.offset < part.length)
			low = std::max(low, clip.offset + 1);
	return low;
}


// Сегменты, которые кончаются вместе с партией, меняют длину с ней; повторы остаются повторами.
void CTimelineWnd::ResizePart(Timeline::Data &data, uint16 index, int32 length)
{
	auto &part = data.parts[index];
	for(auto &clip : data.clips)
	{
		const int64 end = static_cast<int64>(clip.offset) + clip.length;
		if(clip.part == index && (end == part.length || (end < part.length && end > length)))
			clip.length = std::max(length - clip.offset, int32(1));
	}
	part.length = length;
}


bool CTimelineWnd::PartEndAt(CPoint point) const
{
	const auto *part = CurrentPart();
	if(!part || part->IsAudio() || part->IsPattern())
		return false;
	const CRect ruler = NoteRuler();
	if(point.x < ruler.left || point.x >= ruler.right || point.y < ruler.top || point.y >= Client().bottom || std::abs(point.x - NoteX(part->length)) > S(4))
		return false;
	if(point.y < ruler.bottom)
		return true;
	// Ноты, точки и их усы у самого края важнее.
	if(Key(VK_CONTROL) || Key(VK_SHIFT) || Key(VK_MENU) || m_drawMode || (IsNotes() && LaneSplitter().PtInRect(point)))
		return false;
	if(part->IsGraph())
		return PointAt(point) < 0 && PenAt(point).first < 0 && FrameAt(point) == Side::None;
	if(PitchMode() && (BendPointAt(point).first >= 0 || BendPenAt(point).first >= 0))
		return false;
	return !VolumeArea().PtInRect(point) && NoteAt(point) < 0 && NoteGripAt(point) == Side::None;
}


// Конец сыгранной ноты: сегмент растёт и до него, но не заходит на соседей по дорожке.
void CTimelineWnd::GrowTail(Timeline::Data &data, uint16 index, int32 end, int32 bar)
{
	auto &part = data.parts[index];
	if(end <= part.length)
		return;
	int32 length = (end + bar - 1) / bar * bar;
	for(const auto &clip : data.clips)
	{
		if(clip.part != index)
			continue;
		if(clip.offset != 0 || clip.length != part.length)
			return;  // партия где-то повторяется или обрезана: её длина задана нарочно
		for(const auto &next : data.clips)
			if(&next != &clip && next.track == clip.track && next.start >= clip.start + clip.length)
				length = std::min(length, next.start - clip.start);
	}
	if(length <= part.length)
		return;
	for(auto &clip : data.clips)
		if(clip.part == index && clip.offset == 0 && clip.length == part.length)
			clip.length = length;
	part.length = length;
}


void CTimelineWnd::SelectClip(int index)
{
	m_clips.clear();
	if(index >= 0)
		m_clips.insert(index);
	if(m_current != index && index >= 0)
	{
		const auto &clips = Data().clips;
		const bool samePart = m_current >= 0 && m_current < static_cast<int>(clips.size()) && clips[m_current].part == clips[index].part;
		m_current = index;
		if(!samePart)
		{
			ClearSelection();
			if(const auto *part = CurrentPart(); IsNotes() && part->instrument)
				m_pen = part->instrument;
			m_noteScrollX = 0;
			m_followNotes = true;
			ScrollToNotes();
			FitEditor();
		}
	}
	Redraw();
}


// Сэмпл и паттерн открываются целиком, у нот масштаб свой и остаётся каким был.
void CTimelineWnd::FitEditor()
{
	const bool whole = CurrentPart() && (IsAudio() || IsPattern());
	if(whole && m_notePxKept <= 0)
		m_notePxKept = m_notePxPerBeat;
	else if(!whole && m_notePxKept > 0)
		m_notePxPerBeat = std::exchange(m_notePxKept, 0.0);
	m_fitEditor = whole && NoteRuler().Width() < S(100);
	if(whole && !m_fitEditor)
		ZoomToFit(true);
}


void CTimelineWnd::ScrollToNotes()
{
	UpdateStrip();
	if(IsDrums())
	{
		m_noteScrollY = 0;
		return;
	}
	const auto *part = CurrentPart();
	int low = NOTE_MIDDLEC, high = NOTE_MIDDLEC;
	const int height = NoteArea().Height();
	std::vector<Timeline::Note> keys;
	if(part)
		std::copy_if(part->notes.begin(), part->notes.end(), std::back_inserter(keys), [&](const auto &n) { return !IsHit(n); });
	if(!keys.empty())
	{
		const auto [a, b] = std::minmax_element(keys.begin(), keys.end(), [](const auto &x, const auto &y) { return x.note < y.note; });
		low = a->note;
		high = b->note;
		// Все не помещаются: посередине могло бы не оказаться ни одной. Показываем строки, где нот больше всего,
		// из тех, что видны в начале сегмента.
		if(const int rows = std::max(1, height / KeyHeight() - 1); height > 0 && high - low >= rows)
		{
			const double until = std::max(static_cast<double>(keys.front().start) + 1, XNote(NoteArea().right));
			std::vector<int> notes;
			for(const auto &note : keys)
				if(note.start < until)
					notes.push_back(note.note);
			std::sort(notes.begin(), notes.end());
			size_t best = 0;
			for(size_t from = 0, to = 0; from < notes.size(); from++)
			{
				while(to < notes.size() && notes[to] - notes[from] < rows)
					to++;
				if(to - from > best)
				{
					best = to - from;
					low = notes[from];
					high = notes[to - 1];
				}
			}
		}
	}
	m_noteScrollY = std::clamp((NOTE_MAX - (low + high) / 2) * KeyHeight() - height / 2, 0, std::max(0, (NOTE_MAX - NOTE_MIN + 1) * KeyHeight() - height));
}


CRect CTimelineWnd::AwayArrow(bool above, int *row) const
{
	const CRect area = NoteArea();
	if(!IsNotes() || IsDrums() || area.Height() < S(60))
		return {};
	const double from = XNote(area.left), to = XNote(area.right);
	int nearest = -1;
	for(const auto &note : CurrentPart()->notes)
	{
		const int y = NoteY(note.note);
		if(IsHit(note) || note.start >= to || static_cast<double>(note.start) + note.length <= from || (above ? y + KeyHeight() > area.top : y < area.bottom))
			continue;
		if(nearest < 0 || (above ? note.note < nearest : note.note > nearest))
			nearest = note.note;
	}
	if(nearest < 0)
		return {};
	if(row)
		*row = NOTE_MAX - nearest;
	const CPoint corner(area.left + S(6), above ? area.top + S(4) : area.bottom - S(20));
	return CRect(corner, CSize(S(24), S(16)));
}


void CTimelineWnd::CreateClip(int track, double beat)
{
	const int32 bar = Round(BeatsPerBar() * Beat, 1);
	Timeline::Clip clip;
	clip.track = static_cast<uint16>(track);
	clip.start = std::max(0, static_cast<int32>(std::floor(beat * Beat / SnapClip())) * SnapClip());
	clip.length = bar;
	const INSTRUMENTINDEX ins = DefaultInstrument();
	Change([&](Timeline::Data &data)
	{
		if(data.parts.size() >= Timeline::MaxParts || data.clips.size() >= Timeline::MaxClips)
			return;
		EnsureTracks(data, track + 1);
		Timeline::Part part;
		part.instrument = ins;
		part.length = bar;
		clip.part = static_cast<uint16>(data.parts.size());
		data.parts.push_back(part);
		data.clips.push_back(clip);
	});
	if(!Data().clips.empty() && Data().clips.back() == clip)
		SelectClip(static_cast<int>(Data().clips.size()) - 1);
}


void CTimelineWnd::DeleteSelection()
{
	if(!m_orders.empty())
		return DeleteBlocks();
	if(BendsChosen())
		return DeleteBends();
	if(!m_points.empty() && IsGraph())
	{
		const auto selected = std::exchange(m_points, {});
		const auto index = Data().clips[m_current].part;
		Change([&](Timeline::Data &data)
		{
			auto &points = data.parts[index].points;
			for(auto it = selected.rbegin(); it != selected.rend(); ++it)
				if(*it < points.size())
					points.erase(points.begin() + *it);
		});
	} else if(!m_notes.empty() && CurrentPart())
	{
		const auto index = Data().clips[m_current].part;
		Change([&](Timeline::Data &data)
		{
			auto &notes = data.parts[index].notes;
			notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const auto &n) { return NoteSelected(n); }), notes.end());
		});
		ClearSelection();
	} else if(Full())
	{
		// Сегмента на дорожке не видно: удалять его отсюда нельзя.
		return;
	} else if(!m_clips.empty() && m_ripple)
	{
		return DeleteAndClose();
	} else if(!m_clips.empty())
	{
		const auto selected = std::move(m_clips);
		m_clips.clear();
		if(selected.count(m_current))
			m_current = -1;
		else if(m_current >= 0)
			m_current -= static_cast<int>(std::distance(selected.begin(), selected.lower_bound(m_current)));
		Change([&](Timeline::Data &data)
		{
			for(auto it = selected.rbegin(); it != selected.rend(); ++it)
				data.clips.erase(data.clips.begin() + *it);
		});
	}
	Redraw();
}


// Связанные копии сразу за выделенным.
void CTimelineWnd::DuplicateClips(int times)
{
	if(!m_orders.empty())
		return InsertBlocks(SelectedBlocks(), times);
	if(m_clips.empty())
		return;
	int32 first = int32_max, last = 0;
	std::set<uint16> tracks;
	for(size_t i : m_clips)
	{
		first = std::min(first, Data().clips[i].start);
		last = std::max(last, Data().clips[i].start + Data().clips[i].length);
		tracks.insert(Data().clips[i].track);
	}
	const size_t old = Data().clips.size();
	Change([&](Timeline::Data &data)
	{
		// Дальше этого места не дотянуться и числом повторов.
		constexpr int64 farthest = 100000 * static_cast<int64>(Timeline::TicksPerBeat);
		int32 shift = 0;
		for(int n = 0; n < times && last + static_cast<int64>(shift) + (last - first) <= farthest && data.clips.size() + m_clips.size() <= Timeline::MaxClips; n++)
		{
			shift += last - first;
			const size_t added = data.clips.size();
			for(size_t i : m_clips)
			{
				auto clip = data.clips[i];
				clip.start += shift;
				data.clips.push_back(clip);
			}
			data.Regroup(added);
		}
		if(m_ripple)
			for(size_t i = 0; i < old; i++)
				if(!m_clips.count(i) && tracks.count(data.clips[i].track) && data.clips[i].start >= last && !data.parts[data.clips[i].part].IsGraph())
					data.clips[i].start += shift;
	});
	m_clips.clear();
	for(size_t i = old; i < Data().clips.size(); i++)
		m_clips.insert(i);
	if(!m_clips.empty())
		m_current = static_cast<int>(*m_clips.begin());
	Redraw();
}


void CTimelineWnd::MakeUnique()
{
	if(!EnsureFormat())
		return;
	// У паттерна свой — это сам паттерн, а не ссылка на него.
	std::map<uint16, PATTERNINDEX> patterns;
	CSoundFile &sndFile = m_doc.GetSoundFile();
	for(size_t i : m_clips)
	{
		const uint16 index = Data().clips[i].part;
		const auto &part = Data().parts[index];
		if(!part.IsPattern() || patterns.count(index) || !sndFile.Patterns.IsValidPat(part.target.index))
			continue;
		CriticalSection cs;
		if(const PATTERNINDEX pat = sndFile.Patterns.Duplicate(part.target.index, true); pat != PATTERNINDEX_INVALID)
			patterns[index] = pat;
	}
	Change([&](Timeline::Data &data)
	{
		// Выделенные вместе копии одной партии остаются связанными между собой.
		std::map<uint16, uint16> copies;
		for(size_t i : m_clips)
		{
			auto &clip = data.clips[i];
			const auto [it, added] = copies.emplace(clip.part, static_cast<uint16>(data.parts.size()));
			if(added)
			{
				data.parts.push_back(Timeline::Part(data.parts[clip.part]));
				if(const auto pat = patterns.find(clip.part); pat != patterns.end())
					data.parts.back().target.index = pat->second;
			}
			clip.part = it->second;
			for(size_t k = 0; k < clip.takes.size(); k++)
			{
				if(k == clip.take || data.parts.size() >= Timeline::MaxParts)
					continue;
				const auto [other, fresh] = copies.emplace(clip.takes[k], static_cast<uint16>(data.parts.size()));
				if(fresh)
					data.parts.push_back(Timeline::Part(data.parts[clip.takes[k]]));
				clip.takes[k] = other->second;
			}
		}
	});
	if(!patterns.empty())
		m_doc.UpdateAllViews(nullptr, PatternHint().Names());
}


void CTimelineWnd::SplitClips(const std::set<size_t> &clips, int32 at)
{
	const size_t old = Data().clips.size();
	std::set<size_t> selected = m_clips;
	int current = m_current;
	Change([&](Timeline::Data &data)
	{
		std::map<uint16, uint16> groups;
		for(size_t i : clips)
		{
			if(!CutClip(data, i, at))
				continue;
			if(data.clips[i].group)
				groups.emplace(data.clips[i].group, uint16(0));
			// Выделенной остаётся правая часть: по ней режут дальше.
			if(selected.erase(i))
				selected.insert(data.clips.size() - 1);
			if(current == static_cast<int>(i))
				current = static_cast<int>(data.clips.size()) - 1;
		}
		// Группа делится там же: всё, что правее разреза, — уже другая.
		for(auto &[group, other] : groups)
		{
			other = data.NewGroup();
			for(auto &clip : data.clips)
				if(clip.group == group && clip.start >= at)
					clip.group = other;
		}
	});
	if(Data().clips.size() == old)
		return;
	m_clips = std::move(selected);
	m_current = current;
	Redraw();
}


// Выделенные сегменты под курсором, а если таких нет — все под ним.
void CTimelineWnd::SplitAtCursor(bool all)
{
	const double playing = PlayBeat();
	const int32 at = Round((playing >= 0 ? playing : m_playFrom) * Beat, 1);
	std::set<size_t> clips, selected;
	for(size_t i = 0; i < Data().clips.size(); i++)
	{
		const auto &clip = Data().clips[i];
		if(at <= clip.start || at >= static_cast<double>(clip.start) + clip.length)
			continue;
		clips.insert(i);
		if(m_clips.count(i))
			selected.insert(i);
	}
	if(!clips.empty())
		SplitClips(all || selected.empty() ? clips : selected, at);
}


// Растягивается только этот сегмент: остальные с той же партией остаются при своей.
void CTimelineWnd::StretchClip(Timeline::Data &data, size_t index, double ratio) const
{
	const uint16 old = data.clips[index].part;
	if(data.parts[old].IsPattern())
		return;
	if(std::count_if(data.clips.begin(), data.clips.end(), [old](const auto &c) { return c.part == old; }) > 1)
	{
		if(data.parts.size() >= Timeline::MaxParts)
			return;
		data.clips[index].part = static_cast<uint16>(data.parts.size());
		data.parts.push_back(Timeline::Part(data.parts[old]));
	}
	const uint16 own = data.clips[index].part;
	const auto scale = [ratio](int32 v) { return std::max(int32(1), static_cast<int32>(std::llround(std::min(v * ratio, 2e8)))); };
	if(data.parts[own].IsAudio())
		return Retime(data, own, [&](Timeline::Part &p)
		{
			if(!p.KeepsPitch() && !p.FitsBeats())
				p.speed = std::exp2(p.pitch / 12.0f);
			p.target.param |= Timeline::AudioStretch;
			if(p.FitsBeats())
				p.length = Round(p.length * ratio, 1);
			else
				p.speed = std::clamp(static_cast<float>(p.speed / ratio), 1.0f / 32, 32.0f);
		});
	const auto stretch = [&](Timeline::Part &part)
	{
		part.length = scale(part.length);
		for(auto &note : part.notes)
		{
			note.start = note.start ? scale(note.start) : 0;
			note.Stretch(ratio);
		}
		for(auto &point : part.points)
		{
			point.time = point.time ? scale(point.time) : 0;
			point.pen.Scale(ratio, 1);
		}
	};
	stretch(data.parts[own]);
	auto &clip = data.clips[index];
	for(size_t k = 0; k < clip.takes.size(); k++)
	{
		if(k == clip.take || data.parts.size() >= Timeline::MaxParts)
			continue;
		Timeline::Part part = data.parts[clip.takes[k]];
		stretch(part);
		clip.takes[k] = static_cast<uint16>(data.parts.size());
		data.parts.push_back(std::move(part));
	}
	clip.length = scale(clip.length);
	clip.offset = clip.offset ? scale(clip.offset) : 0;
}


void CTimelineWnd::Stretch(double factor)
{
	const auto scale = [factor](int32 v) { return std::max(int32(1), static_cast<int32>(std::llround(std::min(v * factor, 2e8)))); };
	Change([&](Timeline::Data &data)
	{
		std::set<uint16> parts;
		for(size_t i : m_clips)
		{
			parts.insert(data.clips[i].part);
			parts.insert(data.clips[i].takes.begin(), data.clips[i].takes.end());
		}
		for(uint16 index : parts)
		{
			auto &part = data.parts[index];
			if(part.IsPattern())
				continue;
			if(part.IsAudio())
			{
				Retime(data, index, [&](Timeline::Part &p)
				{
					p.length = scale(p.length);
					if(p.KeepsPitch() && !p.FitsBeats())
						p.speed = static_cast<float>(p.speed / factor);
					else if(!p.FitsBeats())
						p.pitch -= static_cast<float>(12 * std::log2(factor));
				});
				continue;
			}
			part.length = scale(part.length);
			for(auto &note : part.notes)
			{
				note.start = note.start ? scale(note.start) : 0;
				note.Stretch(factor);
			}
			for(auto &point : part.points)
			{
				point.time = point.time ? scale(point.time) : 0;
				point.pen.Scale(factor, 1);
			}
		}
		for(auto &clip : data.clips)
		{
			if(!parts.count(clip.part) || data.parts[clip.part].IsAudio() || data.parts[clip.part].IsPattern())
				continue;
			clip.length = scale(clip.length);
			clip.offset = clip.offset ? scale(clip.offset) : 0;
		}
	});
	ClearSelection();
}


void CTimelineWnd::SetInstrument(INSTRUMENTINDEX ins)
{
	Change([&](Timeline::Data &data)
	{
		std::set<uint16> parts;
		const auto add = [&](const Timeline::Clip &clip)
		{
			parts.insert(clip.part);
			parts.insert(clip.takes.begin(), clip.takes.end());
		};
		for(size_t i : m_clips)
			add(data.clips[i]);
		if(m_current >= 0)
			add(data.clips[m_current]);
		for(uint16 part : parts)
			data.parts[part].ReplaceInstrument(ins);
	});
	m_pen = ins;
}


void CTimelineWnd::Copy()
{
	if(LaneSelected())
	{
		const LaneScope lane(*this, true);
		return Copy();
	}
	if(!m_orders.empty())
	{
		m_orderClipboard = SelectedBlocks();
		m_bendPointClipboard.clear();
		m_pointClipboard.clear();
		m_noteClipboard.clear();
		m_clipClipboard.clear();
		return;
	}
	if(!m_points.empty() || !m_notes.empty() || !m_clips.empty() || BendsChosen())
	{
		m_orderClipboard.clear();
		m_bendPointClipboard.clear();
	}
	if(BendsChosen())
	{
		m_noteClipboard.clear();
		m_pointClipboard.clear();
		m_clipClipboard.clear();
		for(const auto &note : CurrentPart()->notes)
			for(const auto &b : note.bend)
				if(!IsHit(note) && m_bends.count({note.start, note.note, b.time}))
					m_bendPointClipboard.push_back({note.start + b.time, b});
		std::stable_sort(m_bendPointClipboard.begin(), m_bendPointClipboard.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
		for(size_t i = m_bendPointClipboard.size(); i-- > 0;)
			m_bendPointClipboard[i].first -= m_bendPointClipboard.front().first;
		return;
	}
	if(const auto *part = CurrentPart(); part && !m_points.empty())
	{
		m_pointClipboard.clear();
		m_noteClipboard.clear();
		m_clipClipboard.clear();
		for(size_t i : m_points)
			m_pointClipboard.push_back(part->points[i]);
		return;
	}
	if(!m_notes.empty())
	{
		m_noteClipboard = m_notes;
		m_clipClipboard.clear();
		m_pointClipboard.clear();
		return;
	}
	if(m_clips.empty())
		return;
	m_noteClipboard.clear();
	m_pointClipboard.clear();
	m_clipClipboard.clear();
	m_partClipboard = Data().parts;
	for(size_t i : m_clips)
		m_clipClipboard.push_back(Data().clips[i]);
}


std::optional<int32> CTimelineWnd::PasteTime() const
{
	const auto *part = CurrentPart();
	if(!part || part->length <= 0)
		return std::nullopt;
	const auto &clip = Data().clips[m_current];
	if(PastEnd(m_playFrom * Beat))
		return Round(EditorTicks(m_playFrom * Beat), 1);
	const int32 song = m_cursor >= 0 ? Round(m_cursor * Beat, Snap()) : Round(m_playFrom * Beat, 1), local = song - clip.start;
	if(local < 0)
		return std::nullopt;
	if(local < clip.length)
		return (local + clip.offset) % part->length;
	// За концом сегмента: он дорастёт, если не повторяется и по пути нет соседа
	if(clip.offset != 0 || clip.length != part->length)
		return std::nullopt;
	for(const auto &other : Data().clips)
		if(&other != &clip && other.track == clip.track && other.start >= clip.start + clip.length && other.start <= song)
			return std::nullopt;
	return local;
}


void CTimelineWnd::AfterPaste(int32 length)
{
	if(m_cursor >= 0)
		return;
	m_playFrom += length / static_cast<double>(Beat);
	ShowCursor(m_playFrom);
}


// Сколько места занимает вставка: до целой доли, чтобы повторы шли в такт; короче доли — по сетке.
int32 CTimelineWnd::PasteLength(int32 span, int32 snap)
{
	const int32 step = span >= Timeline::TicksPerBeat ? std::max(snap, Timeline::TicksPerBeat) : snap;
	return std::max((span + step - 1) / step, int32(1)) * step;
}


void CTimelineWnd::Paste()
{
	if(!m_orderClipboard.empty())
	{
		// Паттерн могли удалить, пока он лежал в буфере.
		std::erase_if(m_orderClipboard, [&](const auto &item) { return !m_doc.GetSoundFile().Patterns.IsValidPat(item.pattern); });
		if(CanSelectBlocks() && !m_orderClipboard.empty())
			InsertBlocks(m_orderClipboard, 1);
		return;
	}
	if(!m_bendPointClipboard.empty())
		return PasteBends();
	if(!m_pointClipboard.empty())
	{
		if(!IsGraph())
		{
			// Полоса под нотами: в тот граф, где выбраны точки, иначе — в тот, что под мышью.
			CPoint mouse;
			if(m_inLane || !IsLaneGraph() || !::GetCursorPos(&mouse))
				return;
			ScreenToClient(&mouse);
			if(!LaneSelected() && (!VolumeArea().PtInRect(mouse) || !FindLane(mouse.x)))
				return;
			{
				const LaneScope lane(*this, true);
				Paste();
			}
			return Redraw();
		}
		// От плейхеда. Если он не в этом сегменте или копия легла бы на себя — после выделенных точек, иначе после скопированных.
		const auto &points = CurrentPart()->points;
		const int32 first = m_pointClipboard.front().time, span = m_pointClipboard.back().time - first;
		const int32 last = m_points.empty() ? m_pointClipboard.back().time : points[*m_points.rbegin()].time;
		int32 shift = std::max(int32(0), last - first) + (span ? 0 : Snap());
		const auto at = PasteTime();
		const bool there = std::all_of(m_pointClipboard.begin(), m_pointClipboard.end(), [&](const auto &p) { return std::find(points.begin(), points.end(), p) != points.end(); });
		const bool atCursor = at && (*at != first || !there);
		if(atCursor)
			shift = *at - first;
		auto pasted = m_pointClipboard;
		for(auto &point : pasted)
			point.time += shift;
		const uint16 index = Data().clips[m_current].part;
		Change([&](Timeline::Data &data)
		{
			auto &to = data.parts[index].points;
			// Начало вставки может стоять на последней точке старого: получится скачок.
			to.erase(std::remove_if(to.begin(), to.end(), [&](const auto &p) { return p.time > pasted.front().time && p.time <= pasted.back().time; }), to.end());
			to.insert(to.end(), pasted.begin(), pasted.end());
			GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
		});
		m_points.clear();
		const auto &now = CurrentPart()->points;
		const auto end = std::upper_bound(now.begin(), now.end(), pasted.back().time, [](int32 t, const auto &p) { return t < p.time; });
		const size_t to = std::distance(now.begin(), end);
		for(size_t i = to - std::min(to, pasted.size()); i < to; i++)
			m_points.insert(i);
		m_pointClipboard = pasted;
		if(atCursor)
			AfterPaste(span ? span : Snap());
		return Redraw();
	}
	if(!m_noteClipboard.empty())
	{
		const auto *part = CurrentPart();
		if(!part || part->target.type != Timeline::TargetType::Notes)
			return;
		// От плейхеда. Если он не в этом сегменте или копия легла бы на себя — после выделенных нот, иначе после скопированных.
		int32 first = int32_max, last = 0;
		for(const auto &n : m_noteClipboard)
		{
			first = std::min(first, n.start);
			last = std::max(last, n.start + n.length);
		}
		const int32 length = PasteLength(last - first, Snap());
		int32 shift = length;
		for(const auto &n : m_notes)
			shift = std::max(shift, PasteLength(n.start + n.length - first, Snap()));
		const auto at = PasteTime();
		const auto &notes = part->notes;
		const bool there = std::all_of(m_noteClipboard.begin(), m_noteClipboard.end(), [&](const auto &n) { return std::find(notes.begin(), notes.end(), n) != notes.end(); });
		const bool atCursor = at && (*at != first || !there);
		if(atCursor)
			shift = *at - first;
		auto pasted = m_noteClipboard;
		for(auto &n : pasted)
			n.start += shift;
		const uint16 index = Data().clips[m_current].part;
		Change([&](Timeline::Data &data)
		{
			auto &to = data.parts[index].notes;
			// Та же нота на том же месте уже есть — вторая поверх неё не нужна
			std::erase_if(to, [&](const auto &n) { return std::any_of(pasted.begin(), pasted.end(), [&](const auto &p) { return p.start == n.start && p.note == n.note && p.instrument == n.instrument; }); });
			to.insert(to.end(), pasted.begin(), pasted.end());
			GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
		});
		m_notes = m_noteClipboard = pasted;
		if(atCursor)
			AfterPaste(length);
	} else if(!m_clipClipboard.empty())
	{
		int32 first = int32_max;
		for(const auto &clip : m_clipClipboard)
			first = std::min(first, clip.start);
		// Стоящий курсор уже там, куда его поставили: на сетке или на краю сегмента.
		const int32 to = m_cursor >= 0 ? Round(m_cursor * Beat, SnapClip()) : Round(m_playFrom * Beat, 1);
		const size_t old = Data().clips.size();
		Change([&](Timeline::Data &data)
		{
			std::map<uint16, uint16> parts;
			std::map<uint16, int32> last;  // дорожка — конец вставленного на ней
			for(auto clip : m_clipClipboard)
			{
				// Партия ещё есть — вставляем связанную копию, иначе возвращаем саму партию.
				const auto place = [&](uint16 &part)
				{
					const auto &source = m_partClipboard[part];
					if(auto it = parts.find(part); it != parts.end())
					{
						part = it->second;
						return;
					}
					const auto found = std::find(data.parts.begin(), data.parts.end(), source);
					const auto index = static_cast<uint16>(std::distance(data.parts.begin(), found));
					parts[part] = index;
					if(found == data.parts.end())
						data.parts.push_back(source);
					part = index;
				};
				place(clip.part);
				for(uint16 &take : clip.takes)
					place(take);
				clip.start += to - first;
				last[clip.track] = std::max(last[clip.track], clip.start + clip.length);
				EnsureTracks(data, clip.track + 1);
				data.clips.push_back(clip);
			}
			if(m_ripple)
				for(size_t i = 0; i < old; i++)
					if(const auto end = last.find(data.clips[i].track); end != last.end() && data.clips[i].start >= to && !data.parts[data.clips[i].part].IsGraph())
						data.clips[i].start += end->second - to;
			data.Regroup(old);
		});
		m_clips.clear();
		for(size_t i = old; i < Data().clips.size(); i++)
			m_clips.insert(i);
		if(!m_clips.empty())
			m_current = static_cast<int>(*m_clips.begin());
	}
	Redraw();
}


void CTimelineWnd::Redraw()
{
	m_dirty = true;
	Invalidate(FALSE);
	if(auto *tree = CMainFrame::GetMainFrame()->GetUpperTreeview(); tree && tree->Timeline() == this)
		tree->ShowPen();
}


void CTimelineWnd::Preview(uint8 note, INSTRUMENTINDEX ins)
{
	if(note == m_heardNote && (!ins || ins == m_heardInstr))
		return;
	PreviewOff();
	const bool held = !ins && m_drag != Drag::Keys && CurrentPart();
	if(!ins && m_drag == Drag::Keys)
		ins = PenInstrument();
	else if(const auto *part = CurrentPart(); !ins && part && m_drag != Drag::Palette)
		ins = part->InstrumentOf(m_dragNote);
	if(!ins)
		return;
	m_heardNote = note;
	m_heardInstr = ins;
	PlayNoteParam params{note};
	AsOnTrack(params, held && note == m_dragNote.note ? m_dragNote.volume : m_newVolume);
	if(m_doc.GetNumInstruments())
		params.Instrument(ins);
	else
		params.Sample(static_cast<SAMPLEINDEX>(ins));
	m_heardChannel = m_doc.PlayNote(params);
}


void CTimelineWnd::AsOnTrack(PlayNoteParam &params, int volume) const
{
	params.Volume(std::clamp(volume, 1, 100) * 256 / 100);
	if(m_current >= 0 && m_current < static_cast<int>(Data().clips.size()))
		params.TimelineTrack(static_cast<uint16>(Data().clips[m_current].track + 1));
}


void CTimelineWnd::PreviewOff()
{
	if(m_heardNote == NOTE_NONE)
		return;
	m_doc.NoteOff(m_heardNote, false, m_heardInstr, m_heardChannel);
	m_heardNote = NOTE_NONE;
	m_heardChannel = CHANNELINDEX_INVALID;
}


////////////////////////////////////////////////////////////////////////////////
// Песня и игра

void CTimelineWnd::SongChanged()
{
	m_rebuildIn = 24;
	if(m_effectsTrack >= 0)
	{
		m_effects.Refresh();
		PlaceEffects();
		Redraw();
	}
}


void CTimelineWnd::Rebuild()
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	BuildOrder();
	std::vector<Timeline::RowPos> rows;
	GetLengthTarget target;
	target.sequence = 0;
	target.rows = &rows;
	const auto length = sndFile.GetLength(eNoAdjust, target).back();

	const bool changed = rows.size() != m_rows.size() || !std::equal(rows.begin(), rows.end(), m_rows.begin(), [](const auto &a, const auto &b)
		{ return a.beat == b.beat && a.order == b.order && a.row == b.row; });
	m_rows = std::move(rows);
	{
		CriticalSection cs;
		sndFile.UpdateTimelineRenders(&m_rows);
	}
	CheckBlocks();
	m_blocks.clear();
	for(size_t i = 0; i < m_rows.size(); i++)
	{
		const auto &row = m_rows[i];
		if(m_blocks.empty() || m_blocks.back().order != row.order)
			m_blocks.push_back({row.order, row.beat, row.beat});
		m_blocks.back().end = row.beat + 1.0 / row.rowsPerBeat;
	}
	m_songEnd = m_blocks.empty() ? 0 : m_blocks.back().end;
	m_loopTo = -1;
	if(!m_blocks.empty())
	{
		for(const auto &row : m_rows)
		{
			if(row.order == length.restartOrder && row.row == length.restartRow)
			{
				m_loopTo = row.beat;
				break;
			}
		}
	}
	// Сегмент, показывавший паттерн целиком, растёт и сжимается вместе с ним.
	for(uint16 i = 0; i < Data().parts.size(); i++)
	{
		const auto &part = Data().parts[i];
		const int32 now = part.IsPattern() ? PatternLength(part.target.index) : 0, old = part.length;
		if(!now || now == old)
			continue;
		CriticalSection cs;
		auto &data = sndFile.m_timeline;
		data.parts[i].length = now;
		for(auto &clip : data.clips)
		{
			if(clip.part != i)
				continue;
			if(clip.offset == 0 && clip.length == old)
				clip.length = now;
			clip.offset %= now;
		}
	}
	if(changed && CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc)
	{
		// Строки сдвинулись под играющей песней: место узнаётся заново.
		CriticalSection cs;
		sndFile.m_PlayState.m_timelinePos = std::numeric_limits<double>::quiet_NaN();
	}
	if(const auto loop = sndFile.m_timelineLoop; loop.Exists())
		SetLoop(loop.from, loop.to, loop.on);
	UpdateScrollBar();
	Redraw();
}


double CTimelineWnd::PlayBeat() const
{
	auto *mainFrm = CMainFrame::GetMainFrame();
	const auto &state = m_doc.GetSoundFile().m_PlayState;
	if(mainFrm->GetModPlaying() != &m_doc || state.m_flags[SONG_PAUSED] || m_doc.GetSoundFile().Order.GetCurrentSequenceIndex() != 0)
		return -1;
	ORDERINDEX order;
	PATTERNINDEX pattern;
	ROWINDEX row;
	double tick;
	uint32 ticks;
	if(!mainFrm->GetPlayPosition(order, pattern, row, tick, ticks))
		return -1;
	// Строка может звучать несколько раз (петли): берём ближайшую к движку.
	const double engine = state.m_timelinePos;
	double best = -1, distance = 1e18;
	for(const auto &r : m_rows)
	{
		if(r.order != order || r.row != row)
			continue;
		const double d = std::isnan(engine) ? 0 : std::abs(r.beat - engine);
		if(d < distance)
		{
			distance = d;
			best = r.beat + std::clamp(tick / ticks, 0.0, 0.999) / r.rowsPerBeat;
		}
	}
	return best;
}


void CTimelineWnd::SeekTo(double beat, bool play)
{
	if(m_rows.empty())
		return;
	// За концом песни курсор тоже стоит: там вставляют и удлиняют. Играть там нечего, и песня пойдёт с начала открытого сегмента.
	const bool past = beat > m_songEnd + 1e-6;
	if(past)
	{
		m_playFrom = beat;
		Invalidate(FALSE);
		if(!play || PlayBeat() >= 0)
			return;
		beat = CurrentPart() && Data().clips[m_current].start / Beat < m_songEnd ? Data().clips[m_current].start / Beat : 0.0;
	}
	auto it = std::upper_bound(m_rows.begin(), m_rows.end(), beat + 1e-6, [](double b, const auto &r) { return b < r.beat; });
	if(it != m_rows.begin())
		--it;
	const double row = 1.0 / it->rowsPerBeat, inside = Free() ? std::clamp(beat - it->beat, 0.0, row) : 0.0;
	if(!past)
		m_playFrom = it->beat + (inside > 1e-6 ? inside : 0.0);
	Invalidate(FALSE);
	if(!play)
		return;
	CMainFrame::GetMainFrame()->ResetNotificationBuffer();
	CriticalSection cs;
	m_doc.SetElapsedTime(it->order, it->row, true);
	if(inside > 1e-6)
		m_doc.GetSoundFile().m_timelineSkip = inside / row;
}


void CTimelineWnd::TogglePlay()
{
	const bool counting = CountIn() >= 0;
	const bool playing = counting || (CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc && !m_doc.GetSoundFile().m_PlayState.m_flags[SONG_PAUSED]);
	if(playing)
	{
		m_doc.OnPlayerPause();
		StopRecording();
	}
	SeekTo(m_playFrom, true);
	if(!playing)
		m_doc.OnPlayerPlay();
	Redraw();
}


// Начинает с курсора, даже если песня уже играет: так просят из других вкладок.
bool CTimelineWnd::PlayFromCursor()
{
	if(m_rows.empty() || m_recording)
		return false;
	if(CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc && !m_doc.GetSoundFile().m_PlayState.m_flags[SONG_PAUSED])
		m_doc.OnPlayerPause();
	SeekTo(m_playFrom, true);
	m_doc.OnPlayerPlay();
	Redraw();
	return true;
}


void CTimelineWnd::UpdateScrollBar()
{
	const int page = std::max(1, static_cast<int>(Ruler().Width()));
	const int end = static_cast<int>(std::min((ContentEnd() + BeatsPerBar() * 8) * m_pxPerBeat, 1e9)) + page / 2;
	m_scrollX = std::clamp(m_scrollX, 0, std::max(0, end - page));
}


// Кадр монитора прошёл, пока рисовался прежний: следующий — сразу, а не через ещё один кадр. Иначе чуть медленнее монитора — значит вдвое реже.
void CTimelineWnd::FrameDone()
{
	const bool late = m_frameLate.exchange(false);
	if(late && m_frameRun && m_hWnd && (m_gliding || m_moving))
		::PostMessage(m_hWnd, WM_TIMELINE_FRAME, 0, 0);
	else
		m_framePending = false;
}


LRESULT CTimelineWnd::OnFrame(WPARAM, LPARAM)
{
	struct Done
	{
		CTimelineWnd &wnd;
		~Done()
		{
			if(!wnd.m_hWnd || !::GetUpdateRect(wnd.m_hWnd, nullptr, FALSE))
				wnd.FrameDone();
		}
	} done{*this};
	if(!IsWindowVisible())
	{
		SetMetering(false);
		return 0;
	}
	StepGlide();
	StepItems();
	UpdateLevels();
	AutoScroll();
	UpdateHints();
	if(m_rebuildIn > 0 && m_drag == Drag::None && --m_rebuildIn == 0)
		Rebuild();
	if(const uint32 state = RenderState(); state != m_renderState)
	{
		m_renderState = state;
		Redraw();
	}
	if(m_full && !CurrentPart())
		ShowFull(false);
	UpdateTab();
	if((m_hover || m_hoverRow >= 0) && m_drag == Drag::None)
	{
		CPoint mouse;
		::GetCursorPos(&mouse);
		if(::WindowFromPoint(mouse) != m_hWnd)
		{
			m_hover = 0;
			m_hoverTrack = m_hoverRow = -1;
			Redraw();
		}
	}
	const int count = static_cast<int>(std::ceil(CountIn()));
	if(count != m_countShown)
	{
		m_countShown = count;
		Redraw();
	}
	const double cursor = PlayBeat();
	if(m_recording && cursor < 0 && CountIn() < 0 && CMainFrame::GetMainFrame()->GetModPlaying() != &m_doc)
	{
		FollowKeys(cursor);
		StopRecording();
	}
	RecordKnobs(cursor);
	if(cursor == m_cursor)
		return 0;
	FollowKeys(cursor);
	if(cursor < m_cursor - 0.25)
		m_take = {};
	if(m_recording)
		ExtendSong(cursor);
	const double old = std::exchange(m_cursor, cursor);
	const bool playing = cursor >= 0;
	if(playing != m_playing)
	{
		m_playing = playing;
		m_followNotes = true;
		Redraw();
		return 0;
	}
	if(m_follow && m_drag == Drag::None)
	{
		const int target = FollowScroll(cursor);
		if(target != m_scrollX)
		{
			const int before = m_scrollX;
			FollowTo(target);
			if(m_scrollX != before)
			{
				m_scrolled = true;
				InvalidateRect(TracksStrip(), FALSE);
				InvalidateRect(Overview(), FALSE);
			}
		}
	}
	if(m_follow && m_drag == Drag::None)
		Glide([&] { FollowNotes(old, cursor); });
	// Окно стоит: обновляем полосы курсора шириной с его треугольник.
	// Полоса внизу — отдельным кадром: вместе с часами наверху перерисовалось бы всё окно.
	// Десять раз в секунду ей хватает, и только там, где курсор был и стал.
	if(const int x = OverviewX(cursor); x != m_overviewCursor && ::GetTickCount64() - m_overviewDrawn >= 100)
	{
		const CRect strip = Overview();
		m_overviewDrawn = ::GetTickCount64();
		InvalidateRect(CRect(std::min(x, m_overviewCursor) - 1, strip.top, std::max(x, m_overviewCursor) + S(2), strip.bottom), FALSE);
		if(!m_dirty)
			UpdateWindow();
	}
	const CRect ruler = Ruler(), tracks = Tracks();
	InvalidateRect(ToolRect(ToolTime), FALSE);
	for(const double beat : {old, cursor})
		InvalidateRect(CRect(BeatX(beat) - 4, ruler.top, BeatX(beat) + 7, tracks.bottom), FALSE);
	if(CurrentPart())
		InvalidateRect(CRect(NoteRuler().left, NoteRuler().top, Client().right, Client().bottom), FALSE);
	return 0;
}


////////////////////////////////////////////////////////////////////////////////
// Рисование

void CTimelineWnd::DrawText(CDC &dc, const CString &text, CRect rect, COLORREF color, UINT align)
{
	DrawName(dc, Lang::Tr(text), rect, color, align);
}


// Имена из песни не переводятся, даже если такое слово есть в словаре.
void CTimelineWnd::DrawName(CDC &dc, const CString &text, CRect rect, COLORREF color, UINT align)
{
	dc.SetTextColor(color);
	dc.DrawText(text, rect, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}


void CTimelineWnd::OnPaint()
{
	struct Done { CTimelineWnd &wnd; ~Done() { wnd.FrameDone(); } } done{*this};
	CPaintDC dc(this);
	if(const bool shown = TrackerSettings::Instance().timelineOverview; shown != m_overviewShown)
	{
		m_overviewShown = shown;
		ClampScroll();
	}
	const CRect client = Client();
	CRect whole;
	GetClientRect(whole);
	if(client.IsRectEmpty())
		return;
	if(!m_layerDC.m_hDC || m_bufferSize != whole.Size())
	{
#ifndef OPENFMT_QT
		m_frameDC.DeleteDC();
		m_frame.DeleteObject();
		m_frameDC.CreateCompatibleDC(&dc);
		m_frame.CreateCompatibleBitmap(&dc, whole.Width(), whole.Height());
		m_frameDC.SelectObject(&m_frame);
#endif
		m_layerDC.DeleteDC();
		m_layer.DeleteObject();
		m_layerDC.CreateCompatibleDC(&dc);
		m_layer.CreateCompatibleBitmap(&dc, whole.Width(), whole.Height());
		m_layerDC.SelectObject(&m_layer);
		m_bufferSize = whole.Size();
		m_dirty = true;
	}
	m_dirty |= CurrentPart() && ShownPass() != m_shownPass;
	if(m_dirty)
		UpdateStrip();
	if(m_dirty || m_scrolled || m_editorMoved)
	{
		auto *oldFont = m_layerDC.SelectObject(CMainFrame::GetGUIFont());
		m_layerDC.SetBkMode(TRANSPARENT);
		if(m_dirty)
		{
			DrawMoving([&] { DrawLayer(m_layerDC); });
		} else
		{
			if(m_scrolled)
			{
				const CRect strip = TracksStrip();
				DrawMoving([&]
				{
					Clip clip(m_layerDC, strip);
					m_layerDC.FillSolidRect(strip, Back);
					DrawTracks(m_layerDC);
					DrawEffects(m_layerDC);
				});
				DrawMoving([&] { DrawOverview(m_layerDC); });
			}
			if(m_editorMoved)
			{
				const CRect strip = EditorStrip();
				UpdateStrip();
				DrawMoving([&]
				{
					Clip clip(m_layerDC, strip);
					m_layerDC.FillSolidRect(strip, Back);
					DrawEditor(m_layerDC);
					DrawTools(m_layerDC);
					DrawEffects(m_layerDC);
				});
			}
		}
		m_layerDC.SelectObject(oldFont);
		m_dirty = m_scrolled = m_editorMoved = false;
	}
	const CRect paint = dc.m_ps.rcPaint;
#ifdef OPENFMT_QT
	CDC &mem = dc;  // оболочка и так показывает окно только целиком готовым
#else
	CDC &mem = m_frameDC;
#endif
	mem.BitBlt(paint.left, paint.top, paint.Width(), paint.Height(), &m_layerDC, paint.left, paint.top, SRCCOPY);

	if(CRect common; common.IntersectRect(paint, Overview()))
	{
		DrawOverviewView(mem);
		m_overviewCursor = OverviewX(m_cursor);
	}
	DrawTime(mem);
	DrawLevels(mem);
	const CRect ruler = Ruler(), tracks = Tracks();
	const auto cursorLine = [&](double beat, COLORREF color)
	{
		const int x = BeatX(beat);
		if(Full() || x < ruler.left || x > ruler.right)
			return;
		mem.FillSolidRect(x, ruler.top, 2, tracks.bottom - ruler.top, color);
		for(int i = 0; i < 6; i++)
			mem.FillSolidRect(x + 1 - (5 - i), ruler.top + i, 2 * (5 - i) + 1, 1, color);
	};
	cursorLine(m_playFrom, m_cursor >= 0 ? RGB(120, 110, 70) : RGB(240, 210, 110));
	if(m_cursor >= 0)
		cursorLine(m_cursor, RGB(255, 255, 255));

	if(const CRect r = m_mouseEditor ? NoteRuler() : ruler; m_mouseMark >= 0 && r.Height() > 0)
	{
		for(int i = 0; i < S(5); i++)
			mem.FillSolidRect(m_mouseMark - i, r.bottom - S(5) + i, 2 * i + 1, 1, Accent);
	}
	DrawNoteCursor(mem);
	if(m_drag != Drag::None && m_stuck >= 0)
		if(const int x = BeatX(m_stuck / Beat); x >= tracks.left && x < tracks.right)
			mem.FillSolidRect(x, ruler.top, 1, tracks.bottom - ruler.top, Accent);
	if(m_drag == Drag::ClipLevel && m_currentBefore >= 0)
	{
		const auto &clip = Data().clips[m_currentBefore];
		CString text;
		if(clip.volume > 0)
			text.Format(_T("%.1f dB  (%.0f%%)"), 20 * std::log10(clip.volume), clip.volume * 100);
		else
			text = _T("0%");
		auto *oldFont = mem.SelectObject(CMainFrame::GetGUIFont());
		mem.SetBkMode(TRANSPARENT);
		CRect label(m_dragTo.x + S(12), LevelY(clip) - S(9), m_dragTo.x + S(24) + mem.GetTextExtent(text).cx, LevelY(clip) + S(9));
		if(label.right > tracks.right)
			label.OffsetRect(-label.Width() - S(24), 0);
		Fill(mem, label, RGB(14, 15, 18));
		DrawText(mem, text, label, White, DT_CENTER);
		mem.SelectObject(oldFont);
	}
	DrawDragText(mem);
	DrawTip(mem);
	if(m_drag == Drag::ClipSelect || m_drag == Drag::NoteSelect || ((m_drag == Drag::PointSelect || m_drag == Drag::BendSelect) && m_selecting))
	{
		CRect r(m_dragFrom, m_dragTo);
		r.NormalizeRect();
		r.IntersectRect(r, m_drag == Drag::ClipSelect ? tracks : m_drag == Drag::PointSelect ? (m_laneDrag ? VolumeArea() : GraphArea()) : m_stripDrag ? StripArea() : NoteArea());
		if(!r.IsRectEmpty())
			Frame(mem, r, RGB(220, 220, 230));
	}
	if(m_drag == Drag::Block)
	{
		// Куда встанут паттерны.
		if(const auto [at, beat] = BlockDrop(m_dragTo); at >= 0)
		{
			const CRect strip = PatternTrack();
			if(const int x = BeatX(beat); x >= strip.left - S(2) && x < strip.right)
			{
				mem.FillSolidRect(x - S(1), strip.top, S(3), strip.Height(), Accent);
				Clip inner(mem, CRect(strip.left, strip.top - S(4), strip.right, strip.bottom + S(4)));
				mem.FillSolidRect(x - S(4), strip.top, S(9), S(3), Accent);
				mem.FillSolidRect(x - S(4), strip.bottom - S(3), S(9), S(3), Accent);
			}
		}
	}
	if(const int track = m_drag == Drag::Block && BlockMoved(m_dragTo) ? BlockTrack(m_dragTo) : -1; track >= 0)
	{
		Timeline::Clip clip;
		clip.track = static_cast<uint16>(track);
		clip.start = static_cast<int32>(BlockBeat(m_dragTo) * Beat);
		clip.length = PatternLength(m_dragPattern);
		if(m_orders.size() > 1)
		{
			int32 before = 0, all = 0;
			for(const ORDERINDEX order : m_orders)
			{
				const int32 length = PatternLength(m_doc.GetSoundFile().Order(0)[order]);
				all += length;
				if(order < m_dragOrder)
					before += length;
			}
			clip.start = std::max(0, clip.start - before);
			clip.length = all;
		}
		CRect r = ClipRect(clip);
		if(r.IntersectRect(r, tracks))
			Frame(mem, r, RGB(255, 255, 255));
	}
	if(m_drag == Drag::Palette && (std::abs(m_dragTo.x - m_dragFrom.x) >= S(4) || std::abs(m_dragTo.y - m_dragFrom.y) >= S(4)))
	{
		// Что тащим и куда это ляжет.
		const COLORREF color = !m_dragSample ? Color(static_cast<INSTRUMENTINDEX>(m_dragItem)) : RGB(120, 150, 160);
		if(tracks.PtInRect(m_dragTo))
		{
			CRect r;
			if(const int clip = ClipAt(m_dragTo); clip >= 0 && !m_dragSample)
			{
				r = ClipRect(Data().clips[clip]);
			} else
			{
				Timeline::Clip clip2;
				clip2.track = static_cast<uint16>(TrackAt(m_dragTo.y));
				clip2.start = std::max(0, static_cast<int32>(std::floor(XBeat(m_dragTo.x) * Beat / SnapClip())) * SnapClip());
				clip2.length = Round(BeatsPerBar() * Beat, 1);
				r = ClipRect(clip2);
			}
			if(r.IntersectRect(r, tracks))
				Frame(mem, r, White, S(2));
		}
		auto *oldFont = mem.SelectObject(CMainFrame::GetGUIFont());
		mem.SetBkMode(TRANSPARENT);
		const CString text = ItemName(m_dragItem, m_dragSample);
		const CRect label(m_dragTo.x + S(12), m_dragTo.y + S(8), m_dragTo.x + S(28) + mem.GetTextExtent(text).cx, m_dragTo.y + S(28));
		Fill(mem, label, RGB(14, 15, 18));
		mem.FillSolidRect(label.left, label.top + 2, S(4), label.Height() - 4, color);
		DrawName(mem, text, CRect(label.left + S(8), label.top, label.right, label.bottom), White);
		mem.SelectObject(oldFont);
	}
#ifndef OPENFMT_QT
	dc.BitBlt(paint.left, paint.top, paint.Width(), paint.Height(), &mem, paint.left, paint.top, SRCCOPY);
#endif
}


// Рамка выделенного: сегмента и паттерна.
void CTimelineWnd::Outline(CDC &dc, const CRect &r) const
{
	CPen pen(PS_SOLID, S(1), White);
	auto *oldPen = dc.SelectObject(&pen);
	auto *oldBrush = dc.SelectStockObject(NULL_BRUSH);
	dc.RoundRect(r, CPoint(S(8), S(8)));
	dc.SelectObject(oldPen);
	dc.SelectObject(oldBrush);
}


void CTimelineWnd::DrawLayer(CDC &dc)
{
	m_shownPass = CurrentPart() ? ShownPass() : 0;
	dc.FillSolidRect(Client(), Back);
	LayoutTools();
	dc.FillSolidRect(Toolbar(), Panel);
	DrawTracks(dc);
	DrawEditor(dc);
	DrawTools(dc);
	DrawEffects(dc);
	DrawOverview(dc);
}


// Такты от начала каждого паттерна, за концом песни — дальше ровно.
std::vector<CTimelineWnd::SongBar> CTimelineWnd::SongBars(double from, double to) const
{
	const double bar = BeatsPerBar();
	std::vector<SongBar> bars;
	int number = 1;
	const auto add = [&](double start, double end)
	{
		for(double b = start; b < end - 1e-6; b += bar, number++)
			if(b >= from && b <= to)
				bars.push_back({b, number});
	};
	for(const auto &block : m_blocks)
		add(block.start, block.end);
	add(m_songEnd, std::max(to, m_songEnd));
	return bars;
}


void CTimelineWnd::DrawTracks(CDC &dc)
{
	if(Full())
		return;
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const auto &data = Data();
	const CRect ruler = Ruler(), patterns = PatternTrack(), tracks = Tracks();
	const double barBeats = BeatsPerBar();
	DrawRulerBack(dc, ruler);
	DrawLoop(dc, true);

	const double from = XBeat(ruler.left) - barBeats, to = XBeat(ruler.right) + 1;
	const auto bars = SongBars(from, to);

	{
		Clip clip(dc, CRect(ruler.left, Marks().top, ruler.right, tracks.bottom));
		// Такты через один чуть светлее, дорожка выделенных сегментов — ещё немного.
		const auto shade = [&](int top, int bottom, bool chosen)
		{
			top = std::max(top, static_cast<int>(tracks.top));
			bottom = std::min(bottom, static_cast<int>(tracks.bottom));
			if(top >= bottom)
				return;
			if(chosen)
				dc.FillSolidRect(tracks.left, top, tracks.Width(), bottom - top, RGB(29, 32, 38));
			if(barBeats * m_pxPerBeat < S(16))
				return;
			for(const auto &mark : bars)
			{
				if(mark.number % 2)
					continue;
				const double next = &mark == &bars.back() ? mark.beat + barBeats : (&mark)[1].beat;
				const int left = std::max(BeatX(mark.beat), static_cast<int>(tracks.left)), right = std::min(BeatX(next), static_cast<int>(tracks.right));
				if(left < right)
					dc.FillSolidRect(left, top, right - left, bottom - top, chosen ? RGB(33, 36, 43) : RGB(26, 28, 33));
			}
		};
		shade(tracks.top, tracks.bottom, false);
		for(int t = 0; t < TrackCount(); t++)
			if(TrackSelected(t) && !data.IsHidden(t))
				shade(tracks.top + TrackTop(t) - m_scrollY, tracks.top + TrackTop(t) + TrackHeight(t) - m_scrollY, true);
		for(int t = 0, y = tracks.top - m_scrollY; t < TrackCount(); t++)
		{
			if(data.IsHidden(t))
				continue;
			y += TrackHeight(t);
			if(y > tracks.top && y <= tracks.bottom)
				dc.FillSolidRect(tracks.left, y - 1, tracks.Width(), 1, Line);
		}
		const double row = 1.0 / std::max(sndFile.m_nDefaultRowsPerBeat, ROWINDEX(1)), step = m_snap > 1 ? m_snap / Beat : row;
		if(step < 1 && step * m_pxPerBeat >= S(12))
			for(double i = std::floor(std::max(0.0, from) / step); i * step <= to; i += 1)
				dc.FillSolidRect(BeatX(i * step), patterns.top, 1, tracks.bottom - patterns.top, RGB(35, 38, 45));
		if(m_pxPerBeat >= S(7))
			for(double b = std::max(0.0, std::floor(from)); b <= to; b += 1)
				dc.FillSolidRect(BeatX(b), patterns.top, 1, tracks.bottom - patterns.top, Line);
		int lastLabel = -10000;
		for(const auto &mark : bars)
		{
			const int x = BeatX(mark.beat);
			if(barBeats * m_pxPerBeat >= 4)
			{
				dc.FillSolidRect(x, ruler.bottom, 1, tracks.bottom - ruler.bottom, Bar);
				DrawTicks(dc, ruler, x, 0);
			}
			if(x - lastLabel >= S(34))
			{
				CString text;
				text.Format(_T("%d"), mark.number);
				DrawText(dc, text, CRect(x + S(4), ruler.top, x + S(44), ruler.bottom - S(4)), Text);
				lastLabel = x;
			}
			for(int beat = 1; m_pxPerBeat >= S(5) && beat < barBeats && mark.beat + beat < (&mark == &bars.back() ? 1e18 : (&mark)[1].beat) - 1e-6; beat++)
				DrawTicks(dc, ruler, BeatX(mark.beat + beat), 1);
			// Крупно подписаны и доли.
			const double next = &mark == &bars.back() ? 1e18 : (&mark)[1].beat;
			for(int beat = 1; m_pxPerBeat >= S(60) && beat < barBeats && mark.beat + beat < next - 1e-6; beat++)
			{
				CString text;
				text.Format(_T("%d.%d"), mark.number, beat + 1);
				const int at = BeatX(mark.beat + beat);
				DrawText(dc, text, CRect(at + S(4), ruler.top, at + S(50), ruler.bottom - S(4)), Dim);
			}
		}
		// Кубики паттернов.
		for(const auto &block : Free() ? std::vector<Block>{} : m_blocks)
		{
			CRect r(BeatX(block.start) + 1, patterns.top + 2, BeatX(block.end), patterns.bottom - 2);
			if(r.right < ruler.left || r.left > ruler.right)
				continue;
			r.right = std::max(r.right, r.left + 1);
			const PATTERNINDEX pat = sndFile.Order(0)[block.order];
			const bool muted = sndFile.Order(0).IsMuted(block.order);
			const bool picked = m_orders.count(block.order) != 0;
			const COLORREF color = Mix(PatternColor(pat), Back, muted ? 28 : 70);
			CString name = PatternName(pat);
			if(muted)
				name.Insert(0, _T("\x00D7 "));
			const int title = S(14);
			RoundBox(dc, r, Mix(PatternColor(pat), Back, (muted ? 12 : 32) + (picked ? 16 : 0)), Back, S(4));
			// Ноты паттерна, цвет — канал.
			if(const auto notes = r.Height() > S(24) ? PatternNotes(pat) : std::vector<Timeline::Note>{}; !notes.empty() && r.Width() > S(6))
			{
				Clip inner(dc, CRect(std::max(r.left, ruler.left), r.top + title, std::min(r.right, ruler.right), r.bottom));
				const auto [low, high] = std::minmax_element(notes.begin(), notes.end(), [](const auto &a, const auto &b) { return a.note < b.note; });
				const int area = std::max(1, static_cast<int>(r.Height()) - title - 4), range = std::max(high->note - low->note + 1, 8);
				const int thickness = std::clamp(area / range, S(1), S(5));
				for(const auto &note : notes)
				{
					const int x0 = BeatX(block.start + note.start / Beat), x1 = BeatX(block.start + (static_cast<double>(note.start) + note.length) / Beat);
					if(x1 < ruler.left || x0 >= std::min(r.right, ruler.right))
						continue;
					const int y = r.top + title + 2 + (high->note - note.note) * (area - thickness) / std::max(range - 1, 1);
					dc.FillSolidRect(x0, y, std::max(1, x1 - x0 - 1), thickness, Mix(Color(static_cast<INSTRUMENTINDEX>(note.volume + 1)), Back, muted ? 30 : 100));
				}
			}
			{
				Clip top(dc, CRect(r.left, r.top, r.right, r.top + title));
				RoundBox(dc, r, color, Back, S(4));
			}
			if(r.Width() > S(14))
			{
				CRect label = r;
				label.bottom = r.top + title;
				label.left = std::max(label.left, ruler.left) + S(4);
				DrawName(dc, name, label, muted ? Dim : Text);
			}
			if(picked)
				Outline(dc, r);
		}
		// Дорожки свёрнутой папки видны на её строке тонкими полосками.
		for(const auto &c : data.clips)
		{
			if(!data.IsHidden(c.track))
				continue;
			const int folder = data.Folder(c.track), count = static_cast<int>(data.GroupEnd(folder)) - folder - 1, index = c.track - folder - 1;
			const int top = tracks.top + TrackTop(folder) - m_scrollY + S(3), all = TrackHeight(folder) - S(6);
			const int y = top + index * all / count, height = std::max(all / count - 1, 1);
			CRect r(BeatX(c.start / Beat), y, BeatX((static_cast<double>(c.start) + c.length) / Beat), y + height);
			if(r.IntersectRect(r, tracks))
				dc.FillSolidRect(r, Mix(ClipColor(c), Back, data.IsAudible(c.track) && !c.mute ? 60 : 24));
		}
		// Сегменты. Переезжающие между дорожками — поверх остальных.
		for(size_t k = 0; k < data.clips.size() * 2; k++)
		{
			const size_t i = k % data.clips.size();
			if((Rise(&data.clips[i]) != 0.0) != (k >= data.clips.size()))
				continue;
			const auto &c = data.clips[i];
			const auto &part = data.parts[c.part];
			CRect r = ClipRect(c);
			if(r.right < tracks.left || r.left > tracks.right || r.bottom <= tracks.top || r.top >= tracks.bottom)
				continue;
			// Стоящие вплотную сегменты разделяет просвет.
			if(r.Width() > S(8))
				r.right--;
			Clip inner(dc, CRect(std::max(r.left, tracks.left), std::max(r.top, tracks.top), r.right, std::min(r.bottom, tracks.bottom)));
			const COLORREF color = ClipColor(c);
			const bool heard = part.IsGraph() ? !data.IsMuted(c.track) : data.IsAudible(c.track), audible = heard && !c.mute, selected = m_clips.count(i) != 0;
			const COLORREF body = Mix(color, Back, audible ? (selected ? 48 : 32) : 14), head = Mix(color, Back, audible ? 72 : 26);
			RoundBox(dc, r, body, Back, S(4));
			// Волна, линия графа и ноты
			const COLORREF inside = audible ? Mix(color, RGB(255, 255, 255), 70) : Mix(color, Back, 45);
			const int title = S(14);
			if(part.IsAudio())
				DrawWave(dc, CRect(std::max(r.left, tracks.left), r.top + title + 1, std::min(r.right, tracks.right), r.bottom - 1), part, c,
					[&](int x) { return XBeat(x) * Beat - c.start; }, inside);
			if(part.IsGraph() && !part.points.empty())
			{
				const int top = r.top + title + 2, height = std::max(1, static_cast<int>(r.bottom) - 3 - top);
				int lastY = -1;
				for(int x = std::max(r.left, tracks.left); x < std::min(r.right, tracks.right); x++)
				{
					const double time = std::clamp(XBeat(x) * Beat, static_cast<double>(c.start), static_cast<double>(c.start) + c.length);
					const int y = top + static_cast<int>((1.0 - data.ClipValue(c, time)) * height);
					dc.FillSolidRect(x, y, 1, r.bottom - 1 - y, Mix(color, Back, audible ? 50 : 22));
					const int from = lastY < 0 ? y : std::min(y, lastY), to = lastY < 0 ? y : std::max(y, lastY);
					dc.FillSolidRect(x, from, 1, to - from + 2, inside);
					lastY = y;
				}
			}
			// Ноты партии — по всей высоте под заголовком.
			std::vector<Timeline::Note> patternNotes;
			if(part.IsPattern())
				patternNotes = PatternNotes(part.target.index);
			const auto &notes = part.IsPattern() ? patternNotes : part.notes;
			if(!notes.empty())
			{
				int low = NOTE_MAX, high = NOTE_MIN;
				const auto height = [&](const auto &note) -> int
				{
					if(part.drums.empty())
						return note.note;
					return NOTE_MAX - static_cast<int>(std::distance(part.drums.begin(), std::find(part.drums.begin(), part.drums.end(), part.RowOf(note))));
				};
				for(const auto &note : notes)
				{
					low = std::min<int>(low, height(note));
					high = std::max<int>(high, height(note));
				}
				const int area = std::max(1, static_cast<int>(r.Height()) - title - 4), range = std::max(high - low + 1, 8);
				const int thickness = std::clamp(area / range, 1, S(5));
				const double visibleFrom = std::max(0.0, XBeat(tracks.left) * Beat - c.start), visibleTo = std::min<double>(c.length, XBeat(tracks.right) * Beat - c.start);
				const int64 firstLoop = static_cast<int64>(std::floor((visibleFrom + c.offset) / part.length));
				for(int64 loop = firstLoop; loop * part.length - c.offset < visibleTo; loop++)
				{
					const double base = static_cast<double>(loop) * part.length - c.offset;
					// Слишком мелкие повторы сливаются — рисовать их незачем.
					if(part.length / Beat * m_pxPerBeat < 2)
						break;
					for(const auto &note : notes)
					{
						const double start = base + note.start;
						if(start < 0 || start >= c.length || note.start >= part.length)
							continue;
						const int x0 = BeatX((c.start + start) / Beat), x1 = BeatX((c.start + std::min(start + note.length, static_cast<double>(c.length))) / Beat);
						const int y = r.top + title + 2 + (high - height(note)) * (area - thickness) / std::max(range - 1, 1);
						dc.FillSolidRect(x0, y, std::max(1, x1 - x0 - 1), thickness, part.IsPattern() ? Mix(Color(static_cast<INSTRUMENTINDEX>(note.volume + 1)), Back, audible ? 100 : 35) : inside);
					}
					if(loop > firstLoop || base > 0)
						dc.FillSolidRect(BeatX((c.start + base) / Beat), r.top + title, 1, r.Height() - title, head);
				}
			}
			{
				Clip top(dc, CRect(r.left, r.top, r.right, r.top + title));
				RoundBox(dc, r, head, Back, S(4));
				// Блик по верхнему краю.
				if(r.Width() > S(8))
					dc.FillSolidRect(r.left + S(4), r.top, r.Width() - 2 * S(4), 1, Mix(head, White, audible ? 78 : 90));
			}
			const auto links = std::count_if(data.clips.begin(), data.clips.end(), [&](const auto &o) { return o.part == c.part; });
			CString name = part.name.empty() ? PartName(part) : mpt::ToCString(mpt::Charset::UTF8, part.name);
			if(part.IsAudio() && std::abs(part.pitch) >= 0.005f && (part.KeepsPitch() || !part.FitsBeats()))
				name.AppendFormat(_T("  %+g"), std::round(part.pitch * 100) / 100);
			if(part.IsReversed())
				name.Insert(0, _T("\x2190 "));
			if(c.mute)
				name.Insert(0, _T("\x00D7 "));
			if(!c.takes.empty())
				name.AppendFormat(_T("  [%d/%d]"), c.take + 1, static_cast<int>(c.takes.size()));
			if(links > 1)
				name.AppendFormat(_T("  (x%d)"), static_cast<int>(links));
			if(const float ready = part.IsAudio() ? m_doc.GetSoundFile().TimelineRenderProgress(c) : -1.0f; ready >= 0 && ready < 1)
				name.Insert(0, MPT_CFORMAT("{}%  ")(static_cast<int>(ready * 100)));
			if(r.Width() > S(26))
				DrawName(dc, name, CRect(std::max(r.left, tracks.left) + S(3), r.top, r.right, r.top + title), !audible ? Dim : Ink(head));
			DrawGroup(dc, r, c.group);
			if(selected)
				Outline(dc, r);
		}
		// Фейды сэмплов: кривая и ручки на углах у выделенных.
		for(size_t i = 0; i < data.clips.size(); i++)
		{
			const auto &c = data.clips[i];
			if(!data.parts[c.part].IsAudio())
				continue;
			const CRect r = ClipRect(c);
			if(r.right < tracks.left || r.left > tracks.right || r.bottom <= tracks.top || r.top >= tracks.bottom)
				continue;
			const auto cross = CrossfadeOf(c);
			Clip inner(dc, CRect(std::max(r.left, tracks.left), std::max(r.top, tracks.top), std::min(r.right, tracks.right), std::min(r.bottom, tracks.bottom)));
			const int low = r.bottom - S(3), height = r.Height() - S(18);
			// Линия громкости: у выделенных за неё можно тянуть.
			if(height >= S(9) && (c.volume != 1.0f || m_clips.count(i)))
			{
				const int from = std::max(BeatX((c.start + (cross.in > 0 ? cross.in : c.fadeIn)) / Beat), static_cast<int>(tracks.left));
				const int to = std::min(BeatX((static_cast<double>(c.start) + c.length - (cross.out > 0 ? cross.out : c.fadeOut)) / Beat), static_cast<int>(tracks.right));
				if(from < to)
					dc.FillSolidRect(from, LevelY(c), to - from, m_clips.count(i) ? 2 : 1, RGB(240, 210, 110));
			}
			for(const bool out : {false, true})
			{
				if((out ? cross.out : cross.in) > 0)
					continue;
				const int32 length = out ? c.fadeOut : c.fadeIn;
				const int at = BeatX((c.start + (out ? static_cast<double>(c.length) - length : length)) / Beat);
				if(length > 0 && height >= S(9))
				{
					int last = -1;
					for(int x = std::max(out ? at : static_cast<int>(r.left), static_cast<int>(tracks.left)); x < std::min(out ? static_cast<int>(r.right) : at, static_cast<int>(tracks.right)); x++)
					{
						const double t = (XBeat(x) * Beat - c.start) / length;
						const double value = Timeline::FadeCurve(out ? (c.length - (XBeat(x) * Beat - c.start)) / length : t, out ? c.outShape : c.inShape);
						const int y = low - static_cast<int>(value * c.volume * height), from = last < 0 ? y : std::min(y, last), to = last < 0 ? y : std::max(y, last);
						dc.FillSolidRect(x, from, 1, to - from + 2, Accent);
						last = y;
					}
				}
				if(m_clips.count(i) && r.Width() >= S(24))
				{
					const int x = out ? std::min<int>(at, r.right) : std::max<int>(at, r.left);
					for(int k = 0; k < S(6); k++)
						dc.FillSolidRect(length > 0 ? x - (S(6) - k) : out ? x - (S(6) - k) : x, r.top + 1 + k, length > 0 ? 2 * (S(6) - k) : S(6) - k, 1, Accent);
				}
			}
		}
		// Наложения сэмплов: обе волны и обе кривые.
		for(const auto &c : data.clips)
		{
			const auto cross = CrossfadeOf(c);
			if(cross.in <= 0)
				continue;
			const auto &from = *cross.before;
			CRect r = ClipRect(c);
			r.right = std::min(BeatX((c.start + cross.in) / Beat), static_cast<int>(tracks.right));
			CRect box(std::max(r.left, tracks.left), std::max(r.top + S(14), tracks.top), r.right, std::min(r.bottom - 1, tracks.bottom));
			if(box.left >= box.right || box.top >= box.bottom)
				continue;
			const bool audible = data.IsAudible(c.track);
			const auto &a = data.parts[from.part], &b = data.parts[c.part];
			Clip inner(dc, box);
			dc.FillSolidRect(box, Mix(ClipColor(c), Back, audible ? 24 : 12));
			const CRect wave(box.left, r.top + S(15), box.right, r.bottom - 1);
			DrawWave(dc, wave, a, from, [&](int x) { return XBeat(x) * Beat - from.start; }, Mix(ClipColor(from), Back, audible ? 60 : 30));
			DrawWave(dc, wave, b, c, [&](int x) { return XBeat(x) * Beat - c.start; }, audible ? Mix(ClipColor(c), RGB(255, 255, 255), 70) : Mix(ClipColor(c), Back, 45));
			const auto other = CrossfadeOf(from);
			for(int x = box.left; x < box.right && wave.Height() >= S(12); x++)
			{
				const double time = XBeat(x) * Beat;
				for(const float gain : {from.Gain(time, other), c.Gain(time, cross)})
					dc.FillSolidRect(x, wave.bottom - S(2) - static_cast<int>(gain * (wave.Height() - S(3))), 1, 2, RGB(240, 210, 110));
			}
		}
		// Конец песни: дальше сегменты не звучат.
		const int end = BeatX(m_songEnd);
		if(end < ruler.right)
		{
			Shade(dc, CRect(std::max<int>(end, ruler.left), patterns.top, ruler.right, tracks.bottom), 120);
			dc.FillSolidRect(end, ruler.top, 2, tracks.bottom - ruler.top, RGB(214, 96, 84));
			dc.FillSolidRect(EndFlag(), RGB(214, 96, 84));
			DrawName(dc, EndText(), EndFlag(), RGB(20, 12, 12), DT_CENTER);
		}
		if(m_loopTo > 0 || (Free() && m_loopTo >= 0))
		{
			const int x = BeatX(m_loopTo);
			for(int i = 0; i < S(8); i++)
				dc.FillSolidRect(x + i, ruler.bottom - S(1) - (S(8) - i), 1, S(8) - i, RGB(214, 96, 84));
			dc.FillSolidRect(x, ruler.top + S(4), 2, ruler.Height() - S(4), RGB(214, 96, 84));
		}
		DrawLoop(dc, false);
		DrawMarks(dc);
	}

	DrawScroll(dc, false);
	DrawHeaders(dc);
	dc.FillSolidRect(Splitter(), RGB(52, 57, 67));
}


// Деления растут от нижнего края линейки: такт, доля, шаг сетки.
void CTimelineWnd::DrawTicks(CDC &dc, const CRect &ruler, int x, int level) const
{
	const int height = level == 0 ? ruler.Height() : S(level == 1 ? 7 : 4);
	dc.FillSolidRect(x, ruler.bottom - height, 1, height, level == 0 ? RGB(150, 157, 171) : level == 1 ? RGB(118, 125, 139) : RGB(82, 88, 101));
}


// Сетка редактора: шаг, доли, такты и конец партии.
void CTimelineWnd::DrawTimeGrid(CDC &dc, const CRect &area, int bottom)
{
	const CRect ruler = NoteRuler();
	const int end = NoteX(IsAudio() ? Data().clips[m_current].length : CurrentPart()->length);
	const double from = std::max(0.0, XNote(area.left)), to = XNote(area.right);
	const double barTicks = BeatsPerBar() * Beat;
	DrawRulerBack(dc, ruler);
	const int32 step = m_snap == 0 ? std::max(int32(1), Timeline::TicksPerBeat / static_cast<int32>(std::max(m_doc.GetSoundFile().m_nDefaultRowsPerBeat, ROWINDEX(1)))) : (m_snap == 1 ? Timeline::TicksPerBeat : m_snap);
	if(step / Beat * m_notePxPerBeat >= S(5))
		for(double t = std::floor(from / step) * step; t <= to; t += step)
		{
			dc.FillSolidRect(NoteX(t), area.top, 1, area.Height(), Line);
			DrawTicks(dc, ruler, NoteX(t), 2);
		}
	if(m_notePxPerBeat >= S(5))
		for(double t = std::floor(from / Beat) * Beat; t <= to; t += Beat)
		{
			dc.FillSolidRect(NoteX(t), area.top, 1, area.Height(), RGB(56, 61, 71));
			DrawTicks(dc, ruler, NoteX(t), 1);
		}
	// Номера тактов — как на линейке песни.
	int lastLabel = -10000;
	const double origin = PassStart(ShownPass());
	for(const auto &mark : SongBars((origin + from - barTicks) / Beat, (origin + to) / Beat))
	{
		const int x = NoteX(mark.beat * Beat - origin);
		dc.FillSolidRect(x, ruler.bottom, 1, bottom - ruler.bottom, Bar);
		DrawTicks(dc, ruler, x, 0);
		if(x - lastLabel >= S(34))
		{
			CString text;
			text.Format(_T("%d"), mark.number);
			DrawText(dc, text, CRect(x + S(4), ruler.top, x + S(44), ruler.bottom - S(4)), Text);
			lastLabel = x;
		}
		// Крупно подписаны и доли.
		for(int beat = 1; m_notePxPerBeat >= S(60) && beat < BeatsPerBar(); beat++)
		{
			CString text;
			text.Format(_T("%d.%d"), mark.number, beat + 1);
			const int at = NoteX((mark.beat + beat) * Beat - origin);
			DrawText(dc, text, CRect(at + S(4), ruler.top, at + S(50), ruler.bottom - S(4)), Dim);
		}
	}
	Shade(dc, CRect(std::max<int>(end, area.left), area.top, area.right, bottom), 120);
	dc.FillSolidRect(end, ruler.top, 2, bottom - ruler.top, RGB(214, 96, 84));
}


void CTimelineWnd::DrawEditor(CDC &dc)
{
	const CRect bar = EditorBar();
	if(!HasEditor())
		return;
	dc.FillSolidRect(bar, Panel);
	const auto *part = CurrentPart();
	if(!part)
	{
		DrawText(dc, _T("Select a segment to edit it"), CRect(bar.left, bar.bottom, Client().right, Client().bottom), Dim, DT_CENTER);
		return;
	}
	if(part->IsGraph())
		return DrawGraph(dc);
	if(part->IsAudio())
		return DrawAudio(dc);
	if(part->IsPattern())
		return DrawPattern(dc);
	DrawNotes(dc);
}


////////////////////////////////////////////////////////////////////////////////
// Мышь

void CTimelineWnd::OnSize(UINT type, int cx, int cy)
{
	CWnd::OnSize(type, cx, cy);
	if(m_noteScrollY < 0 && cy > 0)
		ScrollToNotes();
	if(m_fitEditor)
		FitEditor();
	UpdateScrollBar();
	PlaceEffects();
	Redraw();
}


void CTimelineWnd::OnMouseHWheel(UINT, short delta, CPoint point)
{
	ScreenToClient(&point);
	const int step = MulDiv(delta, S(80), WHEEL_DELTA);
	Glide([&]
	{
		if(CurrentPart() && NoteRuler().bottom > NoteRuler().top && point.y >= Splitter().bottom && point.y < Client().bottom)
			m_noteScrollX = std::max(0, m_noteScrollX + step), m_followNotes = false;
		else
			m_scrollX += step, m_follow = false;
		ClampScroll();
	});
}


BOOL CTimelineWnd::OnMouseWheel(UINT flags, short delta, CPoint point)
{
	ScreenToClient(&point);
	FinishRename(true);
	Glide([&] { HandleWheel(flags, delta, point); });
	return TRUE;
}


void CTimelineWnd::HandleWheel(UINT flags, short delta, CPoint point)
{
	const bool overview = Overview().PtInRect(point), editor = point.y >= Splitter().bottom && !overview;
	const double steps = delta * Wheel::TimelineSpeed() / WHEEL_DELTA;
	if(WheelFader(point, flags, delta))
		return;
	m_wheelScrolled = ::GetTickCount64();
	if(overview)
	{
		m_scrollX -= static_cast<int>(steps * S(80));
		m_follow = false;
		ClampScroll();
		return;
	}
	if(const auto *tool = ToolAt(point); tool && tool->id == ToolTempo)
	{
		SetTempo(m_doc.GetSoundFile().Order(0).GetDefaultTempo().ToDouble() + (delta > 0 ? 1 : -1));
		return;
	}
	if(IsAudio() && (!CurrentPart()->FitsBeats() || CurrentPart()->KeepsPitch()) && PitchButton().PtInRect(point) && m_drag == Drag::None)
	{
		SetPitch(CurrentPart()->pitch + (delta > 0 ? 1 : -1));
		return;
	}
	const bool rulers = Ruler().PtInRect(point) || Marks().PtInRect(point) || NoteRuler().PtInRect(point);
	const auto place = editor ? Wheel::Place::Notes : Wheel::Place::Tracks;
	auto action = Wheel::Get(place, flags);
	using Do = Wheel::Action;
	if(action == Do::Nothing)
		return;
	// Над названиями дорожек и клавишами масштабировать нечего, там масштаб
	// заменяет прокрутка; над линейками, наоборот, нечего прокручивать.
	const bool names = point.x < (editor ? NoteRuler().left : Ruler().left);
	if(rulers)
		action = Do::Zoom;
	else if(names && (action == Do::Zoom || action == Do::Transpose))
		action = Do::Vertical;
	else if(action == Do::Transpose && !CanTranspose(editor))
	{
		action = Wheel::Get(place, Wheel::Ctrl);  // двигать нечего
		if(action == Do::Transpose)
			action = Do::Vertical;
	} else if(action == Do::Item && (names || !CanTranspose(true)))
		action = Do::Horizontal;
	// Значения того, что открыто в полосе: выбранных точек графа или выделенных нот; менять нечего — высота клавиш.
	if(action == Do::Value && (names || (IsLaneGraph() ? !LaneSelected() : !CanTranspose(true))))
		action = Do::Height;
	if(action == Do::Vertical && editor && !HasRows())
		action = Do::Zoom;
	if(OverStrip(point) && (action == Do::Height || action == Do::Vertical))
	{
		if(action == Do::Height)
			m_drumHeight = std::clamp(steps > 0 ? std::max(m_drumHeight * std::pow(1.2, steps), m_drumHeight + 1) : std::min(m_drumHeight * std::pow(1.2, steps), m_drumHeight - 1), 10.0, 60.0);
		else
			m_stripScroll -= static_cast<int>(steps * StripRow());
		UpdateStrip();
		ClampScroll();
		return;
	}
	if(action == Do::Height)
		return ZoomHeight(editor, point.y, steps);
	m_followNotes &= !editor;
	// Высота выделенных нот или сегментов, инструмент выделенных нот.
	if((action == Do::Transpose && CanTranspose(editor)) || action == Do::Item || action == Do::Value)
	{
		if(m_drag != Drag::None)
			return;
		if((m_pitchWheel > 0) != (delta > 0))
			m_pitchWheel = 0;
		m_pitchWheel += delta;
		if(const int clicks = m_pitchWheel / WHEEL_DELTA; clicks)
		{
			m_pitchWheel -= clicks * WHEEL_DELTA;
			if(action == Do::Item)
				StepInstrument(-clicks);
			else if(action == Do::Value)
				StepValue(clicks);
			else
				Transpose(clicks * 100, editor);
		}
		return;
	}
	if(action == Do::Zoom)
		return ZoomTime(editor, std::max<int>(point.x, editor ? NoteRuler().left : Ruler().left), steps);
	if(action == Do::Horizontal)
	{
		if(editor)
			m_noteScrollX = std::max(0, m_noteScrollX - static_cast<int>(steps * S(80)));
		else
			m_scrollX -= static_cast<int>(steps * S(80)), m_follow = false;
	} else if(action != Do::Vertical)
	{
		return;
	} else if(editor)
	{
		m_noteScrollY -= static_cast<int>(steps * KeyHeight() * 3);
	} else
	{
		m_scrollY -= static_cast<int>(steps * TrackHeight());
	}
	// Glide restores the visible position and invalidates the editor on its first moving frame.
	if(editor && action == Do::Horizontal && m_glideDepth)
		return ClampView();
	ClampScroll();
}


void CTimelineWnd::ClampScroll()
{
	ClampView();
	Redraw();
}


void CTimelineWnd::ClampView()
{
	m_scrollY = std::clamp(m_scrollY, 0, std::max(0, TracksHeight() - static_cast<int>(Tracks().Height())));
	m_noteScrollY = std::clamp(m_noteScrollY, 0, MaxNoteScroll());
	PlaceEffects();
	UpdateScrollBar();
}


// Место под мышью остаётся на месте.
void CTimelineWnd::ZoomTime(bool editor, int x, double steps)
{
	if(editor)
	{
		const double at = XNote(x) / Beat;
		m_notePxPerBeat = std::clamp(m_notePxPerBeat * std::pow(1.25, steps), 4.0, ClosestZoom);
		m_noteScrollX = static_cast<int>(std::clamp(at * m_notePxPerBeat - (x - NoteRuler().left), 0.0, 1e8));
	} else
	{
		const double at = XBeat(x);
		m_pxPerBeat = std::clamp(m_pxPerBeat * std::pow(1.25, steps), std::min(FarthestZoom(), m_pxPerBeat), ClosestZoom);
		m_scrollX = static_cast<int>(std::clamp(at * m_pxPerBeat - (x - Ruler().left), 0.0, 1e8));
	}
	ClampScroll();
}


void CTimelineWnd::ZoomHeight(bool editor, int y, double steps)
{
	if(editor && !HasRows())
		return;
	double &height = !editor ? m_trackHeight : IsDrums() ? m_drumHeight : m_keyHeight;
	const int top = editor ? NoteArea().top : Tracks().top;
	int &scroll = editor ? m_noteScrollY : m_scrollY;
	const double low = !editor ? 22 : IsDrums() ? 10 : 4, high = !editor ? 300 : IsDrums() ? 60 : 40;
	const double at = static_cast<double>(y - top + scroll) / (editor ? KeyHeight() : TrackHeight());
	// Хотя бы на точку за щелчок, иначе мелкие строки застрянут.
	const double wanted = height * std::pow(1.2, steps);
	height = std::clamp(steps > 0 ? std::max(wanted, height + 1) : std::min(wanted, height - 1), low, high);
	scroll = static_cast<int>(std::lround(at * (editor ? KeyHeight() : TrackHeight()))) - (y - top);
	ClampScroll();
}


bool CTimelineWnd::OverEditor() const
{
	CPoint point;
	::GetCursorPos(&point);
	ScreenToClient(&point);
	return CurrentPart() && point.y >= Splitter().bottom && point.y < Client().bottom;
}


void CTimelineWnd::OnLButtonDown(UINT flags, CPoint point)
{
	m_gliding = false;  // щелчок — туда, что на экране
	SetFocus();
	m_transposed = m_stepped = m_valued = 0;
	// Кнопку уже нажали: подсказка у неё больше не нужна, пока мышь не уйдёт.
	m_hoverSince = uint64(1) << 62;
	m_tip = 0;
	if(m_drag != Drag::None)
		return;
	if(m_effectsTrack >= 0)
	{
		// Щелчок мимо списка эффектов закрывает его; по кнопке FX — переключает.
		if(EffectsNote().PtInRect(point))
		{
			if(m_effectsMove)
				PluginChain::MoveAfterInstruments(m_doc, m_effectsTrack);
			return;
		}
		int row;
		if(TrackHit(point, row) != TrackPart::Effects)
			CloseEffects();
	}
	if(Overview().PtInRect(point))
		return ClickOverview(point);
	if(ClickZoom(point) || OverviewRow().PtInRect(point))
		return;
	const bool ctrl = (flags & MK_CONTROL) != 0, shift = (flags & MK_SHIFT) != 0;
	if(ClickTool(point))
		return;
	if(Splitter().PtInRect(point))
		return StartDrag(Drag::Split, point);
	for(const bool notes : {false, true})
	{
		if(!ScrollRail(notes).PtInRect(point))
			continue;
		m_scrollNotes = notes;
		int &scroll = notes ? m_noteScrollY : m_scrollY;
		// Мимо ползунка — он встаёт под мышь.
		if(const CRect thumb = ScrollThumb(notes), rail = ScrollRail(notes); !thumb.PtInRect(point))
		{
			const int all = notes ? MaxNoteScroll() : TracksHeight() - rail.Height();
			scroll = MulDiv(point.y - rail.top - thumb.Height() / 2, all, std::max<int>(1, rail.Height() - thumb.Height()));
			ClampScroll();
		}
		m_panY = scroll;
		return StartDrag(Drag::Scroll, point);
	}
	if(Ruler().PtInRect(point) || Marks().PtInRect(point))
		return ClickRuler(point);
	if(PatternTrack().PtInRect(point))
	{
		return ClickPatterns(point, ctrl, shift);
	}
	if(PatternMute().PtInRect(point))
		return MuteBlocks(AllBlocks());
	m_orders.clear();
	const CRect tracks = Tracks();
	if(const int edge = TrackEdgeAt(point); edge >= 0)
	{
		CloseEffects();
		m_dragFromTrack = edge;
		m_panY = TrackHeight(edge);
		return StartDrag(Drag::TrackHeight, point);
	}
	if(int track; point.y >= tracks.top && point.y < tracks.bottom && point.x < tracks.left)
	{
		const TrackPart part = TrackHit(point, track);
		if(part == TrackPart::None)
			return;
		if(part == TrackPart::Effects)
			return ToggleEffects(track);
		if(part == TrackPart::Fold)
			return FoldTrack(track);
		m_dragFromTrack = m_dragTrack = m_dragAt = track;
		if(part == TrackPart::Volume || part == TrackPart::Level || part == TrackPart::Pan)
		{
			if(!EnsureFormat())
				return;
			return GrabFader(point, part == TrackPart::Pan, part != TrackPart::Level);
		}
		if(part == TrackPart::Name)
			return StartDrag(Drag::TrackMove, point);
		if(ctrl && part == TrackPart::Solo)
			return SoloOnly(track);
		return GrabFlag(point, track, part);
	}
	if(tracks.PtInRect(point))
	{
		ClearSelection();
		const int index = ClipAt(point);
		if(index < 0)
		{
			if(!ctrl && !shift)
				m_clips.clear();
			StartDrag(Drag::ClipSelect, point);
			return Redraw();
		}
		const bool wasSelected = m_clips.count(index) != 0;
		const CRect r = ClipRect(Data().clips[index]);
		const int edge = std::min(S(6), static_cast<int>(r.Width()) / 4);
		const bool left = point.x < r.left + edge, right = point.x >= r.right - edge;
		const auto &grabbed = Data().parts[Data().clips[index].part];
		if((ctrl != shift) && (left || right) && (ctrl ? !grabbed.IsPattern() : grabbed.IsAudio()))
		{
			SelectClip(index);
			m_stretchLeft = left;
			StartDrag(Drag::ClipStretch, point);
			return Redraw();
		}
		if(const Drag fade = !ctrl && !shift ? ClipFadeAt(index, point) : Drag::None; fade != Drag::None)
		{
			SelectClip(index);
			StartDrag(fade, point);
			return Redraw();
		}
		if(shift)
		{
			const uint16 group = Data().clips[index].group;
			for(size_t i = 0; i < Data().clips.size(); i++)
			{
				if(i != static_cast<size_t>(index) && (!group || Data().clips[i].group != group))
					continue;
				if(wasSelected)
					m_clips.erase(i);
				else
					m_clips.insert(i);
			}
			return Redraw();
		}
		if(!wasSelected)
		{
			SelectClip(index);
			SelectGroups();
		} else if(m_current != index)
		{
			const auto keep = m_clips;
			SelectClip(index);
			m_clips = keep;
		}
		if(const Drag level = !ctrl && !left && !right ? ClipLevelAt(index, point) : Drag::None; wasSelected && level != Drag::None)
		{
			StartDrag(level, point);
			return Redraw();
		}
		if(Key(VK_MENU) && !ctrl && !left && !right)
		{
			StartDrag(Drag::ClipSlip, point);
			return Redraw();
		}
		m_dragCopy = ctrl;
		StartDrag(!ctrl && right ? Drag::ClipRight : !ctrl && left ? Drag::ClipLeft : Drag::ClipMove, point);
		if(m_drag != Drag::ClipMove)
			LimitToEdge(index, m_drag == Drag::ClipLeft);
		return Redraw();
	}
	const auto *part = CurrentPart();
	if(!part)
		return;
	if(PartEndAt(point))
		return StartDrag(Drag::PartEnd, point);
	if(NoteRuler().PtInRect(point))
	{
		m_seekPass = ShownPass();
		m_followNotes = true;
		StartDrag(Drag::SeekNote, point);
		return SeekNote(point.x, false);
	}
	if(part->IsGraph())
	{
		if(InstrumentButton().PtInRect(point))
			return ChangeTarget();
		if(HoldButton().PtInRect(point))
			return ToggleHold();
		if(SmoothButton().PtInRect(point))
			return ToggleSmooth();
		if(DrawButton().PtInRect(point))
		{
			m_drawMode = !m_drawMode;
			return Redraw();
		}
		if(part->target.type == Timeline::TargetType::Tempo && RangeButton().PtInRect(point))
			return EditRange();
		if(!GraphArea().PtInRect(point))
			return;
		return ClickGraph(point, ctrl, shift);
	}
	if(part->IsAudio())
	{
		if(InstrumentButton().PtInRect(point))
			return SampleMenu();
		if(FitButton().PtInRect(point))
			return EditFit();
		if(PitchButton().PtInRect(point))
			return EditPitch();
		if(KeepButton().PtInRect(point))
			return ToggleKeep();
		if(MethodButton().PtInRect(point))
			return MethodMenu();
		if(SpeedButton().PtInRect(point))
			return EditSpeed();
		if(LevelButton().PtInRect(point))
			return EditLevel();
		if(const Drag drag = AudioDragAt(point); drag != Drag::None)
			StartDrag(drag, point);
		return;
	}
	if(part->IsPattern())
	{
		if(InstrumentButton().PtInRect(point))
			PatternListMenu();
		else if(PatternButton().PtInRect(point))
			EditPattern(*part);
		return;
	}
	if(InstrumentButton().PtInRect(point))
		return InstrumentMenu();
	const CRect area = NoteArea();
	for(const bool above : {true, false})
	{
		int row = 0;
		if(!AwayArrow(above, &row).PtInRect(point))
			continue;
		// Ближайшая нота оказывается в трёх строках от края
		const int y = row * KeyHeight();
		m_noteScrollY = std::clamp(above ? y - 3 * KeyHeight() : y + 4 * KeyHeight() - static_cast<int>(area.Height()), 0, MaxNoteScroll());
		return Redraw();
	}
	if(point.x < area.left && point.y >= area.top && point.y < area.bottom)
	{
		if(IsDrums() && point.y >= RowY(RowCount()))
		{
			if(point.y >= RowY(RowCount() + 1))
				return;
			if(const int id = ChooseInstrument(ScreenPos(CPoint(EditorLeft(), RowY(RowCount() + 1))), 0); id)
				AddDrums(static_cast<INSTRUMENTINDEX>(id));
			return;
		}
		if(ctrl || shift)
			SelectRow(RowAt(point.y), shift);
		StartDrag(Drag::Keys, point);
		PreviewRow(RowAt(point.y));
		return Redraw();
	}
	if(LaneSplitter().PtInRect(point))
		return StartDrag(Drag::LaneSplit, point);
	if(const CRect lane = VolumeArea(); point.x >= EditorLeft() && point.x < lane.left && point.y >= lane.top)
	{
		if(LaneBarsButton().PtInRect(point))
			return ToggleBars();
		if(!LaneDrawButton().PtInRect(point))
			return LaneMenu();
		m_drawMode = !m_drawMode;
		return Redraw();
	}
	const int stripRow = OverStrip(point) ? StripRowAt(point.y) : -1;
	if(OverStrip(point) && point.x < area.left)
	{
		if(stripRow < 0)
			return;
		StartDrag(Drag::StripName, point);
		PlayStripRow(stripRow);
		return Redraw();
	}
	const bool hits = stripRow >= 0;
	if(VolumeArea().PtInRect(point))
	{
		if(IsLaneGraph())
			return ClickLane(flags, point, false);
		if(IsLaneBars())
			return ClickBars(point, false, shift);
		m_laneLine = shift;
		StartDrag(Drag::Volume, point);
		return OnMouseMove(flags, point);
	}
	if(!hits && !area.PtInRect(point))
		return;
	m_lanePoints.clear();
	const int index = NoteAt(point);
	if(const Side side = hits || shift || ctrl || Key(VK_MENU) ? Side::None : NoteGripAt(point); side != Side::None)
	{
		if(!EnsureFormat())
			return;
		m_scaleSide = side;
		StartDrag(Drag::NoteScale, point);
		return Redraw();
	}
	if(PitchMode() && !hits && !shift && ClickBendPen(point, ctrl))
		return;
	if(PitchMode() && !hits ? ctrl : shift || (ctrl && index < 0))
	{
		// Shift добавляет к выделенному: рамкой или по одной ноте, вторым щелчком — убирает. Ctrl — выделяет заново.
		if(!shift)
			ClearSelection();
		m_noteWasThere = true;
		StartDrag(Drag::NoteSelect, point);
		if(shift && index >= 0)
			ToggleNote(part->notes[index]);
		return Redraw();
	}
	if(Key(VK_MENU) && !ctrl && !hits && !IsDrums() && !PitchMode())
		return EnsureFormat() ? StartPaint(point) : void();
	if(PitchMode() && !hits)
	{
		if(BendClickAt(point, shift))
			return;
		const auto [note, bend] = BendPointAt(point);
		m_bendPoint = bend;
		m_bendNote = note >= 0 ? note : BendNoteAt(point);
		if(m_bendNote < 0 || !EnsureFormat())
			return;
		m_notes.assign(1, part->notes[m_bendNote]);
		StartDrag(Drag::Bend, point);
		return DragBend(point);
	}
	if(index >= 0)
	{
		const auto note = part->notes[index];
		m_notesHeld = m_notes;
		if(!NoteSelected(note))
			m_notes.assign(1, note);
		m_newLength = note.length;
		m_newVolume = note.volume;
		m_dragNote = note;
		m_noteWasThere = true;
		const CRect r = NoteRect(note);
		m_dragCopy = ctrl;
		StartDrag(!ctrl && point.x >= r.right - std::min(S(7), static_cast<int>(r.Width()) / 3) ? Drag::NoteRight : Drag::NoteMove, point);
	} else
	{
		if(!EnsureFormat() || (IsDrums() && point.y >= RowY(RowCount())))
			return;
		Timeline::Note note;
		const int32 snap = Snap();
		note.start = std::max(0, static_cast<int32>(std::floor(XNote(point.x) / snap)) * snap);
		note.length = m_newLength > 0 ? m_newLength : std::max(snap, Timeline::TicksPerBeat / 4);
		if(hits)
			part->SetRow(note, m_strip[stripRow]);
		else
			SetRow(note, RowAt(point.y));
		if(!hits && KeepsScale())
			note.note = static_cast<uint8>(FitScale(note.note));
		note.volume = m_newVolume;
		note.slide = IsDrums() || hits ? Timeline::Slide::None : m_newSlide;
		const INSTRUMENTINDEX pen = PenInstrument();
		if(!IsDrums() && !hits && part->instrument && pen != part->instrument)
			note.instrument = pen;
		const uint16 p = Data().clips[m_current].part;
		ClearSelection();
		m_dragCopy = false;
		m_noteWasThere = false;
		StartDrag(Drag::NoteMove, point);
		const auto original = m_before;
		Live([&](Timeline::Data &data)
		{
			if(!data.parts[p].instrument)
				data.parts[p].instrument = pen;
			data.parts[p].notes.push_back(note);
			GrowPart(data, p, Round(BeatsPerBar() * Beat, 1));
		});
		// Отмена вернёт к виду без ноты, а перетаскивание идёт уже с ней.
		m_undo.push_back(original);
		if(m_undo.size() > MaxUndo)
			m_undo.erase(m_undo.begin());
		m_redo.clear();
		m_doc.SetModified();
		m_before = Data();
		m_notes.assign(1, note);
		m_notesBefore = m_notes;
		m_dragNote = note;
	}
	Preview(m_dragNote.note);
	Redraw();
}


// Чёрточка на линейке там, где мышь.
void CTimelineWnd::MarkMouse(CPoint point)
{
	const CRect ruler = Ruler(), notes = NoteRuler();
	int x = -1, editor = 0;
	if(!Full() && point.x >= ruler.left && point.x < ruler.right && point.y >= ruler.top && point.y < Tracks().bottom)
		x = point.x;
	else if(CurrentPart() && point.x >= notes.left && point.x < notes.right && point.y >= notes.top && point.y < Client().bottom)
		x = point.x, editor = 1;
	if(x == m_mouseMark && editor == m_mouseEditor)
		return;
	for(int i = 0; i < 2; i++)
	{
		const CRect &r = m_mouseEditor ? notes : ruler;
		if(m_mouseMark >= 0)
			InvalidateRect(CRect(m_mouseMark - S(5), r.top, m_mouseMark + S(5) + 1, r.bottom), FALSE);
		m_mouseMark = x;
		m_mouseEditor = editor;
	}
	if(x >= 0)
	{
		TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, m_hWnd, 0};
		::TrackMouseEvent(&track);
	}
}


void CTimelineWnd::OnMouseLeave()
{
	if(m_drag == Drag::None)
		MarkMouse(CPoint(-1, -1));
	CWnd::OnMouseLeave();
}


void CTimelineWnd::OnMouseMove(UINT, CPoint point)
{
	if(const CRect area = NoteArea(); true)
	{
		const int row = IsNotes() && !IsDrums() && point.x >= EditorLeft() && point.x < area.right && point.y >= area.top && point.y < area.bottom ? RowAt(point.y) : -1;
		if(std::exchange(m_hoverRow, row) != row)
			InvalidateRect(CRect(EditorLeft(), area.top, area.left, area.bottom), FALSE);
	}
	MarkMouse(point);
	m_mouse = point;
	if(m_drag == Drag::None)
	{
		if(const int bar = IsLaneBars() && VolumeArea().PtInRect(point) ? BarAt(Bars(), point.x) : -1; std::exchange(m_barHot, bar) != bar)
			Redraw();
		const auto *tool = ToolAt(point);
		int track = -1;
		const TrackPart part = TrackHit(point, track);
		const int fader = part == TrackPart::Volume || part == TrackPart::Level ? static_cast<int>(ToolVolume) : part == TrackPart::Pan ? static_cast<int>(ToolPan) : ZoomRect(-1).PtInRect(point) || ZoomRect(0).PtInRect(point) || ZoomRect(1).PtInRect(point) ? static_cast<int>(ToolZoom) : 0;
		if(fader != ToolVolume && fader != ToolPan)
			track = -1;
		if(const int hover = fader ? fader : tool ? tool->id : Overview().PtInRect(point) ? static_cast<int>(ToolOverview) : PatternTrack().PtInRect(point) && CanSelectBlocks() ? static_cast<int>(ToolStrip) : Marks().PtInRect(point) ? static_cast<int>(ToolMarks) : CanLoop() && Ruler().PtInRect(point) ? static_cast<int>(ToolRuler) : CurrentPart() && NoteRuler().PtInRect(point) ? static_cast<int>(ToolNoteRuler) : 0; hover != m_hover || track != m_hoverTrack)
		{
			m_hover = hover;
			m_hoverTrack = track;
			m_hoverSince = ::GetTickCount64();
			m_tip = 0;
			Redraw();
		}
		return;
	}
	m_dragTo = point;
	const LaneScope lane(*this, m_laneDrag);
	const int32 bar = Round(BeatsPerBar() * Beat, 1);
	const auto currentPart = [&](Timeline::Data &data) -> uint16 { return data.clips[m_currentBefore].part; };
	switch(m_drag)
	{
	case Drag::Pan:
		m_scrollX = m_panX - (point.x - m_dragFrom.x);
		m_scrollY = std::clamp(m_panY - static_cast<int>(point.y - m_dragFrom.y), 0, std::max(0, TracksHeight() - static_cast<int>(Tracks().Height())));
		PlaceEffects();
		UpdateScrollBar();
		Redraw();
		break;
	case Drag::PanEditor:
		m_noteScrollX = std::max(0, m_panX - static_cast<int>(point.x - m_dragFrom.x));
		m_followNotes = false;
		m_noteScrollY = std::clamp(m_panY - static_cast<int>(point.y - m_dragFrom.y), 0, MaxNoteScroll());
		Redraw();
		break;
	case Drag::Overview:
	case Drag::OverviewFrom:
	case Drag::OverviewTo:
		DragOverview(point);
		break;
	case Drag::Zoom:
		DragZoom(point);
		break;
	case Drag::TrackHeight:
		SetTrackHeight(m_dragFromTrack, 100.0 * std::max<int>(m_panY + point.y - m_dragFrom.y, 1) / TrackHeight());
		break;
	case Drag::Split:
		// У самого низа редактор прячется, оттуда же его вытягивают обратно.
		ShowEditor(point.y < Client().bottom - S(95));
		if(m_editor)
			m_split = std::max<int>(0, point.y);
		Redraw();
		break;
	case Drag::Seek:
		SeekTo(CursorBeat(point.x), false);
		break;
	case Drag::SeekNote:
		SeekNote(point.x, false);
		break;
	case Drag::PartEnd:
		if(m_currentBefore >= 0 && m_currentBefore < static_cast<int>(m_before.clips.size()))
		{
			const uint16 index = m_before.clips[m_currentBefore].part;
			const int32 was = m_before.parts[index].length, snap = Snap(), low = ShortestPart(m_before, index);
			const int moved = point.x - m_dragFrom.x;
			int32 length = std::abs(moved) < S(3) ? was : std::max(Round(was + moved / m_notePxPerBeat * Beat, snap), (low + snap - 1) / snap * snap);
			if(moved < 0)
				length = std::min(length, was);
			Live([&](Timeline::Data &data) { ResizePart(data, index, length); });
		}
		break;
	case Drag::Scroll:
		DragScroll(point);
		break;
	case Drag::LoopNew:
	case Drag::LoopFrom:
	case Drag::LoopTo:
	case Drag::LoopMove:
		DragLoop(point);
		break;
	case Drag::MarkMove:
		DragMark(point);
		break;
	case Drag::Block:
		Invalidate(FALSE);
		break;
	case Drag::Palette:
		Invalidate(FALSE);
		break;
	case Drag::TrackVolume:
	case Drag::TrackPan:
		DragTrackValue(point);
		break;
	case Drag::TrackFlag:
		DragFlag(point);
		break;
	case Drag::TrackMove:
		DragTrackMove(point);
		break;
	case Drag::SongEnd:
	case Drag::SongLoop:
		DragMarker(point);
		break;
	case Drag::Bend:
		DragBend(point);
		break;
	case Drag::BendErase:
		EraseBend(point);
		break;
	case Drag::LaneReset:
		DragLane(point);
		break;
	case Drag::Bars:
	case Drag::BarsReset:
		DragBars(point);
		break;
	case Drag::LaneSplit:
		m_laneHeight = std::clamp(static_cast<int>(Client().bottom - point.y) * 100 / std::max(1, S(100)), 24, 2000);
		Redraw();
		break;
	case Drag::ClipSelect:
		{
			CRect box(m_dragFrom, point);
			box.NormalizeRect();
			box.right++;
			box.bottom++;
			m_clips = m_clipsBefore;
			for(size_t i = 0; i < Data().clips.size(); i++)
				if(CRect common; common.IntersectRect(box, ClipRect(Data().clips[i])))
					m_clips.insert(i);
			SelectGroups();
			Redraw();
		}
		break;
	case Drag::ClipStretch:
		{
			// Край с Ctrl: то же самое за другое время, у записи высота прежняя. Другой край стоит.
			const auto &before = m_before.clips[m_currentBefore];
			const double moved = (point.x - m_dragFrom.x) / m_pxPerBeat * Beat;
			const int32 snap = SnapClip(), end = before.start + before.length, least = std::min(before.length, snap);
			int32 length = before.length;
			std::set<size_t> own{static_cast<size_t>(m_currentBefore)};
			if(m_ripple && !m_stretchLeft)
				own.merge(Followers(own));
			if(std::abs(point.x - m_dragFrom.x) >= S(3))
				length = m_stretchLeft ? end - std::clamp(before.start + SnapShift(moved, {before.start}, snap, {static_cast<size_t>(m_currentBefore)}), int32(0), end - least) : std::max(end + SnapShift(moved, {end}, snap, own) - before.start, least);
			Live([&](Timeline::Data &data)
			{
				if(length == before.length)
					return;
				StretchClip(data, m_currentBefore, static_cast<double>(length) / before.length);
				auto &clip = data.clips[m_currentBefore];
				if(std::abs(clip.length - length) <= snap)
					clip.length = length;
				if(m_stretchLeft)
				{
					// Предел скорости мог оставить сегмент длиннее, чем есть места слева.
					clip.length = std::min(clip.length, end);
					clip.start = end - clip.length;
				} else if(m_ripple)
				{
					Ripple(data, {static_cast<size_t>(m_currentBefore)}, false);
				}
			});
		}
		break;
	case Drag::ClipSlip:
		SlipClips(point);
		break;
	case Drag::ClipLevel:
		DragLevel(point);
		break;
	case Drag::ClipFadeIn:
	case Drag::ClipFadeOut:
		{
			const auto &before = m_before.clips[m_currentBefore];
			const bool in = m_drag == Drag::ClipFadeIn;
			const double was = in ? before.fadeIn : static_cast<double>(before.length) - before.fadeOut;
			const int32 at = std::abs(point.x - m_dragFrom.x) < S(3) ? static_cast<int32>(was) : std::clamp(Round(was + (point.x - m_dragFrom.x) / m_pxPerBeat * Beat, Snap()), int32(0), before.length);
			Live([&](Timeline::Data &data)
			{
				auto &clip = data.clips[m_currentBefore];
				if(in)
					clip.fadeIn = std::min(at, clip.length - clip.fadeOut);
				else
					clip.fadeOut = std::min(clip.length - at, clip.length - clip.fadeIn);
			});
		}
		break;
	case Drag::ClipMove:
	case Drag::ClipRight:
	case Drag::ClipLeft:
		{
			if(m_clipsBefore.empty() || m_currentBefore < 0)
				break;
			const auto &grabbed = m_before.clips[m_currentBefore];
			const double moved = (point.x - m_dragFrom.x) / m_pxPerBeat * Beat;
			const int32 snap = SnapClip();
			std::set<size_t> own = m_clipsBefore;
			if(m_ripple && m_drag != Drag::ClipLeft)
				own.merge(Followers(m_clipsBefore));
			if(m_drag == Drag::ClipMove)
			{
				if(std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4) && Data() == m_before)
					break;
				// Почти прямо вверх или вниз — на другую дорожку, а место прежнее.
				static const std::set<size_t> none;
				m_stuck = -1;
				int32 dx = std::abs(point.x - m_dragFrom.x) < S(4) ? 0 : SnapShift(moved, {grabbed.start, grabbed.start + grabbed.length}, snap, m_dragCopy ? none : own);
				const int32 wanted = dx;
				int dy = TrackAt(point.y) - grabbed.track;
				int top = INT_MAX, bottom = 0;
				for(size_t i : m_clipsBefore)
				{
					dx = std::max(dx, -m_before.clips[i].start);
					top = std::min<int>(top, m_before.clips[i].track);
					bottom = std::max<int>(bottom, m_before.clips[i].track);
				}
				dy = std::clamp(dy, -top, static_cast<int>(Timeline::MaxTracks) - 1 - bottom);
				if(dx != wanted)
					m_stuck = -1;
				Live([&](Timeline::Data &data)
				{
					EnsureTracks(data, bottom + dy + 1);
					const size_t old = data.clips.size();
					for(size_t i : m_clipsBefore)
					{
						if(m_dragCopy)
							data.clips.push_back(data.clips[i]);
						data.clips[i].start += dx;
						data.clips[i].track = static_cast<uint16>(data.clips[i].track + dy);
					}
					if(m_ripple && !m_dragCopy && !dy)
						Ripple(data, m_clipsBefore, true);
					data.Regroup(old);
				});
			} else
			{
				Live([&](Timeline::Data &data)
				{
					for(size_t i : m_clipsBefore)
					{
						auto &clip = data.clips[i];
						if(m_drag == Drag::ClipRight)
						{
							const int32 delta = SnapShift(moved, {grabbed.start + grabbed.length}, snap, own);
							MoveEnd(data.parts[clip.part], clip, std::max(clip.length + delta, std::min(clip.length, snap)));
						} else
						{
							const int32 delta = SnapShift(moved, {grabbed.start}, snap, m_clipsBefore);
							MoveStart(data.parts[clip.part], clip, std::min(delta, std::max(0, clip.length - std::min(clip.length, snap))));
						}
					}
					if(m_ripple && m_drag == Drag::ClipRight)
						Ripple(data, m_clipsBefore, false);
				});
			}
		}
		break;
	case Drag::NoteSelect:
		{
			if(!m_selecting && std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4))
				break;
			m_selecting = true;
			CRect box(m_dragFrom, point);
			box.NormalizeRect();
			box.right++;
			box.bottom++;
			m_notes = m_notesBefore;
			if(const auto *part = CurrentPart())
				for(const auto &note : part->notes)
					if(CRect common; !NoteSelected(note) && IsHit(note) == m_stripDrag && common.IntersectRect(box, NoteRect(note)))
						m_notes.push_back(note);
			Redraw();
		}
		break;
	case Drag::NoteMove:
	case Drag::NoteRight:
		{
			const double moved = (point.x - m_dragFrom.x) / m_notePxPerBeat * Beat;
			const int32 snap = Snap();
			int32 dx = 0, dl = 0;
			int dy = 0;  // строк вниз
			if(m_drag == Drag::NoteMove)
			{
				if(std::abs(point.x - m_dragFrom.x) >= S(3))
					dx = Round(m_dragNote.start + moved, snap) - m_dragNote.start;
				dy = m_stripDrag ? 0 : RowAt(point.y) - RowOf(m_dragNote);
				for(const auto &n : m_notesBefore)
				{
					dx = std::max(dx, -n.start);
					if(!IsHit(n))
						dy = std::clamp(dy, -RowOf(n), RowCount() - 1 - RowOf(n));
				}
			} else
			{
				dl = Round(m_dragNote.start + m_dragNote.length + moved, snap) - m_dragNote.start - m_dragNote.length;
			}
			if(m_dragCopy && !dx && !dy)
			{
				// Копия на месте оригинала ни к чему.
				m_notes = m_notesBefore;
				Live([](Timeline::Data &) {});
				break;
			}
			const bool keep = KeepsScale();
			std::vector<Timeline::Note> result;
			for(auto n : m_notesBefore)
			{
				n.start += dx;
				if(dy && !IsHit(n))
				{
					SetRow(n, RowOf(n) + dy);
					if(keep)
						n.note = static_cast<uint8>(FitScale(n.note));
				}
				n.length = std::max(n.length + dl, std::min(n.length, snap));
				result.push_back(n);
			}
			Live([&](Timeline::Data &data)
			{
				const uint16 p = currentPart(data);
				auto &notes = data.parts[p].notes;
				if(!m_dragCopy)
				{
					for(const auto &n : m_notesBefore)
						if(const auto it = std::find(notes.begin(), notes.end(), n); it != notes.end())
							notes.erase(it);
				}
				notes.insert(notes.end(), result.begin(), result.end());
				GrowPart(data, p, bar);
				if(dl > 0)
				{
					int32 end = 0;
					for(const auto &n : result)
						end = std::max(end, n.start + n.length);
					GrowTail(data, p, end, bar);
				}
			});
			m_notes = std::move(result);
			if(dl)
				m_newLength = std::max(m_dragNote.length + dl, std::min(m_dragNote.length, snap));
			if(m_drag == Drag::NoteMove && !m_stripDrag)
				PreviewRow(keep && dy ? NOTE_MAX - FitScale(NOTE_MAX - RowOf(m_dragNote) - dy) : RowOf(m_dragNote) + dy);
		}
		break;
	case Drag::PointMove:
		MovePoints(point);
		break;
	case Drag::PointPen:
		DragPen(point);
		break;
	case Drag::BendPen:
		DragBendPen(point);
		break;
	case Drag::PointScale:
		ScalePoints(point);
		break;
	case Drag::PointDraw:
		DrawPoints(point);
		break;
	case Drag::PointCurve:
		Live([&](Timeline::Data &data)
		{
			auto &points = data.parts[currentPart(data)].points;
			auto &p = points[m_dragPoint];
			// Линия идёт за мышью: вверх — выгнуть вверх, куда бы она ни вела.
			if(p.smooth || Timeline::IsPenned(p, points[m_dragPoint + 1]))
				return Timeline::BendLine(points, m_dragPoint, static_cast<float>((m_dragFrom.y - point.y) / (ExactY(0) - ExactY(1))));
			const float moved = static_cast<float>(point.y - m_dragFrom.y) / std::max(1, S(90));
			p.curve = std::clamp(p.curve + (points[m_dragPoint + 1].value >= p.value ? moved : -moved), -1.0f, 1.0f);
			if(std::abs(p.curve) < 0.04f)
				p.curve = 0.0f;
		});
		break;
	case Drag::BendMove:
		DragBends(point);
		break;
	case Drag::BendSelect:
		SelectBends(point);
		break;
	case Drag::PointSelect:
		if(!m_selecting && std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4))
			break;
		m_selecting = true;
		{
			CRect box(m_dragFrom, point);
			box.NormalizeRect();
			box.InflateRect(S(3), S(3));
			m_points = m_pointsBefore;
			if(const auto *part = CurrentPart())
				for(size_t i = 0; i < part->points.size(); i++)
					if(box.PtInRect(PointPos(part->points[i])))
						m_points.insert(i);
			Redraw();
		}
		break;
	case Drag::FadeIn:
	case Drag::FadeOut:
	case Drag::ClipVolume:
		{
			const auto &before = m_before.clips[m_currentBefore];
			const int32 at = std::clamp(Round(XNote(point.x), Snap()), int32(0), before.length);
			const float level = static_cast<float>(YValue(ValueY(before.volume) + point.y - m_dragFrom.y));
			Live([&](Timeline::Data &data)
			{
				auto &clip = data.clips[m_currentBefore];
				if(m_drag == Drag::FadeIn)
					clip.fadeIn = std::min(at, clip.length - clip.fadeOut);
				else if(m_drag == Drag::FadeOut)
					clip.fadeOut = std::min(clip.length - at, clip.length - clip.fadeIn);
				else
					clip.volume = level;
			});
		}
		break;
	case Drag::PointErase:
		if(const int index = PointAt(point); index >= 0)
		{
			CriticalSection cs;
			auto &data = m_doc.GetSoundFile().m_timeline;
			auto &points = data.parts[data.clips[m_current].part].points;
			points.erase(points.begin() + index);
			m_points.clear();
			Redraw();
		}
		break;
	case Drag::NoteErase:
		if(const int index = NoteAt(point); index >= 0 && IsHit(CurrentPart()->notes[index]) == m_stripDrag)
		{
			const auto note = CurrentPart()->notes[index];
			CriticalSection cs;
			auto &data = m_doc.GetSoundFile().m_timeline;
			data.parts[data.clips[m_current].part].notes.erase(data.parts[data.clips[m_current].part].notes.begin() + index);
			KeepStrip(data);
			m_notes.erase(std::remove(m_notes.begin(), m_notes.end(), note), m_notes.end());
			Redraw();
		}
		break;
	case Drag::NoteScale:
		ScaleNotes(point);
		break;
	case Drag::Volume:
		m_laneLine ? LaneLine(point) : DragLane(point);
		break;
	case Drag::StripPaint:
		PaintNotes(point);
		break;
	case Drag::StripName:
		if(const int row = OverStrip(point) && m_stripDrag ? StripRowAt(point.y) : -1; row >= 0)
			PlayStripRow(row);
		break;
	case Drag::Keys:
		PreviewRow(RowAt(point.y));
		Redraw();
		break;
	case Drag::None:
		break;
	}
}


void CTimelineWnd::OnLButtonUp(UINT flags, CPoint point)
{
	if(m_drag == Drag::None || m_drag == Drag::Pan || m_drag == Drag::PanEditor || m_drag == Drag::NoteErase || m_drag == Drag::PointErase || m_drag == Drag::BendErase || m_drag == Drag::LaneReset || m_drag == Drag::BarsReset)
		return;
	if((m_drag == Drag::PointSelect || m_drag == Drag::BendSelect) && std::exchange(m_clickAdds, false) && !m_selecting)
	{
		PlacePoint();
		if(m_drag == Drag::None)
		{
			m_laneDrag = false;
			ReleaseCapture();
			return Redraw();
		}
	}
	const Drag drag = std::exchange(m_drag, Drag::None);
	ReleaseCapture();
	PreviewOff();
	if(std::exchange(m_clickDrops, false) && (drag == Drag::PointMove || drag == Drag::BendMove) && std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4) && Data() == m_before)
	{
		const LaneScope lane(*this, m_laneDrag);
		if(drag == Drag::PointMove)
			m_points.erase(m_dragPoint);
		else if(const auto *part = CurrentPart(); part && m_bendNote < static_cast<int>(part->notes.size()))
			m_bends.erase({part->notes[m_bendNote].start, part->notes[m_bendNote].note, m_bendNow.time});
	}
	if(drag == Drag::SongEnd && !Free())
	{
		// Пока песню ведут паттерны, её конец — их дело: тянули только метку.
		const int32 end = Data().song.end;
		const bool moved = Data() != m_before;
		Live([](Timeline::Data &) { });
		m_before = {};
		Rebuild();
		if(moved)
			SetSongEnd(end);
		return UpdateScrollBar();
	}
	if(m_laneDrag)
		return FinishLane(drag);
	if(drag == Drag::Bars)
		return FinishBars();
	if(drag == Drag::TrackHeight)
		return m_doc.SetModified();
	if(drag == Drag::Split)
		TrackerSettings::Instance().timelineEditor = m_editor;
	if(drag == Drag::LaneSplit)
		TrackerSettings::Instance().timelineLaneHeight = m_laneHeight = LaneHeight();
	if(drag == Drag::PointDraw)
		FinishDrawing();
	if(drag == Drag::TrackVolume || drag == Drag::TrackPan)
		FinishTrackKnob();
	if(drag == Drag::Seek)
		SeekTo(CursorBeat(point.x), true);
	if(drag == Drag::SeekNote)
	{
		SeekNote(point.x, true);
		ShowCursor(m_playFrom);
	}
	if(drag == Drag::LoopNew || drag == Drag::LoopFrom || drag == Drag::LoopTo || drag == Drag::LoopMove)
		FinishLoop(drag, point);
	if(drag == Drag::ClipMove || drag == Drag::ClipStretch || drag == Drag::ClipRight || drag == Drag::ClipLeft || drag == Drag::ClipFadeIn || drag == Drag::ClipFadeOut || drag == Drag::ClipSlip || drag == Drag::ClipLevel)
		EnsureFormat();
	// Щелчок без движения ставит туда и курсор, как в монтажных программах.
	const bool click = std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4) && Data() == m_before;
	FinishEdit();
	// Ctrl+щелчок без движения — ещё одна нота к выделенным или минус одна.
	if(drag == Drag::NoteMove && m_dragCopy && click)
	{
		m_notes = m_notesHeld;
		ToggleNote(m_dragNote);
		Redraw();
	}
	if(drag == Drag::PointPen && m_penNew && !m_penMoved)
		TogglePen();
	if(drag == Drag::BendPen && m_penNew && !m_penMoved)
		ToggleBendPen();
	if(drag == Drag::NoteSelect && !m_selecting && NoteAt(point) < 0)
	{
		ClearSelection();
		Redraw();
	}
	if(drag == Drag::TrackMove)
		OrderFolders();
	if(drag == Drag::MarkMove && click)
		GoToMark(m_mark);
	if(click && (drag == Drag::Block || drag == Drag::ClipMove || drag == Drag::ClipSelect || drag == Drag::ClipLeft || drag == Drag::ClipRight) && !(flags & (MK_CONTROL | MK_SHIFT)))
	{
		m_playFrom = std::max(Round(XBeat(point.x) * Beat, SnapClip()), int32(0)) / Beat;
		Redraw();
	}
	if(drag == Drag::Block)
		DropBlocks(point, (flags & MK_CONTROL) != 0, (flags & MK_SHIFT) != 0);
	if(drag == Drag::Palette)
		DropItem(point);
	UpdateScrollBar();
}


// Мышь отобрали посреди действия (Alt+Tab, окно сообщения): оно завершается как есть.
void CTimelineWnd::OnCaptureChanged(CWnd *wnd)
{
	if(wnd != this && m_drag != Drag::None && m_laneDrag)
	{
		const Drag drag = std::exchange(m_drag, Drag::None);
		FinishLane(drag);
	} else if(wnd != this && m_drag != Drag::None)
	{
		if(m_drag == Drag::PointDraw)
			FinishDrawing();
		if(m_drag == Drag::TrackVolume || m_drag == Drag::TrackPan)
			FinishTrackKnob();
		m_drag = Drag::None;
		m_loopDragged = false;
		PreviewOff();
		FinishBars();
	}
}


void CTimelineWnd::OnLButtonDblClk(UINT flags, CPoint point)
{
	const CRect tracks = Tracks();
	if(Overview().PtInRect(point))
		return ZoomToFit(false);
	if(OverviewRow().PtInRect(point))
		return OnLButtonDown(flags, point);
	// Первый щелчок уже переключил вид, и под мышью теперь другое.
	if(::GetTickCount64() - m_fullChanged < ::GetDoubleClickTime())
		return;
	if(CurrentPart() && (Splitter().PtInRect(point) || NoteRuler().PtInRect(point)))
		return ClickFull();
	if(IsNotes() && LaneSplitter().PtInRect(point))
	{
		TrackerSettings::Instance().timelineLaneHeight = m_laneHeight = DefaultLaneHeight;
		return Redraw();
	}
	if(IsLaneBars() && VolumeArea().PtInRect(point) && !(flags & (MK_CONTROL | MK_SHIFT)))
		return EditBar(point);
	if(IsLaneGraph() && VolumeArea().PtInRect(point) && !(flags & (MK_CONTROL | MK_SHIFT)) && EditLanePoint(point))
		return;
	if(ScrollRail(false).PtInRect(point) || ScrollRail(true).PtInRect(point))
		return OnLButtonDown(flags, point);
	if(const int edge = TrackEdgeAt(point); edge >= 0)
	{
		SetTrackHeight(edge, 100);
		return m_doc.SetModified();
	}
	int row;
	if(const TrackPart part = TrackHit(point, row); part == TrackPart::Name)
		return RenameTrack(row);
	else if(part == TrackPart::Level)
		return EditTrackLevel(row);
	else if(part == TrackPart::Volume || part == TrackPart::Pan)
		return Change([&](Timeline::Data &data)
		{
			EnsureTracks(data, row + 1);
			if(part == TrackPart::Volume)
				data.tracks[row].volume = 1.0f;
			else
				data.tracks[row].pan = 0.0f;
		});
	if(!PitchMode() && IsNotes() && !(flags & (MK_CONTROL | MK_SHIFT)) && NoteAt(point) >= 0 && NoteSelected(CurrentPart()->notes[NoteAt(point)]) && std::abs(point.x - m_dragFrom.x) < S(3) && m_noteWasThere)
		return EditNotes();
	if(PatternTrack().PtInRect(point))
	{
		const double beat = XBeat(point.x);
		for(const auto &block : m_blocks)
			if(beat >= block.start && beat < block.end)
				return m_doc.ViewPattern(m_doc.GetSoundFile().Order(0)[block.order], block.order);
		return;
	}
	// Двойной щелчок по линии громкости — снова полная.
	if(const int clip = ClipAt(point); clip >= 0 && ClipLevelAt(clip, point) != Drag::None && Data().clips[clip].volume != 1.0f)
		return Change([&](Timeline::Data &data) { data.clips[clip].volume = 1.0f; });
	if(tracks.PtInRect(point) && ClipAt(point) < 0)
	{
		const int track = TrackAt(point.y);
		if(track < TrackCount())
			CreateClip(track, XBeat(point.x));
		return;
	}
	if(const int clip = ClipAt(point); clip >= 0 && Data().parts[Data().clips[clip].part].IsPattern())
		return EditPattern(Data().parts[Data().clips[clip].part]);
	// Сегмент, даже из группы, открывается один и во всё окно.
	else if(clip >= 0 && !(flags & (MK_CONTROL | MK_SHIFT)))
	{
		SelectClip(clip);
		return ClickFull();
	}
	if(const int mark = MarkAt(point); mark >= 0)
		return RenameMark(mark);
	if(IsPattern() && GraphArea().PtInRect(point))
		return EditPattern(*CurrentPart());
	if(IsAudio() && AudioDragAt(point) == Drag::ClipVolume)
		return EditLevel();
	if(IsGraph() && !m_drawMode && GraphArea().PtInRect(point) && !(flags & (MK_CONTROL | MK_SHIFT)))
	{
		// Двойной щелчок: точка — точное значение, ручка изгиба — снова прямая.
		if(const int at = PointAt(point); at >= 0)
			return EditPoint(at);
		if(const int curve = CurveAt(point); curve >= 0)
		{
			return StraightLine(curve);
		}
	}
	OnLButtonDown(flags, point);
}


void CTimelineWnd::OnRButtonDown(UINT flags, CPoint point)
{
	m_gliding = false;  // щелчок — туда, что на экране
	SetFocus();
	if(const auto *tool = ToolAt(point); m_drag == Drag::None && tool && (tool->id == ToolRecord || tool->id == ToolGhosts || tool->id == ToolTempo))
		return tool->id == ToolRecord ? RecordMenu() : tool->id == ToolTempo ? TempoMenu() : GhostMenu();
	if(m_drag == Drag::None && IsGraph() && GraphArea().PtInRect(point))
	{
		StartDrag(Drag::PointErase, point);
		return OnMouseMove(flags, point);
	}
	if(m_drag == Drag::None && IsNotes() && VolumeArea().PtInRect(point))
	{
		if(IsLaneGraph())
			return ClickLane(flags, point, true);
		if(IsLaneBars())
			return ClickBars(point, true, false);
		StartDrag(Drag::LaneReset, point);
		return OnMouseMove(flags, point);
	}
	const bool strip = OverStrip(point) && StripArea().PtInRect(point);
	if(m_drag != Drag::None || !CurrentPart() || IsGraph() || IsAudio() || IsPattern() || (!strip && !NoteArea().PtInRect(point)))
		return;
	if(flags & MK_CONTROL)
		return;
	StartDrag(PitchMode() && !strip ? Drag::BendErase : Drag::NoteErase, point);
	OnMouseMove(flags, point);
}


void CTimelineWnd::OnRButtonUp(UINT, CPoint point)
{
	if(m_drag == Drag::NoteErase || m_drag == Drag::PointErase || m_drag == Drag::BendErase || m_drag == Drag::LaneReset || m_drag == Drag::BarsReset)
	{
		const Drag drag = std::exchange(m_drag, Drag::None);
		ReleaseCapture();
		const bool erased = Data() != m_before, still = std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4);
		if(m_laneDrag)
			FinishLane(drag);
		else
			FinishEdit();
		// Щелчок мимо точек ничего не стирает: там меню ноты или линии.
		if(drag == Drag::BendErase && !erased && still)
			NoteMenu(point);
		else if(drag == Drag::PointErase && !erased && still)
			GraphMenu(point);
		return;
	}
	if(m_drag != Drag::None)
		return;
	const CRect tracks = Tracks();
	if(OverviewRow().PtInRect(point))
		return OverviewMenu(point);
	if(const CRect area = NoteArea(); IsDrums() && point.x >= EditorLeft() && point.x < area.left && point.y >= area.top && point.y < std::min<int>(area.bottom, RowY(RowCount())))
		return DrumMenu(point);
	if(OverStrip(point) && point.x < StripArea().left)
		return StripRowAt(point.y) >= 0 ? StripMenu(point, m_strip[StripRowAt(point.y)]) : void();
	if(IsNotes() && (NoteArea().PtInRect(point) || OverStrip(point)) && Key(VK_CONTROL))
		return NoteMenu(point);
	if(const int mark = MarkAt(point); mark >= 0)
		return MarkMenu(mark, point);
	if(Ruler().PtInRect(point) || Marks().PtInRect(point))
		return RulerMenu(point);
	if(PatternTrack().PtInRect(point))
		return PatternMenu(point);
	if(const auto spot = FadeAt(point); spot.in >= 0 || spot.out >= 0)
		return FadeMenu(spot, point);
	if(point.y < tracks.top || point.y >= tracks.bottom)
		return;
	const int track = TrackAt(point.y);
	if(const int clip = ClipAt(point); clip >= 0)
	{
		if(!m_clips.count(clip))
		{
			SelectClip(clip);
			SelectGroups();
		}
		ClipMenu(clip, point);
	} else if(track < TrackCount())
	{
		TrackMenu(track, point);
	}
}


void CTimelineWnd::OnMButtonDown(UINT, CPoint point)
{
	m_gliding = false;  // щелчок — туда, что на экране
	if(m_drag != Drag::None)
		return;
	const bool editor = point.y >= Splitter().bottom && point.y < Client().bottom;
	m_panX = editor ? m_noteScrollX : m_scrollX;
	m_panY = editor ? m_noteScrollY : m_scrollY;
	m_follow = m_follow && editor;
	StartDrag(editor ? Drag::PanEditor : Drag::Pan, point);
}


void CTimelineWnd::OnMButtonUp(UINT, CPoint point)
{
	if(m_drag != Drag::Pan && m_drag != Drag::PanEditor)
		return;
	const bool click = m_drag == Drag::PanEditor && std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4);
	m_drag = Drag::None;
	ReleaseCapture();
	m_before = {};
	if(const int ghost = click ? GhostAt(point) : -1; ghost >= 0)
		OpenClip(ghost);
}


BOOL CTimelineWnd::OnSetCursor(CWnd *wnd, UINT hit, UINT message)
{
	if(hit != HTCLIENT)
		return CWnd::OnSetCursor(wnd, hit, message);
	CPoint point;
	::GetCursorPos(&point);
	ScreenToClient(&point);
	LPCTSTR cursor = IDC_ARROW;
	if(const Drag overview = OverviewAt(point); overview != Drag::None)
	{
		cursor = overview == Drag::Overview ? IDC_ARROW : IDC_SIZEWE;
	} else if(Splitter().PtInRect(point))
	{
		cursor = IDC_SIZENS;
	} else if(ScrollRail(false).PtInRect(point) || ScrollRail(true).PtInRect(point))
	{
		cursor = IDC_ARROW;
	} else if(m_drag == Drag::TrackHeight || (m_drag == Drag::None && TrackEdgeAt(point) >= 0))
	{
		cursor = IDC_SIZENS;
	} else if(MarkAt(point) >= 0)
	{
		cursor = IDC_HAND;
	} else if(const Drag loop = LoopAt(point); MarkerAt(point) != Drag::None || loop != Drag::None)
	{
		cursor = MarkerAt(point) == Drag::None && loop == Drag::LoopMove ? IDC_SIZEALL : IDC_SIZEWE;
	} else if(IsNotes() && LaneSplitter().PtInRect(point))
	{
		cursor = IDC_SIZENS;
	} else if(PartEndAt(point))
	{
		cursor = IDC_SIZEWE;
	} else if(IsLaneBars() && VolumeArea().PtInRect(point))
	{
		cursor = BarAt(Bars(), point.x) >= 0 ? IDC_SIZENS : IDC_ARROW;
	} else if(IsLaneGraph() && VolumeArea().PtInRect(point))
	{
		cursor = LaneCursor(point);
	} else if(PitchMode() && IsNotes() && NoteArea().PtInRect(point))
	{
		cursor = BendPointAt(point).first >= 0 ? IDC_SIZEALL : BendPenAt(point).first >= 0 ? IDC_HAND : IDC_CROSS;
	} else if(const int clip = ClipAt(point); clip >= 0)
	{
		const CRect r = ClipRect(Data().clips[clip]);
		const int edge = std::min(S(6), static_cast<int>(r.Width()) / 4);
		if(ClipFadeAt(clip, point) != Drag::None && !Key(VK_CONTROL))
			cursor = IDC_HAND;
		else if((!Key(VK_CONTROL) || !Data().parts[Data().clips[clip].part].IsPattern()) && (point.x >= r.right - edge || point.x < r.left + edge))
			cursor = IDC_SIZEWE;
		else if(!Key(VK_CONTROL) && !Key(VK_SHIFT) && ClipLevelAt(clip, point) != Drag::None)
			cursor = IDC_SIZENS;
		else if(Key(VK_MENU) && !Key(VK_CONTROL) && !Key(VK_SHIFT))
			cursor = IDC_SIZEWE;
	} else if(IsGraph())
	{
		if(m_drawMode && GraphArea().PtInRect(point))
			cursor = IDC_CROSS;
		else if(PointAt(point) >= 0)
			cursor = Key(VK_CONTROL) ? IDC_HAND : IDC_SIZEALL;
		else if(PenAt(point).first >= 0)
			cursor = IDC_HAND;
		else if(const Side side = FrameAt(point); side != Side::None)
			cursor = side == Side::Left || side == Side::Right ? IDC_SIZEWE : IDC_SIZENS;
		else if(CurveAt(point) >= 0)
			cursor = IDC_SIZENS;
	} else if(IsAudio())
	{
		if(const Drag drag = AudioDragAt(point); drag != Drag::None)
			cursor = drag == Drag::ClipVolume ? IDC_SIZENS : IDC_SIZEWE;
	} else if(NoteGripAt(point) != Side::None)
	{
		cursor = IDC_SIZEWE;
	} else if(const int note = NoteAt(point); note >= 0)
	{
		const CRect r = NoteRect(CurrentPart()->notes[note]);
		if(!Key(VK_SHIFT) && !Key(VK_CONTROL) && point.x >= r.right - std::min(S(7), static_cast<int>(r.Width()) / 3))
			cursor = IDC_SIZEWE;
	}
	::SetCursor(::LoadCursor(nullptr, cursor));
	return TRUE;
}


////////////////////////////////////////////////////////////////////////////////
// Меню и клавиши

void CTimelineWnd::SnapMenu()
{
	static constexpr int divisions[] = {1, 2, 3, 4, 6, 8, 12, 16};
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (m_snap == 0 ? MF_CHECKED : 0), 100, _T("Pattern row"));
	for(int i = 0; i < static_cast<int>(std::size(divisions)); i++)
	{
		CString text = _T("Beat");
		if(divisions[i] > 1)
			text.AppendFormat(_T("/%d"), divisions[i]);
		menu.AppendMenu(MF_STRING | (m_snap == Timeline::TicksPerBeat / divisions[i] ? MF_CHECKED : 0), 1 + i, text);
	}
	menu.AppendMenu(MF_STRING | (m_snap == 1 ? MF_CHECKED : 0), 101, _T("Off"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (m_magnet ? MF_CHECKED : 0), 102, _T("Snap to Segments, Markers and Cursor"));
	const CPoint at = ScreenPos(CPoint(ToolRect(ToolSnap).left, ToolRect(ToolSnap).bottom));
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this);
	if(!id)
		return;
	if(id == 102)
	{
		m_magnet = !m_magnet;
		return;
	}
	m_snap = id == 100 ? 0 : id == 101 ? 1 : Timeline::TicksPerBeat / divisions[id - 1];
	m_newLength = 0;
	Redraw();
}


void CTimelineWnd::InstrumentMenu()
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const int count = sndFile.GetNumInstruments() ? sndFile.GetNumInstruments() : sndFile.GetNumSamples();
	const auto *part = CurrentPart();
	if(!part || !count)
		return;
	if(const int id = ChooseInstrument(ScreenPos(CPoint(InstrumentButton().left, InstrumentButton().bottom)), part->instrument); id)
		SetInstrument(static_cast<INSTRUMENTINDEX>(id));
}


int CTimelineWnd::ChooseInstrument(CPoint at, INSTRUMENTINDEX current)
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const int count = sndFile.GetNumInstruments() ? sndFile.GetNumInstruments() : sndFile.GetNumSamples();
	CMenu menu;
	menu.CreatePopupMenu();
	std::vector<LongMenuItem> items;
	for(int i = 1; i <= count; i++)
	{
		if(!sndFile.GetNumInstruments() || sndFile.Instruments[i])
			items.push_back({static_cast<UINT>(i), i, InstrumentName(static_cast<INSTRUMENTINDEX>(i)), current == i});
	}
	AppendLongMenu(menu, items);
	return menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this);
}


void CTimelineWnd::ClipMenu(int index, CPoint point)
{
	const auto &data = Data();
	const auto partIndex = data.clips[index].part;
	const bool graph = data.parts[partIndex].IsGraph(), pattern = data.parts[partIndex].IsPattern();
	const bool reversed = data.parts[partIndex].IsReversed(), normalized = data.clips[index].boost != 1.0f;
	const bool linked = pattern || std::count_if(data.clips.begin(), data.clips.end(), [&](const auto &c) { return c.part == partIndex; }) > 1;
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING, 1, _T("&Duplicate\tCtrl+D"));
	menu.AppendMenu(MF_STRING, 27, _T("Re&peat..."));
	CMenu select;
	select.CreatePopupMenu();
	select.AppendMenu(MF_STRING, 30, _T("&All on This Track"));
	select.AppendMenu(MF_STRING, 31, _T("&From Here on This Track"));
	select.AppendMenu(MF_STRING, 32, _T("From Here on All &Tracks"));
	select.AppendMenu(MF_STRING | (linked ? 0 : MF_GRAYED), 33, _T("&Linked Copies"));
	menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(select.Detach()), _T("Sele&ct"));
	// Общими у копий бывают и дубли, которые сейчас не звучат.
	const auto &takes = data.clips[index].takes;
	const bool shared = std::any_of(data.clips.begin(), data.clips.end(), [&](const auto &c)
	{
		return &c != &data.clips[index] && std::any_of(takes.begin(), takes.end(), [&](uint16 t) { return c.part == t || std::find(c.takes.begin(), c.takes.end(), t) != c.takes.end(); });
	});
	menu.AppendMenu(MF_STRING | (linked || shared ? 0 : MF_GRAYED), 2, _T("&Make Unique"));
	if(CanTake(index))
	{
		CMenu list;
		list.CreatePopupMenu();
		AppendTakes(list, data.clips[index]);
		menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(list.Detach()), _T("Ta&kes"));
	}
	menu.AppendMenu(MF_STRING, 3, _T("&Split Here"));
	menu.AppendMenu(MF_STRING, 11, _T("Split at Cursor\tS"));
	menu.AppendMenu(MF_STRING, 28, _T("Split All Tracks at Cursor\tShift+S"));
	menu.AppendMenu(MF_STRING, 12, _T("Start at Cursor\t["));
	menu.AppendMenu(MF_STRING, 13, _T("End at Cursor\t]"));
	if(data.parts[partIndex].target.type == Timeline::TargetType::Notes)
		menu.AppendMenu(MF_STRING | (CanMerge() ? 0 : MF_GRAYED), 45, _T("Merge into &One Segment\tJ"));
	if(PartSample(data.parts[partIndex]))
	{
		CMenu split;
		split.CreatePopupMenu();
		split.AppendMenu(MF_STRING, 20, _T("At &Silence, Removing It"));
		split.AppendMenu(MF_SEPARATOR);
		split.AppendMenu(MF_STRING, 21, _T("At &Loud Hits Only"));
		split.AppendMenu(MF_STRING, 22, _T("At &Hits"));
		split.AppendMenu(MF_STRING, 23, _T("At &Quiet Hits Too"));
		menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(split.Detach()), _T("Split b&y Sound"));
		CMenu kit;
		kit.CreatePopupMenu();
		kit.AppendMenu(MF_STRING, 51, _T("At &Loud Hits Only"));
		kit.AppendMenu(MF_STRING, 52, _T("At &Hits"));
		kit.AppendMenu(MF_STRING, 53, _T("At &Quiet Hits Too"));
		menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(kit.Detach()), _T("Turn into an &Instrument and Notes"));
	}
	menu.AppendMenu(MF_STRING, 24, _T("&Align to the Grid"));
	menu.AppendMenu(MF_STRING | (data.clips[index].mute ? MF_CHECKED : 0), 18, _T("Mu&te\tU"));
	menu.AppendMenu(MF_STRING, 4, _T("&Rename..."));
	if(graph)
		menu.AppendMenu(MF_STRING, 8, _T("Change &Target..."));
	if(pattern)
	{
		menu.AppendMenu(MF_STRING, 9, _T("&Edit Pattern"));
		menu.AppendMenu(MF_STRING, 10, _T("Convert to &Notes"));
	}
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (pattern ? MF_GRAYED : 0), 5, _T("Stretch x&2"));
	menu.AppendMenu(MF_STRING | (pattern ? MF_GRAYED : 0), 6, _T("Stretch x&1/2"));
	if(PartSample(data.parts[partIndex]))
	{
		menu.AppendMenu(MF_STRING | (reversed ? MF_CHECKED : 0), 16, _T("Re&verse"));
		CString text = _T("N&ormalize");
		if(normalized)
			text.AppendFormat(_T("\t%+.1f dB"), 20 * std::log10(data.clips[index].boost));
		menu.AppendMenu(MF_STRING | (normalized ? MF_CHECKED : 0), 17, text);
		menu.AppendMenu(MF_STRING | (CanGlue() ? 0 : MF_GRAYED), 25, m_clips.size() > 1 ? _T("G&lue into a New Sample\tJ") : _T("Render to a New Samp&le\tJ"));
		menu.AppendMenu(MF_STRING, 26, _T("Remove Unused Audio &from Song..."));
		menu.AppendMenu(MF_STRING | (CanDetectTempo(index) ? 0 : MF_GRAYED), 46, _T("Detect Te&mpo..."));
	}
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (m_clips.size() < 2 ? MF_GRAYED : 0), 14, _T("&Group\tCtrl+G"));
	menu.AppendMenu(MF_STRING | (data.clips[index].group ? 0 : MF_GRAYED), 15, _T("&Ungroup\tCtrl+U"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, 7, _T("D&elete\tDel"));
	menu.AppendMenu(MF_STRING, 19, _T("Delete and &Close the Gap\tShift+Del"));
	const CPoint at = ScreenPos(point);
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	if(id >= TakeItems)
		return SelectTake(id - TakeItems);
	switch(id)
	{
	case 41: NewTake(false); break;
	case 42: NewTake(true); break;
	case 43: DropTakes(false); break;
	case 44: DropTakes(true); break;
	case 1: DuplicateClips(); break;
	case 2: MakeUnique(); break;
	case 3: SplitClips(m_clips, Round(XBeat(point.x) * Beat, SnapClip())); break;
	case 11: SplitAtCursor(); break;
	case 27: RepeatClips(); break;
	case 28: SplitAtCursor(true); break;
	case 30: case 31: case 32: case 33: SelectLike(index, id); break;
	case 12: TrimToCursor(true); break;
	case 13: TrimToCursor(false); break;
	case 14: GroupClips(true); break;
	case 15: GroupClips(false); break;
	case 16: ReverseClips(!reversed); break;
	case 17: NormalizeClips(!normalized); break;
	case 18: MuteClips(); break;
	case 19: DeleteAndClose(); break;
	case 20: SplitBySound(0); break;
	case 21: SplitBySound(1); break;
	case 22: SplitBySound(2); break;
	case 23: SplitBySound(3); break;
	case 51: case 52: case 53: ClipToKit(index, id - 50); break;
	case 24: AlignClips(); break;
	case 25: GlueClips(); break;
	case 45: MergeClips(); break;
	case 26: TrimSamples(); break;
	case 46: DetectClipTempo(index, at); break;
	case 4:
		{
			CInputDlg dlg(this, _T("Segment name:"), mpt::ToCString(mpt::Charset::UTF8, Data().parts[partIndex].name), 200);
			if(dlg.DoModal() == IDOK)
				Change([&](Timeline::Data &d) { d.parts[partIndex].name = mpt::ToCharset(mpt::Charset::UTF8, dlg.resultAsString); });
		}
		break;
	case 8:
		SelectClip(index);
		ChangeTarget();
		break;
	case 9: EditPattern(Data().parts[partIndex]); break;
	case 10: PatternToNotes(); break;
	case 5: Stretch(2.0); break;
	case 6: Stretch(0.5); break;
	case 7:
		ClearSelection();
		DeleteSelection();
		break;
	}
}


void CTimelineWnd::ToggleEffects(int track)
{
	const int open = m_effectsTrack;
	CloseEffects();
	if(track == open || !EnsureFormat())
		return;
	if(!m_effects.m_hWnd && !m_effects.Create(this, 1))
		return;
	m_effectsTrack = track;
	m_effects.SetHeightLimit(S(222));
	m_effects.SetTarget(&m_doc, ChainTarget::ForTrack(track));
	PlaceEffects();
	m_effects.ShowWindow(SW_SHOW);
	Redraw();
}


void CTimelineWnd::CloseEffects()
{
	if(m_effectsTrack < 0)
		return;
	m_effectsTrack = -1;
	m_effects.ShowWindow(SW_HIDE);
	Redraw();
}


void CTimelineWnd::PlaceEffects()
{
	if(m_effectsTrack < 0)
		return;
	const auto &sndFile = m_doc.GetSoundFile();
	CString before, shared;
	m_effectsMove = false;
	for(const auto &missed : PluginChain::MissedByTrack(sndFile, m_effectsTrack))
	{
		CString &text = missed.blocked ? shared : before;
		m_effectsMove |= !missed.blocked;
		const auto &plug = sndFile.m_MixPlugins[missed.slot];
		const CString name = MPT_CFORMAT("FX{} ")(missed.slot + 1) + mpt::ToCString(plug.GetName().empty() ? plug.GetLibraryName() : plug.GetName());
		text += (text.IsEmpty() ? _T("") : _T(", ")) + name;
	}
	m_effectsNote.Empty();
	if(!before.IsEmpty())
		m_effectsNote = _T("Not through these effects: ") + before + _T(". Click to fix the order.");
	else if(!shared.IsEmpty())
		m_effectsNote = _T("Also plays on other tracks, not through these effects: ") + shared;
	const int width = S(320), y = Tracks().top + TrackTop(m_effectsTrack) - m_scrollY;
	const int height = m_effects.FittedHeight(), all = height + (m_effectsNote.IsEmpty() ? 0 : S(36));
	const int top = std::max(static_cast<int>(Ruler().top), std::min(y, static_cast<int>(Client().bottom) - all));
	m_effects.SetWindowPos(&CWnd::wndTop, HeaderWidth() + S(2), top, width, height, SWP_NOACTIVATE);
	m_effects.Invalidate(FALSE);
}


CRect CTimelineWnd::EffectsNote() const
{
	if(m_effectsTrack < 0 || m_effectsNote.IsEmpty())
		return {};
	CRect r;
	m_effects.GetWindowRect(r);
	ScreenToClient(r);
	return CRect(r.left, r.bottom, r.right, r.bottom + S(36));
}


void CTimelineWnd::DrawEffects(CDC &dc)
{
	CRect r = EffectsNote();
	if(r.IsRectEmpty())
		return;
	dc.FillSolidRect(r, RGB(84, 66, 34));
	r.DeflateRect(S(6), S(3));
	dc.SetTextColor(RGB(240, 214, 150));
	dc.DrawText(Lang::Tr(m_effectsNote), r, DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
}


// Кружок цвета для меню; слева точка у выбранного.
static HBITMAP ColorIcon(CSize size, int left, bool selected, COLORREF color)
{
	BITMAPINFO info{};
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = size.cx;
	info.bmiHeader.biHeight = -size.cy;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	uint32 *pixels = nullptr;
	const HBITMAP bitmap = ::CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&pixels), nullptr, 0);
	if(!bitmap || !pixels)
		return bitmap;
	const double middle = (size.cy - 1) / 2.0, radius = size.cy / 2.0 - 1;
	for(int y = 0; y < size.cy; y++)
	{
		for(int x = 0; x < size.cx; x++)
		{
			const auto disc = [&](double cx, double r) { return std::clamp(r + 0.5 - std::hypot(x - cx, y - middle), 0.0, 1.0); };
			const double dot = selected ? disc(left / 2.0 - 1, size.cy / 6.0) : 0.0, a = std::max(disc(left + radius, radius), dot);
			const COLORREF c = dot > 0 ? RGB(150, 160, 180) : color;
			const auto part = [a](BYTE v) { return static_cast<uint32>(std::lround(v * a)); };
			pixels[y * size.cx + x] = static_cast<uint32>(std::lround(a * 255)) << 24 | part(GetRValue(c)) << 16 | part(GetGValue(c)) << 8 | part(GetBValue(c));
		}
	}
	return bitmap;
}


void CTimelineWnd::TrackMenu(int track, CPoint point)
{
	const bool exists = track < static_cast<int>(Data().tracks.size());
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (point.x < Tracks().left ? MF_GRAYED : 0), 1, _T("New &Segment"));
	CMenu patterns;
	patterns.CreatePopupMenu();
	patterns.AppendMenu(MF_STRING, 8, _T("New &Empty Pattern"));
	patterns.AppendMenu(MF_SEPARATOR);
	AppendPatterns(patterns, 20000, PATTERNINDEX_INVALID);
	// Песню FamiTracker играет сам чип: лишних каналов у него нет.
	menu.AppendMenu(MF_POPUP | (m_doc.GetSoundFile().m_famiTracker ? MF_GRAYED : 0), reinterpret_cast<UINT_PTR>(patterns.m_hMenu), _T("New &Pattern Segment"));
	menu.AppendMenu(MF_STRING, 7, _T("New &Audio from File..."));
	CMenu samples;
	samples.CreatePopupMenu();
	AppendSamples(samples, 1000, 0);
	menu.AppendMenu(MF_POPUP | (samples.GetMenuItemCount() ? 0 : MF_GRAYED), reinterpret_cast<UINT_PTR>(samples.m_hMenu), _T("New Audio from Sa&mple"));
	const auto [touchedSlot, touchedParam] = m_doc.TouchedParam();
	const Timeline::Target touched{Timeline::TargetType::PluginParam, static_cast<uint16>(touchedSlot), touchedParam};
	menu.AppendMenu(MF_STRING, 5, _T("New Automation &Graph..."));
	if(touchedSlot != PLUGINDEX_INVALID && TargetExists(touched))
	{
		CString name = TargetName(touched);
		name.Replace(_T("&"), _T("&&"));
		menu.AppendMenu(MF_STRING, 6, _T("New Graph for &Last Touched: ") + name);
	}
	menu.AppendMenu(MF_STRING | (m_clipClipboard.empty() ? MF_GRAYED : 0), 2, _T("Paste at &Cursor\tCtrl+V"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, 9, _T("E&ffects..."));
	menu.AppendMenu(MF_STRING, 3, _T("&Rename Track..."));
	// Цвет дорожки: им красятся все её сегменты.
	static constexpr struct { const TCHAR *name; COLORREF color; } Colors[] = {
		{_T("Red"), RGB(224, 96, 92)}, {_T("Orange"), RGB(230, 148, 72)}, {_T("Yellow"), RGB(218, 194, 84)}, {_T("Green"), RGB(98, 188, 112)},
		{_T("Turquoise"), RGB(72, 188, 184)}, {_T("Blue"), RGB(88, 142, 226)}, {_T("Purple"), RGB(158, 118, 222)}, {_T("Pink"), RGB(224, 118, 178)}, {_T("Grey"), RGB(142, 148, 160)}};
	const uint32 color = exists ? Data().tracks[track].color : 0;
	CMenu colors;
	colors.CreatePopupMenu();
	colors.AppendMenu(MF_STRING | (color ? 0 : MF_CHECKED), 500, _T("By Instrument"));
	std::vector<HBITMAP> icons;
	for(size_t i = 0; i < std::size(Colors); i++)
	{
		const UINT id = 501 + static_cast<UINT>(i);
		const bool selected = color && (color & 0xFFFFFF) == Colors[i].color;
		colors.AppendMenu(MF_STRING | (selected ? MF_CHECKED : 0), id, Colors[i].name);
		icons.push_back(ColorIcon(CSize(S(26), S(14)), S(12), selected, Colors[i].color));
		MENUITEMINFO info{sizeof(info)};
		info.fMask = MIIM_BITMAP;
		info.hbmpItem = icons.back();
		::SetMenuItemInfo(colors, id, FALSE, &info);
	}
	menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(colors.m_hMenu), _T("C&olour"));
	const bool nested = exists && Data().tracks[track].nested, folder = exists && Data().IsFolder(track);
	CMenu folders;
	folders.CreatePopupMenu();
	folders.AppendMenu(MF_STRING | (exists && !nested && !folder && Data().tracks.size() < Timeline::MaxTracks ? 0 : MF_GRAYED), 11, _T("Put into a &New Folder"));
	folders.AppendMenu(MF_STRING | (exists && track > 0 && !nested && !folder ? 0 : MF_GRAYED), 12, _T("Put into the Folder &Above"));
	folders.AppendMenu(MF_STRING | (nested ? 0 : MF_GRAYED), 13, _T("&Take out of the Folder"));
	folders.AppendMenu(MF_SEPARATOR);
	folders.AppendMenu(MF_STRING | (folder ? 0 : MF_GRAYED) | (folder && Data().tracks[track].folded ? MF_CHECKED : 0), 14, _T("&Collapse"));
	const bool sized = exists && Data().tracks[track].height != 100;
	folders.AppendMenu(MF_STRING | (folder ? 0 : MF_GRAYED), 15, _T("&Ungroup"));
	menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(folders.m_hMenu), _T("Fold&er"));
	menu.AppendMenu(MF_STRING | (sized ? 0 : MF_GRAYED), 16, _T("&Default Height"));
	menu.AppendMenu(MF_STRING | (exists && Data().tracks.size() < Timeline::MaxTracks ? 0 : MF_GRAYED), 10, _T("D&uplicate Track"));
	menu.AppendMenu(MF_STRING | (exists ? 0 : MF_GRAYED), 4, _T("&Delete Track"));
	const CPoint at = ScreenPos(point);
	const double beat = point.x < Tracks().left ? m_playFrom : XBeat(point.x);
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	for(const HBITMAP icon : icons)
		::DeleteObject(icon);
	if(id >= 500 && id <= 500 + static_cast<int>(std::size(Colors)))
	{
		Change([&](Timeline::Data &d)
		{
			EnsureTracks(d, track + 1);
			d.tracks[track].color = id == 500 ? 0 : 0x01000000 | Colors[id - 501].color;
		});
		return;
	}
	if(id >= 20000)
		return CreatePattern(track, beat, static_cast<PATTERNINDEX>(id - 20000));
	if(id >= 1000)
		return CreateAudio(track, beat, static_cast<SAMPLEINDEX>(id - 1000));
	switch(id)
	{
	case 1: CreateClip(track, XBeat(point.x)); break;
	case 8: CreatePattern(track, beat, PATTERNINDEX_INVALID); break;
	case 7:
		{
			FileDialog dlg = OpenFileDialog()
				.AllowMultiSelect()
				.EnableAudioPreview()
				.ExtensionFilter("Audio Files|*.wav;*.flac;*.ogg;*.opus;*.mp3;*.mp2;*.aif;*.aiff;*.w64;*.wv;*.m4a;*.aac;*.wma|All Files|*.*||")
				.WorkingDirectory(TrackerSettings::Instance().PathSamples.GetWorkingDir());
			if(!dlg.Show(this))
				break;
			TrackerSettings::Instance().PathSamples.SetWorkingDir(dlg.GetWorkingDirectory());
			AddAudioFiles(track, beat, dlg.GetFilenames());
		}
		break;
	case 5:
		if(Timeline::Target target{Timeline::TargetType::TrackVolume, static_cast<uint16>(track)}; ChooseTarget(target, track))
			CreateGraph(track, point.x < Tracks().left ? m_playFrom : XBeat(point.x), target);
		break;
	case 6: CreateGraph(track, point.x < Tracks().left ? m_playFrom : XBeat(point.x), touched); break;
	case 2: Paste(); break;
	case 9: ToggleEffects(track); break;
	case 3: RenameTrack(track); break;
	case 10: DuplicateTrack(track); break;
	case 14: FoldTrack(track); break;
	case 16: SetTrackHeight(track, 100); m_doc.SetModified(); break;
	case 11:
	case 12:
	case 13:
	case 15: ChangeFolder(track, id); break;
	case 4:
		CloseEffects();
		m_clips.clear();
		ClearSelection();
		m_current = -1;
		Change([&](Timeline::Data &d)
		{
			// Без папки её дорожки остаются сами по себе.
			for(size_t t = track + 1, end = d.GroupEnd(track); t < end; t++)
				d.tracks[t].nested = false;
			d.tracks.erase(d.tracks.begin() + track);
			d.RemapTargets(&Timeline::Target::IsTrack, [track](uint16 index) { return index == track ? -1 : index > track ? index - 1 : static_cast<int>(index); });
			d.clips.erase(std::remove_if(d.clips.begin(), d.clips.end(), [&](const auto &c) { return c.track == track; }), d.clips.end());
			for(auto &clip : d.clips)
				if(clip.track > track)
					clip.track--;
		});
		break;
	}
}


void CTimelineWnd::RenameTrack(int track)
{
	const bool named = track < static_cast<int>(Data().tracks.size()) && !Data().tracks[track].name.empty();
	const CString name = named ? TrackName(track) : CString();
	CInputDlg dlg(this, _T("Track name:"), name, 200);
	if(dlg.DoModal() == IDOK && dlg.resultAsString != name)
		Change([&](Timeline::Data &d) { EnsureTracks(d, track + 1); d.tracks[track].name = mpt::ToCharset(mpt::Charset::UTF8, dlg.resultAsString); });
}


void CTimelineWnd::PatternMenu(CPoint point)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	const double beat = XBeat(point.x);
	const Block *block = BlockAt(beat);
	const bool edit = block && CanEditOrder();
	const ORDERINDEX order = block ? block->order : ORDERINDEX_INVALID;
	if(edit && !m_orders.count(order))
	{
		SelectBlocks({order});
		m_orderAnchor = order;
	}
	const PATTERNINDEX pattern = block ? sndFile.Order(0)[order] : PATTERNINDEX_INVALID;
	const auto &sequence = sndFile.Order(0);
	const bool linked = std::any_of(m_orders.begin(), m_orders.end(), [&](ORDERINDEX i) { return std::count(sequence.begin(), sequence.end(), sequence[i]) > 1; });
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (block ? 0 : MF_GRAYED), 1, _T("&Edit Pattern"));
	menu.AppendMenu(MF_STRING | (block && CanMuteBlocks() ? 0 : MF_GRAYED) | (block && sequence.IsMuted(order) ? MF_CHECKED : 0), 5, _T("Mu&te\tU"));
	menu.AppendMenu(MF_STRING | (edit ? 0 : MF_GRAYED), 3, _T("&Duplicate\tCtrl+D"));
	menu.AppendMenu(MF_STRING | (edit ? 0 : MF_GRAYED), 6, _T("Re&peat..."));
	menu.AppendMenu(MF_STRING | (edit && linked ? 0 : MF_GRAYED), 7, _T("&Make Unique"));
	menu.AppendMenu(MF_STRING | (edit ? 0 : MF_GRAYED), 2, _T("&Insert Empty Pattern After"));
	menu.AppendMenu(MF_SEPARATOR);
	const bool split = block && !sndFile.m_famiTracker && !Free();
	menu.AppendMenu(MF_STRING | (split ? 0 : MF_GRAYED), 8, _T("&Split into Tracks"));
	menu.AppendMenu(MF_STRING | (split ? 0 : MF_GRAYED), 9, _T("Split the Whole &Song into Tracks"));
	menu.AppendMenu(MF_STRING | (split ? 0 : MF_GRAYED), 10, _T("Song &without Patterns"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (edit && (AllBlocks().size() > m_orders.size() || PatternsEmpty()) ? 0 : MF_GRAYED), 4, _T("Remove from &Order\tDel"));
	const CPoint at = ScreenPos(point);
	switch(menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this))
	{
	case 1: m_doc.ViewPattern(pattern, order); break;
	case 5: MuteBlocks(edit ? m_orders : std::set<ORDERINDEX>{order}); break;
	case 3: DuplicateClips(); break;
	case 6: RepeatClips(); break;
	case 7: MakeBlocksUnique(); break;
	case 4: DeleteBlocks(); break;
	case 8: BlocksToTracks(edit ? m_orders : std::set<ORDERINDEX>{order}); break;
	case 9: BlocksToTracks(AllBlocks()); break;
	case 10: SetFree(true); break;
	case 2:
		{
			PATTERNINDEX added;
			{
				CriticalSection cs;
				added = m_doc.InsertPattern(sndFile.Patterns.IsValidPat(pattern) ? sndFile.Patterns[pattern].GetNumRows() : 64);
			}
			if(added != PATTERNINDEX_INVALID)
				InsertBlocks({{added, false}});
			m_doc.UpdateAllViews(nullptr, PatternHint().Names());
		}
		break;
	}
	if(!CanSelectBlocks())
		m_orders.clear();
	Redraw();
}


void CTimelineWnd::SelectAll(bool notes)
{
	if(CPoint mouse; notes && IsLaneGraph() && ::GetCursorPos(&mouse))
	{
		ScreenToClient(&mouse);
		if(VolumeArea().PtInRect(mouse) && FindLane(mouse.x))
		{
			ClearSelection();
			m_lanePoints.clear();
			for(size_t i = 0; i < Data().parts[Data().clips[m_laneClip].part].points.size(); i++)
				m_lanePoints.insert(i);
			return Redraw();
		}
	}
	ClearSelection();
	if(const auto *part = CurrentPart(); part && notes)
	{
		if(PitchMode() && IsNotes())
			for(const auto &note : part->notes)
				for(const auto &b : note.bend)
					if(!IsHit(note))
						m_bends.insert({note.start, note.note, b.time});
		if(m_bends.empty())
			m_notes = part->notes;
		for(size_t i = 0; i < part->points.size(); i++)
			m_points.insert(i);
	} else
	{
		for(size_t i = 0; i < Data().clips.size(); i++)
			m_clips.insert(i);
	}
	Redraw();
}


bool CTimelineWnd::OnKey(UINT key)
{
	const bool ctrl = Key(VK_CONTROL), shift = Key(VK_SHIFT);
	if(key == VK_ADD || key == VK_OEM_PLUS || key == VK_SUBTRACT || key == VK_OEM_MINUS)
	{
		const int step = ctrl ? (shift ? 10 : 1) : (shift ? 1200 : 100);
		Transpose(key == VK_ADD || key == VK_OEM_PLUS ? step : -step, !m_notes.empty());
		return true;
	}
	if(!ctrl && LaneKey(key, shift))
		return true;
	if(ctrl)
	{
		switch(key)
		{
		case 'Z': shift ? Restore(m_redo, m_undo) : Restore(m_undo, m_redo); return true;
		case 'Y': Restore(m_redo, m_undo); return true;
		case 'R': Record(); return true;
		case 'C': Copy(); return true;
		case 'X': Copy(); LaneSelected() ? static_cast<void>(LaneKey(VK_DELETE, false)) : DeleteSelection(); return true;
		case 'V': Paste(); return true;
		case 'B':
		case 'D': DuplicateClips(); return true;
		case 'L': m_clips.empty() && m_orders.empty() ? ToggleLoop() : LoopSelection(); return true;
		case 'G': GroupClips(true); return true;
		case 'U': GroupClips(false); return true;
		case VK_LEFT: NextMark(false); return true;
		case VK_RIGHT: NextMark(true); return true;
		case VK_UP:
		case VK_DOWN:
			{
				const bool editor = OverEditor();
				const CRect area = editor ? NoteArea() : Tracks();
				ZoomHeight(editor, area.CenterPoint().y, key == VK_UP ? 1 : -1);
			}
			return true;
		case 'A':
			// Что выделять, решает мышь: над редактором — ноты, над полосой паттернов — паттерны, иначе — сегменты.
			if(CPoint point; CanSelectBlocks() && ::GetCursorPos(&point))
			{
				ScreenToClient(&point);
				if(PatternTrack().PtInRect(point))
				{
					SelectBlocks(AllBlocks());
					return true;
				}
			}
			SelectAll(OverEditor());
			return true;
		}
		return false;
	}
	// Клавиши, которые меняют вид или ноты в редакторе: пока он закрыт, правили бы невидимое.
	if(!HasEditor() && (key == 'L' || key == 'D' || key == 'P' || key == 'G'))
		return true;
	const bool overNotes = IsNotes() && (!m_notes.empty() || OverEditor());
	switch(key)
	{
	case VK_SPACE: TogglePlay(); return true;
	case VK_DELETE: shift && !Full() && m_orders.empty() && m_notes.empty() && m_points.empty() && !BendsChosen() ? DeleteAndClose() : DeleteSelection(); return true;
	case VK_HOME: SeekTo(0, true); m_scrollX = 0; UpdateScrollBar(); Redraw(); return true;
	case VK_ESCAPE:
		if(m_keys)
		{
			SetKeys(false);
			return true;
		}
		// Из редактора во всё окно выходит Esc без выделения.
		if(Full())
		{
			if(m_notes.empty() && m_points.empty() && !BendsChosen())
				ShowFull(false);
			ClearSelection();
			Redraw();
			return true;
		}
		CloseEffects();
		ClearSelection();
		m_clips.clear();
		Redraw();
		return true;
	case 'F': m_follow = !m_follow; Redraw(); return true;
	case 'Z':
		shift ? ZoomToSelection() : ZoomToFit(OverEditor());
		return true;
	case 'E': ShowFull(!m_full); return true;
	case 'U': MuteClips(); return true;
	case 'T': SelectTake(0, shift ? -1 : 1); return true;
	case 'R': m_ripple = !m_ripple; Redraw(); return true;
	case 'J': CanMerge() ? MergeClips() : GlueClips(); return true;
	// Разрез и края: у нот, когда они выделены или мышь над ними, иначе у сегментов.
	case 'S': overNotes ? CutNotes(NoteCut::Split, shift) : SplitAtCursor(shift); return true;
	case VK_OEM_4: overNotes ? CutNotes(NoteCut::Start) : TrimToCursor(true); return true;
	case VK_OEM_6: overNotes ? CutNotes(NoteCut::End) : TrimToCursor(false); return true;
	case 'L':
		if(IsNotes())
		{
			const auto slide = shift ? Timeline::Slide::Glide : Timeline::Slide::Legato;
			SetSlide((m_notes.empty() ? m_newSlide : m_notes.front().slide) == slide ? Timeline::Slide::None : slide);
		}
		return true;
	case 'D': ToggleDrums(); return true;
	case 'P':
		(IsGraph() ? m_drawMode : m_pitchMode) ^= true;
		Redraw();
		return true;
	case 'G': m_ghosts = !m_ghosts; Redraw(); return true;
	case 'Q': m_notes.empty() ? ToggleLoop() : Quantize(); return true;
	case 'I': LoopEdge(true); return true;
	case 'O': LoopEdge(false); return true;
	case 'M': AddMark(-1, true); return true;
	case '1': case '2': case '3': case '4': case '5': case '6': case '7': case '8': case '9':
		GoToMark(static_cast<int>(key - '1'));
		return true;
	case 'K': SetKeys(true); return true;
	case VK_PRIOR: case VK_NEXT:
		if(!Full())
			return false;
		StepClip(key == VK_PRIOR ? -1 : 1);
		return true;
	case VK_BACK: StepBack(); return true;
	case VK_RETURN: EditNotes(); return true;
	case VK_UP:
	case VK_DOWN:
	case VK_LEFT:
	case VK_RIGHT:
		if(IsGraph() && !m_points.empty())
		{
			NudgePoints(key == VK_RIGHT ? Snap() : key == VK_LEFT ? -Snap() : 0, (key == VK_UP ? 0.01f : key == VK_DOWN ? -0.01f : 0.0f) * (shift ? 10 : 1));
			return true;
		}
		if(BendsChosen())
		{
			NudgeBends(key == VK_RIGHT ? Snap() : key == VK_LEFT ? -Snap() : 0, (key == VK_UP ? 1.0f : key == VK_DOWN ? -1.0f : 0.0f) * (shift ? 12 : 1));
			return true;
		}
		if(m_chord && key == VK_RIGHT)
		{
			LengthenChord();
			return true;
		}
		// Выделенные ноты: полутон (с Shift — октава) и шаг сетки.
		if(!m_notes.empty() && CurrentPart())
		{
			int dy = key == VK_UP ? -1 : key == VK_DOWN ? 1 : 0;
			if(shift && !IsDrums())
				dy *= 12;
			int32 dx = key == VK_RIGHT ? Snap() : key == VK_LEFT ? -Snap() : 0;
			for(const auto &n : m_notes)
				if((!IsHit(n) && (RowOf(n) + dy < 0 || RowOf(n) + dy >= RowCount())) || n.start + dx < 0)
					return true;
			auto result = m_notes;
			for(auto &n : result)
			{
				n.start += dx;
				if(dy && !IsHit(n))
				{
					SetRow(n, RowOf(n) + dy);
					if(KeepsScale())
						n.note = static_cast<uint8>(FitScale(n.note, dy < 0 ? 1 : -1));
				}
			}
			const uint16 p = Data().clips[m_current].part;
			Change([&](Timeline::Data &data)
			{
				auto &notes = data.parts[p].notes;
				for(const auto &n : m_notes)
					if(const auto it = std::find(notes.begin(), notes.end(), n); it != notes.end())
						notes.erase(it);
				notes.insert(notes.end(), result.begin(), result.end());
				GrowPart(data, p, Round(BeatsPerBar() * Beat, 1));
			});
			m_notes = std::move(result);
			Redraw();
		} else if(shift && (key == VK_LEFT || key == VK_RIGHT))
		{
			JumpToEdge(key == VK_RIGHT);
		} else if(key == VK_LEFT || key == VK_RIGHT)
		{
			MoveCursor(key == VK_RIGHT ? Snap() : -Snap());
		} else
		{
			// Масштаб — вокруг курсора, если он виден.
			const bool editor = OverEditor();
			const CRect area = editor ? NoteRuler() : Ruler();
			const int x = editor ? NoteX(CurrentPart() ? EditorTicks(m_playFrom * Beat) : 0) : BeatX(m_playFrom);
			ZoomTime(editor, x >= area.left && x < area.right ? x : area.CenterPoint().x, key == VK_UP ? 1 : -1);
		}
		return true;
	}
	return false;
}


BOOL CTimelineWnd::PreTranslateMessage(MSG *msg)
{
	if(msg->message == WM_KEYDOWN && msg->hwnd == m_hWnd && !Key(VK_MENU))
	{
		const bool repeat = (msg->lParam & (1 << 30)) != 0;
		if(m_drag != Drag::None)
			return TRUE;
		// В барабанном виде клавиши пианино — это строки сверху вниз.
		if(const int index = m_keys && !Key(VK_CONTROL) && IsDrums() ? KeyIndex(static_cast<UINT>(msg->wParam)) : -1; index >= 0)
		{
			if(!repeat && index < RowCount())
				KeyDown(static_cast<int>(msg->wParam), CurrentPart()->drums[index].note, -1, CurrentPart()->drums[index].instrument);
			return TRUE;
		}
		if(const int note = m_keys && !Key(VK_CONTROL) ? KeyNote(static_cast<UINT>(msg->wParam)) : NOTE_NONE; note != NOTE_NONE)
		{
			if(!repeat)
				KeyDown(static_cast<int>(msg->wParam), static_cast<uint8>(note), -1);
			return TRUE;
		}
		if(repeat && (msg->wParam == VK_SPACE || msg->wParam == 'F' || msg->wParam == 'K' || msg->wParam == 'Q' || msg->wParam == 'M'))
			return TRUE;
		bool handled = false;
		Glide([&] { handled = OnKey(static_cast<UINT>(msg->wParam)); });
		if(handled)
			return TRUE;
	} else if(msg->message == WM_KEYUP || msg->message == WM_SYSKEYUP)
	{
		KeyUp(static_cast<int>(msg->wParam));
	} else if(msg->message == WM_KEYDOWN && m_renaming >= 0 && msg->hwnd == m_rename.m_hWnd && (msg->wParam == VK_RETURN || msg->wParam == VK_ESCAPE))
	{
		FinishRename(msg->wParam == VK_RETURN);
		return TRUE;
	}
	// Alt — это «без сетки» и высота дорожек, а не вызов меню окна.
	if((msg->message == WM_SYSKEYDOWN || msg->message == WM_SYSKEYUP) && msg->wParam == VK_MENU && msg->hwnd == m_hWnd)
		return TRUE;
	return CWnd::PreTranslateMessage(msg);
}


////////////////////////////////////////////////////////////////////////////////
// Графы

using Timeline::TargetType;

CRect CTimelineWnd::GraphArea() const { if(m_inLane) return VolumeArea(); CRect r = NoteArea(); r.bottom = VolumeArea().bottom; return r; }
CRect CTimelineWnd::DrawButton() const { return GraphButton(0); }
CRect CTimelineWnd::HoldButton() const { return GraphButton(1); }
CRect CTimelineWnd::SmoothButton() const { return GraphButton(2); }
CRect CTimelineWnd::RangeButton() const { return GraphButton(3); }
CRect CTimelineWnd::GraphButton(size_t index) const { return EditorButton({{_T("Draw")}, {_T("Hold")}, {_T("Smooth")}, {_T("888 - 888 BPM")}}, index); }


// Кнопки после названия стоят в ряд. Ширина — по самой длинной надписи: соседние не прыгают вслед
// за числом. Не помещаются — сжимаются поровну.
CRect CTimelineWnd::EditorButton(const std::vector<std::vector<const TCHAR *>> &buttons, size_t index) const
{
	std::vector<int> widths;
	int all = 0;
	for(const auto &texts : buttons)
	{
		int width = 0;
		for(const TCHAR *text : texts)
			width = std::max(width, TextWidth(Lang::Tr(text)) + S(16));
		widths.push_back(width);
		all += width;
	}
	CRect r = InstrumentButton();
	const int gap = S(6), room = std::max<int>(EditorBar().right - r.right - gap * static_cast<int>(widths.size() + 1), S(20));
	for(size_t i = 0; i <= index && i < widths.size(); i++)
	{
		r.left = r.right + gap;
		r.right = r.left + (all > room ? widths[i] * room / all : widths[i]);
	}
	return r;
}


// Дробная высота, для сглаженных линий
float CTimelineWnd::ExactY(double value) const
{
	const CRect area = GraphArea();
	const int margin = S(9);
	return static_cast<float>(area.top + margin + 0.5 + (1.0 - value) * std::max(1, static_cast<int>(area.Height()) - 2 * margin));
}


int CTimelineWnd::ValueY(double value) const
{
	const CRect area = GraphArea();
	const int margin = S(9);
	return area.top + margin + static_cast<int>(std::lround((1.0 - value) * std::max(1, static_cast<int>(area.Height()) - 2 * margin)));
}


double CTimelineWnd::YValue(int y) const
{
	const CRect area = GraphArea();
	const int margin = S(9);
	return std::clamp(1.0 - static_cast<double>(y - area.top - margin) / std::max(1, static_cast<int>(area.Height()) - 2 * margin), 0.0, 1.0);
}


int CTimelineWnd::PointAt(CPoint point) const
{
	const auto *part = CurrentPart();
	if(!part || !GraphArea().PtInRect(point))
		return -1;
	int found = -1, nearest = S(8);
	for(size_t i = 0; i < part->points.size(); i++)
	{
		const CPoint at = PointPos(part->points[i]);
		const int distance = std::max(std::abs(at.x - point.x), std::abs(at.y - point.y));
		// Из точек в одном месте берётся верхняя — она нарисована последней.
		if(distance < nearest || (distance == nearest && found >= 0))
		{
			nearest = distance;
			found = static_cast<int>(i);
		}
	}
	return found;
}


// Усы видны у выбранных точек. Короткие не мешают браться за саму точку.
std::pair<int, bool> CTimelineWnd::PenAt(CPoint point) const
{
	const auto *part = CurrentPart();
	if(!part || m_drawMode || !PensShown() || !GraphArea().PtInRect(point))
		return {-1, false};
	for(const size_t i : m_points)
	{
		if(i >= part->points.size())
			break;
		const auto &p = part->points[i];
		const auto pen = Timeline::PenOf(part->points, i);
		const CPoint at = PointPos(p);
		for(const bool out : {true, false})
		{
			const CPoint end(NoteX(static_cast<double>(p.time) + (out ? pen.outTime : pen.inTime)), ValueY(static_cast<double>(p.value) + (out ? pen.outValue : pen.inValue)));
			if(std::max(std::abs(end.x - at.x), std::abs(end.y - at.y)) >= S(8) && std::max(std::abs(end.x - point.x), std::abs(end.y - point.y)) <= S(6))
				return {static_cast<int>(i), out};
		}
	}
	return {-1, false};
}


double CTimelineWnd::PenAspect() const
{
	return m_notePxPerBeat / Beat / (IsGraph() ? ExactY(0) - ExactY(1) : KeyHeight());
}


// Перо: из точки с Ctrl тянутся оба уса, дальше — каждый сам. Shift держит ус вровень с точкой.
void CTimelineWnd::DragPen(CPoint point)
{
	if(!m_penMoved && std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4))
		return;
	const uint16 index = m_before.clips[m_currentBefore].part;
	if(m_dragPoint >= m_before.parts[index].points.size())
		return;
	const auto &p = m_before.parts[index].points[m_dragPoint];
	if(m_penNew)
		m_penOut = point.x >= NoteX(p.time);
	m_penMoved = true;
	const double time = XNote(point.x) - p.time, value = Key(VK_SHIFT) ? 0.0 : YValue(point.y) - p.value;
	const auto pull = m_penNew ? Timeline::Pull::Both : Key(VK_CONTROL) ? Timeline::Pull::One : Timeline::Pull::Turn;
	Live([&](Timeline::Data &data) { Timeline::PullPen(data.parts[index].points, m_dragPoint, m_penOut, time, value, pull, PenAspect(), 0.0f, 1.0f); });
}


// Ctrl+щелчок по точке: с усами — угол, без них — плавная.
void CTimelineWnd::TogglePen()
{
	const auto *part = CurrentPart();
	if(!part || m_dragPoint >= part->points.size())
		return;
	const uint16 index = Data().clips[m_current].part;
	const auto now = Timeline::PenOf(part->points, m_dragPoint);
	const bool corner = now.HasIn() || now.HasOut();
	Change([&](Timeline::Data &data)
	{
		auto &points = data.parts[index].points;
		for(const size_t i : m_points)
		{
			if(i >= points.size())
				break;
			points[i].pen = corner ? Timeline::Pen{} : Timeline::PenOf(points, i, true);
			points[i].pen.on = true;
		}
	});
}


void CTimelineWnd::StraightLine(size_t index)
{
	const uint16 part = Data().clips[m_current].part;
	Change([&](Timeline::Data &data)
	{
		auto &a = data.parts[part].points[index], &b = data.parts[part].points[index + 1];
		a.curve = 0.0f;
		a.smooth = false;
		a.pen.outTime = a.pen.outValue = 0.0f;
		b.pen.inTime = b.pen.inValue = 0.0f;
	});
}


int CTimelineWnd::CurveAt(CPoint point) const
{
	const auto *part = CurrentPart();
	if(!part || !GraphArea().PtInRect(point))
		return -1;
	for(size_t i = 0; i + 1 < part->points.size(); i++)
	{
		const auto &a = part->points[i], &b = part->points[i + 1];
		if(a.hold || a.value == b.value || NoteX(b.time) - NoteX(a.time) < S(24))
			continue;
		const double middle = (static_cast<double>(a.time) + b.time) / 2;
		if(std::abs(NoteX(middle) - point.x) <= S(7) && std::abs(ValueY(part->Value(middle)) - point.y) <= S(7))
			return static_cast<int>(i);
	}
	return -1;
}


// То, что стоит сейчас: новый граф начинается отсюда и ничего не меняет, пока его не нарисуют.
float CTimelineWnd::TargetValue(const Timeline::Target &target) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const ModInstrument *ins = (target.IsInstrument() && target.index <= sndFile.GetNumInstruments()) ? sndFile.Instruments[target.index] : nullptr;
	switch(target.type)
	{
	case TargetType::PluginParam:
		if(IMixPlugin *plugin = TargetExists(target) ? sndFile.m_MixPlugins[target.index].pMixPlugin : nullptr; plugin)
			return std::clamp(static_cast<float>(plugin->GetParameter(target.param)), 0.0f, 1.0f);
		return 0.0f;
	case TargetType::PluginMix: return target.index < MAX_MIXPLUGINS ? 1.0f - sndFile.m_MixPlugins[target.index].fDryRatio : 1.0f;
	case TargetType::PluginPan:
	case TargetType::ChannelPan:
	case TargetType::TrackPan:
	case TargetType::InstrumentPan: return 0.5f;
	case TargetType::InstrumentCutoff: return (ins && ins->IsCutoffEnabled()) ? ins->GetCutoff() / 127.0f : 1.0f;
	case TargetType::InstrumentResonance: return (ins && ins->IsResonanceEnabled()) ? ins->GetResonance() / 127.0f : 0.0f;
	case TargetType::FMVibrato:
	case TargetType::FMTremolo:
	case TargetType::FMLfoSpeed:
		if(const auto *sample = TargetSample(target.index); sample)
			if(const auto lfo = Timeline::FMLfoOf(*sample, target.type); lfo.value >= 0)
				return static_cast<float>(lfo.value / lfo.high);
		return 0.0f;
	case TargetType::FMLevel:
		if(const auto *sample = TargetSample(target.index); sample)
			return 1.0f - std::max(0, Timeline::FMLevel(*sample, target.param)) / static_cast<float>(Timeline::FMLevelRange(*sample));
		return 1.0f;
	default: return 1.0f;
	}
}


CTimelineWnd::Scale CTimelineWnd::TargetScale(const Timeline::Part &part) const
{
	switch(part.target.type)
	{
	case TargetType::Tempo: return {part.low, part.high, _T(" BPM")};
	case TargetType::PluginPan:
	case TargetType::ChannelPan:
	case TargetType::TrackPan:
	case TargetType::InstrumentPan: return {-100, 100, _T("")};
	case TargetType::InstrumentCutoff:
	case TargetType::InstrumentResonance: return {0, 127, _T("")};
	case TargetType::FMVibrato:
	case TargetType::FMTremolo:
	case TargetType::FMLfoSpeed:
		{
			const auto *sample = TargetSample(part.target.index);
			const auto lfo = sample ? Timeline::FMLfoOf(*sample, part.target.type) : Timeline::FMLfoParam{};
			return {0, lfo.value < 0 ? 100.0 : lfo.high, lfo.value < 0 || lfo.steps ? _T("") : part.target.type == TargetType::FMVibrato ? _T(" ct") : part.target.type == TargetType::FMTremolo ? _T(" dB") : _T(" Hz")};
		}
	case TargetType::FMLevel:
		{
			// Как в редакторе инструмента: ослабление, 0 — громче всего.
			const auto *sample = TargetSample(part.target.index);
			return {sample ? static_cast<double>(Timeline::FMLevelRange(*sample)) : 127.0, 0, _T("")};
		}
	default: return {};
	}
}


CString CTimelineWnd::ValueText(const Timeline::Part &part, float value) const
{
	const auto scale = TargetScale(part);
	const double shown = scale.low + (scale.high - scale.low) * value;
	CString text;
	if(scale.low == -100)
	{
		const int pan = static_cast<int>(std::lround(shown));
		if(pan)
			text.Format(pan < 0 ? _T("L %d") : _T("R %d"), std::abs(pan));
		else
			text = _T("Center");
		return text;
	}
	text.Format(part.target.type == TargetType::Tempo || scale.unit == _T("%") || scale.unit == _T(" dB") || scale.unit == _T(" Hz") ? _T("%.1f") : _T("%.0f"), shown);
	return text + scale.unit;
}


Timeline::Part CTimelineWnd::NewGraph(const Timeline::Target &target) const
{
	Timeline::Part part;
	part.target = target;
	part.length = Round(BeatsPerBar() * Beat, 1) * 4;
	Timeline::Point point;
	point.smooth = true;
	point.value = TargetValue(target);
	if(target.type == TargetType::Tempo)
	{
		const double tempo = m_doc.GetSoundFile().Order(0).GetDefaultTempo().ToDouble();
		part.low = static_cast<float>(std::max(32.0, std::floor(tempo / 2)));
		part.high = static_cast<float>(std::min(1000.0, std::ceil(tempo * 2)));
		point.value = std::clamp(static_cast<float>((tempo - part.low) / std::max(1.0f, part.high - part.low)), 0.0f, 1.0f);
	}
	part.points.push_back(point);
	return part;
}


void CTimelineWnd::CreateGraph(int track, double beat, const Timeline::Target &target)
{
	const auto part = NewGraph(target);
	Timeline::Clip clip;
	clip.track = static_cast<uint16>(track);
	clip.start = std::max(0, static_cast<int32>(std::floor(beat * Beat / SnapClip())) * SnapClip());
	clip.length = part.length;
	Change([&](Timeline::Data &data)
	{
		if(data.parts.size() >= Timeline::MaxParts || data.clips.size() >= Timeline::MaxClips)
			return;
		EnsureTracks(data, track + 1);
		clip.part = static_cast<uint16>(data.parts.size());
		data.parts.push_back(part);
		data.clips.push_back(clip);
	});
	if(!Data().clips.empty() && Data().clips.back() == clip)
		SelectClip(static_cast<int>(Data().clips.size()) - 1);
}


void CTimelineWnd::ChangeTarget()
{
	const auto *part = CurrentPart();
	if(!part || !part->IsGraph())
		return;
	auto target = part->target;
	const uint16 index = Data().clips[m_current].part;
	if(!ChooseTarget(target))
		return;
	Change([&](Timeline::Data &data) { data.parts[index].target = target; });
	SongChanged();
}


void CTimelineWnd::ClickGraph(CPoint point, bool ctrl, bool shift)
{
	const int at = PointAt(point);
	const auto pen = at < 0 && !shift ? PenAt(point) : std::pair<int, bool>{-1, false};
	if(!m_drawMode && !shift && ((ctrl && at >= 0) || pen.first >= 0))
	{
		if(!EnsureFormat())
			return;
		m_penNew = at >= 0;
		m_penOut = pen.second;
		m_penMoved = false;
		m_dragPoint = m_penNew ? at : pen.first;
		if(!m_points.count(m_dragPoint))
			m_points = {m_dragPoint};
		StartDrag(Drag::PointPen, point);
		return Redraw();
	}
	m_clickAdds = m_clickDrops = false;
	if(ctrl)
	{
		if(!shift)
			m_points.clear();
		StartDrag(Drag::PointSelect, point);
		return Redraw();
	}
	if(m_drawMode)
	{
		if(!EnsureFormat())
			return;
		m_points.clear();
		m_stroke.clear();
		StartDrag(Drag::PointDraw, point);
		return DrawPoints(point);
	}
	if(at >= 0)
	{
		m_clickDrops = shift && m_points.count(at);
		if(shift)
			m_points.insert(at);
		else if(!m_points.count(at))
			m_points = {static_cast<size_t>(at)};
		m_dragPoint = at;
		StartDrag(Drag::PointMove, point);
		return Redraw();
	}
	if(const Side side = shift ? Side::None : FrameAt(point); side != Side::None)
	{
		if(!EnsureFormat())
			return;
		m_scaleSide = side;
		StartDrag(Drag::PointScale, point);
		return Redraw();
	}
	if(const int curve = CurveAt(point); curve >= 0)
	{
		m_points.clear();
		m_dragPoint = curve;
		StartDrag(Drag::PointCurve, point);
		return Redraw();
	}
	// На самой линии точка сразу под рукой. Мимо линии движение тянет рамку, а щелчок ставит точку.
	const auto *part = CurrentPart();
	if(m_laneUndo || !part || part->points.empty() || (!shift && std::abs(ValueY(part->Value(XNote(point.x))) - point.y) <= S(6)))
		return AddPoint(point);
	m_clickAdds = !shift && m_points.size() < 2;
	if(!shift)
		m_points.clear();
	StartDrag(Drag::PointSelect, point);
	Redraw();
}


void CTimelineWnd::AddPoint(CPoint point)
{
	if(!EnsureFormat())
		return;
	Timeline::Point added;
	added.time = std::max(int32(0), Round(XNote(point.x), Snap()));
	added.value = static_cast<float>(YValue(point.y));
	const uint16 index = Data().clips[m_current].part;
	m_points.clear();
	StartDrag(Drag::PointMove, point);
	const auto original = m_before;
	// Попали ли в саму линию — там, где мышь, а не там, куда точку увела сетка.
	const bool onLine = std::abs(ValueY(m_before.parts[index].Value(XNote(point.x))) - point.y) <= S(6);
	size_t at = 0;
	Live([&](Timeline::Data &data)
	{
		auto &points = data.parts[index].points;
		const auto next = std::upper_bound(points.begin(), points.end(), added.time, [](int32 t, const auto &p) { return t < p.time; });
		at = std::distance(points.begin(), next);
		// Ступенька, разделённая новой точкой, остаётся ступенькой.
		if(at > 0)
			added.hold = points[at - 1].hold;
		added.smooth = points.empty() || points[at > 0 ? at - 1 : 0].smooth;
		if(at > 0 && at < points.size() && points[at - 1].time < added.time && Timeline::IsPenned(points[at - 1], points[at]))
		{
			// Точка на кривой с усами режет её как перо: форма остаётся.
			Timeline::InsertOnLine(points, at - 1, added.time);
			if(!onLine)
				points[at].value = added.value;
		} else
		{
			points.insert(next, added);
		}
		GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
	});
	// Отмена вернёт к виду без точки, а перетаскивание идёт уже с ней.
	m_undo.push_back(original);
	if(m_undo.size() > MaxUndo)
		m_undo.erase(m_undo.begin());
	m_redo.clear();
	m_doc.SetModified();
	m_before = Data();
	m_dragPoint = at;
	m_points = m_pointsBefore = {at};
	Redraw();
}


////////////////////////////////////////////////////////////////////////////////
// Рисование от руки

// Линия за мышью. Движение назад перерисовывает то, над чем прошло; с Shift — прямая от начала.
void CTimelineWnd::DrawPoints(CPoint point)
{
	Timeline::Point now;
	now.time = std::max(int32(0), Round(XNote(point.x), 1));
	now.value = static_cast<float>(YValue(point.y));
	AddStroke(now);
	const uint16 index = m_before.clips[m_currentBefore].part;
	Live([&](Timeline::Data &data)
	{
		data.parts[index].points = DrawnPoints(m_before.parts[index], false);
		GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
	});
}


void CTimelineWnd::AddStroke(const Timeline::Point &now)
{
	const bool straight = m_strokeStraight = Key(VK_SHIFT);
	if(m_stroke.empty())
		m_strokeFrom = m_strokeLast = now;
	else if(straight)
		m_strokeLast = m_strokeFrom;
	if(straight)
		m_stroke.clear();
	const int32 low = std::min(m_strokeLast.time, now.time), high = std::max(m_strokeLast.time, now.time);
	m_stroke.erase(std::remove_if(m_stroke.begin(), m_stroke.end(), [&](const auto &p) { return p.time >= low && p.time <= high; }), m_stroke.end());
	const auto at = std::lower_bound(m_stroke.begin(), m_stroke.end(), low, [](const auto &p, int32 t) { return p.time < t; });
	std::vector<Timeline::Point> added{now};
	if(m_strokeLast.time != now.time)
		added.insert(m_strokeLast.time < now.time ? added.begin() : added.end(), m_strokeLast);
	m_stroke.insert(at, added.begin(), added.end());
	m_strokeLast = now;
}


void CTimelineWnd::FinishDrawing()
{
	if(m_stroke.empty() || m_currentBefore < 0 || m_currentBefore >= static_cast<int>(m_before.clips.size()))
		return;
	const uint16 index = m_before.clips[m_currentBefore].part;
	Live([&](Timeline::Data &data)
	{
		data.parts[index].points = DrawnPoints(m_before.parts[index], true);
		GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
	});
	m_stroke.clear();
}


// Прежний граф, в котором место под нарисованным заменено. По краям остаётся то, что было.
std::vector<Timeline::Point> CTimelineWnd::DrawnPoints(const Timeline::Part &part, bool simple) const
{
	const int32 from = m_stroke.front().time, to = m_stroke.back().time;
	// Прежняя линия разрезана там, где начинается и кончается нарисованное: остаток идёт как шёл.
	auto old = part.points;
	const auto split = [&](int32 time, bool start)
	{
		// Оба разреза — по нетронутой линии: они бывают и на одном отрезке.
		auto line = part.points;
		const size_t at = std::lower_bound(line.begin(), line.end(), time, [](const auto &p, int32 t) { return p.time < t; }) - line.begin();
		if(!at || at == line.size() || line[at].time == time || line[at - 1].hold)
			return Timeline::Point{-1};
		Timeline::InsertOnLine(line, at - 1, time);
		if(start)
			old[at - 1] = line[at - 1];
		else
			old[at] = line[at + 1];
		return line[at];
	};
	auto entry = split(from, true), exit = split(to, false);
	entry.pen.outTime = entry.pen.outValue = exit.pen.inTime = exit.pen.inValue = 0.0f;
	const auto first = std::lower_bound(old.begin(), old.end(), from, [](const auto &p, int32 t) { return p.time < t; });
	const auto last = std::upper_bound(old.begin(), old.end(), to, [](int32 t, const auto &p) { return t < p.time; });
	auto drawn = simple ? Simplify(m_stroke, 1.5) : m_stroke;
	for(auto &p : drawn)
		p.smooth = !m_strokeStraight;
	const bool click = drawn.size() < 2;
	// Почти попал в прежнюю линию — нарисованное начинается прямо с неё, без ступеньки.
	const auto apart = [&](float a, float b) { return std::abs(ExactY(a) - ExactY(b)) > S(6); };

	std::vector<Timeline::Point> result(old.begin(), first);
	if(first != old.begin() && !result.back().hold && result.back().time < from)
	{
		if(entry.time < 0)
			entry = Timeline::Point{from, result.back().value};
		const bool joined = !apart(entry.value, m_stroke.front().value);
		if(joined && click)
		{
			drawn.front().pen = entry.pen;
		} else
		{
			result.push_back(entry);
			if(joined)
				drawn.erase(drawn.begin());
		}
	}
	const size_t start = result.size();
	result.insert(result.end(), drawn.begin(), drawn.end());
	if(last != old.end())
	{
		// Нарисовали левее всего графа: до его начала держалось первое значение.
		const Timeline::Point before = last != old.begin() ? *(last - 1) : Timeline::Point{0, last->value};
		if(before.hold)
		{
			Timeline::Point p = before;
			p.time = to;
			result.push_back(p);
		} else
		{
			if(exit.time < 0)
			{
				exit = before;
				exit.time = to;
				exit.pen.inTime = exit.pen.inValue = 0.0f;
			}
			if(apart(exit.value, m_stroke.back().value))
			{
				result.push_back(exit);
			} else if(click || result.size() == start)
			{
				// Точка остаётся одна: линия уходит из неё как прежде.
				if(result.size() > start && exit.pen.on)
				{
					auto &pen = result.back().pen;
					pen.outTime = exit.pen.outTime;
					pen.outValue = exit.pen.outValue;
					pen.on = true;
				}
			} else
			{
				result.back() = exit;
			}
		}
	}
	result.insert(result.end(), last, old.end());
	return result;
}


// Дуглас — Пекер по экрану: остаются точки, без которых линия сдвинулась бы заметнее, чем на tolerance.
std::vector<Timeline::Point> CTimelineWnd::Simplify(const std::vector<Timeline::Point> &line, double tolerance) const
{
	if(line.size() < 3)
		return line;
	const double limit = tolerance * S(100) / 100.0;
	const auto x = [&](const Timeline::Point &p) { return p.time / Beat * m_notePxPerBeat; };
	std::vector<bool> keep(line.size(), false);
	keep.front() = keep.back() = true;
	std::vector<std::pair<size_t, size_t>> todo{{0, line.size() - 1}};
	while(!todo.empty())
	{
		const auto [from, to] = todo.back();
		todo.pop_back();
		const double ax = x(line[from]), ay = ExactY(line[from].value), bx = x(line[to]) - ax, by = ExactY(line[to].value) - ay, length = std::hypot(bx, by);
		double most = limit;
		size_t split = 0;
		for(size_t i = from + 1; i < to; i++)
		{
			const double px = x(line[i]) - ax, py = ExactY(line[i].value) - ay, off = length > 0 ? std::abs(px * by - py * bx) / length : std::hypot(px, py);
			if(off > most)
			{
				most = off;
				split = i;
			}
		}
		if(!split)
			continue;
		keep[split] = true;
		todo.push_back({from, split});
		todo.push_back({split, to});
	}
	std::vector<Timeline::Point> result;
	for(size_t i = 0; i < line.size(); i++)
		if(keep[i])
			result.push_back(line[i]);
	return result;
}


// Точки не перескакивают через невыбранных соседей: порядок остаётся тем же.
static int32 LimitPointMove(const std::vector<Timeline::Point> &points, const std::set<size_t> &selected, int32 dx)
{
	for(size_t i : selected)
	{
		if(i >= points.size())
			continue;
		dx = std::max(dx, -points[i].time);
		if(i > 0 && !selected.count(i - 1))
			dx = std::max(dx, points[i - 1].time - points[i].time);
	}
	for(size_t i : selected)
		if(i + 1 < points.size() && !selected.count(i + 1))
			dx = std::min(dx, points[i + 1].time - points[i].time);
	return dx;
}


void CTimelineWnd::MovePoints(CPoint point)
{
	const uint16 index = m_before.clips[m_currentBefore].part;
	const auto &points = m_before.parts[index].points;
	if(m_dragPoint >= points.size())
		return;
	const auto &grabbed = points[m_dragPoint];
	int moveX = point.x - m_dragFrom.x, moveY = point.y - m_dragFrom.y;
	// Мелкое дрожание руки ничего не меняет; с Shift движение только по одной оси.
	if(std::abs(moveX) < S(3))
		moveX = 0;
	if(std::abs(moveY) < S(2))
		moveY = 0;
	if(Key(VK_SHIFT))
		(std::abs(moveX) > std::abs(moveY) ? moveY : moveX) = 0;
	int32 dx = moveX ? Round(grabbed.time + moveX / m_notePxPerBeat * Beat, Snap()) - grabbed.time : 0;
	dx = LimitPointMove(points, m_pointsBefore, dx);
	const float dy = moveY ? static_cast<float>(YValue(ValueY(grabbed.value) + moveY)) - grabbed.value : 0.0f;
	Live([&](Timeline::Data &data)
	{
		for(size_t i : m_pointsBefore)
		{
			auto &p = data.parts[index].points[i];
			p.time += dx;
			p.value = std::clamp(p.value + dy, 0.0f, 1.0f);
		}
		GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
	});
}


void CTimelineWnd::NudgePoints(int32 time, float value)
{
	const uint16 index = Data().clips[m_current].part;
	Change([&](Timeline::Data &data)
	{
		auto &points = data.parts[index].points;
		time = LimitPointMove(points, m_points, time);
		for(size_t i : m_points)
		{
			points[i].time += time;
			points[i].value = std::clamp(points[i].value + value, 0.0f, 1.0f);
		}
		GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
	});
}


void CTimelineWnd::EditPoint(size_t at)
{
	const auto *part = CurrentPart();
	const auto scale = TargetScale(*part);
	const double low = std::min(scale.low, scale.high), high = std::max(scale.low, scale.high);
	CString text;
	text.Format(_T("Value (%g to %g%s):"), low, high, scale.unit.GetString());
	const double now = scale.low + (scale.high - scale.low) * part->points[at].value;
	m_points = {at};
	Redraw();
	CInputDlg dialog(this, text, low, high, std::round(now * 100) / 100);
	// Пока открыт вопрос, окно рисуется само: оно должно видеть ноты, а не граф полосы.
	const bool lane = m_inLane;
	if(lane)
		SwapLane();
	const bool ok = dialog.DoModal() == IDOK;
	if(lane)
		SwapLane();
	if(!ok || scale.low == scale.high)
		return;
	const uint16 index = Data().clips[m_current].part;
	Change([&](Timeline::Data &data) { data.parts[index].points[at].value = static_cast<float>((dialog.resultAsDouble - scale.low) / (scale.high - scale.low)); });
}


void CTimelineWnd::ToggleHold()
{
	if(m_points.empty())
		return;
	const uint16 index = Data().clips[m_current].part;
	const bool hold = !CurrentPart()->points[*m_points.begin()].hold;
	Change([&](Timeline::Data &data)
	{
		for(size_t i : m_points)
			data.parts[index].points[i].hold = hold;
	});
}


// Плавная линия или прямые: у выбранных точек; если выбрано меньше двух — у всего графа: последняя тронутая точка выбрана всегда.
bool CTimelineWnd::IsSmoothGraph() const
{
	const auto *part = CurrentPart();
	bool any = false;
	for(size_t i = 0; part && i < part->points.size(); i++)
	{
		const auto &p = part->points[i];
		if((m_points.size() > 1 && !m_points.count(i)) || p.hold)
			continue;
		any = true;
		if(!p.smooth || p.pen.on)
			return false;
	}
	return any;
}


void CTimelineWnd::ToggleSmooth()
{
	const auto *part = CurrentPart();
	if(!part || part->points.empty())
		return;
	const uint16 index = Data().clips[m_current].part;
	const bool smooth = !IsSmoothGraph();
	// Ступеньки остаются, если не выбраны и если граф не состоит из них одних.
	const bool steps = m_points.size() > 1 || std::all_of(part->points.begin(), part->points.end(), [](const auto &p) { return p.hold; });
	Change([&](Timeline::Data &data)
	{
		auto &points = data.parts[index].points;
		for(size_t i = 0; i < points.size(); i++)
		{
			if((m_points.size() > 1 && !m_points.count(i)) || (points[i].hold && !steps))
				continue;
			points[i].smooth = smooth;
			points[i].curve = 0.0f;
			points[i].pen = {};
			points[i].hold = false;
		}
	});
}


// Правый щелчок мимо точек: у полосы под нотами своих кнопок нет.
void CTimelineWnd::GraphMenu(CPoint point)
{
	const bool strip = IsNotes();
	bool smooth = false, hold = false, some = false;
	const auto look = [&]
	{
		const auto *part = CurrentPart();
		smooth = IsSmoothGraph();
		some = !m_points.empty() && part && *m_points.begin() < part->points.size();
		hold = some && part->points[*m_points.begin()].hold;
	};
	if(strip)
	{
		if(!FindLane(point.x))
			return;
		const LaneScope lane(*this, true);
		look();
	} else
	{
		look();
	}
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (smooth ? MF_CHECKED : 0), 1, _T("&Smooth Line"));
	menu.AppendMenu(MF_STRING | (hold ? MF_CHECKED : 0) | (some ? 0 : MF_GRAYED), 2, _T("&Hold"));
	menu.AppendMenu(MF_SEPARATOR);
	static constexpr const TCHAR *waves[] = {_T("&Sine"), _T("&Triangle"), _T("Ramp &Up"), _T("Ramp &Down"), _T("S&quare"), _T("Side&chain"), _T("&Random Steps")};
	static_assert(std::size(waves) == static_cast<size_t>(Wave::Count));
	const double bar = BeatsPerBar();
	const std::pair<const TCHAR *, double> periods[] = {{_T("&Whole Length"), 0.0}, {_T("4 Bars"), bar * 4}, {_T("2 Bars"), bar * 2}, {_T("1 Bar"), bar}, {_T("1/2 Bar"), bar / 2}, {_T("1 Beat"), 1.0}, {_T("1/2 Beat"), 0.5}, {_T("1/4 Beat"), 0.25}};
	CMenu shapes;
	shapes.CreatePopupMenu();
	for(size_t i = 0; i < std::size(waves); i++)
	{
		CMenu period;
		period.CreatePopupMenu();
		for(size_t k = 0; k < std::size(periods); k++)
			period.AppendMenu(MF_STRING, 100 + i * 10 + k, periods[k].first);
		shapes.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(period.Detach()), waves[i]);
	}
	menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(shapes.Detach()), _T("Fill with a S&hape"));
	menu.AppendMenu(MF_STRING, 3, _T("Flip &Vertically"));
	menu.AppendMenu(MF_STRING, 4, _T("Flip in &Time"));
	const CPoint at = ScreenPos(point);
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	if(!id)
		return;
	const auto act = [&]
	{
		if(id >= 100)
			ApplyWave(static_cast<Wave>((id - 100) / 10), periods[(id - 100) % 10].second);
		else if(id > 2)
			FlipPoints(id == 4);
		else
			id == 1 ? ToggleSmooth() : ToggleHold();
	};
	if(!strip)
		return act();
	if(FindLane(point.x))
	{
		const LaneScope lane(*this, true);
		act();
	}
	Redraw();
}


std::pair<size_t, size_t> CTimelineWnd::PointRange() const
{
	const auto *part = CurrentPart();
	const size_t count = part ? part->points.size() : 0;
	if(m_points.size() < 2 || *m_points.rbegin() >= count)
		return {0, count};
	return {*m_points.begin(), *m_points.rbegin() + 1};
}


// Волна между прежними наименьшим и наибольшим значением. beats — длина одного повтора, 0 — один на всё.
void CTimelineWnd::ApplyWave(Wave wave, double beats)
{
	const auto *part = CurrentPart();
	if(!part || part->points.empty())
		return;
	const auto [first, last] = PointRange();
	const auto &old = part->points;
	const bool whole = m_points.size() < 2;
	const int32 from = whole ? 0 : old[first].time, to = whole ? part->length : old[last - 1].time;
	if(to <= from)
		return;
	float low = 1.0f, high = 0.0f;
	for(size_t i = first; i < last; i++)
	{
		low = std::min(low, old[i].value);
		high = std::max(high, old[i].value);
	}
	// Ровной линии размах даётся вокруг неё.
	if(high - low < 0.01f)
	{
		high = std::clamp(high + 0.25f, 0.5f, 1.0f);
		low = high - 0.5f;
	}
	const double period = beats > 0 ? std::max(beats * Beat, 8.0) : static_cast<double>(to) - from;
	static std::mt19937 random{std::random_device{}()};
	std::uniform_real_distribution<float> level(low, high);
	std::vector<Timeline::Point> line;
	const auto add = [&](double time, float value, bool smooth = false, bool hold = false)
	{
		Timeline::Point p;
		p.time = static_cast<int32>(std::lround(from + time));
		p.value = value;
		p.smooth = smooth;
		p.hold = hold;
		line.push_back(p);
	};
	for(double t = 0; from + t < to - 0.5; t += period)
	{
		switch(wave)
		{
		case Wave::Sine:
		case Wave::Triangle:
			add(t, low, wave == Wave::Sine);
			add(t + period / 2, high, wave == Wave::Sine);
			break;
		case Wave::SawUp:
		case Wave::SawDown:
			add(t, wave == Wave::SawUp ? low : high);
			add(t + period, wave == Wave::SawUp ? high : low);
			break;
		case Wave::Square:
			add(t, high, false, true);
			add(t + period / 2, low, false, true);
			break;
		case Wave::Pump:
			add(t, low, true);
			add(t + period * 0.6, high);
			add(t + period, high);
			break;
		default:
			add(t, level(random), false, true);
			break;
		}
	}
	if(wave == Wave::Sine || wave == Wave::Triangle)
		add(std::ceil((to - from) / period - 1e-6) * period, low);
	// Последний повтор обрывается там, где кончается место.
	const size_t end = std::lower_bound(line.begin(), line.end(), to, [](const auto &p, int32 t) { return p.time < t; }) - line.begin();
	if(end == line.size() || (line[end].time > to && line[end - 1].hold))
	{
		line.resize(end);
		auto p = line.back();
		p.time = to;
		line.push_back(p);
	} else
	{
		if(line[end].time > to)
			Timeline::InsertOnLine(line, end - 1, to);
		line.resize(end + 1);
	}
	auto &edge = line.back();
	edge.hold = whole ? false : old[last - 1].hold;
	edge.smooth = old[last - 1].smooth;
	edge.curve = old[last - 1].curve;
	edge.pen.outTime = edge.pen.outValue = 0.0f;
	const uint16 index = Data().clips[m_current].part;
	const size_t start = first, stop = last, count = line.size();
	Change([&](Timeline::Data &data)
	{
		auto &points = data.parts[index].points;
		points.erase(points.begin() + start, points.begin() + stop);
		points.insert(points.begin() + start, line.begin(), line.end());
	});
	if(whole)
		return;
	m_points.clear();
	for(size_t i = 0; i < count; i++)
		m_points.insert(start + i);
	Redraw();
}


void CTimelineWnd::FlipPoints(bool time)
{
	const auto *part = CurrentPart();
	if(!part || part->points.empty())
		return;
	const auto [first, last] = PointRange();
	const bool whole = m_points.size() < 2;
	std::vector<Timeline::Point> line(part->points.begin() + first, part->points.begin() + last);
	if(!time)
	{
		const auto [low, high] = std::minmax_element(line.begin(), line.end(), [](const auto &a, const auto &b) { return a.value < b.value; });
		const float sum = low->value + high->value;
		for(auto &p : line)
		{
			p.value = sum - p.value;
			p.pen.Scale(1, -1);
		}
	} else
	{
		const int32 sum = whole ? part->length : line.front().time + line.back().time;
		std::vector<Timeline::Point> result;
		for(size_t i = line.size(); i-- > 0;)
		{
			auto p = line[i];
			p.time = sum - p.time;
			p.pen = {-p.pen.outTime, p.pen.outValue, -p.pen.inTime, p.pen.inValue, p.pen.on};
			// Отрезок теперь начинается с другого конца, и его вид переезжает туда.
			p.curve = i ? -line[i - 1].curve : 0.0f;
			p.smooth = i ? line[i - 1].smooth : line.back().smooth;
			p.hold = false;
			result.push_back(p);
			if(i && line[i - 1].hold)
			{
				if(line[i - 1].value != p.value)
					result.push_back(p);
				result.back().value = line[i - 1].value;
				result.back().hold = true;
			}
		}
		result.back().hold = !whole && line.back().hold;
		line = std::move(result);
	}
	const uint16 index = Data().clips[m_current].part;
	const size_t start = first, stop = last, count = line.size();
	Change([&](Timeline::Data &data)
	{
		auto &points = data.parts[index].points;
		points.erase(points.begin() + start, points.begin() + stop);
		points.insert(points.begin() + start, line.begin(), line.end());
	});
	if(whole)
		return;
	m_points.clear();
	for(size_t i = 0; i < count; i++)
		m_points.insert(start + i);
	Redraw();
}


CRect CTimelineWnd::PointFrame() const
{
	const auto *part = CurrentPart();
	if(!part || m_drawMode || m_points.size() < 2 || *m_points.rbegin() >= part->points.size())
		return {};
	const CPoint from = PointPos(part->points[*m_points.begin()]);
	CRect r(from, from);
	for(const size_t i : m_points)
	{
		const CPoint at = PointPos(part->points[i]);
		r.left = std::min(r.left, at.x);
		r.right = std::max(r.right, at.x);
		r.top = std::min(r.top, at.y);
		r.bottom = std::max(r.bottom, at.y);
	}
	// Ручки посередине сторон не заходят на сами точки.
	r.InflateRect(S(17), S(15));
	return r;
}


// Чего растянуть нельзя, у того и ручки нет: точки на одной высоте, в одном месте или не подряд.
CRect CTimelineWnd::FrameGrip(const CRect &frame, Side side) const
{
	const CRect area = GraphArea();
	if(frame.IsRectEmpty())
		return {};
	const bool across = side == Side::Left || side == Side::Right;
	if(across ? frame.Width() <= S(38) || *m_points.rbegin() - *m_points.begin() + 1 != m_points.size() : frame.Height() <= S(32))
		return {};
	CPoint at((std::max(frame.left, area.left) + std::min(frame.right, area.right)) / 2, frame.CenterPoint().y);
	if(across)
		at.x = side == Side::Left ? frame.left : frame.right;
	else
		at.y = side == Side::Top ? frame.top : frame.bottom;
	if(at.x < area.left - S(20) || at.x > area.right + S(20))
		return {};
	at.x = std::clamp<int>(at.x, area.left + S(4), area.right - S(4));
	at.y = std::clamp<int>(at.y, area.top + S(3), area.bottom - S(4));
	return across ? CRect(at.x - S(3), at.y - S(8), at.x + S(3), at.y + S(8)) : CRect(at.x - S(8), at.y - S(3), at.x + S(8), at.y + S(3));
}


CTimelineWnd::Side CTimelineWnd::FrameAt(CPoint point) const
{
	const CRect frame = PointFrame();
	for(const Side side : {Side::Left, Side::Top, Side::Right, Side::Bottom})
	{
		CRect r = FrameGrip(frame, side);
		if(r.IsRectEmpty())
			continue;
		r.InflateRect(S(3), S(3));
		if(r.PtInRect(point))
			return side;
	}
	return Side::None;
}


// Противоположный край стоит на месте; вместе с точками растягиваются и усы.
void CTimelineWnd::ScalePoints(CPoint point)
{
	const uint16 index = m_before.clips[m_currentBefore].part;
	const auto &points = m_before.parts[index].points;
	if(m_pointsBefore.size() < 2 || *m_pointsBefore.rbegin() >= points.size())
		return;
	const size_t first = *m_pointsBefore.begin(), last = *m_pointsBefore.rbegin();
	const int moveX = point.x - m_dragFrom.x, moveY = point.y - m_dragFrom.y;
	int32 from = points[first].time, to = points[last].time;
	float low = 1.0f, high = 0.0f;
	for(const size_t i : m_pointsBefore)
	{
		low = std::min(low, points[i].value);
		high = std::max(high, points[i].value);
	}
	const int32 oldFrom = from, oldTo = to, least = static_cast<int32>(m_pointsBefore.size());
	const float oldLow = low, oldHigh = high;
	if(std::abs(moveX) >= S(2) || std::abs(moveY) >= S(2))
	{
		switch(m_scaleSide)
		{
		case Side::Left: from = std::clamp(Round(from + moveX / m_notePxPerBeat * Beat, Snap()), first ? points[first - 1].time : int32(0), std::max(oldFrom, to - least)); break;
		case Side::Right: to = std::clamp(Round(to + moveX / m_notePxPerBeat * Beat, Snap()), std::min(oldTo, from + least), last + 1 < points.size() ? points[last + 1].time : int32_max / 2); break;
		case Side::Top: high = std::max(low, static_cast<float>(YValue(ValueY(high) + moveY))); break;
		case Side::Bottom: low = std::min(high, static_cast<float>(YValue(ValueY(low) + moveY))); break;
		default: break;
		}
	}
	const double kt = oldTo > oldFrom ? (static_cast<double>(to) - from) / (static_cast<double>(oldTo) - oldFrom) : 1.0, kv = oldHigh > oldLow ? (high - low) / (oldHigh - oldLow) : 1.0;
	Live([&](Timeline::Data &data)
	{
		for(const size_t i : m_pointsBefore)
		{
			auto &p = data.parts[index].points[i];
			p.time = from + static_cast<int32>(std::lround((static_cast<double>(p.time) - oldFrom) * kt));
			p.value = std::clamp(static_cast<float>(low + (p.value - oldLow) * kv), 0.0f, 1.0f);
			p.pen.Scale(kt, kv);
		}
		GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
	});
}


void CTimelineWnd::DrawPointFrame(CDC &dc, const CRect &area)
{
	const CRect frame = PointFrame();
	if(frame.IsRectEmpty() || m_drag == Drag::PointSelect)
		return;
	Clip clip(dc, area);
	Frame(dc, frame, RGB(96, 104, 122));
	for(const Side side : {Side::Left, Side::Top, Side::Right, Side::Bottom})
	{
		const CRect grip = FrameGrip(frame, side);
		if(grip.IsRectEmpty())
			continue;
		const bool hot = m_drag == Drag::PointScale ? m_scaleSide == side : m_drag == Drag::None && FrameAt(m_mouse) == side;
		RoundBox(dc, grip, hot ? RGB(255, 206, 84) : RGB(222, 226, 234), RGB(29, 31, 37), S(3));
	}
}


// Границы темпа. Сами точки остаются на своём темпе.
void CTimelineWnd::EditRange()
{
	const auto *part = CurrentPart();
	CInputDlg low(this, _T("Lowest tempo of the graph, BPM:"), 32.0, 1000.0, static_cast<double>(part->low));
	if(low.DoModal() != IDOK)
		return;
	CInputDlg high(this, _T("Highest tempo of the graph, BPM:"), low.resultAsDouble, 1000.0, std::max(low.resultAsDouble, static_cast<double>(part->high)));
	if(high.DoModal() != IDOK)
		return;
	const uint16 index = Data().clips[m_current].part;
	Change([&](Timeline::Data &data)
	{
		auto &p = data.parts[index];
		const float newLow = static_cast<float>(low.resultAsDouble), newHigh = static_cast<float>(high.resultAsDouble);
		for(auto &point : p.points)
		{
			point.value = newHigh > newLow ? std::clamp((p.low + (p.high - p.low) * point.value - newLow) / (newHigh - newLow), 0.0f, 1.0f) : 0.0f;
			if(newHigh > newLow)
				point.pen.Scale(1, (p.high - p.low) / (newHigh - newLow));
		}
		p.low = newLow;
		p.high = newHigh;
	});
	SongChanged();
}


void CTimelineWnd::DrawGraph(CDC &dc)
{
	const auto &part = *CurrentPart();
	const CRect ruler = NoteRuler(), area = GraphArea(), hold = HoldButton(), range = RangeButton();
	const COLORREF color = GraphColor(part.target);
	const auto button = [&](const CRect &r, const CString &text, bool on, bool enabled)
	{
		RoundBox(dc, r, on ? ButtonOn : Button, Panel, S(4));
		DrawText(dc, text, r, enabled ? Text : Dim, DT_CENTER);
	};
	DrawEditorName(dc, TargetName(part.target), color, TargetExists(part.target) ? Text : RGB(222, 110, 98));
	button(DrawButton(), _T("Draw"), m_drawMode, true);
	button(hold, _T("Hold"), !m_points.empty() && *m_points.begin() < part.points.size() && part.points[*m_points.begin()].hold, !m_points.empty());
	button(SmoothButton(), _T("Smooth"), IsSmoothGraph(), !part.points.empty());
	if(part.target.type == TargetType::Tempo)
	{
		CString text;
		text.Format(_T("%g - %g BPM"), part.low, part.high);
		button(range, text, false, true);
	}
	dc.FillSolidRect(CRect(EditorLeft(), ruler.top, area.right, ruler.bottom), Panel);
	dc.FillSolidRect(CRect(EditorLeft(), area.top, area.left, area.bottom), Panel);
	dc.FillSolidRect(area, RGB(29, 31, 37));
	{
		Clip clip(dc, CRect(area.left, ruler.top, area.right, area.bottom));
		for(int i = 0; i <= 4; i++)
			dc.FillSolidRect(area.left, ValueY(i / 4.0), area.Width(), 1, i == 2 ? RGB(66, 71, 82) : RGB(50, 54, 63));
		DrawTimeGrid(dc, area, area.bottom);
	}
	for(int i = 0; i <= 4; i++)
	{
		const int y = ValueY(i / 4.0);
		CString text = ValueText(part, i / 4.0f);
		text.Replace(_T(" BPM"), _T(""));
		text.Replace(_T(".0"), _T(""));
		DrawText(dc, text, CRect(EditorLeft(), y - S(8), area.left - S(4), y + S(8)), Dim, DT_RIGHT);
	}
	DrawGraphLine(dc, area, NoteX(0), NoteX(part.length), RGB(29, 31, 37));
	DrawPointFrame(dc, area);
}


// Сама линия с точками: между from и to на экране.
void CTimelineWnd::DrawGraphLine(CDC &dc, const CRect &area, int from, int to, COLORREF back)
{
	const auto &part = *CurrentPart();
	if(part.points.empty())
		return;
	// Крайняя левая точка видна целиком.
	Clip clip(dc, CRect(std::max<int>(area.left, from) - S(6), area.top, std::min<int>(area.right, to + S(6)), area.bottom));
	const COLORREF color = GraphColor(part.target);
	const int end = std::min<int>(area.right, to);
	const COLORREF fill = Mix(color, back, 22);
	std::vector<CPoint> line;
	SmoothWave::Edges edges;
	const int first = std::max<int>(area.left, from);
	for(int x = first; x <= end; x++)
	{
		const double value = part.Value(std::clamp(XNote(x), 0.0, static_cast<double>(part.length)), x == end);
		const int y = ValueY(value);
		SmoothWave::Add(edges, ExactY(value), ExactY(value));
		dc.FillSolidRect(x, y, 1, area.bottom - y, fill);
		line.push_back(CPoint(x, y));
	}
	if(SmoothWave::Available)
	{
		SmoothWave::Draw(dc, first, edges, static_cast<float>(S(2)), color);
	} else if(line.size() > 1)
	{
		CPen pen(PS_SOLID, S(2), color);
		auto *old = dc.SelectObject(&pen);
		dc.Polyline(line.data(), static_cast<int>(line.size()));
		dc.SelectObject(old);
	}
	// Пока линия рисуется, точек на ней слишком много.
	if(m_drag == Drag::PointDraw)
		return;
	for(size_t i = 0; i + 1 < part.points.size() && !m_drawMode; i++)
	{
		const auto &a = part.points[i], &b = part.points[i + 1];
		if(a.hold || a.value == b.value || NoteX(b.time) - NoteX(a.time) < S(24))
			continue;
		const double middle = (static_cast<double>(a.time) + b.time) / 2;
		const CPoint at(NoteX(middle), ValueY(part.Value(middle)));
		if(at.x < from || at.x > to)
			continue;
		dc.FillSolidRect(CRect(at.x - S(2), at.y - S(2), at.x + S(3), at.y + S(3)), back);
		Frame(dc, CRect(at.x - S(3), at.y - S(3), at.x + S(4), at.y + S(4)), color);
	}
	if(!m_drawMode && PensShown())
	{
		for(const size_t i : m_points)
		{
			if(i >= part.points.size())
				break;
			const auto &p = part.points[i];
			const auto pen = Timeline::PenOf(part.points, i);
			const float x = static_cast<float>(NoteX(p.time)), y = ExactY(p.value);
			if(pen.HasOut())
				DrawPen(dc, x, y, static_cast<float>(NoteX(static_cast<double>(p.time) + pen.outTime)), ExactY(static_cast<double>(p.value) + pen.outValue));
			if(pen.HasIn())
				DrawPen(dc, x, y, static_cast<float>(NoteX(static_cast<double>(p.time) + pen.inTime)), ExactY(static_cast<double>(p.value) + pen.inValue));
		}
	}
	for(size_t i = 0; i < part.points.size(); i++)
	{
		const CPoint at = PointPos(part.points[i]);
		if(at.x < std::max<int>(area.left, from) - S(8) || at.x > std::min<int>(area.right, to) + S(8))
			continue;
		const bool selected = m_points.count(i) != 0;
		CBrush brush(selected ? RGB(255, 255, 255) : color);
		CPen pen(PS_SOLID, 1, RGB(20, 22, 26));
		auto *oldBrush = dc.SelectObject(&brush);
		auto *oldPen = dc.SelectObject(&pen);
		dc.Ellipse(at.x - S(5), at.y - S(5), at.x + S(6), at.y + S(6));
		dc.SelectObject(oldBrush);
		dc.SelectObject(oldPen);
	}
	// Значение выбранной точки — рядом с ней.
	const size_t labelled = m_drag == Drag::PointMove ? m_dragPoint : m_points.size() == 1 ? *m_points.begin() : part.points.size();
	if(labelled < part.points.size() && NoteX(part.points[labelled].time) >= from - S(8) && NoteX(part.points[labelled].time) <= to + S(8))
	{
		const CPoint at = PointPos(part.points[labelled]);
		const CString text = ValueText(part, part.points[labelled].value);
		const int width = dc.GetTextExtent(text).cx + S(10), height = S(18);
		int x = at.x + S(10), y = at.y - S(24);
		if(x + width > area.right)
			x = at.x - S(10) - width;
		if(y < area.top)
			y = at.y + S(8);
		dc.FillSolidRect(x, y, width, height, RGB(12, 13, 16));
		DrawText(dc, text, CRect(x, y, x + width, y + height), RGB(255, 255, 255), DT_CENTER);
	}
}


////////////////////////////////////////////////////////////////////////////////
// Сэмплы на дорожках

CRect CTimelineWnd::FitButton() const { return AudioButton(0); }
CRect CTimelineWnd::PitchButton() const { return AudioButton(1); }
CRect CTimelineWnd::KeepButton() const { return AudioButton(2); }
CRect CTimelineWnd::MethodButton() const { return AudioButton(3); }
CRect CTimelineWnd::SpeedButton() const { return AudioButton(4); }
CRect CTimelineWnd::LevelButton() const { return AudioButton(5); }
CRect CTimelineWnd::AudioButton(size_t index) const
{
	return EditorButton({
		{_T("Fit to Beats"), _T("Fit: 88.88 beats")},
		{_T("Pitch: +88.88"), _T("Pitch: tempo")},
		{_T("Keep Pitch")},
		{_T("Method: Fast"), _T("Method: Smooth"), _T("Method: Sharp")},
		{_T("Speed: 88.88%"), _T("Speed: tempo")},
		{_T("Volume: 888%")}}, index);
}


Timeline::Crossfade CTimelineWnd::CrossfadeOf(const Timeline::Clip &clip) const
{
	const auto &parts = Data().parts;
	auto cross = Data().CrossfadeOf(clip);
	const auto same = [&](const Timeline::Clip *a, const Timeline::Clip *b)
	{
		if(!a || !b)
			return false;
		const auto &p = parts[a->part], &q = parts[b->part];
		const auto *sample = PartSample(p);
		return sample && p.target == q.target && p.pitch == q.pitch && p.speed == q.speed && (!p.FitsBeats() || p.length == q.length)
			&& std::abs(SourceAt(p, *a, b->start - a->start) - b->source) < sample->nC5Speed * 0.002;
	};
	cross.inLinear = same(cross.before, &clip);
	cross.outLinear = same(&clip, cross.after);
	return cross;
}


const ModSample *CTimelineWnd::PartSample(const Timeline::Part &part) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(!part.IsAudio() || part.target.index < 1 || part.target.index > sndFile.GetNumSamples())
		return nullptr;
	const ModSample &sample = sndFile.GetSample(part.target.index);
	return sample.HasSampleData() ? &sample : nullptr;
}


CString CTimelineWnd::PartName(const Timeline::Part &part) const
{
	if(part.IsGraph())
		return TargetName(part.target);
	if(part.IsPattern())
		return PatternName(part.target.index);
	if(!part.IsAudio())
		return InstrumentName(part.instrument);
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(!PartSample(part))
		return Lang::Tr(_T("(no sample)"));
	CString name = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.GetSampleName(part.target.index));
	if(name.IsEmpty())
		name = Lang::Tr(MPT_CFORMAT("Sample {}")(part.target.index));
	return name;
}


COLORREF CTimelineWnd::ClipColor(const Timeline::Clip &clip) const
{
	const auto &data = Data();
	const uint32 own = clip.track < data.tracks.size() ? data.tracks[clip.track].color : 0;
	return own ? own & 0xFFFFFF : PartColor(data.parts[clip.part]);
}


COLORREF CTimelineWnd::PartColor(const Timeline::Part &part) const
{
	if(part.IsPattern())
		return PatternColor(part.target.index);
	return part.IsGraph() ? GraphColor(part.target) : Color(part.IsAudio() ? static_cast<INSTRUMENTINDEX>(part.target.index) : part.instrument);
}


double CTimelineWnd::SourceAt(const Timeline::Part &part, const Timeline::Clip &clip, double ticks) const
{
	const auto *sample = PartSample(part);
	if(!sample)
		return clip.source;
	if(part.FitsBeats())
		return clip.source + ticks / part.length * sample->nLength;
	return clip.source + (Timeline::BeatToTime(m_rows, (clip.start + ticks) / Beat) - Timeline::BeatToTime(m_rows, clip.start / Beat)) * part.AudioRate(*sample, 1.0);
}


double CTimelineWnd::TicksAt(const Timeline::Part &part, const Timeline::Clip &clip, double source) const
{
	const auto *sample = PartSample(part);
	if(!sample)
		return clip.length;
	if(part.FitsBeats())
		return (source - clip.source) / sample->nLength * part.length;
	const double time = Timeline::BeatToTime(m_rows, clip.start / Beat) + (source - clip.source) / std::max(1.0, part.AudioRate(*sample, 1.0));
	return Timeline::TimeToBeat(m_rows, time) * Beat - clip.start;
}


std::pair<float, float> CTimelineWnd::SampleRange(SAMPLEINDEX index, double from, double to) const
{
	constexpr SmpLength Block = 256;
	const ModSample &sample = m_doc.GetSoundFile().GetSample(index);
	const auto scan = [&sample](SmpLength a, SmpLength b)
	{
		const int channels = sample.GetNumChannels();
		int low = int32_max, high = int32_min;
		const auto run = [&](const auto *data)
		{
			for(size_t i = static_cast<size_t>(a) * channels; i < static_cast<size_t>(b) * channels; i++)
			{
				low = std::min<int>(low, data[i]);
				high = std::max<int>(high, data[i]);
			}
		};
		const float scale = sample.uFlags[CHN_16BIT] ? 1.0f / 32768 : 1.0f / 128;
		if(sample.uFlags[CHN_16BIT])
			run(sample.sample16());
		else
			run(sample.sample8());
		return low > high ? std::pair{0.0f, 0.0f} : std::pair{low * scale, high * scale};
	};
	if(to <= 0 || from >= sample.nLength)
		return {0.0f, 0.0f};
	const SmpLength a = static_cast<SmpLength>(std::max(from, 0.0)), b = std::min(sample.nLength, static_cast<SmpLength>(std::min(to, 4e9)) + 1);
	if(b - a < Block * 2)
		return scan(a, b);
	auto &peaks = m_peaks[index];
	if(peaks.data != sample.samplev() || peaks.length != sample.nLength)
	{
		peaks.data = sample.samplev();
		peaks.length = sample.nLength;
		peaks.blocks.clear();
		peaks.blocks.reserve(sample.nLength / Block + 1);
		for(SmpLength i = 0; i < sample.nLength; i += std::min(Block, sample.nLength - i))
			peaks.blocks.push_back(scan(i, i + std::min(Block, sample.nLength - i)));
	}
	std::pair<float, float> range{1.0f, -1.0f};
	for(size_t i = a / Block; i <= (b - 1) / Block && i < peaks.blocks.size(); i++)
	{
		range.first = std::min(range.first, peaks.blocks[i].first);
		range.second = std::max(range.second, peaks.blocks[i].second);
	}
	return range;
}


void CTimelineWnd::DrawWave(CDC &dc, const CRect &area, const Timeline::Part &part, const Timeline::Clip &clip, const std::function<double(int)> &ticks, COLORREF color, bool plain) const
{
	if(!PartSample(part) || area.Height() < 2)
		return;
	CRect box;
	dc.GetClipBox(box);
	const int middle = (area.top + area.bottom) / 2;
	const double half = area.Height() / 2.0;
	const int right = std::min(area.right, box.right);
	int x = std::max(area.left, box.left);
	const auto cross = CrossfadeOf(clip);
	const double length = PartSample(part)->nLength;
	double from = SourceAt(part, clip, ticks(x));
	SmoothWave::Edges edges;
	int first = x;
	for(; x < right; x++)
	{
		const double at = ticks(x), to = SourceAt(part, clip, ticks(x + 1));
		if(at >= clip.length)
			break;
		if(at >= 0)
		{
			const auto range = part.IsReversed() ? SampleRange(part.target.index, length - to, length - from) : SampleRange(part.target.index, from, to);
			const double gain = plain ? half : clip.Gain(clip.start + at, cross) * half;
			const auto y = [&](float value) { return middle - static_cast<int>(std::lround(std::clamp(value * clip.boost, -1.0f, 1.0f) * gain)); };
			const int top = y(range.second), bottom = y(range.first);
			if(SmoothWave::Available)
			{
				const auto exact = [&](float value) { return static_cast<float>(middle + 0.5 - std::clamp(value * clip.boost, -1.0f, 1.0f) * gain); };
				if(edges.empty())
					first = x;
				SmoothWave::Add(edges, exact(range.second), exact(range.first));
			} else
				dc.FillSolidRect(x, top, 1, std::max(1, bottom - top), color);
		}
		from = to;
	}
	SmoothWave::Draw(dc, first, edges, 1.0f, color);
}


void CTimelineWnd::DrawAudio(CDC &dc)
{
	const auto &part = *CurrentPart();
	const auto &clip = Data().clips[m_current];
	const CRect ruler = NoteRuler(), area = GraphArea();
	const COLORREF color = PartColor(part);
	const auto button = [&](const CRect &r, const CString &text, bool on, bool enabled = true)
	{
		RoundBox(dc, r, on ? ButtonOn : Button, Panel, S(4));
		DrawText(dc, text, r, enabled ? Text : Dim, DT_CENTER);
	};
	DrawEditorName(dc, PartName(part), color, PartSample(part) ? Text : RGB(222, 110, 98));
	CString text = _T("Fit to Beats");
	if(part.FitsBeats())
		text.Format(_T("Fit: %g beats"), std::round(part.length / Beat * 1000) / 1000);
	button(FitButton(), text, part.FitsBeats());
	text.Format(_T("Pitch: %+g"), std::round(part.pitch * 100) / 100);
	const bool tempoPitch = part.FitsBeats() && !part.KeepsPitch();
	button(PitchButton(), tempoPitch ? CString(_T("Pitch: tempo")) : text, false, !tempoPitch);
	button(KeepButton(), _T("Keep Pitch"), part.KeepsPitch());
	const bool high = part.KeepsPitch() && (part.target.param & Timeline::AudioMethods);
	const float ready = high ? m_doc.GetSoundFile().TimelineRenderProgress(clip) : -1.0f;
	if(ready >= 0 && ready < 1)
		text.Format(_T("Method: %d%%"), static_cast<int>(ready * 100));
	else
		text = !high ? _T("Method: Fast") : part.IsSmooth() ? _T("Method: Smooth") : _T("Method: Sharp");
	button(MethodButton(), text, high, part.KeepsPitch());
	text.Format(_T("Speed: %.4g%%"), (part.KeepsPitch() ? part.speed : std::exp2(part.pitch / 12.0)) * 100);
	button(SpeedButton(), part.FitsBeats() ? CString(_T("Speed: tempo")) : text, false, !part.FitsBeats());
	text.Format(_T("Volume: %.0f%%"), clip.volume * 100);
	button(LevelButton(), text, false);
	dc.FillSolidRect(CRect(EditorLeft(), ruler.top, area.right, ruler.bottom), Panel);
	dc.FillSolidRect(CRect(EditorLeft(), area.top, area.left, area.bottom), Panel);
	dc.FillSolidRect(area, RGB(29, 31, 37));
	{
		Clip inner(dc, CRect(area.left, ruler.top, area.right, area.bottom));
		DrawTimeGrid(dc, area, area.bottom);
		dc.FillSolidRect(area.left, (area.top + area.bottom) / 2, area.Width(), 1, Bar);
		CRect wave = area;
		wave.DeflateRect(0, S(9));
		// Бледно — запись как есть, поверх — какой она станет с громкостью и фейдами.
		DrawWave(dc, wave, part, clip, [&](int x) { return XNote(x); }, Mix(color, RGB(29, 31, 37), 24), true);
		DrawWave(dc, wave, part, clip, [&](int x) { return XNote(x); }, Mix(color, Back, 80));
		// Громкость и фейды.
		const auto cross = CrossfadeOf(clip);
		const CPoint handles[] = {{NoteX(clip.fadeIn), ValueY(clip.volume)}, {NoteX(clip.length - clip.fadeOut), ValueY(clip.volume)}};
		std::vector<CPoint> line;
		// Наложение кривое — по точкам; остальное — прямые.
		std::set<double> times{0.0, static_cast<double>(clip.length)};
		if(cross.in <= 0)
			times.insert(clip.fadeIn);
		if(cross.out <= 0)
			times.insert(clip.length - clip.fadeOut);
		for(int i = 0; i <= 16; i++)
		{
			if(cross.in > 0 || clip.inShape > Timeline::FadeShape::Linear)
				times.insert((cross.in > 0 ? cross.in : clip.fadeIn) * i / 16);
			if(cross.out > 0 || clip.outShape > Timeline::FadeShape::Linear)
				times.insert(clip.length - (cross.out > 0 ? cross.out : clip.fadeOut) * i / 16);
		}
		for(const double t : times)
			line.push_back(CPoint(NoteX(t), ValueY(clip.Gain(clip.start + t, cross))));
		CPen pen(PS_SOLID, 2, RGB(240, 210, 110));
		auto *old = dc.SelectObject(&pen);
		dc.Polyline(line.data(), static_cast<int>(line.size()));
		dc.SelectObject(old);
		for(int i = 0; i < 2; i++)
			if((i ? cross.out : cross.in) <= 0)
				dc.FillSolidRect(handles[i].x - S(4), handles[i].y - S(4), S(8), S(8), RGB(255, 236, 170));
	}
	for(int i = 0; i <= 2; i++)
	{
		text.Format(_T("%d%%"), i * 50);
		DrawText(dc, text, CRect(EditorLeft(), ValueY(i / 2.0) - S(8), area.left - S(4), ValueY(i / 2.0) + S(8)), Dim, DT_RIGHT);
	}
}


CTimelineWnd::Drag CTimelineWnd::AudioDragAt(CPoint point) const
{
	if(!IsAudio() || !GraphArea().PtInRect(point))
		return Drag::None;
	const auto &clip = Data().clips[m_current];
	const int y = std::abs(ValueY(clip.volume) - static_cast<int>(point.y));
	// Где сегменты наложены, фейд задаёт наложение.
	const auto cross = CrossfadeOf(clip);
	const int in = cross.in > 0 ? INT_MAX : std::abs(NoteX(clip.fadeIn) - static_cast<int>(point.x)), out = cross.out > 0 ? INT_MAX : std::abs(NoteX(clip.length - clip.fadeOut) - static_cast<int>(point.x));
	if(y <= S(9) && std::min(in, out) <= S(9))
		return in <= out ? Drag::FadeIn : Drag::FadeOut;
	if(y <= S(6) && XNote(point.x) >= clip.fadeIn && XNote(point.x) <= clip.length - clip.fadeOut)
		return Drag::ClipVolume;
	return Drag::None;
}


CTimelineWnd::Drag CTimelineWnd::ClipFadeAt(size_t index, CPoint point) const
{
	const auto &clip = Data().clips[index];
	const CRect r = ClipRect(clip);
	if(!Data().parts[clip.part].IsAudio() || !m_clips.count(index) || r.Width() < S(24) || point.y >= r.top + S(9) || !Tracks().PtInRect(point))
		return Drag::None;
	const auto cross = CrossfadeOf(clip);
	const auto distance = [&](double ticks) { return std::abs(BeatX((clip.start + ticks) / Beat) - static_cast<int>(point.x)); };
	const int in = cross.in > 0 ? INT_MAX : distance(clip.fadeIn), out = cross.out > 0 ? INT_MAX : distance(static_cast<double>(clip.length) - clip.fadeOut);
	if(std::min(in, out) > S(7))
		return Drag::None;
	return in <= out ? Drag::ClipFadeIn : Drag::ClipFadeOut;
}


CTimelineWnd::FadeSpot CTimelineWnd::FadeAt(CPoint point) const
{
	const auto &clips = Data().clips;
	const CRect tracks = Tracks();
	const bool editor = IsAudio() && GraphArea().PtInRect(point);
	if(!editor && !tracks.PtInRect(point))
		return {};
	const int track = TrackAt(point.y);
	const double time = editor ? clips[m_current].start + XNote(point.x) : XBeat(point.x) * Beat;
	// Узкому фейду — ещё пара точек по бокам.
	const double extra = S(3) / (editor ? m_notePxPerBeat : m_pxPerBeat) * Beat;
	for(int i = static_cast<int>(clips.size()) - 1; i >= 0; i--)
	{
		const auto &clip = clips[i];
		const double start = clip.start, end = start + clip.length;
		if(!Data().parts[clip.part].IsAudio() || time < start - extra || time > end + extra || (editor ? i != m_current : clip.track != track))
			continue;
		// В заголовке сегмента — его обычное меню.
		if(!editor && point.y < ClipRect(clip).top + S(14))
			continue;
		const auto cross = CrossfadeOf(clip);
		if(cross.in > 0 && time <= start + cross.in + extra)
			return {static_cast<int>(cross.before - clips.data()), i};
		if(cross.out > 0 && time >= end - cross.out - extra)
			return {i, static_cast<int>(cross.after - clips.data())};
		if(cross.in <= 0 && clip.fadeIn > 0 && time <= start + clip.fadeIn)
			return {-1, i};
		if(cross.out <= 0 && clip.fadeOut > 0 && time >= end - clip.fadeOut)
			return {i, -1};
	}
	return {};
}


// Картинка для меню: спад, нарастание или обе кривые; слева точка у выбранной — галочку рядом с картинкой Windows не рисует.
static HBITMAP FadeIcon(CSize size, int left, bool selected, double thickness, std::optional<Timeline::FadeShape> out, std::optional<Timeline::FadeShape> in)
{
	BITMAPINFO info{};
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = size.cx;
	info.bmiHeader.biHeight = -size.cy;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	uint32 *pixels = nullptr;
	const HBITMAP bitmap = ::CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&pixels), nullptr, 0);
	if(!bitmap || !pixels)
		return bitmap;
	const double width = size.cx - left - 1, height = size.cy - 1 - thickness;
	const auto coverage = [&](double x, double y, Timeline::FadeShape shape, bool falling)
	{
		const auto value = [&](double at) { return thickness / 2 + (1.0 - Timeline::FadeCurve(falling ? 1.0 - at / width : at / width, shape)) * height; };
		const double slope = value(std::min(x + 0.5, width)) - value(std::max(x - 0.5, 0.0));
		return std::clamp(0.5 + thickness / 2 - std::abs(y - value(x)) / std::sqrt(1.0 + slope * slope), 0.0, 1.0);
	};
	for(int y = 0; y < size.cy; y++)
	{
		for(int x = 0; x < size.cx; x++)
		{
			double a = 0;
			if(x >= left)
				a = std::max(out ? coverage(x - left, y, *out, true) : 0.0, in ? coverage(x - left, y, *in, false) : 0.0);
			else if(selected)
				a = std::clamp(left * 0.25 + 0.5 - std::hypot(x - left * 0.35, y - (size.cy - 1) / 2.0), 0.0, 1.0);
			const auto part = [a](int c) { return static_cast<uint32>(std::lround(c * a)); };
			pixels[y * size.cx + x] = part(255) << 24 | part(GetRValue(Accent)) << 16 | part(GetGValue(Accent)) << 8 | part(GetBValue(Accent));
		}
	}
	return bitmap;
}


void CTimelineWnd::FadeMenu(const FadeSpot &spot, CPoint point)
{
	using Timeline::FadeShape;
	static constexpr const TCHAR *names[] = {_T("Automatic"), _T("Linear"), _T("Fast"), _T("Slow"), _T("Smooth"), _T("Sharp")};
	static_assert(std::size(names) == static_cast<size_t>(FadeShape::Count));
	const auto &clips = Data().clips;
	const bool cross = spot.out >= 0 && spot.in >= 0;
	const FadeShape out = spot.out >= 0 ? clips[spot.out].outShape : FadeShape::Auto, in = spot.in >= 0 ? clips[spot.in].inShape : FadeShape::Auto;
	// Что значит «автоматически» именно здесь.
	const bool linear = !cross || CrossfadeOf(clips[spot.in]).inLinear;
	const auto shown = [linear](FadeShape shape) { return shape != FadeShape::Auto ? shape : linear ? FadeShape::Linear : FadeShape::Fast; };

	std::vector<HBITMAP> icons;
	const auto fill = [&](CMenu &menu, UINT first, bool useOut, bool useIn)
	{
		menu.CreatePopupMenu();
		const bool both = useOut && useIn;
		// У одиночного фейда автоматический — это и есть прямой.
		for(int i = cross ? 0 : 1; i < static_cast<int>(FadeShape::Count); i++)
		{
			const auto shape = static_cast<FadeShape>(i);
			const auto same = [&](FadeShape now) { return cross ? now == shape : shown(now) == shape; };
			const bool selected = (!useOut || same(out)) && (!useIn || same(in));
			menu.AppendMenu(MF_STRING | (selected ? MF_CHECKED : 0), first + i, names[i]);
			icons.push_back(FadeIcon(CSize(S(both ? 42 : 34), S(15)), S(12), selected, S(2) * 0.75, useOut ? std::optional{shown(shape)} : std::nullopt, useIn ? std::optional{shown(shape)} : std::nullopt));
			MENUITEMINFO info{sizeof(info)};
			info.fMask = MIIM_BITMAP;
			info.hbmpItem = icons.back();
			::SetMenuItemInfo(menu, first + i, FALSE, &info);
		}
	};
	CMenu menu, left, right;
	fill(menu, 100, spot.out >= 0, spot.in >= 0);
	if(cross)
	{
		fill(left, 200, true, false);
		fill(right, 300, false, true);
		menu.AppendMenu(MF_SEPARATOR);
		menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(left.m_hMenu), _T("Fade &Out"));
		menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(right.m_hMenu), _T("Fade &In"));
	}
	const CPoint at = ScreenPos(point);
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	// Подменю уничтожит само меню.
	left.Detach();
	right.Detach();
	menu.DestroyMenu();
	for(const HBITMAP icon : icons)
		::DeleteObject(icon);
	if(!id)
		return;
	const auto shape = static_cast<FadeShape>(id % 100);
	Change([&](Timeline::Data &data)
	{
		if(spot.out >= 0 && id < 300)
			data.clips[spot.out].outShape = shape;
		if(spot.in >= 0 && id / 100 != 2)
			data.clips[spot.in].inShape = shape;
	});
}


// Файл — в новый слот сэмпла. 0 — не вышло.
SAMPLEINDEX CTimelineWnd::LoadSample(CModDoc &doc, const mpt::PathString &path, CWnd *report)
{
	CWaitCursor wait;
	CSoundFile &sndFile = doc.GetSoundFile();
	mpt::IO::InputFile input(path, TrackerSettings::Instance().MiscCacheCompleteFileBeforeLoading);
	FileReader file = input.IsValid() ? GetFileReader(input) : FileReader();
	const SAMPLEINDEX count = sndFile.GetNumSamples();
	const SAMPLEINDEX index = file.IsValid() ? doc.InsertSample() : SAMPLEINDEX_INVALID;
	if(!file.IsValid() && report)
		Reporting::Error(_T("Cannot open the file:\n") + path.ToCString(), _T("Timeline"), report);
	if(index == SAMPLEINDEX_INVALID)
		return 0;
	auto &sample = sndFile.GetSample(index);
	bool ok;
	{
		CriticalSection cs;
		sndFile.m_szNames[index] = "";
		ok = sndFile.ReadSampleFromFile(index, file, TrackerSettings::Instance().m_MayNormalizeSamplesOnLoad, report != nullptr) && (sample.HasSampleData() || (!report && sample.uFlags[CHN_ADLIB]));
		if(!ok)
		{
			sndFile.DestroySample(index);
			sample.Initialize(sndFile.GetType());
			sndFile.m_szNames[index] = "";
			sndFile.m_nSamples = count;
		} else
		{
			doc.AdoptSampleVolume(index);
		}
	}
	if(!ok)
	{
		if(report)
			Reporting::Error(_T("This is not an audio file the tracker can read:\n") + path.ToCString(), _T("Timeline"), report);
		return 0;
	}
	// Та же запись уже есть в песне: второй копии не нужно.
	for(SAMPLEINDEX i = 1; i <= count; i++)
	{
		const auto &other = sndFile.GetSample(i);
		if(i == index || !other.HasSampleData() || other.nLength != sample.nLength || other.nC5Speed != sample.nC5Speed || other.GetBytesPerSample() != sample.GetBytesPerSample() || other.GetNumChannels() != sample.GetNumChannels()
			|| std::memcmp(other.samplev(), sample.samplev(), sample.GetSampleSizeInBytes()))
			continue;
		{
			CriticalSection cs;
			sndFile.DestroySample(index);
			sample.Initialize(sndFile.GetType());
			sndFile.m_szNames[index] = "";
			sndFile.m_nSamples = count;
		}
		doc.UpdateAllViews(nullptr, SampleHint(index).Info().Data().Names());
		return i;
	}
	mpt::PathString name;
	path.SplitPath(nullptr, nullptr, nullptr, &name, nullptr);
	if(sndFile.m_szNames[index].empty())
		sndFile.m_szNames[index] = mpt::ToCharset(mpt::Charset::Locale, name.ToUnicode());
	if(sample.filename.empty())
		sample.filename = mpt::ToCharset(mpt::Charset::Locale, name.ToUnicode());
	sample.uFlags.reset(SMP_KEEPONDISK);
	sndFile.SetSamplePath(index, path);
	if(sndFile.GetType() == MOD_TYPE_XM && !sample.uFlags[CHN_PANNING])
	{
		sample.nPan = 128;
		sample.uFlags.set(CHN_PANNING);
	}
	doc.SetModified();
	doc.UpdateAllViews(nullptr, SampleHint(index).Info().Data().Names());
	return index;
}


void CTimelineWnd::CreateAudio(int track, double beat, SAMPLEINDEX index)
{
	Timeline::Part part;
	part.target = {TargetType::Audio, index};
	const auto *sample = PartSample(part);
	if(!sample || track >= static_cast<int>(Timeline::MaxTracks))
		return;
	Timeline::Clip clip;
	clip.track = static_cast<uint16>(track);
	clip.start = std::max(0, static_cast<int32>(std::floor(beat * Beat / SnapClip())) * SnapClip());
	clip.length = part.length = static_cast<int32>(std::clamp(std::ceil(TicksAt(part, clip, sample->nLength)), 1.0, 1e8));
	Change([&](Timeline::Data &data)
	{
		if(data.parts.size() >= Timeline::MaxParts || data.clips.size() >= Timeline::MaxClips)
			return;
		EnsureTracks(data, track + 1);
		clip.part = static_cast<uint16>(data.parts.size());
		data.parts.push_back(part);
		data.clips.push_back(clip);
	});
	if(!Data().clips.empty() && Data().clips.back() == clip)
		SelectClip(static_cast<int>(Data().clips.size()) - 1);
	UpdateScrollBar();
}


// Несколько файлов ложатся на дорожки одна под другой.
void CTimelineWnd::AddAudioFiles(int track, double beat, const std::vector<mpt::PathString> &files)
{
	if(files.empty() || !EnsureFormat())
		return;
	for(const auto &file : files)
		if(const SAMPLEINDEX sample = LoadSample(m_doc, file, this); sample)
			CreateAudio(track++, beat, sample);
}


void CTimelineWnd::OnDropFiles(HDROP drop)
{
	CPoint point;
	::DragQueryPoint(drop, &point);
	std::vector<mpt::PathString> files;
	const UINT count = ::DragQueryFile(drop, UINT(-1), nullptr, 0);
	for(UINT i = 0; i < count; i++)
	{
		std::vector<TCHAR> name(::DragQueryFile(drop, i, nullptr, 0) + 1, _T('\0'));
		if(::DragQueryFile(drop, i, name.data(), static_cast<UINT>(name.size())))
			files.push_back(mpt::PathString::FromNative(name.data()));
	}
	::DragFinish(drop);
	const CRect tracks = Tracks();
	if(m_drag != Drag::None || !tracks.PtInRect(point))
		return;
	GetTopLevelParent()->SetForegroundWindow();
	AddAudioFiles(TrackAt(point.y), XBeat(point.x), files);
}


// Сэмпл или файл из дерева трекера.
LRESULT CTimelineWnd::OnDragonDropping(WPARAM drop, LPARAM lParam)
{
	const auto &info = *reinterpret_cast<const DRAGONDROP *>(lParam);
	const bool sample = info.dropType == DRAGONDROP_SAMPLE && info.sndFile && info.dropItem >= 1 && info.dropItem <= info.sndFile->GetNumSamples()
		&& info.sndFile->GetSample(static_cast<SAMPLEINDEX>(info.dropItem)).HasSampleData();
	const bool pattern = info.dropType == DRAGONDROP_PATTERN && info.sndFile == &m_doc.GetSoundFile() && info.sndFile->Patterns.IsValidPat(static_cast<PATTERNINDEX>(info.dropItem));
	const bool instrument = info.dropType == DRAGONDROP_INSTRUMENT && info.sndFile && info.dropItem >= 1 && info.dropItem <= info.sndFile->GetNumInstruments() && info.sndFile->Instruments[info.dropItem];
	if(!sample && !pattern && !instrument && info.dropType != DRAGONDROP_SOUNDFILE)
		return FALSE;
	if(!drop)
		return TRUE;
	CPoint point;
	::GetCursorPos(&point);
	ScreenToClient(&point);
	const CRect tracks = Tracks();
	if(m_drag != Drag::None || !tracks.PtInRect(point))
		return FALSE;
	const int track = TrackAt(point.y);
	const double beat = XBeat(point.x);
	if(pattern)
	{
		CreatePattern(track, beat, static_cast<PATTERNINDEX>(info.dropItem));
		return TRUE;
	}
	if(instrument)
	{
		if(!EnsureFormat())
			return FALSE;
		INSTRUMENTINDEX index = static_cast<INSTRUMENTINDEX>(info.dropItem);
		if(info.sndFile != &m_doc.GetSoundFile())
		{
			index = m_doc.InsertInstrument(0);
			if(index == INSTRUMENTINDEX_INVALID)
				return FALSE;
			{
				CriticalSection cs;
				m_doc.GetSoundFile().ReadInstrumentFromSong(index, *info.sndFile, static_cast<INSTRUMENTINDEX>(info.dropItem));
				m_doc.AdoptInstrumentVolume(index);
			}
			m_doc.UpdateAllViews(nullptr, InstrumentHint(index).Info().Envelope().Names());
			m_doc.UpdateAllViews(nullptr, SampleHint().Info().Data().Names());
		}
		DropInstrument(track, point, index, false);
		return TRUE;
	}
	if(!sample)
	{
		AddAudioFiles(track, beat, {info.GetPath()});
		return TRUE;
	}
	if(!EnsureFormat())
		return FALSE;
	CSoundFile &sndFile = m_doc.GetSoundFile();
	SAMPLEINDEX index = static_cast<SAMPLEINDEX>(info.dropItem);
	if(info.sndFile != &sndFile)
	{
		index = m_doc.InsertSample();
		if(index == SAMPLEINDEX_INVALID)
			return FALSE;
		{
			CriticalSection cs;
			sndFile.ReadSampleFromSong(index, *info.sndFile, static_cast<SAMPLEINDEX>(info.dropItem));
			m_doc.AdoptSampleVolume(index);
		}
		m_doc.UpdateAllViews(nullptr, SampleHint(index).Info().Data().Names());
	}
	CreateAudio(track, beat, index);
	return TRUE;
}


void CTimelineWnd::Retime(Timeline::Data &data, uint16 index, const std::function<void(Timeline::Part &)> &fn) const
{
	auto &part = data.parts[index];
	const auto old = part;
	fn(part);
	part.length = std::clamp(part.length, int32(1), int32(1 << 28));
	part.pitch = std::clamp(part.pitch, -60.0f, 60.0f);
	for(auto &clip : data.clips)
	{
		if(clip.part != index)
			continue;
		const double length = TicksAt(part, clip, SourceAt(old, clip, clip.length));
		const double ratio = length / clip.length;
		clip.length = static_cast<int32>(std::clamp(std::round(length), 1.0, 2e8));
		clip.fadeIn = static_cast<int32>(std::min(clip.fadeIn * ratio, 2e8));
		clip.fadeOut = static_cast<int32>(std::min(clip.fadeOut * ratio, 2e8));
	}
}


void CTimelineWnd::SetPitch(double semitones)
{
	const uint16 index = Data().clips[m_current].part;
	Change([&](Timeline::Data &data) { Retime(data, index, [&](Timeline::Part &p) { p.pitch = static_cast<float>(semitones); }); });
	UpdateScrollBar();
}


bool CTimelineWnd::CanTranspose(bool notes) const
{
	if(notes)
		return IsNotes() && !m_notes.empty();
	return std::any_of(m_clips.begin(), m_clips.end(), [this](size_t i)
	{
		const auto &part = Data().parts[Data().clips[i].part];
		return !part.IsGraph() && !part.IsPattern();
	});
}


// Правка колесом или клавишей: быстрые шаги подряд — одна отмена.
void CTimelineWnd::StepChange(uint64 &last, Timeline::Data result)
{
	if(result == Data())
		return;
	const uint64 now = ::GetTickCount64();
	const bool merge = last && now - last < 800;
	Change([&](Timeline::Data &data) { data = std::move(result); });
	if(merge && m_undo.size() > 1)
	{
		m_undo.pop_back();
		if(m_undo.back() == Data())
		{
			// Вернулись к началу: отменять нечего, следующий шаг — уже новая правка.
			m_undo.pop_back();
			last = 0;
			return;
		}
	}
	last = m_undo.empty() ? 0 : now;
}


// Значения полосы у выделенных нот, все вместе.
void CTimelineWnd::StepValue(int by)
{
	if(IsLaneGraph())
	{
		for(; by; by += by > 0 ? -1 : 1)
			LaneKey(by > 0 ? VK_UP : VK_DOWN, false);
		return;
	}
	if(IsLaneBars())
		return StepBars(by);
	if(m_drag != Drag::None || !by || !CanTranspose(true) || !EnsureFormat())
		return;
	// Пока колесо крутят, отсчёт идёт от начала: дошедшие до края не теряют разницу с остальными.
	if(!m_valued || ::GetTickCount64() - m_valued >= 800 || m_valueLane != m_lane || m_valueBase.size() != m_notes.size())
	{
		m_valueBase = m_notes;
		m_valueLane = m_lane;
		m_valueShift = 0;
	}
	const auto moved = [&](int value, int step, int low, int high) { return std::clamp(value + (m_valueShift + by) * step, std::min(low, value), std::max(high, value)); };
	auto selected = m_valueBase;
	for(auto &note : selected)
	{
		switch(m_lane)
		{
		case Lane::Volume: note.volume = static_cast<uint8>(moved(note.volume, 4, 1, Timeline::MaxVolume)); break;
		case Lane::Pan: note.pan = static_cast<int8>(moved(note.pan, 4, -64, 64)); break;
		case Lane::Fine: note.fine = static_cast<int16>(moved(note.fine, 5, -100, 100)); break;
		case Lane::Glide:
			if(const int glide = moved(note.slide == Timeline::Slide::None ? 0 : note.glide, Timeline::TicksPerBeat / 16, 0, Timeline::TicksPerBeat * 2); note.slide != Timeline::Slide::None || glide > 0)
			{
				note.glide = glide;
				if(note.slide == Timeline::Slide::None)
					note.slide = Timeline::Slide::Glide;
			}
			break;
		case Lane::Vibrato: note.vibrato = static_cast<uint16>(moved(note.vibrato, 5, 0, 200)); break;
		case Lane::VibratoSpeed: note.vibratoSpeed = static_cast<uint8>(moved(note.vibratoSpeed, 2, 1, 120)); break;
		default: return;
		}
	}
	if(selected == m_notes)
		return;
	Timeline::Data result = Data();
	std::vector<char> taken(m_notes.size(), 0);
	for(auto &note : result.parts[result.clips[m_current].part].notes)
	{
		for(size_t i = 0; i < m_notes.size(); i++)
		{
			if(taken[i] || !(m_notes[i] == note))
				continue;
			taken[i] = 1;
			note = selected[i];
			break;
		}
	}
	const int shift = m_valueShift + by;
	StepChange(m_valued, std::move(result));
	m_valueShift = shift;
	m_notes = std::move(selected);
	Redraw();
}


// Инструмент выделенных нот на шаг дальше по списку: у каждой свой, высота остаётся. Удары переходят по своим строкам.
void CTimelineWnd::StepInstrument(int by)
{
	if(m_drag != Drag::None || !by || !CanTranspose(true) || !EnsureFormat())
		return;
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const auto &part = *CurrentPart();
	std::vector<Timeline::DrumRow> hits = part.drums;
	if(!IsDrums())
		std::copy_if(m_strip.begin(), m_strip.end(), std::back_inserter(hits), [](const auto &row) { return row.note != NOTE_NONE; });
	std::vector<INSTRUMENTINDEX> voices;
	const int count = sndFile.GetNumInstruments() ? sndFile.GetNumInstruments() : sndFile.GetNumSamples();
	for(int i = 1; i <= count; i++)
	{
		const auto ins = static_cast<INSTRUMENTINDEX>(i);
		const bool sounds = sndFile.GetNumInstruments() ? sndFile.Instruments[i] != nullptr : (sndFile.GetSample(static_cast<SAMPLEINDEX>(i)).HasSampleData() || sndFile.GetSample(static_cast<SAMPLEINDEX>(i)).uFlags[CHN_ADLIB]);
		if(sounds && !Timeline::Part::IsHit(hits, ins))
			voices.push_back(ins);
	}
	const auto within = [](ptrdiff_t at, size_t size) { return at >= 0 && at < static_cast<ptrdiff_t>(size); };
	bool fits = true;
	const auto step = [&](Timeline::Note &note)
	{
		const INSTRUMENTINDEX now = part.InstrumentOf(note);
		INSTRUMENTINDEX to = 0;
		if(IsDrums() || Timeline::Part::IsHit(hits, now))
		{
			auto row = std::find_if(hits.begin(), hits.end(), [&](const auto &r) { return r.instrument == now && r.note == note.note; });
			if(row == hits.end())
				row = std::find_if(hits.begin(), hits.end(), [&](const auto &r) { return r.instrument == now; });
			const ptrdiff_t at = row - hits.begin() + by;
			if(row == hits.end() || !within(at, hits.size()))
			{
				fits = false;
				return;
			}
			to = hits[at].instrument;
			note.note = hits[at].note;
		} else
		{
			const auto next = std::lower_bound(voices.begin(), voices.end(), now);
			// Инструмента уже нет в песне: шаг вперёд — на ближайший следующий
			const ptrdiff_t at = next - voices.begin() + by - (by > 0 && (next == voices.end() || *next != now) ? 1 : 0);
			if(!within(at, voices.size()))
			{
				fits = false;
				return;
			}
			to = voices[at];
		}
		note.instrument = to == part.instrument ? INSTRUMENTINDEX(0) : to;
	};
	auto selected = m_notes;
	for(auto &note : selected)
		step(note);
	Timeline::Data result = Data();
	for(auto &note : result.parts[result.clips[m_current].part].notes)
		if(NoteSelected(note))
			step(note);
	if(!fits || selected.empty())
		return;
	const INSTRUMENTINDEX shown = part.InstrumentOf(selected.front());

	StepChange(m_stepped, std::move(result));
	m_notes = std::move(selected);
	m_noteWasThere = true;
	m_pen = shown;
	UpdateStrip();
	Redraw();
}


void CTimelineWnd::Transpose(int cents, bool notes)
{
	if(m_drag != Drag::None || !CanTranspose(notes) || !EnsureFormat())
		return;
	Timeline::Data result = Data();
	auto selected = m_notes;
	bool fits = true;
	// Удары под клавишами остаются собой: мелодия едет без них.
	const auto shift = [&](std::vector<Timeline::Note> &list, const Timeline::Part &part, const std::vector<Timeline::DrumRow> &rows)
	{
		const bool drums = !part.drums.empty();
		for(auto &note : list)
			if(drums || !Timeline::Part::IsHit(rows, part.InstrumentOf(note)))
				fits = note.Transpose(cents, drums) && fits;
	};
	if(notes)
	{
		for(auto &note : result.parts[result.clips[m_current].part].notes)
			if(NoteSelected(note) && !IsHit(note))
				fits = note.Transpose(cents, IsDrums()) && fits;
		shift(selected, *CurrentPart(), m_strip);
	} else
	{
		std::map<uint16, std::vector<size_t>> parts;
		for(size_t i : m_clips)
			parts[result.clips[i].part].push_back(i);
		for(const auto &[old, clips] : parts)
		{
			if(result.parts[old].IsGraph() || result.parts[old].IsPattern())
				continue;
			// Невыделенные копии остаются при своей высоте.
			uint16 own = old;
			if(static_cast<size_t>(std::count_if(result.clips.begin(), result.clips.end(), [old = old](const auto &c) { return c.part == old; })) > clips.size())
			{
				if(result.parts.size() >= Timeline::MaxParts)
					return;
				own = static_cast<uint16>(result.parts.size());
				result.parts.push_back(Timeline::Part(result.parts[old]));
				for(size_t i : clips)
					result.clips[i].part = own;
			}
			auto &part = result.parts[own];
			if(part.IsAudio())
			{
				if(!part.KeepsPitch())
				{
					// Длина не меняется: дальше скорость живёт отдельно, и на слух сдвигается только высота.
					const auto *sample = PartSample(part);
					if(part.FitsBeats() && sample && sample->nC5Speed)
					{
						const double beat = result.clips[clips.front()].start / Beat, second = Timeline::BeatToTime(m_rows, beat + 1) - Timeline::BeatToTime(m_rows, beat);
						part.pitch = second > 0 ? static_cast<float>(12 * std::log2(part.AudioRate(*sample, second) / sample->nC5Speed)) : 0.0f;
						part.speed = 1.0f;
					} else
					{
						part.speed = std::exp2(part.pitch / 12.0f);
					}
					part.target.param |= Timeline::AudioStretch;
				}
				part.pitch = static_cast<float>(std::round((part.pitch + cents / 100.0) * 100) / 100);
				fits = fits && std::abs(part.pitch) <= 60.0f;
				continue;
			}
			const auto rows = part.StripRows();
			shift(part.notes, part, rows);
			// Строки барабанов едут вместе с нотами.
			for(auto &row : part.drums)
			{
				Timeline::Note note;
				note.note = row.note;
				if(cents % 100 == 0 && note.Transpose(cents))
					row.note = note.note;
			}
			if(m_clips.count(m_current) && result.clips[m_current].part == own)
				shift(selected, part, rows);
		}
	}
	if(!fits)
		return;

	StepChange(m_transposed, std::move(result));
	m_notes = std::move(selected);
	// Ушли за край редактора — показываем, куда.
	if(const auto *part = CurrentPart(); IsNotes() && !IsDrums() && (notes || m_clips.count(m_current)))
	{
		const auto &shown = notes ? m_notes : part->notes;
		const CRect area = NoteArea();
		if(!shown.empty() && std::none_of(shown.begin(), shown.end(), [&](const auto &n) { if(IsHit(n)) return true; const int y = RowY(RowOf(n)); return y + KeyHeight() > area.top && y < area.bottom; }))
			ScrollToNotes();
	}
	UpdateScrollBar();
	Redraw();
}


void CTimelineWnd::EditPitch()
{
	if(CurrentPart()->FitsBeats() && !CurrentPart()->KeepsPitch())
		return;
	CInputDlg dialog(this, CurrentPart()->KeepsPitch() ? _T("Pitch, semitones:") : _T("Pitch, semitones (changes the speed too):"), -60.0, 60.0, std::round(CurrentPart()->pitch * 100.0) / 100);
	if(dialog.DoModal() == IDOK)
		SetPitch(dialog.resultAsDouble);
}


void CTimelineWnd::EditFit()
{
	const auto &part = *CurrentPart();
	const auto &clip = Data().clips[m_current];
	const auto *sample = PartSample(part);
	if(!sample)
		return;
	const uint16 index = clip.part;
	int32 length = part.length;
	if(!part.FitsBeats())
	{
		// Предлагаем ближайшее целое число долей.
		const double beats = (TicksAt(part, clip, sample->nLength) - TicksAt(part, clip, 0)) / Beat;
		CInputDlg dialog(this, part.KeepsPitch() ? _T("Length of the whole sample, beats\n(the speed follows the tempo):") : _T("Length of the whole sample, beats\n(speed and pitch follow the tempo):"), 0.01, 100000.0, std::max(1.0, std::round(beats)));
		if(dialog.DoModal() != IDOK)
			return;
		length = std::max(int32(1), Round(dialog.resultAsDouble * Beat, 1));
	}
	Change([&](Timeline::Data &data)
	{
		Retime(data, index, [&](Timeline::Part &p)
		{
			p.target.param ^= Timeline::AudioFit;
			p.length = length;
		});
	});
	UpdateScrollBar();
}


// Включение ничего не меняет на слух: скорость и высота остаются, но дальше живут отдельно.
void CTimelineWnd::ToggleKeep()
{
	const uint16 index = Data().clips[m_current].part;
	Change([&](Timeline::Data &data)
	{
		Retime(data, index, [&](Timeline::Part &p)
		{
			if(!p.KeepsPitch())
				p.speed = p.FitsBeats() ? 1.0f : std::exp2(p.pitch / 12.0f);
			p.target.param ^= Timeline::AudioStretch;
		});
	});
	UpdateScrollBar();
}


// Чем растягивать. Медленные алгоритмы считаются в фоне, до готовности играет обычный.
void CTimelineWnd::MethodMenu()
{
	if(!CurrentPart()->KeepsPitch())
		return;
	const uint16 index = Data().clips[m_current].part;
	const uint32 now = CurrentPart()->target.param & Timeline::AudioMethods;
	constexpr uint32 methods[] = {0, Timeline::AudioHigh, Timeline::AudioSmooth};
	const TCHAR *const names[] = {_T("Fast: while playing"), _T("Sharp: drums, plucks"), _T("Smooth: voice, chords, mixes")};
	CMenu menu;
	menu.CreatePopupMenu();
	for(int i = 0; i < 3; i++)
		menu.AppendMenu(MF_STRING | (now == methods[i] ? MF_CHECKED : 0), i + 1, names[i]);
	const CPoint at = ScreenPos(CPoint(MethodButton().left, MethodButton().bottom));
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this);
	if(id < 1 || methods[id - 1] == now)
		return;
	Change([&](Timeline::Data &data) { auto &param = data.parts[index].target.param; param = (param & ~Timeline::AudioMethods) | methods[id - 1]; });
}


// Меняется, когда на экране должны измениться проценты готовности.
uint32 CTimelineWnd::RenderState() const
{
	uint32 state = 0;
	for(const auto &clip : Data().clips)
		if(Data().parts[clip.part].IsRendered())
			state = state * 7 + 1 + static_cast<int>(m_doc.GetSoundFile().TimelineRenderProgress(clip) * 100);
	// Участок общий у всех окон песни.
	const auto &loop = m_doc.GetSoundFile().m_timelineLoop;
	return state * 31 + loop.from + loop.to * 3 + (loop.on ? 1 : 0);
}


void CTimelineWnd::EditSpeed()
{
	const auto &part = *CurrentPart();
	if(part.FitsBeats())
		return;
	const double speed = part.KeepsPitch() ? part.speed : std::exp2(part.pitch / 12.0);
	CInputDlg dialog(this, _T("Speed, % (the pitch stays):"), 4.0, 3200.0, std::round(speed * 10000) / 100);
	if(dialog.DoModal() != IDOK)
		return;
	const uint16 index = Data().clips[m_current].part;
	Change([&](Timeline::Data &data)
	{
		Retime(data, index, [&](Timeline::Part &p)
		{
			p.target.param |= Timeline::AudioStretch;
			p.speed = static_cast<float>(dialog.resultAsDouble / 100);
		});
	});
	UpdateScrollBar();
}


void CTimelineWnd::EditLevel()
{
	CInputDlg dialog(this, _T("Volume of the segment, %:"), 0.0, 100.0, std::round(Data().clips[m_current].volume * 1000.0) / 10);
	if(dialog.DoModal() == IDOK)
		Change([&](Timeline::Data &data) { data.clips[m_current].volume = static_cast<float>(dialog.resultAsDouble / 100); });
}


void CTimelineWnd::AppendSamples(CMenu &menu, UINT first, SAMPLEINDEX current) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	std::vector<LongMenuItem> items;
	for(SAMPLEINDEX i = 1; i <= sndFile.GetNumSamples(); i++)
	{
		if(!sndFile.GetSample(i).HasSampleData())
			continue;
		CString text;
		text.Format(_T("%02d: "), i);
		text += mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.GetSampleName(i));
		text.Replace(_T("&"), _T("&&"));
		items.push_back({first + i, i, text, i == current});
	}
	AppendLongMenu(menu, items);
}


void CTimelineWnd::SampleMenu()
{
	CMenu menu;
	menu.CreatePopupMenu();
	AppendSamples(menu, 0, CurrentPart()->target.index);
	const CPoint at = ScreenPos(CPoint(InstrumentButton().left, InstrumentButton().bottom));
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this);
	if(!id)
		return;
	const uint16 index = Data().clips[m_current].part;
	Change([&](Timeline::Data &data) { data.parts[index].target.index = static_cast<uint16>(id); });
}


////////////////////////////////////////////////////////////////////////////////
// Паттерны на дорожках

int32 CTimelineWnd::PatternLength(PATTERNINDEX pat) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(!sndFile.Patterns.IsValidPat(pat))
		return 0;
	return std::max(int32(1), Round(sndFile.Patterns[pat].GetNumRows() * Beat / std::max(sndFile.m_nDefaultRowsPerBeat, ROWINDEX(1)), 1));
}


CString CTimelineWnd::PatternName(PATTERNINDEX pat) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	CString name;
	name.Format(_T("%d"), pat);
	if(!sndFile.Patterns.IsValidPat(pat))
		return name;
	if(const auto patName = sndFile.Patterns[pat].GetName(); !patName.empty())
		name += _T(": ") + mpt::ToCString(sndFile.GetCharsetInternal(), patName);
	return name;
}


COLORREF CTimelineWnd::PatternColor(PATTERNINDEX pat) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(sndFile.Patterns.IsValidPat(pat) && sndFile.Patterns[pat].GetColor() != CPattern::INVALID_COLOR)
		return sndFile.Patterns[pat].GetColor();
	return RGB(118, 140, 180);
}


std::vector<Timeline::Note> CTimelineWnd::PatternNotes(PATTERNINDEX pat) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	std::vector<Timeline::Note> notes;
	if(!sndFile.Patterns.IsValidPat(pat))
		return notes;
	const auto &pattern = sndFile.Patterns[pat];
	const double row = Beat / std::max(sndFile.m_nDefaultRowsPerBeat, ROWINDEX(1));
	const auto end = static_cast<int32>(pattern.GetNumRows() * row);
	for(CHANNELINDEX chn = 0; chn < pattern.GetNumChannels(); chn++)
	{
		int last = -1;  // звучащая нота канала: тянется до следующей
		for(ROWINDEX r = 0; r < pattern.GetNumRows(); r++)
		{
			const ModCommand &m = *pattern.GetpModCommand(r, chn);
			if(m.note == NOTE_NONE || m.IsPcNote())
				continue;
			const auto start = static_cast<int32>(r * row);
			if(last >= 0)
				notes[last].length = start - notes[last].start;
			last = -1;
			if(!m.IsNote())
				continue;
			last = static_cast<int>(notes.size());
			notes.push_back({start, end - start, m.note, static_cast<uint8>(chn)});
		}
	}
	return notes;
}


// PATTERNINDEX_INVALID — новый пустой паттерн.
void CTimelineWnd::CreatePattern(int track, double beat, PATTERNINDEX pat)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	if(track < 0 || track >= static_cast<int>(Timeline::MaxTracks) || sndFile.m_famiTracker || !EnsureFormat())
		return;
	if(pat == PATTERNINDEX_INVALID)
	{
		{
			CriticalSection cs;
			pat = m_doc.InsertPattern(sndFile.m_nDefaultRowsPerMeasure ? std::max(sndFile.m_nDefaultRowsPerMeasure * 4, ROWINDEX(1)) : 64);
		}
		m_doc.UpdateAllViews(nullptr, PatternHint().Names());
	}
	Timeline::Part part;
	part.target = {TargetType::Pattern, pat};
	part.length = PatternLength(pat);
	if(!part.length)
		return;
	Timeline::Clip clip;
	clip.track = static_cast<uint16>(track);
	clip.start = std::max(0, static_cast<int32>(std::floor(beat * Beat / SnapClip() + 1e-6)) * SnapClip());
	clip.length = part.length;
	Change([&](Timeline::Data &data)
	{
		if(data.parts.size() >= Timeline::MaxParts || data.clips.size() >= Timeline::MaxClips)
			return;
		EnsureTracks(data, track + 1);
		// Один паттерн — одна партия, сколько бы раз он ни стоял.
		const auto found = std::find_if(data.parts.begin(), data.parts.end(), [&](const auto &p) { return p.target == part.target; });
		clip.part = static_cast<uint16>(std::distance(data.parts.begin(), found));
		if(found == data.parts.end())
			data.parts.push_back(part);
		data.clips.push_back(clip);
	});
	if(!Data().clips.empty() && Data().clips.back() == clip)
		SelectClip(static_cast<int>(Data().clips.size()) - 1);
	UpdateScrollBar();
}


int CTimelineWnd::BlockTrack(CPoint point) const
{
	const CRect tracks = Tracks();
	const int track = tracks.PtInRect(point) ? TrackAt(point.y) : -1;
	return track < TrackCount() && !m_doc.GetSoundFile().m_famiTracker ? track : -1;
}


double CTimelineWnd::BlockBeat(CPoint point) const
{
	return std::max(0, Round((XBeat(point.x) - m_dragBeat) * Beat, SnapClip())) / Beat;
}


void CTimelineWnd::EditPattern(const Timeline::Part &part)
{
	if(m_doc.GetSoundFile().Patterns.IsValidPat(part.target.index))
		m_doc.ViewPattern(part.target.index, ORDERINDEX_INVALID);
}


void CTimelineWnd::AppendPatterns(CMenu &menu, UINT first, PATTERNINDEX current) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	std::vector<LongMenuItem> items;
	for(PATTERNINDEX i = 0; i < sndFile.Patterns.Size(); i++)
	{
		if(!sndFile.Patterns.IsValidPat(i))
			continue;
		CString text = PatternName(i);
		text.Replace(_T("&"), _T("&&"));
		items.push_back({first + i, i, text, i == current});
	}
	AppendLongMenu(menu, items);
}


void CTimelineWnd::PatternListMenu()
{
	CMenu menu;
	menu.CreatePopupMenu();
	AppendPatterns(menu, 1, CurrentPart()->target.index);
	const CPoint at = ScreenPos(CPoint(InstrumentButton().left, InstrumentButton().bottom));
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this);
	if(!id)
		return;
	const auto pat = static_cast<PATTERNINDEX>(id - 1);
	const uint16 index = Data().clips[m_current].part;
	Change([&](Timeline::Data &data)
	{
		auto &part = data.parts[index];
		const int32 length = PatternLength(pat);
		for(auto &clip : data.clips)
			if(clip.part == index && clip.offset == 0 && clip.length == part.length)
				clip.length = length;
		part.target.index = pat;
		part.length = length;
	});
}


CRect CTimelineWnd::PatternButton() const { return EditorButton({{_T("Edit Pattern")}}, 0); }


void CTimelineWnd::DrawPattern(CDC &dc)
{
	const auto &part = *CurrentPart();
	const CRect bar = EditorBar(), ruler = NoteRuler(), area = GraphArea(), edit = PatternButton();
	DrawEditorName(dc, PartName(part), PartColor(part), Text);
	RoundBox(dc, edit, Button, Panel, S(4));
	DrawText(dc, _T("Edit Pattern"), edit, Text, DT_CENTER);
	CRect hint = bar;
	hint.left = edit.right + S(12);
	hint.right -= S(8);
	if(const size_t missing = m_doc.GetSoundFile().m_timelineMissing; missing)
	{
		CString text;
		text.Format(_T("Too many channels: %d will not play"), static_cast<int>(missing));
		DrawText(dc, text, hint, RGB(222, 110, 98), DT_RIGHT);
	}
	dc.FillSolidRect(CRect(EditorLeft(), ruler.top, area.right, ruler.bottom), Panel);
	dc.FillSolidRect(CRect(EditorLeft(), area.top, area.left, area.bottom), Panel);
	dc.FillSolidRect(area, RGB(29, 31, 37));
	Clip inner(dc, CRect(area.left, ruler.top, area.right, area.bottom));
	DrawTimeGrid(dc, area, area.bottom);
	const auto notes = PatternNotes(part.target.index);
	if(notes.empty())
		return;
	const auto [low, high] = std::minmax_element(notes.begin(), notes.end(), [](const auto &a, const auto &b) { return a.note < b.note; });
	const int range = std::max(high->note - low->note + 1, 12), thickness = std::clamp((area.Height() - S(12)) / range, 2, S(12));
	for(const auto &note : notes)
	{
		const int x0 = NoteX(note.start), x1 = NoteX(static_cast<double>(note.start) + note.length);
		const int y = area.top + S(6) + (high->note - note.note) * (area.Height() - S(12) - thickness) / std::max(range - 1, 1);
		dc.FillSolidRect(x0, y, std::max(2, x1 - x0 - 1), thickness, Color(static_cast<INSTRUMENTINDEX>(note.volume + 1)));
	}
}


OPENMPT_NAMESPACE_END
