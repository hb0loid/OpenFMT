/*
 * PatternPainter.cpp
 * ------------------
 * Назначение: строка паттерна точками: тот же шрифт, колонки и цвета, что в трекере.
 */

#include "../common/stdafx.h"

#include "PatternPainter.h"

#include "../mptrack/PatternColors.h"
#include "../mptrack/PatternFontLayout.h"
#include "../soundlib/Sndfile.h"
#include "../soundlib/tuning.h"

#include <algorithm>
#include <optional>

using namespace OPENMPT_NAMESPACE;

static constexpr const PATTERNFONT &Font = gSmallPatternFont;
static constexpr int SeparatorWidth = 4;  // Не увеличивается вместе со шрифтом, как и в трекере
static constexpr uint8 DimmedColors = 0x80;
static constexpr int GlyphWidth = 10, GlyphPad = 2;


PatternPainter::PatternPainter(std::vector<uint8_t> font, int fontWidth)
	: m_font(std::move(font))
	, m_fallback(GlyphWidth * 128 * Font.spacingY, 15)
	, m_fontWidth{fontWidth}
{
	for(const FallbackGlyph &glyph : fallbackGlyphs)
	{
		for(int y = 1; y <= 9; y++)
		{
			for(int x = 0; x < 5; x++)
			{
				if(glyph.rows[y] & (0x10 >> x))
					m_fallback[y * GlyphWidth * 128 + static_cast<unsigned char>(glyph.ch) * GlyphWidth + GlyphPad + 1 + x] = 0;
			}
		}
	}

	const auto pack = [](uint32 r, uint32 g, uint32 b) { return 0xFF000000u | (r << 16) | (g << 8) | b; };
	const auto part = [this](size_t color, int shift) { return (m_palette[color] >> shift) & 0xFF; };
	for(size_t i = 0; i < std::size(DefaultModColors); i++)
		m_palette[i] = pack(DefaultModColors[i] & 0xFF, (DefaultModColors[i] >> 8) & 0xFF, (DefaultModColors[i] >> 16) & 0xFF);
	const auto mix = [&](ModColor target, ModColor a, ModColor b)
	{
		m_palette[target] = pack(HighlightColor(part(a, 16), part(b, 16)), HighlightColor(part(a, 8), part(b, 8)), HighlightColor(part(a, 0), part(b, 0)));
	};
	mix(MODCOLOR_2NDHIGHLIGHT, MODCOLOR_BACKHILIGHT, MODCOLOR_BACKNORMAL);
	mix(MODCOLOR_DEFAULTVOLUME, MODCOLOR_VOLUME, MODCOLOR_BACKNORMAL);
	mix(MODCOLOR_DUMMYCOMMAND, MODCOLOR_TEXTNORMAL, MODCOLOR_BACKNORMAL);
	// Соседние паттерны — почти серые, как CFastBitmap::SetBlendColor.
	for(size_t i = 0; i < DimmedColors; i++)
	{
		const uint32 gray = (part(i, 16) >> 2) + (part(i, 8) >> 1) + (part(i, 0) >> 2);
		m_palette[i + DimmedColors] = pack((gray + part(MODCOLOR_BLENDCOLOR, 16)) / 2, (gray + part(MODCOLOR_BLENDCOLOR, 8)) / 2, (gray + part(MODCOLOR_BLENDCOLOR, 0)) / 2);
	}
}


int PatternPainter::RowHeight(int scale)
{
	return Font.nHeight * scale;
}


int PatternPainter::ColumnWidth(int column)
{
	return static_cast<int>(Font.nEltWidths[(column < 5) ? column : 5 + (column - 5) % 2]);
}


int PatternPainter::CellWidth(int channel) const
{
	int width = 0;
	for(int column = 0; column < Columns(channel); column++)
		width += ColumnWidth(column);
	return width;
}


int PatternPainter::ChannelWidth(int channel, int scale) const
{
	return CellWidth(channel) * scale + SeparatorWidth;
}


int PatternPainter::ColumnAt(int channel, int x, int scale) const
{
	const int last = Columns(channel) - 1;
	for(int column = 0, right = 0; column < last; column++)
	{
		right += ColumnWidth(column) * scale;
		if(x < right)
			return column;
	}
	return last;
}


// Кусок картинки шрифта текущим цветом; высота — вся строка.
void PatternPainter::Copy(int x, int width, int fromX, int fromY)
{
	width = std::min(width, m_cellWidth - x);
	for(int y = 0; y < Font.nHeight; y++)
	{
		const uint8 *from = &m_font[static_cast<size_t>(fromY + y) * m_fontWidth + fromX];
		uint8 *to = &m_cell[static_cast<size_t>(y) * m_cellWidth + x];
		for(int i = 0; i < width; i++)
			to[i] = from[i] ? m_back : m_text;
	}
}


