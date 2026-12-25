/*
 * draw.h
 * ------
 * Purpose: Drawing contexts of the program: a picture in memory plus the state that GDI would keep.
 * Authors: OpenFMT
 */

#pragma once

#include "qs.h"
#include <QtGui/QGlyphRun>
#include <QtGui/QPainter>
#include <array>

namespace qs
{

// Шрифт вместе с мерками
// Строка, уже разложенная на буквы
struct ReadyText
{
	QList<QGlyphRun> runs;
	qreal ascent = 0;
};

struct FontFace
{
	QFont font;
	QString family;
	std::unique_ptr<QFontMetrics> metrics;
	int height = 0, ascent = 0;
	TEXTMETRICW system{};
	float sides[2] = {};                    // на сколько буквы выступают за свою ширину (меньше нуля — наружу)
	std::array<qint16, 0x500> narrow;       // ширины частых букв, −1 — ещё не спрашивали
	std::unordered_map<wchar_t, int> wide;  // и остальных
	std::unordered_map<std::wstring, ReadyText> ready;   // надписи повторяются каждый кадр, а раскладка дороже рисования
};
FontFace &FaceOf(HFONT font);

struct DrawState
{
	HPEN pen = nullptr;
	HBRUSH brush = nullptr;
	HFONT font = nullptr;
	COLORREF text = 0, back = RGB(255, 255, 255), dcPen = 0, dcBrush = RGB(255, 255, 255);
	int backMode = OPAQUE, rop = R2_COPYPEN, stretch = BLACKONWHITE, polyFill = ALTERNATE;
	UINT align = 0;
	QPoint view, origin, pos;   // начало координат окна на картинке, начало в координатах программы, где стоит перо
	bool clipped = false;
	QRegion clip;               // в точках картинки
	FontFace *face = nullptr;
};

// Какие клетки картинки изменились: на экран идут только они
class Tiles
{
public:
	static constexpr int Shift = 5, Size = 1 << Shift;

	void Reset(QSize size);
	void Mark(const QRect &place);
	QRegion Changed() const;
	// Строка точек на картинку; клетки, в которых она отличается, помечаются
	void Copy(quint32 *to, const quint32 *from, int left, int count, int y);
	// То же, а точки даёт point(номер)
	template<typename F>
	void Put(quint32 *to, int left, int count, int y, const F &point)
	{
		quint8 *marks = m_marks.data() + static_cast<size_t>(y >> Shift) * m_columns;
		for(int k = 0; k < count;)
		{
			const int next = std::min(count, ((left + k) & ~(Size - 1)) + Size - left);
			quint8 &mark = marks[(left + k) >> Shift];
			quint32 differs = 0;
			for(; k < next; k++)
			{
				const quint32 value = point(k);
				differs |= to[k] ^ value;
				to[k] = value;
			}
			if(differs)
				mark = 1;
		}
	}

private:
	int m_columns = 0, m_rows = 0;
	QRect m_area;
	std::vector<quint8> m_marks;
};

class DrawContext
{
public:
	DrawContext();
	~DrawContext();
	DrawContext(const DrawContext &) = delete;

	// Картинка из 32-битных точек
	void SetPicture(uchar *bits, qsizetype stride, QSize size);
	void Reset();                    // настройки как у нового контекста
	void Stop();                     // отпустить картинку: её покажут или удалят
	QPoint Shift() const { return s.view - s.origin; }
	const QRegion &Clip() const { return s.clipped ? s.clip : m_area; }
	bool Drawable() const { return m_bits != nullptr; }
	quint32 *Line(int y) const { return reinterpret_cast<quint32 *>(m_bits + y * m_stride); }
	QRect Area() const { return m_size; }
	void Touch(const QRect &place)
	{
		m_drawn |= place;
		if(tiles)
			tiles->Mark(place);
	}
	QPainter &Painter();             // без сдвига и сглаживания, с обрезкой контекста
	void WriteBack();                // битмапу не из 32-битных точек — то, что нарисовано на копии

	HDC handle = nullptr;
	DrawState s;
	std::vector<DrawState> saved;
	HBITMAP bitmap = nullptr;        // выбранная программой
	QRect m_drawn;
	Tiles *tiles = nullptr;          // пока окно рисует программа и за изменениями следят

	void PickBitmap(HBITMAP wanted);
	void ClipChanged() { m_clipFresh = false; }

private:
	uchar *m_bits = nullptr;
	qsizetype m_stride = 0;
	QRect m_size;
	QRegion m_area;
	QImage m_copy;                   // битмап не из 32-битных точек рисуется на копии
	QImage m_image;
	std::unique_ptr<QPainter> m_painter;
	bool m_clipFresh = false;
};

DrawContext *ContextOf(HDC dc);

}  // namespace qs
