/*
 * draw.cpp
 * --------
 * Purpose: GDI calls of the program carried out on a picture in memory: solid areas, lines and copies directly, text and curves by Qt.
 * Notes  : Nothing here asks Windows to draw. Bitmaps that are not made of 32-bit points are drawn on a copy and written back.
 * Authors: OpenFMT
 */

#include "draw.h"
#include "objects.h"
#include "theme.h"
#include <QtGui/QTextLayout>
#include <QtGui/QPainterPath>
#include <atomic>
#include <mutex>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace qs
{

/////////////////////////////////////////////////////////////////////////////
// Contexts

namespace
{

constexpr quintptr HandleMark = 0x51DC00000000;
std::array<std::atomic<DrawContext *>, 0x10000> contexts;
size_t usedContexts = 0;
std::vector<size_t> freeContexts;
inline quint32 Point(COLORREF color) { return 0xFF000000u | (GetRValue(color) << 16) | (GetGValue(color) << 8) | GetBValue(color); }
inline COLORREF ColorAt(quint32 point) { return RGB(point >> 16, point >> 8, point); }
inline QRect Sorted(int x1, int y1, int x2, int y2) { return QRect(std::min(x1, x2), std::min(y1, y2), std::abs(x2 - x1), std::abs(y2 - y1)); }

// Битмап нового контекста: одна точка, рисовать в него нечего
HGDIOBJ EmptyBitmap()
{
	static const HGDIOBJ bitmap = []
	{
		const HBITMAP made = QS_CreateBitmap(1, 1, 1, 1, nullptr);
		ObjectOf(made)->keep = true;
		return made;
	}();
	return bitmap;
}

}  // namespace

void Tiles::Reset(QSize size)
{
	m_area = QRect(QPoint(), size);
	m_columns = (size.width() + Size - 1) >> Shift;
	m_rows = (size.height() + Size - 1) >> Shift;
	m_marks.assign(static_cast<size_t>(m_columns) * m_rows, 0);
}

void Tiles::Mark(const QRect &place)
{
	const QRect part = place & m_area;
	if(part.isEmpty())
		return;
	const int first = part.left() >> Shift, count = (part.right() >> Shift) - first + 1;
	for(int row = part.top() >> Shift; row <= part.bottom() >> Shift; row++)
		std::memset(m_marks.data() + static_cast<size_t>(row) * m_columns + first, 1, count);
}

QRegion Tiles::Changed() const
{
	std::vector<QRect> parts;
	for(int row = 0; row < m_rows; row++)
	{
		const quint8 *marks = m_marks.data() + static_cast<size_t>(row) * m_columns;
		for(int x = 0; x < m_columns; x++)
		{
			if(!marks[x])
				continue;
			const int from = x;
			while(x < m_columns && marks[x])
				x++;
			parts.push_back(QRect(from * Size, row * Size, (x - from) * Size, Size) & m_area);
		}
	}
	QRegion result;
	result.setRects(parts.data(), static_cast<int>(parts.size()));
	return result;
}

void Tiles::Copy(quint32 *to, const quint32 *from, int left, int count, int y)
{
	quint8 *marks = m_marks.data() + static_cast<size_t>(y >> Shift) * m_columns;
	bool any = false;
	for(int k = 0; k < count;)
	{
		const int next = std::min(count, ((left + k) & ~(Size - 1)) + Size - left);
		quint8 &mark = marks[(left + k) >> Shift];
		if(!mark && std::memcmp(to + k, from + k, (next - k) * sizeof(quint32)))
			mark = 1;
		any |= mark != 0;
		k = next;
	}
	if(any)
		std::memcpy(to, from, count * sizeof(quint32));
}

DrawContext *ContextOf(HDC dc)
{
	const auto value = reinterpret_cast<quintptr>(dc);
	if((value & ~quintptr(0xFFFFFF)) != HandleMark)
		return nullptr;
	const size_t index = (value & 0xFFFFFF) >> 4;
	return index < contexts.size() ? contexts[index].load() : nullptr;
}

DrawContext::DrawContext()
{
	size_t index = 0;
	{
		const std::lock_guard<std::recursive_mutex> lock(Tables());
		if(freeContexts.empty())
		{
			index = std::min(usedContexts++, contexts.size() - 1);
		} else
		{
			index = freeContexts.back();
			freeContexts.pop_back();
		}
		contexts[index] = this;
	}
	handle = reinterpret_cast<HDC>(HandleMark | (index << 4));
	Reset();
}

DrawContext::~DrawContext()
{
	WriteBack();
	Stop();
	if(bitmap)
		Release(bitmap);
	const size_t index = (reinterpret_cast<quintptr>(handle) & 0xFFFFFF) >> 4;
	const std::lock_guard<std::recursive_mutex> lock(Tables());
	contexts[index] = nullptr;
	freeContexts.push_back(index);
}

void DrawContext::Reset()
{
	s = {};
	s.pen = static_cast<HPEN>(QS_GetStockObject(BLACK_PEN));
	s.brush = static_cast<HBRUSH>(QS_GetStockObject(WHITE_BRUSH));
	s.font = static_cast<HFONT>(QS_GetStockObject(SYSTEM_FONT));
	m_clipFresh = false;
}

void DrawContext::Stop()
{
	m_painter.reset();
	m_image = QImage();
	m_clipFresh = false;
}

void DrawContext::SetPicture(uchar *bits, qsizetype stride, QSize size)
{
	Stop();
	m_bits = bits;
	m_stride = stride;
	m_size = QRect(QPoint(), size);
	m_area = m_size;
}

void DrawContext::PickBitmap(HBITMAP wanted)
{
	if(wanted == bitmap)
		return;
	WriteBack();
	Stop();
	const auto *picture = Get<BitmapObject>(wanted);
	if(wanted)
		Hold(wanted);
	if(bitmap)
		Release(bitmap);
	bitmap = wanted;
	m_bits = nullptr;
	m_copy = QImage();
	m_size = QRect(0, 0, 1, 1);
	if(picture)
	{
		m_size = QRect(QPoint(), picture->size);
		if(picture->Direct())
		{
			m_bits = picture->Row(0);
			m_stride = picture->upward ? -picture->stride : picture->stride;
		} else
		{
			m_copy = picture->Picture();
			m_bits = m_copy.bits();
			m_stride = m_copy.bytesPerLine();
		}
	}
	m_area = m_size;
	m_clipFresh = false;
}

void DrawContext::WriteBack()
{
	auto *picture = m_copy.isNull() || m_drawn.isEmpty() ? nullptr : Get<BitmapObject>(bitmap);
	if(!picture)
		return;
	// Своя обёртка тех же точек: рисование поверх не должно отделить копию
	picture->Put(QImage(m_bits, m_size.width(), m_size.height(), m_stride, QImage::Format_ARGB32), m_drawn);
	m_drawn = QRect();
}

QPainter &DrawContext::Painter()
{
	if(!m_painter)
	{
		// У картинки снизу вверх Qt строк не понимает; такие программа только читает
		m_image = QImage(m_bits, m_size.width(), m_size.height(), m_stride, QImage::Format_RGB32);
		m_painter = std::make_unique<QPainter>(&m_image);
		m_clipFresh = false;
	}
	if(!m_clipFresh)
	{
		m_painter->resetTransform();
		if(s.clipped)
			m_painter->setClipRegion(s.clip);
		else
			m_painter->setClipping(false);
		m_clipFresh = true;
	}
	return *m_painter;
}

namespace
{

/////////////////////////////////////////////////////////////////////////////
// Points

template<typename F>
void EachPart(DrawContext &d, const QRect &place, const F &f, bool marks = false)
{
	const QRect all = place & d.Area();
	if(all.isEmpty())
		return;
	bool any = false;
	for(const QRect &part : d.Clip())
	{
		const QRect rect = part & all;
		if(rect.isEmpty())
			continue;
		f(rect);
		any = true;
	}
	if(!any)
		return;
	if(marks)
		d.m_drawn |= all;   // изменившиеся клетки f пометил сам
	else
		d.Touch(all);
}

void Fill(DrawContext &d, const QRect &place, COLORREF color)
{
	const quint32 point = Point(color);
	EachPart(d, place, [&](const QRect &rect)
	{
		// Grid lines touch one pixel per row.
		if(rect.width() == 1)
		{
			for(int y = rect.top(); y <= rect.bottom(); y++)
				d.Line(y)[rect.left()] = point;
		} else
		{
			for(int y = rect.top(); y <= rect.bottom(); y++)
				std::fill_n(d.Line(y) + rect.left(), rect.width(), point);
		}
	});
}

template<typename F>
void Change(DrawContext &d, const QRect &place, const F &f)
{
	EachPart(d, place, [&](const QRect &rect)
	{
		for(int y = rect.top(); y <= rect.bottom(); y++)
		{
			quint32 *line = d.Line(y);
			for(int x = rect.left(); x <= rect.right(); x++)
				line[x] = f(line[x], x, y) | 0xFF000000u;
		}
	});
}

// Действия пера с точкой, которая уже есть (SetROP2)
quint32 Mixed(int mode, quint32 pen, quint32 old)
{
	switch(mode)
	{
	case R2_BLACK: return 0;
	case R2_NOTMERGEPEN: return ~(pen | old);
	case R2_MASKNOTPEN: return ~pen & old;
	case R2_NOTCOPYPEN: return ~pen;
	case R2_MASKPENNOT: return pen & ~old;
	case R2_NOT: return ~old;
	case R2_XORPEN: return pen ^ old;
	case R2_NOTMASKPEN: return ~(pen & old);
	case R2_MASKPEN: return pen & old;
	case R2_NOTXORPEN: return ~(pen ^ old);
	case R2_NOP: return old;
	case R2_MERGENOTPEN: return ~pen | old;
	case R2_MERGEPENNOT: return pen | ~old;
	case R2_MERGEPEN: return pen | old;
	case R2_WHITE: return ~0u;
	default: return pen;
	}
}

// Действие с кистью, источником и точкой, которая уже есть (третий байт кода BitBlt — таблица на восемь случаев)
quint32 Combined(quint32 code, quint32 brush, quint32 source, quint32 old)
{
	quint32 result = 0;
	for(int i = 0; i < 8; i++)
	{
		if(code >> (16 + i) & 1)
			result |= (i & 4 ? brush : ~brush) & (i & 2 ? source : ~source) & (i & 1 ? old : ~old);
	}
	return result;
}

struct Brush
{
	bool solid = false, empty = false;
	COLORREF color = 0;
	const BrushObject *pattern = nullptr;
	quint32 zero = 0, one = 0;    // цвета чёрно-белого узора
	bool holes = false;           // вместо второго цвета видно то, что было

	// Цвет точки картинки; false — точка остаётся как есть
	bool At(int x, int y, quint32 &point) const
	{
		if(solid)
		{
			point = Point(color);
			return true;
		}
		if(!pattern || pattern->pattern.isNull())
			return false;
		const QImage &tile = pattern->pattern;
		point = reinterpret_cast<const quint32 *>(tile.constScanLine(y % tile.height()))[x % tile.width()];
		if(!pattern->mono)
			return true;
		const bool second = point != 0;
		point = second ? one : zero;
		return !second || !holes;
	}
};

Brush BrushOf(const DrawContext &d, HBRUSH brush)
{
	Brush result;
	if(reinterpret_cast<quintptr>(brush) < 64)
	{
		// Вместо кисти можно дать номер системного цвета плюс один
		result.solid = brush != nullptr;
		result.empty = !result.solid;
		result.color = result.solid ? qsGetSysColor(static_cast<int>(reinterpret_cast<quintptr>(brush)) - 1) : 0;
		return result;
	}
	static const HGDIOBJ own = QS_GetStockObject(DC_BRUSH);
	if(brush == own)
	{
		result.solid = true;
		result.color = d.s.dcBrush;
		return result;
	}
	const auto *object = Get<BrushObject>(brush);
	result.solid = object && object->style == BS_SOLID;
	result.empty = !object || object->style == BS_NULL;
	result.color = object ? object->color : 0;
	if(!result.solid && !result.empty)
	{
		result.pattern = object;
		result.zero = Point(object->style == BS_HATCHED ? object->color : d.s.text);
		result.one = Point(d.s.back);
		result.holes = object->style == BS_HATCHED && d.s.backMode == TRANSPARENT;
	}
	return result;
}

void Paint(DrawContext &d, const QRect &place, const Brush &brush, int rop = R2_COPYPEN)
{
	if(brush.empty)
		return;
	if(brush.solid && rop == R2_COPYPEN)
		return Fill(d, place, brush.color);
	Change(d, place, [&](quint32 old, int x, int y)
	{
		quint32 point = 0;
		return brush.At(x, y, point) ? Mixed(rop, point, old) : old;
	});
}

QBrush Tiled(const Brush &brush)
{
	if(brush.empty)
		return Qt::NoBrush;
	if(brush.solid)
		return ColorOf(brush.color);
	QImage tile(brush.pattern->pattern.size(), QImage::Format_ARGB32_Premultiplied);
	for(int y = 0; y < tile.height(); y++)
	{
		for(int x = 0; x < tile.width(); x++)
		{
			quint32 point = 0;
			tile.setPixel(x, y, brush.At(x, y, point) ? point | 0xFF000000u : 0);
		}
	}
	return QBrush(tile);
}

struct Pen { bool empty = false; int width = 1; COLORREF color = 0; UINT style = PS_SOLID; };

Pen PenOf(const DrawContext &d)
{
	static const HGDIOBJ own = QS_GetStockObject(DC_PEN);
	if(d.s.pen == own)
		return {false, 1, d.s.dcPen};
	const auto *object = Get<PenObject>(d.s.pen);
	if(!object)
		return {true};
	Pen result;
	result.style = object->style & PS_STYLE_MASK;
	result.width = object->extended && (object->style & PS_TYPE_MASK) != PS_GEOMETRIC ? 1 : std::max(1, object->width);
	result.color = object->color;
	if(result.width > 1 && result.style != PS_INSIDEFRAME)
		result.style = result.style == PS_NULL ? PS_NULL : PS_SOLID;
	result.empty = result.style == PS_NULL;
	return result;
}

// Рисунок прерывистого пера, в точках
int DashAt(UINT style, qint64 step)
{
	static constexpr quint8 dash[] = {18, 6, 0}, dot[] = {3, 3, 0}, dashDot[] = {9, 6, 3, 6, 0}, dashDotDot[] = {9, 3, 3, 3, 3, 3, 0}, each[] = {1, 1, 0};
	const quint8 *list = style == PS_DASH ? dash : style == PS_DOT ? dot : style == PS_DASHDOT ? dashDot : style == PS_DASHDOTDOT ? dashDotDot : each;
	int length = 0;
	for(const quint8 *at = list; *at; at++)
		length += *at;
	step %= length;
	int on = 1;
	for(const quint8 *at = list; *at; at++, on ^= 1)
	{
		if(step < *at)
			return on;
		step -= *at;
	}
	return on;
}

// Линия в точку толщиной, без последней точки, как у LineTo. Координаты — точки картинки
void ThinLine(DrawContext &d, QPoint a, QPoint b, const Pen &pen, qint64 &step)
{
	const qint64 dx = qint64(b.x()) - a.x(), dy = qint64(b.y()) - a.y(), length = std::max(std::abs(dx), std::abs(dy));
	const bool dashed = pen.style != PS_SOLID && pen.style != PS_INSIDEFRAME;
	const int rop = d.s.rop;
	const qint64 start = step;
	step += length;
	if(!length)
		return;
	if(!dashed && rop == R2_COPYPEN && (!dx || !dy))
	{
		const int x = dx < 0 ? b.x() + 1 : a.x(), y = dy < 0 ? b.y() + 1 : a.y();
		Fill(d, QRect(x, y, dx ? static_cast<int>(length) : 1, dy ? static_cast<int>(length) : 1), pen.color);
		return;
	}
	const bool flat = std::abs(dx) >= std::abs(dy);
	const qint64 minor = flat ? dy : dx, sign = (flat ? dx : dy) < 0 ? -1 : 1;
	const quint32 point = Point(pen.color), gap = Point(d.s.back);
	EachPart(d, QRect(QPoint(std::min(a.x(), b.x()), std::min(a.y(), b.y())), QPoint(std::max(a.x(), b.x()), std::max(a.y(), b.y()))), [&](const QRect &rect)
	{
		// Сколько шагов по длинной стороне попадает в этот кусок
		const qint64 from = flat ? a.x() : a.y(), low = flat ? rect.left() : rect.top(), high = flat ? rect.right() : rect.bottom();
		const qint64 first = std::max<qint64>(0, sign > 0 ? low - from : from - high), last = std::min(length - 1, sign > 0 ? high - from : from - low);
		for(qint64 i = first; i <= last; i++)
		{
			// Ровно посередине между точками — к меньшей координате
			const qint64 twice = 2 * i * minor + length - 1, shift = twice >= 0 ? twice / (2 * length) : -((-twice + 2 * length - 1) / (2 * length));
			const int x = static_cast<int>(flat ? from + i * sign : a.x() + shift), y = static_cast<int>(flat ? a.y() + shift : from + i * sign);
			if(x < rect.left() || x > rect.right() || y < rect.top() || y > rect.bottom())
				continue;
			if(!dashed || DashAt(pen.style, start + i))
				d.Line(y)[x] = rop == R2_COPYPEN ? point : Mixed(rop, point, d.Line(y)[x]) | 0xFF000000u;
			else if(d.s.backMode == OPAQUE)
				d.Line(y)[x] = gap;
		}
	});
}

QPen WidePen(const Pen &pen)
{
	QPen result(ColorOf(pen.color), pen.width);
	result.setCapStyle(Qt::RoundCap);
	result.setJoinStyle(Qt::RoundJoin);
	return result;
}

// Нарисовать средствами Qt; координаты программы, целые числа — середины точек
template<typename F>
void WithQt(DrawContext &d, bool smooth, const F &draw)
{
	QPainter &p = d.Painter();
	static constexpr struct { int rop; QPainter::CompositionMode mode; } modes[] = {
		{R2_XORPEN, QPainter::RasterOp_SourceXorDestination}, {R2_NOT, QPainter::RasterOp_NotDestination}, {R2_MASKPEN, QPainter::RasterOp_SourceAndDestination},
		{R2_MERGEPEN, QPainter::RasterOp_SourceOrDestination}, {R2_NOTXORPEN, QPainter::RasterOp_NotSourceXorDestination}, {R2_NOTCOPYPEN, QPainter::RasterOp_NotSource}};
	for(const auto &known : modes)
	{
		if(known.rop == d.s.rop)
		{
			p.setCompositionMode(known.mode);
			smooth = false;
		}
	}
	p.setRenderHint(QPainter::Antialiasing, smooth);
	p.translate(d.Shift().x() + 0.5, d.Shift().y() + 0.5);
	draw(p);
	p.resetTransform();
	p.setCompositionMode(QPainter::CompositionMode_SourceOver);
	p.setRenderHint(QPainter::Antialiasing, false);
	d.Touch(d.Clip().boundingRect());
}

void Lines(DrawContext &d, const POINT *points, int count, bool close)
{
	const Pen pen = PenOf(d);
	if(pen.empty || count < 2)
		return;
	if(pen.width == 1)
	{
		qint64 step = 0;
		const QPoint shift = d.Shift();
		for(int i = 0; i + 1 < count; i++)
			ThinLine(d, Q(points[i]) + shift, Q(points[i + 1]) + shift, pen, step);
		if(close)
			ThinLine(d, Q(points[count - 1]) + shift, Q(points[0]) + shift, pen, step);
		return;
	}
	QPolygonF line;
	for(int i = 0; i < count; i++)
		line << QPointF(points[i].x, points[i].y);
	if(close)
		line << line.front();
	WithQt(d, true, [&](QPainter &p) { p.setPen(WidePen(pen)); p.setBrush(Qt::NoBrush); p.drawPolyline(line); });
}

// Скруглённая фигура: заливка и линия внутри прямоугольника программы
void Shape(DrawContext &d, const QRect &rect, double roundX, double roundY)
{
	const Pen pen = PenOf(d);
	const Brush brush = BrushOf(d, d.s.brush);
	if(rect.isEmpty())
		return;
	const double inset = pen.empty ? 0.0 : pen.width / 2.0;
	WithQt(d, true, [&](QPainter &p)
	{
		p.translate(-0.5, -0.5);
		p.setPen(pen.empty ? QPen(Qt::NoPen) : WidePen(pen));
		p.setBrush(Tiled(brush));
		const QRectF box = QRectF(rect).adjusted(inset, inset, -inset, -inset);
		if(roundX < 0)
			p.drawEllipse(box);
		else
			p.drawRoundedRect(box, std::max(0.0, roundX - inset), std::max(0.0, roundY - inset));
	});
}

/////////////////////////////////////////////////////////////////////////////
// Text

FontFace &Face(DrawContext &d)
{
	if(!d.s.face)
		d.s.face = &FaceOf(d.s.font);
	return *d.s.face;
}

// Буквы, вид которых зависит от соседей
bool Joined(wchar_t c) { return (c >= 0x300 && c < 0x370) || (c >= 0x590 && c < 0x1100) || (c >= 0x1100 && c < 0x1E00) || (c >= 0xD800 && c < 0xE000) || (c >= 0x200B && c < 0x2010) || (c >= 0xFB00 && c < 0xFF00); }

int LetterWidth(FontFace &face, wchar_t c)
{
	if(c < face.narrow.size())
	{
		if(face.narrow[c] < 0)
			face.narrow[c] = static_cast<qint16>(face.metrics->horizontalAdvance(QChar(c)));
		return face.narrow[c];
	}
	const auto found = face.wide.find(c);
	return found != face.wide.end() ? found->second : face.wide[c] = face.metrics->horizontalAdvance(QChar(c));
}

int TextWidth(FontFace &face, const wchar_t *text, int length)
{
	int width = 0;
	for(int i = 0; i < length; i++)
	{
		if(Joined(text[i]))
			return face.metrics->horizontalAdvance(QString::fromWCharArray(text, length));
		width += LetterWidth(face, text[i]);
	}
	return width;
}

// Раскладка строки; nullptr — рисовать обычным путём
const ReadyText *Ready(FontFace &face, QPaintDevice *device, const wchar_t *text, int length)
{
	constexpr int Longest = 80;
	constexpr size_t Most = 1024;
	if(length > Longest || face.font.underline() || face.font.strikeOut())
		return nullptr;
	const std::wstring key(text, length);
	const auto found = face.ready.find(key);
	if(found != face.ready.end())
		return &found->second;
	if(face.ready.size() >= Most)
		face.ready.clear();
	QTextLayout layout(QString::fromStdWString(key), face.font, device);
	layout.beginLayout();
	const QTextLine line = layout.createLine();
	layout.endLayout();
	ReadyText &made = face.ready[key];
	if(line.isValid())
	{
		made.runs = line.glyphRuns();
		made.ascent = line.ascent();
	}
	return &made;
}

// Одна строка; x и линия букв — в точках картинки
void PutText(DrawContext &d, int x, int baseline, const wchar_t *text, int length)
{
	while(length > 0 && text[length - 1] == L' ')
		length--;
	if(length <= 0)
		return;
	FontFace &face = Face(d);
	const QRect place(x - face.height, baseline - face.ascent - 2, TextWidth(face, text, length) + face.height * 2, face.height + 4);
	const QRect seen = d.Clip().boundingRect();
	if(!place.intersects(seen))
		return;
	QPainter &p = d.Painter();
	p.setPen(ColorOf(d.s.text));
	if(const ReadyText *ready = Ready(face, p.device(), text, length))
	{
		for(const QGlyphRun &run : ready->runs)
			p.drawGlyphRun(QPointF(x, baseline - ready->ascent), run);
	} else
	{
		p.setFont(face.font);
		p.drawText(QPointF(x, baseline), QString::fromWCharArray(text, length));
	}
	d.Touch(place & seen);
}

struct TextLine { std::wstring text; int start = 0; };

class Limit  // обрезка на время
{
public:
	Limit(DrawContext &d, const QRect &rect) : m_d(d), m_clip(d.s.clip), m_clipped(d.s.clipped)
	{
		d.s.clip = d.Clip() & rect;
		d.s.clipped = true;
		d.ClipChanged();
	}
	~Limit()
	{
		m_d.s.clip = m_clip;
		m_d.s.clipped = m_clipped;
		m_d.ClipChanged();
	}

private:
	DrawContext &m_d;
	QRegion m_clip;
	bool m_clipped;
};

int DrawTextIn(DrawContext &d, const wchar_t *source, int length, RECT &rect, UINT flags)
{
	FontFace &face = Face(d);
	std::wstring text;
	int underline = -1;
	text.reserve(length);
	for(int i = 0; i < length; i++)
	{
		wchar_t c = source[i];
		if(c == L'&' && !(flags & DT_NOPREFIX))
		{
			if(++i == length)
				break;
			c = source[i];
			if(c != L'&')
				underline = static_cast<int>(text.size());
		}
		if(c == L'\r' && i + 1 < length && source[i + 1] == L'\n')
			continue;
		if((flags & DT_SINGLELINE) && (c == L'\n' || c == L'\r'))
			c = L' ';
		text += c;
	}
	const int tab = std::max<int>(1, face.system.tmAveCharWidth * 8);
	const auto widthOf = [&](std::wstring_view part)
	{
		if(!(flags & DT_EXPANDTABS) || part.find(L'\t') == part.npos)
			return TextWidth(face, part.data(), static_cast<int>(part.size()));
		int x = 0;
		for(size_t from = 0;;)
		{
			const size_t end = part.find(L'\t', from), stop = end == part.npos ? part.size() : end;
			x += TextWidth(face, part.data() + from, static_cast<int>(stop - from));
			if(end == part.npos)
				return x;
			x = (x / tab + 1) * tab;
			from = end + 1;
		}
	};
	const int wide = rect.right - rect.left;
	std::vector<TextLine> lines;
	if(flags & DT_SINGLELINE)
	{
		lines.push_back({text, 0});
	} else
	{
		const std::wstring_view all = text;
		for(size_t from = 0; from <= all.size();)
		{
			const size_t end = std::min(all.find(L'\n', from), all.size());
			if(!(flags & DT_WORDBREAK) || widthOf(all.substr(from, end - from)) <= wide)
			{
				lines.push_back({std::wstring(all.substr(from, end - from)), static_cast<int>(from)});
			} else
			{
				size_t start = from, fit = from;
				for(size_t at = from; at < end;)
				{
					const size_t next = NextWord(all.data(), at, end);
					if(fit > start && widthOf(all.substr(start, next - start)) > wide)
					{
						lines.push_back({std::wstring(all.substr(start, fit - start)), static_cast<int>(start)});
						start = fit;
						while(start < end && all[start] == L' ')
							start++;
						at = fit = start;
						continue;
					}
					at = fit = next;
				}
				if(start < end || start == from)
					lines.push_back({std::wstring(all.substr(start, end - start)), static_cast<int>(start)});
			}
			from = end + 1;
		}
		// Перевод строки в конце новой строки не начинает
		if(lines.size() > 1 && lines.back().text.empty())
			lines.pop_back();
	}
	const int high = static_cast<int>(lines.size()) * face.height;
	if(flags & DT_CALCRECT)
	{
		int widest = 0;
		for(const TextLine &line : lines)
			widest = std::max(widest, widthOf(line.text));
		rect.right = rect.left + widest;
		rect.bottom = rect.top + high;
		return high;
	}
	int y = rect.top;
	if((flags & DT_SINGLELINE) && (flags & DT_VCENTER))
		y += (rect.bottom - rect.top - face.height) / 2;
	else if((flags & DT_SINGLELINE) && (flags & DT_BOTTOM))
		y = rect.bottom - face.height;
	const int result = y - rect.top + high;
	const QPoint shift = d.Shift();
	std::unique_ptr<Limit> limit;
	for(TextLine &line : lines)
	{
		int width = widthOf(line.text);
		if(width > wide && (flags & (DT_END_ELLIPSIS | DT_PATH_ELLIPSIS | DT_WORD_ELLIPSIS)))
		{
			if(flags & DT_PATH_ELLIPSIS)
			{
				line.text = WS(face.metrics->elidedText(S(line.text), Qt::ElideMiddle, wide));
			} else
			{
				const int dots = LetterWidth(face, L'\u2026');
				while(!line.text.empty() && widthOf(line.text) + dots > wide)
					line.text.pop_back();
				line.text += L'\u2026';
			}
			width = widthOf(line.text);
		}
		if(!(flags & DT_NOCLIP) && !limit && (width > wide || y < rect.top || y + face.height > rect.bottom))
			limit = std::make_unique<Limit>(d, Q(rect).translated(shift));
		const int x = rect.left + ((flags & DT_CENTER) ? (wide - width) / 2 : (flags & DT_RIGHT) ? wide - width : 0);
		if(d.s.backMode == OPAQUE)
			Fill(d, QRect(x, y, width, face.height).translated(shift), d.s.back);
		if((flags & DT_EXPANDTABS) && line.text.find(L'\t') != line.text.npos)
		{
			const std::wstring_view all = line.text;
			for(size_t from = 0; from <= all.size();)
			{
				const size_t end = std::min(all.find(L'\t', from), all.size());
				PutText(d, shift.x() + x + widthOf(all.substr(0, from)), shift.y() + y + face.ascent, all.data() + from, static_cast<int>(end - from));
				from = end + 1;
			}
		} else
		{
			PutText(d, shift.x() + x, shift.y() + y + face.ascent, line.text.data(), static_cast<int>(line.text.size()));
		}
		if(underline >= line.start && underline < line.start + static_cast<int>(line.text.size()) && ShowCues() && !(flags & DT_HIDEPREFIX))
		{
			const std::wstring_view all = line.text;
			const int left = widthOf(all.substr(0, underline - line.start)), right = widthOf(all.substr(0, underline - line.start + 1));
			Fill(d, QRect(x + left, y + face.ascent + 1, std::max(1, right - left), 1).translated(shift), d.s.text);
		}
		y += face.height;
	}
	return result;
}

}  // namespace

}  // namespace qs

