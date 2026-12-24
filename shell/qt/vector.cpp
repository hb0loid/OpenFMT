/*
 * vector.cpp
 * ----------
 * Purpose: Smooth lines and shapes for the editors of the tracker.
 * Authors: OpenFMT
 */

#include "draw.h"
#include <QtGui/QPainterPath>
#include "vector.h"
#undef Gdiplus

namespace SmoothDraw
{

struct Graphics::Data
{
	struct State { QRegion clip; bool smooth = false, half = false; };
	qs::DrawContext *dc = nullptr;
	QRegion base;   // обрезка контекста на момент создания
	State now;
	std::vector<State> saved;

	template<typename F>
	void Paint(const F &draw)
	{
		if(!dc || !dc->Drawable() || now.clip.isEmpty())
			return;
		QPainter &p = dc->Painter();
		p.save();
		p.setClipRegion(now.clip);
		p.setRenderHint(QPainter::Antialiasing, now.smooth);
		// Без сдвига целые координаты — середины точек
		const double half = now.half ? 0.0 : 0.5;
		p.translate(dc->Shift().x() + half, dc->Shift().y() + half);
		draw(p);
		p.restore();
		dc->Touch(now.clip.boundingRect());
	}
};

static QColor ColorOf(const Color &c) { return QColor(c.r, c.g, c.b, c.a); }

static QPen PenOf(const Pen &pen)
{
	QPen result(ColorOf(pen.color), std::max(1.0f, pen.width));
	result.setCapStyle(pen.start == LineCapRound || pen.end == LineCapRound ? Qt::RoundCap : Qt::FlatCap);
	result.setJoinStyle(pen.join == LineJoinRound ? Qt::RoundJoin : Qt::SvgMiterJoin);
	result.setMiterLimit(10);
	if(pen.dash == DashStyleDash)
		result.setDashPattern({3, 1});
	return result;
}

static QPolygonF Points(const PointF *points, INT count)
{
	QPolygonF result;
	result.reserve(count);
	for(INT i = 0; i < count; i++)
		result.push_back(QPointF(points[i].X, points[i].Y));
	return result;
}

static QPainterPath PathOf(const GraphicsPath &path)
{
	QPainterPath result;
	bool open = false;
	for(const auto &part : path.parts)
	{
		// Углы здесь идут по часовой стрелке, у Qt — против
		const QRectF box(part.box.X, part.box.Y, part.box.Width, part.box.Height);
		if(!open)
			result.arcMoveTo(box, -part.start);
		result.arcTo(box, -part.start, -part.sweep);
		open = !part.closed;
		if(part.closed)
			result.closeSubpath();
	}
	return result;
}

Graphics::Graphics(HDC dc) : m(new Data)
{
	m->dc = qs::ContextOf(dc);
	if(m->dc)
		m->base = m->now.clip = m->dc->Clip();
}

Graphics::~Graphics() { delete m; }

void Graphics::SetSmoothingMode(SmoothingMode mode) { m->now.smooth = mode != SmoothingModeNone; }
void Graphics::SetPixelOffsetMode(PixelOffsetMode mode) { m->now.half = mode != PixelOffsetModeNone; }

void Graphics::SetClip(const RectF &rect, CombineMode mode)
{
	if(!m->dc)
		return;
	const int left = qRound(rect.X), top = qRound(rect.Y), right = qRound(rect.GetRight()), bottom = qRound(rect.GetBottom());
	const QRegion part = QRect(left, top, right - left, bottom - top).translated(m->dc->Shift());
	m->now.clip = (mode == CombineModeReplace ? m->base : m->now.clip) & part;
}

void Graphics::ResetClip() { m->now.clip = m->base; }

GraphicsState Graphics::Save()
{
	m->saved.push_back(m->now);
	return static_cast<GraphicsState>(m->saved.size());
}

void Graphics::Restore(GraphicsState state)
{
	if(!state || state > m->saved.size())
		return;
	m->now = m->saved[state - 1];
	m->saved.resize(state - 1);
}

void Graphics::DrawLines(const Pen *pen, const PointF *points, INT count)
{
	m->Paint([&](QPainter &p)
	{
		p.setPen(PenOf(*pen));
		if(count == 2)
			p.drawLine(QPointF(points[0].X, points[0].Y), QPointF(points[1].X, points[1].Y));
		else
			p.drawPolyline(Points(points, count));
	});
}

void Graphics::DrawBeziers(const Pen *pen, const PointF *points, INT count)
{
	if(count < 4)
		return;
	const auto at = [&](INT i) { return QPointF(points[i].X, points[i].Y); };
	QPainterPath path(at(0));
	for(INT i = 1; i + 2 < count; i += 3)
		path.cubicTo(at(i), at(i + 1), at(i + 2));
	m->Paint([&](QPainter &p) { p.strokePath(path, PenOf(*pen)); });
}

void Graphics::DrawArc(const Pen *pen, float x, float y, float width, float height, float start, float sweep)
{
	QPainterPath path;
	path.arcMoveTo(QRectF(x, y, width, height), -start);
	path.arcTo(QRectF(x, y, width, height), -start, -sweep);
	m->Paint([&](QPainter &p) { p.strokePath(path, PenOf(*pen)); });
}

void Graphics::DrawEllipse(const Pen *pen, float x, float y, float width, float height)
{
	m->Paint([&](QPainter &p) { p.setPen(PenOf(*pen)); p.setBrush(Qt::NoBrush); p.drawEllipse(QRectF(x, y, width, height)); });
}

void Graphics::DrawRectangle(const Pen *pen, const Rect &r)
{
	m->Paint([&](QPainter &p) { p.setPen(PenOf(*pen)); p.setBrush(Qt::NoBrush); p.drawRect(QRectF(r.X, r.Y, r.Width, r.Height)); });
}

void Graphics::DrawPath(const Pen *pen, const GraphicsPath *path)
{
	m->Paint([&](QPainter &p) { p.strokePath(PathOf(*path), PenOf(*pen)); });
}

void Graphics::FillEllipse(const Brush *brush, float x, float y, float width, float height)
{
	m->Paint([&](QPainter &p) { p.setPen(Qt::NoPen); p.setBrush(ColorOf(brush->color)); p.drawEllipse(QRectF(x, y, width, height)); });
}

void Graphics::FillRectangle(const Brush *brush, float x, float y, float width, float height)
{
	m->Paint([&](QPainter &p) { p.fillRect(QRectF(x, y, width, height), ColorOf(brush->color)); });
}

void Graphics::FillPolygon(const Brush *brush, const PointF *points, INT count)
{
	m->Paint([&](QPainter &p) { p.setPen(Qt::NoPen); p.setBrush(ColorOf(brush->color)); p.drawPolygon(Points(points, count)); });
}

void Graphics::FillPath(const Brush *brush, const GraphicsPath *path)
{
	m->Paint([&](QPainter &p) { p.fillPath(PathOf(*path), ColorOf(brush->color)); });
}

}  // namespace SmoothDraw
