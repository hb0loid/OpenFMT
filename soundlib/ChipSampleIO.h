/*
 * ChipSampleIO.h
 * --------------
 * Purpose: Shared storage of native chip patches inside IT sample headers.
 * Notes  : The sample conversion byte marks which chip a patch belongs to, and the
 *          patch itself takes the place of the sample data. The same layout is used
 *          by the module writer and by standalone instrument and sample files, so a
 *          patch saved from one of them loads back in the others.
 *
 *          A reader that does not know these conversion codes sees an OPL patch,
 *          because that is what the stock format uses for the same field.
 *
 */

#pragma once

#include "OFM8Patch.h"

#include "openmpt/all/BuildSettings.hpp"

#include "ModSample.h"
#include "Snd_defs.h"
#include "../common/FileReader.h"

#include "mpt/io/base.hpp"
#include "mpt/io/io.hpp"
#include "mpt/io/io_stdstream.hpp"

#include <memory>
#include <ostream>

OPENMPT_NAMESPACE_BEGIN

// Коды конверсии сэмпла, которыми помечается патч нативного чипа.
inline constexpr uint8 FmtOPN2Sample = 0x41, FmtOPMSample = 0x42, FmtPSGSample = 0x43, FmtOFM8Sample = 0x44;

inline std::shared_ptr<const FMLevelMacro> ReadFMLevelMacro(FileReader &file)
{
	if(!file.ReadMagic("OPTL") || !file.CanRead(6))
		return {};
	const auto [length, flags, loop, release, delay, speed] = file.ReadArray<uint8, 6>();
	const uint8 mode = flags & 3;
	if(mode > FMLevelMacro::LFO || length < (mode == FMLevelMacro::LFO ? 14 : mode == FMLevelMacro::ADSR ? 9 : 1) || !file.CanRead(length * 2u))
		return {};
	auto macro = std::make_shared<FMLevelMacro>();
	macro->mode = static_cast<FMLevelMacro::Mode>(mode);
	macro->instantRelease = (flags & 4) != 0;
	macro->loop = loop;
	macro->release = release;
	macro->delay = delay;
	macro->speed = std::max(uint8(1), speed);
	macro->values.reserve(length);
	for(size_t i = 0; i < length; ++i)
		macro->values.push_back(file.ReadUint16LE());
	return macro;
}

// Патч OFM8 — до конца данных; свой размер он знает сам.
inline std::shared_ptr<OFM8Patch> ReadOFM8Patch(FileReader &file)
{
	std::array<uint8, OFM8Patch::HeaderSize> header;
	const auto start = file.GetPosition();
	if(!file.ReadArray(header) || header[14] < 1 || header[14] > OFM8Patch::Operators)
		return nullptr;
	std::vector<uint8> data;
	file.Seek(start);
	if(!file.ReadVector(data, OFM8Patch::HeaderSize + size_t(header[14]) * header[15]))
		return nullptr;
	auto patch = std::make_shared<OFM8Patch>();
	if(!OFM8Patch::Deserialize(data.data(), data.size(), *patch))
		return nullptr;
	return patch;
}