void PatternPainter::Letter(int x, char letter, int width, int offset)
{
	const auto glyph = [&](int fromX, int fromY, int index) { Copy(x, width, fromX + offset, fromY + index * Font.spacingY); };
	const auto left = [&](int index) { glyph(Font.nAlphaAM_X, Font.nAlphaAM_Y, index); };
	const auto right = [&](int index) { glyph(Font.nAlphaNZ_X, Font.nAlphaNZ_Y, index); };
	if(letter >= '0' && letter <= '9')
		return glyph(Font.nNumX, Font.nNumY, letter - '0');
	if(letter >= 'A' && letter <= 'M')
		return left(letter - 'A');
	if(letter >= 'N' && letter <= 'Z')
		return right(letter - 'N');
	switch(letter)
	{
	case '#': return left(13);
	case 'b': return left(14);
	case '-': return left(15);
	case '+': return left(16);
	case 'd': return left(17);
	case '?': return right(13);
	case '\\': return right(14);
	case ':': return right(15);
	case '*': return right(16);
	case '.': return glyph(Font.nNoteX, Font.nNoteY, 0);
	default: break;
	}
	if(letter <= ' ' || static_cast<unsigned char>(letter) >= 128)
		return glyph(Font.nSpaceX, Font.nSpaceY, 0);
	// Знака нет во встроенном шрифте: берём его из запасной картинки.
	width = std::min(width, m_cellWidth - x);
	for(int y = 0; y < Font.nHeight; y++)
	{
		const uint8 *from = &m_fallback[static_cast<size_t>(y) * GlyphWidth * 128 + letter * GlyphWidth + GlyphPad + offset];
		uint8 *to = &m_cell[static_cast<size_t>(y) * m_cellWidth + x];
		for(int i = 0; i < width; i++)
			to[i] = from[i] ? m_back : m_text;
	}
}


// Громкость, с которой прозвучит нота без своей команды громкости.
static std::optional<int> DefaultVolume(const CSoundFile &song, const ModCommand &m)
{
	if(m.instr == 0 || m.volcmd != VOLCMD_NONE || m.command == CMD_VOLUME || m.command == CMD_VOLUME8)
		return std::nullopt;
	// У инструмента без ноты сэмпл неизвестен.
	if(m.IsPcNote() || (song.GetNumInstruments() && !m.IsNote()))
		return std::nullopt;
	if(const SAMPLEINDEX index = song.GetSampleIndex(m.note, m.instr); index != 0)
	{
		const ModSample &sample = song.GetSample(index);
		if(sample.uFlags[SMP_NODEFAULTVOLUME] || (song.GetType() == MOD_TYPE_S3M && !sample.HasSampleData()))
			return std::nullopt;
		return std::min(sample.nVolume, uint16(256)) / 4;
	}
	if(m.instr <= song.GetNumInstruments() && song.Instruments[m.instr] != nullptr && song.Instruments[m.instr]->HasValidMIDIChannel())
		return static_cast<int>(std::min<uint32>(song.Instruments[m.instr]->nGlobalVol, 64));
	return std::nullopt;
}


static int NoteColor(const CSoundFile &song, const ModCommand &m)
{
	// Ноты, которых не сыграет Amiga.
	if(song.m_SongFlags[SONG_AMIGALIMITS | SONG_PT_MODE])
	{
		if(song.GetType() == MOD_TYPE_MOD && (m.note < NOTE_MIDDLEC - 12 || m.note >= NOTE_MIDDLEC + 2 * 12))
			return MODCOLOR_DODGY_COMMANDS;
		if(song.GetType() == MOD_TYPE_S3M && m.instr != 0 && m.instr <= song.GetNumSamples())
		{
			const uint32 period = song.GetPeriodFromNote(m.note, 0, song.GetSample(m.instr).nC5Speed);
			if(period < 113 * 4 || period > 856 * 4)
				return MODCOLOR_DODGY_COMMANDS;
		}
	}
	return MODCOLOR_NOTE;
}


