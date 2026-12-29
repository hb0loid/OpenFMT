/*
 * AY8910.h
 * --------
 * Purpose: AY-3-8910 / YM2149 (SSG) tone, noise and envelope generators for chip instruments.
 * Notes  : The generator logic follows ymfm's ssg_engine (Aaron Giles, BSD-3-Clause): it runs
 *          at clock / 8, a tone toggles every period ticks, the 17-bit noise register shifts
 *          every 2 * period ticks, and the envelope steps every period ticks through 32 levels
 *          (YM2149) or 16 (AY-3-8910). Output changes are fed to band-limited step lanes, as
 *          the SN76489 does, so that square waves don't alias at the mixer's rate.
 *          Noise period, envelope period and envelope shape belong to the chip, not to a
 *          voice, exactly as on the hardware.
 */

#pragma once

#include "ModChannel.h"
#include "Snd_defs.h"
#include "ChannelScopes.h"
#include "ChipRoute.h"
#include "BlipKernel.h"
#include "PT3Tables.h"

OPENMPT_NAMESPACE_BEGIN

class AY8910
{
	static constexpr uint32 DefaultClock = PSGPatch::AYDefaultClock;  // MSX; the patch carries the real one

	// Уровни выхода по ymfm (из MAME), 0 — тишина. Амплитуда регистра n даёт
	// уровень 2n+1, огибающая — свои 32 ступени.
public:
	static constexpr uint16 Amplitude[32] =
	{
		    0,    32,    78,   141,   178,   222,   262,   306,
		  369,   441,   509,   585,   701,   836,   965,  1112,
		 1334,  1595,  1853,  2146,  2576,  3081,  3576,  4135,
		 5000,  6006,  7023,  8155,  9963, 11976, 14132, 16382
	};
	// AY-3-8910: 16 ступеней по замерам настоящего чипа (таблица Ay_Emul, ей
	// же играют zxtune и emu2149), верх совпадает с YM. Ступень n — уровни 2n и 2n+1.
	static constexpr uint16 AmplitudeAY[32] =
	{
		    0,     0,   209,   209,   303,   303,   443,   443,
		  655,   655,   969,   969,  1349,  1349,  2206,  2206,
		 2598,  2598,  4176,  4176,  5834,  5834,  7322,  7322,
		 9241,  9241, 11604, 11604, 13797, 13797, 16382, 16382
	};

private:
	using MacroState = PSGMacroState;

	struct Voice
	{
		std::shared_ptr<const PSGPatch> patch;
		CHANNELINDEX channel = CHANNELINDEX_INVALID;
		std::array<MacroState, PSGPatch::Count> macros;
		MacroState mode;
		bool keyed = false, released = false, gate = false, pending = false;
		int8 modeOverride = -1;  // Команда режима до следующей ноты
		uint8 mix = 1;           // Биты: 1 тон, 2 шум, 4 огибающая
		uint16 period = 1, counter = 0, lastPeriod = 0;
		bool high = false;
		std::array<MacroState, PSGPatch::EnvCount> envelope{};
		int32 autoNum = 0, autoDen = 0;
		uint32 autoPeriod = 0;  // Какой период огибающей записан последним
		uint8 volume = 15;     // Громкость трекера, 0–15
		uint8 amplitude = 0;   // Что сейчас в регистре амплитуды, 0–15
		int16 pitchOffset = 0;
		int32 slideOffset = 0;  // скольжение канала в единицах периода (ayPeriodPitch)
		int32 pan = 128;
		// См. FurnaceDirectPSGVolume.
		bool directVolume = false, volumeEnded = false, volumeReplaced = false;
		bool volumeUnknown = false;  // После перемотки: первая громкость — не смена громкости
		uint16 level = 0;      // Текущий выход голоса, по Amplitude
		double dc = 0;
		Blip::Lane lane;
	};

	struct Chip
	{
		std::array<Voice, 3> voices;
		uint32 clock = DefaultClock;
		bool ym = true;
		uint64 phase = 0;
		uint32 noise = 1;
		uint16 noiseCount = 0;
		uint8 noisePeriod = 0;
		uint8 noiseBase = 0;  // Период из команды шума: к нему прибавляют макросы ayNoiseRelative
		uint16 envPeriod = 0, envCount = 0;
		uint8 envShape = 0, envState = 0;
		bool envWritten = false;  // Макрос формы пишет в чип только изменения
		bool envSkipped = false;  // Огибающая уже переставлена после перемотки (SkipAhead)

