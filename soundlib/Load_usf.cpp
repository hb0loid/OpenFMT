/*
 * Load_usf.cpp
 * ------------
 * Purpose: Import Nintendo 64 USF and MiniUSF as stereo audio.
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "Loaders.h"
#include "../include/lazyusf2/usf/usf.h"

#include <charconv>
#include <cfenv>
#include <map>

OPENMPT_NAMESPACE_BEGIN

namespace
{

constexpr uint32 MaxReservedSize = 128u * 1024u * 1024u;
constexpr uint32 MaxTagSize = 64u * 1024u;
constexpr uint32 ImportRate = 44100;
constexpr uint32 MaxDurationSeconds = 30u * 60u;
constexpr unsigned MaxLibraryDepth = 10;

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
		const RoundingGuard roundingGuard;
		auto *output = sample.sample<int16>();
		for(SmpLength pos = 0; pos < length; )
		{
			const auto count = std::min<SmpLength>(4096, length - pos);
			if(const char *error = usf_render_resampled(state.get(), output + 2 * pos, count, ImportRate))
			{
				AddToLog(LogError, MPT_UFORMAT("USF decoder: {}")(mpt::ToUnicode(mpt::Charset::ASCII, error)));
				sample.FreeSample();
				return false;
			}
			pos += count;
		}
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
