/*
 * Vst3Effect.h
 * Windows x64 VST 3 effect hosting.
 */

#pragma once

#include "PluginManager.h"

#if defined(OPENFMT_ENABLE_VST3_HOST) && defined(MODPLUG_TRACKER) && defined(MPT_WITH_VST) && defined(_M_X64)
#define OPENFMT_WITH_VST3
#endif

#ifdef OPENFMT_WITH_VST3
OPENMPT_NAMESPACE_BEGIN

bool RunVst3ScanCommand();
std::vector<VSTPluginLib> ScanVst3Effects(const mpt::PathString &path, bool fromCache);
mpt::PathString ResolveVst3Binary(const mpt::PathString &path);

OPENMPT_NAMESPACE_END
#endif
