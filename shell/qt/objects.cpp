/*
 * objects.cpp
 * -----------
 * Purpose: Pens, brushes, bitmaps, regions, icons and icon lists of the program. They live in the layer, Windows does not know them.
 * Notes  : An icon handle that came from Windows itself (the icon of a file type) is accepted wherever an icon is only shown.
 * Authors: OpenFMT
 */

#include "objects.h"
#include "draw.h"
#include "theme.h"

#include <QtWidgets/QStyle>
#include <atomic>
#include <map>
#include <mutex>

namespace qs
{

/////////////////////////////////////////////////////////////////////////////
// Handles

namespace
{

// Номер места и сколько раз оно занималось: старый описатель нового объекта не покажет.
// Картинки осциллографов рисует отдельный поток, поэтому места не переезжают, а меняются под замком.
constexpr quintptr HandleMark = 0x51DB00000000;
struct Slot { std::atomic<Object *> object{nullptr}; std::atomic<quintptr> turn{0}; };
std::array<Slot, 0x10000> slots;
size_t usedSlots = 0;
std::vector<size_t> freeSlots;

size_t IndexOf(const void *handle)
{
	const auto value = reinterpret_cast<quintptr>(handle);
	const size_t index = value >> 4 & 0xFFFFF;
	return (value & ~quintptr(0xFFFFFFFF)) == HandleMark && index < slots.size() && slots[index].turn == (value >> 24 & 0xFF) ? index : size_t(-1);
}

bool Remove(const void *handle)
{
	std::unique_ptr<Object> gone;   // сам объект удаляется уже без замка
	const std::lock_guard<std::recursive_mutex> lock(Tables());
	const size_t index = IndexOf(handle);
	Object *object = index == size_t(-1) ? nullptr : slots[index].object.load();
	if(!object)
		return false;
	if(object->keep)
		return true;
	if(object->users)
	{
		object->dropped = true;
		return true;
	}
	slots[index].turn = (slots[index].turn + 1) & 0xFF;
	slots[index].object = nullptr;
	freeSlots.push_back(index);
	gone.reset(object);
	return true;
}

template<typename Handle, typename T, typename... Args>
Handle Make(Args &&...args) { return reinterpret_cast<Handle>(Register(std::make_unique<T>(std::forward<Args>(args)...))); }

}  // namespace

std::recursive_mutex &Tables()
{
	static std::recursive_mutex mutex;
	return mutex;
}

Object *ObjectOf(const void *handle)
{
	const size_t index = IndexOf(handle);
	return index == size_t(-1) ? nullptr : slots[index].object.load();
}

HGDIOBJ Register(std::unique_ptr<Object> object)
{
	const std::lock_guard<std::recursive_mutex> lock(Tables());
	size_t index = usedSlots;
	if(!freeSlots.empty())
	{
		index = freeSlots.back();
		freeSlots.pop_back();
	} else if(usedSlots == slots.size())
	{
		return nullptr;
	} else
	{
		usedSlots++;
	}
	slots[index].object = object.release();
	return reinterpret_cast<HGDIOBJ>(HandleMark | slots[index].turn << 24 | index << 4);
}

void Hold(HGDIOBJ handle)
{
	const std::lock_guard<std::recursive_mutex> lock(Tables());
	if(Object *object = ObjectOf(handle))
		object->users++;
}

void Release(HGDIOBJ handle)
{
	const std::lock_guard<std::recursive_mutex> lock(Tables());
	Object *object = ObjectOf(handle);
	if(object && !--object->users && object->dropped)
		Remove(handle);
}

/////////////////////////////////////////////////////////////////////////////
// Regions

int RegionKind(const QRegion &region) { return region.isEmpty() ? NULLREGION : region.rectCount() == 1 ? SIMPLEREGION : COMPLEXREGION; }

QRegion RegionOf(HRGN region)
{
	const auto *object = Get<RegionObject>(region);
	return object ? object->region : QRegion();
}

HRGN MakeRgn(const QRegion &region) { return Make<HRGN, RegionObject>(region); }

bool SetRegion(HRGN region, const QRegion &value)
{
	auto *object = Get<RegionObject>(region);
	if(object)
		object->region = value;
	return object != nullptr;
}

/////////////////////////////////////////////////////////////////////////////
// Bitmaps

namespace
{

qsizetype StrideOf(int width, int depth) { return ((qsizetype(width) * depth + 31) / 32) * 4; }

QRgb DecodePoint(const uchar *line, int x, int depth, const QRgb *palette)
{
	switch(depth)
	{
	case 1: return palette[line[x >> 3] >> (7 - (x & 7)) & 1];
	case 4: return palette[line[x >> 1] >> (x & 1 ? 0 : 4) & 15];
	case 8: return palette[line[x]];
	case 16:
	{
		const quint32 v = reinterpret_cast<const quint16 *>(line)[x];
		const auto part = [v](int shift) { const quint32 c = v >> shift & 31; return static_cast<int>(c << 3 | c >> 2); };
		return qRgb(part(10), part(5), part(0));
	}
	case 24: return qRgb(line[x * 3 + 2], line[x * 3 + 1], line[x * 3]);
	default: return reinterpret_cast<const QRgb *>(line)[x];
	}
}

int Nearest(const std::vector<QRgb> &palette, QRgb color)
{
	int best = 0, distance = INT_MAX;
	for(size_t i = 0; i < palette.size(); i++)
	{
		const int r = qRed(palette[i]) - qRed(color), g = qGreen(palette[i]) - qGreen(color), b = qBlue(palette[i]) - qBlue(color), d = r * r + g * g + b * b;
		if(d < distance)
		{
			distance = d;
			best = static_cast<int>(i);
			if(!d)
				break;
		}
	}
	return best;
}

std::vector<QRgb> PaletteOf(const BITMAPINFO *info)
{
	const int depth = info->bmiHeader.biBitCount;
	if(depth > 8)
		return {};
	const size_t all = size_t(1) << depth, given = info->bmiHeader.biClrUsed ? std::min<size_t>(info->bmiHeader.biClrUsed, all) : all;
	const auto *colors = reinterpret_cast<const QRgb *>(reinterpret_cast<const BYTE *>(info) + info->bmiHeader.biSize);
	std::vector<QRgb> palette(all, 0xFF000000u);
	for(size_t i = 0; i < given; i++)
		palette[i] = colors[i] | 0xFF000000u;
	return palette;
}

bool Known(int depth) { return depth == 1 || depth == 4 || depth == 8 || depth == 16 || depth == 24 || depth == 32; }

std::unique_ptr<BitmapObject> NewBitmap(int width, int height, int depth)
{
	auto bitmap = std::make_unique<BitmapObject>();
	bitmap->size = QSize(std::max(1, width), std::max(1, height));
	bitmap->depth = depth;
	bitmap->stride = StrideOf(bitmap->size.width(), depth);
	bitmap->bits = static_cast<uchar *>(std::calloc(bitmap->size.height(), bitmap->stride));
	return bitmap;
}

}  // namespace

BitmapObject::~BitmapObject() { std::free(bits); }

QImage BitmapObject::Picture() const
{
	QImage image(size, QImage::Format_ARGB32);
	for(int y = 0; y < size.height(); y++)
	{
		auto *to = reinterpret_cast<QRgb *>(image.scanLine(y));
		const uchar *from = Row(y);
		if(Direct())
		{
			std::memcpy(to, from, size.width() * sizeof(QRgb));
			continue;
		}
		for(int x = 0; x < size.width(); x++)
			to[x] = DecodePoint(from, x, depth, palette.data());
	}
	return image;
}

void BitmapObject::Put(const QImage &image, const QRect &part)
{
	const QRect all = part & image.rect() & QRect(QPoint(), size);
	QRgb last = 0;
	int index = palette.empty() ? 0 : Nearest(palette, last);
	for(int y = all.top(); y <= all.bottom(); y++)
	{
		const auto *from = reinterpret_cast<const QRgb *>(image.constScanLine(y));
		uchar *to = Row(y);
		if(Direct())
		{
			std::memcpy(to + all.left() * 4, from + all.left(), all.width() * sizeof(QRgb));
			continue;
		}
		for(int x = all.left(); x <= all.right(); x++)
		{
			const QRgb color = from[x];
			if(depth <= 8 && color != last)
			{
				last = color;
				index = Nearest(palette, color);
			}
			switch(depth)
			{
			case 1: to[x >> 3] = static_cast<uchar>((to[x >> 3] & ~(0x80 >> (x & 7))) | (index ? 0x80 >> (x & 7) : 0)); break;
			case 4: to[x >> 1] = static_cast<uchar>(x & 1 ? (to[x >> 1] & 0xF0) | index : (to[x >> 1] & 0x0F) | index << 4); break;
			case 8: to[x] = static_cast<uchar>(index); break;
			case 16: reinterpret_cast<quint16 *>(to)[x] = static_cast<quint16>(qRed(color) >> 3 << 10 | qGreen(color) >> 3 << 5 | qBlue(color) >> 3); break;
			case 24:
				to[x * 3] = static_cast<uchar>(qBlue(color));
				to[x * 3 + 1] = static_cast<uchar>(qGreen(color));
				to[x * 3 + 2] = static_cast<uchar>(qRed(color));
				break;
			}
		}
	}
}

// Строки результата идут сверху вниз; start и lines — как у SetDIBits, счёт от первой строки в памяти
QImage ReadPicture(const BITMAPINFO *info, const void *bits, UINT start, UINT lines)
{
	const BITMAPINFOHEADER &head = info->bmiHeader;
	const int depth = head.biBitCount, high = std::abs(head.biHeight), count = std::min<int>(lines, high - static_cast<int>(start));
	if(!bits || !Known(depth) || (head.biCompression != BI_RGB && head.biCompression != BI_BITFIELDS) || head.biWidth <= 0 || count <= 0)
		return {};
	const std::vector<QRgb> palette = PaletteOf(info);
	const qsizetype stride = StrideOf(head.biWidth, depth);
	QImage image(head.biWidth, count, QImage::Format_ARGB32);
	for(int y = 0; y < count; y++)
	{
		const uchar *from = static_cast<const uchar *>(bits) + stride * (head.biHeight > 0 ? count - 1 - y : y);
		auto *to = reinterpret_cast<QRgb *>(image.scanLine(y));
		if(depth == 32)
			std::memcpy(to, from, stride);
		else
			for(int x = 0; x < head.biWidth; x++)
				to[x] = DecodePoint(from, x, depth, palette.data());
	}
	return image;
}

QImage ImageOf(HBITMAP bitmap)
{
	const auto *object = Get<BitmapObject>(bitmap);
	if(!object)
		return {};
	QImage image = object->Picture();
	// Есть ли прозрачность и умножены ли на неё цвета, битмап не говорит: видно только по точкам
	bool alpha = false, straight = false;
	for(int y = 0; y < image.height() && object->Direct() && !straight; y++)
	{
		const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
		for(int x = 0; x < image.width(); x++)
		{
			const int a = qAlpha(line[x]);
			alpha |= a != 0;
			straight |= a != 0 && (qRed(line[x]) > a || qGreen(line[x]) > a || qBlue(line[x]) > a);
		}
	}
	image.reinterpretAsFormat(!alpha ? QImage::Format_RGB32 : straight ? QImage::Format_ARGB32 : QImage::Format_ARGB32_Premultiplied);
	return image;
}

/////////////////////////////////////////////////////////////////////////////
// Icons and cursors

namespace
{

// Значок или указатель из ресурсов: картинка снизу вверх, под ней — маска прозрачных точек
QImage DecodeIcon(const BYTE *data, DWORD size)
{
	if(size > 8 && !std::memcmp(data, "\x89PNG", 4))
		return QImage::fromData(data, static_cast<int>(size)).convertToFormat(QImage::Format_ARGB32);
	const auto *info = reinterpret_cast<const BITMAPINFO *>(data);
	if(size < sizeof(BITMAPINFOHEADER) || !Known(info->bmiHeader.biBitCount) || info->bmiHeader.biWidth <= 0)
		return {};
	const int width = info->bmiHeader.biWidth, height = std::abs(info->bmiHeader.biHeight) / 2, depth = info->bmiHeader.biBitCount;
	const size_t colors = depth > 8 ? 0 : info->bmiHeader.biClrUsed ? info->bmiHeader.biClrUsed : size_t(1) << depth;
	const size_t start = info->bmiHeader.biSize + colors * 4, picture = StrideOf(width, depth) * height, maskStride = StrideOf(width, 1);
	if(size < start + picture)
		return {};
	const std::vector<QRgb> palette = PaletteOf(info);
	const bool masked = size >= start + picture + maskStride * height;
	QImage image(width, height, QImage::Format_ARGB32);
	bool alpha = false;
	for(int y = 0; y < height; y++)
	{
		auto *to = reinterpret_cast<QRgb *>(image.scanLine(height - 1 - y));
		const uchar *from = data + start + StrideOf(width, depth) * y;
		for(int x = 0; x < width; x++)
		{
			to[x] = DecodePoint(from, x, depth, palette.data());
			alpha |= depth == 32 && qAlpha(to[x]);
		}
	}
	if(alpha)
		return image;
	for(int y = 0; y < height; y++)
	{
		auto *to = reinterpret_cast<QRgb *>(image.scanLine(height - 1 - y));
		const uchar *mask = data + start + picture + maskStride * y;
		for(int x = 0; x < width; x++)
			to[x] = masked && (mask[x >> 3] >> (7 - (x & 7)) & 1) ? 0 : to[x] | 0xFF000000u;
	}
	return image;
}

std::pair<const BYTE *, DWORD> Resource(HINSTANCE instance, LPCWSTR name, LPCWSTR type)
{
	const HRSRC found = ::FindResourceW(instance, name, type);
	const HGLOBAL loaded = found ? ::LoadResource(instance, found) : nullptr;
	return loaded ? std::pair(static_cast<const BYTE *>(::LockResource(loaded)), ::SizeofResource(instance, found)) : std::pair<const BYTE *, DWORD>();
}

std::unique_ptr<IconObject> FromResource(HINSTANCE instance, LPCWSTR name, bool cursor, int wanted)
{
	const auto [group, size] = Resource(instance, name, cursor ? RT_GROUP_CURSOR : RT_GROUP_ICON);
	if(!group || size < 6)
		return nullptr;
	// Ближайшая по размеру картинка (лучше больше, чем меньше), из одинаковых — самая многоцветная
	int best = -1, score = INT_MAX;
	const int count = std::min<int>(group[4] | group[5] << 8, (size - 6) / 14);
	for(int i = 0; i < count; i++)
	{
		const BYTE *entry = group + 6 + i * 14;
		const int width = cursor ? entry[0] | entry[1] << 8 : entry[0] ? entry[0] : 256, depth = entry[6] | entry[7] << 8;
		const int now = (width >= wanted ? (width - wanted) * 2 : (wanted - width) * 2 + 1) * 256 - depth;
		if(now < score)
		{
			score = now;
			best = i;
		}
	}
	if(best < 0)
		return nullptr;
	const BYTE *entry = group + 6 + best * 14;
	auto [data, length] = Resource(instance, MAKEINTRESOURCEW(entry[12] | entry[13] << 8), cursor ? RT_CURSOR : RT_ICON);
	if(!data || length < 4)
		return nullptr;
	auto icon = std::make_unique<IconObject>();
	icon->cursor = cursor;
	if(cursor)
	{
		icon->spot = QPoint(data[0] | data[1] << 8, data[2] | data[3] << 8);
		data += 4;
		length -= 4;
	}
	icon->image = DecodeIcon(data, length);
	return icon->image.isNull() ? nullptr : std::move(icon);
}

struct SystemCursor { LPCWSTR id; Qt::CursorShape shape; };
const SystemCursor systemCursors[] = {
	{IDC_ARROW, Qt::ArrowCursor}, {IDC_IBEAM, Qt::IBeamCursor}, {IDC_WAIT, Qt::WaitCursor}, {IDC_CROSS, Qt::CrossCursor}, {IDC_UPARROW, Qt::UpArrowCursor},
	{IDC_SIZENWSE, Qt::SizeFDiagCursor}, {IDC_SIZENESW, Qt::SizeBDiagCursor}, {IDC_SIZEWE, Qt::SizeHorCursor}, {IDC_SIZENS, Qt::SizeVerCursor},
	{IDC_SIZEALL, Qt::SizeAllCursor}, {IDC_NO, Qt::ForbiddenCursor}, {IDC_HAND, Qt::PointingHandCursor}, {IDC_APPSTARTING, Qt::BusyCursor}, {IDC_HELP, Qt::WhatsThisCursor}};

std::unique_ptr<IconObject> SystemPicture(LPCWSTR name, bool cursor, int size)
{
	auto icon = std::make_unique<IconObject>();
	icon->cursor = cursor;
	if(cursor)
	{
		for(const SystemCursor &known : systemCursors)
		{
			if(known.id == name)
			{
				icon->shape = known.shape;
				icon->image = QImage(size, size, QImage::Format_ARGB32);
				icon->image.fill(Qt::transparent);
				return icon;
			}
		}
		return nullptr;
	}
#ifdef _WIN32
	const auto native = static_cast<HICON>(::LoadImageW(nullptr, name, IMAGE_ICON, size, size, LR_SHARED));
	icon->image = native ? QImage::fromHICON(native) : QImage();
#endif
	if(icon->image.isNull())
	{
		const auto kind = name == IDI_WARNING ? QStyle::SP_MessageBoxWarning : name == IDI_ERROR ? QStyle::SP_MessageBoxCritical : name == IDI_QUESTION ? QStyle::SP_MessageBoxQuestion : QStyle::SP_MessageBoxInformation;
		icon->image = QApplication::style()->standardIcon(kind).pixmap(size).toImage().convertToFormat(QImage::Format_ARGB32);
	}
	return icon->image.isNull() ? nullptr : std::move(icon);
}

HGDIOBJ LoadShared(HINSTANCE instance, LPCWSTR name, bool cursor, int size)
{
	const std::lock_guard<std::recursive_mutex> lock(Tables());
	static std::map<std::tuple<HINSTANCE, std::wstring, bool, int>, HGDIOBJ> known;
	const std::wstring key = IS_INTRESOURCE(name) ? L"#" + std::to_wstring(reinterpret_cast<quintptr>(name)) : std::wstring(name);
	HGDIOBJ &handle = known[{instance, key, cursor, size}];
	if(handle)
		return handle;
	std::unique_ptr<IconObject> icon = instance ? FromResource(instance, name, cursor, size) : SystemPicture(name, cursor, size);
	if(!icon)
		return nullptr;
	icon->keep = true;
	return handle = Register(std::move(icon));
}

}  // namespace

QImage ImageOf(HICON icon)
{
	if(const auto *object = Get<IconObject>(icon))
		return object->image;
#ifdef _WIN32
	return icon ? QImage::fromHICON(icon) : QImage();
#else
	return {};
#endif
}

QCursor CursorOf(HCURSOR cursor)
{
	static QHash<HCURSOR, QCursor> cache;
	const auto *object = Get<IconObject>(cursor);
	if(!object)
		return QCursor(cursor ? Qt::ArrowCursor : Qt::BlankCursor);
	if(object->shape != Qt::BitmapCursor)
		return QCursor(object->shape);
	const auto found = cache.constFind(cursor);
	return found != cache.constEnd() ? *found : *cache.insert(cursor, QCursor(QPixmap::fromImage(object->image), object->spot.x(), object->spot.y()));
}

/////////////////////////////////////////////////////////////////////////////
// Icon lists

QSize ListImageSize(HIMAGELIST list)
{
	const auto *object = Get<IconListObject>(list);
	return object ? object->size : QSize(0, 0);
}

QImage ListImage(HIMAGELIST list, int index)
{
	const auto *object = Get<IconListObject>(list);
	return object && index >= 0 && index < static_cast<int>(object->images.size()) ? object->images[index] : QImage();
}

namespace
{

// Полоса картинок шириной в значок каждая
int Cut(IconListObject &list, const QImage &strip, int at)
{
	const int width = list.size.width(), count = width > 0 ? strip.width() / width : 0, first = at < 0 ? static_cast<int>(list.images.size()) : at;
	if(at < 0)
		list.images.resize(first + count);
	for(int i = 0; i < count && first + i < static_cast<int>(list.images.size()); i++)
		list.images[first + i] = strip.copy(i * width, 0, width, list.size.height());
	return count ? first : -1;
}

QImage Strip(HBITMAP bitmap, HBITMAP mask, COLORREF hole)
{
	const auto *object = Get<BitmapObject>(bitmap);
	if(!object)
		return {};
	QImage image = object->Picture();
	const auto *cover = Get<BitmapObject>(mask);
	const QImage covered = cover ? cover->Picture() : QImage();
	bool alpha = false;
	for(int y = 0; y < image.height() && object->Direct() && !alpha; y++)
	{
		const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
		alpha = std::any_of(line, line + image.width(), [](QRgb point) { return qAlpha(point) != 0; });
	}
	const QRgb skip = qRgb(GetRValue(hole), GetGValue(hole), GetBValue(hole));
	for(int y = 0; y < image.height(); y++)
	{
		auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
		for(int x = 0; x < image.width(); x++)
		{
			const bool out = covered.valid(x, y) ? (covered.pixel(x, y) & 0xFFFFFF) != 0 : hole != CLR_NONE && (line[x] | 0xFF000000u) == skip;
			if(out)
				line[x] = 0;
			else if(!alpha)
				line[x] |= 0xFF000000u;
		}
	}
	return image;
}

}  // namespace

}  // namespace qs

