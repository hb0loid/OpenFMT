/*
 * RubberBand.h
 * ------------
 * Purpose: Offline time stretching that keeps levels and tones even.
 * Notes  : Rubber Band Library, https://breakfastquay.com/rubberband/ (include/rubberband)
 * Authors: OpenFMT contributors
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "Nanowarp.h"

OPENMPT_NAMESPACE_BEGIN

namespace RubberBandStretch
{

// То же, что Nanowarp::Stretch: та же карта, те же чтение и запись.
bool Stretch(int channels, uint32 sampleRate, const std::vector<Nanowarp::Point> &map, const Nanowarp::Reader &read, const Nanowarp::Writer &write, std::atomic<float> &progress, const std::atomic<bool> &abort);

}  // namespace RubberBandStretch

OPENMPT_NAMESPACE_END
