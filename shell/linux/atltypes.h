/*
 * atltypes.h
 * ----------
 * Purpose: CPoint, CSize and CRect for builds without the libraries of Microsoft. Written from scratch.
 * Authors: OpenFMT
 */

#pragma once

#include <windows.h>

class CPoint;
class CRect;

class CSize : public SIZE
{
public:
	CSize() noexcept : SIZE{0, 0} {}
	CSize(int x, int y) noexcept : SIZE{x, y} {}
	CSize(SIZE size) noexcept : SIZE(size) {}
	CSize(POINT point) noexcept : SIZE{point.x, point.y} {}
	explicit CSize(DWORD packed) noexcept : SIZE{static_cast<short>(LOWORD(packed)), static_cast<short>(HIWORD(packed))} {}

	void SetSize(int x, int y) noexcept { cx = x; cy = y; }
	bool operator==(SIZE other) const noexcept { return cx == other.cx && cy == other.cy; }
	bool operator!=(SIZE other) const noexcept { return !(*this == other); }
	void operator+=(SIZE other) noexcept { cx += other.cx; cy += other.cy; }
	void operator-=(SIZE other) noexcept { cx -= other.cx; cy -= other.cy; }
	CSize operator+(SIZE other) const noexcept { return CSize(cx + other.cx, cy + other.cy); }
	CSize operator-(SIZE other) const noexcept { return CSize(cx - other.cx, cy - other.cy); }
	CSize operator-() const noexcept { return CSize(-cx, -cy); }
	CPoint operator+(POINT point) const noexcept;
	CPoint operator-(POINT point) const noexcept;
	CRect operator+(const RECT *rect) const noexcept;
	CRect operator-(const RECT *rect) const noexcept;
};

class CPoint : public POINT
{
public:
	CPoint() noexcept : POINT{0, 0} {}
	CPoint(int px, int py) noexcept : POINT{px, py} {}
	CPoint(POINT point) noexcept : POINT(point) {}
	CPoint(SIZE size) noexcept : POINT{size.cx, size.cy} {}
	explicit CPoint(LPARAM packed) noexcept : POINT{static_cast<short>(LOWORD(packed)), static_cast<short>(HIWORD(packed))} {}

	void Offset(int dx, int dy) noexcept { x += dx; y += dy; }
	void Offset(POINT by) noexcept { Offset(by.x, by.y); }
	void Offset(SIZE by) noexcept { Offset(by.cx, by.cy); }
	void SetPoint(int px, int py) noexcept { x = px; y = py; }
	bool operator==(POINT other) const noexcept { return x == other.x && y == other.y; }
	bool operator!=(POINT other) const noexcept { return !(*this == other); }
	void operator+=(SIZE by) noexcept { Offset(by); }
	void operator-=(SIZE by) noexcept { Offset(-by.cx, -by.cy); }
	void operator+=(POINT by) noexcept { Offset(by); }
	void operator-=(POINT by) noexcept { Offset(-by.x, -by.y); }
	CPoint operator+(SIZE by) const noexcept { return CPoint(x + by.cx, y + by.cy); }
	CPoint operator-(SIZE by) const noexcept { return CPoint(x - by.cx, y - by.cy); }
	CPoint operator+(POINT by) const noexcept { return CPoint(x + by.x, y + by.y); }
	CSize operator-(POINT from) const noexcept { return CSize(x - from.x, y - from.y); }
	CPoint operator-() const noexcept { return CPoint(-x, -y); }
	CRect operator+(const RECT *rect) const noexcept;
	CRect operator-(const RECT *rect) const noexcept;
};

class CRect : public RECT
{
public:
	CRect() noexcept : RECT{0, 0, 0, 0} {}
	CRect(int l, int t, int r, int b) noexcept : RECT{l, t, r, b} {}
	CRect(const RECT &rect) noexcept : RECT(rect) {}
	CRect(const RECT *rect) noexcept : RECT(*rect) {}
	CRect(POINT point, SIZE size) noexcept : RECT{point.x, point.y, point.x + size.cx, point.y + size.cy} {}
	CRect(POINT topLeft, POINT bottomRight) noexcept : RECT{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y} {}

	int Width() const noexcept { return right - left; }
	int Height() const noexcept { return bottom - top; }
	CSize Size() const noexcept { return CSize(Width(), Height()); }
	CPoint &TopLeft() noexcept { return *reinterpret_cast<CPoint *>(&left); }
	CPoint &BottomRight() noexcept { return *reinterpret_cast<CPoint *>(&right); }
	const CPoint &TopLeft() const noexcept { return *reinterpret_cast<const CPoint *>(&left); }
	const CPoint &BottomRight() const noexcept { return *reinterpret_cast<const CPoint *>(&right); }
	CPoint CenterPoint() const noexcept { return CPoint((left + right) / 2, (top + bottom) / 2); }
	operator RECT *() noexcept { return this; }
	operator const RECT *() const noexcept { return this; }

	bool IsRectEmpty() const noexcept { return left >= right || top >= bottom; }
	bool IsRectNull() const noexcept { return !left && !top && !right && !bottom; }
	bool PtInRect(POINT p) const noexcept { return p.x >= left && p.x < right && p.y >= top && p.y < bottom; }
	bool EqualRect(const RECT *other) const noexcept { return *this == *other; }