using namespace qs;

/////////////////////////////////////////////////////////////////////////////
// Objects in general

DWORD WINAPI QS_GetObjectType(HGDIOBJ object)
{
	if(ContextOf(static_cast<HDC>(object)))
		return OBJ_MEMDC;
	const Object *found = ObjectOf(object);
	return found && found->type <= OBJ_ENHMETAFILE ? found->type : 0;
}

BOOL WINAPI QS_DeleteObject(HGDIOBJ object) { return Remove(object); }

int WINAPI QS_GetObject(HANDLE handle, int size, LPVOID data)
{
	const Object *object = ObjectOf(handle);
	const auto give = [&](const auto &value) -> int
	{
		if(!data)
			return sizeof(value);
		const int count = std::min<int>(size, sizeof(value));
		std::memcpy(data, &value, count);
		return count;
	};
	switch(object ? object->type : 0)
	{
	case OBJ_PEN:
	{
		const auto &pen = static_cast<const PenObject &>(*object);
		if(pen.extended)
		{
			EXTLOGPEN log{};
			log.elpPenStyle = pen.style;
			log.elpWidth = pen.width;
			log.elpColor = pen.color;
			return give(log);
		}
		return give(LOGPEN{pen.style, {pen.width, 0}, pen.color});
	}
	case OBJ_BRUSH:
	{
		const auto &brush = static_cast<const BrushObject &>(*object);
		return give(LOGBRUSH{brush.style, brush.color, static_cast<ULONG_PTR>(brush.hatch)});
	}
	case OBJ_FONT: return give(static_cast<const FontObject &>(*object).log);
	case OBJ_BITMAP:
	{
		const auto &bitmap = static_cast<const BitmapObject &>(*object);
		DIBSECTION info{};
		info.dsBm = {0, bitmap.size.width(), bitmap.size.height(), static_cast<LONG>(bitmap.stride), 1, static_cast<WORD>(bitmap.depth), bitmap.section ? bitmap.bits : nullptr};
		if(!bitmap.section || size < static_cast<int>(sizeof(info)))
			return give(info.dsBm);
		info.dsBmih = {sizeof(BITMAPINFOHEADER), bitmap.size.width(), bitmap.upward ? bitmap.size.height() : -bitmap.size.height(), 1, static_cast<WORD>(bitmap.depth), BI_RGB, static_cast<DWORD>(bitmap.stride * bitmap.size.height())};
		return give(info);
	}
	default: return 0;
	}
}

