/*
 * EffectViews.h
 * -------------
 * Purpose: Knob groups and graphs for the built-in effects that do not describe themselves
 *          (DirectX Media Objects, DigiBooster, SymMOD and SNES echoes).
 * Notes  : Only the plugins' public interface is used. Echoes and reverbs are drawn from
 *          the response of a fresh copy of the effect with the same knob values.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "../../soundlib/plugins/EffectView.h"
#include <memory>

OPENMPT_NAMESPACE_BEGIN

// Вид для встроенного эффекта или nullptr, если окна с графиком у него нет.
std::unique_ptr<EffectView> MakeEffectView(IMixPlugin &plugin);

OPENMPT_NAMESPACE_END
