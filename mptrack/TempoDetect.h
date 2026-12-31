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

OPENMPT_NAMESPACE_BEGIN

struct DetectedTempo
{
	double bpm = 0;       // 0 — ритма не слышно
	double offset = 0;    // первая доля, секунды от начала записи
	double strength = 0;  // насколько доли громче всего остального
};

// read отдаёт отсчёт записи: все каналы вместе, -1…1
DetectedTempo DetectTempo(size_t length, double rate, const std::function<float(size_t)> &read);

OPENMPT_NAMESPACE_END