		void RestartEnvelope()
		{
			envState = 0;
			envSkipped = false;
		}

		uint8 EnvelopeLevel()
		{
			const bool hold = envShape & 1, alternate = envShape & 2, attack = envShape & 4, cont = envShape & 8;
			if((hold || !cont) && envState >= 32)
			{
				envState = 32;
				return ((attack != alternate) && cont) ? 31 : 0;
			}
			bool up = attack;
			if(alternate && (envState & 32))
				up = !up;
			const uint8 step = envState & 31;
			const uint8 value = up ? step : static_cast<uint8>(31 - step);
			// У AY-3-8910 ступеней вдвое меньше: каждая держится два шага.
			return ym ? value : static_cast<uint8>(value | 1);
		}

		uint16 VoiceLevel(const Voice &voice)
		{
			const bool tone = !(voice.mix & 1) || voice.high;
			const bool noiseOn = !(voice.mix & 2) || (noise & 1);
			if(!tone || !noiseOn)
				return 0;
			const uint16 *amplitude = ym ? Amplitude : AmplitudeAY;
			if(voice.mix & 4)
				return amplitude[EnvelopeLevel()];
			return voice.amplitude ? amplitude[voice.amplitude * 2 + 1] : 0;
		}

		void Tick()
		{
			for(auto &voice : voices)
			{
				if(++voice.counter >= voice.period)
				{
					voice.high = !voice.high;
					voice.counter = 0;
				}
			}
			// Период шума в единицах clock / 16, мы идём на clock / 8.
			noiseCount++;
			if((noiseCount >> 1) >= noisePeriod && noiseCount != 1)
			{
				noise ^= ((noise ^ (noise >> 3)) & 1) << 17;
				noise >>= 1;
				noiseCount = 0;
			}
			if(++envCount >= envPeriod)
			{
				// Повторяющиеся формы идут по кругу из 64 шагов (бит 32 — вторая
				// половина для чередования), остальные встают на 32.
				if(envState < 32 || ((envShape & 8) && !(envShape & 1)))
					envState = static_cast<uint8>((envState + 1) & 63);
				envCount = 0;
			}
		}
	};

	std::array<Chip, 4> m_chips;
	std::array<Voice *, MAX_CHANNELS> m_channels{};
	uint32 m_rate;
	uint8 m_chipCount = 1;
	uint8 m_nextSteal = 0;
	uint32 m_voiceSteals = 0;

	Voice *Find(CHANNELINDEX c) const { return c < m_channels.size() ? m_channels[c] : nullptr; }

	Chip &ChipOf(const Voice *voice)
	{
		for(auto &chip : m_chips)
		{
			if(voice >= chip.voices.data() && voice < chip.voices.data() + chip.voices.size())
				return chip;
		}
		return m_chips[0];
	}

	Voice &PickVoice(CHANNELINDEX c)
	{
		if(Voice *own = Find(c); own != nullptr)
		{
			for(uint8 chip = 0; chip < m_chipCount; chip++)
			{
				for(auto &voice : m_chips[chip].voices)
				{
					if(&voice == own)
						return *own;
				}
			}
		}
		Voice *released = nullptr;
		for(uint8 chip = 0; chip < m_chipCount; chip++)
		{
			for(auto &voice : m_chips[chip].voices)
			{
				if(voice.channel == CHANNELINDEX_INVALID || (!voice.keyed && !voice.gate && !voice.pending))
					return voice;
				if(voice.released && !voice.pending && released == nullptr)
					released = &voice;
			}
		}
		if(released)
			return *released;
		const uint8 pick = static_cast<uint8>(m_nextSteal++ % (m_chipCount * 3));
		return m_chips[pick / 3].voices[pick % 3];
	}

	// Уровень голоса из громкости канала и макроса громкости.
	static uint8 VoiceAmplitude(const Voice &voice)
	{
		const int level = voice.volumeReplaced ? 15 : std::clamp(voice.macros[PSGPatch::Volume].value, 0, 15);
		if(const uint8 table = voice.patch->ayVolumeTable; table)
		{
			const int volume = std::min<int>(voice.volume, 15);
			if(table == 3)  // ProTracker 2
				return static_cast<uint8>(std::clamp((volume * 17 + (volume > 7 ? 1 : 0)) * level / 256, 0, 15));
			return (table == 1 ? PT3::Vol33_34 : PT3::Vol35)[volume * 16 + level];
		}
		return static_cast<uint8>(std::max(0, voice.volume + level - 15));
	}

