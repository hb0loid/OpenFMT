/*
 * TimelineDraw.h
 * --------------
 * Purpose: Colours, drawing and search shared by the parts of the timeline window.
 * Authors: OpenFMT contributors
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "../soundlib/Timeline.h"

#include <algorithm>
#include <cmath>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace TimelineDraw
{
inline constexpr COLORREF RulerBack = RGB(47, 52, 62);
inline constexpr COLORREF Back = RGB(22, 24, 28), Panel = RGB(32, 35, 41), Line = RGB(44, 48, 56), Bar = RGB(66, 71, 82), Text = RGB(214, 217, 224), Dim = RGB(136, 142, 154);
inline constexpr COLORREF Button = RGB(46, 50, 59), ButtonHot = RGB(58, 63, 75), ButtonOn = RGB(66, 92, 138), Accent = RGB(240, 210, 110), White = RGB(255, 255, 255);
inline constexpr double Beat = Timeline::TicksPerBeat;

inline COLORREF Mix(COLORREF a, COLORREF b, int percent)
{
	const auto m = [&](int x, int y) { return static_cast<BYTE>((x * percent + y * (100 - percent)) / 100); };
	return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

inline void Frame(CDC &dc, const CRect &r, COLORREF color, int width = 1)
{
	dc.FillSolidRect(r.left, r.top, r.Width(), width, color);
	dc.FillSolidRect(r.left, r.bottom - width, r.Width(), width, color);
	dc.FillSolidRect(r.left, r.top, width, r.Height(), color);
	dc.FillSolidRect(r.right - width, r.top, width, r.Height(), color);
}

// Линейка: полоса светлее окружения, с чёткими краями.
inline void DrawRulerBack(CDC &dc, const CRect &r)
{
	dc.FillSolidRect(r, RulerBack);
	dc.FillSolidRect(r.left, r.top, r.Width(), 1, Back);
	dc.FillSolidRect(r.left, r.bottom - 1, r.Width(), 1, RGB(82, 88, 101));
}

// Ровное затемнение поверх нарисованного.
inline void Shade(CDC &dc, CRect r, BYTE strength, COLORREF color = RGB(6, 7, 9))
{
	if(r.Width() <= 0 || r.Height() <= 0)
		return;
	CDC source;
	CBitmap dot;
	source.CreateCompatibleDC(&dc);
	dot.CreateCompatibleBitmap(&dc, 1, 1);
	const HGDIOBJ old = ::SelectObject(source.m_hDC, dot.m_hObject);
	source.FillSolidRect(0, 0, 1, 1, color);
	dc.AlphaBlend(r.left, r.top, r.Width(), r.Height(), &source, 0, 0, 1, 1, BLENDFUNCTION{AC_SRC_OVER, 0, strength, 0});
	::SelectObject(source.m_hDC, old);
}

// Прямоугольник со срезанными углами: дёшево и чётко при любом размере.
inline void Fill(CDC &dc, const CRect &r, COLORREF color)
{
	if(r.Width() < 6 || r.Height() < 6)
		return dc.FillSolidRect(r, color);
	dc.FillSolidRect(r.left + 2, r.top, r.Width() - 4, 1, color);
	dc.FillSolidRect(r.left + 1, r.top + 1, r.Width() - 2, 1, color);
	dc.FillSolidRect(r.left, r.top + 2, r.Width(), r.Height() - 4, color);
	dc.FillSolidRect(r.left + 1, r.bottom - 2, r.Width() - 2, 1, color);
	dc.FillSolidRect(r.left + 2, r.bottom - 1, r.Width() - 4, 1, color);
}

// Скруглённый прямоугольник со сглаженными углами на известном фоне.
inline void RoundBox(CDC &dc, const CRect &r, COLORREF color, COLORREF back, int radius)
{
	radius = std::min({radius, static_cast<int>(r.Width()) / 2, static_cast<int>(r.Height()) / 2});
	if(radius <= 1)
		return dc.FillSolidRect(r, color);
	dc.FillSolidRect(r.left, r.top + radius, r.Width(), r.Height() - 2 * radius, color);
	for(int row = 0; row < radius; row++)
	{
		const double y = radius - row - 0.5, inset = radius - std::sqrt(std::max(0.0, static_cast<double>(radius) * radius - y * y));
		const int whole = static_cast<int>(inset), part = 100 - static_cast<int>((inset - whole) * 100);
		for(const int at : {static_cast<int>(r.top) + row, static_cast<int>(r.bottom) - 1 - row})
		{
			dc.FillSolidRect(r.left + whole + 1, at, r.Width() - 2 * whole - 2, 1, color);
			dc.SetPixelV(r.left + whole, at, Mix(color, back, part));
			dc.SetPixelV(r.right - 1 - whole, at, Mix(color, back, part));
		}
	}
}

// Цвет текста, читаемый на этом фоне.
inline COLORREF Ink(COLORREF back) { return GetRValue(back) * 299 + GetGValue(back) * 587 + GetBValue(back) * 114 > 128000 ? RGB(12, 14, 18) : White; }

// Поиск: все слова в любом порядке, большие буквы — те же, что маленькие, на любом языке.
class Search
{
public:
	Search() = default;
	explicit Search(const CString &text)
	{
		const CString lower = Lower(text);
		int from = 0;
		for(CString word = lower.Tokenize(_T(" "), from); from >= 0; word = lower.Tokenize(_T(" "), from))
			m_words.push_back(word);
	}
	bool Finds(const CString &name) const
	{
		const CString lower = Lower(name);
		return std::all_of(m_words.begin(), m_words.end(), [&](const CString &word) { return lower.Find(word) >= 0; });
	}
private:
	static CString Lower(CString s)
	{
		if(const int length = s.GetLength(); length > 0)
		{
			::CharLowerBuff(s.GetBuffer(), length);
			s.ReleaseBufferSetLength(length);
		}
		return s;
	}
	std::vector<CString> m_words;
};

inline bool Key(int vk) { return (::GetKeyState(vk) & 0x8000) != 0; }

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
}  // namespace TimelineDraw

OPENMPT_NAMESPACE_END
