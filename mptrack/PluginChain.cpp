/*
 * PluginChain.cpp
 * ---------------
 * Purpose: A channel's, instrument's or the master's effects as one ordered list.
 * Notes  : Sound flows only from a lower slot to a higher one, and a master effect
 *          processes everything mixed in lower slots. Hence new effects of a
 *          channel go below the first master effect, and new master effects go
 *          above every other plugin.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "PluginChain.h"
#include "AbstractVstEditor.h"
#include "Moddoc.h"
#include "Reporting.h"
#include "SelectPluginDialog.h"
#include "UpdateHints.h"
#include "../soundlib/AudioCriticalSection.h"
#include "../soundlib/mod_specifications.h"
#include "../soundlib/plugins/PlugInterface.h"

OPENMPT_NAMESPACE_BEGIN

namespace
{

bool Used(const SNDMIXPLUGIN &plug)
{
	return plug.IsValidPlugin() || plug.pMixPlugin != nullptr;
}


PLUGINDEX Start(const CSoundFile &sndFile, ChainTarget target)
{
	PLUGINDEX first = 0;
	if(target.kind == ChainTarget::Channel && target.index < sndFile.GetNumChannels())
		first = sndFile.ChnSettings[target.index].nMixPlugin;
	else if(target.kind == ChainTarget::Instrument && target.index >= 1 && target.index <= sndFile.GetNumInstruments() && sndFile.Instruments[target.index])
		first = sndFile.Instruments[target.index]->nMixPlug;
	else if(target.kind == ChainTarget::Sample && target.index >= 1 && target.index <= sndFile.GetNumSamples())
		first = sndFile.GetSample(static_cast<SAMPLEINDEX>(target.index)).mixPlugin;
	else if(target.kind == ChainTarget::Send && target.index < sndFile.GetNumSendBuses())
		first = sndFile.m_sendPlugins[target.index];
	else if(target.kind == ChainTarget::Track && target.index < sndFile.m_timeline.tracks.size())
		first = sndFile.m_timeline.tracks[target.index].plugin;
	if(first < 1 || first > MAX_MIXPLUGINS)
		return PLUGINDEX_INVALID;
	return first - 1;
}


void SetStart(CSoundFile &sndFile, ChainTarget target, PLUGINDEX slot)
{
	const PLUGINDEX value = (slot < MAX_MIXPLUGINS) ? slot + 1 : 0;
	if(target.kind == ChainTarget::Channel && target.index < sndFile.GetNumChannels())
		sndFile.ChnSettings[target.index].nMixPlugin = value;
	else if(target.kind == ChainTarget::Instrument && target.index >= 1 && target.index <= sndFile.GetNumInstruments() && sndFile.Instruments[target.index])
		sndFile.Instruments[target.index]->nMixPlug = value;
	else if(target.kind == ChainTarget::Sample && target.index >= 1 && target.index <= sndFile.GetNumSamples())
		sndFile.GetSample(static_cast<SAMPLEINDEX>(target.index)).mixPlugin = value;
	else if(target.kind == ChainTarget::Send && target.index < sndFile.GetNumSendBuses())
		sndFile.m_sendPlugins[target.index] = value;
	else if(target.kind == ChainTarget::Track && target.index < Timeline::MaxTracks)
	{
		if(target.index >= sndFile.m_timeline.tracks.size())
			sndFile.m_timeline.tracks.resize(target.index + 1);
		sndFile.m_timeline.tracks[target.index].plugin = value;
	}
}


// Слоты, через которые идёт звук начиная со slot (сам slot тоже).
void Follow(const CSoundFile &sndFile, PLUGINDEX slot, std::vector<PLUGINDEX> &chain, std::vector<bool> *seen = nullptr)
{
	while(slot < MAX_MIXPLUGINS && Used(sndFile.m_MixPlugins[slot]))
	{
		if(seen)
		{
			if((*seen)[slot])
				break;
			(*seen)[slot] = true;
		}
		chain.push_back(slot);
		const PLUGINDEX next = sndFile.m_MixPlugins[slot].GetOutputPlugin();
		if(next == PLUGINDEX_INVALID || next <= slot)
			break;
		slot = next;
	}
}


PLUGINDEX FirstMaster(const CSoundFile &sndFile)
{
	for(PLUGINDEX i = 0; i < MAX_MIXPLUGINS; i++)
	{
		if(Used(sndFile.m_MixPlugins[i]) && sndFile.m_MixPlugins[i].IsMasterEffect())
			return i;
	}
	return MAX_MIXPLUGINS;
}


PLUGINDEX FreeSlot(const CSoundFile &sndFile, PLUGINDEX from, PLUGINDEX to)
{
	for(PLUGINDEX i = from; i < to && i < MAX_MIXPLUGINS; i++)
	{
		const SNDMIXPLUGIN &plug = sndFile.m_MixPlugins[i];
		if(!Used(plug) && plug.Info.szName.empty() && plug.Info.szLibraryName.empty())
			return i;
	}
	return PLUGINDEX_INVALID;
}


// Обмен эффектов двух слотов. Связи остаются на местах: цепочка та же, меняется
// только то, что стоит в её звеньях.
void SwapContents(CSoundFile &sndFile, PLUGINDEX a, PLUGINDEX b)
{
	SNDMIXPLUGIN &pa = sndFile.m_MixPlugins[a], &pb = sndFile.m_MixPlugins[b];
	const auto outA = pa.Info.dwOutputRouting, outB = pb.Info.dwOutputRouting;
	const bool masterA = pa.IsMasterEffect(), masterB = pb.IsMasterEffect();
	std::swap(pa, pb);
	pa.Info.dwOutputRouting = outA;
	pb.Info.dwOutputRouting = outB;
	pa.SetMasterEffect(masterA);
	pb.SetMasterEffect(masterB);
	for(PLUGINDEX slot : {a, b})
	{
		if(IMixPlugin *plugin = sndFile.m_MixPlugins[slot].pMixPlugin; plugin != nullptr)
		{
			plugin->SetSlot(slot);
			if(plugin->GetEditor() != nullptr)
				plugin->GetEditor()->SetTitle();
		}
	}
	auto &mapper = sndFile.GetMIDIMapper();
	mapper.MovePlugin(a, MAX_MIXPLUGINS);
	mapper.MovePlugin(b, a);
	mapper.MovePlugin(MAX_MIXPLUGINS, b);
	sndFile.StopTimelineGraphs();
	sndFile.m_timeline.RemapTargets(&Timeline::Target::IsPlugin, [a, b](uint16 slot) { return static_cast<int>(slot == a ? b : slot == b ? a : slot); });
	// Ноты PC в паттернах указывают на слот: они должны и дальше управлять тем же эффектом.
	if(sndFile.GetModSpecifications().HasNote(NOTE_PC))
	{
		const auto na = static_cast<ModCommand::INSTR>(a + 1), nb = static_cast<ModCommand::INSTR>(b + 1);
		sndFile.Patterns.ForEachModCommand([na, nb](ModCommand &m)
		{
			if(!m.IsInstrPlug())
				return;
			if(m.instr == na)
				m.instr = nb;
			else if(m.instr == nb)
				m.instr = na;
		});
	}
}

}  // namespace


std::vector<PLUGINDEX> PluginChain::Get(const CSoundFile &sndFile, ChainTarget target)
{
	std::vector<PLUGINDEX> chain;
	if(target.kind == ChainTarget::Master)
	{
		std::vector<bool> seen(MAX_MIXPLUGINS, false);
		for(PLUGINDEX i = 0; i < MAX_MIXPLUGINS; i++)
		{
			if(!seen[i] && Used(sndFile.m_MixPlugins[i]) && sndFile.m_MixPlugins[i].IsMasterEffect())
				Follow(sndFile, i, chain, &seen);
		}
	} else
	{
		Follow(sndFile, Start(sndFile, target), chain);
	}
	return chain;
}


int PluginChain::Users(const CSoundFile &sndFile, PLUGINDEX slot)
{
	int users = 0;
	auto contains = [&](ChainTarget target)
	{
		const auto chain = Get(sndFile, target);
		return std::find(chain.begin(), chain.end(), slot) != chain.end();
	};
	for(CHANNELINDEX chn = 0; chn < sndFile.GetNumChannels(); chn++)
		users += contains(ChainTarget::ForChannel(chn)) ? 1 : 0;
	for(INSTRUMENTINDEX ins = 1; ins <= sndFile.GetNumInstruments(); ins++)
		users += contains(ChainTarget::ForInstrument(ins)) ? 1 : 0;
	for(SAMPLEINDEX smp = 1; smp <= sndFile.GetNumSamples(); smp++)
		if(sndFile.GetSample(smp).mixPlugin)
			users += contains(ChainTarget::ForSample(smp)) ? 1 : 0;
	for(uint32 bus = 0; bus < sndFile.GetNumSendBuses(); bus++)
		users += contains(ChainTarget::ForSend(bus)) ? 1 : 0;
	for(uint32 track = 0; track < sndFile.m_timeline.tracks.size(); track++)
		users += contains(ChainTarget::ForTrack(track)) ? 1 : 0;
	return users;
}


void PluginChain::Changed(CModDoc &doc, PLUGINDEX slot)
{
	if(doc.GetSoundFile().GetModSpecifications().supportsPlugins)
		doc.SetModified();
	doc.GetSoundFile().TimelineOutputsChanged();
	doc.UpdateAllViews(nullptr, PluginHint(slot < MAX_MIXPLUGINS ? slot + 1 : 0).Info().Names());
	doc.UpdateAllViews(nullptr, GeneralHint().Channels());
	doc.UpdateAllViews(nullptr, InstrumentHint().Info());
}


bool PluginChain::Append(CModDoc &doc, ChainTarget target, CWnd *parent)
{
	CSoundFile &sndFile = doc.GetSoundFile();
	const auto chain = Get(sndFile, target);
	PLUGINDEX from = 0, to = MAX_MIXPLUGINS;
	if(target.kind == ChainTarget::Master)
	{
		// Мастер-эффект слышит только то, что смешано в слотах ниже него.
		for(PLUGINDEX i = 0; i < MAX_MIXPLUGINS; i++)
		{
			if(Used(sndFile.m_MixPlugins[i]))
				from = i + 1;
		}
	} else
	{
		if(!chain.empty())
			from = chain.back() + 1;
		// Синты дорожки должны стоять раньше её эффектов.
		if(target.kind == ChainTarget::Track && chain.empty())
		{
			for(const auto &p : sndFile.TimelinePlugins())
				if(sndFile.m_timeline.IsWithin(p.track, target.index) && p.last < FirstMaster(sndFile))
					from = std::max(from, static_cast<PLUGINDEX>(p.last + 1));
			for(size_t t = target.index + 1; t < sndFile.m_timeline.GroupEnd(target.index); t++)
				if(const PLUGINDEX last = sndFile.LastTrackEffect(t); last < FirstMaster(sndFile))
					from = std::max(from, static_cast<PLUGINDEX>(last + 1));
		}
		to = FirstMaster(sndFile);
	}
	const PLUGINDEX slot = FreeSlot(sndFile, from, to);
	if(slot == PLUGINDEX_INVALID)
	{
		Reporting::Error("There is no free plugin slot for this effect.", "Add Effect");
		return false;
	}
	CSelectPluginDlg dlg(&doc, slot, parent);
	if(dlg.DoModal() != IDOK || !Used(sndFile.m_MixPlugins[slot]))
		return false;

	{
		CriticalSection cs;
		SNDMIXPLUGIN &plug = sndFile.m_MixPlugins[slot];
		plug.SetOutputToMaster();
		if(target.kind == ChainTarget::Master)
			plug.SetMasterEffect(true);
		else if(chain.empty())
			SetStart(sndFile, target, slot);
		else
			sndFile.m_MixPlugins[chain.back()].SetOutputPlugin(slot);
	}
	if(target.kind == ChainTarget::Track)
		if(const int folder = sndFile.m_timeline.Folder(target.index); folder >= 0)
			MoveAfterInstruments(doc, folder);
	Changed(doc, slot);
	return true;
}


bool PluginChain::Replace(CModDoc &doc, PLUGINDEX slot, CWnd *parent)
{
	if(slot >= MAX_MIXPLUGINS)
		return false;
	CSoundFile &sndFile = doc.GetSoundFile();
	const bool master = sndFile.m_MixPlugins[slot].IsMasterEffect();
	CSelectPluginDlg dlg(&doc, slot, parent);
	if(dlg.DoModal() != IDOK)
		return false;
	if(master && Used(sndFile.m_MixPlugins[slot]))
		sndFile.m_MixPlugins[slot].SetMasterEffect(true);
	Changed(doc, slot);
	return true;
}


bool PluginChain::Remove(CModDoc &doc, ChainTarget target, size_t position)
{
	CSoundFile &sndFile = doc.GetSoundFile();
	const auto chain = Get(sndFile, target);
	if(position >= chain.size())
		return false;
	const PLUGINDEX slot = chain[position];
	SNDMIXPLUGIN &plug = sndFile.m_MixPlugins[slot];
	const PLUGINDEX next = (plug.GetOutputPlugin() > slot && plug.GetOutputPlugin() < MAX_MIXPLUGINS && Used(sndFile.m_MixPlugins[plug.GetOutputPlugin()]))
		? plug.GetOutputPlugin() : PLUGINDEX_INVALID;
	{
		CriticalSection cs;
		// Всё, что шло в удаляемый эффект, теперь идёт сразу за него.
		for(PLUGINDEX i = 0; i < slot; i++)
		{
			if(sndFile.m_MixPlugins[i].GetOutputPlugin() == slot)
			{
				if(next != PLUGINDEX_INVALID)
					sndFile.m_MixPlugins[i].SetOutputPlugin(next);
				else
					sndFile.m_MixPlugins[i].SetOutputToMaster();
			}
		}
		for(CHANNELINDEX chn = 0; chn < sndFile.GetNumChannels(); chn++)
		{
			if(sndFile.ChnSettings[chn].nMixPlugin == slot + 1u)
				sndFile.ChnSettings[chn].nMixPlugin = (next != PLUGINDEX_INVALID) ? next + 1 : 0;
		}
		for(INSTRUMENTINDEX ins = 1; ins <= sndFile.GetNumInstruments(); ins++)
		{
			if(sndFile.Instruments[ins] && sndFile.Instruments[ins]->nMixPlug == slot + 1u)
				sndFile.Instruments[ins]->nMixPlug = (next != PLUGINDEX_INVALID) ? next + 1 : 0;
		}
		for(SAMPLEINDEX smp = 1; smp <= sndFile.GetNumSamples(); smp++)
		{
			if(auto &start = sndFile.GetSample(smp).mixPlugin; start == slot + 1u)
				start = (next != PLUGINDEX_INVALID) ? next + 1 : 0;
		}
		for(auto &start : sndFile.m_sendPlugins)
			if(start == slot + 1u)
				start = (next != PLUGINDEX_INVALID) ? next + 1 : 0;
		for(auto &track : sndFile.m_timeline.tracks)
			if(track.plugin == slot + 1u)
				track.plugin = (next != PLUGINDEX_INVALID) ? next + 1 : 0;
		if(plug.IsMasterEffect() && next != PLUGINDEX_INVALID)
			sndFile.m_MixPlugins[next].SetMasterEffect(true);
		plug.SetOutputToMaster();
	}
	doc.RemovePlugin(slot);
	Changed(doc, slot);
	return true;
}


bool PluginChain::Move(CModDoc &doc, ChainTarget target, size_t position, int direction)
{
	CSoundFile &sndFile = doc.GetSoundFile();
	const auto chain = Get(sndFile, target);
	const size_t other = position + direction;
	if(position >= chain.size() || other >= chain.size())
		return false;
	{
		CriticalSection cs;
		SwapContents(sndFile, std::min(chain[position], chain[other]), std::max(chain[position], chain[other]));
	}
	Changed(doc);
	return true;
}


std::vector<PluginChain::Missed> PluginChain::MissedByTrack(const CSoundFile &sndFile, uint32 track)
{
	std::vector<Missed> missed;
	if(Start(sndFile, ChainTarget::ForTrack(track)) == PLUGINDEX_INVALID)
		return missed;
	const auto plugins = sndFile.TimelinePlugins();
	const auto &timeline = sndFile.m_timeline;
	const PLUGINDEX effect = timeline.tracks[track].plugin;
	// Эффекты вложенных дорожек тоже должны стоять раньше эффектов папки.
	for(size_t t = track + 1; t < timeline.GroupEnd(track); t++)
		if(const PLUGINDEX last = sndFile.LastTrackEffect(t); last < MAX_MIXPLUGINS && effect <= last + 1)
			missed.push_back({last, false});
	for(const auto &p : plugins)
	{
		if(p.track != track && (timeline.Folder(p.track) != static_cast<int>(track) || timeline.tracks[p.track].plugin))
			continue;
		const bool blocked = sndFile.m_MixPlugins[p.last].IsMasterEffect()
			|| std::any_of(plugins.begin(), plugins.end(), [&](const auto &o) { return o.last == p.last && timeline.EffectStart(o.track) != effect; });
		if(blocked || effect <= p.last + 1)
			missed.push_back({blocked ? p.instrument : p.last, blocked});
	}
	return missed;
}


bool PluginChain::CopyTrack(CModDoc &doc, uint32 from, uint32 to)
{
	CSoundFile &sndFile = doc.GetSoundFile();
	const auto chain = Get(sndFile, ChainTarget::ForTrack(from));
	if(chain.empty() || !Get(sndFile, ChainTarget::ForTrack(to)).empty())
		return false;
	std::vector<PLUGINDEX> slots;
	PLUGINDEX next = chain.back() + 1;
	for(const PLUGINDEX source : chain)
	{
		if(sndFile.m_MixPlugins[source].IsMasterEffect())
			break;
		// Копии идут после исходных: значит, и после синтов дорожки.
		const PLUGINDEX slot = FreeSlot(sndFile, next, FirstMaster(sndFile));
		if(slot == PLUGINDEX_INVALID)
		{
			Reporting::Error("There are not enough free plugin slots for the copies of the effects.", "Duplicate Track");
			return false;
		}
		slots.push_back(slot);
		next = slot + 1;
	}
	if(slots.empty())
		return false;
	for(size_t i = 0; i < slots.size(); i++)
	{
		auto &plug = sndFile.m_MixPlugins[slots[i]];
		if(sndFile.m_MixPlugins[chain[i]].pMixPlugin)
			doc.ClonePlugin(plug, sndFile.m_MixPlugins[chain[i]]);
		CriticalSection cs;
		if(!sndFile.m_MixPlugins[chain[i]].pMixPlugin)
		{
			// Плагина на этой машине нет: копируется запись о нём с настройками.
			plug.Destroy();
			plug = sndFile.m_MixPlugins[chain[i]];
		}
		if(i + 1 < slots.size())
			plug.SetOutputPlugin(slots[i + 1]);
		else
			plug.SetOutputToMaster();
	}
	{
		CriticalSection cs;
		SetStart(sndFile, ChainTarget::ForTrack(to), slots.front());
	}
	Changed(doc);
	return true;
}


bool PluginChain::MoveAfterInstruments(CModDoc &doc, uint32 track)
{
	CSoundFile &sndFile = doc.GetSoundFile();
	const auto chain = Get(sndFile, ChainTarget::ForTrack(track));
	PLUGINDEX from = 0;
	for(const auto &missed : MissedByTrack(sndFile, track))
		if(!missed.blocked)
			from = std::max(from, static_cast<PLUGINDEX>(missed.slot + 1));
	if(!from || chain.empty())
		return false;
	// Сначала места для всей цепочки, потом перенос: иначе она разорвалась бы на полпути.
	std::vector<PLUGINDEX> slots;
	for(size_t i = 0; i < chain.size(); i++)
	{
		if(sndFile.m_MixPlugins[chain[i]].IsMasterEffect())
			return false;
		const PLUGINDEX slot = FreeSlot(sndFile, from, FirstMaster(sndFile));
		if(slot == PLUGINDEX_INVALID)
		{
			Reporting::Error("There are not enough free plugin slots after the instrument.", "Move Effects");
			return false;
		}
		slots.push_back(slot);
		from = slot + 1;
	}
	{
		CriticalSection cs;
		const auto moved = [&](PLUGINDEX slot)
		{
			const auto at = std::find(chain.begin(), chain.end(), slot);
			return at == chain.end() ? slot : slots[at - chain.begin()];
		};
		const PLUGINDEX end = sndFile.m_MixPlugins[chain.back()].GetOutputPlugin();
		for(size_t i = 0; i < chain.size(); i++)
			SwapContents(sndFile, chain[i], slots[i]);
		for(size_t i = 0; i < chain.size(); i++)
		{
			sndFile.m_MixPlugins[chain[i]].SetOutputToMaster();
			if(i + 1 < chain.size())
				sndFile.m_MixPlugins[slots[i]].SetOutputPlugin(slots[i + 1]);
			else if(end < MAX_MIXPLUGINS && end > slots[i])
				sndFile.m_MixPlugins[slots[i]].SetOutputPlugin(end);
			else
				sndFile.m_MixPlugins[slots[i]].SetOutputToMaster();
		}
		// Все, кто слал звук в эти слоты, идут за ними.
		for(PLUGINDEX i = 0; i < MAX_MIXPLUGINS; i++)
			if(const PLUGINDEX out = sndFile.m_MixPlugins[i].GetOutputPlugin(); out < MAX_MIXPLUGINS && std::find(slots.begin(), slots.end(), i) == slots.end() && moved(out) != out)
				sndFile.m_MixPlugins[i].SetOutputPlugin(moved(out));
		const auto start = [&](auto &value) { if(value >= 1 && value <= MAX_MIXPLUGINS) value = static_cast<std::remove_reference_t<decltype(value)>>(moved(static_cast<PLUGINDEX>(value - 1)) + 1); };
		for(CHANNELINDEX chn = 0; chn < sndFile.GetNumChannels(); chn++)
			start(sndFile.ChnSettings[chn].nMixPlugin);
		for(INSTRUMENTINDEX ins = 1; ins <= sndFile.GetNumInstruments(); ins++)
			if(sndFile.Instruments[ins])
				start(sndFile.Instruments[ins]->nMixPlug);
		for(SAMPLEINDEX smp = 1; smp <= sndFile.GetNumSamples(); smp++)
			start(sndFile.GetSample(smp).mixPlugin);
		for(auto &send : sndFile.m_sendPlugins)
			start(send);
		for(auto &t : sndFile.m_timeline.tracks)
			start(t.plugin);
	}
	Changed(doc);
	return true;
}


void PluginChain::ToggleBypass(CModDoc &doc, PLUGINDEX slot)
{
	if(slot >= MAX_MIXPLUGINS)
		return;
	SNDMIXPLUGIN &plug = doc.GetSoundFile().m_MixPlugins[slot];
	plug.SetBypass(!plug.IsBypassed());
	Changed(doc, slot);
}


int PluginChain::Wet(const CSoundFile &sndFile, PLUGINDEX slot)
{
	if(slot >= MAX_MIXPLUGINS)
		return 100;
	return mpt::saturate_round<int>((1.0f - sndFile.m_MixPlugins[slot].fDryRatio) * 100.0f);
}


void PluginChain::SetWet(CModDoc &doc, PLUGINDEX slot, int percent)
{
	if(slot >= MAX_MIXPLUGINS)
		return;
	doc.GetSoundFile().m_MixPlugins[slot].fDryRatio = 1.0f - std::clamp(percent, 0, 100) / 100.0f;
	Changed(doc, slot);
}

OPENMPT_NAMESPACE_END
