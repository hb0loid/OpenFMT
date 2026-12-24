/*
 * NativeWindow.h
 * --------------
 * Purpose: A real window of Windows for calls that leave the program (sound drivers, system dialogs, taskbar).
 * Notes  : В новой оболочке окна программы — не окна Windows; здесь берётся то, внутри которого они лежат.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

OPENMPT_NAMESPACE_BEGIN

inline HWND NativeWindow(HWND window)
{
#ifdef OPENFMT_QT
	return QS_NativeWindow(window);
#else
	return window;
#endif
}

// Настоящее дочернее окно на том же месте: в нём может рисовать чужой код
inline HWND NativeArea(HWND window)
{
#ifdef OPENFMT_QT
	return QS_NativeArea(window);
#else
	return window;
#endif
}

OPENMPT_NAMESPACE_END
