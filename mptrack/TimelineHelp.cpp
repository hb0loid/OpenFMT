/*
 * TimelineHelp.cpp
 * ----------------
 * Purpose: Timeline window: the sheet of mouse and keyboard actions.
 * Notes  : Текст — обычные строки «чем: что делает.  чем: что делает.», разделы через пустую строку.
 *          Окно само раскладывает его таблицей, поэтому переводится он как любой другой текст.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "DarkUI.h"
#include "DialogBase.h"
#include "HighDPISupport.h"
#include "Lang.h"
#include "MouseConfigDlg.h"
#include "resource.h"

#include <algorithm>
#include <array>

OPENMPT_NAMESPACE_BEGIN

namespace
{
class HelpDialog : public DialogBase
{
public:
	HelpDialog(CWnd *parent, const CString &text)
		: DialogBase{IDD_INFO_BOX, parent}
	{
		m_sections.emplace_back();
		for(int from = 0; from <= text.GetLength();)
		{
			const int found = text.Find(_T('\n'), from), end = found < 0 ? text.GetLength() : found;
			AddLine(text.Mid(from, end - from).Trim());
			from = end + 1;
		}
	}

private:
	struct Row
	{
		CString key, action;
		CRect keyRect, actionRect;
	};

	struct Section
	{
		CString title;
		std::vector<Row> rows;
		CRect titleRect;
	};

	std::vector<Section> m_sections;
	CFont m_bold;

	int S(int pixels) const { return HighDPISupport::ScalePixels(pixels, m_hWnd); }

	void AddLine(const CString &line)
	{
		if(line.IsEmpty())
		{
			m_sections.emplace_back();
			return;
		}
		auto &section = m_sections.back();
		for(int from = 0; from < line.GetLength();)
		{
			const int found = line.Find(_T("  "), from), end = found < 0 ? line.GetLength() : found;
			const CString item = line.Mid(from, end - from).Trim();
			from = end + 2;
			const int colon = item.FindOneOf(_T(":\xFF1A"));
			if(colon < 0 && section.rows.empty() && section.title.IsEmpty())
				section.title = item;
			else if(!item.IsEmpty())
				section.rows.push_back({item.Left(std::max(colon, 0)).Trim(), item.Mid(colon + 1).Trim().TrimRight(_T(".\x3002"))});
		}
	}

	// Перенос по словам в разы дороже одной строки, когда буквы берутся из другого шрифта (японский, китайский).
	static void Draw(CDC &dc, const CString &text, CRect r)
	{
		dc.DrawText(text, r, DT_NOPREFIX | (dc.GetTextExtent(text).cx <= r.Width() ? DT_SINGLELINE : DT_WORDBREAK));
	}

	static int Height(CDC &dc, const CString &text, int width)
	{
		CRect r(0, 0, width, 0);
		dc.DrawText(text, r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
		return r.Height();
	}

	// Разделы идут в ту колонку, что сейчас короче. Возвращает размер всей таблицы.
	CSize Place(CDC &dc, int keyWidth, int actionWidth)
	{
		const int gap = S(12), between = S(28);
		std::array<int, 2> bottom{};
		for(auto &section : m_sections)
		{
			const size_t column = bottom[1] < bottom[0] ? 1 : 0;
			const int x = static_cast<int>(column) * (keyWidth + gap + actionWidth + between);
			int &y = bottom[column];
			if(y)
				y += S(14);
			dc.SelectObject(&m_bold);
			section.titleRect = CRect(x, y, x + keyWidth + gap + actionWidth, y + Height(dc, section.title, keyWidth + gap + actionWidth));
			dc.SelectObject(GetFont());
			y = section.titleRect.bottom + S(7);
			for(auto &row : section.rows)
			{
				const int height = std::max(Height(dc, row.key, keyWidth), Height(dc, row.action, actionWidth));
				row.keyRect = CRect(x, y, x + keyWidth, y + height);
				row.actionRect = CRect(x + keyWidth + gap, y, x + keyWidth + gap + actionWidth, y + height);
				y += height + S(3);
			}
		}
		return {2 * (keyWidth + gap + actionWidth) + between, std::max(bottom[0], bottom[1])};
	}

	void Arrange()
	{
		LOGFONT font;
		GetFont()->GetLogFont(&font);
		font.lfWeight = FW_BOLD;
		m_bold.DeleteObject();
		m_bold.CreateFontIndirect(&font);

		CClientDC dc(this);
		auto *oldFont = dc.SelectObject(GetFont());
		int keyWidth = 0;
		for(const auto &section : m_sections)
			for(const auto &row : section.rows)
				keyWidth = std::max(keyWidth, static_cast<int>(dc.GetTextExtent(row.key).cx));
		keyWidth = std::min(keyWidth, S(180));

		MONITORINFO monitor{sizeof(monitor)};
		::GetMonitorInfo(::MonitorFromWindow(GetParent()->GetSafeHwnd(), MONITOR_DEFAULTTONEAREST), &monitor);
		const CRect screen = monitor.rcWork;
		CWnd *button = GetDlgItem(IDOK);
		CRect window, client, close;
		GetWindowRect(window);
		GetClientRect(client);
		button->GetClientRect(close);
		const int margin = S(16);
		const CSize extra = window.Size() - client.Size() + CSize(2 * margin, 3 * margin + close.Height());
		// Уже — легче читать, но окно должно поместиться на экран по высоте.
		CSize size;
		for(int width = S(230); width <= S(530); width += S(30))
		{
			if(size.cx && 2 * (keyWidth + width) + S(52) + extra.cx > screen.Width())
				break;
			size = Place(dc, keyWidth, width);
			if(size.cy + extra.cy <= screen.Height() * 4 / 5)
				break;
		}
		dc.SelectObject(oldFont);
		for(auto &section : m_sections)
		{
			section.titleRect.OffsetRect(margin, margin);
			for(auto &row : section.rows)
			{
				row.keyRect.OffsetRect(margin, margin);
				row.actionRect.OffsetRect(margin, margin);
			}
		}
		SetWindowPos(nullptr, 0, 0, size.cx + extra.cx, size.cy + extra.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
		button->SetWindowPos(nullptr, margin + size.cx - close.Width(), 2 * margin + size.cy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
		CenterWindow();
		Invalidate();
	}

	BOOL OnInitDialog() override
	{
		DialogBase::OnInitDialog();
		SetWindowText(Lang::Tr(_T("Timeline")));
		ModifyStyle(WS_THICKFRAME, 0, SWP_FRAMECHANGED);
		GetDlgItem(IDC_EDIT1)->ShowWindow(SW_HIDE);
		Arrange();
		return TRUE;
	}

	void OnDPIChanged() override
	{
		DialogBase::OnDPIChanged();
		Arrange();
	}

	void OnPaint()
	{
		CPaintDC dc(this);
		dc.SetBkMode(TRANSPARENT);
		auto *oldFont = dc.SelectObject(&m_bold);
		dc.SetTextColor(DarkUI::Color(COLOR_BTNTEXT));
		for(auto &section : m_sections)
		{
			Draw(dc, section.title, section.titleRect);
			dc.FillSolidRect(section.titleRect.left, section.titleRect.bottom + S(2), section.titleRect.Width(), 1, DarkUI::Color(COLOR_BTNSHADOW));
			dc.SetBkMode(TRANSPARENT);
		}
		dc.SelectObject(GetFont());
		for(auto &section : m_sections)
		{
			for(auto &row : section.rows)
			{
				dc.SetTextColor(DarkUI::Color(COLOR_HOTLIGHT));
				Draw(dc, row.key, row.keyRect);
				dc.SetTextColor(DarkUI::Color(COLOR_BTNTEXT));
				Draw(dc, row.action, row.actionRect);
			}
		}
		dc.SelectObject(oldFont);
	}

	DECLARE_MESSAGE_MAP()
};


BEGIN_MESSAGE_MAP(HelpDialog, DialogBase)
	ON_WM_PAINT()
END_MESSAGE_MAP()
}  // namespace


void CTimelineWnd::ShowHelp()
{
	CString text = Lang::Tr(_T(
		"Tracks\n"
		"Double-click: new segment.  Ctrl+drag: linked copy.\n"
		"Drag the right edge: repeat.  Ctrl+drag an edge: stretch.\n"
		"S: split at the cursor, with Shift: all tracks.  [ and ]: start or end at the cursor.  Click: move the cursor.\n"
		"Ctrl+G: group.  Ctrl+U: ungroup.  Double-click a segment: its editor on the whole window, E or Esc: back.\n"
		"Drag the bottom edge of the tracks up: the editor under them, down: hide it.\n"
		"U: mute.  Shift+Del: delete and close the gap.  Alt+drag: move what is inside the segment.  Yellow line: volume.  Shift+Left, Shift+Right: previous, next edge.\n"
		"R: ripple, an edit also moves the following segments of the track.\n"
		"J: merge the segments into one, audio is glued into a new sample.  Right-click a segment: split by silence or hits, remove unused audio from the song.\n"
		"Audio: drag the upper corners for fades, right-click a fade or a crossfade for its shape.  Reverse, Normalize: right-click the segment.\n"
		"Drag a track by its name: move it.  Double-click the name: rename.  Drag the bottom edge of a name: height of this track, double-click it: like the others.\n"
		"Track menu, Folder: volume, pan, M, S and effects of a folder apply to its tracks too.  M, S: drag over several tracks.  Ctrl+click S: only this track.\n"
		"\n"
		"Patterns\n"
		"Drag: move in the song, onto a track: new segment.  Ctrl+drag: copy.  Click: select, with Shift: from one to another, with Ctrl: one more.\n"
		"U: mute.  Ctrl+D: repeat.  Del: remove from the song.  Ctrl+L: loop.  Double-click: open.\n"
		"\n"
		"Ruler\n"
		"Click or drag: move the cursor.  Drag the strip above: loop this part.  Q: loop on or off.  I, O: start and end of the loop at the cursor.  Ctrl+L: loop the selected segments.\n"
		"M: marker at the cursor.  Double-click a marker: name.  1 to 9: go to a marker.  Ctrl+Left, Ctrl+Right: previous, next marker.  Right-click a marker: repeat, move or cut out its part of the song.\n"
		"Right-click: end of the song here.  Right-click the tempo: find it from a recording.\n"
		"\n"
		"Notes\n"
		"Click: add.  Right button: erase.  Shift+drag, Shift+click: add to the selection.  Ctrl+drag: copy.\n"
		"Red line: end of the segment, drag it, or ] past the last note.  Right edge: length.  Arrows: move, with Shift by an octave.\n"
		"Selected notes have a frame: drag its left or right side to stretch them in time.  Strip below the notes: drag to set values, Shift+drag: a straight line.\n"
		"S: split at the cursor, with Shift: all notes.  [ and ]: start or end at the cursor.  L: legato, with Shift: slide.  P: pitch curve.  Q: quantize.  Enter: properties.\n"
		"Menu: chords, arpeggio, humanize, swing, strum, splitting notes.\n"
		"Scale button: rows outside the scale are darker; its menu finds the scale from the notes and keeps new notes in it.  Ctrl+click a piano key: select all its notes, with Shift: add them.\n"
		"D: a row for every drum.  Drag an instrument here: add a row.\n"
		"Instrument list on the left: a click there gives the instrument to the selected notes.  Alt+click or Alt+drag over notes: the same with the mouse.  Right-click an instrument: a drum with its own hits, or keys for all notes.\n"
		"G: notes of other segments.  PgUp, PgDn, or the middle button on such a note: open another segment.  Ctrl+right-click: menu.\n"
		"K: letters play and enter notes at the cursor.  Right arrow with keys held: longer.  Backspace: step back.\n"
		"Ctrl+R: record from the cursor.  Right-click the record button: count-in, metronome, replacing old notes, takes.\n"
		"While recording, knobs of plugins and track sliders are written into graphs.\n"
		"T, Shift+T: next, previous take of the segment.%n\n"
		"\n"
		"Graphs\n"
		"Click: add a point.  Middle of a line: bend.  Double-click: exact value.  Right button: erase.  Drag past the line: select points, also of pitch curves.  Shift+click: add or remove one.\n"
		"P: draw by hand, with Shift: a straight line.  Right-click past the points: smooth or straight line.\n"
		"Ctrl+drag a point, also of a pitch curve: pull out its handles, like with a pen.  Drag a handle: shape of the line, with Ctrl: only this side, with Shift: level.  Ctrl+click a point: corner or smooth.\n"
		"Several selected points have a frame: drag its sides to stretch them.  Right-click past the points: fill with a shape, flip.  Ctrl+C, Ctrl+V: also in the strip.\n"
		"The strip below the notes can show a graph too: click its name to choose.  By Notes: a bar for every note instead of the line.  Drag its upper edge: height.\n"
		"\n"
		"Instruments\n"
		"Click: instrument of new and selected notes.  Double-click: open it.  Right-click: use it for the whole segment.\n"
		"Drag onto a track: new segment.  Drag onto a segment: replace.\n"
		"\n"
		"Everywhere\n"
		"Bottom strip: the whole song.  Drag it: scroll.  Drag an edge of the frame: zoom.\n"
		"+ and -: pitch of the selected notes or segments by a semitone, with Shift: an octave, with Ctrl: a cent.\n"
		"%w  Middle button: pan.\n"
		"Up, Down: zoom, with Ctrl: height.  Z: show everything.  Shift+Z: show the selected segments.  Alt while dragging: no snap."));
	// Колесо — как его настроили; у пианоролла отдельно, только если там иначе.
	const CString tracks = Wheel::Describe(Wheel::Place::Tracks, true), notes = Wheel::Describe(Wheel::Place::Notes, true);
	text.Replace(_T("%w"), tracks);
	text.Replace(_T("%n"), notes == tracks ? CString() : _T("  ") + notes);
	HelpDialog(this, text).DoModal();
}


OPENMPT_NAMESPACE_END