inline std::shared_ptr<PSGPatch> ReadPSGPatch(FileReader &file)
{
	if(!file.CanRead(5))
		return {};
	auto patch = std::make_shared<PSGPatch>();
	patch->lane = file.ReadUint8();
	patch->chip = file.ReadUint8();
	const auto chipFlags = file.ReadUint8();
	patch->easyPitch = (chipFlags & 1) != 0;
	patch->resetNoise = (chipFlags & 2) != 0;
	patch->furnacePitch = (chipFlags & 4) != 0;
	patch->fastNoise = (chipFlags & 8) != 0;
	patch->ay = (chipFlags & 0x10) != 0;
	patch->mixGain = std::min<uint16>(512, file.ReadUint16LE());
	if(patch->lane >= (patch->ay ? 3 : 4) || patch->chip >= 32)
		return {};
	const auto readMacro = [&file](PSGSequence &macro)
	{
		if(!file.CanRead(6))
			return false;
		const auto length = file.ReadUint8();
		macro.loop = file.ReadUint8();
		macro.release = file.ReadUint8();
		macro.delay = file.ReadUint8();
		macro.speed = std::max<uint8>(1, file.ReadUint8());
		const auto flags = file.ReadUint8();
		macro.relative = (flags & 1) != 0;
		macro.instantRelease = (flags & 2) != 0;
		if(!file.CanRead(length * 4u))
			return false;
		macro.values.reserve(length);
		for(size_t i = 0; i < length; i++)
			macro.values.push_back(file.ReadInt32LE());
		return true;
	};
	for(auto &macro : patch->macros)
	{
		if(!readMacro(macro))
			return {};
	}
	// AY дописан в конец: прежние сборки его не читают и видят обычный PSG.
	if(patch->ay)
	{
		if(!file.CanRead(7))
			return {};
		patch->ayClock = file.ReadUint32LE();
		patch->ayYM = (file.ReadUint8() & 1) != 0;
		patch->ayDefaultMode = file.ReadUint8() & 7;
		patch->ayEnvShape = file.ReadUint8();
		if(!readMacro(patch->ayMode))
			return {};
		// Поведение трекеров ZX — ещё дальше, под флагом 0x20.
		if(chipFlags & 0x20)
		{
			if(!file.CanRead(3))
				return {};
			patch->ayVolumeTable = std::min<uint8>(file.ReadUint8(), 3);
			const auto flags = file.ReadUint8();
			patch->ayPeriodPitch = (flags & 1) != 0;
			patch->ayNoiseRelative = (flags & 2) != 0;
			const auto notes = file.ReadUint8();
			if(!file.CanRead(notes * 2u))
				return {};
			for(size_t i = 0; i < notes; i++)
				patch->ayNoteTable.push_back(file.ReadUint16LE());
		}
		// Макросы огибающей — последними, под флагом 0x40.
		if(chipFlags & 0x40)
		{
			if(!file.CanRead(3))
				return {};
			patch->ayAutoNum = file.ReadUint8();
			patch->ayAutoDen = file.ReadUint8();
			patch->ayFullEnvelope = (file.ReadUint8() & 1) != 0;
			for(auto &macro : patch->ayEnvelope)
			{
				if(!readMacro(macro))
					return {};
			}
		}
	}
	return patch;
}

// Формы волны и прочее YM2414 (OPZ) — метка и 8 байт в самом конце патча
// YM2151. Читатель без неё видит обычный YM2151 и играет синусом.
// OPZ1 — формы волны и прочее; за ним необязательный OPZT — слежение за нотой
// (старые сборки его не читают и играют оператор на постоянной частоте).
inline bool ReadOPZExtra(FileReader &file, OPZExtra &extra, OPZTrack &track)
{
	OPZExtra value{};
	if(!file.ReadMagic("OPZ1") || !file.ReadArray(value))
		return false;
	extra = value;
	OPZTrack tracking{};
	if(!file.ReadMagic("OPZT") || !file.ReadArray(tracking))
		tracking = {};
	track = tracking;
	return true;
}

inline std::shared_ptr<const FMMacroSet> ReadFMMacroSet(FileReader &file)
{
	if(!file.ReadMagic("FMRM") || !file.CanRead(3))
		return {};
	auto set = std::make_shared<FMMacroSet>();
	set->keepLevels = (file.ReadUint8() & 1) != 0;
	const auto count = file.ReadUint16LE();
	for(size_t n = 0; n < count && file.CanRead(8); n++)
	{
		const auto [target, flags, loop, release, delay, speed, width, length] = file.ReadArray<uint8, 8>();
		if(width > 4 || !file.CanRead(length * width))
			break;
		const uint8 mode = flags & 3;
		FMMacro macro;
		macro.target = target;
		macro.instantRelease = (flags & 4) != 0;
		macro.relative = (flags & 8) != 0;
		macro.loop = loop;
		macro.release = release;
		macro.delay = delay;
		macro.speed = std::max(uint8(1), speed);
		macro.values.reserve(length);
		for(size_t i = 0; i < length; ++i)
			macro.values.push_back(width == 1 ? file.ReadInt8() : width == 2 ? file.ReadInt16LE() : file.ReadInt32LE());
		if(mode > FMLevelMacro::LFO || length < FMMacro::MinLength(mode))
			continue;
		macro.mode = static_cast<FMLevelMacro::Mode>(mode);
		set->macros.push_back(std::move(macro));
	}
	if(set->macros.empty())
		return {};
	return set;
}

