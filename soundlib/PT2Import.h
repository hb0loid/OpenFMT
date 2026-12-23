/*
 * PT2Import.h
 * -----------
 * Purpose: ProTracker 2 (ZX Spectrum) module -> editable OpenFMT module.
 * Notes  : Included once, from Load_vgm.cpp, after PT3Import.h. Patterns keep
 *          the rows of the module; PT2 samples become AY instrument macros
 *          (level through the PT2 volume formula, tone offset in period units,
 *          noise over the noise base, tone/noise masks), ornaments become
 *          arpeggio macros. One instrument per used sample, ornament, envelope
 *          flag and channel. Effects: speed, envelope shape and period, noise
 *          addon (as the chip noise base), glissando (portamento) and glissando
 *          to note (tone portamento) in AY period units. The exact register log
 *          is PT2Render.h.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "PT2Render.h"

OPENMPT_NAMESPACE_BEGIN

namespace PT2
{

struct InstrumentKey
{
	uint8 sample, ornament, envelope, lane;
	auto operator<=>(const InstrumentKey &) const = default;
};

inline bool SampleUsesNoise(const Module &mod, int sample)
{
	const int size = mod.Sample(sample).size;
	for(int i = 0; i < size; i++)
	{
		if(!mod.Line(sample, i).noiseMask)
			return true;
	}
	return false;
}

inline std::shared_ptr<PSGPatch> MakePatch(const Module &mod, const InstrumentKey &key, uint16 mixGain)
{
	auto patch = std::make_shared<PSGPatch>();
	patch->ay = true;
	patch->ayYM = false;
	patch->ayClock = 1773400;
	patch->lane = key.lane;
	patch->chip = 0;
	patch->mixGain = mixGain;
	patch->ayVolumeTable = 3;
	patch->ayPeriodPitch = true;
	patch->ayNoiseRelative = true;
	patch->ayNoteTable.assign(TABLE_PROTRACKER2, TABLE_PROTRACKER2 + 96);
	patch->ayDefaultMode = 1;
	patch->ayEnvShape = 0xFF;

	const Object smp = mod.Sample(key.sample);
	const int size = smp.size, loop = std::min(smp.loop, std::max(size - 1, 0));
	const auto line = [&](int pos) { return mod.Line(key.sample, pos); };

	patch->macros[PSGPatch::Volume] = PT3::UnrollMacro(size, loop, 0, [&](int pos, bool) -> std::pair<int32, int64>
	{
		return {line(pos).level, 0};
	});
	if(patch->macros[PSGPatch::Volume].values.empty())
		patch->macros[PSGPatch::Volume].values = {0};

	patch->ayMode = PT3::UnrollMacro(size, loop, 0, [&](int pos, bool) -> std::pair<int32, int64>
	{
		const auto l = line(pos);
		return {(l.toneMask ? 0 : 1) | (l.noiseMask ? 0 : 2) | (key.envelope ? 4 : 0), 0};
	});

	// Высота: смещение периода строки (без накопления). Макрос относительный:
	// шаг — разница с прошлой строкой, состояние — прошлое значение.
	bool anyTone = false;
	for(int i = 0; i < size; i++)
		anyTone = anyTone || line(i).vibrato;
	if(anyTone)
	{
		int prev = 0;
		patch->macros[PSGPatch::Pitch] = PT3::UnrollMacro(size, loop, 0, [&](int pos, bool peek) -> std::pair<int32, int64>
		{
			const int value = line(pos).vibrato;
			const int delta = value - prev;
			const int64 state = prev;
			if(!peek)
				prev = value;
			return {delta, state};
		});
		patch->macros[PSGPatch::Pitch].relative = true;
	}

	// Шум: значение строки над базой (добавка канала — база шума чипа).
	if(SampleUsesNoise(mod, key.sample))
	{
		patch->macros[PSGPatch::Duty] = PT3::UnrollMacro(size, loop, 0, [&](int pos, bool) -> std::pair<int32, int64>
		{
			const auto l = line(pos);
			return {l.noiseMask ? 0 : l.noise, 0};
		});
	}

	const Object orn = mod.Ornament(key.ornament);
	bool anyArp = false;
	for(int i = 0; i < orn.size; i++)
		anyArp = anyArp || mod.OrnamentLine(key.ornament, i);
	if(anyArp)
	{
		patch->macros[PSGPatch::Arpeggio] = PT3::UnrollMacro(orn.size, std::min(orn.loop, orn.size - 1), 0, [&](int pos, bool) -> std::pair<int32, int64>
		{
			return {mod.OrnamentLine(key.ornament, pos), 0};
		});
	}
	return patch;
}

}  // namespace PT2


bool CSoundFile::ReadPT2Structure(const std::vector<uint8> &data, ModLoadingFlags loadFlags)
{
	using namespace PT2;
	if(!IsPT2(data.data(), data.size()))
		return false;
	if(loadFlags == onlyVerifyHeader)
		return true;
	Module mod;
	mod.data = data.data();
	mod.size = data.size();
	const auto positions = Positions(data.data(), data.size());
	if(positions.empty())
		return false;

	constexpr CHANNELINDEX Channels = 3;
	InitializeGlobals(MOD_TYPE_MPT, Channels);
	m_SongFlags.set(SONG_IMPORTED);
	m_SongFlags.set(SONG_LINEARSLIDES);
	// Скольжения AY — в единицах периода, до цели портаменто.
	m_furnaceSlides = FurnaceChipUnits | FurnaceStopAtTarget;
	m_playBehaviour = GetDefaultPlaybackBehaviour(MOD_TYPE_MPT);
	m_playBehaviour.set(kITPortamentoSwapResetsPos);
	m_nSamplePreAmp = m_nVSTiVolume = 48;
	m_nTempoMode = TempoMode::Classic;
	Order().SetDefaultTempo(TEMPO(125.0));  // тик 20 мс — кадр ZX
	Order().SetDefaultSpeed(std::max<uint8>(data[0], 1));
	m_songName = Title(data.data());
	for(CHANNELINDEX c = 0; c < Channels; c++)
	{
		ChnSettings[c].szName = std::string("AY ") + static_cast<char>('A' + c);
		ChnSettings[c].nPan = static_cast<uint16>(c * 128);
#ifdef OPENFMT_CHANNEL_LOOK
		ChnSettings[c].color = 0x7AC86Au;
		ChnSettings[c].effectColumns = 2;
#endif
	}

	std::map<InstrumentKey, INSTRUMENTINDEX> instruments;
	const auto instrumentFor = [&](const InstrumentKey &key) -> INSTRUMENTINDEX
	{
		if(auto it = instruments.find(key); it != instruments.end())
			return it->second;
		if(m_nSamples >= MAX_SAMPLES - 1 || m_nInstruments >= MAX_INSTRUMENTS - 1)
			return 0;
		const SAMPLEINDEX smp = ++m_nSamples;
		ModSample &smpl = Samples[smp];
		smpl.Initialize(MOD_TYPE_MPT);
		smpl.SetAdlib(true);
		smpl.uFlags.set(SMP_NODEFAULTVOLUME);
		// Стерео ABC и уровень как у лога: B на 60 %, всё на 2,5 дБ громче libvgm.
		smpl.psg = MakePatch(mod, key, static_cast<uint16>(256 * 1.334 * (key.lane == 1 ? 0.6 : 1.0) + 0.5));
		std::string name = "Sample " + std::to_string(key.sample);
		if(key.ornament)
			name += " orn " + std::to_string(key.ornament);
		if(key.envelope)
			name += " env";
		name += std::string(" (") + static_cast<char>('A' + key.lane) + ")";
		m_szNames[smp] = name;
		const INSTRUMENTINDEX ins = ++m_nInstruments;
		if(auto *instrument = AllocateInstrument(ins, smp); instrument != nullptr)
		{
			instrument->name = name;
			instrument->midiPWD = 1;
		}
		instruments[key] = ins;
		return ins;
	};

	const auto volumeColumn = [](int volume)
	{
		for(int v = 64; v >= 0; v--)
		{
			if((v * 15 + 31) / 63 == volume)
				return static_cast<ModCommand::VOL>(v);
		}
		return static_cast<ModCommand::VOL>(0);
	};

	Player player(mod);
	std::array<int, Channels> shownVolume, shownInstrument;
	shownVolume.fill(-1);
	shownInstrument.fill(-1);
	std::array<bool, Channels> sliding{};
	int shownNoise = 0, shownEnvelope = -1, tempo = std::max<int>(data[0], 1);
	const size_t loopPosition = std::min<size_t>(data[2], positions.size() - 1);

	std::vector<std::vector<std::array<ModCommand, Channels>>> patterns;
	std::vector<PATTERNINDEX> orderPatterns;
	for(size_t p = 0; p < positions.size(); p++)
	{
		std::vector<std::array<ModCommand, Channels>> rows;
		ForEachLine(mod, positions[p], [&](int, const std::array<Cell, Channels> &cells, const std::array<bool, Channels> &parsed)
		{
			std::array<ModCommand, Channels> row{};
			std::vector<std::pair<EffectCommand, uint8>> global;
			for(CHANNELINDEX c = 0; c < Channels; c++)
			{
				const Cell &cell = cells[c];
				auto &ch = player.chans[c];
				const auto before = std::make_tuple(ch.sampleNum, ch.ornamentNum, ch.envelope);
				player.ApplyCell(cell, ch);
				for(const auto &cmd : cell.cmds)
				{
					if(cmd.type == Cmd::Tempo && cmd.p1)
					{
						tempo = cmd.p1;
						global.push_back({CMD_SPEED, static_cast<uint8>(tempo)});
					} else if(cmd.type == Cmd::Envelope)
					{
						global.push_back({CMD_SSG_ENV_SHAPE, static_cast<uint8>(cmd.p1 & 15)});
						const int envelope = cmd.p2 & 0xFFFF;
						if(envelope != shownEnvelope)
						{
							if((envelope >> 8) != ((shownEnvelope >> 8) & 0xFF) || shownEnvelope < 0)
								global.push_back({CMD_SSG_ENV_HI, static_cast<uint8>(envelope >> 8)});
							global.push_back({CMD_SSG_ENV_LO, static_cast<uint8>(envelope & 0xFF)});
							shownEnvelope = envelope;
						}
					}
				}
				ModCommand &m = row[c];
				const InstrumentKey key{static_cast<uint8>(ch.sampleNum & 31), static_cast<uint8>(ch.ornamentNum & 15), static_cast<uint8>(ch.envelope ? 1 : 0), static_cast<uint8>(c)};
				if(cell.note >= 0 && cell.enabled)
				{
					m.note = static_cast<ModCommand::NOTE>(NOTE_MIN + 12 + std::clamp(cell.note, 0, 95));
					// Нота PT2 всегда перезапускает сэмпл и орнамент, и с глиссом тоже.
					const INSTRUMENTINDEX ins = instrumentFor(key);
					m.instr = static_cast<ModCommand::INSTR>(ins);
					shownInstrument[c] = ins;
				} else if(cell.hasEnabled && !cell.enabled)
				{
					m.note = NOTE_NOTECUT;
				} else if(ch.enabled && (cell.sample >= 0 || cell.ornament >= 0 || before != std::make_tuple(ch.sampleNum, ch.ornamentNum, ch.envelope)))
				{
					// Сэмпл или орнамент без ноты начинаются сначала; огибающая — свой инструмент.
					const INSTRUMENTINDEX ins = instrumentFor(key);
					m.instr = static_cast<ModCommand::INSTR>(ins);
					shownInstrument[c] = ins;
				}
				if(ch.volume != shownVolume[c] && (m.IsNote() || ch.enabled))
				{
					m.volcmd = VOLCMD_VOLUME;
					m.vol = volumeColumn(ch.volume);
					shownVolume[c] = ch.volume;
				}
				if(!parsed[c])
					continue;
				// Глиссандо PT2 — шаг периода каждый кадр, пока его не сбросит
				// нота, пауза или команда «без глисса».
				bool slideSet = false;
				for(const auto &cmd : cell.cmds)
				{
					const uint8 speed = static_cast<uint8>(std::clamp(std::abs(cmd.p2), 1, 0xFF));
					if(cmd.type == Cmd::Gliss)
					{
						m.SetEffect(0, cmd.p2 < 0 ? CMD_PORTAMENTOUP : CMD_PORTAMENTODOWN, cmd.p2 ? speed : uint8(0));
						sliding[c] = cmd.p2 != 0;
						slideSet = true;
					} else if(cmd.type == Cmd::GlissNote && cell.note >= 0)
					{
						m.SetEffect(0, CMD_TONEPORTAMENTO, speed);
						sliding[c] = true;
						slideSet = true;
					}
				}
				if(!slideSet && sliding[c] && (cell.hasEnabled || cell.Has(Cmd::NoGliss)))
				{
					m.SetEffect(0, CMD_PORTAMENTOUP, 0);
					sliding[c] = false;
				}
			}
			// Шум чипа пишет последний канал с шумом: его добавка — база шума.
			int noise = shownNoise;
			for(CHANNELINDEX c = 0; c < Channels; c++)
			{
				const auto &ch = player.chans[c];
				if(ch.enabled && SampleUsesNoise(mod, ch.sampleNum))
					noise = ch.noiseAdd & 31;
			}
			if(noise != shownNoise)
			{
				shownNoise = noise;
				global.push_back({CMD_SSG_NOISE, static_cast<uint8>(shownNoise)});
			}
			for(const auto &[cmd, param] : global)
			{
				bool placed = false;
				// Сначала звучащие каналы: команды чипа движок применяет через голос канала.
				for(int pass = 0; pass < 3 && !placed; pass++)
				{
					for(CHANNELINDEX c = 0; c < Channels && !placed; c++)
					{
						if(pass == 0 && !(player.chans[c].enabled && shownInstrument[c] >= 0))
							continue;
						if(pass == 1 && shownInstrument[c] < 0)
							continue;
						for(uint8 slot = 1; slot < ModCommand::Effects() && !placed; slot++)
						{
							if(row[c].GetEffect(slot).first == CMD_NONE)
							{
								row[c].SetEffect(slot, cmd, param);
								placed = true;
							}
						}
					}
				}
			}
			rows.push_back(row);
			for(int f = 0; f < tempo; f++)
				player.Frame();
			return true;
		});
		if(rows.empty())
			rows.resize(1);
		size_t index = 0;
		while(index < patterns.size() && !(patterns[index].size() == rows.size() && std::equal(rows.begin(), rows.end(), patterns[index].begin())))
			index++;
		if(index == patterns.size())
			patterns.push_back(std::move(rows));
		orderPatterns.push_back(static_cast<PATTERNINDEX>(index));
	}

	if(loadFlags & loadPatternData)
	{
		std::vector<PATTERNINDEX> made(patterns.size(), PATTERNINDEX_INVALID);
		for(size_t i = 0; i < patterns.size(); i++)
		{
			const PATTERNINDEX pat = Patterns.InsertAny(static_cast<ROWINDEX>(patterns[i].size()));
			if(pat == PATTERNINDEX_INVALID)
				break;
			made[i] = pat;
			for(ROWINDEX r = 0; r < patterns[i].size(); r++)
			{
				for(CHANNELINDEX c = 0; c < Channels; c++)
					*Patterns[pat].GetpModCommand(r, c) = patterns[i][r][c];
			}
		}
		Order().resize(static_cast<ORDERINDEX>(std::min<size_t>(orderPatterns.size(), MAX_ORDERS)));
		for(ORDERINDEX o = 0; o < Order().size(); o++)
			Order()[o] = made[orderPatterns[o]];
		Order().SetRestartPos(static_cast<ORDERINDEX>(loopPosition));
	}

	m_modFormat.formatName = UL_("ProTracker 2");
	m_modFormat.type = UL_("pt2");
	m_modFormat.madeWithTracker = UL_("ProTracker 2");
	m_modFormat.charset = mpt::Charset::CP437;
	return true;
}

OPENMPT_NAMESPACE_END
