#pragma once
#include "mfc.h"

// Строка дерева, которую программа описывает сама: номер, имя, цвет, пометка справа. Рисует её оболочка.
inline constexpr UINT TreeSetLook = TV_FIRST + 0xF3;     // wParam: спрашивать ли программу о виде строк
inline constexpr UINT TreeAskLook = 0U - 0x3E01U;        // извещение; ответ не 0 — вид задан

struct TREEROWLOOK
{
	NMHDR hdr;
	HTREEITEM item;
	wchar_t number[24], name[300], tag[40];
	COLORREF color;    // цветной квадратик вместо значка, CLR_INVALID — без него
	int image;         // -1 — без значка
	bool title;        // песня: выделена полосой
	bool rule;         // черта сверху
	bool current;      // идёт сейчас или выбрана для ввода
	bool playing;
	bool dim;
	bool quiet;        // выбор дерева на этой строке не показывать
};
