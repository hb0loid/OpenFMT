/*
 * Load_usf.cpp
 * ------------
 * Purpose: Import Nintendo 64 USF and MiniUSF: mixer voices laid out by instrument, or stereo audio.
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "Loaders.h"
#ifdef MPT_EXTERNAL_SAMPLES
#include "../common/mptFileIO.h"
#include "mpt/io_file/inputfile.hpp"
#include "mpt/io_file_read/inputfile_filecursor.hpp"
#endif // MPT_EXTERNAL_SAMPLES
#include "mpt/base/numbers.hpp"
#include "plugins/BuiltinEffects.h"
#include "../include/lazyusf2/usf/usf.h"
#include "../include/lazyusf2/usf/voice_trace.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cfenv>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace
{

constexpr uint32 MaxReservedSize = 128u * 1024u * 1024u;
constexpr uint32 MaxTagSize = 64u * 1024u;
constexpr uint32 ImportRate = 44100;
constexpr uint32 MaxDurationSeconds = 30u * 60u;
constexpr unsigned MaxLibraryDepth = 10;
// Усиление сэмплов модуля из голосов: подобрано по уровню стереозаписи.
constexpr uint32 VoicePreAmp = 46;

using Tags = std::map<std::string, std::string, std::less<>>;
using UsfState = std::unique_ptr<void, void (*)(void *)>;

struct RoundingGuard
{
	int mode = std::fegetround();
	~RoundingGuard() { std::fesetround(mode); }
};

template <typename Reader>
bool ReadHeader(Reader &file, uint32 &reservedSize)
{
	if(!file.ReadMagic("PSF\x21") || !file.CanRead(12))
		return false;
	reservedSize = file.ReadUint32LE();
	const uint32 programSize = file.ReadUint32LE();
	file.Skip(4);
	// USF stores the ROM and save-state patches in the reserved section.
	return programSize == 0 && reservedSize <= MaxReservedSize;
}

std::string Trim(std::string_view value)
{
	const auto first = value.find_first_not_of(" \t\r");
	if(first == std::string_view::npos)
		return {};
	return std::string(value.substr(first, value.find_last_not_of(" \t\r") - first + 1));
}

Tags ReadTags(FileReader file)
{
	Tags tags;
	if(!file.ReadMagic("[TAG]"))
		return tags;
	file = file.ReadChunk(std::min<FileReader::pos_type>(file.BytesLeft(), MaxTagSize));
	std::string line;
	while(file.ReadLine(line))
	{
		const auto eq = line.find('=');
		if(eq == std::string::npos)
			continue;
		auto key = Trim(std::string_view(line).substr(0, eq));
		for(char &c : key)
			if(c >= 'A' && c <= 'Z')
				c = static_cast<char>(c + 'a' - 'A');
		tags.try_emplace(std::move(key), Trim(std::string_view(line).substr(eq + 1)));
	}
	return tags;
}

std::string_view GetTag(const Tags &tags, std::string_view key)
{
	const auto tag = tags.find(key);
	return tag == tags.end() ? std::string_view{} : std::string_view(tag->second);
}

bool ReadLayers(FileReader file, void *state, Tags &metadata, std::string &failedLibrary, unsigned depth)
{
	uint32 reservedSize = 0;
	if(!ReadHeader(file, reservedSize) || !file.CanRead(reservedSize))
		return false;
	const auto reserved = file.ReadChunk(reservedSize);
	auto tags = ReadTags(file);
	for(const auto &[key, value] : tags)
		metadata.try_emplace(key, value);

	const auto loadLibrary = [&](std::string_view name)
	{
#ifdef MPT_EXTERNAL_SAMPLES
		const auto filename = file.GetOptionalFileName();
		// PSF library references are names in the same directory as the song.
		if(filename && depth < MaxLibraryDepth && name != "." && name != ".."
			&& name.find_first_of("/\\:") == std::string_view::npos && name.find('\0') == std::string_view::npos)
		{
			const auto path = mpt::FindStoredPath(filename->GetDirectoryWithDrive() + mpt::PathString::FromUnicode(mpt::ToUnicode(mpt::Charset::UTF8, name)));
			mpt::IO::InputFile input{path, SettingCacheCompleteFileBeforeLoading()};
			if(input.IsValid() && ReadLayers(GetFileReader(input), state, metadata, failedLibrary, depth + 1))
				return true;
		}
#endif
		if(failedLibrary.empty())
			failedLibrary = name;
		return false;
	};

	const auto firstLibrary = GetTag(tags, "_lib");
	if(!firstLibrary.empty() && !loadLibrary(firstLibrary))
		return false;
	if(reservedSize)
	{
		const auto data = reserved.GetPinnedView(reservedSize);
		if(usf_upload_section(state, reinterpret_cast<const uint8 *>(data.data()), data.size()) != 0)
			return false;
	}
	for(unsigned i = 2; ; ++i)
	{
		const auto lib = GetTag(tags, "_lib" + std::to_string(i));
		if(lib.empty())
			break;
		if(!loadLibrary(lib))
			return false;
	}
	return true;
}

uint32 ParseMilliseconds(std::string_view value, uint32 fallback)
{
	const auto fraction = value.find('.');
	const auto whole = value.substr(0, fraction);
	uint64 seconds = 0;
	size_t start = 0;
	for(;;)
	{
		const auto colon = whole.find(':', start);
		const auto part = whole.substr(start, colon == std::string_view::npos ? colon : colon - start);
		if(part.empty())
			return fallback;
		uint32 number = 0;
		const auto parse = std::from_chars(part.data(), part.data() + part.size(), number);
		if(parse.ec != std::errc{} || parse.ptr != part.data() + part.size())
			return fallback;
		seconds = seconds * 60 + number;
		if(seconds >= MaxDurationSeconds)
			return MaxDurationSeconds * 1000;
		if(colon == std::string_view::npos)
			break;
		start = colon + 1;
	}

	uint32 milliseconds = 0;
	if(fraction != std::string_view::npos)
	{
		const auto part = value.substr(fraction + 1);
		if(part.empty() || part.find_first_not_of("0123456789") != std::string_view::npos)
			return fallback;
		for(size_t i = 0; i < 3; ++i)
			milliseconds = milliseconds * 10 + (i < part.size() ? static_cast<uint32>(part[i] - '0') : 0);
	}
	return static_cast<uint32>(seconds) * 1000 + milliseconds;
}

// Голоса микшера N64. Музыку сводит микрокод RSP: каждый голос — распаковка
// ADPCM, ресэмплер с шагом высоты и смеситель с громкостью по сторонам.
// LazyUSF2 исполняет эти списки команд сам (HLE) и через usf_voice_trace
// сообщает, что делает с каждым голосом. Голос узнаётся по адресу его
// состояния ADPCM, сэмпл — по происхождению сжатых байтов (ROM через PI DMA
// или RDRAM) и по самим байтам, высота — по шагу ресэмплера, громкость — по
// средним усилениям смесителя за кадр. Время кадра — момент, когда его
// буфер уходит в AI. MusyX сам ведёт голоса целиком: кадр списка сообщает
// место в сэмпле, шаг, петлю и громкости, а нота узнаётся по тому, что место
// и дробная часть шага продолжают прошлый кадр. Игры с неизвестным микрокодом (его исполняет LLE)
// голосов не дают, и тогда остаётся запись одной стереодорожкой.

constexpr uint64 SourceRom = uint64(1) << 32;
constexpr uint64 SourceRam = uint64(2) << 32;
constexpr size_t MaxInstrumentFrames = (MAX_SAMPLE_LENGTH / 16) - 1;

struct Frame
{
	uint64 source = 0;
	std::array<uint8, 9> bytes{};
	std::array<int16, 16> pcm{};
};

struct Instrument
{
	std::vector<Frame> frames;
	int32 loopStart = -1;  // в отсчётах
	int32 loopLength = 0;
	int32 length = 0;      // точный конец сэмпла без петли, 0 — по кадрам
	uint32 notes = 0;
};

struct NoteBuilder
{
	size_t note = 0;
	std::vector<Frame> frames;
	bool looped = false;
	bool stopped = false;  // после неудачного поиска петли кадры не копим
	int32 loopStart = -1, loopLength = 0, length = 0;
};

// Голос MusyX. pcm — сэмпл от начала ноты, ids — откуда взят каждый отсчёт.
struct MusyxVoice
{
	uint32 voice = 0;
	size_t note = 0;
	size_t order = 0;        // место в списке голосов
	size_t task = 0;         // последний кадр, где голос звучал
	uint32 table = 0;
	uint64 nextId = 0;       // чего ждать в следующем кадре
	uint16 nextFraction = 0;
	int64 position = 0;      // место следующего кадра от начала ноты
	std::vector<int16> pcm;
	std::vector<uint64> ids;
	bool stopped = false, wrapped = false, loopedOn = false, audible = false;
	int64 loopStart = -1, loopEnd = -1, end = -1;
};

struct Note
{
	uint32 voice = 0;
	size_t instrument = 0;
	SmpLength offset = 0;  // нота начинается не с начала сэмпла
};

struct VoiceEvent
{
	uint32 voice = 0;
	size_t note = SIZE_MAX;
	bool noteStart = false;
	bool hasPitch = false, hasGain = false;
	uint32 pitch = 0;      // Q16.16, отсчётов сэмпла на отсчёт вывода
	int32 gain[2]{};       // Q15, сухой сигнал L/R
	int32 send = 0;        // Q15, посылка в реверб L+R
	// Где в кадре голос впервые смешан (для начала ноты внутри кадра).
	bool hasMixPos = false;
	uint64 mixSeq = 0;
	uint16 mixOut = 0;
	double offset = 0.0;   // секунды от начала кадра
};

// Смешивание голоса или сохранение буфера — в порядке списка команд.
struct Mark
{
	uint64 seq = 0;
	bool save = false;
	uint16 out = 0;        // смешивание: начало вывода в DMEM
	uint32 dram = 0;       // сохранение: адрес в RDRAM
};

struct Task
{
	double time = -1.0;   // секунды от начала вывода
	uint32 aiStart = 0, aiEnd = 0, rate = 0;  // буфер AI, в котором кадр прозвучал
	std::vector<VoiceEvent> voices;
	std::vector<Mark> marks;
};

class VoiceTracer
{
public:
	usf_voice_trace callbacks{};
	std::vector<Task> tasks;
	std::vector<Note> notes;
	std::vector<Instrument> instruments;
	uint32 aiRate = 0;
	double aiTime = 0.0;
	std::vector<double> busTimes;  // время каждого смешивания с посылкой в реверб

	VoiceTracer()
		: ramToRom(1u << 20, 0)
	{
		callbacks.ctx = this;
		callbacks.pi_dma = [](void *c, uint32_t dram, uint32_t rom, uint32_t len) { static_cast<VoiceTracer *>(c)->PiDma(dram, rom, len); };
		callbacks.ai_dma = [](void *c, uint32_t rate, uint32_t dram, uint32_t samples) { static_cast<VoiceTracer *>(c)->AiDma(rate, dram, samples); };
		callbacks.load = [](void *c, uint16_t dmem, uint32_t dram, uint16_t count) { static_cast<VoiceTracer *>(c)->Load(dmem, dram, count); };
		callbacks.move = [](void *c, uint16_t dmemo, uint16_t dmemi, uint16_t count) { static_cast<VoiceTracer *>(c)->Move(dmemo, dmemi, count); };
		callbacks.clear = [](void *c, uint16_t dmem, uint16_t count) { static_cast<VoiceTracer *>(c)->Clear(dmem, count); };
		callbacks.save = [](void *c, uint16_t, uint32_t dram, uint16_t count) { static_cast<VoiceTracer *>(c)->Save(dram, count); };
		callbacks.adpcm = [](void *c, int init, int loop, int twoBit, uint32_t state, uint16_t dmemo, uint16_t bytes, const int16_t *history,
			unsigned frames, const uint16_t *frameDmem, const uint8_t *frameBytes, const int16_t *samples)
		{
			static_cast<VoiceTracer *>(c)->Adpcm(init != 0, loop != 0, twoBit != 0, state, dmemo, bytes, history, frames, frameDmem, frameBytes, samples);
		};
		callbacks.resample = [](void *c, uint16_t dmemi, uint16_t dmemo, uint16_t bytes, uint32_t pitch) { static_cast<VoiceTracer *>(c)->Resample(dmemi, dmemo, bytes, pitch); };
		callbacks.envmix = [](void *c, uint16_t dmemi, uint16_t out, uint16_t, int32_t dl, int32_t dr, int32_t wl, int32_t wr) { static_cast<VoiceTracer *>(c)->EnvMix(dmemi, out, dl, dr, std::abs(wl) + std::abs(wr)); };
		callbacks.bus = [](void *c, int16_t *, int16_t *, int16_t *, int16_t *, unsigned) { auto &t = *static_cast<VoiceTracer *>(c); t.busTimes.push_back(t.aiTime); };
		callbacks.musyx = [](void *c, const usf_musyx_voice *v) { static_cast<VoiceTracer *>(c)->Musyx(*v); };
		callbacks.task_end = [](void *c) { static_cast<VoiceTracer *>(c)->TaskEnd(); };
	}

	// Ноты, ещё звучащие в конце записи, тоже получают инструмент.
	void Finish()
	{
		for(auto &[voice, builder] : active)
			FinishNote(builder);
		active.clear();
		for(auto &mv : musyx)
			FinishMusyx(mv);
		musyx.clear();
		MergeInstruments();
		for(auto &task : tasks)
			FindOffsets(task);
		// Кадры, буфер которых не дошёл до AI, получают время по соседям.
		double step = 0.0;
		std::vector<double> diffs;
		for(size_t i = 1; i < tasks.size(); i++)
			if(tasks[i].time >= 0 && tasks[i - 1].time >= 0 && tasks[i].time > tasks[i - 1].time)
				diffs.push_back(tasks[i].time - tasks[i - 1].time);
		if(!diffs.empty())
		{
			std::nth_element(diffs.begin(), diffs.begin() + diffs.size() / 2, diffs.end());
			step = diffs[diffs.size() / 2];
		}
		frameStep = step;
		double last = -1.0;
		for(size_t i = 0; i < tasks.size(); i++)
		{
			if(tasks[i].time >= 0 && tasks[i].time > last)
				last = tasks[i].time;
			else if(last >= 0)
				tasks[i].time = last = last + step;
		}
		// Начало записи: кадры до первого известного времени — назад от него.
		size_t first = 0;
		while(first < tasks.size() && tasks[first].time < 0)
			first++;
		if(first == tasks.size())
			return;
		for(size_t i = first; i-- > 0; )
			tasks[i].time = tasks[i + 1].time - step;
	}

	double frameStep = 0.0;

private:
	struct TaskVoice
	{
		bool seen = false;
		bool wantMixPos = false;
		VoiceEvent event;
		int64 gainSum[2]{}, sendSum = 0;
		uint32 gainCount = 0;
	};

	std::vector<uint32> ramToRom;               // на 8 байт RDRAM: смещение в ROM + 1
	std::array<uint64, 0x1000> dmemSource{};    // происхождение байтов DMEM
	std::array<uint32, 0x1000> dmemVoice{};     // голос (адрес состояния + 1)
	std::map<uint32, TaskVoice> current;
	std::map<uint32, NoteBuilder> active;
	std::vector<MusyxVoice> musyx;
	size_t musyxOrder = 0;      // голосов MusyX в этом кадре
	uint32 musyxVoices = 0;
	struct Range { uint32 begin, end; size_t task; };
	std::vector<Range> currentSaves, pendingSaves;
	std::vector<Mark> currentMarks;
	uint64 seq = 0;

	void PiDma(uint32 dram, uint32 rom, uint32 len)
	{
		dram &= 0xFFFFFF;
		for(uint32 offset = 0; offset < len; )
		{
			const uint32 address = dram + offset;
			const size_t granule = address >> 3;
			if(granule >= ramToRom.size())
				break;
			ramToRom[granule] = rom + offset - (address & 7) + 1;
			offset += 8 - (address & 7);
		}
	}

	void AiDma(uint32 rate, uint32 dram, uint32 samples)
	{
		if(!rate)
			return;
		aiRate = rate;
		dram &= 0xFFFFFF;
		const uint32 end = dram + samples * 4;
		for(size_t i = 0; i < pendingSaves.size(); i++)
		{
			const Range &r = pendingSaves[i];
			if(r.begin < end && dram < r.end)
			{
				Task &task = tasks[r.task];
				if(task.time < 0)
				{
					task.time = aiTime;
					task.aiStart = dram;
					task.aiEnd = end;
					task.rate = rate;
				}
				const size_t matched = r.task;
				pendingSaves.erase(std::remove_if(pendingSaves.begin(), pendingSaves.end(), [matched](const Range &x) { return x.task <= matched; }), pendingSaves.end());
				break;
			}
		}
		aiTime += static_cast<double>(samples) / rate;
	}

	uint64 SourceOf(uint32 address) const
	{
		address &= 0xFFFFFF;
		const size_t granule = address >> 3;
		if(granule < ramToRom.size() && ramToRom[granule])
			return SourceRom | (ramToRom[granule] - 1 + (address & 7));
		return SourceRam | address;
	}

	void Load(uint16 dmem, uint32 dram, uint16 count)
	{
		for(uint32 i = 0; i < count; i++)
		{
			dmemSource[(dmem + i) & 0xFFF] = SourceOf(dram + i);
			dmemVoice[(dmem + i) & 0xFFF] = 0;
		}
	}

	void Move(uint16 dmemo, uint16 dmemi, uint16 count)
	{
		std::vector<uint64> source(count);
		std::vector<uint32> voice(count);
		for(uint32 i = 0; i < count; i++)
		{
			source[i] = dmemSource[(dmemi + i) & 0xFFF];
			voice[i] = dmemVoice[(dmemi + i) & 0xFFF];
		}
		for(uint32 i = 0; i < count; i++)
		{
			dmemSource[(dmemo + i) & 0xFFF] = source[i];
			dmemVoice[(dmemo + i) & 0xFFF] = voice[i];
		}
	}

	void Clear(uint16 dmem, uint16 count)
	{
		for(uint32 i = 0; i < count; i++)
		{
			dmemSource[(dmem + i) & 0xFFF] = 0;
			dmemVoice[(dmem + i) & 0xFFF] = 0;
		}
	}

	void Tag(uint16 dmem, uint32 bytes, uint32 voice)
	{
		for(uint32 i = 0; i < bytes; i++)
		{
			dmemVoice[(dmem + i) & 0xFFF] = voice;
			dmemSource[(dmem + i) & 0xFFF] = 0;
		}
	}

	TaskVoice &Voice(uint32 voice)
	{
		TaskVoice &tv = current[voice];
		if(!tv.seen)
		{
			tv.seen = true;
			tv.event.voice = voice;
		}
		return tv;
	}

	void StartNote(uint32 voice, TaskVoice &tv)
	{
		if(auto it = active.find(voice); it != active.end())
		{
			FinishNote(it->second);
			active.erase(it);
		}
		NoteBuilder &builder = active[voice];
		builder.note = notes.size();
		notes.push_back({voice, 0});
		tv.event.note = builder.note;
		tv.event.noteStart = true;
		tv.wantMixPos = true;
	}

	// Начало ноты внутри кадра. Кадр сохраняется в буфер AI одним или
	// несколькими кусками; голос попадает в кусок, сохранённый первым после
	// его смешивания, а внутри куска — со сдвигом своего вывода от вывода
	// голосов, звучащих с начала куска.
	void FindOffsets(Task &task) const
	{
		if(!task.rate || task.aiEnd <= task.aiStart)
			return;
		const auto output = [&](const Mark &m) { return m.save && m.dram >= task.aiStart && m.dram < task.aiEnd; };
		for(auto &ev : task.voices)
		{
			if(!ev.noteStart || !ev.hasMixPos)
				continue;
			size_t save = 0;
			while(save < task.marks.size() && !(output(task.marks[save]) && task.marks[save].seq > ev.mixSeq))
				save++;
			if(save == task.marks.size())
				continue;
			size_t first = save;
			while(first > 0 && !output(task.marks[first - 1]))
				first--;
			uint16 base = ev.mixOut;
			for(size_t i = first; i < save; i++)
				if(!task.marks[i].save)
					base = std::min(base, task.marks[i].out);
			const uint32 samples = (task.marks[save].dram - task.aiStart) / 4 + (ev.mixOut - base) / 2u;
			if(samples < (task.aiEnd - task.aiStart) / 4)
				ev.offset = static_cast<double>(samples) / task.rate;
		}
	}

	void Adpcm(bool init, bool loop, bool twoBit, uint32 state, uint16 dmemo, uint16 bytes, const int16 *history,
		unsigned frames, const uint16 *frameDmem, const uint8 *frameBytes, const int16 *samples)
	{
		const uint32 voice = (state & 0xFFFFFF) + 1;
		Tag(dmemo, 32u + bytes, voice);
		TaskVoice &tv = Voice(voice);
		if(init || !active.count(voice))
		{
			// Голос без начала ноты (звучал до начала записи) — тоже нота.
			if(init || !tv.event.noteStart)
				StartNote(voice, tv);
		}
		NoteBuilder &builder = active[voice];
		tv.event.note = builder.note;
		const uint32 frameSize = twoBit ? 5 : 9;
		for(unsigned f = 0; f < frames; f++)
		{
			Frame frame;
			// Источник кадра — источник его первого байта; если байты
			// пришли не одним куском, кадр не привязан к адресу.
			const uint64 source = dmemSource[frameDmem[f] & 0xFFF];
			const uint64 lastSource = dmemSource[(frameDmem[f] + frameSize - 1) & 0xFFF];
			frame.source = (source && lastSource == source + frameSize - 1) ? source : 0;
			std::copy(frameBytes + f * 9, frameBytes + f * 9 + 9, frame.bytes.begin());
			if(twoBit)
				std::fill(frame.bytes.begin() + 5, frame.bytes.end(), uint8(0));
			std::copy(samples + f * 16, samples + f * 16 + 16, frame.pcm.begin());
			if(f == 0 && loop && !init)
				Restart(builder, frame, history);
			else
				Append(builder, frame);
		}
	}

	static bool SameFrame(const Frame &a, const Frame &b)
	{
		return a.bytes == b.bytes && (!a.source || !b.source || a.source == b.source);
	}

	void Append(NoteBuilder &builder, const Frame &frame)
	{
		if(builder.looped || builder.stopped)
			return;
		if(builder.frames.size() >= MaxInstrumentFrames)
		{
			builder.stopped = true;
			return;
		}
		builder.frames.push_back(frame);
	}

	// Возврат на начало петли: ищем кадр начала среди уже собранных, длину
	// петли — по состоянию декодера, с которого начинается повтор (это
	// 16 отсчётов перед началом петли при бесшовном повторе).
	void Restart(NoteBuilder &builder, const Frame &frame, const int16 *history)
	{
		if(builder.looped || builder.stopped)
			return;
		const auto &frames = builder.frames;
		for(size_t start = frames.size(); start-- > 0; )
		{
			if(!SameFrame(frames[start], frame))
				continue;
			const size_t endFrames = frames.size();
			const int32 minLength = std::max<int32>(1, static_cast<int32>(endFrames - start - 1) * 16 + 1);
			const int32 maxLength = static_cast<int32>(endFrames - start) * 16;
			int64 bestError = std::numeric_limits<int64>::max();
			int32 bestLength = maxLength;
			for(int32 length = minLength; length <= maxLength; length++)
			{
				int64 error = 0;
				for(int32 j = 0; j < 16; j++)
				{
					const int64 pos = static_cast<int64>(start) * 16 - 16 + length + j;
					if(pos < 0)
						continue;
					const int64 d = frames[static_cast<size_t>(pos / 16)].pcm[static_cast<size_t>(pos % 16)] - history[j];
					error += d * d;
				}
				if(error < bestError)
				{
					bestError = error;
					bestLength = length;
				}
			}
			builder.looped = true;
			builder.loopStart = static_cast<int32>(start * 16);
			builder.loopLength = bestLength;
			return;
		}
		// Начало петли не найдено (собранная часть не дошла до него):
		// дальше копить нельзя, иначе повтор войдёт в сэмпл.
		builder.stopped = true;
	}

	static bool Compatible(const std::vector<Frame> &a, const std::vector<Frame> &b)
	{
		const size_t n = std::min(a.size(), b.size());
		for(size_t i = 0; i < n; i++)
			if(!SameFrame(a[i], b[i]))
				return false;
		return true;
	}

	// Отсчёт сжатых данных: блок MusyX ADPCM — 40 байтов на 64 отсчёта.
	uint64 MusyxId(const usf_musyx_voice &v, bool loop, int64 position) const
	{
		const uint32 *dram = loop ? v.loop_dram : v.dram;
		const uint32 size = loop ? v.loop_size : v.size;
		const uint64 sample = static_cast<uint64>(position) + (loop ? v.loop_skipped : v.skipped);
		const uint32 byte = static_cast<uint32>(v.adpcm ? sample / 64 * 40 : sample * 2);
		return (SourceOf(byte < size ? dram[0] + byte : dram[1] + byte - size) << 6) | (v.adpcm ? sample % 64 : 0);
	}

	// Начало петли среди собранных отсчётов: по содержимому, а из нескольких
	// подходящих мест — по адресу, иначе последнее.
	int64 FindMusyxLoop(const MusyxVoice &mv, const usf_musyx_voice &v) const
	{
		const int16 *start = v.loop_samples + v.restart;
		const size_t count = std::min<size_t>(v.loop_count - v.restart, 64);
		const uint64 id = MusyxId(v, true, v.restart);
		int64 best = -1;
		for(size_t i = std::min<size_t>(mv.pcm.size(), static_cast<size_t>(mv.end)); i-- > 0; )
		{
			// Конец петли может быть ближе, чем count отсчётов.
			if(!std::equal(start, start + std::min(count, mv.pcm.size() - i), mv.pcm.begin() + i))
				continue;
			if(mv.ids[i] == id)
				return static_cast<int64>(i);
			if(best < 0 && mv.pcm.size() - i >= 16)
				best = static_cast<int64>(i);
		}
		return best;
	}

	void Musyx(const usf_musyx_voice &v)
	{
		const size_t order = musyxOrder++, task = tasks.size();
		const bool startLoaded = v.start >= 0 && static_cast<unsigned>(v.start) < v.count;
		const uint64 id = startLoaded ? MusyxId(v, false, v.start) : 0;
		MusyxVoice *mv = nullptr;
		size_t distance = SIZE_MAX;
		for(auto &old : musyx)
		{
			const size_t d = std::max(old.order, order) - std::min(old.order, order);
			if(old.task + 1 == task && startLoaded && old.nextId == id && old.nextFraction == v.fraction && old.table == v.table && d < distance)
			{
				mv = &old;
				distance = d;
			}
		}
		const bool started = !mv;
		if(started)
		{
			musyx.emplace_back();
			mv = &musyx.back();
			mv->voice = ++musyxVoices;
			mv->note = notes.size();
			mv->table = v.table;
			notes.push_back({mv->voice, 0});
		} else if(mv->wrapped)
		{
			mv->loopedOn = true;
		}
		mv->order = order;
		mv->task = task;
		mv->audible |= v.dry_l || v.dry_r || v.wet;

		// Новые отсчёты — вслед за уже собранными.
		const int64 base = mv->position - v.start;
		if(!mv->stopped && !mv->wrapped)
		{
			const int64 from = static_cast<int64>(mv->pcm.size()) - base;
			if(from < 0 || mv->pcm.size() + v.count > MaxInstrumentFrames * 16)
				mv->stopped = true;
			else
				for(int64 i = from; i < static_cast<int64>(v.count); i++)
				{
					mv->pcm.push_back(v.samples[i]);
					mv->ids.push_back(MusyxId(v, false, i));
				}
		}
		if(v.wrapped)
		{
			if(!mv->wrapped && !mv->stopped)
			{
				mv->end = base + v.end;
				if(!v.restart_in_loop)
				{
					mv->loopStart = base + v.restart;
				} else if(static_cast<unsigned>(v.restart) < v.loop_count)
				{
					mv->loopStart = FindMusyxLoop(*mv, v);
				}
				if(mv->loopStart >= 0 && mv->loopStart < mv->end)
					mv->loopEnd = mv->end;
				else
					mv->loopStart = -1;
			}
			mv->wrapped = true;
			mv->loopedOn |= v.restart_in_loop != 0;
		}
		mv->position = base + v.next;
		mv->nextFraction = v.next_fraction;
		const unsigned loaded = v.next_in_loop ? v.loop_count : v.count;
		mv->nextId = (v.next >= 0 && static_cast<unsigned>(v.next) < loaded) ? MusyxId(v, v.next_in_loop != 0, v.next) : 0;

		TaskVoice &tv = Voice(mv->voice);
		tv.event.note = mv->note;
		tv.event.noteStart = started;
		tv.event.hasPitch = tv.event.hasGain = true;
		tv.event.pitch = v.pitch;
		tv.event.gain[0] = v.dry_l;
		tv.event.gain[1] = v.dry_r;
		tv.event.send = 2 * std::abs(v.wet);  // одна шина на обе стороны
	}

	// Собранный сэмпл — кадрами по 16 отсчётов, как у остальных голосов.
	void FinishMusyx(MusyxVoice &mv)
	{
		if(!mv.audible)
		{
			notes[mv.note].instrument = SIZE_MAX;
			return;
		}
		NoteBuilder builder;
		builder.note = mv.note;
		if(!mv.ids.empty())
		{
			// Петля в окне кадра (без отдельного буфера) неотличима от конца
			// сэмпла, пока голос не прозвучал дальше: тогда это конец.
			const bool looped = mv.loopEnd > 0 && mv.loopedOn;
			const int64 end = looped ? mv.loopEnd : mv.end;
			if(looped)
			{
				builder.looped = true;
				builder.loopStart = static_cast<int32>(mv.loopStart);
				builder.loopLength = static_cast<int32>(mv.loopEnd - mv.loopStart);
			} else if(end > 0)
			{
				builder.length = static_cast<int32>(end);
			}
			if(end > 0 && end <= static_cast<int64>(mv.pcm.size()))
				mv.pcm.resize(static_cast<size_t>((end + 15) / 16 * 16));
			for(size_t i = 0; i + 16 <= mv.pcm.size(); i += 16)
			{
				Frame frame;
				// Игры MusyX перекладывают сэмплы по памяти: адрес в RDRAM
				// ничего не говорит, сэмпл узнаётся по отсчётам.
				if(!i && (mv.ids[0] >> 6) >= SourceRom && (mv.ids[0] >> 6) < SourceRam)
					frame.source = mv.ids[0] >> 6;
				std::copy(mv.pcm.begin() + i, mv.pcm.begin() + i + 16, frame.pcm.begin());
				uint64 hash = 14695981039346656037u;
				for(const int16 s : frame.pcm)
					hash = (hash ^ static_cast<uint16>(s)) * 1099511628211u;
				for(size_t b = 0; b < 8; b++)
					frame.bytes[b] = static_cast<uint8>(hash >> (b * 8));
				builder.frames.push_back(frame);
			}
		}
		FinishNote(builder);
	}

	void FinishNote(NoteBuilder &builder)
	{
		Note &note = notes[builder.note];
		if(builder.frames.empty())
		{
			note.instrument = SIZE_MAX;
			return;
		}
		// Тот же сэмпл: первый кадр из того же места и совпадающие байты
		// на общей длине.
		for(size_t i = 0; i < instruments.size(); i++)
		{
			Instrument &ins = instruments[i];
			if(!SameFrame(ins.frames[0], builder.frames[0]) || !Compatible(ins.frames, builder.frames))
				continue;
			if(builder.looped && ins.loopStart >= 0 && (ins.loopStart != builder.loopStart || ins.loopLength != builder.loopLength))
				continue;
			if(builder.frames.size() > ins.frames.size())
				ins.frames = std::move(builder.frames);
			if(builder.looped && ins.loopStart < 0)
			{
				ins.loopStart = builder.loopStart;
				ins.loopLength = builder.loopLength;
			}
			if(!ins.length)
				ins.length = builder.length;
			ins.notes++;
			note.instrument = i;
			return;
		}
		Instrument ins;
		ins.frames = std::move(builder.frames);
		if(builder.looped)
		{
			ins.loopStart = builder.loopStart;
			ins.loopLength = builder.loopLength;
		}
		ins.length = builder.length;
		ins.notes = 1;
		note.instrument = instruments.size();
		instruments.push_back(std::move(ins));
	}

	// Место, где сэмпл a лежит внутри b (или продолжает его), -1 — нигде.
	static int64 FindInside(const Instrument &a, const std::vector<int16> &pcmA, const Instrument &b, const std::vector<int16> &pcmB)
	{
		const uint64 sourceA = a.frames[0].source, sourceB = b.frames[0].source;
		// Сжатые данные короче отсчётов: по адресам ROM ясно, что искать негде.
		if(sourceA && sourceB && (sourceA < sourceB || sourceA - sourceB > pcmB.size()))
			return -1;
		constexpr size_t enough = 512;
		for(size_t d = 0; d < pcmB.size(); d++)
		{
			const size_t common = std::min(pcmA.size(), pcmB.size() - d);
			if(common < std::min(pcmA.size(), enough))
				return -1;
			if(!std::equal(pcmA.begin(), pcmA.begin() + common, pcmB.begin() + d))
				continue;
			const int32 shift = static_cast<int32>(d);
			if(a.loopStart >= 0 && b.loopStart >= 0 && (a.loopStart + shift != b.loopStart || a.loopLength != b.loopLength))
				continue;
			if(a.length && b.length && a.length + shift != b.length)
				continue;
			// Один с петлёй, другой её конец прошёл или кончился — разные.
			const auto plainPastLoop = [](const Instrument &loop, int32 loopShift, const Instrument &plain, size_t plainEnd)
			{
				return loop.loopStart >= 0 && plain.loopStart < 0 && (plain.length || plainEnd > static_cast<size_t>(loop.loopStart + loop.loopLength + loopShift) + 64);
			};
			if(plainPastLoop(b, 0, a, d + pcmA.size()) || plainPastLoop(a, shift, b, pcmB.size()))
				continue;
			return static_cast<int64>(d);
		}
		return -1;
	}

	// Один сэмпл, начатый с разных мест, — один инструмент: ноты получают
	// смещение от его начала.
	void MergeInstruments()
	{
		std::vector<std::vector<int16>> pcm(instruments.size());
		for(size_t i = 0; i < instruments.size(); i++)
			for(const auto &frame : instruments[i].frames)
				pcm[i].insert(pcm[i].end(), frame.pcm.begin(), frame.pcm.end());
		std::vector<size_t> target(instruments.size());
		std::vector<int64> shift(instruments.size(), 0);
		for(size_t i = 0; i < target.size(); i++)
			target[i] = i;
		for(bool changed = true; changed; )
		{
			changed = false;
			for(size_t a = 0; a < instruments.size(); a++)
			{
				for(size_t b = 0; b < instruments.size() && target[a] == a; b++)
				{
					if(a == b || target[b] != b)
						continue;
					const int64 d = FindInside(instruments[a], pcm[a], instruments[b], pcm[b]);
					if(d < 0)
						continue;
					Instrument &from = instruments[a], &to = instruments[b];
					if(static_cast<size_t>(d) + pcm[a].size() > pcm[b].size())
						pcm[b].insert(pcm[b].end(), pcm[a].begin() + (pcm[b].size() - static_cast<size_t>(d)), pcm[a].end());
					if(from.loopStart >= 0 && to.loopStart < 0)
					{
						to.loopStart = from.loopStart + static_cast<int32>(d);
						to.loopLength = from.loopLength;
					}
					if(from.length && !to.length)
						to.length = from.length + static_cast<int32>(d);
					to.notes += from.notes;
					target[a] = b;
					shift[a] = d;
					changed = true;
				}
			}
		}
		std::vector<size_t> index(instruments.size(), SIZE_MAX);
		std::vector<Instrument> merged;
		for(size_t i = 0; i < instruments.size(); i++)
		{
			if(target[i] != i)
				continue;
			index[i] = merged.size();
			Instrument &ins = instruments[i];
			ins.frames.resize(pcm[i].size() / 16);
			for(size_t s = 0; s < ins.frames.size() * 16; s++)
				ins.frames[s / 16].pcm[s % 16] = pcm[i][s];
			merged.push_back(std::move(ins));
		}
		for(auto &note : notes)
		{
			if(note.instrument >= target.size())
				continue;
			int64 offset = 0;
			size_t i = note.instrument;
			for(; target[i] != i; i = target[i])
				offset += shift[i];
			note.instrument = index[i];
			note.offset = static_cast<SmpLength>(offset);
		}
		instruments = std::move(merged);
	}

	void Resample(uint16 dmemi, uint16 dmemo, uint16 bytes, uint32 pitch)
	{
		const uint32 voice = dmemVoice[dmemi & 0xFFF];
		if(!voice || !current.count(voice))
			return;
		TaskVoice &tv = current[voice];
		tv.event.hasPitch = true;
		tv.event.pitch = pitch;
		Tag(dmemo, bytes, voice);
	}

	void Save(uint32 dram, uint16 count)
	{
		dram &= 0xFFFFFF;
		currentSaves.push_back({dram, dram + count, 0});
		Mark m;
		m.seq = ++seq;
		m.save = true;
		m.dram = dram;
		currentMarks.push_back(m);
	}

	void EnvMix(uint16 dmemi, uint16 out, int32 dl, int32 dr, int32 send)
	{
		const uint32 voice = dmemVoice[dmemi & 0xFFF];
		Mark m;
		m.seq = ++seq;
		m.out = out;
		currentMarks.push_back(m);
		if(!voice || !current.count(voice))
			return;
		TaskVoice &tv = current[voice];
		if(tv.wantMixPos || (!tv.event.hasMixPos && tv.event.noteStart))
		{
			tv.wantMixPos = false;
			tv.event.hasMixPos = true;
			tv.event.mixSeq = m.seq;
			tv.event.mixOut = out;
		}
		// Несколько проходов смесителя за кадр (по кускам буфера) — среднее.
		tv.gainSum[0] += dl;
		tv.gainSum[1] += dr;
		tv.sendSum += send;
		tv.gainCount++;
		tv.event.hasGain = true;
		tv.event.gain[0] = static_cast<int32>(tv.gainSum[0] / tv.gainCount);
		tv.event.gain[1] = static_cast<int32>(tv.gainSum[1] / tv.gainCount);
		tv.event.send = static_cast<int32>(tv.sendSum / tv.gainCount);
	}

	void TaskEnd()
	{
		// Голос MusyX, которого нет в списке, отзвучал.
		musyxOrder = 0;
		for(auto it = musyx.begin(); it != musyx.end(); )
		{
			if(it->task == tasks.size())
			{
				++it;
				continue;
			}
			FinishMusyx(*it);
			it = musyx.erase(it);
		}
		Task task;
		for(auto &[voice, tv] : current)
		{
			if(tv.event.note == SIZE_MAX)
				continue;
			task.voices.push_back(tv.event);
		}
		const size_t index = tasks.size();
		task.marks = std::move(currentMarks);
		currentMarks.clear();
		tasks.push_back(std::move(task));
		for(const auto &r : currentSaves)
			pendingSaves.push_back({r.begin, r.end, index});
		currentSaves.clear();
		// Буферы, не дождавшиеся AI за 64 кадра, больше не ждём.
		pendingSaves.erase(std::remove_if(pendingSaves.begin(), pendingSaves.end(), [index](const Range &r) { return r.task + 64 < index; }), pendingSaves.end());
		current.clear();
		dmemVoice.fill(0);
	}
};

// Реверб игры — линейная обработка шины посылок. Три коротких прогона без
// посылок голосов (без импульса, с импульсом в прямой шине и в шине реверба)
// дают его отклик относительно прямого звука.
struct ReverbProbe
{
	usf_voice_trace callbacks{};
	size_t position = 0, calls = 0;
	bool wet = false, inject = false;

	// Импульс сразу в обе стороны: партии чаще всего стоят у середины.
	// Шина реверба в прогоне пуста, поэтому там импульс больше.
	static constexpr int DryLevel = 12000, WetLevel = 30000;
	void Inject(int16 *dryL, int16 *dryR, int16 *wetL, int16 *wetR)
	{
		if(calls++ != position || !inject)
			return;
		int16 *const left = wet ? wetL : dryL, *const right = wet ? wetR : dryR;
		for(int16 *s : {left, right})
		{
			*s = mpt::saturate_cast<int16>(*s + (wet ? WetLevel : DryLevel));
			if(left == right)
				break;  // шина реверба MusyX одна на обе стороны
		}
	}
};

struct ReverbShape
{
	bool valid = false;
	double delay = 0.0;    // секунды, за которые приходит первая десятая энергии
	double energy = 0.0;   // энергия относительно посылки
	double decay = 0.0;    // секунды на 60 дБ
	double decayHF = 1.0;  // то же для верха, доля
	double width = 0.0;    // 0 — моно
};

// Полосы ниже 1,5 кГц и выше 4 кГц (фильтры второго порядка).
std::vector<double> ReverbBand(const std::vector<double> &in, bool high)
{
	const double w = 2.0 * mpt::numbers::pi * (high ? 4000.0 : 1500.0) / ImportRate, cs = std::cos(w), alpha = std::sin(w) / std::sqrt(2.0);
	const double a0 = 1.0 + alpha, b1 = (high ? -(1.0 + cs) : (1.0 - cs)) / a0, b0 = std::abs(b1) / 2.0, a1 = -2.0 * cs / a0, a2 = (1.0 - alpha) / a0;
	std::vector<double> out(in.size());
	double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
	for(size_t i = 0; i < in.size(); i++)
	{
		const double y = b0 * in[i] + b1 * x1 + b0 * x2 - a1 * y1 - a2 * y2;
		x2 = x1; x1 = in[i]; y2 = y1; y1 = y;
		out[i] = y;
	}
	return out;
}

double Energy(const std::vector<double> &x, size_t from, size_t to)
{
	double sum = 0.0;
	for(size_t i = from; i < std::min(to, x.size()); i++)
		sum += x[i] * x[i];
	return sum;
}

// Время спада на 60 дБ — прямая по энергии отрезков в 50 мс от самого
// громкого до уровня шума округления; 0, если спада не видно.
double DecaySeconds(const std::vector<double> &left, const std::vector<double> &right)
{
	constexpr size_t block = ImportRate / 20;
	std::vector<double> level;
	for(size_t i = 0; i + block <= left.size(); i += block)
		level.push_back(10.0 * std::log10(Energy(left, i, i + block) + Energy(right, i, i + block) + 1e-12));
	if(level.size() < 12)
		return 0.0;
	const size_t first = std::max_element(level.begin(), level.end()) - level.begin();
	std::vector<double> tail(level.end() - 10, level.end());
	std::nth_element(tail.begin(), tail.begin() + 5, tail.end());
	const double floor = std::max(tail[5] + 6.0, level[first] - 45.0);
	size_t last = first;
	for(size_t i = first; i < std::min(level.size(), last + 4); i++)
		if(level[i] > floor)
			last = i;
	double sx = 0, sy = 0, sxx = 0, sxy = 0, n = 0;
	for(size_t i = first; i <= last; i++)
	{
		const double x = static_cast<double>(i - first);
		sx += x; sy += level[i]; sxx += x * x; sxy += x * level[i]; n += 1.0;
	}
	if(n < 3.0)
		return 0.0;
	const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);  // дБ на отрезок
	return (slope < -0.05) ? -60.0 / slope * 0.05 : 0.0;
}

// base, dry, wet — стереозаписи трёх прогонов.
ReverbShape MeasureReverb(const std::vector<int16> &base, const std::vector<int16> &dry, const std::vector<int16> &wet)
{
	ReverbShape shape;
	const size_t length = base.size() / 2;
	size_t peak = 0;
	int best = 0;
	for(size_t i = 0; i < length; i++)
	{
		const int d = std::max(std::abs(dry[i * 2] - base[i * 2]), std::abs(dry[i * 2 + 1] - base[i * 2 + 1]));
		if(d > best)
		{
			best = d;
			peak = i;
		}
	}
	constexpr size_t margin = 64;
	if(best < 1000 || peak < margin || peak + ImportRate > length)
		return shape;
	std::vector<double> impulse[2], side[2];
	for(size_t i = peak - margin; i < length; i++)
	{
		for(size_t s = 0; s < 2; s++)
		{
			if(i < peak + margin)
				impulse[s].push_back(double(dry[i * 2 + s] - base[i * 2 + s]) * ReverbProbe::WetLevel / ReverbProbe::DryLevel);
			side[s].push_back(double(wet[i * 2 + s] - base[i * 2 + s]));
		}
	}
	double loudest = 0.0;
	for(const auto &s : side)
		for(const double x : s)
			loudest = std::max(loudest, std::abs(x));
	if(loudest < 16.0)
		return shape;
	size_t onset = 0;
	while(std::max(std::abs(side[0][onset]), std::abs(side[1][onset])) < loudest * 0.1)
		onset++;
	shape.decay = DecaySeconds(side[0], side[1]);
	if(shape.decay <= 0.0)
		return shape;
	// Хвост ниже шума округления не считаем.
	const size_t end = std::min(side[0].size(), onset + static_cast<size_t>(std::max(0.3, shape.decay * 0.6) * ImportRate));
	double band[2]{}, reference[2]{}, decay[2]{};
	for(size_t b = 0; b < 2; b++)
	{
		const auto l = ReverbBand(side[0], b != 0), r = ReverbBand(side[1], b != 0), dl = ReverbBand(impulse[0], b != 0), dr = ReverbBand(impulse[1], b != 0);
		// Шум округления: последние полсекунды прогона.
		const size_t noiseStart = l.size() - ImportRate / 2;
		const double noise = (Energy(l, noiseStart, l.size()) + Energy(r, noiseStart, r.size())) / (ImportRate / 2);
		const auto energy = [&](size_t from, size_t to) { return std::max(0.0, Energy(l, from, to) + Energy(r, from, to) - noise * static_cast<double>(to - from)); };
		band[b] = energy(onset, end);
		reference[b] = Energy(dl, 0, dl.size()) + Energy(dr, 0, dr.size());
		if(!b && reference[0] > 0.0)
		{
			// Громкость и ширина — по низу, верх глушит спад.
			shape.energy = band[0] / reference[0];
			double sum = 0.0, difference = 0.0;
			for(size_t i = onset; i < end; i++)
			{
				sum += (l[i] + r[i]) * (l[i] + r[i]);
				difference += (l[i] - r[i]) * (l[i] - r[i]);
			}
			shape.width = std::min(1.0, std::sqrt(difference / std::max(sum, 1.0)));
			const double total = Energy(l, onset, end) + Energy(r, onset, end);
			size_t arrival = onset;
			for(double seen = 0.0; arrival < end && seen < total * 0.1; arrival++)
				seen += l[arrival] * l[arrival] + r[arrival] * r[arrival];
			shape.delay = (arrival > margin) ? static_cast<double>(arrival - margin) / ImportRate : 0.0;
		}
		decay[b] = DecaySeconds(l, r);
	}
	if(decay[0] > 0.0 && decay[1] > 0.0)
		shape.decayHF = decay[1] / decay[0];
	shape.valid = shape.energy > 0.0;
	return shape;
}

#ifndef NO_PLUGINS
// Встроенный Room Reverb с такими же спадом, задержкой, шириной и громкостью.
// send — посылка относительно прямого звука.
void SetReverbPlugin(SNDMIXPLUGIN &plugin, const ReverbShape &shape, double send, const mpt::ustring &name)
{
	mpt::reconstruct(plugin);
	plugin.Info.dwPluginId1 = BuiltinEffect::PluginMagic;
	plugin.Info.dwPluginId2 = RoomReverb::PluginID;
	plugin.Info.gain = 10;
	plugin.Info.szName = mpt::ToCharset(mpt::Charset::Windows1252, name);
	plugin.Info.szLibraryName = "Room Reverb";
	// Гребёнки схемы Freeverb: в среднем 31 мс на круг, обратная связь 0,7–0,98.
	constexpr double loop = 0.0312;
	const double feedback = std::clamp(std::pow(10.0, -3.0 * loop / shape.decay), 0.7, 0.98);
	const double highLoss = std::pow(feedback, 1.0 / std::clamp(shape.decayHF, 0.1, 1.0) - 1.0);
	// Энергия хвоста при Wet = 1: восемь гребёнок и четыре фазовых звена.
	const double unitEnergy = 0.96 / (1.0 - feedback * feedback);
	std::array<double, RoomReverb::kNumParameters> params{};
	params[RoomReverb::kRoomSize] = (feedback - 0.7) / 0.28;
	params[RoomReverb::kDamping] = (1.0 - highLoss) / (1.0 + highLoss) / 0.4;
	params[RoomReverb::kWidth] = shape.width;
	params[RoomReverb::kPreDelay] = (shape.delay - loop) / 0.2;
	params[RoomReverb::kDry] = 1.0;
	params[RoomReverb::kWet] = send * std::sqrt(shape.energy / unitEnergy);
	std::array<float32le, 1 + RoomReverb::kNumParameters> data{};
	for(size_t i = 0; i < params.size(); i++)
		data[i + 1] = static_cast<float>(std::clamp(params[i], 0.0, 1.0));
	plugin.pluginData.resize(sizeof(data));
	memcpy(plugin.pluginData.data(), data.data(), sizeof(data));
}
#endif

} // namespace


CSoundFile::ProbeResult CSoundFile::ProbeFileHeaderUSF(MemoryFileReader file, const uint64 *pfilesize)
{
	if(!file.CanRead(16))
		return ProbeWantMoreData;
	uint32 reservedSize = 0;
	if(!ReadHeader(file, reservedSize) || (pfilesize && *pfilesize < 16ull + reservedSize))
		return ProbeFailure;
	return ProbeSuccess;
}


bool CSoundFile::ReadUSF(FileReader &file, ModLoadingFlags loadFlags)
{
	uint32 reservedSize = 0;
	file.Rewind();
	if(!ReadHeader(file, reservedSize) || !file.CanRead(reservedSize))
		return false;
	if(loadFlags == onlyVerifyHeader)
		return true;
	file.Rewind();

	Tags tags;
	std::string failedLibrary;
	const auto openState = [&](Tags &stateTags) -> UsfState
	{
		UsfState newState(std::malloc(usf_get_state_size()), [](void *s) { usf_shutdown(s); std::free(s); });
		if(!newState)
			return newState;
		usf_clear(newState.get());
		file.Rewind();
		if(!ReadLayers(file, newState.get(), stateTags, failedLibrary, 0))
			return UsfState(nullptr, [](void *) { });
		usf_set_compare(newState.get(), !GetTag(stateTags, "_enablecompare").empty());
		usf_set_fifo_full(newState.get(), !GetTag(stateTags, "_enablefifofull").empty());
		usf_set_hle_audio(newState.get(), 1);
		return newState;
	};
	UsfState state = openState(tags);
	if(!state)
	{
		if(!failedLibrary.empty())
			AddToLog(LogError, MPT_UFORMAT("Could not load the USF library {}. Keep it in the same folder as the song.")(mpt::ToUnicode(mpt::Charset::UTF8, failedLibrary)));
		return false;
	}

	const uint32 duration = std::max(1u, ParseMilliseconds(GetTag(tags, "length"), 150000));
	const uint32 fade = ParseMilliseconds(GetTag(tags, "fade"), 5000);
	const auto frames = [](uint32 ms) { return static_cast<SmpLength>(static_cast<uint64>(ms) * ImportRate / 1000); };
	const SmpLength fadeStart = frames(duration);
	const SmpLength length = frames(std::min(duration + fade, MaxDurationSeconds * 1000));
	const auto readText = [&](std::string_view field)
	{
		const auto charset = GetTag(tags, "utf8") == "1" ? mpt::Charset::UTF8 : mpt::Charset::Windows1252;
		return mpt::ToUnicode(charset, GetTag(tags, field));
	};

	// Эмуляция всей песни: трасса голосов и, на случай, если голосов нет,
	// обычная стереозапись.
	VoiceTracer tracer;
	usf_set_voice_trace(state.get(), &tracer.callbacks);
	std::vector<int16> stereo;
	try
	{
		stereo.resize(static_cast<size_t>(length) * 2);
	} catch(mpt::out_of_memory e)
	{
		mpt::delete_out_of_memory(e);
		return false;
	}
	{
		const RoundingGuard roundingGuard;
		for(SmpLength pos = 0; pos < length; )
		{
			const auto count = std::min<SmpLength>(4096, length - pos);
			if(const char *error = usf_render_resampled(state.get(), stereo.data() + 2 * pos, count, ImportRate))
			{
				AddToLog(LogError, MPT_UFORMAT("USF decoder: {}")(mpt::ToUnicode(mpt::Charset::ASCII, error)));
				return false;
			}
			pos += count;
		}
	}
	usf_set_voice_trace(state.get(), nullptr);
	tracer.Finish();

	// Отклик реверба снимается там, где песня им уже пользуется.
	const auto probeReverb = [&]() -> ReverbShape
	{
#ifndef NO_PLUGINS
		if(tracer.busTimes.empty())
			return {};
		const size_t position = std::min<size_t>(tracer.busTimes.size() / 2, 400);
		const SmpLength probeLength = static_cast<SmpLength>((tracer.busTimes[position] + 3.5) * ImportRate);
		std::vector<int16> renders[3];
		for(int pass = 0; pass < 3; pass++)
		{
			ReverbProbe probe;
			probe.position = position;
			probe.inject = pass > 0;
			probe.wet = pass == 2;
			probe.callbacks.ctx = &probe;
			probe.callbacks.wet_mute = 1;
			probe.callbacks.bus = [](void *c, int16_t *dl, int16_t *dr, int16_t *wl, int16_t *wr, unsigned) { static_cast<ReverbProbe *>(c)->Inject(dl, dr, wl, wr); };
			Tags probeTags;
			UsfState probeState = openState(probeTags);
			if(!probeState)
				return {};
			usf_set_voice_trace(probeState.get(), &probe.callbacks);
			renders[pass].resize(static_cast<size_t>(probeLength) * 2);
			const RoundingGuard roundingGuard;
			if(usf_render_resampled(probeState.get(), renders[pass].data(), probeLength, ImportRate))
				return {};
		}
		return MeasureReverb(renders[0], renders[1], renders[2]);
#else
		return {};
#endif
	};

	const double totalSeconds = static_cast<double>(length) / ImportRate;
	const double fadeSeconds = static_cast<double>(fadeStart) / ImportRate;
	// Модуль из голосов: канал — голос микшера, инструмент — сэмпл,
	// строка — кадр звука N64 (обычно 1/60 или 1/50 с).
	const auto readVoices = [&]() -> bool
	{
		if(!tracer.aiRate || tracer.instruments.empty() || tracer.frameStep <= 0.0)
			return false;
		// Строка — кадр, его половина, если кадр длиннее ~17 мс, или несколько
		// коротких кадров (MusyX — 4 или 9 мс); четыре тика в строке: начала
		// нот внутри строки ставятся задержкой SDx.
		const int rowsPerFrame = std::max(1, static_cast<int>(std::lround(tracer.frameStep / 0.0175)));
		const int framesPerRow = std::max(1, static_cast<int>(std::lround(0.0175 / tracer.frameStep)));
		const double rowSeconds = tracer.frameStep * framesPerRow / rowsPerFrame;
		constexpr int ticksPerRow = 4;
		const ROWINDEX numRows = static_cast<ROWINDEX>(std::max(1.0, std::ceil(totalSeconds / rowSeconds - 1e-6)));
		const auto semitones = [&](uint32 pitch) { return 12.0 * std::log2(pitch / 65536.0 * tracer.aiRate); };

		const size_t numInstruments = std::min<size_t>(tracer.instruments.size(), MAX_SAMPLES - 1);
		// Каналы — по инструментам: голос микшера N64 берёт любую ноту любого
		// инструмента, поэтому ноты раскладываются заново. У каждого инструмента
		// свои каналы (столько, сколько его нот звучит разом), нота идёт
		// в первый свободный. Инструменты — в порядке первой ноты. Если каналов
		// выходит слишком много, своими остаются самые занятые, а остальные
		// ноты делят общие каналы.
		constexpr size_t MaxOwnedLayout = 64;
		std::vector<CHANNELINDEX> channelOf(tracer.notes.size(), CHANNELINDEX_INVALID);
		std::vector<size_t> channelInstrument;
		CHANNELINDEX numChannels = 0;
		// Немой хвост ноты канал не занимает.
		std::vector<double> lastAudible(tracer.notes.size(), -1.0);
		for(const auto &task : tracer.tasks)
			for(const auto &ev : task.voices)
				if(ev.note != SIZE_MAX && (!ev.hasGain || ev.gain[0] || ev.gain[1] || ev.send))
					lastAudible[ev.note] = task.time;
		{
			struct Span
			{
				double first = -1.0, last = -1.0;
			};
			std::vector<Span> span(tracer.notes.size());
			std::vector<size_t> order;
			for(const auto &task : tracer.tasks)
			{
				if(task.time >= totalSeconds)
					break;
				for(const auto &ev : task.voices)
				{
					if(ev.note == SIZE_MAX || tracer.notes[ev.note].instrument >= numInstruments || task.time > lastAudible[ev.note])
						continue;
					Span &sp = span[ev.note];
					if(sp.first < 0.0)
					{
						sp.first = task.time;
						order.push_back(ev.note);
					}
					sp.last = task.time;
				}
			}
			// Канал свободен, если его прошлая нота отзвучала до начала новой.
			std::vector<std::vector<size_t>> slots(numInstruments);  // номера слотов по инструменту
			std::vector<double> slotBusy;
			std::vector<size_t> slotOf(tracer.notes.size(), SIZE_MAX);
			std::vector<size_t> instrumentOrder;
			for(const size_t n : order)
			{
				const size_t ins = tracer.notes[n].instrument;
				if(slots[ins].empty())
					instrumentOrder.push_back(ins);
				size_t found = SIZE_MAX;
				for(const size_t s : slots[ins])
					if(slotBusy[s] < span[n].first)
					{
						found = s;
						break;
					}
				if(found == SIZE_MAX)
				{
					found = slotBusy.size();
					slotBusy.push_back(0.0);
					slots[ins].push_back(found);
				}
				slotBusy[found] = span[n].last;
				slotOf[n] = found;
			}
			std::vector<uint8> shared(slotBusy.size(), 0);
			size_t numShared = 0;
			if(slotBusy.size() > MaxOwnedLayout)
			{
				std::vector<size_t> slotNotes(slotBusy.size(), 0);
				for(const size_t n : order)
					slotNotes[slotOf[n]]++;
				std::vector<size_t> rare(slotBusy.size());
				std::iota(rare.begin(), rare.end(), size_t(0));
				std::stable_sort(rare.begin(), rare.end(), [&](size_t a, size_t b) { return slotNotes[a] < slotNotes[b]; });
				std::vector<double> busy;
				std::vector<size_t> sharedOf(tracer.notes.size(), SIZE_MAX);
				size_t owned = slotBusy.size();
				for(const size_t s : rare)
				{
					shared[s] = 1;
					owned--;
					// Ноты общих каналов раскладываются заново по времени.
					busy.clear();
					for(const size_t n : order)
					{
						if(!shared[slotOf[n]])
							continue;
						size_t found = 0;
						while(found < busy.size() && busy[found] >= span[n].first)
							found++;
						if(found == busy.size())
							busy.push_back(0.0);
						busy[found] = span[n].last;
						sharedOf[n] = found;
					}
					if(owned + busy.size() <= MaxOwnedLayout)
						break;
				}
				numShared = busy.size();
				for(const size_t n : order)
					if(shared[slotOf[n]])
						slotOf[n] = slotBusy.size() + sharedOf[n];
			}
			std::vector<CHANNELINDEX> channelOfSlot(slotBusy.size() + numShared, CHANNELINDEX_INVALID);
			for(const size_t ins : instrumentOrder)
				for(const size_t s : slots[ins])
				{
					if(shared[s])
						continue;
					channelOfSlot[s] = static_cast<CHANNELINDEX>(channelInstrument.size());
					channelInstrument.push_back(ins);
				}
			for(size_t s = 0; s < numShared; s++)
			{
				channelOfSlot[slotBusy.size() + s] = static_cast<CHANNELINDEX>(channelInstrument.size());
				channelInstrument.push_back(SIZE_MAX);
			}
			if(channelInstrument.empty() || channelInstrument.size() > MAX_BASECHANNELS)
				return false;
			numChannels = static_cast<CHANNELINDEX>(channelInstrument.size());
			for(size_t n = 0; n < tracer.notes.size(); n++)
				if(slotOf[n] != SIZE_MAX)
					channelOf[n] = channelOfSlot[slotOf[n]];
		}

		// Высота нот: у каждого инструмента нота до-5 выбирается так, чтобы
		// начала нот ложились на полутоны (круговое среднее дробных частей),
		// и как можно ближе к средней высоте его нот.
		std::vector<double> notePitch(tracer.notes.size(), std::numeric_limits<double>::quiet_NaN());
		for(const auto &task : tracer.tasks)
			for(const auto &ev : task.voices)
				if(ev.note != SIZE_MAX && ev.hasPitch && ev.pitch && std::isnan(notePitch[ev.note]))
					notePitch[ev.note] = semitones(ev.pitch);
		std::vector<double> center(numInstruments, 0.0);
		{
			std::vector<double> sx(numInstruments), sy(numInstruments), sum(numInstruments);
			std::vector<uint32> count(numInstruments);
			for(size_t n = 0; n < tracer.notes.size(); n++)
			{
				const size_t ins = tracer.notes[n].instrument;
				if(ins >= numInstruments || std::isnan(notePitch[n]))
					continue;
				const double angle = 2.0 * mpt::numbers::pi * notePitch[n];
				sx[ins] += std::cos(angle);
				sy[ins] += std::sin(angle);
				sum[ins] += notePitch[n];
				count[ins]++;
			}
			for(size_t i = 0; i < numInstruments; i++)
			{
				if(!count[i])
				{
					center[i] = 12.0 * std::log2(16000.0);
					continue;
				}
				const double phase = std::atan2(sy[i], sx[i]) / (2.0 * mpt::numbers::pi);
				const double mean = sum[i] / count[i];
				center[i] = phase + std::round(mean - phase);
			}
		}
		const auto noteOf = [&](size_t ins, double pitch) { return static_cast<int>(std::lround(pitch - center[ins])); };

		// Диапазон подстройки инструмента — наибольший уход высоты от ноты.
		std::vector<double> bend(numInstruments, 0.0);
		for(const auto &task : tracer.tasks)
			for(const auto &ev : task.voices)
			{
				if(ev.note == SIZE_MAX || !ev.hasPitch || !ev.pitch || std::isnan(notePitch[ev.note]))
					continue;
				const size_t ins = tracer.notes[ev.note].instrument;
				if(ins >= numInstruments)
					continue;
				const double base = center[ins] + noteOf(ins, notePitch[ev.note]);
				bend[ins] = std::max(bend[ins], std::abs(semitones(ev.pitch) - base));
			}

		InitializeGlobals(MOD_TYPE_MPT, numChannels);
		m_playBehaviour = GetDefaultPlaybackBehaviour(MOD_TYPE_MPT);
		m_playBehaviour.set(kFurnacePersistentFinetune);
		m_SongFlags.set(SONG_LINEARSLIDES | SONG_IMPORTED);
		m_nTempoMode = TempoMode::Modern;
		m_nDefaultRowsPerBeat = 24;
		m_nDefaultRowsPerMeasure = 96;
		Order().SetDefaultTempo(TEMPO(std::clamp(60.0 / (rowSeconds * m_nDefaultRowsPerBeat), 32.0, 1000.0)));
		Order().SetDefaultSpeed(ticksPerRow);
		m_nDefaultGlobalVolume = MAX_GLOBAL_VOLUME;
		m_nSamplePreAmp = VoicePreAmp;

		// Инструменты и сэмплы.
		m_nSamples = static_cast<SAMPLEINDEX>(numInstruments);
		m_nInstruments = static_cast<INSTRUMENTINDEX>(numInstruments);
		std::vector<int> pwd(numInstruments);
		for(size_t i = 0; i < numInstruments; i++)
		{
			const Instrument &src = tracer.instruments[i];
			const SAMPLEINDEX smp = static_cast<SAMPLEINDEX>(i + 1);
			ModSample &sample = Samples[smp];
			sample.Initialize(MOD_TYPE_MPT);
			sample.uFlags.set(CHN_16BIT);
			SmpLength len = static_cast<SmpLength>(src.frames.size() * 16);
			sample.nC5Speed = static_cast<uint32>(std::clamp(std::lround(std::exp2(center[i] / 12.0)), 1L, 1L << 24));
			if(src.loopStart >= 0 && src.loopLength > 0 && static_cast<SmpLength>(src.loopStart + src.loopLength) <= len)
			{
				sample.nLoopStart = static_cast<SmpLength>(src.loopStart);
				sample.nLoopEnd = static_cast<SmpLength>(src.loopStart + src.loopLength);
				sample.uFlags.set(CHN_LOOP);
				len = sample.nLoopEnd;
			} else if(src.length > 0)
			{
				len = std::min(len, static_cast<SmpLength>(src.length));
			}
			sample.nLength = len;
			const uint64 source = src.frames[0].source;
			std::string name = MPT_AFORMAT("N64 {}")(i + 1);
			if((source >> 32) == (SourceRom >> 32))
				name += MPT_AFORMAT(" ROM {}")(mpt::afmt::HEX0<6>(source & 0xFFFFFFFF));
			m_szNames[smp] = name;
			if((loadFlags & loadSampleData) && len)
			{
				if(!sample.AllocateSample())
					return false;
				int16 *out = sample.sample<int16>();
				for(SmpLength s = 0; s < len; s++)
					out[s] = src.frames[s / 16].pcm[s % 16];
				sample.PrecomputeLoops(*this, false);
			}

			ModInstrument *instrument = AllocateInstrument(static_cast<INSTRUMENTINDEX>(i + 1), smp);
			if(instrument == nullptr)
				return false;
			instrument->name = name;
			instrument->nNNA = NewNoteAction::NoteCut;
			instrument->nFadeOut = 0;
			// Ресэмплер N64 — четыре точки, верх он приглушает почти как
			// линейная интерполяция.
			instrument->resampling = SRCMODE_LINEAR;
			pwd[i] = std::clamp(static_cast<int>(std::ceil(bend[i] + 1e-3)), 1, 24);
			instrument->midiPWD = static_cast<int8>(pwd[i]);
		}
#ifndef NO_PLUGINS
		// Посылка в реверб — своя у каждого инструмента, шагами по 3 дБ:
		// на каждый шаг свой плагин с одним и тем же ревербом.
		if(const ReverbShape shape = probeReverb(); shape.valid)
		{
			std::vector<double> dry(numInstruments), wet(numInstruments);
			for(const auto &task : tracer.tasks)
				for(const auto &ev : task.voices)
					if(ev.note != SIZE_MAX && ev.hasGain && tracer.notes[ev.note].instrument < numInstruments)
					{
						// По энергии: громкие кадры важнее хвостов.
						const double level = std::abs(ev.gain[0]) + std::abs(ev.gain[1]);
						dry[tracer.notes[ev.note].instrument] += level * level;
						wet[tracer.notes[ev.note].instrument] += level * ev.send;
					}
			double strongest = 0.0;
			for(size_t i = 0; i < numInstruments; i++)
				if(dry[i] > 0.0)
					strongest = std::max(strongest, wet[i] / dry[i]);
			std::map<int, std::vector<size_t>> steps;
			for(size_t i = 0; i < numInstruments; i++)
				if(dry[i] > 0.0 && wet[i] > 0.0)
					if(const int step = static_cast<int>(std::lround(-20.0 * std::log10(wet[i] / dry[i] / strongest) / 3.0)); step <= 10)
						steps[step].push_back(i);
			PLUGINDEX plug = 0;
			for(const auto &[step, users] : steps)
			{
				SetReverbPlugin(m_MixPlugins[plug], shape, strongest * std::pow(10.0, -3.0 * step / 20.0), step ? MPT_UFORMAT("N64 Reverb -{} dB")(step * 3) : UL_("N64 Reverb"));
				plug++;
				for(const size_t i : users)
					Instruments[static_cast<INSTRUMENTINDEX>(i + 1)]->nMixPlug = static_cast<PLUGINDEX>(plug);
			}
		}
#endif
		for(CHANNELINDEX c = 0; c < numChannels; c++)
		{
			if(channelInstrument[c] == SIZE_MAX)
				ChnSettings[c].szName = "Shared";
			else
				ChnSettings[c].szName = m_szNames[static_cast<SAMPLEINDEX>(channelInstrument[c] + 1)];
		}

		// Строки: что поставить в клетку канала. Если в одну строку попали
		// два кадра, начало ноты не теряется, остальное — от последнего.
		struct Want
		{
			bool noteStart = false;
			uint8 note = NOTE_NONE, instr = 0, delay = 0;
			uint32 offset = 0;     // в единицах Oxx, 256 отсчётов
			int vol = -1, cv = -1, pan = -1, fine = -1;
		};
		std::vector<std::map<CHANNELINDEX, Want>> rows(numRows);
		struct ChannelState
		{
			size_t note = SIZE_MAX;
			int base = 0;
			int cv = 64;
		};
		std::vector<ChannelState> chn(numChannels);
		// Громкость канала на ноту — по её пику, чтобы колонка громкости
		// не теряла тихие ноты.
		std::vector<int32> notePeak(tracer.notes.size(), 0);
		for(const auto &task : tracer.tasks)
			for(const auto &ev : task.voices)
				if(ev.note != SIZE_MAX && ev.hasGain)
					notePeak[ev.note] = std::max(notePeak[ev.note], std::max(ev.gain[0], ev.gain[1]));

		for(const auto &task : tracer.tasks)
		{
			if(task.time < 0 || task.time >= totalSeconds)
				continue;
			const ROWINDEX taskRow = static_cast<ROWINDEX>(std::min<double>(numRows - 1, std::floor(task.time / rowSeconds + 0.5)));
			std::set<CHANNELINDEX> seen;
			for(const auto &ev : task.voices)
			{
				if(ev.note == SIZE_MAX || channelOf[ev.note] == CHANNELINDEX_INVALID || task.time > lastAudible[ev.note])
					continue;
				const CHANNELINDEX c = channelOf[ev.note];
				ChannelState &cs = chn[c];
				const size_t ins = tracer.notes[ev.note].instrument;
				if(ins >= numInstruments)
					continue;
				seen.insert(c);
				ROWINDEX row = taskRow;
				uint8 delay = 0;
				if(ev.note != cs.note)
				{
					const double start = (task.time + ev.offset) / rowSeconds;
					double whole = std::floor(start);
					int ticks = static_cast<int>(std::lround((start - whole) * ticksPerRow));
					if(ticks >= ticksPerRow)
					{
						whole += 1.0;
						ticks = 0;
					}
					row = static_cast<ROWINDEX>(std::min<double>(numRows - 1, whole));
					delay = static_cast<uint8>(ticks);
				}
				Want &want = rows[row][c];
				if(ev.note != cs.note)
				{
					want.delay = delay;
					cs.note = ev.note;
					const double pitch = std::isnan(notePitch[ev.note]) ? center[ins] : notePitch[ev.note];
					cs.base = noteOf(ins, pitch);
					want.noteStart = true;
					want.note = static_cast<uint8>(std::clamp(NOTE_MIDDLEC + cs.base, int(NOTE_MIN), int(NOTE_MAX)));
					want.instr = static_cast<uint8>(ins + 1);
					want.offset = std::min<uint32>((tracer.notes[ev.note].offset + 128) / 256, 0xFFF);
					if(want.offset && !(want.offset & 0xFF))
						want.offset++;  // O00 повторяет прошлое смещение
					cs.base = want.note - NOTE_MIDDLEC;
					const int cv = std::clamp(static_cast<int>(std::ceil(notePeak[ev.note] * 64.0 / 32768.0)), 1, 64);
					want.cv = cv;
					cs.cv = cv;
				}
				if(ev.hasPitch && ev.pitch)
				{
					const double offset = semitones(ev.pitch) - (center[ins] + cs.base);
					want.fine = std::clamp(0x80 + static_cast<int>(std::lround(offset * 128.0 / pwd[ins])), 0, 255);
				}
				if(ev.hasGain)
				{
					const double l = std::max(0, ev.gain[0]), r = std::max(0, ev.gain[1]);
					const double g = (l + r) / 2.0;
					want.vol = std::clamp(static_cast<int>(std::lround(g * 64.0 * 64.0 / (32768.0 * cs.cv))), 0, 64);
					want.pan = (l + r) > 0 ? std::clamp(static_cast<int>(std::lround(r / (l + r) * 256.0)), 0, 255) : -1;
				}
			}
			// Нота, пропавшая из кадра, молчит.
			for(CHANNELINDEX c = 0; c < numChannels; c++)
				if(chn[c].note != SIZE_MAX && !seen.count(c))
				{
					Want &want = rows[taskRow][c];
					if(!want.noteStart)
						want.vol = 0;
				}
		}

		// Узоры по 256 строк.
		constexpr ROWINDEX rowsPerPattern = 256;
		const ORDERINDEX numOrders = static_cast<ORDERINDEX>((numRows + rowsPerPattern - 1) / rowsPerPattern);
		Order().resize(numOrders);
		for(ORDERINDEX o = 0; o < numOrders; o++)
		{
			const ROWINDEX first = o * rowsPerPattern;
			const PATTERNINDEX pat = Patterns.InsertAny(std::min(rowsPerPattern, numRows - first));
			if(pat == PATTERNINDEX_INVALID)
				return false;
			Order()[o] = pat;
		}
		const auto cell = [&](ROWINDEX r, CHANNELINDEX c) -> ModCommand & { return *Patterns[Order()[r / rowsPerPattern]].GetpModCommand(r % rowsPerPattern, c); };

		struct Current
		{
			int vol = -1, cv = 64, pan = 128, fine = 0x80, range = 0;
			uint32 highOffset = 0;
		};
		std::vector<Current> cur(numChannels);
		std::vector<uint8> used(numChannels, 1);
		for(ROWINDEX r = 0; r < numRows; r++)
		{
			for(const auto &[c, want] : rows[r])
			{
				ModCommand &m = cell(r, c);
				Current &cc = cur[c];
				uint8 slot = 0;
				const auto add = [&](EffectCommand cmd, uint8 param)
				{
					if(slot < ModCommand::Effects())
						m.SetEffect(slot++, cmd, param);
				};
				if(want.noteStart)
				{
					m.note = want.note;
					m.instr = want.instr;
					// Подстройка — в долях диапазона инструмента.
					if(const int range = pwd[want.instr - 1]; range != cc.range)
					{
						if(cc.range && cc.fine != 0x80)
							cc.fine = -1;
						cc.range = range;
					}
					if(want.offset)
					{
						if(const uint32 high = want.offset >> 8; high != cc.highOffset)
						{
							add(CMD_S3MCMDEX, static_cast<uint8>(0xA0 | high));
							cc.highOffset = high;
						}
						add(CMD_OFFSET, static_cast<uint8>(want.offset));
					}
					if(want.delay)
						add(CMD_S3MCMDEX, static_cast<uint8>(0xD0 | want.delay));
				}
				if(want.vol >= 0 && (want.noteStart || want.vol != cc.vol))
				{
					m.volcmd = VOLCMD_VOLUME;
					m.vol = static_cast<uint8>(want.vol);
					cc.vol = want.vol;
				}
				if(want.fine >= 0 && want.fine != cc.fine)
				{
					add(CMD_FINETUNE, static_cast<uint8>(want.fine));
					cc.fine = want.fine;
				}
				if(want.cv >= 0 && want.cv != cc.cv)
				{
					add(CMD_CHANNELVOLUME, static_cast<uint8>(want.cv));
					cc.cv = want.cv;
				}
				if(want.pan >= 0 && std::abs(want.pan - cc.pan) >= 2)
				{
					add(CMD_PANNING8, static_cast<uint8>(want.pan));
					cc.pan = want.pan;
				}
				used[c] = std::max(used[c], slot);
			}
		}
		// Затухание в конце — общей громкостью.
		const ROWINDEX fadeRow = static_cast<ROWINDEX>(std::min<double>(numRows, std::floor(fadeSeconds / rowSeconds)));
		int lastGlobal = -1;
		for(ROWINDEX r = fadeRow; r < numRows; r++)
		{
			const int value = static_cast<int>(std::lround(128.0 * (numRows - r - 1) / std::max<double>(1, numRows - fadeRow)));
			if(value == lastGlobal)
				continue;
			for(CHANNELINDEX c = 0; c < numChannels; c++)
			{
				ModCommand &m = cell(r, c);
				if(const uint8 slot = m.FreeEffectSlot(); slot < ModCommand::Effects())
				{
					m.SetEffect(slot, CMD_GLOBALVOLUME, static_cast<uint8>(value));
					used[c] = std::max<uint8>(used[c], slot + 1);
					lastGlobal = value;
					break;
				}
			}
		}
#ifdef OPENFMT_CHANNEL_LOOK
		for(CHANNELINDEX c = 0; c < numChannels; c++)
			ChnSettings[c].effectColumns = std::max<uint8>(used[c], 2);
#else
		MPT_UNUSED(used);
#endif
		return true;
	};
	if(readVoices())
	{
		m_songName = mpt::ToCharset(mpt::Charset::UTF8, readText("title"));
		m_songArtist = readText("artist");
		m_modFormat.formatName = UL_("Nintendo 64 Sound Format");
		m_modFormat.type = UL_("usf");
		m_modFormat.charset = mpt::Charset::UTF8;
		return true;
	}

	InitializeGlobals(MOD_TYPE_MPT, 2);
	m_songName = mpt::ToCharset(mpt::Charset::UTF8, readText("title"));
	m_songArtist = readText("artist");
	m_modFormat.formatName = UL_("Nintendo 64 Sound Format");
	m_modFormat.type = UL_("usf");
	m_modFormat.charset = mpt::Charset::UTF8;

	constexpr uint32 rowsPerPattern = 64;
	constexpr uint32 rowMilliseconds = 120; // 125 BPM, 6 ticks per row.
	const uint32 totalRows = std::max(1u, static_cast<uint32>((static_cast<uint64>(length) * 1000 + ImportRate * rowMilliseconds - 1) / (ImportRate * rowMilliseconds)));
	const auto totalOrders = static_cast<ORDERINDEX>((totalRows + rowsPerPattern - 1) / rowsPerPattern);
	Order().SetDefaultTempoInt(125);
	Order().SetDefaultSpeed(6);
	Order().assign(totalOrders, 1);
	Order()[0] = 0;
	if(!Patterns.Insert(0, static_cast<ROWINDEX>(std::min(totalRows, rowsPerPattern))))
		return false;
	if(totalOrders > 1)
	{
		if(!Patterns.Insert(1, rowsPerPattern))
			return false;
		const auto finalRows = static_cast<ROWINDEX>(totalRows % rowsPerPattern);
		if(finalRows)
		{
			if(!Patterns.Insert(2, finalRows))
				return false;
			Order()[totalOrders - 1] = 2;
		}
	}

	m_nSamples = 1;
	ModSample &sample = Samples[1];
	sample.Initialize();
	sample.uFlags.set(CHN_16BIT | CHN_STEREO);
	sample.nC5Speed = ImportRate;
	sample.nLength = length;
	m_szNames[1] = m_songName.empty() ? "USF Audio" : m_songName;
	auto row = Patterns[0].GetRow(0);
	row[0].note = NOTE_MIDDLEC;
	row[0].instr = 1;

	if(loadFlags & loadSampleData)
	{
		if(!sample.AllocateSample())
			return false;
		auto *output = sample.sample<int16>();
		std::copy(stereo.begin(), stereo.end(), output);
		for(SmpLength i = fadeStart; i < length; ++i)
		{
			const double gain = static_cast<double>(length - i - 1) / (length - fadeStart);
			output[2 * i] = static_cast<int16>(output[2 * i] * gain);
			output[2 * i + 1] = static_cast<int16>(output[2 * i + 1] * gain);
		}
		sample.PrecomputeLoops(*this, false);
	}
	return true;
}

OPENMPT_NAMESPACE_END
