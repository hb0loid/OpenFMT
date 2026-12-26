/*
 * events.h
 * --------
 * Purpose: Plugins for Linux have no message loop of their own: they ask the host to tell them when something has arrived
 *          (their connection to the X server, mostly) or when some time has passed.
 * Authors: OpenFMT
 */

#pragma once

#include <functional>

namespace qs
{

void Init();  // создаёт приложение Qt, если его ещё нет (shell/qt/queue.cpp)

enum FileEvents : unsigned { FileRead = 1, FileWrite = 2, FileError = 4 };

// Только из главного потока. Номер всегда больше нуля; прекратить можно и изнутри самого вызова.
int WatchFile(int file, unsigned events, std::function<void(unsigned)> call);
int StartRepeating(int milliseconds, std::function<void()> call);
void StopWatching(int id);

// Окна плагинов, которые появятся внутри этого, надо показывать самим (embed.cpp)
void WatchEmbedded(unsigned long window);

// Заголовок окна рисует рабочий стол; тёмный он даёт тем, кто попросил
void DarkTitle(unsigned long window, bool dark);

}  // namespace qs
