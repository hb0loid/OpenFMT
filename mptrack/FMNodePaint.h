/*
 * FMNodePaint.h
 * -------------
 * Purpose: Drawing of FM operators as nodes, shared by the editors of all FM chips
 * Notes  : Подключать после gdiplus.h.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "OPLInstrDlg.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace FMNodes
{

// Прямоугольник со скруглёнными углами: выход схемы и картинки соединений
inline void PaintBox(Gdiplus::Graphics &g, const Gdiplus::RectF &box, float radius, const Gdiplus::Brush *fill, const Gdiplus::Pen &border)
{
	const float size = std::min({radius * 2, box.Width, box.Height});
	Gdiplus::GraphicsPath path;
	path.AddArc(box.X, box.Y, size, size, 180.0f, 90.0f);
	path.AddArc(box.GetRight() - size, box.Y, size, size, 270.0f, 90.0f);
	path.AddArc(box.GetRight() - size, box.GetBottom() - size, size, size, 0.0f, 90.0f);
	path.AddArc(box.X, box.GetBottom() - size, size, size, 90.0f, 90.0f);
	path.CloseFigure();
	if(fill)
		g.FillPath(fill, &path);
	g.DrawPath(&border, &path);
}

inline COLORREF Blend(COLORREF a, COLORREF b, int amount)  // amount 0–256
{
	const auto mix = [amount](int x, int y) { return (x * (256 - amount) + y * amount) / 256; };
	return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

inline Gdiplus::Color GdipColor(COLORREF c, int alpha = 255)
{
	return Gdiplus::Color(static_cast<BYTE>(alpha), GetRValue(c), GetGValue(c), GetBValue(c));
}

// Свет от громкости оператора (255 — полная, шаг 0,375 дБ): 0 — тише −60 дБ, 1 — полная.
inline float Light(float activity)
{
	return std::clamp((activity - 95) / 160.0f, 0.0f, 1.0f);
}

// Fast attack and a short release for the level bar. A stopped operator
// clears immediately, since the editor may get no further notifications.
template<size_t N>
std::array<float, N> DisplayLevels(const std::array<uint8, N> &levels, const std::array<float, N> &previous, std::chrono::steady_clock::time_point &last)
{
	const auto now = std::chrono::steady_clock::now();
	const float decay = std::exp(-std::chrono::duration<float>(now - last).count() / 0.020f);
	last = now;
	std::array<float, N> result{};
	for(size_t i = 0; i < N; i++)
	{
		const float target = levels[i];
		const float tail = (previous[i] - target) * decay;
		result[i] = (levels[i] && tail > 0.05f) ? target + tail : target;
	}
	return result;
}

// Сетка из точек под узлами.
inline void PaintGrid(CDC &dc, const CRect &rect, int textHeight, float unit)
{
	const COLORREF color = Blend(::GetSysColor(COLOR_WINDOW), ::GetSysColor(COLOR_WINDOWTEXT), 26);
	const int grid = textHeight * 3 / 2, dot = std::max(1, static_cast<int>(unit));
	for(int y = rect.top + grid / 2; y < rect.bottom; y += grid)
	{
		for(int x = rect.left + grid / 2; x < rect.right; x += grid)
			dc.FillSolidRect(x, y, dot, dot, color);
	}
}

// Обратная связь — петля над узлом, от выхода ко входу; width и height — размеры узла.
inline std::vector<Gdiplus::PointF> FeedbackLoop(Gdiplus::PointF node, float width, float height, float loop)
{
	const Gdiplus::PointF from(node.X + width / 2, node.Y), to(node.X - width / 2, node.Y);
	const float top = node.Y - height / 2 - loop * 0.7f, side = loop * 1.1f, flat = width * 0.2f;
	return {from, Gdiplus::PointF(from.X + side, from.Y), Gdiplus::PointF(from.X + side, top), Gdiplus::PointF(from.X - flat, top),
		Gdiplus::PointF(node.X, top), Gdiplus::PointF(node.X, top), Gdiplus::PointF(to.X + flat, top),
		Gdiplus::PointF(to.X - side, top), Gdiplus::PointF(to.X - side, to.Y), to};
}

// Провод; lit — насколько он светится, heard — идёт на выход.
inline void PaintWire(Gdiplus::Graphics &g, const std::vector<Gdiplus::PointF> &bezier, float width, float unit, bool heard, bool silent, bool bright, float lit, COLORREF accent)
{
	const COLORREF text = ::GetSysColor(COLOR_WINDOWTEXT), dim = ::GetSysColor(COLOR_GRAYTEXT);
	const COLORREF calm = silent ? ::GetSysColor(COLOR_BTNSHADOW) : heard ? accent : Blend(dim, text, 80), glow = heard ? accent : text;
	const auto count = static_cast<INT>(bezier.size());
	for(int ring = 3; ring > 0 && lit > 0.02f; ring--)
	{
		Gdiplus::Pen halo(GdipColor(glow, static_cast<int>(lit * 48)), width + unit * 2.6f * ring);
		g.DrawBeziers(&halo, bezier.data(), count);
	}
	Gdiplus::Pen pen(GdipColor(bright ? text : Blend(calm, RGB(255, 255, 255), static_cast<int>(lit * 150))), bright ? width + unit : width);
	g.DrawBeziers(&pen, bezier.data(), count);
}

inline void PaintPort(Gdiplus::Graphics &g, Gdiplus::PointF at, float size, float unit, bool wired, bool bright, COLORREF color)
{
	const COLORREF back = ::GetSysColor(COLOR_WINDOW), text = ::GetSysColor(COLOR_WINDOWTEXT);
	const float radius = bright ? size * 1.4f : size;
	Gdiplus::SolidBrush fill(GdipColor(bright ? text : wired ? color : back));
	Gdiplus::Pen ring(GdipColor(bright ? text : color), unit * 1.2f);
	g.FillEllipse(&fill, at.X - radius, at.Y - radius, radius * 2, radius * 2);
	g.DrawEllipse(&ring, at.X - radius, at.Y - radius, radius * 2, radius * 2);
}

struct Node
{
	int number = 1;
	Gdiplus::PointF at;  // середина
	float width = 0.0f, height = 0.0f, port = 0.0f, lock = 0.0f, unit = 1.0f;
	int textHeight = 13;
	bool placed = true, heard = false, silent = false, muted = false, selected = false, locked = false;
	bool showLock = false, hotLock = false;  // замок под мышью
	bool inputWired = false, outputWired = false, hotInput = false, hotOutput = false;
	float activity = 0;
	float level = 0.0f;  // длина полоски громкости, 0…1
	CString ratio, loudness;
	FMEnvelopeShape::Picture envelope;
};

// Узел целиком. wave рисует форму волны: (g, x, y, ширина, высота, цвет, толщина).
template<typename DrawWave>
void PaintNode(CDC &dc, Gdiplus::Graphics &g, const Node &node, COLORREF accent, const DrawWave &wave)
{
	const COLORREF back = ::GetSysColor(COLOR_WINDOW), text = ::GetSysColor(COLOR_WINDOWTEXT), dim = ::GetSysColor(COLOR_GRAYTEXT);
	const float unit = node.unit, reach = node.port, level = std::max(2.0f, unit * 2);
	const bool details = node.width >= node.textHeight * 5.4f, twoLines = node.height >= node.textHeight * 2.1f;
	const bool heard = node.heard, dull = node.muted || node.silent || !node.placed;
	const COLORREF color = dull ? Blend(back, dim, 170) : heard ? accent : Blend(dim, text, 100);
	const Gdiplus::RectF box(node.at.X - node.width / 2, node.at.Y - node.height / 2, node.width, node.height);
	const float round = std::min(unit * 8.0f, box.Height * 0.5f), lit = Light(node.activity);
	const auto rounded = [](Gdiplus::GraphicsPath &path, const Gdiplus::RectF &r, float size)
	{
		path.AddArc(r.X, r.Y, size, size, 180.0f, 90.0f);
		path.AddArc(r.GetRight() - size, r.Y, size, size, 270.0f, 90.0f);
		path.AddArc(r.GetRight() - size, r.GetBottom() - size, size, size, 0.0f, 90.0f);
		path.AddArc(r.X, r.GetBottom() - size, size, size, 90.0f, 90.0f);
		path.CloseFigure();
	};
	const COLORREF glow = heard ? accent : text;
	for(int ring = 4; ring > 0 && lit > 0.02f; ring--)
	{
		const float grow = unit * 1.8f * ring;
		Gdiplus::RectF around = box;
		around.Inflate(grow, grow);
		Gdiplus::GraphicsPath halo;
		rounded(halo, around, round + grow * 2);
		Gdiplus::SolidBrush haloBrush(GdipColor(glow, static_cast<int>(lit * 42)));
		g.FillPath(&haloBrush, &halo);
	}
	Gdiplus::GraphicsPath shape;
	rounded(shape, box, round);
	Gdiplus::SolidBrush fill(GdipColor(Blend(back, heard && !dull ? accent : text, dull ? 10 : (heard ? 60 : 30) + static_cast<int>(lit * (heard ? 110 : 80)))));
	g.FillPath(&fill, &shape);
	if(twoLines)
	{
		// Огибающая — подложкой во весь узел; пройденная часть ярче.
		const float left = box.X + round / 2 + reach, width = box.Width - round - reach * 2, top = box.Y + unit * 3, height = box.Height - level - unit * 5;
		std::array<Gdiplus::PointF, 6> points;
		for(size_t i = 0; i < 5; i++)
			points[i] = Gdiplus::PointF(left + width * node.envelope.x[i], top + height * node.envelope.y[i]);
		points[5] = Gdiplus::PointF(points[4].X, top + height);
		Gdiplus::SolidBrush under(GdipColor(color, dull ? 14 : 30));
		g.FillPolygon(&under, points.data(), 6);
		Gdiplus::Pen curve(GdipColor(color, dull ? 35 : 75), unit);
		curve.SetLineJoin(Gdiplus::LineJoinRound);
		g.DrawLines(&curve, points.data(), 5);
		if(node.envelope.now >= 0.0f && !dull)
		{
			const float at = left + width * node.envelope.now;
			const auto state = g.Save();
			g.SetClip(Gdiplus::RectF(left, top - unit, at - left, height + unit * 2), Gdiplus::CombineModeIntersect);
			Gdiplus::SolidBrush passed(GdipColor(Blend(color, RGB(255, 255, 255), 90), 45));
			g.FillPolygon(&passed, points.data(), 6);
			g.Restore(state);
			Gdiplus::Pen line(GdipColor(text, 120), unit);
			g.DrawLine(&line, at, top, at, top + height);
		}
	}
	Gdiplus::Pen border(GdipColor(node.selected ? text : color), node.selected ? unit * 2.0f : unit * 1.2f);
	if(!node.placed)
		border.SetDashStyle(Gdiplus::DashStyleDash);
	g.DrawPath(&border, &shape);
	const float waveWidth = box.Width * (details ? 0.22f : 0.36f);
	wave(g, box.X + box.Width * (details ? 0.25f : 0.48f), node.at.Y, waveWidth, std::min(box.Height * 0.26f, waveWidth * 0.5f), color, unit * 1.2f);
	// Громкость оператора — полоской у нижнего края.
	const float length = (box.Width - round) * node.level;
	Gdiplus::SolidBrush bar(GdipColor(color, dull ? 120 : 190));
	g.FillRectangle(&bar, box.X + round / 2, box.GetBottom() - level - unit, length, level);
	if(node.activity)
	{
		// Поверх неё — насколько он громок сейчас.
		Gdiplus::SolidBrush now(GdipColor(Blend(color, RGB(255, 255, 255), 170)));
		g.FillRectangle(&now, box.X + round / 2, box.GetBottom() - level - unit, std::min(length, (box.Width - round) * node.activity / 255.0f), level);
	}
	PaintPort(g, Gdiplus::PointF(box.X, node.at.Y), reach, unit, node.inputWired, node.hotInput, color);
	PaintPort(g, Gdiplus::PointF(box.GetRight(), node.at.Y), reach, unit, node.outputWired, node.hotOutput, color);
	// Надписи — сразу за своим оператором, чтобы верхний закрывал нижнего.
	g.Flush(Gdiplus::FlushIntentionSync);
	const int left = static_cast<int>(box.X), right = static_cast<int>(box.GetRight() - reach - unit * 2), top = static_cast<int>(box.Y), bottom = static_cast<int>(box.GetBottom());
	CString number;
	number.Format(_T("%d"), node.number);
	dc.SetTextColor(dull ? dim : heard ? accent : text);
	dc.DrawText(number, CRect(left, top, left + static_cast<int>(box.Width * (details ? 0.27f : 0.48f)), bottom), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	if(details)
	{
		CRect line(left + static_cast<int>(box.Width * 0.48f), top, right, twoLines ? (top + bottom) / 2 : bottom);
		dc.DrawText(node.ratio, line, DT_RIGHT | (twoLines ? DT_BOTTOM : DT_VCENTER) | DT_SINGLELINE | DT_NOPREFIX);
		if(twoLines)
		{
			line.OffsetRect(0, line.Height());
			dc.SetTextColor(dull ? dim : Blend(dim, text, 130));
			dc.DrawText(node.loudness, line, DT_RIGHT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
		}
	}
	if(node.muted)
	{
		Gdiplus::Pen cross(GdipColor(RGB(220, 80, 80)), unit * 1.6f);
		g.DrawLine(&cross, box.X + round / 2, box.GetBottom() - round / 4, box.GetRight() - round / 2, box.Y + round / 4);
	}
	if(node.locked || node.showLock)
	{
		// Замок — на верхнем крае.
		const Gdiplus::PointF at(node.at.X, box.Y);
		const float size = node.lock;
		const COLORREF metal = node.locked ? RGB(232, 172, 60) : node.hotLock ? text : dim;
		Gdiplus::SolidBrush base(GdipColor(back)), body(GdipColor(metal));
		Gdiplus::Pen edge(GdipColor(metal), unit), shackle(GdipColor(metal), unit * 1.3f);
		g.FillEllipse(&base, at.X - size, at.Y - size, size * 2, size * 2);
		g.DrawEllipse(&edge, at.X - size, at.Y - size, size * 2, size * 2);
		g.FillRectangle(&body, at.X - size * 0.42f, at.Y - size * 0.08f, size * 0.84f, size * 0.6f);
		// Открытый замок — дужка поднята и сдвинута.
		g.DrawArc(&shackle, at.X - size * (node.locked ? 0.28f : 0.02f), at.Y - size * 0.6f, size * 0.56f, size * 0.9f, 180.0f, 180.0f);
	}
}

// Что получится, если отпустить копируемый оператор: подпись у мыши, получатель обведён.
inline void PaintCopy(CDC &dc, const CRect &field, CPoint mouse, int textHeight, float unit, COLORREF accent, bool swap, int from, int to, const CRect &target)
{
	if(to >= 0)
	{
		CRect box = target;
		const int grow = static_cast<int>(unit * 4);
		box.InflateRect(grow, grow);
		for(int i = 0; i < std::max(2, static_cast<int>(unit * 2)); i++, box.DeflateRect(1, 1))
			dc.Draw3dRect(box, accent, accent);
	}
	CString label;
	if(to >= 0)
		label.Format(swap ? _T("Swap %d and %d") : _T("Copy %d to %d"), from + 1, to + 1);
	else
		label.Format(swap ? _T("Swap %d with...") : _T("Copy %d to..."), from + 1);
	const CSize size = dc.GetTextExtent(label);
	CRect tag(CPoint(mouse.x + textHeight, mouse.y + textHeight), CSize(size.cx + textHeight, size.cy + 4));
	tag.OffsetRect(std::min<LONG>(0, field.right - 2 - tag.right), std::min<LONG>(0, field.bottom - 2 - tag.bottom));
	dc.FillSolidRect(tag, Blend(::GetSysColor(COLOR_WINDOW), accent, 70));
	dc.Draw3dRect(tag, accent, accent);
	dc.SetBkMode(TRANSPARENT);
	dc.SetTextColor(::GetSysColor(COLOR_WINDOWTEXT));
	dc.DrawText(label, tag, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

}  // namespace FMNodes

OPENMPT_NAMESPACE_END