HGDIOBJ WINAPI QS_GetStockObject(int index)
{
	const std::lock_guard<std::recursive_mutex> lock(Tables());
	static HGDIOBJ known[STOCK_LAST + 1] = {};
	if(index < 0 || index > STOCK_LAST)
		return nullptr;
	HGDIOBJ &handle = known[index];
	if(handle)
		return handle;
	const auto font = [](const wchar_t *name, int height, int weight, BYTE pitch)
	{
		LOGFONTW log{};
		log.lfHeight = height;
		log.lfWeight = weight;
		log.lfCharSet = DEFAULT_CHARSET;
		log.lfPitchAndFamily = pitch;
		::lstrcpynW(log.lfFaceName, name, LF_FACESIZE);
		return QS_CreateFontIndirect(&log);
	};
	switch(index)
	{
	case WHITE_BRUSH: case DC_BRUSH: handle = Make<HGDIOBJ, BrushObject>(BS_SOLID, RGB(255, 255, 255)); break;
	case LTGRAY_BRUSH: handle = Make<HGDIOBJ, BrushObject>(BS_SOLID, RGB(192, 192, 192)); break;
	case GRAY_BRUSH: handle = Make<HGDIOBJ, BrushObject>(BS_SOLID, RGB(128, 128, 128)); break;
	case DKGRAY_BRUSH: handle = Make<HGDIOBJ, BrushObject>(BS_SOLID, RGB(64, 64, 64)); break;
	case BLACK_BRUSH: handle = Make<HGDIOBJ, BrushObject>(BS_SOLID, RGB(0, 0, 0)); break;
	case NULL_BRUSH: handle = Make<HGDIOBJ, BrushObject>(BS_NULL); break;
	case WHITE_PEN: handle = Make<HGDIOBJ, PenObject>(PS_SOLID, 0, RGB(255, 255, 255)); break;
	case BLACK_PEN: case DC_PEN: handle = Make<HGDIOBJ, PenObject>(PS_SOLID, 0, RGB(0, 0, 0)); break;
	case NULL_PEN: handle = Make<HGDIOBJ, PenObject>(PS_NULL, 0, 0); break;
	case SYSTEM_FONT: case DEVICE_DEFAULT_FONT: handle = font(L"System", 16, FW_BOLD, VARIABLE_PITCH | FF_SWISS); break;
	case DEFAULT_GUI_FONT: case ANSI_VAR_FONT: handle = font(L"MS Shell Dlg", -11, FW_NORMAL, VARIABLE_PITCH | FF_SWISS); break;
	case OEM_FIXED_FONT: case ANSI_FIXED_FONT: case SYSTEM_FIXED_FONT: handle = font(L"Courier New", 15, FW_NORMAL, FIXED_PITCH | FF_MODERN); break;
	default: return nullptr;
	}
	if(Object *object = ObjectOf(handle))
		object->keep = true;
	return handle;
}

