/*
 * Load_usf.cpp
 * ------------
 * Purpose: Import Nintendo 64 USF and MiniUSF: mixer voices laid out by instrument, or stereo audio.
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "Loaders.h"
#include "mpt/base/numbers.hpp"
#include "../include/lazyusf2/usf/usf.h"
#include "../include/lazyusf2/usf/voice_trace.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cfenv>
#include <cmath>
#include <limits>
#include <map>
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
			const auto path = filename->GetDirectoryWithDrive() + mpt::PathString::FromUnicode(mpt::ToUnicode(mpt::Charset::UTF8, name));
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
// буфер уходит в AI. Игры с неизвестным микрокодом (его исполняет LLE)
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
	uint32 notes = 0;
};

struct NoteBuilder
{
	size_t note = 0;
	std::vector<Frame> frames;
	bool looped = false;
	bool stopped = false;  // после неудачного поиска петли кадры не копим
	int32 loopStart = -1, loopLength = 0;
};

struct Note
{
	uint32 voice = 0;
	size_t instrument = 0;
};

struct VoiceEvent
{
	uint32 voice = 0;
	size_t note = SIZE_MAX;
	bool noteStart = false;
	bool hasPitch = false, hasGain = false;
	uint32 pitch = 0;      // Q16.16, отсчётов сэмпла на отсчёт вывода
	int32 gain[2]{};       // Q15, сухой сигнал L/R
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
		callbacks.envmix = [](void *c, uint16_t dmemi, uint16_t out, uint16_t, int32_t dl, int32_t dr, int32_t, int32_t) { static_cast<VoiceTracer *>(c)->EnvMix(dmemi, out, dl, dr); };
		callbacks.task_end = [](void *c) { static_cast<VoiceTracer *>(c)->TaskEnd(); };
	}

	// Ноты, ещё звучащие в конце записи, тоже получают инструмент.
	void Finish()
	{
		for(auto &[voice, builder] : active)
			FinishNote(builder);
		active.clear();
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
		int64 gainSum[2]{};
		uint32 gainCount = 0;
	};

	std::vector<uint32> ramToRom;               // на 8 байт RDRAM: смещение в ROM + 1
	std::array<uint64, 0x1000> dmemSource{};    // происхождение байтов DMEM
	std::array<uint32, 0x1000> dmemVoice{};     // голос (адрес состояния + 1)
	std::map<uint32, TaskVoice> current;
	std::map<uint32, NoteBuilder> active;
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
		ins.notes = 1;
		note.instrument = instruments.size();
		instruments.push_back(std::move(ins));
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

	void EnvMix(uint16 dmemi, uint16 out, int32 dl, int32 dr)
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
		tv.gainCount++;
		tv.event.hasGain = true;
		tv.event.gain[0] = static_cast<int32>(tv.gainSum[0] / tv.gainCount);
		tv.event.gain[1] = static_cast<int32>(tv.gainSum[1] / tv.gainCount);
	}

	void TaskEnd()
	{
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

	UsfState state(std::malloc(usf_get_state_size()), [](void *s) { usf_shutdown(s); std::free(s); });
	if(!state)
		return false;
	usf_clear(state.get());
	Tags tags;
	std::string failedLibrary;
	if(!ReadLayers(file, state.get(), tags, failedLibrary, 0))
	{
		if(!failedLibrary.empty())
			AddToLog(LogError, MPT_UFORMAT("Could not load the USF library {}. Keep it in the same folder as the song.")(mpt::ToUnicode(mpt::Charset::UTF8, failedLibrary)));
		return false;
	}

	usf_set_compare(state.get(), !GetTag(tags, "_enablecompare").empty());
	usf_set_fifo_full(state.get(), !GetTag(tags, "_enablefifofull").empty());
	usf_set_hle_audio(state.get(), 1);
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

	const double totalSeconds = static_cast<double>(length) / ImportRate;
	const double fadeSeconds = static_cast<double>(fadeStart) / ImportRate;
	// Модуль из голосов: канал — голос микшера, инструмент — сэмпл,
	// строка — кадр звука N64 (обычно 1/60 или 1/50 с).
	const auto readVoices = [&]() -> bool
	{
		if(!tracer.aiRate || tracer.instruments.empty() || tracer.frameStep <= 0.0)
			return false;
		// Строка — кадр или его половина, если кадр длиннее ~17 мс; четыре
		// тика в строке: начала нот внутри кадра ставятся задержкой SDx.
		const int rowsPerFrame = std::max(1, static_cast<int>(std::lround(tracer.frameStep / 0.0175)));
		const double rowSeconds = tracer.frameStep / rowsPerFrame;
		constexpr int ticksPerRow = 4;
		const ROWINDEX numRows = static_cast<ROWINDEX>(std::max(1.0, std::ceil(totalSeconds / rowSeconds - 1e-6)));
		const auto semitones = [&](uint32 pitch) { return 12.0 * std::log2(pitch / 65536.0 * tracer.aiRate); };

		const size_t numInstruments = std::min<size_t>(tracer.instruments.size(), MAX_SAMPLES - 1);
		// Каналы — по инструментам: голос микшера N64 берёт любую ноту любого
		// инструмента, поэтому ноты раскладываются заново. У каждого инструмента
		// свои каналы (столько, сколько его нот звучит разом), нота идёт
		// в первый свободный. Инструменты — в порядке первой ноты.
		std::vector<CHANNELINDEX> channelOf(tracer.notes.size(), CHANNELINDEX_INVALID);
		std::vector<size_t> channelInstrument;
		CHANNELINDEX numChannels = 0;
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
					if(ev.note == SIZE_MAX || tracer.notes[ev.note].instrument >= numInstruments)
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
			if(slotBusy.empty() || slotBusy.size() > MAX_BASECHANNELS)
				return false;
			std::vector<CHANNELINDEX> channelOfSlot(slotBusy.size());
			for(const size_t ins : instrumentOrder)
				for(const size_t s : slots[ins])
				{
					channelOfSlot[s] = numChannels++;
					channelInstrument.push_back(ins);
				}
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
			pwd[i] = std::clamp(static_cast<int>(std::ceil(bend[i] + 1e-3)), 1, 24);
			instrument->midiPWD = static_cast<int8>(pwd[i]);
		}
		for(CHANNELINDEX c = 0; c < numChannels; c++)
			ChnSettings[c].szName = m_szNames[static_cast<SAMPLEINDEX>(channelInstrument[c] + 1)];

		// Строки: что поставить в клетку канала. Если в одну строку попали
		// два кадра, начало ноты не теряется, остальное — от последнего.
		struct Want
		{
			bool noteStart = false;
			uint8 note = NOTE_NONE, instr = 0, delay = 0;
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
				if(ev.note == SIZE_MAX || channelOf[ev.note] == CHANNELINDEX_INVALID)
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
			int vol = -1, cv = 64, pan = 128, fine = 0x80;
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
#ifdef MODPLUG_TRACKER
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
