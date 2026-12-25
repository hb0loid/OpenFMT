/*
 * theme.h
 * -------
 * Purpose: Colours and shapes of the controls drawn by the layer. Both themes come from the system colours the program reports.
 * Authors: OpenFMT
 */

#pragma once

#include "qs.h"

namespace qs
{

struct Palette
{
	bool dark = false;
	QColor face, field, text, muted, border, selection, selectionText;
	QColor button, buttonHot, buttonDown, buttonBorder;
	QColor accent, accentHot, track, tick, link, tip, tipText, menu, menuText, page, group;
	QColor off, offBorder, arrow, arrowOff;  // выключенные элементы и стрелки
};

const Palette &Colors();

// Текст. Флаги — как у DrawText (DT_LEFT, DT_CENTER, DT_VCENTER, DT_WORDBREAK, DT_END_ELLIPSIS, DT_NOPREFIX…)
void DrawLabel(QPainter &p, const QRect &rect, const std::wstring &text, UINT flags, const QColor &color);
// Где кончается следующий неделимый кусок строки (с пробелами перед ним): слово, а в японском и китайском — знак
size_t NextWord(const wchar_t *text, size_t at, size_t end);
size_t NextWord(const char16_t *text, size_t at, size_t end);
QSize LabelSize(HFONT font, const std::wstring &text, UINT flags, int width = 0);
bool ShowCues();            // подчёркивать буквы и рамку фокуса
void SetCues(bool show);

// Формы
void FillPanel(QPainter &p, const QRect &rect, const QColor &fill, const QColor &border, int radius = 2, int corners = 15);  // углы: 1 — слева сверху и дальше по часовой, 2, 4, 8
int FreeCorners(const Win &win);  // какие углы рамки не прижаты к соседнему полю
void PaintButtonFace(QPainter &p, const QRect &rect, bool enabled, bool hot, bool pressed, bool strong);
void PaintCheckMark(QPainter &p, const QRect &box, int state, bool radio, bool enabled, bool hot);
void PaintChevron(QPainter &p, const QRect &rect, int direction, const QColor &color, int size = 0);  // 0 вниз, 1 вверх, 2 влево, 3 вправо
void PaintFocus(QPainter &p, const QRect &rect);
int CheckBoxSize();

void InstallStyle();

}  // namespace qs