void PatternPainter::DrawCell(const Row &row, int channel, int textColor, int backColor)
{
	const CSoundFile &song = m_song.Module();
	const ModCommand &m = *song.Patterns[static_cast<PATTERNINDEX>(row.pattern)].GetpModCommand(static_cast<ROWINDEX>(row.row), static_cast<CHANNELINDEX>(channel));
	const uint8 dimmed = row.dimmed ? DimmedColors : 0;
	const int columns = Columns(channel);
	m_cellWidth = CellWidth(channel);
	m_cell.resize(static_cast<size_t>(m_cellWidth) * Font.nHeight);

	const auto color = [&](int column, int text)
	{
		const bool selected = (channel == row.channel && column == row.column);
		m_text = static_cast<uint8>((selected ? static_cast<int>(MODCOLOR_TEXTSELECTED) : text) + dimmed);
		m_back = static_cast<uint8>((selected ? static_cast<int>(MODCOLOR_BACKSELECTED) : backColor) + dimmed);
	};
	const auto digit = [&](int x, int width, int value, int offset = 0) { Copy(x, width, Font.nNumX + offset, Font.nNumY + value * Font.spacingY); };
	const auto noteGlyph = [&](int index, int width) { Copy(0, width, Font.nNoteX, Font.nNoteY + index * Font.spacingY); };

	// Нота.
	const int noteWidth = ColumnWidth(0), instrWidth = ColumnWidth(1), volumeWidth = ColumnWidth(2);
	color(0, m.IsNote() ? NoteColor(song, m) : textColor);
	if(m.note == NOTE_NONE)
		noteGlyph(0, noteWidth);
	else if(m.note == NOTE_NOTECUT)
		noteGlyph(13, noteWidth);
	else if(m.note == NOTE_KEYOFF)
		noteGlyph(14, noteWidth);
	else if(m.note == NOTE_PC)
		noteGlyph(15, noteWidth);
	else if(m.note == NOTE_PCS)
		noteGlyph(16, noteWidth);
	else if(m.note == NOTE_FADE)
		noteGlyph(17, noteWidth);
	else
	{
		const int letters = Font.nNoteWidth[0] + Font.nNoteWidth[1], octaveWidth = Font.nOctaveWidth;
		const CTuning *tuning = (song.GetType() == MOD_TYPE_MPT && m.instr < MAX_INSTRUMENTS && song.Instruments[m.instr]) ? song.Instruments[m.instr]->pTuning : nullptr;
		if(tuning)
		{
			std::string name = OPENMPT_NAMESPACE::mpt::ToCharset(OPENMPT_NAMESPACE::mpt::Charset::ASCII, tuning->GetNoteName(static_cast<Tuning::NOTEINDEXTYPE>(m.note - NOTE_MIDDLEC)));
			name.resize(std::max(name.size(), size_t(3)), ' ');
			Letter(0, name[0], Font.nNoteWidth[0], 0);
			Letter(Font.nNoteWidth[0], name[1], Font.nNoteWidth[1], 0);
			Letter(letters, name[2], octaveWidth, 0);
		} else
		{
			const int note = m.note - NOTE_MIN;
			noteGlyph(note % 12 + 1, letters);
			if(note / 12 <= 15)
				digit(letters, octaveWidth, note / 12);
			else
				Letter(letters, '?', octaveWidth, 0);
		}
	}

	// Инструмент.
	int x = noteWidth;
	color(1, m.instr ? static_cast<int>(MODCOLOR_INSTRUMENT) : textColor);
	if(m.instr)
	{
		const int high = Font.nInstrHiWidth;
		if(m.instr < 100)
			digit(x, high, m.instr / 10, Font.nInstrOfs);
		else
			Copy(x, high, Font.nNum10X + Font.nInstr10Ofs, Font.nNum10Y + (m.instr - 100) / 10 * Font.spacingY);
		digit(x + high, instrWidth - high, m.instr % 10, Font.paramLoMargin);
	} else
	{
		Copy(x, instrWidth, Font.nClrX + noteWidth, Font.nClrY);
	}
	x += instrWidth;

	// Громкость.
	const int commandWidth = Font.nVolCmdWidth, highWidth = Font.nVolHiWidth, lowWidth = volumeWidth - commandWidth - highWidth;
	const int clearVolume = Font.nClrX + noteWidth + instrWidth;
	if(m.IsPcNote())
	{
		const int value = std::min(ModCommand::maxColumnValue, static_cast<int>(m.GetValueVolCol()));
		color(2, textColor);
		Copy(x, Font.pcParamMargin, Font.nClrX, Font.nClrY);
		digit(x + Font.pcParamMargin, commandWidth, value / 100);
		digit(x + commandWidth, highWidth, value / 10 % 10);
		digit(x + commandWidth + highWidth, lowWidth, value % 10);
	} else
	{
		const std::optional<int> defaultVolume = DefaultVolume(song, m);
		const bool own = m.volcmd != VOLCMD_NONE && m.volcmd < MAX_VOLCMDS;
		const int ownColor = effectColors[static_cast<size_t>(m.GetVolumeEffectType())];
		color(2, (own && ownColor) ? ownColor : defaultVolume ? static_cast<int>(MODCOLOR_DEFAULTVOLUME) : textColor);
		if(own || defaultVolume)
		{
			const int value = defaultVolume ? *defaultVolume : (m.vol & 0x7F);
			Copy(x, commandWidth, Font.nVolX, Font.nVolY + (defaultVolume ? VOLCMD_VOLUME : m.volcmd) * Font.spacingY);
			digit(x + commandWidth, highWidth, value / 10);
			digit(x + commandWidth + highWidth, lowWidth, value % 10);
		} else
		{
			Copy(x, volumeWidth, clearVolume, Font.nClrY);
		}
	}
	x += volumeWidth;

	// Эффекты: пара колонок на каждый. Пустые берут точки из пары первого.
	const int clearEffect = clearVolume + volumeWidth;
	for(int column = FirstEffect; column < columns; column += 2)
	{
		const int letterWidth = ColumnWidth(column), paramWidth = ColumnWidth(column + 1), high = Font.nParamHiWidth;
		if(m.IsPcNote() && column == FirstEffect)
		{
			const int value = std::min<int>(m.GetValueEffectCol(), ModCommand::maxColumnValue);
			color(column, textColor);
			Copy(x, 2, clearEffect, Font.nClrY);
			digit(x + Font.pcValMargin, letterWidth, value / 100);
			color(column + 1, textColor);
			digit(x + letterWidth, high, value / 10 % 10);
			digit(x + letterWidth + high, paramWidth - high, value % 10, Font.paramLoMargin);
		} else
		{
			const auto [command, param] = m.GetEffect(static_cast<uint8>((column - FirstEffect) / 2));
			int effectColor = textColor;
			if(!m.IsPcNote() && command != CMD_NONE && command < MAX_EFFECTS)
			{
				if(const int own = EffectLetterColor(command, param); own != 0)
					effectColor = own;
				else if(command == CMD_DUMMY)
					effectColor = MODCOLOR_DUMMYCOMMAND;
			}
			color(column, effectColor);
			if(command != CMD_NONE)
				Letter(x, song.GetEffectLetter(command), letterWidth, Font.nCmdOfs);
			else
				Copy(x, letterWidth, clearEffect, Font.nClrY);
			color(column + 1, effectColor);
			if(command != CMD_NONE)
			{
				digit(x + letterWidth, high, param >> 4);
				digit(x + letterWidth + high, paramWidth - high, param & 0x0F, Font.paramLoMargin);
			} else
			{
				Copy(x + letterWidth, paramWidth, clearEffect + ColumnWidth(FirstEffect), Font.nClrY);
			}
		}
		x += letterWidth + paramWidth;
	}
}


