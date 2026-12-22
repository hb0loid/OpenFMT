/*
 * TimelineWnd.cpp
 * ---------------
 * Purpose: Timeline window: the pattern track, piano roll segments and their note editor.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "DarkUI.h"
#include "dlg_misc.h"
#include "FrameClock.h"
#include "HighDPISupport.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "Reporting.h"
#include "resource.h"
#include "UpdateHints.h"
#include "../soundlib/Sndfile.h"

#include <algorithm>
#include <cmath>
#include <map>

#include <uxtheme.h>

OPENMPT_NAMESPACE_BEGIN

namespace
{
constexpr UINT WM_TIMELINE_FRAME = WM_APP + 0x372;
constexpr COLORREF Back = RGB(22, 24, 28), Panel = RGB(32, 35, 41), Line = RGB(44, 48, 56), Bar = RGB(66, 71, 82), Text = RGB(214, 217, 224), Dim = RGB(136, 142, 154);
constexpr double Beat = Timeline::TicksPerBeat;
constexpr size_t MaxUndo = 200;

COLORREF Mix(COLORREF a, COLORREF b, int percent)
{
	const auto m = [&](int x, int y) { return static_cast<BYTE>((x * percent + y * (100 - percent)) / 100); };
	return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

void Frame(CDC &dc, const CRect &r, COLORREF color, int width = 1)
{
	dc.FillSolidRect(r.left, r.top, r.Width(), width, color);
	dc.FillSolidRect(r.left, r.bottom - width, r.Width(), width, color);
	dc.FillSolidRect(r.left, r.top, width, r.Height(), color);
	dc.FillSolidRect(r.right - width, r.top, width, r.Height(), color);
}

bool Key(int vk) { return (::GetKeyState(vk) & 0x8000) != 0; }

// Рисование только внутри области.
class Clip
{
public:
	Clip(CDC &dc, const CRect &r) : m_dc{dc}, m_state{dc.SaveDC()} { dc.IntersectClipRect(r); }
	~Clip() { m_dc.RestoreDC(m_state); }
private:
	CDC &m_dc;
	int m_state;
};
}  // namespace


BEGIN_MESSAGE_MAP(CTimelineWnd, CWnd)
	ON_WM_CREATE()
	ON_WM_DESTROY()
	ON_MESSAGE(WM_TIMELINE_FRAME, &CTimelineWnd::OnFrame)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_SIZE()
	ON_WM_HSCROLL()
	ON_WM_MOUSEWHEEL()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_LBUTTONUP()
	ON_WM_RBUTTONDOWN()
	ON_WM_RBUTTONUP()
	ON_WM_MBUTTONDOWN()
	ON_WM_MBUTTONUP()
	ON_WM_MOUSEMOVE()
	ON_WM_CAPTURECHANGED()
	ON_WM_SETCURSOR()
END_MESSAGE_MAP()


bool CTimelineWnd::Open()
{
	const CString cls = AfxRegisterWndClass(CS_DBLCLKS, nullptr, nullptr, AfxGetApp()->LoadIcon(IDR_MAINFRAME));
	CRect frame;
	CMainFrame::GetMainFrame()->GetWindowRect(frame);
	const int width = std::max(900, frame.Width() * 3 / 4), height = std::max(560, frame.Height() * 2 / 3);
	const CRect rect(frame.left + 60, frame.top + 100, frame.left + 60 + width, frame.top + 100 + height);
	return CreateEx(WS_EX_TOOLWINDOW, cls, _T("Timeline - ") + m_doc.GetTitle(), WS_OVERLAPPEDWINDOW | WS_HSCROLL | WS_VISIBLE, rect, CMainFrame::GetMainFrame(), 0) != FALSE;
}


int CTimelineWnd::OnCreate(LPCREATESTRUCT cs)
{
	if(CWnd::OnCreate(cs) == -1)
		return -1;
	if(DarkUI::Enabled())
		SetWindowTheme(m_hWnd, L"DarkMode_Explorer", nullptr);  // полоса прокрутки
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
				continue;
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

const Timeline::Data &CTimelineWnd::Data() const { return m_doc.GetSoundFile().m_timeline; }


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
	return (Key(VK_MENU) || m_snap == 1) ? Snap() : std::max(Snap(), Timeline::TicksPerBeat);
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


int CTimelineWnd::TrackCount() const { return std::min(std::max(static_cast<int>(Data().tracks.size()) + 1, 4), static_cast<int>(Timeline::MaxTracks)); }


CString CTimelineWnd::InstrumentName(INSTRUMENTINDEX ins) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(!ins || ins > std::max<int>(sndFile.GetNumInstruments(), sndFile.GetNumInstruments() ? 0 : sndFile.GetNumSamples()))
		return _T("(no instrument)");
	CString s;
	s.Format(_T("%02d: "), ins);
	return s + mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.GetNumInstruments() ? sndFile.GetInstrumentName(ins) : sndFile.GetSampleName(static_cast<SAMPLEINDEX>(ins)));
}


INSTRUMENTINDEX CTimelineWnd::DefaultInstrument() const
{
	if(const auto *part = CurrentPart())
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
	return r;
}

CRect CTimelineWnd::Toolbar() const { CRect r = Client(); r.bottom = r.top + S(32); return r; }
CRect CTimelineWnd::Button(int index) const
{
	static constexpr int widths[] = {54, 46, 58, 96};
	int x = S(6);
	for(int i = 0; i < index; i++)
		x += S(widths[i] + 6);
	return CRect(x, S(4), x + S(widths[index]), S(28));
}
CRect CTimelineWnd::Ruler() const { CRect r = Client(); r.top = Toolbar().bottom; r.bottom = r.top + S(20); r.left += HeaderWidth(); return r; }
CRect CTimelineWnd::PatternTrack() const { CRect r = Ruler(); r.top = r.bottom; r.bottom = r.top + S(36); return r; }
CRect CTimelineWnd::Splitter() const
{
	const CRect client = Client();
	const int top = PatternTrack().bottom, low = top + S(40), high = std::max<int>(low, client.bottom - S(170));
	const int y = std::clamp(m_split < 0 ? top + TrackHeight() * 4 : m_split, low, high);
	return CRect(client.left, y, client.right, y + S(6));
}
CRect CTimelineWnd::Tracks() const { CRect r = PatternTrack(); r.top = r.bottom; r.bottom = Splitter().top; return r; }
CRect CTimelineWnd::EditorBar() const { CRect r = Client(); r.top = Splitter().bottom; r.bottom = r.top + S(28); return r; }
CRect CTimelineWnd::InstrumentButton() const { CRect r = EditorBar(); r.DeflateRect(S(6), S(3)); r.right = std::min<int>(r.right, r.left + S(230)); return r; }
CRect CTimelineWnd::NoteRuler() const { CRect r = EditorBar(); r.top = r.bottom; r.bottom = r.top + S(16); r.left += S(56); return r; }
CRect CTimelineWnd::VolumeArea() const { CRect r = Client(); r.left += S(56); r.top = std::max<int>(NoteRuler().bottom + S(20), r.bottom - S(54)); return r; }
CRect CTimelineWnd::NoteArea() const { CRect r = NoteRuler(); r.top = r.bottom; r.bottom = VolumeArea().top; return r; }

int CTimelineWnd::BeatX(double beat) const { return Ruler().left + static_cast<int>(std::floor(beat * m_pxPerBeat)) - m_scrollX; }
double CTimelineWnd::XBeat(int x) const { return (x - Ruler().left + m_scrollX) / m_pxPerBeat; }
int CTimelineWnd::NoteX(double ticks) const { return NoteRuler().left + static_cast<int>(std::floor(ticks / Beat * m_notePxPerBeat)) - m_noteScrollX; }
double CTimelineWnd::XNote(int x) const { return (x - NoteRuler().left + m_noteScrollX) / m_notePxPerBeat * Beat; }
int CTimelineWnd::NoteY(int note) const { return NoteArea().top + (NOTE_MAX - note) * KeyHeight() - m_noteScrollY; }
int CTimelineWnd::YNote(int y) const { return std::clamp(static_cast<int>(NOTE_MAX - (y - NoteArea().top + m_noteScrollY) / KeyHeight()), static_cast<int>(NOTE_MIN), static_cast<int>(NOTE_MAX)); }


CRect CTimelineWnd::ClipRect(const Timeline::Clip &clip) const
{
	const int y = Tracks().top + clip.track * TrackHeight() - m_scrollY;
	const int left = BeatX(clip.start / Beat);
	return CRect(left, y + 1, std::max(left + 3, BeatX((static_cast<double>(clip.start) + clip.length) / Beat)), y + TrackHeight() - 1);
}


CRect CTimelineWnd::NoteRect(const Timeline::Note &note) const
{
	const int left = NoteX(note.start), y = NoteY(note.note);
	return CRect(left, y, std::max(left + 4, NoteX(static_cast<double>(note.start) + note.length)), y + KeyHeight());
}


int CTimelineWnd::ClipAt(CPoint point) const
{
	if(!Tracks().PtInRect(point))
		return -1;
	const auto &clips = Data().clips;
	for(int i = static_cast<int>(clips.size()) - 1; i >= 0; i--)
		if(ClipRect(clips[i]).PtInRect(point))
			return i;
	return -1;
}


int CTimelineWnd::NoteAt(CPoint point) const
{
	const auto *part = CurrentPart();
	if(!part || !NoteArea().PtInRect(point))
		return -1;
	for(int i = static_cast<int>(part->notes.size()) - 1; i >= 0; i--)
		if(NoteRect(part->notes[i]).PtInRect(point))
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
	if(Reporting::Confirm(_T("Piano roll segments need the OpenFMT song format (.fmt).\nConvert this module?"), _T("Timeline"), false, false, this) != cnfYes)
		return false;
	if(!m_doc.ChangeModType(MOD_TYPE_MPT))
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
	m_dragFrom = m_dragTo = point;
	m_before = Data();
	m_clipsBefore = m_clips;
	m_notesBefore = m_notes;
	m_currentBefore = m_current;
	SetCapture();
}


// Состояние всегда строится заново от начала действия: движение назад ничего не теряет.
void CTimelineWnd::Live(const std::function<void(Timeline::Data &)> &fn)
{
	Timeline::Data data = m_before;
	fn(data);
	data.Normalize();
	{
		CriticalSection cs;
		std::swap(m_doc.GetSoundFile().m_timeline, data);
	}
	Redraw();
}


void CTimelineWnd::FinishEdit()
{
	if(Data() != m_before)
	{
		m_undo.push_back(std::move(m_before));
		if(m_undo.size() > MaxUndo)
			m_undo.erase(m_undo.begin());
		m_redo.clear();
		m_doc.SetModified();
	}
	m_before = {};
	if(m_current >= static_cast<int>(Data().clips.size()))
		m_current = -1;
	Redraw();
}


void CTimelineWnd::Restore(std::vector<Timeline::Data> &from, std::vector<Timeline::Data> &to)
{
	if(from.empty() || m_drag != Drag::None)
		return;
	to.push_back(Data());
	{
		CriticalSection cs;
		std::swap(m_doc.GetSoundFile().m_timeline, from.back());
	}
	from.pop_back();
	m_clips.clear();
	m_notes.clear();
	if(m_current >= static_cast<int>(Data().clips.size()))
		m_current = -1;
	m_doc.SetModified();
	Redraw();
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
	if(end <= part.length)
		return;
	const int32 length = (end + bar - 1) / bar * bar;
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
			m_notes.clear();
			m_noteScrollX = 0;
			ScrollToNotes();
		}
	}
	Redraw();
}


void CTimelineWnd::ScrollToNotes()
{
	const auto *part = CurrentPart();
	int low = NOTE_MIDDLEC, high = NOTE_MIDDLEC;
	if(part && !part->notes.empty())
	{
		const auto [a, b] = std::minmax_element(part->notes.begin(), part->notes.end(), [](const auto &x, const auto &y) { return x.note < y.note; });
		low = a->note;
		high = b->note;
	}
	const int height = NoteArea().Height();
	m_noteScrollY = std::clamp((NOTE_MAX - (low + high) / 2) * KeyHeight() - height / 2, 0, std::max(0, (NOTE_MAX - NOTE_MIN + 1) * KeyHeight() - height));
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
	if(!m_notes.empty() && CurrentPart())
	{
		const auto index = Data().clips[m_current].part;
		Change([&](Timeline::Data &data)
		{
			auto &notes = data.parts[index].notes;
			notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const auto &n) { return NoteSelected(n); }), notes.end());
		});
		m_notes.clear();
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
void CTimelineWnd::DuplicateClips()
{
	if(m_clips.empty())
		return;
	int32 first = int32_max, last = 0;
	for(size_t i : m_clips)
	{
		first = std::min(first, Data().clips[i].start);
		last = std::max(last, Data().clips[i].start + Data().clips[i].length);
	}
	const size_t old = Data().clips.size();
	Change([&](Timeline::Data &data)
	{
		for(size_t i : m_clips)
		{
			auto clip = data.clips[i];
			clip.start += last - first;
			data.clips.push_back(clip);
		}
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
	Change([&](Timeline::Data &data)
	{
		// Выделенные вместе копии одной партии остаются связанными между собой.
		std::map<uint16, uint16> copies;
		for(size_t i : m_clips)
		{
			auto &clip = data.clips[i];
			const auto [it, added] = copies.emplace(clip.part, static_cast<uint16>(data.parts.size()));
			if(added)
				data.parts.push_back(Timeline::Part(data.parts[clip.part]));
			clip.part = it->second;
		}
	});
}


void CTimelineWnd::SplitClips(double beat)
{
	const int32 at = Round(beat * Beat, SnapClip());
	Change([&](Timeline::Data &data)
	{
		for(size_t i : m_clips)
		{
			auto right = data.clips[i];
			if(at <= right.start || at >= right.start + right.length)
				continue;
			const int32 cut = at - right.start;
			data.clips[i].length = cut;
			right.start = at;
			right.length -= cut;
			right.offset = (right.offset + cut) % data.parts[right.part].length;
			data.clips.push_back(right);
		}
	});
}


void CTimelineWnd::Stretch(double factor)
{
	const auto scale = [factor](int32 v) { return std::max(int32(1), static_cast<int32>(std::llround(std::min(v * factor, 2e8)))); };
	Change([&](Timeline::Data &data)
	{
		std::set<uint16> parts;
		for(size_t i : m_clips)
			parts.insert(data.clips[i].part);
		for(uint16 index : parts)
		{
			auto &part = data.parts[index];
			part.length = scale(part.length);
			for(auto &note : part.notes)
			{
				note.start = note.start ? scale(note.start) : 0;
				note.length = scale(note.length);
			}
		}
		for(auto &clip : data.clips)
		{
			if(!parts.count(clip.part))
				continue;
			clip.length = scale(clip.length);
			clip.offset = clip.offset ? scale(clip.offset) : 0;
		}
	});
	m_notes.clear();
}


void CTimelineWnd::SetInstrument(INSTRUMENTINDEX ins)
{
	Change([&](Timeline::Data &data)
	{
		for(size_t i : m_clips)
			data.parts[data.clips[i].part].instrument = ins;
		if(m_current >= 0)
			data.parts[data.clips[m_current].part].instrument = ins;
	});
}


void CTimelineWnd::Copy()
{
	if(!m_notes.empty())
	{
		m_noteClipboard = m_notes;
		m_clipClipboard.clear();
		return;
	}
	if(m_clips.empty())
		return;
	m_noteClipboard.clear();
	m_clipClipboard.clear();
	m_partClipboard = Data().parts;
	for(size_t i : m_clips)
		m_clipClipboard.push_back(Data().clips[i]);
}


void CTimelineWnd::Paste()
{
	if(!m_noteClipboard.empty())
	{
		const auto *part = CurrentPart();
		if(!part)
			return;
		// После выделенных нот, иначе — после скопированных.
		int32 first = int32_max, last = 0;
		for(const auto &n : m_noteClipboard)
		{
			first = std::min(first, n.start);
			last = std::max(last, n.start + n.length);
		}
		int32 shift = Round(static_cast<double>(last - first) + Snap() / 2 - 1, Snap());
		if(!m_notes.empty())
			for(const auto &n : m_notes)
				shift = std::max(shift, Round(n.start + n.length - first, Snap()));
		auto pasted = m_noteClipboard;
		for(auto &n : pasted)
			n.start += shift;
		const uint16 index = Data().clips[m_current].part;
		Change([&](Timeline::Data &data)
		{
			data.parts[index].notes.insert(data.parts[index].notes.end(), pasted.begin(), pasted.end());
			GrowPart(data, index, Round(BeatsPerBar() * Beat, 1));
		});
		m_notes = m_noteClipboard = pasted;
	} else if(!m_clipClipboard.empty())
	{
		int32 first = int32_max;
		for(const auto &clip : m_clipClipboard)
			first = std::min(first, clip.start);
		const int32 to = Round((m_cursor >= 0 ? m_cursor : m_playFrom) * Beat, SnapClip());
		const size_t old = Data().clips.size();
		Change([&](Timeline::Data &data)
		{
			std::map<uint16, uint16> parts;
			for(auto clip : m_clipClipboard)
			{
				// Партия ещё есть — вставляем связанную копию, иначе возвращаем саму партию.
				const auto &source = m_partClipboard[clip.part];
				if(auto it = parts.find(clip.part); it != parts.end())
				{
					clip.part = it->second;
				} else
				{
					const auto found = std::find(data.parts.begin(), data.parts.end(), source);
					const auto index = static_cast<uint16>(std::distance(data.parts.begin(), found));
					parts[clip.part] = index;
					if(found == data.parts.end())
						data.parts.push_back(source);
					clip.part = index;
				}
				clip.start += to - first;
				EnsureTracks(data, clip.track + 1);
				data.clips.push_back(clip);
			}
		});
		m_clips.clear();
		for(size_t i = old; i < Data().clips.size(); i++)
			m_clips.insert(i);
		if(!m_clips.empty())
			m_current = static_cast<int>(*m_clips.begin());
	}
	Redraw();
}


void CTimelineWnd::Preview(uint8 note)
{
	if(note == m_heardNote)
		return;
	PreviewOff();
	const auto *part = CurrentPart();
	if(!part || !part->instrument)
		return;
	m_heardNote = note;
	m_heardInstr = part->instrument;
	PlayNoteParam params{note};
	if(m_doc.GetNumInstruments())
		params.Instrument(part->instrument);
	else
		params.Sample(static_cast<SAMPLEINDEX>(part->instrument));
	m_heardChannel = m_doc.PlayNote(params);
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

void CTimelineWnd::Rebuild()
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	std::vector<Timeline::RowPos> rows;
	GetLengthTarget target;
	target.sequence = 0;
	target.rows = &rows;
	const auto length = sndFile.GetLength(eNoAdjust, target).back();

	const bool changed = rows.size() != m_rows.size() || !std::equal(rows.begin(), rows.end(), m_rows.begin(), [](const auto &a, const auto &b)
		{ return a.beat == b.beat && a.order == b.order && a.row == b.row; });
	m_rows = std::move(rows);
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
	if(changed && CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc)
	{
		// Строки сдвинулись под играющей песней: место узнаётся заново.
		CriticalSection cs;
		sndFile.m_PlayState.m_timelinePos = std::numeric_limits<double>::quiet_NaN();
	}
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
	auto it = std::upper_bound(m_rows.begin(), m_rows.end(), beat + 1e-6, [](double b, const auto &r) { return b < r.beat; });
	if(it != m_rows.begin())
		--it;
	m_playFrom = it->beat;
	Invalidate(FALSE);
	if(!play)
		return;
	CMainFrame::GetMainFrame()->ResetNotificationBuffer();
	CriticalSection cs;
	m_doc.SetElapsedTime(it->order, it->row, true);
}


void CTimelineWnd::TogglePlay()
{
	const bool playing = CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc && !m_doc.GetSoundFile().m_PlayState.m_flags[SONG_PAUSED];
	if(playing)
		m_doc.OnPlayerPause();
	SeekTo(m_playFrom, true);
	if(!playing)
		m_doc.OnPlayerPlay();
	Redraw();
}


void CTimelineWnd::UpdateScrollBar()
{
	double end = m_songEnd;
	for(const auto &clip : Data().clips)
		end = std::max(end, (static_cast<double>(clip.start) + clip.length) / Beat);
	SCROLLINFO si{sizeof(si), SIF_PAGE | SIF_POS | SIF_RANGE};
	si.nPage = std::max(1, Ruler().Width());
	si.nMax = static_cast<int>(std::min((end + BeatsPerBar() * 8) * m_pxPerBeat, 1e9)) + si.nPage / 2;
	m_scrollX = std::clamp(m_scrollX, 0, std::max(0, si.nMax - static_cast<int>(si.nPage)));
	si.nPos = m_scrollX;
	SetScrollInfo(SB_HORZ, &si, TRUE);
}


LRESULT CTimelineWnd::OnFrame(WPARAM, LPARAM)
{
	struct Done
	{
		CTimelineWnd &wnd;
		~Done()
		{
			if(!wnd.m_hWnd || !::GetUpdateRect(wnd.m_hWnd, nullptr, FALSE))
				wnd.m_framePending = false;
		}
	} done{*this};
	if(!IsWindowVisible())
		return 0;
	if(m_rebuildIn > 0 && m_drag == Drag::None && --m_rebuildIn == 0)
		Rebuild();
	const double cursor = PlayBeat();
	if(cursor == m_cursor)
		return 0;
	const double old = std::exchange(m_cursor, cursor);
	const bool playing = cursor >= 0;
	if(playing != m_playing)
	{
		m_playing = playing;
		Redraw();
		return 0;
	}
	if(m_follow && m_drag == Drag::None)
	{
		const int target = std::max(0, static_cast<int>(cursor * m_pxPerBeat) - Ruler().Width() / 3);
		if(target != m_scrollX)
		{
			const int before = m_scrollX;
			m_scrollX = target;
			UpdateScrollBar();
			if(m_scrollX != before)
			{
				Redraw();
				return 0;
			}
		}
	}
	// Окно стоит: обновляем полосы курсора.
	const CRect ruler = Ruler(), tracks = Tracks();
	for(const double beat : {old, cursor})
		InvalidateRect(CRect(BeatX(beat) - 3, ruler.top, BeatX(beat) + 5, tracks.bottom), FALSE);
	if(CurrentPart())
		InvalidateRect(CRect(NoteRuler().left, NoteRuler().top, Client().right, Client().bottom), FALSE);
	return 0;
}


////////////////////////////////////////////////////////////////////////////////
// Рисование

void CTimelineWnd::DrawText(CDC &dc, const CString &text, CRect rect, COLORREF color, UINT align)
{
	dc.SetTextColor(color);
	dc.DrawText(text, rect, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}


void CTimelineWnd::OnPaint()
{
	struct FrameDone { std::atomic<bool> &pending; ~FrameDone() { pending = false; } } frameDone{m_framePending};
	CPaintDC dc(this);
	const CRect client = Client();
	if(client.IsRectEmpty())
		return;
	if(!m_frameDC.m_hDC || m_bufferSize != client.Size())
	{
		m_frameDC.DeleteDC();
		m_layerDC.DeleteDC();
		m_frame.DeleteObject();
		m_layer.DeleteObject();
		m_frameDC.CreateCompatibleDC(&dc);
		m_layerDC.CreateCompatibleDC(&dc);
		m_frame.CreateCompatibleBitmap(&dc, client.Width(), client.Height());
		m_layer.CreateCompatibleBitmap(&dc, client.Width(), client.Height());
		m_frameDC.SelectObject(&m_frame);
		m_layerDC.SelectObject(&m_layer);
		m_bufferSize = client.Size();
		m_dirty = true;
	}
	if(m_dirty)
	{
		m_dirty = false;
		auto *oldFont = m_layerDC.SelectObject(CMainFrame::GetGUIFont());
		m_layerDC.SetBkMode(TRANSPARENT);
		DrawLayer(m_layerDC);
		m_layerDC.SelectObject(oldFont);
	}
	const CRect paint = dc.m_ps.rcPaint;
	CDC &mem = m_frameDC;
	mem.BitBlt(paint.left, paint.top, paint.Width(), paint.Height(), &m_layerDC, paint.left, paint.top, SRCCOPY);

	const CRect ruler = Ruler(), tracks = Tracks();
	const auto cursorLine = [&](double beat, COLORREF color)
	{
		const int x = BeatX(beat);
		if(x < ruler.left || x > ruler.right)
			return;
		mem.FillSolidRect(x, ruler.top, 2, tracks.bottom - ruler.top, color);
		for(int i = 0; i < 6; i++)
			mem.FillSolidRect(x + 1 - (5 - i), ruler.top + i, 2 * (5 - i) + 1, 1, color);
	};
	cursorLine(m_playFrom, m_cursor >= 0 ? RGB(120, 110, 70) : RGB(240, 210, 110));
	if(m_cursor >= 0)
		cursorLine(m_cursor, RGB(255, 255, 255));

	// То же место внутри открытой партии.
	if(const auto *part = CurrentPart(); part && m_cursor >= 0)
	{
		const auto &clip = Data().clips[m_current];
		const double at = m_cursor * Beat - clip.start;
		if(at >= 0 && at < clip.length)
		{
			const int x = NoteX(std::fmod(at + clip.offset, part->length));
			if(x >= NoteRuler().left && x < NoteRuler().right)
				mem.FillSolidRect(x, NoteRuler().top, 2, client.bottom - NoteRuler().top, RGB(255, 255, 255));
		}
	}
	if(m_drag == Drag::ClipSelect || m_drag == Drag::NoteSelect)
	{
		CRect r(m_dragFrom, m_dragTo);
		r.NormalizeRect();
		r.IntersectRect(r, m_drag == Drag::ClipSelect ? tracks : NoteArea());
		if(!r.IsRectEmpty())
			Frame(mem, r, RGB(220, 220, 230));
	}
	dc.BitBlt(paint.left, paint.top, paint.Width(), paint.Height(), &mem, paint.left, paint.top, SRCCOPY);
}


void CTimelineWnd::DrawLayer(CDC &dc)
{
	dc.FillSolidRect(Client(), Back);
	const CRect bar = Toolbar();
	dc.FillSolidRect(bar, Panel);
	const auto button = [&](int index, const CString &text, bool on)
	{
		const CRect r = Button(index);
		dc.FillSolidRect(r, on ? RGB(70, 82, 104) : RGB(46, 50, 59));
		DrawText(dc, text, r, Text, DT_CENTER);
	};
	CString snap = _T("Snap: ");
	if(m_snap == 0)
		snap += _T("Row");
	else if(m_snap == 1)
		snap += _T("Off");
	else if(m_snap == Timeline::TicksPerBeat)
		snap += _T("Beat");
	else
		snap.AppendFormat(_T("Beat/%d"), Timeline::TicksPerBeat / m_snap);
	button(0, m_playing ? _T("Pause") : _T("Play"), m_playing);
	button(1, _T("Stop"), false);
	button(2, _T("Follow"), m_follow);
	button(3, snap, false);
	CRect hint = bar;
	hint.left = Button(3).right + S(12);
	hint.right -= S(8);
	DrawText(dc, _T("Double-click a track: new segment.  Ctrl+drag: linked copy.  Drag the right edge: repeat.  Right-click: menu."), hint, Dim, DT_RIGHT);
	DrawTracks(dc);
	DrawEditor(dc);
}


void CTimelineWnd::DrawTracks(CDC &dc)
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const auto &data = Data();
	const CRect ruler = Ruler(), patterns = PatternTrack(), tracks = Tracks();
	const double barBeats = BeatsPerBar();
	dc.FillSolidRect(ruler, Panel);

	// Сетка: такты от начала каждого паттерна, за концом песни — дальше ровно.
	struct Mark { double beat; int number; };
	std::vector<Mark> bars;
	int number = 1;
	const double from = XBeat(ruler.left) - 1, to = XBeat(ruler.right) + 1;
	const auto addBars = [&](double start, double end)
	{
		for(double b = start; b < end - 1e-6; b += barBeats, number++)
			if(b >= from && b <= to)
				bars.push_back({b, number});
	};
	for(const auto &block : m_blocks)
		addBars(block.start, block.end);
	addBars(m_songEnd, std::max(to, m_songEnd));

	{
		Clip clip(dc, CRect(ruler.left, ruler.top, ruler.right, tracks.bottom));
		for(int t = 0; t < TrackCount(); t++)
		{
			const int y = tracks.top + t * TrackHeight() - m_scrollY;
			if(y >= tracks.top && y < tracks.bottom)
				dc.FillSolidRect(tracks.left, y + TrackHeight() - 1, tracks.Width(), 1, Line);
		}
		if(m_pxPerBeat >= S(7))
			for(double b = std::max(0.0, std::floor(from)); b <= to; b += 1)
				dc.FillSolidRect(BeatX(b), patterns.top, 1, tracks.bottom - patterns.top, Line);
		int lastLabel = -10000;
		for(const auto &mark : bars)
		{
			const int x = BeatX(mark.beat);
			if(barBeats * m_pxPerBeat >= 4)
				dc.FillSolidRect(x, ruler.top + S(12), 1, tracks.bottom - ruler.top - S(12), Bar);
			if(x - lastLabel >= S(34))
			{
				CString text;
				text.Format(_T("%d"), mark.number);
				DrawText(dc, text, CRect(x + 3, ruler.top, x + S(40), ruler.bottom), Dim);
				lastLabel = x;
			}
		}
		// Кубики паттернов.
		for(const auto &block : m_blocks)
		{
			CRect r(BeatX(block.start) + 1, patterns.top + 2, BeatX(block.end), patterns.bottom - 2);
			if(r.right < ruler.left || r.left > ruler.right)
				continue;
			r.right = std::max(r.right, r.left + 1);
			const PATTERNINDEX pat = sndFile.Order(0)[block.order];
			COLORREF color = RGB(74, 86, 108);
			CString name;
			name.Format(_T("%d"), pat);
			if(sndFile.Patterns.IsValidPat(pat))
			{
				if(sndFile.Patterns[pat].GetColor() != CPattern::INVALID_COLOR)
					color = Mix(sndFile.Patterns[pat].GetColor(), Back, 70);
				if(const auto patName = sndFile.Patterns[pat].GetName(); !patName.empty())
					name += _T(": ") + mpt::ToCString(sndFile.GetCharsetInternal(), patName);
			}
			dc.FillSolidRect(r, color);
			dc.FillSolidRect(r.left, r.top, r.Width(), 1, Mix(color, RGB(255, 255, 255), 75));
			if(r.Width() > S(14))
			{
				CRect label = r;
				label.left = std::max(label.left, ruler.left) + S(4);
				DrawText(dc, name, label, Text);
			}
		}
		// Сегменты.
		for(size_t i = 0; i < data.clips.size(); i++)
		{
			const auto &c = data.clips[i];
			const auto &part = data.parts[c.part];
			const CRect r = ClipRect(c);
			if(r.right < tracks.left || r.left > tracks.right || r.bottom <= tracks.top || r.top >= tracks.bottom)
				continue;
			Clip inner(dc, CRect(std::max(r.left, tracks.left), std::max(r.top, tracks.top), r.right, std::min(r.bottom, tracks.bottom)));
			const COLORREF color = Color(part.instrument);
			const bool audible = data.IsAudible(c.track), selected = m_clips.count(i) != 0;
			const COLORREF body = Mix(color, Back, audible ? (selected ? 48 : 32) : 14), head = Mix(color, Back, audible ? 72 : 26);
			dc.FillSolidRect(r, body);
			const int title = S(13);
			// Ноты партии — по всей высоте под заголовком.
			if(!part.notes.empty())
			{
				int low = NOTE_MAX, high = NOTE_MIN;
				for(const auto &note : part.notes)
				{
					low = std::min<int>(low, note.note);
					high = std::max<int>(high, note.note);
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
					for(const auto &note : part.notes)
					{
						const double start = base + note.start;
						if(start < 0 || start >= c.length || note.start >= part.length)
							continue;
						const int x0 = BeatX((c.start + start) / Beat), x1 = BeatX((c.start + std::min(start + note.length, static_cast<double>(c.length))) / Beat);
						const int y = r.top + title + 2 + (high - note.note) * (area - thickness) / std::max(range - 1, 1);
						dc.FillSolidRect(x0, y, std::max(1, x1 - x0 - 1), thickness, Mix(color, RGB(255, 255, 255), audible ? 70 : 35));
					}
					if(loop > firstLoop || base > 0)
						dc.FillSolidRect(BeatX((c.start + base) / Beat), r.top + title, 1, r.Height() - title, head);
				}
			}
			dc.FillSolidRect(r.left, r.top, r.Width(), title, head);
			const auto links = std::count_if(data.clips.begin(), data.clips.end(), [&](const auto &o) { return o.part == c.part; });
			CString name = part.name.empty() ? InstrumentName(part.instrument) : mpt::ToCString(mpt::Charset::UTF8, part.name);
			if(links > 1)
				name.AppendFormat(_T("  (x%d)"), static_cast<int>(links));
			DrawText(dc, name, CRect(std::max(r.left, tracks.left) + S(3), r.top, r.right, r.top + title), !audible ? Dim : (GetRValue(head) * 299 + GetGValue(head) * 587 + GetBValue(head) * 114 > 128000 ? RGB(12, 14, 18) : RGB(255, 255, 255)));
			Frame(dc, r, selected ? RGB(255, 255, 255) : head, 1);
		}
		// Конец песни: дальше сегменты не звучат.
		const int end = BeatX(m_songEnd);
		if(end < ruler.right)
		{
			for(int x = std::max<int>(end, ruler.left); x < ruler.right; x += 3)
				dc.FillSolidRect(x, patterns.top, 1, tracks.bottom - patterns.top, RGB(12, 13, 16));
			dc.FillSolidRect(end, ruler.top, 2, tracks.bottom - ruler.top, RGB(214, 96, 84));
			DrawText(dc, m_loopTo >= 0 ? _T("Loop") : _T("End"), CRect(end + S(6), patterns.top, end + S(120), patterns.bottom), RGB(214, 130, 120));
		}
		if(m_loopTo > 0)
			dc.FillSolidRect(BeatX(m_loopTo), ruler.top, 2, ruler.Height(), RGB(214, 96, 84));
	}

	// Заголовки дорожек.
	const CRect header(0, ruler.top, HeaderWidth(), tracks.bottom);
	dc.FillSolidRect(header, Panel);
	DrawText(dc, _T("Patterns"), CRect(S(8), patterns.top, header.right, patterns.bottom), Text);
	{
		Clip clip(dc, CRect(0, tracks.top, header.right, tracks.bottom));
		for(int t = 0; t < TrackCount(); t++)
		{
			const int y = tracks.top + t * TrackHeight() - m_scrollY;
			const bool exists = t < static_cast<int>(data.tracks.size());
			CString name;
			name.Format(_T("Track %d"), t + 1);
			if(exists && !data.tracks[t].name.empty())
				name = mpt::ToCString(mpt::Charset::UTF8, data.tracks[t].name);
			DrawText(dc, name, CRect(S(8), y, header.right - S(50), y + TrackHeight()), exists ? Text : Dim);
			const CRect mute(header.right - S(46), y + S(9), header.right - S(26), y + S(29)), solo(header.right - S(24), y + S(9), header.right - S(4), y + S(29));
			dc.FillSolidRect(mute, exists && data.tracks[t].mute ? RGB(176, 74, 66) : RGB(48, 52, 61));
			dc.FillSolidRect(solo, exists && data.tracks[t].solo ? RGB(186, 152, 52) : RGB(48, 52, 61));
			DrawText(dc, _T("M"), mute, exists ? Text : Dim, DT_CENTER);
			DrawText(dc, _T("S"), solo, exists ? Text : Dim, DT_CENTER);
			dc.FillSolidRect(0, y + TrackHeight() - 1, header.right, 1, Line);
		}
	}
	dc.FillSolidRect(header.right - 1, header.top, 1, header.Height(), Bar);
	dc.FillSolidRect(Splitter(), RGB(52, 57, 67));
}


void CTimelineWnd::DrawEditor(CDC &dc)
{
	const CRect bar = EditorBar(), ruler = NoteRuler(), area = NoteArea(), volume = VolumeArea();
	dc.FillSolidRect(bar, Panel);
	const auto *part = CurrentPart();
	if(!part)
	{
		DrawText(dc, _T("Select a segment to edit its notes"), CRect(0, bar.bottom, Client().right, Client().bottom), Dim, DT_CENTER);
		return;
	}
	const COLORREF color = Color(part->instrument);
	const CRect ins = InstrumentButton();
	dc.FillSolidRect(ins, RGB(46, 50, 59));
	dc.FillSolidRect(ins.left, ins.top, S(4), ins.Height(), color);
	DrawText(dc, InstrumentName(part->instrument), CRect(ins.left + S(10), ins.top, ins.right - S(4), ins.bottom), Text);
	CRect hint = bar;
	hint.left = ins.right + S(12);
	hint.right -= S(8);
	DrawText(dc, _T("Click: add a note.  Right button: erase.  Ctrl+drag: select.  Shift+drag: copy.  Alt: no snap."), hint, Dim, DT_RIGHT);

	const int keys = ruler.left;
	const int end = NoteX(part->length);
	dc.FillSolidRect(ruler, Panel);
	{
		Clip clip(dc, CRect(area.left, ruler.top, area.right, volume.bottom));
		for(int n = NOTE_MIN; n <= NOTE_MAX; n++)
		{
			const int y = NoteY(n), pc = (n - NOTE_MIN) % 12;
			if(y + KeyHeight() < area.top || y > area.bottom)
				continue;
			const bool black = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
			dc.FillSolidRect(area.left, std::max<int>(y, area.top), area.Width(), KeyHeight(), black ? RGB(26, 28, 33) : RGB(33, 36, 42));
			if(pc == 0 || pc == 5)
				dc.FillSolidRect(area.left, y + KeyHeight() - 1, area.Width(), 1, Line);
		}
		dc.FillSolidRect(volume, RGB(26, 28, 33));
		dc.FillSolidRect(volume.left, volume.top, volume.Width(), 1, Bar);
		const double from = std::max(0.0, XNote(area.left)), to = XNote(area.right);
		const double barTicks = BeatsPerBar() * Beat;
		const int32 step = m_snap == 0 ? std::max(int32(1), Timeline::TicksPerBeat / static_cast<int32>(std::max(m_doc.GetSoundFile().m_nDefaultRowsPerBeat, ROWINDEX(1)))) : (m_snap == 1 ? Timeline::TicksPerBeat : m_snap);
		if(step / Beat * m_notePxPerBeat >= S(5))
			for(double t = std::floor(from / step) * step; t <= to; t += step)
				dc.FillSolidRect(NoteX(t), area.top, 1, area.Height(), Line);
		if(m_notePxPerBeat >= S(5))
			for(double t = std::floor(from / Beat) * Beat; t <= to; t += Beat)
				dc.FillSolidRect(NoteX(t), area.top, 1, area.Height(), RGB(56, 61, 71));
		int lastLabel = -10000;
		for(double t = std::floor(from / barTicks) * barTicks; t <= to; t += barTicks)
		{
			const int x = NoteX(t);
			dc.FillSolidRect(x, ruler.top, 1, volume.bottom - ruler.top, Bar);
			if(x - lastLabel >= S(34))
			{
				CString text;
				text.Format(_T("%d"), static_cast<int>(std::llround(t / barTicks)) + 1);
				DrawText(dc, text, CRect(x + 3, ruler.top, x + S(40), ruler.bottom), Dim);
				lastLabel = x;
			}
		}
		for(int x = std::max<int>(end, area.left); x < area.right; x += 3)
			dc.FillSolidRect(x, area.top, 1, volume.bottom - area.top, RGB(12, 13, 16));
		dc.FillSolidRect(end, ruler.top, 2, volume.bottom - ruler.top, RGB(214, 96, 84));
	}
	{
		Clip clip(dc, area);
		for(const auto &note : part->notes)
		{
			const CRect r = NoteRect(note);
			if(r.right < area.left || r.left > area.right || r.bottom < area.top || r.top > area.bottom)
				continue;
			const bool selected = NoteSelected(note);
			dc.FillSolidRect(r.left, r.top + 1, r.Width() - 1, r.Height() - 2, Mix(color, Back, 45 + 55 * note.volume / Timeline::MaxVolume));
			if(selected)
				Frame(dc, CRect(r.left, r.top + 1, r.right - 1, r.bottom - 1), RGB(255, 255, 255), 1);
			if(r.Width() > S(26))
				DrawText(dc, mpt::ToCString(m_doc.GetSoundFile().GetNoteName(note.note)), CRect(r.left + S(3), r.top, r.right, r.bottom), RGB(12, 14, 18));
		}
	}
	{
		Clip clip(dc, volume);
		for(const auto &note : part->notes)
		{
			const int x = NoteX(note.start), h = (volume.Height() - S(6)) * note.volume / Timeline::MaxVolume;
			const COLORREF c = NoteSelected(note) ? RGB(255, 255, 255) : color;
			dc.FillSolidRect(x, volume.bottom - h, S(3), h, c);
			dc.FillSolidRect(x, volume.bottom - h, S(8), 2, c);
		}
	}
	// Клавиши.
	{
		Clip clip(dc, CRect(0, area.top, keys, area.bottom));
		for(int n = NOTE_MIN; n <= NOTE_MAX; n++)
		{
			const int y = NoteY(n), pc = (n - NOTE_MIN) % 12;
			if(y + KeyHeight() < area.top || y > area.bottom)
				continue;
			const bool black = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10, lit = n == m_heardNote;
			dc.FillSolidRect(0, y, keys, KeyHeight(), lit && !black ? color : RGB(222, 222, 228));
			if(black)
				dc.FillSolidRect(0, y, keys * 3 / 5, KeyHeight(), lit ? color : RGB(30, 30, 34));
			if(pc == 0 || pc == 5)
				dc.FillSolidRect(0, y + KeyHeight() - 1, keys, 1, RGB(120, 120, 128));
			if(pc == 0)
				DrawText(dc, mpt::ToCString(m_doc.GetSoundFile().GetNoteName(static_cast<ModCommand::NOTE>(n))), CRect(0, y, keys - S(3), y + KeyHeight()), RGB(60, 60, 70), DT_RIGHT);
		}
	}
	dc.FillSolidRect(CRect(0, volume.top, keys, volume.bottom), Panel);
	DrawText(dc, _T("Volume"), CRect(S(4), volume.top, keys, volume.bottom), Dim);
	dc.FillSolidRect(CRect(0, ruler.top, keys, ruler.bottom), Panel);
}


////////////////////////////////////////////////////////////////////////////////
// Мышь

void CTimelineWnd::OnSize(UINT type, int cx, int cy)
{
	CWnd::OnSize(type, cx, cy);
	if(m_noteScrollY < 0 && cy > 0)
		ScrollToNotes();
	UpdateScrollBar();
	Redraw();
}


void CTimelineWnd::OnHScroll(UINT code, UINT, CScrollBar *)
{
	SCROLLINFO si{sizeof(si), SIF_ALL};
	GetScrollInfo(SB_HORZ, &si);
	switch(code)
	{
	case SB_LINELEFT: m_scrollX -= S(40); break;
	case SB_LINERIGHT: m_scrollX += S(40); break;
	case SB_PAGELEFT: m_scrollX -= si.nPage; break;
	case SB_PAGERIGHT: m_scrollX += si.nPage; break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION: m_scrollX = si.nTrackPos; break;
	default: return;
	}
	m_follow = false;
	UpdateScrollBar();
	Redraw();
}


BOOL CTimelineWnd::OnMouseWheel(UINT flags, short delta, CPoint point)
{
	ScreenToClient(&point);
	const bool editor = point.y >= Splitter().bottom;
	const double steps = delta / static_cast<double>(WHEEL_DELTA);
	if((flags & MK_CONTROL) || Ruler().PtInRect(point) || NoteRuler().PtInRect(point))
	{
		// Место под мышью остаётся на месте.
		if(editor)
		{
			const double at = XNote(point.x) / Beat;
			m_notePxPerBeat = std::clamp(m_notePxPerBeat * std::pow(1.25, steps), 4.0, 2000.0);
			m_noteScrollX = std::max(0, static_cast<int>(at * m_notePxPerBeat) - static_cast<int>(point.x - NoteRuler().left));
		} else
		{
			const double at = XBeat(point.x);
			// Мельче, чем вся песня в половину окна, незачем.
			const double whole = std::clamp(Ruler().Width() / (2.0 * std::max(m_songEnd, 1.0)), 0.25, 24.0);
			m_pxPerBeat = std::clamp(m_pxPerBeat * std::pow(1.25, steps), std::min(whole, m_pxPerBeat), 800.0);
			m_scrollX = static_cast<int>(at * m_pxPerBeat) - (point.x - Ruler().left);
		}
	} else if(flags & MK_SHIFT)
	{
		if(editor)
			m_noteScrollX = std::max(0, m_noteScrollX - static_cast<int>(steps * S(80)));
		else
			m_scrollX -= static_cast<int>(steps * S(80)), m_follow = false;
	} else if(editor)
	{
		m_noteScrollY -= static_cast<int>(steps * KeyHeight() * 3);
	} else
	{
		m_scrollY -= static_cast<int>(steps * TrackHeight());
	}
	m_scrollY = std::clamp(m_scrollY, 0, std::max(0, TrackCount() * TrackHeight() - static_cast<int>(Tracks().Height())));
	m_noteScrollY = std::clamp(m_noteScrollY, 0, std::max(0, (NOTE_MAX - NOTE_MIN + 1) * KeyHeight() - static_cast<int>(NoteArea().Height())));
	UpdateScrollBar();
	Redraw();
	return TRUE;
}


void CTimelineWnd::OnLButtonDown(UINT flags, CPoint point)
{
	SetFocus();
	if(m_drag != Drag::None)
		return;
	const bool ctrl = (flags & MK_CONTROL) != 0, shift = (flags & MK_SHIFT) != 0;
	if(Button(0).PtInRect(point))
		return TogglePlay();
	if(Button(1).PtInRect(point))
		return m_doc.OnPlayerStop();
	if(Button(2).PtInRect(point))
	{
		m_follow = !m_follow;
		return Redraw();
	}
	if(Button(3).PtInRect(point))
		return SnapMenu();
	if(Splitter().PtInRect(point))
		return StartDrag(Drag::Split, point);
	if(Ruler().PtInRect(point))
	{
		StartDrag(Drag::Seek, point);
		return SeekTo(XBeat(point.x), false);
	}
	const CRect tracks = Tracks();
	if(point.y >= tracks.top && point.y < tracks.bottom && point.x < tracks.left)
	{
		// Mute и Solo.
		const int track = (point.y - tracks.top + m_scrollY) / TrackHeight();
		const int fromRight = tracks.left - point.x;
		if(track < TrackCount() && fromRight <= S(46))
		{
			const bool solo = fromRight <= S(25);
			Change([&](Timeline::Data &data)
			{
				EnsureTracks(data, track + 1);
				auto &t = data.tracks[track];
				(solo ? t.solo : t.mute) = !(solo ? t.solo : t.mute);
			});
		}
		return;
	}
	if(tracks.PtInRect(point))
	{
		m_notes.clear();
		const int index = ClipAt(point);
		if(index < 0)
		{
			if(!ctrl && !shift)
				m_clips.clear();
			StartDrag(Drag::ClipSelect, point);
			return Redraw();
		}
		const bool wasSelected = m_clips.count(index) != 0;
		if(shift)
		{
			if(wasSelected)
				m_clips.erase(index);
			else
				m_clips.insert(index);
			return Redraw();
		}
		if(!wasSelected)
		{
			SelectClip(index);
		} else if(m_current != index)
		{
			const auto keep = m_clips;
			SelectClip(index);
			m_clips = keep;
		}
		const CRect r = ClipRect(Data().clips[index]);
		const int edge = std::min(S(6), static_cast<int>(r.Width()) / 4);
		m_dragCopy = ctrl;
		StartDrag(!ctrl && point.x >= r.right - edge ? Drag::ClipRight : !ctrl && point.x < r.left + edge ? Drag::ClipLeft : Drag::ClipMove, point);
		return Redraw();
	}
	const auto *part = CurrentPart();
	if(!part)
		return;
	if(InstrumentButton().PtInRect(point))
		return InstrumentMenu();
	const CRect area = NoteArea();
	if(point.x < area.left && point.y >= area.top && point.y < area.bottom)
	{
		StartDrag(Drag::Keys, point);
		Preview(static_cast<uint8>(YNote(point.y)));
		return Redraw();
	}
	if(VolumeArea().PtInRect(point))
	{
		StartDrag(Drag::Volume, point);
		return OnMouseMove(flags, point);
	}
	if(!area.PtInRect(point))
		return;
	if(ctrl)
	{
		m_notes.clear();
		StartDrag(Drag::NoteSelect, point);
		return Redraw();
	}
	const int index = NoteAt(point);
	if(index >= 0)
	{
		const auto note = part->notes[index];
		if(!NoteSelected(note))
			m_notes.assign(1, note);
		m_newLength = note.length;
		m_newVolume = note.volume;
		m_dragNote = note;
		const CRect r = NoteRect(note);
		m_dragCopy = shift;
		StartDrag(!shift && point.x >= r.right - std::min(S(7), static_cast<int>(r.Width()) / 3) ? Drag::NoteRight : Drag::NoteMove, point);
	} else
	{
		if(!EnsureFormat())
			return;
		Timeline::Note note;
		const int32 snap = Snap();
		note.start = std::max(0, static_cast<int32>(std::floor(XNote(point.x) / snap)) * snap);
		note.length = m_newLength > 0 ? m_newLength : std::max(snap, Timeline::TicksPerBeat / 4);
		note.note = static_cast<uint8>(YNote(point.y));
		note.volume = m_newVolume;
		const uint16 p = Data().clips[m_current].part;
		m_notes.clear();
		m_dragCopy = false;
		StartDrag(Drag::NoteMove, point);
		const auto original = m_before;
		Live([&](Timeline::Data &data)
		{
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


void CTimelineWnd::OnMouseMove(UINT, CPoint point)
{
	if(m_drag == Drag::None)
		return;
	m_dragTo = point;
	const int32 bar = Round(BeatsPerBar() * Beat, 1);
	const auto currentPart = [&](Timeline::Data &data) -> uint16 { return data.clips[m_currentBefore].part; };
	switch(m_drag)
	{
	case Drag::Pan:
		m_scrollX = m_panX - (point.x - m_dragFrom.x);
		m_scrollY = std::clamp(m_panY - static_cast<int>(point.y - m_dragFrom.y), 0, std::max(0, TrackCount() * TrackHeight() - static_cast<int>(Tracks().Height())));
		UpdateScrollBar();
		Redraw();
		break;
	case Drag::PanEditor:
		m_noteScrollX = std::max(0, m_panX - static_cast<int>(point.x - m_dragFrom.x));
		m_noteScrollY = std::clamp(m_panY - static_cast<int>(point.y - m_dragFrom.y), 0, std::max(0, (NOTE_MAX - NOTE_MIN + 1) * KeyHeight() - static_cast<int>(NoteArea().Height())));
		Redraw();
		break;
	case Drag::Split:
		m_split = std::max<int>(0, point.y);
		Redraw();
		break;
	case Drag::Seek:
		SeekTo(XBeat(point.x), false);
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
			Redraw();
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
			if(m_drag == Drag::ClipMove)
			{
				if(std::abs(point.x - m_dragFrom.x) < S(4) && std::abs(point.y - m_dragFrom.y) < S(4) && Data() == m_before)
					break;
				int32 dx = Round(grabbed.start + moved, snap) - grabbed.start;
				int dy = static_cast<int>(std::floor((point.y - Tracks().top + m_scrollY) / static_cast<double>(TrackHeight()))) - grabbed.track;
				int top = INT_MAX, bottom = 0;
				for(size_t i : m_clipsBefore)
				{
					dx = std::max(dx, -m_before.clips[i].start);
					top = std::min<int>(top, m_before.clips[i].track);
					bottom = std::max<int>(bottom, m_before.clips[i].track);
				}
				dy = std::clamp(dy, -top, static_cast<int>(Timeline::MaxTracks) - 1 - bottom);
				if(moved == 0 && dy == 0)
					dx = 0;
				Live([&](Timeline::Data &data)
				{
					EnsureTracks(data, bottom + dy + 1);
					for(size_t i : m_clipsBefore)
					{
						if(m_dragCopy)
							data.clips.push_back(data.clips[i]);
						data.clips[i].start += dx;
						data.clips[i].track = static_cast<uint16>(data.clips[i].track + dy);
					}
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
							const int32 delta = Round(grabbed.start + grabbed.length + moved, snap) - grabbed.start - grabbed.length;
							clip.length = std::max(clip.length + delta, std::min(clip.length, snap));
						} else
						{
							int32 delta = Round(grabbed.start + moved, snap) - grabbed.start;
							delta = std::clamp(delta, -clip.start, std::max(0, clip.length - std::min(clip.length, snap)));
							clip.start += delta;
							clip.length -= delta;
							const int32 length = data.parts[clip.part].length;
							clip.offset = ((clip.offset + delta) % length + length) % length;
						}
					}
				});
			}
		}
		break;
	case Drag::NoteSelect:
		{
			CRect box(m_dragFrom, point);
			box.NormalizeRect();
			box.right++;
			box.bottom++;
			m_notes.clear();
			if(const auto *part = CurrentPart())
				for(const auto &note : part->notes)
					if(CRect common; common.IntersectRect(box, NoteRect(note)))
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
			int dy = 0;
			if(m_drag == Drag::NoteMove)
			{
				if(std::abs(point.x - m_dragFrom.x) >= S(3))
					dx = Round(m_dragNote.start + moved, snap) - m_dragNote.start;
				dy = YNote(point.y) - m_dragNote.note;
				for(const auto &n : m_notesBefore)
				{
					dx = std::max(dx, -n.start);
					dy = std::clamp(dy, NOTE_MIN - n.note, NOTE_MAX - n.note);
				}
			} else
			{
				dl = Round(m_dragNote.start + m_dragNote.length + moved, snap) - m_dragNote.start - m_dragNote.length;
			}
			std::vector<Timeline::Note> result;
			for(auto n : m_notesBefore)
			{
				n.start += dx;
				n.note = static_cast<uint8>(n.note + dy);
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
			});
			m_notes = std::move(result);
			if(dl)
				m_newLength = std::max(m_dragNote.length + dl, std::min(m_dragNote.length, snap));
			if(m_drag == Drag::NoteMove)
				Preview(static_cast<uint8>(m_dragNote.note + dy));
		}
		break;
	case Drag::NoteErase:
		if(const int index = NoteAt(point); index >= 0)
		{
			const auto note = CurrentPart()->notes[index];
			CriticalSection cs;
			auto &data = m_doc.GetSoundFile().m_timeline;
			data.parts[data.clips[m_current].part].notes.erase(data.parts[data.clips[m_current].part].notes.begin() + index);
			m_notes.erase(std::remove(m_notes.begin(), m_notes.end(), note), m_notes.end());
			Redraw();
		}
		break;
	case Drag::Volume:
		{
			const CRect area = VolumeArea();
			const int value = std::clamp(static_cast<int>(area.bottom - point.y) * Timeline::MaxVolume / std::max<int>(1, area.Height() - S(6)), 1, static_cast<int>(Timeline::MaxVolume));
			CriticalSection cs;
			auto &data = m_doc.GetSoundFile().m_timeline;
			auto &notes = data.parts[data.clips[m_current].part].notes;
			// Аккорд: меняется выделенное, если выделение есть под мышью.
			std::vector<Timeline::Note *> under;
			bool anySelected = false;
			int nearest = S(8);
			for(const auto &n : notes)
				nearest = std::min(nearest, std::abs(NoteX(n.start) + S(1) - static_cast<int>(point.x)));
			for(auto &n : notes)
			{
				if(nearest < S(8) && std::abs(NoteX(n.start) + S(1) - static_cast<int>(point.x)) == nearest)
				{
					under.push_back(&n);
					anySelected |= NoteSelected(n);
				}
			}
			for(auto *n : under)
			{
				const auto selected = std::find(m_notes.begin(), m_notes.end(), *n);
				if(anySelected && selected == m_notes.end())
					continue;
				n->volume = static_cast<uint8>(value);
				if(selected != m_notes.end())
					selected->volume = n->volume;
				m_newVolume = n->volume;
			}
			Redraw();
		}
		break;
	case Drag::Keys:
		Preview(static_cast<uint8>(YNote(point.y)));
		Redraw();
		break;
	case Drag::None:
		break;
	}
}


void CTimelineWnd::OnLButtonUp(UINT, CPoint point)
{
	if(m_drag == Drag::None || m_drag == Drag::Pan || m_drag == Drag::PanEditor || m_drag == Drag::NoteErase)
		return;
	const Drag drag = std::exchange(m_drag, Drag::None);
	ReleaseCapture();
	PreviewOff();
	if(drag == Drag::Seek)
		SeekTo(XBeat(point.x), true);
	if(drag == Drag::ClipMove || drag == Drag::ClipRight || drag == Drag::ClipLeft)
		EnsureFormat();
	FinishEdit();
	UpdateScrollBar();
}


// Мышь отобрали посреди действия (Alt+Tab, окно сообщения): оно завершается как есть.
void CTimelineWnd::OnCaptureChanged(CWnd *wnd)
{
	if(wnd != this && m_drag != Drag::None)
	{
		m_drag = Drag::None;
		PreviewOff();
		FinishEdit();
	}
}


void CTimelineWnd::OnLButtonDblClk(UINT flags, CPoint point)
{
	const CRect tracks = Tracks();
	if(PatternTrack().PtInRect(point))
	{
		const double beat = XBeat(point.x);
		for(const auto &block : m_blocks)
			if(beat >= block.start && beat < block.end)
				return m_doc.ViewPattern(m_doc.GetSoundFile().Order(0)[block.order], block.order);
		return;
	}
	if(tracks.PtInRect(point) && ClipAt(point) < 0)
	{
		const int track = (point.y - tracks.top + m_scrollY) / TrackHeight();
		if(track < TrackCount())
			CreateClip(track, XBeat(point.x));
		return;
	}
	OnLButtonDown(flags, point);
}


void CTimelineWnd::OnRButtonDown(UINT flags, CPoint point)
{
	SetFocus();
	if(m_drag != Drag::None || !CurrentPart() || !NoteArea().PtInRect(point))
		return;
	StartDrag(Drag::NoteErase, point);
	OnMouseMove(flags, point);
}


void CTimelineWnd::OnRButtonUp(UINT, CPoint point)
{
	if(m_drag == Drag::NoteErase)
	{
		m_drag = Drag::None;
		ReleaseCapture();
		FinishEdit();
		return;
	}
	if(m_drag != Drag::None)
		return;
	const CRect tracks = Tracks();
	if(PatternTrack().PtInRect(point))
		return PatternMenu(point);
	if(point.y < tracks.top || point.y >= tracks.bottom)
		return;
	const int track = (point.y - tracks.top + m_scrollY) / TrackHeight();
	if(const int clip = ClipAt(point); clip >= 0)
	{
		if(!m_clips.count(clip))
			SelectClip(clip);
		ClipMenu(clip, point);
	} else if(track < TrackCount())
	{
		TrackMenu(track, point);
	}
}


void CTimelineWnd::OnMButtonDown(UINT, CPoint point)
{
	if(m_drag != Drag::None)
		return;
	const bool editor = point.y >= Splitter().bottom;
	m_panX = editor ? m_noteScrollX : m_scrollX;
	m_panY = editor ? m_noteScrollY : m_scrollY;
	m_follow = m_follow && editor;
	StartDrag(editor ? Drag::PanEditor : Drag::Pan, point);
}


void CTimelineWnd::OnMButtonUp(UINT, CPoint)
{
	if(m_drag != Drag::Pan && m_drag != Drag::PanEditor)
		return;
	m_drag = Drag::None;
	ReleaseCapture();
	m_before = {};
}


BOOL CTimelineWnd::OnSetCursor(CWnd *wnd, UINT hit, UINT message)
{
	if(hit != HTCLIENT)
		return CWnd::OnSetCursor(wnd, hit, message);
	CPoint point;
	::GetCursorPos(&point);
	ScreenToClient(&point);
	LPCTSTR cursor = IDC_ARROW;
	if(Splitter().PtInRect(point))
	{
		cursor = IDC_SIZENS;
	} else if(const int clip = ClipAt(point); clip >= 0)
	{
		const CRect r = ClipRect(Data().clips[clip]);
		const int edge = std::min(S(6), static_cast<int>(r.Width()) / 4);
		if(!Key(VK_CONTROL) && (point.x >= r.right - edge || point.x < r.left + edge))
			cursor = IDC_SIZEWE;
	} else if(const int note = NoteAt(point); note >= 0)
	{
		const CRect r = NoteRect(CurrentPart()->notes[note]);
		if(!Key(VK_SHIFT) && point.x >= r.right - std::min(S(7), static_cast<int>(r.Width()) / 3))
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
	const CPoint at = ScreenPos(CPoint(Button(3).left, Button(3).bottom));
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this);
	if(!id)
		return;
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
	CMenu menu;
	menu.CreatePopupMenu();
	int items = 0;
	for(int i = 1; i <= count; i++)
	{
		if(sndFile.GetNumInstruments() && !sndFile.Instruments[i])
			continue;
		menu.AppendMenu(MF_STRING | (items && items % 32 == 0 ? MF_MENUBARBREAK : 0) | (part->instrument == i ? MF_CHECKED : 0), i, InstrumentName(static_cast<INSTRUMENTINDEX>(i)));
		items++;
	}
	const CPoint at = ScreenPos(CPoint(InstrumentButton().left, InstrumentButton().bottom));
	if(const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this); id)
		SetInstrument(static_cast<INSTRUMENTINDEX>(id));
}


void CTimelineWnd::ClipMenu(int index, CPoint point)
{
	const auto &data = Data();
	const auto partIndex = data.clips[index].part;
	const bool linked = std::count_if(data.clips.begin(), data.clips.end(), [&](const auto &c) { return c.part == partIndex; }) > 1;
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING, 1, _T("&Duplicate\tCtrl+D"));
	menu.AppendMenu(MF_STRING | (linked ? 0 : MF_GRAYED), 2, _T("&Make Unique"));
	menu.AppendMenu(MF_STRING, 3, _T("&Split Here"));
	menu.AppendMenu(MF_STRING, 4, _T("&Rename..."));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, 5, _T("Stretch x&2"));
	menu.AppendMenu(MF_STRING, 6, _T("Stretch x&1/2"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, 7, _T("D&elete\tDel"));
	const CPoint at = ScreenPos(point);
	switch(menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this))
	{
	case 1: DuplicateClips(); break;
	case 2: MakeUnique(); break;
	case 3: SplitClips(XBeat(point.x)); break;
	case 4:
		{
			CInputDlg dlg(this, _T("Segment name:"), mpt::ToCString(mpt::Charset::UTF8, Data().parts[partIndex].name), 200);
			if(dlg.DoModal() == IDOK)
				Change([&](Timeline::Data &d) { d.parts[partIndex].name = mpt::ToCharset(mpt::Charset::UTF8, dlg.resultAsString); });
		}
		break;
	case 5: Stretch(2.0); break;
	case 6: Stretch(0.5); break;
	case 7:
		m_notes.clear();
		DeleteSelection();
		break;
	}
}


void CTimelineWnd::TrackMenu(int track, CPoint point)
{
	const bool exists = track < static_cast<int>(Data().tracks.size());
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (point.x < Tracks().left ? MF_GRAYED : 0), 1, _T("New &Segment"));
	menu.AppendMenu(MF_STRING | (m_clipClipboard.empty() ? MF_GRAYED : 0), 2, _T("&Paste at Cursor\tCtrl+V"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, 3, _T("&Rename Track..."));
	menu.AppendMenu(MF_STRING | (exists ? 0 : MF_GRAYED), 4, _T("&Delete Track"));
	const CPoint at = ScreenPos(point);
	switch(menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this))
	{
	case 1: CreateClip(track, XBeat(point.x)); break;
	case 2: Paste(); break;
	case 3:
		{
			CInputDlg dlg(this, _T("Track name:"), exists ? mpt::ToCString(mpt::Charset::UTF8, Data().tracks[track].name) : CString(), 200);
			if(dlg.DoModal() == IDOK)
				Change([&](Timeline::Data &d) { EnsureTracks(d, track + 1); d.tracks[track].name = mpt::ToCharset(mpt::Charset::UTF8, dlg.resultAsString); });
		}
		break;
	case 4:
		m_clips.clear();
		m_notes.clear();
		m_current = -1;
		Change([&](Timeline::Data &d)
		{
			d.tracks.erase(d.tracks.begin() + track);
			d.clips.erase(std::remove_if(d.clips.begin(), d.clips.end(), [&](const auto &c) { return c.track == track; }), d.clips.end());
			for(auto &clip : d.clips)
				if(clip.track > track)
					clip.track--;
		});
		break;
	}
}


void CTimelineWnd::PatternMenu(CPoint point)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	const double beat = XBeat(point.x);
	const Block *block = nullptr;
	for(const auto &b : m_blocks)
		if(beat >= b.start && (beat < b.end || &b == &m_blocks.back()))
			block = &b;
	// Состав порядка меняем только у той последовательности, что открыта в трекере.
	const bool edit = block && sndFile.Order.GetCurrentSequenceIndex() == 0;
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (block ? 0 : MF_GRAYED), 1, _T("&Edit Pattern"));
	menu.AppendMenu(MF_STRING | (edit ? 0 : MF_GRAYED), 2, _T("&Insert Empty Pattern After"));
	menu.AppendMenu(MF_STRING | (edit ? 0 : MF_GRAYED), 3, _T("&Repeat Pattern"));
	menu.AppendMenu(MF_STRING | (edit && m_blocks.size() > 1 ? 0 : MF_GRAYED), 4, _T("Remove from &Order"));
	const CPoint at = ScreenPos(point);
	const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, this);
	if(!id || !block)
		return;
	const ORDERINDEX order = block->order;
	const PATTERNINDEX pattern = sndFile.Order(0)[order];
	if(id == 1)
		return m_doc.ViewPattern(pattern, order);
	{
		CriticalSection cs;
		if(id == 2)
			m_doc.InsertPattern(sndFile.Patterns.IsValidPat(pattern) ? sndFile.Patterns[pattern].GetNumRows() : 64, order + 1);
		else if(id == 3)
			sndFile.Order(0).insert(order + 1, 1, pattern);
		else
			sndFile.Order(0).Remove(order, order);
	}
	m_doc.SetModified();
	m_doc.UpdateAllViews(nullptr, SequenceHint().Data());
	m_doc.UpdateAllViews(nullptr, PatternHint().Names());
	Rebuild();
}


bool CTimelineWnd::OnKey(UINT key)
{
	const bool ctrl = Key(VK_CONTROL), shift = Key(VK_SHIFT);
	if(ctrl)
	{
		switch(key)
		{
		case 'Z': shift ? Restore(m_redo, m_undo) : Restore(m_undo, m_redo); return true;
		case 'Y': Restore(m_redo, m_undo); return true;
		case 'C': Copy(); return true;
		case 'X': Copy(); DeleteSelection(); return true;
		case 'V': Paste(); return true;
		case 'B':
		case 'D': DuplicateClips(); return true;
		case 'A':
			// Что выделять, решает мышь: над редактором — ноты, иначе — сегменты.
			{
				CPoint point;
				::GetCursorPos(&point);
				ScreenToClient(&point);
				m_notes.clear();
				if(const auto *part = CurrentPart(); part && point.y >= Splitter().bottom)
				{
					m_notes = part->notes;
				} else
				{
					for(size_t i = 0; i < Data().clips.size(); i++)
						m_clips.insert(i);
				}
				Redraw();
			}
			return true;
		}
		return false;
	}
	switch(key)
	{
	case VK_SPACE: TogglePlay(); return true;
	case VK_DELETE: DeleteSelection(); return true;
	case VK_HOME: SeekTo(0, true); m_scrollX = 0; UpdateScrollBar(); Redraw(); return true;
	case VK_ESCAPE:
		m_notes.clear();
		m_clips.clear();
		Redraw();
		return true;
	case 'F': m_follow = !m_follow; Redraw(); return true;
	case VK_UP:
	case VK_DOWN:
	case VK_LEFT:
	case VK_RIGHT:
		// Выделенные ноты: полутон (с Shift — октава) и шаг сетки.
		if(!m_notes.empty() && CurrentPart())
		{
			int dy = key == VK_UP ? 1 : key == VK_DOWN ? -1 : 0;
			if(shift)
				dy *= 12;
			int32 dx = key == VK_RIGHT ? Snap() : key == VK_LEFT ? -Snap() : 0;
			for(const auto &n : m_notes)
				if(n.note + dy < NOTE_MIN || n.note + dy > NOTE_MAX || n.start + dx < 0)
					return true;
			auto result = m_notes;
			for(auto &n : result)
			{
				n.start += dx;
				n.note = static_cast<uint8>(n.note + dy);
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
		if(repeat && (msg->wParam == VK_SPACE || msg->wParam == 'F'))
			return TRUE;
		if(OnKey(static_cast<UINT>(msg->wParam)))
			return TRUE;
	}
	return CWnd::PreTranslateMessage(msg);
}

OPENMPT_NAMESPACE_END
