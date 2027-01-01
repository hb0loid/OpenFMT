/*
 * TempoDetect.h
 * -------------
 * Purpose: Finds the tempo of a recording and where its beats fall.
 * Authors: OpenFMT contributors
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <cstddef>
#include <functional>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

struct ModSample;

struct DetectedTempo
{
	double bpm = 0;       // 0 — ритма не слышно
	double offset = 0;    // первая доля, секунды от начала записи
	double strength = 0;  // насколько доли громче всего остального
};

// read отдаёт отсчёт записи: все каналы вместе, -1…1
DetectedTempo DetectTempo(size_t length, double rate, const std::function<float(size_t)> &read);

// Начала ударов внутри записи, по возрастанию. sensitivity: 1 — только громкие, 2 — обычные, 3 — и тихие.
std::vector<size_t> FindHits(size_t length, double rate, const std::function<float(size_t)> &read, int sensitivity);

// Отсчёты сэмпла для обеих: с места from, при reverse — задом наперёд. Сэмпл должен жить дольше.
std::function<float(size_t)> SampleReader(const ModSample &sample, size_t from = 0, bool reverse = false);

OPENMPT_NAMESPACE_END
