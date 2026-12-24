/*
 * objects.h
 * ---------
 * Purpose: Pens, brushes, fonts, bitmaps, regions, icons and icon lists of the program. They live in the layer, Windows does not know them.
 * Authors: OpenFMT
 */

#pragma once

#include "qs.h"

#include <mutex>

namespace qs
{

std::recursive_mutex &Tables();   // замок таблиц, общих для всех потоков

struct Object
{
	explicit Object(DWORD kind) : type(kind) {}
	virtual ~Object() = default;
	const DWORD type;
	bool keep = false;       // общий: удалить нельзя
	bool dropped = false;    // программа удалила, но он ещё выбран в контексте
	int users = 0;           // в скольких контекстах выбран
};

struct PenObject : Object
{
	static constexpr DWORD Kind = OBJ_PEN;
	PenObject(UINT kind, int thickness, COLORREF tint) : Object(Kind), style(kind), width(thickness), color(tint) {}
	UINT style;              // вместе с PS_GEOMETRIC и прочим
	int width;
	COLORREF color;
	bool extended = false;
};

struct BrushObject : Object
{
	static constexpr DWORD Kind = OBJ_BRUSH;
	explicit BrushObject(UINT kind, COLORREF tint = 0) : Object(Kind), style(kind), color(tint) {}
	UINT style;              // BS_SOLID, BS_NULL, BS_HATCHED, BS_PATTERN
	COLORREF color;
	int hatch = 0;
	QImage pattern;          // RGB32; у чёрно-белого узора вместо цветов — 0 и 1
	bool mono = false;
};

struct FontFace;
struct FontObject : Object
{
	static constexpr DWORD Kind = OBJ_FONT;
	explicit FontObject(const LOGFONTW &source) : Object(Kind), log(source) {}
	LOGFONTW log;
	FontFace *face = nullptr;                  // для потока окон; у остальных своё
};

struct RegionObject : Object
{
	static constexpr DWORD Kind = OBJ_REGION;
	explicit RegionObject(const QRegion &source = {}) : Object(Kind), region(source) {}
	QRegion region;
};

struct BitmapObject : Object
{
	static constexpr DWORD Kind = OBJ_BITMAP;
	BitmapObject() : Object(Kind) {}
	~BitmapObject() override;
	uchar *Row(int y) const { return bits + (upward ? size.height() - 1 - y : y) * stride; }
	bool Direct() const { return depth == 32; }
	QImage Picture() const;                    // копия в 32-битных точках; байт прозрачности — как есть
	void Put(const QImage &image, const QRect &part);  // обратно, с подбором цвета

	QSize size;
	int depth = 32;
	qsizetype stride = 0;
	uchar *bits = nullptr;
	bool section = false;                      // точки доступны программе
	bool upward = false;                       // первая строка — нижняя
	std::vector<QRgb> palette;
};

struct IconObject : Object
{
	static constexpr DWORD Kind = 100;
	IconObject() : Object(Kind) {}
	QImage image;
	QPoint spot;
	bool cursor = false;
	Qt::CursorShape shape = Qt::BitmapCursor;  // обычный указатель системы
};

struct IconListObject : Object
{
	static constexpr DWORD Kind = 101;
	IconListObject() : Object(Kind) {}
	QSize size;
	UINT flags = 0;
	COLORREF back = CLR_NONE;
	std::vector<QImage> images;
	int overlay[5] = {-1, -1, -1, -1, -1};
};

// Описатель из слоя; у чужих и удалённых — nullptr
Object *ObjectOf(const void *handle);
template<typename T>
T *Get(const void *handle)
{
	Object *object = ObjectOf(handle);
	return object && object->type == T::Kind ? static_cast<T *>(object) : nullptr;
}
HGDIOBJ Register(std::unique_ptr<Object> object);
void Hold(HGDIOBJ handle);                     // объект выбран в контексте
void Release(HGDIOBJ handle);

bool SetRegion(HRGN region, const QRegion &value);
int RegionKind(const QRegion &region);

// Картинка из памяти в том виде, в каком её описывает BITMAPINFO
QImage ReadPicture(const BITMAPINFO *info, const void *bits, UINT start, UINT lines);

}  // namespace qs
