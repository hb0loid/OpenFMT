/*
 * draw.h
 * ------
 * Purpose: Drawing contexts of the program: a picture in memory plus the state that GDI would keep.
 * Authors: OpenFMT
 */

#pragma once

#include "qs.h"
#include <QtGui/QPainter>
#include <array>

namespace qs
{

// Шрифт вместе с мерками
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
	void Touch(const QRect &place) { m_drawn |= place; }
	QPainter &Painter();             // без сдвига и сглаживания, с обрезкой контекста
	void WriteBack();                // битмапу не из 32-битных точек — то, что нарисовано на копии

	HDC handle = nullptr;
	DrawState s;
	std::vector<DrawState> saved;
	HBITMAP bitmap = nullptr;        // выбранная программой
	QRect m_drawn;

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
