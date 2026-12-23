/*
 * SongPatterns.cpp
 * ----------------
 * Назначение: что вкладка паттернов и список порядков знают о песне.
 */

#include "../common/stdafx.h"

#include "SongPatterns.h"

#include "../soundlib/Sndfile.h"

#include <algorithm>

namespace Engine = OPENMPT_NAMESPACE;


// Из порядка байтов COLORREF.
static uint32_t FromColorRef(uint32_t color)
{
	return 0xFF000000u | ((color & 0xFF) << 16) | (color & 0xFF00) | ((color >> 16) & 0xFF);
}


int SongPatterns::Channels() const
{
	return m_song ? m_song->GetNumChannels() : 0;
}


std::string SongPatterns::ChannelName(int channel) const
{
	return Engine::mpt::ToCharset(Engine::mpt::Charset::UTF8, m_song->GetCharsetInternal(), m_song->ChnSettings[channel].szName);
}


std::optional<uint32_t> SongPatterns::ChannelColor(int channel) const
{
	const uint32_t color = m_song->ChnSettings[channel].color;
	return (color != Engine::ModChannelSettings::INVALID_COLOR) ? std::optional{FromColorRef(color)} : std::nullopt;
}


std::optional<uint32_t> SongPatterns::PatternColor(int pattern) const
{
	if(!Rows(pattern))
		return std::nullopt;
	const Engine::CPattern &data = m_song->Patterns[static_cast<Engine::PATTERNINDEX>(pattern)];
	return data.HasColor() ? std::optional{FromColorRef(data.GetColor())} : std::nullopt;
}


bool SongPatterns::IsMuted(int channel) const
{
	return m_song->ChnSettings[channel].dwFlags[Engine::CHN_MUTE];
}


int SongPatterns::EffectColumns(int channel) const
{
	return std::min(m_song->ChnSettings[channel].effectColumns, Engine::ModCommand::NumEffects);
}


int SongPatterns::PatternCount() const
{
	return m_song ? m_song->Patterns.Size() : 0;
}


int SongPatterns::Rows(int pattern) const
{
	if(!m_song || pattern < 0 || !m_song->Patterns.IsValidPat(static_cast<Engine::PATTERNINDEX>(pattern)))
		return 0;
	return static_cast<int>(m_song->Patterns[static_cast<Engine::PATTERNINDEX>(pattern)].GetNumRows());
}


int SongPatterns::RowsPerBeat(int pattern) const
{
	const bool own = Rows(pattern) && m_song->Patterns[static_cast<Engine::PATTERNINDEX>(pattern)].GetOverrideSignature();
	return static_cast<int>(own ? m_song->Patterns[static_cast<Engine::PATTERNINDEX>(pattern)].GetRowsPerBeat() : m_song->m_nDefaultRowsPerBeat);
}


int SongPatterns::RowsPerMeasure(int pattern) const
{
	const bool own = Rows(pattern) && m_song->Patterns[static_cast<Engine::PATTERNINDEX>(pattern)].GetOverrideSignature();
	return static_cast<int>(own ? m_song->Patterns[static_cast<Engine::PATTERNINDEX>(pattern)].GetRowsPerMeasure() : m_song->m_nDefaultRowsPerMeasure);
}


bool SongPatterns::IsFilled(int pattern, int row, int channel, int column) const
{
	if(row < 0 || row >= Rows(pattern) || channel < 0 || channel >= Channels())
		return false;
	const Engine::ModCommand &cell = *m_song->Patterns[static_cast<Engine::PATTERNINDEX>(pattern)].GetpModCommand(static_cast<Engine::ROWINDEX>(row), static_cast<Engine::CHANNELINDEX>(channel));
	switch(column)
	{
	case 0: return cell.note != Engine::NOTE_NONE;
	case 1: return cell.instr != 0;
	case 2: return cell.volcmd != Engine::VOLCMD_NONE;
	default: return cell.GetEffect(static_cast<uint8_t>((column - 3) / 2)).first != Engine::CMD_NONE;
	}
}


int SongPatterns::Orders() const
{
	return m_song ? m_song->Order().GetLengthTailTrimmed() : 0;
}


int SongPatterns::PatternAt(int order) const
{
	if(order < 0 || order >= Orders())
		return NoPattern;
	const Engine::PATTERNINDEX pattern = m_song->Order()[static_cast<Engine::ORDERINDEX>(order)];
	return (pattern == Engine::PATTERNINDEX_SKIP) ? SkipPattern : (pattern == Engine::PATTERNINDEX_INVALID) ? NoPattern : pattern;
}


int SongPatterns::NextOrder(int order) const
{
	const int next = m_song->Order().GetNextOrderIgnoringSkips(static_cast<Engine::ORDERINDEX>(order));
	return (next > order && next < Orders()) ? next : order;
}


int SongPatterns::PreviousOrder(int order) const
{
	const int previous = m_song->Order().GetPreviousOrderIgnoringSkips(static_cast<Engine::ORDERINDEX>(order));
	return (previous < order) ? previous : order;
}


int SongPatterns::FindOrder(int pattern, int from, bool forward) const
{
	const auto order = m_song->Order().FindOrder(static_cast<Engine::PATTERNINDEX>(pattern), static_cast<Engine::ORDERINDEX>(std::max(from, 0)), forward);
	return (order != Engine::ORDERINDEX_INVALID) ? order : -1;
}