HPEN WINAPI QS_CreatePen(int style, int width, COLORREF color) { return Make<HPEN, PenObject>(static_cast<UINT>(style), width, color); }

HPEN WINAPI QS_ExtCreatePen(DWORD style, DWORD width, const LOGBRUSH *brush, DWORD, const DWORD *)
{
	const HPEN pen = Make<HPEN, PenObject>(brush->lbStyle == BS_NULL ? static_cast<UINT>(PS_NULL) : static_cast<UINT>(style), static_cast<int>(width), brush->lbColor);
	Get<PenObject>(pen)->extended = true;
	return pen;
}

HBRUSH WINAPI QS_CreateSolidBrush(COLORREF color) { return Make<HBRUSH, BrushObject>(BS_SOLID, color); }

HBRUSH WINAPI QS_CreateHatchBrush(int hatch, COLORREF color)
{
	const HBRUSH brush = Make<HBRUSH, BrushObject>(BS_HATCHED, color);
	auto &object = *Get<BrushObject>(brush);
	object.hatch = hatch;
	object.mono = true;
	object.pattern = QImage(8, 8, QImage::Format_ARGB32);
	for(int y = 0; y < 8; y++)
	{
		for(int x = 0; x < 8; x++)
		{
			const bool across = y == 4, along = x == 4, down = x == y, up = x + y == 7;
			const bool on = hatch == HS_HORIZONTAL ? across : hatch == HS_VERTICAL ? along : hatch == HS_FDIAGONAL ? down : hatch == HS_BDIAGONAL ? up : hatch == HS_CROSS ? across || along : down || up;
			object.pattern.setPixel(x, y, on ? 0 : 1);
		}
	}
	return brush;
}

