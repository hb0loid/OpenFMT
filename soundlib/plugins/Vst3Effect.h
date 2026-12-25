/*
 * Vst3Effect.h
 * VST 3 effect hosting for x64.
 */

#pragma once

#include "PluginManager.h"

#if defined(OPENFMT_ENABLE_VST3_HOST) && defined(MODPLUG_TRACKER) && defined(MPT_WITH_VST) && (defined(_M_X64) || defined(__x86_64__))
#define OPENFMT_WITH_VST3
#endif

#ifdef OPENFMT_WITH_VST3
OPENMPT_NAMESPACE_BEGIN

mpt::PathString ResolveVst3Binary(const mpt::PathString &path);

OPENMPT_NAMESPACE_END
#endif