using namespace qs;

/////////////////////////////////////////////////////////////////////////////
// Contexts and objects

HDC WINAPI QS_CreateCompatibleDC(HDC) { return (new DrawContext)->handle; }

BOOL WINAPI QS_DeleteDC(HDC dc)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	delete d;
	return TRUE;
}

int WINAPI QS_SaveDC(HDC dc)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	d->saved.push_back(d->s);
	return static_cast<int>(d->saved.size());
}

BOOL WINAPI QS_RestoreDC(HDC dc, int index)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	const int count = static_cast<int>(d->saved.size()), wanted = index < 0 ? count + index : index - 1;
	if(wanted < 0 || wanted >= count)
		return FALSE;
	d->s = d->saved[wanted];
	d->saved.resize(wanted);
	d->ClipChanged();
	return TRUE;
}

HGDIOBJ WINAPI QS_SelectObject(HDC dc, HGDIOBJ object)
{
	DrawContext *d = ContextOf(dc);
	const Object *given = d ? ObjectOf(object) : nullptr;
	switch(given ? given->type : 0)
	{
	case OBJ_PEN: return std::exchange(d->s.pen, static_cast<HPEN>(object));
	case OBJ_BRUSH: return std::exchange(d->s.brush, static_cast<HBRUSH>(object));
	case OBJ_FONT:
		if(object != d->s.font)
			d->s.face = nullptr;
		return std::exchange(d->s.font, static_cast<HFONT>(object));
	case OBJ_BITMAP:
	{
		const HGDIOBJ old = d->bitmap ? d->bitmap : EmptyBitmap();
		d->PickBitmap(object == EmptyBitmap() ? nullptr : static_cast<HBITMAP>(object));
		return old;
	}
	case OBJ_REGION: return reinterpret_cast<HGDIOBJ>(static_cast<INT_PTR>(QS_SelectClipRgn(dc, static_cast<HRGN>(object))));
	default: return nullptr;
	}
}

