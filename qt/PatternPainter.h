/*
 * PatternPainter.h
 * ----------------
 * Назначение: строка паттерна точками: тот же шрифт, колонки и цвета, что в трекере.
 *
 * Правила — из mptrack/Draw_pat.cpp, шрифт и цвета — общие с ним
 * (PatternFontLayout.h, PatternColors.h). О Qt здесь ничего не известно.
 */

#pragma once

#include "SongPatterns.h"

#include <array>
#include <cstdint>
#include <vector>

class PatternPainter
{
public:
	// Чем выделена строка: ничем (доли и такты), курсором или игрой.
	enum class Mark : uint8_t { None, Cursor, Playing };

	struct Row
	{
		int pattern = 0, row = 0;
		Mark mark = Mark::None;
		bool dimmed = false;       // Соседний паттерн
		int channel = -1, column = 0;  // Ячейка под курсором; -1 — её в строке нет
		bool operator==(const Row &) const = default;
	};

	// Картинка шрифта view_pat.bmp: номера её цветов, строка за строкой.
	PatternPainter(std::vector<uint8_t> font, int fontWidth);
	void SetSong(SongPatterns song) { m_song = song; }

	// Размеры в точках экрана; scale — во сколько раз увеличен шрифт.
	static int RowHeight(int scale);
	int ChannelWidth(int channel, int scale) const;
	// Колонок в канале, с нотой, инструментом и громкостью.
	int Columns(int channel) const { return FirstEffect + 2 * m_song.EffectColumns(channel); }
	// Колонка канала в точке x от его левого края.
	int ColumnAt(int channel, int x, int scale) const;

	// Рисует каналы начиная с first в полосу шириной width и высотой RowHeight.
	void Draw(const Row &row, int first, int scale, uint32_t *pixels, size_t pixelsPerLine, int width);

private:
	static constexpr int FirstEffect = 3;

	std::vector<uint8_t> m_font, m_fallback;
	int m_fontWidth;
	SongPatterns m_song;
	std::array<uint32_t, 256> m_palette{};  // Вторая половина — приглушённые цвета
	std::vector<uint8_t> m_cell;            // Одна ячейка до увеличения
	int m_cellWidth = 0;
	uint8_t m_text = 0, m_back = 0;

	int CellWidth(int channel) const;  // Без разделителя и увеличения
	static int ColumnWidth(int column);
	void Copy(int x, int width, int fromX, int fromY);
	void Letter(int x, char letter, int width, int offset);
	void DrawCell(const Row &row, int channel, int textColor, int backColor);
};
