/*
 * wine.h
 * ------
 * Purpose: Plugins for Windows: their hosts run in Wine and are connected with the tracker by a relay (pluginBridge/RelayPacket.h).
 * Authors: OpenFMT
 */

#pragma once

#include <windows.h>

#include <string>
#include <vector>

// Плагин для Windows: файл, который начинается с заголовка её программ
bool IsWindowsBinary(const std::wstring &path);

// Как этот файл называется внутри Wine
std::wstring WinePath(const std::wstring &path);

// Программа для Windows из папки трекера; пусто, если её там нет
std::wstring FindWindowsHost(const wchar_t *name);

bool HasWine();

// Запускает программу в том же окружении Wine, где лежит плагин. Процесса потом можно ждать, как любого другого.
HANDLE RunInWine(const std::wstring &program, const std::vector<std::wstring> &arguments, const std::wstring &plugin);

// Сообщение окну программы, запущенной RunInWine. Пока она отвечает, выполняются и её сообщения нашим окнам.
LRESULT SendToWine(HANDLE process, HWND window, UINT message, WPARAM wParam, LPARAM lParam);

// Окно Wine становится частью нашего (embed.cpp)
void EmbedWineWindow(HWND outer, unsigned long window);