HGDIOBJ WINAPI QS_GetCurrentObject(HDC dc, UINT type)
{
	const DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	switch(type)
	{
	case OBJ_PEN: return d->s.pen;
	case OBJ_BRUSH: return d->s.brush;
	case OBJ_FONT: return d->s.font;
	case OBJ_BITMAP: return d->bitmap ? d->bitmap : EmptyBitmap();
	default: return nullptr;
	}
}

BOOL WINAPI QS_GdiFlush()
{
	for(DrawContext *context : contexts)
	{
		if(context)
			context->WriteBack();
	}
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// State

#define SETTING(Type, Set, field) \
	Type WINAPI QS_##Set(HDC dc, Type value) \
	{ \
		DrawContext *d = ContextOf(dc); \
		return d ? std::exchange(d->s.field, value) : Type();  \
	}
#define VALUE(Type, Get, field) \
	Type WINAPI QS_##Get(HDC dc) \
	{ \
		const DrawContext *d = ContextOf(dc); \
		return d ? d->s.field : Type(); \
	}
SETTING(COLORREF, SetTextColor, text)
SETTING(COLORREF, SetBkColor, back)
SETTING(COLORREF, SetDCPenColor, dcPen)
SETTING(COLORREF, SetDCBrushColor, dcBrush)
SETTING(int, SetBkMode, backMode)
SETTING(int, SetROP2, rop)
SETTING(int, SetStretchBltMode, stretch)
SETTING(int, SetPolyFillMode, polyFill)
SETTING(UINT, SetTextAlign, align)
VALUE(COLORREF, GetTextColor, text)
VALUE(COLORREF, GetBkColor, back)
VALUE(COLORREF, GetDCPenColor, dcPen)
VALUE(COLORREF, GetDCBrushColor, dcBrush)
VALUE(int, GetBkMode, backMode)
VALUE(UINT, GetTextAlign, align)

int WINAPI QS_SetMapMode(HDC dc, int) { return ContextOf(dc) ? MM_TEXT : 0; }
int WINAPI QS_SetGraphicsMode(HDC dc, int) { return ContextOf(dc) ? GM_COMPATIBLE : 0; }
DWORD WINAPI QS_GetLayout(HDC dc) { return ContextOf(dc) ? 0 : GDI_ERROR; }

static BOOL MoveOrigin(QPoint &origin, int x, int y, LPPOINT old)
{
	if(old)
		*old = {origin.x(), origin.y()};
	origin = QPoint(x, y);
	return TRUE;
}

BOOL WINAPI QS_SetViewportOrgEx(HDC dc, int x, int y, LPPOINT old)
{
	DrawContext *d = ContextOf(dc);
	return d ? MoveOrigin(d->s.view, x, y, old) : 0;
}

BOOL WINAPI QS_SetWindowOrgEx(HDC dc, int x, int y, LPPOINT old)
{
	DrawContext *d = ContextOf(dc);
	return d ? MoveOrigin(d->s.origin, x, y, old) : 0;
}

BOOL WINAPI QS_GetViewportOrgEx(HDC dc, LPPOINT point)
{
	const DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	*point = {d->s.view.x(), d->s.view.y()};
	return TRUE;
}

BOOL WINAPI QS_SetBrushOrgEx(HDC dc, int, int, LPPOINT) { return ContextOf(dc) != nullptr; }

static BOOL Convert(HDC dc, LPPOINT points, int count, int sign)
{
	const QPoint shift = ContextOf(dc)->Shift() * sign;
	for(int i = 0; i < count; i++)
	{
		points[i].x += shift.x();
		points[i].y += shift.y();
	}
	return TRUE;
}

BOOL WINAPI QS_DPtoLP(HDC dc, LPPOINT points, int count) { return ContextOf(dc) ? Convert(dc, points, count, -1) : 0; }
BOOL WINAPI QS_LPtoDP(HDC dc, LPPOINT points, int count) { return ContextOf(dc) ? Convert(dc, points, count, 1) : 0; }

/////////////////////////////////////////////////////////////////////////////
// Clipping

static int SetClip(DrawContext &d, const QRegion &clip)
{
	d.s.clip = clip & d.Area();
	d.s.clipped = true;
	d.ClipChanged();
	return RegionKind(d.s.clip);
}

int WINAPI QS_GetClipBox(HDC dc, LPRECT rect)
{
	const DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	*rect = d->Clip().isEmpty() ? RECT{} : R(d->Clip().boundingRect().translated(-d->Shift()));
	return RegionKind(d->Clip());
}

int WINAPI QS_ExtSelectClipRgn(HDC dc, HRGN region, int mode)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!region)
	{
		d->s.clipped = false;
		d->s.clip = {};
		d->ClipChanged();
		return SIMPLEREGION;
	}
	const QRegion given = RegionOf(region);
	switch(mode)
	{
	case RGN_AND: return SetClip(*d, d->Clip() & given);
	case RGN_OR: return SetClip(*d, d->Clip() | given);
	case RGN_DIFF: return SetClip(*d, d->Clip() - given);
	case RGN_XOR: return SetClip(*d, d->Clip() ^ given);
	default: return SetClip(*d, given);
	}
}

