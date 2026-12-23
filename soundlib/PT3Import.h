/*
 * PT3Import.h
 * -----------
 * Purpose: ProTracker 3 / Vortex Tracker II module -> editable OpenFMT module.
 * Notes  : Included once, from Load_vgm.cpp. Patterns keep the rows of the
 *          module; PT3 samples become AY instrument macros (volume through the
 *          PT3 volume table, tone offset in period units, noise offset over the
 *          noise base, tone/noise/envelope masks), ornaments become arpeggio
 *          macros. One instrument per used sample, ornament, start positions
 *          (sample and ornament offsets), envelope flag and
 *          channel. Effects: speed, envelope shape and period, noise base,
 *          glissando (portamento) and glissando to note (tone portamento) in
 *          AY period units, PT3 vibrato (tremor). The exact register log is
 *          PT3Render.h.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "PT3Render.h"

#include <cmath>
#include <map>
#include <set>

OPENMPT_NAMESPACE_BEGIN

namespace PT3
{

// Одна строка сэмпла PT3.
struct SampleLine
{
	bool envMask, toneMask, noiseMask, keepNoiseEnv, keepTone;
	int noiseEnvOffset, volSlide, level, toneOffset;
};

inline SampleLine ReadSampleLine(const Module &mod, size_t sample, int pos)
{
	const size_t line = sample + 2 + 4 * (pos & 63);
	const uint8 b0 = mod.Byte(line), b1 = mod.Byte(line + 1);
	SampleLine l;
	l.envMask = b0 & 1;
	l.toneMask = b1 & 0x10;
	l.keepNoiseEnv = b1 & 0x20;
	l.keepTone = b1 & 0x40;
	l.noiseMask = b1 & 0x80;
	l.noiseEnvOffset = (b0 >> 1) & 31;
	if(l.noiseEnvOffset & 16)
		l.noiseEnvOffset -= 32;
	l.volSlide = (b0 & 0x80) ? ((b0 & 0x40) ? 1 : -1) : 0;
	l.level = b1 & 15;
	l.toneOffset = static_cast<int16>(mod.LE16(line + 2));
	return l;
}

// Макрос из последовательности с состоянием: шаги идут, пока пара
// (позиция в сэмпле, состояние) не повторится — там и петля. Накопления
// PT3 (слайд громкости, тона, шума) так ложатся в макрос точно, пока
// влезают в 255 шагов.
template<typename StepFunc>
inline PSGSequence UnrollMacro(int size, int loop, int start, StepFunc step)
{
	PSGSequence seq;
	if(size <= 0)
		return seq;
	std::map<std::pair<int, int64>, size_t> seen;
	int pos = start;  // смещение сэмпла/орнамента (команды 4, 5)
	for(size_t t = 0; t < 255; t++)
	{
		const auto [value, state] = step(pos, true);
		const auto key = std::make_pair(pos, state);
		if(auto it = seen.find(key); it != seen.end())
		{
			seq.loop = static_cast<uint8>(it->second);
			return seq;
		}
		seen[key] = t;
		seq.values.push_back(value);
		step(pos, false);  // применить шаг к состоянию
		pos = (pos + 1 >= size) ? std::clamp(loop, 0, size - 1) : pos + 1;
	}
	// Не повторилось за 255 шагов: держим последний.
	seq.loop = 254;
	return seq;
}

struct InstrumentKey
{
	uint8 sample, ornament, envelope, lane;
	uint8 sampleStart = 0, ornamentStart = 0;  // позиции начала
	uint8 chip = 0;  // TurboSound: второй AY
	auto operator<=>(const InstrumentKey &) const = default;
};

inline std::shared_ptr<PSGPatch> MakePatch(const Module &mod, const InstrumentKey &key, uint16 mixGain)
{
	auto patch = std::make_shared<PSGPatch>();
	patch->ay = true;
	patch->ayYM = false;
	patch->ayClock = 1773400;
	patch->lane = key.lane;
	patch->chip = key.chip;
	patch->mixGain = mixGain;
	patch->ayVolumeTable = mod.version <= 4 ? 1 : 2;
	patch->ayPeriodPitch = true;
	patch->ayNoiseRelative = true;
	patch->ayNoteTable.assign(mod.table, mod.table + 96);
	patch->ayDefaultMode = 1;
	patch->ayEnvShape = 0xFF;

	const size_t smp = mod.SampleOffset(key.sample);
	const int smpLoop = mod.Byte(smp), smpSize = mod.Byte(smp + 1);
	// Строки — по модулю 64, как в плеере ZX.
	std::vector<SampleLine> lines;
	for(int i = 0; i < 64; i++)
		lines.push_back(ReadSampleLine(mod, smp, i));
	const int size = smpSize;
	const int loop = std::min(smpLoop, std::max(size - 1, 0));
	const int start = key.sampleStart;
	const auto line = [&](int pos) -> const SampleLine & { return lines[pos & 63]; };

	// Громкость: уровень строки плюс накопленный слайд (−15…15).
	int volSlide = 0;
	patch->macros[PSGPatch::Volume] = UnrollMacro(size, loop, start, [&](int pos, bool peek) -> std::pair<int32, int64>
	{
		const int slide = std::clamp(volSlide + line(pos).volSlide, -15, 15);
		if(!peek)
			volSlide = slide;
		return {std::clamp(slide + line(pos).level, 0, 15), volSlide};
	});
	if(patch->macros[PSGPatch::Volume].values.empty())
		patch->macros[PSGPatch::Volume].values = {0};

	// Режим: биты тона, шума и огибающей по маскам строки.
	patch->ayMode = UnrollMacro(size, loop, start, [&](int pos, bool) -> std::pair<int32, int64>
	{
		const auto &l = line(pos);
		return {(l.toneMask ? 0 : 1) | (l.noiseMask ? 0 : 2) | ((key.envelope && !l.envMask) ? 4 : 0), 0};
	});

	// Высота: смещение периода с накоплением. Макрос относительный: шаг —
	// разница с прошлым тиком, состояние — накопитель против прошлого значения.
	bool anyTone = false;
	for(int i = 0; i < std::min(size, 64); i++)
		anyTone = anyTone || lines[i].toneOffset || lines[i].keepTone;
	if(anyTone)
	{
		int acc = 0, prev = 0;
		patch->macros[PSGPatch::Pitch] = UnrollMacro(size, loop, start, [&](int pos, bool peek) -> std::pair<int32, int64>
		{
			const int value = line(pos).toneOffset + acc;
			const int64 state = acc - prev;
			if(!peek)
			{
				if(line(pos).keepTone)
					acc = value;
				const int delta = value - prev;
				prev = value;
				return {delta, state};
			}
			return {value - prev, state};
		});
		patch->macros[PSGPatch::Pitch].relative = true;
	}

	// Шум: смещение к базе, с накоплением (по модулю 32).
	bool anyNoise = false;
	for(int i = 0; i < std::min(size, 64); i++)
		anyNoise = anyNoise || !lines[i].noiseMask;
	if(anyNoise)
	{
		int sliding = 0;
		patch->macros[PSGPatch::Duty] = UnrollMacro(size, loop, start, [&](int pos, bool peek) -> std::pair<int32, int64>
		{
			const auto &l = line(pos);
			const int state = sliding & 31;
			if(l.noiseMask)
				return {0, state};
			const int value = l.noiseEnvOffset + sliding;
			if(!peek && l.keepNoiseEnv)
				sliding = value;
			return {value & 31, state};
		});
	}

	// Орнамент — арпеджио.
	const size_t orn = mod.OrnamentOffset(key.ornament);
	const int ornLoop = mod.Byte(orn), ornSize = mod.Byte(orn + 1);
	bool anyArp = false;
	for(int i = 0; i < ornSize; i++)
		anyArp = anyArp || mod.Byte(orn + 2 + i);
	if(anyArp)
	{
		patch->macros[PSGPatch::Arpeggio] = UnrollMacro(ornSize, std::min(ornLoop, ornSize - 1), key.ornamentStart, [&](int pos, bool) -> std::pair<int32, int64>
		{
			return {static_cast<int8>(mod.Byte(orn + 2 + (pos & 0xFF))), 0};
		});
	}
	return patch;
}

}  // namespace PT3


namespace PT3
{

// Строки модуля по позициям: темп каждой строки (для сверки подмодулей TurboSound).
inline std::vector<std::pair<size_t, int>> RowTimeline(const Module &mod)
{
	std::vector<std::pair<size_t, int>> rows;
	const auto positions = Positions(mod);
	int tempo = std::max(1, int(mod.Byte(100)));
	for(size_t p = 0; p < positions.size(); p++)
	{
		const size_t patBase = mod.LE16(103) + positions[p] * 6;
		std::array<size_t, 3> chanPos;
		std::array<int, 3> skip{}, period{};
		for(int c = 0; c < 3; c++)
			chanPos[c] = mod.LE16(patBase + 2 * c);
		for(int line = 0; line < 256; line++)
		{
			if(skip[0] == 0 && mod.Byte(chanPos[0]) == 0x00)
				break;
			for(int c = 0; c < 3; c++)
			{
				if(skip[c] > 0)
				{
					skip[c]--;
					continue;
				}
				bool end = false;
				const Cell cell = ParseCell(mod, chanPos[c], period[c], end);
				skip[c] = period[c];
				for(const auto &cmd : cell.cmds)
				{
					if(cmd.type == Cmd::Tempo && cmd.p1)
						tempo = cmd.p1;
				}
			}
			rows.push_back({p, tempo});
		}
	}
	return rows;
}

}  // namespace PT3


bool CSoundFile::ReadPT3Structure(const std::vector<uint8> &data, ModLoadingFlags loadFlags)
{
	using namespace PT3;
	if(!IsPT3(data.data(), data.size()))
		return false;
	// TurboSound: второй AY — второй модуль контейнера или зеркальные паттерны.
	const TurboSound ts = FindTurboSound(data.data(), data.size());
	const int chips = ts.Active() ? 2 : 1;
	std::array<Module, 2> mods;
	mods[0] = LoadModule(data.data(), ts.Container() ? ts.size1 : data.size());
	mods[1] = ts.Container() ? LoadModule(data.data() + ts.size1, ts.size2) : mods[0];
	const auto positions = Positions(mods[0]);
	const auto positions2 = ts.Container() ? Positions(mods[1]) : positions;
	if(positions.empty())
		return false;
	// Подмодули контейнера ложатся в общие строки, только если идут в ногу:
	// строки позиций и темп совпадают. Иначе — точный лог (false).
	if(ts.Container() && (positions2.size() != positions.size() || RowTimeline(mods[0]) != RowTimeline(mods[1])))
		return false;
	if(loadFlags == onlyVerifyHeader)
		return true;

	const CHANNELINDEX Channels = static_cast<CHANNELINDEX>(3 * chips);
	InitializeGlobals(MOD_TYPE_MPT, Channels);
	m_SongFlags.set(SONG_IMPORTED);
	m_SongFlags.set(SONG_LINEARSLIDES);
	// Скольжения AY — в единицах периода, до цели портаменто.
	m_furnaceSlides = FurnaceChipUnits | FurnaceStopAtTarget;
	m_playBehaviour = GetDefaultPlaybackBehaviour(MOD_TYPE_MPT);
	// Глисс к ноте со сменой сэмпла в PT3 скользит дальше и играет новый сэмпл сначала.
	m_playBehaviour.set(kITPortamentoSwapResetsPos);
	m_nSamplePreAmp = m_nVSTiVolume = 48;
	m_nTempoMode = TempoMode::Classic;
	Order().SetDefaultTempo(TEMPO(125.0));  // тик 20 мс — кадр ZX
	Order().SetDefaultSpeed(std::max<uint8>(data[100], 1));

	auto trim = [](const uint8 *p, size_t n)
	{
		std::string s(reinterpret_cast<const char *>(p), n);
		s.erase(std::find(s.begin(), s.end(), '\0'), s.end());
		while(!s.empty() && s.back() == ' ')
			s.pop_back();
		return s;
	};
	m_songName = trim(data.data() + 30, 32);
	m_songArtist = mpt::ToUnicode(mpt::Charset::CP437, trim(data.data() + 66, 32));
	for(CHANNELINDEX c = 0; c < Channels; c++)
	{
		ChnSettings[c].szName = std::string(c >= 3 ? "AY2 " : "AY ") + static_cast<char>('A' + c % 3);
		ChnSettings[c].nPan = static_cast<uint16>(c % 3 * 128);
#ifdef OPENFMT_CHANNEL_LOOK
		ChnSettings[c].color = 0x7AC86Au;
		ChnSettings[c].effectColumns = 2;
#endif
	}

	// Инструменты заводятся по мере надобности.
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
		// Стерео ABC и уровень как у (б): B на 60 %, всё на 2,5 дБ громче libvgm;
		// TurboSound у zxtune — среднее двух чипов.
		smpl.psg = MakePatch(mods[key.chip], key, static_cast<uint16>(256 * 1.334 * (key.lane == 1 ? 0.6 : 1.0) / chips + 0.5));
		std::string name = "Sample " + std::to_string(key.sample);
		if(key.sampleStart)
			name += "+" + std::to_string(key.sampleStart);
		if(key.ornament)
			name += " orn " + std::to_string(key.ornament);
		if(key.ornamentStart)
			name += "+" + std::to_string(key.ornamentStart);
		if(key.envelope)
			name += " env";
		name += std::string(" (") + (key.chip ? "AY2 " : "") + static_cast<char>('A' + key.lane) + ")";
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

	// Громкость 0–15 в колонке громкости: движок делит её как (v·15+31)/63.
	const auto volumeColumn = [](int volume)
	{
		// Наибольшее подходящее: так ступень не соскальзывает вниз от округлений.
		for(int v = 64; v >= 0; v--)
		{
			if((v * 15 + 31) / 63 == volume)
				return static_cast<ModCommand::VOL>(v);
		}
		return static_cast<ModCommand::VOL>(0);
	};

	// Состояние одного AY: плеер, что уже показано в паттерне, чтение паттерна.
	struct ChipTrack
	{
		Player player;
		std::array<int, 3> shownVolume, shownInstrument;
		std::array<bool, 3> sliding{};
		int shownNoise = 0, shownEnvelope = -1;
		std::array<size_t, 3> chanPos{};
		std::array<int, 3> skip{}, period{};
		bool ended = false;
		explicit ChipTrack(const Module &m) : player(m) { shownVolume.fill(-1); shownInstrument.fill(-1); }
	};
	std::vector<ChipTrack> tracks;
	for(int chip = 0; chip < chips; chip++)
		tracks.emplace_back(mods[chip]);
	int tempo = std::max<int>(data[100], 1);
	const size_t loopPosition = std::min<size_t>(data[102], positions.size() - 1);

	std::vector<std::vector<std::vector<ModCommand>>> patterns;
	std::vector<PATTERNINDEX> orderPatterns;
	for(size_t p = 0; p < positions.size(); p++)
	{
		for(int chip = 0; chip < chips; chip++)
		{
			ChipTrack &t = tracks[chip];
			const Module &mod = mods[chip];
			const int pattern = (ts.mirrorBase >= 0 && chip) ? ts.mirrorBase - 1 - positions[p] : (chip ? positions2[p] : positions[p]);
			const size_t patBase = mod.LE16(103) + pattern * 6;
			for(int c = 0; c < 3; c++)
				t.chanPos[c] = mod.LE16(patBase + 2 * c);
			t.skip = {};
			t.period = {};
			t.ended = false;
		}
		std::vector<std::vector<ModCommand>> rows;
		for(int line = 0; line < 256; line++)
		{
			std::vector<ModCommand> row(Channels);
			bool stop = false;
			for(int chip = 0; chip < chips && !stop; chip++)
			{
				ChipTrack &t = tracks[chip];
				const Module &mod = mods[chip];
				Player &player = t.player;
				// Конец паттерна — 0x00 в первом канале; строки задаёт первый чип.
				if(t.ended || (t.skip[0] == 0 && mod.Byte(t.chanPos[0]) == 0x00))
				{
					t.ended = true;
					if(chip == 0)
						stop = true;
					continue;
				}
				std::array<Cell, 3> cells;
				std::array<bool, 3> parsed{};
				for(int c = 0; c < 3; c++)
				{
					if(t.skip[c] > 0)
					{
						t.skip[c]--;
						continue;
					}
					bool end = false;
					cells[c] = ParseCell(mod, t.chanPos[c], t.period[c], end);
					t.skip[c] = t.period[c];
					parsed[c] = true;
				}
				if(line == 0)
					player.noiseBase = 0;
				std::vector<std::pair<EffectCommand, uint8>> global;
				for(int c = 0; c < 3; c++)
				{
					const Cell &cell = cells[c];
					auto &ch = player.chans[c];
					const auto before = std::make_tuple(ch.sampleNum, ch.ornamentNum, ch.envelope);
					player.ApplyCell(cell, ch);
					for(const auto &cmd : cell.cmds)
					{
						if(cmd.type == Cmd::Tempo && cmd.p1)
						{
							// Темп второго чипа важнее (как у zxtune); тот же — не повторяем.
							if(chip == 0 || cmd.p1 != tempo || !ts.Container())
								global.push_back({CMD_SPEED, static_cast<uint8>(cmd.p1)});
							tempo = cmd.p1;
						} else if(cmd.type == Cmd::Envelope)
						{
							global.push_back({CMD_SSG_ENV_SHAPE, static_cast<uint8>(cmd.p1 & 15)});
						}
					}
					ModCommand &m = row[chip * 3 + c];
					InstrumentKey key{static_cast<uint8>(ch.sampleNum & 31), static_cast<uint8>(ch.ornamentNum & 15), static_cast<uint8>(ch.envelope ? 1 : 0), static_cast<uint8>(c)};
					key.chip = static_cast<uint8>(chip);
					// Смещения сэмпла и орнамента: позиции после ячейки (нота их
					// обнуляет, команды 4/5 и огибающая ставят по своему порядку).
					const bool offsetCmd = cell.Has(Cmd::SampleOffset) || cell.Has(Cmd::OrnamentOffset);
					if((cell.note >= 0 && cell.enabled) || offsetCmd)
					{
						key.sampleStart = static_cast<uint8>(ch.posInSample);
						key.ornamentStart = static_cast<uint8>(ch.posInOrnament);
					}
					if(cell.note >= 0 && cell.enabled)
					{
						m.note = static_cast<ModCommand::NOTE>(NOTE_MIN + 12 + std::clamp(cell.note, 0, 95));
						// Нота PT3 всегда перезапускает сэмпл и орнамент, и с глиссом тоже:
						// номер инструмента при портаменто перезапускает макросы.
						const INSTRUMENTINDEX ins = instrumentFor(key);
						m.instr = static_cast<ModCommand::INSTR>(ins);
						t.shownInstrument[c] = ins;
					} else if(cell.hasEnabled && !cell.enabled)
					{
						m.note = NOTE_NOTECUT;
					} else if(ch.enabled && (offsetCmd || before != std::make_tuple(ch.sampleNum, ch.ornamentNum, ch.envelope)))
					{
						// Смена сэмпла, орнамента, огибающей или позиции без ноты.
						const INSTRUMENTINDEX ins = instrumentFor(key);
						if(static_cast<int>(ins) != t.shownInstrument[c])
							m.instr = static_cast<ModCommand::INSTR>(ins);
						t.shownInstrument[c] = ins;
					}
					if(ch.volume != t.shownVolume[c] && (m.IsNote() || ch.enabled))
					{
						m.volcmd = VOLCMD_VOLUME;
						m.vol = volumeColumn(ch.volume);
						t.shownVolume[c] = ch.volume;
					}
					// Канал, выключенный вибрато PT3, продолжает тремор: эффект нужен в каждой строке.
					if(!parsed[c] && !ch.enabled && ch.vibrateCounter == 0)
						continue;
					// Глиссандо PT3 — смещение периода на шаг раз в несколько кадров,
					// пока его не сбросит нота. Здесь это скольжения в единицах периода
					// (FurnaceChipUnits для AY): ставятся там, где команда, и
					// останавливаются нулём там, где PT3 их сбрасывает.
					const auto glissSpeed = [](const Cmd &cmd)
					{
						return static_cast<uint8>(std::clamp((std::abs(cmd.p2) + std::max(cmd.p1, 1) / 2) / std::max(cmd.p1, 1), 1, 0xFF));
					};
					bool slideSet = false;
					for(const auto &cmd : cell.cmds)
					{
						if(cmd.type == Cmd::Gliss)
						{
							const bool moves = cmd.p2 != 0 && (cmd.p1 > 0 || mod.version >= 7);
							m.SetEffect(0, cmd.p2 < 0 ? CMD_PORTAMENTOUP : CMD_PORTAMENTODOWN, moves ? glissSpeed(cmd) : uint8(0));
							t.sliding[c] = moves;
							slideSet = true;
						} else if(cmd.type == Cmd::GlissNote)
						{
							m.SetEffect(0, CMD_TONEPORTAMENTO, glissSpeed(cmd));
							t.sliding[c] = true;
							slideSet = true;
						}
					}
					if(!slideSet && t.sliding[c] && (cell.hasEnabled || cell.Has(Cmd::Vibrate)))
					{
						m.SetEffect(0, CMD_PORTAMENTOUP, 0);
						t.sliding[c] = false;
					}
					if(ch.vibrateCounter > 0)
					{
						for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
						{
							if(m.GetEffect(slot).first == CMD_NONE)
							{
								m.SetEffect(slot, CMD_TREMOR, static_cast<uint8>((std::clamp(ch.vibrateOn, 1, 15) << 4) | std::clamp(ch.vibrateOff, 1, 15)));
								break;
							}
						}
					}
				}
				// Общие для чипа: огибающая и шум — по состоянию начала строки.
				const int envelope = (player.envBase + player.envSlider.value) & 0xFFFF;
				if(envelope != t.shownEnvelope)
				{
					if((envelope >> 8) != ((t.shownEnvelope >> 8) & 0xFF) || t.shownEnvelope < 0)
						global.push_back({CMD_SSG_ENV_HI, static_cast<uint8>(envelope >> 8)});
					global.push_back({CMD_SSG_ENV_LO, static_cast<uint8>(envelope & 0xFF)});
					t.shownEnvelope = envelope;
				}
				if((player.noiseBase & 31) != t.shownNoise)
				{
					t.shownNoise = player.noiseBase & 31;
					global.push_back({CMD_SSG_NOISE, static_cast<uint8>(t.shownNoise)});
				}
				// Общие команды — в свободные колонки каналов этого чипа (движок
				// применяет их через голос канала), сначала звучащих.
				for(const auto &[cmd, param] : global)
				{
					bool placed = false;
					for(int pass = 0; pass < 3 && !placed; pass++)
					{
						for(int c = 0; c < 3 && !placed; c++)
						{
							if(pass == 0 && !(player.chans[c].enabled && t.shownInstrument[c] >= 0))
								continue;
							if(pass == 1 && t.shownInstrument[c] < 0)
								continue;
							// Колонка 0 — для скольжений канала.
							ModCommand &m = row[chip * 3 + c];
							for(uint8 slot = 1; slot < ModCommand::Effects() && !placed; slot++)
							{
								if(m.GetEffect(slot).first == CMD_NONE)
								{
									m.SetEffect(slot, cmd, param);
									placed = true;
								}
							}
						}
					}
				}
			}
			if(stop)
				break;
			rows.push_back(std::move(row));
			for(int f = 0; f < tempo; f++)
			{
				for(auto &t : tracks)
					t.player.Frame();
			}
		}
		if(rows.empty())
			rows.resize(1, std::vector<ModCommand>(Channels));
		// Одинаковые позиции — один паттерн.
		size_t index = 0;
		while(index < patterns.size() && patterns[index] != rows)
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

	m_modFormat.formatName = ts.Active() ? UL_("ProTracker 3 (TurboSound)") : UL_("ProTracker 3");
	m_modFormat.type = UL_("pt3");
	m_modFormat.madeWithTracker = mods[0].vortex ? UL_("Vortex Tracker II") : MPT_UFORMAT("ProTracker 3.{}")(mods[0].version);
	m_modFormat.charset = mpt::Charset::CP437;
	return true;
}

OPENMPT_NAMESPACE_END
