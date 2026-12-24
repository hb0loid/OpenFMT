/*
 * SmoothWave.h
 * ------------
 * Purpose: Waves with smooth edges in the new shell
 * Notes  : The old shell keeps drawing them with GDI lines.
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace SmoothWave
{
#ifdef OPENFMT_QT
inline constexpr bool Available = true;
#else
inline constexpr bool Available = false;
#endif

// Верх и низ волны в каждом столбце. Высоты дробные: середина строки y — это y + 0,5
using Edges = std::vector<float>;

inline void Add(Edges &edges, float a, float b)
{
	edges.push_back(a < b ? a : b);
	edges.push_back(a < b ? b : a);
}

// Столбцы, начиная с x, соединяются между собой. Без цвета берётся перо контекста
inline void Draw([[maybe_unused]] HDC dc, [[maybe_unused]] int x, [[maybe_unused]] const Edges &edges, [[maybe_unused]] float thickness, [[maybe_unused]] COLORREF color = CLR_DEFAULT)
{
#ifdef OPENFMT_QT
	QS_DrawWave(dc, x, edges.data(), static_cast<int>(edges.size() / 2), thickness, color);
#endif
}

// Ломаная через точки: x и y подряд, целые числа — середины точек экрана
inline void DrawCurve([[maybe_unused]] HDC dc, [[maybe_unused]] const std::vector<float> &points, [[maybe_unused]] float thickness, [[maybe_unused]] COLORREF color)
{
#ifdef OPENFMT_QT
	QS_DrawCurve(dc, points.data(), static_cast<int>(points.size() / 2), thickness, color);
#endif
}

}  // namespace SmoothWave

OPENMPT_NAMESPACE_END