	void SetMix(Voice &voice)
	{
		if(voice.modeOverride >= 0)
			voice.mix = static_cast<uint8>(voice.modeOverride & 7);
		else if(!voice.patch->ayMode.values.empty())
			voice.mix = static_cast<uint8>(voice.mode.value & 7);
		else
			voice.mix = voice.patch->ayDefaultMode & 7;
	}

public:
	explicit AY8910(uint32 rate) : m_rate(rate) {}
	void SetSampleRate(uint32 rate) { m_rate = rate; }
	bool HasChannel(CHANNELINDEX c) const { return Find(c) != nullptr; }
	uint32 GetVoiceSteals() const { return m_voiceSteals; }

	void Reset()
	{
		m_channels.fill(nullptr);
		m_chips = {};
		m_nextSteal = 0;
		m_voiceSteals = 0;
	}

	void SetChipCount(uint8 count) { m_chipCount = std::clamp<uint8>(count, 1, static_cast<uint8>(m_chips.size())); }

	void Patch(CHANNELINDEX c, std::shared_ptr<const PSGPatch> patch)
	{
		auto &voice = (m_chipCount > 1) ? PickVoice(c) : m_chips[std::min<uint8>(patch->chip, static_cast<uint8>(m_chips.size() - 1))].voices[std::min<uint8>(patch->lane, 2)];
		if(Find(c) != &voice)
		{
			if(voice.channel != CHANNELINDEX_INVALID && (voice.pending || ((voice.keyed || voice.gate) && !voice.released))
				&& m_voiceSteals != uint32_max)
				m_voiceSteals++;
			NoteCut(c, true);
			if(voice.channel != CHANNELINDEX_INVALID)
				NoteCut(voice.channel, true);
			voice.channel = c;
			m_channels[c] = &voice;
		}
		auto &chip = ChipOf(&voice);
		chip.clock = patch->ayClock ? patch->ayClock : DefaultClock;
		chip.ym = patch->ayYM;
		voice.patch = std::move(patch);
		voice.keyed = false;
		voice.pending = true;
		// Команда режима держится до следующей ноты. Сбрасываем здесь, а не при
		// ударе: удар приходит позже эффектов строки и стёр бы режим этой же строки.
		voice.modeOverride = -1;
	}

	bool MoveChannel(CHANNELINDEX from, CHANNELINDEX to)
	{
		auto *voice = Find(from);
		if(!voice)
			return false;
		if(from != to)
		{
			NoteCut(to, true);
			m_channels[from] = nullptr;
			m_channels[to] = voice;
			voice->channel = to;
		}
		return true;
	}