HBRUSH WINAPI QS_CreatePatternBrush(HBITMAP bitmap)
{
	const auto *source = Get<BitmapObject>(bitmap);
	if(!source)
		return nullptr;
	const HBRUSH brush = Make<HBRUSH, BrushObject>(BS_PATTERN);
	auto &object = *Get<BrushObject>(brush);
	object.pattern = source->Picture();
	object.mono = source->depth == 1 && !source->section;
	for(int y = 0; object.mono && y < object.pattern.height(); y++)
	{
		auto *line = reinterpret_cast<QRgb *>(object.pattern.scanLine(y));
		for(int x = 0; x < object.pattern.width(); x++)
			line[x] = line[x] & 0xFFFFFF ? 1 : 0;
	}
	return brush;
}

/////////////////////////////////////////////////////////////////////////////
// System colours

DWORD WINAPI QS_GetSysColor(int index)
{
#ifdef _WIN32
	return ::GetSysColor(index);
#else
	static constexpr COLORREF colors[] = {
		RGB(200, 200, 200), RGB(0, 0, 0), RGB(153, 180, 209), RGB(191, 205, 219), RGB(240, 240, 240), RGB(255, 255, 255), RGB(100, 100, 100), RGB(0, 0, 0), RGB(0, 0, 0), RGB(0, 0, 0),
		RGB(180, 180, 180), RGB(244, 247, 252), RGB(171, 171, 171), RGB(0, 120, 215), RGB(255, 255, 255), RGB(240, 240, 240), RGB(160, 160, 160), RGB(109, 109, 109), RGB(0, 0, 0), RGB(0, 0, 0),
		RGB(255, 255, 255), RGB(105, 105, 105), RGB(227, 227, 227), RGB(0, 0, 0), RGB(255, 255, 225), 0, RGB(0, 102, 204), RGB(185, 209, 234), RGB(215, 228, 242), RGB(0, 120, 215), RGB(240, 240, 240)};
	return index >= 0 && index < static_cast<int>(std::size(colors)) ? colors[index] : 0;
#endif
}

HBRUSH WINAPI QS_GetSysColorBrush(int index)
{
	const std::lock_guard<std::recursive_mutex> lock(Tables());
	static std::array<HBRUSH, COLOR_MENUBAR + 1> brushes{};
	if(index < 0 || index > COLOR_MENUBAR)
		return nullptr;
	HBRUSH &brush = brushes[index];
	const COLORREF color = QS_GetSysColor(index);
	if(!brush)
	{
		brush = QS_CreateSolidBrush(color);
		ObjectOf(brush)->keep = true;
	}
	Get<BrushObject>(brush)->color = color;
	return brush;
}

