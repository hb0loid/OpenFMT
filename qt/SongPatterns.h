/*
 * SongPatterns.h
 * --------------
 * Назначение: что вкладка паттернов и список порядков знают о песне.
 *
 * Во время игры движок паттерны не меняет, поэтому читать их можно без замка.
 * Меняет их и выбирает последовательность только поток окна.
 */

#pragma once

#include "../common/stdafx.h"

#include <cstdint>
#include <optional>
#include <string>

OPENMPT_NAMESPACE_BEGIN
class CSoundFile;
OPENMPT_NAMESPACE_END

class SongPatterns
{
public:
	static constexpr int NoPattern = -1, SkipPattern = -2;  // --- и +++ в списке порядков

	SongPatterns() = default;
	explicit SongPatterns(const OPENMPT_NAMESPACE::CSoundFile *song) : m_song{song} { }
	explicit operator bool() const { return m_song != nullptr; }
	const OPENMPT_NAMESPACE::CSoundFile &Module() const { return *m_song; }

	int Channels() const;
	std::string ChannelName(int channel) const;  // UTF-8
	// Цвета — 0xFFRRGGBB.
	std::optional<uint32_t> ChannelColor(int channel) const;
	std::optional<uint32_t> PatternColor(int pattern) const;
	bool IsMuted(int channel) const;
	// Сколько колонок эффектов канал показывает, 0..4.
	int EffectColumns(int channel) const;

	int PatternCount() const;  // Вместе с пропущенными номерами
	int Rows(int pattern) const;  // 0 — такого паттерна нет
	int RowsPerBeat(int pattern) const;
	int RowsPerMeasure(int pattern) const;
	// Занята ли колонка: 0 нота, 1 инструмент, 2 громкость, дальше парами команды и параметры эффектов.
	bool IsFilled(int pattern, int row, int channel, int column) const;

	int Orders() const;
	int PatternAt(int order) const;
	// Соседний порядок, минуя +++; если его нет — тот же самый.
	int NextOrder(int order) const;
	int PreviousOrder(int order) const;
	int FindOrder(int pattern, int from, bool forward) const;  // -1, если паттерн нигде не играет

private:
	const OPENMPT_NAMESPACE::CSoundFile *m_song = nullptr;
};
