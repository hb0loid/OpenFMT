/*
 * Fastmix.cpp
 * -----------
 * Purpose: Mixer core for rendering samples, mixing plugins, etc...
 * Notes  : If this is Fastmix.cpp, where is Slowmix.cpp? :)
 * Authors: Olivier Lapicque
 *          OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


// FIXME:
// - Playing samples backwards should reverse interpolation LUTs for interpolation modes
//   with more than two taps since they're not symmetric. We might need separate LUTs
//   because otherwise we will add tons of branches.
// - Loop wraparound works pretty well in general, but not at the start of bidi samples.
// - The loop lookahead stuff might still fail for samples with backward loops.

#include "stdafx.h"
#include "Sndfile.h"
#include "ChannelScopes.h"
#include "MixerLoops.h"
#include "MixFuncTable.h"
#include "plugins/PlugInterface.h"
#include <cfloat>  // For FLT_EPSILON
#include <algorithm>


OPENMPT_NAMESPACE_BEGIN


/////////////////////////////////////////////////////////////////////////

struct MixLoopState
{
	const int8 * samplePointer = nullptr;
	const int8 * lookaheadPointer = nullptr;
	SmpLength lookaheadStart = 0;
	uint32 maxSamples = 0;
	const uint8 ITPingPongDiff;
	const bool precisePingPongLoops;

	MixLoopState(const CSoundFile &sndFile, const ModChannel &chn)
		: ITPingPongDiff{sndFile.m_playBehaviour[kITPingPongMode] ? uint8(1) : uint8(0)}
		, precisePingPongLoops{!sndFile.m_playBehaviour[kImprecisePingPongLoops]}
	{
		if(chn.pCurrentSample == nullptr)
			return;

		UpdateLookaheadPointers(chn);

		// For platforms that have no fast 64-bit division, precompute this constant
		// as it won't change during the invocation of CreateStereoMix.
		SamplePosition increment = chn.increment;
		if(increment.IsNegative())
			increment.Negate();
		maxSamples = 16384u / (increment.GetUInt() + 1u);
		if(maxSamples < 2)
			maxSamples = 2;
	}

	// Calculate offset of loop wrap-around buffer for this sample.
	void UpdateLookaheadPointers(const ModChannel &chn)
	{
		samplePointer = static_cast<const int8 *>(chn.pCurrentSample);
		lookaheadPointer = nullptr;
		if(!samplePointer)
			return;
		if(chn.nLoopEnd < InterpolationLookaheadBufferSize)
			lookaheadStart = chn.nLoopStart;
		else
			lookaheadStart = std::max(chn.nLoopStart, chn.nLoopEnd - InterpolationLookaheadBufferSize);
		// We only need to apply the loop wrap-around logic if the sample is actually looping.
		// As we round rather than truncate with No Interpolation, we also need the wrap-around logic for samples that are not interpolated.
		if(chn.dwFlags[CHN_LOOP])
		{
			const bool inSustainLoop = chn.InSustainLoop() && chn.nLoopStart == chn.pModSample->nSustainStart && chn.nLoopEnd == chn.pModSample->nSustainEnd;

			// Do not enable wraparound magic if we're previewing a custom loop!
			if(inSustainLoop || (chn.nLoopStart == chn.pModSample->nLoopStart && chn.nLoopEnd == chn.pModSample->nLoopEnd))
			{
				SmpLength lookaheadOffset = 3 * InterpolationLookaheadBufferSize + chn.pModSample->nLength - chn.nLoopEnd;
				if(inSustainLoop)
				{
					lookaheadOffset += 4 * InterpolationLookaheadBufferSize;
				}
				lookaheadPointer = samplePointer + lookaheadOffset * chn.pModSample->GetBytesPerSample();
			}
		}
	}

	// Returns the buffer length required to render a certain amount of samples, based on the channel's playback speed.
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE static uint32 DistanceToBufferLength(SamplePosition from, SamplePosition to, SamplePosition inc)
	{
		if(from < to)
			return static_cast<uint32>((to - from - SamplePosition(1)) / inc) + 1;
		else
			return 1;
	}

	// Check how many samples can be rendered without encountering loop or sample end, and also update loop position / direction
	MPT_ATTR_ALWAYSINLINE MPT_INLINE_FORCE uint32 GetSampleCount(ModChannel &chn, uint32 nSamples) const
	{
		const int32 nLoopStart = chn.dwFlags[CHN_LOOP] ? chn.nLoopStart : 0;
		SamplePosition nInc = chn.increment;

		if(nSamples <= 0 || nInc.IsZero() || !chn.nLength || !samplePointer)
			return 0;

		// Part 1: Making sure the play position is valid, and if necessary, invert the play direction in case we reached a loop boundary of a ping-pong loop.
		chn.pCurrentSample = samplePointer;

		// Under zero ?
		if (chn.position.GetInt() < nLoopStart)
		{
			if (nInc.IsNegative())
			{
				// Invert loop direction for bidi loops
				chn.position = SamplePosition(nLoopStart + nLoopStart, 0) - chn.position;
				if ((chn.position.GetInt() < nLoopStart) || (chn.position.GetUInt() >= (nLoopStart + chn.nLength) / 2))
				{
					chn.position.Set(nLoopStart, 0);
				}
				if(chn.dwFlags[CHN_PINGPONGLOOP])
				{
					chn.dwFlags.reset(CHN_PINGPONGFLAG); // go forward
					nInc.Negate();
					chn.increment = nInc;
				} else
				{
					chn.position.SetInt(chn.nLength - 1);
				}
				if(!chn.dwFlags[CHN_LOOP] || chn.position.GetUInt() >= chn.nLength)
				{
					chn.position.Set(chn.nLength);
					return 0;
				}
			} else
			{
				// We probably didn't hit the loop end yet (first loop), so we do nothing
				if (chn.position.GetInt() < 0) chn.position.SetInt(0);
			}
		} else if (chn.position.GetUInt() >= chn.nLength)
		{
			// Past the end
			if(!chn.dwFlags[CHN_LOOP])
				return 0; // not looping -> stop this channel
			if(chn.dwFlags[CHN_PINGPONGLOOP])
			{
				// Invert loop
				if (nInc.IsPositive())
				{
					nInc.Negate();
					chn.increment = nInc;
				}
				chn.dwFlags.set(CHN_PINGPONGFLAG);

				// Adjust loop position
				if(precisePingPongLoops)
				{
					// More accurate loop end overshoot calculation.
					// Test cases: BidiPrecision.it, BidiPrecision.xm
					const auto overshoot = chn.position - SamplePosition(chn.nLength, 0);
					const auto loopLength = chn.nLoopEnd - chn.nLoopStart - ITPingPongDiff;
					if(overshoot.GetUInt() < loopLength)
						chn.position = SamplePosition(chn.nLength - ITPingPongDiff, 0) - overshoot;
					else
						chn.position = SamplePosition(chn.nLoopStart, 0);
				} else
				{
					SamplePosition invFract = chn.position.GetInvertedFract();
					chn.position = SamplePosition(chn.nLength - (chn.position.GetInt() - chn.nLength) - invFract.GetInt(), invFract.GetFract());
					if(chn.position.GetUInt() <= chn.nLoopStart || chn.position.GetUInt() >= chn.nLength)
					{
						// Impulse Tracker's software mixer would put a -2 (instead of -1) in the following line (doesn't happen on a GUS)
						chn.position.SetInt(chn.nLength - std::min(chn.nLength, static_cast<SmpLength>(ITPingPongDiff + 1)));
					}
				}
			} else
			{
				if (nInc.IsNegative()) // This is a bug
				{
					nInc.Negate();
					chn.increment = nInc;
				}
				// Restart at loop start
				chn.position += SamplePosition(nLoopStart - chn.nLength, 0);
				MPT_ASSERT(chn.position.GetInt() >= nLoopStart);
				// Interpolate correctly after wrapping around
				chn.dwFlags.set(CHN_WRAPPED_LOOP);
			}
		}

		// Part 2: Compute how many samples we can render until we reach the end of sample / loop boundary / etc.

		SamplePosition nPos = chn.position;
		const SmpLength nPosInt = nPos.GetUInt();
		if(nPos.GetInt() < nLoopStart)
		{
			// too big increment, and/or too small loop length
			if(nPos.IsNegative() || nInc.IsNegative())
				return 0;
		} else
		{
			// Not testing for equality since we might be going backwards from the very end of the sample
			if(nPosInt > chn.nLength)
				return 0;
			// If going forwards and we're preceisely at the end, there's no point in going further
			if(nPosInt == chn.nLength && nInc.IsPositive())
				return 0;
		}
		uint32 nSmpCount = nSamples;
		SamplePosition nInv = nInc;
		if (nInc.IsNegative())
		{
			nInv.Negate();
		}
		LimitMax(nSamples, maxSamples);
		SamplePosition incSamples = nInc * (nSamples - 1);
		int32 nPosDest = (nPos + incSamples).GetInt();

		const bool isAtLoopStart = (nPosInt >= chn.nLoopStart && nPosInt < chn.nLoopStart + InterpolationLookaheadBufferSize);
		if(!isAtLoopStart)
		{
			chn.dwFlags.reset(CHN_WRAPPED_LOOP);
		}

		// Loop wrap-around magic.
		bool checkDest = true;
		if(lookaheadPointer != nullptr)
		{
			if(nPosInt >= lookaheadStart)
			{
				// We are close to the loop end
				if(nInc.IsNegative())
				{
					// Going backward -> only go up to start of lookahead area
					nSmpCount = DistanceToBufferLength(SamplePosition(lookaheadStart, 0), nPos, nInv);
					chn.pCurrentSample = lookaheadPointer;
				} else if(nPosInt <= chn.nLoopEnd)
				{
					// Going forward, approaching loop end -> only go up to end of loop
					nSmpCount = DistanceToBufferLength(nPos, SamplePosition(chn.nLoopEnd, 0), nInv);
					chn.pCurrentSample = lookaheadPointer;
				} else
				{
					// We are already past the end of the loop
					nSmpCount = DistanceToBufferLength(nPos, SamplePosition(chn.nLength, 0), nInv);
				}
				checkDest = false;
			} else if(chn.dwFlags[CHN_WRAPPED_LOOP] && isAtLoopStart)
			{
				// We just restarted the loop, so interpolate correctly after wrapping around
				nSmpCount = DistanceToBufferLength(nPos, SamplePosition(nLoopStart + InterpolationLookaheadBufferSize, 0), nInv);
				chn.pCurrentSample = lookaheadPointer + (chn.nLoopEnd - nLoopStart) * chn.pModSample->GetBytesPerSample();
				checkDest = false;
			} else if(nInc.IsPositive() && static_cast<SmpLength>(nPosDest) >= lookaheadStart && nSmpCount > 1)
			{
				// We shouldn't read that far if we're not using the pre-computed wrap-around buffer.
				nSmpCount = DistanceToBufferLength(nPos, SamplePosition(lookaheadStart, 0), nInv);
				checkDest = false;
			}
		}

		if(checkDest)
		{
			// Fix up sample count if target position is invalid
			if (nInc.IsNegative())
			{
				if (nPosDest < nLoopStart)
				{
					nSmpCount = DistanceToBufferLength(SamplePosition(nLoopStart, 0), nPos, nInv);
				}
			} else
			{
				if (nPosDest >= (int32)chn.nLength)
				{
					nSmpCount = DistanceToBufferLength(nPos, SamplePosition(chn.nLength, 0), nInv);
				}
			}
		}

		Limit(nSmpCount, uint32(1u), nSamples);

#ifdef MPT_BUILD_DEBUG
		{
			SmpLength posDest = (nPos + nInc * (nSmpCount - 1)).GetUInt();
			MPT_MAYBE_CONSTANT_IF(posDest < 0 || posDest > chn.nLength)
			{
				// We computed an invalid delta!
				MPT_ASSERT_NOTREACHED();
				return 0;
			}
		}
#endif

		return nSmpCount;
	}
};


CSoundFile::VoiceTaps CSoundFile::GetVoiceTaps(const ModChannel &chn, CHANNELINDEX channel, const mixsample_t *dest) const
{
	const CHANNELINDEX pattern = SourceChannel(channel);
	return GetPatternTaps(pattern, chn.pModInstrument, chn.pModSample, dest);
}


CSoundFile::VoiceTaps CSoundFile::GetPatternTaps(CHANNELINDEX pattern, const ModInstrument *instrument, const ModSample *sample, const mixsample_t *dest) const
{
	VoiceTaps taps;
	// Голос, выбранный и по инструменту, и по сэмплу, слышен один раз.
	for(const PLUGINDEX slot : m_voiceSidechains)
	{
		if(taps.numVoiceSidechains == taps.voiceSidechains.size())
			break;
		const auto &plug = m_MixPlugins[slot];
		const bool heard = (instrument && std::any_of(plug.sidechainInstruments.begin(), plug.sidechainInstruments.end(), [&](INSTRUMENTINDEX ins) { return ins && ins <= GetNumInstruments() && Instruments[ins] == instrument; }))
			|| (sample && std::any_of(plug.sidechainSamples.begin(), plug.sidechainSamples.end(), [&](SAMPLEINDEX smp) { return smp && smp <= GetNumSamples() && &Samples[smp] == sample; }));
		if(heard)
			taps.voiceSidechains[taps.numVoiceSidechains++] = slot;
	}
	if(pattern >= GetNumChannels())
		return taps;
	taps.sidechain = m_sidechainHeads[pattern];
	for(size_t i = 0; i < m_activeSendCount; i++)
	{
		const auto bus = m_activeSendBuses[i];
		const auto &tap = m_sendTaps[bus];
		if(!tap.buffer || tap.buffer == dest)
			continue;
		const int channelLevel = ChnSettings[pattern].sendLevels[bus];
		const int instrumentLevel = instrument ? instrument->sendLevels[bus] : 0;
		taps.levels[i] = static_cast<uint8>(std::min(channelLevel + instrumentLevel + (sample ? sample->SendLevel(bus) : 0), 100));
		taps.hasSend |= taps.levels[i] != 0;
	}
	return taps;
}


void CSoundFile::BeginSends(int count)
{
	m_chipSendsUsed = 0;
	m_mixTapsActive = false;
	if(!m_loadedPlugins)
		return;
	m_activeSendCount = 0;
	m_sidechainHeads.fill(PLUGINDEX_INVALID);
	m_voiceSidechains.clear();
	for(size_t bus = 0; bus < GetNumSendBuses(); bus++)
	{
		const PLUGINDEX slot = m_sendPlugins[bus];
		if(slot == 0 || slot > MAX_MIXPLUGINS)
			continue;
		IMixPlugin *plugin = m_MixPlugins[slot - 1].pMixPlugin;
		if(!plugin || !plugin->m_MixState.pMixBuffer)
			continue;
		m_sendTaps[bus] = {plugin->m_MixState.pMixBuffer, plugin};
		m_activeSendBuses[m_activeSendCount++] = static_cast<uint8>(bus);
		m_mixTapsActive = true;
	}
	for(PLUGINDEX slot = 0; slot < MAX_MIXPLUGINS; slot++)
	{
		auto &plug = m_MixPlugins[slot];
		if(!plug.HasSidechain() || !plug.pMixPlugin)
			continue;
		mixsample_t *buffer = plug.pMixPlugin->GetSidechainBuffer();
		if(!buffer)
			continue;
		std::fill_n(buffer, count * 2, mixsample_t{});
		m_sidechainTaps[slot] = {{buffer, plug.pMixPlugin}, PLUGINDEX_INVALID};
		if(plug.HasVoiceSidechain())
		{
			m_voiceSidechains.push_back(slot);
			m_mixTapsActive = true;
			continue;
		}
		if(plug.sidechainSource > GetNumChannels())
			continue;
		auto &head = m_sidechainHeads[plug.sidechainSource - 1];
		m_sidechainTaps[slot] = {{buffer, plug.pMixPlugin}, head};
		head = slot;
		m_mixTapsActive = true;
	}
}


void CSoundFile::WriteMixTaps(const VoiceTaps &taps, const mixsample_t *mixed, const mixsample_t *before, int count)
{
	const auto add = [&](MixTap tap, float level, bool sidechain)
	{
		bool any = false;
		for(int i = 0; i < count * 2; i++)
		{
			const mixsample_t sample = before ? mixed[i] - before[i] : mixed[i];
			if(sample == 0)
				continue;
			tap.buffer[i] += sidechain ? sample : static_cast<mixsample_t>(sample * level);
			any = true;
		}
		if(any)
			tap.plugin->ResetSilence();
	};
	for(size_t i = 0; i < m_activeSendCount; i++)
	{
		if(!taps.levels[i])
			continue;
		const MixTap tap = m_sendTaps[m_activeSendBuses[i]];
		auto &state = tap.plugin->m_MixState;
		if(!(state.dwFlags & SNDMIXPLUGINSTATE::psfMixReady))
		{
			StereoFill(tap.buffer, count, state.nVolDecayR, state.nVolDecayL);
			state.dwFlags |= SNDMIXPLUGINSTATE::psfMixReady;
		}
		add(tap, taps.levels[i] / 100.0f, false);
	}
	for(PLUGINDEX slot = taps.sidechain; slot != PLUGINDEX_INVALID; slot = m_sidechainTaps[slot].next)
		add(m_sidechainTaps[slot], 1.0f, true);
	for(uint8 i = 0; i < taps.numVoiceSidechains; i++)
		add(m_sidechainTaps[taps.voiceSidechains[i]], 1.0f, true);
}


void CSoundFile::FinishChipSends(int count)
{
	for(size_t i = 0; i < m_chipSendsUsed; i++)
	{
		const ChipSend &send = m_chipSends[i];
		WriteMixTaps(send.taps, send.buffer.data(), nullptr, count);
		for(int s = 0; s < count * 2; s++)
			send.dest[s] += send.buffer[s];
	}
	m_chipSendsUsed = 0;
}


// Render count * number of channels samples
// Голоса чипов идут туда же, куда шёл бы сэмпл канала: во вход плагина
// канала или инструмента. Без плагинов — nullptr, всё в общий буфер.
const ChipRoute *CSoundFile::PrepareChipRoute(int count)
{
	if(!m_loadedPlugins)
		return nullptr;
	m_chipRoute.main = MixSoundBuffer;
	m_chipSendsUsed = 0;
	bool any = false;
	for(CHANNELINDEX c = 0; c < MAX_CHANNELS; c++)
	{
		m_chipRoute.channel[c] = nullptr;
		const ModChannel &chn = m_PlayState.Chn[c];
		if(!chn.dwFlags[CHN_ADLIB])
			continue;
		int32 *dest = nullptr;
		const PLUGINDEX plugin = GetMixPlugin(chn, c);
		if(plugin >= 1 && plugin <= MAX_MIXPLUGINS && m_MixPlugins[plugin - 1].pMixPlugin != nullptr)
		{
			SNDMIXPLUGINSTATE &mixState = m_MixPlugins[plugin - 1].pMixPlugin->m_MixState;
			if(mixState.pMixBuffer)
			{
				if(!(mixState.dwFlags & SNDMIXPLUGINSTATE::psfMixReady))
				{
					StereoFill(mixState.pMixBuffer, count, mixState.nVolDecayR, mixState.nVolDecayL);
					mixState.dwFlags |= SNDMIXPLUGINSTATE::psfMixReady;
				}
				dest = mixState.pMixBuffer;
			}
		}
		// Посыл: голос сначала в свой буфер, после чипов он делится (FinishChipSends).
		if(const VoiceTaps taps = m_mixTapsActive ? GetVoiceTaps(chn, c, dest) : VoiceTaps{}; taps)
		{
			if(m_chipSendsUsed == m_chipSends.size())
				m_chipSends.emplace_back();
			ChipSend &send = m_chipSends[m_chipSendsUsed++];
			send.buffer.assign(count * 2, 0);
			send.dest = dest ? dest : MixSoundBuffer;
			send.taps = taps;
			dest = send.buffer.data();
		}
		if(dest == nullptr)
			continue;
		m_chipRoute.channel[c] = dest;
		any = true;
	}
	return any ? &m_chipRoute : nullptr;
}


void CSoundFile::CreateStereoMix(int count)
{
	if(!count)
		return;

	// Resetting sound buffer
	StereoFill(MixSoundBuffer, count, m_dryROfsVol, m_dryLOfsVol);
	if(m_MixerSettings.gnChannels > 2)
		StereoFill(MixRearBuffer, count, m_surroundROfsVol, m_surroundLOfsVol);

	// Channels that are actually mixed and not skipped (because they are paused or muted)
	CHANNELINDEX numChannelsMixed = 0;

	for(uint32 nChn = 0; nChn < m_nMixChannels; nChn++)
	{
		if(MixChannel(count, m_PlayState.Chn[m_PlayState.ChnMix[nChn]], m_PlayState.ChnMix[nChn], numChannelsMixed < m_MixerSettings.m_nMaxMixChannels))
			numChannelsMixed++;
	}
	m_nMixStat = std::max(m_nMixStat, numChannelsMixed);
}


std::pair<mixsample_t *, mixsample_t *> CSoundFile::GetChannelOffsets(const ModChannel &chn, CHANNELINDEX channel)
{
	mixsample_t *pOfsR = &m_dryROfsVol;
	mixsample_t *pOfsL = &m_dryLOfsVol;
#ifndef NO_REVERB
	if(((m_MixerSettings.DSPMask & SNDDSP_REVERB) && !chn.dwFlags[CHN_NOREVERB]) || chn.dwFlags[CHN_REVERB])
	{
		pOfsR = &m_RvbROfsVol;
		pOfsL = &m_RvbLOfsVol;
	}
#endif
	if(chn.dwFlags[CHN_SURROUND] && m_MixerSettings.gnChannels > 2)
	{
		pOfsR = &m_surroundROfsVol;
		pOfsL = &m_surroundLOfsVol;
	}
	// Look for plugins associated with this implicit tracker channel.
	const PLUGINDEX mixPlugin = GetMixPlugin(chn, channel);
	if((mixPlugin > 0) && (mixPlugin <= MAX_MIXPLUGINS) && m_MixPlugins[mixPlugin - 1].pMixPlugin != nullptr)
	{
		// Render into plugin buffer instead of global buffer
		SNDMIXPLUGINSTATE &mixState = m_MixPlugins[mixPlugin - 1].pMixPlugin->m_MixState;
		if(mixState.pMixBuffer)
		{
			pOfsR = &mixState.nVolDecayR;
			pOfsL = &mixState.nVolDecayL;
		}
	}
	return std::make_pair(pOfsL, pOfsR);
}


bool CSoundFile::MixChannel(int count, ModChannel &chn, CHANNELINDEX channel, bool doMix)
{
	if(chn.pCurrentSample || chn.nLOfs || chn.nROfs)
	{
		auto [pOfsL, pOfsR] = GetChannelOffsets(chn, channel);

		uint32 functionNdx = MixFuncTable::ResamplingModeToMixFlags(static_cast<ResamplingMode>(chn.resamplingMode));
		if(chn.dwFlags[CHN_16BIT]) functionNdx |= MixFuncTable::ndx16Bit;
		if(chn.dwFlags[CHN_STEREO]) functionNdx |= MixFuncTable::ndxStereo;
#ifndef NO_FILTER
		if(chn.dwFlags[CHN_FILTER]) functionNdx |= MixFuncTable::ndxFilter;
#endif

		mixsample_t *pbuffer = MixSoundBuffer;
#ifndef NO_REVERB
		if(((m_MixerSettings.DSPMask & SNDDSP_REVERB) && !chn.dwFlags[CHN_NOREVERB]) || chn.dwFlags[CHN_REVERB])
		{
			m_Reverb.TouchReverbSendBuffer(ReverbSendBuffer, m_RvbROfsVol, m_RvbLOfsVol, count);
			pbuffer = ReverbSendBuffer;
		}
#endif
		if(chn.dwFlags[CHN_SURROUND] && m_MixerSettings.gnChannels > 2)
		{
			pbuffer = MixRearBuffer;
		}

		// Look for plugins associated with this implicit tracker channel.
		const PLUGINDEX mixPlugin = GetMixPlugin(chn, channel);
		if((mixPlugin > 0) && (mixPlugin <= MAX_MIXPLUGINS) && m_MixPlugins[mixPlugin - 1].pMixPlugin != nullptr)
		{
			// Render into plugin buffer instead of global buffer
			SNDMIXPLUGINSTATE &mixState = m_MixPlugins[mixPlugin - 1].pMixPlugin->m_MixState;
			if (mixState.pMixBuffer)
			{
				pbuffer = mixState.pMixBuffer;
				if (!(mixState.dwFlags & SNDMIXPLUGINSTATE::psfMixReady))
				{
					StereoFill(pbuffer, count, *pOfsR, *pOfsL);
					mixState.dwFlags |= SNDMIXPLUGINSTATE::psfMixReady;
				}
			}
		}

		// Осциллограф канала: его вклад — разница буфера до и после того,
		// как канал в него смешан. Звук этим не затрагивается: смотрим, а не
		// перенаправляем. Снимок делается здесь, когда буфер уже выбран и
		// подготовлен; разницу считает деструктор на любом выходе.
		struct ScopeTap
		{
			ChannelScopes *scopes = nullptr;
			const mixsample_t *buffer = nullptr;
			CHANNELINDEX channel = 0;
			uint16 track = 0;
			int count = 0;
			std::array<mixsample_t, MIXBUFFERSIZE * 2> before;
			~ScopeTap()
			{
				if(!scopes)
					return;
				if(!track)
					scopes->Touch(channel);
				const double scale = std::is_floating_point<mixsample_t>::value ? 1.0 : 1.0 / 134217728.0;
				for(int i = 0; i < count; i++)
				{
					const double left = static_cast<double>(buffer[2 * i] - before[2 * i]), right = static_cast<double>(buffer[2 * i + 1] - before[2 * i + 1]);
					if(track)
						scopes->AddTrack(track, i, static_cast<float>(left * scale), static_cast<float>(right * scale));
					else if(left != 0 || right != 0)
						scopes->Add(channel, i, static_cast<float>(left * scale), static_cast<float>(right * scale));
				}
			}
		} scopeTap;
		if(m_channelScopes != nullptr && m_channelScopes->IsEnabled() && count <= MIXBUFFERSIZE)
		{
			scopeTap.scopes = m_channelScopes;
			scopeTap.buffer = pbuffer;
			scopeTap.channel = chn.nMasterChn ? static_cast<CHANNELINDEX>(chn.nMasterChn - 1) : channel;
			// Каналы паттернов таймлайна на осциллографах каналов песни не видны.
			if(!m_timelineChannels.empty() && scopeTap.channel >= GetNumChannels())
				scopeTap.channel = CHANNELINDEX_INVALID;
			scopeTap.track = m_channelScopes->TrackOf(channel);
			scopeTap.count = count;
			std::copy(pbuffer, pbuffer + count * 2, scopeTap.before.begin());
		}

		// Capture this voice before the insert chain by subtracting the prior mix.
		struct SendTap
		{
			CSoundFile &song;
			VoiceTaps taps;
			mixsample_t *buffer;
			int count;
			std::array<mixsample_t, MIXBUFFERSIZE * 2> before;
			SendTap(CSoundFile &song, VoiceTaps taps, mixsample_t *buffer, int count)
				: song(song), taps(taps), buffer(buffer), count(count)
			{
				if(taps)
					std::copy_n(buffer, count * 2, before.data());
			}
			~SendTap()
			{
				if(taps)
					song.WriteMixTaps(taps, buffer, before.data(), count);
			}
		} sendTap{*this, m_mixTapsActive && count <= MIXBUFFERSIZE ? GetVoiceTaps(chn, channel, pbuffer) : VoiceTaps{}, pbuffer, count};

		if(chn.isPaused)
		{
			EndChannelOfs(chn, pbuffer, count);
			*pOfsR += chn.nROfs;
			*pOfsL += chn.nLOfs;
			chn.nROfs = chn.nLOfs = 0;
			return false;
		}

		int nsamples = count;
		if(chn.timelineDelay)
		{
			// Сегмент таймлайна начинается не с начала тика.
			const int wait = static_cast<int>(std::min(chn.timelineDelay, static_cast<uint32>(count)));
			EndChannelOfs(chn, pbuffer, wait);
			chn.timelineDelay -= wait;
			if(chn.timelineStop != uint32_max)
				chn.timelineStop -= std::min(chn.timelineStop, static_cast<uint32>(wait));
			pbuffer += wait * 2;
			nsamples -= wait;
			if(!nsamples)
				return false;
		}

		MixLoopState mixLoopState(*this, chn);

		////////////////////////////////////////////////////
		bool addToMix = false;
		// Keep mixing this sample until the buffer is filled.
		do
		{
			uint32 nrampsamples = nsamples;
			int32 nSmpCount;
			if(!chn.timelineStop)
			{
				// Конец сегмента таймлайна: дальше звук только затихает.
				chn.timelineStop = uint32_max;
				chn.newLeftVol = chn.newRightVol = 0;
				chn.dwFlags.set(CHN_VOLUMERAMP);
				ProcessRamping(chn);
			}
			nrampsamples = std::min(nrampsamples, chn.timelineStop);
			if(chn.nRampLength > 0)
			{
				if (nrampsamples > chn.nRampLength) nrampsamples = chn.nRampLength;
			}

			if((nSmpCount = mixLoopState.GetSampleCount(chn, nrampsamples)) <= 0)
			{
				// Stopping the channel
				chn.pCurrentSample = nullptr;
				chn.nLength = 0;
				chn.position.Set(0);
				chn.nRampLength = 0;
				EndChannelOfs(chn, pbuffer, nsamples);
				*pOfsR += chn.nROfs;
				*pOfsL += chn.nLOfs;
				chn.nROfs = chn.nLOfs = 0;
				chn.dwFlags.reset(CHN_PINGPONGFLAG);
				break;
			}

			// Should we mix this channel?
			if(!doMix                                                   // Too many channels
			   || (!chn.nRampLength && !(chn.leftVol | chn.rightVol)))  // Channel is completely silent
			{
				chn.position += chn.increment * nSmpCount;
				chn.nROfs = chn.nLOfs = 0;
				pbuffer += nSmpCount * 2;
				addToMix = false;
			}
#ifdef MODPLUG_TRACKER
			else if(m_SamplePlayLengths != nullptr)
			{
				// Detecting the longest play time for each sample for optimization
				SmpLength pos = chn.position.GetUInt();
				chn.position += chn.increment * nSmpCount;
				if(!chn.increment.IsNegative())
				{
					pos = chn.position.GetUInt();
				}
				size_t smp = std::distance(static_cast<const ModSample*>(static_cast<std::decay<decltype(Samples)>::type>(Samples)), chn.pModSample);
				if(smp < m_SamplePlayLengths->size())
				{
					(*m_SamplePlayLengths)[smp] = std::max((*m_SamplePlayLengths)[smp], pos);
				}
			}
#endif
			else
			{
				// Do mixing
				mixsample_t *pbufmax = pbuffer + (nSmpCount * 2);
				chn.nROfs = -*(pbufmax - 2);
				chn.nLOfs = -*(pbufmax - 1);

#ifdef MPT_BUILD_DEBUG
				SamplePosition targetpos = chn.position + chn.increment * nSmpCount;
#endif
				MixFuncTable::Functions[functionNdx | (chn.nRampLength ? MixFuncTable::ndxRamp : 0)](chn, m_Resampler, pbuffer, nSmpCount);
#ifdef MPT_BUILD_DEBUG
				MPT_ASSERT(chn.position.GetUInt() == targetpos.GetUInt());
#endif

				chn.nROfs += *(pbufmax - 2);
				chn.nLOfs += *(pbufmax - 1);
				pbuffer = pbufmax;
				addToMix = true;
			}

			nsamples -= nSmpCount;
			if(chn.timelineStop != uint32_max)
				chn.timelineStop -= nSmpCount;
			if (chn.nRampLength)
			{
				if (chn.nRampLength <= static_cast<uint32>(nSmpCount))
				{
					// Ramping is done
					chn.nRampLength = 0;
					chn.leftVol = chn.newLeftVol;
					chn.rightVol = chn.newRightVol;
					chn.rightRamp = chn.leftRamp = 0;
					if(chn.dwFlags[CHN_NOTEFADE] && !chn.nFadeOutVol)
					{
						chn.nLength = 0;
						chn.pCurrentSample = nullptr;
					}
				} else
				{
					chn.nRampLength -= nSmpCount;
				}
			}

			const bool pastLoopEnd = chn.position.GetUInt() >= chn.nLoopEnd && chn.dwFlags[CHN_LOOP];
			const bool pastSampleEnd = chn.position.GetUInt() >= chn.nLength && !chn.dwFlags[CHN_LOOP] && chn.nLength && !chn.nMasterChn;
			const bool doSampleSwap = m_playBehaviour[kMODSampleSwap] && chn.swapSampleIndex && chn.swapSampleIndex <= GetNumSamples() && chn.pModSample != &Samples[chn.swapSampleIndex];
			if((pastLoopEnd || pastSampleEnd) && doSampleSwap)
			{
				// ProTracker compatibility: Instrument changes without a note do not happen instantly, but rather when the sample loop has finished playing.
				// Test case: PTInstrSwap.mod, PTSwapNoLoop.mod
#ifdef MODPLUG_TRACKER
				if(m_SamplePlayLengths != nullptr)
				{
					// Even if the sample was playing at zero volume, we need to retain its full length for correct sample swap timing
					size_t smp = std::distance(static_cast<const ModSample *>(static_cast<std::decay<decltype(Samples)>::type>(Samples)), chn.pModSample);
					if(smp < m_SamplePlayLengths->size())
					{
						(*m_SamplePlayLengths)[smp] = std::max((*m_SamplePlayLengths)[smp], std::min(chn.nLength, chn.position.GetUInt()));
					}
				}
#endif
				const ModSample &smp = Samples[chn.swapSampleIndex];
				chn.pModSample = &smp;
				chn.pCurrentSample = smp.samplev();
				chn.dwFlags = (chn.dwFlags & CHN_CHANNELFLAGS) | smp.uFlags;
				if(smp.uFlags[CHN_LOOP])
					chn.nLength = smp.nLoopEnd;
				else if(!m_playBehaviour[kMODOneShotLoops])
					chn.nLength = smp.nLength;
				else
					chn.nLength = 0; // non-looping sample continue in oneshot mode (i.e. they will most probably just play silence)
				chn.nLoopStart = smp.nLoopStart;
				chn.nLoopEnd = smp.nLoopEnd;
				chn.position.SetInt(chn.nLoopStart);
				chn.swapSampleIndex = 0;
				mixLoopState.UpdateLookaheadPointers(chn);
				if(!chn.pCurrentSample)
					break;
			} else if(pastLoopEnd && !doSampleSwap && m_playBehaviour[kMODOneShotLoops] && chn.nLoopStart == 0)
			{
				// ProTracker "oneshot" loops (if loop start is 0, play the whole sample once and then repeat until loop end)
				chn.position.SetInt(0);
				chn.nLoopEnd = chn.nLength = chn.pModSample->nLoopEnd;
			}
		} while(nsamples > 0);

		// Restore sample pointer in case it got changed through loop wrap-around
		chn.pCurrentSample = mixLoopState.samplePointer;
	
		if(addToMix && mixPlugin > 0 && mixPlugin <= MAX_MIXPLUGINS && m_MixPlugins[mixPlugin - 1].pMixPlugin)
		{
			m_MixPlugins[mixPlugin - 1].pMixPlugin->ResetSilence();
		}
		return addToMix;
	}
	return false;
}


void CSoundFile::ProcessPlugins(uint32 nCount)
{
	// If any sample channels are active or any plugin has some input, possibly suspended master plugins need to be woken up.
	bool masterHasInput = (m_nMixStat > 0);

#ifdef MPT_INTMIXER
	const float IntToFloat = m_PlayConfig.getIntToFloat();
	const float FloatToInt = m_PlayConfig.getFloatToInt();
#endif // MPT_INTMIXER

	const bool positionChanged = HasPositionChanged();
	if(positionChanged || m_timelineOutputsIn <= nCount)
	{
		UpdateTimelineOutputs();
		m_timelineOutputsIn = m_MixerSettings.gdwMixingFreq / 2;
	} else
	{
		m_timelineOutputsIn -= nCount;
	}
	auto *scopes = m_channelScopes && m_channelScopes->IsEnabled() ? m_channelScopes : nullptr;
	std::bitset<MAX_MIXPLUGINS> preparedInstruments;
	for(PLUGINDEX slot = 0; slot < MAX_MIXPLUGINS; slot++)
	{
		auto &plug = m_MixPlugins[slot];
		auto *synth = plug.pMixPlugin;
		if(!synth || !synth->HasRoutedAuxOutputs() || plug.IsBypassed()
			|| (plug.IsAutoSuspendable() && (synth->m_MixState.dwFlags & SNDMIXPLUGINSTATE::psfSilenceBypass)))
			continue;
		if(!synth->IsSongPlaying())
		{
			synth->NotifySongPlaying(true);
			synth->Resume();
		}
		if(positionChanged)
			synth->PositionChanged();
		if(!synth->RenderAuxOutputs(nCount))
			continue;
		preparedInstruments.set(slot);
		for(size_t bus = 0; bus < plug.outputChannels.size(); bus++)
		{
			const CHANNELINDEX destChannel = plug.outputChannels[bus];
			if(!destChannel || destChannel > GetNumChannels())
				continue;
			const CHANNELINDEX channel = destChannel - 1;
			const auto &settings = ChnSettings[channel];
			if(settings.dwFlags[CHN_MUTE] || !settings.nVolume)
				continue;
			const auto [left, right] = synth->GetAuxOutput(bus);
			if(!left || !right)
				continue;
			const float gain = synth->GetMixGain() * (settings.nVolume / 64.0f);
			const float pan = std::min(settings.nPan, uint16(256)) / 128.0f;
			const float gainL = gain * std::min(1.0f, 2.0f - pan);
			const float gainR = gain * std::min(1.0f, pan) * (settings.dwFlags[CHN_SURROUND] ? -1.0f : 1.0f);
			std::array<mixsample_t, MIXBUFFERSIZE * 2> mixed;
			float peakL = 0.0f, peakR = 0.0f;
			for(uint32 i = 0; i < nCount; i++)
			{
				const float l = std::isfinite(left[i]) ? left[i] * gainL : 0.0f;
				const float r = std::isfinite(right[i]) ? right[i] * gainR : 0.0f;
				peakL = std::max(peakL, std::abs(l));
				peakR = std::max(peakR, std::abs(r));
#ifdef MPT_INTMIXER
				mixed[i * 2] = mpt::saturate_round<mixsample_t>(l * FloatToInt);
				mixed[i * 2 + 1] = mpt::saturate_round<mixsample_t>(r * FloatToInt);
#else
				mixed[i * 2] = l;
				mixed[i * 2 + 1] = r;
#endif
				if(scopes)
					scopes->Add(channel, i, l, r);
			}

			auto &voice = m_PlayState.Chn[channel];
			voice.nLeftVU = std::max(voice.nLeftVU, static_cast<uint8>(std::min(1.0f, peakL) * 127));
			voice.nRightVU = std::max(voice.nRightVU, static_cast<uint8>(std::min(1.0f, peakR) * 127));
			mixsample_t *dest = MixSoundBuffer;
			const auto insert = settings.nMixPlugin;
			if(insert > 0 && insert <= MAX_MIXPLUGINS && insert != slot + 1u)
			{
				if(auto *effect = m_MixPlugins[insert - 1].pMixPlugin; effect && effect->m_MixState.pMixBuffer)
				{
					auto &state = effect->m_MixState;
					dest = state.pMixBuffer;
					if(!(state.dwFlags & SNDMIXPLUGINSTATE::psfMixReady))
					{
						StereoFill(dest, nCount, state.nVolDecayR, state.nVolDecayL);
						state.dwFlags |= SNDMIXPLUGINSTATE::psfMixReady;
					}
					state.dwFlags |= SNDMIXPLUGINSTATE::psfHasInput;
					effect->ResetSilence();
				}
			}
			if(m_mixTapsActive)
				WriteMixTaps(GetPatternTaps(channel, nullptr, nullptr, dest), mixed.data(), nullptr, nCount);
			for(uint32 i = 0; i < nCount * 2; i++)
				dest[i] += mixed[i];
		}
	}

	// Setup float inputs from samples and instrument outputs.
	for(PLUGINDEX plug = 0; plug < MAX_MIXPLUGINS; plug++)
	{
		SNDMIXPLUGIN &plugin = m_MixPlugins[plug];
		if(plugin.pMixPlugin != nullptr
			&& plugin.pMixPlugin->m_MixState.pMixBuffer != nullptr
			&& plugin.pMixPlugin->m_mixBuffer.Ok())
		{
			IMixPlugin *mixPlug = plugin.pMixPlugin;
			SNDMIXPLUGINSTATE &state = mixPlug->m_MixState;

			//We should only ever reach this point if the song is playing.
			if (!mixPlug->IsSongPlaying())
			{
				//Plugin doesn't know it is in a song that is playing;
				//we must have added it during playback. Initialise it!
				mixPlug->NotifySongPlaying(true);
				mixPlug->Resume();
			}


			// Setup float input
			float *plugInputL = mixPlug->m_mixBuffer.GetInputBuffer(0);
			float *plugInputR = mixPlug->m_mixBuffer.GetInputBuffer(1);
			if (state.dwFlags & SNDMIXPLUGINSTATE::psfMixReady)
			{
#ifdef MPT_INTMIXER
				StereoMixToFloat(state.pMixBuffer, plugInputL, plugInputR, nCount, IntToFloat);
#else
				DeinterleaveStereo(state.pMixBuffer, plugInputL, plugInputR, nCount);
#endif // MPT_INTMIXER
			} else if (state.nVolDecayR || state.nVolDecayL)
			{
				StereoFill(state.pMixBuffer, nCount, state.nVolDecayR, state.nVolDecayL);
#ifdef MPT_INTMIXER
				StereoMixToFloat(state.pMixBuffer, plugInputL, plugInputR, nCount, IntToFloat);
#else
				DeinterleaveStereo(state.pMixBuffer, plugInputL, plugInputR, nCount);
#endif // MPT_INTMIXER
			} else
			{
				memset(plugInputL, 0, nCount * sizeof(plugInputL[0]));
				memset(plugInputR, 0, nCount * sizeof(plugInputR[0]));
			}
			state.dwFlags &= ~SNDMIXPLUGINSTATE::psfMixReady;
			
			if(!plugin.IsMasterEffect() && !(state.dwFlags & SNDMIXPLUGINSTATE::psfSilenceBypass))
			{
				masterHasInput = true;
			}
		}
	}
	// Convert mix buffer
#ifdef MPT_INTMIXER
	StereoMixToFloat(MixSoundBuffer, MixFloatBuffer[0], MixFloatBuffer[1], nCount, IntToFloat);
#else
	DeinterleaveStereo(MixSoundBuffer, MixFloatBuffer[0], MixFloatBuffer[1], nCount);
#endif // MPT_INTMIXER
	float *pMixL = MixFloatBuffer[0];
	float *pMixR = MixFloatBuffer[1];

	if(m_activeSendCount)
	{
		// A synth has a single audio output mix, so only use strip-level sends when
		// that slot belongs to one tracker instrument. Render it ahead of any returns.
		std::array<const ModInstrument *, MAX_MIXPLUGINS> owners{};
		std::bitset<MAX_MIXPLUGINS> sharedSlots;
		for(INSTRUMENTINDEX i = 1; i <= GetNumInstruments(); i++)
		{
			const auto *instrument = Instruments[i];
			if(!instrument || !instrument->nMixPlug || instrument->nMixPlug > MAX_MIXPLUGINS)
				continue;
			const auto slot = instrument->nMixPlug - 1;
			if(owners[slot])
				sharedSlots.set(slot);
			else
				owners[slot] = instrument;
		}
		for(PLUGINDEX slot = 0; slot < MAX_MIXPLUGINS; slot++)
		{
			const auto *instrument = owners[slot];
			if(!instrument || sharedSlots[slot])
				continue;
			auto &plug = m_MixPlugins[slot];
			auto *synth = plug.pMixPlugin;
			if(!synth || !synth->SupportsInstrumentSend() || !synth->m_mixBuffer.Ok() || plug.IsBypassed()
				|| (plug.IsAutoSuspendable() && (synth->m_MixState.dwFlags & SNDMIXPLUGINSTATE::psfSilenceBypass)))
				continue;

			std::array<float, MIXBUFFERSIZE> left, right;
			bool renderedSend = false;
			for(size_t i = 0; i < m_activeSendCount; i++)
			{
				const auto bus = m_activeSendBuses[i];
				const uint8 level = instrument->sendLevels[bus];
				auto *target = m_sendTaps[bus].plugin;
				if(!level || target == synth || m_sendPlugins[bus] - 1 == plug.GetOutputPlugin() || !target->m_mixBuffer.Ok())
					continue;
				if(!renderedSend)
				{
					std::fill_n(left.data(), nCount, 0.0f);
					std::fill_n(right.data(), nCount, 0.0f);
					if(positionChanged && !preparedInstruments[slot])
						synth->PositionChanged();
					synth->RenderInstrumentSend(left.data(), right.data(), nCount);
					preparedInstruments.set(slot);
					renderedSend = true;
				}
				const float gain = std::min(level, uint8(100)) / 100.0f;
				auto *inL = target->m_mixBuffer.GetInputBuffer(0);
				auto *inR = target->m_mixBuffer.GetInputBuffer(1);
				bool nonzero = false;
				for(uint32 sample = 0; sample < nCount; sample++)
				{
					inL[sample] += left[sample] * gain;
					inR[sample] += right[sample] * gain;
					nonzero |= left[sample] != 0.0f || right[sample] != 0.0f;
				}
				if(nonzero)
				{
					target->m_MixState.dwFlags |= SNDMIXPLUGINSTATE::psfHasInput;
					target->ResetSilence();
				}
			}
		}
	}

	// Process Plugins
	std::array<std::array<float, 2>, MIXBUFFERSIZE> scopeBefore;
	for(PLUGINDEX plug = 0; plug < MAX_MIXPLUGINS; plug++)
	{
		SNDMIXPLUGIN &plugin = m_MixPlugins[plug];
		if (plugin.pMixPlugin != nullptr
			&& plugin.pMixPlugin->m_MixState.pMixBuffer != nullptr
			&& plugin.pMixPlugin->m_mixBuffer.Ok())
		{
			IMixPlugin *pObject = plugin.pMixPlugin;
			if(!plugin.IsMasterEffect() && !plugin.pMixPlugin->ShouldProcessSilence() && !(plugin.pMixPlugin->m_MixState.dwFlags & SNDMIXPLUGINSTATE::psfHasInput))
			{
				// If plugin has no inputs and isn't a master plugin, we shouldn't let it process silence if possible.
				// I have yet to encounter a VST plugin which actually sets this flag.
				bool hasInput = false;
				for(PLUGINDEX inPlug = 0; inPlug < plug; inPlug++)
				{
					if(m_MixPlugins[inPlug].GetOutputPlugin() == plug || TimelineOutput(inPlug) == plug + 1)
					{
						hasInput = true;
						break;
					}
				}
				if(!hasInput)
				{
					continue;
				}
			}

			bool isMasterMix = false;
			float *plugInputL = pObject->m_mixBuffer.GetInputBuffer(0);
			float *plugInputR = pObject->m_mixBuffer.GetInputBuffer(1);

			if (pMixL == plugInputL)
			{
				isMasterMix = true;
				pMixL = MixFloatBuffer[0];
				pMixR = MixFloatBuffer[1];
			}
			SNDMIXPLUGINSTATE &state = plugin.pMixPlugin->m_MixState;
			float *pOutL = pMixL;
			float *pOutR = pMixR;

			if (const PLUGINDEX trackEffect = TimelineOutput(plug); trackEffect || !plugin.IsOutputToMaster())
			{
				PLUGINDEX nOutput = trackEffect ? static_cast<PLUGINDEX>(trackEffect - 1) : plugin.GetOutputPlugin();
				if(nOutput > plug && nOutput < MAX_MIXPLUGINS
					&& m_MixPlugins[nOutput].pMixPlugin != nullptr)
				{
					IMixPlugin *outPlugin = m_MixPlugins[nOutput].pMixPlugin;
					if(!(state.dwFlags & SNDMIXPLUGINSTATE::psfSilenceBypass)) outPlugin->ResetSilence();

					if(outPlugin->m_mixBuffer.Ok())
					{
						pOutL = outPlugin->m_mixBuffer.GetInputBuffer(0);
						pOutR = outPlugin->m_mixBuffer.GetInputBuffer(1);
					}
				}
			}

			/*
			if (plugin.multiRouting) {
				int nOutput=0;
				for (int nOutput=0; nOutput < plugin.nOutputs / 2; nOutput++) {
					destinationPlug = plugin.multiRoutingDestinations[nOutput];
					pOutState = m_MixPlugins[destinationPlug].pMixState;
					pOutputs[2 * nOutput] = plugInputL;
					pOutputs[2 * (nOutput + 1)] = plugInputR;
				}

			}*/

			if (plugin.IsMasterEffect())
			{
				if (!isMasterMix)
				{
					float *pInL = plugInputL;
					float *pInR = plugInputR;
					for (uint32 i=0; i<nCount; i++)
					{
						pInL[i] += pMixL[i];
						pInR[i] += pMixR[i];
						pMixL[i] = 0;
						pMixR[i] = 0;
					}
				}
				pMixL = pOutL;
				pMixR = pOutR;

				if(masterHasInput)
				{
					// Samples or plugins are being rendered, so turn off auto-bypass for this master effect.
					if(plugin.pMixPlugin != nullptr) plugin.pMixPlugin->ResetSilence();
					SNDMIXPLUGIN *chain = &plugin;
					PLUGINDEX out = chain->GetOutputPlugin(), prevOut = plug;
					while(out > prevOut && out < MAX_MIXPLUGINS)
					{
						chain = &m_MixPlugins[out];
						prevOut = out;
						out = chain->GetOutputPlugin();
						if(chain->pMixPlugin)
						{
							chain->pMixPlugin->ResetSilence();
						}
					}
				}
			}

			const uint16 meter = scopes ? m_timelineMeters[plug] : uint16(0);
			if(meter)
				scopes->ResetTrack(meter);
			if(plugin.IsBypassed() || (plugin.IsAutoSuspendable() && (state.dwFlags & SNDMIXPLUGINSTATE::psfSilenceBypass)))
			{
				const float * const pInL = plugInputL;
				const float * const pInR = plugInputR;
				for (uint32 i=0; i<nCount; i++)
				{
					pOutL[i] += pInL[i];
					pOutR[i] += pInR[i];
					if(meter)
						scopes->AddTrack(meter, i, pInL[i], pInR[i]);
				}
			} else
			{
				if(positionChanged && !preparedInstruments[plug])
					pObject->PositionChanged();
				const CHANNELINDEX scopeChannel = scopes && pObject->IsInstrument() ? pObject->GetScopeNoteChannel() : CHANNELINDEX_INVALID;
				if(scopeChannel < GetNumChannels() || meter)
				{
					for(uint32 i = 0; i < nCount; i++)
						scopeBefore[i] = {pOutL[i], pOutR[i]};
				}
				pObject->Process(pOutL, pOutR, nCount);
				if(scopeChannel < GetNumChannels() || meter)
				{
					for(uint32 i = 0; i < nCount; i++)
					{
						const float left = pOutL[i] - scopeBefore[i][0], right = pOutR[i] - scopeBefore[i][1];
						if(!std::isfinite(left) || !std::isfinite(right))
							continue;
						if(scopeChannel < GetNumChannels())
							scopes->Add(scopeChannel, i, left, right);
						scopes->AddTrack(meter, i, left, right);
					}
				}

				state.inputSilenceCount += nCount;
				if(plugin.IsAutoSuspendable() && pObject->GetNumOutputChannels() > 0 && state.inputSilenceCount >= m_MixerSettings.gdwMixingFreq * 4)
				{
					bool isSilent = true;
					for(uint32 i = 0; i < nCount; i++)
					{
						if(pOutL[i] >= FLT_EPSILON || pOutL[i] <= -FLT_EPSILON
							|| pOutR[i] >= FLT_EPSILON || pOutR[i] <= -FLT_EPSILON)
						{
							isSilent = false;
							break;
						}
					}
					if(isSilent)
					{
						state.dwFlags |= SNDMIXPLUGINSTATE::psfSilenceBypass;
					} else
					{
						state.inputSilenceCount = 0;
					}
				}
			}
			state.dwFlags &= ~SNDMIXPLUGINSTATE::psfHasInput;
		}
	}
#ifdef MPT_INTMIXER
	FloatToStereoMix(pMixL, pMixR, MixSoundBuffer, nCount, FloatToInt);
#else
	InterleaveStereo(pMixL, pMixR, MixSoundBuffer, nCount);
#endif // MPT_INTMIXER
}


OPENMPT_NAMESPACE_END