// Линейная громкость — метка в самом конце патча.
inline void ReadLinearVolume(FileReader &file, ModSample &sample) { sample.linearVolume = file.ReadMagic("OFLV"); }

// Макросы инструмента в файле сэмпла или инструмента — с метками в конце патча.
inline void ReadInstrumentMacros(FileReader &file, ModSample &sample)
{
	if(file.ReadMagic("OFMM"))
		sample.fmMacros = ReadPSGPatch(file);
	sample.fmMacroSet = ReadFMMacroSet(file);
	ReadLinearVolume(file, sample);
}

inline bool HasOPZTrack(const OPZTrack &track)
{
	return track[0] || track[4] || track[8] || track[12];  // режим каждого оператора
}

#ifndef MODPLUG_NO_FILESAVE
inline size_t WriteOPZExtra(std::ostream &file, const OPZExtra &extra, const OPZTrack &track)
{
	mpt::IO::WriteRaw(file, "OPZ1", 4);
	mpt::IO::WriteRaw(file, extra.data(), extra.size());
	if(!HasOPZTrack(track))
		return 4 + extra.size();
	mpt::IO::WriteRaw(file, "OPZT", 4);
	mpt::IO::WriteRaw(file, track.data(), track.size());
	return 8 + extra.size() + track.size();
}

inline size_t WriteFMLevelMacro(std::ostream &file, const FMLevelMacro &macro)
{
	const auto length = mpt::saturate_cast<uint8>(macro.values.size());
	const uint8 flags = macro.mode | (macro.instantRelease ? 4 : 0);
	const uint8 header[] = {length, flags, macro.loop, macro.release, macro.delay, macro.speed};
	mpt::IO::WriteRaw(file, "OPTL", 4);
	mpt::IO::WriteRaw(file, header, sizeof(header));
	for(size_t i = 0; i < length; ++i)
		mpt::IO::WriteIntLE(file, macro.values[i]);
	return 4 + sizeof(header) + length * sizeof(uint16);
}

