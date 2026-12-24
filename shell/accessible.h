/*
 * accessible.h
 * ------------
 * Purpose: The question of the window layer to a window of the tracker: what should a screen reader say about it.
 * Notes  : Sent as WM_GETOBJECT with an object number of our own, wParam points to AccessibleText.
 * Authors: OpenFMT
 */

#pragma once

#include <windows.h>
#include <oleauto.h>

struct AccessibleText
{
	BSTR name = nullptr, value = nullptr, description = nullptr;  // освобождает тот, кто спросил
};
inline constexpr LPARAM OBJID_OPENFMT_TEXT = 0x4F464D54;
