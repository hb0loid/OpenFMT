/*
 * system.h
 * --------
 * Purpose: What the files of shell/linux share. They define functions of the Windows API that the tracker
 *          and shell/mfc and shell/qt call, as far as those need them. Written from scratch.
 * Authors: OpenFMT
 */

#pragma once

#include <windows.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <objbase.h>
#include "atlstr.h"
#include "tchar.h"

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

int ErrnoOf(DWORD error);      // ошибка Windows → ошибка Linux
DWORD ErrorOf(int number);     // и обратно
BOOL Failed(int number);       // запоминает ошибку, возвращает FALSE

std::string NativePath(const wchar_t *path);   // с обратными чертами или с прямыми
std::wstring &BrowseStart();                    // папка, с которой начинает окно выбора

// Предметы, которых можно ждать. Все под одним замком: их немного, и ждут их редко.
struct Waitable
{
	virtual ~Waitable() = default;
	virtual bool Ready() = 0;                      // под замком
	virtual void Taken() {}                        // под замком: ожидание кончилось
	virtual double Left() { return -1.0; }         // через сколько секунд стоит посмотреть снова; меньше нуля — ничего сам не ждёт
	int users = 1;
};

std::mutex &WaitLock();
std::condition_variable &WaitChanged();
HANDLE MakeHandle(Waitable *object);
Waitable *FromHandle(HANDLE handle);