inline size_t WritePSGPatch(std::ostream &file, const PSGPatch &patch)
{
	mpt::IO::WriteIntLE(file, patch.lane);
	mpt::IO::WriteIntLE(file, patch.chip);
	mpt::IO::WriteIntLE(file, static_cast<uint8>((patch.easyPitch ? 1 : 0) | (patch.resetNoise ? 2 : 0) | (patch.furnacePitch ? 4 : 0) | (patch.fastNoise ? 8 : 0) | (patch.ay ? 0x10 : 0) | ((patch.ay && patch.AYExtended()) ? 0x20 : 0) | ((patch.ay && patch.AYEnvelopes()) ? 0x40 : 0)));
	mpt::IO::WriteIntLE(file, patch.mixGain);
	size_t bytes = 5;
	const auto writeMacro = [&](const PSGSequence &macro)
	{
		const auto length = mpt::saturate_cast<uint8>(macro.values.size());
		const uint8 flags = (macro.relative ? 1 : 0) | (macro.instantRelease ? 2 : 0);
		const uint8 header[] = {length, macro.loop, macro.release, macro.delay, macro.speed, flags};
		mpt::IO::WriteRaw(file, header, sizeof(header));
		for(size_t i = 0; i < length; i++)
			mpt::IO::WriteIntLE(file, macro.values[i]);
		bytes += sizeof(header) + length * sizeof(int32);
	};
	for(const auto &macro : patch.macros)
		writeMacro(macro);
	if(patch.ay)
	{
		mpt::IO::WriteIntLE(file, patch.ayClock);
		mpt::IO::WriteIntLE(file, static_cast<uint8>(patch.ayYM ? 1 : 0));
		mpt::IO::WriteIntLE(file, patch.ayDefaultMode);
		mpt::IO::WriteIntLE(file, patch.ayEnvShape);
		bytes += 7;
		writeMacro(patch.ayMode);
		if(patch.AYExtended())
		{
			const auto notes = mpt::saturate_cast<uint8>(patch.ayNoteTable.size());
			mpt::IO::WriteIntLE(file, patch.ayVolumeTable);
			mpt::IO::WriteIntLE(file, static_cast<uint8>((patch.ayPeriodPitch ? 1 : 0) | (patch.ayNoiseRelative ? 2 : 0)));
			mpt::IO::WriteIntLE(file, notes);
			for(size_t i = 0; i < notes; i++)
				mpt::IO::WriteIntLE(file, patch.ayNoteTable[i]);
			bytes += 3 + notes * 2u;
		}
		if(patch.AYEnvelopes())
		{
			mpt::IO::WriteIntLE(file, patch.ayAutoNum);
			mpt::IO::WriteIntLE(file, patch.ayAutoDen);
			mpt::IO::WriteIntLE(file, static_cast<uint8>(patch.ayFullEnvelope ? 1 : 0));
			bytes += 3;
			for(const auto &macro : patch.ayEnvelope)
				writeMacro(macro);
		}
	}
	return bytes;
}

inline size_t WriteFMMacroSet(std::ostream &file, const FMMacroSet &set)
{
	const auto count = mpt::saturate_cast<uint16>(set.macros.size());
	mpt::IO::WriteRaw(file, "FMRM", 4);
	mpt::IO::WriteIntLE(file, static_cast<uint8>(set.keepLevels ? 1 : 0));
	mpt::IO::WriteIntLE(file, count);
	size_t bytes = 7;
	for(size_t n = 0; n < count; n++)
	{
		const FMMacro &macro = set.macros[n];
		const auto length = mpt::saturate_cast<uint8>(macro.values.size());
		uint8 width = 1;
		for(const int32 value : macro.values)
			width = std::max(width, static_cast<uint8>(value == static_cast<int8>(value) ? 1 : value == static_cast<int16>(value) ? 2 : 4));
		const uint8 flags = macro.mode | (macro.instantRelease ? 4 : 0) | (macro.relative ? 8 : 0);
		const uint8 header[] = {macro.target, flags, macro.loop, macro.release, macro.delay, macro.speed, width, length};
		mpt::IO::WriteRaw(file, header, sizeof(header));
		for(size_t i = 0; i < length; ++i)
		{
			if(width == 1)
				mpt::IO::WriteIntLE(file, static_cast<int8>(macro.values[i]));
			else if(width == 2)
				mpt::IO::WriteIntLE(file, static_cast<int16>(macro.values[i]));
			else
				mpt::IO::WriteIntLE(file, macro.values[i]);
		}
		bytes += sizeof(header) + length * size_t(width);
	}
	return bytes;
}

inline size_t WriteLinearVolume(std::ostream &file, const ModSample &sample)
{
	if(!sample.linearVolume)
		return 0;
	mpt::IO::WriteRaw(file, "OFLV", 4);
	return 4;
}

inline size_t WriteInstrumentMacros(std::ostream &file, const ModSample &sample)
{
	size_t bytes = 0;
	if(sample.fmMacros)
	{
		mpt::IO::WriteRaw(file, "OFMM", 4);
		bytes += 4 + WritePSGPatch(file, *sample.fmMacros);
	}
	if(sample.fmMacroSet)
		bytes += WriteFMMacroSet(file, *sample.fmMacroSet);
	return bytes + WriteLinearVolume(file, sample);
}
#endif

OPENMPT_NAMESPACE_END