int WINAPI QS_SelectClipRgn(HDC dc, HRGN region) { return ContextOf(dc) ? QS_ExtSelectClipRgn(dc, region, RGN_COPY) : 0; }

int WINAPI QS_ExcludeClipRect(HDC dc, int x1, int y1, int x2, int y2)
{
	DrawContext *d = ContextOf(dc);
	return d ? SetClip(*d, d->Clip() - Sorted(x1, y1, x2, y2).translated(d->Shift())) : 0;
}

int WINAPI QS_IntersectClipRect(HDC dc, int x1, int y1, int x2, int y2)
{
	DrawContext *d = ContextOf(dc);
	return d ? SetClip(*d, d->Clip() & Sorted(x1, y1, x2, y2).translated(d->Shift())) : 0;
}

BOOL WINAPI QS_RectVisible(HDC dc, const RECT *rect)
{
	const DrawContext *d = ContextOf(dc);
	return d ? d->Clip().intersects(Sorted(rect->left, rect->top, rect->right, rect->bottom).translated(d->Shift())) : 0;
}

BOOL WINAPI QS_PtVisible(HDC dc, int x, int y)
{
	const DrawContext *d = ContextOf(dc);
	return d ? d->Clip().contains(QPoint(x, y) + d->Shift()) : 0;
}

/////////////////////////////////////////////////////////////////////////////
// Shapes

int WINAPI QS_FillRect(HDC dc, const RECT *rect, HBRUSH brush)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	const Brush info = BrushOf(*d, brush);
	if(info.empty)
		return TRUE;
	if(d->Drawable())
		Paint(*d, Q(*rect).translated(d->Shift()), info);
	return TRUE;
}

int WINAPI QS_FrameRect(HDC dc, const RECT *rect, HBRUSH brush)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	const Brush info = BrushOf(*d, brush);
	const QRect r = Q(*rect).translated(d->Shift());
	if(r.isEmpty() || !d->Drawable())
		return FALSE;
	Paint(*d, QRect(r.left(), r.top(), r.width(), 1), info);
	Paint(*d, QRect(r.left(), r.bottom(), r.width(), 1), info);
	Paint(*d, QRect(r.left(), r.top(), 1, r.height()), info);
	Paint(*d, QRect(r.right(), r.top(), 1, r.height()), info);
	return TRUE;
}

BOOL WINAPI QS_InvertRect(HDC dc, const RECT *rect)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!d->Drawable())
		return FALSE;
	Change(*d, Q(*rect).translated(d->Shift()), [](quint32 point, int, int) { return ~point; });
	return TRUE;
}

BOOL WINAPI QS_DrawFocusRect(HDC dc, const RECT *rect)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!d->Drawable())
		return FALSE;
	const QRect r = Q(*rect).translated(d->Shift());
	const auto dots = [](quint32 point, int x, int y) { return (x + y) & 1 ? point : ~point; };
	if(r.isEmpty())
		return TRUE;
	Change(*d, QRect(r.left(), r.top(), r.width(), 1), dots);
	if(r.height() > 1)
		Change(*d, QRect(r.left(), r.bottom(), r.width(), 1), dots);
	Change(*d, QRect(r.left(), r.top() + 1, 1, r.height() - 2), dots);
	if(r.width() > 1)
		Change(*d, QRect(r.right(), r.top() + 1, 1, r.height() - 2), dots);
	return TRUE;
}

BOOL WINAPI QS_DrawEdge(HDC dc, LPRECT rect, UINT edge, UINT flags)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!d->Drawable())
		return FALSE;
	const bool flat = (flags & (BF_FLAT | BF_MONO)) != 0;
	static constexpr struct { UINT kind; int light, shade; } layers[] = {
		{BDR_RAISEDOUTER, COLOR_3DLIGHT, COLOR_3DDKSHADOW}, {BDR_SUNKENOUTER, COLOR_3DSHADOW, COLOR_3DHIGHLIGHT},
		{BDR_RAISEDINNER, COLOR_3DHIGHLIGHT, COLOR_3DSHADOW}, {BDR_SUNKENINNER, COLOR_3DDKSHADOW, COLOR_3DLIGHT}};
	QRect r = Q(*rect).translated(d->Shift());
	for(const auto &layer : layers)
	{
		if(!(edge & layer.kind) || r.isEmpty())
			continue;
		const COLORREF light = qsGetSysColor(flat ? COLOR_3DSHADOW : layer.light), shade = qsGetSysColor(flat ? COLOR_3DSHADOW : layer.shade);
		if(flags & BF_LEFT)
			Fill(*d, QRect(r.left(), r.top(), 1, r.height()), light);
		if(flags & BF_TOP)
			Fill(*d, QRect(r.left(), r.top(), r.width(), 1), light);
		if(flags & BF_RIGHT)
			Fill(*d, QRect(r.right(), r.top(), 1, r.height()), shade);
		if(flags & BF_BOTTOM)
			Fill(*d, QRect(r.left(), r.bottom(), r.width(), 1), shade);
		r.adjust(flags & BF_LEFT ? 1 : 0, flags & BF_TOP ? 1 : 0, flags & BF_RIGHT ? -1 : 0, flags & BF_BOTTOM ? -1 : 0);
	}
	if(flags & BF_MIDDLE)
		Fill(*d, r, qsGetSysColor(COLOR_BTNFACE));
	if(flags & BF_ADJUST)
		*rect = R(r.translated(-d->Shift()));
	return TRUE;
}

