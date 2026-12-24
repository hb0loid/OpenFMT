/*
 * controls.h
 * ----------
 * Purpose: What the controls of the layer share.
 * Authors: OpenFMT
 */

#pragma once

#include "qs.h"
#include "theme.h"
#include "widgets.h"

#include <commctrl.h>

namespace qs
{

LRESULT CALLBACK ControlProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);

template <typename T>
void AddControl(const wchar_t *name, UINT style = CS_DBLCLKS, HCURSOR cursor = nullptr)
{
	Class cls;
	cls.name = name;
	cls.style = style | CS_GLOBALCLASS;
	cls.proc = ControlProc;
	cls.cursor = cursor ? cursor : ::LoadCursorW(nullptr, IDC_ARROW);
	cls.control = [](Win &win) -> std::unique_ptr<Control> { return std::make_unique<T>(win); };
	AddClass(cls);
}

// Цвета, которые программа назначила элементу (WM_CTLCOLOR…)
struct GivenColors
{
	QColor text, back;
	bool fill = false;       // фон закрашивается; пустая кисть оставляет то, что под элементом
};
GivenColors AskColors(const Win &win, UINT message);

bool Hot(const Win &win);          // указатель над элементом
LRESULT SendText(const std::wstring &text, WPARAM size, LPARAM buffer);
bool PrefixMatch(const std::wstring &text, const std::wstring &prefix);
void DrawByOwner(const Win &win, QPainter &p, const QRect &rect, DRAWITEMSTRUCT &item);

// Список строк с прокруткой: общая часть списка, раскрывающегося списка и таблицы
void SetScroll(Win &win, int bar, int high, int page, int pos);
int ScrollBy(const Win &win, int bar, WPARAM wParam, int line, int page);   // новое место по WM_VSCROLL/WM_HSCROLL
int WheelRows(Win &win, WPARAM wParam, int perNotch);

void RegisterButtons();
void RegisterEdits();
void RegisterLists();
void RegisterViews();
void RegisterBars();
void RegisterTips();
void RegisterMdi();

}  // namespace qs