decltype(&QS_GetSysColor) qsGetSysColor = QS_GetSysColor;
decltype(&QS_GetSysColorBrush) qsGetSysColorBrush = QS_GetSysColorBrush;

/////////////////////////////////////////////////////////////////////////////
// Regions

HRGN WINAPI QS_CreateRectRgn(int x1, int y1, int x2, int y2) { return MakeRgn(QRect(std::min(x1, x2), std::min(y1, y2), std::abs(x2 - x1), std::abs(y2 - y1))); }
HRGN WINAPI QS_CreateRectRgnIndirect(const RECT *rect) { return QS_CreateRectRgn(rect->left, rect->top, rect->right, rect->bottom); }

HRGN WINAPI QS_CreatePolygonRgn(const POINT *points, int count, int mode)
{
	QPolygon shape;
	for(int i = 0; i < count; i++)
		shape << Q(points[i]);
	return MakeRgn(QRegion(shape, mode == WINDING ? Qt::WindingFill : Qt::OddEvenFill));
}

BOOL WINAPI QS_SetRectRgn(HRGN region, int x1, int y1, int x2, int y2) { return SetRegion(region, QRect(std::min(x1, x2), std::min(y1, y2), std::abs(x2 - x1), std::abs(y2 - y1))); }

int WINAPI QS_CombineRgn(HRGN target, HRGN a, HRGN b, int mode)
{
	const QRegion first = RegionOf(a), second = RegionOf(b);
	const QRegion result = mode == RGN_AND ? first & second : mode == RGN_OR ? first | second : mode == RGN_XOR ? first ^ second : mode == RGN_DIFF ? first - second : first;
	return SetRegion(target, result) ? RegionKind(result) : ERROR;
}

int WINAPI QS_OffsetRgn(HRGN region, int x, int y)
{
	const QRegion moved = RegionOf(region).translated(x, y);
	return SetRegion(region, moved) ? RegionKind(moved) : ERROR;
}

int WINAPI QS_GetRgnBox(HRGN region, LPRECT rect)
{
	const QRegion shape = RegionOf(region);
	*rect = shape.isEmpty() ? RECT{} : R(shape.boundingRect());
	return Get<RegionObject>(region) ? RegionKind(shape) : ERROR;
}

BOOL WINAPI QS_PtInRegion(HRGN region, int x, int y) { return RegionOf(region).contains(QPoint(x, y)); }
BOOL WINAPI QS_EqualRgn(HRGN a, HRGN b) { return RegionOf(a) == RegionOf(b); }

DWORD WINAPI QS_GetRegionData(HRGN region, DWORD size, LPRGNDATA data)
{
	const QRegion shape = RegionOf(region);
	const DWORD count = static_cast<DWORD>(shape.rectCount()), wanted = static_cast<DWORD>(sizeof(RGNDATAHEADER) + count * sizeof(RECT));
	if(!data)
		return wanted;
	if(size < wanted)
		return 0;
	data->rdh = {sizeof(RGNDATAHEADER), RDH_RECTANGLES, count, static_cast<DWORD>(count * sizeof(RECT)), count ? R(shape.boundingRect()) : RECT{}};
	auto *rects = reinterpret_cast<RECT *>(data->Buffer);
	for(const QRect &rect : shape)
		*rects++ = R(rect);
	return wanted;
}

/////////////////////////////////////////////////////////////////////////////
// Bitmaps

HBITMAP WINAPI QS_CreateDIBSection(HDC, const BITMAPINFO *info, UINT, void **bits, HANDLE, DWORD)
{
	const BITMAPINFOHEADER &head = info->bmiHeader;
	if(!Known(head.biBitCount) || head.biWidth <= 0 || !head.biHeight)
		return nullptr;
	auto bitmap = NewBitmap(head.biWidth, std::abs(head.biHeight), head.biBitCount);
	bitmap->section = true;
	bitmap->upward = head.biHeight > 0;
	bitmap->palette = PaletteOf(info);
	if(!bitmap->bits)
		return nullptr;
	if(bits)
		*bits = bitmap->bits;
	return static_cast<HBITMAP>(Register(std::move(bitmap)));
}

HBITMAP WINAPI QS_CreateCompatibleBitmap(HDC, int width, int height)
{
	auto bitmap = NewBitmap(std::abs(width), std::abs(height), 32);
	return bitmap->bits ? static_cast<HBITMAP>(Register(std::move(bitmap))) : nullptr;
}

HBITMAP WINAPI QS_CreateBitmap(int width, int height, UINT, UINT depth, const void *data)
{
	auto bitmap = NewBitmap(width, height, Known(depth) ? depth : 32);
	if(!bitmap->bits)
		return nullptr;
	if(depth == 1)
		bitmap->palette = {0xFF000000u, 0xFFFFFFFFu};
	// Строки в памяти выровнены по два байта, а не по четыре
	const size_t line = (static_cast<size_t>(width) * depth + 15) / 16 * 2;
	for(int y = 0; data && y < height; y++)
		std::memcpy(bitmap->Row(y), static_cast<const uchar *>(data) + y * line, std::min<size_t>(line, bitmap->stride));
	return static_cast<HBITMAP>(Register(std::move(bitmap)));
}

LONG WINAPI QS_GetBitmapBits(HBITMAP handle, LONG size, LPVOID data)
{
	const auto *bitmap = Get<BitmapObject>(handle);
	if(!bitmap)
		return 0;
	const LONG line = (bitmap->size.width() * bitmap->depth + 15) / 16 * 2, all = line * bitmap->size.height();
	LONG done = 0;
	for(int y = 0; data && y < bitmap->size.height() && done < size; y++)
	{
		const LONG part = std::min(line, size - done);
		std::memcpy(static_cast<uchar *>(data) + done, bitmap->Row(y), part);
		done += part;
	}
	return data ? done : all;
}

