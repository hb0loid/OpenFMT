/*
 * PianoRoll.cpp
 * -------------
 * Purpose: Piano roll view of a whole song (view only)
 * Notes  : (currently none)
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "PianoRoll.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "resource.h"
#include "../soundlib/Sndfile.h"

OPENMPT_NAMESPACE_BEGIN

namespace
{
constexpr UINT_PTR RefreshTimer = 1;
constexpr const TCHAR *NoteNames[12] = {_T("C-"), _T("C#"), _T("D-"), _T("D#"), _T("E-"), _T("F-"), _T("F#"), _T("G-"), _T("G#"), _T("A-"), _T("A#"), _T("B-")};
}  // namespace

BEGIN_MESSAGE_MAP(CPianoRollWnd, CWnd)
	ON_WM_CREATE()
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_SIZE()
	ON_WM_TIMER()
	ON_WM_HSCROLL()
	ON_WM_VSCROLL()
	ON_WM_MOUSEWHEEL()
	ON_WM_LBUTTONDOWN()
	ON_WM_KEYDOWN()
END_MESSAGE_MAP()


bool CPianoRollWnd::Open()
{
	const CString cls = AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(nullptr, IDC_ARROW), nullptr, AfxGetApp()->LoadIcon(IDR_MAINFRAME));
	CString title = _T("Piano Roll - ") + m_doc.GetTitle();
	CRect frame;
	CMainFrame::GetMainFrame()->GetWindowRect(frame);
	const CRect rect(frame.left + 60, frame.top + 120, frame.left + 60 + std::max(800, frame.Width() * 3 / 4), frame.top + 120 + 420);
	return CreateEx(WS_EX_TOOLWINDOW, cls, title, WS_OVERLAPPEDWINDOW | WS_HSCROLL | WS_VSCROLL | WS_VISIBLE, rect, CMainFrame::GetMainFrame(), 0) != FALSE;
}


void CPianoRollWnd::PostNcDestroy()
{
	// Окно живёт отдельно от документа: сообщаем ему, что окна больше нет.
	m_doc.PianoRollClosed();
	delete this;
}


int CPianoRollWnd::OnCreate(LPCREATESTRUCT cs)
{
	if(CWnd::OnCreate(cs) == -1)
		return -1;
	Rebuild();
	SetTimer(RefreshTimer, 40, nullptr);
	return 0;
}


// Ноты песни по порядку проигрывания: нота длится до следующей ноты, отпускания
// или обрыва в своём канале.
void CPianoRollWnd::Rebuild()
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	m_notes.clear();
	m_orderStart.clear();
	m_channels = sndFile.GetNumChannels();
	std::vector<int> active(m_channels, -1);
	uint32 row = 0;
	const auto &order = sndFile.Order();
	for(ORDERINDEX ord = 0; ord < order.GetLength(); ord++)
	{
		const PATTERNINDEX pat = order[ord];
		// "---" кончает песню, "+++" — разделитель без строк: метки ему не нужно.
		if(pat == PATTERNINDEX_INVALID)
			break;
		m_orderStart.push_back(sndFile.Patterns.IsValidPat(pat) ? row : uint32_max);
		if(!sndFile.Patterns.IsValidPat(pat))
			continue;
		const CPattern &pattern = sndFile.Patterns[pat];
		for(ROWINDEX r = 0; r < pattern.GetNumRows(); r++, row++)
		{
			for(CHANNELINDEX c = 0; c < m_channels && c < pattern.GetNumChannels(); c++)
			{
				const ModCommand &m = *pattern.GetpModCommand(r, c);
				if(m.note == NOTE_NONE)
					continue;
				if(active[c] >= 0)
				{
					m_notes[active[c]].end = row;
					active[c] = -1;
				}
				if(m.IsNote())
				{
					active[c] = static_cast<int>(m_notes.size());
					m_notes.push_back({c, m.note, row, row + 1, ord, r});
				}
			}
		}
	}
	for(CHANNELINDEX c = 0; c < m_channels; c++)
	{
		if(active[c] >= 0)
			m_notes[active[c]].end = row;
	}
	m_totalRows = row;
	if(!m_notes.empty())
	{
		int lo = NOTE_MAX, hi = NOTE_MIN;
		for(const auto &n : m_notes)
		{
			lo = std::min<int>(lo, n.note);
			hi = std::max<int>(hi, n.note);
		}
		m_low = std::max<int>(NOTE_MIN, lo - 2);
		m_high = std::min<int>(NOTE_MAX, hi + 2);
	}
	UpdateScrollBars();
	Invalidate(FALSE);
}


int CPianoRollWnd::KeyboardWidth() const { return 44; }
int CPianoRollWnd::HeaderHeight() const { return 18; }


CRect CPianoRollWnd::Canvas() const
{
	CRect rect;
	GetClientRect(rect);
	rect.left += KeyboardWidth();
	rect.top += HeaderHeight();
	return rect;
}


void CPianoRollWnd::UpdateScrollBars()
{
	if(!m_hWnd)
		return;
	const CRect canvas = Canvas();
	SCROLLINFO si{sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS};
	si.nMax = std::max(0, static_cast<int>(m_totalRows * m_rowWidth));
	si.nPage = std::max(1, canvas.Width());
	m_scrollX = std::clamp(m_scrollX, 0, std::max(0, si.nMax - static_cast<int>(si.nPage)));
	si.nPos = m_scrollX;
	SetScrollInfo(SB_HORZ, &si, TRUE);
	si.nMax = std::max(0, (m_high - m_low + 1) * m_keyHeight);
	si.nPage = std::max(1, canvas.Height());
	m_scrollY = std::clamp(m_scrollY, 0, std::max(0, si.nMax - static_cast<int>(si.nPage)));
	si.nPos = m_scrollY;
	SetScrollInfo(SB_VERT, &si, TRUE);
}


COLORREF CPianoRollWnd::ChannelColor(CHANNELINDEX c) const
{
	// Равномерно по кругу оттенков, через золотое сечение — соседние каналы различимы.
	const double hue = std::fmod(c * 0.618033988749895, 1.0) * 6.0;
	const double s = 0.6, v = 0.95;
	const int i = static_cast<int>(hue);
	const double f = hue - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
	double r, g, b;
	switch(i % 6)
	{
	case 0: r = v; g = t; b = p; break;
	case 1: r = q; g = v; b = p; break;
	case 2: r = p; g = v; b = t; break;
	case 3: r = p; g = q; b = v; break;
	case 4: r = t; g = p; b = v; break;
	default: r = v; g = p; b = q; break;
	}
	return RGB(static_cast<int>(r * 255), static_cast<int>(g * 255), static_cast<int>(b * 255));
}


void CPianoRollWnd::OnPaint()
{
	CPaintDC dc(this);
	CRect client;
	GetClientRect(client);
	CDC mem;
	mem.CreateCompatibleDC(&dc);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&dc, client.Width(), client.Height());
	CBitmap *oldBitmap = mem.SelectObject(&bitmap);
	auto *oldFont = mem.SelectObject(CMainFrame::GetGUIFont());
	mem.SetBkMode(TRANSPARENT);

	const COLORREF back = RGB(22, 24, 28), white = RGB(36, 38, 44), black = RGB(30, 32, 37), octave = RGB(62, 64, 72),
		bar = RGB(50, 52, 60), text = RGB(160, 160, 170), cursorColor = RGB(255, 255, 255);
	mem.FillSolidRect(client, back);
	const CRect canvas = Canvas();
	const auto noteY = [&](int note) { return canvas.top + (m_high - note) * m_keyHeight - m_scrollY; };
	const auto rowX = [&](double row) { return canvas.left + static_cast<int>(row * m_rowWidth) - m_scrollX; };

	// Полосы клавиш.
	for(int n = m_low; n <= m_high; n++)
	{
		const int y = noteY(n);
		if(y + m_keyHeight < canvas.top || y > canvas.bottom)
			continue;
		const bool isBlack = ((n - NOTE_MIN) % 12) == 1 || ((n - NOTE_MIN) % 12) == 3 || ((n - NOTE_MIN) % 12) == 6 || ((n - NOTE_MIN) % 12) == 8 || ((n - NOTE_MIN) % 12) == 10;
		mem.FillSolidRect(canvas.left, y, canvas.Width(), m_keyHeight, isBlack ? black : white);
		if((n - NOTE_MIN) % 12 == 0)
			mem.FillSolidRect(canvas.left, y + m_keyHeight - 1, canvas.Width(), 1, octave);
	}
	// Границы позиций и номера.
	mem.SetTextColor(text);
	for(size_t ord = 0; ord < m_orderStart.size(); ord++)
	{
		if(m_orderStart[ord] == uint32_max)
			continue;
		const int x = rowX(m_orderStart[ord]);
		if(x < canvas.left - 40 || x > canvas.right)
			continue;
		if(x >= canvas.left)
			mem.FillSolidRect(x, canvas.top, 1, canvas.Height(), bar);
		CString s;
		s.Format(_T("%u"), static_cast<unsigned>(ord));
		mem.TextOut(std::max<int>(x, canvas.left) + 2, client.top + 2, s);
	}
	// Ноты: ищем первую видимую, дальше до правого края.
	const double firstRow = m_scrollX / m_rowWidth, lastRow = (m_scrollX + canvas.Width()) / m_rowWidth;
	for(const auto &n : m_notes)
	{
		if(n.end < firstRow || n.start > lastRow)
			continue;
		const int y = noteY(n.note);
		if(y + m_keyHeight < canvas.top || y > canvas.bottom)
			continue;
		const int x0 = std::max<int>(rowX(n.start), canvas.left), x1 = std::min<int>(rowX(n.end) - 1, canvas.right);
		if(x1 < x0)
			continue;
		mem.FillSolidRect(x0, y + 1, std::max(1, x1 - x0), std::max(1, m_keyHeight - 2), ChannelColor(n.channel));
	}
	// Курсор проигрывания.
	if(m_cursor >= 0)
	{
		const int x = rowX(static_cast<double>(m_cursor));
		if(x >= canvas.left && x <= canvas.right)
			mem.FillSolidRect(x, canvas.top, 2, canvas.Height(), cursorColor);
	}
	// Клавиатура слева с подписями до.
	mem.FillSolidRect(client.left, canvas.top, KeyboardWidth(), canvas.Height(), RGB(28, 30, 34));
	for(int n = m_low; n <= m_high; n++)
	{
		if((n - NOTE_MIN) % 12 != 0)
			continue;
		const int y = noteY(n);
		if(y < canvas.top - m_keyHeight || y > canvas.bottom)
			continue;
		CString s;
		s.Format(_T("%s%d"), NoteNames[0], (n - NOTE_MIN) / 12);
		mem.TextOut(client.left + 4, y + m_keyHeight / 2 - 7, s);
	}
	mem.FillSolidRect(client.left, client.top, KeyboardWidth(), HeaderHeight(), back);
	mem.SelectObject(oldFont);
	dc.BitBlt(0, 0, client.Width(), client.Height(), &mem, 0, 0, SRCCOPY);
	mem.SelectObject(oldBitmap);
}


void CPianoRollWnd::OnSize(UINT type, int cx, int cy)
{
	CWnd::OnSize(type, cx, cy);
	UpdateScrollBars();
	Invalidate(FALSE);
}


void CPianoRollWnd::OnTimer(UINT_PTR id)
{
	if(id != RefreshTimer)
		return;
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	// Песня изменилась (правка узоров) — пересобираем ноты не чаще раза в секунду.
	static constexpr int RebuildTicks = 25;
	static int ticks = 0;
	if(++ticks >= RebuildTicks)
	{
		ticks = 0;
		Rebuild();
	}
	int64 cursor = -1;
	if(CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc)
	{
		const ORDERINDEX ord = sndFile.GetCurrentOrder();
		if(ord < m_orderStart.size() && m_orderStart[ord] != uint32_max)
			cursor = static_cast<int64>(m_orderStart[ord]) + sndFile.m_PlayState.m_nRow;
	}
	if(cursor != m_cursor)
	{
		m_cursor = cursor;
		if(m_follow && m_cursor >= 0)
		{
			// Курсор держится в первой трети окна.
			const CRect canvas = Canvas();
			const int x = static_cast<int>(m_cursor * m_rowWidth) - m_scrollX;
			if(x < 0 || x > canvas.Width() * 2 / 3)
			{
				m_scrollX = std::max(0, static_cast<int>(m_cursor * m_rowWidth) - canvas.Width() / 3);
				UpdateScrollBars();
			}
		}
		Invalidate(FALSE);
	}
}


void CPianoRollWnd::OnHScroll(UINT code, UINT, CScrollBar *)
{
	SCROLLINFO si{sizeof(si), SIF_ALL};
	GetScrollInfo(SB_HORZ, &si);
	const int page = static_cast<int>(si.nPage);
	switch(code)
	{
	case SB_LINELEFT: m_scrollX -= 20; break;
	case SB_LINERIGHT: m_scrollX += 20; break;
	case SB_PAGELEFT: m_scrollX -= page; break;
	case SB_PAGERIGHT: m_scrollX += page; break;
	case SB_THUMBTRACK: case SB_THUMBPOSITION: m_scrollX = si.nTrackPos; break;
	default: return;
	}
	m_follow = false;  // пользователь листает сам — не мешаем до новой игры
	UpdateScrollBars();
	Invalidate(FALSE);
}


void CPianoRollWnd::OnVScroll(UINT code, UINT, CScrollBar *)
{
	SCROLLINFO si{sizeof(si), SIF_ALL};
	GetScrollInfo(SB_VERT, &si);
	const int page = static_cast<int>(si.nPage);
	switch(code)
	{
	case SB_LINEUP: m_scrollY -= m_keyHeight; break;
	case SB_LINEDOWN: m_scrollY += m_keyHeight; break;
	case SB_PAGEUP: m_scrollY -= page; break;
	case SB_PAGEDOWN: m_scrollY += page; break;
	case SB_THUMBTRACK: case SB_THUMBPOSITION: m_scrollY = si.nTrackPos; break;
	default: return;
	}
	UpdateScrollBars();
	Invalidate(FALSE);
}


BOOL CPianoRollWnd::OnMouseWheel(UINT flags, short delta, CPoint point)
{
	if(flags & MK_CONTROL)
	{
		// Масштаб по времени вокруг курсора мыши.
		ScreenToClient(&point);
		const CRect canvas = Canvas();
		const double rowAtMouse = (point.x - canvas.left + m_scrollX) / m_rowWidth;
		m_rowWidth = std::clamp(m_rowWidth * (delta > 0 ? 1.25 : 0.8), 0.05, 40.0);
		m_scrollX = std::max<int>(0, static_cast<int>(rowAtMouse * m_rowWidth) - static_cast<int>(point.x - canvas.left));
	} else if(flags & MK_SHIFT)
	{
		m_scrollY -= delta / WHEEL_DELTA * m_keyHeight * 3;
	} else
	{
		m_scrollX -= delta / WHEEL_DELTA * std::max(40, Canvas().Width() / 8);
		m_follow = false;
	}
	UpdateScrollBars();
	Invalidate(FALSE);
	return TRUE;
}


void CPianoRollWnd::OnLButtonDown(UINT, CPoint point)
{
	SetFocus();
	const CRect canvas = Canvas();
	if(!canvas.PtInRect(point))
		return;
	const double row = (point.x - canvas.left + m_scrollX) / m_rowWidth;
	const int note = m_high - (point.y - canvas.top + m_scrollY) / m_keyHeight;
	// Щелчок по ноте — открыть её место в узоре; мимо нот — просто позицию.
	const Note *hit = nullptr;
	for(const auto &n : m_notes)
	{
		if(n.note == note && row >= n.start && row < n.end)
		{
			hit = &n;
			break;
		}
	}
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	ORDERINDEX ord = 0;
	if(hit)
		ord = hit->order;
	else
	{
		for(ORDERINDEX o = 0; o < m_orderStart.size(); o++)
			if(m_orderStart[o] != uint32_max && m_orderStart[o] <= row)
				ord = o;
	}
	if(ord < sndFile.Order().GetLength() && sndFile.Patterns.IsValidPat(sndFile.Order()[ord]))
		m_doc.ViewPattern(sndFile.Order()[ord], ord);
	m_follow = true;
}


void CPianoRollWnd::OnKeyDown(UINT ch, UINT rep, UINT flags)
{
	if(ch == VK_ESCAPE)
	{
		DestroyWindow();
		return;
	}
	if(ch == 'F')
	{
		m_follow = true;
		return;
	}
	CWnd::OnKeyDown(ch, rep, flags);
}

OPENMPT_NAMESPACE_END