void PatternPainter::Draw(const Row &row, int first, int scale, uint32_t *pixels, size_t pixelsPerLine, int width)
{
	int text = MODCOLOR_TEXTNORMAL, back = MODCOLOR_BACKNORMAL;
	if(row.mark == Mark::Cursor)
	{
		text = MODCOLOR_TEXTCURROW;
		back = MODCOLOR_BACKCURROW;
	} else if(row.mark == Mark::Playing)
	{
		text = MODCOLOR_TEXTPLAYCURSOR;
		back = MODCOLOR_BACKPLAYCURSOR;
	} else
	{
		const int beat = m_song.RowsPerBeat(row.pattern), measure = m_song.RowsPerMeasure(row.pattern);
		const int place = (measure > 0) ? row.row % measure : row.row;
		if(measure > 0 && place == 0)
			back = MODCOLOR_BACKHILIGHT;
		else if(beat > 0 && place % beat == 0)
			back = MODCOLOR_2NDHIGHLIGHT;
	}

	const uint32 *palette = m_palette.data();
	const int height = RowHeight(scale), separatorX = Font.nClrX + Font.nWidth - SeparatorWidth;
	const size_t dimmed = row.dimmed ? DimmedColors : 0;
	for(int channel = first, left = 0; channel < m_song.Channels() && left < width; channel++)
	{
		DrawCell(row, channel, text, back);
		const int cellEnd = std::min(width, left + m_cellWidth * scale), right = std::min(width, left + m_cellWidth * scale + SeparatorWidth);
		for(int y = 0; y < height; y++)
		{
			uint32_t *line = pixels + static_cast<size_t>(y) * pixelsPerLine;
			if(y % scale)
			{
				std::copy(line - pixelsPerLine + left, line - pixelsPerLine + right, line + left);
				continue;
			}
			const uint8 *cell = &m_cell[static_cast<size_t>(y / scale) * m_cellWidth];
			int x = left;
			for(; x < cellEnd; cell++)
			{
				const uint32 color = palette[*cell];
				for(int i = 0; i < scale && x < cellEnd; i++)
					line[x++] = color;
			}
			for(int i = 0; x < right; i++)
			{
				const uint8 point = m_font[static_cast<size_t>(Font.nClrY + y / scale) * m_fontWidth + separatorX + i];
				line[x++] = palette[dimmed + ((point == 4) ? MODCOLOR_SEPSHADOW : (point == 12) ? MODCOLOR_SEPFACE : MODCOLOR_SEPHILITE)];
			}
		}
		left += m_cellWidth * scale + SeparatorWidth;
	}
}