BOOL WINAPI QS_DrawFrameControl(HDC dc, LPRECT rect, UINT type, UINT state)
{
	DrawContext *d = ContextOf(dc);
	if(!d || !d->Drawable())
		return FALSE;
	const QRect place = Q(*rect).translated(d->Shift());
	const bool enabled = !(state & DFCS_INACTIVE), pressed = (state & DFCS_PUSHED) != 0, hot = (state & DFCS_HOT) != 0;
	const UINT kind = state & 0xFF;
	QPainter &p = d->Painter();
	p.save();
	if(type == DFC_BUTTON && !(kind & DFCS_BUTTONPUSH))
	{
		PaintCheckMark(p, place, !(state & DFCS_CHECKED) ? BST_UNCHECKED : kind & DFCS_BUTTON3STATE ? BST_INDETERMINATE : BST_CHECKED, (kind & DFCS_BUTTONRADIO) != 0, enabled, pressed || hot);
	} else
	{
		PaintButtonFace(p, place, enabled, hot, pressed, false);
		if(type == DFC_SCROLL)
			PaintChevron(p, place, kind == DFCS_SCROLLUP ? 1 : kind == DFCS_SCROLLLEFT ? 2 : kind == DFCS_SCROLLRIGHT ? 3 : 0, enabled ? Colors().arrow : Colors().arrowOff);
	}
	p.restore();
	d->Touch(place);
	return TRUE;
}

BOOL WINAPI QS_GradientFill(HDC dc, PTRIVERTEX vertices, ULONG vertexCount, PVOID mesh, ULONG meshCount, ULONG mode)
{
	DrawContext *d = ContextOf(dc);
	if(!d || mode == GRADIENT_FILL_TRIANGLE)
		return FALSE;
	const auto *parts = static_cast<const GRADIENT_RECT *>(mesh);
	for(ULONG i = 0; i < meshCount; i++)
	{
		if(parts[i].UpperLeft >= vertexCount || parts[i].LowerRight >= vertexCount)
			return FALSE;
		const TRIVERTEX &a = vertices[parts[i].UpperLeft], &b = vertices[parts[i].LowerRight];
		const QRect place = Sorted(a.x, a.y, b.x, b.y).translated(d->Shift());
		const bool down = mode == GRADIENT_FILL_RECT_V;
		const int length = std::max(1, down ? place.height() : place.width());
		Change(*d, place, [&](quint32, int x, int y)
		{
			const int at = down ? y - place.top() : x - place.left();
			const auto part = [&](COLOR16 from, COLOR16 to) { return (from + (static_cast<int>(to) - from) * at / length) >> 8; };
			return qRgb(part(a.Red, b.Red), part(a.Green, b.Green), part(a.Blue, b.Blue));
		});
	}
	return TRUE;
}

BOOL WINAPI QS_MoveToEx(HDC dc, int x, int y, LPPOINT old)
{
	DrawContext *d = ContextOf(dc);
	return d ? MoveOrigin(d->s.pos, x, y, old) : 0;
}

BOOL WINAPI QS_LineTo(HDC dc, int x, int y)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	const POINT points[]{{d->s.pos.x(), d->s.pos.y()}, {x, y}};
	if(d->Drawable())
		Lines(*d, points, 2, false);
	d->s.pos = QPoint(x, y);
	return TRUE;
}

BOOL WINAPI QS_Polyline(HDC dc, const POINT *points, int count)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(d->Drawable())
		Lines(*d, points, count, false);
	return TRUE;
}

void WINAPI QS_DrawWave(HDC dc, int x, const float *edges, int columns, float thickness, COLORREF color)
{
	DrawContext *d = ContextOf(dc);
	if(!d || !d->Drawable() || columns <= 0)
		return;
	if(color == CLR_DEFAULT)
		color = PenOf(*d).color;
	// Соседние столбцы, которые не касаются друг друга, встречаются посередине
	std::vector<float> joined(edges, edges + columns * 2);
	float low = edges[0], high = edges[1];
	for(int i = 0; i < columns; i++)
	{
		if(i + 1 < columns)
		{
			const float *a = edges + i * 2, *b = a + 2;
			if(a[1] < b[0])
			{
				const float half = (a[1] + b[0]) / 2;
				joined[i * 2 + 1] = std::max(joined[i * 2 + 1], half);
				joined[i * 2 + 2] = std::min(joined[i * 2 + 2], half);
			} else if(b[1] < a[0])
			{
				const float half = (b[1] + a[0]) / 2;
				joined[i * 2] = std::min(joined[i * 2], half);
				joined[i * 2 + 3] = std::max(joined[i * 2 + 3], half);
			}
		}
		low = std::min(low, edges[i * 2]);
		high = std::max(high, edges[i * 2 + 1]);
	}
	const QPoint shift = d->Shift();
	const float half = thickness / 2;
	const quint32 point = Point(color);
	const auto mix = [point](quint32 back, float part)
	{
		const quint32 k = static_cast<quint32>(part * 256.0f + 0.5f), n = 256 - k;
		return 0xFF000000u | ((((back & 0xFF00FF) * n + (point & 0xFF00FF) * k) >> 8) & 0xFF00FF) | ((((back & 0xFF00) * n + (point & 0xFF00) * k) >> 8) & 0xFF00);
	};
	const QRect place(QPoint(x, static_cast<int>(std::floor(low - half))), QPoint(x + columns - 1, static_cast<int>(std::ceil(high + half))));
	EachPart(*d, place.translated(shift), [&](const QRect &rect)
	{
		const float first = static_cast<float>(rect.top()), end = static_cast<float>(rect.bottom() + 1);
		for(int k = rect.left(); k <= rect.right(); k++)
		{
			const int i = k - shift.x() - x;
			const float top = std::max(first, joined[i * 2] - half + shift.y()), bottom = std::min(end, joined[i * 2 + 1] + half + shift.y());
			if(top >= bottom)
				continue;
			for(int y = static_cast<int>(top); y < bottom; y++)
			{
				const float part = std::min(bottom, y + 1.0f) - std::max(top, static_cast<float>(y));
				quint32 &to = d->Line(y)[k];
				to = part >= 0.998f ? point : mix(to, part);
			}
		}
	});
}

void WINAPI QS_DrawCurve(HDC dc, const float *points, int count, float thickness, COLORREF color)
{
	DrawContext *d = ContextOf(dc);
	if(!d || !d->Drawable() || count < 2)
		return;
	QPolygonF line;
	line.reserve(count);
	for(int i = 0; i < count; i++)
		line << QPointF(points[i * 2], points[i * 2 + 1]);
	QPen pen(ColorOf(color), thickness);
	pen.setJoinStyle(Qt::RoundJoin);
	WithQt(*d, true, [&](QPainter &p) { p.setPen(pen); p.setBrush(Qt::NoBrush); p.drawPolyline(line); });
}

namespace
{

// Фигуры одной строки значка; сетка 16 на 16
QPainterPath IconShapes(const QByteArray &text)
{
	QPainterPath path;
	path.setFillRule(Qt::WindingFill);
	if(text.startsWith('T'))
	{
		const auto part = text.split(' ');
		QFont font(QStringLiteral("Segoe UI"));
		font.setWeight(QFont::DemiBold);
		font.setHintingPreference(QFont::PreferNoHinting);
		font.setPixelSize(100);
		const QFontMetricsF metrics(font);
		const QString label = QString::fromLatin1(part[1]);
		QPainterPath letters;
		letters.addText(-metrics.horizontalAdvance(label) / 2, (metrics.ascent() - metrics.descent()) / 2, font, label);
		const double size = part[4].toDouble() / 100;
		return QTransform(size, 0, 0, size, part[2].toDouble(), part[3].toDouble()).map(letters);
	}
	const char *at = text.constData(), *const end = at + text.size();
	while(at < end)
	{
		const char op = *at++;
		double v[5] = {};
		for(int n = 0; at < end && !(*at >= 'A' && *at <= 'Z');)
		{
			if(*at == ' ')
			{
				at++;
				continue;
			}
			const char *const from = at;
			while(at < end && *at != ' ' && !(*at >= 'A' && *at <= 'Z'))
				at++;
			if(n < 5)
				v[n++] = QByteArray(from, at - from).toDouble();
		}
		const QPointF now = path.currentPosition();
		switch(op)
		{
		case 'M': path.moveTo(v[0], v[1]); break;
		case 'L': path.lineTo(v[0], v[1]); break;
		case 'H': path.lineTo(v[0], now.y()); break;
		case 'V': path.lineTo(now.x(), v[0]); break;
		case 'Q': path.quadTo(v[0], v[1], v[2], v[3]); break;
		case 'Z': path.closeSubpath(); break;
		case 'O': path.addEllipse(QPointF(v[0], v[1]), v[2], v[2]); break;
		case 'R': path.addRoundedRect(QRectF(v[0], v[1], v[2], v[3]), v[4], v[4]); break;
		}
	}
	return path;
}

QColor IconColor(char name, bool dark)
{
	switch(name)
	{
	case 'm': return dark ? QColor(118, 124, 134) : QColor(150, 155, 164);
	case 'b': return dark ? QColor(92, 170, 255) : QColor(28, 108, 208);
	case 'r': return dark ? QColor(255, 104, 104) : QColor(208, 52, 52);
	case 'g': return dark ? QColor(88, 206, 132) : QColor(28, 150, 80);
	case 'y': return dark ? QColor(238, 182, 76) : QColor(190, 124, 14);
	}
	return dark ? QColor(205, 209, 216) : QColor(58, 65, 76);
}

}  // namespace

