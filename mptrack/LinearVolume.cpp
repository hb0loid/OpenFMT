/*
 * LinearVolume.cpp
 * ----------------
 * Purpose: Switches the chip instruments of a song to linear volume or back and
 *          recalculates volumes so that the song keeps its balance.
 * Notes  : A copy of the song is played tick by tick to learn the volume of every row.
 * Authors: OpenFMT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "Reporting.h"
#include "resource.h"
#include "TimelineWnd.h"
#include "UpdateHints.h"
#include "../common/FileReader.h"
#include "../soundlib/AY8910.h"
#include "../soundlib/FMConvert.h"
#include "../soundlib/mod_specifications.h"
#include "../soundlib/OFM8.h"
#include "../soundlib/OPL.h"

#include <set>
#include <sstream>


OPENMPT_NAMESPACE_BEGIN

namespace
{

double TLGain(double steps) { return std::pow(10.0, steps * -0.75 / 20.0); }

bool IsLinear(const ModSample &sample) { return sample.ofm8 ? sample.ofm8->volumeLaw == OFM8Patch::VolumeLinear : sample.linearVolume; }


// Можно ли сменить закон громкости инструмента (на линейный или обратно на закон чипа),
// не потеряв того, чего в другом нет.
bool CanSwitch(const ModSample &sample, bool toLinear)
{
	if(!sample.uFlags[CHN_ADLIB] || IsLinear(sample) == toLinear)
		return false;
	if(sample.psg)
		return !sample.psg->ay || (!sample.psg->ayVolumeTable && !sample.psg->ayFullEnvelope);
	if(sample.ofm8)
		return std::none_of(sample.ofm8->ops.begin(), sample.ofm8->ops.end(), [](const auto &op) { return op.flags & OFM8Patch::OpVolume; });
	return !(sample.isOPN2 && (sample.fmLfo[FMLfoFlags] & FMLfoExt3FullVolume) && !IsFMSumVolume(sample.fmLfo[FMLfoFlags]));
}


bool IsChip(const ModSample &sample) { return sample.uFlags[CHN_ADLIB]; }


// Насколько голос слышен при громкости p (0–1) против полной — так, как его играет движок.
double ChipLaw(const ModSample &sample, double p)
{
	p = std::clamp(p, 0.0, 1.0);
	const int volume = mpt::saturate_round<int>(p * 63.0);
	if(volume >= 63)
		return 1.0;
	if(sample.psg)
	{
		if(sample.psg->ay && (sample.psg->ayDefaultMode & 4))
			return ((volume * 15 + 31) / 63) / 15.0;
		const int level = (volume * 15 + 31) / 63;
		if(!level)
			return 0.0;
		if(!sample.psg->ay)
			return std::pow(10.0, (level - 15) * 0.1);
		const uint16 *table = sample.psg->ayYM ? AY8910::Amplitude : AY8910::AmplitudeAY;
		return table[level * 2 + 1] / static_cast<double>(table[31]);
	}
	// Мощности выходных операторов: у закона OPL каждый слабеет по-своему.
	double full = 0.0, now = 0.0;
	const auto add = [&](double level, double loss)
	{
		full += std::pow(TLGain(level), 2);
		now += std::pow(TLGain(std::min(level + loss, 127.0)), 2);
	};
	const auto oplLoss = [&](int level) { return (63 - level) - (63 - level) * (volume ? volume + 1 : 0) / 64; };
	if(sample.ofm8)
	{
		for(const auto &op : sample.ofm8->ops)
		{
			if(!op.output)
				continue;
			const double loss = sample.ofm8->volumeLaw == OFM8Patch::VolumeOPL ? oplLoss(std::min<int>(op.level, 63)) : 63 - volume;
			add(op.level + (OFM8Patch::MaxLevel - op.output), loss);
		}
	} else if(sample.isOPN2)
	{
		if(!volume && IsFMSumVolume(sample.fmLfo[FMLfoFlags]))
			return 0.0;
		const uint8 carriers = FMConvert::CarrierMask[sample.opn2[0] & 7];
		const bool wide = IsFMLinearVolume(sample.fmLfo[FMLfoFlags]);
		const int volume127 = std::min(127, static_cast<int>(p * 128.0));
		for(int op = 0; op < 4; op++)
		{
			if(!(carriers & (1 << op)))
				continue;
			const int level = sample.opn2[1 + op * 7 + 1] & 127;
			double loss = 63 - volume;
			if(HasOplVolume(sample.fmOplVolume) && sample.fmOplVolume[op + 1] <= 63)
				loss = (sample.fmOplVolume[0] & FMOplVolumeLog) ? 63 - volume : oplLoss(sample.fmOplVolume[op + 1]);
			else if(wide)
				loss = (127 - level) * (127 - volume127) / 127.0;
			add(level, loss);
		}
	} else
	{
		if(!volume)
			return 0.0;
		const auto &first = sample.adlib;
		const bool log = (first[11] & OPLFurnaceLogVolume) != 0;
		const auto op = [&](uint8 level) { add(level & 63, log ? 63 - volume : oplLoss(level & 63)); };
		if(sample.oplPair)
		{
			const auto &second = *sample.oplPair;
			const int alg = (first[10] & 1) | ((second[10] & 1) << 1);
			if(alg == 1 || alg == 3)
				op(first[2]);
			if(alg == 2)
				op(first[3]);
			if(alg == 3)
				op(second[2]);
			op(second[3]);
		} else
		{
			if(first[10] & 1)
				op(first[2]);
			op(first[3]);
		}
	}
	return full > 0.0 ? std::sqrt(now / full) : 1.0;
}


class Recalculation
{
	struct Event
	{
		PATTERNINDEX pat;
		ROWINDEX row;
		CHANNELINDEX chn;
		SAMPLEINDEX smp;
		INSTRUMENTINDEX ins;
		int before, first, last, channel, ticks;  // громкости 0–256 до строки, на первом и последнем тике, громкость канала
	};
	struct Use
	{
		double volume;
		int ins;         // громкость инструмента и канала, 0–64
		double channel;
	};

	CSoundFile &m_song;
	const bool m_toLinear;
	std::vector<std::vector<double>> m_laws;  // закон чипа по 1/256 громкости — для перевода обратно
	std::vector<ModSample> m_old;       // какими инструменты были
	std::vector<char> m_target;
	std::vector<int> m_global;          // новая общая громкость инструментов
	std::vector<Event> m_events;
	std::vector<std::vector<bool>> m_seen;
	std::vector<std::vector<Use>> m_uses;
	std::vector<std::vector<double>> m_insLevels;

	int InsVolume(INSTRUMENTINDEX ins) const
	{
		return (ins && ins <= m_song.GetNumInstruments() && m_song.Instruments[ins]) ? m_song.Instruments[ins]->nGlobalVol : 64;
	}
	SAMPLEINDEX SampleOf(INSTRUMENTINDEX ins, uint8 note) const
	{
		SAMPLEINDEX smp = static_cast<SAMPLEINDEX>(ins);
		if(m_song.GetNumInstruments())
			smp = (ins && ins <= m_song.GetNumInstruments() && m_song.Instruments[ins] && ModCommand::IsNote(note)) ? m_song.Instruments[ins]->Keyboard[note - NOTE_MIN] : SAMPLEINDEX(0);
		return smp <= m_song.GetNumSamples() ? smp : SAMPLEINDEX(0);
	}
	bool IsTarget(SAMPLEINDEX smp) const { return smp && smp < m_target.size() && m_target[smp]; }

	// Громкость сэмпла и инструмента вместе движок округляет вниз до 1/64.
	static double Together(int global, int ins) { return (global * ins / 64) / 64.0; }
	// Громкость чипа (0–1), при которой он слышен на amplitude от полной.
	double ChipVolume(SAMPLEINDEX smp, double amplitude) const
	{
		if(amplitude >= 1.0)
			return 1.0;
		const auto &law = m_laws[smp];
		const auto audible = std::find_if(law.begin(), law.end(), [](double a) { return a > 0.0; });
		if(audible == law.end() || amplitude < *audible * 0.5)
			return 0.0;
		// Одной громкости чипа соответствует целый участок чисел: берём его середину, она не боится округлений.
		auto high = std::lower_bound(audible, law.end(), amplitude);
		if(high == law.end())
			high--;
		if(high != audible && amplitude / *(high - 1) < *high / amplitude)
			high--;
		const auto [first, last] = std::equal_range(audible, law.end(), *high);
		if(last == law.end())
			return 1.0;
		return ((first - law.begin()) + (last - law.begin() - 1)) / 512.0;
	}
	// Громкость (0–1) по новому закону, при которой инструмент слышен так же, как при p по прежнему.
	double Map(SAMPLEINDEX smp, double p) const
	{
		return m_toLinear ? ChipLaw(m_old[smp], p) : ChipVolume(smp, std::clamp(p, 0.0, 1.0));
	}
	// Насколько слышен инструмент при громкости p по прежнему и по новому закону.
	double Before(SAMPLEINDEX smp, double p) const { return m_toLinear ? ChipLaw(m_old[smp], p) : std::clamp(p, 0.0, 1.0); }
	double After(SAMPLEINDEX smp, double p) const { return m_toLinear ? std::clamp(p, 0.0, 1.0) : ChipLaw(m_old[smp], p); }

	// Громкость 0–256, при которой инструмент с новым законом слышен так же, как прежний.
	double Level(SAMPLEINDEX smp, double volume, int ins, double channel) const
	{
		const double now = Together(m_global[smp], ins) * channel;
		if(now <= 0.0)
			return volume;
		return std::clamp(256.0 * Map(smp, volume / 256.0 * Together(m_old[smp].nGlobalVol, ins) * channel) / now, 0.0, 256.0);
	}
	static int Units(double volume)
	{
		const double units = volume / 4.0;
		return std::clamp(units >= 0.25 && units < 1.0 ? 1 : mpt::saturate_round<int>(units), 0, 64);
	}
	bool Differs(const Event &event, double a, double b) const
	{
		if(!m_toLinear)
		{
			const double rest = Together(m_global[event.smp], InsVolume(event.ins)) * event.channel / 64.0 / 256.0;
			return std::abs(20.0 * std::log10((After(event.smp, a * rest) + 0.002) / (After(event.smp, b * rest) + 0.002))) > 1.0;
		}
		return std::abs(a - b) >= 3.0 && std::abs(20.0 * std::log10((a + 2.0) / (b + 2.0))) > 1.0;
	}

public:
	size_t cells = 0;

	// only: сменить закон одному инструменту, 0 — всем
	Recalculation(CSoundFile &song, bool toLinear, SAMPLEINDEX only) : m_song(song), m_toLinear(toLinear)
	{
		const SAMPLEINDEX count = song.GetNumSamples() + 1;
		m_old.resize(count);
		m_target.resize(count);
		m_laws.resize(count);
		m_global.resize(count, 64);
		m_uses.resize(count);
		m_insLevels.resize(song.GetNumInstruments() + 1);
		for(SAMPLEINDEX smp = 1; smp < count; smp++)
		{
			m_old[smp] = song.GetSample(smp);
			m_target[smp] = (!only || smp == only) && CanSwitch(m_old[smp], toLinear);
			if(m_target[smp] && !toLinear)
			{
				for(int i = 0; i <= 256; i++)
					m_laws[smp].push_back(ChipLaw(m_old[smp], i / 256.0));
			}
			m_global[smp] = m_old[smp].nGlobalVol;
		}
	}
	~Recalculation()
	{
		// Это копии полей, а не владельцы данных сэмплов.
		m_old.clear();
	}

	// Проигрывает паттерны копии и запоминает громкости каждой строки при первом проходе.
	void Listen(CSoundFile &copy)
	{
		copy.m_timeline = {};
		for(auto &chn : copy.ChnSettings)
			chn.dwFlags.reset(CHN_MUTE | CHN_SYNCMUTE);
		m_seen.resize(copy.Patterns.Size());
		const auto &state = copy.m_PlayState;
		const CHANNELINDEX channels = copy.GetNumChannels();
		std::vector<Event> row(channels);
		std::vector<int> last(channels, 0);
		copy.m_bIsRendering = true;
		for(const auto &song : copy.GetAllSubSongs())
		{
			copy.SetRepeatCount(0);
			copy.ResetPlayPos();
			copy.GetLength(eAdjust, GetLengthTarget(song.startOrder, song.startRow).StartPos(song.sequence, 0, 0));
			copy.m_PlayState.m_flags.reset();
			PATTERNINDEX pat = PATTERNINDEX_INVALID;
			ROWINDEX current = ROWINDEX_INVALID;
			bool record = false;
			int ticks = 0;
			const auto flush = [&]()
			{
				if(record)
				{
					for(auto &event : row)
					{
						event.ticks = ticks;
						m_events.push_back(event);
					}
				}
				record = false;
			};
			while(copy.ReadOneTick())
			{
				const bool newRow = state.m_nPattern != pat || state.m_nRow != current || (state.m_nTickCount == 0 && ticks > 0);
				if(newRow)
				{
					flush();
					pat = state.m_nPattern;
					current = state.m_nRow;
					ticks = 0;
					if(copy.Patterns.IsValidPat(pat) && pat < m_seen.size())
					{
						auto &seen = m_seen[pat];
						seen.resize(copy.Patterns[pat].GetNumRows());
						record = current < seen.size() && !seen[current];
						if(record)
							seen[current] = true;
					}
				}
				ticks++;
				for(CHANNELINDEX c = 0; c < channels; c++)
				{
					const ModChannel &chn = state.Chn[c];
					if(record)
					{
						auto &event = row[c];
						if(newRow)
							event = {pat, current, c, 0, 0, last[c], chn.nVolume, 0, 64, 0};
						event.last = chn.nVolume;
						event.channel = chn.nGlobalVol;
						event.smp = 0;
						event.ins = 0;
						if(chn.pModSample && chn.pModSample >= &copy.GetSample(0) && chn.pModSample <= &copy.GetSample(copy.GetNumSamples()) && chn.nLength)
							event.smp = static_cast<SAMPLEINDEX>(std::distance<const ModSample *>(&copy.GetSample(0), chn.pModSample));
						if(chn.pModInstrument)
							for(INSTRUMENTINDEX i = 1; i <= copy.GetNumInstruments(); i++)
								if(copy.Instruments[i] == chn.pModInstrument)
									event.ins = i;
					}
					last[c] = chn.nVolume;
				}
			}
			flush();
		}
	}

	void Plan()
	{
		const auto use = [&](SAMPLEINDEX smp, INSTRUMENTINDEX ins, double volume, double channel)
		{
			if(!IsTarget(smp))
				return;
			m_uses[smp].push_back({volume / 256.0, InsVolume(ins), channel});
			if(ins < m_insLevels.size())
				m_insLevels[ins].push_back(volume / 256.0 * channel * Together(m_old[smp].nGlobalVol, InsVolume(ins)));
		};
		for(const auto &event : m_events)
			use(event.smp, event.ins, event.last, event.channel / 64.0);
		for(const auto &part : m_song.m_timeline.parts)
		{
			for(const auto &note : part.notes)
			{
				const INSTRUMENTINDEX ins = part.InstrumentOf(note);
				const SAMPLEINDEX smp = SampleOf(ins, note.note);
				if(!IsTarget(smp))
					continue;
				double level = m_old[smp].nVolume;
				for(const auto &command : note.commands)
					if(command.command == CMD_VOLUME)
						level = std::min<int>(command.param, 256), use(smp, ins, level * note.volume / Timeline::MaxVolume, 1.0);
				use(smp, ins, level * note.volume / Timeline::MaxVolume, 1.0);
			}
		}
		// Общая громкость инструмента отдаёт нотам запас: у тихих партий он нужен, чтобы 64 ступеней
		// хватило, а у закона OPL линейная громкость бывает и ниже прежней.
		for(SAMPLEINDEX smp = 1; smp < m_uses.size(); smp++)
		{
			double most = 0.0;
			for(const auto &[volume, ins, channel] : m_uses[smp])
			{
				const double rest = Together(m_old[smp].nGlobalVol, ins) * channel;
				if(volume * rest >= (m_toLinear ? 0.05 : 0.004))
					most = std::max(most, Map(smp, volume * rest) / rest);
			}
			if(most > 1.0 || (most > 0.0 && most <= 0.25))
				m_global[smp] = std::clamp(static_cast<int>(std::ceil(m_old[smp].nGlobalVol * (most > 1.0 ? most : most * 2.0) - 0.01)), 1, 64);
		}
	}

	void ApplySamples()
	{
		for(SAMPLEINDEX smp = 1; smp < m_target.size(); smp++)
		{
			if(!m_target[smp])
				continue;
			ModSample &sample = m_song.GetSample(smp);
			if(sample.ofm8)
			{
				OFM8Patch patch = *sample.ofm8;
				patch.volumeLaw = m_toLinear ? OFM8Patch::VolumeLinear : OFM8Patch::VolumeYM;
				sample.ofm8 = std::make_shared<const OFM8Patch>(patch);
			} else
			{
				sample.linearVolume = m_toLinear;
			}
			// Громкость по умолчанию — для самого частого места, где инструмент звучит.
			auto uses = m_uses[smp];
			Use usual{1.0, 64, 1.0};
			if(!uses.empty())
			{
				std::nth_element(uses.begin(), uses.begin() + uses.size() / 2, uses.end(), [](const Use &a, const Use &b) { return a.ins * a.channel < b.ins * b.channel; });
				usual = uses[uses.size() / 2];
			}
			sample.nVolume = static_cast<uint16>(Units(Level(smp, m_old[smp].nVolume, usual.ins, usual.channel)) * 4);
			sample.nGlobalVol = static_cast<uint16>(m_global[smp]);
		}
	}

	void ApplyPatterns()
	{
		std::vector<double> now(m_song.GetNumChannels(), 0.0);  // громкость канала после пересчёта, как её ведёт движок
		std::vector<char> known(m_song.GetNumChannels(), 0);
		const bool furnace = m_song.m_furnaceSlides != 0;
		for(const auto &event : m_events)
		{
			double &level = now[event.chn];
			if(!IsTarget(event.smp))
			{
				known[event.chn] = 0;
				continue;
			}
			ModCommand &m = *m_song.Patterns[event.pat].GetpModCommand(event.row, event.chn);
			if(m.IsPcNote())
				continue;
			const ModCommand was = m;
			const auto to = [&](double volume) { return Level(event.smp, volume, InsVolume(event.ins), event.channel / 64.0); };
			if(!known[event.chn])
				level = event.before;
			known[event.chn] = 1;

			bool delayed = false;
			int slideSlot = -1, base = event.before;
			double start = level;
			if(m.instr && !m_old[event.smp].uFlags[SMP_NODEFAULTVOLUME])
			{
				base = m_old[event.smp].nVolume;
				start = m_song.GetSample(event.smp).nVolume;
			}
			if(m.volcmd == VOLCMD_VOLUME)
			{
				base = std::min<int>(m.vol, 64) * 4;
				m.vol = static_cast<ModCommand::VOL>(Units(to(base)));
				start = m.vol * 4;
			}
			for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
			{
				const auto [command, param] = m.GetEffect(slot);
				switch(command)
				{
				case CMD_VOLUME:
					base = std::min<int>(param, 64) * 4;
					m.SetEffect(slot, command, static_cast<uint8>(Units(to(base))));
					start = m.GetEffect(slot).second * 4;
					break;
				case CMD_VOLUME8:
					base = param;
					m.SetEffect(slot, command, mpt::saturate_round<uint8>(to(base)));
					start = m.GetEffect(slot).second;
					break;
				case CMD_S3MCMDEX:
				case CMD_MODCMDEX:
					delayed |= (param & 0xF0) == 0xD0;
					break;
				case CMD_VOLUMESLIDE:
					if(furnace)
					{
						// Там слайд идёт до отмены: вместо него громкость пишется в каждой строке.
						m.SetEffect(slot, CMD_NONE, 0);
						break;
					}
					[[fallthrough]];
				case CMD_TONEPORTAVOL:
				case CMD_VIBRATOVOL:
					if(slideSlot < 0)
						slideSlot = slot;
					break;
				default:
					break;
				}
			}
			const double goal = to(event.last);
			const bool volSlide = m.volcmd == VOLCMD_VOLSLIDEUP || m.volcmd == VOLCMD_VOLSLIDEDOWN || m.volcmd == VOLCMD_FINEVOLUP || m.volcmd == VOLCMD_FINEVOLDOWN;
			if(delayed)
			{
				level = goal;
			} else
			{
				if(volSlide && slideSlot < 0 && m.command == CMD_NONE)
				{
					m.volcmd = VOLCMD_NONE;
					m.vol = 0;
					m.SetEffect(0, CMD_VOLUMESLIDE, 0);
					slideSlot = 0;
				}
				const auto write = [&](double volume)
				{
					if(m.volcmd != VOLCMD_NONE && !volSlide)
						return false;
					m.volcmd = VOLCMD_VOLUME;
					m.vol = static_cast<ModCommand::VOL>(Units(volume));
					start = m.vol * 4;
					return true;
				};
				if(slideSlot >= 0)
				{
					if(volSlide || Differs(event, start, to(base)))
						write(to(base));
					const int ticks = std::max(event.ticks - (m_song.m_SongFlags[SONG_FASTVOLSLIDES] ? 0 : 1), 0);
					const double delta = (goal - start) / 4.0;
					int best = 0, param = 0;
					const auto offer = [&](int change, int value)
					{
						if(std::abs(change - std::abs(delta)) < std::abs(best - std::abs(delta)))
							best = change, param = value;
					};
					for(int i = 1; i < 15; i++)
					{
						offer(i * ticks, delta > 0 ? i << 4 : i);
						offer(i, delta > 0 ? (i << 4 | 0x0F) : (0xF0 | i));
					}
					auto command = m.GetEffect(static_cast<uint8>(slideSlot)).first;
					if(!param)
						command = command == CMD_TONEPORTAVOL ? CMD_TONEPORTAMENTO : command == CMD_VIBRATOVOL ? CMD_VIBRATO : CMD_NONE;
					m.SetEffect(static_cast<uint8>(slideSlot), command, static_cast<uint8>(param));
					level = std::clamp(start + (delta > 0 ? best : -best) * 4.0, 0.0, 256.0);
				} else
				{
					const double wanted = furnace && !m.instr ? to((event.first + event.last) / 2.0) : goal;
					if(volSlide || Differs(event, start, wanted))
						write(wanted);
					level = start;
				}
			}
			if(!(m == was))
				cells++;
		}

		// Паттерны, до которых песня не доходит: только громкости, что записаны прямо.
		for(PATTERNINDEX pat = 0; pat < m_song.Patterns.Size(); pat++)
		{
			if(!m_song.Patterns.IsValidPat(pat))
				continue;
			auto &pattern = m_song.Patterns[pat];
			std::vector<std::pair<SAMPLEINDEX, INSTRUMENTINDEX>> playing(m_song.GetNumChannels());
			for(ROWINDEX r = 0; r < pattern.GetNumRows(); r++)
			{
				const bool seen = pat < m_seen.size() && r < m_seen[pat].size() && m_seen[pat][r];
				for(CHANNELINDEX c = 0; c < m_song.GetNumChannels(); c++)
				{
					ModCommand &m = *pattern.GetpModCommand(r, c);
					auto &[smp, ins] = playing[c];
					if(m.IsPcNote())
						continue;
					if(m.instr)
						ins = m.instr;
					if(m.IsNote() || (m.instr && !m_song.GetNumInstruments()))
						smp = SampleOf(ins, m.note);
					if(seen || !IsTarget(smp))
						continue;
					const auto to = [&](int volume) { return static_cast<uint8>(Units(Level(smp, volume * 4, InsVolume(ins), m_song.ChnSettings[c].nVolume / 64.0))); };
					if(m.volcmd == VOLCMD_VOLUME)
						m.vol = to(m.vol), cells++;
					for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
						if(const auto [command, param] = m.GetEffect(slot); command == CMD_VOLUME)
							m.SetEffect(slot, command, to(std::min<int>(param, 64))), cells++;
				}
			}
		}
	}

	void ApplyTimeline(Timeline::Data &data) const
	{
		for(auto &part : data.parts)
		{
			for(auto &note : part.notes)
			{
				const INSTRUMENTINDEX ins = part.InstrumentOf(note);
				const SAMPLEINDEX smp = SampleOf(ins, note.note);
				if(!IsTarget(smp) || !note.volume)
					continue;
				const double share = note.volume / static_cast<double>(Timeline::MaxVolume);
				const int rest = InsVolume(ins);
				const auto to = [&](double level) { return Level(smp, std::min(level, 256.0) * share, rest, 1.0); };
				auto setup = std::find_if(note.commands.begin(), note.commands.end(), [](const auto &c) { return c.command == CMD_VOLUME && c.time < 0; });
				const double wanted = to(setup != note.commands.end() ? setup->param : m_old[smp].nVolume);
				const double base = setup != note.commands.end() ? Level(smp, std::min<int>(setup->param, 256), rest, 1.0) : m_song.GetSample(smp).nVolume;
				double volume = base > 0.0 ? wanted / base * Timeline::MaxVolume : Timeline::MaxVolume;
				note.volume = static_cast<uint8>(std::clamp(static_cast<int>(std::ceil(volume - 0.01)), 1, static_cast<int>(Timeline::MaxVolume)));
				const auto param = [&](double level) { return static_cast<uint16>(std::clamp(mpt::saturate_round<int>(level * Timeline::MaxVolume / note.volume), 0, 256)); };
				// Ступени громкости ноты не хватает — остаток уходит в её команду громкости.
				// У чипа одна и та же разница чисел слышна одинаково на любой громкости.
				const double got = base * note.volume / Timeline::MaxVolume;
				if(setup == note.commands.end() && (m_toLinear ? std::abs(20.0 * std::log10((got + 0.5) / (wanted + 0.5))) > 0.5 : std::abs(got - wanted) > 2.0))
				{
					const Timeline::Command command{Timeline::Command::Setup, CMD_VOLUME, param(wanted)};
					for(auto &c : note.commands)
						if(c.command == CMD_VOLUME)
							c.param = param(to(c.param));
					note.commands.insert(note.commands.begin(), command);
					continue;
				}
				for(auto &c : note.commands)
					if(c.command == CMD_VOLUME)
						c.param = param(to(c.param));
			}
		}
	}

	// Инструмент, все сэмплы которого переведены: его огибающая и затухание тоже были в децибелах.
	bool HasShapes(INSTRUMENTINDEX index) const
	{
		const ModInstrument *ins = m_song.Instruments[index];
		if(!ins || (!ins->nFadeOut && !ins->VolEnv.dwFlags[ENV_ENABLED]))
			return false;
		const auto samples = ins->GetSamples();
		return !samples.empty() && std::all_of(samples.begin(), samples.end(), [&](SAMPLEINDEX smp) { return IsTarget(smp); });
	}

	void ApplyInstrument(INSTRUMENTINDEX index)
	{
		ModInstrument &ins = *m_song.Instruments[index];
		const SAMPLEINDEX smp = *ins.GetSamples().begin();
		const ModSample &sample = m_old[smp];
		auto &levels = m_insLevels[index];
		double usual = Together(sample.nGlobalVol, InsVolume(index));
		if(!levels.empty())
		{
			std::nth_element(levels.begin(), levels.begin() + levels.size() / 2, levels.end());
			usual = std::max(levels[levels.size() / 2], 0.1);
		}
		const double full = std::max(Map(smp, usual), 1e-6);
		const auto shape = [&](double value) { return value >= 1.0 ? 1.0 : std::min(Map(smp, usual * value) / full, 1.0); };
		if(ins.nFadeOut)
		{
			// Время, за которое нота слабеет на 12 дБ, остаётся прежним.
			const auto way = [](auto law, double from)
			{
				double left = 1.0;
				while(left > 0.0 && law(from * left) > 0.25 * law(from))
					left -= 0.01;
				return std::max(1.0 - left, 0.01);
			};
			const double before = way([&](double p) { return Before(smp, p); }, usual);
			const double after = way([&](double p) { return After(smp, p); }, full);
			ins.nFadeOut = static_cast<uint16>(std::clamp(mpt::saturate_round<int>(ins.nFadeOut * after / before / 32.0) * 32, 32, 32767));
		}
		auto &env = ins.VolEnv;
		if(!env.dwFlags[ENV_ENABLED] || env.empty())
			return;
		InstrumentEnvelope result = env;
		result.clear();
		std::vector<uint8> place(env.size());
		const size_t room = m_song.GetModSpecifications().envelopePointsMax;
		const auto value = [&](double v) { return static_cast<EnvelopeNode::value_t>(std::clamp(mpt::saturate_round<int>(shape(v / ENVELOPE_MAX) * ENVELOPE_MAX), 0, static_cast<int>(ENVELOPE_MAX))); };
		size_t spare = room > env.size() ? room - env.size() : 0;
		for(uint32 i = 0; i < env.size(); i++)
		{
			if(i)
			{
				// Прямая в децибелах — кривая по громкости: промежуточные точки держат её форму.
				const auto &a = env[i - 1], &b = env[i];
				const int length = b.tick - a.tick;
				const int pieces = std::min({static_cast<int>(std::abs(a.value - b.value) / 8) + 1, length, 6, static_cast<int>(spare) + 1});
				for(int piece = 1; piece < pieces; piece++)
				{
					const int tick = length * piece / pieces;
					result.push_back(static_cast<EnvelopeNode::tick_t>(a.tick + tick), value(a.value + (b.value - a.value) * static_cast<double>(tick) / length));
					spare--;
				}
			}
			place[i] = static_cast<uint8>(result.size());
			result.push_back(env[i].tick, value(env[i].value));
		}
		const auto move = [&](uint8 &node) { if(node < place.size()) node = place[node]; };
		move(result.nLoopStart);
		move(result.nLoopEnd);
		move(result.nSustainStart);
		move(result.nSustainEnd);
		if(result.nReleaseNode != ENV_RELEASE_NODE_UNSET)
			move(result.nReleaseNode);
		env = result;
	}

	bool IsSwitched(SAMPLEINDEX smp) const { return IsTarget(smp); }

	// Оставить только эти сэмплы
	void Keep(const std::set<SAMPLEINDEX> &samples)
	{
		for(SAMPLEINDEX smp = 1; smp < m_target.size(); smp++)
			m_target[smp] = m_target[smp] && samples.count(smp);
	}
};


// Ноты песни написаны не для этих инструментов, поэтому пересчитывается только сам инструмент:
// громкость по умолчанию, огибающая и затухание.
void AdoptLinear(CSoundFile &song, const std::set<SAMPLEINDEX> &added, INSTRUMENTINDEX instrument)
{
	if(song.GetType() != MOD_TYPE_MPT)
		return;
	for(SAMPLEINDEX smp = 1; smp <= song.GetNumSamples(); smp++)
		if(!added.count(smp) && IsChip(song.GetSample(smp)) && !IsLinear(song.GetSample(smp)))
			return;
	Recalculation work(song, true, 0);
	work.Keep(added);
	CriticalSection cs;
	if(instrument && work.HasShapes(instrument))
		work.ApplyInstrument(instrument);
	work.ApplySamples();
}

}  // namespace


void CModDoc::OnUpdateLinearVolume(CCmdUI *p)
{
	const bool toLinear = p->m_nID != ID_SAMPLE_CHIP_VOLUME;
	bool enable = false;
	if(m_SndFile.GetType() == MOD_TYPE_MPT)
		for(SAMPLEINDEX smp = 1; smp <= m_SndFile.GetNumSamples() && !enable; smp++)
			enable = CanSwitch(m_SndFile.GetSample(smp), toLinear);
	p->Enable(enable ? TRUE : FALSE);
}


void CModDoc::OnConvertToLinearVolume() { ConvertVolumeLaw(true); }
void CModDoc::OnConvertToChipVolume() { ConvertVolumeLaw(false); }


bool CModDoc::CanConvertVolumeLaw(SAMPLEINDEX sample, bool toLinear) const
{
	if(m_SndFile.GetType() != MOD_TYPE_MPT || !CanSwitch(m_SndFile.GetSample(sample), toLinear))
		return false;
	// Пересчитывать есть что, только если инструмент где-то играет.
	std::vector<char> used(std::max<size_t>(m_SndFile.GetNumInstruments(), m_SndFile.GetNumSamples()) + 1, 0);
	if(m_SndFile.GetNumInstruments())
	{
		for(INSTRUMENTINDEX ins = 1; ins <= m_SndFile.GetNumInstruments(); ins++)
			used[ins] = m_SndFile.IsSampleReferencedByInstrument(sample, ins);
	} else
	{
		used[sample] = 1;
	}
	const auto has = [&](size_t ins) { return ins < used.size() && used[ins]; };
	for(const auto &pattern : m_SndFile.Patterns)
		if(pattern.IsValid() && std::any_of(pattern.begin(), pattern.end(), [&](const ModCommand &m) { return !m.IsPcNote() && has(m.instr); }))
			return true;
	for(const auto &part : m_SndFile.m_timeline.parts)
		if(std::any_of(part.notes.begin(), part.notes.end(), [&](const auto &note) { return has(part.InstrumentOf(note)); }))
			return true;
	return false;
}


void CModDoc::AdoptSampleVolume(SAMPLEINDEX sample) { AdoptLinear(m_SndFile, {sample}, 0); }


void CModDoc::AdoptInstrumentVolume(INSTRUMENTINDEX instrument)
{
	if(instrument && instrument <= m_SndFile.GetNumInstruments() && m_SndFile.Instruments[instrument])
		AdoptLinear(m_SndFile, m_SndFile.Instruments[instrument]->GetSamples(), instrument);
}


void CModDoc::ConvertVolumeLaw(bool toLinear, SAMPLEINDEX only)
{
	if(m_SndFile.GetType() != MOD_TYPE_MPT)
		return;
	const char *Description = toLinear ? "Linear Volume" : "Chip Volume";
	CWaitCursor wait;
	Recalculation work(m_SndFile, toLinear, only);
	std::vector<SAMPLEINDEX> samples;
	size_t left = 0;
	for(SAMPLEINDEX smp = 1; smp <= m_SndFile.GetNumSamples(); smp++)
	{
		const ModSample &sample = m_SndFile.GetSample(smp);
		if(work.IsSwitched(smp))
			samples.push_back(smp);
		else if(IsChip(sample) && IsLinear(sample) != toLinear)
			left++;
	}
	if(samples.empty())
		return;
	{
		std::ostringstream f(std::ios::out | std::ios::binary);
		{
			CriticalSection cs;
			m_SndFile.SaveIT(f, mpt::PathString{}, false, m_SndFile.NeedsFmt());
		}
		const std::string data = std::move(f).str();
		auto copy = std::make_unique<CSoundFile>();
		if(!copy->Create(FileReader(mpt::byte_cast<mpt::const_byte_span>(mpt::as_span(data))), CSoundFile::loadNoPluginInstance))
			return;
		work.Listen(*copy);
		copy->Destroy();
	}
	work.Plan();

	std::vector<INSTRUMENTINDEX> instruments;
	for(INSTRUMENTINDEX ins = 1; ins <= m_SndFile.GetNumInstruments(); ins++)
		if(work.HasShapes(ins))
			instruments.push_back(ins);
	for(SAMPLEINDEX smp : samples)
		GetSampleUndo().PrepareUndo(smp, sundo_none, Description);
	for(INSTRUMENTINDEX ins : instruments)
		GetInstrumentUndo().PrepareUndo(ins, Description);
	PrepareUndoForAllPatterns(false, Description);
	Timeline::Data timeline = m_SndFile.m_timeline;
	{
		CriticalSection cs;
		for(INSTRUMENTINDEX ins : instruments)
			work.ApplyInstrument(ins);
		work.ApplySamples();
		work.ApplyPatterns();
		work.ApplyTimeline(timeline);
	}
	if(timeline != m_SndFile.m_timeline)
	{
		if(m_timelineWnd && ::IsWindow(m_timelineWnd->m_hWnd))
		{
			m_timelineWnd->ReplaceData(std::move(timeline));
		} else
		{
			CriticalSection cs;
			m_SndFile.SwapTimeline(timeline);
		}
	}
	for(SAMPLEINDEX smp : samples)
		UpdateOPLInstrument(smp);
	SetModified();
	UpdateAllViews(nullptr, SampleHint().Info().Data().Names());
	UpdateAllViews(nullptr, InstrumentHint().Info().Envelope());
	UpdateAllViews(nullptr, PatternHint().Data());
	if(only)
		return;
	CString message;
	message.Format(toLinear ? _T("%u instrument(s) switched to linear volume, note volumes recalculated.") : _T("%u instrument(s) switched to chip volume, note volumes recalculated."), static_cast<unsigned>(samples.size()));
	if(left)
	{
		CString more;
		more.Format(toLinear ? _T("\n%u instrument(s) were left as they are: their volume follows rules that a linear one cannot repeat.") : _T("\n%u instrument(s) were left as they are: the rules of their chip volume cannot be recalculated."), static_cast<unsigned>(left));
		message += more;
	}
	Reporting::Information(message, toLinear ? _T("Linear Volume") : _T("Chip Volume"));
}


OPENMPT_NAMESPACE_END
