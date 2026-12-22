/*
 * RubberBand.cpp
 * --------------
 * Purpose: Offline time stretching that keeps levels and tones even.
 * Notes  : Builds and calls Rubber Band Library, https://breakfastquay.com/rubberband/
 *          Copyright 2007-2024 Particular Programs Ltd., GNU GPL version 2 or any later version.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "RubberBand.h"

#include <cmath>
#include <map>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4702 4723 4756)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#endif
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#include "../include/rubberband/single/RubberBandSingle.cpp"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif


OPENMPT_NAMESPACE_BEGIN

namespace RubberBandStretch
{

namespace
{

struct Silent : RubberBand::RubberBandStretcher::Logger
{
	void log(const char *) override { }
	void log(const char *, double) override { }
	void log(const char *, double, double) override { }
};

}  // namespace


bool Stretch(int channels, uint32 sampleRate, const std::vector<Nanowarp::Point> &map, const Nanowarp::Reader &read, const Nanowarp::Writer &write, std::atomic<float> &progress, const std::atomic<bool> &abort)
{
	using Engine = RubberBand::RubberBandStretcher;
	constexpr int Block = 2048;
	const int64 length = std::llround(map.back().in), total = std::llround(map.back().out);
	if(length < 1 || total < 1)
		return false;

	Engine engine(sampleRate, channels, std::make_shared<Silent>(), Engine::OptionProcessOffline | Engine::OptionEngineFiner | Engine::OptionChannelsTogether | Engine::OptionThreadingNever, static_cast<double>(total) / length, 1.0);
	engine.setExpectedInputDuration(static_cast<size_t>(length));
	engine.setMaxProcessSize(Block);
	if(map.size() > 2)
	{
		std::map<size_t, size_t> frames;
		for(size_t i = 1; i + 1 < map.size(); i++)
			frames[static_cast<size_t>(std::llround(map[i].in))] = static_cast<size_t>(std::llround(map[i].out));
		engine.setKeyFrameMap(frames);
	}

	std::vector<std::vector<float>> in(channels, std::vector<float>(Block)), out(channels, std::vector<float>(Block));
	std::vector<float *> inPtr, outPtr;
	for(int c = 0; c < channels; c++)
	{
		inPtr.push_back(in[c].data());
		outPtr.push_back(out[c].data());
	}
	std::vector<float> mixed(static_cast<size_t>(Block) * channels);
	int64 written = 0;
	const auto pass = [&](bool study)
	{
		for(int64 at = 0; at < length; at += Block)
		{
			if(abort)
				return false;
			const int count = static_cast<int>(std::min<int64>(Block, length - at));
			const bool last = at + count >= length;
			for(int c = 0; c < channels; c++)
				read(c, at, count, in[c].data());
			if(study)
			{
				engine.study(inPtr.data(), count, last);
				continue;
			}
			engine.process(inPtr.data(), count, last);
			while(engine.available() > 0)
			{
				const int got = static_cast<int>(engine.retrieve(outPtr.data(), std::min(engine.available(), Block)));
				if(got <= 0)
					break;
				const int use = static_cast<int>(std::min<int64>(got, total - written));
				for(int i = 0; i < use; i++)
					for(int c = 0; c < channels; c++)
						mixed[static_cast<size_t>(i) * channels + c] = out[c][i];
				if(use > 0)
					write(mixed.data(), use);
				written += use;
			}
			progress = static_cast<float>(at + count) / length;
		}
		return true;
	};
	if(!pass(true) || !pass(false))
		return false;
	std::fill(mixed.begin(), mixed.end(), 0.0f);
	while(written < total)
	{
		const int count = static_cast<int>(std::min<int64>(Block, total - written));
		write(mixed.data(), count);
		written += count;
	}
	return true;
}

}  // namespace RubberBandStretch

OPENMPT_NAMESPACE_END