int WINAPI QS_SetDIBits(HDC, HBITMAP handle, UINT start, UINT lines, const void *bits, const BITMAPINFO *info, UINT)
{
	auto *bitmap = Get<BitmapObject>(handle);
	const QImage given = bitmap ? ReadPicture(info, bits, start, lines) : QImage();
	if(given.isNull())
		return 0;
	// Номера строк считаются от края, с которого картинка начинается в памяти
	const int top = info->bmiHeader.biHeight > 0 ? bitmap->size.height() - static_cast<int>(start) - given.height() : static_cast<int>(start);
	QImage placed(bitmap->size, QImage::Format_ARGB32);
	const QRect part = QRect(0, top, given.width(), given.height()) & placed.rect();
	for(int y = part.top(); y <= part.bottom(); y++)
		std::memcpy(placed.scanLine(y), given.constScanLine(y - top), part.width() * sizeof(QRgb));
	bitmap->Put(placed, part);
	return given.height();
}

int WINAPI QS_GetDIBits(HDC, HBITMAP handle, UINT start, UINT lines, LPVOID bits, LPBITMAPINFO info, UINT)
{
	const auto *bitmap = Get<BitmapObject>(handle);
	if(!bitmap)
		return 0;
	BITMAPINFOHEADER &head = info->bmiHeader;
	if(!bits)
	{
		head.biWidth = bitmap->size.width();
		head.biHeight = bitmap->size.height();
		head.biPlanes = 1;
		if(!head.biBitCount)
			head.biBitCount = static_cast<WORD>(bitmap->depth);
		head.biCompression = BI_RGB;
		head.biSizeImage = static_cast<DWORD>(StrideOf(head.biWidth, head.biBitCount) * bitmap->size.height());
		return bitmap->size.height();
	}
	if(!Known(head.biBitCount))
		return 0;
	const QImage image = bitmap->Picture();
	BitmapObject target;
	const int high = std::abs(head.biHeight), count = std::min<int>(lines, image.height() - static_cast<int>(start));
	target.size = QSize(head.biWidth, std::max(count, 0));
	target.depth = head.biBitCount;
	target.stride = StrideOf(head.biWidth, head.biBitCount);
	target.upward = head.biHeight > 0;
	target.bits = static_cast<uchar *>(bits);
	target.palette = PaletteOf(info);
	const int top = target.upward ? high - static_cast<int>(start) - count : static_cast<int>(start);
	target.Put(image.copy(0, top, head.biWidth, std::max(count, 0)), QRect(QPoint(), target.size));
	target.bits = nullptr;   // память программы
	return std::max(count, 0);
}

HBITMAP WINAPI QS_LoadBitmap(HINSTANCE instance, LPCWSTR name)
{
	const auto [data, size] = Resource(instance, name, RT_BITMAP);
	if(!data || size < sizeof(BITMAPINFOHEADER))
		return nullptr;
	const auto *info = reinterpret_cast<const BITMAPINFO *>(data);
	const size_t colors = info->bmiHeader.biBitCount > 8 ? 0 : info->bmiHeader.biClrUsed ? info->bmiHeader.biClrUsed : size_t(1) << info->bmiHeader.biBitCount;
	const QImage image = ReadPicture(info, data + info->bmiHeader.biSize + colors * 4, 0, std::abs(info->bmiHeader.biHeight));
	if(image.isNull())
		return nullptr;
	const HBITMAP bitmap = QS_CreateCompatibleBitmap(nullptr, image.width(), image.height());
	Get<BitmapObject>(bitmap)->Put(image, image.rect());
	return bitmap;
}

/////////////////////////////////////////////////////////////////////////////
// Icons and cursors

HICON WINAPI QS_LoadIcon(HINSTANCE instance, LPCWSTR name) { return static_cast<HICON>(LoadShared(instance, name, false, QS_GetSystemMetrics(SM_CXICON))); }
HCURSOR WINAPI QS_LoadCursor(HINSTANCE instance, LPCWSTR name) { return static_cast<HCURSOR>(LoadShared(instance, name, true, QS_GetSystemMetrics(SM_CXCURSOR))); }

HANDLE WINAPI QS_LoadImage(HINSTANCE instance, LPCWSTR name, UINT type, int width, int, UINT)
{
	if(type == IMAGE_BITMAP)
		return QS_LoadBitmap(instance, name);
	const bool cursor = type == IMAGE_CURSOR;
	return LoadShared(instance, name, cursor, width ? width : QS_GetSystemMetrics(cursor ? SM_CXCURSOR : SM_CXICON));
}

BOOL WINAPI QS_DestroyIcon(HICON icon)
{
	if(Get<IconObject>(icon))
		return Remove(icon);
#ifdef _WIN32
	return ::DestroyIcon(icon);
#else
	return FALSE;
#endif
}

