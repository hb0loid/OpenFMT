/*
 * RandomKind.cpp
 * --------------
 * Purpose: Options of the Random button of the FM and PSG instrument editors.
 * Notes  : Панель под кнопкой: галочки с пояснениями и формы волны картинками.
 *          Закрывается щелчком мимо или Esc. Рисуется сама, в цветах темы.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "RandomKind.h"
#include "Lang.h"
#include "LongMenu.h"
#include "Mainfrm.h"
#include "OPLInstrDlg.h"
#include "../soundlib/OFM8.h"

// GDI+
#include <atlbase.h>
#include <fstream>
#if MPT_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4458)  // declaration of 'x' hides class member
#endif
#include <gdiplus.h>
#if MPT_COMPILER_MSVC
#pragma warning(pop)
#endif

OPENMPT_NAMESPACE_BEGIN

namespace RandomSound
{

namespace
{
using Voices = std::vector<Voice>;

struct Library
{
	Voices history, favorites;
	size_t cursor = 0;
	bool loaded = false;

	void Append(const Voice &voice)
	{
		if(voice.empty() || (!history.empty() && history.back() == voice))
			return;
		if(history.size() >= 64)
			history.erase(history.begin());
		history.push_back(voice);
		cursor = history.size() - 1;
	}

	// Remember manual edits before leaving the current sound.
	void Visit(const Browser &browser, int delta)
	{
		if(history.empty())
			return;
		const auto now = browser.current();
		if(history[cursor] != now)
		{
			if(delta > 0)
				return;
			Append(now);
			cursor = history.size() - 1;
		}
		if(delta < 0 && cursor)
			cursor--;
		else if(delta > 0 && cursor + 1 < history.size())
			cursor++;
		if(history[cursor] != now)
			browser.recall(history[cursor]);
	}

	static std::wstring Path(Engine engine)
	{
		return theApp.GetConfigPath().AsNative() + L"RandomFavorites-" + std::to_wstring(static_cast<int>(engine)) + L".bin";
	}

	// Versioned Windows-local file. Never overwrite an unreadable collection.
	bool Load(Engine engine)
	{
		if(loaded)
			return true;
		const auto path = Path(engine);
		std::ifstream file(path.c_str(), std::ios::binary);
		if(!file)
			return loaded = (::GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && ::GetLastError() == ERROR_FILE_NOT_FOUND);
		Voices data;
		if(file.get() != 1 || file.get() != static_cast<int>(engine))
			return false;
		while(file.peek() != EOF)
		{
			uint32 size = 0;
			if(!file.read(reinterpret_cast<char *>(&size), sizeof(size)) || !size || size > 16384 || data.size() >= 64)
				return false;
			auto &voice = data.emplace_back(size);
			if(!file.read(reinterpret_cast<char *>(voice.data()), size))
				return false;
		}
		if(file.bad())
			return false;
		favorites.swap(data);
		loaded = true;
		return true;
	}

	bool Save(Engine engine, Voices data)
	{
		const auto path = Path(engine), temp = path + L"." + std::to_wstring(::GetCurrentProcessId()) + L".tmp";
		std::ofstream file(temp.c_str(), std::ios::binary);
		file.put(1).put(static_cast<char>(engine));
		for(const auto &voice : data)
		{
			const uint32 size = static_cast<uint32>(voice.size());
			file.write(reinterpret_cast<const char *>(&size), sizeof(size));
			file.write(reinterpret_cast<const char *>(voice.data()), size);
		}
		file.close();
		if(!file || !::MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		{
			::DeleteFileW(temp.c_str());
			return false;
		}
		favorites.swap(data);
		return true;
	}
};

Library libraries[static_cast<size_t>(Engine::Count)];
}  // namespace

void Record(Engine engine, Voice before, Voice after)
{
	if(before == after)
		return;
	auto &library = libraries[static_cast<size_t>(engine)];
	library.Append(before);
	library.Append(after);
}

namespace
{

struct PartText
{
	uint32 part;
	const TCHAR *name, *meaning;
};
constexpr PartText FMParts[] =
{
	{PartScheme, _T("Scheme"), _T("which operator shapes which, and the feedback")},
	{PartFrequencies, _T("Frequencies"), _T("the overtones: metallic, hollow, pure")},
	{PartLevels, _T("Levels"), _T("how bright and how loud")},
	{PartEnvelopes, _T("Envelopes"), _T("attack, decay and release")},
	{PartVibrato, _T("Vibrato"), _T("trembling of pitch and volume")},
	{PartWaves, _T("Waveforms"), _T("picks from the blue shapes below")},
};
constexpr PartText PSGPartTexts[] =
{
	{PartEnvelopes, _T("Volume"), _T("attack and fading")},
	{PartScheme, _T("Arpeggio"), _T("quick jumps between notes")},
	{PartFrequencies, _T("Pitch"), _T("slides and vibrato")},
	{PartWaves, _T("Tone or noise"), _T("which of the two it plays")},
};
constexpr const TCHAR *WaveNames[OFM8Patch::NumWaves] =
{
	_T("Sine: the pure tone, always in use"), _T("Half sine: soft, a little fuller"), _T("Absolute sine: an octave up, reedy"), _T("Pulse sine: buzzy"),
	_T("Even sine: an octave up, thin"), _T("Even absolute sine: thin and buzzy"), _T("Square: hollow and loud"), _T("Log saw: sharp"),
	_T("Sine, squared: close to sine"), _T("Half sine, squared: soft"), _T("Even sine, squared: an octave up"), _T("Even absolute sine, squared: thin"),
	_T("Triangle: close to sine"), _T("Saw: bright and sharp"), _T("Noise: for drums and effects"),
};

COLORREF Blend(COLORREF a, COLORREF b, int amount)  // 0–256
{
	const auto mix = [amount](int x, int y) { return (x * (256 - amount) + y * amount) / 256; };
	return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

class OptionsPanel : public CWnd
{
public:
	OptionsPanel(CWnd &owner, UINT randomCommand, uint32 waves, bool psg, Capture capture, Browser browser, uint32 &mask)
		: m_capture{std::move(capture)}, m_browser{std::move(browser)}, m_owner{owner.m_hWnd}, m_command{randomCommand}, m_waves{waves}, m_psg{psg}, m_mask{mask}, m_parts{psg ? PSGParts : Parts} { }

	void Open(const CRect &button);

	static inline DWORD LastClosed = 0;
	static inline HWND LastOwner = nullptr;

protected:
	enum class Action { SelectMode, Amount, Operators, Donor, Part, Wave, Gentle, AllShapes, OnlySine, Random, Everything, Previous, Next, Favorite, Browse };
	struct Cell
	{
		Action action;
		uint32 value;
		CRect rect;
		const TCHAR *name = nullptr, *meaning = nullptr;
	};

	Capture m_capture;
	Browser m_browser;
	Library &Sounds() { return libraries[static_cast<size_t>(m_browser.engine)]; }
	CRect m_slider, m_summary, m_operators;
	void Slide(int x)
	{
		Strength = std::clamp(MulDiv(x - m_slider.left, 100, m_slider.Width()), 0, 100);
		Invalidate(FALSE);
	}
	afx_msg void OnLButtonUp(UINT, CPoint point)
	{
		if(GetCapture() == this)
		{
			Slide(point.x);
			ReleaseCapture();
			SaveChoices();
		}
	}
	HWND m_owner;
	UINT m_command;
	uint32 m_waves;
	bool m_psg;
	uint32 &m_mask, &m_parts;
	std::vector<Cell> m_cells;
	CRect m_title, m_wavesTitle, m_wavesNote, m_note;
	int m_text = 13, m_hover = -1;

	CSize Layout();
	int CellAt(CPoint point) const;
	void Press(const Cell &cell);
	void Paint(CDC &dc, const CRect &client);

	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg void OnMouseLeave();
	afx_msg void OnActivate(UINT state, CWnd *other, BOOL minimized);
	BOOL PreTranslateMessage(MSG *msg) override;
	void PostNcDestroy() override { delete this; }
	DECLARE_MESSAGE_MAP()
};

BEGIN_MESSAGE_MAP(OptionsPanel, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONUP()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_WM_ACTIVATE()
END_MESSAGE_MAP()


// Размеры — от высоты текста, чтобы панель следовала за масштабом экрана.
CSize OptionsPanel::Layout()
{
	m_cells.clear();
	CClientDC dc(this);
	CFont *oldFont = dc.SelectObject(CFont::FromHandle(CMainFrame::GetGUIFont()));
	m_text = dc.GetTextExtent(_T("Ag")).cy;
	const auto widthOf = [&dc](const TCHAR *text) { return static_cast<int>(dc.GetTextExtent(Lang::Tr(text)).cx); };
	const int gap = m_text * 3 / 4, row = m_text * 8 / 5, box = m_text * 3 / 2;
	const mpt::span<const PartText> parts = m_psg ? mpt::span<const PartText>(PSGPartTexts) : mpt::span<const PartText>(FMParts);

	int nameWidth = 0, meaningWidth = 0;
	for(const auto &part : parts)
	{
		nameWidth = std::max(nameWidth, widthOf(part.name));
		meaningWidth = std::max(meaningWidth, widthOf(part.meaning));
	}
	int width = box + nameWidth + gap * 2 + meaningWidth;
	width = std::max({width, widthOf(_T("Tick what Random may change. The rest stays as it is now.")), m_waves ? m_text * 25 : 0});

	static const TCHAR *const modes[] = {_T("Classic"), _T("Creative"), _T("Experimental"), _T("Mutation"), _T("Hybrid")};
	int total = 0;
	for(auto mode : modes)
		total += widthOf(mode) + gap * 2;
	width = std::max(width, total);
	int y = gap, modeX = gap;
	for(uint32 i = 0; i < std::size(modes); i++)
	{
		const int right = modeX + widthOf(modes[i]) + gap * 2 + (width - total) / 5;
		m_cells.push_back({Action::SelectMode, i, CRect(modeX, y, right - 2, y + row), modes[i]});
		modeX = right;
	}
	y += row + gap / 3;
	m_summary.SetRect(gap, y, gap + width, y + row);
	y += row;
	const int donor = widthOf(_T("Recapture B")) + gap * 2;
	m_cells.push_back({Action::Amount, 0, CRect(gap, y, width - donor, y + row)});
	m_slider.SetRect(gap + widthOf(_T("Strength 100%")) + gap, y, width - donor - gap, y + row);
	m_cells.push_back({Action::Donor, 0, CRect(gap + width - donor, y, gap + width, y + row)});
	m_operators.SetRectEmpty();
	if(m_browser.engine == Engine::OFM8)
	{
		static const TCHAR *const counts[] = {_T("Any"), _T("1"), _T("2"), _T("3"), _T("4"), _T("5"), _T("6"), _T("7"), _T("8")};
		y += row + gap / 2;
		m_operators.SetRect(gap, y, gap + width, y + row);
		const int first = m_slider.left, step = (gap + width - first) / static_cast<int>(std::size(counts));
		for(uint32 i = 0; i < std::size(counts); i++)
			m_cells.push_back({Action::Operators, i, CRect(first + step * i, y, first + step * (i + 1) - 2, y + row), counts[i]});
	}
	y += row + gap;
	m_title.SetRect(gap, y, gap + width, y + row);
	y += row + gap / 3;
	for(const auto &part : parts)
	{
		if(part.part == PartWaves && !m_psg && !m_waves)
			continue;
		m_cells.push_back({Action::Part, part.part, CRect(gap, y, gap + width, y + row), part.name, part.meaning});
		y += row;
	}
	m_wavesTitle.SetRectEmpty();
	m_wavesNote.SetRectEmpty();
	if(m_waves)
	{
		y += gap / 2;
		m_wavesTitle.SetRect(gap, y, gap + width, y + row);
		y += row;
		const int space = std::max(m_text / 4, 2), shape = (width - space * 7) / 8, height = m_text * 2;
		int column = 0;
		for(uint32 wave = 0; wave < OFM8Patch::NumWaves; wave++)
		{
			if(wave != 0 && !((m_waves >> wave) & 1))
				continue;
			if(column == 8)
			{
				column = 0;
				y += height + space;
			}
			const int x = gap + column++ * (shape + space);
			m_cells.push_back({Action::Wave, wave, CRect(x, y, x + shape, y + height)});
		}
		y += height + gap / 3;
		m_wavesNote.SetRect(gap, y, gap + width, y + row);
		y += row + gap / 3;
		int x = gap;
		const auto choice = [&](Action action, const TCHAR *name)
		{
			const int size = widthOf(name) + gap * 2;
			m_cells.push_back({action, 0, CRect(x, y, x + size, y + row), name});
			x += size + space;
		};
		if(&m_mask == &WaveMask)
			choice(Action::Gentle, _T("Gentle shapes"));
		choice(Action::AllShapes, _T("All shapes"));
		choice(Action::OnlySine, _T("Only sine"));
		y += row;
	}
	y += gap;
	const int quarter = width / 4;
	m_cells.push_back({Action::Previous, 0, CRect(gap, y, gap + quarter - 2, y + row), _T("< Previous")});
	m_cells.push_back({Action::Next, 0, CRect(gap + quarter, y, gap + quarter * 2 - 2, y + row), _T("Next >")});
	m_cells.push_back({Action::Favorite, 0, CRect(gap + quarter * 2, y, gap + quarter * 3 - 2, y + row), _T("+ Favorite")});
	m_cells.push_back({Action::Browse, 0, CRect(gap + quarter * 3, y, gap + width, y + row), _T("Favorites")});
	y += row + gap / 2;
	const int big = m_text * 2;
	m_cells.push_back({Action::Random, 0, CRect(gap, y, gap + width * 3 / 5, y + big), _T("Random")});
	m_cells.push_back({Action::Everything, 0, CRect(gap + width * 3 / 5 + gap / 2, y, gap + width, y + big), _T("Change everything")});
	y += big;
	dc.SelectObject(oldFont);
	return CSize(width + gap * 2, y + gap);
}


void OptionsPanel::Open(const CRect &button)
{
	const CString name = AfxRegisterWndClass(CS_DBLCLKS | CS_DROPSHADOW, ::LoadCursor(nullptr, IDC_ARROW));
	if(!CreateEx(WS_EX_TOOLWINDOW, name, _T("Random options"), WS_POPUP, CRect(0, 0, 10, 10), CWnd::FromHandle(m_owner), 0))
		return;
	Sounds().Load(m_browser.engine);
	const CSize size = Layout();
	// Под кнопкой; не влезает вниз — над ней, и не дальше края экрана.
	MONITORINFO monitor{sizeof(monitor)};
	::GetMonitorInfo(::MonitorFromRect(button, MONITOR_DEFAULTTONEAREST), &monitor);
	CPoint at(std::max(std::min<int>(button.left, monitor.rcWork.right - size.cx), static_cast<int>(monitor.rcWork.left)), button.bottom + 2);
	if(at.y + size.cy > monitor.rcWork.bottom)
		at.y = std::max<int>(button.top - 2 - size.cy, monitor.rcWork.top);
	SetWindowPos(nullptr, at.x, at.y, size.cx, size.cy, SWP_NOZORDER | SWP_SHOWWINDOW);
	SetFocus();
}


int OptionsPanel::CellAt(CPoint point) const
{
	for(size_t i = 0; i < m_cells.size(); i++)
	{
		if(m_cells[i].rect.PtInRect(point))
			return static_cast<int>(i);
	}
	return -1;
}


void OptionsPanel::Press(const Cell &cell)
{
	switch(cell.action)
	{
	case Action::SelectMode: CurrentMode = static_cast<Mode>(cell.value); break;
	case Action::Amount: return;
	case Action::Operators:
		// Число операторов — часть схемы.
		ChosenOperators = static_cast<int>(cell.value);
		m_parts |= PartScheme;
		break;
	case Action::Donor:
		if(::IsWindow(m_owner) && m_capture(true))
			CurrentMode = Mode::Hybrid;
		break;
	case Action::Part: m_parts ^= cell.value; break;
	case Action::Wave:
		if(!cell.value)
			return;
		// Щелчок по форме при снятой галочке Waveforms её ставит.
		if(m_parts & PartWaves)
			m_mask ^= 1u << cell.value;
		else
			m_mask |= 1u << cell.value;
		m_parts |= PartWaves;
		break;
	case Action::Gentle: m_mask = (m_mask & ~m_waves) | (DefaultWaves & m_waves); m_parts |= PartWaves; break;
	case Action::AllShapes: m_mask |= m_waves; m_parts |= PartWaves; break;
	case Action::OnlySine: m_mask &= ~m_waves; m_parts |= PartWaves; break;
	case Action::Everything: m_parts = AllParts; break;
	case Action::Previous:
	case Action::Next:
		Sounds().Visit(m_browser, cell.action == Action::Previous ? -1 : 1);
		Invalidate(FALSE);
		return;
	case Action::Favorite:
	case Action::Browse:
		{
			auto &library = Sounds();
			if(!library.loaded)
			{
				AfxMessageBox(_T("Could not read Random favorites."), MB_ICONWARNING);
				return;
			}
			const Voice now = m_browser.current();
			if(now.empty() || now.size() > 16384)
				return;
			auto data = library.favorites;
			if(cell.action == Action::Favorite)
			{
				const auto it = std::find(data.begin(), data.end(), now);
				if(it != data.end())
					data.erase(it);
				else if(data.size() < 64)
					data.push_back(now);
				else
				{
					AfxMessageBox(_T("All 64 favorites are in use. Remove a favorite first."), MB_ICONINFORMATION);
					return;
				}
				if(!library.Save(m_browser.engine, std::move(data)))
				{
					AfxMessageBox(_T("Could not save Random favorites."), MB_ICONWARNING);
					return;
				}
			} else
			{
				CMenu menu;
				menu.CreatePopupMenu();
				if(data.empty())
					menu.AppendMenu(MF_GRAYED, 0, _T("Use + Favorite to save a sound"));
				std::vector<LongMenuItem> items;
				for(size_t i = 0; i < data.size(); i++)
				{
					CString label;
					label.Format(_T("Favorite %02u"), static_cast<unsigned>(i + 1));
					items.push_back({static_cast<UINT>(i + 1), static_cast<int>(i + 1), label, data[i] == now});
				}
				AppendLongMenu(menu, items, 16);
				CPoint at(cell.rect.left, cell.rect.bottom);
				ClientToScreen(&at);
				const UINT id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this);
				if(id && id <= data.size() && data[id - 1] != now)
				{
					m_browser.recall(data[id - 1]);
					Record(m_browser.engine, now, m_browser.current());
				}
			}
			Invalidate(FALSE);
			return;
		}
	case Action::Random:
		Invalidate(FALSE);
		if(::IsWindow(m_owner))
			::SendMessage(m_owner, WM_COMMAND, m_command, 0);
		return;
	}
	SaveChoices();
	Invalidate(FALSE);
}


void OptionsPanel::OnLButtonDown(UINT, CPoint point)
{
	if(const int at = CellAt(point); at >= 0)
	{
		if(m_cells[at].action == Action::Amount && point.x >= m_slider.left - m_text / 2)
		{
			SetCapture();
			Slide(point.x);
		} else
			Press(m_cells[at]);
	}
}


void OptionsPanel::OnMouseMove(UINT, CPoint point)
{
	if(GetCapture() == this)
	{
		Slide(point.x);
		return;
	}
	const int at = CellAt(point);
	if(at == m_hover)
		return;
	m_hover = at;
	TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, m_hWnd, 0};
	::TrackMouseEvent(&track);
	Invalidate(FALSE);
}


void OptionsPanel::OnMouseLeave()
{
	m_hover = -1;
	Invalidate(FALSE);
}


void OptionsPanel::OnActivate(UINT state, CWnd *other, BOOL minimized)
{
	CWnd::OnActivate(state, other, minimized);
	if(state != WA_INACTIVE)
		return;
	// Щелчок по кнопке, открывшей панель, закрывает её, а не открывает заново.
	LastClosed = ::GetTickCount();
	LastOwner = m_owner;
	PostMessage(WM_CLOSE);
}


BOOL OptionsPanel::PreTranslateMessage(MSG *msg)
{
	if(msg->message == WM_KEYDOWN && msg->wParam == VK_ESCAPE)
	{
		PostMessage(WM_CLOSE);
		return TRUE;
	}
	return CWnd::PreTranslateMessage(msg);
}


void OptionsPanel::OnPaint()
{
	CPaintDC dc(this);
	CRect client;
	GetClientRect(client);
	CDC memory;
	memory.CreateCompatibleDC(&dc);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&dc, client.Width(), client.Height());
	CBitmap *oldBitmap = memory.SelectObject(&bitmap);
	Paint(memory, client);
	dc.BitBlt(0, 0, client.Width(), client.Height(), &memory, 0, 0, SRCCOPY);
	memory.SelectObject(oldBitmap);
}


void OptionsPanel::Paint(CDC &dc, const CRect &client)
{
	const COLORREF back = ::GetSysColor(COLOR_BTNFACE), window = ::GetSysColor(COLOR_WINDOW), text = ::GetSysColor(COLOR_BTNTEXT),
		gray = Blend(back, text, 150), frame = ::GetSysColor(COLOR_BTNSHADOW), accent = FMAccentColor();
	dc.FillSolidRect(client, back);
	dc.Draw3dRect(client, frame, frame);
	CFont *oldFont = dc.SelectObject(CFont::FromHandle(CMainFrame::GetGUIFont()));
	dc.SetBkMode(TRANSPARENT);
	const auto draw = [&dc](const TCHAR *string, CRect rect, COLORREF color, UINT align = DT_LEFT)
	{
		dc.SetTextColor(color);
		dc.DrawText(Lang::Tr(string), rect, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	};
	const auto color = [](COLORREF c) { Gdiplus::Color result; result.SetFromCOLORREF(c); return result; };

	const bool captured = ::IsWindow(m_owner) && m_capture(false);
	const TCHAR *const descriptions[] = {
		_T("Generate a voice of the selected kind."),
		_T("Combine traits from two generated voices."),
		_T("Explore new harmonics and timbres."),
		_T("Vary the current sound without replacing it."),
		captured ? _T("B saved. Random crosses this sound with B.") : _T("Capture B, then select a second sound of the same type.")};
	draw(Strength ? descriptions[static_cast<int>(CurrentMode)] : _T("Strength is zero. Random leaves the sound unchanged."), m_summary, gray);
	draw(_T("Tick what Random may change. The rest stays as it is now."), m_title, text);
	const bool counted = (m_parts & PartScheme) && CurrentMode != Mode::Mutation;
	if(!m_operators.IsRectEmpty())
		draw(_T("Operators"), m_operators, counted ? text : gray);
	const bool wavesOn = (m_parts & PartWaves) != 0;
	if(m_waves)
		draw(_T("Shapes it may give to operators:"), m_wavesTitle, wavesOn ? text : gray);
	int nameWidth = 0;
	for(const auto &cell : m_cells)
	{
		if(cell.action == Action::Part)
			nameWidth = std::max(nameWidth, static_cast<int>(dc.GetTextExtent(Lang::Tr(cell.name)).cx));
	}

	Gdiplus::Graphics g(dc.m_hDC);
	g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	const TCHAR *note = _T("Blue shapes are allowed. The further from a sine, the harsher.");
	for(size_t i = 0; i < m_cells.size(); i++)
	{
		const Cell &cell = m_cells[i];
		const CRect &rect = cell.rect;
		const bool hover = static_cast<int>(i) == m_hover;
		switch(cell.action)
		{
		case Action::Amount:
			{
				CString label;
				label.Format(_T("Strength %d%%"), Strength);
				draw(label, rect, text);
				const int y = rect.CenterPoint().y, x = m_slider.left + MulDiv(Strength, m_slider.Width(), 100);
				dc.FillSolidRect(m_slider.left, y - 2, m_slider.Width(), 4, frame);
				dc.FillSolidRect(m_slider.left, y - 2, x - m_slider.left, 4, accent);
				dc.FillSolidRect(x - 3, y - m_text / 2, 6, m_text, accent);
			}
			break;
		case Action::SelectMode:
		case Action::Donor:
		case Action::Operators:
			{
				const bool operators = cell.action == Action::Operators;
				const bool active = operators ? counted && cell.value == static_cast<uint32>(ChosenOperators) : cell.action == Action::Donor ? captured : cell.value == static_cast<uint32>(CurrentMode);
				dc.FillSolidRect(rect, Blend(back, active ? accent : text, active ? 90 : hover ? 40 : 14));
				if(active || hover)
					dc.Draw3dRect(rect, accent, accent);
				draw(cell.action == Action::Donor ? (captured ? _T("Recapture B") : _T("Capture B")) : cell.name, rect, operators && !counted ? gray : text, DT_CENTER);
				if(operators && hover)
					note = _T("How many operators Random uses in a voice. Mutation keeps them as they are.");
			}
			break;
		case Action::Part:
			{
				const bool on = (m_parts & cell.value) != 0;
				const int size = m_text * 7 / 8, middle = rect.CenterPoint().y, left = rect.left;
				const CRect box(CPoint(left, middle - size / 2), CSize(size, size));
				dc.FillSolidRect(box, on ? Blend(window, accent, 150) : window);
				dc.Draw3dRect(box, hover || on ? accent : frame, hover || on ? accent : frame);
				if(on)
				{
					Gdiplus::Pen pen(color(text), std::max(size / 7.0f, 1.2f));
					const float s = static_cast<float>(size), x = static_cast<float>(box.left), y = static_cast<float>(box.top);
					const Gdiplus::PointF tick[3] = {{x + s * 0.22f, y + s * 0.5f}, {x + s * 0.42f, y + s * 0.72f}, {x + s * 0.78f, y + s * 0.28f}};
					g.DrawLines(&pen, tick, 3);
				}
				const int name = left + m_text * 3 / 2, meaning = name + nameWidth + m_text;
				draw(cell.name, CRect(name, rect.top, meaning, rect.bottom), text);
				draw(cell.meaning, CRect(meaning, rect.top, rect.right, rect.bottom), gray);
			}
			break;
		case Action::Wave:
			{
				const bool sine = cell.value == 0, on = sine || ((m_mask >> cell.value) & 1), lit = on && wavesOn;
				dc.FillSolidRect(rect, lit ? Blend(window, accent, sine ? 25 : 60) : window);
				const COLORREF border = hover && !sine ? text : lit && !sine ? accent : frame;
				dc.Draw3dRect(rect, border, border);
				std::array<Gdiplus::PointF, 65> points;
				for(int at = 0; at <= 64; at++)
				{
					points[at] = Gdiplus::PointF(rect.left + rect.Width() * (0.15f + 0.7f * at / 64.0f),
						rect.top + rect.Height() * (0.5f - 0.3f * static_cast<float>(OFM8::WaveValue(static_cast<uint8>(cell.value), std::min(at / 64.0, 0.9999)))));
				}
				Gdiplus::Pen pen(color(lit ? accent : gray), std::max(m_text / 10.0f, 1.2f));
				pen.SetLineJoin(Gdiplus::LineJoinRound);
				g.DrawLines(&pen, points.data(), static_cast<INT>(points.size()));
				if(hover)
					note = WaveNames[cell.value];
			}
			break;
		default:
			dc.FillSolidRect(rect, cell.action == Action::Random ? Blend(back, accent, hover ? 110 : 80) : Blend(back, text, hover ? 40 : 14));
			dc.Draw3dRect(rect, hover || cell.action == Action::Random ? accent : frame, hover || cell.action == Action::Random ? accent : frame);
			CString label = cell.name;
			auto &library = Sounds();
			bool enabled = true;
			if(cell.action == Action::Browse)
				label.Format(_T("Favorites (%u)"), static_cast<unsigned>(library.favorites.size()));
			else if(cell.action == Action::Favorite && std::find(library.favorites.begin(), library.favorites.end(), m_browser.current()) != library.favorites.end())
				label = _T("- Favorite");
			else if(cell.action == Action::Previous)
				enabled = library.cursor || (!library.history.empty() && library.history.front() != m_browser.current());
			else if(cell.action == Action::Next)
				enabled = library.cursor + 1 < library.history.size() && library.history[library.cursor] == m_browser.current();
			draw(label, rect, enabled ? text : gray, DT_CENTER);
			break;
		}
	}
	if(m_waves)
		draw(note, m_wavesNote, gray);
	dc.SelectObject(oldFont);
}

}  // namespace


void ShowOptions(CWnd &owner, CRect button, UINT randomCommand, uint32 waves, bool psg, Capture capture, Browser browser, uint32 &mask)
{
	if(OptionsPanel::LastOwner == owner.m_hWnd && ::GetTickCount() - OptionsPanel::LastClosed < 250)
		return;
	owner.ClientToScreen(&button);
	auto *panel = new OptionsPanel(owner, randomCommand, waves, psg, std::move(capture), std::move(browser), mask);
	panel->Open(button);
}

}  // namespace RandomSound

OPENMPT_NAMESPACE_END