void WINAPI QS_DrawIcons(DWORD *pixels, int cx, int cy, const char *const *icons, int count, BOOL dark)
{
	QImage strip(cx * count, cy, QImage::Format_ARGB32_Premultiplied);
	strip.fill(Qt::transparent);
	QPainter p(&strip);
	p.setRenderHint(QPainter::Antialiasing);
	// Высокие кнопки (20 на 18) держат те же 16 точек посередине
	const double scale = cy >= cx ? cx / 16.0 : cx / 20.0;
	for(int i = 0; i < count; i++)
	{
		p.setClipRect(i * cx, 0, cx, cy);
		for(const QByteArray &line : QByteArray(icons[i]).split('\n'))
		{
			const char mode = line[1];
			p.setTransform(QTransform(scale, 0, 0, scale, i * cx + (cx - 16 * scale) / 2, (cy - 16 * scale) / 2));
			p.setCompositionMode(line[0] == 'x' ? QPainter::CompositionMode_DestinationOut : QPainter::CompositionMode_SourceOver);
			QColor color = IconColor(line[0], dark != FALSE);
			const QPainterPath path = IconShapes(line.mid(3));
			if(mode == 's' || mode == 't')
			{
				p.strokePath(path, QPen(color, mode == 's' ? 1.3 : 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
				continue;
			}
			if(mode == 'w')
				color.setAlphaF(0.3f);
			p.fillPath(path, color);
		}
		p.resetTransform();
	}
	p.end();
	strip.convertTo(QImage::Format_ARGB32);
	for(int y = 0; y < cy; y++)
		std::memcpy(pixels + y * strip.width(), strip.constScanLine(y), strip.width() * sizeof(DWORD));
}

BOOL WINAPI QS_PolyPolyline(HDC dc, const POINT *points, const DWORD *counts, DWORD count)
{
	for(DWORD i = 0; i < count; points += counts[i++])
		QS_Polyline(dc, points, static_cast<int>(counts[i]));
	return TRUE;
}

// Кривая тем же пером, что и ломаная
static void Curve(DrawContext &d, const QPainterPath &path)
{
	std::vector<POINT> points;
	for(const QPolygonF &part : path.toSubpathPolygons())
	{
		points.clear();
		for(const QPointF &point : part)
			points.push_back({qRound(point.x()), qRound(point.y())});
		Lines(d, points.data(), static_cast<int>(points.size()), false);
	}
}

BOOL WINAPI QS_PolyBezier(HDC dc, const POINT *points, DWORD count)
{
	DrawContext *d = ContextOf(dc);
	if(!d || !d->Drawable() || count < 4)
		return FALSE;
	QPainterPath path(QPointF(points[0].x, points[0].y));
	for(DWORD i = 1; i + 2 < count; i += 3)
		path.cubicTo(points[i].x, points[i].y, points[i + 1].x, points[i + 1].y, points[i + 2].x, points[i + 2].y);
	Curve(*d, path);
	return TRUE;
}

BOOL WINAPI QS_PolyPolygon(HDC dc, const POINT *points, const INT *counts, int count)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	const Brush brush = BrushOf(*d, d->s.brush);
	if(!d->Drawable())
		return FALSE;
	if(!brush.empty)
	{
		QPainterPath path;
		path.setFillRule(d->s.polyFill == WINDING ? Qt::WindingFill : Qt::OddEvenFill);
		const POINT *at = points;
		for(int i = 0; i < count; at += counts[i++])
		{
			QPolygonF part;
			for(int k = 0; k < counts[i]; k++)
				part << QPointF(at[k].x, at[k].y);
			path.addPolygon(part);
			path.closeSubpath();
		}
		WithQt(*d, false, [&](QPainter &p) { p.fillPath(path, Tiled(brush)); });
	}
	for(int i = 0; i < count; points += counts[i++])
		Lines(*d, points, counts[i], true);
	return TRUE;
}

BOOL WINAPI QS_Polygon(HDC dc, const POINT *points, int count) { return QS_PolyPolygon(dc, points, &count, 1); }

BOOL WINAPI QS_Rectangle(HDC dc, int x1, int y1, int x2, int y2)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	const Pen pen = PenOf(*d);
	const Brush brush = BrushOf(*d, d->s.brush);
	if(!d->Drawable())
		return FALSE;
	QRect r = Sorted(x1, y1, x2, y2).translated(d->Shift());
	if(pen.empty)
		r.adjust(0, 0, -1, -1);
	if(r.isEmpty())
		return TRUE;
	if(!pen.empty && (pen.width > 1 || (pen.style != PS_SOLID && pen.style != PS_INSIDEFRAME) || d->s.rop != R2_COPYPEN))
	{
		// Толстая линия идёт серединой по краю, а у PS_INSIDEFRAME — внутри него
		const int inset = pen.style == PS_INSIDEFRAME ? pen.width / 2 : 0;
		Paint(*d, r.adjusted(1, 1, -1, -1), brush, d->s.rop);
		r = r.translated(-d->Shift()).adjusted(inset, inset, -inset, -inset);
		const POINT corners[]{{r.left(), r.top()}, {r.right(), r.top()}, {r.right(), r.bottom()}, {r.left(), r.bottom()}};
		Lines(*d, corners, 4, true);
		return TRUE;
	}
	Paint(*d, r, brush, d->s.rop);
	if(!pen.empty)
	{
		Fill(*d, QRect(r.left(), r.top(), r.width(), 1), pen.color);
		Fill(*d, QRect(r.left(), r.bottom(), r.width(), 1), pen.color);
		Fill(*d, QRect(r.left(), r.top(), 1, r.height()), pen.color);
		Fill(*d, QRect(r.right(), r.top(), 1, r.height()), pen.color);
	}
	return TRUE;
}

BOOL WINAPI QS_RoundRect(HDC dc, int x1, int y1, int x2, int y2, int width, int height)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!d->Drawable())
		return FALSE;
	Shape(*d, Sorted(x1, y1, x2, y2), width / 2.0, height / 2.0);
	return TRUE;
}

BOOL WINAPI QS_Ellipse(HDC dc, int x1, int y1, int x2, int y2)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!d->Drawable())
		return FALSE;
	Shape(*d, Sorted(x1, y1, x2, y2), -1, -1);
	return TRUE;
}

BOOL WINAPI QS_Arc(HDC dc, int x1, int y1, int x2, int y2, int x3, int y3, int x4, int y4)
{
	DrawContext *d = ContextOf(dc);
	if(!d || !d->Drawable())
		return FALSE;
	const QRectF box(Sorted(x1, y1, x2 - 1, y2 - 1));
	const auto angle = [&](int x, int y) { return qRadiansToDegrees(std::atan2((box.center().y() - y) * box.width(), (x - box.center().x()) * box.height())); };
	const double from = angle(x3, y3);
	double sweep = angle(x4, y4) - from;
	if(sweep <= 0)
		sweep += 360;   // против часовой стрелки
	QPainterPath path;
	path.arcMoveTo(box, from);
	path.arcTo(box, from, sweep);
	Curve(*d, path);
	return TRUE;
}

COLORREF WINAPI QS_GetPixel(HDC dc, int x, int y)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!d->Drawable())
		return CLR_INVALID;
	const QPoint at = QPoint(x, y) + d->Shift();
	return d->Clip().contains(at) ? ColorAt(d->Line(at.y())[at.x()]) : CLR_INVALID;
}

COLORREF WINAPI QS_SetPixel(HDC dc, int x, int y, COLORREF color)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!d->Drawable())
		return CLR_INVALID;
	Fill(*d, QRect(QPoint(x, y) + d->Shift(), QSize(1, 1)), color);
	return color;
}

BOOL WINAPI QS_SetPixelV(HDC dc, int x, int y, COLORREF color) { return QS_SetPixel(dc, x, y, color) != CLR_INVALID; }

/////////////////////////////////////////////////////////////////////////////
// Pictures

BOOL WINAPI QS_PatBlt(HDC dc, int x, int y, int width, int height, DWORD rop)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!d->Drawable())
		return FALSE;
	const Brush brush = BrushOf(*d, d->s.brush);
	const QRect place = Sorted(x, y, x + width, y + height).translated(d->Shift());
	if(rop == PATCOPY)
		Paint(*d, place, brush);
	else if(rop == BLACKNESS || rop == WHITENESS)
		Fill(*d, place, rop == BLACKNESS ? 0 : RGB(255, 255, 255));
	else
		Change(*d, place, [&](quint32 old, int px, int py)
		{
			quint32 point = 0;
			brush.At(px, py, point);
			return Combined(rop, point, 0, old);
		});
	return TRUE;
}

// Часть чужой картинки в другом размере. Точки сглаживаются, только если об этом просили (HALFTONE)
static QImage Resized(const DrawContext &from, const QRect &part, QSize size, bool smooth, bool flipX, bool flipY)
{
	QImage taken(part.size(), QImage::Format_ARGB32);
	taken.fill(0);
	const QRect have = part & from.Area();
	for(int y = have.top(); y <= have.bottom(); y++)
		std::copy_n(from.Line(y) + have.left(), have.width(), reinterpret_cast<quint32 *>(taken.scanLine(y - part.top())) + have.left() - part.left());
	if(flipX || flipY)
		taken = taken.flipped((flipX ? Qt::Horizontal : Qt::Orientations()) | (flipY ? Qt::Vertical : Qt::Orientations()));
	if(smooth)
		return taken.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
	QImage result(size, QImage::Format_ARGB32);
	for(int y = 0; y < size.height(); y++)
	{
		const auto *line = reinterpret_cast<const quint32 *>(taken.constScanLine(static_cast<int>((y * 2 + 1ll) * part.height() / (size.height() * 2ll))));
		auto *to = reinterpret_cast<quint32 *>(result.scanLine(y));
		for(int x = 0; x < size.width(); x++)
			to[x] = line[(x * 2 + 1ll) * part.width() / (size.width() * 2ll)];
	}
	return result;
}

// Копирование с изменением размера: сначала картинка нужного размера, потом обычное копирование
template<typename F>
static BOOL Stretched(const DrawContext &d, int x, int y, int width, int height, const DrawContext &from, int sx, int sy, int swidth, int sheight, const F &copy)
{
	const QRect part = Sorted(sx, sy, sx + swidth, sy + sheight).translated(from.Shift()), place = Sorted(x, y, x + width, y + height);
	if(part.isEmpty() || place.isEmpty() || !from.Drawable())
		return FALSE;
	QImage image = Resized(from, part, place.size(), d.s.stretch == HALFTONE, (width < 0) != (swidth < 0), (height < 0) != (sheight < 0));
	DrawContext temporary;
	temporary.SetPicture(image.bits(), image.bytesPerLine(), image.size());
	return copy(place, temporary.handle);
}

// Место назначения по точкам, для которых в источнике есть картинка
static QRect Covered(const DrawContext &from, const QRect &place, QPoint delta) { return place & from.Area().translated(-delta); }

