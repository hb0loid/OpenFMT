/*
 * vector.h
 * --------
 * Purpose: Smooth lines and shapes for the editors of the tracker: the part of GDI+ they use, drawn by Qt.
 * Notes  : Include instead of gdiplus.h. The names stay the same, so the editors do not know who draws.
 * Authors: OpenFMT
 */

#pragma once

#include <windows.h>
#include <vector>

namespace SmoothDraw
{

using REAL = float;
enum Status { Ok, InvalidParameter };
enum SmoothingMode { SmoothingModeNone, SmoothingModeAntiAlias, SmoothingModeHighQuality };
enum PixelOffsetMode { PixelOffsetModeNone, PixelOffsetModeHalf, PixelOffsetModeHighQuality = PixelOffsetModeHalf };
enum LineCap { LineCapFlat, LineCapRound };
enum LineJoin { LineJoinMiter, LineJoinRound };
enum DashStyle { DashStyleSolid, DashStyleDash };
enum CombineMode { CombineModeReplace, CombineModeIntersect };
enum FlushIntention { FlushIntentionFlush, FlushIntentionSync };
using GraphicsState = UINT;

struct PointF
{
	float X = 0, Y = 0;
	PointF() = default;
	PointF(float x, float y) : X(x), Y(y) {}
	bool Equals(const PointF &other) const { return X == other.X && Y == other.Y; }
};

struct Rect
{
	int X = 0, Y = 0, Width = 0, Height = 0;
	Rect() = default;
	Rect(int x, int y, int width, int height) : X(x), Y(y), Width(width), Height(height) {}
};

struct RectF
{
	float X = 0, Y = 0, Width = 0, Height = 0;
	RectF() = default;
	RectF(float x, float y, float width, float height) : X(x), Y(y), Width(width), Height(height) {}
	RectF(const Rect &r) : X(static_cast<float>(r.X)), Y(static_cast<float>(r.Y)), Width(static_cast<float>(r.Width)), Height(static_cast<float>(r.Height)) {}
	float GetLeft() const { return X; }
	float GetTop() const { return Y; }
	float GetRight() const { return X + Width; }
	float GetBottom() const { return Y + Height; }
	void Inflate(float dx, float dy) { X -= dx; Y -= dy; Width += dx * 2; Height += dy * 2; }
	bool Contains(float x, float y) const { return x >= X && y >= Y && x < GetRight() && y < GetBottom(); }
};

struct Color
{
	BYTE a = 255, r = 0, g = 0, b = 0;
	Color() = default;
	Color(BYTE red, BYTE green, BYTE blue) : r(red), g(green), b(blue) {}
	Color(BYTE alpha, BYTE red, BYTE green, BYTE blue) : a(alpha), r(red), g(green), b(blue) {}
	void SetFromCOLORREF(COLORREF color) { *this = Color(GetRValue(color), GetGValue(color), GetBValue(color)); }
};

struct Brush { Color color; };
struct SolidBrush : Brush { explicit SolidBrush(const Color &c) : Brush{c} {} };

struct Pen
{
	Color color;
	float width = 1.0f;
	LineCap start = LineCapFlat, end = LineCapFlat;
	LineJoin join = LineJoinMiter;
	DashStyle dash = DashStyleSolid;
	explicit Pen(const Color &c, float w = 1.0f) : color(c), width(w) {}
	void SetStartCap(LineCap cap) { start = cap; }
	void SetEndCap(LineCap cap) { end = cap; }
	void SetLineJoin(LineJoin value) { join = value; }
	void SetDashStyle(DashStyle value) { dash = value; }
};

class GraphicsPath
{
public:
	struct Arc { RectF box; float start = 0, sweep = 0; bool closed = false; };
	void AddArc(float x, float y, float width, float height, float start, float sweep) { parts.push_back({RectF(x, y, width, height), start, sweep}); }
	void AddArc(const RectF &r, float start, float sweep) { parts.push_back({r, start, sweep}); }
	void CloseFigure() { if(!parts.empty()) parts.back().closed = true; }
	std::vector<Arc> parts;
};

class Graphics
{
public:
	explicit Graphics(HDC dc);
	~Graphics();
	Graphics(const Graphics &) = delete;

	void SetSmoothingMode(SmoothingMode mode);
	void SetPixelOffsetMode(PixelOffsetMode mode);
	void SetClip(const Rect &rect, CombineMode mode = CombineModeReplace) { SetClip(RectF(rect), mode); }
	void SetClip(const RectF &rect, CombineMode mode = CombineModeReplace);
	void ResetClip();
	GraphicsState Save();
	void Restore(GraphicsState state);
	void Flush(FlushIntention = FlushIntentionFlush) {}

	void DrawLine(const Pen *pen, float x1, float y1, float x2, float y2) { const PointF points[]{{x1, y1}, {x2, y2}}; DrawLines(pen, points, 2); }
	void DrawLine(const Pen *pen, const PointF &a, const PointF &b) { DrawLine(pen, a.X, a.Y, b.X, b.Y); }
	void DrawLines(const Pen *pen, const PointF *points, INT count);
	void DrawBeziers(const Pen *pen, const PointF *points, INT count);
	void DrawBezier(const Pen *pen, float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4) { const PointF points[]{{x1, y1}, {x2, y2}, {x3, y3}, {x4, y4}}; DrawBeziers(pen, points, 4); }
	void DrawArc(const Pen *pen, float x, float y, float width, float height, float start, float sweep);
	void DrawArc(const Pen *pen, const RectF &r, float start, float sweep) { DrawArc(pen, r.X, r.Y, r.Width, r.Height, start, sweep); }
	void DrawEllipse(const Pen *pen, float x, float y, float width, float height);
	void DrawEllipse(const Pen *pen, const RectF &r) { DrawEllipse(pen, r.X, r.Y, r.Width, r.Height); }
	void DrawRectangle(const Pen *pen, const Rect &rect);
	void DrawPath(const Pen *pen, const GraphicsPath *path);
	void FillEllipse(const Brush *brush, float x, float y, float width, float height);
	void FillEllipse(const Brush *brush, int x, int y, int width, int height) { FillEllipse(brush, static_cast<float>(x), static_cast<float>(y), static_cast<float>(width), static_cast<float>(height)); }
	void FillEllipse(const Brush *brush, const RectF &r) { FillEllipse(brush, r.X, r.Y, r.Width, r.Height); }
	void FillRectangle(const Brush *brush, float x, float y, float width, float height);
	void FillRectangle(const Brush *brush, const Rect &r) { FillRectangle(brush, static_cast<float>(r.X), static_cast<float>(r.Y), static_cast<float>(r.Width), static_cast<float>(r.Height)); }
	void FillPolygon(const Brush *brush, const PointF *points, INT count);
	void FillPath(const Brush *brush, const GraphicsPath *path);

private:
	struct Data;
	Data *m;
};

}  // namespace SmoothDraw

#define Gdiplus SmoothDraw