	bool NoteOff(CHANNELINDEX c)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		voice->pending = false;
		if(voice->released)
			return true;
		voice->released = true;
		const auto &patch = *voice->patch;
		voice->gate = voice->gate && patch.macros[PSGPatch::Volume].release < patch.macros[PSGPatch::Volume].values.size();
		const auto release = [](const PSGSequence &seq, MacroState &state)
		{
			if(seq.release < seq.values.size())
			{
				state.next = std::max<size_t>(state.next, seq.release + 1u);
				if(seq.instantRelease)
					state.wait = 0;
			}
		};
		for(size_t i = 0; i < PSGPatch::Count; i++)
			release(patch.macros[i], voice->macros[i]);
		release(patch.ayMode, voice->mode);
		for(size_t i = 0; i < PSGPatch::EnvCount; i++)
			release(patch.ayEnvelope[i], voice->envelope[i]);
		return true;
	}

	bool NoteCut(CHANNELINDEX c, bool unassign)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		voice->keyed = voice->released = voice->gate = voice->pending = false;
		if(unassign)
		{
			voice->channel = CHANNELINDEX_INVALID;
			voice->patch.reset();
			m_channels[c] = nullptr;
		}
		return true;
	}

	// Команды чипа: режим голоса, период шума, форма и период огибающей.
	void Mode(CHANNELINDEX c, uint8 mode)
	{
		if(auto *voice = Find(c); voice && voice->patch)
		{
			voice->modeOverride = static_cast<int8>(mode & 7);
			SetMix(*voice);
		}
	}
	void PeriodSlide(CHANNELINDEX c, int32 offset)
	{
		if(auto *voice = Find(c); voice != nullptr)
			voice->slideOffset = offset;
	}

	void NoisePeriod(CHANNELINDEX c, uint8 period)
	{
		if(auto *voice = Find(c))
			ChipOf(voice).noisePeriod = ChipOf(voice).noiseBase = period & 31;
	}
	void EnvelopeShape(CHANNELINDEX c, uint8 shape)
	{
		if(auto *voice = Find(c))
		{
			auto &chip = ChipOf(voice);
			chip.envShape = shape & 15;
			chip.RestartEnvelope();
		}
	}
	void EnvelopePeriod(CHANNELINDEX c, uint8 value, bool high)
	{
		if(auto *voice = Find(c))
		{
			auto &chip = ChipOf(voice);
			chip.envPeriod = high ? static_cast<uint16>((chip.envPeriod & 0xFF) | (value << 8)) : static_cast<uint16>((chip.envPeriod & 0xFF00) | value);
		}
	}

	void FurnaceState(CHANNELINDEX c, bool directVolume)
	{
		if(auto *voice = Find(c))
			voice->directVolume = directVolume;
	}

	bool Frequency(CHANNELINDEX c, uint32 milliHertz, bool keyOff)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		voice->pending = false;
		if(keyOff)
			NoteOff(c);
		if(!milliHertz || (!voice->gate && keyOff))
			return true;

		const auto &patch = *voice->patch;
		auto &chip = ChipOf(voice);
		const bool triggered = !keyOff && (!voice->keyed || voice->released);
		if(triggered)
		{
			voice->keyed = voice->gate = true;
			voice->released = false;
			voice->macros = {};
			voice->mode = {};
			voice->macros[PSGPatch::Volume].value = 15;
			for(size_t i = 0; i < PSGPatch::Count; i++)
				voice->macros[i].wait = patch.macros[i].delay;
			voice->mode.wait = patch.ayMode.delay;
			voice->envelope = {};
			for(size_t i = 0; i < PSGPatch::EnvCount; i++)
				voice->envelope[i].wait = patch.ayEnvelope[i].delay;
			voice->autoNum = patch.ayAutoNum;
			voice->autoDen = patch.ayAutoDen;
			voice->autoPeriod = 0;
			voice->pitchOffset = 0;
			voice->volumeReplaced = false;
			voice->volumeUnknown = false;
		}

		std::array<bool, PSGPatch::Count> changed{};
		voice->volumeEnded = voice->macros[PSGPatch::Volume].Ended(patch.macros[PSGPatch::Volume], voice->released);
		for(size_t i = 0; i < PSGPatch::Count; i++)
			changed[i] = voice->macros[i].Tick(patch.macros[i], voice->released);
		voice->mode.Tick(patch.ayMode, voice->released);
		SetMix(*voice);
		// Нота с огибающей перезапускает её формой из инструмента, как запись
		// регистра формы у драйверов.
		if(triggered && (voice->mix & 4) && patch.ayEnvShape < 16)
		{
			chip.envShape = patch.ayEnvShape;
			chip.RestartEnvelope();
		}
		std::array<bool, PSGPatch::EnvCount> envChanged{};
		for(size_t i = 0; i < PSGPatch::EnvCount; i++)
			envChanged[i] = voice->envelope[i].Tick(patch.ayEnvelope[i], voice->released);
		if(changed[PSGPatch::Reset] && voice->macros[PSGPatch::Reset].value == 1)
		{
			chip.envWritten = false;
			chip.RestartEnvelope();
		}
		if(envChanged[PSGPatch::EnvShape])
		{
			const uint8 shape = static_cast<uint8>(voice->envelope[PSGPatch::EnvShape].value & 15);
			if(!chip.envWritten || chip.envShape != shape)
			{
				chip.envShape = shape;
				chip.RestartEnvelope();
				chip.envWritten = true;
			}
		}
		if(envChanged[PSGPatch::EnvNumerator])
		{
			voice->autoNum = voice->envelope[PSGPatch::EnvNumerator].value;
			if(patch.ayEnvelope[PSGPatch::EnvDenominator].values.empty())
				voice->autoDen = 1;
		}
		if(envChanged[PSGPatch::EnvDenominator])
		{
			voice->autoDen = voice->envelope[PSGPatch::EnvDenominator].value;
			if(patch.ayEnvelope[PSGPatch::EnvNumerator].values.empty())
				voice->autoNum = 1;
		}
		if(envChanged[PSGPatch::EnvPeriod])
			chip.envPeriod = static_cast<uint16>(voice->envelope[PSGPatch::EnvPeriod].value);
		if(patch.ayNoiseRelative)
		{
			// Как у трекеров ZX: шум чипа — база из команды плюс смещение
			// макроса голоса, пока у голоса шум включён.
			if((voice->mix & 2) && !patch.macros[PSGPatch::Duty].values.empty())
				chip.noisePeriod = static_cast<uint8>((chip.noiseBase + voice->macros[PSGPatch::Duty].value) & 31);
		} else if(changed[PSGPatch::Duty])
		{
			chip.noisePeriod = static_cast<uint8>(std::clamp(voice->macros[PSGPatch::Duty].value, 0, 31));
		}

		const int32 arp = voice->macros[PSGPatch::Arpeggio].value;
		const bool fixed = ((arp < 0) != ((arp & 0x40000000) != 0));
		const int32 semitones = std::clamp(fixed ? (arp ^ 0x40000000) : arp, -128, 180);
		if(changed[PSGPatch::Pitch])
		{
			const int64 offset = voice->macros[PSGPatch::Pitch].value;
			const int64 pitch = offset + (patch.macros[PSGPatch::Pitch].relative ? voice->pitchOffset : 0);
			voice->pitchOffset = static_cast<int16>(std::clamp<int64>(pitch, -32768, 32767));
		}
		// Шкала нот — как у FM в этой сборке (Furnace: до первой октавы — C-4).
		const double pitchSemitones = patch.ayPeriodPitch ? 0.0 : voice->pitchOffset / 128.0;
		const double frequency = (fixed ? 16351.6 : milliHertz * 2.0) * std::exp2((semitones + pitchSemitones) / 12.0);
		double rawPeriod = chip.clock * 1000.0 / (16.0 * frequency);
		// Таблица нот трекера: C-1 этой сборки (32,7 Гц) — её первая нота.
		if(const double table = patch.AYTablePeriod(frequency); table > 0.0)
			rawPeriod = table;
		if(patch.ayPeriodPitch)
		{
			// Смещения макроса и слайдов канала — в единицах периода; как у
			// трекеров ZX, период по модулю 4096.
			const int32 sum = static_cast<int32>(std::lround(rawPeriod)) + voice->pitchOffset + voice->slideOffset;
			rawPeriod = std::max(1, sum & 0xFFF);
		}
		const uint16 period = static_cast<uint16>(std::lround(std::clamp(rawPeriod, 1.0, 4095.0)));
		if(triggered || voice->lastPeriod != period)
			voice->period = period;
		voice->lastPeriod = period;
		if(voice->autoNum > 0 && voice->autoDen > 0)
		{
			// Как у Furnace: пишется, когда меняются частота или отношение.
			const uint32 envelope = static_cast<uint32>(static_cast<int64>(period) * voice->autoDen / voice->autoNum) >> 4;
			if(envelope + 1 != voice->autoPeriod)
				chip.envPeriod = static_cast<uint16>(std::min<uint32>(envelope, 0xFFFF));
			voice->autoPeriod = envelope + 1;
		}
		voice->amplitude = VoiceAmplitude(*voice);
		return true;
	}

	// После перемотки: голос звучит уже frames выходных отсчётов. Меандр и огибающая
	// чипа встают на свои места сразу, без расчёта звука; фаза шума не слышна.
	bool SkipAhead(CHANNELINDEX c, uint64 frames)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		voice->volumeUnknown = true;
		auto &chip = ChipOf(voice);
		const uint64 ticks = frames * (chip.clock / 8u) / m_rate;
		const uint64 period = std::max<uint16>(voice->period, 1);
		const uint64 first = (voice->counter < period) ? period - voice->counter : 1;
		if(ticks < first)
		{
			voice->counter = static_cast<uint16>(voice->counter + ticks);
		} else
		{
			const uint64 rest = ticks - first;
			voice->counter = static_cast<uint16>(rest % period);
			if((rest / period) % 2 == 0)
				voice->high = !voice->high;
		}
		// Огибающая у чипа одна: её ведёт нота, которая запустила её последней.
		if(!chip.envSkipped)
		{
			chip.envSkipped = true;
			const uint64 envPeriod = std::max<uint16>(chip.envPeriod, 1);
			const uint64 total = chip.envCount + ticks, steps = total / envPeriod;
			chip.envCount = static_cast<uint16>(total % envPeriod);
			if((chip.envShape & 8) && !(chip.envShape & 1))
				chip.envState = static_cast<uint8>((chip.envState + steps) & 63);
			else
				chip.envState = static_cast<uint8>(std::min<uint64>(chip.envState + steps, 32));
		}
		return true;
	}

	// Громкость сменилась множителем поверх голоса, а не его уровнем.
	void LevelChanged(CHANNELINDEX c)
	{
		if(auto *voice = Find(c); voice && voice->directVolume && voice->volumeEnded && !voice->volumeUnknown)
			voice->volumeReplaced = true;
	}

	bool Volume(CHANNELINDEX c, uint8 volume, bool applyToModulator)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		if(!applyToModulator)
		{
			const uint8 level = static_cast<uint8>((volume * 15 + 31) / 63);
			if(level != voice->volume && voice->directVolume && voice->volumeEnded && !voice->volumeUnknown)
				voice->volumeReplaced = true;
			voice->volumeUnknown = false;
			voice->volume = level;
			if(voice->patch)
				voice->amplitude = VoiceAmplitude(*voice);
		}
		return true;
	}

	bool Pan(CHANNELINDEX c, int32 pan)
	{
		auto *voice = Find(c);
		if(!voice)
			return false;
		voice->pan = std::clamp<int32>(pan, 0, 256);
		return true;
	}

	void Mix(int32 *target, size_t count, uint32 factor, const ModChannel *channels, uint16 chipVolume, const float *gains, ChannelScopes *scopes = nullptr, const ChipRoute *route = nullptr)
	{
		for(auto &chip : m_chips)
		{
			std::array<double, 3> left{}, right{};
			std::array<bool, 3> on{};
			bool assigned = false;
			for(size_t lane = 0; lane < 3; lane++)
			{
				auto &voice = chip.voices[lane];
				if(voice.channel == CHANNELINDEX_INVALID)
					continue;
				assigned = true;
				on[lane] = voice.gate && !channels[voice.channel].dwFlags[CHN_MUTE | CHN_SYNCMUTE];
				if(!on[lane])
					continue;
				// Огибающая громкость регистра не читает, а трекер её задаёт:
				// на огибающей громкость канала — множитель поверх.
				// (У трекеров ZX громкость канала огибающую не трогает.)
				const double trackerGain = ((voice.mix & 4) && !voice.patch->ayVolumeTable && !voice.patch->ayFullEnvelope) ? std::clamp(voice.volume, uint8(0), uint8(15)) / 15.0 : 1.0;
				// Уровень — как SSG против FM в YM2608 у libvgm: сверено по 15 трекам
				// PC-98 без FM и ритма, у всех расхождение одно и то же.
				const double gain = trackerGain * (33800000.0 / (65536.0 * 256.0)) * factor
					* voice.patch->mixGain * chipVolume / ChipVolumeUnity * gains[voice.channel];
				left[lane] = gain * std::min<int32>(256 - voice.pan, 128) / 128.0;
				right[lane] = gain * std::min<int32>(voice.pan, 128) / 128.0;
			}
			if(!assigned)
				continue;
			const uint64 tickRate = chip.clock / 8u;
			for(size_t i = 0; i < count; i++)
			{
				chip.phase += tickRate;
				while(chip.phase >= m_rate)
				{
					chip.phase -= m_rate;
					chip.Tick();
					const double position = std::clamp(1.0 - static_cast<double>(chip.phase) / tickRate, 0.0, 0.999999);
					for(size_t lane = 0; lane < 3; lane++)
					{
						auto &voice = chip.voices[lane];
						const uint16 level = on[lane] ? chip.VoiceLevel(voice) : 0;
						if(level != voice.level)
						{
							voice.lane.Add((static_cast<int>(level) - static_cast<int>(voice.level)) / 16382.0, position);
							voice.level = level;
						}
					}
				}
				for(size_t lane = 0; lane < 3; lane++)
				{
					auto &voice = chip.voices[lane];
					const double signal = voice.lane.Pop();
					if(on[lane])
						voice.dc += 0.002 * (signal - voice.dc);
					else
						voice.dc = signal;
					const double out = signal - voice.dc;
					// Голос канала с плагином — во вход плагина.
					int32 *dest = route ? route->For(voice.channel) : target;
					dest[2 * i] += static_cast<int32>(out * left[lane]);
					dest[2 * i + 1] += static_cast<int32>(out * right[lane]);
					if(scopes != nullptr && voice.channel != CHANNELINDEX_INVALID)
						scopes->Add(voice.channel, i, static_cast<float>(out * left[lane] / 134217728.0), static_cast<float>(out * right[lane] / 134217728.0));
				}
			}
		}
	}
};

OPENMPT_NAMESPACE_END