BOOL WINAPI QS_BitBlt(HDC dc, int x, int y, int width, int height, HDC source, int sx, int sy, DWORD rop)
{
	DrawContext *d = ContextOf(dc), *from = ContextOf(source);
	if(!source)
		return QS_PatBlt(dc, x, y, width, height, rop);
	if(!d || !from || !d->Drawable() || !from->Drawable())
		return FALSE;
	if(width < 0 || height < 0)
		return Stretched(*d, x, y, width, height, *from, sx, sy, width, height, [&](const QRect &at, HDC taken) { return QS_BitBlt(dc, at.x(), at.y(), at.width(), at.height(), taken, 0, 0, rop); });
	const QRect place = QRect(x, y, width, height).translated(d->Shift());
	const QPoint delta = QPoint(sx, sy) + from->Shift() - place.topLeft();
	const bool same = d == from;
	const Brush brush = rop == SRCCOPY ? Brush() : BrushOf(*d, d->s.brush);
	if(same && d->Clip().rectCount() > 1)
	{
		// Куски могли бы затереть друг другу источник
		const QRect all = Covered(*from, place & d->Clip().boundingRect(), delta);
		QImage copy(std::max(1, all.width()), std::max(1, all.height()), QImage::Format_RGB32);
		for(int row = 0; row < all.height(); row++)
			std::copy_n(from->Line(all.top() + row + delta.y()) + all.left() + delta.x(), all.width(), reinterpret_cast<quint32 *>(copy.scanLine(row)));
		EachPart(*d, all, [&](const QRect &rect)
		{
			for(int row = rect.top(); row <= rect.bottom(); row++)
				std::copy_n(reinterpret_cast<const quint32 *>(copy.constScanLine(row - all.top())) + rect.left() - all.left(), rect.width(), d->Line(row) + rect.left());
		});
		return TRUE;
	}
	if(d->tiles && !same && rop == SRCCOPY)
	{
		EachPart(*d, Covered(*from, place, delta), [&](const QRect &rect)
		{
			for(int row = rect.top(); row <= rect.bottom(); row++)
				d->tiles->Copy(d->Line(row) + rect.left(), from->Line(row + delta.y()) + rect.left() + delta.x(), rect.left(), rect.width(), row);
		}, true);
		return TRUE;
	}
	EachPart(*d, Covered(*from, place, delta), [&](const QRect &rect)
	{
		const bool up = same && delta.y() < 0;
		for(int i = 0; i < rect.height(); i++)
		{
			const int row = up ? rect.bottom() - i : rect.top() + i;
			quint32 *to = d->Line(row) + rect.left();
			const quint32 *line = from->Line(row + delta.y()) + rect.left() + delta.x();
			const int count = rect.width();
			switch(rop)
			{
			case SRCCOPY: std::memmove(to, line, count * sizeof(quint32)); break;
			case SRCAND: for(int k = 0; k < count; k++) to[k] = (to[k] & line[k]) | 0xFF000000u; break;
			case SRCPAINT: for(int k = 0; k < count; k++) to[k] = to[k] | line[k] | 0xFF000000u; break;
			case SRCINVERT: for(int k = 0; k < count; k++) to[k] = (to[k] ^ line[k]) | 0xFF000000u; break;
			case NOTSRCCOPY: for(int k = 0; k < count; k++) to[k] = ~line[k] | 0xFF000000u; break;
			default:
				for(int k = 0; k < count; k++)
				{
					quint32 point = 0;
					brush.At(rect.left() + k, row, point);
					to[k] = Combined(rop, point, line[k], to[k]) | 0xFF000000u;
				}

			}
		}
	});
	return TRUE;
}

BOOL WINAPI QS_StretchBlt(HDC dc, int x, int y, int width, int height, HDC source, int sx, int sy, int swidth, int sheight, DWORD rop)
{
	if(width == swidth && height == sheight && width >= 0 && height >= 0)
		return QS_BitBlt(dc, x, y, width, height, source, sx, sy, rop);
	DrawContext *d = ContextOf(dc), *from = ContextOf(source);
	return d && from && Stretched(*d, x, y, width, height, *from, sx, sy, swidth, sheight, [&](const QRect &at, HDC taken) { return QS_BitBlt(dc, at.x(), at.y(), at.width(), at.height(), taken, 0, 0, rop); });
}

BOOL WINAPI QS_TransparentBlt(HDC dc, int x, int y, int width, int height, HDC source, int sx, int sy, int swidth, int sheight, UINT color)
{
	DrawContext *d = ContextOf(dc), *from = ContextOf(source);
	if(!d || !from || !d->Drawable() || !from->Drawable())
		return FALSE;
	if(width != swidth || height != sheight)
		return Stretched(*d, x, y, width, height, *from, sx, sy, swidth, sheight, [&](const QRect &at, HDC taken) { return QS_TransparentBlt(dc, at.x(), at.y(), at.width(), at.height(), taken, 0, 0, at.width(), at.height(), color); });
	const QRect place = QRect(x, y, width, height).translated(d->Shift());
	const QPoint delta = QPoint(sx, sy) + from->Shift() - place.topLeft();
	const quint32 skip = Point(color);
	EachPart(*d, Covered(*from, place, delta), [&](const QRect &rect)
	{
		for(int row = rect.top(); row <= rect.bottom(); row++)
		{
			quint32 *to = d->Line(row);
			const quint32 *line = from->Line(row + delta.y()) + delta.x();
			for(int k = rect.left(); k <= rect.right(); k++)
			{
				if((line[k] | 0xFF000000u) != skip)
					to[k] = line[k] | 0xFF000000u;
			}
		}
	});
	return TRUE;
}

// Строка поверх строки с одной прозрачностью на всё: (сверху * part + снизу * (255 - part)) / 255 с округлением.
// Сверху — либо строка, либо одна точка на всю длину.
static void BlendLine(quint32 *to, const quint32 *line, quint32 point, int count, uint part)
{
	const uint rest = 255 - part;
	int k = 0;
#if defined(_M_X64) || defined(__SSE2__)
	const __m128i zero = _mm_setzero_si128(), above = _mm_set1_epi16(static_cast<short>(part)), below = _mm_set1_epi16(static_cast<short>(rest));
	const __m128i half = _mm_set1_epi16(127), one = _mm_set1_epi16(1), opaque = _mm_set1_epi32(static_cast<int>(0xFF000000u)), same = _mm_set1_epi32(static_cast<int>(point));
	const auto mix = [&](__m128i a, __m128i b)
	{
		const __m128i sum = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(a, above), _mm_mullo_epi16(b, below)), half);
		return _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(sum, one), _mm_srli_epi16(sum, 8)), 8);  // ровно sum / 255
	};
	for(; k + 4 <= count; k += 4)
	{
		const __m128i a = line ? _mm_loadu_si128(reinterpret_cast<const __m128i *>(line + k)) : same, b = _mm_loadu_si128(reinterpret_cast<const __m128i *>(to + k));
		const __m128i mixed = _mm_packus_epi16(mix(_mm_unpacklo_epi8(a, zero), _mm_unpacklo_epi8(b, zero)), mix(_mm_unpackhi_epi8(a, zero), _mm_unpackhi_epi8(b, zero)));
		_mm_storeu_si128(reinterpret_cast<__m128i *>(to + k), _mm_or_si128(mixed, opaque));
	}
#endif
	for(; k < count; k++)
	{
		const quint32 over = line ? line[k] : point;
		const auto mix = [&](int shift) { return ((((over >> shift) & 0xFF) * part + ((to[k] >> shift) & 0xFF) * rest + 127) / 255) << shift; };
		to[k] = 0xFF000000u | mix(16) | mix(8) | mix(0);
	}
}

BOOL WINAPI QS_AlphaBlend(HDC dc, int x, int y, int width, int height, HDC source, int sx, int sy, int swidth, int sheight, BLENDFUNCTION blend)
{
	DrawContext *d = ContextOf(dc), *from = ContextOf(source);
	if(!d || !from || !d->Drawable() || !from->Drawable())
		return FALSE;
	const bool plain = (blend.AlphaFormat & AC_SRC_ALPHA) == 0;
	// Одна точка на весь прямоугольник — ровное затемнение: растягивать её в картинку незачем
	if(const QPoint dot = QPoint(sx, sy) + from->Shift(); plain && swidth == 1 && sheight == 1 && width > 0 && height > 0 && from->Area().contains(dot))
	{
		const quint32 point = from->Line(dot.y())[dot.x()];
		EachPart(*d, QRect(x, y, width, height).translated(d->Shift()), [&](const QRect &rect)
		{
			for(int row = rect.top(); row <= rect.bottom(); row++)
				BlendLine(d->Line(row) + rect.left(), nullptr, point, rect.width(), blend.SourceConstantAlpha);
		});
		return TRUE;
	}
	if(width != swidth || height != sheight)
		return Stretched(*d, x, y, width, height, *from, sx, sy, swidth, sheight, [&](const QRect &at, HDC taken) { return QS_AlphaBlend(dc, at.x(), at.y(), at.width(), at.height(), taken, 0, 0, at.width(), at.height(), blend); });
	const QRect place = QRect(x, y, width, height).translated(d->Shift());
	const QPoint delta = QPoint(sx, sy) + from->Shift() - place.topLeft();
	EachPart(*d, Covered(*from, place, delta), [&](const QRect &rect)
	{
		for(int row = rect.top(); row <= rect.bottom(); row++)
		{
			quint32 *to = d->Line(row);
			const quint32 *line = from->Line(row + delta.y()) + delta.x();
			if(plain && d != from)
			{
				BlendLine(to + rect.left(), line + rect.left(), 0, rect.width(), blend.SourceConstantAlpha);
				continue;
			}
			for(int k = rect.left(); k <= rect.right(); k++)
			{
				const quint32 point = line[k];
				const uint rest = 255 - (plain ? 255 : qAlpha(point)) * blend.SourceConstantAlpha / 255;
				const auto mix = [&](int shift) { return std::min<uint>(255, (((point >> shift) & 0xFF) * blend.SourceConstantAlpha + ((to[k] >> shift) & 0xFF) * rest + 127) / 255) << shift; };
				to[k] = 0xFF000000u | mix(16) | mix(8) | mix(0);
			}
		}
	});
	return TRUE;
}

int WINAPI QS_SetDIBitsToDevice(HDC dc, int x, int y, DWORD width, DWORD height, int sx, int sy, UINT start, UINT lines, const void *bits, const BITMAPINFO *info, UINT)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	const BITMAPINFOHEADER &head = info->bmiHeader;
	const int depth = head.biBitCount;
	if(!d->Drawable())
		return 0;
	if(head.biCompression != BI_RGB || (depth != 4 && depth != 8 && depth != 32) || start)
	{
		QImage image = ReadPicture(info, bits, start, lines);
		DrawContext temporary;
		temporary.SetPicture(image.bits(), image.bytesPerLine(), image.size());
		const int row = head.biHeight > 0 ? image.height() + static_cast<int>(start) - sy - static_cast<int>(height) : sy - static_cast<int>(start);
		return !image.isNull() && QS_BitBlt(dc, x, y, static_cast<int>(width), static_cast<int>(height), temporary.handle, sx, row, SRCCOPY) ? image.height() : 0;
	}
	std::array<quint32, 256> palette{};
	if(depth <= 8)
	{
		const auto *colors = reinterpret_cast<const quint32 *>(reinterpret_cast<const BYTE *>(info) + head.biSize);
		const size_t count = std::min<size_t>(size_t(1) << depth, head.biClrUsed ? head.biClrUsed : 256);
		for(size_t i = 0; i < count; i++)
			palette[i] = colors[i] | 0xFF000000u;
	}
	const int high = std::abs(head.biHeight);
	const qsizetype stride = ((qsizetype(head.biWidth) * depth + 31) / 32) * 4;
	const auto *data = static_cast<const BYTE *>(bits);
	// Начало части считается от нижнего края картинки, а у картинки сверху вниз — от верхнего
	const int top = head.biHeight > 0 ? high - sy - static_cast<int>(height) : sy;
	const QRect place = QRect(x, y, static_cast<int>(width), static_cast<int>(height)).translated(d->Shift());
	const QPoint delta = QPoint(sx, top) - place.topLeft();
	EachPart(*d, place & QRect(0, 0, head.biWidth, high).translated(-delta), [&](const QRect &rect)
	{
		for(int row = rect.top(); row <= rect.bottom(); row++)
		{
			const int at = row + delta.y();
			const BYTE *line = data + stride * (head.biHeight > 0 ? high - 1 - at : at);
			quint32 *to = d->Line(row) + rect.left();
			const int from = rect.left() + delta.x(), count = rect.width();
			if(d->tiles)
			{
				if(depth == 8)
					d->tiles->Put(to, rect.left(), count, row, [&](int k) { return palette[line[from + k]]; });
				else if(depth == 4)
					d->tiles->Put(to, rect.left(), count, row, [&](int k) { return palette[(line[(from + k) / 2] >> ((from + k) & 1 ? 0 : 4)) & 15]; });
				else
					d->tiles->Put(to, rect.left(), count, row, [&](int k) { return reinterpret_cast<const quint32 *>(line)[from + k] | 0xFF000000u; });
			} else if(depth == 8)
			{
				for(int k = 0; k < count; k++)
					to[k] = palette[line[from + k]];
			} else if(depth == 4)
			{
				for(int k = 0; k < count; k++)
					to[k] = palette[(line[(from + k) / 2] >> ((from + k) & 1 ? 0 : 4)) & 15];
			} else
			{
				for(int k = 0; k < count; k++)
					to[k] = reinterpret_cast<const quint32 *>(line)[from + k] | 0xFF000000u;
			}
		}
	}, d->tiles != nullptr);
	return static_cast<int>(lines);
}

