/*
 * Load_bbsong.cpp
 * ---------------
 * Purpose: Beepola (ZX Spectrum 48K beeper tracker) module loader
 * Notes  : The Special FX engine is reproduced from the timing of its Z80 player: every
 *          channel is a train of narrow pulses that get even narrower with every "sustain" step.
 *          Other engines get their notes, percussion and an approximate timbre.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"
#include "Loaders.h"
#include "mpt/parse/parse.hpp"

#include <cmath>
#include <map>
#include <numeric>

OPENMPT_NAMESPACE_BEGIN

namespace
{

constexpr double SpectrumClock = 3500000.0;
constexpr double FrameTime = 69888.0 / SpectrumClock;  // Кадр ZX Spectrum 48K
constexpr double Pi = 3.14159265358979323846;
constexpr double PulseHeight = 26000.0;
constexpr uint32 MinSampleRate = 48000;

enum class BeeperEngine : uint8
{
	SpecialFX, MusicBox, MusicStudio, Phaser1, Savage, ROMBeep, PlipPlop, Huby, QChan, Tritone,
};

struct EngineInfo
{
	const char *id;
	const mpt::uchar *name;
	BeeperEngine engine;
	uint8 channels;
	int8 firstNote;     // Нота OpenMPT для значения 0 (F#1 в Beepola)
	bool notesEndWithRow;
};

// Значение 0 звучит у Special FX на 74 Гц (таблица частот и такты цикла плеера),
// у остальных отсчёт идёт от C-1 = 65 Гц.
constexpr EngineInfo Engines[] =
{
	{"SFX", UL_("Special FX"),               BeeperEngine::SpecialFX,   2, NOTE_MIDDLEC - 22, false},
	{"TMB", UL_("The Music Box"),            BeeperEngine::MusicBox,    2, NOTE_MIDDLEC - 18, true},
	{"MSD", UL_("The Music Studio"),         BeeperEngine::MusicStudio, 2, NOTE_MIDDLEC - 18, true},
	{"P1D", UL_("Phaser1 (digital drums)"),  BeeperEngine::Phaser1,     2, NOTE_MIDDLEC - 18, false},
	{"P1S", UL_("Phaser1 (synth drums)"),    BeeperEngine::Phaser1,     2, NOTE_MIDDLEC - 18, false},
	{"SVG", UL_("Savage"),                   BeeperEngine::Savage,      2, NOTE_MIDDLEC - 18, false},
	{"RMB", UL_("ROMBeep"),                  BeeperEngine::ROMBeep,     2, NOTE_MIDDLEC - 6, false},
	{"PLP", UL_("Plip Plop"),                BeeperEngine::PlipPlop,    1, NOTE_MIDDLEC - 18, false},
	{"HBY", UL_("Huby"),                     BeeperEngine::Huby,        2, NOTE_MIDDLEC - 18, false},
	{"QCN", UL_("QChan"),                    BeeperEngine::QChan,       4, NOTE_MIDDLEC - 18, false},
	{"TRI", UL_("Tritone"),                  BeeperEngine::Tritone,     3, NOTE_MIDDLEC - 18, false},
	{"TEV", UL_("Tritone (equal volumes)"),  BeeperEngine::Tritone,     3, NOTE_MIDDLEC - 18, false},
};

constexpr int MaxChannels = 4;
constexpr uint8 NoData = 0xFF, RestNote = 0x82;

struct BeeperPattern
{
	std::string name;
	uint32 rows = 0, tempo = 1;
	std::array<std::vector<uint8>, MaxChannels> notes, extra;
	std::array<uint8, MaxChannels> decay{};
	std::vector<uint8> drums;

	// Чем выше темп Beepola (1-20), тем короче строка
	uint32 FramesPerRow() const { return static_cast<uint32>(std::clamp(21 - static_cast<int>(std::min(tempo, uint32(20))), 1, 20)); }
};

struct PhaserInstrument
{
	uint8 multiple = 0;
	uint16 detune = 0;
	uint8 phase = 0;
};

// Периоды нот Special FX в проходах основного цикла плеера
constexpr uint8 SpecialFXPeriods[] =
{
	0xFD, 0xEE, 0xE1, 0xD4, 0xC8, 0xBD, 0xB2, 0xA8, 0x9F, 0x96, 0x8E, 0x86, 0x7E, 0x77, 0x70, 0x6A, 0x64, 0x5E, 0x59, 0x54, 0x4F, 0x4B, 0x47, 0x43, 0x3F,
	0x3B, 0x38, 0x35, 0x32, 0x2F, 0x2C, 0x2A, 0x27, 0x25, 0x23, 0x21, 0x1F, 0x1D, 0x1C, 0x1B, 0x19, 0x17, 0x16, 0x15, 0x13, 0x12, 0x11, 0x10, 0x0F, 0x0E, 0x0D, 0x0C,
};

// Время импульса: пауза перед ним, сам импульс (16 тактов на единицу) и обвязка
int PulseWidth(int channel, int period) { return std::max(period >> (channel ? 2 : 3), 1); }
double PulseCycles(int channel, int period) { return 16.0 * (PulseWidth(channel, period) + 1) + (channel ? 57.0 : 42.0); }

double SpecialFXFrequency(int channel, int note, double otherCyclesPerPass)
{
	const int period = SpecialFXPeriods[std::clamp(note, 0, static_cast<int>(std::size(SpecialFXPeriods)) - 1)];
	return SpectrumClock / (period * (180.0 + otherCyclesPerPass) + PulseCycles(channel, period));
}

// Один период прямоугольных импульсов без гармоник выше половины частоты сэмпла
class PulseTable
{
public:
	explicit PulseTable(uint32 length)
		: m_cosine(length)
	{
		for(uint32 i = 0; i < length; i++)
			m_cosine[i] = std::cos(2.0 * Pi * i / length);
	}

	std::vector<double> Pulse(double duty) const
	{
		return Sum([duty](uint32 k) { return 2.0 * std::sin(Pi * k * duty) / (Pi * k); }, 0);
	}

	// Пила: синусы вместо косинусов — тот же ряд со сдвигом на четверть периода гармоники
	std::vector<double> Saw() const
	{
		std::vector<double> out(m_cosine.size());
		const uint32 length = static_cast<uint32>(m_cosine.size());
		for(uint32 k = 1; k < length / 2; k++)
		{
			for(uint32 i = 0; i < length; i++)
				out[i] += std::sin(2.0 * Pi * ((static_cast<uint64>(k) * i) % length) / length) / (Pi * k);
		}
		return out;
	}

private:
	template <typename Func>
	std::vector<double> Sum(Func amplitude, uint32 shift) const
	{
		const uint32 length = static_cast<uint32>(m_cosine.size());
		std::vector<double> out(length);
		for(uint32 k = 1; k < length / 2; k++)
		{
			const double a = amplitude(k);
			uint32 pos = shift;
			for(uint32 i = 0; i < length; i++)
			{
				out[i] += a * m_cosine[pos];
				pos += k;
				if(pos >= length)
					pos -= length;
			}
		}
		return out;
	}

	std::vector<double> m_cosine;
};

bool StoreSample(ModSample &sample, const std::vector<double> &data, double rate, SmpLength loopStart)
{
	sample.Initialize(MOD_TYPE_MPT);
	sample.uFlags.set(CHN_16BIT);
	sample.nLength = static_cast<SmpLength>(data.size());
	sample.nC5Speed = static_cast<uint32>(std::clamp(std::lround(rate), 100l, 10000000l));
	if(loopStart < sample.nLength)
	{
		sample.nLoopStart = loopStart;
		sample.nLoopEnd = sample.nLength;
		sample.uFlags.set(CHN_LOOP);
	}
	if(!sample.AllocateSample())
		return false;
	for(size_t i = 0; i < data.size(); i++)
		sample.sample16()[i] = static_cast<int16>(std::clamp(std::lround(data[i] * PulseHeight), -32768l, 32767l));
	return true;
}

// Ударные: переключения динамика с паузами в тактах процессора
std::vector<double> RenderDrum(int drum)
{
	std::vector<std::pair<int, bool>> steps;
	switch(drum & 3)
	{
	case 0:
		{
			constexpr uint8 delays[] = {0x4F, 0xD2, 0x41, 0x4E, 0xC4, 0x3C, 0xBD, 0x3E, 0xBD, 0x3C};
			bool level = false;
			for(uint8 delay : delays)
			{
				level = !level;
				steps.emplace_back(delay * 13 + 42, level);
			}
		}
		break;
	case 1:
		{
			// Плеер выводит байты ПЗУ до первого нуля — около 600; здесь вместо них шум
			uint32 noise = 0x2A5D;
			for(int i = 0; i < 595; i++)
			{
				noise = (noise >> 1) ^ ((noise & 1) ? 0xB400u : 0u);
				steps.emplace_back(59, (noise & 1) != 0);
			}
		}
		break;
	case 2:
		{
			constexpr uint8 delays[] = {0xDB, 0xFB, 0x1F, 0x30, 0xFB, 0x7A, 0xD3, 0xFB, 0x10, 0xF0, 0xC1, 0x0D, 0x20, 0xE9, 0xC9, 0x47, 0x9E, 0x35, 0xB2, 0x5C};
			bool level = false;
			for(uint8 delay : delays)
			{
				steps.emplace_back(delay * 13 + 36, level);
				level = !level;
			}
		}
		break;
	case 3:
		{
			uint8 delay = 0x3F;
			for(int i = 0; i < 5; i++)
			{
				steps.emplace_back(delay * 13 + 36, false);
				delay = static_cast<uint8>((delay >> 1) | (delay << 7));
				steps.emplace_back(delay * 13 + 36, true);
			}
		}
		break;
	}
	const int cycles = std::accumulate(steps.begin(), steps.end(), 0, [](int sum, const auto &step) { return sum + step.first; });
	const double cyclesPerSample = SpectrumClock / MinSampleRate;
	std::vector<double> out(static_cast<size_t>(cycles / cyclesPerSample) + 2);
	double time = 0.0;
	for(const auto &[length, level] : steps)
	{
		const double end = time + length;
		while(level && time < end)
		{
			const size_t index = static_cast<size_t>(time / cyclesPerSample);
			const double next = std::min(end, (index + 1) * cyclesPerSample);
			if(index < out.size())
				out[index] += (next - time) / cyclesPerSample;
			if(next <= time)
				break;
			time = next;
		}
		time = end;
	}
	return out;
}

struct BeeperSong
{
	std::string title, author;
	const EngineInfo *info = &Engines[0];
	uint32 loopStart = 0;
	std::vector<uint8> layout;
	std::vector<BeeperPattern> patterns;
	std::vector<PhaserInstrument> instruments;

	bool Read(FileReader &file);

private:
	static bool ReadProperty(FileReader &file, std::string &key, std::string &value);
	bool ReadPatterns(FileReader &file, uint32 count);
	bool ReadExtraPatterns(FileReader &file, uint32 count, uint32 channels);
};

bool BeeperSong::ReadProperty(FileReader &file, std::string &key, std::string &value)
{
	std::string line;
	if(!file.ReadNullString(line, 4096))
		return false;
	const auto pos = line.find('=');
	key = line.substr(0, pos);
	value = pos == std::string::npos ? std::string{} : line.substr(pos + 1);
	return true;
}

bool BeeperSong::ReadPatterns(FileReader &file, uint32 count)
{
	std::string key, value;
	for(uint32 pat = 0; pat < count; pat++)
	{
		BeeperPattern pattern;
		if(!ReadProperty(file, key, value) || key != "PatternName")
			return false;
		pattern.name = value;
		pattern.rows = file.ReadUint32LE();
		pattern.tempo = file.ReadUint32LE();
		if(pattern.rows > MAX_PATTERN_ROWS || !file.CanRead(pattern.rows * 5))
			return false;
		file.ReadVector(pattern.notes[0], pattern.rows);
		file.ReadVector(pattern.notes[1], pattern.rows);
		file.ReadVector(pattern.drums, pattern.rows);
		file.ReadVector(pattern.extra[0], pattern.rows);
		file.ReadVector(pattern.extra[1], pattern.rows);
		patterns.push_back(std::move(pattern));
	}
	return true;
}

bool BeeperSong::ReadExtraPatterns(FileReader &file, uint32 count, uint32 channels)
{
	if(channels < 1 || channels > 8)
		return false;
	for(uint32 pat = 0; pat < count; pat++)
	{
		const uint32 rows = file.ReadUint32LE();
		const uint32 columns = channels * 2 + (channels > 2 ? channels - 2 : 0);
		if(rows > MAX_PATTERN_ROWS || !file.CanRead(channels + rows * columns))
			return false;
		const bool use = pat < patterns.size() && patterns[pat].rows == rows;
		for(uint32 chn = 0; chn < channels; chn++)
		{
			const uint8 decay = file.ReadUint8();
			if(use && chn < MaxChannels)
				patterns[pat].decay[chn] = decay;
		}
		file.Skip(channels * rows);  // Подстройка нот
		for(uint32 chn = 0; chn < channels; chn++)
		{
			std::vector<uint8> skew;
			file.ReadVector(skew, rows);
			if(use && chn < MaxChannels && info->engine == BeeperEngine::Tritone)
				patterns[pat].extra[chn] = std::move(skew);
		}
		for(uint32 chn = 2; chn < channels; chn++)
		{
			std::vector<uint8> notes;
			file.ReadVector(notes, rows);
			if(use && chn < MaxChannels)
				patterns[pat].notes[chn] = std::move(notes);
		}
	}
	return true;
}

bool BeeperSong::Read(FileReader &file)
{
	std::string chunk, key, value;
	while(file.CanRead(1))
	{
		if(!file.ReadNullString(chunk, 64))
			break;
		if(chunk.empty() || chunk[0] != ':')
			continue;
		if(chunk == ":END")
			continue;
		uint32 channels = 2;
		while(file.CanRead(1))
		{
			if(!ReadProperty(file, key, value))
				return !patterns.empty();
			if(key == ":END")
				break;
			const uint32 number = mpt::parse<uint32>(value);
			if(chunk == ":INFO")
			{
				if(key == "Title")
					title = value;
				else if(key == "Author")
					author = value;
				else if(key == "Engine")
				{
					const auto engine = std::find_if(std::begin(Engines), std::end(Engines), [&](const EngineInfo &e) { return value == e.id; });
					if(engine == std::end(Engines))
						return false;
					info = &*engine;
				}
			} else if(chunk == ":LAYOUT")
			{
				if(key == "LoopStart")
					loopStart = number;
				else if(key == "Length" && !file.ReadVector(layout, std::min(number, uint32(65535))))
					return false;
			} else if(chunk == ":PATTERNDATA" && key == "PatternCount")
			{
				if(number > 256 || !ReadPatterns(file, number))
					return false;
			} else if(chunk == ":P1INSTR" && key == "Length")
			{
				for(uint32 i = 0; i < std::min(number, uint32(100)) && file.CanRead(4); i++)
				{
					PhaserInstrument instrument;
					instrument.multiple = std::min(file.ReadUint8(), uint8(16));
					instrument.detune = file.ReadUint16LE();
					instrument.phase = file.ReadUint8();
					instruments.push_back(instrument);
				}
			} else if(chunk == ":EXTPATTERNDATA")
			{
				if(key == "ChannelCount")
					channels = number;
				else if(key == "PatternCount" && (number > 256 || !ReadExtraPatterns(file, number, channels)))
					return false;
			} else if(chunk[0] == ':' && (key == "PatternCount" || key == "OrnamentCount"))
			{
				// Двоичный блок незнакомого раздела: до его конца
				while(file.CanRead(5) && !file.ReadMagic(":END\0"))
					file.Skip(1);
				break;
			}
		}
	}
	return !patterns.empty() && !layout.empty();
}

struct BeeperHeader
{
	char magic[7];
	char version[5];

	bool IsValid() const
	{
		return !std::memcmp(magic, "BBSONG\0", 7) && !version[4]
			&& std::all_of(version, version + 4, [](char c) { return c >= '0' && c <= '9'; });
	}
};

MPT_BINARY_STRUCT(BeeperHeader, 12)

int NoteOffset(uint8 note)
{
	return (note >= 0x65 && note <= 0x6A) ? note - 0x6B : note;
}

bool IsNote(uint8 note) { return note < 0x80; }

}  // namespace


CSoundFile::ProbeResult CSoundFile::ProbeFileHeaderBBSONG(MemoryFileReader file, const uint64 *pfilesize)
{
	BeeperHeader header;
	if(!file.ReadStruct(header))
		return ProbeWantMoreData;
	if(!header.IsValid())
		return ProbeFailure;
	MPT_UNREFERENCED_PARAMETER(pfilesize);
	return ProbeSuccess;
}


bool CSoundFile::ReadBBSONG(FileReader &file, ModLoadingFlags loadFlags)
{
	BeeperHeader header;
	file.Rewind();
	if(!file.ReadStruct(header) || !header.IsValid())
		return false;
	if(loadFlags == onlyVerifyHeader)
		return true;

	BeeperSong song;
	if(!song.Read(file))
		return false;
	const EngineInfo &info = *song.info;
	const BeeperEngine engine = info.engine;
	const CHANNELINDEX drumChannel = info.channels;

	InitializeGlobals(MOD_TYPE_MPT, info.channels + 1);
	m_SongFlags.set(SONG_IMPORTED | SONG_LINEARSLIDES);
	m_playBehaviour = GetDefaultPlaybackBehaviour(MOD_TYPE_MPT);
	m_playBehaviour.set(kExactTickDuration);
	m_nSamplePreAmp = 80;
	m_songName = song.title;
	m_songArtist = mpt::ToUnicode(mpt::Charset::Windows1252, song.author);
	m_modFormat.formatName = UL_("Beepola, ") + mpt::ustring(info.name);
	m_modFormat.type = UL_("bbsong");
	m_modFormat.madeWithTracker = UL_("Beepola");
	m_modFormat.charset = mpt::Charset::Windows1252;
	Order().SetDefaultTempo(TEMPO(2.5 / FrameTime));
	for(CHANNELINDEX chn = 0; chn < info.channels; chn++)
		ChnSettings[chn].szName = "Beeper " + mpt::afmt::val(chn + 1);
	ChnSettings[drumChannel].szName = "Drums";

	// Тембр ноты: канал и число из дополнительного столбца (удержание, скважность,
	// инструмент). Он переходит из паттерна в паттерн, поэтому один паттерн песни
	// может понадобиться в нескольких видах.
	struct Timbre
	{
		INSTRUMENTINDEX instrument = 0;
		std::map<int, uint32> notes;  // Нота -> самое долгое звучание в кадрах
	};
	using State = std::array<uint8, MaxChannels>;
	State state{};
	if(engine == BeeperEngine::SpecialFX)
		state = {2, 4, 0, 0};
	else if(engine == BeeperEngine::Tritone)
		state.fill(1);
	const State initialState = state;
	const auto timbreKey = [](int channel, uint8 value) { return channel * 256 + value; };
	std::map<int, Timbre> timbres;
	std::map<std::pair<uint8, State>, PATTERNINDEX> patternMap;
	struct PlannedPattern { uint8 source; State state; };
	std::vector<PlannedPattern> plan;
	struct Sounding { Timbre *timbre = nullptr; int note = 0; uint32 frames = 0; };
	std::array<Sounding, MaxChannels> sounding;
	const auto finish = [](Sounding &s)
	{
		if(s.timbre)
		{
			auto &frames = s.timbre->notes[s.note];
			frames = std::max(frames, s.frames);
		}
		s = {};
	};
	const auto updateState = [&](const BeeperPattern &pattern, uint32 row, int chn, State &values)
	{
		if(engine == BeeperEngine::Savage)
			return;
		const auto &extra = pattern.extra[chn];
		if(row < extra.size() && extra[row] != NoData && (engine != BeeperEngine::Tritone || (extra[row] >= 1 && extra[row] <= 8)))
			values[chn] = extra[row];
	};
	const auto startState = [&](const BeeperPattern &pattern, State values)
	{
		if(engine == BeeperEngine::Tritone)
			values = initialState;
		else if(engine == BeeperEngine::QChan)
			std::transform(pattern.decay.begin(), pattern.decay.end(), values.begin(), [](uint8 d) { return (d >= 1 && d <= 8) ? d : uint8(1); });
		else if(engine != BeeperEngine::SpecialFX && engine != BeeperEngine::Phaser1)
			values = {};
		return values;
	};

	Order().clear();
	double pulsePasses[2]{}, pulseCycles[2]{};
	std::vector<ORDERINDEX> orderPosition;
	for(uint8 pat : song.layout)
	{
		orderPosition.push_back(static_cast<ORDERINDEX>(Order().size()));
		if(pat >= song.patterns.size() || !song.patterns[pat].rows)
			continue;
		const BeeperPattern &pattern = song.patterns[pat];
		state = startState(pattern, state);
		const auto [entry, inserted] = patternMap.try_emplace({pat, state}, static_cast<PATTERNINDEX>(plan.size()));
		if(inserted)
			plan.push_back({pat, state});
		Order().push_back(entry->second);
		const uint32 frames = pattern.FramesPerRow();
		for(uint32 row = 0; row < pattern.rows; row++)
		{
			for(int chn = 0; chn < info.channels; chn++)
			{
				updateState(pattern, row, chn, state);
				Sounding &current = sounding[chn];
				const uint8 note = row < pattern.notes[chn].size() ? pattern.notes[chn][row] : NoData;
				if(IsNote(note))
				{
					finish(current);
					current = {&timbres[timbreKey(chn, state[chn])], NoteOffset(note), 0};
				} else if(note == RestNote || info.notesEndWithRow)
				{
					finish(current);
				}
				if(current.timbre)
				{
					current.frames += frames;
					if(engine == BeeperEngine::SpecialFX)
					{
						const int period = SpecialFXPeriods[std::clamp(current.note, 0, static_cast<int>(std::size(SpecialFXPeriods)) - 1)];
						pulsePasses[chn] += frames;
						pulseCycles[chn] += frames * PulseCycles(chn, period) / period;
					}
				}
			}
		}
	}
	for(auto &current : sounding)
		finish(current);
	if(plan.empty())
		return false;
	if(song.loopStart < orderPosition.size())
		Order().SetRestartPos(std::min(orderPosition[song.loopStart], static_cast<ORDERINDEX>(Order().size() - 1)));
	Order().SetDefaultSpeed(song.patterns[plan[0].source].FramesPerRow());

	// Инструменты: на каждую ноту песни свой сэмпл, потому что ширина импульса
	// и скорость её убывания считаются во времени, а не в периодах.
	SAMPLEINDEX nextSample = 1;
	INSTRUMENTINDEX nextInstrument = 1;
	constexpr INSTRUMENTINDEX maxTimbres = MAX_INSTRUMENTS - 6;
	for(auto &[key, timbre] : timbres)
	{
		const int channel = key / 256, value = key % 256;
		if(nextInstrument > maxTimbres)
		{
			timbre.instrument = maxTimbres;
			continue;
		}
		if(nextSample + timbre.notes.size() + 4 >= MAX_SAMPLES || !AllocateInstrument(nextInstrument))
			return false;
		m_nInstruments = timbre.instrument = nextInstrument++;
		ModInstrument &instrument = *Instruments[timbre.instrument];
		std::string name = "Beeper " + mpt::afmt::val(channel + 1);
		if(engine == BeeperEngine::SpecialFX)
			name += ", sustain " + mpt::afmt::val(value);
		else if(engine == BeeperEngine::QChan)
			name += ", decay " + mpt::afmt::val(value);
		else if(engine == BeeperEngine::Tritone)
			name += ", skew " + mpt::afmt::val(value);
		else if(engine == BeeperEngine::Phaser1 && channel == 1)
			name += ", instrument " + mpt::afmt::val(value);
		instrument.name = name;

		std::vector<std::pair<int, SAMPLEINDEX>> noteSamples;
		for(const auto &[note, frames] : timbre.notes)
		{
			const int mptNote = std::clamp(info.firstNote + note, static_cast<int>(NOTE_MIN), static_cast<int>(NOTE_MAX));
			double frequency = 261.6255653 * std::exp2((mptNote - NOTE_MIDDLEC) / 12.0);
			if(engine == BeeperEngine::SpecialFX)
			{
				const int other = 1 - channel;
				frequency = SpecialFXFrequency(channel, note, pulsePasses[other] > 0.0 ? pulseCycles[other] / pulsePasses[other] : 6.0);
			}
			const uint32 length = static_cast<uint32>(std::ceil(MinSampleRate / frequency));
			const double rate = length * frequency;
			const SAMPLEINDEX smp = nextSample++;
			m_nSamples = smp;
			m_szNames[smp] = name + ", " + mpt::ToCharset(mpt::Charset::ASCII, GetNoteName(static_cast<ModCommand::NOTE>(mptNote)));
			noteSamples.emplace_back(mptNote, smp);
			if(!(loadFlags & loadSampleData))
				continue;

			const PulseTable table(std::max(length, uint32(4)));
			std::vector<double> data;
			SmpLength loopStart = 0;
			if(engine == BeeperEngine::SpecialFX || engine == BeeperEngine::QChan)
			{
				const int period = SpecialFXPeriods[std::clamp(note, 0, static_cast<int>(std::size(SpecialFXPeriods)) - 1)];
				const int startWidth = PulseWidth(channel & 1, period);
				const double seconds = std::min(frames * FrameTime, 20.0);
				int lastWidth = 0;
				std::vector<double> wave;
				for(uint32 cycle = 0;; cycle++)
				{
					const double time = cycle / frequency;
					const int width = std::max(startWidth - static_cast<int>(time / (FrameTime * std::max(value, 1))), 1);
					if(width != lastWidth)
						wave = table.Pulse(std::min((width * 16 + 20) / SpectrumClock * frequency, 0.5));
					lastWidth = width;
					data.insert(data.end(), wave.begin(), wave.end());
					if(width == 1 || time > seconds)
						break;
				}
				loopStart = static_cast<SmpLength>(data.size() - wave.size());
			} else if(engine == BeeperEngine::MusicStudio || engine == BeeperEngine::PlipPlop)
			{
				data = table.Saw();
			} else if(engine == BeeperEngine::Phaser1 && channel == 1 && static_cast<size_t>(value) < song.instruments.size())
			{
				// Два генератора, каждый переключает динамик. Биение от расстройки
				// укладывается в петлю из целого числа периодов.
				const PhaserInstrument &phaser = song.instruments[value];
				const double detune = phaser.detune * (SpectrumClock / 150.0 / 65536.0) / frequency;
				const double beat = detune - std::floor(detune);
				const uint32 maxCycles = std::max(static_cast<uint32>(frequency * 2.0), uint32(1));
				const uint32 cycles = beat > 0.0 ? std::clamp(static_cast<uint32>(std::lround(1.0 / beat)), uint32(1), maxCycles) : 1;
				const double ratio = phaser.multiple + 1 + std::round(detune * cycles) / cycles;
				constexpr int Oversampling = 8;
				data.resize(static_cast<size_t>(length) * cycles);
				for(size_t i = 0; i < data.size(); i++)
				{
					int high = 0;
					for(int o = 0; o < Oversampling; o++)
					{
						const double pos = (i + (o + 0.5) / Oversampling) / length;
						const double second = pos * ratio + phaser.phase / 256.0;
						high += ((pos - std::floor(pos)) < 0.5) != ((second - std::floor(second)) < 0.5);
					}
					data[i] = static_cast<double>(high) / Oversampling - 0.5;
				}
			} else if(engine == BeeperEngine::Tritone)
			{
				data = table.Pulse((9 - std::clamp(value, 1, 8)) / 16.0);
			} else
			{
				data = table.Pulse(0.5);
			}
			if(!StoreSample(Samples[smp], data, rate * std::exp2((NOTE_MIDDLEC - mptNote) / 12.0), loopStart))
				return false;
			// Громкость ровных волн ближе к узким импульсам
			if(engine != BeeperEngine::SpecialFX && engine != BeeperEngine::QChan)
				Samples[smp].nGlobalVol = 24;
		}
		for(int key2 = 0; key2 < static_cast<int>(NOTE_MAX - NOTE_MIN + 1); key2++)
		{
			const int note = NOTE_MIN + key2;
			const auto nearest = std::min_element(noteSamples.begin(), noteSamples.end(), [note](const auto &a, const auto &b) { return std::abs(a.first - note) < std::abs(b.first - note); });
			instrument.Keyboard[key2] = nearest->second;
			instrument.NoteMap[key2] = static_cast<uint8>(note);
		}
	}

	std::array<INSTRUMENTINDEX, 4> drumInstruments{};
	const auto getDrum = [&](uint8 value) -> INSTRUMENTINDEX
	{
		const int drum = (value - 0x81) & 3;
		if(!drumInstruments[drum] && nextSample < MAX_SAMPLES && nextInstrument < MAX_INSTRUMENTS)
		{
			const SAMPLEINDEX smp = nextSample++;
			m_nSamples = smp;
			m_szNames[smp] = "Drum " + mpt::afmt::val(drum + 1);
			if(loadFlags & loadSampleData)
			{
				const auto data = RenderDrum(drum);
				StoreSample(Samples[smp], data, MinSampleRate, static_cast<SmpLength>(data.size()));
			}
			if(AllocateInstrument(nextInstrument, smp))
			{
				Instruments[nextInstrument]->name = "Drum " + mpt::afmt::val(drum + 1);
				m_nInstruments = drumInstruments[drum] = nextInstrument++;
			}
		}
		return drumInstruments[drum];
	};

	if(!(loadFlags & loadPatternData))
		return true;
	Patterns.ResizeArray(static_cast<PATTERNINDEX>(plan.size()));
	const bool tempoChanges = std::any_of(plan.begin(), plan.end(), [&](const PlannedPattern &p) { return song.patterns[p.source].FramesPerRow() != Order().GetDefaultSpeed(); });
	for(size_t pat = 0; pat < plan.size(); pat++)
	{
		const BeeperPattern &pattern = song.patterns[plan[pat].source];
		if(!Patterns.Insert(static_cast<PATTERNINDEX>(pat), pattern.rows))
			break;
		Patterns[static_cast<PATTERNINDEX>(pat)].SetName(pattern.name);
		State values = plan[pat].state;
		for(uint32 row = 0; row < pattern.rows; row++)
		{
			auto cells = Patterns[static_cast<PATTERNINDEX>(pat)].GetRow(row);
			const uint8 drum = pattern.drums[row];
			const bool hasDrum = drum > 0x80 && drum != NoData;
			for(int chn = 0; chn < info.channels; chn++)
			{
				updateState(pattern, row, chn, values);
				ModCommand &m = cells[chn];
				const uint8 note = row < pattern.notes[chn].size() ? pattern.notes[chn][row] : NoData;
				// У этих движков удар занимает место ноты
				const bool replaced = hasDrum
					&& (engine == BeeperEngine::MusicBox || (engine == BeeperEngine::MusicStudio && chn == 1) || (engine == BeeperEngine::Huby && chn == 0));
				if(IsNote(note) && !replaced)
				{
					m.note = static_cast<ModCommand::NOTE>(std::clamp(info.firstNote + NoteOffset(note), static_cast<int>(NOTE_MIN), static_cast<int>(NOTE_MAX)));
					if(const auto timbre = timbres.find(timbreKey(chn, values[chn])); timbre != timbres.end())
						m.instr = static_cast<ModCommand::INSTR>(timbre->second.instrument);
				} else if(note == RestNote || replaced || info.notesEndWithRow)
				{
					m.note = NOTE_NOTECUT;
				}
			}
			if(hasDrum)
			{
				cells[drumChannel].note = NOTE_MIDDLEC;
				cells[drumChannel].instr = static_cast<ModCommand::INSTR>(getDrum(drum));
			}
			if(!row && tempoChanges)
				cells[drumChannel].SetEffectCommand(CMD_SPEED, static_cast<ModCommand::PARAM>(pattern.FramesPerRow()));
		}
	}
	if(engine != BeeperEngine::SpecialFX)
		m_songMessage.SetRaw("The timbre and drums of this Beepola engine are approximate; its effects are not imported.");
	return true;
}


OPENMPT_NAMESPACE_END