	void SetRect(int l, int t, int r, int b) noexcept { left = l; top = t; right = r; bottom = b; }
	void SetRect(POINT topLeft, POINT bottomRight) noexcept { SetRect(topLeft.x, topLeft.y, bottomRight.x, bottomRight.y); }
	void SetRectEmpty() noexcept { SetRect(0, 0, 0, 0); }
	void CopyRect(const RECT *from) noexcept { static_cast<RECT &>(*this) = *from; }
	void InflateRect(int dx, int dy) noexcept { left -= dx; top -= dy; right += dx; bottom += dy; }
	void InflateRect(SIZE by) noexcept { InflateRect(by.cx, by.cy); }
	void InflateRect(const RECT *by) noexcept { InflateRect(by->left, by->top, by->right, by->bottom); }
	void InflateRect(int l, int t, int r, int b) noexcept { left -= l; top -= t; right += r; bottom += b; }
	void DeflateRect(int dx, int dy) noexcept { InflateRect(-dx, -dy); }
	void DeflateRect(SIZE by) noexcept { InflateRect(-by.cx, -by.cy); }
	void DeflateRect(const RECT *by) noexcept { DeflateRect(by->left, by->top, by->right, by->bottom); }
	void DeflateRect(int l, int t, int r, int b) noexcept { InflateRect(-l, -t, -r, -b); }
	void OffsetRect(int dx, int dy) noexcept { left += dx; top += dy; right += dx; bottom += dy; }
	void OffsetRect(SIZE by) noexcept { OffsetRect(by.cx, by.cy); }
	void OffsetRect(POINT by) noexcept { OffsetRect(by.x, by.y); }
	void NormalizeRect() noexcept
	{
		if(left > right) { const LONG t = left; left = right; right = t; }
		if(top > bottom) { const LONG t = top; top = bottom; bottom = t; }
	}
	void MoveToX(int x) noexcept { right += x - left; left = x; }
	void MoveToY(int y) noexcept { bottom += y - top; top = y; }
	void MoveToXY(int x, int y) noexcept { MoveToX(x); MoveToY(y); }
	void MoveToXY(POINT to) noexcept { MoveToXY(to.x, to.y); }

	BOOL IntersectRect(const RECT *a, const RECT *b) noexcept
	{
		const CRect r(a->left > b->left ? a->left : b->left, a->top > b->top ? a->top : b->top, a->right < b->right ? a->right : b->right, a->bottom < b->bottom ? a->bottom : b->bottom);
		*this = r.IsRectEmpty() ? CRect() : r;
		return !IsRectEmpty();
	}
	BOOL UnionRect(const RECT *a, const RECT *b) noexcept
	{
		const CRect first(a), second(b);
		if(first.IsRectEmpty() || second.IsRectEmpty())
			*this = !first.IsRectEmpty() ? first : !second.IsRectEmpty() ? second : CRect();
		else
			*this = CRect(a->left < b->left ? a->left : b->left, a->top < b->top ? a->top : b->top, a->right > b->right ? a->right : b->right, a->bottom > b->bottom ? a->bottom : b->bottom);
		return !IsRectEmpty();
	}
	// Вычитание, пока остаток — один прямоугольник
	BOOL SubtractRect(const RECT *a, const RECT *b) noexcept
	{
		CRect rest(a), cut;
		if(cut.IntersectRect(a, b))
		{
			if(cut == rest)
				rest = CRect();
			else if(cut.top == rest.top && cut.bottom == rest.bottom)
			{
				if(cut.left == rest.left)
					rest.left = cut.right;
				else if(cut.right == rest.right)
					rest.right = cut.left;
			} else if(cut.left == rest.left && cut.right == rest.right)
			{
				if(cut.top == rest.top)
					rest.top = cut.bottom;
				else if(cut.bottom == rest.bottom)
					rest.bottom = cut.top;
			}
		}
		*this = rest;
		return !IsRectEmpty();
	}

	bool operator==(const RECT &r) const noexcept { return left == r.left && top == r.top && right == r.right && bottom == r.bottom; }
	bool operator!=(const RECT &r) const noexcept { return !(*this == r); }
	void operator+=(POINT by) noexcept { OffsetRect(by); }
	void operator+=(SIZE by) noexcept { OffsetRect(by); }
	void operator+=(const RECT *by) noexcept { InflateRect(by); }
	void operator-=(POINT by) noexcept { OffsetRect(-by.x, -by.y); }
	void operator-=(SIZE by) noexcept { OffsetRect(-by.cx, -by.cy); }
	void operator-=(const RECT *by) noexcept { DeflateRect(by); }
	void operator&=(const RECT &r) noexcept { const CRect own(*this); IntersectRect(&own, &r); }
	void operator|=(const RECT &r) noexcept { const CRect own(*this); UnionRect(&own, &r); }
	CRect operator+(POINT by) const noexcept { CRect r(*this); r += by; return r; }
	CRect operator+(SIZE by) const noexcept { CRect r(*this); r += by; return r; }
	CRect operator+(const RECT *by) const noexcept { CRect r(*this); r += by; return r; }
	CRect operator-(POINT by) const noexcept { CRect r(*this); r -= by; return r; }
	CRect operator-(SIZE by) const noexcept { CRect r(*this); r -= by; return r; }
	CRect operator-(const RECT *by) const noexcept { CRect r(*this); r -= by; return r; }
	CRect operator&(const RECT &r) const noexcept { CRect out; out.IntersectRect(this, &r); return out; }
	CRect operator|(const RECT &r) const noexcept { CRect out; out.UnionRect(this, &r); return out; }
};

inline CPoint CSize::operator+(POINT point) const noexcept { return CPoint(cx + point.x, cy + point.y); }
inline CPoint CSize::operator-(POINT point) const noexcept { return CPoint(cx - point.x, cy - point.y); }
inline CRect CSize::operator+(const RECT *rect) const noexcept { return CRect(rect) + *this; }
inline CRect CSize::operator-(const RECT *rect) const noexcept { return CRect(rect) - *this; }
inline CRect CPoint::operator+(const RECT *rect) const noexcept { return CRect(rect) + *this; }
inline CRect CPoint::operator-(const RECT *rect) const noexcept { return CRect(rect) - *this; }
