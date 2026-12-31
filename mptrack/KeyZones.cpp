/*
 * KeyZones.cpp
 * ------------
 * Purpose: Instrument tab, lower panel: which sample plays on which key, as coloured bars above one large keyboard.
 * Notes  : см. KeyZones.h
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "KeyZones.h"
#include "Ctrl_ins.h"
#include "DarkUI.h"
#include "Dlsbank.h"
#include "HighDPISupport.h"
#include "InputHandler.h"
#include "Lang.h"
#include "LongMenu.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "Mptrack.h"
#include "resource.h"
#include "TimelineDraw.h"
#include "TimelineWnd.h"
#include "TrackerSettings.h"
#include "UpdateHints.h"
#include "View_ins.h"
#include "WindowMessages.h"
#include "../soundlib/mod_specifications.h"
#include "../soundlib/Sndfile.h"

#include <algorithm>
#include <cmath>

#include <uxtheme.h>

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;

namespace
{

constexpr UINT_PTR PlayTimer = 1, DropTimer = 2;

bool IsBlack(int key)
{
	const int n = key % 12;
	return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

}  // namespace


BEGIN_MESSAGE_MAP(CKeyZonesWnd, CWnd)
	ON_WM_CREATE()
	ON_WM_DESTROY()
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_SIZE()
	ON_WM_HSCROLL()
	ON_WM_TIMER()
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_LBUTTONUP()
	ON_WM_RBUTTONUP()
	ON_WM_CAPTURECHANGED()
	ON_WM_MOUSEWHEEL()
	ON_WM_SETCURSOR()
	ON_WM_DROPFILES()
	ON_MESSAGE(WM_MOD_DRAGONDROPPING, &CKeyZonesWnd::OnDragonDropping)
	ON_MESSAGE(WM_MOD_KEYCOMMAND, &CKeyZonesWnd::OnCustomKeyMsg)
END_MESSAGE_MAP()


CKeyZonesWnd::CKeyZonesWnd(CViewInstrument &view)
	: m_view{view}
{
	EnableActiveAccessibility();
}


bool CKeyZonesWnd::Open()
{
	CRect rect;
	m_view.GetClientRect(rect);
	return Create(AfxRegisterWndClass(CS_DBLCLKS), _T("Keys"), WS_CHILD | WS_CLIPSIBLINGS | WS_TABSTOP, rect, &m_view, 1) != FALSE;
}


int CKeyZonesWnd::OnCreate(LPCREATESTRUCT cs)
{
	if(CWnd::OnCreate(cs) == -1)
		return -1;
	if(DarkUI::Enabled())
		SetWindowTheme(m_hWnd, L"DarkMode_Explorer", nullptr);
	DragAcceptFiles();
	SetTimer(PlayTimer, 33, nullptr);
	return 0;
}


void CKeyZonesWnd::OnDestroy()
{
	PressKey(-1);
	KillTimer(PlayTimer);
	KillTimer(DropTimer);
	CWnd::OnDestroy();
}


/////////////////////////////////////////////////////////////////////////////
// Карта инструмента и полосы

CModDoc *CKeyZonesWnd::Doc() const { return m_view.GetDocument(); }


ModInstrument *CKeyZonesWnd::Instrument() const
{
	const auto *doc = Doc();
	return (doc && m_instrument >= 1 && m_instrument <= doc->GetNumInstruments()) ? doc->GetSoundFile().Instruments[m_instrument] : nullptr;
}


bool CKeyZonesWnd::FixedNotes() const { return Doc() && Doc()->GetModType() == MOD_TYPE_XM; }


int CKeyZonesWnd::FirstKey() const
{
	const auto *doc = Doc();
	return (doc && doc->GetSoundFile().GetModSpecifications().instrumentsMax) ? doc->GetSoundFile().GetModSpecifications().noteMin - NOTE_MIN : 0;
}


int CKeyZonesWnd::LastKey() const
{
	const auto *doc = Doc();
	// Карта в файле — 120 нот
	return std::min<int>((doc && doc->GetSoundFile().GetModSpecifications().instrumentsMax) ? doc->GetSoundFile().GetModSpecifications().noteMax - NOTE_MIN : 119, 119);
}


uint8 CKeyZonesWnd::NoteOf(const Zone &zone, int key, int lowest, int highest)
{
	return static_cast<uint8>(zone.fixed ? zone.value : std::clamp(key + NOTE_MIN + zone.value, lowest, highest));
}


std::vector<CKeyZonesWnd::Zone> CKeyZonesWnd::Zones() const
{
	std::vector<Zone> zones;
	const auto *ins = Instrument();
	if(!ins)
		return zones;
	const int last = LastKey(), highest = last + NOTE_MIN, lowest = FirstKey() + NOTE_MIN;
	const auto &notes = ins->NoteMap;
	const auto &samples = ins->Keyboard;
	for(int key = FirstKey(); key <= last;)
	{
		Zone zone{key, key, samples[key], false, 0};
		const auto more = [&](int next) { return next <= last && samples[next] == zone.sample; };
		if(!zone.sample)
		{
			while(more(zone.last + 1))
				zone.last++;
			zones.push_back(zone);
			key = zone.last + 1;
			continue;
		}
		int same = key;
		while(more(same + 1) && notes[same + 1] == notes[key])
			same++;
		// Сдвинутая вниз карта начинается с нескольких самых низких нот подряд, вверх — кончается самыми высокими
		const bool cut = same > key && notes[key] == lowest && more(same + 1) && notes[same + 1] == lowest + 1;
		if(!ModCommand::IsNote(notes[key]) || (same > key && !cut))
		{
			zone.last = same;
			zone.fixed = true;
			zone.value = notes[key];
		} else
		{
			const int from = cut ? same + 1 : key;
			zone.value = notes[from] - (from + NOTE_MIN);
			zone.last = from;
			while(more(zone.last + 1))
			{
				const int plain = zone.last + 1 + NOTE_MIN + zone.value;
				if(notes[zone.last + 1] != plain && !(plain > highest && notes[zone.last + 1] == highest))
					break;
				zone.last++;
			}
			// Дальше эта же нота на всех клавишах: крайняя — уже из той полосы
			if(zone.last > key && zone.last + NOTE_MIN + zone.value <= highest && more(zone.last + 1) && notes[zone.last + 1] == notes[zone.last])
				zone.last--;
			if(zone.last == key && zone.value)
			{
				zone.fixed = true;
				zone.value = notes[key];
			}
		}
		zones.push_back(zone);
		key = zone.last + 1;
	}
	return zones;
}


CKeyZonesWnd::Zone CKeyZonesWnd::ZoneAt(int key) const
{
	for(const auto &zone : Zones())
	{
		if(key >= zone.first && key <= zone.last)
			return zone;
	}
	return {-1, -2};
}


std::vector<CKeyZonesWnd::Zone> CKeyZonesWnd::Chosen() const
{
	if(!HasRange())
		return {ZoneAt(m_key)};
	std::vector<Zone> chosen;
	for(auto zone : Zones())
	{
		zone.first = std::max(zone.first, m_from);
		zone.last = std::min(zone.last, m_to);
		if(zone.first > zone.last)
			continue;
		if(const auto *ins = Instrument(); m_from == m_to && zone.sample && ins)
		{
			// Одна клавиша: важна её нота, а не то, из какой она полосы
			const int note = ins->NoteMap[m_from];
			zone.fixed = note != m_from + NOTE_MIN;
			zone.value = zone.fixed ? note : 0;
		}
		chosen.push_back(zone);
	}
	return chosen;
}


CKeyZonesWnd::Zone CKeyZonesWnd::Selected() const
{
	const auto chosen = Chosen();
	if(chosen.empty())
		return {-1, -2};
	Zone zone = chosen.front();
	for(const auto &other : chosen)
	{
		if(other.sample)
		{
			zone = other;
			break;
		}
	}
	zone.first = chosen.front().first;
	zone.last = chosen.back().last;
	return zone;
}


CString CKeyZonesWnd::SampleName(SAMPLEINDEX sample) const
{
	if(!sample || !Doc())
		return Lang::Tr(_T("no sample"));
	const auto &sndFile = Doc()->GetSoundFile();
	CString text;
	text.Format(_T("%d: %s"), sample, sample <= sndFile.GetNumSamples() ? mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.m_szNames[sample]).GetString() : _T(""));
	return text;
}


CString CKeyZonesWnd::NoteName(int note) const
{
	return Doc() ? mpt::ToCString(Doc()->GetSoundFile().GetNoteName(static_cast<ModCommand::NOTE>(note), m_instrument)) : CString();
}


/////////////////////////////////////////////////////////////////////////////
// Размещение

int CKeyZonesWnd::S(int pixels) const { return HighDPISupport::ScalePixels(pixels, m_hWnd); }


CRect CKeyZonesWnd::Header() const
{
	CRect rect;
	GetClientRect(rect);
	rect.bottom = std::min<int>(rect.bottom, S(34));
	return rect;
}


CRect CKeyZonesWnd::Keys() const
{
	CRect rect;
	GetClientRect(rect);
	const int free = std::max(0, static_cast<int>(rect.bottom) - Header().Height());
	rect.top = rect.bottom - std::min(free * 11 / 20, S(170));
	return rect;
}


CRect CKeyZonesWnd::Bars() const
{
	CRect rect = Keys();
	rect.bottom = rect.top - S(3);
	rect.top = std::min(static_cast<int>(rect.bottom), Header().Height());
	return rect;
}


int CKeyZonesWnd::Content() const
{
	CRect rect;
	GetClientRect(rect);
	return std::max(1, static_cast<int>(rect.Width() * m_zoom));
}


int CKeyZonesWnd::KeyX(int key) const
{
	return static_cast<int>(static_cast<int64>(key - FirstKey()) * Content() / (LastKey() - FirstKey() + 1)) - m_scroll;
}


int CKeyZonesWnd::XKey(int x) const
{
	const int first = FirstKey(), last = LastKey();
	int key = std::clamp(first + static_cast<int>(static_cast<int64>(x + m_scroll) * (last - first + 1) / Content()), first, last);
	while(key < last && x >= KeyX(key + 1))
		key++;
	while(key > first && x < KeyX(key))
		key--;
	return key;
}


CRect CKeyZonesWnd::HeaderRect(Hit hit) const
{
	const CRect header = Header();
	const int top = S(5), bottom = header.bottom - S(5);
	CClientDC dc(const_cast<CKeyZonesWnd *>(this));
	auto *oldFont = dc.SelectObject(CMainFrame::GetGUIFont());
	const auto width = [&](const CString &text) { return static_cast<int>(dc.GetTextExtent(Lang::Tr(text)).cx); };
	const int mode = std::max({S(76), width(_T("By keys")) + S(18), width(_T("One pitch")) + S(18)}), label = std::max(width(_T("Note")), width(_T("Transpose"))) + S(14);
	dc.SelectObject(oldFont);
	int x = S(6);
	const auto take = [&](int width) { const CRect rect(x, top, x + width, bottom); x = rect.right; return rect; };
	const CRect name = take(S(230));
	x += S(118);
	const CRect byKeys = take(mode), onePitch = take(mode);
	x += label + S(6);
	const CRect minus = take(S(22)), value = take(S(56)), plus = take(S(22));
	switch(hit)
	{
	case Hit::Name: return name;
	case Hit::ByKeys: return byKeys;
	case Hit::OnePitch: return onePitch;
	case Hit::Minus: return minus;
	case Hit::Value: return value;
	case Hit::Plus: return plus;
	default: return {};
	}
}


CKeyZonesWnd::Spot CKeyZonesWnd::At(CPoint point) const
{
	CRect client;
	GetClientRect(client);
	if(!client.PtInRect(point) || !Instrument())
		return {};
	if(Header().PtInRect(point))
	{
		const bool sound = Selected().sample != 0;
		for(const Hit hit : {Hit::Name, Hit::ByKeys, Hit::OnePitch, Hit::Minus, Hit::Value, Hit::Plus})
		{
			if(HeaderRect(hit).PtInRect(point) && (hit == Hit::Name || (sound && !FixedNotes())))
				return {hit};
		}
		return {};
	}
	const int key = XKey(point.x);
	if(Keys().PtInRect(point))
	{
		// Внизу белые клавиши занимают и половины соседних чёрных
		if(!IsBlack(key) || point.y < Keys().top + BlackHeight())
			return {Hit::Key, key};
		return {Hit::Key, std::clamp((point.x < (KeyX(key) + KeyX(key + 1)) / 2) ? key - 1 : key + 1, FirstKey(), LastKey())};
	}
	if(!Bars().PtInRect(point))
		return {};
	const auto zones = Zones();
	for(size_t i = 1; i < zones.size(); i++)
	{
		const int x = KeyX(zones[i].first), narrow = std::min(x - KeyX(zones[i - 1].first), KeyX(zones[i].last + 1) - x);
		if(std::abs(point.x - x) <= std::min(S(5), std::max(2, narrow / 4)))
			return {Hit::Border, zones[i].first};
	}
	return {Hit::Bar, key};
}


void CKeyZonesWnd::Layout()
{
	CRect client;
	GetClientRect(client);
	SCROLLINFO info{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
	info.nMax = Content() - 1;
	info.nPage = client.Width();
	m_scroll = std::clamp(m_scroll, 0, std::max(0, Content() - static_cast<int>(client.Width())));
	info.nPos = m_scroll;
	SetScrollInfo(SB_HORZ, &info);
	Invalidate(FALSE);
}


void CKeyZonesWnd::ScrollTo(int position)
{
	const int old = m_scroll;
	m_scroll = position;
	Layout();
	if(m_scroll != old)
		SetHover({});
}


void CKeyZonesWnd::Zoom(int steps)
{
	CRect client;
	GetClientRect(client);
	CPoint point;
	::GetCursorPos(&point);
	ScreenToClient(&point);
	const int x = client.PtInRect(point) ? static_cast<int>(point.x) : static_cast<int>(client.CenterPoint().x);
	const double at = static_cast<double>(m_scroll + x) / Content();
	m_zoom = std::clamp(m_zoom * std::pow(1.25, steps), 1.0, 8.0);
	if(m_zoom < 1.01)
		m_zoom = 1;
	ScrollTo(static_cast<int>(at * Content()) - x);
}


void CKeyZonesWnd::Scroll(int steps) { ScrollTo(m_scroll - steps * S(60)); }


void CKeyZonesWnd::OnSize(UINT type, int cx, int cy)
{
	CWnd::OnSize(type, cx, cy);
	Layout();
}


void CKeyZonesWnd::OnHScroll(UINT code, UINT, CScrollBar *)
{
	CRect client;
	GetClientRect(client);
	SCROLLINFO info{sizeof(SCROLLINFO), SIF_ALL};
	GetScrollInfo(SB_HORZ, &info);
	switch(code)
	{
	case SB_LINELEFT: ScrollTo(m_scroll - S(30)); break;
	case SB_LINERIGHT: ScrollTo(m_scroll + S(30)); break;
	case SB_PAGELEFT: ScrollTo(m_scroll - client.Width()); break;
	case SB_PAGERIGHT: ScrollTo(m_scroll + client.Width()); break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION: ScrollTo(info.nTrackPos); break;
	}
}


/////////////////////////////////////////////////////////////////////////////
// Рисование

void CKeyZonesWnd::OnPaint()
{
	CPaintDC dc(this);
	CRect client;
	GetClientRect(client);
	if(client.IsRectEmpty())
		return;
	CDC memory;
	CBitmap bitmap;
	memory.CreateCompatibleDC(&dc);
	bitmap.CreateCompatibleBitmap(&dc, client.Width(), client.Height());
	auto *oldBitmap = memory.SelectObject(&bitmap);
	auto *oldFont = memory.SelectObject(CMainFrame::GetGUIFont());
	memory.SetBkMode(TRANSPARENT);
	Draw(memory);
	dc.BitBlt(0, 0, client.Width(), client.Height(), &memory, 0, 0, SRCCOPY);
	memory.SelectObject(oldFont);
	memory.SelectObject(oldBitmap);
}


void CKeyZonesWnd::Draw(CDC &dc)
{
	CRect client;
	GetClientRect(client);
	dc.FillSolidRect(client, Back);
	const auto zones = Zones();
	if(zones.empty())
	{
		dc.SetTextColor(Dim);
		dc.DrawText(Lang::Tr(_T("Drag a sample here from the list on the left or from Explorer.")), client, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
		return;
	}
	DrawHeader(dc);
	const CRect bars = Bars();
	for(const auto &zone : zones)
		DrawBar(dc, zone, !HasRange() && m_key >= zone.first && m_key <= zone.last);
	if(HasRange())
	{
		const CRect range(KeyX(m_from), bars.top, KeyX(m_to + 1), bars.bottom);
		Shade(dc, range, 45, White);
		Frame(dc, range, White, S(2));
	}
	if(zones.size() == 1 && !zones[0].sample && bars.Height() > S(20))
	{
		dc.SetTextColor(Text);
		CRect text = bars;
		dc.DrawText(Lang::Tr(_T("Drag a sample here from the list on the left or from Explorer.")), text, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
	}
	if(m_drop.key >= 0)
	{
		const auto [from, to] = DropRange(m_drop, 1);
		const CRect target(KeyX(from), bars.top, KeyX(to + 1), bars.bottom);
		Shade(dc, target, 90, Accent);
		Frame(dc, target, Accent, S(2));
	}
	DrawKeys(dc, zones);
}


void CKeyZonesWnd::DrawHeader(CDC &dc)
{
	const CRect header = Header();
	const Zone zone = Selected();
	dc.FillSolidRect(header.left, header.top, header.Width(), header.Height() - S(3), Panel);
	const auto button = [&](Hit hit, const CString &text, bool on, UINT align = DT_CENTER)
	{
		CRect rect = HeaderRect(hit);
		RoundBox(dc, rect, on ? ButtonOn : (m_hover.hit == hit ? ButtonHot : Button), Panel, S(4));
		dc.SetTextColor(on ? White : Text);
		rect.DeflateRect(S(6), 0);
		dc.DrawText(text, rect, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | align);
	};
	const auto label = [&](CRect rect, const CString &text, UINT align)
	{
		dc.SetTextColor(Dim);
		dc.DrawText(text, rect, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | align);
	};

	CString names = SampleName(zone.sample);
	std::set<SAMPLEINDEX> listed{0, zone.sample};
	for(const auto &other : Chosen())
	{
		if(listed.insert(other.sample).second)
			names += _T(", ") + SampleName(other.sample);
	}
	button(Hit::Name, _T("     ") + names, false, DT_LEFT);
	const CRect name = HeaderRect(Hit::Name);
	const int dot = S(9);
	Fill(dc, CRect(CPoint(name.left + S(7), name.CenterPoint().y - dot / 2), CSize(dot, dot)), zone.sample ? CTimelineWnd::Color(zone.sample) : Bar);

	CRect range = name;
	range.left = name.right + S(8);
	range.right = HeaderRect(Hit::ByKeys).left - S(6);
	label(range, (zone.first == zone.last) ? NoteName(zone.first + NOTE_MIN) : NoteName(zone.first + NOTE_MIN) + _T(" \u2026 ") + NoteName(zone.last + NOTE_MIN), DT_LEFT);
	if(!zone.sample || FixedNotes())
		return;
	button(Hit::ByKeys, Lang::Tr(_T("By keys")), !zone.fixed);
	button(Hit::OnePitch, Lang::Tr(_T("One pitch")), zone.fixed);
	CRect title = HeaderRect(Hit::OnePitch);
	title.left = title.right + S(2);
	title.right = HeaderRect(Hit::Minus).left - S(6);
	label(title, Lang::Tr(ByNote(zone) ? _T("Note") : _T("Transpose")), DT_RIGHT);
	CString value;
	if(ByNote(zone))
		value = NoteName(Shown(zone));
	else
		value.Format(zone.value ? _T("%+d") : _T("%d"), zone.value);
	button(Hit::Minus, _T("\u2212"), false);
	button(Hit::Value, value, false);
	button(Hit::Plus, _T("+"), false);
}


void CKeyZonesWnd::DrawWave(CDC &dc, const CRect &rect, SAMPLEINDEX index, COLORREF color)
{
	const auto &sndFile = Doc()->GetSoundFile();
	if(index > sndFile.GetNumSamples() || rect.Width() < S(24) || rect.Height() < S(8))
		return;
	const auto &sample = sndFile.GetSample(index);
	if(!sample.HasSampleData() || sample.uFlags[CHN_ADLIB])
		return;
	CRect client;
	GetClientRect(client);
	const int channels = sample.GetNumChannels(), middle = rect.CenterPoint().y, half = rect.Height() / 2;
	const bool wide = sample.uFlags[CHN_16BIT];
	const double step = static_cast<double>(sample.nLength) / rect.Width();
	for(int x = std::max(rect.left, client.left); x < std::min(rect.right, client.right); x++)
	{
		const SmpLength from = static_cast<SmpLength>((x - rect.left) * step), to = std::min(sample.nLength, std::max(from + 1, static_cast<SmpLength>((x - rect.left + 1) * step)));
		const SmpLength skip = std::max(SmpLength(1), (to - from) / 48);
		int low = 0, high = 0;
		for(SmpLength i = from; i < to; i += skip)
		{
			const int v = wide ? sample.sample16()[i * channels] / 256 : sample.sample8()[i * channels];
			low = std::min(low, v);
			high = std::max(high, v);
		}
		const int top = middle - high * half / 128, bottom = middle - low * half / 128;
		dc.FillSolidRect(x, top, 1, std::max(1, bottom - top), color);
	}
}


void CKeyZonesWnd::DrawBar(CDC &dc, const Zone &zone, bool selected)
{
	const CRect bars = Bars();
	CRect rect(KeyX(zone.first), bars.top, KeyX(zone.last + 1) - 1, bars.bottom);
	CRect seen;
	if(rect.Height() < 4 || !seen.IntersectRect(rect, bars))
		return;
	if(!zone.sample)
	{
		dc.FillSolidRect(rect, selected ? Line : Mix(Line, Back, 45));
		if(selected)
			Frame(dc, rect, Bar);
		return;
	}
	const COLORREF color = CTimelineWnd::Color(zone.sample), back = Mix(color, Back, selected ? 72 : 46);
	Clip clip(dc, seen);
	RoundBox(dc, rect, back, Back, S(4));
	const int row = S(17);
	const bool two = rect.Height() >= row * 2 + S(4), words = seen.Width() > S(26);
	CRect wave = rect;
	wave.DeflateRect(S(2), S(3));
	if(words)
		wave.top += row * (two ? 2 : 1);
	DrawWave(dc, wave, zone.sample, Mix(Ink(back), back, 34));
	if(selected)
		Frame(dc, rect, Mix(White, color, 70), S(1));
	if(!words)
		return;
	CRect text = seen;
	text.DeflateRect(S(6), S(2));
	text.bottom = text.top + row;
	dc.SetTextColor(Ink(back));
	dc.DrawText(SampleName(zone.sample), text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
	if(!two)
		return;
	text.OffsetRect(0, row);
	CString pitch;
	if(zone.fixed)
		pitch.Format(Lang::Tr(_T("always %s")), NoteName(zone.value).GetString());
	else if(zone.value)
		pitch.Format(Lang::Tr(_T("by keys, %+d")), zone.value);
	else
		pitch = Lang::Tr(_T("by keys"));
	dc.SetTextColor(Mix(Ink(back), back, 75));
	dc.DrawText(pitch, text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}


void CKeyZonesWnd::DrawKeys(CDC &dc, const std::vector<Zone> &zones)
{
	const CRect keys = Keys();
	const int first = FirstKey(), last = LastKey(), black = BlackHeight();
	if(keys.Height() < 4)
		return;
	dc.FillSolidRect(keys, RGB(14, 15, 18));
	const auto middle = [&](int key) { return (KeyX(key) + KeyX(key + 1)) / 2; };
	const Zone selected = Selected();
	const auto drop = (m_drop.key >= 0) ? DropRange(m_drop, 1) : std::pair<int, int>{-1, -1};
	const bool labels = KeyX(first + 12) - KeyX(first) > S(36);
	for(const bool sharp : {false, true})
	{
		size_t z = 0;
		for(int key = first; key <= last; key++)
		{
			while(z + 1 < zones.size() && key > zones[z].last)
				z++;
			if(IsBlack(key) != sharp)
				continue;
			const auto &zone = zones[z];
			CRect rect(KeyX(key), keys.top, KeyX(key + 1), sharp ? keys.top + black : keys.bottom);
			if(!sharp)
			{
				if(key > first && IsBlack(key - 1))
					rect.left = middle(key - 1);
				if(key < last && IsBlack(key + 1))
					rect.right = middle(key + 1);
				rect.right -= 1;
			}
			if(rect.right < keys.left || rect.left > keys.right)
				continue;
			const bool on = m_playing[key] || m_pressed == key, inside = key >= selected.first && key <= selected.last;
			const COLORREF base = sharp ? RGB(30, 32, 38) : (zone.sample ? RGB(214, 217, 222) : RGB(120, 124, 133));
			COLORREF color = base;
			if(zone.sample)
				color = Mix(CTimelineWnd::Color(zone.sample), base, on ? 100 : inside ? (sharp ? 45 : 40) : (sharp ? 18 : 14));
			else if(on)
				color = Accent;
			else if(m_hover.hit == Hit::Key && m_hover.key == key)
				color = Mix(White, base, 20);
			if(m_drop.key >= 0 && key >= drop.first && key <= drop.second)
				color = Mix(Accent, color, 55);
			dc.FillSolidRect(rect, color);
			if(sharp && rect.Width() > 4)
				Frame(dc, rect, on ? Mix(White, color, 50) : RGB(14, 15, 18));
			// Нота, которую играют все клавиши этой полосы, или клавиша с исходной высотой сэмпла
			if(selected.sample && !FixedNotes() && (selected.fixed ? key == selected.value - NOTE_MIN : (inside && key + NOTE_MIN + selected.value == NOTE_MIDDLEC)))
			{
				const int size = std::max(3, std::min(static_cast<int>(rect.Width()) - 2, S(7)));
				Fill(dc, CRect(CPoint(rect.CenterPoint().x - size / 2, rect.bottom - S(sharp ? 6 : 22) - size), CSize(size, size)), sharp ? Accent : RGB(190, 60, 50));
			}
			if(!sharp && labels && key % 12 == 0)
			{
				dc.SetTextColor(Ink(color));
				CRect text(rect.left - S(20), rect.bottom - S(18), rect.right + S(20), rect.bottom);
				CString name = NoteName(key + NOTE_MIN);
				name.Remove(_T('-'));
				if(dc.GetTextExtent(name).cx > rect.Width())
					name = name.Mid(1);
				dc.DrawText(name, text, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
			}
		}
	}
}


/////////////////////////////////////////////////////////////////////////////
// Правка

void CKeyZonesWnd::Refresh()
{
	if(!m_hWnd)
		return;
	m_key = std::clamp(m_key, FirstKey(), LastKey());
	if(m_from < FirstKey() || m_to > LastKey())
		m_from = m_to = -1;
	Invalidate(FALSE);
}


void CKeyZonesWnd::SetInstrument(INSTRUMENTINDEX ins)
{
	if(m_instrument != ins)
	{
		PressKey(-1);
		if(m_dragging || m_selecting)
			ReleaseCapture();
		m_from = m_to = -1;
		m_instrument = ins;
	}
	Refresh();
}


void CKeyZonesWnd::Select(int key)
{
	m_key = m_anchor = std::clamp(key, FirstKey(), LastKey());
	m_from = m_to = -1;
	Invalidate(FALSE);
	CMainFrame::GetMainFrame()->NotifyAccessibilityUpdate(*this);
}


void CKeyZonesWnd::SelectRange(int key)
{
	key = std::clamp(key, FirstKey(), LastKey());
	const int anchor = std::clamp(m_anchor, FirstKey(), LastKey());
	m_head = key;
	if(m_from == std::min(anchor, key) && m_to == std::max(anchor, key))
		return;
	m_from = m_key = std::min(anchor, key);
	m_to = std::max(anchor, key);
	Invalidate(FALSE);
	CMainFrame::GetMainFrame()->NotifyAccessibilityUpdate(*this);
}


void CKeyZonesWnd::SelectNeighbour(int direction)
{
	const Zone zone = ZoneAt(m_key);
	const int key = direction < 0 ? zone.first - 1 : zone.last + 1;
	if(key >= FirstKey() && key <= LastKey())
		Select(key);
}


void CKeyZonesWnd::Changed()
{
	Doc()->SetModified();
	Doc()->UpdateAllViews(nullptr, InstrumentHint(m_instrument).Info(), nullptr);
	Refresh();
	CMainFrame::GetMainFrame()->NotifyAccessibilityUpdate(*this);
}


// Меняет карту; если в ней ничего не изменилось, шага отмены не остаётся.
template<typename Fn>
bool CKeyZonesWnd::Edit(const char *description, Fn fn)
{
	auto *ins = Instrument();
	if(!ins)
		return false;
	auto notes = ins->NoteMap;
	auto samples = ins->Keyboard;
	fn(notes, samples);
	if(notes == ins->NoteMap && samples == ins->Keyboard)
		return false;
	PressKey(-1);
	Doc()->GetInstrumentUndo().PrepareUndo(m_instrument, description);
	{
		CriticalSection cs;
		ins->NoteMap = notes;
		ins->Keyboard = samples;
	}
	Changed();
	return true;
}


void CKeyZonesWnd::SetSample(SAMPLEINDEX sample)
{
	const Zone zone = Selected();
	Edit("Edit Sample Map", [&](auto &, auto &samples)
	{
		for(int key = zone.first; key <= zone.last; key++)
			samples[key] = sample;
	});
	if(HasRange())
		Select(zone.first);
}


void CKeyZonesWnd::SetOnePitch(bool onePitch)
{
	if(FixedNotes())
		return;
	auto chosen = Chosen();
	chosen.erase(std::remove_if(chosen.begin(), chosen.end(), [&](const Zone &zone) { return !zone.sample || zone.fixed == onePitch; }), chosen.end());
	if(chosen.empty())
		return;
	Edit("Edit Sample Map", [&](auto &notes, auto &)
	{
		auto &before = m_before[m_instrument];
		for(const auto &zone : chosen)
		{
			for(int key = zone.first; key <= zone.last; key++)
			{
				if(onePitch)
				{
					before[key] = notes[key];
					notes[key] = NOTE_MIDDLEC;
				} else
				{
					notes[key] = before[key] ? before[key] : static_cast<uint8>(key + NOTE_MIN);
					before[key] = 0;
				}
			}
		}
	});
}


void CKeyZonesWnd::SetValue(int value)
{
	Zone zone = Selected();
	if(!zone.sample || FixedNotes())
		return;
	const int lowest = FirstKey() + NOTE_MIN, highest = LastKey() + NOTE_MIN;
	if(ByNote(zone) && !zone.fixed)
	{
		zone.fixed = true;
		Edit("Edit Sample Map", [&](auto &notes, auto &) { notes[zone.first] = static_cast<uint8>(std::clamp(value, lowest, highest)); });
		return;
	}
	// При сдвиге хотя бы одна клавиша должна остаться со своей нотой
	zone.value = zone.fixed ? std::clamp(value, lowest, highest) : std::clamp(value, lowest - NOTE_MIN - zone.last, highest - NOTE_MIN - zone.first);
	Edit("Edit Sample Map", [&](auto &notes, auto &)
	{
		for(const auto &part : Chosen())
		{
			for(int key = part.first; key <= part.last && part.sample && part.fixed == zone.fixed; key++)
				notes[key] = NoteOf(zone, key, lowest, highest);
		}
	});
}


void CKeyZonesWnd::SetRoot(int root)
{
	if(FixedNotes())
		return;
	const int lowest = FirstKey() + NOTE_MIN, highest = LastKey() + NOTE_MIN;
	Edit("Edit Sample Map", [&](auto &notes, auto &)
	{
		for(auto zone : Chosen())
		{
			zone.fixed = false;
			zone.value = NOTE_MIDDLEC - (root + NOTE_MIN);
			for(int key = zone.first; key <= zone.last && zone.sample; key++)
				notes[key] = NoteOf(zone, key, lowest, highest);
		}
	});
}


// Граница перед полосой right встаёт перед клавишей key; полоса с сэмплом до нуля не сжимается.
void CKeyZonesWnd::MoveBorder(const std::vector<Zone> &zones, size_t right, int key)
{
	auto *ins = Instrument();
	if(!ins || !right || right >= zones.size())
		return;
	const auto &a = zones[right - 1], &b = zones[right];
	key = std::clamp(key, a.first + (a.sample ? 1 : 0), b.last + (b.sample ? 0 : 1));
	auto notes = m_dragNotes;
	auto samples = m_dragSamples;
	const int lowest = FirstKey() + NOTE_MIN, highest = LastKey() + NOTE_MIN;
	const auto give = [&](int from, int to, const Zone &zone)
	{
		for(int k = from; k < to; k++)
		{
			samples[k] = zone.sample;
			notes[k] = zone.sample ? NoteOf(zone, k, lowest, highest) : static_cast<uint8>(k + NOTE_MIN);
		}
	};
	give(b.first, key, a);
	give(key, b.first, b);
	if(std::equal(notes.begin(), notes.end(), ins->NoteMap.begin()) && std::equal(samples.begin(), samples.end(), ins->Keyboard.begin()))
		return;
	if(!m_dragChanged)
		Doc()->GetInstrumentUndo().PrepareUndo(m_instrument, "Edit Sample Map");
	m_dragChanged = true;
	{
		CriticalSection cs;
		std::copy(notes.begin(), notes.end(), ins->NoteMap.begin());
		std::copy(samples.begin(), samples.end(), ins->Keyboard.begin());
	}
	Changed();
}


void CKeyZonesWnd::TransposeMap(int amount)
{
	if(FixedNotes() || !Doc())
		return;
	if(std::abs(amount) == 12)
		amount = Doc()->GetInstrumentGroupSize(m_instrument) * mpt::signum(amount);  // у строя своя октава
	Edit("Transpose Map", [&](auto &notes, auto &)
	{
		for(auto &note : notes)
		{
			if(ModCommand::IsNote(note))
				note = static_cast<uint8>(std::clamp<int>(note + amount, NOTE_MIN, NOTE_MAX));
		}
	});
}


void CKeyZonesWnd::TransposeSamples()
{
	auto *ins = Instrument();
	if(!ins)
		return;
	const auto samples = ins->CanConvertToDefaultNoteMap();
	if(samples.empty())
		return;
	auto &sndFile = Doc()->GetSoundFile();
	for(const auto &[smp, transpose] : samples)
	{
		if(smp > sndFile.GetNumSamples())
			continue;
		Doc()->GetSampleUndo().PrepareUndo(smp, sundo_none, "Transpose");
		auto &sample = sndFile.GetSample(smp);
		if(sndFile.UseFinetuneAndTranspose())
			sample.RelativeTone += transpose;
		else
			sample.Transpose(transpose / 12.0);
		Doc()->UpdateAllViews(nullptr, SampleHint(smp).Info(), nullptr);
	}
	Edit("Transpose Samples", [](auto &notes, auto &)
	{
		for(size_t i = 0; i < notes.size(); i++)
			notes[i] = static_cast<uint8>(i + NOTE_MIN);
	});
}


void CKeyZonesWnd::Remove(bool all)
{
	const Zone zone = Selected();
	Edit("Remove Sample Assocations", [&](auto &notes, auto &samples)
	{
		if(all)
			samples.fill(0);
		else if(zone.sample)
		{
			for(int key = zone.first; key <= zone.last; key++)
			{
				samples[key] = 0;
				notes[key] = static_cast<uint8>(key + NOTE_MIN);
			}
		}
	});
	if(HasRange())
		Select(zone.first);
}


bool CKeyZonesWnd::Empty() const
{
	const auto zones = Zones();
	return zones.empty() || (zones.size() == 1 && !zones[0].sample);
}


// Куда ляжет сэмпл: на выделенные клавиши, если бросили на них; на одну клавишу, если бросили прямо на неё;
// с полосы — до конца этой полосы, а в пустой инструмент — на все клавиши.
std::pair<int, int> CKeyZonesWnd::DropRange(const Spot &spot, size_t count) const
{
	int key = spot.key;
	if(InRange(key))
	{
		if(count == 1)
			return {m_from, m_to};
		key = m_from;
	}
	if(count > 1)
		return {key, std::min(LastKey(), key + static_cast<int>(count) - 1)};
	if(spot.hit == Hit::Key)
		return {key, key};
	if(Empty())
		return {FirstKey(), LastKey()};
	return {key, ZoneAt(key).last};
}


void CKeyZonesWnd::Place(const Spot &spot, const std::vector<SAMPLEINDEX> &samples)
{
	if(samples.empty())
		return;
	const int key = spot.key;
	const auto [from, to] = DropRange(spot, samples.size());
	Edit("Edit Sample Map", [&, from = from, to = to](auto &notes, auto &map)
	{
		for(int k = from; k <= to; k++)
		{
			map[k] = samples[samples.size() == 1 ? 0 : k - from];
			// Набор ударных: каждый звучит своей высотой
			if(samples.size() > 1 && !FixedNotes())
				notes[k] = NOTE_MIDDLEC;
		}
	});
	Select(InRange(key) ? from : key);
}


// Инструмент ложится своей картой: на каждой клавише то, что он сам на ней играет.
bool CKeyZonesWnd::PlaceInstrument(const Spot &spot, const ModInstrument &source)
{
	const auto sounds = [&](int key) { return key >= FirstKey() && key <= LastKey() && source.Keyboard[key] && source.Keyboard[key] <= Doc()->GetSoundFile().GetNumSamples(); };
	const auto [from, to] = DropRange(spot, 1);
	std::vector<std::pair<int, int>> keys;  // куда и откуда
	for(int key = from; key <= to; key++)
	{
		// Где он молчит, берётся ближайшая его клавиша
		for(int away = 0; away < NumKeys; away++)
		{
			const int found = sounds(key - away) ? key - away : key + away;
			if(!sounds(found))
				continue;
			keys.emplace_back(key, found);
			break;
		}
	}
	if(keys.empty())
		return false;
	const auto notes = source.NoteMap;
	const auto samples = source.Keyboard;
	Edit("Edit Sample Map", [&](auto &note, auto &sample)
	{
		for(const auto &[key, own] : keys)
		{
			sample[key] = samples[own];
			if(!FixedNotes())
				note[key] = notes[own];
		}
	});
	Select(from);
	return true;
}


// Чужой инструмент загружается на свободное место за концом списка, отдаёт сэмплы и карту и исчезает.
template<typename Fn>
bool CKeyZonesWnd::Import(const Spot &spot, Fn load)
{
	auto &sndFile = Doc()->GetSoundFile();
	const INSTRUMENTINDEX count = sndFile.GetNumInstruments(), index = count + 1;
	const SAMPLEINDEX samples = sndFile.GetNumSamples();
	if(index >= MAX_INSTRUMENTS)
		return false;
	CWaitCursor wait;
	bool ok = false;
	{
		CriticalSection cs;
		sndFile.m_nInstruments = index;
		ok = load(sndFile, index) && sndFile.Instruments[index];
		if(ok)
			Doc()->AdoptInstrumentVolume(index);
		std::unique_ptr<ModInstrument> source;
		if(ok)
			source = std::make_unique<ModInstrument>(*sndFile.Instruments[index]);
		// Карта ставится, пока сэмплы ещё заняты загруженным инструментом
		ok = ok && PlaceInstrument(spot, *source);
		sndFile.DestroyInstrument(index, deleteAssociatedSamples);
		sndFile.m_nInstruments = count;
		while(sndFile.m_nSamples > samples && !sndFile.GetSample(sndFile.m_nSamples).HasSampleData() && !sndFile.GetSample(sndFile.m_nSamples).uFlags[CHN_ADLIB])
			sndFile.m_nSamples--;
	}
	Doc()->UpdateAllViews(nullptr, SampleHint().Info().Data().Names());
	Doc()->UpdateAllViews(nullptr, InstrumentHint().Info().Envelope().Names());
	return ok;
}


/////////////////////////////////////////////////////////////////////////////
// Меню

void CKeyZonesWnd::SampleMenu(CPoint point)
{
	if(!Instrument())
		return;
	const Zone zone = Selected();
	std::vector<LongMenuItem> items;
	const auto &sndFile = Doc()->GetSoundFile();
	for(SAMPLEINDEX i = 1; i <= sndFile.GetNumSamples(); i++)
		items.push_back({UINT(i) + 1, i, SampleName(i), zone.sample == i});
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (zone.sample ? 0 : MF_CHECKED), 1, Lang::Tr(_T("no sample")));
	menu.AppendMenu(MF_SEPARATOR);
	AppendLongMenu(menu, items);
	ClientToScreen(&point);
	if(const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, point.x, point.y, this); id)
		SetSample(static_cast<SAMPLEINDEX>(id - 1));
}


void CKeyZonesWnd::ValueMenu(CPoint point)
{
	const Zone zone = Selected();
	if(!zone.sample || FixedNotes())
		return;
	CMenu menu;
	menu.CreatePopupMenu();
	if(zone.fixed)
	{
		for(int octave = FirstKey() / 12; octave <= LastKey() / 12; octave++)
		{
			CMenu notes;
			notes.CreatePopupMenu();
			bool here = false;
			for(int key = std::max(octave * 12, FirstKey()); key <= std::min(octave * 12 + 11, LastKey()); key++)
			{
				const bool current = zone.value == key + NOTE_MIN;
				here |= current;
				notes.AppendMenu(MF_STRING | (current ? MF_CHECKED : 0), 1000 + key + NOTE_MIN, NoteName(key + NOTE_MIN));
			}
			menu.AppendMenu(MF_POPUP | (here ? MF_CHECKED : 0), reinterpret_cast<UINT_PTR>(notes.Detach()), NoteName(octave * 12 + NOTE_MIN) + _T(" \u2026"));
		}
	} else
	{
		for(const int value : {24, 12, 7, 5, 0, -5, -7, -12, -24})
		{
			CString text;
			text.Format(value ? _T("%+d") : _T("%d"), value);
			menu.AppendMenu(MF_STRING | (zone.value == value ? MF_CHECKED : 0), 1000 + value, text);
		}
	}
	ClientToScreen(&point);
	if(const int id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, point.x, point.y, this); id)
		SetValue(id - 1000);
}


void CKeyZonesWnd::Menu(CPoint point, const Spot &spot)
{
	const int key = spot.key;
	auto *ins = Instrument();
	if(!ins)
		return;
	if(!InRange(key))
	{
		Select(key);
		if(spot.hit == Hit::Key)
			SelectRange(key);
	}
	const auto &sndFile = Doc()->GetSoundFile();
	const Zone zone = Selected();
	const bool pitch = zone.sample && !FixedNotes();
	const auto *keys = CMainFrame::GetInputHandler();
	constexpr UINT PutBase = 1000, OnePitch = 100, ByKeys = 101, Clear = 102, Root = 103;

	std::vector<LongMenuItem> items;
	for(SAMPLEINDEX i = 1; i <= sndFile.GetNumSamples(); i++)
		items.push_back({PutBase + i, i, SampleName(i), false});
	CMenu put;
	put.CreatePopupMenu();
	AppendLongMenu(put, items);

	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_POPUP | (items.empty() ? MF_GRAYED : 0), reinterpret_cast<UINT_PTR>(put.Detach()), _T("Put a &Sample Here"));
	menu.AppendMenu(MF_STRING | (zone.sample ? 0 : MF_GRAYED), kcInsNoteMapEditSample, keys->GetKeyTextFromCommand(kcInsNoteMapEditSample, _T("&Edit Sample")));
	menu.AppendMenu(MF_STRING | (zone.sample ? 0 : MF_GRAYED), Clear, _T("&Remove from Keys\tDel"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | (pitch ? 0 : MF_GRAYED) | (pitch && !zone.fixed ? MF_CHECKED : 0), ByKeys, _T("By &Keys"));
	menu.AppendMenu(MF_STRING | (pitch ? 0 : MF_GRAYED) | (pitch && zone.fixed ? MF_CHECKED : 0), OnePitch, _T("&One Pitch"));
	menu.AppendMenu(MF_STRING | (pitch ? 0 : MF_GRAYED), Root, _T("Original Pitch on This &Key"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, kcInsNoteMapCopyCurrentSample, keys->GetKeyTextFromCommand(kcInsNoteMapCopyCurrentSample, MPT_CFORMAT("Map All Notes to &Sample {}")(ins->Keyboard[key])));
	if(!FixedNotes())
	{
		if(ModCommand::IsNote(ins->NoteMap[key]))
			menu.AppendMenu(MF_STRING, kcInsNoteMapCopyCurrentNote, keys->GetKeyTextFromCommand(kcInsNoteMapCopyCurrentNote, MPT_CFORMAT("Map All &Notes to {}")(NoteName(ins->NoteMap[key]))));
		menu.AppendMenu(MF_STRING, kcInsNoteMapTransposeUp, keys->GetKeyTextFromCommand(kcInsNoteMapTransposeUp, _T("Transpose Map &Up")));
		menu.AppendMenu(MF_STRING, kcInsNoteMapTransposeDown, keys->GetKeyTextFromCommand(kcInsNoteMapTransposeDown, _T("Transpose Map &Down")));
	}
	menu.AppendMenu(MF_STRING, kcInsNoteMapReset, keys->GetKeyTextFromCommand(kcInsNoteMapReset, _T("&Reset Note Mapping")));
	menu.AppendMenu(MF_STRING | (ins->CanConvertToDefaultNoteMap().empty() ? MF_GRAYED : 0), kcInsNoteMapTransposeSamples, keys->GetKeyTextFromCommand(kcInsNoteMapTransposeSamples, _T("&Transpose Samples / Reset Map")));
	menu.AppendMenu(MF_STRING, kcInsNoteMapRemove, keys->GetKeyTextFromCommand(kcInsNoteMapRemove, _T("Remo&ve All Samples")));
	menu.AppendMenu(MF_STRING, kcInstrumentCtrlDuplicate, keys->GetKeyTextFromCommand(kcInstrumentCtrlDuplicate, _T("Duplicate &Instrument")));
	ClientToScreen(&point);
	const UINT id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, point.x, point.y, this);
	if(id == Clear)
		Remove(false);
	else if(id == ByKeys || id == OnePitch)
		SetOnePitch(id == OnePitch);
	else if(id == Root)
	{
		if(m_from == m_to)
			Select(key);  // считать высоту от одной клавиши имеет смысл только для всей полосы
		SetRoot(key);
	}
	else if(id > PutBase && id <= PutBase + sndFile.GetNumSamples())
		Place(spot, {static_cast<SAMPLEINDEX>(id - PutBase)});
	else if(id)
		Command(id);
}


void CKeyZonesWnd::ContextMenu()
{
	const CRect bars = Bars();
	Menu(CPoint(std::clamp<int>(KeyX(m_key), 0, bars.right), bars.CenterPoint().y), {Hit::Bar, m_key});
}


bool CKeyZonesWnd::Command(WPARAM command)
{
	const auto *ins = Instrument();
	if(!ins)
		return false;
	const auto note = ins->NoteMap[m_key];
	const auto sample = ins->Keyboard[m_key];
	switch(command)
	{
	case kcInsNoteMapTransposeDown: TransposeMap(-1); break;
	case kcInsNoteMapTransposeUp: TransposeMap(1); break;
	case kcInsNoteMapTransposeOctDown: TransposeMap(-12); break;
	case kcInsNoteMapTransposeOctUp: TransposeMap(12); break;
	case kcInsNoteMapCopyCurrentSample: Edit("Map Samples", [&](auto &, auto &samples) { samples.fill(sample); }); break;
	case kcInsNoteMapCopyCurrentNote:
		if(!FixedNotes())
			Edit("Map Notes", [&](auto &notes, auto &) { notes.fill(note); });
		break;
	case kcInsNoteMapReset:
		Edit("Reset Note Map", [](auto &notes, auto &)
		{
			for(size_t i = 0; i < notes.size(); i++)
				notes[i] = static_cast<uint8>(i + NOTE_MIN);
		});
		break;
	case kcInsNoteMapTransposeSamples: TransposeSamples(); break;
	case kcInsNoteMapRemove: Remove(true); break;
	case kcInsNoteMapEditSample:
		if(auto *control = static_cast<CCtrlInstruments *>(m_view.GetControlDlg()); control && sample)
			control->EditSample(sample);
		break;
	case kcInsNoteMapEditSampleMap: m_view.ShowKeys(false); break;
	case kcInstrumentCtrlDuplicate:
		if(auto *control = m_view.GetControlDlg(); control)
			control->PostMessage(WM_COMMAND, ID_INSTRUMENT_DUPLICATE);
		break;
	default: return false;
	}
	return true;
}


LRESULT CKeyZonesWnd::OnCustomKeyMsg(WPARAM wParam, LPARAM)
{
	return Command(wParam) ? wParam : kcNull;
}


BOOL CKeyZonesWnd::PreTranslateMessage(MSG *msg)
{
	const bool down = msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN;
	if(down || msg->message == WM_KEYUP || msg->message == WM_SYSKEYUP)
	{
		// Вверх и вниз — на полутон, с Ctrl на октаву
		if(down && !CInputHandler::AltPressed() && !CInputHandler::ShiftPressed() && (msg->wParam == VK_UP || msg->wParam == VK_DOWN) && !m_dragging && !m_selecting)
		{
			SetValue(Shown(Selected()) + (msg->wParam == VK_UP ? 1 : -1) * (CInputHandler::CtrlPressed() ? 12 : 1));
			return TRUE;
		}
		if(down && !CInputHandler::CtrlPressed() && !CInputHandler::AltPressed())
		{
			const bool shift = CInputHandler::ShiftPressed();
			switch(msg->wParam)
			{
			case VK_DELETE: Remove(false); return TRUE;
			case VK_ESCAPE:
				if(!HasRange() || m_dragging || m_selecting)
					break;
				Select(m_key);
				return TRUE;
			case VK_LEFT:
			case VK_RIGHT:
			{
				const int step = msg->wParam == VK_LEFT ? -1 : 1;
				if(HasRange())
				{
					// Выделены клавиши: стрелка идёт к соседней, с Shift — меняет выделение
					const int next = std::clamp(m_head + step, FirstKey(), LastKey());
					if(!shift)
						m_anchor = next;
					SelectRange(next);
					return TRUE;
				}
				if(!shift)
				{
					SelectNeighbour(step);
					return TRUE;
				}
				// Двигается правая граница полосы, у последней — левая
				auto *ins = Instrument();
				const auto zones = Zones();
				if(!ins || zones.size() < 2 || m_dragging)
					return TRUE;
				size_t right = 1;
				while(right + 1 < zones.size() && zones[right].first <= m_key)
					right++;
				std::copy(ins->NoteMap.begin(), ins->NoteMap.end(), m_dragNotes.begin());
				std::copy(ins->Keyboard.begin(), ins->Keyboard.end(), m_dragSamples.begin());
				m_dragChanged = false;
				const bool own = zones[right].first <= m_key;
				MoveBorder(zones, right, zones[right].first + step);
				if(own)
					Select(std::max(m_key, zones[right].first + step));
				else
					Select(std::min(m_key, std::max(zones[right - 1].first, zones[right].first + step - 1)));
				return TRUE;
			}
			}
		}
		auto *input = CMainFrame::GetInputHandler();
		if(input->KeyEvent(kCtxInsNoteMap, input->Translate(*msg), this) != kcNull)
			return TRUE;
	}
	return CWnd::PreTranslateMessage(msg);  // остальное, и ноты тоже, разберёт вид
}


/////////////////////////////////////////////////////////////////////////////
// Мышь

void CKeyZonesWnd::PressKey(int key)
{
	if(key == m_pressed)
		return;
	if(m_pressed >= 0)
		m_view.StopNote(static_cast<ModCommand::NOTE>(m_pressed + NOTE_MIN));
	m_pressed = key;
	if(key >= 0)
		m_view.PlayNote(static_cast<ModCommand::NOTE>(key + NOTE_MIN));
	if(m_hWnd)
		Invalidate(FALSE);
}


void CKeyZonesWnd::SetHover(const Spot &spot)
{
	if(spot == m_hover)
		return;
	m_hover = spot;
	Invalidate(FALSE);
	CString text;
	if(const auto *ins = Instrument(); ins && spot.key >= 0)
	{
		text = NoteName(spot.key + NOTE_MIN) + _T(": ") + SampleName(ins->Keyboard[spot.key]);
		if(ins->Keyboard[spot.key] && ins->NoteMap[spot.key] != spot.key + NOTE_MIN)
			text += _T(" (") + NoteName(ins->NoteMap[spot.key]) + _T(")");
	}
	CMainFrame::GetMainFrame()->SetInfoText(text);
}


void CKeyZonesWnd::OnMouseMove(UINT, CPoint point)
{
	if(!m_tracking)
	{
		TRACKMOUSEEVENT track{sizeof(TRACKMOUSEEVENT), TME_LEAVE, m_hWnd, 0};
		m_tracking = ::TrackMouseEvent(&track) != FALSE;
	}
	if(m_dragging)
	{
		// Граница встаёт между ближайшими клавишами
		int key = XKey(point.x);
		if(point.x > (KeyX(key) + KeyX(key + 1)) / 2)
			key++;
		MoveBorder(m_dragZones, m_dragZone, key);
		return;
	}
	const Spot spot = At(point);
	SetHover(spot);
	if(m_pressed >= 0 && spot.hit == Hit::Key && spot.key != m_pressed)
		PressKey(spot.key);
	if(!m_selecting)
		return;
	// Протянули мышь по полосам или по клавишам — выделяются клавиши от нажатой до этой
	if(std::abs(point.x - m_down.x) > S(4))
		m_moved = true;
	if(!m_moved)
		return;
	CRect client;
	GetClientRect(client);
	if(point.x < 0 || point.x >= client.right)
		ScrollTo(m_scroll + (point.x < 0 ? -S(24) : S(24)));
	SelectRange(spot.hit == Hit::Key ? spot.key : XKey(std::clamp<int>(point.x, 0, client.right - 1)));
}


void CKeyZonesWnd::OnMouseLeave()
{
	m_tracking = false;
	SetHover({});
}


void CKeyZonesWnd::OnLButtonDown(UINT flags, CPoint point)
{
	SetFocus();
	const Spot spot = At(point);
	const Zone zone = Selected();
	const auto choose = [&]
	{
		if(flags & MK_SHIFT)
		{
			SelectRange(spot.key);
		} else
		{
			Select(spot.key);
			if(spot.hit == Hit::Key)
				SelectRange(spot.key);
		}
		m_selecting = true;
		m_moved = false;
		m_down = point;
		SetCapture();
	};
	switch(spot.hit)
	{
	case Hit::Name: SampleMenu(CPoint(HeaderRect(Hit::Name).left, HeaderRect(Hit::Name).bottom)); break;
	case Hit::ByKeys: SetOnePitch(false); break;
	case Hit::OnePitch: SetOnePitch(true); break;
	case Hit::Minus: SetValue(Shown(zone) - 1); break;
	case Hit::Plus: SetValue(Shown(zone) + 1); break;
	case Hit::Value: ValueMenu(CPoint(HeaderRect(Hit::Value).left, HeaderRect(Hit::Value).bottom)); break;
	case Hit::Bar: choose(); break;
	case Hit::Key:
		choose();
		PressKey(spot.key);
		break;
	case Hit::Border:
	{
		const auto *ins = Instrument();
		if(HasRange())
			Select(m_key);
		m_dragZones = Zones();
		m_dragZone = 0;
		while(m_dragZone < m_dragZones.size() && m_dragZones[m_dragZone].first != spot.key)
			m_dragZone++;
		std::copy(ins->NoteMap.begin(), ins->NoteMap.end(), m_dragNotes.begin());
		std::copy(ins->Keyboard.begin(), ins->Keyboard.end(), m_dragSamples.begin());
		m_dragging = true;
		m_dragChanged = false;
		SetCapture();
		break;
	}
	case Hit::None: break;
	}
}


void CKeyZonesWnd::OnLButtonDblClk(UINT flags, CPoint point)
{
	const Spot spot = At(point);
	const auto *ins = Instrument();
	if(spot.hit != Hit::Bar)
		return OnLButtonDown(flags, point);
	if(auto *control = static_cast<CCtrlInstruments *>(m_view.GetControlDlg()); control && ins && ins->Keyboard[spot.key])
		control->EditSample(ins->Keyboard[spot.key]);
}


void CKeyZonesWnd::OnLButtonUp(UINT, CPoint)
{
	if(GetCapture() == this)
		ReleaseCapture();
}


void CKeyZonesWnd::OnCaptureChanged(CWnd *wnd)
{
	PressKey(-1);
	m_dragging = m_selecting = false;
	CWnd::OnCaptureChanged(wnd);
}


void CKeyZonesWnd::OnRButtonUp(UINT, CPoint point)
{
	const Spot spot = At(point);
	SetFocus();
	if(!m_dragging && !m_selecting && m_pressed < 0 && spot.key >= 0)
		Menu(point, spot);
}


BOOL CKeyZonesWnd::OnMouseWheel(UINT flags, short delta, CPoint point)
{
	CPoint local = point;
	ScreenToClient(&local);
	const Hit hit = At(local).hit;
	if(m_dragging || (hit != Hit::Minus && hit != Hit::Value && hit != Hit::Plus))
		return CWnd::OnMouseWheel(flags, delta, point);
	SetValue(Shown(Selected()) + mpt::signum(delta) * ((flags & MK_CONTROL) ? 12 : 1));
	return TRUE;
}


BOOL CKeyZonesWnd::OnSetCursor(CWnd *wnd, UINT hit, UINT message)
{
	if(hit != HTCLIENT)
		return CWnd::OnSetCursor(wnd, hit, message);
	CPoint point;
	::GetCursorPos(&point);
	ScreenToClient(&point);
	::SetCursor(::LoadCursor(nullptr, (m_dragging || At(point).hit == Hit::Border) ? IDC_SIZEWE : IDC_ARROW));
	return TRUE;
}


/////////////////////////////////////////////////////////////////////////////
// Перетаскивание

void CKeyZonesWnd::SetDrop(const Spot &spot)
{
	if(spot == m_drop)
		return;
	m_drop = spot;
	Invalidate(FALSE);
}


void CKeyZonesWnd::OnTimer(UINT_PTR id)
{
	if(id == DropTimer)
	{
		// Дерево сообщает только о входе в окно, дальше следим за мышью сами
		CPoint point;
		::GetCursorPos(&point);
		const bool here = (::GetAsyncKeyState(::GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) && ::WindowFromPoint(point) == m_hWnd;
		ScreenToClient(&point);
		SetDrop(here ? DropSpot(point) : Spot{});
		if(!here)
			KillTimer(DropTimer);
		return;
	}
	if(id != PlayTimer)
		return CWnd::OnTimer(id);
	std::bitset<NumKeys> playing;
	const auto *ins = Instrument();
	if(ins && IsWindowVisible() && CMainFrame::GetMainFrame()->GetModPlaying() == Doc())
	{
		for(const auto &chn : Doc()->GetSoundFile().m_PlayState.Chn)
		{
			if(chn.pModInstrument != ins || !ModCommand::IsNote(chn.nLastNote) || !chn.nFadeOutVol)
				continue;
			if(chn.dwFlags[CHN_ADLIB] ? !chn.dwFlags[CHN_KEYOFF | CHN_NOTEFADE] : chn.nLength != 0)
				playing.set(chn.nLastNote - NOTE_MIN);
		}
	}
	if(playing != m_playing)
	{
		m_playing = playing;
		InvalidateRect(Keys(), FALSE);
	}
}


bool CKeyZonesWnd::EnsureInstrument()
{
	if(!Instrument())
	{
		m_view.SendCtrlMessage(CTRLMSG_INS_NEWINSTRUMENT);
		if(!Instrument())
			return false;
		// Новый инструмент сам берёт какой-нибудь сэмпл, а здесь его сейчас дадут
		CriticalSection cs;
		Instrument()->Keyboard.fill(0);
	}
	return true;
}


CKeyZonesWnd::Spot CKeyZonesWnd::DropSpot(CPoint point) const
{
	const Spot spot = At(point);
	return (spot.hit == Hit::Key) ? spot : Spot{Hit::Bar, XKey(point.x)};
}


bool CKeyZonesWnd::DropAll(const Spot &spot, const std::vector<mpt::PathString> &files)
{
	if(files.empty())
		return false;
	std::vector<SAMPLEINDEX> samples;
	for(const auto &file : files)
	{
		if(const auto sample = CTimelineWnd::LoadSample(*Doc(), file, nullptr); sample)
			samples.push_back(sample);
	}
	if(samples.empty())
	{
		// Не запись, а готовый инструмент: пустой он заменит целиком, в непустом ляжет на клавиши
		const mpt::PathString &file = files.front();
		if(!Empty() || InRange(spot.key) || (Instrument() && spot.hit == Hit::Key))
		{
			mpt::IO::InputFile input(file, TrackerSettings::Instance().MiscCacheCompleteFileBeforeLoading);
			FileReader reader = input.IsValid() ? GetFileReader(input) : FileReader();
			ScopedLogCapturer log(*Doc(), _T("Instrument Import"), this);
			return reader.IsValid() && Import(spot, [&](CSoundFile &sndFile, INSTRUMENTINDEX index) { return sndFile.ReadInstrumentFromFile(index, reader, TrackerSettings::Instance().m_MayNormalizeSamplesOnLoad); });
		}
		return m_view.SendCtrlMessage(CTRLMSG_INS_OPENFILE, reinterpret_cast<LPARAM>(&file)) != 0;
	}
	if(!EnsureInstrument())
		return false;
	Place(spot, samples);
	return true;
}


void CKeyZonesWnd::OnDropFiles(HDROP drop)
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
	std::sort(files.begin(), files.end());
	CMainFrame::GetMainFrame()->SetForegroundWindow();
	DropAll(DropSpot(point), files);
}


LRESULT CKeyZonesWnd::OnDragonDropping(WPARAM drop, LPARAM lParam)
{
	const auto &info = *reinterpret_cast<const DRAGONDROP *>(lParam);
	const bool sample = info.dropType == DRAGONDROP_SAMPLE && info.sndFile && info.dropItem >= 1 && info.dropItem <= info.sndFile->GetNumSamples();
	const bool own = info.dropType == DRAGONDROP_INSTRUMENT && info.sndFile == &Doc()->GetSoundFile();
	if(!sample && !own && !m_view.OnDragonDrop(false, info))
		return FALSE;
	const ModInstrument *source = (own && info.dropItem >= 1 && info.dropItem <= info.sndFile->GetNumInstruments()) ? info.sndFile->Instruments[info.dropItem] : nullptr;
	if(own && (!source || source->GetSamples().empty()))
		return FALSE;  // класть нечего: звучит плагин или ничего
	CPoint point;
	::GetCursorPos(&point);
	ScreenToClient(&point);
	if(!drop)
	{
		SetTimer(DropTimer, 30, nullptr);
		SetDrop(DropSpot(point));
		return TRUE;
	}
	KillTimer(DropTimer);
	SetDrop({});
	const Spot spot = DropSpot(point);
	if(own)
	{
		const bool placed = Instrument() && PlaceInstrument(spot, *source);
		SetFocus();
		return placed;
	}
	// Целый инструмент встаёт только на пустое место, а с Shift — отдельным новым, как и раньше
	if(!sample && (CInputHandler::ShiftPressed() || (info.dropType != DRAGONDROP_SOUNDFILE && Empty() && !InRange(spot.key) && spot.hit != Hit::Key)))
		return m_view.OnDragonDrop(true, info);
	if(!sample && !Instrument() && info.dropType != DRAGONDROP_SOUNDFILE)
		return m_view.OnDragonDrop(true, info);
	if(info.dropType == DRAGONDROP_SOUNDFILE || (info.dropType == DRAGONDROP_MIDIINSTR && !CDLSBank::IsDLSBank(info.GetPath())))
		return DropAll(spot, {info.GetPath()});
	if(!sample)
	{
		const bool placed = Import(spot, [&](CSoundFile &sndFile, INSTRUMENTINDEX index)
		{
			if(info.dropType == DRAGONDROP_INSTRUMENT)
				return info.sndFile && sndFile.ReadInstrumentFromSong(index, *info.sndFile, static_cast<INSTRUMENTINDEX>(info.dropItem));
			if(info.dropType == DRAGONDROP_DLS)
				return CTrackApp::gpDLSBanks[info.dropItem]->ExtractInstrument(sndFile, index, info.dropParam & 0xFFFF, (info.dropParam & 0x80000000) ? (info.dropParam & 0x7FFF0000) >> 16 : uint32_max);
			CDLSBank bank;
			if(!bank.Open(info.GetPath()))
				return false;
			const bool drum = (info.dropItem & 0x80) != 0;
			const uint32 note = drum ? (info.dropItem & 0x7F) : 60;
			UINT instrument = 0;
			if(!bank.FindInstrument(drum, 0xFFFF, drum ? 0xFF : info.dropItem, note, &instrument))
				return false;
			return bank.ExtractInstrument(sndFile, index, instrument, bank.GetRegionFromKey(instrument, note));
		});
		SetFocus();
		return placed;
	}
	if(!EnsureInstrument())
		return FALSE;
	auto &sndFile = Doc()->GetSoundFile();
	SAMPLEINDEX index = static_cast<SAMPLEINDEX>(info.dropItem);
	if(info.sndFile != &sndFile)
	{
		index = Doc()->InsertSample();
		if(index == SAMPLEINDEX_INVALID)
			return FALSE;
		{
			CriticalSection cs;
			sndFile.ReadSampleFromSong(index, *info.sndFile, static_cast<SAMPLEINDEX>(info.dropItem));
			Doc()->AdoptSampleVolume(index);
		}
		Doc()->UpdateAllViews(nullptr, SampleHint(index).Info().Data().Names());
	}
	Place(spot, {index});
	SetFocus();
	return TRUE;
}


HRESULT CKeyZonesWnd::get_accName(VARIANT varChild, BSTR *pszName)
{
	const Zone zone = Selected();
	if(zone.first < 0)
		return CWnd::get_accName(varChild, pszName);
	CString text = NoteName(zone.first + NOTE_MIN) + _T(" - ") + NoteName(zone.last + NOTE_MIN) + _T(": ") + SampleName(zone.sample);
	if(zone.sample && zone.fixed)
		text += _T(", ") + NoteName(zone.value);
	*pszName = text.AllocSysString();
	return S_OK;
}


OPENMPT_NAMESPACE_END
