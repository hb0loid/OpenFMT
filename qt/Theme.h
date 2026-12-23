/*
 * Theme.h
 * -------
 * Назначение: тёмное оформление с цветами трекера (mptrack/DarkUI.cpp, ColorSchemes.h).
 */

#pragma once

#include <QColor>

class QApplication;

namespace Theme
{
	inline constexpr QRgb Surface = 0xFF202226, Canvas = 0xFF15171A, Raised = 0xFF2F3238, Border = 0xFF44484F;
	inline constexpr QRgb Text = 0xFFC8CCD2, Muted = 0xFF767C86, Selection = 0xFF2E4C69;
	inline constexpr QRgb Track = 0xFF32363C, Thumb = 0xFF506278, Handle = 0xFF8FA9C8, HandleHot = 0xFFB4C8E0;
	inline constexpr QRgb ButtonHot = 0xFF2D3036, ButtonBorder = 0xFF32353C;
	// Осциллограф: фон и волна сэмпла из схемы по умолчанию.
	inline constexpr QRgb ScopeBack = 0xFF0C0E16, ScopeWave = 0xFF60E870, ScopeLabel = 0xFF9098A8;
	// Шапка канала в паттерне (mptrack/PatternGpu.cpp).
	inline constexpr QRgb PatternScopeBack = 0xFF12141C, PatternScopeWave = 0xFF60E890, PatternScopeQuiet = 0xFF384C42;
	inline constexpr QRgb PatternLabel = 0xFF96A2B0, PatternLabelShadow = 0xFF080A10;

	void Apply(QApplication &app);
}  // namespace Theme
