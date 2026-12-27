/*
 * Load_gbs.cpp
 * ------------
 * Purpose: Game Boy sound file (.gbs) loader
 * Notes  : Программа игры выполняется, её записи в звуковой чип становятся журналом
 *          VGM, а его разбирает Load_vgm. Мелодий в файле много, открывается одна.
 * Authors: OpenFMT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"
#include "Loaders.h"
#include "GBSPlayer.h"

OPENMPT_NAMESPACE_BEGIN


CSoundFile::ProbeResult CSoundFile::ProbeFileHeaderGBS(MemoryFileReader file, const uint64 *pfilesize)
{
	uint8 data[GBS::HeaderSize]{};
	if(!file.ReadArray(data))
		return ProbeWantMoreData;
	GBS::Header header;
	if(!GBS::ReadHeader(data, sizeof(data), header) || (pfilesize && *pfilesize > GBS::MaxFileSize))
		return ProbeFailure;
	return ProbeSuccess;
}


bool CSoundFile::ReadGBS(FileReader &file, ModLoadingFlags loadFlags)
{
	file.Rewind();
	if(file.GetLength() <= GBS::HeaderSize || file.GetLength() > GBS::MaxFileSize)
		return false;
	std::vector<uint8> data(static_cast<size_t>(file.GetLength()));
	if(file.ReadRaw(mpt::as_span(data)).size() != data.size())
		return false;
	GBS::Header header;
	if(!GBS::ReadHeader(data.data(), data.size(), header))
		return false;
	if(loadFlags == onlyVerifyHeader)
		return true;

	uint8 song = m_importSong;
#ifndef MODPLUG_TRACKER
	if(const char *wanted = std::getenv("OPENFMT_GBS_SONG"))
		song = mpt::saturate_cast<uint8>(std::max(0, std::atoi(wanted)));
#endif
	if(song < 1 || song > header.songs)
		song = header.firstSong;
	const GBS::Track track = GBS::Play(header, data.data() + GBS::HeaderSize, data.size() - GBS::HeaderSize, song - 1);
	if(!track.audible)
	{
		AddToLog(LogError, MPT_UFORMAT("Song {} of this file has no sound.")(song));
		return false;
	}
	std::vector<uint8> log = GBS::MakeVGM(track);
	if(!ReadVGMData(log, loadFlags, nullptr))
		return false;

	m_songName = header.title;
	if(header.songs > 1)
		m_songName += MPT_AFORMAT(" - {}")(song);
	m_songArtist = mpt::ToUnicode(mpt::Charset::Windows1252, header.author);
	if(!header.copyright.empty())
		m_songMessage.assign(header.copyright);
	m_modFormat.formatName = UL_("Game Boy Sound System");
	m_modFormat.type = UL_("gbs");
	m_modFormat.madeWithTracker = UL_("Game Boy sound driver");
	m_modFormat.charset = mpt::Charset::Windows1252;
	return true;
}


OPENMPT_NAMESPACE_END
