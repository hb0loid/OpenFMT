/*
 * keyboard.h
 * ----------
 * Purpose: Keys of Linux under the numbers that Windows gives them.
 * Authors: OpenFMT
 */

#pragma once

#include <QtGui/QKeyEvent>

unsigned KeyCodeOf(const QKeyEvent &event);    // VK_…
unsigned ScanCodeOf(const QKeyEvent &event);   // код места на клавиатуре, у дополнительных клавиш + 0x100
void NoteKey(const QKeyEvent &event);          // для GetKeyState
