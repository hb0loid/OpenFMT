/*
 * PatternFont.h
 * -------------
 * Purpose: Code for creating pattern font bitmaps
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "PatternFontLayout.h"

OPENMPT_NAMESPACE_BEGIN

class PatternFont
{
public:
	static const PATTERNFONT *currentFont;

	static void UpdateFont(HWND hwnd);
	static void DeleteFontData();

	// Запасные знаки для встроенного шрифта (строчные буквы и символы, которых
	// в нём нет). Ячейка знака c: x = c * fallbackCellWidth + fallbackPad.
	static const MODPLUGDIB *fallbackDib;
	static int fallbackCellWidth, fallbackPad;
};

OPENMPT_NAMESPACE_END