BOOL WINAPI QS_GetIconInfo(HICON icon, PICONINFO info)
{
	const QImage image = ImageOf(icon);
	if(image.isNull())
		return FALSE;
	const auto *object = Get<IconObject>(icon);
	*info = {object ? !object->cursor : TRUE, static_cast<DWORD>(object ? object->spot.x() : 0), static_cast<DWORD>(object ? object->spot.y() : 0)};
	info->hbmColor = QS_CreateCompatibleBitmap(nullptr, image.width(), image.height());
	Get<BitmapObject>(info->hbmColor)->Put(image, image.rect());
	info->hbmMask = QS_CreateBitmap(image.width(), image.height(), 1, 1, nullptr);
	QImage mask(image.size(), QImage::Format_ARGB32);
	for(int y = 0; y < image.height(); y++)
	{
		for(int x = 0; x < image.width(); x++)
			mask.setPixel(x, y, qAlpha(image.pixel(x, y)) ? 0xFF000000u : 0xFFFFFFFFu);
	}
	Get<BitmapObject>(info->hbmMask)->Put(mask, mask.rect());
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Icon lists

HIMAGELIST WINAPI QS_ImageList_Create(int cx, int cy, UINT flags, int, int)
{
	const auto list = Make<HIMAGELIST, IconListObject>();
	auto &object = *Get<IconListObject>(list);
	object.size = QSize(cx, cy);
	object.flags = flags;
	return list;
}

BOOL WINAPI QS_ImageList_Destroy(HIMAGELIST list) { return Get<IconListObject>(list) && Remove(list); }

int WINAPI QS_ImageList_GetImageCount(HIMAGELIST list)
{
	const auto *object = Get<IconListObject>(list);
	return object ? static_cast<int>(object->images.size()) : 0;
}

BOOL WINAPI QS_ImageList_SetImageCount(HIMAGELIST list, UINT count)
{
	auto *object = Get<IconListObject>(list);
	if(object)
		object->images.resize(count);
	return object != nullptr;
}

int WINAPI QS_ImageList_Add(HIMAGELIST list, HBITMAP image, HBITMAP mask)
{
	auto *object = Get<IconListObject>(list);
	return object ? Cut(*object, Strip(image, mask, CLR_NONE), -1) : -1;
}

int WINAPI QS_ImageList_AddMasked(HIMAGELIST list, HBITMAP image, COLORREF mask)
{
	auto *object = Get<IconListObject>(list);
	return object ? Cut(*object, Strip(image, nullptr, mask), -1) : -1;
}

BOOL WINAPI QS_ImageList_Replace(HIMAGELIST list, int index, HBITMAP image, HBITMAP mask)
{
	auto *object = Get<IconListObject>(list);
	return object && index >= 0 && Cut(*object, Strip(image, mask, CLR_NONE), index) >= 0;
}

int WINAPI QS_ImageList_ReplaceIcon(HIMAGELIST list, int index, HICON icon)
{
	auto *object = Get<IconListObject>(list);
	QImage image = ImageOf(icon).convertToFormat(QImage::Format_ARGB32);
	if(!object || image.isNull() || index >= static_cast<int>(object->images.size()))
		return -1;
	if(image.size() != object->size)
		image = image.scaled(object->size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	if(index < 0)
	{
		index = static_cast<int>(object->images.size());
		object->images.emplace_back();
	}
	object->images[index] = image;
	return index;
}

BOOL WINAPI QS_ImageList_Remove(HIMAGELIST list, int index)
{
	auto *object = Get<IconListObject>(list);
	if(!object || index >= static_cast<int>(object->images.size()))
		return FALSE;
	if(index < 0)
		object->images.clear();
	else
		object->images.erase(object->images.begin() + index);
	return TRUE;
}

BOOL WINAPI QS_ImageList_GetIconSize(HIMAGELIST list, int *width, int *height)
{
	const auto *object = Get<IconListObject>(list);
	if(!object)
		return FALSE;
	*width = object->size.width();
	*height = object->size.height();
	return TRUE;
}

BOOL WINAPI QS_ImageList_SetIconSize(HIMAGELIST list, int cx, int cy)
{
	auto *object = Get<IconListObject>(list);
	if(!object)
		return FALSE;
	object->size = QSize(cx, cy);
	object->images.clear();
	return TRUE;
}

COLORREF WINAPI QS_ImageList_SetBkColor(HIMAGELIST list, COLORREF color)
{
	auto *object = Get<IconListObject>(list);
	return object ? std::exchange(object->back, color) : CLR_NONE;
}

COLORREF WINAPI QS_ImageList_GetBkColor(HIMAGELIST list)
{
	const auto *object = Get<IconListObject>(list);
	return object ? object->back : CLR_NONE;
}

BOOL WINAPI QS_ImageList_SetOverlayImage(HIMAGELIST list, int image, int overlay)
{
	auto *object = Get<IconListObject>(list);
	if(!object || overlay < 1 || overlay >= static_cast<int>(std::size(object->overlay)))
		return FALSE;
	object->overlay[overlay] = image;
	return TRUE;
}

HICON WINAPI QS_ImageList_GetIcon(HIMAGELIST list, int index, UINT)
{
	const QImage image = ListImage(list, index);
	if(image.isNull())
		return nullptr;
	auto icon = std::make_unique<IconObject>();
	icon->image = image;
	return static_cast<HICON>(Register(std::move(icon)));
}

BOOL WINAPI QS_ImageList_GetImageInfo(HIMAGELIST list, int index, IMAGEINFO *info)
{
	const auto *object = Get<IconListObject>(list);
	if(!object || index < 0 || index >= static_cast<int>(object->images.size()))
		return FALSE;
	*info = {};
	info->rcImage = {0, 0, object->size.width(), object->size.height()};
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Picture files

bool WINAPI QS_ReadImage(const void *data, size_t size, double scaling, int spriteWidth, int spriteHeight, int &width, int &height, std::vector<DWORD> &points)
{
	QImage image = QImage::fromData(static_cast<const uchar *>(data), static_cast<int>(size)).convertToFormat(QImage::Format_ARGB32);
	if(image.isNull())
		return false;
	if(scaling != 1.0)
	{
		if(spriteWidth <= 0 || spriteHeight <= 0)
		{
			spriteWidth = image.width();
			spriteHeight = image.height();
		}
		// На крупных экранах точки остаются чёткими
		const auto mode = scaling >= 1.5 ? Qt::FastTransformation : Qt::SmoothTransformation;
		const QSize part(qRound(spriteWidth * scaling), qRound(spriteHeight * scaling));
		QImage result(image.width() / spriteWidth * part.width(), image.height() / spriteHeight * part.height(), QImage::Format_ARGB32_Premultiplied);
		result.fill(Qt::transparent);
		QPainter p(&result);
		p.setCompositionMode(QPainter::CompositionMode_Source);
		for(int y = 0; y < image.height() / spriteHeight; y++)
		{
			for(int x = 0; x < image.width() / spriteWidth; x++)
				p.drawImage(x * part.width(), y * part.height(), image.copy(x * spriteWidth, y * spriteHeight, spriteWidth, spriteHeight).convertToFormat(QImage::Format_ARGB32_Premultiplied).scaled(part, Qt::IgnoreAspectRatio, mode));
		}
		p.end();
		image = result.convertToFormat(QImage::Format_ARGB32);
	}
	width = image.width();
	height = image.height();
	points.resize(static_cast<size_t>(width) * height);
	for(int y = 0; y < height; y++)
		std::memcpy(points.data() + static_cast<size_t>(y) * width, image.constScanLine(y), width * sizeof(DWORD));
	return true;
}

void WINAPI QS_DrawImage(HDC dc, const RECT *rect, const DWORD *points, int width, int height)
{
	DrawContext *d = ContextOf(dc);
	const QRect place = Q(*rect);
	if(!d || !d->Drawable() || place.isEmpty())
		return;
	const QImage image(reinterpret_cast<const uchar *>(points), width, height, width * 4, QImage::Format_ARGB32);
	d->Painter().drawImage(place.topLeft() + d->Shift(), image.size() == place.size() ? image : image.convertToFormat(QImage::Format_ARGB32_Premultiplied).scaled(place.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
	d->Touch(place.translated(d->Shift()));
}
