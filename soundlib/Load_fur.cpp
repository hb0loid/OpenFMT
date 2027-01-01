/*
 * Load_fur.cpp
 * Editable import of Furnace INFO-era modules.
 */
#include "stdafx.h"
#include "Loaders.h"
#include "YM2612Preset.h"
#include "YM2608Rhythm.h"
#include "YM2413.h"
#include "FMToOFM8.h"
#include "FurSID3.h"
#include "FurWaves.h"
#ifndef NO_PLUGINS
#include "plugins/PluginManager.h"
#include "plugins/SNESEcho.h"
#endif
#include "../include/ymfm/ymfm_opl.h"
#ifdef MPT_WITH_ZLIB
#include "../common/zlib_helper.h"
#include <zlib.h>
#endif
#include "mpt/io/base.hpp"
#include "mpt/io/io.hpp"
#include "mpt/io/io_stdstream.hpp"

#include <sstream>
#include <map>
#include <set>
#include <tuple>
#include <optional>
#include <atomic>
#include <thread>

OPENMPT_NAMESPACE_BEGIN
namespace
{
constexpr char FurMagic[] = "-Furnace module-";
constexpr size_t MaxFurBytes = 64u * 1024u * 1024u;

template<typename Reader>
bool IsZlib(Reader file)
{
	const auto header = file.ReadUint16BE();
	return (header & 0x8F00) == 0x0800 && (header % 31) == 0 && !(header & 0x20);
}

#ifdef MPT_WITH_ZLIB
// Сжатые zlib модули Furnace и DefleMask различаются только сигнатурой после
// распаковки: у обоих она шестнадцатибайтная.
template<typename Reader>
bool InflateFur(Reader file, std::vector<uint8> &output, bool prefixOnly, std::string_view magic = FurMagic)
{
	if(!IsZlib(file) || file.GetLength() > MaxFurBytes)
		return false;
	zlib::z_inflate_stream stream{};
	if(!zlib::is_Z_OK(inflateInit(&*stream)))
		return false;
	std::array<uint8, 16384> input{}, block{};
	int result = Z_OK;
	while(result == Z_OK)
	{
		if(!stream->avail_in && file.BytesLeft())
		{
			const auto length = std::min<size_t>(file.BytesLeft(), input.size());
			file.ReadRaw(mpt::span(input.data(), length));
			stream->next_in = input.data();
			stream->avail_in = static_cast<uInt>(length);
		}
		stream->next_out = block.data();
		stream->avail_out = static_cast<uInt>(prefixOnly ? magic.size() : block.size());
		const auto capacity = stream->avail_out;
		result = inflate(&*stream, Z_NO_FLUSH);
		const auto produced = capacity - stream->avail_out;
		if(produced > MaxFurBytes - output.size())
			return false;
		output.insert(output.end(), block.begin(), block.begin() + produced);
		if(output.size() >= magic.size() && std::memcmp(output.data(), magic.data(), magic.size()))
			return false;
		if(prefixOnly && output.size() == magic.size())
			return true;
	}
	return result == Z_STREAM_END && output.size() >= 32;
}
#endif

bool FurString(FileReader &file, std::string &value)
{
	value.clear();
	while(file.CanRead(1) && value.size() < 1024 * 1024)
	{
		const auto byte = file.ReadUint8();
		if(!byte)
			return true;
		value.push_back(static_cast<char>(byte));
	}
	return false;
}

constexpr uint8 Detune[] = {7, 6, 5, 0, 1, 2, 3, 4};

// Инструмент Furnace, у которого в файле нет FM-блока, всё равно приходит в чип:
// там читаются поля `DivInstrumentFM`, оставшиеся значениями по умолчанию из
// конструктора. Это не «какой-то» патч, а вполне определённый, поэтому он
// выписан здесь по тем же значениям: alg 0, fb 4 и четыре оператора из
// `instrument.h`. Порядок операторов тот же, что у чтения FM-блока: слоты идут
// как op0, op2, op1, op3.
constexpr OPN2Patch FurnaceDefaultPatch = {
	0x20,
	0x25,  42, 0x1F, 0x08, 0x00, 0xF3, 0,
	0x71,  18, 0x1F, 0x0A, 0x00, 0xF4, 0,
	0x21,  48, 0x1F, 0x04, 0x00, 0xB1, 0,
	0x71,   2, 0x1F, 0x09, 0x00, 0xF9, 0,
};

FileReader FurBlock(FileReader file, uint32 offset, std::string &id, bool /*legacyStandalone*/ = false)
{
	id.clear();
	if(!file.Seek(offset) || !file.CanRead(8))
		return {};
	if(!file.ReadString<mpt::String::maybeNullTerminated>(id, 4))
		return {};
	const auto declaredLength = file.ReadUint32LE();
	// Some standalone INST blocks omit their size and run to the end of the file.
	// Старые версии Furnace (до ~0.6) пишут нулевой размер у любых блоков
	// (INFO, INST, PATR…) и сами его не читают: блок идёт до конца файла.
	const auto length = !declaredLength ? file.BytesLeft() : declaredLength;
	if(!file.CanRead(length))
		return {};
	return file.ReadChunk(length);
}

bool ReadPointers(FileReader &file, std::vector<uint32> &ptrs, size_t count)
{
	if(!file.CanRead(count * 4))
		return false;
	ptrs.resize(count);
	for(auto &offset : ptrs)
		offset = file.ReadUint32LE();
	return true;
}

enum class FurVoice { OPN2, OPM, PSG, Noise, PCM, OPL };

// Канал сэмплерного чипа и чипа, которого в движке нет: шкала и закон громкости
// и чем он играет — сэмплом инструмента или циклом нужной формы.
enum class FurWave : uint8 { Sample, Pulse, Triangle, Noise, VeraPSG, Table, SoundUnit, Rhythm, OPLLDrum, OPLDrum, OPLKick };
struct FurPcmVoice
{
	int maxVolume = 255;
	double dbStep = 0.0;  // Шаг громкости в дБ; 0 — громкость линейная
	FurWave wave = FurWave::Sample;
	double levelDb = 0.0;  // На сколько дБ голос движка громче, чем у Furnace (замеры по эталонам)
	double gainDb = 0.0;   // Поправка к громкости в этой песне
	bool fixedRate = false;  // Сэмплы идут на частоте чипа, ноту он не слушает
	FurWaves::Kind kind = FurWaves::Kind::None;  // Чем голос играет кроме волновой таблицы
	uint8 dutyFx = 0;        // Эффект, который ставит скважность или шум
	int waveWidth = 0, waveTop = 0;  // Таблица чипа: отсчётов и уровней; 0 — как в песне, −1 — длина из инструмента
	int octave = 0;          // На сколько октав чип звучит выше записанной ноты
	bool sampleScale = false;  // Макрос громкости общего сэмплерного инструмента идёт по шкале 0–64
	uint8 ownType = 0;         // Тип своего инструмента чипа и верх его макроса громкости
	int ownScale = 0;
	double tuning = 1.0;       // Во сколько раз чип в этой песне выше из-за своей частоты
	int parts = -1;            // MSM5232: громкость футов 2', 4', 8' и 16' по байту
	double chipRate = 309000.0;  // Sound Unit: отсчётов в секунду
	double toneClock = 0.0;    // Делитель высоты: частота ноты — toneClock / период
	int maxPeriod = 0;

	// Громкость чипа по шкале OpenMPT, 0–64.
	uint8 Level(int value) const
	{
		value = std::clamp(value, 0, maxVolume);
		if(!value)
			return 0;
		const double amplitude = dbStep > 0.0 ? std::pow(10.0, (value - maxVolume) * dbStep / 20.0) : static_cast<double>(value) / maxVolume;
		return static_cast<uint8>(std::clamp<int>(mpt::saturate_round<int>(64.0 * amplitude), 1, 64));
	}
};

// Чипы, которые импорт играет сэмплами: каналы идут группами.
struct FurSampledChip
{
	uint8 id;
	const char *name;
	struct Group { uint8 channels; FurPcmVoice voice; };
	std::array<Group, 4> groups;
};
constexpr FurSampledChip FurSampledChips[] =
{
	{0x04, "Game Boy", {{{2, {15, 0.0, FurWave::Pulse, 3.7, 0.0, false, FurWaves::Kind::None, 0x12}}, {1, {15, 0.0, FurWave::Table, 3.5, 0.0, false, FurWaves::Kind::None, 0, 32, 15, -1}}, {1, {15, 0.0, FurWave::Table, 6.0, 0.0, false, FurWaves::Kind::GBNoise, 0x11}}}}},
	{0x06, "NES", {{{2, {15, 0.0, FurWave::Pulse, 2.0, 0.0, false, FurWaves::Kind::None, 0x12, 0, 0, 1}}, {1, {15, 1e-6, FurWave::Triangle, 2.9}}, {1, {15, 0.0, FurWave::Table, 1.3, 0.0, false, FurWaves::Kind::NESNoise, 0x12}}, {1, {15, 0.0, FurWave::Sample, -3.4}}}}},
	{0xf1, "5E01", {{{2, {15, 0.0, FurWave::Table, 2.0, 0.0, false, FurWaves::Kind::E01Pulse, 0x12}}, {1, {15, 1e-6, FurWave::Table, -3.1, 0.0, false, FurWaves::Kind::E01Wave, 0x12}}, {1, {15, 0.0, FurWave::Table, 1.3, 0.0, false, FurWaves::Kind::E01Noise, 0x12}}, {1, {15, 0.0, FurWave::Sample, -3.4}}}}},
	{0x81, "Amiga", {{{4, {64, 0.0, FurWave::Sample, 4.1, 0.0, false, FurWaves::Kind::None, 0, -1}}}}},
	{0x87, "SNES", {{{8, {127, 0.0, FurWave::Sample, -8.4}}}}},
	{0x95, "RF5C68", {{{8, {255, 0.0, FurWave::Sample, -2.4}}}}},
	{0x9b, "SegaPCM", {{{16, {127, 0.0, FurWave::Sample, -2.0}}}}},
	{0xa9, "SegaPCM", {{{5, {127, 0.0, FurWave::Sample, -2.0}}}}},
	{0xaa, "MSM6295", {{{4, {8, 3.0, FurWave::Sample, -5.8, 0.0, true}}}}},
	{0xab, "MSM6258", {{{1, {8, 3.0, FurWave::Sample, -8.5, 0.0, true}}}}},
	{0xac, "VERA", {{{16, {63, 0.5, FurWave::VeraPSG, 4.7}}, {1, {15, 2.2, FurWave::Sample, -14.2}}}}},
	{0xb5, "Sound Unit", {{{8, {127, 0.0, FurWave::SoundUnit, 9.0, 0.0, false, FurWaves::Kind::None, 0x12}}}}},
	{0xb8, "YMZ280B", {{{8, {255}}}}},
	{0xc0, "PCM DAC", {{{1, {255, 0.0, FurWave::Sample, -8.2}}}}},
	{0xc7, "GA20", {{{4, {255, 0.0, FurWave::Sample, -8.7}}}}},
	{0xce, "C140", {{{24, {255, 0.0, FurWave::Sample, -5.3}}}}},
	{0xcf, "C219", {{{16, {255, 0.0, FurWave::Sample, -3.7}}}}},
	{0x05, "PC Engine", {{{4, {31, 1.5, FurWave::Table, 1.7, 0.0, false, FurWaves::Kind::None, 0, 32, 31, 1}}, {2, {31, 1.5, FurWave::Table, 1.7, 0.0, false, FurWaves::Kind::PCE, 0x11, 32, 31, 1}}}}},
	{0x88, "VRC6", {{{2, {15, 0.0, FurWave::Table, 4.1, 0.0, false, FurWaves::Kind::VRC6Pulse, 0x12, 0, 0, 1}}, {1, {63, 0.0, FurWave::Table, -7.0, 0.0, false, FurWaves::Kind::Saw, 0}}}}},
	{0x8a, "FDS", {{{1, {32, 0.0, FurWave::Table, 0.8, 0.0, false, FurWaves::Kind::None, 0, 64, 63, 1}}}}},
	{0x8b, "MMC5", {{{2, {15, 0.0, FurWave::Pulse, 2.4, 0.0, false, FurWaves::Kind::None, 0x12, 0, 0, 1}}, {1, {255, 0.0, FurWave::Sample, 0.0}}}}},
	{0x8c, "N163", {{{8, {15, 0.0, FurWave::Table, 7.6, 0.0, false, FurWaves::Kind::None, 0, -1, 15}}}}},
	{0x92, "MultiPCM", {{{28, {127, 0.375, FurWave::Sample, 0.0}}}}},
	{0x96, "WonderSwan", {{{3, {15, 0.0, FurWave::Table, 4.7, 0.0, false, FurWaves::Kind::None, 0, 32, 15, 1}}, {1, {15, 0.0, FurWave::Table, 4.7, 0.0, false, FurWaves::Kind::Swan4, 0x11, 32, 15, 1}}}}},
	{0x97, "SAA1099", {{{6, {15, 0.0, FurWave::Table, 3.4, 0.0, false, FurWaves::Kind::SAA, 0x11}}}}},
	{0x9c, "Virtual Boy", {{{5, {15, 0.0, FurWave::Table, 1.1, 0.0, false, FurWaves::Kind::None, 0, 32, 63}}, {1, {15, 0.0, FurWave::Table, 0.9, 0.0, false, FurWaves::Kind::VBNoise, 0x11, 32, 63}}}}},
	{0xa1, "SCC", {{{5, {15, 0.0, FurWave::Table, 4.7, 0.0, false, FurWaves::Kind::None, 0, 32, 255, 1}}}}},
	{0xad, "Bubble System", {{{2, {15, 0.0, FurWave::Table, 0.0, 0.0, false, FurWaves::Kind::None, 0, 32, 15, 1}}}}},
	{0xb0, "X1-010", {{{16, {15, 0.0, FurWave::Table, -1.6, 0.0, false, FurWaves::Kind::None, 0, 128, 255, 1}}}}},
	{0xb1, "ES5506", {{{32, {255, 0.3776, FurWave::Sample, -8.4}}}}},
	{0xb4, "SCC+", {{{5, {15, 0.0, FurWave::Table, 4.8, 0.0, false, FurWaves::Kind::None, 0, 32, 255, 1}}}}},
	{0xb9, "Namco WSG", {{{3, {15, 0.0, FurWave::Table, -3.6, 0.0, false, FurWaves::Kind::None, 0, 32, 15, 1}}}}},
	{0xba, "Namco C15", {{{8, {15, 0.0, FurWave::Table, 4.7, 0.0, false, FurWaves::Kind::None, 0, 32, 15, 1}}}}},
	{0xbb, "Namco C30", {{{8, {15, 0.0, FurWave::Table, 4.8, 0.0, false, FurWaves::Kind::Namco30, 0x11, 32, 15, 1}}}}},
	{0xbf, "T6W28", {{{3, {15, 2.0, FurWave::Table, -5.4, 0.0, false, FurWaves::Kind::Square, 0}}, {1, {15, 2.0, FurWave::Table, -2.1, 0.0, false, FurWaves::Kind::T6W28Noise, 0x20}}}}},
	{0xc6, "K007232", {{{2, {15, 0.0, FurWave::Sample, -1.1}}}}},
	{0xc8, "SM8521", {{{2, {31, 0.0, FurWave::Table, -1.4, 0.0, false, FurWaves::Kind::None, 0, 32, 15}}, {1, {31, 0.0, FurWave::Table, -0.7, 0.0, false, FurWaves::Kind::SM8521Noise, 0, 32, 15}}}}},
	{0xcb, "PV-1000", {{{1, {1, 0.0, FurWave::Table, 4.2, 0.0, false, FurWaves::Kind::PV1000, 0}}, {1, {1, 0.0, FurWave::Table, 1.5, 0.0, false, FurWaves::Kind::PV1000, 0}}, {1, {1, 0.0, FurWave::Table, -3.6, 0.0, false, FurWaves::Kind::PV1000, 0}}}}},
	{0xcc, "K053260", {{{4, {127, 0.0, FurWave::Sample, 0.8}}}}},
	{0xd6, "Nintendo DS", {{{8, {127, 0.0, FurWave::Sample, 0.0}}, {6, {127, 0.0, FurWave::Table, -10.6, 0.0, false, FurWaves::Kind::NDSPulse, 0x12}}, {2, {127, 0.0, FurWave::Table, -7.6, 0.0, false, FurWaves::Kind::NDSNoise}}}}},
	{0xd7, "GBA DMA", {{{2, {2, 0.0, FurWave::Sample, -8.4}}}}},
	{0xd8, "GBA MinMod", {{{16, {255, 0.0, FurWave::Sample, 0.0}}}}},
	{0x07, "SID 8580", {{{3, {15, 0.0, FurWave::Table, 2.4, 0.0, false, FurWaves::Kind::SID, 0x12, 0, 0, 0}}}}},
	{0x47, "SID 6581", {{{3, {15, 0.0, FurWave::Table, 0.9, 0.0, false, FurWaves::Kind::SID6581, 0x12, 0, 0, 0}}}}},
	{0xf0, "SID2", {{{3, {15, 0.0, FurWave::Table, 0.0, 0.0, false, FurWaves::Kind::SID, 0, 0, 0, 0}}}}},
	{0xf5, "SID3", {{{7, {255, 0.0, FurWave::Table, 10.5, 0.0, false, FurWaves::Kind::SID3, 0, 0, 0, 0}}}}},
	{0x84, "TIA", {{{2, {15, 0.0, FurWave::Table, 4.4, 0.0, false, FurWaves::Kind::TIA, 0, 0, 0, 0}}}}},
	{0x85, "VIC-20", {{{3, {15, 0.0, FurWave::Table, 0.0, 0.0, false, FurWaves::Kind::VIC20, 0, 0, 0, 0}}, {1, {15, 0.0, FurWave::Table, 12.4, 0.0, false, FurWaves::Kind::VICNoise, 0, 0, 0, 0}}}}},
	{0x86, "PET", {{{1, {1, 0.0, FurWave::Table, -8.6, 0.0, false, FurWaves::Kind::PET, 0, 0, 0, 1}}}}},
	{0x93, "PC Speaker", {{{1, {1, 0.0, FurWave::Table, -12.3, 0.0, false, FurWaves::Kind::Square, 0, 0, 0, 1}}}}},
	{0x99, "Pokemon Mini", {{{1, {2, 0.0, FurWave::Table, -8.6, 0.0, false, FurWaves::Kind::PokeMini, 0x10, 0, 0, 0}}}}},
	{0x9a, "AY8930", {{{3, {31, 1.5, FurWave::Table, 3.7, 0.0, false, FurWaves::Kind::AY8930, 0x21, 0, 0, 0}}}}},
	{0x9f, "ZX Beeper", {{{6, {1, 0.0, FurWave::Table, 3.4, 0.0, false, FurWaves::Kind::Beeper, 0x12, 0, 0, 0}}}}},
	{0xa8, "Lynx", {{{4, {127, 0.0, FurWave::Table, 0.0, 0.0, false, FurWaves::Kind::Lynx, 0x12, 0, 0, 0}}}}},
	{0xbc, "MSM5232", {{{8, {127, 0.0, FurWave::Table, 4.6, 0.0, false, FurWaves::Kind::MSM5232, 0x10, 0, 0, 0}}}}},
	{0xca, "ZX Beeper", {{{4, {1, 0.0, FurWave::Table, 0.0, 0.0, false, FurWaves::Kind::Beeper, 0x12, 0, 0, 0}}, {1, {1, 0.0, FurWave::Sample, 0.0}}}}},
	{0xcd, "TED", {{{2, {8, 0.0, FurWave::Table, -5.6, 0.0, false, FurWaves::Kind::TED, 0x10, 0, 0, 0}}}}},
	{0xd5, "Dave", {{{3, {63, 0.0, FurWave::Table, 0.6, 0.0, false, FurWaves::Kind::Dave, 0, 0, 0, 0}}, {1, {63, 0.0, FurWave::Table, 5.0, 0.0, false, FurWaves::Kind::DaveNoise, 0x11, 0, 0, 0}}, {2, {63, 0.0, FurWave::Sample, 0.0}}}}},
	{0xd9, "Bifurcator", {{{4, {255, 0.0, FurWave::Table, -7.1, 0.0, false, FurWaves::Kind::Bifurcator, 0, 0, 0, 0}}}}},
	{0x94, "POKEY", {{{4, {15, 0.0, FurWave::Table, 2.3, 0.0, false, FurWaves::Kind::POKEY, 0x11, 0, 0, 0}}}}},
	{0xd4, "PowerNoise", {{{3, {15, 0.0, FurWave::Table, -1.7, 0.0, false, FurWaves::Kind::PowerNoise, 0, 0, 0, 0}}, {1, {15, 0.0, FurWave::Table, -3.5, 0.0, false, FurWaves::Kind::PowerSlope, 0, 0, 0, 0}}}}},
	{0xe3, "Supervision", {{{2, {15, 0.0, FurWave::Pulse, 0.8, 0.0, false, FurWaves::Kind::None, 0x12, 0, 0, 0}}, {1, {15, 1e-6, FurWave::Sample, 6.0, 0.0, true}}, {1, {15, 0.0, FurWave::Table, 2.1, 0.0, false, FurWaves::Kind::SupervisionNoise, 0x12, 0, 0, 0}}}}},
	{0xe0, "QSound", {{{19, {255, 0.0, FurWave::Sample, -6.9}}}}},
};

// Чипы, на которых у общего сэмплерного инструмента макрос громкости идёт по
// шкале 0–64 (macroVolMul в Furnace). У остальных он в шкале самого чипа.
constexpr uint8 FurSampleScaleChips[] = {0x05, 0x92, 0x95, 0x9b, 0xa8, 0xa9, 0xb0, 0xb1, 0xb5, 0xb8, 0xc0, 0xc6, 0xc7, 0xcc, 0xce, 0xcf, 0xd6, 0xd7, 0xd8, 0xe0};

// Чипы OPN с SSG внутри: FM — голосами YM2612, SSG — голосами AY-3-8910, ритм
// и ADPCM — сэмплами. Каналы идут в этом порядке.
struct FurOPNChip
{
	uint8 id;
	const char *name;
	uint8 fm;         // Каналов FM
	uint8 extended;   // Канал FM, разложенный на четыре оператора (0 — нет)
	uint8 percussion; // Каналов ритма (YM2608) или ADPCM-A (YM2610)
	uint8 adpcmB;
	bool csm = false; // После FM — канал таймера CSM
	bool rhythm() const { return id == 0x8e || id == 0xb7 || id == 0xc4; }
	bool opn() const { return id == 0x8d || id == 0xb6 || id == 0xc3; }
	uint8 Channels() const { return static_cast<uint8>(fm + (extended ? 3 : 0) + (csm ? 1 : 0) + 3 + percussion + adpcmB); }
};
constexpr FurOPNChip FurOPNChips[] =
{
	{0x8d, "YM2203", 3, 0, 0, 0}, {0xb6, "YM2203", 3, 3, 0, 0},
	{0x8e, "YM2608", 6, 0, 6, 1}, {0xb7, "YM2608", 6, 3, 6, 1},
	{0xa5, "YM2610", 4, 0, 6, 1}, {0xa6, "YM2610", 4, 2, 6, 1},
	{0x9e, "YM2610B", 6, 0, 6, 1}, {0xde, "YM2610B", 6, 3, 6, 1},
	{0xc3, "YM2203", 3, 3, 0, 0, true}, {0xc4, "YM2608", 6, 3, 6, 1, true},
	{0xc2, "YM2610", 4, 2, 6, 1, true}, {0xc5, "YM2610B", 6, 3, 6, 1, true},
};
constexpr FurPcmVoice FurRhythmVoice{31, 0.75, FurWave::Rhythm, -7.9}, FurADPCMAVoice{31, 0.75, FurWave::Sample, -7.9, 0.0, true}, FurADPCMBVoice{255, 0.0, FurWave::Sample, -5.2}, FurOPLLDrumVoice{15, 3.0, FurWave::OPLLDrum, -10.2}, FurOPLDrumVoice{63, 0.75, FurWave::OPLDrum, -3.0}, FurOPL4Voice{127, 0.375, FurWave::Sample, 4.0};
constexpr int8 FurCSMLane = FMLfoExt3CSM - 1;  // «Оператор» канала таймера CSM

// Тип инструмента Furnace, который играет сэмплом (DivInstrumentType).
bool IsFurSampleType(uint16 type)
{
	switch(type)
	{
	case 4: case 27: case 28: case 29: case 35: case 36: case 37: case 38: case 39: case 40:
	case 41: case 42: case 45: case 46: case 50: case 53: case 54: case 59: case 60: case 61:
		return true;
	default:
		return false;
	}
}

// Оператор FM в единицах Furnace (DivInstrumentFM::Operator): общий вид для
// обоих форматов инструментов. Из него собирается патч OPL.
constexpr uint8 OplChipESFM = 4;  // Номер микросхемы OPL в oplChip: 1 — OPL, 2 — OPL2, 3 — OPL3

struct FurFMOperator
{
	uint8 am = 0, ar = 0, dr = 0, mult = 0, rr = 0, sl = 0, tl = 0, ksl = 0, sus = 0, vib = 0, ws = 0, ksr = 0, kvs = 2, ssg = 0;
	uint8 dam = 0, dvb = 0;
};

// Оператор ESFM сверх полей OPL.
struct FurESFMOperator
{
	uint8 outLevel = 0, input = 7;  // Выход и вход, по 6 дБ; 0 — нет
	bool left = true, right = true, fixed = false;
	int8 semitones = 0, detune = 0;
	uint8 delay = 0;  // Задержка атаки: 256 << delay отсчётов
};

// Один макрос из файла инструмента. code — номер Furnace: у канала 0 — громкость,
// 1 — арпеджио, 2 — duty и так далее, у оператора 0 — AM, 1 — AR…
struct FurMacro
{
	std::vector<int32> values;
	uint8 code = 0, loop = 255, release = 255, mode = 0, type = 0, delay = 0, speed = 1;
	bool instantRelease = false;
};

struct FurInstrument
{
	std::string name;
	uint16 type = 0;
	// `DivInstrumentAmiga::initSample` в Furnace равен нулю, а `getSample` без
	// карты нот возвращает именно его. Поэтому сэмплерный инструмент, у которого
	// в файле нет фичи `SM`, играет не тишину, а сэмпл 0: так в `major boss alt`
	// звучит «crash», у которого своего сэмпла нет вовсе.
	int sample = 0;
	bool ownSample = false;  // В инструменте есть раздел сэмпла
	OPN2Patch patch = FurnaceDefaultPatch;
	FMLfo lfo = DefaultFMLfo;
	OPZExtra opz{};  // формы волны и прочее для инструмента YM2414 (тип 19)
	OPZTrack opzTrack{};  // YM2414: операторы фиксированной частоты, идущие за нотой
	// YM2414: флаг SUS оператора (при EGT частоту задают макросы оператора) и
	// его макросы SSG и SUS — до разбора в FinishFurOPZTrack.
	std::array<bool, 4> opzSus{};
	std::array<std::array<FurMacro, 2>, 4> opzMacros;
	std::vector<FMMacro> fmMacros;  // Макросы YM, кроме последовательностей из psg
	bool hasFMPatch = false;
	// Операторы, алгоритм и обратная связь как в Furnace — для OPL.
	std::array<FurFMOperator, 4> fmOps{};
	uint8 fmAlg = 0, fmFeedback = 0, fmOpCount = 2;
	std::array<FurESFMOperator, 4> esfm{{{0, 4}, {}, {}, {7}}};
	std::array<std::map<uint8, int32>, 4> esfmSettled;  // Макросы операторов ESFM, которые за ноту не меняются
	std::array<std::vector<FurMacro>, 4> esfmMacros;    // Остальные
	uint8 esfmNoise = 0;
	// YM2413: номер тембра (0 — свой, 16 — ударные) и частоты ударных
	// (регистры каналов 7–9), которые он ставит при fixedDrums.
	uint8 opllPreset = 0;
	bool opllFixedDrums = false;
	std::array<uint16, 3> opllDrumFrequency{0x520, 0x550, 0x1C0};
	std::shared_ptr<const OPLPatch> opll;  // Готовый тембр OPLL для голоса OPL
	std::array<std::shared_ptr<const FMLevelMacro>, 4> operatorTL;
	std::array<std::pair<int16, int16>, 120> noteMap{};
	bool mapped = false;
	std::vector<uint8> opllTones;  // Тембры макроса OPLL по порядку, если он не зациклен
	uint8 opllToneSpeed = 1;       // Тиков на тембр
	std::vector<int32> volume, opllVolume;  // opllVolume — макрос громкости OPLL в его шкале
	uint32 volumeLoop = uint32_max;
	uint32 volumeRelease = uint32_max;
	bool volumeInstantRelease = false;
	uint8 volumeStep = 1;
	uint8 volumeDelay = 0;
	// Макрос громкости типа ADSR (а не последовательность): параметры low,
	// high, AR, HT, DR, SL, ST, SR, RR — как в macroInt.cpp у Furnace.
	bool volumeADSR = false;
	std::array<int32, 9> adsr{};
	PSGPatch psg;
	PSGSequence arpeggio;
	PSGSequence cutoffSteps, resonanceSteps, filterSteps;  // Фильтр Sound Unit
	PSGSequence extraSteps, pitchSteps;           // Доп. 1 (у SID — включение фильтра); высота в 1/128 полутона
	PSGSequence envelopeSteps;                    // AY8930: форма огибающей чипа; отношение её частоты к ноте
	PSGSequence envelopeNumSteps, envelopeDenSteps;
	// Sound Unit: сброс фазы (доп. 4), обмен высоты и сброса ролями и команды развёрток
	PSGSequence syncSteps;
	bool switchRoles = false;
	struct UnitCommand { uint8 command = 0, bound = 0, value = 0; uint16 speed = 0; };
	std::vector<UnitCommand> unitCommands;
	int envelopePeriod = 0;
	bool pitchInPeriods = false;                  // Макрос высоты в единицах делителя чипа
	bool pitchRelative = false, dutyRelative = false, cutoffRelative = false;
	// Огибающая самого чипа: играет, когда нет макроса громкости.
	enum class Envelope : uint8 { None, SNES, GameBoy, SID, SID3 };
	FurSID3::Patch sid3;
	Envelope envelope = Envelope::None;
	int attack = 0, decay = 0, sustain = 0, release = 0, slope = 0, sustainMode = 0;
	int cutoff = 2047, resonance = 0, filterMode = 0, extra = -1;
	bool volumeIsCutoff = false;
	std::vector<int8> dpcmRate;  // NES: номер частоты DPCM каждой ноты от C-0
	double tickSeconds = 1.0 / 60.0;
	PSGSequence dutySteps, waveSteps, noteSteps;  // Те же макросы целиком: для голосов, чей звук меняется по ходу ноты
	int duty = -1, waveShape = 0;  // Скважность и форма волны голосов, которые играются циклом
	FurWaves::SynthSettings synth;
	// PowerNoise: на сколько октав выше нота и регистры голоса из макросов
	int powerOctave = 0, powerControl = 0, powerTapA = 1, powerTapB = 2;
	std::array<int, 4> powerSlope{255, 0, 1, 0};
	int waveLength = 0;  // Длина таблицы у чипов, где её задаёт инструмент
	bool useSample = false, useWave = false, waveMacro = false;  // Вместо сэмпла — волновая таблица; её номер задаёт макрос
};

// Список макросов блоков MA и O1–O4 (INS2).
// С версии 245 скорости ADSR и LFO считаются в 1/256 значения макроса, а не в долях
// размаха (convertOldADSRLFO у Furnace). Движок держит прежний счёт.
void ScaleNewFurMacro(FurMacro &macro)
{
	auto &v = macro.values;
	if(!macro.type || v.size() < (macro.type == 1 ? 9u : 14u))
		return;
	const int64 low = v[0], high = v[1], range = std::max<int64>(std::abs(high - low), 1);
	const auto convert = [](int64 value, int64 num, int64 den) { return value > 0 ? static_cast<int32>(std::clamp<int64>((value * num + den / 2) / den, 1, 255)) : int32(0); };
	if(macro.type == 1)
	{
		for(size_t rate : {2, 4, 7, 8})
			v[rate] = convert(v[rate], 255, range * 256);
		v[5] = high == low ? 255 : static_cast<int32>(std::clamp<int64>(((v[5] - low) * 255 + (high - low) / 2) / (high - low), 0, 255));
	} else
	{
		const int shape = v[12] & 3;
		v[11] = shape == 0 ? convert(v[11], 2, range) : shape == 1 ? convert(v[11], 4, range) : convert(v[11], 1, 64);
	}
}

std::vector<FurMacro> ReadFurMacros(FileReader file, uint16 version)
{
	std::vector<FurMacro> macros;
	const auto headerSize = file.ReadUint16LE();
	if(headerSize < 8)
		return macros;
	while(file.CanRead(1))
	{
		FurMacro macro;
		macro.code = file.ReadUint8();
		if(macro.code == 255 || !file.CanRead(headerSize - 1))
			break;
		const auto length = file.ReadUint8();
		macro.loop = file.ReadUint8();
		macro.release = file.ReadUint8();
		macro.mode = file.ReadUint8();
		const auto flags = file.ReadUint8();
		macro.type = (flags >> 1) & 3;
		macro.instantRelease = (flags & 8) != 0;
		macro.delay = file.ReadUint8();
		macro.speed = std::max<uint8>(1, file.ReadUint8());
		file.Skip(headerSize - 8);
		const uint8 size = flags >> 6;
		const uint8 width = size == 3 ? 4 : size == 2 ? 2 : 1;
		if(!file.CanRead(length * width))
			break;
		macro.values.reserve(length);
		for(size_t i = 0; i < length; i++)
			macro.values.push_back(size == 3 ? file.ReadInt32LE() : size == 2 ? file.ReadInt16LE() : size == 1 ? file.ReadInt8() : file.ReadUint8());
		if(version >= 245)
			ScaleNewFurMacro(macro);
		macros.push_back(std::move(macro));
	}
	return macros;
}

bool IsFurFM(uint16 type) { return type == 1 || type == 33 || type == 19; }

// Режим голоса AY до версии 193 хранился на единицу меньше: 0 — тон.
void RaiseOldAYMode(const FurInstrument &ins, FurMacro &macro, uint16 version)
{
	if(version < 193 && (ins.type == 6 || ins.type == 7) && macro.code == 3)
	{
		for(auto &value : macro.values)
			value++;
	}
}

// Макрос, который у YM (или у OPL, если это арпеджио и высота) ведёт FMMacroSet.
void AddFurFMMacro(FurInstrument &ins, uint8 target, FurMacro &&source, size_t &unsupported)
{
	if(source.type > FMLevelMacro::LFO || source.values.size() < FMMacro::MinLength(source.type))
	{
		unsupported++;
		return;
	}
	FMMacro macro;
	macro.values = std::move(source.values);
	macro.mode = static_cast<FMLevelMacro::Mode>(source.type);
	macro.target = target;
	macro.loop = source.loop;
	macro.release = source.release;
	macro.delay = source.delay;
	macro.speed = source.speed;
	macro.instantRelease = source.instantRelease;
	macro.relative = source.mode != 0 && (target == FMMacro::Pitch || (target >= FMMacro::OperatorBase && target % FMMacro::OperatorStep == FMMacro::OpPitch));
	ins.fmMacros.push_back(std::move(macro));
}

// Есть ли такой макрос канала у чипа инструмента (tick() у genesis, arcade и tx81z).
bool FurFMMacroExists(uint16 type, uint8 code)
{
	switch(type)
	{
	case 1: return code >= FMMacro::LfoRate && code <= FMMacro::KeyMask;
	case 33: return code == FMMacro::Noise || code == FMMacro::LfoWave || (code >= FMMacro::LfoAMD && code <= FMMacro::KeyMask);
	case 19: return code == FMMacro::LfoWave || (code >= FMMacro::LfoAMD && code <= FMMacro::Lfo2Wave);
	default: return false;
	}
}

// Макрос-огибающая Furnace (low, high, AR, HT, DR, SL, ST, SR) по тикам, до отпускания.
std::vector<int32> FurADSRSteps(const std::vector<int32> &params)
{
	const auto at = [&](size_t i) { return i < params.size() ? params[i] : 0; };
	const auto level = [&](int position) { return at(0) + (at(1) - at(0)) * position / 255; };
	std::vector<int32> out;
	const auto add = [&](int position) { if(out.size() < 254) out.push_back(level(std::clamp(position, 0, 255))); };
	int position = 0;
	if(at(2) <= 0)
		return {level(0)};
	while(position < 255)
	{
		position = std::min(position + at(2), 255);
		add(position);
	}
	for(int32 i = 0; i < std::min(at(3), int32(254)); i++)
		add(255);
	const int sustain = std::clamp(at(5), int32(0), int32(255));
	while(at(4) > 0 && position > sustain)
	{
		position = std::max(position - at(4), sustain);
		add(position);
	}
	for(int32 i = 0; at(4) > 0 && i < std::min(at(6), int32(254)); i++)
		add(position);
	while(at(4) > 0 && at(7) > 0 && position > 0 && out.size() < 254)
	{
		position = std::max(position - at(7), 0);
		add(position);
	}
	return out;
}

// Инструмент своего чипа, у которого включён сэмпл вместо волны.
bool PlaysFurSample(const FurInstrument &ins)
{
	return IsFurSampleType(ins.type) || (ins.useSample && !IsFurFM(ins.type) && ins.type != 0 && ins.type != 6 && ins.type != 13 && ins.type != 14);
}

// Макрос-LFO Furnace (low, high, …, скорость, форма, фаза) — одним зацикленным периодом.
void ExpandFurLFO(FurMacro &macro)
{
	const auto at = [&](size_t i) { return i < macro.values.size() ? macro.values[i] : 0; };
	const int32 low = at(0), high = at(1), rate = std::clamp(at(11), int32(0), int32(1023)), shape = at(12) & 3;
	const uint32 period = 1024 / std::gcd<uint32>(1024, rate), stride = (period + 254) / 255;
	std::vector<int32> steps;
	for(uint32 i = 0; i < period; i += stride)
	{
		const int32 phase = static_cast<int32>((at(13) + (i + 1) * rate) & 1023);
		const int32 out = shape == 0 ? ((phase & 512) ? 1023 - phase : phase) >> 1 : shape == 1 ? phase >> 2 : (phase & 512) ? 255 : 0;
		steps.push_back(low + ((out + (high - low) * out) >> 8));
	}
	macro.values = std::move(steps);
	macro.speed = static_cast<uint8>(std::min<uint32>(macro.speed * stride, 255));
	macro.type = 0;
	macro.loop = 0;
	macro.release = 255;
}

void AddFurSID3Macro(FurInstrument &ins, uint8 target, FurMacro &&source, size_t &unsupported)
{
	const bool relative = source.mode == 1;
	const size_t before = ins.fmMacros.size();
	AddFurFMMacro(ins, target, std::move(source), unsupported);
	if(ins.fmMacros.size() == before)
		return;
	ins.sid3.macros.push_back(std::move(ins.fmMacros.back()));
	ins.sid3.macros.back().relative = relative;
	ins.fmMacros.pop_back();
}

void AddFurChannelMacro(FurInstrument &ins, FurMacro &&macro, size_t &unsupported)
{
	if(ins.type == 66)
	{
		if(macro.code < FMMacro::OperatorBase)
			AddFurSID3Macro(ins, macro.code, std::move(macro), unsupported);
		return;
	}
	if(macro.type == 2)
		ExpandFurLFO(macro);
	const bool fm = IsFurFM(ins.type);
	PSGSequence *psgMacro = nullptr;
	// Арпеджио голосов чипов, которых в движке нет, ведёт огибающая высоты.
	const bool noEngine = !fm && ins.type != 0 && ins.type != 6 && ins.type != 13 && ins.type != 14;
	// Абсолютные ноты огибающей не передать, кроме одной и той же на весь макрос.
	const auto absolute = [](int32 v) { return (v < 0) != ((v & 0x40000000) != 0); };
	if(ins.type == 30 && ((macro.code >= 5 && macro.code <= 7) || macro.code == 15) && macro.type <= 1)
	{
		auto &steps = macro.code == 15 ? ins.syncSteps : macro.code == 5 ? ins.cutoffSteps : macro.code == 6 ? ins.resonanceSteps : ins.filterSteps;
		if(macro.type == 1)
			steps.values = FurADSRSteps(macro.values);
		else
			steps.values = std::move(macro.values);
		steps.loop = macro.type ? 255 : macro.loop;
		steps.speed = macro.speed;
		steps.delay = macro.delay;
		return;
	}
	if(noEngine && macro.type == 1 && macro.code >= 1)
	{
		macro.values = FurADSRSteps(macro.values);
		macro.type = 0;
		macro.loop = macro.release = 255;
	}
	const auto keep = [&macro](PSGSequence &steps)
	{
		steps.values = macro.values;
		steps.loop = macro.loop;
		steps.speed = macro.speed;
		steps.delay = macro.delay;
	};
	const bool sid = ins.type == 3 || ins.type == 63;
	if(noEngine && !macro.type && !macro.values.empty())
	{
		if(macro.code == 4)
		{
			keep(ins.pitchSteps);
			ins.pitchRelative = macro.mode == 1;
		} else if(ins.type == 56 || ins.type == 57)
		{
			const int value = macro.values[0];
			switch(macro.code)
			{
			case 5: ins.powerControl = value & 63; break;
			case 6: ins.powerSlope[0] = value & 255; break;
			case 7: ins.powerSlope[1] = value & 255; break;
			case 15: ins.powerTapA = value & 15; break;
			case 16: ins.powerTapB = value & 15; break;
			case 17: ins.powerSlope[2] = value & 15; break;
			case 18: ins.powerSlope[3] = value & 15; break;
			case 19: keep(ins.extraSteps); ins.extra = value & 0xFFFF; break;
			default: break;
			}
		} else if(ins.type == 7 && macro.code == 5)
		{
			keep(ins.extraSteps);
			ins.extra = macro.values[0];
		} else if(ins.type == 7 && macro.code == 6)
			keep(ins.envelopeSteps);
		else if(ins.type == 7 && macro.code == 7)
			keep(ins.envelopeNumSteps);
		else if(ins.type == 7 && macro.code == 8)
			keep(ins.envelopeDenSteps);
		else if(ins.type == 7 && macro.code == 18)
			ins.envelopePeriod = macro.values.back();
		else if(sid && (macro.code == 8 || (macro.code == 0 && ins.volumeIsCutoff)))
		{
			keep(ins.cutoffSteps);
			if(macro.code == 0 && !ins.cutoffRelative)
				return;
		} else if(sid && macro.code == 5)
			keep(ins.filterSteps);
		else if(sid && macro.code == 6)
			keep(ins.resonanceSteps);
		else if(sid && macro.code == 7)
			keep(ins.extraSteps);
	}
	if(ins.type == 3 && macro.code == 0)
		return;  // Это громкость всего чипа
	if(noEngine && !macro.type && !macro.values.empty() && macro.code >= 1 && macro.code <= 3)
	{
		auto &steps = macro.code == 1 ? ins.noteSteps : macro.code == 2 ? ins.dutySteps : ins.waveSteps;
		steps.values = macro.values;
		steps.loop = macro.loop;
		steps.speed = macro.speed;
		steps.delay = macro.delay;
	}
	if(noEngine && macro.code == 1 && !macro.type && !macro.values.empty()
	   && (std::none_of(macro.values.begin(), macro.values.end(), absolute)
	       || (absolute(macro.values.front()) && std::all_of(macro.values.begin(), macro.values.end(), [&](int32 v) { return v == macro.values.front(); }))))
	{
		ins.arpeggio.loop = macro.loop;
		ins.arpeggio.speed = macro.speed;
		ins.arpeggio.delay = macro.delay;
		ins.arpeggio.values = std::move(macro.values);
		return;
	}
	switch(macro.code)
	{
	// AY-3-8910: шум и режим голоса — макросы 2 и 3.
	case 0: if(ins.type == 0 || ins.type == 6) psgMacro = &ins.psg.macros[PSGPatch::Volume]; break;
	case 2:
		if(ins.type == 0 || ins.type == 6)
			psgMacro = &ins.psg.macros[PSGPatch::Duty];
		else if(!macro.type && !macro.values.empty() && !sid)
			ins.duty = macro.values[0];
		break;
	case 3:
		if(ins.type == 6)
			psgMacro = &ins.psg.ayMode;
		else if(ins.type == 13 && !macro.type && !macro.values.empty())
		{
			// Макрос тембра: берётся тот, на котором он останавливается.
			if(ins.opllPreset != 16)
			{
				const bool looped = macro.loop < macro.values.size();
				ins.waveShape = looped ? macro.values[0] : macro.values.back();
				ins.opllTones.clear();
				ins.opllToneSpeed = std::max<uint8>(macro.speed, 1);
				for(size_t i = 0; !looped && i < macro.values.size(); i++)
					ins.opllTones.push_back(static_cast<uint8>(std::clamp<int32>(macro.values[i], 0, 15)));
			}
			ins.waveMacro = true;
		} else if(!macro.type && !macro.values.empty())
		{
			ins.waveShape = macro.values[0];
			ins.waveMacro = true;
		}
		break;
	// OPL, YM: арпеджио, высоту и сброс фазы ведёт движок OPL (ModSample::fmMacros).
	case 1: if(ins.type == 0 || ins.type == 6 || ins.type == 13 || ins.type == 14 || fm) psgMacro = &ins.psg.macros[PSGPatch::Arpeggio]; break;
	case 4: if(ins.type == 0 || ins.type == 6 || ins.type == 13 || ins.type == 14 || fm) psgMacro = &ins.psg.macros[PSGPatch::Pitch]; break;
	// Огибающая AY: форма, авто-период дробью, сам период.
	case 6: if(ins.type == 6) psgMacro = &ins.psg.ayEnvelope[PSGPatch::EnvShape]; break;
	case 7: if(ins.type == 6) psgMacro = &ins.psg.ayEnvelope[PSGPatch::EnvNumerator]; break;
	case 8: if(ins.type == 6) psgMacro = &ins.psg.ayEnvelope[PSGPatch::EnvDenominator]; break;
	case 16: if(ins.type == 6) psgMacro = &ins.psg.ayEnvelope[PSGPatch::EnvPeriod]; break;
	case 14: if(ins.type == 0 || ins.type == 6 || ins.type == 13 || ins.type == 14 || fm) psgMacro = &ins.psg.macros[PSGPatch::Reset]; break;
	}
	// Громкость в виде ADSR. Значения макроса тут не по тикам, а
	// параметры огибающей; огибающую из них строит SetFurEnvelope.
	if(macro.code == 0 && !psgMacro && macro.type == 1)
	{
		ins.volumeADSR = true;
		for(size_t i = 0; i < ins.adsr.size(); i++)
			ins.adsr[i] = i < macro.values.size() ? macro.values[i] : 0;
		ins.volumeStep = macro.speed;
		ins.volumeDelay = macro.delay;
		return;
	}
	if(psgMacro && macro.type == 1)
	{
		// Огибающая ADSR — готовыми шагами, без отпускания.
		psgMacro->loop = psgMacro->release = 255;
		psgMacro->speed = macro.speed;
		psgMacro->delay = macro.delay;
		psgMacro->relative = macro.code == 4 && macro.mode != 0;
		psgMacro->values = FurADSRSteps(macro.values);
	} else if(psgMacro && !macro.type)
	{
		psgMacro->loop = macro.loop;
		psgMacro->release = macro.release;
		psgMacro->speed = macro.speed;
		psgMacro->delay = macro.delay;
		psgMacro->relative = macro.code == 4 && macro.mode != 0;
		psgMacro->instantRelease = macro.instantRelease;
		psgMacro->values = std::move(macro.values);
	} else if(macro.code == 0 && !psgMacro && !macro.type)
	{
		ins.volumeLoop = macro.loop;
		ins.volumeRelease = macro.release;
		ins.volumeInstantRelease = macro.instantRelease;
		ins.volumeStep = macro.speed;
		ins.volumeDelay = macro.delay;
		ins.volume = std::move(macro.values);
	} else if(macro.values.empty() || (fm && macro.code == 13))
	{
		// Второй панорамы (13) у YM нет, её пропускает и Furnace.
	} else if((fm && macro.code != 14 && FurFMMacroExists(ins.type, macro.code)) || ((fm || ins.type == 13 || ins.type == 14) && (macro.code == 1 || macro.code == 4)))
	{
		const uint8 target = macro.code;
		AddFurFMMacro(ins, target, std::move(macro), unsupported);
	} else
	{
		unsupported++;
	}
}

void ReadFurFM(FileReader file, FurInstrument &ins, uint16 version)
{
	const auto flags = file.ReadUint8();
	const auto algorithm = file.ReadUint8();
	// Чувствительность канала к LFO: AMS в битах 3-4, FMS (у YM2151 PMS) в 0-2.
	const auto sensitivity = file.ReadUint8();
	ins.lfo[FMLfoAMS] = static_cast<uint8>((sensitivity >> 3) & 3);
	ins.lfo[FMLfoFMS] = static_cast<uint8>(sensitivity & 7);
	const auto opsByte = file.ReadUint8();
	file.Skip(version >= 224 ? 1 : 0);
	ins.fmAlg = static_cast<uint8>((algorithm >> 4) & 7);
	ins.fmFeedback = static_cast<uint8>(algorithm & 7);
	ins.fmOpCount = (opsByte & 32) ? 4 : 2;
	ins.opllPreset = opsByte & 31;
	{
		// Операторы целиком, в порядке Furnace (readFeatureFM).
		FileReader ops = file;
		for(size_t op = 0; op < std::min<size_t>(flags & 15, 4) && ops.CanRead(8); op++)
		{
			std::array<uint8, 8> r{};
			ops.ReadArray(r);
			auto &o = ins.fmOps[op];
			o.ksr = (r[0] >> 7) & 1; o.mult = r[0] & 15;
			o.sus = (r[1] >> 7) & 1; o.tl = r[1] & 127;
			o.vib = (r[2] >> 5) & 1; o.ar = r[2] & 31;
			o.am = (r[3] >> 7) & 1; o.ksl = (r[3] >> 5) & 3; o.dr = r[3] & 31;
			o.dvb = (r[6] >> 4) & 1; o.dam = (r[7] >> 5) & 1;
			o.kvs = (r[4] >> 5) & 3;
			o.sl = (r[5] >> 4) & 15; o.rr = r[5] & 15;
			o.ws = r[7] & 7;
			o.ssg = r[6] & 15;
		}
	}
	if((flags & 15) != 4 || !file.CanRead(32))
		return;
	ins.hasFMPatch = true;
	ins.patch[0] = static_cast<uint8>(((algorithm & 7) << 3) | ((algorithm >> 4) & 7));
	constexpr uint8 map[] = {0, 2, 1, 3};
	for(uint8 op : map)
	{
		std::array<uint8, 8> regs{};
		file.ReadArray(regs);
		const auto i = 1 + op * 7;
		// YM2414: бит EGT — фиксированная частота оператора; тогда поле DT —
		// диапазон частоты и пишется как есть (у Furnace: op.egt ? dt : dtTable[dt]).
		const bool opz = ins.type == 19;
		const bool fixed = opz && (regs[4] & 0x80);
		ins.opzSus[op] = fixed && (regs[1] & 0x80);
		ins.patch[i + 0] = static_cast<uint8>(((fixed ? (regs[0] >> 4) & 7 : Detune[(regs[0] >> 4) & 7]) << 4) | (regs[0] & 15));
		ins.patch[i + 1] = (flags & (0x10 << map[op])) ? regs[1] & 0x7f : 127;
		ins.patch[i + 2] = static_cast<uint8>((regs[2] & 0xdf) | (fixed ? 0x20 : 0));
		ins.patch[i + 3] = regs[3] & 0x9f;
		ins.patch[i + 4] = static_cast<uint8>((regs[4] & 31) | ((ins.type == 33 || opz) ? (regs[7] & 0x18) << 3 : 0));
		// Форма волны и тонкий множитель (DVB), сдвиг огибающей (KSL) и реверб (DAM).
		ins.opz[op] = static_cast<uint8>(((regs[7] & 7) << 4) | ((regs[6] >> 4) & 15));
		ins.opz[4 + op] = static_cast<uint8>((((regs[3] >> 5) & 3) << 6) | ((regs[7] >> 5) & 7));
		ins.patch[i + 5] = regs[5];
		ins.patch[i + 6] = regs[6] & 15;
	}
}

void AddFurOperatorMacro(FurInstrument &ins, size_t op, FurMacro &&macro, uint16 version, size_t &unsupported)
{
	if(macro.values.empty())
		return;
	if(!IsFurFM(ins.type))
	{
		constexpr uint8 map[] = {0, 2, 1, 3};
		if(ins.type == 66)
		{
			AddFurSID3Macro(ins, FMMacro::ForOperator(map[op & 3], macro.code), std::move(macro), unsupported);
			return;
		}
		if(ins.type == 14 && macro.type <= 2)
		{
			if(macro.type == 2)
			{
				ExpandFurLFO(macro);
			} else if(macro.type == 1)
			{
				macro.values = FurADSRSteps(macro.values);
				macro.type = 0;
				macro.loop = macro.release = 255;
			}
			// Скорости огибающей от ноты, глубина LFO и SUS у голоса заданы раз и навсегда
			const bool fixed = macro.code == 12 || macro.code == 13 || macro.code == 16 || macro.code == 19;
			if(!fixed && ((macro.mode && macro.code == FMMacro::DT) || std::any_of(macro.values.begin(), macro.values.end(), [&](int32 v) { return v != macro.values[0]; })))
			{
				ins.esfmMacros[map[op & 3]].push_back(std::move(macro));
				return;
			}
			const size_t hold = std::min<size_t>({macro.loop, macro.release, macro.values.size() - 1});
			// До конца медленного макроса нота чаще всего не доживает: остаётся его начало
			constexpr size_t MaxTicks = 30;
			if(macro.delay <= MaxTicks)
				ins.esfmSettled[map[op & 3]][macro.code] = macro.values[macro.delay + hold * std::max<size_t>(macro.speed, 1) <= MaxTicks ? hold : 0];
			return;
		}
		unsupported++;
		return;
	}
	if(macro.code == FMMacro::TL)
	{
		if(version < 167)
		{
			for(size_t i = 0; i < (macro.type ? std::min<size_t>(macro.values.size(), 2) : macro.values.size()); i++)
				macro.values[i] ^= 127;
		}
		// У операторов расширенного канала 3 YM2612 этот макрос играет отдельно.
		if(macro.type <= FMLevelMacro::LFO && macro.values.size() >= FMMacro::MinLength(macro.type))
		{
			auto level = std::make_shared<FMLevelMacro>();
			level->mode = static_cast<FMLevelMacro::Mode>(macro.type);
			level->loop = macro.loop;
			level->release = macro.release;
			level->delay = macro.delay;
			level->speed = macro.speed;
			level->instantRelease = macro.instantRelease;
			level->values.reserve(macro.values.size());
			for(const int32 value : macro.values)
				level->values.push_back(mpt::saturate_cast<uint16>(value));
			ins.operatorTL[op] = std::move(level);
		}
	} else if(ins.type == 19 && (macro.code == 11 || macro.code == 16))
	{
		// YM2414: что меняют макросы SSG и SUS, зависит от флагов оператора.
		ins.opzMacros[op][macro.code == 11 ? 0 : 1] = std::move(macro);
		return;
	} else if(macro.code > (ins.type == 1 ? FMMacro::SSG : FMMacro::D2R) || (ins.type == 1 && macro.code == FMMacro::DT2))
	{
		return;  // Макросы других чипов: Furnace их у YM не читает
	}
	AddFurFMMacro(ins, FMMacro::ForOperator(op, macro.code), std::move(macro), unsupported);
}


// YM2414: макросы оператора SSG и SUS. У оператора с EGT и SUS это арпеджио
// (или своя нота) и высота относительно ноты канала, у оператора с одним EGT —
// диапазон фиксированной частоты и её младшие биты, у прочих Furnace их не читает.
// Макрос из одного значения — это постоянное отношение к ноте (opzTrack).
void FinishFurOPZTrack(FurInstrument &ins, size_t &unsupported)
{
	ins.opzTrack = {};
	if(ins.type != 19)
		return;
	const auto channelMacro = [&ins](PSGPatch::Macro sequence, uint8 target)
	{
		return !ins.psg.macros[sequence].values.empty() || std::any_of(ins.fmMacros.begin(), ins.fmMacros.end(), [target](const FMMacro &macro) { return macro.target == target; });
	};
	for(size_t op = 0; op < 4; op++)
	{
		auto &[arpeggio, pitch] = ins.opzMacros[op];
		if(arpeggio.values.empty() && pitch.values.empty())
			continue;
		if(!(ins.patch[1 + op * 7 + 2] & 0x20))
			continue;
		if(!ins.opzSus[op])
		{
			if(!arpeggio.values.empty())
				AddFurFMMacro(ins, FMMacro::ForOperator(op, FMMacro::DT), std::move(arpeggio), unsupported);
			if(!pitch.values.empty())
				AddFurFMMacro(ins, FMMacro::ForOperator(op, FMMacro::OpFnum), std::move(pitch), unsupported);
			continue;
		}
		// Значение, на котором макрос останавливается, или начало петли.
		const auto settled = [](const FurMacro &macro) -> int32
		{
			return macro.values.empty() || macro.type ? 0 : macro.loop < macro.values.size() ? macro.values[macro.loop] : macro.values.back();
		};
		uint8 mode = OPZTrackNote;
		int32 note = settled(arpeggio);
		// Своя нота — как calcArp у Furnace: бит 30 у положительного значения
		// или его отсутствие у отрицательного.
		if((note < 0) != ((note & 0x40000000) != 0))
		{
			mode = OPZTrackFixedNote;
			note ^= 0x40000000;
		}
		ins.opzTrack[op * 4] = mode;
		ins.opzTrack[op * 4 + 1] = static_cast<uint8>(mpt::saturate_cast<int8>(note));
		const auto p = static_cast<uint16>(mpt::saturate_cast<int16>(pitch.mode ? 0 : settled(pitch)));
		ins.opzTrack[op * 4 + 2] = static_cast<uint8>(p & 0xFF);
		ins.opzTrack[op * 4 + 3] = static_cast<uint8>(p >> 8);

		const auto steady = [&](const FurMacro &macro, PSGPatch::Macro sequence, uint8 target)
		{
			return macro.values.empty() ? !channelMacro(sequence, target) : (!macro.type && !macro.mode && macro.values.size() == 1 && macro.loop);
		};
		if(steady(arpeggio, PSGPatch::Arpeggio, FMMacro::Arpeggio) && steady(pitch, PSGPatch::Pitch, FMMacro::Pitch))
			continue;
		if(!arpeggio.values.empty())
			AddFurFMMacro(ins, FMMacro::ForOperator(op, FMMacro::OpArpeggio), std::move(arpeggio), unsupported);
		if(!pitch.values.empty())
			AddFurFMMacro(ins, FMMacro::ForOperator(op, FMMacro::OpPitch), std::move(pitch), unsupported);
	}
}


// Макросы инструмента FM — в сэмпл.
void SetFurMacros(const FurInstrument &ins, bool keepLevels, std::shared_ptr<const PSGPatch> &sequences, std::shared_ptr<const FMMacroSet> &set)
{
	const auto &macros = ins.psg.macros;
	sequences.reset();
	set.reset();
	if(!macros[PSGPatch::Arpeggio].values.empty() || !macros[PSGPatch::Pitch].values.empty() || !macros[PSGPatch::Reset].values.empty())
	{
		auto patch = std::make_shared<PSGPatch>();
		patch->macros[PSGPatch::Arpeggio] = macros[PSGPatch::Arpeggio];
		patch->macros[PSGPatch::Pitch] = macros[PSGPatch::Pitch];
		patch->macros[PSGPatch::Reset] = macros[PSGPatch::Reset];
		sequences = std::move(patch);
	}
	if(!ins.fmMacros.empty())
	{
		auto copy = std::make_shared<FMMacroSet>();
		copy->macros = ins.fmMacros;
		copy->keepLevels = keepLevels;
		set = std::move(copy);
	}
}


bool ReadFurInstrument(FileReader file, const std::string &id, FurInstrument &ins, size_t &unsupported, bool patchOnly = false, bool presetVolume = false)
{
	if(!file.CanRead(4))
		return false;
	const auto version = file.ReadUint16LE();
	ins.type = file.ReadUint16LE();
	const auto defaults = [&ins]()
	{
		if(ins.type == 55)
			ins.type = 14;  // ESFM — тот же голос OPL со своими добавками
		if(ins.type == 2)
		{
			ins.envelope = FurInstrument::Envelope::GameBoy;
			ins.attack = 15;
			ins.decay = 2;
			ins.slope = -1;
		} else if(ins.type == 29)
		{
			ins.envelope = FurInstrument::Envelope::SNES;
			ins.attack = 15;
			ins.decay = ins.sustain = 7;
		} else if(ins.type == 66)
		{
			ins.envelope = FurInstrument::Envelope::SID3;
		} else if(ins.type == 3 || ins.type == 63)
		{
			ins.envelope = FurInstrument::Envelope::SID;
			ins.waveMacro = true;
			ins.waveShape = 2;
			ins.duty = 2048;
			ins.decay = 8;
			ins.extra = 0;
			ins.dutyRelative = ins.cutoffRelative = true;
		}
	};
	if(id == "INS2")
	{
		defaults();
		while(file.CanRead(2))
		{
			std::string feature;
			file.ReadString<mpt::String::maybeNullTerminated>(feature, 2);
			if(feature == "EN")
				break;
			if(!file.CanRead(2))
				return false;
			const auto len = file.ReadUint16LE();
			if(!file.CanRead(len))
				return false;
			FileReader data = file.ReadChunk(len);
			if(feature == "NA")
			{
				data.ReadNullString(ins.name);
			} else if(feature == "FM")
			{
				ReadFurFM(data, ins, version);
			} else if(feature == "SM")
			{
				if(!data.CanRead(4))
					return false;
				ins.sample = data.ReadInt16LE();
				ins.ownSample = true;
				const auto flags = data.ReadUint8();
				ins.waveLength = data.ReadUint8() + 1;
				ins.useSample = (flags & 2) != 0;
				ins.useWave = (flags & 4) != 0;
				if((flags & 1) && data.CanRead(ins.noteMap.size() * 4))
				{
					ins.mapped = true;
					// С версии 246 карта идёт от C-(-5), и ноты считаются оттуда же
					const int16 base = version >= 246 ? 60 : 0;
					data.Skip(base * 4);
					for(auto &[note, sample] : ins.noteMap)
					{
						note = static_cast<int16>(data.ReadInt16LE() - base);
						sample = data.ReadInt16LE();
					}
				}
			} else if(feature == "NE")
			{
				if(!data.CanRead(1))
					return false;
				if(data.ReadUint8())
				{
					data.Skip(version >= 246 ? 60 * 2 : 0);
					for(size_t n = 0; n < 120 && data.CanRead(2); n++)
					{
						ins.dpcmRate.push_back(data.ReadInt8());
						data.Skip(1);
					}
				}
			} else if(feature == "WS")
			{
				if(!data.CanRead(15))
					return false;
				auto &synth = ins.synth;
				synth.wave1 = data.ReadInt32LE();
				synth.wave2 = data.ReadInt32LE();
				synth.rate = data.ReadUint8();
				synth.effect = data.ReadUint8();
				synth.enabled = data.ReadUint8() != 0;
				data.Skip(1);
				synth.speed = data.ReadUint8();
				synth.param1 = data.ReadUint8();
				synth.param2 = data.ReadUint8();
			} else if(feature == "EF")
			{
				if(!data.CanRead(1 + 4 * 4))
					return false;
				ins.esfmNoise = data.ReadUint8() & 3;
				for(auto &op : ins.esfm)
				{
					const auto out = data.ReadUint8(), in = data.ReadUint8();
					op.outLevel = (out >> 2) & 7;
					op.delay = (out >> 5) & 7;
					op.right = (out & 2) != 0;
					op.left = (out & 1) != 0;
					op.input = in & 7;
					op.fixed = (in & 8) != 0;
					op.semitones = data.ReadInt8();
					op.detune = data.ReadInt8();
				}
			} else if(feature == "GB")
			{
				if(!data.CanRead(3))
					return false;
				const auto env = data.ReadUint8();
				data.Skip(1);
				ins.decay = env >> 5;
				ins.slope = (env & 16) ? 1 : -1;
				ins.attack = env & 15;
				if(data.ReadUint8() & 1)
					ins.envelope = FurInstrument::Envelope::None;
			} else if(feature == "SN")
			{
				if(!data.CanRead(4))
					return false;
				const auto ad = data.ReadUint8(), sr = data.ReadUint8(), flags = data.ReadUint8();
				data.Skip(1);
				ins.decay = (ad >> 4) & 7;
				ins.attack = ad & 15;
				ins.sustain = sr >> 5;
				ins.release = sr & 31;
				ins.sustainMode = (flags & 8) ? 1 : 0;
				if(version >= 131 && data.CanRead(1))
				{
					const auto more = data.ReadUint8();
					ins.sustainMode = (more >> 5) & 3;
					ins.slope = more & 31;
				}
				if(!(flags & 16))
					ins.envelope = FurInstrument::Envelope::None;
			} else if(feature == "64")
			{
				if(ins.envelope != FurInstrument::Envelope::SID)
					continue;
				if(!data.CanRead(8))
					return false;
				const auto waves = data.ReadUint8(), flags = data.ReadUint8(), ad = data.ReadUint8(), sr = data.ReadUint8();
				ins.dutyRelative = !(waves & 0x80);
				ins.volumeIsCutoff = (waves & 0x20) && version < 187;
				ins.waveShape = waves & 15;
				ins.extra = (waves & 0x10) ? 1 : 0;
				ins.cutoffRelative = !(flags & 0x10);
				ins.filterMode = flags & 7;
				ins.attack = ad >> 4;
				ins.decay = ad & 15;
				ins.sustain = sr >> 4;
				ins.release = sr & 15;
				ins.duty = data.ReadUint16LE() & 4095;
				const auto cut = data.ReadUint16LE();
				ins.cutoff = cut & 2047;
				ins.resonance = cut >> 12;
				ins.waveMacro = true;
			} else if(feature == "S3")
			{
				if(!data.CanRead(17))
					return false;
				auto &sid = ins.sid3;
				const auto forms = data.ReadUint8();
				sid.dutyAbsolute = (forms & 0x80) != 0;
				sid.a = data.ReadUint8();
				sid.d = data.ReadUint8();
				sid.s = data.ReadUint8();
				sid.sr = data.ReadUint8();
				sid.r = data.ReadUint8();
				sid.mix = data.ReadUint8();
				sid.duty = data.ReadUint16LE();
				const auto more = data.ReadUint8();
				sid.wave = (forms & 15) | ((more & 0x40) ? 16 : 0);
				sid.oneBit = (more & 0x20) != 0;
				sid.separateNoise = (more & 0x10) != 0;
				sid.table = (more & 8) != 0;
				sid.phase = (more & 0x80) != 0;
				sid.sync = (more & 2) != 0;
				sid.ring = (more & 1) != 0;
				sid.phaseSource = data.ReadUint8();
				sid.ringSource = data.ReadUint8();
				sid.syncSource = data.ReadUint8();
				sid.special = data.ReadUint8();
				sid.inversion = data.ReadUint8();
				sid.feedback = data.ReadUint8();
				const auto count = std::min<size_t>(data.ReadUint8(), sid.filters.size());
				for(size_t i = 0; i < count && data.CanRead(13); i++)
				{
					auto &filter = sid.filters[i];
					const auto bits = data.ReadUint8();
					filter.enabled = (bits & 0x80) != 0;
					filter.init = (bits & 0x40) != 0;
					filter.absolute = (bits & 0x20) != 0;
					filter.cutoffNote.on = (bits & 0x10) != 0;
					filter.cutoffNote.down = (bits & 8) != 0;
					filter.cutoffNote.onNote = (bits & 4) != 0;
					filter.resonanceNote.on = (bits & 2) != 0;
					filter.resonanceNote.down = (bits & 1) != 0;
					filter.resonanceNote.onNote = (data.ReadUint8() & 0x80) != 0;
					filter.cutoff = data.ReadUint16LE();
					filter.resonance = data.ReadUint8();
					filter.volume = data.ReadUint8();
					filter.distortion = data.ReadUint8();
					filter.mode = data.ReadUint8();
					filter.matrix = data.ReadUint8();
					filter.cutoffNote.strength = data.ReadUint8();
					filter.cutoffNote.center = data.ReadUint8();
					filter.resonanceNote.strength = data.ReadUint8();
					filter.resonanceNote.center = data.ReadUint8();
					if(!filter.init)
						filter = {};  // Остаётся от прошлого инструмента; у первого фильтр выключен
				}
			} else if(feature == "SU")
			{
				ins.switchRoles = data.ReadUint8() != 0;
				if(version >= 185)
				{
					ins.unitCommands.resize(data.ReadUint8());
					for(auto &command : ins.unitCommands)
					{
						command.command = data.ReadUint8();
						command.bound = data.ReadUint8();
						command.value = data.ReadUint8();
						command.speed = data.ReadUint16LE();
					}
				}
			} else if(feature == "PN")
			{
				if(!data.CanRead(1))
					return false;
				ins.powerOctave = data.ReadUint8() & 15;
			} else if(feature == "N1")
			{
				if(!data.CanRead(7))
					return false;
				const int wave = data.ReadInt32LE();
				data.Skip(1);
				ins.waveLength = data.ReadUint8() & 0xFC;
				if(wave >= 0 && !ins.waveMacro)
				{
					ins.waveMacro = true;
					ins.waveShape = wave;
				}
			} else if(feature == "LD")
			{
				if(!data.CanRead(7))
					return false;
				ins.opllFixedDrums = data.ReadUint8() != 0;
				for(auto &value : ins.opllDrumFrequency)
					value = data.ReadUint16LE() & 0x1FFF;
			} else if(feature == "MA")
			{
				for(auto &macro : ReadFurMacros(data, version))
				{
					RaiseOldAYMode(ins, macro, version);
					if(presetVolume && IsFurFM(ins.type) && macro.code == FMMacro::Volume)
						AddFurFMMacro(ins, FMMacro::Volume, std::move(macro), unsupported);
					else
						AddFurChannelMacro(ins, std::move(macro), unsupported);
				}
			} else if(feature == "O1" || feature == "O2" || feature == "O3" || feature == "O4")
			{
				constexpr size_t operatorOrder[] = {0, 2, 1, 3};
				const size_t op = operatorOrder[feature[1] - '1'];
				for(auto &macro : ReadFurMacros(data, version))
					AddFurOperatorMacro(ins, op, std::move(macro), version, unsupported);
			}
		}
		FinishFurOPZTrack(ins, unsupported);
		return true;
	}
	if(id != "INST" || !FurString(file, ins.name) || !file.CanRead(8 + 4 * 32))
		return false;
	ins.hasFMPatch = true;
	ins.type &= 0xff;
	defaults();
	const auto algorithm = file.ReadUint8(), feedback = file.ReadUint8();
	ins.patch[0] = static_cast<uint8>(((feedback & 7) << 3) | (algorithm & 7));
	// Старый формат: FMS, AMS, число операторов, пресет OPLL и два резервных.
	const auto fms = file.ReadUint8(), ams = file.ReadUint8();
	ins.lfo[FMLfoFMS] = static_cast<uint8>(fms & 7);
	ins.lfo[FMLfoAMS] = static_cast<uint8>(ams & 3);
	ins.fmAlg = algorithm & 7;
	ins.fmFeedback = feedback & 7;
	ins.fmOpCount = file.ReadUint8() == 4 ? 4 : 2;
	ins.opllPreset = file.ReadUint8() & 31;
	file.Skip(2);
	{
		// Операторы целиком, в порядке Furnace (readInsDataOld).
		FileReader ops = file;
		for(auto &o : ins.fmOps)
		{
			std::array<uint8, 32> r{};
			ops.ReadArray(r);
			o.am = r[0] & 1; o.ar = r[1] & 31; o.dr = r[2] & 31; o.mult = r[3] & 15; o.rr = r[4] & 15; o.sl = r[5] & 15;
			o.tl = r[6] & 127; o.ksl = r[15] & 3; o.sus = r[16] & 1; o.vib = r[17] & 1; o.ws = r[18] & 7; o.ksr = r[19] & 1; o.ssg = r[11] & 31;
			o.dam = r[12] & 1; o.dvb = r[13] & 1;
			o.kvs = version >= 115 ? (r[21] & 3) : 2;
		}
	}
	constexpr uint8 map[] = {0, 2, 1, 3};
	for(uint8 op : map)
	{
		std::array<uint8, 32> r{};
		file.ReadArray(r);
		const auto i = 1 + op * 7;
		// Байты оператора (readInsDataOld): 7 — DT2, 12 — DAM, 13 — DVB, 14 — EGT,
		// 15 — KSL, 18 — WS. У YM2151 из них есть только DT2, у YM2414 — все.
		const bool opm = ins.type == 33 || ins.type == 19, opz = ins.type == 19;
		const bool fixed = opz && r[14];
		ins.opzSus[op] = fixed && r[16];
		ins.patch[i + 0] = static_cast<uint8>(((fixed ? r[9] & 7 : Detune[r[9] & 7]) << 4) | (r[3] & 15));
		ins.patch[i + 1] = (version < 114 || r[20]) ? r[6] & 127 : 127;
		ins.patch[i + 2] = static_cast<uint8>(((r[8] & 3) << 6) | (fixed ? 0x20 : 0) | (r[1] & 31));
		ins.patch[i + 3] = static_cast<uint8>(((r[0] & 1) << 7) | (r[2] & 31));
		ins.patch[i + 4] = static_cast<uint8>((r[10] & 31) | (opm ? (r[7] & 3) << 6 : 0));
		if(opz)
		{
			ins.opz[op] = static_cast<uint8>(((r[18] & 7) << 4) | (r[13] & 15));
			ins.opz[4 + op] = static_cast<uint8>(((r[15] & 3) << 6) | (r[12] & 7));
		}
		ins.patch[i + 5] = static_cast<uint8>(((r[5] & 15) << 4) | (r[4] & 15));
		ins.patch[i + 6] = (r[11] & 16) ? (r[11] & 7) | 8 : 0;
	}
	// Дальше — макросы (readInsDataOld): номера те же, что в INS2, но каждый
	// список разложен по полям: длины, петли, значения, отпускания, скорости.
	if(!file.CanRead(4 + 24 + 16))
		return patchOnly;
	{
		std::array<uint8, 28> r{};
		file.ReadArray(r);
		if(ins.envelope == FurInstrument::Envelope::GameBoy)
		{
			ins.attack = r[0] & 15;
			ins.slope = r[1] ? 1 : -1;
			ins.decay = r[2] & 7;
		} else if(ins.envelope == FurInstrument::Envelope::SID)
		{
			ins.waveShape = (r[4] ? 1 : 0) | (r[5] ? 2 : 0) | (r[6] ? 4 : 0) | (r[7] ? 8 : 0);
			ins.attack = r[8] & 15;
			ins.decay = r[9] & 15;
			ins.sustain = r[10] & 15;
			ins.release = r[11] & 15;
			ins.duty = (r[12] | (r[13] << 8)) & 4095;
			ins.extra = r[16] ? 1 : 0;
			ins.volumeIsCutoff = r[18] != 0;
			ins.resonance = r[19] & 15;
			ins.filterMode = (r[20] ? 1 : 0) | (r[21] ? 2 : 0) | (r[22] ? 4 : 0);
			ins.cutoff = (r[24] | (r[25] << 8)) & 2047;
			ins.dutyRelative = !r[26];
			ins.cutoffRelative = !r[27];
		}
	}
	ins.sample = file.ReadInt16LE();
	file.Skip(14);
	std::array<FurMacro, 20> channel;
	std::array<std::array<FurMacro, 20>, 4> operators;
	bool valid = true;
	const auto readFields = [&](auto &macros, size_t from, size_t to, auto set)
	{
		for(size_t i = from; i < to; i++)
			set(macros[i]);
	};
	const auto length = [&](FurMacro &macro)
	{
		const auto count = file.ReadUint32LE();
		valid &= count <= 255;
		macro.values.resize(count & 0xFF);
	};
	const auto loop = [&](FurMacro &macro) { macro.loop = static_cast<uint8>(file.ReadUint32LE()); };
	const auto release = [&](FurMacro &macro) { macro.release = static_cast<uint8>(file.ReadUint32LE()); };
	const auto open = [&](FurMacro &macro)
	{
		const auto flags = file.ReadUint8();
		macro.type = (flags >> 1) & 3;
		macro.instantRelease = (flags & 8) != 0;
	};
	const auto mode = [&](FurMacro &macro) { macro.mode = file.ReadUint8(); };
	const auto speed = [&](FurMacro &macro) { macro.speed = std::max<uint8>(1, file.ReadUint8()); };
	const auto delay = [&](FurMacro &macro) { macro.delay = file.ReadUint8(); };
	const auto values = [&](FurMacro &macro)
	{
		for(auto &value : macro.values)
			value = file.ReadInt32LE();
	};
	const auto bytes = [&](FurMacro &macro)
	{
		for(auto &value : macro.values)
			value = file.ReadUint8();
	};
	readFields(channel, 0, 8, length);
	readFields(channel, 0, 8, loop);
	const bool arpFixed = file.ReadUint8() != 0;
	file.Skip(3);
	readFields(channel, 0, 8, values);
	readFields(channel, 8, 12, length);
	readFields(channel, 8, 12, loop);
	readFields(channel, 0, 12, open);
	readFields(channel, 8, 12, values);
	for(auto &op : operators)
	{
		readFields(op, 0, 12, length);
		readFields(op, 0, 12, loop);
		readFields(op, 0, 12, open);
	}
	for(auto &op : operators)
		readFields(op, 0, 12, bytes);
	readFields(channel, 0, 12, release);
	for(auto &op : operators)
		readFields(op, 0, 12, release);
	if(version >= 61)
	{
		for(auto &op : operators)
		{
			readFields(op, 12, 20, length);
			readFields(op, 12, 20, loop);
			readFields(op, 12, 20, release);
			readFields(op, 12, 20, open);
		}
		for(auto &op : operators)
			readFields(op, 12, 20, bytes);
	}
	if(version >= 63)
		file.Skip(8);  // Частоты ударных OPL
	// Этих макросов у PC Engine и OPLL ещё не было
	if(version < 63 && ins.type == 5)
		channel[2] = {};
	if(version < 70 && ins.type == 13)
		channel[3] = {};
	if(version >= 67 && file.ReadUint8())
	{
		ins.mapped = true;
		for(size_t i = 0; i < ins.noteMap.size(); i++)
			ins.noteMap[i].first = static_cast<int16>(version < 152 ? static_cast<int32>(i) : file.ReadInt32LE());
		if(version < 152)
			file.Skip(ins.noteMap.size() * 4);
		for(auto &entry : ins.noteMap)
			entry.second = file.ReadInt16LE();
	}
	if(version >= 73)
		file.Skip(8);  // N163
	if(version >= 76)
	{
		readFields(channel, 12, 20, length);
		readFields(channel, 12, 20, loop);
		readFields(channel, 12, 20, release);
		readFields(channel, 12, 20, open);
		readFields(channel, 12, 20, values);
		file.Skip(44);  // FDS
	}
	if(version >= 77)
		file.Skip(2);  // Второй набор FMS и AMS YM2414
	if(version >= 79)
	{
		auto &synth = ins.synth;
		synth.wave1 = file.ReadInt32LE();
		synth.wave2 = file.ReadInt32LE();
		synth.rate = file.ReadUint8();
		synth.effect = file.ReadUint8();
		synth.enabled = file.ReadUint8() != 0;
		file.Skip(1);
		synth.speed = file.ReadUint8();
		synth.param1 = file.ReadUint8();
		synth.param2 = file.ReadUint8();
		file.Skip(2);
	}
	if(version >= 84)
	{
		readFields(channel, 0, 1, mode);
		readFields(channel, 2, 20, mode);
	}
	if(version >= 89)
		file.Skip(1);  // C64
	if(version >= 93)
		file.Skip(32);  // MultiPCM
	if(version >= 104)
		file.Skip(2);  // Sound Unit
	if(version >= 105)
		file.Skip(file.ReadUint8() * 3u);  // Последовательность Game Boy
	if(version >= 106)
	{
		if(file.ReadUint8() && ins.envelope == FurInstrument::Envelope::GameBoy)
			ins.envelope = FurInstrument::Envelope::None;
		file.Skip(1);
	}
	if(version >= 107)
		file.Skip(13);  // ES5506
	if(version >= 109)
	{
		std::array<uint8, 7> r{};
		file.ReadArray(r);
		if(ins.envelope == FurInstrument::Envelope::SNES)
		{
			ins.attack = r[3] & 15;
			ins.decay = r[4] & 7;
			ins.sustain = r[5] & 7;
			ins.sustainMode = (r[5] & 8) ? 1 : 0;
			ins.release = r[6] & 31;
			if(!r[0])
				ins.envelope = FurInstrument::Envelope::None;
		}
	}
	if(version >= 111)
	{
		readFields(channel, 0, 20, speed);
		readFields(channel, 0, 20, delay);
		for(auto &op : operators)
		{
			readFields(op, 0, 20, speed);
			readFields(op, 0, 20, delay);
		}
	}
	if(!valid)
		return patchOnly;
	auto &arpeggio = channel[1];
	if(version < 112 && arpFixed)
	{
		for(auto &value : arpeggio.values)
			value ^= 0x40000000;
		const size_t count = arpeggio.values.size();
		if((arpeggio.loop >= count || (arpeggio.release > arpeggio.loop && arpeggio.release < count)) && count < 255)
			arpeggio.values.push_back(0);
	}
	for(size_t i = 0; i < channel.size(); i++)
	{
		channel[i].code = static_cast<uint8>(i);
		RaiseOldAYMode(ins, channel[i], version);
		if(presetVolume && IsFurFM(ins.type) && i == FMMacro::Volume && !channel[i].values.empty())
			AddFurFMMacro(ins, FMMacro::Volume, std::move(channel[i]), unsupported);
		else
			AddFurChannelMacro(ins, std::move(channel[i]), unsupported);
	}
	for(size_t op = 0; op < operators.size(); op++)
	{
		for(size_t i = 0; i < operators[op].size(); i++)
		{
			operators[op][i].code = static_cast<uint8>(i);
			AddFurOperatorMacro(ins, map[op], std::move(operators[op][i]), version, unsupported);
		}
	}
	FinishFurOPZTrack(ins, unsupported);
	return true;
}

struct FurRow
{
	int note = -1, instrument = -1, volume = -1;
	std::array<std::pair<int16, int16>, 8> effects{};
	FurRow() { effects.fill({-1, -1}); }
};

int ConvertNote(int note)
{
	return note + 12 >= 0 && note + 12 < NOTE_MAX ? NOTE_MIN + note + 12 : NOTE_NONE;
}

bool ReadFurPattern(FileReader file, bool packed, std::vector<FurRow> &data, uint8 columns)  // columns — только у старых узоров
{
	if(!packed)
	{
		if(columns > 8 || !file.CanRead(data.size() * (8 + columns * 4)))
			return false;
		for(auto &row : data)
		{
			const auto note = file.ReadInt16LE(), octave = file.ReadInt16LE();
			if(note >= 100 && note <= 102)
				row.note = note + 80;
			else if(note != 0 || octave != 0)
				row.note = note + 12 * static_cast<int8>(octave) + 60;
			row.instrument = file.ReadInt16LE();
			row.volume = file.ReadInt16LE();
			for(size_t i = 0; i < columns; i++)
				row.effects[i] = {file.ReadInt16LE(), file.ReadInt16LE()};
		}
		return true;
	}
	std::string patternName;
	if(!FurString(file, patternName))
		return false;
	for(size_t i = 0; i < data.size(); i++)
	{
		if(!file.CanRead(1))
			return false;
		const uint8 mask = file.ReadUint8();
		if(mask == 255)
			break;
		if(mask & 128)
		{
			i += (mask & 127) + 1;
			continue;
		}
		if(!file.CanRead(((mask & 32) ? 1 : 0) + ((mask & 64) ? 1 : 0)))
			return false;
		uint16 fx = (mask >> 3) & 3;
		if(mask & 32)
			fx |= file.ReadUint8();
		if(mask & 64)
			fx |= file.ReadUint8() << 8;
		if(!file.CanRead(std::popcount(static_cast<unsigned>(mask & 7)) + std::popcount(fx)))
			return false;
		auto &row = data[i];
		if(mask & 1)
		{
			row.note = file.ReadUint8();
			if(row.note == 183)  // Высота числом чипа вместо ноты
			{
				row.note = -1;
				if(!file.Skip(4))
					return false;
			}
		}
		if(mask & 2)
			row.instrument = file.ReadUint8();
		if(mask & 4)
			row.volume = file.ReadUint8();
		for(size_t j = 0; j < 8; j++)
		{
			if(fx & (1 << (2 * j)))
				row.effects[j].first = file.ReadUint8();
			if(fx & (2 << (2 * j)))
				row.effects[j].second = file.ReadUint8();
		}
	}
	return true;
}

// Эффекты голоса YM (fmOPNPostEffectHandlerMap и другие в sysDef.cpp) полями OPLParam.
struct FurVoiceChange { uint8 field, op, value; };

// Тембр канала с тем, что поменяли эффекты: у Furnace правки живут до смены инструмента.
struct FurVoiceState
{
	static constexpr uint8 Level = 0xFF;
	bool valid = false;
	bool edited = false;  // Канал правили команды узора
	bool lost = false;    // Не всем правкам хватило места в строке
	INSTRUMENTINDEX base = 0, instrument = 0;
	OPN2Patch patch{};
	FMLfo lfo{};
	OPZExtra opz{};

	// Есть ли такое поле в тембре инструмента.
	static bool Holds(uint8 field, uint8 op)
	{
		return field == Level || field <= OPLParamKSL || (field == OPLParamFeedback && op != 2);
	}

	bool Apply(const FurVoiceChange &change, bool opm)
	{
		const auto [field, op, value] = change;
		if(!Holds(field, op))
			return false;
		if(field == OPLParamFeedback)
		{
			switch(op)
			{
			case 0: patch[0] = static_cast<uint8>((patch[0] & 0x07) | (value << 3)); break;
			case 1: patch[0] = static_cast<uint8>((patch[0] & 0x38) | value); break;
			case 3: lfo[FMLfoFMS] = value; break;
			case 4: lfo[FMLfoAMS] = value; break;
			}
			return true;
		}
		static constexpr uint8 Detune[8] = {7, 6, 5, 0, 1, 2, 3, 4};
		for(uint8 i = 0; i < 4; i++)
		{
			if(op && i != op - 1)
				continue;
			uint8 *regs = &patch[1 + i * 7];
			const auto set = [&](size_t reg, uint8 mask, int bits) { regs[reg] = static_cast<uint8>((regs[reg] & ~mask) | (bits & mask)); };
			switch(field)
			{
			case Level: regs[1] = value; break;
			case OPLParamMult: set(0, 0x0F, value); break;
			case OPLParamWave: opz[i] = static_cast<uint8>((opz[i] & 0x0F) | (value << 4)); break;
			case OPLParamAttack: set(2, 0x1F, value); break;
			case OPLParamDecay: set(3, 0x1F, value); break;
			case OPLParamSustainLevel: set(5, 0xF0, value << 4); break;
			case OPLParamRelease: set(5, 0x0F, value); break;
			case OPLParamAM: set(3, 0x80, value << 7); break;
			case OPLParamVib: set(0, 0x70, Detune[value] << 4); break;
			case OPLParamSustain: set(4, 0x1F, value); break;
			case OPLParamKSR: set(2, 0xC0, value << 6); break;
			case OPLParamKSL: opm ? set(4, 0xC0, value << 6) : set(6, 0x0F, value); break;
			}
		}
		return true;
	}
};

std::optional<FurVoiceChange> FurVoiceEffect(int fx, uint8 value, bool opm, bool opz)
{
	const uint8 x = value >> 4, y = value & 15;
	const auto change = [](int field, int op, int v) -> std::optional<FurVoiceChange>
	{
		if(op > 4)
			return std::nullopt;
		return FurVoiceChange{static_cast<uint8>(field), static_cast<uint8>(op), static_cast<uint8>(v)};
	};
	switch(fx)
	{
	case 0x11: return change(OPLParamFeedback, 0, value & 7);
	case 0x61: return change(OPLParamFeedback, 1, value & 7);
	case 0x60: return change(OPLParamFeedback, 2, y);
	case 0x62: return change(OPLParamFeedback, 3, value & 7);
	case 0x63: return change(OPLParamFeedback, 4, value & 3);
	case 0x12: case 0x13: case 0x14: case 0x15: return change(FurVoiceState::Level, fx - 0x11, std::min<int>(value, 127));
	case 0x16: return x ? change(OPLParamMult, x, y) : std::nullopt;
	case 0x19: case 0x1a: case 0x1b: case 0x1c: case 0x1d: return change(OPLParamAttack, fx - 0x19, value & 31);
	case 0x1e: return opm ? change(OPLParamAMDepth, 0, value & 127) : std::nullopt;
	case 0x1f: return opm ? change(OPLParamVibDepth, 0, value & 127) : std::nullopt;
	case 0x2a: return opz ? change(OPLParamWave, x, y & 7) : std::nullopt;
	case 0x2f: return opz ? change(FMParamHardReset, 0, value != 0) : std::nullopt;
	case 0x30: return !opz ? change(FMParamHardReset, 0, value != 0) : std::nullopt;
	case 0x50: return change(OPLParamAM, x, y & 1);
	case 0x51: return change(OPLParamSustainLevel, x, y);
	case 0x52: return change(OPLParamRelease, x, y);
	case 0x53: return change(OPLParamVib, x, y & 7);
	case 0x54: return change(OPLParamKSR, x, y & 3);
	case 0x55: return change(OPLParamKSL, x, opm ? (y & 3) : (y ^ 8));  // Включение SSG-EG записано наоборот
	case 0x56: case 0x57: case 0x58: case 0x59: case 0x5a: return change(OPLParamDecay, fx - 0x56, value & 31);
	case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f: return change(OPLParamSustain, fx - 0x5b, value & 31);
	default: return std::nullopt;
	}
}

// Нулевой параметр у Furnace и у OpenMPT значит противоположное. В Furnace
// эффект держится сам по себе, пока его не остановят, и `0A00`, `0400`, `0100`
// именно останавливают: `playback.cpp` на нуле обнуляет `volSpeed`, глубину
// вибрато и скорость порта. В OpenMPT эффект действует только на своей строке,
// зато нулевой параметр означает «повторить прежний». Поэтому команда с нулём
// переводится в «ничего»: в OpenMPT остановка и есть отсутствие команды.
//
// Без этого на `knux_alt-ft-am4n` каждая нота тут же гасла: в файле стоит `0A0F`
// (скольжение вниз), а на строке с нотой `0A00`, и мы вместо остановки
// продолжали гасить. Пятнадцать пропаж звука из сорока четырёх по корпусу были
// отсюда.
//
// Теперь так не переводится ничего. Все непрерывные эффекты — арпеджио
// (`00`), скольжения высоты (`01`, `02`, `03`), вибрато (`04`), тремоло
// (`07`) и скольжение громкости (`0A`) — мы проигрываем по-фёрнейсовски сами,
// и движок ждёт команду с нулём как сигнал остановки. Арпеджио долго
// оставалось исключением: когда его сделали постоянным в канале, `0000` всё
// ещё уходил в «ничего», и остановить его было нечем — арпеджио утекало на
// все следующие ноты. Отдать ему «ничего» значит не
// остановить ничего: вибрато качало бы дальше, а слайд уводил бы за собой все
// следующие ноты.
std::pair<EffectCommand, uint8> FurEffect(int code, uint8 value)
{
	switch(code)
	{
	case 0x00: return {CMD_ARPEGGIO, value};
	case 0x01: return {CMD_PORTAMENTOUP, value};
	case 0x02: return {CMD_PORTAMENTODOWN, value};
	case 0x03: return {CMD_TONEPORTAMENTO, value};
	// У Furnace 04xy буквальный: нулевая глубина или нулевая скорость значат
	// «вибрато нет». У OpenMPT нулевая половинка параметра берёт прежнее
	// значение из памяти, и H10 продолжал бы вибрато с прежней глубиной, а с
	// автовибрато ещё и держал бы его включённым. Поэтому такое 04xy — это
	// остановка, то есть H00.
	case 0x04: return {CMD_VIBRATO, static_cast<uint8>(((value & 0x0F) && (value & 0xF0)) ? value : 0)};
	// `05` и `06` это продолжение вибрато и порта со скольжением громкости:
	// там ноль в параметре означает «без скольжения», а не остановку.
	// 0500 у Furnace останавливает вибрато вместе со спадом громкости. K00
	// автовибрато не гасит, поэтому остановка переносится как H00.
	case 0x05: return {value ? CMD_VIBRATOVOL : CMD_VIBRATO, value};
	case 0x06: return {CMD_TONEPORTAVOL, value};
	case 0x07: return {CMD_TREMOLO, value};
	case 0x0a: return {CMD_VOLUMESLIDE, value};
	case 0x0b: return {CMD_POSITIONJUMP, value};
	case 0x0c: return {value && value <= 15 ? CMD_RETRIG : CMD_NONE, value};
	case 0x0d: return {CMD_PATTERNBREAK, value};
	case 0xe5: return {CMD_FINETUNE, value};
	case 0xec: return {CMD_S3MCMDEX, static_cast<uint8>(0xc0 | std::min<uint8>(value, 15))};
	case 0xed: return {CMD_S3MCMDEX, static_cast<uint8>(0xd0 | std::min<uint8>(value, 15))};
	default: return {CMD_NONE, 0};
	}
}

// Форма волны голоса, которого в движке нет, на одном тике.
struct FurWaveStep
{
	FurWave wave = FurWave::Pulse;
	bool saw = false;
	double duty = 0.5;
	const std::vector<float> *cycle = nullptr;
	double periods = 1.0;  // Сколько периодов ноты в этом цикле
	const FurWaves::Cycle *shape = nullptr;
	double level = 64.0;
	int unit = -1;       // Форма Sound Unit (0-7) и её регистр скважности
	int unitDuty = 0;
};

// Генератор таких голосов: фаза и шумовой регистр переживают смену формы.
class FurWaveOscillator
{
public:
	explicit FurWaveOscillator(double startPhase = 0.0) : m_phase(startPhase) { }

	double Point(const FurWaveStep &s, double step)
	{
		const double value = Value(s, Fraction(s));
		Advance(s, step);
		return value;
	}

	// Среднее за отсчёт; step — сколько периодов в нём проходит
	double Render(const FurWaveStep &s, double step, int minCount = 4)
	{
		int count = std::clamp(static_cast<int>(step * 128.0) + 1, minCount, 32);
		// Быстрый шум: за отсчёт проходит много точек длинного цикла, и без среднего по всем
		// неслышимая часть вернулась бы в слышимую
		if(s.cycle && s.cycle->size() > 128)
			count = std::max(count, std::min(static_cast<int>(step / s.periods * s.cycle->size() * 2.0) + 1, 64));
		double sum = 0.0;
		for(int i = 0; i < count; i++)
		{
			sum += Value(s, Fraction(s));
			Advance(s, step / count);
		}
		return sum / count;
	}

	// Один отсчёт самого Sound Unit, без центровки; timer — через сколько отсчётов сброс фазы
	double ChipStep(const FurWaveStep &s, double step, double timer)
	{
		const double value = Value(s, Fraction(s)) + ((s.unit == 0 || (s.unit >= 3 && s.unit <= 5)) ? 63.5 : 0.0);
		Advance(s, step);
		if(timer > 0.0 && (m_sync -= 1.0) <= 0.0)
		{
			m_phase = m_clock = 0.0;
			m_lfsr = 0xAAAA;
			m_sync = std::max(m_sync, -1.0) + timer;
		}
		return value;
	}

	// Кольцевая модуляция Sound Unit: отсчёты двух каналов перемножаются как есть, без центровки
	double RenderRing(const FurWaveStep &s, double step, FurWaveOscillator &other, const FurWaveStep &o, double otherStep, int count)
	{
		const auto offset = [](const FurWaveStep &w) { return (w.unit == 0 || (w.unit >= 3 && w.unit <= 5)) ? 63.5 : 0.0; };
		const double own = offset(s), others = offset(o);
		double sum = 0.0;
		for(int i = 0; i < count; i++)
		{
			const double carrier = o.unit >= 0 ? other.Value(o, other.Fraction(o)) + others : 63.5;
			sum += (Value(s, Fraction(s)) + own) * carrier / 128.0;
			Advance(s, step / count);
			if(o.unit >= 0)
				other.Advance(o, otherStep / count);
		}
		return sum / count - own * (o.unit >= 0 ? others : 63.5) / 128.0;
	}

private:
	double Fraction(const FurWaveStep &s) const
	{
		const double phase = m_phase / s.periods;
		return phase - std::floor(phase);
	}

	double Value(const FurWaveStep &s, double x) const
	{
		if(s.unit >= 0)
		{
			const int pulse = static_cast<int>(x * 128.0) > s.unitDuty ? 127 : 0;
			const auto sine = [x] { return static_cast<int>(std::lround(127.0 * std::sin(x * 2.0 * 3.14159265358979))); };
			const auto triangle = [x] { return static_cast<int>(std::lround(127.0 * (1.0 - std::abs(2.0 * x - 1.0)))); };  // В чипе он не ниже нуля
			switch(s.unit)
			{
			case 0: return pulse - 63.5;
			case 1: return x < 0.5 ? x * 256.0 : x * 256.0 - 256.0;
			case 2: return sine();
			case 3: return triangle() - 63.5;
			case 4: case 5: return (m_lfsr & 1) ? 63.5 : -63.5;
			case 6: return static_cast<int8>(pulse ^ sine());
			default: return static_cast<int8>(pulse ^ triangle());
			}
		}
		if(s.wave == FurWave::Noise)
			return (m_lfsr & 1) ? s.level : -s.level;
		if(s.wave == FurWave::Triangle)
			return s.level * (std::abs(2.0 * x - 1.0) * 2.0 - 1.0);
		if(s.saw)
			return s.level * (2.0 * x - 1.0);
		if(s.wave == FurWave::Pulse)
			return x < s.duty ? s.level : -s.level;
		return s.cycle ? (*s.cycle)[std::min(static_cast<size_t>(x * s.cycle->size()), s.cycle->size() - 1)] * s.level : 0.0;
	}

	void Advance(const FurWaveStep &s, double step)
	{
		// Регистр шума идёт в 128 раз чаще ноты, у Sound Unit — в 8
		const bool periodic = s.unit == 5;
		if(periodic)
			step *= (1 << ((s.unitDuty >> 4) & 3)) - 0.125;
		m_phase += step;
		if(s.unit < 4 && s.wave != FurWave::Noise)
			return;
		m_clock += step * (s.unit >= 0 ? 8.0 : 128.0);
		for(; m_clock >= 1.0; m_clock -= 1.0)
		{
			const uint32 r = m_lfsr;
			if(periodic)
			{
				static constexpr uint8 Taps[] = {0x18, 0x0C, 0x0D, 0x2D};
				uint32 bit = r & Taps[(s.unitDuty >> 4) & 3];
				bit ^= bit >> 4;
				bit ^= bit >> 2;
				m_lfsr = (r >> 1) | (((bit ^ (bit >> 1)) & 1) << 5);
				if(!(m_lfsr & 63))
					m_lfsr = 0xAAAA;
			} else if(s.unit >= 0)
				m_lfsr = (r >> 1) | (((r ^ (r >> 2) ^ (r >> 3) ^ (r >> 5)) & 1) << 31);
			else
				m_lfsr = (r >> 1) | (((r ^ (r >> 1)) & 1) << 14);
		}
	}

	double m_phase = 0.0, m_clock = 0.0, m_sync = 0.0;
	uint32 m_lfsr = 0x7FFF;
};

// Голос, у которого форма волны или нота меняются макросами, пишется в сэмпл тик
// за тиком. Петля — цикл макросов или последний тик, целое число периодов.
struct FurBakedTick
{
	FurWaveStep wave;
	double frequency = 0.0;
	int cutoff = 16383, resonance = 0, filter = 0;  // Фильтр Sound Unit: биты 2, 4, 8 — НЧ, ВЧ, полоса
	double hertz = 0.0, damping = 1.0;  // Фильтр SID: частота среза и затухание
	// Огибающая AY8930: форма (−1 — нет), частота прохода и запуск заново
	int envelope = -1;
	double envelopeHertz = 0.0;
	int envelopeRatio = 1;
	bool envelopeOnly = false, envelopeStart = false;
	// Кольцевая модуляция Sound Unit: форма и частота соседнего канала
	bool ring = false;
	FurWaveStep partner;
	double partnerFrequency = 0.0;
	// Развёртки и сброс фазы Sound Unit идут на частоте самого чипа
	bool chip = false, setFrequency = false, setCutoff = false, setVolume = false;
	double chipRate = 309000.0, timer = 0.0;
	int volume = 127;
	struct Sweep { int period = 0, bound = 0, value = 0; bool set = false; };
	std::array<Sweep, 3> sweeps{};  // Частота, громкость, срез
};

// Канал Sound Unit с развёртками (su.cpp); регистры целые, как в чипе.
struct FurUnitChannel
{
	uint32 frequency = 0, cutoff = 16380;
	int volume = 127, reference = 127;
	double low = 0.0, band = 0.0, offset = 0.0;
	std::array<FurBakedTick::Sweep, 3> sweeps{};
	std::array<int, 3> wait{};

	void Start(const FurBakedTick &tick, bool registers)
	{
		if(registers && tick.setFrequency)
			frequency = static_cast<uint32>(std::clamp(std::lround(tick.frequency * 4194304.0 / tick.chipRate), 0l, 65535l));
		if(registers && tick.setCutoff)
			cutoff = static_cast<uint32>(std::clamp(tick.cutoff, 0, 65535));
		if(registers && tick.setVolume)
			volume = reference = tick.volume;
		for(size_t i = 0; registers && i < sweeps.size(); i++)
		{
			if(tick.sweeps[i].set)
				sweeps[i] = tick.sweeps[i];
		}
	}

	double Step(const FurBakedTick &tick, FurWaveOscillator &own, FurWaveOscillator &other, double scale)
	{
		double value = own.ChipStep(tick.wave, frequency / 4194304.0 * scale, tick.timer / scale);
		if(tick.ring)
			value *= (tick.partner.unit >= 0 ? other.ChipStep(tick.partner, tick.partnerFrequency / tick.chipRate, 0.0) : 63.5) / 128.0;
		value *= static_cast<double>(volume) / std::max(reference, 1);
		if(tick.filter & 14)
		{
			const double f = cutoff / 65536.0;
			low = std::clamp(low + f * band, -4096.0, 4096.0);
			const double high = value - low - (256 - tick.resonance) / 256.0 * band;
			band = std::clamp(band + f * high, -4096.0, 4096.0);
			value = ((tick.filter & 2) ? low : 0.0) + ((tick.filter & 4) ? high : 0.0) + ((tick.filter & 8) ? band : 0.0);
		}
		Sweep();
		return value;
	}

private:
	void Sweep()
	{
		const auto due = [this](size_t i)
		{
			if(!sweeps[i].value || --wait[i] > 0)
				return false;
			wait[i] = sweeps[i].period;
			return true;
		};
		if(due(1))
		{
			auto &sweep = sweeps[1];
			const int amount = sweep.value & 31;
			const bool loop = (sweep.value & 64) != 0, alternate = (sweep.value & 128) != 0, up = (sweep.value & 32) != 0;
			volume += up ? amount : -amount;
			if(up && !loop && volume > sweep.bound)
				volume = sweep.bound;
			if(volume > 127 || volume < 0)
			{
				if(!loop)
					volume = up ? 127 : 0;
				else if(alternate)
				{
					sweep.value ^= 32;
					volume = up ? 255 - volume : -volume;
				} else
					volume &= 127;
			}
			if(!up && !loop && volume < sweep.bound)
				volume = sweep.bound;
			volume = std::clamp(volume, 0, 127);
		}
		if(due(0))
		{
			const uint32 amount = sweeps[0].value & 127, bound = sweeps[0].bound;
			if(sweeps[0].value & 128)
			{
				frequency = frequency > 0xFFFF - amount ? 0xFFFF : std::min((frequency * (128 + amount)) >> 7, uint32(0xFFFF));
				if((frequency >> 8) > bound)
					frequency = bound << 8;
			} else
			{
				frequency = frequency < amount ? 0 : (frequency * (255 - amount)) >> 8;
				if((frequency >> 8) < bound)
					frequency = bound << 8;
			}
		}
		if(due(2))
		{
			const uint32 amount = sweeps[2].value & 127, bound = sweeps[2].bound;
			if(sweeps[2].value & 128)
			{
				cutoff = cutoff > 0xFFFF - amount ? 0xFFFF : cutoff + amount;
				if((cutoff >> 8) > bound)
					cutoff = bound << 8;
			} else
			{
				cutoff = cutoff < amount ? 0 : ((2048 - amount) * cutoff) >> 11;
				if((cutoff >> 8) < bound)
					cutoff = bound << 8;
			}
		}
	}
};

// Фильтр Sound Unit (su.cpp): он идёт на частоте чипа, здесь — на вчетверо большей, чем у сэмпла.
struct FurUnitFilter
{
	static constexpr int Steps = 4;
	double low = 0.0, band = 0.0;

	double Process(double in, const FurBakedTick &tick, double rate)
	{
		const double f = tick.hertz > 0.0 ? 2.0 * std::sin(std::min(3.14159265358979 * tick.hertz / rate, 0.7)) : tick.cutoff / 65536.0 * tick.chipRate / rate, damping = tick.hertz > 0.0 ? tick.damping : (256 - tick.resonance) / 256.0;
		low += f * band;
		const double high = in - low - damping * band;
		band += f * high;
		low = std::clamp(low, -4096.0, 4096.0);
		band = std::clamp(band, -4096.0, 4096.0);
		return ((tick.filter & 2) ? low : 0.0) + ((tick.filter & 4) ? high : 0.0) + ((tick.filter & 8) ? band : 0.0);
	}
};

// Постоянная составляющая, которую дают несимметричные формы волны OPL, на выходе
// Furnace срезана.
struct FurDCFilter
{
	double offset = 0.0;
	double Process(double value)
	{
		offset += (value - offset) / 512.0;
		return value - offset;
	}
};

// Удар режима ритма OPL: 0 — малый, 1 — том, 2 — тарелка, 3 — хай-хэт. regs —
// регистры оператора 0x20, 0x40, 0x60, 0x80, 0xE0; mult — множители хай-хэта и тарелки.
// Уровень вдвое ниже шкалы YMF262: громкие удары в неё не помещаются.
template <typename TChip>
std::vector<int16> RenderOPLDrum(uint8 drum, const std::array<uint8, 5> &regs, uint16 eighth, uint16 ninth, const std::array<uint8, 2> &mult, double gain)
{
	static constexpr uint8 Slot[] = {0x14, 0x12, 0x15, 0x11}, Base[] = {0x20, 0x40, 0x60, 0x80, 0xE0};
	constexpr size_t Rate = 49716;
	ymfm::ymfm_interface host;
	auto core = std::make_unique<TChip>(host);
	core->reset();
	const auto write = [&core](uint8 reg, uint8 value) { core->write_address(reg); core->write_data(value); };
	write(0x01, 0x20);
	// Формы волны 4–7 — только в своём режиме OPL3.
	if constexpr(std::is_same_v<TChip, ymfm::ymf262>)
	{
		core->write_address_hi(0x05);
		core->write_data(0x01);
	}
	write(0x20 + Slot[3], mult[0]);
	write(0x20 + Slot[2], mult[1]);
	for(size_t i = 0; i < 5; i++)
		write(Base[i] + Slot[drum], regs[i]);
	for(uint8 channel = 7; channel < 9; channel++)
	{
		const uint16 frequency = channel == 7 ? eighth : ninth;
		write(0xA0 + channel, frequency & 0xFF);
		write(0xB0 + channel, (frequency >> 8) & 0x1F);
		write(0xC0 + channel, 0x30);
	}
	typename TChip::output_data out;
	write(0xBD, 0x20);
	core->generate(&out);
	write(0xBD, static_cast<uint8>(0x20 | (0x08 >> drum)));
	std::vector<int16> pcm;
	FurDCFilter dc;
	size_t loud = 0;
	for(size_t i = 0; i < Rate * 2 && i < loud + Rate / 20; i++)
	{
		core->generate(&out);
		pcm.push_back(mpt::saturate_round<int16>(dc.Process(out.data[0]) * gain));
		if(std::abs(pcm.back()) > 2)
			loud = i + 1;
	}
	pcm.resize(loud);
	return pcm;
}

// Бочка режима ритма: оба оператора канала 7, частота — своя на каждый тик, пока их
// хватает. Уровень — как у RenderOPLDrum.
template <typename TChip>
std::vector<int16> RenderOPLKick(const OPLPatch &patch, const std::vector<uint16> &frequencies, double tickSeconds, double gain)
{
	static constexpr uint8 Base[] = {0x20, 0x40, 0x60, 0x80, 0xE0};
	constexpr size_t Rate = 49716;
	ymfm::ymfm_interface host;
	auto core = std::make_unique<TChip>(host);
	core->reset();
	const auto write = [&core](uint8 reg, uint8 value) { core->write_address(reg); core->write_data(value); };
	write(0x01, 0x20);
	if constexpr(std::is_same_v<TChip, ymfm::ymf262>)
	{
		core->write_address_hi(0x05);
		core->write_data(0x01);
	}
	for(uint8 i = 0; i < 10; i++)
		write(static_cast<uint8>(Base[i / 2] + ((i & 1) ? 0x13 : 0x10)), patch[i]);
	const auto tune = [&](size_t tick)
	{
		write(0xA6, frequencies[tick] & 0xFF);
		write(0xB6, (frequencies[tick] >> 8) & 0x1F);
	};
	tune(0);
	write(0xC6, static_cast<uint8>(0x30 | (patch[10] & 0x0F)));
	typename TChip::output_data out;
	write(0xBD, 0x20);
	core->generate(&out);
	write(0xBD, 0x30);
	std::vector<int16> pcm;
	FurDCFilter dc;
	size_t loud = 0, tick = 0;
	for(size_t i = 0; i < Rate * 3 && i < loud + Rate / 10; i++)
	{
		if(tick + 1 < frequencies.size() && i >= (tick + 1) * tickSeconds * Rate)
			tune(++tick);
		core->generate(&out);
		pcm.push_back(mpt::saturate_round<int16>(dc.Process(out.data[0]) * gain));
		if(std::abs(pcm.back()) > 2)
			loud = i + 1;
	}
	pcm.resize(loud);
	return pcm;
}

// Огибающая AY8930: 32 ступени по 1,5 дБ; phase — сколько проходов прошло.
double FurEnvelopeLevel(int shape, double phase)
{
	const int cycle = static_cast<int>(std::min(phase, 1.0e9));
	int step = std::min(static_cast<int>((phase - cycle) * 32.0), 31);
	if(shape < 8)
		shape = (shape & 4) ? 15 : 9;
	bool up = (shape & 4) != 0;
	if(cycle > 0 && (shape & 1))
	{
		if(((shape & 2) != 0) == up)
			return 0.0;
		return 1.0;
	}
	if((shape & 2) && (cycle & 1))
		up = !up;
	if(!up)
		step = 31 - step;
	return step ? std::pow(10.0, (step - 31) * 0.075) : 0.0;
}

// Возвращает, во сколько раз сэмпл записан тише: резонанс выходит за шкалу.
double BakeFurVoice(ModSample &sample, const std::vector<FurBakedTick> &ticks, size_t loopTick, double tickSeconds)
{
	constexpr double Rate = 44100.0;
	FurUnitChannel unit;
	double chipSteps = 0.0;
	const bool singleTick = loopTick + 1 == ticks.size();  // Последний тик звучит дальше, заново регистры не пишутся
	bool looping = false;
	FurWaveOscillator oscillator, partner;
	FurUnitFilter filter;
	std::vector<float> out;
	double time = 0.0, envelopePhase = 0.0;
	const auto render = [&](size_t from, size_t to, double scale)
	{
		for(size_t t = from; t < to; t++)
		{
			time += tickSeconds;
			const auto end = static_cast<size_t>(std::lround(time * Rate));
			const double step = ticks[t].frequency * scale / Rate;
			const double partnerStep = ticks[t].partnerFrequency / Rate;
			const auto point = [&](int parts, int minCount)
			{
				if(ticks[t].ring)
					return oscillator.RenderRing(ticks[t].wave, step / parts, partner, ticks[t].partner, partnerStep / parts, 16 / parts);
				return oscillator.Render(ticks[t].wave, step / parts, minCount);
			};
			if(ticks[t].envelopeStart)
				envelopePhase = 0.0;
			if(ticks[t].chip)
				unit.Start(ticks[t], !looping || !singleTick);
			while(out.size() < end)
			{
				double value = 0.0;
				if(ticks[t].chip)
				{
					chipSteps += ticks[t].chipRate / Rate;
					const int count = std::max(static_cast<int>(chipSteps), 1);
					chipSteps -= count;
					for(int i = 0; i < count; i++)
						value += unit.Step(ticks[t], oscillator, partner, scale);
					value /= count;
					unit.offset += (value - unit.offset) / 512.0;  // Постоянная составляющая
					value -= unit.offset;
				} else if(ticks[t].envelope >= 0)
				{
					for(int i = 0; i < 8; i++)
					{
						const double tone = oscillator.Render(ticks[t].wave, step / 8.0, 1) / 128.0 + 0.5;
						value += (ticks[t].envelopeOnly ? 1.0 : tone) * FurEnvelopeLevel(ticks[t].envelope, envelopePhase) * 16.0;
						envelopePhase += ticks[t].envelopeHertz * scale / Rate / 8.0;
					}
					value -= ticks[t].envelopeOnly ? 32.0 : 16.0;
				} else if(ticks[t].filter & 14)
				{
					for(int i = 0; i < FurUnitFilter::Steps; i++)
						value += filter.Process(point(FurUnitFilter::Steps, 1), ticks[t], Rate * FurUnitFilter::Steps);
					value /= FurUnitFilter::Steps;
				} else
				{
					value = point(1, 4);
				}
				out.push_back(static_cast<float>(value * 256.0));
			}
		}
	};
	render(0, loopTick, 1.0);
	const bool sweeping = std::any_of(unit.sweeps.begin(), unit.sweeps.end(), [](const auto &sweep) { return sweep.value != 0; });
	const double LoopSeconds = sweeping ? 3.0 : 1.0;
	const auto tickHertz = [&](size_t t)
	{
		const auto &tick = ticks[t];
		if(!tick.chip)
			return tick.frequency;
		return tick.timer > 0.0 ? tick.chipRate / tick.timer : (singleTick && loopTick > 0) ? unit.frequency / 4194304.0 * tick.chipRate : tick.frequency;
	};
	auto loopStart = static_cast<SmpLength>(out.size());
	double periods = 0.0;
	for(size_t t = loopTick; t < ticks.size(); t++)
		periods += tickHertz(t) * tickSeconds;
	const double seconds = (ticks.size() - loopTick) * tickSeconds;
	const int maxPasses = std::max(static_cast<int>(std::ceil(LoopSeconds / seconds)), 1);
	const int ratio = ticks.back().envelope >= 0 ? std::max(ticks.back().envelopeRatio, 1) : 1;  // Огибающая тоже должна пройти целое число раз
	int passes = maxPasses;
	double best = 1.0;
	for(int n = 1; n <= maxPasses; n++)
	{
		const double total = periods * n / ratio, error = total < 1.0 ? 1.0 : std::abs(std::round(total) / total - 1.0);
		if(error < best - 1e-6)
		{
			best = error;
			passes = n;
		}
	}
	if(std::any_of(ticks.begin() + loopTick, ticks.end(), [](const auto &tick) { return tick.wave.wave == FurWave::Noise || tick.wave.unit == 4; }))
		passes = maxPasses;
	const double total = periods * passes / ratio;
	// Время петли округлится до целых отсчётов — период подгоняется и под это
	const double exact = std::lround((time + seconds * passes) * Rate) - static_cast<double>(loopStart);
	const double scale = total >= 1.0 && exact > 0.0 ? std::round(total) / total * (seconds * passes * Rate) / exact : 1.0;
	for(int n = 0; n < passes; n++)
	{
		render(loopTick, ticks.size(), scale);
		looping = true;
	}
	if(out.size() <= loopStart)
		return 1.0;
	// Развёртка довела громкость до нуля: дальше тишина
	if(ticks.back().chip && !out.empty())
	{
		size_t loud = out.size();
		while(loud > 0 && std::abs(out[loud - 1]) < 8.0f)
			loud--;
		if(out.size() - loud > static_cast<size_t>(Rate * 0.3))
		{
			out.resize(loud + 64);
			std::fill(out.end() - 64, out.end(), 0.0f);
			loopStart = static_cast<SmpLength>(out.size() - 32);
		}
	}
	sample.uFlags.set(CHN_16BIT);
	sample.nLength = static_cast<SmpLength>(out.size());
	sample.nLoopStart = loopStart;
	sample.nLoopEnd = sample.nLength;
	sample.uFlags.set(CHN_LOOP);
	if(!sample.AllocateSample())
		return 1.0;
	double peak = 1.0;
	for(const float value : out)
		peak = std::max(peak, std::abs(value) / 32767.0);
	std::transform(out.begin(), out.end(), sample.sample16(), [peak](float value) { return static_cast<int16>(std::clamp(std::lround(value / peak), -32768l, 32767l)); });
	return peak;
}

// Нота SID3: её целиком играет сам голос чипа.
double BakeFurSID3(ModSample &sample, const FurSID3::Note &note)
{
	FurSID3::Voice voice(note);
	auto out = voice.Render();
	// Громкость канала трекер поставит сам
	for(float &value : out)
		value /= voice.Level();
	if(out.empty())
		return 1.0;
	sample.uFlags.set(CHN_16BIT);
	// Что ещё звучит, держится петлёй в целое число периодов
	size_t loop = 0;
	if(!voice.Silent() && note.sample.empty())
	{
		const double period = FurSID3::OutputRate / std::max(voice.Hertz(), 1.0);
		loop = static_cast<size_t>(std::lround(std::max(std::round(FurSID3::OutputRate * 0.3 / period), 1.0) * period));
	}
	if(!loop || loop >= out.size())
	{
		out.insert(out.end(), 64, 0.0f);
		loop = 32;
	}
	// Каналу с перевёрнутой стороной нужен стереосэмпл
	const int inversion = voice.Inversion();
	const bool stereo = inversion == 1 || inversion == 2;
	sample.uFlags.set(CHN_STEREO, stereo);
	sample.nLength = static_cast<SmpLength>(out.size());
	sample.nLoopStart = static_cast<SmpLength>(out.size() - loop);
	sample.nLoopEnd = sample.nLength;
	sample.uFlags.set(CHN_LOOP);
	if(!sample.AllocateSample())
		return 1.0;
	double peak = 1.0;
	for(const float value : out)
		peak = std::max(peak, std::abs(value) / 32767.0);
	auto *target = sample.sample16();
	for(const float value : out)
	{
		const auto level = static_cast<int16>(std::clamp(std::lround(value / peak), -32767l, 32767l));
		*target++ = static_cast<int16>((inversion & 2) ? -level : level);
		if(stereo)
			*target++ = static_cast<int16>((inversion & 1) ? -level : level);
	}
	return peak;
}

// Макрос арпеджио огибающей высоты: шаг огибающей — полтона пополам, размах
// 16 полутонов в обе стороны. Постоянный сдвиг уходит в карту нот, а что не
// уместилось и после него — сворачивается на октаву. Выше ноты 120 карта в IT не
// хранится, поэтому у сэмпла, который принадлежит только этому инструменту (own),
// сдвиг берёт на себя его частота.
void SetFurArpeggio(ModInstrument &ins, const FurInstrument &fur, ModSample *own = nullptr)
{
	const auto &arp = fur.arpeggio;
	if(arp.values.empty() || std::all_of(arp.values.begin(), arp.values.end(), [](int32 v) { return v == 0; }))
		return;
	const int first = arp.values.front();
	if((first < 0) != ((first & 0x40000000) != 0))
	{
		if(const int note = ConvertNote(first ^ 0x40000000); ModCommand::IsNote(static_cast<ModCommand::NOTE>(note)))
			ins.NoteMap.fill(static_cast<uint8>(note));
		return;
	}
	const auto [lowest, highest] = std::minmax_element(arp.values.begin(), arp.values.end());
	int shift = 0;
	if(*lowest == *highest)
		shift = *lowest;
	else if(*lowest < -16 || *highest > 16)
		shift = (*lowest + *highest) / 2;
	if(shift && own)
	{
		own->nC5Speed = mpt::saturate_round<uint32>(own->nC5Speed * std::pow(2.0, shift / 12.0));
	} else if(shift)
	{
		for(auto &note : ins.NoteMap)
			note = static_cast<uint8>(std::clamp<int>(note + shift, NOTE_MIN, NOTE_MIN + 119));
	}
	if(*lowest == *highest)
		return;
	auto &env = ins.PitchEnv;
	env.clear();
	const uint32 speed = std::max<uint32>(1, arp.speed);
	const size_t count = std::min<size_t>(arp.values.size(), MAX_ENVPOINTS / 2 - 1);
	if(arp.delay)
		env.push_back(0, ENVELOPE_MID);
	for(size_t i = 0; i < count; i++)
	{
		int value = arp.values[i] - shift;
		while(value > 16) value -= 12;
		while(value < -16) value += 12;
		const auto tick = static_cast<uint16>(arp.delay + i * speed);
		if(i == arp.loop)
			env.nLoopStart = static_cast<uint8>(env.size());
		env.push_back(tick, static_cast<uint8>(ENVELOPE_MID + value * 2));
		if(speed > 1)
			env.push_back(static_cast<uint16>(tick + speed - 1), static_cast<uint8>(ENVELOPE_MID + value * 2));
	}
	env.dwFlags.set(ENV_ENABLED);
	if(arp.loop < count)
	{
		env.nLoopEnd = env.LastPoint();
		env.dwFlags.set(ENV_LOOP);
	}
}

// Огибающая самого чипа: громкость на каждый тик до выдержки и спад после отпускания.
void SetFurHardwareEnvelope(ModInstrument &ins, const FurInstrument &fur)
{
	std::vector<double> body, tail;
	const double tick = fur.tickSeconds;
	constexpr size_t MaxBody = 170, MaxTail = 60;
	switch(fur.envelope)
	{
	case FurInstrument::Envelope::GameBoy:
	{
		const int from = fur.attack;
		const int peak = fur.slope > 0 ? 15 : from;
		if(!peak)
			return;
		for(size_t t = 0; t < 1024; t++)
		{
			const int moved = fur.decay ? static_cast<int>(t * tick * 64.0 / fur.decay) : 0;
			const int level = std::clamp(from + fur.slope * moved, 0, 15);
			body.push_back(static_cast<double>(level) / peak);
			if(!fur.decay || level == (fur.slope > 0 ? 15 : 0))
				break;
		}
		tail = {0.0};
		break;
	}
	case FurInstrument::Envelope::SNES:
	{
		static constexpr uint16 Periods[] = {0, 2048, 1536, 1280, 1024, 768, 640, 512, 384, 320, 256, 192, 160, 128, 96, 80, 64, 48, 40, 32, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2, 1};
		const auto drop = [](int e) { return e - ((e - 1) >> 8) - 1; };
		const int hold = fur.sustainMode ? fur.slope : fur.release, floor = (fur.sustain + 1) * 256;
		int e = 0, phase = 0, wait = 0;
		const auto samples = static_cast<int>(tick * 32000.0);
		for(size_t t = 0; t < 2048; t++)
		{
			body.push_back(e / 2047.0);
			for(int i = 0; i < samples; i++)
			{
				const int period = Periods[phase == 0 ? fur.attack * 2 + 1 : phase == 1 ? fur.decay * 2 + 16 : hold];
				if(!period || ++wait < period)
					continue;
				wait = 0;
				if(phase == 0)
				{
					e = std::min(e + (fur.attack == 15 ? 1024 : 32), 2047);
					phase = e >= 2016 ? 1 : 0;
				} else
					e = std::max(drop(e), 0);
				if(phase == 1 && e <= floor)
					phase = 2;
			}
			if(phase && (e <= 0 || (phase == 2 && !Periods[hold])))
			{
				body.push_back(e / 2047.0);
				break;
			}
		}
		if(body.size() > 1)
			body.erase(body.begin());  // Нота Furnace тоже начинается с первого шага
		if(fur.sustainMode && !fur.release)
		{
			tail = {1.0};  // Нулевая скорость: звук держится и после отпускания
			break;
		}
		if(fur.sustainMode)
		{
			// Первый вид отпускания — ровный спад, остальные всё медленнее. Идёт он
			// с того уровня, до которого нота обычно успевает упасть
			wait = 0;
			const double from = std::max(body[std::min<size_t>(body.size() - 1, (std::max_element(body.begin(), body.end()) - body.begin()) + static_cast<size_t>(0.25 / tick))], 32.0 / 2047.0);
			for(e = mpt::saturate_round<int>(from * 2047.0); e > 4 && tail.size() < 2048;)
			{
				for(wait += samples; wait >= Periods[fur.release]; wait -= Periods[fur.release])
					e = fur.sustainMode == 1 ? e - 32 : drop(e);
				tail.push_back(std::max(e, 0) / 2047.0 / from);
			}
		}
		tail.push_back(0.0);
		break;
	}
	case FurInstrument::Envelope::SID3:
	{
		// Сама нота со всеми стадиями записана в сэмпл, остаётся отпускание
		body = {1.0};
		const double from = (fur.sid3.s ? fur.sid3.s : 255) / 255.0, full = FurSID3::FallSeconds(fur.sid3.r);
		for(size_t t = 1; t < 4096; t++)
		{
			tail.push_back(std::max(FurSID3::Level(std::max(from - t * tick / full, 0.0)) / FurSID3::Level(from), 0.0));
			if(tail.back() <= 0.0)
				break;
		}
		break;
	}
	case FurInstrument::Envelope::SID:
	{
		static constexpr double Attack[] = {0.002, 0.008, 0.016, 0.024, 0.038, 0.056, 0.068, 0.08, 0.1, 0.25, 0.5, 0.8, 1.0, 3.0, 5.0, 8.0};
		const double attack = Attack[fur.attack & 15], sustain = fur.sustain / 15.0;
		// Спад втрое дольше атаки и идёт ступенями скорости: 255, 93, 54, 26, 14, 6
		const auto fall = [](double level, double seconds, double full)
		{
			double steps = seconds / (full / 255.0);
			while(steps > 0.0 && level > 0.0)
			{
				const double v = level * 255.0, slow = v > 93 ? 1 : v > 54 ? 2 : v > 26 ? 4 : v > 14 ? 8 : v > 6 ? 16 : 30;
				const double next = v > 93 ? 93 : v > 54 ? 54 : v > 26 ? 26 : v > 14 ? 14 : v > 6 ? 6 : 0;
				const double need = (v - next) * slow;
				if(need > steps)
					return level - steps / slow / 255.0;
				steps -= need;
				level = next / 255.0;
			}
			return std::max(level, 0.0);
		};
		double level = 0.0;
		for(size_t t = 0; t < 4096; t++)
		{
			const double at = (t + 0.5) * tick;
			if(at < attack)
				level = at / attack;
			else
				level = std::max(fall(1.0, at - attack, Attack[fur.decay & 15] * 3.0), sustain);
			body.push_back(level);
			if(at >= attack && level <= sustain + 1e-6)
				break;
		}
		const double release = Attack[fur.release & 15] * 3.0;
		for(size_t t = 1; t < 4096; t++)
		{
			tail.push_back(fall(1.0, t * tick, release));
			if(tail.back() <= 0.0)
				break;
		}
		break;
	}
	default:
		return;
	}
	// У SNES, SID2 и SID3 макрос громкости идёт поверх огибающей
	const bool snes = fur.envelope == FurInstrument::Envelope::SNES;
	const std::vector<int32> volume = (snes && fur.volumeADSR) ? FurADSRSteps({fur.adsr.begin(), fur.adsr.end()}) : std::vector<int32>(fur.volume.begin(), fur.volume.end());
	if((snes || fur.envelope == FurInstrument::Envelope::SID) && !volume.empty())
	{
		const int32 top = snes ? 127 : 15;
		const size_t step = std::max<size_t>(1, fur.volumeStep), count = volume.size(), loop = fur.volumeADSR ? count : std::min<size_t>(fur.volumeLoop, count);
		const auto level = [&](size_t t)
		{
			size_t i = t < fur.volumeDelay ? 0 : (t - fur.volumeDelay) / step;
			if(i >= count)
				i = loop < count ? loop + (i - loop) % (count - loop) : count - 1;
			return std::clamp<int32>(volume[i], 0, top) / static_cast<double>(top);
		};
		body.resize(std::max(body.size(), std::min<size_t>(fur.volumeDelay + count * step, MaxBody)), body.back());
		for(size_t t = 0; t < body.size(); t++)
			body[t] *= level(t);
	}
	auto &env = ins.VolEnv;
	env.clear();
	env.dwFlags.set(ENV_ENABLED);
	size_t at = 0;
	const auto add = [&](const std::vector<double> &levels, size_t limit)
	{
		// Прямые куски — двумя точками; длинные кривые прореживаются
		const size_t stride = std::max<size_t>(1, (levels.size() + limit - 2) / (limit - 1));
		for(size_t i = 0; i < levels.size(); i += stride)
			env.push_back(static_cast<uint16>(std::min<size_t>(at + i, 60000)), static_cast<uint8>(std::clamp<long>(std::lround(levels[i] * 64.0), 0, 64)));
		if((levels.size() - 1) % stride)
			env.push_back(static_cast<uint16>(std::min<size_t>(at + levels.size() - 1, 60000)), static_cast<uint8>(std::clamp<long>(std::lround(levels.back() * 64.0), 0, 64)));
		at += levels.size();
	};
	add(body, MaxBody);
	env.nSustainStart = env.nSustainEnd = env.LastPoint();
	env.dwFlags.set(ENV_SUSTAIN);
	// Плеер смотрит на тик вперёд: уровень в момент отпускания берёт за точкой
	// удержания, а первый тик после него — перед точкой отпускания
	const auto put = [&](uint8 value) { env.push_back(static_cast<uint16>(std::min<size_t>(at++, 60000)), value); };
	put(env.back().value);
	put(64);
	put(64);
	env.nReleaseNode = static_cast<uint8>(env.LastPoint());
	add(tail, MaxTail);
}

// Инструмент, у которого макрос громкости идёт не по шкале чипа: у общего
// сэмплерного — от 0 до 64, у QSound и ES5506 — по шкале их регистров.
FurInstrument FurMacroOnChip(const FurInstrument &fur, const FurPcmVoice &voice)
{
	FurInstrument result = fur;
	const int top = (fur.type == 4 && voice.sampleScale) ? 64 : (fur.type == voice.ownType) ? voice.ownScale : 0;
	if(!top || voice.maxVolume == top)
		return result;
	const auto scale = [&](auto value) { return (std::clamp<int32>(value, 0, top) * voice.maxVolume + top / 2) / top; };
	for(auto &value : result.volume)
		value = static_cast<std::remove_reference_t<decltype(value)>>(scale(value));
	result.adsr[0] = scale(fur.adsr[0]);
	result.adsr[1] = scale(fur.adsr[1]);
	return result;
}

// `dacScale` включает логарифмический закон ЦАПа: там макрос громкости идёт по
// шкале 0-64, а сам ЦАП работает в 0-127, и Furnace переводит одну в другую
// прибавлением 63 (`genesis.cpp`: `if (chan[i].dacMode && inVol>0) inVol+=63;`).
// То есть значение 64 это полная громкость, а не половина, и дальше работает та
// же логарифмическая таблица с шагом 0,75 дБ, что и у громкости ноты.
// steppedFM — голос FM, у которого громкость и огибающая вычитаются по отдельности
// (IsFMSumVolume и операторы канала 3): значения стоят ступенями, без наклонов.
void SetFurEnvelope(ModInstrument &ins, const FurInstrument &fur, int maxVolume, bool dacScale = false, bool steppedFM = false, double dbStep = 0.0, ModSample *extSample = nullptr)
{
	if(fur.envelope == FurInstrument::Envelope::GameBoy || fur.envelope == FurInstrument::Envelope::SID || fur.envelope == FurInstrument::Envelope::SID3 || fur.envelope == FurInstrument::Envelope::SNES)
	{
		SetFurHardwareEnvelope(ins, fur);
		return;
	}
	if(fur.volumeADSR)
	{
		// ADSR Furnace: позиция 0-255 идёт от нижнего значения к верхнему, за тик
		// она прибавляет или отнимает скорость фазы, уровень спада — в ней же. Новые версии Furnace считают позицию в
		// 1/256 значения, но эталоны и файлы сделаны в 0.6.7, где это не так:
		// по поканальному экспорту athletic rrt атака AR=255 до 160 занимает
		// один тик, а отпускание RR=111 от 160 — два, а не 160 и 370 тиков.
		// Нулевая скорость держит фазу на месте. Макрос шагает раз в `speed`
		// тиков, первый шаг — после задержки.
		const auto [low, high, attack, hold, decay, sustainLevel, sustainTime, sustainRate, release] = fur.adsr;
		const auto scale = [&, lowest = low, highest = high](int32 position) -> uint8
		{
			const int32 v = lowest + (highest - lowest) * std::clamp<int32>(position, 0, 255) / 255;
			if(dacScale)
			{
				const int level = std::clamp<int32>(v, 0, 64);
				const double amplitude = level > 0 ? std::pow(10.0, (level - 64) * 0.75 / 20.0) : 0.0;
				return static_cast<uint8>(std::clamp<int>(mpt::saturate_round<int>(64.0 * amplitude), 0, 64));
			}
			if(dbStep > 0.0)
				return FurPcmVoice{maxVolume, dbStep}.Level(v);
			return static_cast<uint8>(std::clamp<int32>(v, 0, maxVolume) * 64 / maxVolume);
		};
		const int32 bottom = 0, top = 255, sus = std::clamp<int32>(sustainLevel, 0, 255);
		const auto steps = [](int32 distance, int32 rate) -> int64 { return rate > 0 ? (std::abs(distance) + rate - 1) / rate : -1; };
		const int64 step = std::max<uint8>(1, fur.volumeStep);
		auto &env = ins.VolEnv;
		env.dwFlags.set(ENV_ENABLED);
		int64 tick = fur.volumeDelay;
		if(tick)
			env.push_back(0, scale(bottom));
		env.push_back(static_cast<uint16>(tick), scale(bottom));
		const auto add = [&](int64 count, int32 value)
		{
			tick += count * step;
			env.push_back(static_cast<uint16>(std::min<int64>(tick, 60000)), scale(value));
		};
		// Отпускание у Furnace начинается с того места, где фаза застала `===`,
		// даже посреди медленного спада. Обычная огибающая OpenMPT после `===`
		// шла бы дальше по спаду (в athletic rrt DR=1 — это 180 тиков) и до
		// отпускания не доходила. Поэтому отпускание — отдельный хвост с точкой
		// release node: по `===` огибающая прыгает туда, а значения хвоста
		// берутся от уровня в момент прыжка. Длительность хвоста считается от
		// вершины; у Furnace от меньшего уровня отпускание чуть короче.
		const auto finish = [&]()
		{
			env.nSustainStart = env.nSustainEnd = env.LastPoint();
			env.dwFlags.set(ENV_SUSTAIN);
			const int32 from = scale(top) >= scale(bottom) ? top : bottom;
			if(scale(from) == 0)
				return;
			tick++;
			env.push_back(static_cast<uint16>(std::min<int64>(tick, 60000)), scale(from));
			env.nReleaseNode = static_cast<uint8>(env.LastPoint());
			const int64 r = steps(from - bottom, release);
			add(r > 0 ? r : 1, r >= 0 ? bottom : from);
		};
		const int64 a = steps(top - bottom, attack);
		if(a < 0)
		{
			finish();
			return;
		}
		add(a, top);
		if(hold > 0)
			add(hold, top);
		const int64 d = steps(top - sus, decay);
		if(d < 0)
		{
			finish();
			return;
		}
		add(d, sus);
		if(sustainTime > 0)
			add(sustainTime, sus);
		const int64 sr = steps(sus - bottom, sustainRate);
		if(sr < 0)
		{
			finish();
			return;
		}
		add(sr, bottom);
		finish();
		return;
	}
	if(fur.volume.empty())
		return;
	auto &env = ins.VolEnv;
	env.dwFlags.set(ENV_ENABLED);
	const auto levelAt = [&](int32 step) -> uint8
	{
		uint8 value;
		if(dacScale)
		{
			const int level = std::clamp<int32>(step, 0, 64);
			const double amplitude = level > 0 ? std::pow(10.0, (level - 64) * 0.75 / 20.0) : 0.0;
			value = static_cast<uint8>(std::clamp<int>(mpt::saturate_round<int>(64.0 * amplitude), 0, 64));
		} else if(dbStep > 0.0)
		{
			value = FurPcmVoice{maxVolume, dbStep}.Level(step);
		} else
		{
			value = static_cast<uint8>((std::clamp<int32>(step, 0, maxVolume) * 64 + (steppedFM ? maxVolume / 2 : 0)) / maxVolume);
		}
		return value;
	};
	const size_t size = fur.volume.size();
	// Keep both sides of each level change, plus the loop and release anchors.
	// This preserves exact holds when repeated levels would otherwise use up the envelope.
	if(steppedFM && size * (fur.volumeStep > 1 ? 2 : 1) + (fur.volumeDelay != 0) > MAX_ENVPOINTS)
	{
		InstrumentEnvelope compact;
		const bool release = fur.volumeRelease < size, loop = fur.volumeLoop < size;
		const size_t start = release ? std::min(fur.volumeLoop, fur.volumeRelease) : fur.volumeLoop;
		size_t first = 0, last = 0;
		const auto add = [&](size_t tick, uint8 value)
		{
			if(compact.empty() || compact.back().tick != tick)
				compact.push_back(static_cast<uint16>(tick), value);
		};
		if(fur.volumeDelay)
		{
			add(0, 64);
			add(fur.volumeDelay - 1, 64);
		}
		for(size_t i = 0; i < size; i++)
		{
			const uint8 value = levelAt(fur.volume[i]);
			const size_t tick = fur.volumeDelay + i * fur.volumeStep;
			if(i == 0 || i == start || value != levelAt(fur.volume[i - 1]))
				add(tick, value);
			if(i == start)
				first = compact.size() - 1;
			if((release && i == fur.volumeRelease) || i + 1 == size || value != levelAt(fur.volume[i + 1]))
			{
				const bool hold = i + 1 < size || loop;
				add(tick + (hold ? fur.volumeStep - 1 : 0), value);
			}
			if(release && i == fur.volumeRelease)
				last = compact.size() - 1;
		}
		if(compact.size() <= MAX_ENVPOINTS)
		{
			env.assign(compact.begin(), compact.end());
			if(release)
			{
				env.nSustainStart = static_cast<uint8>(first);
				env.nSustainEnd = static_cast<uint8>(last);
				env.dwFlags.set(ENV_SUSTAIN);
			} else if(loop)
			{
				env.nLoopStart = static_cast<uint8>(first);
				env.nLoopEnd = env.LastPoint();
				env.dwFlags.set(ENV_LOOP);
			} else
			{
				env.nSustainStart = env.nSustainEnd = env.LastPoint();
				env.dwFlags.set(ENV_SUSTAIN);
			}
			return;
		}
		if(extSample && size <= uint8_max)
		{
			// Keep the original steps when even the compact envelope exceeds its point limit.
			auto macros = extSample->fmMacroSet ? std::make_shared<FMMacroSet>(*extSample->fmMacroSet) : std::make_shared<FMMacroSet>();
			FMMacro &macro = macros->macros.emplace_back();
			macro.target = FMMacro::Volume;
			macro.values = fur.volume;
			macro.loop = mpt::saturate_cast<uint8>(fur.volumeLoop);
			macro.release = mpt::saturate_cast<uint8>(fur.volumeRelease);
			macro.delay = fur.volumeDelay;
			macro.speed = fur.volumeStep;
			macro.instantRelease = fur.volumeInstantRelease;
			extSample->fmMacroSet = std::move(macros);
			env = {};
			return;
		}
	}
	const bool insertHolds = steppedFM && fur.volumeStep > 1 && size * 2 + (fur.volumeDelay != 0) <= MAX_ENVPOINTS;
	const size_t count = std::min<size_t>(size, MAX_ENVPOINTS - (fur.volumeDelay != 0));
	std::array<uint8, MAX_ENVPOINTS> pointAtStep{};
	if(fur.volumeDelay)
		env.push_back(0, 64);
	for(size_t i = 0; i < count; i++)
	{
		const uint8 value = levelAt(fur.volume[i]);
		const auto tick = static_cast<uint16>(fur.volumeDelay + i * fur.volumeStep);
		pointAtStep[i] = static_cast<uint8>(env.size());
		env.push_back(tick, value);
		if(insertHolds && (i + 1 < count || fur.volumeLoop < count))
			env.push_back(tick + fur.volumeStep - 1, value);
	}
	if(fur.volumeRelease < count)
	{
		env.nSustainStart = pointAtStep[std::min(fur.volumeLoop, fur.volumeRelease)];
		env.nSustainEnd = pointAtStep[fur.volumeRelease] + (insertHolds && (fur.volumeRelease + 1 < count || fur.volumeLoop < count) ? 1 : 0);
		env.dwFlags.set(ENV_SUSTAIN);
	} else if(fur.volumeLoop < count)
	{
		env.nLoopStart = pointAtStep[fur.volumeLoop];
		env.nLoopEnd = env.LastPoint();
		env.dwFlags.set(ENV_LOOP);
	} else
	{
		// Макрос без петли и без release в Furnace не кончается: он доходит до
		// последнего значения и держит его, пока нота звучит. Огибающая OpenMPT
		// ведёт себя иначе — дойдя до конца, она по правилам IT включает Fade
		// Out, и нота плавно гаснет за пару секунд. На `life will go on` это и
		// давало «паузы»: у инструмента 19 макрос это одно значение 118, нота
		// уходила на −50 дБ за две секунды, хотя Furnace держал уровень до
		// следующей ноты. Поэтому на последнюю точку ставится sustain: пока
		// нота держится, уровень стоит, а на `===` sustain отпускается,
		// огибающая доходит до конца и нота гаснет, как и положено.
		env.nSustainStart = env.nSustainEnd = env.LastPoint();
		env.dwFlags.set(ENV_SUSTAIN);
	}
}

// Сэмпл, разобранный из файла, но ещё не положенный в модуль. Данные остаются
// в исходном файле (или в буфере песни, если их пришлось пересчитать), а в
// ModSample переносятся при построении модуля.
struct FurSample
{
	std::string name;
	uint32 length = 0, rate = 0, fixedRate = 0;  // fixedRate — для старого режима ЦАПа, без ноты
	int32 loopStart = -1, loopEnd = -1;
	uint8 loopMode = 1;  // 0 — вперёд, 1 — без петли, 2 — туда-обратно
	bool is16Bit = false;
	FileReader data;
	std::vector<int16> decoded;  // Распакованный ADPCM
};

// Величина отсчёта C219: шаг растёт от участка к участку.
constexpr int C219Level(int code)
{
	constexpr std::array<std::pair<int, int>, 6> Parts = {{{16, 32}, {24, 64}, {48, 128}, {100, 256}, {128, 512}, {0, 0}}};
	int value = 0, from = 0;
	for(const auto &[end, step] : Parts)
	{
		if(code <= end)
			return value + (code - from) * step;
		value += (end - from) * step;
		from = end;
	}
	return value;
}
static_assert(C219Level(16) == 512 && C219Level(32) == 2048 && C219Level(64) == 8192 && C219Level(100) == 17408 && C219Level(127) == 31232);

// Сжатые форматы сэмплов (DivSampleDepth). Незнакомый формат даёт тишину той же
// длины: песню из-за одного сэмпла не отвергаем.
bool DecodeFurSample(FileReader &data, uint8 depth, FurSample &out)
{
	if(out.length > MaxFurBytes / 2)
		return false;
	auto &pcm = out.decoded;
	pcm.assign(out.length, 0);
	const auto clamp16 = [](int v) { return std::clamp(v, -32768, 32767); };
	const auto nibbles = [&](auto step)
	{
		uint8 byte = 0;
		for(size_t i = 0; i < pcm.size(); i++)
		{
			if(!(i & 1))
				byte = data.ReadUint8();
			pcm[i] = static_cast<int16>(step(static_cast<uint8>((i & 1) ? (byte & 15) : (byte >> 4))));
		}
	};
	static constexpr int16 OkiSteps[49] = {16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157,
		173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552};
	int value = 0;
	switch(depth)
	{
	case 0:  // Один бит
		for(size_t i = 0; i < pcm.size(); i += 8)
		{
			const uint8 bits = data.ReadUint8();
			for(size_t b = 0; b < 8 && i + b < pcm.size(); b++)
				pcm[i + b] = (bits & (1 << b)) ? 0x7FFF : -0x7FFF;
		}
		break;
	case 1:  // DPCM NES
		value = 64;
		for(size_t i = 0; i < pcm.size(); i += 8)
		{
			const uint8 bits = data.ReadUint8();
			for(size_t b = 0; b < 8 && i + b < pcm.size(); b++)
			{
				const int next = value + ((bits & (1 << b)) ? 2 : -2);
				if(next >= 0 && next <= 127)
					value = next;
				pcm[i + b] = static_cast<int16>((value - 64) * 512);
			}
		}
		break;
	case 3:  // YMZ280B
	case 6:  // ADPCM-B
	{
		static constexpr int Scale[2][8] = {{230, 230, 230, 230, 307, 409, 512, 614}, {57, 57, 57, 57, 77, 102, 128, 153}};
		int size = 127;
		nibbles([&](uint8 n)
		{
			const int delta = ((1 + ((n & 7) << 1)) * size) >> 3;
			value = clamp16((n & 8) ? value - delta : value + delta);
			size = std::clamp((Scale[depth == 6][n & 7] * size) >> (depth == 6 ? 6 : 8), 127, 24576);
			return value;
		});
		break;
	}
	case 4:  // QSound
	{
		static constexpr int Scale[16] = {154, 154, 128, 102, 77, 58, 58, 58, 58, 58, 58, 58, 77, 102, 128, 154};
		int size = 10;
		nibbles([&](uint8 n)
		{
			const int step = (n ^ 8) - 8;
			const int delta = ((1 + std::abs(step * 2)) * size) >> 1;
			value = clamp16(step <= 0 ? value - delta : value + delta);
			size = std::clamp((Scale[8 + step] * size) >> 6, 1, 2000);
			return value;
		});
		break;
	}
	case 5:   // ADPCM-A: 12 бит с переносом через край
	case 10:  // OKI (VOX): 12 бит с ограничением
	{
		static constexpr int8 Index[2][8] = {{-1, -1, -1, -1, 2, 5, 7, 9}, {-1, -1, -1, -1, 2, 4, 6, 8}};
		int index = 0;
		nibbles([&](uint8 n)
		{
			const int delta = ((1 + ((n & 7) << 1)) * OkiSteps[index]) >> 3;
			value += (n & 8) ? -delta : delta;
			value = depth == 5 ? ((value & 0xFFF) ^ 0x800) - 0x800 : std::clamp(value, -2048, 2047);
			index = std::clamp(index + Index[depth == 10][n & 7], 0, 48);
			return value * 16;
		});
		break;
	}
	case 9:  // BRR (SNES)
	{
		int last = 0, before = 0;
		for(size_t i = 0; i < pcm.size(); i += 16)
		{
			const uint8 header = data.ReadUint8();
			const int shift = header >> 4, filter = (header >> 2) & 3;
			std::array<uint8, 8> block{};
			data.ReadArray(block);
			for(size_t n = 0; n < 16; n++)
			{
				const int nibble = (((n & 1) ? block[n / 2] & 15 : block[n / 2] >> 4) ^ 8) - 8;
				int s = shift <= 12 ? (nibble * (1 << shift)) >> 1 : (nibble < 0 ? -2048 : 0);
				switch(filter)
				{
				case 1: s += last + ((-last) >> 4); break;
				case 2: s += last * 2 + ((-last * 3) >> 5) - before + (before >> 4); break;
				case 3: s += last * 2 + ((-last * 13) >> 6) - before + ((before * 3) >> 4); break;
				}
				s = static_cast<int16>(clamp16(s) * 2) >> 1;
				before = last;
				last = s;
				if(i + n < pcm.size())
					pcm[i + n] = static_cast<int16>(s * 2);
			}
		}
		break;
	}
	case 11:  // µ-law
		for(auto &s : pcm)
		{
			const uint8 u = data.ReadUint8() ^ 0xFF;
			const int magnitude = ((((u & 15) << 3) + 0x84) << ((u >> 4) & 7)) - 0x84;
			s = static_cast<int16>((u & 0x80) ? -magnitude : magnitude);
		}
		break;
	case 7:  // ADPCM Konami: сначала младший полубайт, сумма — восемь бит с переносом
	{
		static constexpr int8 Steps[16] = {0, 1, 2, 4, 8, 16, 32, 64, -128, -64, -32, -16, -8, -4, -2, -1};
		uint8 byte = 0;
		for(size_t i = 0; i < pcm.size(); i++)
		{
			if(!(i & 1))
				byte = data.ReadUint8();
			value = static_cast<int8>(value + Steps[(i & 1) ? (byte >> 4) : (byte & 15)]);
			pcm[i] = static_cast<int16>(value * 256);
		}
		break;
	}
	case 12:  // C219: знак и величина с шагом, растущим вдвое
		for(auto &s : pcm)
		{
			const uint8 u = data.ReadUint8();
			const int magnitude = C219Level(u & 0x7F);
			s = static_cast<int16>((u & 0x80) ? -magnitude : magnitude);
		}
		break;
	case 13:  // IMA: первый отсчёт и ступень в заголовке, сначала младший полубайт
	{
		static constexpr int8 Index[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
		static constexpr int16 Steps[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157,
			173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024,
			3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
		value = data.ReadInt16LE();
		int index = std::min<int>(data.ReadUint8(), 88);
		data.Skip(1);
		uint8 byte = 0;
		for(size_t i = 0; i < pcm.size(); i++)
		{
			if(i)
			{
				if(i & 1)
					byte = data.ReadUint8();
				const uint8 n = (i & 1) ? (byte & 15) : (byte >> 4);
				const int step = Steps[index];
				const int delta = ((n & 1) ? step >> 2 : 0) + ((n & 2) ? step >> 1 : 0) + ((n & 4) ? step : 0) + (step >> 3);
				value = clamp16((n & 8) ? value - delta : value + delta);
				index = std::clamp(index + Index[n & 7], 0, 88);
			}
			pcm[i] = static_cast<int16>(value);
		}
		break;
	}
	case 14:  // 12 бит (MultiPCM, OPL4): два отсчёта в трёх байтах
		for(size_t i = 0; i < pcm.size(); i += 2)
		{
			const uint8 high = data.ReadUint8(), low = data.ReadUint8(), second = data.ReadUint8();
			pcm[i] = static_cast<int16>((high << 8) | ((low << 4) & 0xF0));
			if(i + 1 < pcm.size())
				pcm[i + 1] = static_cast<int16>((second << 8) | (low & 0xF0));
		}
		break;
	case 15:  // Четыре бита
		nibbles([](uint8 n) { return ((n ^ 8) - 8) * 4096; });
		break;
	}
	return true;
}

bool ParseFurSample(FileReader data, bool modern, uint16 version, FurSample &out)
{
	if(!FurString(data, out.name) || !data.CanRead(modern ? 40 : 20))
		return false;
	const auto length = data.ReadUint32LE();
	auto rate = data.ReadUint32LE();
	out.fixedRate = rate;
	if(modern)
		rate = data.ReadUint32LE();
	else if(version >= 58)
		data.Skip(4);
	const uint16 oldVolume = (!modern && version < 58) ? data.ReadUint16LE() : 50, oldPitch = (!modern && version < 58) ? data.ReadUint16LE() : 5;
	const uint8 depth = data.ReadUint8(), loopMode = data.ReadUint8();
	if(modern)
		data.Skip(2);
	else
		rate = data.ReadUint16LE();
	const auto begin = data.ReadInt32LE();
	const auto end = modern ? data.ReadInt32LE() : static_cast<int32>(length);
	if(modern)
		data.Skip(16);
	if(depth != 8 && depth != 16)
	{
		out.length = length;
		out.rate = rate;
		out.loopStart = begin;
		out.loopEnd = end;
		out.loopMode = loopMode;
		out.is16Bit = true;
		return DecodeFurSample(data, depth, out);
	}
	if(!modern && version < 58)
	{
		// До версии 58 сэмпл лежал неготовым: слова, громкость и сжатие по высоте отдельно
		static constexpr double Steps[] = {1.0 / 6.0, 0.2, 0.25, 1.0 / 3.0, 0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
		if(oldPitch >= std::size(Steps) || length > MaxFurBytes / 12 || !data.CanRead(length * size_t(2)))
			return false;
		std::vector<int16> words(length);
		for(auto &word : words)
			word = data.ReadInt16LE();
		const auto count = static_cast<uint32>(length / Steps[oldPitch]);
		out.decoded.resize(count);
		for(uint32 i = 0; i < count; i++)
		{
			const int word = words[std::min(static_cast<uint32>(i * Steps[oldPitch]), length - 1)];
			out.decoded[i] = depth == 8 ? static_cast<int16>(std::clamp((word - 0x80) * oldVolume / 50.0, -128.0, 127.0) * 256.0) : static_cast<int16>(std::clamp(word * oldVolume / 50.0, -32768.0, 32767.0));
		}
		out.length = count;
		out.rate = rate;
		out.loopStart = begin;
		out.loopEnd = end;
		out.loopMode = loopMode;
		out.is16Bit = true;
		return true;
	}
	const size_t width = depth == 16 ? 2 : 1;
	if(length > MaxFurBytes / width || !data.CanRead(length * width))
		return false;
	out.length = length;
	out.rate = rate;
	out.loopStart = begin;
	out.loopEnd = end;
	out.loopMode = loopMode;
	out.is16Bit = depth == 16;
	out.data = data;
	return true;
}

void ApplyFurSample(ModSample &sample, const FurSample &fur, bool decode)
{
	sample.Initialize(MOD_TYPE_MPT);
	// Громкость канала у Furnace одинаково живёт у всех чипов, сэмплерных тоже:
	// нота без громкости наследует текущую. Без этого флага на сэмплах каждая
	// нота возвращала бы громкость к умолчанию сэмпла. На athletic rrt, где два
	// YMZ280B, из-за этого вылезло 88 лишних расхождений: флаг стоял только у
	// FM и PSG, а подстановку громкости я убрал у всех разом.
	sample.uFlags.set(SMP_NODEFAULTVOLUME);
	sample.nC5Speed = fur.rate ? fur.rate : 8363;
	sample.nLength = fur.length;
	if(fur.loopStart >= 0 && fur.loopEnd > fur.loopStart && static_cast<uint32>(fur.loopEnd) <= fur.length && fur.loopMode != 1)
	{
		sample.nLoopStart = fur.loopStart;
		sample.nLoopEnd = fur.loopEnd;
		sample.uFlags.set(CHN_LOOP);
		sample.uFlags.set(CHN_PINGPONGLOOP, fur.loopMode == 2);
	}
	if(decode && !fur.decoded.empty())
	{
		sample.uFlags.set(CHN_16BIT);
		if(sample.AllocateSample())
			std::copy(fur.decoded.begin(), fur.decoded.end(), sample.sample16());
	} else if(decode)
	{
		FileReader data = fur.data;
		SampleIO(fur.is16Bit ? SampleIO::_16bit : SampleIO::_8bit, SampleIO::mono, SampleIO::littleEndian, SampleIO::signedPCM).ReadSample(sample, data);
	}
}
} // namespace

// Песня Furnace в том виде, в каком её прочитал разборщик файла (.fur или
// DefleMask .dmf), но ещё не превращённая в модуль. Построение модуля по ней
// одно на оба формата: BuildFurSong.
struct FurSong
{
	// Сколько микросхем YM2612 / YM2151 / YM2414 в песне: каналы второй
	// микросхемы должны получить свои голоса, а не отбирать их у первой.
	std::array<int, 3> fmChips{};
	unsigned timeBase = 1;
	std::vector<uint8> speeds;
	std::vector<std::vector<uint8>> grooves;
	// Скорость арпеджио песни: столько тиков держится каждая ступень.
	uint8 arpLength = 1;
	double tickRate = 60.0;
	// Виртуальный темп: сколько тиков строки проходит за сколько тиков песни.
	uint16 virtualTempoN = 1, virtualTempoD = 1;
	ROWINDEX rows = 64;
	ORDERINDEX orders = 1;
	uint8 highlight1 = 0, highlight2 = 0;
	std::vector<FurVoice> voices;
	std::vector<std::pair<uint8, uint8>> psgLanes;
	std::vector<std::string> channelNames;
	// Номер канала YM2612 у голоса FM (0–5) и оператор расширенного канала 3
	// (0–3, -1 — обычный канал). Пусто — каналы FM идут подряд по шесть.
	std::vector<int8> fmChannel, extOp;
	std::vector<std::vector<float>> waves;  // Волновые таблицы, -1..1
	// Каналы сэмплерных чипов: шкала громкости и форма волны. Пусто — YMZ280B.
	std::vector<FurPcmVoice> pcm;
	FurPcmVoice PcmVoice(size_t c) const { return c < pcm.size() ? pcm[c] : FurPcmVoice{}; }
	// Частота сэмплов MSM6258 и MSM6295 при делителе select (-1 — исходный).
	std::array<uint32, 32> fixedClock{};
	std::array<bool, 32> fixedMSM6295{}, fixedRateSelected{};
	std::array<const FurOPNChip *, 32> opn{};  // Чип OPN с SSG по номеру в песне
	// Шестой канал YM2612 играет и сэмплы, у остальных чипов OPN он обычный.
	bool IsDAC(size_t c) const { return voices[c] == FurVoice::OPN2 && (c < fmChannel.size() ? fmChannel[c] : static_cast<int>(c % 6)) == 5 && !opn[psgLanes[c].first]; }
	uint32 FixedRate(size_t c, int select) const
	{
		const size_t slot = psgLanes[c].first;
		if(opn[slot])
			return fixedClock[slot] / 432;  // ADPCM-A
		if(fixedMSM6295[slot])
			return fixedClock[slot] / ((select < 0 ? fixedRateSelected[slot] : (select & 1) != 0) ? 165 : 132);
		if(chips[slot] == 0xe3)
			return 4000000 / (256 << (select & 3));
		static constexpr uint32 Divider[4] = {1024, 768, 512, 512};
		return fixedClock[slot] / Divider[select < 0 ? 2 : select & 3];
	}
	// AY-3-8910 по номеру чипа в песне: его частота и тип, 0 — не AY.
	std::array<bool, 32> opll{};  // YM2413 по номеру чипа
	std::array<uint8, 32> chips{};  // Микросхемы песни номерами Furnace
	bool vrc7 = false;            // Тембры ПЗУ — из VRC7
	std::array<uint8, 32> oplDrumChip{};  // Микросхема OPL в режиме ритма (oplChip) по номеру чипа
	// Эхо микросхемы (SNES): уходит в плагин, к которому подключены каналы маски.
	struct Echo
	{
		size_t chip = 0;
		uint32 mask = 0;
		uint8 delay = 0;
		int8 feedback = 0, volumeL = 127, volumeR = 127;
		std::array<int8, 8> filter{};
	};
	std::vector<Echo> echoes;
	// Эхо Sound Unit: одно на все каналы чипа
	struct UnitEcho
	{
		size_t chip = 0;
		double delayMs = 0.0, feedback = 0.0, volume = 0.0;
		bool swap = false;
	};
	std::vector<UnitEcho> unitEchoes;
	double opllDrumGain = 0.0;    // Ударные YM2413 без режима ритма: громкость сэмплов
	uint16 opllPSGGain = 0;       // Громкость SN76489 в песне с YM2413, 0 — его нет
	struct AYChip { uint32 clock = 0; bool ym = false; uint8 index = 0; double gainDb = 0.0; };
	std::array<AYChip, 32> ay{};
	// DivPlatformYM2203, YM2608 и YM2610: setFlags.
	void SetOPNClock(size_t slot, const FurOPNChip &chip, uint32 select, uint32 custom, uint32 prescale)
	{
		static constexpr uint32 Clocks2203[] = {3579545, 3546895, 4000000, 3000000, 3993600, 1500000};
		uint32 clock = chip.opn() ? Clocks2203[select < std::size(Clocks2203) ? select : 0] : select != 1 ? 8000000 : chip.rhythm() ? 7987200 : 8055943;
		if(custom)
			clock = custom;
		fixedClock[slot] = clock;
		ay[slot].clock = (chip.opn() ? clock / 2 : clock / 4) << ((chip.opn() || chip.rhythm()) ? std::min(prescale, 2u) : 0);
	}
	// Микросхема OPL голоса: 1 — OPL (YM3526), 2 — OPL2, 3 — OPL3; 0 — не OPL.
	std::vector<uint8> oplChip;
	// Громкость первой микросхемы OPL песни, 8.8 (ChipVolumeUnity — единица).
	uint16 oplGain = ChipVolumeUnity;
	uint8 extVolumeFlags = 0;
	FMDac fmDac = FMDac::YM3438;
	uint8 fmVolumeFlags = 0;  // Линейная громкость FM (FMLfoLinearVolume)
	std::array<bool, 32> noEasyNoise{}, noPhaseReset{}, noExtMacros{}, brokenPitch{};
	std::string title, author, comment;
	double tuningRatio = 1.0;
	float master = 1.0f;
	double loudness = 0.0;  // Громкость опорного чипа в файле, дБ: на неё идёт вся песня
	std::array<double, ChipKinds> chipLevel{};  // Громкость остальных чипов движка против опорного, дБ
	// Флаги совместимости в раскладке блока INFO файла .fur.
	std::array<uint8, 20> compat{};
	std::array<uint8, 28> extraCompat{};
	uint8 delayBehavior = 1;
	// Карта нот у сэмплерных инструментов задаёт и ноту, а не только сэмпл.
	bool noteMapNotes = false;
	uint8 extraSubsongs = 0;
	size_t unsupported = 0;
	std::vector<FurSample> samples;
	std::vector<FurInstrument> instruments;
	// Номер паттерна канала на позиции: [канал * orders + позиция].
	std::vector<uint8> arrangement;
	std::map<std::pair<uint16, uint16>, std::vector<FurRow>> patterns;
	// Паттерны в порядке файла: в нём их просматривает предварительный проход.
	std::vector<std::pair<uint16, uint16>> patternSequence;
	// Пересчитанные при разборе данные сэмплов, на которые смотрят FurSample::data.
	std::vector<std::vector<std::byte>> storage;
};

namespace
{
bool ReadOPMBank(FileReader file, std::vector<YM2612Preset> &bank);

// Длительности строк песни Furnace.
struct FurTiming
{
	struct Row
	{
		uint32 ticks = 0;     // Сколько тиков песни длится строка, 0 — до неё не доходит
		uint8 speed = 0;      // Скорость Furnace на этой строке
		double tickRate = 0;  // Частота тиков, Гц
	};
	std::vector<Row> rows;  // [позиция * строк + строка]
	bool speedChanges = false, rateChanges = false;
};

// Проходит песню так, как её играет Furnace (playback.cpp, nextRow и nextTick):
// с прыжками 0Bxx и 0Dxx, чередованием скоростей, виртуальным темпом (FDxx,
// FExx) и сменой частоты тиков (Cxxx, F0xx). Скорость зависит от пройденного
// пути, поэтому подряд по паттернам её считать нельзя: строки, пропущенные
// прыжком, не меняют её и не сдвигают чередование.
FurTiming WalkFurTiming(const FurSong &song)
{
	FurTiming timing;
	const size_t rows = song.rows, orders = song.orders, channels = song.voices.size();
	timing.rows.resize(rows * orders);
	std::vector<uint8> speeds = song.speeds;
	const uint8 jumpTreatment = song.extraCompat[23];
	const bool ignoreJumpAtEnd = song.extraCompat[3] != 0, brokenSpeedSel = song.extraCompat[0] != 0;
	uint32 tempoN = song.virtualTempoN, tempoD = song.virtualTempoD, accumulator = 0;
	double tickRate = song.tickRate;
	size_t order = 0, row = 0, speedIndex = 0;
	std::vector<const std::vector<FurRow> *> patterns(channels);
	while(order < orders && row < rows && !timing.rows[order * rows + row].ticks)
	{
		int jumpOrder = -1;
		size_t jumpRow = 0;
		bool stop = false;
		for(size_t c = 0; c < channels; c++)
		{
			const auto p = song.patterns.find({static_cast<uint16>(c), song.arrangement[c * orders + order]});
			if(p == song.patterns.end() || row >= p->second.size())
				continue;
			for(const auto &[fx, effectValue] : p->second[row].effects)
			{
				const uint8 value = (effectValue < 0) ? uint8(0) : static_cast<uint8>(effectValue);
				switch(fx)
				{
				case 0x09:
					if(!song.grooves.empty())
					{
						if(value < song.grooves.size())
						{
							speeds = song.grooves[value];
							speedIndex = 0;
						}
					} else if(value)
					{
						speeds[0] = value;
					}
					break;
				case 0x0f:
					if(value)
						speeds[speeds.size() == 2 && song.grooves.empty() ? 1 : 0] = value;
					break;
				case 0xfd:
					if(value)
						tempoN = value;
					break;
				case 0xfe:
					if(value)
						tempoD = value;
					break;
				case 0xc0: case 0xc1: case 0xc2: case 0xc3:
					tickRate = std::max(1, ((fx & 3) << 8) | value);
					break;
				case 0xf0:
					tickRate = std::max(1.0, value * 0.4);
					break;
				case 0x0b:
					if(jumpOrder == -1 || jumpTreatment == 0)
					{
						jumpOrder = value;
						if(jumpTreatment == 1 || jumpTreatment == 2)
							jumpRow = 0;
					}
					break;
				case 0x0d:
					if(order + 1 >= orders && ignoreJumpAtEnd)
						break;
					if(jumpTreatment == 2 || jumpOrder < 0)
						jumpOrder = -2;
					if(jumpTreatment != 1 || jumpOrder == -2)
						jumpRow = value;
					break;
				case 0xff:
					stop = true;
					break;
				}
			}
		}
		auto &current = timing.rows[order * rows + row];
		if(jumpOrder != -1)
		{
			order = (jumpOrder == -2) ? order + 1 : static_cast<size_t>(jumpOrder);
			row = jumpRow;
		} else if(++row >= rows)
		{
			row = 0;
			order++;
		}
		// Сломанное чередование берёт скорость по чётности строки, к которой
		// уже перешли, а не по числу сыгранных строк.
		if(brokenSpeedSel)
		{
			const uint8 speed1 = speeds[0], speed2 = speeds.size() >= 2 ? speeds[1] : speeds[0];
			const bool oddRow = (row & 1) != 0, swap = (rows & 1) && (order < orders) && (order & 1);
			current.speed = (oddRow != swap) ? speed1 : speed2;
		} else
		{
			speedIndex %= speeds.size();
			current.speed = speeds[speedIndex++];
		}
		current.speed = std::max<uint8>(current.speed, 1);
		uint32 remaining = current.speed * song.timeBase;
		// Накопитель не поднимается выше 1023: при нулевом числителе или большем
		// знаменателе строка не кончилась бы никогда.
		if(tempoN == tempoD || !tempoN || !tempoD || tempoD > 1023)
		{
			current.ticks = remaining;
		} else
		{
			while(remaining)
			{
				current.ticks++;
				accumulator += tempoN;
				while(accumulator >= tempoD)
				{
					accumulator -= tempoD;
					if(!--remaining)
						break;
				}
				accumulator = std::min<uint32>(accumulator, 1023);
			}
		}
		current.tickRate = tickRate;
		if(current.ticks != timing.rows[0].ticks)
			timing.speedChanges = true;
		if(current.tickRate != song.tickRate)
			timing.rateChanges = true;
		if(stop)
			break;
	}
	// До остальных строк песня не доходит: у них то же, что у предыдущей.
	for(size_t i = 1; i < timing.rows.size(); i++)
	{
		if(!timing.rows[i].ticks)
			timing.rows[i] = timing.rows[i - 1];
	}
	return timing;
}
}

#ifdef MODPLUG_TRACKER

namespace
{
void SetFurOPLVoice(const FurInstrument &fur, uint8 chip, bool logVolume, ModSample &sample);
OPLPatch BuildFurOPLLPatch(const FurInstrument &ins, bool vrc7, double tickRate);
}

YM2612PresetFormat GetYM2612PresetFormat(std::string_view extension)
{
	if(!mpt::CompareNoCaseAscii(extension, ".fui")) return YM2612PresetFormat::Furnace;
	if(!mpt::CompareNoCaseAscii(extension, ".dmp")) return YM2612PresetFormat::DMP;
	if(!mpt::CompareNoCaseAscii(extension, ".tfi")) return YM2612PresetFormat::TFI;
	if(!mpt::CompareNoCaseAscii(extension, ".opni")) return YM2612PresetFormat::OPNI;
	if(!mpt::CompareNoCaseAscii(extension, ".y12")) return YM2612PresetFormat::Y12;
	if(!mpt::CompareNoCaseAscii(extension, ".vgi")) return YM2612PresetFormat::VGI;
	if(!mpt::CompareNoCaseAscii(extension, ".opm")) return YM2612PresetFormat::OPM;
	return YM2612PresetFormat::None;
}


// Инструмент чипа как сэмпл — для дерева инструментов, предпросмотра и
// перетаскивания. Формат узнаётся по содержимому: имени файла у общей
// загрузки сэмплов нет. Поэтому стоит в самом конце цепочки загрузчиков.
bool CSoundFile::ReadChipPresetSample(SAMPLEINDEX smp, FileReader &file)
{
	if(!smp || smp >= MAX_SAMPLES)
		return false;
	std::optional<YM2612Preset> fm;
	std::shared_ptr<PSGPatch> psg;
	std::optional<FurInstrument> opl;
	uint8 oplChip = 3;
	bool opm = false;
	std::string name;

	{
		FileReader furFile = file;
		furFile.Rewind();
		std::string id;
		bool isFurnace = false;
		if(furFile.ReadMagic("FINS") || furFile.ReadMagic("FINB"))
		{
			id = "INS2";
			isFurnace = true;
		} else if(furFile.ReadMagic("-Furnace instr.-") && furFile.Skip(4) && furFile.CanRead(4))
		{
			const auto offset = furFile.ReadUint32LE();
			furFile = FurBlock(furFile, offset, id, true);
			isFurnace = furFile.IsValid();
		}
		if(isFurnace)
		{
			FurInstrument ins;
			size_t unsupported = 0;
			FileReader typeFile = furFile;
			const bool esfm = typeFile.Skip(2) && typeFile.CanRead(2) && typeFile.ReadUint16LE() == 55;
			if(!ReadFurInstrument(furFile, id, ins, unsupported, false, true))
				return false;
			if((ins.type == 14 || (ins.type == 13 && ins.opllPreset != 16)) && ins.fmOpCount >= 2)
			{
				// Голоса OPL: у YM2413 свои регистры, у ESFM свой голос.
				oplChip = esfm ? OplChipESFM : 3;
				opl = ins;
			} else if((ins.type == 1 || ins.type == 33 || ins.type == 19) && ins.hasFMPatch)
			{
				fm = YM2612Preset{ins.patch, ins.name, ins.lfo, ins.type == 33 || ins.type == 19, ins.type == 19, ins.opz, ins.opzTrack};
				SetFurMacros(ins, false, fm->sequences, fm->macros);
				opm = fm->opm;
			} else if(ins.type == 0)
			{
				// PSG: макросы громкости, высоты, шума — как при импорте .fur.
				psg = std::make_shared<PSGPatch>(ins.psg);
				psg->furnacePitch = true;
			} else
			{
				return false;
			}
			name = ins.name;
		}
	}
	if(!fm && !psg && !opl)
	{
		// DefleMask .dmp для SMS (PSG): версия 11, система 3, режим 0 (STD).
		// Макросы громкости, арпеджио, «duty» (у SMS это режим шума) и волны:
		// длина, значения по 4 байта, точка петли (только если длина не 0);
		// у арпеджио ещё байт режима: 1 — фиксированные ноты.
		FileReader dmp = file;
		dmp.Rewind();
		if(dmp.CanRead(3) && dmp.ReadUint8() == 11 && dmp.ReadUint8() == 3 && dmp.ReadUint8() == 0)
		{
			auto patch = std::make_shared<PSGPatch>();
			bool ok = true;
			const auto readMacro = [&](PSGSequence *target, bool hasMode)
			{
				if(!dmp.CanRead(1))
				{
					ok = false;
					return false;
				}
				const auto length = dmp.ReadUint8();
				if(!dmp.CanRead(length * 4u + (length ? 1u : 0u) + (hasMode ? 1u : 0u)))
				{
					ok = false;
					return false;
				}
				std::vector<int32> values(length);
				for(auto &value : values)
					value = dmp.ReadInt32LE();
				const uint8 loop = length ? dmp.ReadUint8() : uint8(255);
				const bool fixed = hasMode && dmp.ReadUint8() == 1;
				if(target)
				{
					for(auto &value : values)
						if(fixed)
							value ^= 0x40000000;
					target->values = std::move(values);
					target->loop = loop;
				}
				return true;
			};
			readMacro(&patch->macros[PSGPatch::Volume], false);
			if(ok) readMacro(&patch->macros[PSGPatch::Arpeggio], true);
			if(ok) readMacro(&patch->macros[PSGPatch::Duty], false);
			if(ok) readMacro(nullptr, false);  // волна: у SMS её нет
			if(ok)
			{
				patch->furnacePitch = true;
				psg = std::move(patch);
			}
		}
	}
	if(!fm && !psg && !opl)
	{
		for(const auto format : {YM2612PresetFormat::OPNI, YM2612PresetFormat::OPM, YM2612PresetFormat::DMP, YM2612PresetFormat::TFI, YM2612PresetFormat::VGI, YM2612PresetFormat::Y12})
		{
			FileReader presetFile = file;
			presetFile.Rewind();
			if(auto preset = ReadYM2612Preset(presetFile, format))
			{
				fm = std::move(preset);
				name = fm->name;
				opm = fm->opm;
				break;
			}
		}
	}
	if(!fm && !psg && !opl)
		return false;

	// В таких файлах высоты нет: у места, где уже стоял инструмент чипа, она остаётся своей
	const uint32 oldFreq = Samples[smp].uFlags[CHN_ADLIB] ? Samples[smp].nC5Speed : 0;
	const bool linearVolume = PresetLinearVolume(smp);
	DestroySampleThreadsafe(smp);
	ModSample &sample = Samples[smp];
	sample.Initialize(MOD_TYPE_MPT);
	if(oldFreq)
		sample.nC5Speed = oldFreq;
	sample.SetAdlib(true);
	sample.linearVolume = linearVolume;
	if(opl)
	{
		if(opl->type == 13)
			opl->opll = std::make_shared<OPLPatch>(BuildFurOPLLPatch(*opl, false, 60.0));
		SetFurOPLVoice(*opl, oplChip, true, sample);
		sample.linearVolume = linearVolume && !sample.ofm8;
	} else if(fm)
	{
		sample.isOPN2 = true;
		sample.isOPM = opm;
		sample.isOPZ = fm->opz;
		sample.opz = fm->opzExtra;
		sample.opzTrack = fm->opzTrack;
		sample.opn2 = fm->patch;
		sample.fmLfo = fm->lfo;
		sample.fmMacros = fm->sequences;
		sample.fmMacroSet = fm->macros;
	} else
	{
		sample.psg = std::move(psg);
	}
	m_szNames[smp] = name;
	return true;
}


std::optional<YM2612Preset> ReadYM2612Preset(FileReader file, YM2612PresetFormat format)
{
	YM2612Preset preset{};
	// These formats store slots in register order (1, 3, 2, 4).
	constexpr uint8 operatorOrder[] = {0, 2, 1, 3};

	switch(format)
	{
	case YM2612PresetFormat::Furnace:
		{
			std::string id;
			if(file.ReadMagic("FINS") || file.ReadMagic("FINB"))
			{
				id = "INS2";
			} else if(file.ReadMagic("-Furnace instr.-") && file.Skip(4) && file.CanRead(4))
			{
				const auto offset = file.ReadUint32LE();
				file = FurBlock(file, offset, id, true);
			} else
			{
				return std::nullopt;
			}
			FurInstrument instrument;
			size_t unsupported = 0;
			if(!ReadFurInstrument(file, id, instrument, unsupported, true, true) || (instrument.type != 1 && instrument.type != 33 && instrument.type != 19) || !instrument.hasFMPatch)
				return std::nullopt;
			preset.patch = instrument.patch;
			preset.lfo = instrument.lfo;
			preset.opm = instrument.type == 33 || instrument.type == 19;
			preset.opz = instrument.type == 19;
			preset.opzExtra = instrument.opz;
			preset.opzTrack = instrument.opzTrack;
			SetFurMacros(instrument, false, preset.sequences, preset.macros);
			preset.name = std::move(instrument.name);
		}
		break;

	case YM2612PresetFormat::DMP:
		{
			if(file.GetLength() != 51 || file.ReadUint8() != 11)
				return std::nullopt;
			// Система 2 и 9 — Mega Drive (YM2612), 8 — Arcade (YM2151).
			const auto system = file.ReadUint8();
			if((system != 2 && system != 9 && system != 8) || file.ReadUint8() != 1)
				return std::nullopt;
			preset.opm = system == 8;
			preset.lfo[FMLfoFMS] = static_cast<uint8>(file.ReadUint8() & 7);
			const auto feedback = file.ReadUint8(), algorithm = file.ReadUint8();
			preset.patch[0] = static_cast<uint8>(((feedback & 7) << 3) | (algorithm & 7));
			preset.lfo[FMLfoAMS] = static_cast<uint8>(file.ReadUint8() & 3);
			for(auto op : operatorOrder)
			{
				const auto reg = file.ReadArray<uint8, 11>();
				const auto i = 1 + op * 7;
				preset.patch[i + 0] = static_cast<uint8>((Detune[reg[8] & 7] << 4) | (reg[0] & 15));
				preset.patch[i + 1] = reg[1] & 127;
				preset.patch[i + 2] = static_cast<uint8>(((reg[7] & 3) << 6) | (reg[2] & 31));
				preset.patch[i + 3] = static_cast<uint8>(((reg[6] & 1) << 7) | (reg[3] & 31));
				// У YM2151 в старшей половине байта Detune лежит Detune 2, а
				// SSG-EG у этого чипа нет (как читает .dmp Furnace).
				preset.patch[i + 4] = static_cast<uint8>((reg[9] & 31) | (preset.opm ? ((reg[8] >> 4) & 3) << 6 : 0));
				preset.patch[i + 5] = static_cast<uint8>(((reg[4] & 15) << 4) | (reg[5] & 15));
				preset.patch[i + 6] = preset.opm ? 0 : (reg[10] & 15);
			}
		}
		break;

	case YM2612PresetFormat::TFI:
	case YM2612PresetFormat::VGI:
		{
			// VGI (VGM Music Maker) — тот же TFI с байтом чувствительности к LFO
			// после обратной связи и флагом AM в старшем бите спада.
			const bool vgi = format == YM2612PresetFormat::VGI;
			if(file.GetLength() != (vgi ? 43u : 42u))
				return std::nullopt;
			const auto algorithm = file.ReadUint8(), feedback = file.ReadUint8();
			if(algorithm > 7 || feedback > 7)
				return std::nullopt;
			if(vgi)
			{
				const auto sensitivity = file.ReadUint8();
				if(sensitivity & 0xC8)
					return std::nullopt;
				preset.lfo[FMLfoFMS] = static_cast<uint8>(sensitivity & 7);
				preset.lfo[FMLfoAMS] = static_cast<uint8>((sensitivity >> 4) & 3);
			}
			preset.patch[0] = static_cast<uint8>((feedback << 3) | algorithm);
			for(auto op : operatorOrder)
			{
				const auto reg = file.ReadArray<uint8, 10>();
				const auto i = 1 + op * 7;
				preset.patch[i + 0] = static_cast<uint8>((Detune[reg[1] & 7] << 4) | (reg[0] & 15));
				preset.patch[i + 1] = reg[2] & 127;
				preset.patch[i + 2] = static_cast<uint8>(((reg[3] & 3) << 6) | (reg[4] & 31));
				preset.patch[i + 3] = static_cast<uint8>((reg[5] & 31) | (vgi ? (reg[5] & 0x80) : 0));
				preset.patch[i + 4] = reg[6] & 31;
				preset.patch[i + 5] = static_cast<uint8>(((reg[8] & 15) << 4) | (reg[7] & 15));
				preset.patch[i + 6] = reg[9] & 15;
			}
		}
		break;

	case YM2612PresetFormat::Y12:
		{
			// Gens KMod: 4 оператора по 16 байт (регистры 30–90 как есть), алгоритм,
			// обратная связь, с 0x50 — имя (16 байт), автор дампа, игра.
			if(file.GetLength() != 128)
				return std::nullopt;
			const auto data = file.ReadArray<uint8, 128>();
			if(data[0x40] > 7 || data[0x41] > 7)
				return std::nullopt;
			preset.patch[0] = static_cast<uint8>((data[0x41] << 3) | data[0x40]);
			for(size_t k = 0; k < 4; k++)
			{
				constexpr uint8 masks[] = {0x7f, 0x7f, 0xdf, 0x9f, 0x1f, 0xff, 0x0f};
				for(size_t r = 0; r < 7; r++)
					preset.patch[1 + operatorOrder[k] * 7 + r] = data[k * 16 + r] & masks[r];
			}
			std::string name(reinterpret_cast<const char *>(data.data()) + 0x50, 16);
			name.resize(std::min(name.size(), name.find('\0')));
			while(!name.empty() && name.back() == ' ')
				name.pop_back();
			preset.name = std::move(name);
		}
		break;

	case YM2612PresetFormat::OPM:
		{
			// Банк VOPM: в слот идёт первый тембр.
			std::vector<YM2612Preset> bank;
			if(!ReadOPMBank(file, bank))
				return std::nullopt;
			preset = std::move(bank.front());
		}
		break;

	case YM2612PresetFormat::OPNI:
		{
			const bool versioned = file.ReadMagic("WOPN2-IN2T");
			if((!versioned && !file.ReadMagic("WOPN2-INST")) || !file.CanRead(1) || file.ReadUint8() != 0)
				return std::nullopt;
			if(versioned && file.ReadUint16LE() != 2)
				return std::nullopt;
			if(!file.CanRead(1 + 32 + 3 + 2 + 28))
				return std::nullopt;
			file.Skip(1);  // Percussion flag
			file.ReadString<mpt::String::spacePadded>(preset.name, 32);
			file.Skip(3);  // MIDI note offset and percussion key
			preset.patch[0] = file.ReadUint8() & 63;
			// Чувствительность к LFO в формате регистра B4: AMS в битах 4-5, FMS в 0-2.
			const auto sensitivity = file.ReadUint8();
			preset.lfo[FMLfoAMS] = static_cast<uint8>((sensitivity >> 4) & 3);
			preset.lfo[FMLfoFMS] = static_cast<uint8>(sensitivity & 7);
			constexpr uint8 masks[] = {0x7f, 0x7f, 0xdf, 0x9f, 0x1f, 0xff, 0x0f};
			for(auto op : operatorOrder)
				for(size_t reg = 0; reg < std::size(masks); reg++)
					preset.patch[1 + op * 7 + reg] = file.ReadUint8() & masks[reg];
		}
		break;

	default:
		return std::nullopt;
	}
	return preset;
}

// Сохранение тембра FM в файл другой программы. .fui (Furnace) — для всех
// трёх FM-чипов, обратное чтению ReadFurFM; .tfi и .opni — только YM2612; .opm
// (VOPM) — YM2151. Чего формат не держит (макросы, SSG-EG в .opm), то теряется.
bool CanSaveFMPreset(const ModSample &sample, YM2612PresetFormat format)
{
	if(!sample.isOPN2)
		return false;
	switch(format)
	{
	case YM2612PresetFormat::Furnace: return true;
	case YM2612PresetFormat::TFI:
	case YM2612PresetFormat::OPNI: return !sample.isOPM;
	case YM2612PresetFormat::OPM: return sample.isOPM && !sample.isOPZ;  // формы волны YM2414 в .opm не влезают
	default: return false;
	}
}

bool SaveFMPreset(std::ostream &f, const ModSample &sample, const std::string &name, YM2612PresetFormat format)
{
	if(!CanSaveFMPreset(sample, format))
		return false;
	const OPN2Patch &patch = sample.opn2;
	const uint8 algorithm = patch[0] & 7, feedback = (patch[0] >> 3) & 7;
	constexpr uint8 registerOrder[] = {0, 2, 1, 3};
	// Обратное Detune[]: значение регистра -> DT в записи Furnace/TFI (3 = 0).
	constexpr uint8 detuneToFurnace[] = {3, 4, 5, 6, 7, 2, 1, 0};
	std::vector<uint8> out;
	const auto put = [&out](auto value) { out.push_back(static_cast<uint8>(value)); };

	switch(format)
	{
	case YM2612PresetFormat::Furnace:
		{
			const bool opz = sample.isOPZ;
			const uint16 type = opz ? 19 : sample.isOPM ? 33 : 1;
			for(char c : std::string_view("FINS"))
				put(c);
			put(224); put(0);  // версия движка Furnace: 224 — первая с байтом блока в FM
			put(type & 0xff); put(type >> 8);
			// NA: имя с нулём в конце.
			put('N'); put('A');
			const auto nameSize = name.size() + 1;
			put(nameSize & 0xff); put(nameSize >> 8);
			for(char c : name)
				put(c);
			put(0);
			// FM: заголовок 5 байт и 4 оператора по 8 в порядке регистров.
			put('F'); put('M'); put(5 + 4 * 8); put(0);
			put(0xF0 | 4);
			put((algorithm << 4) | feedback);
			put(((sample.fmLfo[FMLfoAMS] & 3) << 3) | (sample.fmLfo[FMLfoFMS] & 7));
			put(32);  // четыре оператора
			put(0);   // блок
			for(uint8 op : registerOrder)
			{
				const uint8 *reg = &patch[1 + op * 7];
				const bool fixed = opz && (reg[2] & 0x20), tracking = fixed && sample.opzTrack[op * 4] != OPZTrackOff;
				const uint8 detune = (reg[0] >> 4) & 7;
				put(((fixed ? detune : detuneToFurnace[detune]) << 4) | (reg[0] & 15));
				put((reg[1] & 127) | (tracking ? 0x80 : 0));  // SUS: частоту оператора ведут макросы
				put(reg[2] & 0xdf);
				put((reg[3] & 0x9f) | (opz ? ((sample.opz[4 + op] >> 6) & 3) << 5 : 0));
				put((fixed ? 0x80 : 0) | (2 << 5) | (reg[4] & 31));  // KVS 2 — значение Furnace по умолчанию
				put(reg[5]);
				put((opz ? (sample.opz[op] & 15) << 4 : 0) | (sample.isOPM ? 0 : reg[6] & 15));
				put((opz ? (sample.opz[4 + op] & 7) << 5 : 0) | (sample.isOPM ? ((reg[4] >> 6) & 3) << 3 : 0) | (opz ? (sample.opz[op] >> 4) & 7 : 0));
			}
			// MA и O1–O4: макросы канала и операторов, обратное ReadFurMacros.
			using Values = std::vector<int32>;
			const auto putMacro = [&put](uint8 code, const Values &values, uint8 mode, bool relative, bool instantRelease, uint8 loop, uint8 release, uint8 delay, uint8 speed)
			{
				const size_t length = std::min<size_t>(values.size(), 255);
				const auto [low, high] = std::minmax_element(values.begin(), values.begin() + length);
				const uint8 size = (*low >= 0 && *high <= 255) ? 0 : (*low >= -128 && *high <= 127) ? 1 : (*low >= int16_min && *high <= int16_max) ? 2 : 3;
				put(code); put(length); put(loop); put(release); put(relative ? 1 : 0);
				put((size << 6) | (instantRelease ? 8 : 0) | (mode << 1));
				put(delay); put(speed);
				const int width = size == 3 ? 4 : size == 2 ? 2 : 1;
				for(size_t i = 0; i < length; i++)
					for(int byte = 0; byte < width; byte++)
						put(static_cast<uint32>(values[i]) >> (byte * 8));
			};
			const auto putFMMacro = [&putMacro](uint8 code, const FMMacro &macro)
			{
				if(!macro.values.empty())
					putMacro(code, macro.values, static_cast<uint8>(macro.mode), macro.relative, macro.instantRelease, macro.loop, macro.release, macro.delay, macro.speed);
			};
			// Блок из заголовка, списка макросов и конца; пустой не пишется.
			const auto putBlock = [&](char name1, char name2, auto &&content)
			{
				const size_t start = out.size();
				put(name1); put(name2); put(0); put(0);
				put(8); put(0);  // размер заголовка макроса
				const size_t empty = out.size();
				content();
				if(out.size() == empty)
				{
					out.resize(start);
					return;
				}
				put(255);
				const size_t length = out.size() - start - 4;
				out[start + 2] = static_cast<uint8>(length);
				out[start + 3] = static_cast<uint8>(length >> 8);
			};
			putBlock('M', 'A', [&]
			{
				for(const auto &[index, code] : {std::make_pair(PSGPatch::Arpeggio, 1), std::make_pair(PSGPatch::Pitch, 4), std::make_pair(PSGPatch::Reset, 14)})
				{
					if(!sample.fmMacros || sample.fmMacros->macros[index].values.empty())
						continue;
					const auto &macro = sample.fmMacros->macros[index];
					putMacro(static_cast<uint8>(code), macro.values, 0, macro.relative, macro.instantRelease, macro.loop, macro.release, macro.delay, macro.speed);
				}
				if(sample.fmMacroSet)
					for(const auto &macro : sample.fmMacroSet->macros)
						if(macro.target < FMMacro::OperatorBase)
							putFMMacro(macro.target, macro);
			});
			for(size_t k = 0; k < 4; k++)
			{
				const size_t op = registerOrder[k];
				const bool fixed = opz && (patch[1 + op * 7 + 2] & 0x20);
				const auto track = &sample.opzTrack[op * 4];
				const bool tracking = fixed && track[0] != OPZTrackOff;
				putBlock('O', static_cast<char>('1' + k), [&]
				{
					// У операторов YM2414 фиксированной частоты её ведут макросы SSG и SUS:
					// у идущих за нотой это арпеджио и высота, у прочих — диапазон и младшие биты.
					bool moving = false;
					if(sample.fmMacroSet)
					{
						for(const auto &macro : sample.fmMacroSet->macros)
						{
							if(macro.target < FMMacro::OperatorBase || (macro.target - FMMacro::OperatorBase) / FMMacro::OperatorStep != static_cast<int>(op))
								continue;
							const uint8 what = macro.target % FMMacro::OperatorStep;
							const bool first = what == FMMacro::OpArpeggio || (fixed && !tracking && what == FMMacro::DT);
							const bool second = what == FMMacro::OpPitch || what == FMMacro::OpFnum;
							moving |= what == FMMacro::OpArpeggio || what == FMMacro::OpPitch;
							putFMMacro(first ? uint8(11) : second ? uint8(16) : what, macro);
						}
					}
					if(!tracking || moving)
						return;
					// Постоянное отношение к ноте: по одному значению, своя нота — бит 30.
					int32 note = static_cast<int8>(track[1]);
					if(track[0] == OPZTrackFixedNote)
						note ^= 0x40000000;
					putMacro(11, Values{note}, 0, false, false, 255, 255, 0, 1);
					putMacro(16, Values{static_cast<int16>(track[2] | (track[3] << 8))}, 0, false, false, 255, 255, 0, 1);
				});
			}
		}
		break;

	case YM2612PresetFormat::TFI:
		put(algorithm);
		put(feedback);
		for(uint8 op : registerOrder)
		{
			const uint8 *reg = &patch[1 + op * 7];
			put(reg[0] & 15);
			put(detuneToFurnace[(reg[0] >> 4) & 7]);
			put(reg[1] & 127);
			put(reg[2] >> 6);
			put(reg[2] & 31);
			put(reg[3] & 31);
			put(reg[4] & 31);
			put(reg[5] & 15);
			put(reg[5] >> 4);
			put(reg[6] & 15);
		}
		break;

	case YM2612PresetFormat::OPNI:
		for(char c : std::string_view("WOPN2-INST"))
			put(c);
		put(0);
		put(0);  // не ударный
		for(size_t i = 0; i < 32; i++)
			put(i < std::min<size_t>(name.size(), 31) ? name[i] : 0);
		put(0); put(0); put(0);  // сдвиг ноты и нота ударного
		put(patch[0] & 63);
		put(((sample.fmLfo[FMLfoAMS] & 3) << 4) | (sample.fmLfo[FMLfoFMS] & 7));
		for(uint8 op : registerOrder)
		{
			constexpr uint8 masks[] = {0x7f, 0x7f, 0xdf, 0x9f, 0x1f, 0xff, 0x0f};
			for(size_t r = 0; r < std::size(masks); r++)
				put(patch[1 + op * 7 + r] & masks[r]);
		}
		break;

	case YM2612PresetFormat::OPM:
		{
			const auto &lfo = sample.fmLfo;
			const bool setLFO = (lfo[FMLfoFlags] & FMLfoSetChip) != 0;
			std::string text = "//MiOPMdrv sound bank Paramer Ver2002.04.22\r\n"
				"//LFO: LFRQ AMD PMD WF NFRQ\r\n"
				"//@:[Num] [Name]\r\n"
				"//CH: PAN\tFL CON AMS PMS SLOT NE\r\n"
				"//[OPname]: AR D1R D2R RR D1L\tTL\tKS MUL DT1 DT2 AMS-EN\r\n\r\n";
			text += "@:0 " + (name.empty() ? std::string("no Name") : name) + "\r\n";
			text += "LFO: " + std::to_string(setLFO ? lfo[FMLfoRate] : 0) + " " + std::to_string(setLFO ? lfo[FMLfoAMD] : 0) + " "
				+ std::to_string(setLFO ? lfo[FMLfoPMD] : 0) + " " + std::to_string(setLFO ? lfo[FMLfoWave] & 3 : 0) + " 0\r\n";
			text += "CH: 64 " + std::to_string(feedback) + " " + std::to_string(algorithm) + " " + std::to_string(lfo[FMLfoAMS] & 3) + " "
				+ std::to_string(lfo[FMLfoFMS] & 7) + " 120 0\r\n";
			constexpr const char *names[] = {"M1", "C1", "M2", "C2"};
			for(size_t op = 0; op < 4; op++)
			{
				const uint8 *reg = &patch[1 + op * 7];
				text += std::string(names[op]) + ": " + std::to_string(reg[2] & 31) + " " + std::to_string(reg[3] & 31) + " " + std::to_string(reg[4] & 31) + " "
					+ std::to_string(reg[5] & 15) + " " + std::to_string(reg[5] >> 4) + " " + std::to_string(reg[1] & 127) + " " + std::to_string(reg[2] >> 6) + " "
					+ std::to_string(reg[0] & 15) + " " + std::to_string((reg[0] >> 4) & 7) + " " + std::to_string((reg[4] >> 6) & 3) + " "
					+ std::to_string((reg[3] & 0x80) ? 128 : 0) + "\r\n";
			}
			out.assign(text.begin(), text.end());
		}
		break;

	default:
		return false;
	}
	f.write(reinterpret_cast<const char *>(out.data()), out.size());
	return static_cast<bool>(f);
}

#endif // MODPLUG_TRACKER

//////////////////////////////////////////////////////////////////////////////
// Банки FM-тембров: VOPM .opm (YM2151), GYB и WOPN (YM2612). Банк
// открывается как песня из одних сэмплов, по одному на тембр: в дереве
// библиотеки он раскрывается, тембр слушается щелчком и перетаскивается в
// слот. Разбор — как у Furnace (fileOpsIns.cpp: loadOPM, loadGYB, loadWOPN).

namespace
{

// Форматы с регистрами хранят операторы в порядке регистров (1, 3, 2, 4).
constexpr uint8 FMRegisterOrder[] = {0, 2, 1, 3};

// Семь регистров оператора YM2612 (30, 40, 50, 60, 70, 80, 90) как есть.
void SetFMBankOperator(YM2612Preset &preset, size_t op, const std::array<uint8, 7> &reg)
{
	constexpr uint8 masks[] = {0x7f, 0x7f, 0xdf, 0x9f, 0x1f, 0xff, 0x0f};
	for(size_t r = 0; r < 7; r++)
		preset.patch[1 + op * 7 + r] = reg[r] & masks[r];
}

void SetFMBankLfo(YM2612Preset &preset, uint8 lfo)
{
	if(lfo & 8)
	{
		preset.lfo[FMLfoFlags] |= FMLfoSetChip;
		preset.lfo[FMLfoRate] = lfo & 7;
	}
}

std::string TrimFMBankName(std::string_view s)
{
	const auto first = s.find_first_not_of(" \t\r\n");
	if(first == std::string_view::npos)
		return {};
	const auto last = s.find_last_not_of(" \t\r\n");
	return std::string(s.substr(first, last - first + 1));
}

// Похоже ли начало файла на текст (для .opm).
template<typename TFile>
bool LooksLikeText(TFile file)
{
	file.Rewind();
	// ReadArray на файле короче массива вернул бы одни нули: читаем побайтно.
	const auto length = std::min<size_t>(512, file.GetLength());
	for(size_t i = 0; i < length; i++)
	{
		const uint8 c = file.ReadUint8();
		if(c < 0x20 && c != '\t' && c != '\r' && c != '\n' && c != 0x1A)
			return false;
	}
	return length > 0;
}

bool ReadOPMBank(FileReader file, std::vector<YM2612Preset> &bank)
{
	if(!LooksLikeText(file) || file.GetLength() > 4 * 1024 * 1024)
		return false;
	file.Rewind();
	std::string text;
	file.ReadString<mpt::String::maybeNullTerminated>(text, file.GetLength());

	YM2612Preset current{};
	unsigned have = 0;  // 1 — «@», 2 — «CH», 4..32 — операторы
	size_t pos = 0;
	while(pos < text.size())
	{
		auto end = text.find('\n', pos);
		if(end == std::string::npos)
			end = text.size();
		std::string_view line(text.data() + pos, end - pos);
		pos = end + 1;
		const auto start = line.find_first_not_of(" \t");
		if(start == std::string_view::npos)
			continue;
		line.remove_prefix(start);
		if(line.substr(0, 2) == "//")
			continue;
		const auto colon = line.find(':');
		if(colon == std::string_view::npos)
			continue;
		const std::string key = TrimFMBankName(line.substr(0, colon));
		const std::string rest(line.substr(colon + 1));
		std::vector<int> values;
		{
			const char *p = rest.c_str();
			char *next = nullptr;
			while(*p)
			{
				const long v = std::strtol(p, &next, 10);
				if(next == p)
					break;
				values.push_back(static_cast<int>(v));
				p = next;
			}
		}

		if(key == "@")
		{
			current = YM2612Preset{};
			current.opm = true;
			have = 1;
			// «@:номер имя»
			const auto numberStart = rest.find_first_not_of(" \t");
			const auto nameStart = numberStart == std::string::npos ? std::string::npos : rest.find_first_of(" \t", numberStart);
			current.name = nameStart == std::string::npos ? std::string{} : TrimFMBankName(std::string_view(rest).substr(nameStart));
			if(current.name.empty() && !values.empty())
				current.name = "@" + std::to_string(values[0]);
		} else if(!have)
		{
			continue;
		} else if(key == "LFO" && values.size() >= 4)
		{
			// LFRQ AMD PMD WF: LFO общий на чип; задаём его, только если он включён.
			if(values[0] || values[1] || values[2])
			{
				current.lfo[FMLfoFlags] |= FMLfoSetChip;
				current.lfo[FMLfoRate] = static_cast<uint8>(std::clamp(values[0], 0, 255));
				current.lfo[FMLfoAMD] = static_cast<uint8>(std::clamp(values[1], 0, 127));
				current.lfo[FMLfoPMD] = static_cast<uint8>(std::clamp(values[2], 0, 127));
				current.lfo[FMLfoWave] = static_cast<uint8>(values[3] & 3);
			}
		} else if(key == "CH" && values.size() >= 5)
		{
			// PAN FL CON AMS PMS SLOT NE
			current.patch[0] = static_cast<uint8>(((values[1] & 7) << 3) | (values[2] & 7));
			current.lfo[FMLfoAMS] = static_cast<uint8>(values[3] & 3);
			current.lfo[FMLfoFMS] = static_cast<uint8>(values[4] & 7);
			have |= 2;
		} else if((key == "M1" || key == "C1" || key == "M2" || key == "C2") && values.size() >= 10)
		{
			// AR D1R D2R RR D1L TL KS MUL DT1 DT2 AMS-EN; M1, C1, M2, C2 — это OP1..OP4.
			const size_t op = key == "M1" ? 0 : key == "C1" ? 1 : key == "M2" ? 2 : 3;
			const auto &v = values;
			const bool amEnable = v.size() > 10 && v[10] > 0;
			uint8 *reg = &current.patch[1 + op * 7];
			reg[0] = static_cast<uint8>(((v[8] & 7) << 4) | (v[7] & 15));
			reg[1] = static_cast<uint8>(v[5] & 127);
			reg[2] = static_cast<uint8>(((v[6] & 3) << 6) | (v[0] & 31));
			reg[3] = static_cast<uint8>((amEnable ? 0x80 : 0) | (v[1] & 31));
			reg[4] = static_cast<uint8>((v[2] & 31) | ((v[9] & 3) << 6));
			reg[5] = static_cast<uint8>(((v[4] & 15) << 4) | (v[3] & 15));
			reg[6] = 0;
			have |= 4u << op;
		}
		if(have == 63)
		{
			bank.push_back(current);
			have = 0;
		}
	}
	return !bank.empty();
}

// Тембр GYB: регистры сгруппированы по регистру для четырёх операторов.
std::optional<YM2612Preset> ReadGYBPatch(FileReader &file, bool hasB4)
{
	if(!file.CanRead(29 + (hasB4 ? 1 : 0)))
		return std::nullopt;
	YM2612Preset preset{};
	std::array<std::array<uint8, 7>, 4> reg{};
	for(size_t r = 0; r < 7; r++)
		for(size_t k = 0; k < 4; k++)
			reg[k][r] = file.ReadUint8();
	for(size_t k = 0; k < 4; k++)
		SetFMBankOperator(preset, FMRegisterOrder[k], reg[k]);
	preset.patch[0] = file.ReadUint8() & 0x3f;
	if(hasB4)
	{
		const auto sensitivity = file.ReadUint8();
		preset.lfo[FMLfoAMS] = static_cast<uint8>((sensitivity >> 4) & 3);
		preset.lfo[FMLfoFMS] = static_cast<uint8>(sensitivity & 7);
	}
	return preset;
}

template<typename TFile>
bool IsGYBHeader(TFile file)
{
	file.Rewind();
	if(!file.CanRead(5) || file.ReadUint8() != 0x1A || file.ReadUint8() != 0x0C)
		return false;
	const auto version = file.ReadUint8();
	if(version < 1 || version > 3)
		return false;
	if(version < 3)
	{
		const auto melody = file.ReadUint8(), drums = file.ReadUint8();
		return melody <= 128 && drums <= 128 && (melody + drums) > 0;
	}
	return true;
}

bool ReadGYBBank(FileReader file, std::vector<YM2612Preset> &bank)
{
	if(!IsGYBHeader(file))
		return false;
	file.Seek(2);
	const auto version = file.ReadUint8();
	if(version < 3)
	{
		const unsigned count = file.ReadUint8() + file.ReadUint8();
		if(!file.Skip(0x100) || (version == 2 && !file.CanRead(1)))
			return false;
		const uint8 lfo = version == 2 ? file.ReadUint8() : 0;
		for(unsigned i = 0; i < count; i++)
		{
			auto patch = ReadGYBPatch(file, version == 2);
			if(!patch || !file.Skip(version == 2 ? 2 : 1))
				return false;
			SetFMBankLfo(*patch, lfo);
			bank.push_back(std::move(*patch));
		}
		for(auto &patch : bank)
		{
			if(!file.CanRead(1))
				break;
			const auto length = file.ReadUint8();
			std::string name;
			file.ReadString<mpt::String::maybeNullTerminated>(name, length);
			patch.name = TrimFMBankName(name);
		}
	} else
	{
		if(!file.CanRead(13))
			return false;
		const uint8 lfo = file.ReadUint8();
		file.Skip(4);  // размер файла
		const auto bankOffset = file.ReadUint32LE();
		if(!file.Seek(bankOffset) || !file.CanRead(2))
			return false;
		const auto count = file.ReadUint16LE();
		for(unsigned i = 0; i < count; i++)
		{
			const auto start = file.GetPosition();
			if(!file.CanRead(2))
				break;
			const auto size = file.ReadUint16LE();
			auto patch = ReadGYBPatch(file, true);
			if(!patch || size < 2 || !file.CanRead(2))
				break;
			file.Skip(1);  // транспонирование
			if(file.ReadUint8() & 1)
				file.Skip(file.ReadUint8());  // ноты аккорда
			if(file.CanRead(1))
			{
				const auto length = file.ReadUint8();
				std::string name;
				file.ReadString<mpt::String::maybeNullTerminated>(name, length);
				patch->name = TrimFMBankName(name);
			}
			SetFMBankLfo(*patch, lfo);
			bank.push_back(std::move(*patch));
			if(!file.Seek(start + size))
				break;
		}
	}
	return !bank.empty();
}

template<typename TFile>
bool IsWOPNHeader(TFile file)
{
	file.Rewind();
	if(!file.ReadMagic("WOPN2-BANK"))
	{
		file.Rewind();
		if(!file.ReadMagic("WOPN2-B2NK"))
			return false;
	}
	return file.CanRead(1) && file.ReadUint8() == 0;
}

bool ReadWOPNBank(FileReader file, std::vector<YM2612Preset> &bank)
{
	file.Rewind();
	const bool versioned = file.ReadMagic("WOPN2-B2NK");
	if(!versioned)
	{
		file.Rewind();
		if(!file.ReadMagic("WOPN2-BANK"))
			return false;
	}
	if(!file.CanRead(versioned ? 8 : 6) || file.ReadUint8() != 0)
		return false;
	const uint16 version = versioned ? file.ReadUint16LE() : 1;
	if(version != 1 && version != 2)
		return false;
	const unsigned melodic = file.ReadUint16BE(), percussion = file.ReadUint16BE();
	const uint8 lfo = file.ReadUint8();
	if(version >= 2 && !file.Skip((melodic + percussion) * 34u))
		return false;
	const unsigned instrumentSize = version >= 2 ? 69 : 65;
	if(!file.CanRead((melodic + percussion) * 128u * instrumentSize))
		return false;
	for(unsigned b = 0; b < melodic + percussion; b++)
	{
		for(unsigned j = 0; j < 128; j++)
		{
			YM2612Preset preset{};
			SetFMBankLfo(preset, lfo);
			std::string name;
			file.ReadString<mpt::String::maybeNullTerminated>(name, 32);
			file.Skip(3);  // сдвиг ноты MIDI и нота ударного
			preset.patch[0] = file.ReadUint8() & 0x3f;
			const auto sensitivity = file.ReadUint8();
			preset.lfo[FMLfoAMS] = static_cast<uint8>((sensitivity >> 4) & 3);
			preset.lfo[FMLfoFMS] = static_cast<uint8>(sensitivity & 7);
			bool empty = preset.patch[0] == 0 && sensitivity == 0;
			for(size_t k = 0; k < 4; k++)
			{
				const auto reg = file.ReadArray<uint8, 7>();
				for(auto r : reg)
					empty = empty && r == 0;
				SetFMBankOperator(preset, FMRegisterOrder[k], reg);
			}
			// In v2 both sounding delays are zero for a blank slot, even if it has a label.
			if(version >= 2 && file.ReadUint32LE() == 0)
				continue;
			preset.name = TrimFMBankName(name);
			if(version == 1 && empty && preset.name.empty())
				continue;
			if(preset.name.empty())
				preset.name = (b < melodic ? "Melodic " : "Drum ") + std::to_string(j);
			bank.push_back(std::move(preset));
		}
	}
	return !bank.empty();
}

}  // namespace


CSoundFile::ProbeResult CSoundFile::ProbeFileHeaderFMBank(MemoryFileReader file, const uint64 *)
{
	if(!file.CanRead(12))
		return ProbeWantMoreData;
	if(IsWOPNHeader(file) || IsGYBHeader(file))
		return ProbeSuccess;
	// .opm: текст, где строка начинается с «@:».
	if(!LooksLikeText(file))
		return ProbeFailure;
	file.Rewind();
	std::string text;
	file.ReadString<mpt::String::maybeNullTerminated>(text, std::min<size_t>(file.GetLength(), 4096));
	for(size_t pos = 0; pos < text.size();)
	{
		const auto start = text.find_first_not_of(" \t", pos);
		if(start != std::string::npos && text.compare(start, 2, "@:") == 0)
			return ProbeSuccess;
		pos = text.find('\n', pos);
		if(pos == std::string::npos)
			break;
		pos++;
	}
	return ProbeFailure;
}


bool CSoundFile::ReadFMBank(FileReader &file, ModLoadingFlags loadFlags)
{
	std::vector<YM2612Preset> bank;
	const char *type = nullptr;
	if(ReadWOPNBank(file, bank))
		type = "wopn";
	else if(ReadGYBBank(file, bank))
		type = "gyb";
	else if(ReadOPMBank(file, bank))
		type = "opm";
	else
		return false;
	if(loadFlags == onlyVerifyHeader)
		return true;

	InitializeGlobals(MOD_TYPE_MPT, 6);
	m_nSamples = static_cast<SAMPLEINDEX>(std::min<size_t>(bank.size(), MAX_SAMPLES - 1));
	for(SAMPLEINDEX smp = 1; smp <= m_nSamples; smp++)
	{
		const YM2612Preset &preset = bank[smp - 1];
		ModSample &sample = Samples[smp];
		sample.Initialize(MOD_TYPE_MPT);
		sample.SetAdlib(true);
		sample.isOPN2 = true;
		sample.isOPM = preset.opm;
		sample.opn2 = preset.patch;
		sample.fmLfo = preset.lfo;
		m_szNames[smp] = preset.name;
	}
	if(loadFlags & loadPatternData)
	{
		Patterns.Insert(0, 64);
		Order().assign(1, 0);
	}
	if(const auto name = file.GetOptionalFileName())
		m_songName = name->GetFilenameBase().ToUTF8();
	m_modFormat.formatName = UL_("FM patch bank");
	m_modFormat.type = mpt::ToUnicode(mpt::Charset::ASCII, type);
	m_modFormat.charset = mpt::Charset::UTF8;
	return true;
}


CSoundFile::ProbeResult CSoundFile::ProbeFileHeaderFUR(MemoryFileReader file, const uint64 *)
{
	if(!file.CanRead(16))
		return ProbeWantMoreData;
	if(file.ReadMagic(FurMagic))
		return ProbeSuccess;
	file.Rewind();
#ifdef MPT_WITH_ZLIB
	std::vector<uint8> prefix;
	if(IsZlib(file))
	{
		if(InflateFur(file, prefix, true))
			return ProbeSuccess;
		if(file.GetLength() < 64)
			return ProbeWantMoreData;
	}
#endif
	return ProbeFailure;
}

namespace
{
// Разбор .fur в FurSong. Сам модуль строит BuildFurSong.
// Тембр YM2413 голосом OPL2. tickRate — шаг макроса тембра.
OPLPatch BuildFurOPLLPatch(const FurInstrument &ins, bool vrc7, double tickRate)
{
	uint8 tone = ins.opllPreset;
	if(ins.waveMacro && tone != 16)
		tone = static_cast<uint8>(std::clamp(ins.waveShape, 0, 15));
	const FurFMOperator &mod = ins.fmOps[0], &car = ins.fmOps[1];
	// Удержание у OPLL — бит 8 поля SSG.
	const auto low = [](const FurFMOperator &op) { return static_cast<uint8>((op.am << 7) | (op.vib << 6) | ((op.ssg & 8) << 2) | (op.ksr << 4) | (op.mult & 15)); };
	const auto nibbles = [](uint8 a, uint8 b) { return static_cast<uint8>((std::min<uint8>(a, 15) << 4) | std::min<uint8>(b, 15)); };
	const std::array<uint8, 8> own =
	{
		low(mod), low(car), static_cast<uint8>((mod.ksl << 6) | (mod.tl & 63)),
		static_cast<uint8>((car.ksl << 6) | ((ins.lfo[FMLfoFMS] & 1) << 4) | ((ins.lfo[FMLfoAMS] & 1) << 3) | (ins.fmFeedback & 7)),
		nibbles(mod.ar, mod.dr), nibbles(car.ar, car.dr), nibbles(mod.sl, mod.rr), nibbles(car.sl, car.rr)
	};
	OPLPatch patch = YM2413ToneToOPL((tone >= 1 && tone <= 15) ? &(vrc7 ? VRC7Tones : YM2413Tones)[tone * 8] : own.data(), (ins.fmAlg & 1) != 0);
	patch[3] |= static_cast<uint8>(std::min<uint8>(car.tl, 15) * 4);
	if(ins.opllTones.size() > 1 && ins.opllTones.size() <= 64 && tone != 16)
	{
		const auto ticks = std::clamp(49716.0 / std::max(tickRate, 1.0) * ins.opllToneSpeed, 1.0, 50000.0);
		const auto held = YM2413HeldLevels(own, ins.opllTones, static_cast<uint32>(ticks));
		for(uint8 op = 0; op < 2; op++)
		{
			if(held[op] < 0)
				continue;
			// Держит этот уровень: спада нет, ступень удержания — нулевая.
			patch[0 + op] |= 0x20;
			patch[2 + op] = static_cast<uint8>((patch[2 + op] & 0xC0) | std::min((patch[2 + op] & 0x3F) + held[op], 63));
			patch[4 + op] &= 0xF0;
			patch[6 + op] &= 0x0F;
		}
	}
	patch[11] |= OPLFurnaceLogVolume;
	return patch;
}

// YM2413: инструменты и голоса — в шкалу OPL. Шаг громкости у OPLL 3 дБ и
// их 16, у OPL — 0,75 дБ и 64, поэтому все шаги громкости вчетверо крупнее.
void ConvertFurOPLL(FurSong &song)
{
	if(std::none_of(song.opll.begin(), song.opll.end(), [](bool b) { return b; }))
		return;
	const auto level = [](int32 value) { return std::clamp<int32>(value, 0, 15) * 4 + 3; };
	for(auto &ins : song.instruments)
	{
		if(ins.type != 13)
			continue;
		ins.opll = std::make_shared<OPLPatch>(BuildFurOPLLPatch(ins, song.vrc7, song.tickRate));
	}
	const auto scaled = [](int16 param, int maximum) { return static_cast<int16>(std::min(std::max<int>(param, 0) * 4, maximum)); };
	for(auto &[key, rows] : song.patterns)
	{
		const size_t c = key.first;
		if(c >= song.voices.size() || song.voices[c] != FurVoice::OPL || !song.opll[song.psgLanes[c].first])
			continue;
		for(auto &row : rows)
		{
			if(row.volume >= 0)
				row.volume = level(row.volume);
			for(auto &[fx, param] : row.effects)
			{
				switch(fx)
				{
				case 0x0A: fx = 0xFA; break;  // Быстрое скольжение — ровно вчетверо быстрее
				case 0xFA: case 0x05: case 0x06:
					param = static_cast<int16>((scaled((param >> 4) & 15, 15) << 4) | scaled(param & 15, 15));
					break;
				case 0xF3: case 0xF4: case 0xF8: case 0xF9: param = scaled(param, 255); break;
				case 0x13: param = scaled(param, 63); break;
				}
			}
		}
	}
	// Макрос громкости — туда же, если инструмент играет не только ударные.
	std::set<int> onDrums, onVoices;
	std::vector<int> current(song.voices.size(), -1);
	for(size_t order = 0; order < song.orders; order++)
	{
		for(size_t c = 0; c < song.voices.size(); c++)
		{
			const auto p = song.patterns.find({static_cast<uint16>(c), song.arrangement[c * song.orders + order]});
			if(p == song.patterns.end() || !song.opll[song.psgLanes[c].first])
				continue;
			for(const auto &row : p->second)
			{
				if(row.instrument >= 0)
					current[c] = row.instrument;
				(song.voices[c] == FurVoice::PCM ? onDrums : onVoices).insert(current[c]);
			}
		}
	}
	for(size_t i = 0; i < song.instruments.size(); i++)
	{
		auto &ins = song.instruments[i];
		if(ins.type != 13)
			continue;
		if(onVoices.count(static_cast<int>(i)) || !onDrums.count(static_cast<int>(i)))
		{
			ins.opllVolume = ins.volume;
			for(auto &value : ins.volume)
				value = level(value);
		} else
		{
			ins.opllVolume = ins.volume;
		}
	}
}

// Настройки блока FLAG или CFLG: строки «имя=значение».
class FurConfig
{
	std::map<std::string, std::string> m_values;
public:
	explicit FurConfig(const std::string &text)
	{
		for(const auto &line : mpt::split(text, std::string("\n")))
		{
			if(const auto at = line.find('='); at != std::string::npos)
				m_values[line.substr(0, at)] = mpt::trim_right(line.substr(at + 1), std::string("\r"));
		}
	}
	uint8 Get(const char *name, uint8 fallback) const
	{
		const auto at = m_values.find(name);
		if(at == m_values.end())
			return fallback;
		return at->second == "true" ? uint8(1) : at->second == "false" ? uint8(0) : static_cast<uint8>(std::strtoul(at->second.c_str(), nullptr, 10));
	}
};

// Заголовок INF2 (версии с 240) в раскладке прежнего INFO, чтобы дальше песню разбирал
// один код. Число каналов у чипов теперь своё в каждой песне — оно идёт в channelCounts.
bool ConvertFurHeader(FileReader &file, FileReader info, std::vector<std::byte> &out, std::array<uint16, 32> &channelCounts)
{
	std::ostringstream s(std::ios::out | std::ios::binary);
	const auto u8 = [&](unsigned v) { mpt::IO::WriteIntLE<uint8>(s, static_cast<uint8>(std::min(v, 255u))); };
	const auto u16 = [&](unsigned v) { mpt::IO::WriteIntLE<uint16>(s, static_cast<uint16>(v)); };
	const auto u32 = [&](uint32 v) { mpt::IO::WriteIntLE<uint32>(s, v); };
	const auto f32 = [&](float v) { mpt::IO::Write(s, IEEE754binary32LE(v)); };
	const auto text = [&](const std::string &v) { mpt::IO::WriteRaw(s, v.c_str(), v.size() + 1); };

	std::array<std::string, 8> names;  // Песня, автор, система, альбом и то же по-японски
	for(auto &name : names)
	{
		if(!FurString(info, name))
			return false;
	}
	if(!info.CanRead(13))
		return false;
	const float tuning = info.ReadFloatLE();
	const uint8 autoSystem = info.ReadUint8();
	const float master = info.ReadFloatLE();
	const size_t channels = info.ReadUint16LE(), chipCount = info.ReadUint16LE();
	if(!chipCount || chipCount > channelCounts.size() || !info.CanRead(chipCount * 16))
		return false;
	std::array<uint8, 32> chips{};
	std::vector<std::array<float, 3>> levels(chipCount);
	size_t total = 0;
	for(size_t i = 0; i < chipCount; i++)
	{
		const uint16 chip = info.ReadUint16LE();
		channelCounts[i] = info.ReadUint16LE();
		if(!chip || chip > 255 || !channelCounts[i] || channelCounts[i] > 255)
			return false;
		chips[i] = static_cast<uint8>(chip);
		total += channelCounts[i];
		for(auto &level : levels[i])
			level = info.ReadFloatLE();
	}
	if(total != channels)
		return false;
	const uint32 connections = info.ReadUint32LE();
	if(connections > info.BytesLeft() / 4 || !info.Skip(connections * 4u + 1u))
		return false;
	enum Element { SubSong = 1, ChipFlags, AssetDir, Instrument, Wave, Sample, Pattern, Compat, Comments, Groove, NumElements };
	std::array<std::vector<uint32>, NumElements> pointers;
	while(const uint8 type = info.ReadUint8())
	{
		const uint32 count = info.ReadUint32LE();
		std::vector<uint32> list;
		if(count > info.BytesLeft() / 4 || !ReadPointers(info, list, count))
			return false;
		if(type < pointers.size())
			pointers[type] = std::move(list);
	}
	if(pointers[SubSong].empty() || pointers[Instrument].size() > 256 || pointers[Wave].size() > 32768 || pointers[Sample].size() > 32768)
		return false;

	std::string id, compatText, comment;
	if(!pointers[Compat].empty())
	{
		if(auto block = FurBlock(file, pointers[Compat][0], id); id == "CFLG")
			FurString(block, compatText);
	}
	if(!pointers[Comments].empty())
	{
		if(auto block = FurBlock(file, pointers[Comments][0], id); id == "CMNT")
			FurString(block, comment);
	}
	const FurConfig compat(compatText);

	auto sub = FurBlock(file, pointers[SubSong][0], id);
	if(id != "SNG2" || !sub.CanRead(49))
		return false;
	const float tickRate = sub.ReadFloatLE();
	const uint8 arpLength = sub.ReadUint8();
	sub.Skip(1);
	const uint16 rows = sub.ReadUint16LE(), orders = sub.ReadUint16LE();
	const uint8 highlight1 = sub.ReadUint8(), highlight2 = sub.ReadUint8();
	const uint16 tempoN = sub.ReadUint16LE(), tempoD = sub.ReadUint16LE();
	// Длина и всегда шестнадцать скоростей
	const auto readSpeeds = [](FileReader &data, std::array<uint16, 16> &speeds) -> uint8
	{
		const uint8 count = data.ReadUint8();
		for(auto &speed : speeds)
			speed = data.ReadUint16LE();
		return count <= speeds.size() ? count : uint8(0);
	};
	std::array<uint16, 16> speeds{};
	const uint8 speedCount = readSpeeds(sub, speeds);
	std::string subName, subComment;
	std::vector<uint8> layout;
	if(!speedCount || !orders || orders > 256 || !FurString(sub, subName) || !FurString(sub, subComment)
		|| !sub.ReadVector(layout, channels * orders + channels * 3))
		return false;

	u8(0);
	u8(speeds[0]);
	u8(speeds[speedCount > 1 ? 1 : 0]);
	u8(arpLength);
	f32(tickRate);
	u16(rows);
	u16(orders);
	u8(highlight1);
	u8(highlight2);
	u16(static_cast<unsigned>(pointers[Instrument].size()));
	u16(static_cast<unsigned>(pointers[Wave].size()));
	u16(static_cast<unsigned>(pointers[Sample].size()));
	u32(static_cast<uint32>(pointers[Pattern].size()));
	for(const uint8 chip : chips)
		u8(chip);
	for(int i = 0; i < 64; i++)
		u8(i < 32 ? 64 : 0);
	for(size_t i = 0; i < chips.size(); i++)
		u32(i < pointers[ChipFlags].size() ? pointers[ChipFlags][i] : 0);
	text(names[0]);
	text(names[1]);
	f32(tuning);
	// Флаги, которых в блоке нет, стоят по умолчанию (DivCompatFlags::setDefaults).
	struct Flag { const char *name; uint8 value; };
	static constexpr Flag Main[20] = {{"limitSlides", 0}, {"linearPitch", 1}, {"loopModality", 2}, {"properNoiseLayout", 1}, {"waveDutyIsVol", 0}, {"resetMacroOnPorta", 0}, {"legacyVolumeSlides", 0},
		{"compatibleArpeggio", 0}, {"noteOffResetsSlides", 1}, {"targetResetsSlides", 1}, {"arpNonPorta", 0}, {"algMacroBehavior", 0}, {"brokenShortcutSlides", 0}, {"ignoreDuplicateSlides", 0},
		{"stopPortaOnNoteOff", 0}, {"continuousVibrato", 0}, {"brokenDACMode", 0}, {"oneTickCut", 0}, {"newInsTriggersInPorta", 1}, {"arp0Reset", 1}};
	static constexpr Flag Extra[28] = {{"brokenSpeedSel", 0}, {"noSlidesOnFirstTick", 0}, {"rowResetsArpPos", 0}, {"ignoreJumpAtEnd", 0}, {"buggyPortaAfterSlide", 0}, {"gbInsAffectsEnvelope", 1}, {"sharedExtStat", 1},
		{"ignoreDACModeOutsideIntendedChannel", 0}, {"e1e2AlsoTakePriority", 0}, {"newSegaPCM", 1}, {"fbPortaPause", 0}, {"snDutyReset", 0}, {"pitchMacroIsLinear", 1}, {"pitchSlideSpeed", 4}, {"oldOctaveBoundary", 0},
		{"noOPN2Vol", 0}, {"newVolumeScaling", 1}, {"volMacroLinger", 1}, {"brokenOutVol", 0}, {"e1e2StopOnSameNote", 0}, {"brokenPortaArp", 0}, {"snNoLowPeriods", 0}, {"delayBehavior", 2}, {"jumpTreatment", 0},
		{"", 0}, {"disableSampleMacro", 0}, {"brokenOutVol2", 0}, {"oldArpStrategy", 0}};
	static constexpr Flag Late[8] = {{"brokenPortaLegato", 0}, {"brokenFMOff", 0}, {"preNoteNoEffect", 0}, {"oldDPCM", 0}, {"resetArpPhaseOnNewNote", 0}, {"ceilVolumeScaling", 0}, {"oldAlwaysSetVolume", 0}, {"oldSampleOffset", 0}};
	const auto flags = [&](const auto &list) { for(const auto &flag : list) u8(*flag.name ? compat.Get(flag.name, flag.value) : autoSystem); };
	flags(Main);
	for(const auto type : {Instrument, Wave, Sample, Pattern})
	{
		for(const uint32 pointer : pointers[type])
			u32(pointer);
	}
	mpt::IO::WriteRaw(s, layout.data(), layout.size());
	for(size_t i = 0; i < channels * 2; i++)  // Полные и короткие имена каналов
	{
		std::string name;
		FurString(sub, name);
		text(name);
	}
	text(comment);
	f32(master);
	flags(Extra);
	u16(tempoN);
	u16(tempoD);
	text(subName);
	text(subComment);
	const auto extraSongs = std::min<size_t>(pointers[SubSong].size() - 1, 255);
	u8(static_cast<unsigned>(extraSongs));
	for(size_t i = 0; i < 3 + 4 * extraSongs; i++)
		u8(0);
	for(size_t i = 2; i < names.size(); i++)
		text(names[i]);
	for(const auto &level : levels)
	{
		for(const float value : level)
			f32(value);
	}
	u32(0);
	u8(1);
	flags(Late);
	u8(speedCount);
	for(const uint16 speed : speeds)
		u8(speed);
	const auto grooveCount = std::min<size_t>(pointers[Groove].size(), 255);
	u8(static_cast<unsigned>(grooveCount));
	for(size_t i = 0; i < grooveCount; i++)
	{
		auto block = FurBlock(file, pointers[Groove][i], id);
		if(id != "GROV" || !block.CanRead(33))
			return false;
		std::array<uint16, 16> groove{};
		const uint8 count = readSpeeds(block, groove);
		if(!count)
			return false;
		u8(count);
		for(const uint16 speed : groove)
			u8(speed);
	}
	const std::string data = s.str();
	out.assign(reinterpret_cast<const std::byte *>(data.data()), reinterpret_cast<const std::byte *>(data.data()) + data.size());
	return true;
}

bool ParseFUR(FileReader &file, FurSong &song, bool loadPatterns)
{
	if(!file.CanRead(16))
		return false;
	const uint16 version = file.ReadUint16LE();
	file.Skip(2);
	const auto infoPointer = file.ReadUint32LE();
	std::string id;
	auto info = FurBlock(file, infoPointer, id);
	std::vector<std::byte> converted;
	std::array<uint16, 32> channelCounts{};
	if(version >= 240 && id == "INF2")
	{
		if(!ConvertFurHeader(file, info, converted, channelCounts))
			return false;
		info = FileReader(mpt::as_span(converted));
		id = "INFO";
	}
	if(version < 46 || id != "INFO" || !info.CanRead(248))
		return false;
	song.timeBase = info.ReadUint8() + 1u;
	const unsigned firstSpeed = info.ReadUint8(), secondSpeed = info.ReadUint8();
	song.arpLength = info.ReadUint8();
	song.tickRate = info.ReadFloatLE();
	song.rows = info.ReadUint16LE();
	song.orders = info.ReadUint16LE();
	song.highlight1 = info.ReadUint8();
	song.highlight2 = info.ReadUint8();
	const auto instrumentCount = info.ReadUint16LE(), waveCount = info.ReadUint16LE(), sampleCount = info.ReadUint16LE();
	const auto patternCount = info.ReadUint32LE();
	if(!song.rows || song.rows > 256 || !song.orders || song.orders > 256 || instrumentCount > 256 || sampleCount > 32768 || waveCount > 32768
		|| patternCount > 65536 || !std::isfinite(song.tickRate) || song.tickRate <= 0)
		return false;

	auto &voices = song.voices;
	std::vector<uint8> chipSlots;
	int firstOplSlot = -1;
	bool playable = false;
	uint8 ayChips = 0;
	std::array<uint8, 32> chips{}, chipEntry{};  // chipEntry — какой записью файла описан чип
	{
		std::array<uint8, 32> stored{};
		if(!info.ReadArray(stored))
			return false;
		// Старые файлы хранят два чипа одной записью: Mega Drive и YM2151 с SegaPCM
		size_t slot = 0;
		for(size_t entry = 0; entry < stored.size() && slot < chips.size(); entry++)
		{
			const uint8 first = stored[entry] == 0x02 ? 0x83 : stored[entry] == 0x42 ? 0xa0 : stored[entry] == 0x08 ? 0x82 : stored[entry];
			chipEntry[slot] = static_cast<uint8>(entry);
			chips[slot++] = first;
			if(first == stored[entry] || slot == chips.size())
				continue;
			chipEntry[slot] = static_cast<uint8>(entry | 0x80);
			chips[slot++] = first == 0x82 ? 0xa9 : 0x03;
		}
		song.chips = chips;
	}
	for(size_t i = 0; i < 32; i++)
	{
		const auto chip = chips[i];
		uint8 channels = 0;
		const char *name = "";
		uint8 pcmTail = 0;  // Каналы сэмплов после голосов OPL
		FurVoice voice = FurVoice::PCM;
		const FurSampledChip *sampled = nullptr;
		const auto opnChip = std::find_if(std::begin(FurOPNChips), std::end(FurOPNChips), [&](const auto &c) { return c.id == chip; });
		if(opnChip != std::end(FurOPNChips))
			song.opn[i] = &*opnChip;
		const FurOPNChip *opn = song.opn[i];
		switch(opn ? uint8(0) : chip)
		{
		case 0x83: channels = 6; name = "YM2612"; voice = FurVoice::OPN2; break;
		// Расширенный канал 3: FM 1, FM 2, четыре оператора FM 3, FM 4–6.
		case 0xa0: channels = 9; name = "YM2612"; voice = FurVoice::OPN2; break;
		// То же и канал таймера CSM; вместо шестого канала — два канала ЦАПа; всё вместе.
		case 0xc1: channels = 10; name = "YM2612"; voice = FurVoice::OPN2; break;
		case 0xbe: channels = 7; name = "YM2612"; voice = FurVoice::OPN2; break;
		case 0xbd: channels = 11; name = "YM2612"; voice = FurVoice::OPN2; break;
		case 0x03: channels = 4; name = "PSG"; voice = FurVoice::PSG; break;
		case 0x82: channels = 8; name = "YM2151"; voice = FurVoice::OPM; break;
		// YM2414 (OPZ): каналы и эффекты как у YM2151, звук — инструменты типа 19.
		case 0x98: channels = 8; name = "YM2414"; voice = FurVoice::OPM; break;
		case 0x80: channels = 3; name = "AY"; voice = FurVoice::PSG; break;
		case 0x8f: channels = 9; name = "OPL"; voice = FurVoice::OPL; break;
		case 0x90: channels = 9; name = "OPL2"; voice = FurVoice::OPL; break;
		// YM2413: голоса играет OPL, ударные — сэмплы.
		case 0x89: channels = 9; name = "OPLL"; voice = FurVoice::OPL; song.opll[i] = true; break;
		case 0xa7: channels = 11; name = "OPLL"; voice = FurVoice::OPL; song.opll[i] = true; break;
		// VRC7: шесть голосов OPLL со своим набором тембров.
		case 0x9d: channels = 6; name = "VRC7"; voice = FurVoice::OPL; song.opll[i] = song.vrc7 = true; break;
		case 0x91: channels = 18; name = "OPL3"; voice = FurVoice::OPL; break;
		case 0xd1: channels = 18; name = "ESFM"; voice = FurVoice::OPL; break;
		// Режим ударных: последние пять каналов — бочка (обычный голос FM)
		// и четыре ударных режима ритма.
		case 0xa2: channels = 11; name = "OPL"; voice = FurVoice::OPL; break;
		case 0xa3: channels = 11; name = "OPL2"; voice = FurVoice::OPL; break;
		case 0xa4: channels = 20; name = "OPL3"; voice = FurVoice::OPL; break;
		// Y8950 — OPL с каналом ADPCM, OPL4 — OPL3 с 24 каналами сэмплов.
		case 0xb2: channels = 10; pcmTail = 1; name = "Y8950"; voice = FurVoice::OPL; break;
		case 0xb3: channels = 12; pcmTail = 1; name = "Y8950"; voice = FurVoice::OPL; break;
		case 0xae: channels = 42; pcmTail = 24; name = "OPL4"; voice = FurVoice::OPL; break;
		case 0xaf: channels = 44; pcmTail = 24; name = "OPL4"; voice = FurVoice::OPL; break;
		case 0: break;
		default:
		{
			const auto known = std::find_if(std::begin(FurSampledChips), std::end(FurSampledChips), [&](const auto &c) { return c.id == chip; });
			if(known == std::end(FurSampledChips))
				return false;
			name = known->name;
			sampled = known;
			for(const auto &group : known->groups)
				channels += group.channels;
			break;
		}
		}
		if(opn)
		{
			channels = opn->Channels();
			name = opn->name;
			voice = FurVoice::OPN2;
			// Частота SSG и делитель ADPCM-A; флаги чипа ниже их уточнят.
			song.fixedClock[i] = opn->opn() ? 3579545 : 8000000;
			song.ay[i] = {song.fixedClock[i] / (opn->opn() ? 2 : 4), true, ayChips++};
			song.ay[i].gainDb = opn->opn() ? 0.0 : 2.4;
		}
		if(channelCounts[i])
			channels = static_cast<uint8>(channelCounts[i]);
		playable |= channels != 0;
		if(chip == 0x80)
			song.ay[i] = {PSGPatch::AYDefaultClock, false, ayChips++};
		if(chip == 0xaa || chip == 0xab)
		{
			song.fixedMSM6295[i] = chip == 0xaa;
			song.fixedClock[i] = chip == 0xaa ? 1000000 : 4000000;
		}
		const uint8 oplChip = (chip == 0x8f || chip == 0xa2 || chip == 0xb2 || chip == 0xb3) ? 1 : (chip == 0x90 || chip == 0xa3 || song.opll[i]) ? 2 : (chip == 0x91 || chip == 0xa4 || chip == 0xae || chip == 0xaf) ? 3 : (chip == 0xd1) ? OplChipESFM : 0;
		const bool oplDrums = chip == 0xa2 || chip == 0xa3 || chip == 0xa4 || chip == 0xa7 || chip == 0xb3 || chip == 0xaf;
		if(channels)
			chipSlots.push_back(static_cast<uint8>(i));
		if(voice == FurVoice::OPN2)
			song.fmChips[0]++;
		else if(chip == 0x82)
			song.fmChips[1]++;
		else if(chip == 0x98)
			song.fmChips[2]++;
		if(oplChip && oplDrums && !song.opll[i])
			song.oplDrumChip[i] = oplChip;
		if(oplChip && firstOplSlot < 0)
			firstOplSlot = static_cast<int>(i);
		for(uint8 c = 0; opn && c < channels; c++)
		{
			static constexpr const char *RhythmNames[] = {"Kick", "Snare", "Top", "HiHat", "Tom", "Rim"};
			const int ownLanes = opn->fm + (opn->extended ? 3 : 0), fmLanes = ownLanes + (opn->csm ? 1 : 0), ext = opn->extended - 1;
			FurPcmVoice pcm;
			int8 fm = -1, op = -1;
			uint8 lane = c;
			std::string channelName = std::string(name) + " ";
			if(c < fmLanes)
			{
				if(opn->extended && c >= ext && c < ext + 4)
					op = static_cast<int8>(c - ext);
				else if(c >= ownLanes)
					op = FurCSMLane;
				fm = static_cast<int8>(op >= 0 ? 2 : (opn->extended && c > ext) ? c - 3 : c);
				voices.push_back(FurVoice::OPN2);
				channelName += op == FurCSMLane ? "CSM" : op >= 0 ? std::to_string(opn->extended) + " OP" + std::to_string(op + 1) : std::to_string(fm + 1);
			} else if(c < fmLanes + 3)
			{
				lane = static_cast<uint8>(c - fmLanes);
				voices.push_back(FurVoice::PSG);
				channelName += "SSG " + std::to_string(lane + 1);
			} else
			{
				lane = static_cast<uint8>(c - fmLanes - 3);
				voices.push_back(FurVoice::PCM);
				pcm = lane >= opn->percussion ? FurADPCMBVoice : opn->rhythm() ? FurRhythmVoice : FurADPCMAVoice;
				pcm.sampleScale = pcm.wave == FurWave::Sample;
				channelName += lane >= opn->percussion ? "ADPCM-B" : opn->rhythm() ? RhythmNames[lane] : "ADPCM-A " + std::to_string(lane + 1);
			}
			song.psgLanes.emplace_back(static_cast<uint8>(i), lane);
			song.pcm.push_back(pcm);
			song.fmChannel.push_back(fm);
			song.extOp.push_back(op);
			song.oplChip.push_back(0);
			song.channelNames.push_back(std::move(channelName));
		}
		for(uint8 c = 0; !opn && c < channels; c++)
		{
			const bool noise = voice == FurVoice::PSG && c == 3;
			const bool ext = chip == 0xa0 || chip == 0xc1 || chip == 0xbd;
			const bool csm = (chip == 0xc1 && c == 9) || (chip == 0xbd && c == 10), tail = c >= channels - pcmTail;
			const int8 op = csm ? FurCSMLane : (ext && c >= 2 && c < 6) ? static_cast<int8>(c - 2) : int8(-1);
			// Второй канал ЦАПа — такой же шестой голос.
			const int8 fm = voice != FurVoice::OPN2 ? int8(-1) : std::min<int8>(!ext ? static_cast<int8>(c) : op >= 0 ? int8(2) : static_cast<int8>(c < 2 ? c : c - 3), 5);
			// Ударные режима ритма: SD, TT, CY, HH (бочка играет как голос FM).
			const int drum = (oplDrums && !tail) ? static_cast<int>(c) - (channels - pcmTail - 5) : -1;
			static constexpr const char *OPLDrumNames[] = {"Kick", "Snare", "Tom", "Top", "HiHat"};
			voices.push_back(noise ? FurVoice::Noise : (tail || drum >= (chip == 0xa7 ? 0 : 1)) ? FurVoice::PCM : voice);
			song.psgLanes.emplace_back(static_cast<uint8>(i), c);
			FurPcmVoice pcm;
			if(chip == 0xa7 && drum >= 0)
				pcm = FurOPLLDrumVoice;
			else if(drum >= 1)
				pcm = FurOPLDrumVoice;
			else if(tail)
				pcm = pcmTail == 1 ? FurADPCMBVoice : FurOPL4Voice, pcm.sampleScale = true;
			if(sampled)
			{
				uint8 at = c;
				for(const auto &group : sampled->groups)
				{
					if(group.channels)
						pcm = group.voice;  // Каналов больше обычного — играют как последние
					if(at < group.channels)
					{
						pcm = group.voice;
						break;
					}
					at -= group.channels;
				}
				pcm.sampleScale = std::find(std::begin(FurSampleScaleChips), std::end(FurSampleScaleChips), chip) != std::end(FurSampleScaleChips);
				if(chip == 0xe0)
					pcm.ownType = 40, pcm.ownScale = 16383;
				else if(chip == 0xb1)
					pcm.ownType = 27, pcm.ownScale = 4095;
				if(chip == 0xbf)
					pcm.toneClock = 3072000.0 / 32.0, pcm.maxPeriod = 1023;
				else if((chip == 0x06 || chip == 0xf1) && c < 3)
					pcm.toneClock = 1789773.0 / (c < 2 ? 16.0 : 32.0), pcm.maxPeriod = 2047;
				else if(chip == 0x9a)
					pcm.toneClock = 1789773.0 / 16.0, pcm.maxPeriod = 65535;
				else if(chip == 0x88 && c == 2)
					pcm.tuning = 2.0;  // Пила VRC6 у Furnace звучит октавой выше ноты
				else if(chip == 0xe3 && c < 2)
					pcm.toneClock = 125000.0, pcm.maxPeriod = 2047;
				else if(chip == 0x94 || chip == 0xf5)
					pcm.parts = c;  // От частоты чипа идут только голоса 1 и 3
				else if(chip == 0xcb)
					pcm.toneClock = 17897725.0 / 2048.0, pcm.maxPeriod = 63;
			}
			song.pcm.push_back(pcm);
			song.fmChannel.push_back(fm);
			song.extOp.push_back(op);
			song.oplChip.push_back(tail ? uint8(0) : oplChip);
			if(csm)
				song.channelNames.push_back(std::string(name) + " CSM");
			else if(tail)
				song.channelNames.push_back(std::string(name) + (pcmTail == 1 ? std::string(" ADPCM") : " PCM " + std::to_string(c - (channels - pcmTail) + 1)));
			else if(drum >= 0)
				song.channelNames.push_back(std::string(name) + " " + OPLDrumNames[drum]);
			else
				song.channelNames.push_back(noise ? "PSG Noise" : op >= 0 ? std::string(name) + " 3 OP" + std::to_string(op + 1) : std::string(name) + " " + ((chip == 0xbe || chip == 0xbd) && fm == 5 ? (c == channels - (chip == 0xbd ? 2 : 1) ? std::string("PCM 2") : std::string("6")) : std::to_string(fm >= 0 ? fm + 1 : c + 1)));
		}
	}
	if(voices.empty() || voices.size() + 1 > MAX_BASECHANNELS || !playable)
		return false;
	std::array<uint16, 32> chipGains{};
	// OPL4: регистры смешения FM и сэмплов, по 3 дБ на шаг, 7 — без ослабления.
	// Furnace пишет их с версии 242, раньше оба стояли на 7.
	std::array<std::array<uint8, 2>, 32> opl4Mix;
	opl4Mix.fill({version < 242 ? uint8(7) : uint8(4), 7});
	std::array<int8, 32> entryGains{};
	for(auto &gain : entryGains)
		gain = info.ReadInt8();
	for(size_t slot = 0; slot < chipGains.size(); slot++)
	{
		int gain = std::abs(static_cast<int>(entryGains[chipEntry[slot] & 31])) * 4;
		if((chipEntry[slot] & 0x80) && chips[slot] == 0x03)
			gain = gain * 3 / 8;
		if(version < 59 && chips[slot] == 0x06)
			gain /= 4;
		chipGains[slot] = static_cast<uint16>(gain);
	}
	if(!info.Skip(32))
		return false;
	if(firstOplSlot >= 0)
		song.oplGain = chipGains[firstOplSlot];
	std::array<uint32, 32> entryFlags{}, chipFlags{};
	for(auto &offset : entryFlags)
		offset = info.ReadUint32LE();
	for(size_t slot = 0; slot < chipFlags.size(); slot++)
		chipFlags[slot] = entryFlags[chipEntry[slot] & 31];
	const size_t firstOPN2 = std::find_if(chips.begin(), chips.end(), [](uint8 chip) { return chip == 0x83 || chip == 0xa0; }) - chips.begin();
	if(firstOPN2 < chipFlags.size() && (version >= 231 || (version < 119 && (chipFlags[firstOPN2] & 0x80000000))))
		song.fmDac = FMDac::YM2612;
	if(version >= 119)
	{
		for(size_t chip = 0; chip < chipFlags.size(); chip++)
		{
			if(!chipFlags[chip])
				continue;
			auto data = FurBlock(file, chipFlags[chip], id);
			if(id != "FLAG")
				continue;
			std::string settings;
			FurString(data, settings);
			const auto number = [&](const char *key) -> uint32
			{
				const auto at = settings.find(std::string(key) + "=");
				return at == std::string::npos ? 0 : static_cast<uint32>(std::strtoul(settings.c_str() + at + std::strlen(key) + 1, nullptr, 10));
			};
			if(chips[chip] == 0xae && version >= 242)
			{
				const auto mix = [&](const char *left, const char *right, uint8 &value)
				{
					if(settings.find(std::string(left) + "=") != std::string::npos && settings.find(std::string(right) + "=") != std::string::npos)
						value = static_cast<uint8>((std::min<uint32>(number(left), 7) + std::min<uint32>(number(right), 7) + 1) / 2);
				};
				mix("fmMixL", "fmMixR", opl4Mix[chip][0]);
				mix("pcmMixL", "pcmMixR", opl4Mix[chip][1]);
			}
			if(const FurOPNChip *opn = song.opn[chip])
			{
				song.SetOPNClock(chip, *opn, number("clockSel"), number("customClock"), number("prescale"));
				const uint32 ssg = settings.find("ssgVol=") == std::string::npos ? 128 : number("ssgVol"), fm = settings.find("fmVol=") == std::string::npos ? 256 : number("fmVol");
				song.ay[chip].gainDb = 20.0 * std::log10(std::max(ssg, 1u) * 2.0 / std::max(fm, 1u)) + (opn->opn() ? 0.0 : 2.4);
			} else if(song.fixedClock[chip])
			{
				static constexpr uint32 Clocks6258[] = {4000000, 4096000, 8000000, 8192000};
				static constexpr uint32 Clocks6295[] = {1000000, 1056000, 4000000, 4224000, 3579545, 1789773, 1022727, 894886, 2000000, 2112000, 875000, 937500, 1500000, 3000000, 1193182, 3200000};
				const uint32 selected = number("clockSel"), custom = number("customClock");
				const auto clocks = song.fixedMSM6295[chip] ? mpt::span<const uint32>(Clocks6295) : mpt::span<const uint32>(Clocks6258);
				song.fixedClock[chip] = custom ? custom : clocks[selected < clocks.size() ? selected : 0];
				song.fixedRateSelected[chip] = settings.find("rateSel=true") != std::string::npos;
			}
			// Выход YM2612 — первой микросхемы песни: у нас он один на все.
			if(firstOPN2 == chip)
				song.fmDac = settings.find("chipType=") == std::string::npos ? (settings.find("ladderEffect=true") != std::string::npos ? FMDac::YM2612 : settings.find("ladderEffect=") != std::string::npos ? FMDac::YM3438 : song.fmDac)
					: number("chipType") == 1 ? FMDac::YM2612 : number("chipType") == 2 ? FMDac::YMF276 : FMDac::YM3438;
			if(auto &ay = song.ay[chip]; ay.clock && !song.opn[chip])
			{
				// DivPlatformAY8910::setFlags.
				static constexpr uint32 Clocks[] = {PSGPatch::AYDefaultClock, 1773447, 1750000, 2000000, 1500000, 1000000, 894886, 1662607, 831303, 1108405, 2097152, 3579545, 3600000, 1250000, 1536000, 1996800};
				const uint32 selected = number("clockSel"), custom = number("customClock");
				ay.clock = custom ? custom : selected < std::size(Clocks) ? Clocks[selected] : PSGPatch::AYDefaultClock;
				ay.ym = number("chipType") == 1;
				if(ay.ym && settings.find("halfClock=true") != std::string::npos)
					ay.clock /= 2;
			}
			const auto level = [&](const std::string &key, int fallback) -> double
			{
				const auto at = settings.find(key + "=");
				return at == std::string::npos ? fallback : std::clamp<long>(std::strtol(settings.c_str() + at + key.size() + 1, nullptr, 10), -128, 127);
			};
			if(chips[chip] == 0x87 && settings.find("echo=true") != std::string::npos)
			{
				const auto signedByte = [&](const std::string &key, int fallback) { return static_cast<int8>(level(key, fallback)); };
				FurSong::Echo echo;
				echo.chip = chip;
				echo.mask = number("echoMask");
				echo.delay = number("echoDelay") & 15;
				echo.feedback = signedByte("echoFeedback", 0);
				echo.volumeL = signedByte("echoVolL", 127);
				echo.volumeR = signedByte("echoVolR", 127);
				for(size_t tap = 0; tap < echo.filter.size(); tap++)
					echo.filter[tap] = signedByte("echoFilter" + std::to_string(tap), tap ? 0 : 127);
				song.echoes.push_back(echo);
			}
			if(chips[chip] == 0xb5 && settings.find("echo=true") != std::string::npos)
			{
				const double rate = std::clamp(number("customClock") ? number("customClock") : number("clockSel") ? 1190000u : 1236000u, 100000u, 8000000u) / 4.0;
				FurSong::UnitEcho echo;
				echo.chip = chip;
				// Левый и правый отсчёты лежат в буфере чипа вперемежку
				echo.delayMs = (1 + (number("echoDelay") & 63)) * 64.0 * (1 + (number("echoResolution") & 15)) * 4.0 * 1000.0 / rate;
				echo.feedback = (number("echoFeedback") & 15) / 16.0;
				echo.volume = static_cast<int8>(number("echoVol") & 0xFF) / 256.0;
				echo.swap = settings.find("swapEcho=true") != std::string::npos;
				song.unitEchoes.push_back(echo);
			}
			// Шкала громкости, которую чипу выбирают настройками песни
			const bool amigaVolume = settings.find("amigaVol=true") != std::string::npos;
			for(size_t c = 0; c < song.pcm.size(); c++)
			{
				if(song.psgLanes[c].first != chip || song.voices[c] != FurVoice::PCM)
					continue;
				auto &pcm = song.pcm[c];
				if(chips[chip] == 0xc0 && number("volMax"))
					pcm.maxVolume = std::min<uint32>(number("volMax"), 255);
				if(chips[chip] == 0xc0 && settings.find("volMult=") != std::string::npos)
					pcm.levelDb -= 20.0 * std::log10(std::clamp(std::strtod(settings.c_str() + settings.find("volMult=") + 8, nullptr), 0.01, 1.0));
				if(chips[chip] == 0xbc)
				{
					const uint32 custom = number("customClock"), group = song.psgLanes[c].second >= 4 ? 4 : 0;
					const auto detune = settings.find("detune=");
					pcm.tuning = std::clamp(((custom ? custom : 2119040) + (detune == std::string::npos ? 0 : std::strtol(settings.c_str() + detune + 7, nullptr, 10)) * 1024.0) / 2119040.0, 0.05, 16.0);
					uint32 parts = 0;
					for(uint32 foot = 0; foot < 4; foot++)
					{
						const std::string key = "partVolume" + std::to_string(group + foot);
						parts |= std::min(settings.find(key + "=") == std::string::npos ? 255u : number(key.c_str()), 255u) << (foot * 8);
					}
					pcm.parts = static_cast<int>(parts);
				}
				if(chips[chip] == 0xb5)
					pcm.chipRate = std::clamp(number("customClock") ? number("customClock") : number("clockSel") ? 1190000u : 1236000u, 100000u, 8000000u) / 4.0;
				if(chips[chip] == 0x87)
					pcm.levelDb -= 20.0 * std::log10(std::clamp((254.0 - level("volScaleL", 0) - level("volScaleR", 0)) / 254.0, 0.01, 1.0));
				if(chips[chip] == 0xb1 && amigaVolume)
					pcm.maxVolume = pcm.ownScale = 64, pcm.dbStep = 0.0;
			}
			song.noEasyNoise[chip] = settings.find("noEasyNoise=true") != std::string::npos;
			song.noPhaseReset[chip] = settings.find("noPhaseReset=true") != std::string::npos;
			song.noExtMacros[chip] = settings.find("noExtMacros=true") != std::string::npos;
			song.brokenPitch[chip] = settings.find("brokenPitch=true") != std::string::npos;
		}
	}
	else
	{
		// До версии 119 вместо указателей на блоки FLAG лежали сами флаги чипа.
		for(size_t chip = 0; chip < chipFlags.size(); chip++)
		{
			if(const FurOPNChip *opn = song.opn[chip])
				song.SetOPNClock(chip, *opn, opn->opn() ? chipFlags[chip] & 31 : opn->rhythm() ? chipFlags[chip] & 31 : chipFlags[chip] & 0xFF, 0, (opn->opn() || opn->rhythm()) ? (chipFlags[chip] >> 5) & 3 : 0);
		}
	}
	if(version < 125)
		song.noExtMacros.fill(true);
	// До версии 176 слайды и макрос высоты у YM2151 и YM2414 шли вдвое быстрее.
	if(version < 176)
		song.brokenPitch.fill(true);
	if(!FurString(info, song.title) || !FurString(info, song.author) || !info.CanRead(4))
		return false;
	// Строй песни: частота A4. Он раньше пропускался, а у Furnace он двигает
	// все голоса микросхем — в `death egg alt 2` стоит 448 Гц, и каждый голос FM
	// и PSG звучал у нас на 31 цент ниже, в `athletic rrt` 435 Гц — на 20 выше.
	// Сэмплов строй не касается: их высоту задаёт их собственная частота.
	const float furTuning = info.ReadFloatLE();
	song.tuningRatio = (furTuning >= 50.0f && furTuning <= 3520.0f) ? furTuning / 440.0 : 1.0;
	if(!info.ReadArray(song.compat))
		return false;
	std::vector<uint32> instrumentOffsets, waveOffsets, sampleOffsets, patternOffsets;
	if(!ReadPointers(info, instrumentOffsets, instrumentCount) || !ReadPointers(info, waveOffsets, waveCount)
		|| !ReadPointers(info, sampleOffsets, sampleCount) || !ReadPointers(info, patternOffsets, patternCount))
		return false;
	std::vector<uint8> columns;
	if(!info.ReadVector(song.arrangement, voices.size() * song.orders) || !info.ReadVector(columns, voices.size()))
		return false;
	if(!info.Skip(voices.size() * 2))
		return false;
	for(auto &name : song.channelNames)
	{
		std::string custom;
		if(!FurString(info, custom))
			return false;
		if(!custom.empty())
			name = std::move(custom);
	}
	for(size_t i = 0; i < voices.size(); i++)
	{
		std::string shortName;
		if(!FurString(info, shortName))
			return false;
	}
	FurString(info, song.comment);
	song.master = version >= 59 ? info.ReadFloatLE() : 2.0f;
	if(version >= 70)
		info.ReadArray(song.extraCompat);
	song.extVolumeFlags = FMLfoExt3FullVolume;
	if(version < 99 || !song.extraCompat[16])
	{
		song.extVolumeFlags |= FMLfoExt3LinearVolume;
		song.fmVolumeFlags = FMLfoLinearVolume;
	}
	const auto virtualNumerator = info.ReadUint16LE(), virtualDenominator = info.ReadUint16LE();
	if(virtualNumerator && virtualDenominator)
	{
		song.virtualTempoN = virtualNumerator;
		song.virtualTempoD = virtualDenominator;
	}
	std::string subsongName, subsongComment;
	if(version >= 95)
	{
		FurString(info, subsongName);
		FurString(info, subsongComment);
		song.extraSubsongs = info.ReadUint8();
		info.Skip(3 + 4 * song.extraSubsongs);
	}
	if(version >= 103)
		for(int i = 0; i < 6; i++)
		{
			std::string metadata;
			FurString(info, metadata);
		}
	for(size_t c = 0; c < song.pcm.size(); c++)
	{
		if(const size_t chip = song.psgLanes[c].first; chip < chips.size() && chips[chip] == 0xae && song.voices[c] == FurVoice::PCM)
			song.pcm[c].levelDb += 3.0 * (opl4Mix[chip][0] - opl4Mix[chip][1]);
	}
	song.speeds = {static_cast<uint8>(std::max(1u, firstSpeed)), static_cast<uint8>(std::max(1u, secondSpeed))};
	// INFO includes a speed sequence and groove table in newer Furnace revisions.
	if(version >= 135)
	{
		if(!info.CanRead(12 * chipSlots.size()))
			return false;
		for(uint8 slot : chipSlots)
		{
			const auto gain = info.ReadFloatLE();
			if(std::isfinite(gain))
				chipGains[slot] = static_cast<uint16>(std::lround(std::clamp(std::abs(gain), 0.0f, 10.0f) * 256.0f));
				if(chips[slot] == 0xae)
					chipGains[slot] = static_cast<uint16>(std::lround(chipGains[slot] * std::pow(10.0, (opl4Mix[slot][0] - 7) * 3.0 / 20.0)));
			info.Skip(8);
		}
		if(firstOplSlot >= 0)
			song.oplGain = chipGains[firstOplSlot];
		const auto patchCount = info.ReadUint32LE();
		if(patchCount > info.BytesLeft() / 4 || !info.Skip(patchCount * 4u))
			return false;
	}
	// Громкость чипов друг относительно друга. Опорный — первый чип, который
	// играет сам движок: его уровень, как и раньше, не трогаем.
	{
		// new YM2612/SN volumes (fur.cpp): до версии 137 громкость этих чипов в файле больше.
		const auto volumeDb = [&](size_t slot, double divide) { return 20.0 * std::log10(std::max<double>(chipGains[slot], 1.0) / 256.0 / (version < 137 ? divide : 1.0)); };
		double reference = 3.6;
		// Все песни приводятся к одному уровню: на 3,5 дБ тише Furnace, как YM2612
		double trim = -7.2;
		for(size_t c = 0; c < voices.size(); c++)
		{
			const size_t slot = song.psgLanes[c].first;
			if(voices[c] == FurVoice::PCM || (voices[c] == FurVoice::PSG && song.ay[slot].clock))
				continue;
			reference = voices[c] == FurVoice::OPM ? 3.6 - volumeDb(slot, 1.0) : voices[c] == FurVoice::OPN2 ? -3.3 - volumeDb(slot, 2.0) : ((version < 137 || voices[c] == FurVoice::OPL) ? 0.0 : -3.6) - volumeDb(slot, 1.5);
			reference = std::clamp(reference, -60.0, 60.0);
			const FurOPNChip *opn = song.opn[slot];
			trim = voices[c] == FurVoice::OPM ? -7.2 : !opn ? 0.0 : opn->opn() ? -3.6 : -9.4;
			// Половина уровня в старых файлах — только у YM2612
			if(opn && version < 137)
				trim += 6.0;
			song.loudness = voices[c] == FurVoice::OPM ? 3.6 - reference : voices[c] == FurVoice::OPN2 ? -3.3 - reference : ((version < 137 || voices[c] == FurVoice::OPL) ? 0.0 : -3.6) - reference;
			break;
		}
		if(version >= 137)
		{
			// Во сколько голос движка выходит против Furnace при громкости чипа 1 (дБ)
			const auto offset = [](size_t kind) { return kind == ChipOPN2 ? -3.5 : kind == ChipPSG ? -8.7 : 3.6; };
			double target = 0.0;
			std::array<bool, ChipKinds> seen{};
			for(size_t c = 0; c < voices.size(); c++)
			{
				const size_t slot = song.psgLanes[c].first;
				if(voices[c] == FurVoice::PCM || voices[c] == FurVoice::OPL || song.ay[slot].clock)
					continue;
				const size_t kind = voices[c] == FurVoice::OPN2 ? ChipOPN2 : voices[c] != FurVoice::OPM ? ChipPSG : chips[slot] == 0x98 ? ChipOPZ : ChipOPM;
				if(std::none_of(seen.begin(), seen.end(), [](bool b) { return b; }))
					target = kind == ChipPSG ? -3.6 : offset(kind);
				if(!seen[kind])
					song.chipLevel[kind] = volumeDb(slot, 1.0) - song.loudness + target - offset(kind);
				seen[kind] = true;
			}
		}
		song.loudness += trim;
		// Громкость YM2413 входит в уровень голосов OPL (BuildFurSong), и остальные
		// чипы стоят к нему в полных единицах.
		if(std::any_of(song.opll.begin(), song.opll.end(), [](bool b) { return b; }))
		{
			reference = 0.0;
			for(size_t c = 0; c < voices.size(); c++)
			{
				if(voices[c] == FurVoice::PSG && !song.ay[song.psgLanes[c].first].clock)
					song.opllPSGGain = std::max<uint16>(chipGains[song.psgLanes[c].first], 1);
				if(song.opll[song.psgLanes[c].first])
					song.opllDrumGain = std::clamp(-FurOPLLDrumVoice.levelDb + volumeDb(song.psgLanes[c].first, 1.0), -48.0, 18.0);
			}
		}
		for(size_t c = 0; c < voices.size(); c++)
		{
			const size_t slot = song.psgLanes[c].first;
			if(voices[c] == FurVoice::PCM)
				song.pcm[c].gainDb = std::clamp(reference - song.pcm[c].levelDb + volumeDb(slot, 1.0), -48.0, 18.0);
			else if(voices[c] == FurVoice::PSG && song.ay[slot].clock && !song.opn[slot])
				song.ay[slot].gainDb = std::clamp(reference - 0.8 + volumeDb(slot, 1.0), -48.0, 18.0);
		}
		// У чипа OPN все части идут через одну громкость: их уровни — против его FM.
		for(size_t c = 0; c < voices.size(); c++)
		{
			const size_t slot = song.psgLanes[c].first;
			if(voices[c] == FurVoice::PCM && song.opn[slot])
				song.pcm[c].gainDb = std::clamp(-song.pcm[c].levelDb, -48.0, 18.0);
		}
	}
	if(version >= 136) info.Skip(1);
	if(version >= 138)
	{
		std::array<uint8, 8> compat138{};
		if(!info.ReadArray(compat138))
			return false;
		if(version >= 188 && compat138[5])
		{
			song.extVolumeFlags |= FMLfoExt3CeilVolume;
			if(song.fmVolumeFlags)
				song.fmVolumeFlags |= FMLfoCeilVolume;
		}
	}
	if(version >= 139)
	{
		const auto count = info.ReadUint8();
		std::array<uint8, 16> sequence{};
		if(!count || count > sequence.size() || !info.ReadArray(sequence) || !info.CanRead(1))
			return false;
		song.speeds.assign(sequence.begin(), sequence.begin() + count);
		const auto grooveCount = info.ReadUint8();
		for(size_t i = 0; i < grooveCount; i++)
		{
			const auto length = info.ReadUint8();
			if(!length || length > sequence.size() || !info.ReadArray(sequence))
				return false;
			song.grooves.emplace_back(sequence.begin(), sequence.begin() + length);
		}
	}
	// Поведение задержки ноты Furnace выбирает по файлу: 0 отбрасывает задержку
	// от скорости и больше, 1 только больше скорости, 2 не отбрасывает ничего.
	// У версий ниже 110 он принудительно ставит 1, у остальных читает байт из
	// блока совместимости. Отброшенная задержка не роняет ноту: она играет на
	// своей строке сразу, потому что Furnace просто не откладывает строку.
	song.delayBehavior = (version >= 110) ? song.extraCompat[22] : 1;
	// Настройки, которых в старом файле ещё нет, Furnace ставит сам (fur.cpp).
	const auto absent = [version](uint16 since, uint8 &flag, uint8 value)
	{
		if(version < since)
			flag = value;
	};
	absent(47, song.compat[10], 0);
	absent(47, song.compat[11], 0);
	absent(49, song.compat[12], 1);
	absent(50, song.compat[13], 0);
	absent(62, song.compat[14], 1);
	absent(62, song.compat[15], 0);
	absent(64, song.compat[16], 0);
	absent(65, song.compat[17], 0);
	absent(66, song.compat[18], 0);
	absent(69, song.compat[19], 0);
	absent(71, song.extraCompat[1], 0);
	absent(71, song.extraCompat[2], 0);
	absent(71, song.extraCompat[3], 1);
	absent(72, song.extraCompat[4], 1);
	absent(72, song.extraCompat[5], 0);
	absent(78, song.extraCompat[6], 0);
	absent(83, song.extraCompat[7], 1);
	absent(83, song.extraCompat[8], 0);
	absent(84, song.extraCompat[9], 0);
	absent(86, song.extraCompat[11], 1);
	absent(90, song.extraCompat[12], 0);
	absent(94, song.extraCompat[13], 4);
	// volMacroLinger появился в 99.
	if(version < 99)
		song.extraCompat[17] = 0;
	// fbPortaPause и oldOctaveBoundary у старых версий Furnace включает сам.
	if(version < 85)
		song.extraCompat[10] = 1;
	if(version < 97)
		song.extraCompat[14] = 1;
	if(version < 113)
		song.extraCompat[23] = 1;
	song.noteMapNotes = version >= 152;

	song.samples.resize(sampleCount);
	for(size_t i = 0; i < sampleOffsets.size(); i++)
	{
		auto data = FurBlock(file, sampleOffsets[i], id);
		if((id != "SMP2" && id != "SMPL") || !ParseFurSample(data, id == "SMP2", version, song.samples[i]))
			return false;
	}
	song.waves.resize(waveCount);
	for(size_t i = 0; i < waveOffsets.size(); i++)
	{
		auto data = FurBlock(file, waveOffsets[i], id);
		std::string name;
		if(id != "WAVE" || !FurString(data, name) || !data.CanRead(12))
			continue;
		const uint32 length = data.ReadUint32LE();
		data.Skip(4);
		const int32 top = data.ReadInt32LE();
		if(!length || length > 256 || top < 1 || top > 255 || !data.CanRead(length * 4))
			continue;
		for(uint32 n = 0; n < length; n++)
			song.waves[i].push_back(std::clamp(data.ReadInt32LE(), int32(0), top) * 2.0f / top - 1.0f);
	}
	song.instruments.resize(instrumentCount);
	for(size_t i = 0; i < instrumentOffsets.size(); i++)
	{
		auto data = FurBlock(file, instrumentOffsets[i], id);
		if(!ReadFurInstrument(data, id, song.instruments[i], song.unsupported))
			return false;
	}
	// До версии 117 у NES и YM2151 своих типов инструмента не было: Furnace решает по
	// тому, каких микросхем в песне больше.
	if(version < 117)
	{
		int opn = 0, opm = 0, sn = 0, nes = 0;
		for(size_t slot = 0; slot < chips.size(); slot++)
		{
			const uint8 chip = chips[slot];
			nes += chip == 0x06 || chip == 0x8b;
			sn += chip == 0x03;
			opm += chip == 0x82 || chip == 0x98;
			opn += song.opn[slot] || chip == 0x83 || chip == 0xa0;
		}
		for(auto &ins : song.instruments)
		{
			if(ins.type == 1 && opm > opn)
				ins.type = 33;
			else if(ins.type == 0 && nes > sn)
				ins.type = 34;
		}
	}
	for(size_t c = 0; c < voices.size(); c++)
	{
		if(voices[c] != FurVoice::OPM || !song.brokenPitch[song.psgLanes[c].first])
			continue;
		for(auto &ins : song.instruments)
		{
			if(ins.type != 33 && ins.type != 19)
				continue;
			for(auto &value : ins.psg.macros[PSGPatch::Pitch].values)
				value *= 2;
			for(auto &macro : ins.fmMacros)
			{
				// У ADSR и LFO в единицах высоты только границы.
				if(macro.target == FMMacro::Pitch)
					std::transform(macro.values.begin(), macro.mode ? macro.values.begin() + 2 : macro.values.end(), macro.values.begin(), [](int32 value) { return value * 2; });
			}
		}
		break;
	}
	if(loadPatterns)
	{
		for(auto offset : patternOffsets)
		{
			auto pattern = FurBlock(file, offset, id);
			const bool packed = id == "PATN";
			if(!packed && id != "PATR")
				return false;
			const auto subsong = packed ? pattern.ReadUint8() : 0;
			const uint16 channel = packed ? pattern.ReadUint8() : pattern.ReadUint16LE();  // Один байт и в версиях с 240, хотя format.md обещает два
			const uint16 index = pattern.ReadUint16LE();
			const uint16 oldSubsong = packed ? 0 : pattern.ReadUint16LE();
			if(!packed) pattern.Skip(2);
			if(subsong || oldSubsong)
				continue;
			if(channel >= voices.size() || index >= 256)
				return false;
			auto &data = song.patterns[{channel, index}];
			data.resize(song.rows);
			if(!ReadFurPattern(pattern, packed, data, columns[channel]))
				return false;
			song.patternSequence.emplace_back(channel, index);
		}
	}
	for(auto &ins : song.instruments)
	{
		ins.tickSeconds = 1.0 / std::clamp(song.tickRate, 1.0, 1000.0);
		// До версии 187 относительные макросы SID были крупнее
		if(ins.type == 3 && version < 187)
		{
			if(ins.dutyRelative)
			{
				for(auto &value : ins.dutySteps.values)
					value = static_cast<int8>(value) * 4;
			}
			if(ins.cutoffRelative)
			{
				for(auto &value : ins.cutoffSteps.values)
					value = static_cast<int8>(value) * 7;
			}
		}
		// Без линейной высоты макрос двигает делитель частоты, а не полутоны
		if(!song.compat[1] || (song.compat[1] == 1 && version < 237))
			ins.pitchInPeriods = true;
	}
	ConvertFurOPLL(song);
	return true;
}
} // namespace

namespace
{
// Патч OPL из инструмента Furnace: регистры двух операторов, как их пишет
// DivPlatformOPL (0x20, 0x40, 0x60, 0x80, 0xE0, 0xC0). Формы волны — сколько
// их у микросхемы: у OPL одна, у OPL2 четыре, у OPL3 восемь.
// Голос в четыре оператора (только OPL3) — два патча: pairHalf 0 — первый
// канал пары с операторами 1 и 3, pairHalf 1 — второй с операторами 2 и 4
// (orderedOpsL у Furnace); бит соединения — младший и старший бит алгоритма.
OPLPatch BuildFurOPLPatch(const FurInstrument &fur, uint8 chip, bool logVolume, int pairHalf = -1)
{
	OPLPatch patch{};
	const uint8 wsMask = chip == 1 ? 0 : chip == 2 ? 3 : 7;
	static constexpr uint8 OrderedOps[2][2] = {{0, 2}, {1, 3}};
	for(uint8 i = 0; i < 2; i++)
	{
		const FurFMOperator &op = fur.fmOps[pairHalf < 0 ? i : OrderedOps[pairHalf][i]];
		patch[0 + i] = static_cast<uint8>((op.am << 7) | (op.vib << 6) | (op.sus << 5) | (op.ksr << 4) | (op.mult & 15));
		patch[2 + i] = static_cast<uint8>((op.ksl << 6) | std::min<uint8>(op.tl, 63));
		patch[4 + i] = static_cast<uint8>((std::min<uint8>(op.ar, 15) << 4) | std::min<uint8>(op.dr, 15));
		patch[6 + i] = static_cast<uint8>((op.sl << 4) | op.rr);
		patch[8 + i] = op.ws & wsMask;
	}
	const uint8 connection = pairHalf == 1 ? ((fur.fmAlg >> 1) & 1) : (fur.fmAlg & 1);
	patch[10] = static_cast<uint8>(((fur.fmFeedback & 7) << 1) | connection);
	patch[11] = logVolume ? OPLFurnaceLogVolume : 0;
	return patch;
}

// Постоянные макросы операторов — прямо в голос, у остальных он берёт первое значение.
void SettleFurESFM(FurInstrument &fur)
{
	for(size_t i = 0; i < 4; i++)
	{
		auto &op = fur.fmOps[i];
		auto &own = fur.esfm[i];
		for(const auto &macro : fur.esfmMacros[i])
		{
			// Арпеджио и высоту от ноты ведёт сам макрос
			if(own.fixed || (macro.code != FMMacro::SSG && macro.code != FMMacro::DT))
				fur.esfmSettled[i][macro.code] = macro.values[0];
		}
		for(const auto &[code, value] : fur.esfmSettled[i])
		{
			const auto bits = [v = value](int mask) { return static_cast<uint8>(v & mask); };
			switch(code)
			{
			case FMMacro::AM: op.am = bits(1); break;
			case FMMacro::AR: op.ar = bits(15); break;
			case FMMacro::DR: op.dr = bits(15); break;
			case FMMacro::MULT: op.mult = bits(15); break;
			case FMMacro::RR: op.rr = bits(15); break;
			case FMMacro::SL: op.sl = bits(15); break;
			case FMMacro::TL: op.tl = bits(63); break;
			case FMMacro::DT2: own.delay = bits(7); break;
			case FMMacro::RS: own.left = (value & 2) != 0; own.right = (value & 1) != 0; break;
			case FMMacro::D2R: own.input = bits(7); break;
			case 12: op.dam = bits(1); break;
			case 13: op.dvb = bits(1); break;
			case 14: own.outLevel = bits(7); break;
			case 15: op.ksl = bits(3); break;
			case 16: op.sus = bits(1); break;
			case 17: op.vib = bits(1); break;
			case 18: op.ws = bits(7); break;
			case 19: op.ksr = bits(1); break;
			case FMMacro::DT:
				if(own.fixed)
				{
					own.detune = static_cast<int8>(value & 0xFF);
					own.semitones = static_cast<int8>((own.semitones & ~3) | ((value >> 8) & 3));
				} else
				{
					own.detune = mpt::saturate_cast<int8>(own.detune + value);
				}
				break;
			case FMMacro::SSG:
				if(own.fixed)
					own.semitones = static_cast<int8>((own.semitones & ~28) | ((value & 7) << 2));
				else if((value < 0) == ((value & 0x40000000) != 0))  // Без своей ноты
					own.semitones = mpt::saturate_cast<int8>(own.semitones + value);
				break;
			default: break;
			}
		}
	}
}

constexpr double FurOPLMul[16] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15};
uint16 FurESFMDelay(int delay) { return static_cast<uint16>(delay ? std::lround(2560000.0 * (1 << delay) / 49715.9) : 0); }
uint8 FurESFMAmount(int amount) { return static_cast<uint8>(amount ? OFM8Patch::MaxLevel - 8 * (7 - amount) : 0); }
uint8 FurESFMAttack(int rate, double keyRate) { return rate >= 15 ? OFM8Patch::InstantRate : FMToOFM8::Rate(rate * 4, keyRate); }
uint8 FurESFMSustain(int level) { return static_cast<uint8>(level == 15 ? 124 : level * 4); }
uint32 FurESFMFixed(int semitones, int detune, int mult)
{
	const int block = (semitones >> 2) & 7, number = ((semitones & 3) << 8) | static_cast<uint8>(detune);
	return static_cast<uint32>(std::clamp(number * 4971590.0 / (1 << (20 - block)) * FurOPLMul[mult & 15], 0.0, 2000000.0));
}

// Макросы операторов ESFM — в единицах голоса OFM8. fur — после SettleFurESFM.
void AddFurESFMMacros(const FurInstrument &fur, std::shared_ptr<const FMMacroSet> &macros)
{
	auto set = macros ? std::make_shared<FMMacroSet>(*macros) : std::make_shared<FMMacroSet>();
	for(size_t i = 0; i < 4; i++)
	{
		const auto &op = fur.fmOps[i];
		const auto &own = fur.esfm[i];
		const bool noise = i == 3 && fur.esfmNoise;
		const double keyRate = op.ksr ? 7.4 : 1.715;
		for(const auto &source : fur.esfmMacros[i])
		{
			const auto add = [&](uint8 field, auto &&convert, bool relative = false)
			{
				FMMacro macro;
				macro.target = FMMacro::ForOperator(i, field);
				macro.loop = source.loop;
				macro.release = source.release;
				macro.delay = source.delay;
				macro.speed = source.speed;
				macro.instantRelease = source.instantRelease;
				macro.relative = relative;
				for(const int32 value : source.values)
					macro.values.push_back(static_cast<int32>(convert(value)));
				set->macros.push_back(std::move(macro));
			};
			const auto rate = [&](int32 v) { return FMToOFM8::Rate((v & 15) * 4, keyRate); };
			const auto same = [](int32 v) { return v; };
			switch(source.code)
			{
			case FMMacro::AM: add(OFM8Patch::MacroTremolo, [](int32 v) { return v & 1; }); break;
			case 17: add(OFM8Patch::MacroVibrato, [](int32 v) { return v & 1; }); break;
			case FMMacro::AR: add(OFM8Patch::MacroAttack, [&](int32 v) { return FurESFMAttack(v & 15, keyRate); }); break;
			case FMMacro::DR: add(OFM8Patch::MacroDecay, rate); break;
			case FMMacro::RR:
				add(OFM8Patch::MacroRelease, rate);
				if(!op.sus)
					add(OFM8Patch::MacroSustainRate, rate);
				break;
			case FMMacro::SL: add(OFM8Patch::MacroSustain, [](int32 v) { return FurESFMSustain(v & 15); }); break;
			case FMMacro::TL: add(OFM8Patch::MacroLevel, [](int32 v) { return v & 63; }); break;
			case FMMacro::MULT: add(OFM8Patch::MacroFactor, [&](int32 v) { return std::lround(OFM8Patch::FactorUnity * FurOPLMul[v & 15] / FurOPLMul[op.mult & 15]); }); break;
			case FMMacro::DT2: add(OFM8Patch::MacroDelay, [](int32 v) { return FurESFMDelay(v & 7); }); break;
			case FMMacro::RS: add(OFM8Patch::MacroPan, [](int32 v) { return (v & 3) == 2 ? -64 : (v & 3) == 1 ? 64 : 0; }); break;
			case FMMacro::D2R:
				if(!noise)
					add(OFM8Patch::MacroInput, [&](int32 v) { return i ? FurESFMAmount(v & 7) : FMToOFM8::Feedback(static_cast<uint8>(v & 7)); });
				break;
			case 14: add(OFM8Patch::MacroOutput, [&](int32 v) { return (own.left || own.right) ? FurESFMAmount(v & 7) : 0; }); break;
			case 15: add(OFM8Patch::MacroLevelScale, [](int32 v) { return v & 3; }); break;
			case 18:
				if(!noise)
					add(OFM8Patch::MacroWave, [](int32 v) { return v & 7; });
				break;
			case FMMacro::SSG:
				if(!own.fixed)
					add(FMMacro::OpArpeggio, same);
				else if(!noise)
					add(OFM8Patch::MacroFixedHz, [&](int32 v) { return FurESFMFixed((own.semitones & 3) | ((v & 7) << 2), own.detune, op.mult); });
				break;
			case FMMacro::DT:
				if(!own.fixed)
					add(FMMacro::OpPitch, same, source.mode != 0);
				else if(!noise)
					add(OFM8Patch::MacroFixedHz, [&](int32 v) { return FurESFMFixed((own.semitones & ~3) | ((v >> 8) & 3), v & 0xFF, op.mult); });
				break;
			default: break;
			}
		}
	}
	if(!set->macros.empty())
		macros = std::move(set);
}

// Голос ESFM: четыре оператора цепью, у каждого свои вход, выход, стороны и высота.
OFM8Patch BuildFurESFMPatch(const FurInstrument &fur, bool logVolume)
{
	const auto &Mul = FurOPLMul;
	OFM8Patch patch;
	patch.clock = OFM8Patch::ClockOPL3;
	patch.gain = FMToOFM8::GainUnits(-2.49);
	patch.flags = OFM8Patch::SteppedRates;
	bool deepTremolo = false, deepVibrato = false;
	for(size_t i = 0; i < 4; i++)
	{
		const auto &src = fur.fmOps[i];
		const auto &own = fur.esfm[i];
		auto &op = patch.ops[i];
		const double keyRate = src.ksr ? 7.4 : 1.715;
		if(i == 3 && fur.esfmNoise)
		{
			op.wave = OFM8Patch::WaveNoise;
			op.flags |= OFM8Patch::OpFixed;
			op.fixedHz = 2000000;
		} else if(own.fixed)
		{
			op.flags |= OFM8Patch::OpFixed;
			op.fixedHz = FurESFMFixed(own.semitones, own.detune, src.mult);
			op.wave = src.ws & 7;
		} else
		{
			FMToOFM8::SetRatio(op, Mul[src.mult & 15] * std::exp2((own.semitones + own.detune / 128.0) / 12.0));
			op.wave = src.ws & 7;
		}
		op.level = std::min<uint8>(src.tl, 63);
		op.delay = FurESFMDelay(own.delay);
		op.levelScale = src.ksl & 3;
		op.attack = FurESFMAttack(src.ar, keyRate);
		op.decay = FMToOFM8::Rate(std::min<int>(src.dr, 15) * 4, keyRate);
		op.sustain = FurESFMSustain(src.sl);
		op.sustainRate = src.sus ? uint8(0) : FMToOFM8::Rate(src.rr * 4, keyRate);
		op.release = FMToOFM8::Rate(src.rr * 4, keyRate);
		op.rateScale = src.ksr ? 8 : 2;
		op.flags = static_cast<uint8>((op.flags & OFM8Patch::OpFixed) | (src.vib ? OFM8Patch::OpVibrato : 0) | (src.am ? OFM8Patch::OpTremolo : 0));
		deepTremolo |= src.am && src.dam;
		deepVibrato |= src.vib && src.dvb;
		if(i == 0)
			op.input[0] = FMToOFM8::Feedback(own.input);
		else if(own.input && !(i == 3 && fur.esfmNoise))
			op.input[i - 1] = FurESFMAmount(own.input);
		if(own.outLevel && (own.left || own.right))
			op.output = FurESFMAmount(own.outLevel);
		op.pan = own.left == own.right ? int8(0) : own.left ? int8(-64) : int8(64);
		// Чей уровень правит громкость канала (KVS_ES у Furnace)
		const int next = i < 3 ? fur.esfm[i + 1].input : 0;
		if(src.kvs == 1 || (src.kvs == 2 && own.outLevel && (own.outLevel == 7 || i == 3 || own.outLevel - next >= 2 || !next)))
		{
			op.flags |= OFM8Patch::OpVolume;
			if(!logVolume)
				op.volumeLevel = op.level;
		} else
		{
			op.flags |= OFM8Patch::OpCutoff;
			op.volumeLevel = op.level;
		}
	}
	patch.pitchLfoWave = patch.ampLfoWave = OFM8Patch::LfoTriangle;
	patch.pitchLfoRate = 607;
	patch.pitchLfoDepth = deepVibrato ? 140 : 70;
	patch.ampLfoRate = 370;
	patch.ampLfoDepth = deepTremolo ? 480 : 112;
	return patch;
}
// Голос движка OPL в два или четыре оператора; у ESFM — голос OFM8.
void SetFurOPLVoice(const FurInstrument &fur, uint8 chip, bool logVolume, ModSample &sample)
{
	// Четыре оператора у Furnace звучат только на OPL3.
	const bool fourOp = fur.fmOpCount == 4 && chip == 3 && !fur.opll;
	sample.SetAdlib(true, fur.opll ? *fur.opll : BuildFurOPLPatch(fur, chip, logVolume, fourOp ? 0 : -1));
	if(fourOp)
		sample.oplPair = std::make_shared<OPLPatch>(BuildFurOPLPatch(fur, chip, logVolume, 1));
	SetFurMacros(fur, false, sample.fmMacros, sample.fmMacroSet);
	if(chip == OplChipESFM)
	{
		FurInstrument esfm = fur;
		SettleFurESFM(esfm);
		sample.ofm8 = std::make_shared<const OFM8Patch>(BuildFurESFMPatch(esfm, logVolume));
		sample.fmMacroSet = PitchMacros(sample.fmMacroSet);
		AddFurESFMMacros(esfm, sample.fmMacroSet);
	}
}

}  // namespace

bool CSoundFile::ReadFUR(FileReader &source, ModLoadingFlags flags)
{
	source.Rewind();
	FileReader file = source;
	std::vector<uint8> unpacked;
	if(!file.ReadMagic(FurMagic))
	{
#ifdef MPT_WITH_ZLIB
		if(!InflateFur(source, unpacked, flags == onlyVerifyHeader))
			return false;
		file = FileReader(mpt::as_span(unpacked));
		if(!file.ReadMagic(FurMagic))
			return false;
#else
		return false;
#endif
	}
	if(flags == onlyVerifyHeader)
		return true;
	FurSong song;
	if(!ParseFUR(file, song, (flags & loadPatternData) != 0) || !BuildFurSong(song, flags))
		return false;
	m_modFormat.formatName = UL_("Furnace (editable import)");
	m_modFormat.type = UL_("fur");
	m_modFormat.madeWithTracker = UL_("Furnace");
	m_modFormat.charset = mpt::Charset::UTF8;
	return true;
}

// Бочка в режиме ритма OPL звучит у чипа вдвое громче обычного голоса. Обычно это
// покрывает уровень несущей, но у громкой бочки запаса нет: такой канал, если её
// инструменты обходятся макросами громкости и арпеджио, играет готовыми сэмплами.
static void ChooseFurOPLKicks(FurSong &song)
{
	for(size_t c = 0; c + 1 < song.voices.size(); c++)
	{
		if(song.voices[c] != FurVoice::OPL || song.psgLanes[c].first != song.psgLanes[c + 1].first || song.PcmVoice(static_cast<CHANNELINDEX>(c + 1)).wave != FurWave::OPLDrum)
			continue;
		bool loud = false, plain = true;
		for(const auto &[key, rows] : song.patterns)
		{
			if(key.first != c)
				continue;
			for(const auto &row : rows)
			{
				if(row.instrument < 0 || static_cast<size_t>(row.instrument) >= song.instruments.size())
					continue;
				const FurInstrument &ins = song.instruments[row.instrument];
				const auto &macros = ins.psg.macros;
				loud |= ins.fmOps[1].tl < 8;
				plain &= ins.type == 14 && ins.fmMacros.empty() && macros[PSGPatch::Pitch].values.empty() && macros[PSGPatch::Reset].values.empty();
			}
		}
		if(!loud || !plain)
			continue;
		song.voices[c] = FurVoice::PCM;
		song.pcm[c] = song.pcm[c + 1];
		song.pcm[c].wave = FurWave::OPLKick;
	}
}

// Построение модуля по разобранной песне, общее для .fur и .dmf.
void CSoundFile::SetFurEchoes(const FurSong &song)
{
#ifndef NO_PLUGINS
	PLUGINDEX slot = 0;
	for(const auto &echo : song.echoes)
	{
		if(slot >= MAX_MIXPLUGINS || (!echo.volumeL && !echo.volumeR))
			continue;
		bool used = false;
		for(CHANNELINDEX c = 0; c < song.voices.size(); c++)
		{
			if(song.psgLanes[c].first != echo.chip)
				continue;
			bool on = (echo.mask >> song.psgLanes[c].second) & 1;
			for(auto p = song.patterns.lower_bound({static_cast<uint16>(c), 0}); !on && p != song.patterns.end() && p->first.first == c; ++p)
			{
				on = std::any_of(p->second.begin(), p->second.end(), [](const FurRow &row)
				{
					return std::any_of(row.effects.begin(), row.effects.end(), [](const auto &effect) { return effect.first == 0x12 && effect.second > 0; });
				});
			}
			if(on)
				ChnSettings[c].nMixPlugin = slot + 1;
			used |= on;
		}
		if(!used)
			continue;
		SNDMIXPLUGIN &plugin = m_MixPlugins[slot++];
		plugin.Destroy();
		plugin.Info.dwPluginId1 = SNESEcho::PluginMagic;
		plugin.Info.dwPluginId2 = SNESEcho::PluginID;
		plugin.Info.gain = 10;
		plugin.Info.szName = "SNES Echo";
		plugin.Info.szLibraryName = "SNES Echo";
		SNESEcho::Settings settings;
		settings.delay = echo.delay;
		settings.feedback = echo.feedback;
		settings.volumeL = echo.volumeL;
		settings.volumeR = echo.volumeR;
		settings.fir = echo.filter;
		plugin.pluginData = settings.Pack();
	}
	for(const auto &echo : song.unitEchoes)
	{
		if(slot >= MAX_MIXPLUGINS || echo.volume == 0.0)
			continue;
		SNDMIXPLUGIN &plugin = m_MixPlugins[slot++];
		plugin.Destroy();
		plugin.Info.dwPluginId1 = kDmoMagic;
		plugin.Info.dwPluginId2 = 0xEF3E932C;
		plugin.Info.gain = 10;
		plugin.Info.szName = "Sound Unit Echo";
		plugin.Info.szLibraryName = "Echo";
		// Плагин отдаёт одно эхо, сухой звук идёт мимо него целиком; вход в линию он ослабляет сам
		const double input = std::sqrt(1.0 - echo.feedback * echo.feedback);
		plugin.SetMixMode(echo.volume < 0.0 ? PluginMixMode::WetSubtract : PluginMixMode::Instrument);
		const double wet = std::min(std::abs(echo.volume) / input, 1.0);
		plugin.fDryRatio = static_cast<float>(1.0 - wet);
		const float delay = static_cast<float>(std::clamp((echo.delayMs - 1.0) / 1999.0, 0.0, 1.0));
		std::array<IEEE754binary32LE, 6> params{};
		params[1] = IEEE754binary32LE(1.0f);
		params[2] = IEEE754binary32LE(static_cast<float>(echo.feedback));
		params[3] = params[4] = IEEE754binary32LE(delay);
		params[5] = IEEE754binary32LE(echo.swap ? 1.0f : 0.0f);
		plugin.pluginData.resize(sizeof(params));
		std::memcpy(plugin.pluginData.data(), params.data(), sizeof(params));
		for(CHANNELINDEX c = 0; c < song.voices.size(); c++)
		{
			if(song.psgLanes[c].first == echo.chip)
				ChnSettings[c].nMixPlugin = slot;
		}
	}
#else
	MPT_UNUSED(song);
#endif
}

bool CSoundFile::BuildFurSong(FurSong &song, ModLoadingFlags flags)
{
	ChooseFurOPLKicks(song);
	const auto &voices = song.voices;
	const auto &psgLanes = song.psgLanes;
	const auto &channelNames = song.channelNames;
	const auto &noEasyNoise = song.noEasyNoise;
	const auto &noPhaseReset = song.noPhaseReset;
	const auto &compat = song.compat;
	const auto &extraCompat = song.extraCompat;
	const auto &grooves = song.grooves;
	const auto &arrangement = song.arrangement;
	const auto &patterns = song.patterns;
	const auto &speeds = song.speeds;
	auto &furInstruments = song.instruments;
	const unsigned timeBase = song.timeBase;
	const ROWINDEX rows = song.rows;
	const ORDERINDEX orders = song.orders;
	const uint8 arpLength = song.arpLength;
	// Нота до первого инструмента в канале YM у Furnace играет инструментом по
	// умолчанию (nullIns). Бывают и песни совсем без инструментов: весь тембр
	// в них собран эффектами.
	std::vector<int> firstInstrument(voices.size(), -1);
	std::array<int, 4> defaultInstrument{-1, -1, -1, -1};
	const size_t ownInstruments = furInstruments.size();
	for(size_t c = 0; c < voices.size(); c++)
	{
		const bool sid3 = voices[c] == FurVoice::PCM && song.PcmVoice(c).kind == FurWaves::Kind::SID3;
		if(voices[c] != FurVoice::OPN2 && voices[c] != FurVoice::OPM && !sid3)
			continue;
		bool found = false, needed = false;
		for(size_t order = 0; order < orders && !found && !needed; order++)
		{
			const auto p = patterns.find({static_cast<uint16>(c), arrangement[c * orders + order]});
			if(p == patterns.end())
				continue;
			for(const auto &row : p->second)
			{
				found = row.instrument >= 0 && static_cast<size_t>(row.instrument) < ownInstruments;
				needed = !found && row.note >= 0 && row.note < 180;
				if(found || needed)
					break;
			}
		}
		if(!needed)
			continue;
		const size_t chip = sid3 ? 3 : voices[c] == FurVoice::OPN2 ? 0 : song.fmChips[2] ? 2 : 1;
		if(defaultInstrument[chip] < 0 && furInstruments.size() < 255)
		{
			FurInstrument ins;
			ins.name = "Furnace default";
			ins.type = chip == 0 ? 1 : chip == 1 ? 33 : chip == 2 ? 19 : 66;
			ins.hasFMPatch = !sid3;
			if(sid3)
				ins.envelope = FurInstrument::Envelope::SID3;
			defaultInstrument[chip] = static_cast<int>(furInstruments.size());
			furInstruments.push_back(std::move(ins));
		}
		firstInstrument[c] = defaultInstrument[chip];
	}
	const uint16 instrumentCount = static_cast<uint16>(furInstruments.size());
	const uint16 sampleCount = static_cast<uint16>(song.samples.size());
	const double tuningRatio = song.tuningRatio;
	[[maybe_unused]] const uint8 extraSubsongs = song.extraSubsongs;
	size_t unsupported = song.unsupported;
	if(voices.empty() || speeds.empty() || arrangement.size() < voices.size() * orders)
		return false;
	// Номер канала YM2612 и оператор расширенного канала 3 (см. FurSong).
	const auto extOpOf = [&song](size_t c) { return c < song.extOp.size() ? song.extOp[c] : int8(-1); };
	// Furnace держит набор скоростей и чередует их по строкам, а эффекты 09xx и
	// 0Fxx меняют их по отдельности. Если песня начинается с равных скоростей,
	// а эффект потом их разводит, чередование обязан вести служебный канал: без
	// него импорт ставит на строку одну скорость, и темп уезжает на всю песню.
	// Поэтому паттерны просматриваются заранее, до выбора числа каналов.
	bool speedEffects = false;
	// Шкала громкости у Furnace задаётся каналом, а не инструментом: у YM2612
	// она 0-127, у YMZ280B 0-255, у PSG 0-15. Макрос громкости живёт в
	// инструменте, поэтому его шкалу можно узнать только по тому, на каком
	// канале инструмент играет. Запоминаем это здесь же, заодно с просмотром
	// на эффекты скорости: второй проход по паттернам не нужен.
	std::vector<uint8> instrumentVoice(instrumentCount, 0xff);
	// Канал ЦАПа живёт по своим правилам громкости, поэтому отмечается отдельно.
	std::vector<bool> instrumentOnDac(instrumentCount, false);
	std::vector<FurPcmVoice> instrumentPcm(instrumentCount);
	// Микросхема OPL, на которой инструмент встретился первым: от неё число форм волны.
	std::vector<uint8> instrumentOplChip(instrumentCount, 0);
	const auto oplChipOf = [&song](size_t c) -> uint8 { return c < song.oplChip.size() ? song.oplChip[c] : 0; };
	if(flags & loadPatternData)
	{
		for(const auto &key : song.patternSequence)
		{
			const auto channel = key.first;
			const auto &scan = song.patterns.at(key);
			for(const auto &row : scan)
			{
				if(row.instrument >= 0 && static_cast<size_t>(row.instrument) < instrumentVoice.size())
				{
					if(instrumentVoice[row.instrument] == 0xff)
					{
						instrumentVoice[row.instrument] = static_cast<uint8>(voices[channel]);
						instrumentPcm[row.instrument] = song.PcmVoice(channel);
					}
					if(song.IsDAC(channel))
						instrumentOnDac[row.instrument] = true;
					if(!instrumentOplChip[row.instrument])
						instrumentOplChip[row.instrument] = oplChipOf(channel);
				}
				for(const auto &[code, value] : row.effects)
				{
					if(code == 0x09 || code == 0x0f)
						speedEffects = true;
				}
			}
		}
	}
	const uint8 delayBehavior = song.delayBehavior;
	const FurTiming rowTiming = WalkFurTiming(song);
	const bool timing = !grooves.empty() || speedEffects || rowTiming.speedChanges || rowTiming.rateChanges
		|| std::adjacent_find(speeds.begin(), speeds.end(), std::not_equal_to<uint8>()) != speeds.end();
	InitializeGlobals(MOD_TYPE_MPT, static_cast<CHANNELINDEX>(voices.size() + (timing ? 1 : 0)));
	m_SongFlags.set(SONG_IMPORTED | SONG_LINEARSLIDES);
	// Число YM2414 в движке идёт за числом YM2151.
	m_fmChipCount[0] = static_cast<uint8>(std::clamp(song.fmChips[0], 1, 4));
	m_fmDac = song.fmDac;
	m_fmChipCount[1] = static_cast<uint8>(std::clamp(std::max(song.fmChips[1], song.fmChips[2]), 1, 4));
	// Громкость чипа и общая громкость сверх единицы идут в уровень всей песни:
	// на пятидесяти демо YM2612, YM2151, YM2414 и SN76489 уровень против Furnace
	// 0.6.8.3 расходился ровно на них. Чипы друг против друга — в m_chipVolume.
	// OPL считает себя сам: движок OpenMPT выводит голос OPL на уровне сэмпла S3M, а
	// Furnace — заметно тише. По эталонам Furnace 0.6.7 на демо OPL/OPL2/OPL3
	// наш рендер выходил на 4–5 дБ громче; поправка −4,9 дБ.
	const double masterExcess = (std::isfinite(song.master) && song.master > 1.0f) ? std::min(song.master, 4.0f) : 1.0;
	if(std::find_if(voices.begin(), voices.end(), [](FurVoice v) { return v == FurVoice::OPL; }) != voices.end())
	{
		// Громкость самой микросхемы OPL в Furnace к выходу применяется
		// (Memories_of_Triumph: 108/64 даёт ровно недостающие 4,5 дБ).
		// Общая громкость Furnace бывает до 3, а глобальная громкость выше
		// единицы не поднимается: остаток — сюда же. Песни OPL с master 1,9–3
		// без этого выходили на 6–10 дБ тише эталона.
		// YM2413 (сверено на семи демо 0.6.8.3) — на 8,7 дБ громче той же поправки.
		const bool opll = std::any_of(song.opll.begin(), song.opll.end(), [](bool b) { return b; }) && std::none_of(song.pcm.begin(), song.pcm.end(), [](const FurPcmVoice &v) { return v.wave == FurWave::OPLDrum; });
		if(song.opllPSGGain)
			m_chipVolume[ChipPSG] = static_cast<uint16>(std::clamp<long>(std::lround(2.85 * masterExcess * song.opllPSGGain), 1, 65535));
		const uint32 oplGain = static_cast<uint32>(std::lround((opll ? 397.0 : 146.0) * masterExcess * song.oplGain / ChipVolumeUnity));
		m_chipVolume[ChipOPL] = static_cast<uint16>(std::clamp<uint32>(oplGain, 1, 65535));
		if(std::find(song.oplChip.begin(), song.oplChip.end(), OplChipESFM) != song.oplChip.end())
			m_chipVolume[ChipOFM8] = static_cast<uint16>(std::clamp<uint32>(oplGain * 9 / 8, 1, 65535));
	} else
	{
		const double level = masterExcess * std::pow(10.0, song.loudness / 20.0);
		m_nVSTiVolume = std::clamp<uint32>(mpt::saturate_round<uint32>(m_nVSTiVolume * level), 1, MAX_PREAMP);
		m_nSamplePreAmp = std::clamp<uint32>(mpt::saturate_round<uint32>(m_nSamplePreAmp * level), 1, MAX_PREAMP);
		for(size_t kind = 0; kind < ChipKinds; kind++)
		{
			if(song.chipLevel[kind] != 0.0)
				m_chipVolume[kind] = static_cast<uint16>(std::clamp<int>(mpt::saturate_round<int>(m_chipVolume[kind] * std::pow(10.0, song.chipLevel[kind] / 20.0)), 1, 65535));
		}
	}
	// Скольжения по-фёрнейсовски — при линейной высоте. Старый «частичный»
	// режим (1) Furnace давно удалил и при загрузке сам переводит в линейный
	// (fur.cpp: «partial pitch linearity, which has been removed»), и его же
	// выгрузка VGM скользит линейно. Раньше мы при 1 отдавали слайды обычному
	// портаменто OpenMPT, а оно на строках в 1–2 тика прыгало по два полутона
	// мимо нот: `flying battery alt act 2 ft 4sythe`, паттерн 10. Без
	// линейности (0) у Furnace скольжения в единицах чипа — их не трогаем.
	if(compat[1] >= 1)
	{
		m_furnaceSlides = extraCompat[13] ? extraCompat[13] : 4;
		// Furnace 0.6.7, по которому сделаны и эталоны, в «частичном» режиме
		// двигает FM на `скорость` единиц F-number за тик, без множителя:
		// в его выгрузке VGM `G20` даёт 110 → 113,3 → 116,5 Гц, ровно +32.
		m_furnaceArpFlags = (extraCompat[2] ? FurnaceArpRowReset : 0)
			| (compat[19] ? FurnaceArpZeroReset : 0)
			| (compat[7] ? FurnaceArpYieldOnNote : 0)
			| (compat[15] ? FurnaceContinuousVibrato : 0)
			| (compat[18] ? FurnaceInsTriggersInPorta : 0)
			| (extraCompat[17] ? 0 : FurnaceDirectPSGVolume)
			| FurnaceNativeUnits;
		if(compat[1] == 1)
		{
			m_furnaceSlides = 1 | FurnaceChipUnits;
			// Флаги из того же блока совместимости: 10 — fbPortaPause,
			// 14 — oldOctaveBoundary. У старых версий Furnace включает их сам.
			if(extraCompat[10])
				m_furnaceSlides |= FurnacePortaPause;
			if(extraCompat[14])
				m_furnaceSlides |= FurnaceOldOctaveBoundary;
		}
		if(compat[0]) m_furnaceSlides |= FurnaceLimitSlides;
		if(compat[8]) m_furnaceSlides |= FurnaceStopOnNoteOff;
		if(compat[9]) m_furnaceSlides |= FurnaceStopAtTarget;
		if(extraCompat[1]) m_furnaceSlides |= FurnaceSkipFirstTick;
		if(extraCompat[4]) m_furnaceSlides |= FurnaceIgnoreSameNote;
		// Одиночные шаги высоты F1xx/F2xx встают в E0–FF у Exx/Fxx (см.
		// FurnaceFineSlides). Там же лежат и быстрые 01E0–01FF, поэтому флаг
		// ставится, только если песня таких скольжений не содержит; иначе
		// F1/F2 пропускаются, а 01/02 остаются как есть.
		bool singleSlides = false, fastSlides = false;
		for(const auto &[key, data] : song.patterns)
		{
			for(const auto &row : data)
			{
				for(const auto &[fx, value] : row.effects)
				{
					if(fx == 0xf1 || fx == 0xf2)
						singleSlides = true;
					else if((fx == 0x01 || fx == 0x02) && value >= 0xE0)
						fastSlides = true;
				}
			}
		}
		if(singleSlides && !fastSlides)
			m_furnaceArpFlags |= FurnaceFineSlides;
		if(std::any_of(song.brokenPitch.begin(), song.brokenPitch.end(), [](bool broken) { return broken; }))
			m_furnaceArpFlags |= FurnaceFastShortSlides;
	}
	m_playBehaviour = GetDefaultPlaybackBehaviour(MOD_TYPE_MPT);
	// E5xx у Furnace — не разовая правка ноты, а подстройка канала.
	m_playBehaviour.set(kFurnacePersistentFinetune);
	m_playBehaviour.set(kExactTickDuration);

	// Темп в паттерне целый. Обычный темп — это 2,5 частоты тиков, и нечётные
	// герцы Cxxx в него не попадают; в альтернативном режиме темп — сами герцы.
	// Для песен со сменой частоты берём режим с меньшей ошибкой.
	double tempoFactor = 2.5;
	if(rowTiming.rateChanges)
	{
		const auto worstError = [&rowTiming](double factor)
		{
			double worst = 0.0;
			for(const auto &row : rowTiming.rows)
				worst = std::max(worst, std::abs(std::round(std::clamp(row.tickRate * factor, 32.0, 1000.0)) / (row.tickRate * factor) - 1.0));
			return worst;
		};
		if(worstError(1.0) < worstError(2.5))
		{
			tempoFactor = 1.0;
			m_nTempoMode = TempoMode::Alternative;
		}
	}
	// Выше 400 Гц обычному темпу не хватает его тысячи, а темп в герцах доходит до 1000.
	double fastest = song.tickRate;
	for(const auto &row : rowTiming.rows)
		fastest = std::max(fastest, row.tickRate);
	if(fastest * tempoFactor > 1000.0)
	{
		tempoFactor = 1.0;
		m_nTempoMode = TempoMode::Alternative;
	}
	Order().SetDefaultTempo(TEMPO(std::clamp(song.tickRate * tempoFactor, 32.0, 1000.0)));
	Order().SetDefaultSpeed(std::clamp<unsigned>(rowTiming.rows[0].ticks, 1, 255));
	if(song.highlight1 && song.highlight2 >= song.highlight1)
	{
		m_nDefaultRowsPerBeat = song.highlight1;
		m_nDefaultRowsPerMeasure = song.highlight2;
	}
	m_songName = song.title;
	m_songArtist = mpt::ToUnicode(mpt::Charset::UTF8, song.author);
	m_songMessage.Read(reinterpret_cast<const std::byte *>(song.comment.data()), song.comment.size(), SongMessage::leAutodetect);
	if(std::isfinite(song.master) && song.master >= 0)
	{
		// Чётное: в файле модуля громкость хранится с половинной точностью.
		m_nDefaultGlobalVolume = static_cast<uint16>(std::lround(std::clamp(song.master, 0.0f, 1.0f) * (MAX_GLOBAL_VOLUME / 2)) * 2);
	}
#ifdef OPENFMT_CHANNEL_LOOK
	// Цвет шапки канала по микросхеме. Радужная раскладка OpenMPT красит каналы
	// по именам, а у нас все имена разные, поэтому получался бледный градиент,
	// в котором соседние чипы не отличить. Здесь каждое семейство берёт свой
	// цвет, а каналы внутри семейства — свой оттенок, чтобы соседей было видно.
	{
		const auto chipColor = [](FurVoice voice) -> std::array<int, 3>
		{
			switch(voice)
			{
			case FurVoice::OPN2:  return {0xE0, 0x6A, 0x5A};  // YM2612 — тёплый красный
			case FurVoice::OPM:   return {0xC8, 0x82, 0xE8};  // YM2151 — сиреневый
			case FurVoice::PSG:   return {0x6A, 0xC8, 0x7A};  // SN76489 — зелёный
			case FurVoice::Noise: return {0x8E, 0xA6, 0xC8};  // шум — стальной
			case FurVoice::PCM:   return {0x58, 0xC0, 0xDC};  // сэмплы — голубой
			case FurVoice::OPL:   return {0xD0, 0xA0, 0x4A};  // OPL — янтарный
			}
			return {0xB0, 0xB0, 0xB0};
		};
		std::array<int, 7> seen{};
		for(CHANNELINDEX c = 0; c < voices.size(); c++)
		{
			const auto voice = voices[c];
			const auto base = chipColor(voice);
			const size_t index = static_cast<size_t>(voice) < seen.size() ? static_cast<size_t>(voice) : 0;
			const int step = seen[index]++ % 3;
			const auto shade = [step](int v) { return static_cast<uint32>(std::clamp(v - step * 22, 0, 255)); };
			ChnSettings[c].color = shade(base[0]) | (shade(base[1]) << 8) | (shade(base[2]) << 16);
		}
		if(timing)
			ChnSettings[static_cast<CHANNELINDEX>(voices.size())].color = 0x909090;
	}
#endif  // OPENFMT_CHANNEL_LOOK
	for(CHANNELINDEX c = 0; c < voices.size(); c++)
		ChnSettings[c].szName = channelNames[c];
	SetFurEchoes(song);
	if(timing)
		ChnSettings[static_cast<CHANNELINDEX>(voices.size())].szName = "Furnace timing";

	for(SAMPLEINDEX i = 0; i < sampleCount; i++)
	{
		ApplyFurSample(Samples[i + 1], song.samples[i], (flags & loadSampleData) != 0);
		m_szNames[i + 1] = song.samples[i].name;
	}
	m_nSamples = sampleCount;

	std::map<std::tuple<CHANNELINDEX, int, uint8, uint8>, INSTRUMENTINDEX> psgInstruments;
	// Режим голоса AY и авто-период, которые оставили эффекты 20xx, 22xy и 29xy.
	std::vector<uint8> ayModes(voices.size(), 1), ayAuto(voices.size(), 0);
	std::vector<bool> usedPSGInstrument(instrumentCount);
	std::vector<INSTRUMENTINDEX> rawSamples(sampleCount);
	m_nInstruments = instrumentCount;
	const auto createInstrument = [&](INSTRUMENTINDEX index, SAMPLEINDEX smp, const std::string &name) -> ModInstrument *
	{
		auto *ins = AllocateInstrument(index, smp);
		if(ins)
		{
			ins->name = name;
			ins->midiPWD = 1;  // Furnace E5xx changes pitch in 1/128-semitone steps.
		}
		return ins;
	};
	for(INSTRUMENTINDEX i = 0; i < instrumentCount; i++)
	{
		const auto &fur = furInstruments[i];
		SAMPLEINDEX mappedSample = 0;
		if(fur.type == 1 || fur.type == 33 || fur.type == 19)
		{
			mappedSample = ++m_nSamples;
			auto &sample = Samples[mappedSample];
			sample.Initialize(MOD_TYPE_MPT);
			sample.SetAdlib(true);
			sample.nC5Speed = mpt::saturate_round<uint32>(sample.nC5Speed * tuningRatio);
			sample.isOPN2 = true;
			// Нота не задаёт громкость канала заново: у Furnace она живёт в
			// канале и переживает ноты, а скольжение её двигает. Без этого
			// флага каждая нота возвращала бы громкость к умолчанию сэмпла и
			// затирала всё, что набрало скольжение.
			sample.uFlags.set(SMP_NODEFAULTVOLUME);
			sample.isOPM = fur.type == 33 || fur.type == 19;
			sample.isOPZ = fur.type == 19;
			sample.opz = fur.opz;
			sample.opzTrack = fur.opzTrack;
			sample.opn2 = fur.patch;
			sample.fmLfo = fur.lfo;
			sample.fmLfo[FMLfoFlags] |= song.fmVolumeFlags ? song.fmVolumeFlags : FMLfoExt3FullVolume;
			SetFurMacros(fur, song.compat[11] != 0, sample.fmMacros, sample.fmMacroSet);
			m_szNames[mappedSample] = fur.name;
		} else if(fur.type == 14 || fur.opll)
		{
			// OPL: голос движка OPL OpenMPT, в два или четыре оператора.
			mappedSample = ++m_nSamples;
			auto &sample = Samples[mappedSample];
			sample.Initialize(MOD_TYPE_MPT);
			const uint8 chip = (i < instrumentOplChip.size() && instrumentOplChip[i]) ? instrumentOplChip[i] : 3;
			const bool logVolume = song.extraCompat[16] != 0;
			SetFurOPLVoice(fur, chip, logVolume, sample);
			sample.nC5Speed = mpt::saturate_round<uint32>(sample.nC5Speed * tuningRatio);
			sample.uFlags.set(SMP_NODEFAULTVOLUME);
			m_szNames[mappedSample] = fur.name;
		} else if(PlaysFurSample(fur))
		{
			if(fur.sample >= 0 && fur.sample < sampleCount)
				mappedSample = static_cast<SAMPLEINDEX>(fur.sample + 1);
		} else if(fur.type != 0 && fur.type != 6)
		{
			unsupported++;
		}
		auto *ins = createInstrument(i + 1, mappedSample, fur.name);
		if(!ins)
			return false;
		// После note off хвост ноты у синтезных чипов отпускает сам чип своим
		// release. OpenMPT же вдобавок гасит канал fade out, и это слышно: в
		// логе регистров видно, как TL несущих продолжает расти уже после
		// снятия ключа, тогда как Furnace регистры не трогает. Поэтому
		// инструментам без сэмпла fade out снимается. У сэмплерных он остаётся:
		// там note off обрывает голос, и без затухания сэмпл звучал бы дальше.
		if(fur.type == 0 || fur.type == 6 || fur.type == 1 || fur.type == 33 || fur.type == 19 || fur.type == 14 || fur.type == 13)
			ins->nFadeOut = 0;
		// Шкала берётся у канала, на котором инструмент играет; если он нигде не
		// встретился, остаётся догадка по типу инструмента.
		double envelopeStep = 0.0;
		int envelopeMax = (fur.type == 0 || fur.type == 6) ? 15 : (fur.type == 1 || fur.type == 33 || fur.type == 19) ? 127 : (fur.type == 14 || fur.type == 13) ? 63 : 255;
		if(i < instrumentVoice.size() && instrumentVoice[i] != 0xff)
		{
			switch(static_cast<FurVoice>(instrumentVoice[i]))
			{
			case FurVoice::PSG:
			case FurVoice::Noise: envelopeMax = 15; break;
			case FurVoice::PCM: envelopeMax = instrumentPcm[i].maxVolume; envelopeStep = instrumentPcm[i].dbStep; break;
			case FurVoice::OPL: envelopeMax = 63; break;
			default: envelopeMax = 127; break;
			}
		}
		SetFurEnvelope(*ins, i < instrumentPcm.size() ? FurMacroOnChip(fur, instrumentPcm[i]) : fur, envelopeMax, i < instrumentOnDac.size() && instrumentOnDac[i] && !(mappedSample && Samples[mappedSample].isOPN2),
			envelopeMax == 127 && mappedSample && Samples[mappedSample].isOPN2 && IsFMSumVolume(Samples[mappedSample].fmLfo[FMLfoFlags]), envelopeStep);
		if(fur.mapped)
		{
			for(size_t n = 0; n < fur.noteMap.size() && n + 12 < ins->Keyboard.size(); n++)
			{
				const auto [note, smp] = fur.noteMap[n];
				ins->Keyboard[n + 12] = (smp >= 0 && smp < sampleCount) ? static_cast<SAMPLEINDEX>(smp + 1) : 0;
				if(song.noteMapNotes && note >= 0 && note < 108)
					ins->NoteMap[n + 12] = static_cast<ModCommand::NOTE>(ConvertNote(note));
			}
		}
		if(PlaysFurSample(fur) && instrumentVoice[i] == static_cast<uint8>(FurVoice::PCM))
			SetFurArpeggio(*ins, fur);
	}

	// Инструмент FM на канале оператора расширенного канала 3 — копия с
	// номером оператора во флагах LFO: движок отдаёт ноту этому оператору
	// третьего голоса YM2612, а инструмент ставит алгоритм и сам оператор.
	std::map<std::pair<int, int>, INSTRUMENTINDEX> extInstruments;
	const auto assignExt = [&](int furIns, int op, bool enableMacro) -> INSTRUMENTINDEX
	{
		if(furIns < 0 || furIns >= instrumentCount || furInstruments[furIns].type != 1)
			return (furIns >= 0 && op != FurCSMLane) ? static_cast<INSTRUMENTINDEX>(furIns + 1) : 0;
		auto &mapped = extInstruments[{furIns, op}];
		if(mapped)
			return mapped;
		const ModInstrument *source = Instruments[furIns + 1];
		const SAMPLEINDEX from = source ? source->Keyboard[NOTE_MIDDLEC - NOTE_MIN] : 0;
		if(!source || !from || m_nInstruments >= 255 || m_nSamples >= MAX_SAMPLES - 1)
			return static_cast<INSTRUMENTINDEX>(furIns + 1);
		const auto smp = ++m_nSamples;
		const ModSample &original = Samples[from];
		ModSample &sample = Samples[smp];
		sample.Initialize(MOD_TYPE_MPT);
		sample.SetAdlib(true);
		sample.nC5Speed = original.nC5Speed;
		sample.isOPN2 = true;
		sample.uFlags.set(SMP_NODEFAULTVOLUME);
		sample.opn2 = original.opn2;
		sample.fmLfo = original.fmLfo;
		if(enableMacro)
		{
			sample.fmLevelMacro = furInstruments[furIns].operatorTL[op];
			sample.fmMacros = original.fmMacros;
			sample.fmMacroSet = FilterMacros(original.fmMacroSet, [op](uint8 target)
			{
				return target < FMMacro::OperatorBase || ((target - FMMacro::OperatorBase) / FMMacro::OperatorStep == op && target % FMMacro::OperatorStep != FMMacro::TL);
			});
		}
		sample.fmLfo[FMLfoFlags] = static_cast<uint8>((sample.fmLfo[FMLfoFlags] & ~(FMLfoExt3Mask | FMLfoExt3FullVolume | FMLfoLinearVolume | FMLfoCeilVolume)) | ((op + 1) << FMLfoExt3Shift) | song.extVolumeFlags);
		if(op == FurCSMLane)
		{
			sample.fmMacros = original.fmMacros;
			sample.fmMacroSet = FilterMacros(original.fmMacroSet, [](uint8 target) { return target == FMMacro::Pitch; });
		}
		m_szNames[smp] = furInstruments[furIns].name + (op == FurCSMLane ? " (CSM)" : " (OP" + std::to_string(op + 1) + ")");
		mapped = ++m_nInstruments;
		auto *ins = AllocateInstrument(mapped, smp);
		if(!ins)
			return static_cast<INSTRUMENTINDEX>(furIns + 1);
		*ins = *source;
		ins->Keyboard.fill(smp);
		ins->name = m_szNames[smp];
		if(song.extVolumeFlags && (!furInstruments[furIns].volume.empty() || furInstruments[furIns].volumeADSR))
		{
			ins->VolEnv = {};
			SetFurEnvelope(*ins, furInstruments[furIns], 127, false, true, 0.0, enableMacro ? &sample : nullptr);
		}
		// Громкости у таймера нет: только высота и её макросы.
		if(op == FurCSMLane)
			ins->VolEnv = {};
		return mapped;
	};
	// Шум у YM2151 один на чип, на восьмом канале. Инструмент с макросом шума на
	// других каналах включал бы его восьмому, а у нас — себе, поэтому там он без шума.
	std::map<int, INSTRUMENTINDEX> quietInstruments;
	const auto withoutNoise = [&](int furIns) -> INSTRUMENTINDEX
	{
		const auto index = static_cast<INSTRUMENTINDEX>(furIns + 1);
		const ModInstrument *source = Instruments[index];
		const SAMPLEINDEX from = source ? source->Keyboard[NOTE_MIDDLEC - NOTE_MIN] : 0;
		const auto isNoise = [](const FMMacro &macro) { return macro.target == FMMacro::Noise && std::any_of(macro.values.begin(), macro.values.end(), [](int32 value) { return value > 0; }); };
		if(!from || !Samples[from].fmMacroSet || std::none_of(Samples[from].fmMacroSet->macros.begin(), Samples[from].fmMacroSet->macros.end(), isNoise))
			return index;
		auto &mapped = quietInstruments[furIns];
		if(mapped)
			return mapped;
		if(m_nInstruments >= 255 || m_nSamples >= MAX_SAMPLES - 1)
			return index;
		const auto smp = ++m_nSamples;
		Samples[smp] = Samples[from];
		Samples[smp].pData.pSample = nullptr;  // Данные у копии свои
		Samples[smp].AllocateSample();
		Samples[smp].fmMacroSet = FilterMacros(Samples[from].fmMacroSet, [](uint8 target) { return target != FMMacro::Noise; });
		m_szNames[smp] = furInstruments[furIns].name + " (no noise)";
		mapped = ++m_nInstruments;
		auto *ins = AllocateInstrument(mapped, smp);
		if(!ins)
			return index;
		*ins = *source;
		ins->Keyboard.fill(smp);
		ins->name = m_szNames[smp];
		return mapped;
	};
	// Песни меняют тембр эффектами 11, 16, 19–1D, 50–5F, бывает — весь сразу. Столько
	// команд в строку не помещается, поэтому такой ноте даётся свой инструмент:
	// исходный со всем, что эффекты в канале уже поменяли.
	std::map<std::tuple<INSTRUMENTINDEX, OPN2Patch, FMLfo, OPZExtra, bool>, INSTRUMENTINDEX> voiceVariants;
	const auto assignVariant = [&](INSTRUMENTINDEX index, const FurVoiceState &state) -> INSTRUMENTINDEX
	{
		const ModInstrument *source = Instruments[index];
		const SAMPLEINDEX from = source ? source->Keyboard[NOTE_MIDDLEC - NOTE_MIN] : 0;
		if(!from)
			return 0;
		// Тот же номер инструмента движок не перечитывает: если канал с тех пор
		// правили команды, нужен двойник с другим номером.
		bool twin = false;
		if(Samples[from].opn2 == state.patch && Samples[from].fmLfo == state.lfo && Samples[from].opz == state.opz)
		{
			if(state.instrument != index || !state.edited)
				return index;
		} else if(const auto known = voiceVariants.find({index, state.patch, state.lfo, state.opz, false}); known != voiceVariants.end())
		{
			if(state.instrument != known->second || !state.edited)
				return known->second;
			twin = true;
		}
		auto &mapped = voiceVariants[{index, state.patch, state.lfo, state.opz, twin}];
		if(mapped)
			return mapped;
		if(m_nInstruments >= 255 || m_nSamples >= MAX_SAMPLES - 1)
			return 0;
		const auto smp = ++m_nSamples;
		Samples[smp] = Samples[from];
		Samples[smp].pData.pSample = nullptr;  // Данные у копии свои
		Samples[smp].AllocateSample();
		Samples[smp].opn2 = state.patch;
		Samples[smp].fmLfo = state.lfo;
		Samples[smp].opz = state.opz;
		m_szNames[smp] = std::string(m_szNames[from]) + " (" + std::to_string(voiceVariants.size()) + ")";
		const auto created = static_cast<INSTRUMENTINDEX>(m_nInstruments + 1);
		auto *ins = AllocateInstrument(created, smp);
		if(!ins)
			return 0;
		mapped = m_nInstruments = created;
		*ins = *Instruments[index];
		ins->Keyboard.fill(smp);
		ins->name = m_szNames[smp];
		return mapped;
	};
	const auto assignPSG = [&](CHANNELINDEX channel, int furIns) -> INSTRUMENTINDEX
	{
		auto &mapped = psgInstruments[{channel, furIns, ayModes[channel], ayAuto[channel]}];
		if(mapped)
			return mapped;
		const auto &ay = song.ay[psgLanes[channel].first];
		const bool realInstrument = furIns >= 0 && furInstruments[furIns].type == (ay.clock ? 6 : 0);
		const bool reuse = realInstrument && !usedPSGInstrument[furIns];
		if((!reuse && m_nInstruments >= 255) || m_nSamples >= MAX_SAMPLES - 1)
			return 0;
		const auto [chip, lane] = psgLanes[channel];
		auto patch = realInstrument ? std::make_shared<PSGPatch>(furInstruments[furIns].psg) : std::make_shared<PSGPatch>();
		patch->chip = chip;
		patch->lane = lane;
		// Громкость микросхемы сюда больше не кладётся: Furnace уже учёл её в
		// выходе чипа, и прежний импорт накручивал её второй раз. Измерено на
		// раздельном экспорте: PSG был тише эталона на 10,9 дБ при громкости
		// чипа 21 (что даёт −9,7 дБ), на 8,1 дБ при той же 21 и на 7,0 дБ при
		// громкости 32 (что даёт −6,0 дБ). Дефицит следовал за громкостью чипа,
		// то есть и был этим двойным применением. Поле остаётся в патче ради
		// старых .fmt, где оно уже записано.
		patch->mixGain = ChipVolumeUnity;
		patch->easyPitch = !noEasyNoise[chip];
		patch->resetNoise = !noPhaseReset[chip];
		patch->furnacePitch = true;
		if(ay.clock)
		{
			patch->ay = true;
			patch->ayClock = ay.clock;
			patch->ayYM = ay.ym;
			patch->ayDefaultMode = ayModes[channel];
			patch->ayAutoNum = ayAuto[channel] >> 4;
			patch->ayAutoDen = ayAuto[channel] & 15;
			patch->ayFullEnvelope = true;
			patch->mixGain = mpt::saturate_round<uint16>(ChipVolumeUnity * std::pow(10.0, ay.gainDb / 20.0));
			patch->chip = ay.index;
			// Furnace пишет в чип 31 − период шума.
			for(auto &value : patch->macros[PSGPatch::Duty].values)
				value = 31 - std::clamp<int32>(value, 0, 31);
		}
		const auto smp = ++m_nSamples;
		auto &sample = Samples[smp];
		sample.Initialize(MOD_TYPE_MPT);
		sample.SetAdlib(true);
		// Нота AY звучит в движке на октаву выше ноты Furnace (твёрдые ноты арпеджио — вровень).
		sample.nC5Speed = mpt::saturate_round<uint32>(sample.nC5Speed * tuningRatio * (ay.clock ? 0.5 : 1.0));
		sample.uFlags.set(SMP_NODEFAULTVOLUME);
		sample.psg = std::move(patch);
		const std::string name = realInstrument ? furInstruments[furIns].name : ay.clock ? "AY-3-8910" : "SN76489";
		m_szNames[smp] = name + (lane == 3 ? " (noise)" : " (tone " + std::to_string(lane + 1) + ")");
		if(reuse)
		{
			mapped = static_cast<INSTRUMENTINDEX>(furIns + 1);
			Instruments[mapped]->Keyboard.fill(smp);
			usedPSGInstrument[furIns] = true;
		} else
		{
			mapped = ++m_nInstruments;
			if(!createInstrument(mapped, smp, name))
				return 0;
		}
		return mapped;
	};

	// Поправка громкости инструментов сэмплерных чипов, дБ.
	std::map<INSTRUMENTINDEX, double> instrumentGain;
	// MSM6258 и MSM6295 играют любой сэмпл на одной частоте. Инструмент для них —
	// копия, у которой все ноты сводятся к одной, а сэмплы идут на частоте чипа.
	std::map<std::pair<int, uint32>, INSTRUMENTINDEX> fixedInstruments;
	std::map<std::pair<SAMPLEINDEX, uint32>, SAMPLEINDEX> fixedSamples;
	const auto assignFixed = [&](int furIns, uint32 rate) -> INSTRUMENTINDEX
	{
		if(furIns < 0 || furIns >= instrumentCount || !rate || !Instruments[furIns + 1])
			return furIns >= 0 ? static_cast<INSTRUMENTINDEX>(furIns + 1) : 0;
		auto &mapped = fixedInstruments[{furIns, rate}];
		if(mapped)
			return mapped;
		if(m_nInstruments >= 255)
			return static_cast<INSTRUMENTINDEX>(furIns + 1);
		const ModInstrument &source = *Instruments[furIns + 1];
		const auto created = static_cast<INSTRUMENTINDEX>(m_nInstruments + 1);
		auto *ins = createInstrument(created, 0, furInstruments[furIns].name);
		if(!ins)
			return static_cast<INSTRUMENTINDEX>(furIns + 1);
		mapped = m_nInstruments = created;
		*ins = source;
		ins->PitchEnv = InstrumentEnvelope{};
		for(size_t n = 0; n < ins->Keyboard.size(); n++)
		{
			ins->NoteMap[n] = NOTE_MIDDLEC;
			const SAMPLEINDEX from = ins->Keyboard[n];
			if(!from || from > sampleCount)
				continue;
			auto &copy = fixedSamples[{from, rate}];
			if(!copy && m_nSamples < MAX_SAMPLES - 1)
			{
				copy = ++m_nSamples;
				ApplyFurSample(Samples[copy], song.samples[from - 1], (flags & loadSampleData) != 0);
				// Строй песни ниже умножит и этот сэмпл, а частота у чипа своя.
				Samples[copy].nC5Speed = mpt::saturate_round<uint32>(rate / tuningRatio);
				m_szNames[copy] = m_szNames[from];
			}
			if(copy)
				ins->Keyboard[n] = copy;
		}
		return mapped;
	};
	// Ритм YM2608: ударный из ПЗУ чипа на канал, ноту он не слушает.
	std::map<std::pair<uint8, int>, INSTRUMENTINDEX> rhythmInstruments;
	std::array<SAMPLEINDEX, 6> rhythmSamples{};
	const auto assignRhythm = [&](CHANNELINDEX channel, int furIns) -> INSTRUMENTINDEX
	{
		const auto [slot, drum] = psgLanes[channel];
		auto &mapped = rhythmInstruments[{drum, furIns}];
		if(mapped)
			return mapped;
		if(m_nInstruments >= 255 || m_nSamples >= MAX_SAMPLES - 1)
			return 0;
		static constexpr const char *Names[] = {"Bass Drum", "Snare", "Top Cymbal", "Hi-Hat", "Tom", "Rim Shot"};
		auto &smp = rhythmSamples[drum];
		if(!smp)
		{
			smp = ++m_nSamples;
			ModSample &sample = Samples[smp];
			sample.Initialize(MOD_TYPE_MPT);
			sample.uFlags.set(SMP_NODEFAULTVOLUME);
			sample.uFlags.set(CHN_16BIT);
			const auto pcm = DecodeADPCMA(mpt::as_span(YM2608RhythmROM).subspan(YM2608RhythmStart[drum], YM2608RhythmEnd[drum] + 1 - YM2608RhythmStart[drum]));
			sample.nLength = static_cast<SmpLength>(pcm.size());
			sample.nC5Speed = mpt::saturate_round<uint32>(song.fixedClock[slot] / (drum < 4 ? 432.0 : 864.0));  // Строй песни чипа не касается
			if((flags & loadSampleData) && sample.AllocateSample())
				std::copy(pcm.begin(), pcm.end(), sample.sample16());
			m_szNames[smp] = Names[drum];
		}
		const auto created = static_cast<INSTRUMENTINDEX>(m_nInstruments + 1);
		auto *ins = createInstrument(created, smp, Names[drum]);
		if(!ins)
			return 0;
		mapped = m_nInstruments = created;
		ins->NoteMap.fill(NOTE_MIDDLEC);
		if(furIns >= 0 && furIns < instrumentCount)
			SetFurEnvelope(*ins, furInstruments[furIns], 31, false, false, 0.75);
		return mapped;
	};
	// Ударные YM2413: звук зависит от частот каналов 7–9, на которых они сидят.
	std::map<std::tuple<uint8, int, uint16, uint16>, INSTRUMENTINDEX> opllDrums;
	std::map<std::tuple<uint8, uint16, uint16>, SAMPLEINDEX> opllDrumSamples;
	std::array<std::array<uint16, 3>, 32> opllFrequency;
	opllFrequency.fill({0x520, 0x550, 0x1C0});
	const auto assignOPLLDrum = [&](CHANNELINDEX channel, int furIns, int note, int byNote = -1) -> INSTRUMENTINDEX
	{
		static constexpr uint32 Clock = 3579545;
		static constexpr const char *Names[] = {"Bass Drum", "Snare", "Tom", "Top Cymbal", "Hi-Hat"};
		static constexpr uint8 Slot[] = {0, 1, 2, 2, 1};
		const uint8 slot = psgLanes[channel].first, drum = static_cast<uint8>(byNote >= 0 ? byNote : std::clamp(psgLanes[channel].second - 6, 0, 4));
		auto &frequency = opllFrequency[slot];
		const FurInstrument *fur = (furIns >= 0 && furIns < instrumentCount) ? &furInstruments[furIns] : nullptr;
		if(byNote >= 0)
		{
			frequency = {0x520, 0x550, 0x1C0};
		} else if(fur && fur->type == 13 && fur->opllPreset == 16 && fur->opllFixedDrums)
		{
			frequency = fur->opllDrumFrequency;
		} else
		{
			// toFreq у Furnace: F-number до 343 в нулевой октаве.
			const double hertz = 440.0 * song.tuningRatio * std::exp2((note - 57) / 12.0);
			uint32 value = mpt::saturate_round<uint32>(hertz * std::exp2(19) * 72.0 / Clock), block = 0;
			for(uint32 rest = value / 343; rest && block < 7; rest >>= 1)
				block++;
			frequency[Slot[drum]] = static_cast<uint16>((block << 9) | std::min<uint32>(value >> block, 0x1FF));
		}
		const uint16 first = drum == 0 ? frequency[0] : drum == 2 ? uint16(0) : frequency[1], second = drum >= 2 ? frequency[2] : uint16(0);
		auto &mapped = opllDrums[{drum, furIns, first, second}];
		if(mapped)
			return mapped;
		if(m_nInstruments >= 255 || m_nSamples >= MAX_SAMPLES - 1)
			return 0;
		auto &smp = opllDrumSamples[{drum, first, second}];
		if(!smp)
		{
			smp = ++m_nSamples;
			ModSample &sample = Samples[smp];
			sample.Initialize(MOD_TYPE_MPT);
			sample.uFlags.set(SMP_NODEFAULTVOLUME);
			sample.uFlags.set(CHN_16BIT);
			const auto pcm = RenderYM2413Drum(Clock, drum, frequency);
			sample.nLength = static_cast<SmpLength>(pcm.size());
			sample.nC5Speed = mpt::saturate_round<uint32>(Clock / 72.0);
			if((flags & loadSampleData) && sample.AllocateSample())
				std::transform(pcm.begin(), pcm.end(), sample.sample16(), [](int16 v) { return mpt::saturate_cast<int16>(v * 4); });
			m_szNames[smp] = Names[drum];
		}
		const auto created = static_cast<INSTRUMENTINDEX>(m_nInstruments + 1);
		auto *ins = createInstrument(created, smp, Names[drum]);
		if(!ins)
			return 0;
		mapped = m_nInstruments = created;
		ins->NoteMap.fill(NOTE_MIDDLEC);
		if(fur)
		{
			FurInstrument scaled = *fur;
			if(fur->type == 13)
				scaled.volume = fur->opllVolume;
			SetFurEnvelope(*ins, scaled, 15, false, false, 3.0);
		}
		return mapped;
	};
	// Ударные режима ритма OPL: у каждого свой оператор, но тарелки и малый барабан
	// звучат от частот каналов 8 и 9 и множителей обеих тарелок.
	struct OPLRhythm { std::array<uint16, 2> frequency{}; std::array<uint8, 2> mult{1, 1}; };
	std::array<OPLRhythm, 32> oplRhythm;
	std::map<std::tuple<uint8, int, uint16, uint16, uint8, uint8>, INSTRUMENTINDEX> oplDrums;
	const auto oplDrumOf = [&](CHANNELINDEX channel)
	{
		uint8 drum = 0;
		for(CHANNELINDEX c = channel; c > 0 && psgLanes[c - 1].first == psgLanes[channel].first && song.PcmVoice(c - 1).wave == FurWave::OPLDrum; c--)
			drum++;
		return static_cast<uint8>(drum & 3);
	};
	const auto oplFrequency = [&](int note)
	{
		const double hertz = 440.0 * song.tuningRatio * std::exp2((note - 57) / 12.0);
		const uint32 value = mpt::saturate_round<uint32>(hertz * std::exp2(20) / 49716.0);
		uint32 block = 0;
		for(uint32 rest = value / 686; rest && block < 7; rest >>= 1)
			block++;
		return static_cast<uint16>((block << 10) | std::min<uint32>(value >> block, 0x3FF));
	};
	// Частоты и множители, которые ставит нота. Удары одной строки звучат от общих.
	const auto tuneOPLDrum = [&](CHANNELINDEX channel, int furIns, int note)
	{
		if(furIns < 0 || furIns >= instrumentCount)
			return;
		const FurInstrument &fur = furInstruments[furIns];
		const uint8 drum = oplDrumOf(channel);
		OPLRhythm &rhythm = oplRhythm[psgLanes[channel].first];
		if(fur.type == 32 && fur.opllFixedDrums)
		{
			for(size_t i = 0; i < 2; i++)
				rhythm.frequency[i] = fur.opllDrumFrequency[i + 1] & 0x1FFF;
		} else
		{
			rhythm.frequency[(drum == 1 || drum == 2) ? 1 : 0] = oplFrequency(note);
		}
		if(drum >= 2)
			rhythm.mult[drum == 2 ? 1 : 0] = fur.fmOps[fur.type == 32 ? drum : 0].mult & 15;
	};
	const auto assignOPLDrum = [&](CHANNELINDEX channel, int furIns) -> INSTRUMENTINDEX
	{
		static constexpr const char *Names[] = {"Snare", "Tom", "Top Cymbal", "Hi-Hat"};
		if(furIns < 0 || furIns >= instrumentCount)
			return 0;
		const FurInstrument &fur = furInstruments[furIns];
		const uint8 slot = psgLanes[channel].first, chip = song.oplDrumChip[slot] == 3 ? uint8(3) : uint8(2), drum = oplDrumOf(channel);
		// Набор ударных (тип 32) — по оператору на канал, обычный инструмент — первый оператор.
		const FurFMOperator &op = fur.fmOps[fur.type == 32 ? drum : 0];
		const OPLRhythm &rhythm = oplRhythm[slot];
		const bool cymbals = drum != 1;  // У тома только своя частота
		const uint16 first = cymbals ? rhythm.frequency[0] : uint16(0), second = drum == 0 ? uint16(0) : rhythm.frequency[1];
		auto &mapped = oplDrums[{drum, furIns, first, second, cymbals ? rhythm.mult[0] : uint8(0), cymbals && drum ? rhythm.mult[1] : uint8(0)}];
		if(mapped)
			return mapped;
		if(m_nInstruments >= 255 || m_nSamples >= MAX_SAMPLES - 1)
			return 0;
		const auto smp = ++m_nSamples;
		ModSample &sample = Samples[smp];
		sample.Initialize(MOD_TYPE_MPT);
		sample.uFlags.set(SMP_NODEFAULTVOLUME);
		sample.uFlags.set(CHN_16BIT);
		const std::array<uint8, 5> regs =
		{
			static_cast<uint8>((op.am << 7) | (op.vib << 6) | (op.sus << 5) | (op.ksr << 4) | (op.mult & 15)),
			static_cast<uint8>((op.ksl << 6) | std::min<uint8>(op.tl, 63)),
			static_cast<uint8>((std::min<uint8>(op.ar, 15) << 4) | std::min<uint8>(op.dr, 15)),
			static_cast<uint8>((op.sl << 4) | op.rr), static_cast<uint8>(op.ws & (song.oplDrumChip[slot] == 1 ? 0 : chip == 3 ? 7 : 3))
		};
		const auto pcm = chip == 3 ? RenderOPLDrum<ymfm::ymf262>(drum, regs, first, second, rhythm.mult, 0.5) : RenderOPLDrum<ymfm::ym3812>(drum, regs, first, second, rhythm.mult, 1.0);
		sample.nLength = static_cast<SmpLength>(pcm.size());
		sample.nC5Speed = 49716;
		if((flags & loadSampleData) && sample.AllocateSample())
			std::copy(pcm.begin(), pcm.end(), sample.sample16());
		m_szNames[smp] = fur.name;
		const auto created = static_cast<INSTRUMENTINDEX>(m_nInstruments + 1);
		auto *ins = createInstrument(created, smp, fur.name + " (" + Names[drum] + ")");
		if(!ins)
			return 0;
		mapped = m_nInstruments = created;
		ins->NoteMap.fill(NOTE_MIDDLEC);
		SetFurEnvelope(*ins, fur, 63, false, false, 0.75);
		return mapped;
	};
	// Один сэмплерный инструмент у Furnace играет на разных чипах, а уровень, шкала
	// громкости и панорама у них свои. Первому достаётся сам инструмент, остальным — копии.
	std::map<INSTRUMENTINDEX, int> sampleOwner;
	std::map<std::pair<INSTRUMENTINDEX, int>, INSTRUMENTINDEX> sampleCopies;
	const auto sampleForVoice = [&](CHANNELINDEX channel, INSTRUMENTINDEX index) -> INSTRUMENTINDEX
	{
		FurPcmVoice voice = song.PcmVoice(channel);
		if(voice.wave == FurWave::SoundUnit)
			voice.gainDb += 6.0;  // Волны этот чип делит пополам, а сэмплы нет
		const bool dac = voices[channel] != FurVoice::PCM;
		const int key = dac ? int32_max : mpt::saturate_round<int>(voice.gainDb * 10.0);
		const auto own = [&](INSTRUMENTINDEX i)
		{
			if(!dac)
				instrumentGain.emplace(i, voice.gainDb);
			// Сэмплы чип играет ступеньками, без сглаживания
			if(voice.wave == FurWave::SoundUnit && Instruments[i])
				Instruments[i]->resampling = SRCMODE_NEAREST;
			return i;
		};
		if(sampleOwner.emplace(index, key).first->second == key)
			return own(index);
		auto &mapped = sampleCopies[{index, key}];
		if(mapped)
			return mapped;
		if(m_nInstruments >= 255)
			return index;
		const auto created = static_cast<INSTRUMENTINDEX>(m_nInstruments + 1);
		auto *ins = AllocateInstrument(created);
		if(!ins)
			return index;
		m_nInstruments = created;
		*ins = *Instruments[index];
		std::map<SAMPLEINDEX, SAMPLEINDEX> copies;
		for(auto &smp : ins->Keyboard)
		{
			if(!smp || smp > GetNumSamples() || Samples[smp].uFlags[CHN_ADLIB])
				continue;
			auto &copy = copies[smp];
			if(!copy)
			{
				copy = smp;
				if(m_nSamples < MAX_SAMPLES - 1)
				{
					const auto to = ++m_nSamples;
					Samples[to] = Samples[smp];
					Samples[to].pData.pSample = nullptr;
					if(Samples[smp].HasSampleData())
						Samples[to].CopyWaveform(Samples[smp]);
					m_szNames[to] = m_szNames[smp];
					copy = to;
				}
			}
			smp = copy;
		}
		// У сэмпла старого режима своего инструмента Furnace нет
		const FurInstrument source = index <= furInstruments.size() ? furInstruments[index - 1] : FurInstrument{};
		SetFurEnvelope(*ins, dac ? source : FurMacroOnChip(source, voice), dac ? 127 : voice.maxVolume, dac, false, dac ? 0.0 : voice.dbStep);
		return mapped = own(created);
	};
	// DPCM NES идёт на одной из шестнадцати частот: ноте — своя копия сэмпла.
	std::map<int, INSTRUMENTINDEX> dpcmInstruments;
	std::map<std::pair<int, int>, SAMPLEINDEX> dpcmSamples;
	const auto assignDPCM = [&](CHANNELINDEX channel, int furIns) -> INSTRUMENTINDEX
	{
		static constexpr uint16 Rates[] = {4182, 4710, 5264, 5593, 6258, 7046, 7919, 8363, 9420, 11186, 12604, 13983, 16885, 21307, 24858, 33144};
		auto &mapped = dpcmInstruments[furIns];
		if(mapped || m_nInstruments >= 255)
			return mapped;
		const FurInstrument &fur = furInstruments[furIns];
		const auto created = static_cast<INSTRUMENTINDEX>(m_nInstruments + 1);
		auto *ins = createInstrument(created, 0, fur.name);
		if(!ins)
			return 0;
		mapped = m_nInstruments = created;
		instrumentGain.emplace(created, song.PcmVoice(channel).gainDb);
		ins->NoteMap.fill(NOTE_MIDDLEC);
		for(size_t n = 0; n < 120 && n + 12 < ins->Keyboard.size(); n++)
		{
			const int source = fur.mapped ? fur.noteMap[n].second : fur.sample;
			const int rate = fur.mapped && n < fur.dpcmRate.size() ? fur.dpcmRate[n] : static_cast<int>(n);
			if(source < 0 || source >= sampleCount)
				continue;
			auto &copy = dpcmSamples[{source, rate & 15}];
			if(!copy && m_nSamples < MAX_SAMPLES - 1)
			{
				copy = ++m_nSamples;
				const auto &original = Samples[source + 1];
				Samples[copy] = original;
				Samples[copy].pData.pSample = nullptr;
				if(original.HasSampleData())
					Samples[copy].CopyWaveform(original);
				Samples[copy].nC5Speed = Rates[rate & 15];
				m_szNames[copy] = m_szNames[source + 1];
			}
			ins->Keyboard[n + 12] = copy;
		}
		return mapped;
	};
	// Бочка в режиме ритма звучит у чипа вдвое громче обычного голоса: ей — копия
	// инструмента с уровнем на 6 дБ (восемь шагов) выше.
	std::map<int, INSTRUMENTINDEX> oplKicks;
	std::map<std::tuple<uint8, int, uint16>, INSTRUMENTINDEX> oplKickSamples;
	const auto assignOPLKickSample = [&](CHANNELINDEX channel, int furIns, int note) -> INSTRUMENTINDEX
	{
		if(furIns < 0 || furIns >= instrumentCount || furInstruments[furIns].type != 14)
			return 0;
		const FurInstrument &fur = furInstruments[furIns];
		const uint8 chip = std::max<uint8>(song.oplDrumChip[psgLanes[channel].first], 1);
		std::vector<uint16> frequencies;
		const PSGSequence &arp = fur.psg.macros[PSGPatch::Arpeggio];
		const auto arpNote = [&](int32 v)
		{
			const bool absolute = (v < 0) != ((v & 0x40000000) != 0);
			return absolute ? (v ^ 0x40000000) : note + v;
		};
		if(!arp.values.empty())
		{
			frequencies.assign(arp.delay, oplFrequency(note));
			for(size_t i = 0, ticks = static_cast<size_t>(song.tickRate * 3.0); i < arp.values.size() && frequencies.size() < ticks; i++)
			{
				frequencies.insert(frequencies.end(), std::max<uint8>(arp.speed, 1), oplFrequency(arpNote(arp.values[i])));
				if(i + 1 == arp.values.size() && arp.loop < arp.values.size())
					i = arp.loop - size_t(1);
			}
		} else
		{
			frequencies.push_back(oplFrequency(note));
		}
		auto &mapped = oplKickSamples[{chip, furIns, oplFrequency(note)}];
		if(mapped)
			return mapped;
		if(m_nInstruments >= 255 || m_nSamples >= MAX_SAMPLES - 1)
			return 0;
		const auto smp = ++m_nSamples;
		ModSample &sample = Samples[smp];
		sample.Initialize(MOD_TYPE_MPT);
		sample.uFlags.set(SMP_NODEFAULTVOLUME);
		sample.uFlags.set(CHN_16BIT);
		const OPLPatch patch = BuildFurOPLPatch(fur, chip, song.extraCompat[16] != 0);
		const auto pcm = chip == 3 ? RenderOPLKick<ymfm::ymf262>(patch, frequencies, 1.0 / song.tickRate, 0.5) : RenderOPLKick<ymfm::ym3812>(patch, frequencies, 1.0 / song.tickRate, 1.0);
		sample.nLength = static_cast<SmpLength>(pcm.size());
		sample.nC5Speed = 49716;
		if((flags & loadSampleData) && sample.AllocateSample())
			std::copy(pcm.begin(), pcm.end(), sample.sample16());
		m_szNames[smp] = fur.name;
		const auto created = static_cast<INSTRUMENTINDEX>(m_nInstruments + 1);
		auto *ins = createInstrument(created, smp, fur.name + " (Kick)");
		if(!ins)
			return 0;
		mapped = m_nInstruments = created;
		ins->NoteMap.fill(NOTE_MIDDLEC);
		SetFurEnvelope(*ins, fur, 63, false, false, 0.75);
		return mapped;
	};
	const auto isOPLKick = [&](CHANNELINDEX c)
	{
		return voices[c] == FurVoice::OPL && c + 1u < voices.size() && psgLanes[c + 1].first == psgLanes[c].first && song.PcmVoice(c + 1).wave == FurWave::OPLDrum;
	};
	const auto assignOPLKick = [&](int furIns) -> INSTRUMENTINDEX
	{
		const auto index = static_cast<INSTRUMENTINDEX>(furIns + 1);
		const ModInstrument *source = (furIns >= 0 && furIns < instrumentCount) ? Instruments[index] : nullptr;
		const SAMPLEINDEX from = source ? source->Keyboard[NOTE_MIDDLEC - NOTE_MIN] : 0;
		if(!from || !Samples[from].uFlags[CHN_ADLIB])
			return index;
		auto &mapped = oplKicks[furIns];
		if(mapped)
			return mapped;
		if(m_nInstruments >= 255 || m_nSamples >= MAX_SAMPLES - 1)
			return index;
		const auto smp = ++m_nSamples;
		Samples[smp] = Samples[from];
		Samples[smp].pData.pSample = nullptr;  // Данные у копии свои
		Samples[smp].AllocateSample();
		OPLPatch patch = Samples[from].adlib;
		for(size_t op = (patch[10] & 1) ? 0 : 1; op < 2; op++)
			patch[2 + op] = static_cast<uint8>((patch[2 + op] & 0xC0) | std::max((patch[2 + op] & 0x3F) - 8, 0));
		Samples[smp].adlib = patch;  // Не SetAdlib: он снял бы макросы
		m_szNames[smp] = furInstruments[furIns].name + " (Kick)";
		mapped = ++m_nInstruments;
		auto *ins = AllocateInstrument(mapped, smp);
		if(!ins)
			return index;
		*ins = *source;
		ins->Keyboard.fill(smp);
		ins->name = m_szNames[smp];
		return mapped;
	};
	// Голоса чипов, которых в движке нет, играет цикл нужной формы.
	// Фильтр Sound Unit принадлежит каналу и переживает смену инструмента. Для кольцевой
	// модуляции нужен и соседний канал: инструмент, форма, скважность и нота в 1/128
	// полутона, а ещё насколько быстрее нашей она скользит за тик.
	struct FurUnitState
	{
		int cutoff = 16380, resonance = 0, control = 0;
		int partnerWave = -1, partnerDuty = 0, partnerPitch = 0, partnerSlide = 0;
		// Сброс фазы, развёртки, скольжения среза и скважности за тик, своё скольжение и громкость ноты
		int sync = 0, cutoffSlide = 0, dutySlide = 0, slide = 0, volume = 127;
		std::array<FurBakedTick::Sweep, 3> sweeps{};
		auto Key() const
		{
			return std::array<int, 21>{cutoff, resonance, control, partnerWave, partnerDuty, partnerPitch, partnerSlide, sync, cutoffSlide, dutySlide, slide, volume,
				sweeps[0].period, sweeps[0].bound, sweeps[0].value, sweeps[1].period, sweeps[1].bound, sweeps[1].value, sweeps[2].period, sweeps[2].bound, sweeps[2].value};
		}
	};
	// Команда развёртки инструмента: 0 — громкость, 1 — частота, 2 — срез
	const auto unitSweep = [](const FurInstrument::UnitCommand &command)
	{
		static constexpr uint8 Target[] = {1, 0, 2};
		return std::make_pair(Target[command.command], FurBakedTick::Sweep{command.speed, command.bound, command.value, true});
	};
	std::map<std::tuple<std::array<int, 21>, int, int, int, int, int>, INSTRUMENTINDEX> waveInstruments;
	std::map<int, std::vector<FurUnitState>> ringPartners;
	FurWaves::Cache waveCycles;
	std::map<std::tuple<int, int, int>, std::vector<float>> waveTables;
	// Таблица по номеру: несуществующую Furnace заменяет первой, а без таблиц — пилой.
	const auto waveOf = [&](int table) -> const std::vector<float> &
	{
		static const std::vector<float> Saw = []
		{
			std::vector<float> saw;
			for(int i = 0; i < 32; i++)
				saw.push_back(static_cast<float>(i * 2.0 / 31.0 - 1.0));
			return saw;
		}();
		if(song.waves.empty())
			return Saw;
		return song.waves[(table < 0 || static_cast<size_t>(table) >= song.waves.size()) ? 0 : table];
	};
	const auto tableSize = [&](const FurPcmVoice &voice, const FurInstrument *fur, int table) -> std::pair<int, int>
	{
		int width = voice.waveWidth, top = voice.waveTop ? voice.waveTop : (fur && fur->type == 29) ? 15 : 255;
		if(width < 0 || (!width && fur && fur->useWave))
			width = fur ? fur->waveLength : 32;
		if(width <= 0)
			width = std::max(static_cast<int>(waveOf(table).size()), 1);
		return {std::min(width, 256), top};
	};
	// Номер инструмента, если его звук меняют макросы: такие сэмплы пишутся на каждую ноту.
	struct BakedInstrument { int fur = -1, table = -1, duty = -1; FurUnitState unit; FurPcmVoice voice; std::map<uint8, SAMPLEINDEX> notes; FurSID3::State sid3; };
	std::map<INSTRUMENTINDEX, BakedInstrument> bakedInstruments;
	const auto waveStep = [&](const FurPcmVoice &voice, const FurInstrument *fur, int duty, int shape, int table, int extra = -1, int note = 48, int partner = 0)
	{
		FurWaveStep step;
		step.wave = voice.wave;
		step.periods = std::exp2(-voice.octave);
		if(voice.kind != FurWaves::Kind::None)
		{
			int form = (fur && fur->waveMacro) ? shape : table;
			if(voice.kind == FurWaves::Kind::SID || voice.kind == FurWaves::Kind::SID6581)
			{
				form &= 15;
				if(form == 1 || form == 2 || form == 4)
				{
					step.wave = form == 1 ? FurWave::Triangle : FurWave::Pulse;
					step.saw = form == 2;
					step.duty = 1.0 - std::clamp(duty, 0, 4095) / 4096.0;
					return step;
				}
				if(!(form & 4) || (form & 8))
					duty = 0;
			} else if(voice.kind == FurWaves::Kind::TIA)
			{
				form = FurWaves::TIAShape(form & 15, note);
				duty = 0;
			} else if(voice.kind == FurWaves::Kind::MSM5232)
			{
				form = voice.parts;
			} else if(voice.kind == FurWaves::Kind::AY8930)
			{
				form = (form < 0 || !(fur && fur->waveMacro) ? 1 : form & 7) | ((std::max(extra, -1) + 1) << 8);
				duty = 0;
			} else if(voice.kind == FurWaves::Kind::POKEY)
			{
				const int control = std::max(duty, 0);
				const bool fast = (voice.parts == 0 && (control & 64)) || (voice.parts == 2 && (control & 32));
				form = FurWaves::POKEYShape(form, note, fast, (control & 1) && !fast);
				// Фильтр: первый голос слушает третий, второй — четвёртый
				duty = (voice.parts == 0 && (control & 4)) || (voice.parts == 1 && (control & 2)) ? partner : 0;
			} else if(voice.kind == FurWaves::Kind::PowerNoise)
			{
				form = static_cast<int>(static_cast<uint32>(extra < 0 ? 0x5555 : extra & 0xFFFF) << 16) | (fur ? fur->powerTapA | (fur->powerTapB << 4) | ((fur->powerControl & 1) << 8) : 0x21);
			} else if(voice.kind == FurWaves::Kind::PowerSlope)
			{
				form = fur ? fur->powerControl | (fur->powerSlope[0] << 6) | (fur->powerSlope[1] << 14) | (fur->powerSlope[2] << 22) | (fur->powerSlope[3] << 26) : (255 << 6) | (1 << 22);
			}
			const auto &cycle = waveCycles.Get(voice.kind, form, duty);
			if(!cycle.points.empty())
			{
				step.wave = FurWave::Table;
				step.cycle = &cycle.points;
				step.periods = cycle.ownRate ? 1.0 : cycle.periods * std::exp2(-voice.octave - (fur ? fur->powerOctave : 0));
				step.shape = &cycle;
				return step;
			}
		}
		if(voice.wave == FurWave::SoundUnit)
		{
			step.unit = (fur && fur->waveMacro ? shape : std::max(table, 0)) & 7;
			step.unitDuty = duty >= 0 ? duty & 127 : 63;
		} else if(voice.wave == FurWave::VeraPSG)
		{
			step.saw = shape == 1;
			step.wave = shape == 2 ? FurWave::Triangle : shape == 3 ? FurWave::Noise : FurWave::Pulse;
			step.duty = ((duty >= 0 ? duty & 63 : 63) + 1) / 128.0;
		} else if(voice.wave == FurWave::Pulse)
		{
			static constexpr double Duties[] = {0.125, 0.25, 0.5, 0.75};
			step.duty = Duties[duty >= 0 ? duty & 3 : 2];
		} else if(voice.wave == FurWave::Triangle)
		{
			step.level = 127.0;
		} else if(voice.wave == FurWave::Noise)
		{
			step.wave = FurWave::Noise;
		} else
		{
			// Таблица SNES вдвое тише его сэмплов, у остальных — наравне с ними.
			step.wave = FurWave::Table;
			step.level = (voice.wave == FurWave::Table || (fur && fur->type == 29)) ? 64.0 : 127.0;
			if(fur && fur->waveMacro)
				table = shape;
			else if(fur && fur->synth.enabled)
				table = fur->synth.wave1;
			const auto [width, top] = tableSize(voice, fur, table);
			auto &cycle = waveTables[{table, width, top}];
			if(cycle.empty())
				cycle = FurWaves::Centered(FurWaves::Quantize(waveOf(table), width, top), top);
			step.cycle = &cycle;
			if(voice.waveWidth < 0)
				step.periods *= width / 32.0;  // N163 ведёт адрес, и короткая таблица звучит выше
		}
		return step;
	};
	const auto usesShape = [](const FurPcmVoice &voice) { return voice.wave == FurWave::SoundUnit || voice.wave == FurWave::VeraPSG || voice.wave == FurWave::Table || voice.wave == FurWave::Sample; };
	const auto usesDuty = [](const FurPcmVoice &voice) { return voice.wave == FurWave::SoundUnit || voice.wave == FurWave::VeraPSG || voice.wave == FurWave::Pulse || voice.wave == FurWave::Noise || voice.kind != FurWaves::Kind::None; };
	const auto playsTable = [](const FurPcmVoice &voice, const FurInstrument *fur) { return voice.wave == FurWave::Table || (voice.wave == FurWave::Sample && fur && fur->useWave); };
	const auto needsBaking = [&](const FurPcmVoice &voice, const FurInstrument *fur, const FurWaveStep &step)
	{
		const bool sid = voice.kind == FurWaves::Kind::SID || voice.kind == FurWaves::Kind::SID6581;
		if(fur && sid && (fur->extra > 0 || !fur->dutySteps.values.empty() || !fur->extraSteps.values.empty()))
			return true;
		if(fur && fur->envelopeSteps.values.size() && voice.kind == FurWaves::Kind::AY8930)
			return true;
		if(fur && (!fur->pitchInPeriods || voice.toneClock > 0.0) && std::any_of(fur->pitchSteps.values.begin(), fur->pitchSteps.values.end(), [](int32 v) { return v != 0; }))
			return true;
		if(fur && step.shape && FurWaves::PerNote(voice.kind, *step.shape))
			return true;
		if(fur && fur->synth.Moves() && !step.shape && playsTable(voice, fur))
			return true;
		const auto varies = [](const PSGSequence &seq) { return seq.values.size() > 1 && std::adjacent_find(seq.values.begin(), seq.values.end(), std::not_equal_to<int32>()) != seq.values.end(); };
		return fur && ((usesDuty(voice) && varies(fur->dutySteps)) || (usesShape(voice) && varies(fur->waveSteps))
			|| (varies(fur->noteSteps) && fur->arpeggio.values.empty()) || ((voice.kind == FurWaves::Kind::AY8930 || voice.kind == FurWaves::Kind::PowerNoise) && varies(fur->extraSteps))
			|| std::any_of(fur->filterSteps.values.begin(), fur->filterSteps.values.end(), [](int32 v) { return (v & 14) != 0; }));
	};
	uint64 bakedFrames = 0;
	// Сэмплы пишутся в конце, сразу в несколько потоков
	struct BakeJob { SAMPLEINDEX smp; std::vector<FurBakedTick> ticks; size_t loopTick; double tickSeconds; std::unique_ptr<std::deque<std::vector<float>>> cycles; std::unique_ptr<FurSID3::Note> sid3; };
	std::vector<BakeJob> bakeJobs;
	std::map<std::pair<INSTRUMENTINDEX, uint8>, double> noteSeconds;  // Сколько самое большее звучит нота инструмента
	const auto bakeNote = [&](BakedInstrument &baked, uint8 note, double noteLength = 6.0) -> SAMPLEINDEX
	{
		auto &smp = baked.notes[note];
		if(smp)
			return smp;
		// Предел общей длины — для испорченных файлов
		if(m_nSamples >= MAX_SAMPLES - 1 || bakedFrames > 60000000)
		{
			baked.notes.erase(note);
			return 0;
		}
		const FurInstrument &fur = furInstruments[baked.fur];
		if(baked.voice.kind == FurWaves::Kind::SID3)
		{
			auto job = std::make_unique<FurSID3::Note>();
			for(const auto &[source, partner, interval, values] : baked.sid3.partners)
			{
				auto other = std::make_shared<FurSID3::Note>();
				other->patch = furInstruments[partner].sid3;
				other->state.values = values;
				other->pitch = note + interval - NOTE_MIDDLEC;
				other->tuning = baked.voice.tuning;
				other->fixedPitch = [](int32 v) { return static_cast<double>(ConvertNote(v) - NOTE_MIDDLEC); };
				job->partners.emplace_back(static_cast<uint8>(source), std::move(other));
			}
			job->patch = fur.sid3;
			job->state = baked.sid3;
			job->pitch = note - NOTE_MIDDLEC;
			job->tuning = baked.voice.tuning;
			job->tickSeconds = 1.0 / std::clamp(song.tickRate, 1.0, 1000.0);
			job->seconds = std::clamp(noteLength + 0.1, 0.5, 12.0);
			job->fixedPitch = [](int32 v) { return static_cast<double>(ConvertNote(v) - NOTE_MIDDLEC); };
			job->last = baked.voice.parts == 6;
			if(job->last && fur.useSample)
			{
				int source = fur.sample, played = note - NOTE_MIN - 12;
				if(fur.mapped && played >= 0 && static_cast<size_t>(played) < fur.noteMap.size())
					std::tie(played, source) = fur.noteMap[played];
				if(source >= 0 && source < sampleCount && Samples[source + 1].HasSampleData())
				{
					const auto &from = Samples[source + 1];
					job->sample.resize(from.nLength);
					for(SmpLength i = 0; i < from.nLength; i++)
						job->sample[i] = from.uFlags[CHN_16BIT] ? from.sample16()[i] : static_cast<int16>(from.sample8()[i] * 256);
					if(from.uFlags[CHN_LOOP])
					{
						job->loopStart = from.nLoopStart;
						job->loopEnd = from.nLoopEnd;
					}
					job->sampleRate = from.nC5Speed * std::exp2((ConvertNote(played) - NOTE_MIDDLEC) / 12.0) * baked.voice.tuning;
				}
			} else if(job->last && fur.sid3.table)
			{
				for(const int value : FurWaves::Quantize(waveOf(std::max(baked.sid3[FurSID3::State::Table], 0)), 256, 255))
					job->table.push_back(static_cast<uint8>(value));
			}
			smp = ++m_nSamples;
			auto &sample = Samples[smp];
			sample.Initialize(MOD_TYPE_MPT);
			sample.uFlags.set(SMP_NODEFAULTVOLUME);
			sample.nC5Speed = mpt::saturate_round<uint32>(FurSID3::OutputRate * std::exp2((NOTE_MIDDLEC - note) / 12.0) * tuningRatio);
			m_szNames[smp] = fur.name;
			if(flags & loadSampleData)
			{
				bakedFrames += static_cast<uint64>(job->seconds * FurSID3::OutputRate);
				bakeJobs.push_back({smp, {}, 0, 0.0, nullptr, std::move(job)});
			}
			return smp;
		}
		const bool sid = baked.voice.kind == FurWaves::Kind::SID || baked.voice.kind == FurWaves::Kind::SID6581;
		const PSGSequence *sequences[] = {&fur.dutySteps, &fur.waveSteps, &fur.noteSteps, &fur.cutoffSteps, &fur.resonanceSteps, &fur.filterSteps, &fur.extraSteps, &fur.pitchSteps, &fur.envelopeSteps, &fur.envelopeNumSteps, &fur.envelopeDenSteps, &fur.syncSteps};
		std::array<PSGMacroState, 12> states;
		double envelopeHertz = 1789773.0 / 256.0 / std::max(fur.envelopePeriod, 1);
		int sidDuty = std::max(baked.duty, 0), sidCutoff = fur.cutoff;
		int64 slide = 0;
		for(size_t i = 0; i < states.size(); i++)
		{
			states[i].wait = sequences[i]->delay;
			states[i].value = i == 0 ? baked.duty : i == 1 ? fur.waveShape : i == 3 ? (sid || fur.cutoffSteps.values.empty() ? 16380 : 16383) : i == 4 ? (sid ? fur.resonance : baked.unit.resonance) : i == 5 ? (sid ? fur.filterMode : baked.unit.control) : i == 6 ? fur.extra : i == 11 ? baked.unit.sync : 0;
		}
		// Sound Unit: регистры, которые меняются от тика к тику
		const bool unit = baked.voice.wave == FurWave::SoundUnit;
		const double chipRate = baked.voice.chipRate;
		auto sweeps = baked.unit.sweeps;
		for(auto &sweep : sweeps)
			sweep.set = true;
		const bool chip = unit && (fur.switchRoles || baked.unit.sync || !fur.unitCommands.empty() || std::any_of(fur.syncSteps.values.begin(), fur.syncSteps.values.end(), [](int32 v) { return v != 0; })
			|| std::any_of(sweeps.begin(), sweeps.end(), [](const auto &sweep) { return sweep.value != 0; }));
		int unitCutoff = (states[3].value & 16383) * baked.unit.cutoff / 16380, unitDuty = std::max(baked.duty, 0) << 5, commandWait = 0;
		size_t commandAt = 0;
		double slideTime = 0.0;
		std::vector<FurBakedTick> ticks;
		std::map<std::array<uint32, 41>, size_t> seen;
		// Синтез таблиц: свой цикл на каждый тик
		std::unique_ptr<FurWaves::Synth> synth;
		auto cycles = std::make_unique<std::deque<std::vector<float>>>();  // На них указывают тики
		auto &synthCycles = *cycles;
		const int firstTable = (fur.synth.enabled && !fur.waveMacro) ? fur.synth.wave1 : fur.waveMacro ? fur.waveShape : baked.table;
		const auto [synthWidth, synthTop] = tableSize(baked.voice, &fur, firstTable);
		int synthTable = firstTable;
		if(fur.synth.Moves() && playsTable(baked.voice, &fur))
			synth = std::make_unique<FurWaves::Synth>(fur.synth, synthTop, FurWaves::Quantize(waveOf(firstTable), synthWidth, synthTop), FurWaves::Quantize(waveOf(fur.synth.wave2), synthWidth, synthTop));
		size_t loopTick = 0;
		const double tickSeconds = 1.0 / std::clamp(song.tickRate, 1.0, 1000.0);
		const size_t MaxTicks = chip ? std::clamp<size_t>(static_cast<size_t>((fur.switchRoles && baked.unit.slide > 0 ? 12.0 : std::clamp(noteLength + 0.1, 0.5, 6.0)) / tickSeconds), 1, 4096) : std::clamp<size_t>(static_cast<size_t>(10.0 / tickSeconds), 1, 512);
		for(;;)
		{
			std::array<uint32, 41> key{};
			key[38] = static_cast<uint32>(sidDuty);
			key[39] = static_cast<uint32>(sidCutoff);
			key[40] = static_cast<uint32>(slide);
			// Биения меняются всё время, пока нота скользит, и так же всё, что едет само
			const bool sliding = unit && (baked.unit.partnerSlide || baked.unit.cutoffSlide || baked.unit.dutySlide || baked.unit.slide || commandAt < fur.unitCommands.size()
				|| (chip && std::any_of(sweeps.begin(), sweeps.end(), [](const auto &sweep) { return sweep.value != 0; })));
			bool ended = !synth && !sliding;
			if(sliding)
				key[40] ^= static_cast<uint32>(ticks.size() << 16);
			if(synth)
			{
				const uint64 state = synth->State();
				key[36] = static_cast<uint32>(state);
				key[37] = static_cast<uint32>(state >> 32);
			}
			for(size_t i = 0; i < states.size(); i++)
			{
				key[i * 3] = static_cast<uint32>(states[i].next);
				key[i * 3 + 1] = states[i].wait;
				key[i * 3 + 2] = static_cast<uint32>(states[i].value);
				ended &= sequences[i]->values.empty() || states[i].next >= sequences[i]->values.size();
			}
			const auto [at, inserted] = seen.try_emplace(key, ticks.size());
			if(ticks.size() && (ended || !inserted || ticks.size() >= MaxTicks))
			{
				loopTick = (!ended && !inserted) ? at->second : ticks.size() - 1;
				break;
			}
			std::array<bool, 12> had{};
			for(size_t i = 0; i < states.size(); i++)
				had[i] = states[i].Tick(*sequences[i], false);
			if(sid)
			{
				// Относительные макросы SID прибавляются к тому, что есть
				if(had[0])
					sidDuty = (fur.dutyRelative ? sidDuty - states[0].value : states[0].value) & 4095;
				if(had[3])
					sidCutoff = std::clamp<int>(fur.cutoffRelative ? sidCutoff + states[3].value : states[3].value, 0, 2047);
			}
			if(had[7])
				slide = fur.pitchRelative ? std::clamp<int64>(slide + states[7].value, -32768, 32767) : states[7].value;
			const int32 arp = states[2].value;
			double pitch = note - NOTE_MIDDLEC;
			if((arp < 0) != ((arp & 0x40000000) != 0))
				pitch = ConvertNote(arp ^ 0x40000000) - NOTE_MIDDLEC;
			else
				pitch += arp;
			const int chipNote = static_cast<int>(std::floor(pitch + 0.5)) + 48;
			if(!fur.pitchInPeriods)
				pitch += slide / 128.0;
			int partner = 0;
			if(baked.voice.kind == FurWaves::Kind::POKEY && baked.unit.partnerWave >= 0)
			{
				const int control = states[0].value;
				const bool fast = baked.voice.parts == 0 && (control & 32);
				partner = FurWaves::POKEYPeriod(baked.unit.partnerWave & 7, note - NOTE_MIDDLEC + 48 + baked.unit.partnerPitch / 128.0, fast, (control & 1) && !fast);
			}
			auto shape = waveStep(baked.voice, &fur, sid ? sidDuty : states[0].value, states[1].value, baked.table, states[6].value, chipNote, partner);
			if(synth)
			{
				if(fur.waveMacro && states[1].value != synthTable)
					synth->ChangeWave(FurWaves::Quantize(waveOf(synthTable = states[1].value), synthWidth, synthTop));
				synth->Tick();
				if(!shape.shape)
				{
					auto cycle = FurWaves::Centered(synth->Output(), synthTop);
					if(synthCycles.empty() || synthCycles.back() != cycle)
						synthCycles.push_back(std::move(cycle));
					shape.cycle = &synthCycles.back();
				}
			}
			double hertz = 261.625565 * std::exp2(std::clamp(pitch, -72.0, 132.0) / 12.0) * baked.voice.tuning;
			if(baked.voice.toneClock > 0.0)
				hertz = baked.voice.toneClock / std::clamp(std::round(baked.voice.toneClock / hertz) - (fur.pitchInPeriods ? slide : 0), 1.0, static_cast<double>(baked.voice.maxPeriod));
			const double toneHertz = hertz;
			if(shape.shape)
				hertz = FurWaves::Hertz(baked.voice.kind, *shape.shape, baked.voice.kind == FurWaves::Kind::TIA ? (fur.waveMacro ? states[1].value : std::max(baked.table, 0)) & 15 : states[0].value, chipNote, hertz, song.compat[3] != 0);
			if(unit)
			{
				unitCutoff = std::clamp(unitCutoff + baked.unit.cutoffSlide * 4, 0, 16383);
				if(had[3])
					unitCutoff = (states[3].value & 16383) * baked.unit.cutoff / 16380;
				unitDuty = std::clamp(unitDuty - baked.unit.dutySlide, 0, 4095);
				if(had[0])
					unitDuty = std::max<int>(states[0].value, 0) << 5;
				if(baked.unit.dutySlide)
					shape.unitDuty = (unitDuty >> 5) & 127;
				if(!fur.switchRoles)
					hertz = std::min(hertz, 65535.0 / 4194304.0 * chipRate);
			}
			ticks.push_back({shape, hertz,
				unit ? unitCutoff : states[3].value & 16383, std::clamp<int>(states[4].value, 0, 255), states[5].value & 15});
			if(unit)
				ticks.back().chipRate = chipRate;
			if(chip)
			{
				auto &tick = ticks.back();
				const bool first = ticks.size() == 1;
				tick.chip = true;
				tick.volume = baked.unit.volume;
				tick.setVolume = first;
				tick.setCutoff = first || had[3] || baked.unit.cutoffSlide;
				tick.setFrequency = first || had[2] || had[7];
				const int sync = states[11].value & 0xFFFF;
				if(fur.switchRoles)
				{
					// Нота задаёт период сброса, а высоту самой волны — макрос
					tick.timer = sync ? std::min(chipRate / hertz, 65535.0) : 0.0;
					tick.frequency = sync / 4194304.0 * chipRate;
					tick.setFrequency = first || had[11];
				} else if(sync)
					tick.timer = sync;
				if(sync && baked.unit.slide && !fur.switchRoles)
				{
					// Высоту держит сброс фазы: скольжение меняет только тембр и целиком остаётся в сэмпле
					tick.frequency = std::min(hertz * std::exp2(baked.unit.slide * static_cast<double>(ticks.size() - 1) / 1536.0), 65535.0 / 4194304.0 * chipRate);
					tick.setFrequency = true;
				} else if(sync && baked.unit.slide)
				{
					// Сэмпл скользит вместе с нотой, а высота самой волны и срез от неё не зависят
					const double ratio = std::exp2(baked.unit.slide * slideTime / 1536.0);
					slideTime += 1.0 / ratio;
					tick.frequency /= ratio;
					tick.setFrequency = true;
					if(!sweeps[2].value)
					{
						tick.cutoff = mpt::saturate_round<int>(tick.cutoff / ratio);
						tick.setCutoff = true;
					}
				}
				if(first)
					tick.sweeps = sweeps;
				if(commandAt < fur.unitCommands.size() && --commandWait <= 0)
				{
					commandWait = 0;
					for(int count = 0; count < 8 && commandAt < fur.unitCommands.size(); count++)
					{
						const auto &command = fur.unitCommands[commandAt];
						if(command.command == 4)
							break;  // Ждёт отпускания
						if(command.command < 3)
						{
							const auto [target, sweep] = unitSweep(command);
							sweeps[target] = tick.sweeps[target] = sweep;
						} else if(command.command == 3)
						{
							commandWait = command.value + 1;
							commandAt++;
							break;
						} else if(command.command == 5 || command.command == 6)
						{
							commandAt = command.value;
							continue;
						}
						commandAt++;
					}
				}
			}
			if(shape.unit >= 0 && (states[5].value & 1))
			{
				auto &tick = ticks.back();
				tick.ring = true;
				tick.partner.unit = baked.unit.partnerWave;
				tick.partner.unitDuty = baked.unit.partnerDuty;
				const double partnerPitch = (baked.unit.partnerPitch + baked.unit.partnerSlide * static_cast<double>(ticks.size() - 1)) / 128.0;
				tick.partnerFrequency = std::min(261.625565 * std::exp2(std::clamp(partnerPitch, -72.0, 132.0) / 12.0) * baked.voice.tuning, 65535.0 / 4194304.0 * chipRate);
			}
			if(const int mode = (fur.waveMacro ? states[1].value : 1) & 7; baked.voice.kind == FurWaves::Kind::AY8930 && (mode & 4) && !fur.envelopeSteps.values.empty())
			{
				auto &tick = ticks.back();
				tick.envelope = states[8].value & 15;
				tick.envelopeOnly = !(mode & 3);
				tick.envelopeStart = had[8];
				// Нулевая доля оставляет частоту прежней; макрос одной доли берёт вторую за единицу
				const int num = fur.envelopeNumSteps.values.empty() ? (fur.envelopeDenSteps.values.empty() ? 0 : 1) : states[9].value;
				const int den = fur.envelopeDenSteps.values.empty() ? (num ? 1 : 0) : states[10].value;
				if(num > 0 && den > 0)
				{
					tick.envelopeRatio = den;
					envelopeHertz = toneHertz * num / den;
				}
				tick.envelopeHertz = envelopeHertz;
			}
			if(sid)
			{
				auto &tick = ticks.back();
				const int mode = states[5].value & 7;
				tick.filter = states[6].value > 0 ? ((mode & 1) ? 2 : 0) | ((mode & 2) ? 8 : 0) | ((mode & 4) ? 4 : 0) | 16 : 0;
				const double c = sidCutoff / 2047.0;
				tick.hertz = baked.voice.kind == FurWaves::Kind::SID ? 30.0 + 12500.0 * c : 220.0 + 17800.0 / (1.0 + std::exp(-(c - 0.68) * 13.0));
				tick.damping = 1.0 / (0.707 + (states[4].value & 15) / 15.0);
			}
		}
		smp = ++m_nSamples;
		auto &sample = Samples[smp];
		sample.Initialize(MOD_TYPE_MPT);
		sample.uFlags.set(SMP_NODEFAULTVOLUME);
		sample.nC5Speed = mpt::saturate_round<uint32>(44100.0 * std::exp2((NOTE_MIDDLEC - note) / 12.0) * tuningRatio);
		m_szNames[smp] = fur.name;
		if(flags & loadSampleData)
		{
			bakedFrames += static_cast<uint64>((ticks.size() * tickSeconds + 1.0) * 44100.0);
			bakeJobs.push_back({smp, std::move(ticks), loopTick, tickSeconds, std::move(cycles), nullptr});
		}
		return smp;
	};
	const auto assignWave = [&](CHANNELINDEX channel, int furIns, int table, int dutySelect, FurUnitState unit = {}) -> INSTRUMENTINDEX
	{
		const FurPcmVoice voice = song.PcmVoice(channel);
		const FurInstrument *fur = (furIns >= 0 && furIns < instrumentCount) ? &furInstruments[furIns] : nullptr;
		const int duty = (fur && fur->duty >= 0) ? fur->duty : dutySelect;
		const FurWaveStep step = waveStep(voice, fur, duty, fur ? fur->waveShape : 0, table, fur ? fur->extra : -1);
		if(step.unit >= 0 ? (fur && fur->waveMacro) : (step.wave != FurWave::Table || (step.shape && !FurWaves::Selects(voice.kind))))
			table = -1;
		else if(fur && fur->waveMacro)
			table = fur->waveShape;
		if(voice.kind == FurWaves::Kind::POKEY && fur && unit.partnerWave >= 0)
		{
			auto &partners = ringPartners[furIns];
			if(std::none_of(partners.begin(), partners.end(), [&](const auto &other) { return other.Key() == unit.Key(); }))
			{
				if(partners.size() >= 24)
					unit = partners.back();
				else
					partners.push_back(unit);
			}
		} else if(step.unit < 0 || !fur)
		{
			unit = {};
		} else
		{
			// Лишнее состояние канала не должно плодить инструменты
			int control = fur->filterSteps.values.empty() ? unit.control : 0;
			for(const int32 value : fur->filterSteps.values)
				control |= value;
			if(!fur->filterSteps.values.empty())
				unit.control = 0;
			if(!(control & 14))
			{
				unit.cutoff = 16380;
				unit.cutoffSlide = 0;
				unit.sweeps[2].value = 0;
			}
			if(!fur->syncSteps.values.empty())
				unit.sync = 0;
			const bool synced = (unit.sync || std::any_of(fur->syncSteps.values.begin(), fur->syncSteps.values.end(), [](int32 v) { return v != 0; }));
			if(!synced)
				unit.slide = 0;
			if(!unit.sweeps[1].value && std::none_of(fur->unitCommands.begin(), fur->unitCommands.end(), [](const auto &command) { return command.command == 0; }))
				unit.volume = 127;
			for(auto &sweep : unit.sweeps)
			{
				if(!sweep.value)
					sweep = {};
			}
			if(!(control & 14) || !fur->resonanceSteps.values.empty())
				unit.resonance = 0;
			if(!(control & 1))
			{
				unit.partnerWave = -1;
				unit.partnerDuty = unit.partnerPitch = unit.partnerSlide = 0;
			} else
			{
				auto &partners = ringPartners[furIns];
				if(std::none_of(partners.begin(), partners.end(), [&](const auto &other) { return other.Key() == unit.Key(); }))
				{
					if(partners.size() >= 24)
						unit = partners.back();
					else
						partners.push_back(unit);
				}
			}
		}
		const bool baking = needsBaking(voice, fur, step) || unit.control || unit.partnerWave >= 0 || unit.sync || unit.dutySlide
			|| (step.unit >= 0 && fur && (fur->switchRoles || !fur->unitCommands.empty() || std::any_of(fur->syncSteps.values.begin(), fur->syncSteps.values.end(), [](int32 v) { return v != 0; })))
			|| std::any_of(unit.sweeps.begin(), unit.sweeps.end(), [](const auto &sweep) { return sweep.value != 0; });
		auto &mapped = waveInstruments[{unit.Key(), static_cast<int>(voice.wave) | (static_cast<int>(voice.kind) << 8) | (voice.kind == FurWaves::Kind::POKEY ? (voice.parts + 1) << 16 : 0), furIns, table, duty, mpt::saturate_round<int>(voice.gainDb * 10.0)}];
		if(!mapped)
			instrumentGain[static_cast<INSTRUMENTINDEX>(m_nInstruments + 1)] = voice.gainDb;
		if(mapped)
			return mapped;
		if(m_nInstruments >= 255 || m_nSamples >= MAX_SAMPLES - 1)
			return 0;
		// У волнового канала Game Boy своей огибающей нет
		FurInstrument plain;
		if(fur && fur->envelope == FurInstrument::Envelope::GameBoy && voice.wave == FurWave::Table && voice.kind == FurWaves::Kind::None)
		{
			plain = *fur;
			plain.envelope = FurInstrument::Envelope::None;
			plain.volume.clear();
			plain.volumeADSR = false;
		}
		const FurInstrument &shaped = plain.type ? plain : fur ? *fur : plain;
		const auto created = static_cast<INSTRUMENTINDEX>(m_nInstruments + 1);
		if(baking)
		{
			auto *ins = createInstrument(created, 0, fur->name);
			if(!ins)
				return 0;
			SetFurEnvelope(*ins, shaped, voice.maxVolume, false, false, voice.dbStep);
			bakedInstruments[created] = {furIns, table, duty, unit, voice, {}, {}};
			mapped = m_nInstruments = created;
			return mapped;
		}
		const auto smp = ++m_nSamples;
		auto &sample = Samples[smp];
		sample.Initialize(MOD_TYPE_MPT);
		sample.uFlags.set(SMP_NODEFAULTVOLUME);
		// Таблица повторяет каждое значение: у чипа это ступеньки, а не плавная линия.
		const bool noise = step.wave == FurWave::Noise || step.unit == 4 || step.unit == 5;
		constexpr SmpLength CyclePoints = 256;
		const bool smooth = step.cycle && fur && fur->type == 29;  // SNES сам сглаживает ступеньки
		const SmpLength cycleLength = step.cycle ? mpt::align_up<SmpLength>(CyclePoints, static_cast<SmpLength>(step.cycle->size())) : step.unit >= 0 ? 256 : 128;
		sample.nLength = noise ? 32768 : cycleLength;
		const double pointsPerPeriod = cycleLength / (step.periods * (smooth ? cycleLength / step.cycle->size() : 1));
		sample.nC5Speed = mpt::saturate_round<uint32>(261.625565 * pointsPerPeriod * tuningRatio * voice.tuning);
		if((flags & loadSampleData) && sample.AllocateSample())
		{
			int8 *out = sample.sample8();
			// Отсчёт берётся в середине своего отрезка, поэтому края формы ровные
			FurWaveOscillator oscillator(0.5 / pointsPerPeriod);
			for(SmpLength i = 0; i < sample.nLength; i++)
				out[i] = static_cast<int8>(std::clamp(std::lround(oscillator.Point(step, 1.0 / pointsPerPeriod)), -128l, 127l));
		}
		sample.nLoopStart = 0;
		sample.nLoopEnd = sample.nLength;
		sample.uFlags.set(CHN_LOOP);
		m_szNames[smp] = fur ? fur->name : channelNames[channel];
		auto *ins = createInstrument(created, smp, fur ? fur->name : channelNames[channel]);
		if(!ins)
			return 0;
		mapped = m_nInstruments = created;
		if(fur)
		{
			SetFurEnvelope(*ins, shaped, voice.maxVolume, false, false, voice.dbStep);
			SetFurArpeggio(*ins, *fur, &Samples[smp]);
		}
		return mapped;
	};

	std::map<std::tuple<int, bool, int, std::array<int, FurSID3::State::Count>, decltype(FurSID3::State::partners)>, INSTRUMENTINDEX> sid3Instruments;
	const auto assignSID3 = [&](CHANNELINDEX channel, int furIns, const FurSID3::State &state) -> INSTRUMENTINDEX
	{
		if(furIns < 0 || furIns >= instrumentCount || furInstruments[furIns].type != 66)
			return 0;
		const FurPcmVoice voice = song.PcmVoice(channel);
		auto &mapped = sid3Instruments[{furIns, voice.parts == 6, mpt::saturate_round<int>(voice.gainDb * 10.0), state.values, state.partners}];
		if(mapped || m_nInstruments >= 255)
			return mapped;
		const auto created = static_cast<INSTRUMENTINDEX>(m_nInstruments + 1);
		auto *ins = createInstrument(created, 0, furInstruments[furIns].name);
		if(!ins)
			return 0;
		FurInstrument shaped = furInstruments[furIns];
		if(state[FurSID3::State::Sustain] >= 0)
			shaped.sid3.s = static_cast<uint8>(state[FurSID3::State::Sustain]);
		if(state[FurSID3::State::Release] >= 0)
			shaped.sid3.r = static_cast<uint8>(state[FurSID3::State::Release]);
		SetFurEnvelope(*ins, shaped, voice.maxVolume);
		instrumentGain[created] = voice.gainDb;
		bakedInstruments[created] = {furIns, -1, -1, {}, voice, {}, state};
		return mapped = m_nInstruments = created;
	};

	if(flags & loadPatternData)
	{
		// SID3: что эффекты поставили каналу поверх инструмента
		struct SID3Channel { FurSID3::State state; int instrument = -1, note = -1, volume = 255, played = -1; bool changed = false; };
		std::vector<SID3Channel> sid3Channels(voices.size());
		const auto isSID3 = [&](CHANNELINDEX c) { return voices[c] == FurVoice::PCM && song.PcmVoice(c).kind == FurWaves::Kind::SID3; };
		const auto updateSID3 = [&](CHANNELINDEX c, const auto &source)
		{
			using State = FurSID3::State;
			auto &own = sid3Channels[c];
			auto &state = own.state;
			if(source.volume >= 0)
				own.volume = std::min<int>(source.volume, 255);
			if(source.instrument >= 0 && source.instrument != own.instrument)
			{
				own.instrument = source.instrument;
				own.changed = true;
			}
			// Смена инструмента действует на ноте, эффекты той же строки — уже после неё
			if(source.note >= 0 && source.note < 180)
			{
				const auto known = [&](int ins) { return ins >= 0 && ins < instrumentCount; };
				if(own.changed && known(own.instrument))
				{
					state.Change(known(own.played) ? &furInstruments[own.played].sid3 : nullptr, furInstruments[own.instrument].sid3);
					own.played = own.instrument;
				}
				own.changed = false;
				own.note = source.note;
			}
			for(const auto &[fx, param] : source.effects)
			{
				const int value = std::max<int>(param, 0) & 255;
				if(fx >= 0x10 && fx <= 0x4F)
					state[State::Cutoff + (fx >> 4) - 1] = ((fx & 15) << 8 | value) << 4;
				else if(fx >= 0x50 && fx <= 0x5F)
					state[State::Duty] = ((fx & 15) << 8 | value) << 4;
				else if(fx == 0x60)
					state[(song.PcmVoice(c).parts == 6) ? State::Table : State::Wave] = value;
				else if(fx == 0x61)
					state[State::Special] = value % 58;
				else if(fx == 0x62)
					state[State::Modulation] = value & 7;
				else if(fx == 0x64)
					state[State::RingSource] = value % 8;
				else if(fx == 0x65 || fx == 0x66)
					state[State::SyncSource + fx - 0x65] = value % 7;
				else if(fx >= 0x6D && fx <= 0x70)
				{
					auto &taps = state[State::Taps];
					const int shift = (fx - 0x6D) * 8;
					taps = ((taps < 0 ? static_cast<int>(FurSID3::Patch{}.taps) : taps) & ~(0xFF << shift)) | ((value & (fx == 0x70 ? 0x3F : 0xFF)) << shift);
				} else if(fx == 0x7F)
					state[State::Inversion] = value & 3;
				else if(fx >= 0xA0 && fx <= 0xA3)
				{
					constexpr State::Field fields[] = {State::Shape, State::Connection, State::Matrix, State::Enabled};
					constexpr int masks[] = {7, 3, 15, 1};
					state[fields[fx - 0xA0] + ((value >> 4) & 3)] = value & masks[fx - 0xA0];
				} else if(fx >= 0x67 && fx <= 0x6B)
					state[State::Attack + fx - 0x67] = value;
				else if(fx == 0x6C)
					state[State::Mix] = value % 5;
				else if(fx >= 0x71 && fx <= 0x74)
					state[State::Resonance + fx - 0x71] = value;
				else if(fx == 0x75)
					state[State::OneBit] = value & 1;
				else if(fx >= 0x76 && fx <= 0x79)
					state[State::Volume + fx - 0x76] = value;
				else if(fx >= 0x7A && fx <= 0x7D)
					state[State::Distortion + fx - 0x7A] = value;
				else if(fx == 0x7E)
					state[State::Feedback] = value;
				else if(fx == 0xA4 || fx == 0xA5)
					state[State::DutySlide] = (fx == 0xA4 ? value : -value) * 16;
				else if(fx >= 0xA6 && fx <= 0xAD)
					state[State::Slide + (fx - 0xA6) / 2] = ((fx & 1) ? -value : value) * 16;
			}
		};
		// Настройки канала вместе с теми, кто его модулирует
		const auto stateSID3 = [&](CHANNELINDEX c, int furIns, const FurRow *next)
		{
			using State = FurSID3::State;
			auto state = sid3Channels[c].state;
			if(furIns < 0 || furIns >= instrumentCount)
				return state;
			// Скольжение, начатое сразу за нотой, слышно в ней самой
			if(next && next->note < 0)
			{
				for(const auto &[fx, param] : next->effects)
				{
					const int value = std::max<int>(param, 0) & 255;
					if(fx == 0xA4 || fx == 0xA5)
						state[State::DutySlide] = (fx == 0xA4 ? value : -value) * 16;
					else if(fx >= 0xA6 && fx <= 0xAD)
						state[State::Slide + (fx - 0xA6) / 2] = ((fx & 1) ? -value : value) * 16;
				}
			}
			const auto &patch = furInstruments[furIns].sid3;
			// Ступени в четверть октавы: разница внутри них не слышна
			const auto level = [&](int volume) { return volume <= 0 ? 1 : mpt::saturate_round<int>(255.0 * std::exp2(std::round(std::log2(volume / 255.0) * 4.0) / 4.0)); };
			bool shaped = (state[State::Feedback] >= 0 ? state[State::Feedback] : patch.feedback) > 0;
			for(size_t i = 0; i < FurSID3::Filters; i++)
			{
				const bool enabled = state[State::Enabled + i] >= 0 ? state[State::Enabled + i] != 0 : patch.filters[i].enabled;
				shaped |= enabled && (state[State::Distortion + i] >= 0 ? state[State::Distortion + i] : patch.filters[i].distortion) > 0;
			}
			if(shaped)
				state[State::Level] = level(sid3Channels[c].volume);
			const int bits = state[State::Modulation] >= 0 ? state[State::Modulation] : (patch.ring ? 1 : 0) | (patch.sync ? 2 : 0) | (patch.phase ? 4 : 0);
			const uint8 own[] = {patch.ringSource, patch.syncSource, patch.phaseSource};
			const int number = song.PcmVoice(c).parts;
			uint32 added = 0;
			for(int i = 0; i < 3; i++)
			{
				const int source = state[State::RingSource + i] >= 0 ? state[State::RingSource + i] : own[i];
				const int other = c - number + source;
				if(!(bits & (1 << i)) || source >= 7 || source == number || (added & (1u << source)) || other < 0 || other >= static_cast<int>(voices.size()) || !isSID3(static_cast<CHANNELINDEX>(other)))
					continue;
				const auto &partner = sid3Channels[other];
				const int instrument = partner.instrument >= 0 ? partner.instrument : firstInstrument[other];
				if(partner.note < 0 || sid3Channels[c].note < 0 || instrument < 0 || instrument >= instrumentCount)
					continue;
				added |= 1u << source;
				auto values = partner.state.values;
				if(i == 2)
					values[State::Level] = level(partner.volume);
				state.partners.emplace_back(source, instrument, partner.note - sid3Channels[c].note, values);
			}
			return state;
		};
		const auto slideSID3 = [&](CHANNELINDEX c, unsigned ticks)
		{
			auto &own = sid3Channels[c];
			if(own.instrument < 0 || own.instrument >= instrumentCount)
				return;
			for(size_t i = 0; i < FurSID3::Filters; i++)
			{
				if(const int step = own.state[FurSID3::State::Slide + i])
				{
					int &cutoff = own.state[FurSID3::State::Cutoff + i];
					cutoff = std::clamp((cutoff < 0 ? furInstruments[own.instrument].sid3.filters[i].cutoff : cutoff) + step * static_cast<int>(ticks), 0, 65535);
				}
			}
		};
		std::vector<int> currentInstrument = firstInstrument;
		std::vector<unsigned> bank(voices.size(), 0);
		std::vector<bool> legacyDAC(voices.size(), false);
		// Старый режим сэмплов (legacySample.cpp): без сэмплерного инструмента нота
		// выбирает номер сэмпла. У одних каналов он включён сразу, у других — эффектом 17xx.
		std::vector<bool> legacySwitch(voices.size(), false);
		for(size_t c = 0; c < voices.size(); c++)
		{
			const auto [slot, lane] = song.psgLanes[c];
			const uint8 chip = song.chips[slot];
			legacySwitch[c] = song.IsDAC(static_cast<CHANNELINDEX>(c)) || chip == 0x05 || chip == 0xb0 || (chip == 0x88 && lane < 2) || (chip == 0x96 && lane == 1);
			if(voices[c] != FurVoice::PCM || song.PcmVoice(static_cast<CHANNELINDEX>(c)).wave != FurWave::Sample)
				continue;
			legacyDAC[c] = chip == 0x06 || chip == 0xf1 || chip == 0x8b || chip == 0x9b || chip == 0xa9 || chip == 0xaa || chip == 0xab || chip == 0xb2 || chip == 0xb3 || (song.opn[slot] && !song.opn[slot]->rhythm());
		}
		// Текущая подстройка E5xx в канале: повтор того же значения ничего не
		// меняет, и в узор его не пишем. У Furnace E580 («по центру») стоит в
		// треках на каждой второй строке, и узор пестрел бессмысленными +80.
		std::vector<uint8> finePitch(voices.size(), 0x80);
		std::vector<int> lastInstrument(voices.size(), 0);
		std::vector<int> fixedRateSelect(voices.size(), -1);
		std::vector<int> gbInstrument(voices.size(), -1), waveSelect(voices.size(), 0), dutySelect(voices.size(), -1), cutoffSelect(voices.size(), 16380);
		// Sound Unit: что сейчас стоит в канале и чем он звучит — для фильтра и соседа с кольцевой модуляцией
		const auto chipMaximum = [&](CHANNELINDEX c)
		{
			const auto voice = voices[c];
			return voice == FurVoice::PSG || voice == FurVoice::Noise ? 15 : voice == FurVoice::PCM ? song.PcmVoice(c).maxVolume
				: voice == FurVoice::OPL ? 63 : 127;
		};
		std::vector<int> furVolume(voices.size()), furVolumeSpeed(voices.size(), 0);
		for(CHANNELINDEX c = 0; c < voices.size(); c++)
			furVolume[c] = (chipMaximum(c) << 8) | 0xFF;
		struct UnitChannel { FurUnitState filter; int instrument = -1, wave = 0, duty = 63, note = -1, slide = 0, rowVolume = -1; bool cutoffMacro = false, sample = false; int sampleControl = 0, macro = -1, macroCutoff = -1; bool synced = false; double pitch = 0.0; std::array<int, 21> sounding{}; std::optional<FurRow> replaced; };
		std::vector<int> unitMacros;  // Настройки фильтра для сэмплов: команды Z81 и дальше
		std::vector<UnitChannel> unitChannels(voices.size());
		const bool hasUnit = [&] { for(CHANNELINDEX c = 0; c < voices.size(); c++) if(voices[c] == FurVoice::PCM && song.PcmVoice(c).wave == FurWave::SoundUnit) return true; return false; }();
		const auto updateUnit = [&](CHANNELINDEX c, const auto &source)
		{
			auto &state = unitChannels[c];
			state.rowVolume = source.volume;
			if(source.instrument >= 0 && source.instrument < instrumentCount)
				state.instrument = source.instrument;
			for(const auto &[fx, param] : source.effects)
			{
				const int value = std::max<int>(param, 0) & 255;
				if(fx == 0x01 || fx == 0x02)
					state.slide = (fx == 0x01 ? value : -value) * std::max<int>(song.extraCompat[13], 1);  // В 1/128 полутона за тик
				else if(fx == 0x03)
					state.slide = 0;
				else if(fx == 0x10)
					state.wave = value & 7;
				else if(fx == 0x12)
					state.duty = value & 127;
				else if(fx == 0x13)
					state.filter.resonance = value;
				else if(fx == 0x14)
					state.filter.control = value & 15;
				else if(fx >= 0x15 && fx <= 0x1A)
				{
					auto &period = state.filter.sweeps[(fx - 0x15) / 2].period;
					period = (fx & 1) ? (period & 0xFF00) | value : (period & 0xFF) | (value << 8);
				} else if(fx >= 0x1B && fx <= 0x1D)
					state.filter.sweeps[fx - 0x1B].bound = value;
				else if(fx == 0x1E)
					state.filter.sync = (state.filter.sync & 0xFF00) | value;
				else if(fx == 0x1F)
					state.filter.sync = (state.filter.sync & 0xFF) | (value << 8);
				else if(fx >= 0x20 && fx <= 0x22)
					state.filter.sweeps[fx - 0x20].value = value;
				else if(fx == 0x23 || fx == 0x24)
					state.filter.dutySlide = fx == 0x23 ? value : -value;
				else if(fx == 0x25 || fx == 0x26)
					state.filter.cutoffSlide = fx == 0x25 ? value : -value;
				else if(fx >= 0x40 && fx <= 0x4F)
				{
					cutoffSelect[c] = ((fx & 15) << 8 | value) * 4;
					if(!state.cutoffMacro)
						state.filter.cutoff = cutoffSelect[c];
				}
			}
			if(source.note >= 180 && source.note <= 181)
				state.note = -1;
			if(source.note < 0 || source.note >= 180)
				return;
			state.note = source.note;
			if(state.instrument < 0)
				return;
			const auto &fur = furInstruments[state.instrument];
			if(fur.waveMacro)
				state.wave = (fur.waveSteps.values.empty() ? fur.waveShape : fur.waveSteps.values.back()) & 7;
			if(fur.duty >= 0)
				state.duty = (fur.dutySteps.values.empty() ? fur.duty : fur.dutySteps.values.back()) & 127;
		};
		// Нота, высоту которой держит сброс фазы: скольжения и вибрато в узоре её бы расстроили.
		// Они остаются в сэмпле, а смена таймера, развёртки или скольжения посреди ноты
		// берёт следующий сэмпл с той высоты волны, до которой доехало.
		const auto updateSync = [&](CHANNELINDEX c, const FurRow &source, unsigned ticks)
		{
			auto &own = unitChannels[c];
			own.replaced.reset();
			const FurInstrument *fur = own.instrument >= 0 ? &furInstruments[own.instrument] : nullptr;
			const bool isNote = source.note >= 0 && source.note < 180;
			const auto &sync = fur ? fur->syncSteps.values : std::vector<int32>{};
			if(isNote)
			{
				own.synced = fur && !fur->switchRoles && fur->type != 4 && !fur->useSample
					&& (sync.empty() ? own.filter.sync != 0 : std::any_of(sync.begin(), sync.end(), [](int32 v) { return v != 0; }));
				own.pitch = source.note;
			}
			if(own.note < 0)
				own.synced = false;
			if(!own.synced)
				return;
			auto state = own.filter;
			state.slide = own.slide;
			state.partnerWave = own.wave;
			state.partnerDuty = own.duty;
			if(!sync.empty())
				state.sync = 0;
			const auto key = state.Key();
			auto &row = own.replaced.emplace(source);
			for(auto &[fx, param] : row.effects)
			{
				if(fx == 0x00 || fx == 0x01 || fx == 0x02 || fx == 0x03 || fx == 0x04 || fx == 0xe1 || fx == 0xe2 || fx == 0xe5 || fx == 0xf1 || fx == 0xf2)
					fx = param = -1;
			}
			const bool plain = fur->volume.size() <= 1 && fur->waveSteps.values.size() <= 1 && fur->noteSteps.values.empty() && fur->unitCommands.empty();
			if(!isNote && source.note < 0 && plain && key != own.sounding && (own.filter.sync || !sync.empty()))
			{
				row.note = std::clamp(mpt::saturate_round<int>(own.pitch), 0, 179);
				row.instrument = own.instrument;
			}
			if(row.note >= 0)
				own.sounding = key;
			own.pitch = std::clamp(own.pitch + own.slide * static_cast<double>(ticks) / 128.0, 0.0, 179.0);
		};
		// Фильтр ноты и сосед; после неё в канале остаётся то, на чём кончились макросы
		// POKEY: фильтр первых двух голосов ведут третий и четвёртый
		struct POKEYChannel { int note = -1, fine = 0, instrument = -1; };
		std::vector<POKEYChannel> pokeyChannels(voices.size());
		const auto isPOKEY = [&](CHANNELINDEX c) { return voices[c] == FurVoice::PCM && song.PcmVoice(c).kind == FurWaves::Kind::POKEY; };
		const auto pokeyState = [&](CHANNELINDEX c, int furIns)
		{
			FurUnitState state;
			if(!isPOKEY(c) || song.PcmVoice(c).parts > 1 || furIns < 0 || furIns >= instrumentCount || c + 2u >= voices.size() || !isPOKEY(c + 2))
				return state;
			const auto &steps = furInstruments[furIns].dutySteps.values;
			const int filter = song.PcmVoice(c).parts ? 2 : 4;
			if(steps.empty() ? !(std::max(dutySelect[c], 0) & filter) : std::none_of(steps.begin(), steps.end(), [&](int32 v) { return (v & filter) != 0; }))
				return state;
			const auto &own = pokeyChannels[c], &partner = pokeyChannels[c + 2];
			if(own.note < 0 || partner.note < 0)
				return state;
			state.partnerWave = waveSelect[c + 2];
			if(partner.instrument >= 0 && partner.instrument < instrumentCount && !furInstruments[partner.instrument].waveSteps.values.empty())
				state.partnerWave = furInstruments[partner.instrument].waveSteps.values.back();
			state.partnerPitch = (partner.note - own.note) * 128 + partner.fine - own.fine;
			return state;
		};
		const auto unitState = [&](CHANNELINDEX c, int furIns, bool isNote)
		{
			auto &own = unitChannels[c];
			auto state = own.filter;
			const FurInstrument *fur = furIns >= 0 && furIns < instrumentCount ? &furInstruments[furIns] : nullptr;
			const bool cutoffMacro = fur && !fur->cutoffSteps.values.empty();
			if(cutoffMacro)
				state.cutoff = cutoffSelect[c];
			state.slide = own.slide;
			state.volume = std::clamp((own.rowVolume >= 0 ? own.rowVolume : furVolume[c] >> 8) & ~7, 32, 127);
			const auto [slot, lane] = psgLanes[c];
			for(CHANNELINDEX other = 0; other < voices.size(); other++)
			{
				if(psgLanes[other].first != slot || psgLanes[other].second != ((lane + 1) & 7) || voices[other] != FurVoice::PCM)
					continue;
				const auto &partner = unitChannels[other];
				if(partner.note < 0)
					break;
				state.partnerWave = partner.wave;
				state.partnerDuty = partner.duty;
				state.partnerPitch = (static_cast<int>(ConvertNote(partner.note - 60)) - NOTE_MIDDLEC) * 128;
				if(partner.instrument >= 0 && !furInstruments[partner.instrument].noteSteps.values.empty())
				{
					const int32 arp = furInstruments[partner.instrument].noteSteps.values.back();
					if((arp < 0) != ((arp & 0x40000000) != 0))
						state.partnerPitch = (static_cast<int>(ConvertNote(arp ^ 0x40000000)) - NOTE_MIDDLEC) * 128;
					else
						state.partnerPitch += arp * 128;
				}
				state.partnerSlide = partner.slide - own.slide;
				break;
			}
			if(isNote && fur)
			{
				own.cutoffMacro = cutoffMacro;
				if(cutoffMacro)
					own.filter.cutoff = (fur->cutoffSteps.values.back() & 16383) * cutoffSelect[c] / 16380;
				if(!fur->resonanceSteps.values.empty())
					own.filter.resonance = fur->resonanceSteps.values.back() & 255;
				if(!fur->filterSteps.values.empty())
					own.filter.control = fur->filterSteps.values.back() & 15;
				if(!fur->syncSteps.values.empty())
					own.filter.sync = fur->syncSteps.values.back() & 0xFFFF;
				for(const auto &command : fur->unitCommands)
				{
					if(command.command < 3)
					{
						const auto [target, sweep] = unitSweep(command);
						own.filter.sweeps[target] = sweep;
					}
				}
			}
			return state;
		};
		// Без макроса и эффекта у импульса NES и Game Boy скважность 0 — самый узкий
		for(size_t c = 0; c < voices.size(); c++)
		{
			if(const uint8 chip = song.chips[song.psgLanes[c].first]; voices[c] == FurVoice::PCM && song.PcmVoice(c).wave == FurWave::Pulse && (chip == 0x06 || chip == 0x8b || chip == 0x04 || chip == 0xe3))
				dutySelect[c] = 0;
			if(song.PcmVoice(c).kind == FurWaves::Kind::POKEY)
				waveSelect[c] = 5;
		}
		for(CHANNELINDEX c = 0; c < voices.size(); c++)
		{
			if(song.PcmVoice(c).kind == FurWaves::Kind::SAA)
				waveSelect[c] = 1;  // Чистый тон, пока не сказано иначе
		}
		// Тембр канала FM с правками эффектов и инструмент, которым он сейчас играет.
		std::vector<FurVoiceState> voiceState(voices.size());
		// Громкость канала в Furnace живёт сама по себе: note on её не трогает,
		// нота звучит тем уровнем, что стоит на канале сейчас, а меняют его
		// отдельные строки с одной только громкостью. OpenMPT же на каждой новой
		// ноте ставит громкость сэмпла, то есть полную, и после тихого места
		// нота прорывается громкой. Поэтому текущая громкость канала ведётся
		// здесь и выписывается в колонку громкости на каждой ноте, у которой
		// своей громкости нет. Нот без громкости в треках кратно больше, чем с
		// ней: на `mushroom hill alt 2` первый канал даёт 23 ноты с громкостью
		// против 342 без.
		// Громкость канала считается здесь же и проставляется каждой ноте явно.
		// У Furnace нота без громкости играет на текущей громкости канала, и
		// пустая колонка значит «как было». Так точнее по оригиналу, но модуль
		// перестаёт описывать сам себя: глядя на строку, нельзя сказать, как
		// громко она прозвучит, надо знать всю историю канала. Это дважды
		// подводило — при перемотке и при подстановке, — и мешает править
		// вручную. Поэтому импорт ведёт громкость сам, теми же единицами и той
		// же арифметикой, что и движок (0-256 с дробным остатком), и пишет её в
		// колонку. Повторно используемых паттернов у нас нет: на каждую позицию
		// в порядке создаётся свой, поэтому записанное число верно всегда.
		std::vector<int> currentVolume(voices.size(), 256);
		std::vector<int> volumeFraction(voices.size(), 0);
		std::vector<uint8> volumeSlide(voices.size(), 0);
		// Громкость канала так, как её считает сам Furnace: в единицах чипа,
		// 8.8 (`chan.volume`), и скорость её скольжения за тик (`volSpeed`).
		// Нужна эффектам F3/F4/F8/F9/FA: у нас для них нет команды с тем же
		// шагом, и громкость, которую они дают, выписывается в колонку
		// громкости строка за строкой. Пока таких эффектов нет, на узор это
		// не влияет: обычное скольжение 0Axy по-прежнему ведёт движок.
		// Скольжение громкости идёт нашим расчётом (F3/F4/FA), а не движком.
		std::vector<bool> importedVolumeSlide(voices.size(), false);
		// Последняя громкость CMD_FM_EXT_VOLUME, выписанная этим расчётом.
		std::vector<int> extVolume(voices.size(), -1);
		// На следующей строке выписать громкость, на которой встало наше скольжение.
		std::vector<bool> syncVolume(voices.size(), false);
		Order().resize(orders);
		double currentRate = song.tickRate;
		// Скорость арпеджио у этой версии Furnace общая на песню: `E0xx` меняет её
		// всем каналам сразу (arpSpeedGlobal). У нас это команда `=xx` (CMD_ARP_SPEED).
		for(ORDERINDEX order = 0; order < orders; order++)
		{
			const auto pat = Patterns.InsertAny(rows);
			if(pat == PATTERNINDEX_INVALID)
				return false;
			Order()[order] = pat;
			auto &pattern = Patterns[pat];
			// Ноты, чья задержка длиннее строки, переезжают на ту строку, где
			// они и прозвучат. Раскладываем их не сразу, а после прохода:
			// целевую строку цикл ещё не видел и затёр бы перенесённую ноту.
			std::vector<std::tuple<ROWINDEX, ROWINDEX, CHANNELINDEX, ModCommand>> delayed;
			// Отложенные отпускания FCxx: строка, канал, тик строки.
			std::vector<std::tuple<ROWINDEX, CHANNELINDEX, uint8>> releases;
			// Значения команд CMD_OPL этого паттерна по (строка, канал, слот): их
			// продолжение #xx ставится, когда паттерн уже разложен.
			std::map<std::tuple<ROWINDEX, CHANNELINDEX, uint8>, uint8> oplValues;
			for(ROWINDEX row = 0; row < rows; row++)
			{
				const auto &rowTime = rowTiming.rows[order * rows + row];
				for(CHANNELINDEX c = 0; hasUnit && c < voices.size(); c++)
				{
					if(voices[c] != FurVoice::PCM || song.PcmVoice(c).wave != FurWave::SoundUnit)
						continue;
					if(const auto p = patterns.find({c, arrangement[c * orders + order]}); p != patterns.end())
					{
						updateUnit(c, p->second[row]);
						updateSync(c, p->second[row], rowTime.ticks);
					}
				}
				for(CHANNELINDEX c = 0; c < voices.size(); c++)
				{
					if(!isPOKEY(c))
						continue;
					const auto p = patterns.find({c, arrangement[c * orders + order]});
					if(p == patterns.end())
						continue;
					auto &own = pokeyChannels[c];
					const auto &source = p->second[row];
					if(source.instrument >= 0)
						own.instrument = source.instrument;
					if(source.note >= 0 && source.note < 180)
						own.note = source.note;
					for(const auto &[fx, param] : source.effects)
					{
						if(fx == 0xe5)
							own.fine = std::max<int>(param, 0) - 128;
					}
				}
				for(CHANNELINDEX c = 0; c < voices.size(); c++)
				{
					if(!isSID3(c))
						continue;
					if(row || order)
						slideSID3(c, rowTiming.rows[order * rows + row - 1].ticks);
					if(const auto p = patterns.find({c, arrangement[c * orders + order]}); p != patterns.end())
						updateSID3(c, p->second[row]);
				}
				for(CHANNELINDEX c = 0; c < voices.size(); c++)
				{
					if(song.PcmVoice(c).wave != FurWave::OPLDrum)
						continue;
					const auto p = patterns.find({c, arrangement[c * orders + order]});
					if(p != patterns.end() && p->second[row].note >= 0 && p->second[row].note < 180)
						tuneOPLDrum(c, p->second[row].instrument >= 0 ? p->second[row].instrument : currentInstrument[c], p->second[row].note - 60);
				}
				for(CHANNELINDEX c = 0; c < voices.size(); c++)
				{
					const auto p = patterns.find({c, arrangement[c * orders + order]});
					if(p == patterns.end())
						continue;
					const auto &sourceRow = unitChannels[c].replaced ? *unitChannels[c].replaced : p->second[row];
					auto &cell = *pattern.GetpModCommand(row, c);
					const auto voice = voices[c];
					if(sourceRow.instrument >= 0 && sourceRow.instrument < instrumentCount)
						currentInstrument[c] = sourceRow.instrument;
					const int furIns = currentInstrument[c];
					const int extOperator = extOpOf(c);
					const bool extMacros = extOperator >= 0 && extOperator < FurCSMLane && song.extVolumeFlags && !song.noExtMacros[psgLanes[c].first];
					const bool releaseTL = extMacros && furIns >= 0 && furInstruments[furIns].operatorTL[extOperator]
						&& (sourceRow.note == 181 || sourceRow.note == 182);
					bool releaseVolume = false;
					if(extMacros && (sourceRow.note == 181 || sourceRow.note == 182))
					{
						const auto patch = extInstruments.find({furIns, extOperator});
						if(patch != extInstruments.end() && Instruments[patch->second])
						{
							const auto &sample = Samples[Instruments[patch->second]->Keyboard[NOTE_MIDDLEC - NOTE_MIN]];
							releaseVolume = sample.GetFMVolumeMacro() != nullptr;
						}
					}
					const bool dacChannel = song.IsDAC(c);
					// Канал 6 бывает и обычным FM-каналом: сэмпл играет либо старый
					// режим DAC, либо сэмплерный инструмент на нём.
					const bool dacNote = dacChannel && (legacyDAC[c] || (furIns >= 0
						&& (furInstruments[furIns].type == 4 || furInstruments[furIns].type == 41)));
					INSTRUMENTINDEX ins = furIns >= 0 ? static_cast<INSTRUMENTINDEX>(furIns + 1) : 0;
					if(voice == FurVoice::PSG && song.ay[psgLanes[c].first].clock)
					{
						for(const auto &[fx, param] : sourceRow.effects)
						{
							const uint8 value = static_cast<uint8>(std::max<int16>(0, param));
							if(fx == 0x20)
								ayModes[c] = (value + 1) & 7;
							else if(fx == 0x22)
								ayModes[c] = static_cast<uint8>((ayModes[c] & 3) | ((value & 15) ? 4 : 0));
							else if(fx == 0x29)
								ayAuto[c] = value;
						}
					}
					const int note = sourceRow.note;
					if(note >= 0 && note < 180)
						cell.note = static_cast<ModCommand::NOTE>(ConvertNote(note - 60));
					else if(voice == FurVoice::PCM && note >= 180 && note <= 182)
					{
						// Сэмплерный чип (YMZ280B) ключа как у FM не имеет: OFF у
						// Furnace глушит голос сразу (`^^^`), а `===` и REL только
						// отпускают макросы — звук идёт дальше. Отпускание макроса у
						// нас — это `===`, но лишь при точке отпускания в макросе
						// громкости: без неё `===` начал бы гасить ноту. В athletic
						// rrt из-за прежнего `===` на OFF и пропущенных REL сэмплы
						// звенели дальше, чем у Furnace.
						if(note == 180 && (song.chips[psgLanes[c].first] == 0x05 || song.chips[psgLanes[c].first] == 0xb0 || song.chips[psgLanes[c].first] == 0x96))
							legacyDAC[c] = false;
						// Голос с огибающей самого чипа OFF не глушит, а отпускает
						const auto hardware = furIns >= 0 ? furInstruments[furIns].envelope : FurInstrument::Envelope::None;
						if(note != 182 && (hardware == FurInstrument::Envelope::SID || hardware == FurInstrument::Envelope::SID3 || hardware == FurInstrument::Envelope::SNES))
							cell.note = NOTE_KEYOFF;
						else if(note == 180)
							cell.note = NOTE_NOTECUT;
						else if(furIns >= 0 && (furInstruments[furIns].volumeADSR || furInstruments[furIns].volumeRelease < furInstruments[furIns].volume.size()))
							cell.note = NOTE_KEYOFF;
					}
					else if(note == 180 || note == 181)
						// В Furnace и note off, и note release снимают ключ, то есть
						// отпускают огибающую: у YM2612 команда ставит keyOff, а не
						// глушит канал. Поэтому обоим соответствует `===`, а не `^^^`.
						// Разница между ними только в освобождении макросов.
						cell.note = NOTE_KEYOFF;
					else if(note == 182 && !releaseTL && !releaseVolume)
						unsupported++;
					const bool psg = voice == FurVoice::PSG || voice == FurVoice::Noise;
					const bool noiseMode = voice == FurVoice::Noise && std::any_of(sourceRow.effects.begin(), sourceRow.effects.end(),
						[](const auto &effect) { return effect.first == 0x20; });
					if(psg && (sourceRow.instrument >= 0 || cell.IsNote() || noiseMode))
						ins = assignPSG(c, furIns);
					if(voice == FurVoice::PCM && song.PcmVoice(c).fixedRate)
					{
						// 20xx и макрос duty — делитель частоты чипа.
						for(const auto &[fx, param] : sourceRow.effects)
						{
							if(fx == 0x20)
								fixedRateSelect[c] = param;
						}
						if(song.chips[psgLanes[c].first] == 0xe3 && note >= 0 && note < 180)
						{
							// Supervision: одну из четырёх частот выбирает нота
							const int played = furIns >= 0 && furIns < instrumentCount && furInstruments[furIns].mapped && note >= 60 ? furInstruments[furIns].noteMap[note - 60].first : note;
							fixedRateSelect[c] = 3 - (played & 3);
						}
						const int select = furIns >= 0 && furInstruments[furIns].duty >= 0 ? furInstruments[furIns].duty : fixedRateSelect[c];
						ins = assignFixed(furIns, song.FixedRate(c, select));
					}
					const bool rhythm = voice == FurVoice::PCM && song.PcmVoice(c).wave == FurWave::Rhythm;
					const bool opllDrum = voice == FurVoice::PCM && song.PcmVoice(c).wave == FurWave::OPLLDrum;
					// YM2413 без режима ритма: тембр 16 на последних трёх каналах — ударный по ноте.
					const bool noteDrum = voice == FurVoice::OPL && cell.IsNote() && song.opll[psgLanes[c].first] && !song.vrc7 && psgLanes[c].second >= 6
						&& furIns >= 0 && furIns < instrumentCount && furInstruments[furIns].type == 13 && furInstruments[furIns].opllPreset == 16;
					if(noteDrum)
					{
						ins = assignOPLLDrum(c, furIns, 0, std::min(note % 12, 4));
						if(ins)
							instrumentGain.emplace(ins, song.opllDrumGain);
					}
					const bool oplKick = voice == FurVoice::PCM && song.PcmVoice(c).wave == FurWave::OPLKick;
					const bool oplDrum = oplKick || (voice == FurVoice::PCM && song.PcmVoice(c).wave == FurWave::OPLDrum);
					if(isOPLKick(c) && (sourceRow.instrument >= 0 || cell.IsNote()))
						ins = assignOPLKick(furIns);
					if(oplDrum)
						ins = !cell.IsNote() ? INSTRUMENTINDEX(0) : oplKick ? assignOPLKickSample(c, furIns, sourceRow.note - 60) : assignOPLDrum(c, furIns);
					else if(rhythm)
						ins = (sourceRow.instrument >= 0 || cell.IsNote()) ? assignRhythm(c, furIns) : INSTRUMENTINDEX(0);
					else if(opllDrum)
						ins = cell.IsNote() ? assignOPLLDrum(c, furIns, sourceRow.note - 60) : INSTRUMENTINDEX(0);
					const bool plainSample = (voice == FurVoice::PCM || song.IsDAC(c)) && ins && ins == furIns + 1 && !rhythm && !opllDrum && !oplDrum && Instruments[ins]
						&& (IsFurSampleType(furInstruments[furIns].type) || (furInstruments[furIns].useSample && song.PcmVoice(c).wave == FurWave::SoundUnit)) && !furInstruments[furIns].useWave && (voice != FurVoice::PCM || song.PcmVoice(c).wave == FurWave::Sample || song.PcmVoice(c).wave == FurWave::SoundUnit || furInstruments[furIns].type == 4);
					if(plainSample)
						ins = sampleForVoice(c, ins);
					else if(voice == FurVoice::PCM && ins)
						instrumentGain.emplace(ins, song.PcmVoice(c).gainDb);
					if(voice == FurVoice::PCM && !rhythm && !opllDrum && !oplDrum)
					{
						for(const auto &[fx, param] : sourceRow.effects)
						{
							if(fx == 0x10)
								waveSelect[c] = song.PcmVoice(c).kind == FurWaves::Kind::SAA ? ((param & 1) | ((param & 16) >> 3)) : param;
							else if(fx && fx == song.PcmVoice(c).dutyFx)
								dutySelect[c] = param;
							// У MSM5232 регистры футов общие на четыре голоса
							if(fx == 0x10 && song.PcmVoice(c).kind == FurWaves::Kind::MSM5232)
							{
								for(size_t other = 0; other < voices.size(); other++)
								{
									if(voices[other] == FurVoice::PCM && song.PcmVoice(static_cast<CHANNELINDEX>(other)).kind == FurWaves::Kind::MSM5232 && other / 4 == c / 4u)
										dutySelect[other] = param;
								}
							}
						}
						if(song.PcmVoice(c).wave == FurWave::Sample && furIns >= 0 && furIns < instrumentCount && furInstruments[furIns].type == 34 && (sourceRow.instrument >= 0 || cell.IsNote()))
							ins = assignDPCM(c, furIns);
						const bool table = furIns >= 0 && furIns < instrumentCount && furInstruments[furIns].useWave;
						// Supervision играет сэмплы только своим третьим каналом
						const bool sampleOnUnit = song.PcmVoice(c).wave != FurWave::Sample && !isSID3(c) && song.chips[psgLanes[c].first] != 0xe3 && furIns >= 0 && furIns < instrumentCount
							&& (furInstruments[furIns].type == 4 || furInstruments[furIns].useSample);
						if((table || song.PcmVoice(c).wave != FurWave::Sample) && !sampleOnUnit && (sourceRow.instrument >= 0 || cell.IsNote()))
						{
							ins = isSID3(c) ? assignSID3(c, furIns, stateSID3(c, furIns, row + 1 < rows ? &p->second[row + 1] : nullptr)) : assignWave(c, furIns, waveSelect[c], dutySelect[c], song.PcmVoice(c).wave == FurWave::SoundUnit ? unitState(c, furIns, cell.IsNote()) : pokeyState(c, furIns));
							// Что поставил макрос, остаётся у канала и для следующих инструментов
							if(cell.IsNote() && furIns >= 0 && furIns < instrumentCount && (playsTable(song.PcmVoice(c), &furInstruments[furIns]) || song.PcmVoice(c).wave == FurWave::SoundUnit))
							{
								const auto &played = furInstruments[furIns];
								if(played.waveMacro)
									waveSelect[c] = played.waveSteps.values.empty() ? played.waveShape : played.waveSteps.values.back();
								else if(played.synth.enabled)
									waveSelect[c] = played.synth.wave1;
								if(played.duty >= 0)
									dutySelect[c] = played.dutySteps.values.empty() ? played.duty : played.dutySteps.values.back();
							}
						}
					}
					if(extOpOf(c) >= 0 && (sourceRow.instrument >= 0 || cell.IsNote()))
						ins = assignExt(furIns, extOperator, extMacros);
					if(voice == FurVoice::OPM && ins && psgLanes[c].second != 7)
						ins = withoutNoise(furIns);
					bool absorbVoiceEffects = false;
					if((voice == FurVoice::OPN2 || voice == FurVoice::OPM) && extOperator < 0 && !dacNote && ins && Instruments[ins] != nullptr)
					{
						auto &state = voiceState[c];
						if(state.base != ins)
						{
							const SAMPLEINDEX smp = Instruments[ins]->Keyboard[NOTE_MIDDLEC - NOTE_MIN];
							state = {};
							state.base = state.instrument = ins;
							if(smp && Samples[smp].isOPN2)
							{
								state.valid = true;
								state.patch = Samples[smp].opn2;
								state.lfo = Samples[smp].fmLfo;
								state.opz = Samples[smp].opz;
							}
						}
						if(state.valid)
						{
							int params = 0, levels = 0;
							bool porta = false;
							for(const auto &[fx, param] : sourceRow.effects)
							{
								porta |= fx == 0x03 || fx == 0x06 || fx == 0xea;
								if(const auto change = FurVoiceEffect(fx, static_cast<uint8>(std::max<int16>(0, param)), voice == FurVoice::OPM, voice == FurVoice::OPM && song.fmChips[2] != 0))
								{
									if(state.Apply(*change, voice == FurVoice::OPM))
										(change->field == FurVoiceState::Level ? levels : params)++;
								}
							}
							if(cell.IsNote() && !porta && (params >= 2 || params + levels >= 3 || state.lost || (params + levels > 0 && sourceRow.effects.size() > ModCommand::Effects())))
							{
								if(const auto variant = assignVariant(ins, state))
								{
									state.instrument = variant;
									state.edited = state.lost = false;
									absorbVoiceEffects = true;
								}
							}
							ins = state.instrument;
						}
					}
					const bool oplVoice = voice == FurVoice::OPL;
					const int maxVolume = voice == FurVoice::PSG || voice == FurVoice::Noise ? 15 : voice == FurVoice::PCM ? song.PcmVoice(c).maxVolume : oplVoice ? 63 : 127;
					const bool extFullVolume = song.extVolumeFlags && extOpOf(c) >= 0 && extOpOf(c) < FurCSMLane;
					if(sourceRow.volume >= 0)
						furVolume[c] = std::min(sourceRow.volume, maxVolume) << 8;
					// Новый инструмент Game Boy ставит каналу громкость своей огибающей
					if(cell.IsNote() && voice == FurVoice::PCM && furIns >= 0 && furIns < instrumentCount && furIns != gbInstrument[c])
					{
						const auto &played = furInstruments[furIns];
						if(played.envelope == FurInstrument::Envelope::GameBoy && !(song.PcmVoice(c).wave == FurWave::Table && song.PcmVoice(c).kind == FurWaves::Kind::None))
							furVolume[c] = (played.slope > 0 ? 15 : played.attack) << 8;
						gbInstrument[c] = furIns;
					}
					// Громкость в единицах чипа так, как её запишет колонка
					// громкости (ниже, у явной громкости строки, те же правила).
					const auto columnVolume = [&](int value) -> uint8
					{
						// У нот, которые играет DAC, громкость в Furnace логарифмическая:
						// `dacVolTable[127 - i] = 128 * 10^(-i * 0,75 / 20)`, те же 0,75 дБ
						// на шаг, что и у Total Level. Остальные чипы к такой шкале
						// приводят сами (PSG трактует громкость как индекс аттенюатора,
						// FM как TL), а сэмпл идёт обычным путём OpenMPT, где громкость
						// линейна по амплитуде. Поэтому для DAC она переводится здесь.
						// Громкость YMZ280B не трогается: там регистр линейный.
						if(noteDrum)
							return static_cast<uint8>(std::clamp<int>(mpt::saturate_round<int>(64.0 * std::pow(10.0, (value - maxVolume) * 0.75 / 20.0)), value > 0 ? 1 : 0, 64));
						if(dacNote)
						{
							const double amplitude = std::pow(10.0, (value - maxVolume) * 0.75 / 20.0);
							return static_cast<uint8>(std::clamp<int>(mpt::saturate_round<int>(64.0 * amplitude), value > 0 ? 1 : 0, 64));
						} else if(!psg && voice != FurVoice::PCM && !oplVoice)
						{
							// При линейной громкости колонка — половина шкалы чипа.
							if(song.fmVolumeFlags)
								return static_cast<uint8>((value + 1) / 2);
							// У FM шаг колонки равен шагу Total Level, 0,75 дБ, как у
							// фёрнейсовской громкости, но значений в колонке 64 против
							// 127. Поэтому берётся верхняя половина шкалы: громкость
							// 64 это самый тихий различимый уровень, 127 — полный.
							// Ниже 64 корпус не опускается (минимум за 24 трека — 39,
							// и таких значений 3 из 3821), так что теряется только
							// то, чем никто не пользуется.
							return static_cast<uint8>(std::clamp(value - 63, value > 0 ? 1 : 0, 64));
						}
						if(voice == FurVoice::PCM)
						{
							if(const auto law = song.PcmVoice(c); law.dbStep > 0.0)
								return law.Level(value);
						}
						return static_cast<uint8>((value * 64 + maxVolume / 2) / maxVolume);
					};
					bool writeVolume = false, stopEngineSlide = false;
					const bool wasImportedSlide = importedVolumeSlide[c];
					int releaseDelay = -1;
					if(!extFullVolume && sourceRow.volume >= 0)
					{
						const int value = std::min(sourceRow.volume, maxVolume);
						cell.volcmd = VOLCMD_VOLUME;
						cell.vol = columnVolume(value);
						currentVolume[c] = cell.vol * 4;
						volumeFraction[c] = 0;
					} else if(!extFullVolume && cell.IsNote())
					{
						// Нота без громкости: проставляем ту, что набралась.
						cell.volcmd = VOLCMD_VOLUME;
						cell.vol = columnVolume(furVolume[c] >> 8);
						currentVolume[c] = cell.vol * 4;
						volumeFraction[c] = 0;
					}
					for(const auto &[fx, param] : sourceRow.effects)
					{
						if(fx < 0) continue;
						const auto value = static_cast<uint8>(std::max<int16>(0, param));
						int pendingOplValue = -1;
						const auto voiceChange = (voice == FurVoice::OPN2 || voice == FurVoice::OPM)
							? FurVoiceEffect(fx, value, voice == FurVoice::OPM, voice == FurVoice::OPM && song.fmChips[2] != 0) : std::nullopt;
						if(absorbVoiceEffects && voiceChange && FurVoiceState::Holds(voiceChange->field, voiceChange->op))
							continue;
						// Повтор той подстройки, что уже стоит в канале, ничего не меняет.
						// Что стоит, считаем по самому узору (ниже, после строки): если
						// запоминать сразу, а эффект потом проиграет борьбу за слот, то
						// следующий такой же отбросился бы как повтор, и канал остался
						// бы без подстройки вовсе.
						if(fx == 0xe5 && value == finePitch[c])
							continue;
						if(fx == 0x08 || fx == 0x80)
						{
							// 08xy — громкость левой и правой стороны, 80xx — линейная
							// панорама (00 — лево, 80 — центр, FF — право).
							const unsigned l = value >> 4, r = value & 15;
							auto pan = static_cast<uint8>(fx == 0x80 ? value : (l || r) ? (r * 255 + (l + r) / 2) / (l + r) : 128);
							if(voice == FurVoice::OPL || song.IsDAC(c))
							{
								// OPL3 (и ЦАП YM2612) знает только «левая есть / правая есть» (opl.cpp,
								// DIV_CMD_PANNING): 08F1 у Furnace звучит в обе стороны, а
								// 80xx уходит в одну сторону лишь на 00 и FF.
								const bool left = fx == 0x80 ? value < 255 : (l > 0 || !r);
								const bool right = fx == 0x80 ? value > 0 : (r > 0 || !l);
								pan = static_cast<uint8>(left && right ? 128 : left ? 0 : 255);
							}
							if(cell.volcmd == VOLCMD_NONE)
							{
								cell.volcmd = VOLCMD_PANNING;
								cell.vol = (pan + 2) / 4;
							} else if(const uint8 slot = cell.FreeEffectSlot(); slot < ModCommand::Effects())
							{
								// Любой свободный слот, а не только первый: в этой
								// сборке колонок эффектов две. Пока проверялась одна,
								// панорама пропадала на строках, где заняты колонка
								// громкости и первый эффект, — а вторая колонка при
								// этом пустовала. Так в `death egg alt 2` терялось
								// перекидывание голоса из уха в ухо.
								cell.SetEffect(slot, CMD_PANNING8, pan);
							} else unsupported++;
							continue;
						}
						if(fx == 0xeb)
						{
							bank[c] = value;
							continue;
						}
						if(fx == 0x17 && legacySwitch[c])
						{
							legacyDAC[c] = value != 0;
							continue;
						}
						const bool fastSlide = voice == FurVoice::OPM && song.brokenPitch[psgLanes[c].first] && ((fx >= 0x01 && fx <= 0x03) || fx == 0xf1 || fx == 0xf2);
						const bool ayVoice = voice == FurVoice::PSG && song.ay[psgLanes[c].first].clock != 0;
						if((voice == FurVoice::PCM || ayVoice) && fx >= 0x10 && fx < 0x80)
						{
							// У этих чипов номера 10–7F значат своё.
							ModCommand::COMMAND ayCommand = CMD_NONE;
							uint8 ayValue = value;
							if(ayVoice)
							{
								switch(fx)
								{
								case 0x20: ayCommand = CMD_SSG_MIX; ayValue = (value + 1) & 7; break;
								case 0x21: ayCommand = CMD_SSG_NOISE; ayValue = static_cast<uint8>(31 - (value & 31)); break;
								case 0x22: 
									ayCommand = CMD_SSG_ENV_SHAPE;
									ayValue = value >> 4;
									// Без ноты режим меняется командой, с нотой он уже в инструменте.
									if(const uint8 mix = cell.FreeEffectSlot(); !cell.IsNote() && mix < ModCommand::Effects())
										cell.SetEffect(mix, CMD_SSG_MIX, ayModes[c]);
									break;
								case 0x29: continue;  // В инструменте со следующей ноты
								case 0x23: ayCommand = CMD_SSG_ENV_LO; break;
								case 0x24: ayCommand = CMD_SSG_ENV_HI; break;
								}
							}
							const uint8 slot = cell.FreeEffectSlot();
							if(ayCommand != CMD_NONE && slot < ModCommand::Effects())
								cell.SetEffect(slot, ayCommand, ayValue);
							else
								unsupported++;
							continue;
						}
						auto [command, argument] = FurEffect(fx, fastSlide ? mpt::saturate_cast<uint8>(value * 2) : value);
						// Скорость скольжения громкости так, как её ставит Furnace
						// (playback.cpp): у 0A, 05 и 06 шаг (x & 15) * 64 за тик в
						// формате 8.8, у F3/F4 — сам параметр, у FA — (x & 15) * 256.
						const auto slideSpeed = [&](int unit) { return value ? ((value & 15) ? -(value & 15) * unit : (value >> 4) * unit) : 0; };
						switch(fx)
						{
						case 0x05:
						case 0x06:
						case 0x0a:
							furVolumeSpeed[c] = slideSpeed(64);
							importedVolumeSlide[c] = false;
							// Движок ведёт громкость сэмпла линейно по 255 ступеням. Где шкала
							// чипа другая, в том числе в децибелах, громкость считается здесь.
							if(furVolumeSpeed[c] && ((voice == FurVoice::PCM && (song.PcmVoice(c).maxVolume != 255 || song.PcmVoice(c).dbStep > 0.0))
								|| (song.IsDAC(c) && furIns >= 0 && furIns < instrumentCount && IsFurSampleType(furInstruments[furIns].type))))
							{
								importedVolumeSlide[c] = stopEngineSlide = true;
								continue;
							}
							break;
						case 0xf1:
						case 0xf2:
							// Одиночный шаг высоты: EEx — на x, EFx — на 16x (см.
							// FurnaceFineSlides). Другие значения в команду не входят.
						{
							const int step = fastSlide ? value * 2 : value;
							if(!(m_furnaceArpFlags & FurnaceFineSlides) || (step > 15 && step % 16) || step > 0xF0)
								break;
							command = fx == 0xf1 ? CMD_PORTAMENTOUP : CMD_PORTAMENTODOWN;
							argument = static_cast<uint8>(step <= 15 ? 0xE0 | step : 0xF0 | (step / 16));
							break;
						}
						case 0xf8:
						case 0xf9:
							// Одиночный шаг громкости и остановка скольжения. Шаг
							// у нас — сразу итоговая громкость в колонке.
						{
							const int volMax = (maxVolume << 8) | 0xFF;
							furVolume[c] = fx == 0xf8 ? std::min(furVolume[c] + value * 256, volMax) : std::max(furVolume[c] - value * 256, 0);
							furVolumeSpeed[c] = 0;
							importedVolumeSlide[c] = false;
							writeVolume = stopEngineSlide = true;
							continue;
						}
						case 0xf3:
						case 0xf4:
						case 0xfa:
						{
							// Тонкое (F3/F4, в 64 раза медленнее 0A) и быстрое (FA, в
							// 4 раза быстрее) скольжение громкости. Если скорость
							// совпадает с какой-то 0Axy, это и есть 0Axy, и его ведёт
							// движок. Иначе громкость считается здесь по тикам и
							// выписывается в колонку громкости каждой строки.
							const int speed = fx == 0xf3 ? value : fx == 0xf4 ? -value : slideSpeed(256);
							furVolumeSpeed[c] = speed;
							importedVolumeSlide[c] = false;
							if(speed % 64 == 0 && std::abs(speed) <= 15 * 64)
							{
								command = CMD_VOLUMESLIDE;
								argument = static_cast<uint8>(speed > 0 ? (speed / 64) << 4 : -speed / 64);
								break;
							}
							importedVolumeSlide[c] = stopEngineSlide = true;
							continue;
						}
						case 0xe1:
						case 0xe2:
							// Скольжение на y полутонов, нота строки при этом звучит.
							if(!m_furnaceSlides)
								break;
							command = fx == 0xe1 ? CMD_FT_SLIDEUP : CMD_FT_SLIDEDOWN;
							argument = value;
							break;
						case 0xe6:
						case 0xe8:
						case 0xe9:
							// Смена ноты через x тиков. В команду входит до семи.
							if(!m_furnaceSlides || !(value & 15) || (fx != 0xe6 && value >= 0x80))
								break;
							command = CMD_FT_TRANSPOSE;
							argument = static_cast<uint8>(value | (fx == 0xe9 ? 0x80 : 0));
							break;
						case 0xea:
							if(!m_furnaceSlides)
								break;
							command = CMD_FT_TRANSPOSE;
							argument = value ? uint8(0x10) : uint8(0);
							break;
						case 0xfc:
							// Отложенное отпускание ноты: `===` с задержкой, ниже.
							releaseDelay = value;
							continue;
						}
						// Без фёрнейсовских эффектов `J00` у OpenMPT значит «повторить
						// прошлое арпеджио», а не «стоп»: там остановка — пустая ячейка.
						if(command == CMD_ARPEGGIO && !argument && !m_furnaceSlides)
							command = CMD_NONE;
						if(fx == 0x20 && voice == FurVoice::Noise)
						{
							command = CMD_PSG_NOISE;
							argument = (value & 1) | ((value & 0x10) >> 3);
						} else if(fx == 0xe0)
						{
							// E0xx — общая скорость арпеджио, может меняться посреди песни.
							if(!value)
								continue;
							command = CMD_ARP_SPEED;
							argument = value;
						} else if(fx == 0x10 && voice == FurVoice::OPN2)
						{
							// 10xy: x — включить (Furnace берёт бит 0 в бит 3 регистра
							// 0x22), y — скорость. Выключение обнуляет счётчик LFO.
							command = CMD_FM_LFO_SPEED;
							argument = (value & 0x10) ? static_cast<uint8>(0x10 | (value & 7)) : uint8(0);
						} else if(fx == 0x10 && voice == FurVoice::OPM && psgLanes[c].second == 7 && !song.fmChips[2])
						{
							command = CMD_FM_NOISE;
							argument = value > 0x1F ? uint8(0x20) : value;
						} else if(fx == 0x17 && voice == FurVoice::OPM)
						{
							command = CMD_FM_OPM_LFO;
							argument = value;
						} else if((fx == 0x62 || fx == 0x63) && extOpOf(c) >= 0 && extOpOf(c) < FurCSMLane)
						{
							command = CMD_FM_LFO_DEPTH;
							argument = fx == 0x62 ? FMLfoKeepAMS | (value & 7) : FMLfoKeepFMS | ((value & 3) << 4);
						} else if(fx >= 0x56 && fx <= 0x5f && extOpOf(c) >= 0 && extOpOf(c) < FurCSMLane)
						{
							command = fx < 0x5b ? CMD_FM_EXT_DECAY : CMD_FM_EXT_DECAY2;
							const auto operatorIndex = (fx - 0x56 + 4) % 5;
							argument = static_cast<uint8>((operatorIndex << 5) | (value & 31));
						} else if(fx >= 0x12 && fx <= 0x15 && (voice == FurVoice::OPN2 || voice == FurVoice::OPM))
						{
							command = static_cast<EffectCommand>(CMD_FM_LEVEL1 + fx - 0x12);
							argument = std::min<uint8>(value, 127);
						} else if(voice == FurVoice::OPL && ((fx >= 0x10 && fx <= 0x1d && fx != 0x18) || fx == 0x2a || (fx >= 0x50 && fx <= 0x5b)))
						{
							// Эффекты OPL Furnace (fmOPLPostEffectHandlerMap): x — оператор
							// 1–4, 0 — все (у 16xy и 12–15, 1A–1D, 57–5A — только один).
							// У нас это одна команда CMD_OPL: «поле и оператор», а значение
							// в продолжении #xx на следующей строке (его ставит проход после
							// паттерна, см. oplValues).
							const uint8 chip = oplChipOf(c), x = value >> 4, y = value & 15;
							int oplValue = -1;
							const auto opCommand = [&](OPLParam field, uint8 op, uint8 val, bool allowAll = true)
							{
								if(op > 4 || (!op && !allowAll))
									return;
								command = CMD_OPL;
								argument = static_cast<uint8>((field << 4) | op);
								oplValue = val;
							};
							command = CMD_NONE;
							switch(fx)
							{
							case 0x10: opCommand(OPLParamAMDepth, 0, value & 1); break;
							case 0x17: opCommand(OPLParamVibDepth, 0, value & 1); break;
							case 0x11: opCommand(OPLParamFeedback, 0, value & 7); break;
							case 0x12: case 0x13: case 0x14: case 0x15:
								command = static_cast<EffectCommand>(CMD_FM_LEVEL1 + fx - 0x12);
								argument = std::min<uint8>(value, 63);
								break;
							case 0x16: opCommand(OPLParamMult, x, y, false); break;
							case 0x19: opCommand(OPLParamAttack, 0, y); break;
							case 0x1a: case 0x1b: case 0x1c: case 0x1d: opCommand(OPLParamAttack, static_cast<uint8>(fx - 0x19), y); break;
							// Формы волны и KSL у OPL (YM3526) Furnace не трогает.
							case 0x2a: if(chip >= 2) opCommand(OPLParamWave, x, static_cast<uint8>(y & (chip == 2 ? 3 : 7))); break;
							case 0x50: opCommand(OPLParamAM, x, y & 1); break;
							case 0x51: opCommand(OPLParamSustainLevel, x, y); break;
							case 0x52: opCommand(OPLParamRelease, x, y); break;
							case 0x53: opCommand(OPLParamVib, x, y & 1); break;
							case 0x54: if(chip >= 2) opCommand(OPLParamKSL, x, y & 3); break;
							case 0x55: opCommand(OPLParamSustain, x, y & 1); break;
							case 0x56: opCommand(OPLParamDecay, 0, y); break;
							case 0x57: case 0x58: case 0x59: case 0x5a: opCommand(OPLParamDecay, static_cast<uint8>(fx - 0x56), y); break;
							case 0x5b: opCommand(OPLParamKSR, x, y & 1); break;
							}
							if(command == CMD_NONE)
								continue;
							pendingOplValue = oplValue;
						}
						if(command == CMD_NONE && voiceChange && voiceChange->field != FurVoiceState::Level)
						{
							command = CMD_OPL;
							argument = static_cast<uint8>((voiceChange->field << 4) | voiceChange->op);
							pendingOplValue = voiceChange->value;
						}
						if(fx == 0x09 || fx == 0x0f || (fx >= 0xc0 && fx <= 0xc3) || fx == 0xf0 || fx == 0xfd || fx == 0xfe)
						{
							// Скорость и темп ведёт служебный канал (WalkFurTiming).
							continue;
						} else if(fx == 0xff && orders < 256)
						{
							command = CMD_POSITIONJUMP;
							argument = static_cast<uint8>(orders);
						}
						// На строку Furnace может прийти до восьми эффектов, а в
						// ячейке OpenMPT колонка эффекта одна. Выживает более
						// важный: команду чипа или скорость заменить нечем,
						// панораму же можно увести в колонку громкости или
						// потерять почти без вреда.
						const auto priority = [](ModCommand::COMMAND cmd) -> int
						{
							switch(cmd)
							{
							case CMD_NONE:
								return 0;
							case CMD_PANNING8:
								return 1;
							case CMD_ARPEGGIO:
							case CMD_VIBRATO:
							case CMD_TREMOLO:
								return 2;
							case CMD_VOLUMESLIDE:
							case CMD_VOLUMEDOWN_DURATION:
								return 3;
							case CMD_PORTAMENTOUP:
							case CMD_PORTAMENTODOWN:
							case CMD_TONEPORTAMENTO:
							case CMD_TONEPORTAVOL:
							case CMD_FT_SLIDEUP:
							case CMD_FT_SLIDEDOWN:
								return 4;
							case CMD_FT_TRANSPOSE:
							case CMD_PSG_NOISE:
							case CMD_FM_LEVEL1:
							case CMD_FM_LEVEL2:
							case CMD_FM_LEVEL3:
							case CMD_FM_LEVEL4:
							case CMD_FM_LFO_DEPTH:
							case CMD_ARP_SPEED:
							case CMD_FM_LFO_SPEED:
							case CMD_FM_OPM_LFO:
							case CMD_FM_NOISE:
							case CMD_FM_EXT_DECAY:
							case CMD_FM_EXT_DECAY2:
							case CMD_OPL:
								return 5;
							case CMD_SPEED:
							case CMD_TEMPO:
							case CMD_POSITIONJUMP:
							case CMD_PATTERNBREAK:
								return 6;
							default:
								return 3;
							}
						};
						// Остановка вибрато и арпеджио важнее почти всего: у Furnace они
						// держатся до неё, и потерянная остановка тянет их на чужие ноты.
						const auto weight = [&](std::pair<EffectCommand, uint8> effect) -> int
						{
							if((effect.first == CMD_VIBRATO || effect.first == CMD_ARPEGGIO) && effect.second == 0)
								return 5;
							// Остальные правки голоса догонит инструмент следующей ноты, эти — нет.
							if(effect.first == CMD_OPL && (voice == FurVoice::OPN2 || voice == FurVoice::OPM)
							   && !FurVoiceState::Holds(effect.second >> 4, effect.second & 0x0F))
								return 6;
							return priority(effect.first);
						};
						// Команда #xx правки голоса с прошлой строки занимает слот и здесь.
						const bool fmVoice = voice == FurVoice::OPN2 || voice == FurVoice::OPM;
						const auto continued = [&](uint8 slot) { return fmVoice && row > 0 && oplValues.count({row - 1, c, slot}) != 0; };
						const auto freeSlot = [&]() -> uint8
						{
							for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
							{
								if(cell.GetEffect(slot).first == CMD_NONE && !continued(slot))
									return slot;
							}
							return ModCommand::Effects();
						};
						const auto voiceLost = [&](ModCommand::COMMAND lostCommand)
						{
							if(lostCommand == CMD_OPL || (lostCommand >= CMD_FM_LEVEL1 && lostCommand <= CMD_FM_LEVEL4))
								voiceState[c].lost = true;
						};
						if(voiceChange)
							voiceState[c].edited = true;
						if(command == CMD_OPL && voiceChange && FurVoiceState::Holds(voiceChange->field, voiceChange->op))
						{
							// Половина слотов остаётся скольжениям и прочему. На последней строке
							// продолжению места нет вовсе.
							int used = 0;
							for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
								used += continued(slot) + (cell.GetEffect(slot).first == CMD_OPL);
							if(used >= ModCommand::Effects() / 2 || row + 1 >= rows)
							{
								unsupported++;
								voiceLost(command);
								continue;
							}
						}
						if(command == CMD_NONE)
						{
							if(fx != 0 || value)
								unsupported++;
						} else if(const uint8 slot = freeSlot(); slot < ModCommand::Effects())
						{
							// Свободный слот есть — эффект сохраняется целиком,
							// бороться за колонку не нужно.
							cell.SetEffect(slot, command, argument);
							if(command == CMD_OPL)
								oplValues[{row, c, slot}] = static_cast<uint8>(pendingOplValue);
						} else
						{
							// Слоты кончились: тогда выживает более важный, а
							// слабейший из всех уходит. Панораму, проигравшую
							// борьбу, ещё можно сохранить в колонке громкости.
							uint8 weakest = 0;
							for(uint8 i = 1; i < ModCommand::Effects(); i++)
							{
								if(continued(weakest) || (!continued(i) && weight(cell.GetEffect(i)) < weight(cell.GetEffect(weakest))))
									weakest = i;
							}
							const auto [loserCommand, loserParam] = cell.GetEffect(weakest);
							if(weight({command, argument}) > weight({loserCommand, loserParam}))
							{
								if(loserCommand == CMD_PANNING8 && cell.volcmd == VOLCMD_NONE)
								{
									cell.volcmd = VOLCMD_PANNING;
									cell.vol = static_cast<ModCommand::VOL>((loserParam + 2) / 4);
								} else
								{
									unsupported++;
									voiceLost(loserCommand);
								}
								if(loserCommand == CMD_OPL)
									oplValues.erase({row, c, weakest});
								cell.SetEffect(weakest, command, argument);
								if(command == CMD_OPL)
									oplValues[{row, c, weakest}] = static_cast<uint8>(pendingOplValue);
							} else
							{
								unsupported++;
								voiceLost(command);
							}
						}
					}
					if(extFullVolume && sourceRow.volume >= 0)
					{
						const auto value = static_cast<uint8>(std::min(sourceRow.volume, maxVolume));
						if(const uint8 slot = cell.FreeEffectSlot(); slot < ModCommand::Effects())
							cell.SetEffect(slot, CMD_FM_EXT_VOLUME, value);
						else if(cell.volcmd == VOLCMD_NONE)
						{
							cell.volcmd = VOLCMD_VOLUME;
							cell.vol = (value + 1) / 2;
							unsupported += (value & 1) && value != 127;
						} else
							unsupported++;
					}
					if(releaseTL || releaseVolume)
					{
						if(const auto slot = cell.FreeEffectSlot(); slot < ModCommand::Effects())
							cell.SetEffect(slot, CMD_FM_EXT_MACRO_RELEASE, 0);
						else
							unsupported++;
					}
					// Фильтр Sound Unit действует и на сэмплы: им его даёт фильтр канала (Zxx).
					// Вид и резонанс — своя команда Z80…, срез — Z00–Z7F.
					if(voice == FurVoice::PCM && song.PcmVoice(c).wave == FurWave::SoundUnit)
					{
						auto &own = unitChannels[c];
						const auto command = [&](uint8 param)
						{
							if(const uint8 slot = cell.FreeEffectSlot(); slot < ModCommand::Effects())
								cell.SetEffect(slot, CMD_MIDI, param);
							else
								unsupported++;
						};
						if(cell.IsNote())
						{
							own.sample = plainSample || (own.sample && sourceRow.instrument < 0 && !ins);
							own.sampleControl = own.filter.control;
							if(own.sample)
								own.cutoffMacro = false;
						}
						const bool filtered = own.sample && (own.sampleControl & 14);
						if(filtered)
						{
							// У чипа затухание 1 — это 6 дБ в нашей шкале резонанса
							const double damping = (256 - std::clamp(own.filter.resonance, 0, 255)) / 256.0;
							const int resonance = std::clamp(mpt::saturate_round<int>(20.0 * std::log10(2.0 / damping) * 128.0 / 24.0), 0, 127);
							const bool highPass = !(own.sampleControl & 2);
							const int setup = resonance | (highPass ? 256 : 0);
							if(unitMacros.empty())
								m_MidiCfg.Zxx[0] = "F0F00200F0F00100F0F0007F";  // Фильтр выключен
							auto at = std::find(unitMacros.begin(), unitMacros.end(), setup);
							if(at == unitMacros.end() && unitMacros.size() < 127)
							{
								m_SongFlags.set(SONG_EXFILTERRANGE);
								m_MidiCfg.Zxx[unitMacros.size() + 1] = MPT_AFORMAT("F0F002{}F0F001{}")(mpt::afmt::HEX0<2>(highPass ? 0x10 : 0), mpt::afmt::HEX0<2>(resonance));
								at = unitMacros.insert(at, setup);
							}
							if(at != unitMacros.end() && own.macro != setup)
							{
								command(static_cast<uint8>(0x81 + (at - unitMacros.begin())));
								own.macro = setup;
								own.macroCutoff = -1;
							}
							const double hertz = std::asin(std::min(own.filter.cutoff / 131072.0, 1.0)) * song.PcmVoice(c).chipRate / 3.14159265358979;
							const int cutoff = std::clamp(mpt::saturate_round<int>(20.0 * (std::log2(std::max(hertz, 1.0) / 110.0) - 0.25)), 0, 127);
							if(cutoff != own.macroCutoff)
								command(static_cast<uint8>(cutoff));
							own.macroCutoff = cutoff;
						} else if(cell.IsNote() && own.macro >= 0)
						{
							command(0x80);
							own.macro = -1;
						}
					}
					// Громкость Furnace за тики строки: скольжение идёт с первого
					// тика (если не включён noSlidesOnFirstTick) и останавливается
					// на краях шкалы. Для F3/F4/FA в колонку идёт средняя за
					// строку громкость, для F8/F9 — новая громкость на строке.
					{
						if(stopEngineSlide && volumeSlide[c])
						{
							// Скольжение 0Axy у Furnace теми эффектами заменяется,
							// а у нас его ведёт движок: останавливаем его явно.
							if(const uint8 slot = cell.FreeEffectSlot(); slot < ModCommand::Effects())
								cell.SetEffect(slot, CMD_VOLUMESLIDE, 0);
							else
								unsupported++;
							volumeSlide[c] = 0;
						}
						// Наше скольжение кончилось: в колонке стоит средняя за
						// прошлую строку, а не та громкость, на которой оно встало.
						if((wasImportedSlide && !importedVolumeSlide[c]) || syncVolume[c])
							writeVolume = true;
						syncVolume[c] = false;
						const int volMax = (maxVolume << 8) | 0xFF;
						const unsigned ticks = rowTime.ticks;
						int volume = furVolume[c], speed = furVolumeSpeed[c];
						int64 sum = 0;
						int first = volume >> 8;
						for(unsigned tick = 0; tick < ticks; tick++)
						{
							if(speed && !(tick == 0 && (m_furnaceSlides & FurnaceSkipFirstTick)))
							{
								volume += speed;
								if(volume > volMax)
									volume = volMax, speed = 0;
								else if(volume < 0)
									volume = 0, speed = 0;
							}
							sum += volume >> 8;
							if(!tick)
								first = volume >> 8;
						}
						if(importedVolumeSlide[c] || writeVolume)
						{
							const int value = std::clamp(importedVolumeSlide[c] ? ((cell.IsNote() && (opllDrum || oplDrum || rhythm)) ? first : static_cast<int>((sum + ticks / 2) / ticks)) : (furVolume[c] >> 8), 0, maxVolume);
							if(extFullVolume)
							{
								uint8 slot = ModCommand::Effects();
								for(uint8 i = 0; i < ModCommand::Effects(); i++)
								{
									if(cell.GetEffect(i).first == CMD_FM_EXT_VOLUME)
										slot = i;
								}
								if(slot == ModCommand::Effects() && value != extVolume[c])
									slot = cell.FreeEffectSlot();
								if(slot < ModCommand::Effects())
								{
									cell.SetEffect(slot, CMD_FM_EXT_VOLUME, static_cast<uint8>(value));
									extVolume[c] = value;
								} else if(value != extVolume[c])
								{
									unsupported++;
								}
							} else
							{
								const uint8 columnValue = columnVolume(value);
								const bool changed = writeVolume || columnValue != std::clamp((currentVolume[c] + 2) / 4, 0, 64);
								if(cell.volcmd == VOLCMD_PANNING && changed)
								{
									// Панораму из колонки громкости уводим в эффект.
									if(const uint8 slot = cell.FreeEffectSlot(); slot < ModCommand::Effects())
									{
										cell.SetEffect(slot, CMD_PANNING8, static_cast<uint8>(std::min(cell.vol * 4, 255)));
										cell.volcmd = VOLCMD_NONE;
									}
								}
								if(cell.volcmd == VOLCMD_VOLUME || (cell.volcmd == VOLCMD_NONE && changed))
								{
									cell.volcmd = VOLCMD_VOLUME;
									cell.vol = columnValue;
									currentVolume[c] = cell.vol * 4;
									volumeFraction[c] = 0;
								} else if(changed)
								{
									unsupported++;
								}
							}
						}
						furVolume[c] = volume;
						furVolumeSpeed[c] = speed;
						if(!speed && importedVolumeSlide[c])
						{
							importedVolumeSlide[c] = false;
							syncVolume[c] = true;
						}
					}
					for(uint8 i = 0; i < ModCommand::Effects(); i++)
					{
						if(const auto [command, param] = cell.GetEffect(i); command == CMD_FINETUNE)
							finePitch[c] = param;
					}
					if(sourceRow.instrument >= 0 && furIns >= 0 && furIns < instrumentCount && (furInstruments[furIns].type == 4 || (!dacChannel && (PlaysFurSample(furInstruments[furIns]) || (furInstruments[furIns].type == 34 && (furInstruments[furIns].mapped || furInstruments[furIns].ownSample) && (song.chips[psgLanes[c].first] == 0x06 || song.chips[psgLanes[c].first] == 0xf1))))))
						legacyDAC[c] = false;
					if(legacyDAC[c] && cell.IsNote() && sampleCount)
					{
						const size_t sample = bank[c] * 12 + static_cast<unsigned>(note % 12);
						if(sample < rawSamples.size())
						{
							auto &mapped = rawSamples[sample];
							if(!mapped && m_nInstruments < 255)
							{
								mapped = ++m_nInstruments;
								createInstrument(mapped, static_cast<SAMPLEINDEX>(sample + 1), "DAC sample " + std::to_string(sample + 1));
							}
							ins = (voice == FurVoice::PCM && mapped) ? sampleForVoice(c, mapped) : mapped;
							cell.note = NOTE_MIDDLEC;
						}
					}
					// Номер инструмента ставится только там, где есть нота. У Furnace
					// смена инструмента без ноты лишь запоминает его до следующей
					// ноты и громкость не трогает, а у OpenMPT такая строка
					// сбрасывает громкость канала к умолчанию сэмпла. На
					// `flying battery alt act 2` из-за этого затирался рост
					// громкости PSG: ноты идут через строку, а между ними стоят
					// строки с одним номером инструмента, и каждая отменяла
					// набранное. До следующей ноты инструмент всё равно доедет,
					// его помнит currentInstrument.
					if(ins && (cell.IsNote() || noiseMode) && (sourceRow.instrument >= 0 || lastInstrument[c] != ins))
					{
						cell.instr = static_cast<ModCommand::INSTR>(ins);
						lastInstrument[c] = ins;
					}
					// Скольжение громкости едет каждый тик строки, и считать его
					// надо той же арифметикой, что в движке: шаг там мельче нашей
					// единицы громкости, поэтому копится дробный остаток, а шкала
					// берётся у чипа — 15 у PSG, 255 у сэмплерного, 127 у
					// остальных.
					if(cell.command == CMD_VOLUMESLIDE)
						volumeSlide[c] = cell.param;
					if(!extFullVolume && volumeSlide[c])
					{
						const int up = volumeSlide[c] >> 4, down = volumeSlide[c] & 0x0f;
						const int step = up ? up : -down;
						const int chipScale = (voice == FurVoice::PSG || voice == FurVoice::Noise) ? 15
							: (voice == FurVoice::PCM) ? song.PcmVoice(c).maxVolume : voice == FurVoice::OPL ? 63
							: !(m_furnaceArpFlags & FurnaceNativeUnits) ? 127 : song.fmVolumeFlags ? 128 : 64;
						const unsigned ticks = rowTime.ticks;
						for(unsigned tick = 0; tick < ticks; tick++)
						{
							volumeFraction[c] += step * 16384 / chipScale;
							const int whole = volumeFraction[c] / 256;
							if(whole)
							{
								volumeFraction[c] -= whole * 256;
								const int volume = currentVolume[c] + whole;
								currentVolume[c] = std::clamp(volume, 0, 256);
								// Выйдя за край шкалы, скольжение кончается, как в
								// движке: дальше ноты идут с громкостью края.
								if(volume != currentVolume[c])
								{
									volumeSlide[c] = 0;
									break;
								}
							}
						}
					}
					// FCxx — отпускание ноты (как `===`) через xx тиков, с теми же
					// правилами пропуска, что у ECxx (delayBehavior). У нас это
					// CMD_FM_KEYOFF с тиком на той строке, где оно наступит;
					// ставится после прохода паттерна, когда та строка уже готова.
					if(releaseDelay >= 0)
					{
						const unsigned speed = rowTime.speed;
						const bool honoured = delayBehavior == 2 || static_cast<unsigned>(releaseDelay) < speed;
						const bool releasable = (voice != FurVoice::PCM
							|| (furIns >= 0 && (furInstruments[furIns].volumeADSR || furInstruments[furIns].volumeRelease < furInstruments[furIns].volume.size())));
						if(honoured && releasable)
						{
							const unsigned ticksPerRow = rowTime.ticks;
							const unsigned delayTicks = static_cast<unsigned>(releaseDelay) * timeBase;
							const ROWINDEX ahead = static_cast<ROWINDEX>(delayTicks / ticksPerRow);
							if(row + ahead < rows)
								releases.emplace_back(row + ahead, c, static_cast<uint8>(std::min(delayTicks % ticksPerRow, 255u)));
							else
								unsupported++;
						}
					}
					// Задержка ноты у Furnace отсчитывается тиками и спокойно
					// переваливает за строку: по умолчанию там не отбрасывается
					// ни одна задержка. У OpenMPT задержка длиной со строку и
					// больше просто съедает ноту, поэтому такую ноту переносим
					// на ту строку, где она прозвучит, а в задержке оставляем
					// остаток. Заодно переводим тики Furnace в наши: строка у
					// нас длиннее во столько же раз, во сколько умножена скорость.
					if(cell.command == CMD_S3MCMDEX && (cell.param & 0xf0) == 0xd0)
					{
						const unsigned speed = rowTime.speed;
						const unsigned value = cell.param & 0x0f;
						// Сравнение идёт в тиках Furnace, не в наших: наша строка
						// длиннее ровно во столько раз, во сколько умножена скорость.
						const bool honoured = (delayBehavior == 2) || (delayBehavior == 1 ? value <= speed : value < speed);
						if(!honoured)
						{
							cell.command = CMD_NONE;
							cell.param = 0;
							continue;
						}
						const unsigned ticksPerRow = rowTime.ticks;
						const unsigned delayTicks = value * timeBase;
						const ROWINDEX ahead = static_cast<ROWINDEX>(delayTicks / ticksPerRow);
						const unsigned rest = delayTicks % ticksPerRow;
						ModCommand moved = cell;
						if(rest)
							moved.param = static_cast<ModCommand::PARAM>(0xd0 | std::min(rest, 15u));
						else
							moved.command = CMD_NONE, moved.param = 0;
						if(!ahead)
							cell = moved;
						else if(row + ahead < rows)
							delayed.emplace_back(row, row + ahead, c, moved);
					}
				}
				if(timing)
				{
					auto &clock = *pattern.GetpModCommand(row, static_cast<CHANNELINDEX>(voices.size()));
					clock.command = CMD_SPEED;
					clock.param = static_cast<uint8>(std::clamp<unsigned>(rowTime.ticks, 1, 255));
					// Смена темпа — во второй колонке. На первой строке позиции темп
					// повторяется, чтобы петля и перемотка не оставили чужой.
					if(rowTiming.rateChanges && (!row || rowTime.tickRate != currentRate))
					{
						unsigned tempo = static_cast<unsigned>(std::lround(std::clamp(rowTime.tickRate * tempoFactor, 32.0, 1000.0)));
						const bool extended = tempo > 255 && row + 1 < rows
							&& rowTiming.rows[order * rows + row + 1].tickRate == rowTime.tickRate;
						if(extended)
							pattern.GetpModCommand(row + 1, static_cast<CHANNELINDEX>(voices.size()))->SetEffect(1, CMD_XPARAM, static_cast<uint8>(tempo & 0xFF));
						clock.SetEffect(1, CMD_TEMPO, static_cast<uint8>(extended ? tempo >> 8 : std::min(tempo, 255u)));
						currentRate = rowTime.tickRate;
					}
				}
			}
			// Перенесённая нота встаёт только туда, где нет другой ноты,
			// инструмента и громкости; эффекты той строки остаются.
			// Исходную строку очищаем здесь же, и только если нота доехала:
			// очистка сразу при переносе теряла ноту всякий раз, когда место
			// оказывалось занято.
			for(const auto &[from, to, c, moved] : delayed)
			{
				decltype(oplValues) movedValues;
				auto &target = *pattern.GetpModCommand(to, c);
				if(target.note != NOTE_NONE || target.instr || target.volcmd != VOLCMD_NONE)
					continue;
				const ModCommand own = target;
				target = moved;
				for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
				{
					const auto [command, param] = own.GetEffect(slot);
					if(command == CMD_NONE)
						continue;
					uint8 place = slot;
					if(target.GetEffect(place).first != CMD_NONE)
						place = target.FreeEffectSlot();
					const auto value = oplValues.find({to, c, slot});
					const auto kept = value != oplValues.end() ? std::optional<uint8>{value->second} : std::nullopt;
					if(kept)
						oplValues.erase(value);
					if(place >= ModCommand::Effects())
					{
						unsupported++;
						continue;
					}
					target.SetEffect(place, command, param);
					if(kept)
						movedValues[{to, c, place}] = *kept;
				}
				pattern.GetpModCommand(from, c)->Clear();
				for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
				{
					if(const auto it = oplValues.find({from, c, slot}); it != oplValues.end())
					{
						const uint8 v = it->second;
						oplValues.erase(it);
						oplValues[{to, c, slot}] = v;
					}
				}
				oplValues.merge(movedValues);
			}
			// Отпускание — CMD_FM_KEYOFF с тиком строки: оно, как и у Furnace,
			// отпускает и ноту, начатую на этой же строке (FCxx на строке с
			// нотой — короткая нота), чего `===` с задержкой SDx не может: с
			// нотой в одну ячейку оно не помещается. Отпускание на первом тике
			// при уже стоящем `===`/`^^^` не нужно.
			for(const auto &[to, c, tick] : releases)
			{
				auto &target = *pattern.GetpModCommand(to, c);
				if(!tick && (target.note == NOTE_KEYOFF || target.note == NOTE_NOTECUT))
					continue;
				if(const uint8 slot = target.FreeEffectSlot(); slot < ModCommand::Effects())
					target.SetEffect(slot, CMD_FM_KEYOFF, tick);
				else
					unsupported++;
			}
			// Продолжение #xx у CMD_OPL — в том же слоте следующей строки. Если там
			// занято, команда переезжает в слот, свободный на обеих строках; на
			// последней строке паттерна или без такого слота эффект теряется.
			for(const auto &[key, v] : oplValues)
			{
				const auto [row, c, slot] = key;
				auto &cell = *pattern.GetpModCommand(row, c);
				const auto effect = cell.GetEffect(slot);
				cell.SetEffect(slot, CMD_NONE, 0);
				bool placed = false;
				if(row + 1 < rows)
				{
					auto &next = *pattern.GetpModCommand(row + 1, c);
					for(uint8 s = 0; s < ModCommand::Effects() && !placed; s++)
					{
						const uint8 target = static_cast<uint8>((slot + s) % ModCommand::Effects());
						if(cell.GetEffect(target).first != CMD_NONE || next.GetEffect(target).first != CMD_NONE)
							continue;
						cell.SetEffect(target, effect.first, effect.second);
						next.SetEffect(target, CMD_XPARAM, v);
						placed = true;
					}
				}
				if(!placed)
					unsupported++;
			}
		}
		m_furnaceArpSpeed = std::max<uint8>(arpLength, 1);
	}
	// Задержка EDxx на строке без ноты. У Furnace она лишь откладывает эффекты
	// строки, а SDx по правилам IT без ноты заново запускает прошлую ноту. В
	// athletic rrt REL с ED01 так давал короткий лишний удар после каждой ноты.
	for(PATTERNINDEX pat = 0; pat < Patterns.Size(); pat++)
	{
		if(!Patterns.IsValidPat(pat))
			continue;
		for(ModCommand &m : Patterns[pat])
		{
			if(m.note != NOTE_NONE)
				continue;
			for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
			{
				const auto [command, param] = m.GetEffect(slot);
				if(command == CMD_S3MCMDEX && (param & 0xF0) == 0xD0)
					m.SetEffect(slot, CMD_NONE, 0);
			}
		}
	}
	// Сэмплы, звучащие на сэмплерных чипах (YMZ280B), панорамируются как у
	// чипа: на центре полная громкость в оба уха. По обычному закону OpenMPT
	// центр давал половину, и такие каналы athletic rrt были на 6–7 дБ тише.
	// Сэмплы голосов с меняющимся звуком — на все ноты, которые есть в песне;
	// остальные клавиши играют ближайшим.
	if(!bakedInstruments.empty())
	{
		for(CHANNELINDEX c = 0; c < voices.size(); c++)
		{
			auto current = bakedInstruments.end();
			double *playing = nullptr, length = 0.0;
			if(voices[c] != FurVoice::PCM)
				continue;
			for(PATTERNINDEX pat = 0; pat < Patterns.Size(); pat++)
			{
				if(!Patterns.IsValidPat(pat))
					continue;
				for(ROWINDEX row = 0; row < Patterns[pat].GetNumRows(); row++)
				{
					const ModCommand &m = *Patterns[pat].GetpModCommand(row, c);
					if(m.instr)
						current = bakedInstruments.find(m.instr);
					if((m.IsNote() || m.note == NOTE_NOTECUT) && playing)
						playing = nullptr;
					if(m.IsNote() && current != bakedInstruments.end())
					{
						playing = &noteSeconds.try_emplace({current->first, m.note}, 0.0).first->second;
						length = 0.0;
					}
					if(playing)
					{
						const size_t index = static_cast<size_t>(pat) * Patterns[pat].GetNumRows() + row;
						length += index < rowTiming.rows.size() ? rowTiming.rows[index].ticks / std::max(rowTiming.rows[index].tickRate, 1.0) : 0.25;
						*playing = std::max(*playing, length);
					}
				}
			}
		}
		// Порядок — как ноты идут в песне: от него зависят номера сэмплов
		for(CHANNELINDEX c = 0; c < voices.size(); c++)
		{
			auto current = bakedInstruments.end();
			if(voices[c] != FurVoice::PCM)
				continue;
			for(PATTERNINDEX pat = 0; pat < Patterns.Size(); pat++)
			{
				if(!Patterns.IsValidPat(pat))
					continue;
				for(ROWINDEX row = 0; row < Patterns[pat].GetNumRows(); row++)
				{
					const ModCommand &m = *Patterns[pat].GetpModCommand(row, c);
					if(m.instr)
						current = bakedInstruments.find(m.instr);
					if(m.IsNote() && current != bakedInstruments.end())
						bakeNote(current->second, m.note, noteSeconds[{current->first, m.note}]);
				}
			}
		}
		for(auto &[index, baked] : bakedInstruments)
		{
			if(Instruments[index] && baked.notes.empty())
				bakeNote(baked, NOTE_MIDDLEC);
		}
		{
			std::atomic<size_t> next{0};
			std::vector<double> peaks(bakeJobs.size(), 1.0);
			const auto work = [&]
			{
				for(size_t i = next++; i < bakeJobs.size(); i = next++)
					peaks[i] = bakeJobs[i].sid3 ? BakeFurSID3(Samples[bakeJobs[i].smp], *bakeJobs[i].sid3) : BakeFurVoice(Samples[bakeJobs[i].smp], bakeJobs[i].ticks, bakeJobs[i].loopTick, bakeJobs[i].tickSeconds);
			};
			std::vector<std::thread> threads;
			for(size_t i = 1; i < std::min<size_t>({bakeJobs.size(), std::max(std::thread::hardware_concurrency(), 1u), 8}); i++)
				threads.emplace_back(work);
			work();
			for(auto &thread : threads)
				thread.join();
			// Сэмплы с резонансом записаны тише; разницу возвращает громкость инструмента
			std::map<SAMPLEINDEX, double> samplePeaks;
			for(size_t i = 0; i < bakeJobs.size(); i++)
				samplePeaks[bakeJobs[i].smp] = peaks[i];
			for(auto &[index, baked] : bakedInstruments)
			{
				double loudest = 1.0;
				for(const auto &[note, smp] : baked.notes)
					loudest = std::max(loudest, samplePeaks[smp]);
				if(loudest <= 1.0)
					continue;
				for(const auto &[note, smp] : baked.notes)
					Samples[smp].nGlobalVol = static_cast<uint16>(std::max(mpt::saturate_round<int>(64.0 * samplePeaks[smp] / loudest), 1));
				instrumentGain[index] += 20.0 * std::log10(loudest);
			}
			bakeJobs.clear();
		}
		for(auto &[index, baked] : bakedInstruments)
		{
			if(!Instruments[index])
				continue;
			if(baked.notes.empty())
				continue;
			auto &keyboard = Instruments[index]->Keyboard;
			for(size_t key = 0; key < keyboard.size(); key++)
			{
				const int note = static_cast<int>(key) + NOTE_MIN;
				keyboard[key] = std::min_element(baked.notes.begin(), baked.notes.end(), [note](const auto &a, const auto &b) { return std::abs(a.first - note) < std::abs(b.first - note); })->second;
			}
		}
	}
	for(CHANNELINDEX c = 0; c < voices.size(); c++)
	{
		if(voices[c] != FurVoice::PCM)
			continue;
		for(PATTERNINDEX pat = 0; pat < Patterns.Size(); pat++)
		{
			if(!Patterns.IsValidPat(pat) || c >= Patterns[pat].GetNumChannels())
				continue;
			for(ROWINDEX row = 0; row < Patterns[pat].GetNumRows(); row++)
			{
				const ModCommand &m = *Patterns[pat].GetpModCommand(row, c);
				if(!m.instr || m.instr > GetNumInstruments() || Instruments[m.instr] == nullptr)
					continue;
				for(SAMPLEINDEX smp : Instruments[m.instr]->Keyboard)
				{
					if(smp > 0 && smp <= GetNumSamples())
						Samples[smp].chipPanning = true;
				}
			}
		}
	}
	// Панорама ЦАПа YM2612 только отключает сторону, другая громче не становится.
	// На центре chipPanning вдвое громче обычной панорамы — отсюда половина.
	for(CHANNELINDEX c = 0; c < voices.size(); c++)
	{
		if(!song.IsDAC(c))
			continue;
		for(PATTERNINDEX pat = 0; pat < Patterns.Size(); pat++)
		{
			if(!Patterns.IsValidPat(pat) || c >= Patterns[pat].GetNumChannels())
				continue;
			for(ROWINDEX row = 0; row < Patterns[pat].GetNumRows(); row++)
			{
				const ModCommand &m = *Patterns[pat].GetpModCommand(row, c);
				if(!m.instr || m.instr > GetNumInstruments() || Instruments[m.instr] == nullptr)
					continue;
				for(SAMPLEINDEX smp : Instruments[m.instr]->Keyboard)
				{
					if(!smp || smp > GetNumSamples() || Samples[smp].uFlags[CHN_ADLIB] || Samples[smp].chipPanning)
						continue;
					Samples[smp].chipPanning = true;
					Samples[smp].nGlobalVol = (Samples[smp].nGlobalVol + 1) / 2;
				}
			}
		}
	}
	// Громкость сэмплерных чипов. Самому громкому поднимается общий уровень
	// сэмплов, остальным он убавляется громкостью инструмента.
	{
		double loudest = 0.0;
		for(const auto &[ins, gain] : instrumentGain)
			loudest = std::max(loudest, gain);
		if(!instrumentGain.empty())
		{
			m_nSamplePreAmp = std::min(mpt::saturate_round<uint32>(m_nSamplePreAmp * std::pow(10.0, loudest / 20.0)), static_cast<uint32>(MAX_PREAMP));
			for(INSTRUMENTINDEX i = 1; i <= GetNumInstruments(); i++)
			{
				if(!Instruments[i])
					continue;
				const SAMPLEINDEX smp = Instruments[i]->Keyboard[NOTE_MIDDLEC - NOTE_MIN];
				if(smp && smp <= GetNumSamples() && Samples[smp].uFlags[CHN_ADLIB])
					continue;
				const auto gain = instrumentGain.find(i);
				Instruments[i]->nGlobalVol = static_cast<uint32>(std::clamp<int>(mpt::saturate_round<int>(64.0 * std::pow(10.0, ((gain != instrumentGain.end() ? gain->second : 0.0) - loudest) / 20.0)), 1, 64));
			}
		}
	}
	// Строй у Furnace двигает и сэмплы, которые звучат по ноте: на YMZ280B в
	// `athletic rrt` без этого все шестнадцать сэмплерных голосов шли на 20
	// центов выше. Сэмплы ЦАПа в старом режиме играются на собственной частоте,
	// ноту не слушают, и строй их не касается — их и пропускаем.
	for(SAMPLEINDEX smp = 1; smp <= std::min<SAMPLEINDEX>(sampleCount, m_nSamples); smp++)
	{
		if(smp - 1u < rawSamples.size() && rawSamples[smp - 1])
		{
			if(song.samples[smp - 1].fixedRate)
				Samples[smp].nC5Speed = song.samples[smp - 1].fixedRate;
		} else if(tuningRatio != 1.0)
		{
			Samples[smp].nC5Speed = mpt::saturate_round<uint32>(Samples[smp].nC5Speed * tuningRatio);
		}
	}
	// Окна «импорт приблизительный» после каждого трека автор не хочет.
	MPT_UNUSED(unsupported);
	MPT_UNUSED(extraSubsongs);
	return true;
}

// DefleMask .dmf. Разбор повторяет загрузчик Furnace (`fileOps/dmf.cpp`):
// Furnace открывает такие файлы сам, и эталоны к ним выгружены им же, поэтому
// и флаги совместимости, и пересчёт сэмплов берутся оттуда. Песня ложится в ту
// же FurSong, что и .fur, и модуль строит тот же BuildFurSong.
namespace
{
constexpr char DefleMaskMagic[] = ".DelekDefleMask.";

bool DefleMaskString(FileReader &file, std::string &value)
{
	const uint8 length = file.ReadUint8();
	return file.ReadString<mpt::String::maybeNullTerminated>(value, length);
}

bool ParseDefleMask(FileReader &file, FurSong &song, bool loadPatterns)
{
	if(!file.CanRead(2))
		return false;
	const uint8 version = file.ReadUint8();
	// Ниже 0x0E значения макросов и волн хранились байтами, а Genesis до 0x0E
	// ещё и путал октавы PSG. Таких файлов в обиходе почти нет.
	if(version < 0x0e || version > 0x1b)
		return false;
	const uint8 system = file.ReadUint8();
	const bool extGenesis = system == 0x42;
	const bool genesis = system == 0x02 || extGenesis;
	if(!genesis && system != 0x03)
		return false;
	if(!DefleMaskString(file, song.title) || !DefleMaskString(file, song.author))
		return false;
	song.highlight1 = file.ReadUint8();
	song.highlight2 = file.ReadUint8();
	const uint8 oldTimeBase = file.ReadUint8();
	const uint8 speed1 = file.ReadUint8(), speed2 = file.ReadUint8();
	const bool pal = file.ReadUint8() != 0;
	const bool customTempo = file.ReadUint8() != 0;
	// Так у DefleMask и записано: флаг «PAL» означает 60 Гц.
	song.tickRate = pal ? 60.0 : 50.0;
	std::string hz;
	file.ReadString<mpt::String::maybeNullTerminated>(hz, 3);
	if(customTempo)
	{
		int value = 0;
		size_t digits = 0;
		for(char c : hz)
		{
			if(c < '0' || c > '9')
				break;
			value = value * 10 + (c - '0');
			digits++;
		}
		song.tickRate = (digits && value > 0) ? value : 60.0;
	}
	const int32 patternLength = version > 0x17 ? file.ReadInt32LE() : file.ReadUint8();
	const uint8 orders = file.ReadUint8();
	if(patternLength <= 0 || patternLength > 256 || !orders || orders > 127)
		return false;
	song.rows = static_cast<ROWINDEX>(patternLength);
	song.orders = orders;
	song.arpLength = version < 20 ? std::max<uint8>(file.ReadUint8(), 1) : 1;
	// Time base у Furnace при загрузке .dmf вносится прямо в скорости и в
	// эффекты 09xx и 0Fxx, а собственный time base песни остаётся нулевым.
	const unsigned timeBase = oldTimeBase + 1u;
	song.timeBase = 1;
	// Скорости у Furnace байтовые, произведение обрезается так же.
	const auto scaledSpeed = [timeBase](uint8 speed) { return std::max<uint8>(1, static_cast<uint8>(speed * timeBase)); };
	song.speeds = {scaledSpeed(speed1), scaledSpeed(speed2)};

	const size_t fmChannels = extGenesis ? 9 : genesis ? 6 : 0;
	const size_t channels = fmChannels + 4;
	auto &voices = song.voices;
	for(size_t c = 0; c < channels; c++)
	{
		const bool fm = c < fmChannels;
		const int8 op = extGenesis && c >= 2 && c < 6 ? static_cast<int8>(c - 2) : int8(-1);
		const int8 fmChannel = !fm ? int8(-1) : op >= 0 ? int8(2) : static_cast<int8>(extGenesis && c >= 6 ? c - 3 : c);
		const uint8 lane = static_cast<uint8>(fm ? c : c - fmChannels);
		const uint8 chip = (genesis && !fm) ? 1 : 0;
		const bool noise = !fm && lane == 3;
		voices.push_back(fm ? FurVoice::OPN2 : noise ? FurVoice::Noise : FurVoice::PSG);
		song.psgLanes.emplace_back(chip, lane);
		song.fmChannel.push_back(fmChannel);
		song.extOp.push_back(op);
		song.channelNames.push_back(op >= 0 ? "YM2612 3 OP" + std::to_string(op + 1)
			: fm ? "YM2612 " + std::to_string(fmChannel + 1) : noise ? std::string("PSG Noise") : "PSG " + std::to_string(lane + 1));
	}
	// У отдельной Master System Furnace выключает «удобный» шум.
	song.noEasyNoise[0] = !genesis;

	song.arrangement.resize(channels * orders);
	for(size_t c = 0; c < channels; c++)
	{
		for(size_t o = 0; o < orders; o++)
		{
			const uint8 index = file.ReadUint8();
			if(index > 0x7f)
				return false;
			song.arrangement[c * orders + o] = index;
			if(version > 0x18)
			{
				std::string patternName;
				DefleMaskString(file, patternName);
			}
		}
	}

	const uint8 instrumentCount = file.ReadUint8();
	song.instruments.resize(instrumentCount);
	for(auto &ins : song.instruments)
	{
		if(!DefleMaskString(file, ins.name) || !file.CanRead(1))
			return false;
		const uint8 mode = file.ReadUint8();
		if(mode)
		{
			ins.type = 1;
			ins.hasFMPatch = true;
			const uint8 algorithm = file.ReadUint8();
			if(version < 0x13) file.Skip(1);
			const uint8 feedback = file.ReadUint8();
			if(version < 0x13) file.Skip(1);
			const uint8 fms = file.ReadUint8();
			if(version < 0x13) file.Skip(2);
			const uint8 ams = file.ReadUint8();
			ins.patch[0] = static_cast<uint8>(((feedback & 7) << 3) | (algorithm & 7));
			ins.lfo[FMLfoFMS] = static_cast<uint8>(fms & 7);
			ins.lfo[FMLfoAMS] = static_cast<uint8>(ams & 3);
			// Операторы лежат в порядке Furnace, слоты патча — в порядке регистров.
			constexpr uint8 map[] = {0, 2, 1, 3};
			for(uint8 op : map)
			{
				const uint8 am = file.ReadUint8(), ar = file.ReadUint8();
				if(version < 0x13) file.Skip(1);
				const uint8 dr = file.ReadUint8();
				if(version < 0x13) file.Skip(version < 0x11 ? 4 : 3);
				const uint8 mult = file.ReadUint8(), rr = file.ReadUint8(), sl = file.ReadUint8();
				if(version < 0x13) file.Skip(1);
				const uint8 tl = file.ReadUint8();
				file.Skip(version < 0x13 ? 2 : 1);  // VIB и WS у старых версий, DT2 у новых
				const uint8 rs = file.ReadUint8(), dt = file.ReadUint8(), d2r = file.ReadUint8(), ssg = file.ReadUint8();
				const auto i = 1 + op * 7;
				ins.patch[i + 0] = static_cast<uint8>((Detune[dt & 7] << 4) | (mult & 15));
				ins.patch[i + 1] = tl & 127;
				ins.patch[i + 2] = static_cast<uint8>(((rs & 3) << 6) | (ar & 31));
				ins.patch[i + 3] = static_cast<uint8>(((am & 1) << 7) | (dr & 31));
				ins.patch[i + 4] = d2r & 31;
				ins.patch[i + 5] = static_cast<uint8>(((sl & 15) << 4) | (rr & 15));
				ins.patch[i + 6] = ssg & 15;
			}
		} else
		{
			ins.type = 0;
			const auto readMacro = [&](PSGSequence *target, bool arpeggio) -> bool
			{
				if(!file.CanRead(1))
					return false;
				const uint8 length = file.ReadUint8();
				if(!file.CanRead(length * 4u + (length ? 1u : 0u) + (arpeggio && version > 0x0f ? 1u : 0u)))
					return false;
				std::vector<int32> values(length);
				for(auto &value : values)
					value = file.ReadInt32LE();
				const uint8 loop = length ? file.ReadUint8() : uint8(255);
				if(arpeggio)
				{
					const uint8 arpMode = version > 0x0f ? file.ReadUint8() : 0;
					if(!arpMode)
					{
						// Относительное арпеджио хранится со смещением на октаву.
						for(auto &value : values)
							value -= 12;
					} else
					{
						for(auto &value : values)
							value ^= 0x40000000;
						// Фиксированное арпеджио без петли Furnace закрывает нулём,
						// чтобы после него нота вернулась на свою высоту.
						if(loop == 255 && values.size() < 255)
							values.push_back(0);
					}
				}
				if(target && !values.empty())
				{
					target->values = std::move(values);
					target->loop = loop;
				}
				return true;
			};
			if(!readMacro(&ins.psg.macros[PSGPatch::Volume], false)
				|| !readMacro(&ins.psg.macros[PSGPatch::Arpeggio], true)
				|| !readMacro(&ins.psg.macros[PSGPatch::Duty], false)
				|| !readMacro(nullptr, false))
				return false;
		}
	}

	const uint8 waveCount = file.ReadUint8();
	for(size_t i = 0; i < waveCount; i++)
	{
		const auto length = static_cast<uint8>(file.ReadUint32LE());
		if(length > 65 || !file.Skip(length * 4u))
			return false;
	}

	for(size_t c = 0; c < channels; c++)
	{
		const uint8 effectColumns = file.ReadUint8();
		if(effectColumns < 1 || effectColumns > 4)
			return false;
		const size_t rowSize = 8 + effectColumns * 4u;
		for(size_t o = 0; o < orders; o++)
		{
			if(!file.CanRead(rowSize * song.rows))
				return false;
			if(!loadPatterns)
			{
				file.Skip(rowSize * song.rows);
				continue;
			}
			const std::pair<uint16, uint16> key{static_cast<uint16>(c), song.arrangement[c * orders + o]};
			if(!song.patterns.count(key))
				song.patternSequence.push_back(key);
			auto &data = song.patterns[key];
			data.assign(song.rows, FurRow{});
			for(auto &row : data)
			{
				const int16 note = file.ReadInt16LE(), octave = file.ReadInt16LE();
				// Так же, как PATR в .fur: 100-102 — note off, release и
				// release макросов, иначе нота с октавой (12 — до следующей).
				if(note >= 100 && note <= 102)
				{
					row.note = note + 80;
				} else if(note != 0 || octave != 0)
				{
					const int seek = note + 12 * static_cast<int8>(octave) + 60;
					row.note = (seek >= 0 && seek < 180) ? seek : -1;
				}
				row.volume = file.ReadInt16LE();
				for(size_t e = 0; e < effectColumns; e++)
				{
					int16 fx = file.ReadInt16LE(), value = file.ReadInt16LE();
					if(value != -1)
					{
						// До 0x14 у E5xx был вчетверо больший шаг.
						if(fx == 0xe5 && version < 0x14)
							value = static_cast<int16>(128 + (value - 128) / 4);
						if(fx == 0x09 || fx == 0x0f)
							value = static_cast<int16>(std::clamp<int>(value * timeBase, 1, 255));
					}
					row.effects[e] = {fx, value};
				}
				row.instrument = file.ReadInt16LE();
			}
		}
	}

	const uint8 sampleCount = file.ReadUint8();
	song.samples.resize(sampleCount);
	static constexpr uint32 rates[] = {4000, 8000, 11025, 16000, 22050, 32000};
	static constexpr double pitches[] = {1.0 / 6.0, 0.2, 0.25, 1.0 / 3.0, 0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
	for(auto &sample : song.samples)
	{
		const int32 length = file.ReadInt32LE();
		if(length < 0 || length > (1 << 29))
			return false;
		if(version > 0x16 && !DefleMaskString(file, sample.name))
			return false;
		sample.rate = rates[std::min<uint8>(file.ReadUint8(), 5)];
		uint8 pitch = file.ReadUint8();
		if(pitch > 10)
			pitch = 5;
		const uint8 volume = file.ReadUint8();
		uint8 depth = version > 0x15 ? file.ReadUint8() : 16;
		if(depth != 8 && depth != 16)
			depth = 16;
		int32 cutStart = 0, cutEnd = -1;
		if(version >= 0x1b)
		{
			cutStart = file.ReadInt32LE();
			cutEnd = file.ReadInt32LE();
		}
		if(!file.CanRead(length * 2u))
			return false;
		// DefleMask хранит сэмпл как есть, а его высоту и громкость отдельно.
		// Furnace при загрузке пересчитывает сами данные: прореживает или
		// растягивает их по шагу высоты и умножает на громкость (50 — единица).
		// Частота при этом остаётся прежней, так что сэмпл и звучит выше или ниже.
		const double step = pitches[pitch];
		const size_t scaledLength = static_cast<size_t>(std::ceil(length / step));
		std::vector<int16> scaled(scaledLength);
		const float mult = volume / 50.0f;
		FileReader source = file.ReadChunk(length * 2u);
		size_t k = 0;
		for(double j = 0; j < length && k < scaledLength; j += step)
		{
			source.Seek(static_cast<size_t>(j) * 2u);
			const int16 raw = source.ReadInt16LE();
			if(depth == 8)
				scaled[k++] = static_cast<int16>(std::clamp((raw - 0x80) * mult, -128.0f, 127.0f));
			else
				scaled[k++] = static_cast<int16>(std::clamp(raw * mult, -32768.0f, 32767.0f));
		}
		size_t begin = 0, end = scaledLength;
		if(version >= 0x1b)
		{
			if(cutStart < 0 || static_cast<size_t>(cutStart) > scaledLength || cutEnd < cutStart || static_cast<size_t>(cutEnd) > scaledLength)
				return false;
			begin = cutStart;
			end = cutEnd;
		}
		auto &bytes = song.storage.emplace_back();
		const bool is16Bit = depth == 16;
		bytes.reserve((end - begin) * (is16Bit ? 2 : 1));
		for(size_t i = begin; i < end; i++)
		{
			const auto value = static_cast<uint16>(scaled[i]);
			bytes.push_back(static_cast<std::byte>(value & 0xff));
			if(is16Bit)
				bytes.push_back(static_cast<std::byte>(value >> 8));
		}
		sample.length = static_cast<uint32>(end - begin);
		sample.is16Bit = is16Bit;
		sample.data = FileReader(mpt::as_span(bytes));
	}

	// Флаги совместимости, которые Furnace ставит любому .dmf, в раскладке .fur.
	auto &compat = song.compat;
	compat[0] = 1;   // limitSlides
	compat[1] = 1;   // linearPitch
	compat[6] = version <= 24 ? 1 : 0;  // legacyVolumeSlides
	compat[7] = 1;   // compatibleArpeggio
	compat[8] = 1;   // noteOffResetsSlides
	compat[9] = 1;   // targetResetsSlides
	compat[13] = 1;  // ignoreDuplicateSlides
	compat[16] = 1;  // brokenDACMode
	compat[18] = 1;  // newInsTriggersInPorta
	compat[19] = 1;  // arp0Reset
	auto &extra = song.extraCompat;
	extra[0] = 1;    // brokenSpeedSel
	extra[3] = 1;    // ignoreJumpAtEnd
	extra[4] = 1;    // buggyPortaAfterSlide
	extra[8] = 1;    // e1e2AlsoTakePriority
	extra[10] = 1;   // fbPortaPause
	extra[11] = 1;   // snDutyReset
	extra[13] = 4;   // pitchSlideSpeed
	extra[15] = 1;   // noOPN2Vol
	extra[18] = 1;   // brokenOutVol
	extra[19] = 1;   // e1e2StopOnSameNote
	extra[21] = 1;   // snNoLowPeriods
	extra[22] = 0;   // delayBehavior
	song.fmVolumeFlags = FMLfoLinearVolume;  // newVolumeScaling выключен
	song.extVolumeFlags = FMLfoExt3FullVolume | FMLfoExt3LinearVolume;
	song.delayBehavior = 0;
	return true;
}

} // namespace

CSoundFile::ProbeResult CSoundFile::ProbeFileHeaderDefleMask(MemoryFileReader file, const uint64 *)
{
	if(!file.CanRead(16))
		return ProbeWantMoreData;
	if(file.ReadMagic(DefleMaskMagic))
		return ProbeSuccess;
	file.Rewind();
#ifdef MPT_WITH_ZLIB
	if(IsZlib(file))
	{
		std::vector<uint8> prefix;
		if(InflateFur(file, prefix, true, DefleMaskMagic))
			return ProbeSuccess;
		if(file.GetLength() < 64)
			return ProbeWantMoreData;
	}
#endif
	return ProbeFailure;
}

bool CSoundFile::ReadDefleMask(FileReader &source, ModLoadingFlags flags)
{
	source.Rewind();
	FileReader file = source;
	std::vector<uint8> unpacked;
	if(!file.ReadMagic(DefleMaskMagic))
	{
#ifdef MPT_WITH_ZLIB
		if(!InflateFur(source, unpacked, flags == onlyVerifyHeader, DefleMaskMagic))
			return false;
		file = FileReader(mpt::as_span(unpacked));
		if(!file.ReadMagic(DefleMaskMagic))
			return false;
#else
		return false;
#endif
	}
	if(flags == onlyVerifyHeader)
		return true;
	FurSong song;
	if(!ParseDefleMask(file, song, (flags & loadPatternData) != 0) || !BuildFurSong(song, flags))
		return false;
	m_modFormat.formatName = UL_("DefleMask (editable import)");
	m_modFormat.type = UL_("dmf");
	m_modFormat.madeWithTracker = UL_("DefleMask");
	m_modFormat.charset = mpt::Charset::UTF8;
	return true;
}
OPENMPT_NAMESPACE_END

