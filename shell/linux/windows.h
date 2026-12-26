/*
 * windows.h
 * ---------
 * Purpose: The declarations of Wine, with what does not fit a program that is not run by Wine replaced.
 * Authors: OpenFMT
 */

#pragma once

#include <cfloat>

#include_next <windows.h>
#include <shlwapi.h>
#include "tchar.h"

// У Wine это чтение блока потока Windows, которого здесь нет
#undef GetLastError
#undef SetLastError
#undef GetCurrentProcess
#undef GetCurrentProcessId
#undef GetCurrentThread
#undef GetCurrentThreadId
#undef GetProcessHeap
extern "C"
{
DWORD WINAPI GetLastError(void);
void WINAPI SetLastError(DWORD error);
HANDLE WINAPI GetCurrentProcess(void);
DWORD WINAPI GetCurrentProcessId(void);
HANDLE WINAPI GetCurrentThread(void);
DWORD WINAPI GetCurrentThreadId(void);
HANDLE WINAPI GetProcessHeap(void);
}

#ifndef GW_ENABLEDPOPUP
#define GW_ENABLEDPOPUP 6
#endif
#ifndef ENDSESSION_CLOSEAPP
#define ENDSESSION_CLOSEAPP 1
#endif
#ifndef TTF_PARSELINKS
#define TTF_PARSELINKS 0x1000
#endif
#ifndef GR_GDIOBJECTS
#define GR_GDIOBJECTS 0
#define GR_USEROBJECTS 1
#endif
#ifndef CCHILDREN_TITLEBAR
#define CCHILDREN_TITLEBAR 5
#endif
typedef struct
{
	DWORD cbSize;
	RECT rcTitleBar;
	DWORD rgstate[CCHILDREN_TITLEBAR + 1];
	RECT rgrect[CCHILDREN_TITLEBAR + 1];
} TITLEBARINFOEX;
#ifndef LVCDI_GROUP
#define LVCDI_GROUP 1
#endif

// В заголовках Wine 9 этих имён ещё нет, в Wine 10 они — значения перечисления
#include <dwmapi.h>
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#define DWMWA_CAPTION_COLOR 35
#define DWMWA_TEXT_COLOR 36