int WINAPI QS_StretchDIBits(HDC dc, int x, int y, int width, int height, int sx, int sy, int swidth, int sheight, const void *bits, const BITMAPINFO *info, UINT, DWORD rop)
{
	DrawContext *d = ContextOf(dc);
	const int high = std::abs(info->bmiHeader.biHeight);
	QImage image = d ? ReadPicture(info, bits, 0, high) : QImage();
	if(image.isNull())
		return 0;
	DrawContext temporary;
	temporary.SetPicture(image.bits(), image.bytesPerLine(), image.size());
	const int top = info->bmiHeader.biHeight > 0 ? high - sy - sheight : sy;
	return QS_StretchBlt(dc, x, y, width, height, temporary.handle, sx, top, swidth, sheight, rop) ? high : 0;
}

static void PutIcon(DrawContext &d, const QImage &image, const QRect &place)
{
	if(image.isNull())
		return;
	QPainter &p = d.Painter();
	p.setRenderHint(QPainter::SmoothPixmapTransform, image.size() != place.size());
	p.drawImage(place, image);
	d.Touch(place);
}

BOOL WINAPI QS_DrawIconEx(HDC dc, int x, int y, HICON icon, int width, int height, UINT, HBRUSH, UINT)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	const QImage image = ImageOf(icon);
	if(!d->Drawable() || image.isNull())
		return FALSE;
	PutIcon(*d, image, QRect(QPoint(x, y) + d->Shift(), QSize(width ? width : image.width(), height ? height : image.height())));
	return TRUE;
}

BOOL WINAPI QS_DrawIcon(HDC dc, int x, int y, HICON icon) { return QS_DrawIconEx(dc, x, y, icon, QS_GetSystemMetrics(SM_CXICON), QS_GetSystemMetrics(SM_CYICON), 0, nullptr, DI_NORMAL); }

BOOL WINAPI QS_ImageList_DrawEx(HIMAGELIST list, int index, HDC dc, int x, int y, int width, int height, COLORREF back, COLORREF fore, UINT style)
{
	DrawContext *d = ContextOf(dc);
	const auto *source = Get<IconListObject>(list);
	QImage image = ListImage(list, index);
	if(!d || !d->Drawable() || !source || image.isNull())
		return FALSE;
	if(back == CLR_DEFAULT)
		back = source->back;
	const QRect all(QPoint(x, y) + d->Shift(), source->size);
	const QRect place(all.topLeft(), QSize(width ? std::min(width, all.width()) : all.width(), height ? std::min(height, all.height()) : all.height()));
	if(!(style & ILD_TRANSPARENT) && back != CLR_NONE)
		Fill(*d, place, back);
	if(style & (ILD_BLEND25 | ILD_BLEND50))
	{
		// Наполовину цвет, наполовину значок; без цвета значок просвечивает
		image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		QPainter p(&image);
		p.setCompositionMode(fore == CLR_NONE ? QPainter::CompositionMode_DestinationIn : QPainter::CompositionMode_SourceAtop);
		QColor color = ColorOf(fore == CLR_DEFAULT ? qsGetSysColor(COLOR_HIGHLIGHT) : fore == CLR_NONE ? 0 : fore);
		color.setAlpha(fore != CLR_NONE && (style & ILD_BLEND25) ? 64 : 128);
		p.fillRect(image.rect(), color);
	}
	const auto put = [&](const QImage &picture)
	{
		PutIcon(*d, place == all ? picture : picture.copy(QRect(QPoint(), place.size())), place);
	};
	put(image);
	if(const UINT overlay = (style & ILD_OVERLAYMASK) >> 8; overlay && overlay < std::size(source->overlay))
	{
		if(const QImage over = ListImage(list, source->overlay[overlay]); !over.isNull())
			put(over);
	}
	return TRUE;
}

BOOL WINAPI QS_ImageList_Draw(HIMAGELIST list, int index, HDC dc, int x, int y, UINT style) { return QS_ImageList_DrawEx(list, index, dc, x, y, 0, 0, CLR_DEFAULT, CLR_DEFAULT, style); }

BOOL WINAPI QS_ImageList_DrawIndirect(IMAGELISTDRAWPARAMS *params) { return QS_ImageList_DrawEx(params->himl, params->i, params->hdcDst, params->x, params->y, params->cx, params->cy, params->rgbBk, params->rgbFg, params->fStyle); }

/////////////////////////////////////////////////////////////////////////////
// Text

int WINAPI QS_DrawText(HDC dc, LPCWSTR text, int length, LPRECT rect, UINT flags)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!text || !rect)
		return 0;
	RECT unused = *rect;
	const bool measure = !d->Drawable() && !(flags & DT_CALCRECT);
	return DrawTextIn(*d, text, length < 0 ? ::lstrlenW(text) : length, measure ? unused : *rect, measure ? flags | DT_CALCRECT : flags);
}

BOOL WINAPI QS_ExtTextOut(HDC dc, int x, int y, UINT options, const RECT *rect, LPCWSTR text, UINT length, const INT *dx)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	if(!d->Drawable())
		return FALSE;
	const QPoint shift = d->Shift();
	if((options & ETO_OPAQUE) && rect)
		Fill(*d, Sorted(rect->left, rect->top, rect->right, rect->bottom).translated(shift), d->s.back);
	if(!text || !length)
		return TRUE;
	FontFace &face = Face(*d);
	std::unique_ptr<Limit> limit;
	if((options & ETO_CLIPPED) && rect)
		limit = std::make_unique<Limit>(*d, Q(*rect).translated(shift));
	int width = 0;
	if(dx)
	{
		for(UINT i = 0; i < length; i++)
			width += dx[i];
	} else
	{
		width = TextWidth(face, text, static_cast<int>(length));
	}
	if(d->s.align & TA_UPDATECP)
	{
		x = d->s.pos.x();
		y = d->s.pos.y();
		d->s.pos.rx() += width;
	}
	const UINT across = d->s.align & TA_CENTER;
	x -= across == TA_CENTER ? width / 2 : across == TA_RIGHT ? width : 0;
	const UINT along = d->s.align & (TA_BASELINE | TA_BOTTOM);
	const int top = y - (along == TA_BASELINE ? face.ascent : along == TA_BOTTOM ? face.height : 0);
	if(d->s.backMode == OPAQUE)
		Fill(*d, QRect(x, top, width, face.height).translated(shift), d->s.back);
	x += shift.x();
	const int baseline = top + shift.y() + face.ascent;
	if(!dx)
	{
		PutText(*d, x, baseline, text, static_cast<int>(length));
		return TRUE;
	}
	for(UINT i = 0; i < length; x += dx[i++])
		PutText(*d, x, baseline, text + i, 1);
	return TRUE;
}

BOOL WINAPI QS_TextOut(HDC dc, int x, int y, LPCWSTR text, int length) { return ContextOf(dc) ? QS_ExtTextOut(dc, x, y, 0, nullptr, text, static_cast<UINT>(length), nullptr) : 0; }

BOOL WINAPI QS_GetTextExtentPoint32(HDC dc, LPCWSTR text, int length, LPSIZE size)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	FontFace &face = Face(*d);
	*size = {TextWidth(face, text, length), face.height};
	return TRUE;
}

BOOL WINAPI QS_GetTextMetrics(HDC dc, LPTEXTMETRICW metrics)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	*metrics = Face(*d).system;
	return TRUE;
}

int WINAPI QS_GetTextFace(HDC dc, int size, LPWSTR name)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	const std::wstring family = WS(Face(*d).family);
	if(name && size > 0)
		::lstrcpynW(name, family.c_str(), size);
	return static_cast<int>(name ? std::min<size_t>(family.size(), std::max(size - 1, 0)) : family.size() + 1);
}

BOOL WINAPI QS_GetCharWidth32(HDC dc, UINT first, UINT last, LPINT widths)
{
	DrawContext *d = ContextOf(dc);
	if(!d)
		return 0;
	for(UINT c = first; c <= last; c++)
		*widths++ = LetterWidth(Face(*d), static_cast<wchar_t>(c));
	return TRUE;
}

static std::wstring Wide(LPCSTR text, int length)
{
	std::wstring result(::MultiByteToWideChar(CP_ACP, 0, text, length, nullptr, 0), L'\0');
	::MultiByteToWideChar(CP_ACP, 0, text, length, result.data(), static_cast<int>(result.size()));
	return result;
}

int WINAPI QS_DrawTextA(HDC dc, LPCSTR text, int length, LPRECT rect, UINT flags)
{
	if(!ContextOf(dc))
		return 0;
	const std::wstring wide = Wide(text, length < 0 ? ::lstrlenA(text) : length);
	return QS_DrawText(dc, wide.c_str(), static_cast<int>(wide.size()), rect, flags);
}

BOOL WINAPI QS_ExtTextOutA(HDC dc, int x, int y, UINT options, const RECT *rect, LPCSTR text, UINT length, const INT *dx)
{
	if(!ContextOf(dc))
		return 0;
	const std::wstring wide = Wide(text, static_cast<int>(length));
	return QS_ExtTextOut(dc, x, y, options, rect, wide.c_str(), static_cast<UINT>(wide.size()), dx);
}

BOOL WINAPI QS_GetTextExtentPoint32A(HDC dc, LPCSTR text, int length, LPSIZE size)
{
	if(!ContextOf(dc))
		return 0;
	const std::wstring wide = Wide(text, length);
	return QS_GetTextExtentPoint32(dc, wide.c_str(), static_cast<int>(wide.size()), size);
}
