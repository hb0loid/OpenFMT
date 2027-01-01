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

#include <QtCore/QPointer>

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
	cls.cursor = cursor ? cursor : QS_LoadCursor(nullptr, IDC_ARROW);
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
// Вопросы к дереву от чтения с экрана: сколько детей у раскрытого узла lParam, ребёнок номер wParam, место узла среди соседей
inline constexpr UINT TreeAmount = TV_FIRST + 0xF0, TreeChild = TV_FIRST + 0xF1, TreePlace = TV_FIRST + 0xF2;

std::wstring AskTip(HWND from, HWND target, UINT_PTR id, UINT flags = 0, LPARAM data = 0);  // текст, который подсказка спросила бы у программы
void DrawByOwner(const Win &win, QPainter &p, const QRect &rect, DRAWITEMSTRUCT &item);

// Список строк с прокруткой: общая часть списка, раскрывающегося списка и таблицы
void SetScroll(Win &win, int bar, int high, int page, int pos);
int ScrollBy(const Win &win, int bar, WPARAM wParam, int line, int page);   // новое место по WM_VSCROLL/WM_HSCROLL
int WheelRows(Win &win, WPARAM wParam, int perNotch);

// Плавная прокрутка: запоминает, что видно, а после сдвига картинка доезжает до нового места.
// Только на колесо, клавиши и полосы прокрутки — пока идёт их InputScope.
struct InputScope
{
	InputScope();
	~InputScope();
};
class Glide
{
public:
	Glide(Win &win, const QRect &part);
	Glide(QWidget *target, const std::function<QImage()> &picture, const QRect &part, bool force);
	// Точка p нового содержимого стояла в p * scale + (x, y)
	void Go(double scaleX, double scaleY, double x, double y);
	void Go(int x, int y) { Go(1, 1, x, y); }

private:
	QPointer<QWidget> widget;
	QRect area;
	QImage before;
};
QImage PictureOf(Win &win);
bool IsMoving(const QWidget *widget);
QRect MovingArea(const QWidget *widget);
const QImage &MovingPicture(Win &win, bool changed);
void ShowMoving(QPainter &p, const QWidget *widget, const QImage &now);  // поверх обычной картинки
void StopMoving(const QWidget *widget);
bool WheelMayChange(bool focused);   // вправе ли колесо менять значение, на которое наведена мышь

void RegisterButtons();
void RegisterEdits();
void RegisterLists();
void RegisterViews();
void RegisterBars();
void RegisterTips();
void RegisterMdi();

}  // namespace qs
