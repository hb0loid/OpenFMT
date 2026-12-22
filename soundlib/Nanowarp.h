/*
 * Nanowarp.h
 * ----------
 * Purpose: Offline time stretching that keeps transients sharp.
 * Notes  : C++ port of nanowarp, https://github.com/neputevshina/nanowarp (commit 78b19ed)
 *          Copyright 2025-2027 neputevshina, licensed under the Apache License, Version 2.0.
 *          See Nanowarp.cpp for the list of changes.
 * Authors: OpenFMT contributors
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <atomic>
#include <functional>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace Nanowarp
{

// Отсчёт записи in звучит на отсчёте результата out; между точками скорость постоянна.
struct Point
{
	double in = 0, out = 0;

	bool operator==(const Point &o) const { return in == o.in && out == o.out; }
};

// Отсчёты записи [from, from + count) одного канала; за краями записи — нули.
using Reader = std::function<void(int channel, int64 from, int count, float *out)>;
// Очередной кусок результата, каналы вперемежку.
using Writer = std::function<void(const float *data, int frames)>;

// map начинается с {0, 0}, кончается концом записи и растёт по обеим осям.
// false — прервано через abort.
bool Stretch(int channels, uint32 sampleRate, const std::vector<Point> &map, const Reader &read, const Writer &write, std::atomic<float> &progress, const std::atomic<bool> &abort);

}  // namespace Nanowarp

OPENMPT_NAMESPACE_END
