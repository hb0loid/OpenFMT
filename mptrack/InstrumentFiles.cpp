/*
 * InstrumentFiles.cpp
 * -------------------
 * Purpose: Sample and instrument files: the Samples and Instruments tabs save to and open the same formats.
 * Notes  : (currently none)
 * Authors: OpenFMT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"
#include "InstrumentFiles.h"
#include "FileDialog.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "Mptrack.h"
#include "Reporting.h"
#include "resource.h"
#include "SampleEditorDialogs.h"
#include "TrackerSettings.h"
#include "../common/FileReader.h"
#include "../common/mptFileIO.h"
#include "../common/mptStringBuffer.h"
#include "../soundlib/mod_specifications.h"
#include "../soundlib/YM2612Preset.h"
#include "mpt/fs/fs.hpp"
#include "mpt/io_file/inputfile.hpp"
#include "mpt/io_file/outputfile.hpp"
#include "mpt/string/utility.hpp"

#include <cmath>
#include <set>


OPENMPT_NAMESPACE_BEGIN

namespace InstrumentFiles
{

// Порядок тот же, что в списке типов диалога (там счёт с единицы)
enum class Format : int
{
	WAV = 1,
	FLAC,
	S3I,
	IFF,
	RAW,
	ITS,
	FUI,
	TFI,
	OPNI,
	OPM,
	ITI,
	ITICompressed,
	ITIExternal,
	XI,
	SFZWave,
	SFZFlac,
};

static constexpr struct
{
	Format format;
	const mpt::uchar *extensions;  // первое — основное
	const mpt::uchar *name;
} Formats[] =
{
	{Format::WAV, UL_("wav"), UL_("Wave File")},
	{Format::FLAC, UL_("flac"), UL_("FLAC File")},
	{Format::S3I, UL_("s3i"), UL_("S3I Scream Tracker 3 Instrument")},
	{Format::IFF, UL_("iff;8sv;8svx;16sv;16svx"), UL_("IFF (8SVX / 16SVX)")},
	{Format::RAW, UL_("raw"), UL_("RAW Audio")},
	{Format::ITS, UL_("its"), UL_("IT Sample with chip patch")},
	{Format::FUI, UL_("fui"), UL_("Furnace FM Instrument")},
	{Format::TFI, UL_("tfi"), UL_("TFM Music Maker YM2612 Instrument")},
	{Format::OPNI, UL_("opni"), UL_("OPN2BankEditor YM2612 Instrument")},
	{Format::OPM, UL_("opm"), UL_("VOPM YM2151 Patch")},
	{Format::ITI, UL_("iti"), UL_("Impulse Tracker Instruments")},
	{Format::ITICompressed, UL_("iti"), UL_("Compressed Impulse Tracker Instruments")},
	{Format::ITIExternal, UL_("iti"), UL_("Impulse Tracker Instruments with external Samples")},
	{Format::XI, UL_("xi"), UL_("FastTracker II Instruments")},
	{Format::SFZWave, UL_("sfz"), UL_("SFZ Instruments with WAV")},
	{Format::SFZFlac, UL_("sfz"), UL_("SFZ Instruments with FLAC")},
};


struct Item
{
	SAMPLEINDEX sample = 0;
	INSTRUMENTINDEX instrument = 0;
};


static std::vector<mpt::ustring> Extensions(Format format)
{
	return mpt::split(mpt::ustring(Formats[static_cast<int>(format) - 1].extensions), U_(";"));
}


static bool IsInstrumentFormat(Format format)
{
	return format >= Format::ITI;
}


static YM2612PresetFormat PresetFormat(Format format)
{
	switch(format)
	{
	case Format::FUI: return YM2612PresetFormat::Furnace;
	case Format::TFI: return YM2612PresetFormat::TFI;
	case Format::OPNI: return YM2612PresetFormat::OPNI;
	case Format::OPM: return YM2612PresetFormat::OPM;
	default: return YM2612PresetFormat::None;
	}
}


static mpt::ustring SaveFilter()
{
	mpt::ustring s;
	for(const auto &entry : Formats)
	{
		mpt::ustring mask;
		for(const auto &ext : Extensions(entry.format))
			mask += (mask.empty() ? U_("*.") : U_(";*.")) + ext;
		s += mpt::ustring(entry.name) + U_(" (*.") + Extensions(entry.format).front() + U_(")|") + mask + U_("|");
	}
	return s + U_("|");
}


static mpt::ustring LowerExtension(const mpt::PathString &fileName)
{
	mpt::ustring ext = mpt::ToLowerCaseLocale(fileName.GetFilenameExtension().ToUnicode());
	if(!ext.empty())
		ext.erase(0, 1);
	return ext;
}


// Формат по расширению; варианты с одним расширением различает выбранный в диалоге тип
static std::optional<Format> FormatFromExtension(const mpt::ustring &ext, int selected = 0)
{
	std::optional<Format> found;
	for(const auto &entry : Formats)
	{
		if(mpt::contains(Extensions(entry.format), ext) && (!found || static_cast<int>(entry.format) == selected))
			found = entry.format;
	}
	return found;
}


static bool IsNativeChip(const ModSample &sample)
{
	return sample.isOPN2 || sample.psg != nullptr || sample.ofm8 != nullptr || sample.oplPair != nullptr || sample.oplExtra != NoOPLVoiceExtra;
}


// Формат, в который этот звук действительно помещается: тембр чипа не
// записать в WAV или XI, а обычный сэмпл — в файл тембра.
static Format FittingFormat(const CSoundFile &sndFile, const Item &item, Format format)
{
	if(IsInstrumentFormat(format))
	{
		if(format != Format::XI)
			return format;
		std::set<SAMPLEINDEX> samples{item.sample};
		if(item.instrument)
			samples = sndFile.Instruments[item.instrument]->GetSamples();
		for(SAMPLEINDEX smp : samples)
		{
			if(smp <= sndFile.GetNumSamples() && sndFile.GetSample(smp).uFlags[CHN_ADLIB])
				return Format::ITI;
		}
		return format;
	}
	const ModSample &sample = sndFile.GetSample(item.sample);
	const auto preset = PresetFormat(format);
	if(preset != YM2612PresetFormat::None && CanSaveFMPreset(sample, preset))
		return format;
	if(format == Format::ITS || IsNativeChip(sample))
		return Format::ITS;
	if(sample.uFlags[CHN_ADLIB])
		return Format::S3I;
	return preset != YM2612PresetFormat::None ? Format::FLAC : format;
}


static const TCHAR *CannotSaveText(Format format)
{
	switch(format)
	{
	case Format::TFI: return _T("TFI files can only hold YM2612 instruments.");
	case Format::OPNI: return _T("OPNI files can only hold YM2612 instruments.");
	case Format::OPM: return _T("OPM files can only hold YM2151 instruments. Save YM2414 instruments as .fui.");
	case Format::FUI: return _T("Only FM instruments can be saved in this format.");
	default: return _T("This format cannot hold chip instruments. Save them as .its or .iti.");
	}
}


SAMPLEINDEX MainSample(const CSoundFile &sndFile, INSTRUMENTINDEX instr)
{
	if(!instr || instr > sndFile.GetNumInstruments() || !sndFile.Instruments[instr])
		return 0;
	const ModInstrument &ins = *sndFile.Instruments[instr];
	const auto usable = [&](SAMPLEINDEX smp) { return smp > 0 && smp <= sndFile.GetNumSamples() && sndFile.GetSample(smp).HasSampleData(); };
	if(const SAMPLEINDEX smp = ins.Keyboard[NOTE_MIDDLEC - NOTE_MIN]; usable(smp))
		return smp;
	for(SAMPLEINDEX smp : ins.Keyboard)
	{
		if(usable(smp))
			return smp;
	}
	return 0;
}


// Инструмент, в котором только этот сэмпл: с вкладки «Сэмплы» в файл
// инструмента он уходит вместе со своими огибающими.
static INSTRUMENTINDEX OwnInstrument(const CSoundFile &sndFile, SAMPLEINDEX smp)
{
	for(INSTRUMENTINDEX i = 1; i <= sndFile.GetNumInstruments(); i++)
	{
		if(sndFile.Instruments[i] && sndFile.Instruments[i]->GetSamples() == std::set<SAMPLEINDEX>{smp})
			return i;
	}
	return 0;
}


static bool Write(std::ostream &f, const CSoundFile &sndFile, const Item &item, Format format, const mpt::PathString &fileName)
{
	const SAMPLEINDEX smp = item.sample;
	switch(format)
	{
	case Format::WAV: return sndFile.SaveWAVSample(smp, f);
	case Format::FLAC: return sndFile.SaveFLACSample(smp, f);
	case Format::S3I: return sndFile.SaveS3ISample(smp, f);
	case Format::IFF: return sndFile.SaveIFFSample(smp, f);
	case Format::RAW: return sndFile.SaveRAWSample(smp, f);
	case Format::ITS: return sndFile.SaveITSSample(smp, f);
	case Format::FUI:
	case Format::TFI:
	case Format::OPNI:
	case Format::OPM:
		return SaveFMPreset(f, sndFile.GetSample(smp), sndFile.m_szNames[smp], PresetFormat(format));
	default:
		break;
	}

	ModInstrument plain(smp);
	const ModInstrument *ins = item.instrument ? sndFile.Instruments[item.instrument] : nullptr;
	if(!ins)
	{
		plain.name = std::string(sndFile.m_szNames[smp]);
		plain.filename = sndFile.GetSample(smp).GetFilename();
		ins = &plain;
	}
	switch(format)
	{
	case Format::XI: return sndFile.SaveXIInstrument(*ins, f);
	case Format::SFZWave:
	case Format::SFZFlac: return sndFile.SaveSFZInstrument(*ins, f, fileName, format == Format::SFZFlac);
	default: return sndFile.SaveITIInstrument(*ins, f, fileName, format == Format::ITICompressed, format == Format::ITIExternal);
	}
}


static bool WriteFile(CModDoc &modDoc, const Item &item, Format format, const mpt::PathString &fileName)
{
	CSoundFile &sndFile = modDoc.GetSoundFile();
	bool ok = false;
	try
	{
		ScopedLogCapturer logcapturer(modDoc);
		mpt::IO::SafeOutputFile sf(fileName, std::ios::binary, mpt::IO::FlushModeFromBool(TrackerSettings::Instance().MiscFlushFileBuffersOnSave));
		mpt::IO::ofstream &f = sf;
		if(!f)
			return false;
		f.exceptions(f.exceptions() | std::ios::badbit | std::ios::failbit);
		ok = Write(f, sndFile, item, format, fileName);
	} catch(const std::exception &)
	{
		ok = false;
	}
	if(!ok || IsInstrumentFormat(format))
		return ok;

	const SAMPLEINDEX smp = item.sample;
	ModSample &sample = sndFile.GetSample(smp);
	sndFile.SetSamplePath(smp, fileName);
	sample.uFlags.reset(SMP_MODIFIED);
	modDoc.UpdateAllViews(nullptr, SampleHint(smp).Info());

	// Check if any other samples refer to the same file - that would be dangerous.
	if(sample.uFlags[SMP_KEEPONDISK])
	{
		for(SAMPLEINDEX i = 1; i <= sndFile.GetNumSamples(); i++)
		{
			if(i != smp && sndFile.GetSample(i).uFlags[SMP_KEEPONDISK] && sndFile.GetSamplePath(i) == sndFile.GetSamplePath(smp))
			{
				sndFile.GetSample(i).uFlags.reset(SMP_KEEPONDISK);
				modDoc.UpdateAllViews(nullptr, SampleHint(i).Names().Info());
			}
		}
	}
	return true;
}


bool Save(CWnd *parent, CModDoc &modDoc, bool fromInstruments, uint32 slot, bool all)
{
	CSoundFile &sndFile = modDoc.GetSoundFile();
	const auto &settings = TrackerSettings::Instance();

	std::vector<Item> items;
	const auto add = [&](uint32 index)
	{
		Item item;
		if(fromInstruments)
		{
			if(!index || index > sndFile.GetNumInstruments() || !sndFile.Instruments[index])
				return;
			item.instrument = static_cast<INSTRUMENTINDEX>(index);
			item.sample = MainSample(sndFile, item.instrument);
		} else
		{
			if(!index || index > sndFile.GetNumSamples() || !sndFile.GetSample(static_cast<SAMPLEINDEX>(index)).HasSampleData())
				return;
			item.sample = static_cast<SAMPLEINDEX>(index);
			item.instrument = OwnInstrument(sndFile, item.sample);
		}
		items.push_back(item);
	};
	if(all)
	{
		for(uint32 i = 1; i <= (fromInstruments ? uint32(sndFile.GetNumInstruments()) : uint32(sndFile.GetNumSamples())); i++)
			add(i);
	} else
	{
		add(slot);
	}
	if(items.empty())
		return false;

	mpt::PathString fileName, directory = fromInstruments ? settings.PathInstruments.GetWorkingDir() : settings.PathSamples.GetWorkingDir();
	Format format = Format::FLAC;
	if(fromInstruments)
	{
		format = settings.compressITI ? Format::ITICompressed : sndFile.GetType() == MOD_TYPE_XM ? Format::XI : Format::ITI;
	} else
	{
		switch(settings.m_defaultSampleFormat)
		{
		case dfWAV: format = Format::WAV; break;
		case dfS3I: format = Format::S3I; break;
		case dfIFF: format = Format::IFF; break;
		case dfRAW: format = Format::RAW; break;
		default: break;
		}
	}

	if(all)
	{
		fileName = modDoc.GetPathNameMpt().GetFilenameBase();
		if(fileName.empty())
			fileName = P_("untitled");
		const bool useName = sndFile.GetModSpecifications().sampleFilenameLengthMax == 0;
		if(fromInstruments)
			fileName += P_(" - %instrument_number% - ") + (useName ? P_("%instrument_name%") : P_("%instrument_filename%"));
		else
			fileName += P_(" - %sample_number% - ") + (useName ? P_("%sample_name%") : P_("%sample_filename%"));
	} else
	{
		const Item &item = items.front();
		if(fromInstruments)
		{
			const ModInstrument &ins = *sndFile.Instruments[item.instrument];
			fileName = mpt::PathString::FromUnicode(mpt::ToUnicode(mpt::Charset::Locale, ins.filename[0] ? ins.GetFilename() : ins.GetName()));
		} else
		{
			if(sndFile.SampleHasPath(item.sample))
			{
				// For on-disk samples, propose their original filename and location
				const auto path = sndFile.GetSamplePath(item.sample);
				fileName = path.GetFilename();
				directory = path.GetDirectoryWithDrive();
			}
			if(fileName.empty()) fileName = mpt::PathString::FromUnicode(mpt::ToUnicode(mpt::Charset::Locale, sndFile.GetSample(item.sample).GetFilename()));
			if(fileName.empty()) fileName = mpt::PathString::FromUnicode(mpt::ToUnicode(mpt::Charset::Locale, sndFile.GetSampleName(item.sample)));
		}
		if(fileName.empty())
			fileName = P_("untitled");

		// Расширение в предложенном имени ставит диалог по выбранному типу
		const mpt::ustring ext = LowerExtension(fileName);
		const mpt::ustring known = mpt::ToLowerCaseLocale(ConstructSampleFormatFileFilter(true, true)) + SaveFilter();
		if(!ext.empty() && (known.find(U_("*.") + ext + U_(";")) != mpt::ustring::npos || known.find(U_("*.") + ext + U_("|")) != mpt::ustring::npos))
		{
			fileName = fileName.ReplaceExtension(P_(""));
			if(const auto original = FormatFromExtension(ext); !fromInstruments && original && !IsInstrumentFormat(*original))
				format = *original;
		}
	}
	fileName = fileName.AsSanitizedComponent();
	if(!fromInstruments)
	{
		// Если есть хоть один тембр чипа, сразу предлагаем формат, который его держит
		for(const Item &item : items)
		{
			if(const Format fitting = FittingFormat(sndFile, item, format); fitting != format && sndFile.GetSample(item.sample).uFlags[CHN_ADLIB])
			{
				format = fitting;
				if(format == Format::ITS)
					break;
			}
		}
	} else if(!all)
	{
		format = FittingFormat(sndFile, items.front(), format);
	}

	int filter = static_cast<int>(format);
	FileDialog dlg = SaveFileDialog()
		.DefaultExtension(Extensions(format).front())
		.DefaultFilename(fileName)
		.ExtensionFilter(SaveFilter())
		.WorkingDirectory(directory)
		.FilterIndex(&filter);
	if(!dlg.Show(parent))
		return false;

	// Главнее то, что стоит в имени файла
	format = static_cast<Format>(Clamp(filter, 1, static_cast<int>(std::size(Formats))));
	if(const auto named = FormatFromExtension(LowerExtension(dlg.GetFirstFile()), filter))
		format = (*named == Format::ITI && filter != static_cast<int>(Format::ITI) && settings.compressITI) ? Format::ITICompressed : *named;

	bool ok = true, partial = false;
	if(!all)
	{
		const Item &item = items.front();
		if(!IsInstrumentFormat(format) && !item.sample)
		{
			Reporting::Error(_T("This instrument has no sample to save."), parent);
			return false;
		}
		if(FittingFormat(sndFile, item, format) != format)
		{
			Reporting::Error(CannotSaveText(format), parent);
			return false;
		}
	}

	{
		CWaitCursor waitCursor;
		const uint32 maxNumber = fromInstruments ? items.back().instrument : items.back().sample;
		const auto numberFmt = mpt::format_simple_spec<mpt::ustring>().Dec().FillNul().Width(1 + static_cast<int>(std::log10(maxNumber)));
		const auto charset = sndFile.GetCharsetInternal();
		for(const Item &item : items)
		{
			if(!IsInstrumentFormat(format) && !item.sample)
				continue;
			const Format itemFormat = FittingFormat(sndFile, item, format);
			mpt::PathString itemName = dlg.GetFirstFile();
			if(all)
			{
				const ModInstrument *ins = fromInstruments ? sndFile.Instruments[item.instrument] : nullptr;
				std::string name = ins ? ins->GetName() : std::string(sndFile.m_szNames[item.sample]);
				std::string file = ins ? ins->GetFilename() : sndFile.GetSample(item.sample).GetFilename();
				if(name.empty()) name = "untitled";
				if(file.empty()) file = name;
				const mpt::ustring nameU = mpt::SanitizePathComponent(mpt::ToUnicode(charset, name)), fileU = mpt::SanitizePathComponent(mpt::ToUnicode(charset, file));
				const mpt::ustring number = mpt::ufmt::fmt(fromInstruments ? uint32(item.instrument) : uint32(item.sample), numberFmt);
				mpt::ustring s = itemName.ToUnicode();
				for(const auto &prefix : {U_("%sample_"), U_("%instrument_")})
				{
					s = mpt::replace(s, prefix + U_("number%"), number);
					s = mpt::replace(s, prefix + U_("filename%"), fileU);
					s = mpt::replace(s, prefix + U_("name%"), nameU);
				}
				itemName = mpt::PathString::FromUnicode(s);
				if(itemFormat != format)
					itemName = itemName.ReplaceExtension(P_(".") + mpt::PathString::FromUnicode(Extensions(itemFormat).front()));
			}
			ok &= WriteFile(modDoc, item, itemFormat, itemName);
			partial |= fromInstruments && !IsInstrumentFormat(itemFormat) && sndFile.Instruments[item.instrument]->GetSamples().size() > 1;
		}
	}

	if(!ok)
	{
		ErrorBox(fromInstruments ? IDS_ERR_SAVEINS : IDS_ERR_SAVESMP, parent);
		return false;
	}
	if(fromInstruments)
		TrackerSettings::Instance().PathInstruments.SetWorkingDir(dlg.GetWorkingDirectory());
	else
		TrackerSettings::Instance().PathSamples.SetWorkingDir(dlg.GetWorkingDirectory());
	if(partial)
		Reporting::Information(_T("This format holds a single sample: only the one played at C-5 was saved. To keep all samples, save as .iti, .xi or .sfz."), parent);
	return true;
}


std::unique_ptr<CSoundFile> ReadAsInstrument(FileReader &file)
{
	auto song = std::make_unique<CSoundFile>();
	song->Create(MOD_TYPE_MPT, 1);
	file.Rewind();
	if(!song->ReadInstrumentFromFile(1, file, TrackerSettings::Instance().m_MayNormalizeSamplesOnLoad) || !MainSample(*song, 1))
		return nullptr;
	return song;
}


std::optional<bool> ReadRawSample(CWnd *parent, CSoundFile &sndFile, SAMPLEINDEX smp, FileReader &file, bool &rememberFormat)
{
	CRawSampleDlg dlg(file, parent);
	if(!rememberFormat && dlg.DoModal() != IDOK)
		return std::nullopt;

	SampleIO sampleIO = dlg.GetSampleFormat();
	rememberFormat = rememberFormat || dlg.GetRemeberFormat();

	CWaitCursor waitCursor;
	file.Seek(dlg.GetOffset());
	sndFile.DestroySampleThreadsafe(smp);
	ModSample &sample = sndFile.GetSample(smp);
	const auto bytesPerSample = sampleIO.GetNumChannels() * sampleIO.GetBitDepth() / 8u;
	sample.nLength = mpt::saturate_cast<SmpLength>(file.BytesLeft() / bytesPerSample);
	if(TrackerSettings::Instance().m_MayNormalizeSamplesOnLoad)
		sampleIO.MayNormalize();

	const bool ok = sampleIO.ReadSample(sample, file) != 0;
	if(ok)
	{
		sample.nGlobalVol = 64;
		sample.nVolume = 256;
		sample.nPan = 128;
		sample.uFlags.reset(CHN_LOOP | CHN_SUSTAINLOOP | SMP_MODIFIED);
		sample.filename = "";
		sndFile.m_szNames[smp] = "";
		if(!sample.nC5Speed)
			sample.nC5Speed = 22050;
		sample.PrecomputeLoops(sndFile, false);
	}
	return ok;
}

}  // namespace InstrumentFiles

OPENMPT_NAMESPACE_END
