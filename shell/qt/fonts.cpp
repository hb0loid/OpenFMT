/*
 * fonts.cpp
 * ---------
 * Purpose: Fonts of the program and their measures. Line heights are read from the font files the way GDI does it, so the windows keep their sizes.
 * Authors: OpenFMT
 */

#include "objects.h"
#include "draw.h"
#include "theme.h"

#include <QtGui/QFontDatabase>
#include <QtGui/QRawFont>

namespace qs
{

namespace
{

struct Table
{
	explicit Table(const QByteArray &source) : data(source) {}
	quint8 Byte(qsizetype at) const { return at >= 0 && at < data.size() ? static_cast<quint8>(data[at]) : 0; }
	quint16 Word(qsizetype at) const { return static_cast<quint16>(Byte(at) << 8 | Byte(at + 1)); }
	qint16 Short(qsizetype at) const { return static_cast<qint16>(Word(at)); }
	quint32 Long(qsizetype at) const { return static_cast<quint32>(Word(at)) << 16 | Word(at + 2); }
	QByteArray data;
};

// Мерки файла шрифта, нужные для высоты строки
struct Measures
{
	int em = 0, ascent = 0, descent = 0, gap = 0, average = 0, widest = 0, weight = 400, sides[2] = {};
	bool fixed = false;
	std::map<int, std::pair<int, int>> exact;   // размер → высота над линией букв и под ней (таблица VDMX)

	explicit Measures(const QRawFont &font)
	{
		const Table head(font.fontTable("head")), os2(font.fontTable("OS/2")), hhea(font.fontTable("hhea")), post(font.fontTable("post")), vdmx(font.fontTable("VDMX"));
		em = head.Word(18);
		const int up = hhea.Short(4), down = -hhea.Short(6), lineGap = hhea.Short(8);
		ascent = os2.Word(74);
		descent = os2.Word(76);
		if(ascent + descent == 0)
		{
			ascent = up;
			descent = down;
		}
		gap = std::max(0, lineGap - (ascent + descent - up - down));
		average = os2.Short(2);
		widest = hhea.Word(10);
		sides[0] = hhea.Short(12);
		sides[1] = hhea.Short(14);
		if(const int given = os2.Word(4))
			weight = given;
		fixed = post.Long(12) != 0;
		// Часть размеров создатель шрифта задал поимённо
		const int ratios = vdmx.Word(4);
		for(int i = 0; i < ratios; i++)
		{
			const int at = 6 + i * 4, x = vdmx.Byte(at + 1), low = vdmx.Byte(at + 2), high = vdmx.Byte(at + 3);
			// Наборы не для латиницы (первый байт 0) Windows не берёт
			if(!vdmx.Byte(at) || !((x == 0 && low == 0 && high == 0) || (x == 1 && low <= 1 && high >= 1)))
				continue;
			const int group = vdmx.Word(6 + ratios * 4 + i * 2), count = vdmx.Word(group);
			for(int k = 0; k < count; k++)
			{
				const int entry = group + 4 + k * 6;
				exact[vdmx.Word(entry)] = {vdmx.Short(entry + 2), -vdmx.Short(entry + 4)};
			}
			break;
		}
	}

	int Scale(int value, int size) const { return em ? static_cast<int>((qint64(value) * size * 2 + em) / (em * 2)) : 0; }

	std::pair<int, int> Line(int size) const
	{
		const auto found = exact.find(size);
		return found != exact.end() ? found->second : std::pair(Scale(ascent, size), Scale(descent, size));
	}
};

// Мерки для шрифтов, которые отдаются Qt
std::map<QString, FontLines> &KnownLines()
{
	static std::map<QString, FontLines> known;
	return known;
}

// Имя шрифта, который система даёт на месте запрошенного
QString Family(const LOGFONTW &log)
{
	const QString asked = S(log.lfFaceName);
#ifdef _WIN32
	// Замены имён («MS Shell Dlg») и выбор по набору знаков знает только Windows
	const HDC dc = ::CreateCompatibleDC(nullptr);
	const HFONT font = ::CreateFontIndirectW(&log);
	const HGDIOBJ old = ::SelectObject(dc, font);
	QString family = asked;
	TEXTMETRICW metrics{};
	::GetTextMetricsW(dc, &metrics);
	const UINT size = (metrics.tmPitchAndFamily & (TMPF_TRUETYPE | TMPF_VECTOR)) ? ::GetOutlineTextMetricsW(dc, 0, nullptr) : 0;
	if(size)
	{
		std::vector<char> data(size);
		auto *outline = reinterpret_cast<OUTLINETEXTMETRICW *>(data.data());
		if(::GetOutlineTextMetricsW(dc, size, outline) && outline->otmpFamilyName)
			family = S(reinterpret_cast<const wchar_t *>(data.data() + reinterpret_cast<size_t>(outline->otmpFamilyName)));
	} else
	{
		family = QStringLiteral("Microsoft Sans Serif");   // точечные шрифты Qt не рисует
	}
	::SelectObject(dc, old);
	::DeleteObject(font);
	::DeleteDC(dc);
	return family;
#else
	if(!asked.isEmpty() && QFontDatabase::hasFamily(asked))
		return asked;
	const bool fixed = (log.lfPitchAndFamily & 3) == FIXED_PITCH || asked.startsWith(QLatin1String("Courier")) || asked == QLatin1String("Consolas");
	// Окна размечены под Segoe UI, у этого шрифта ширина букв та же
	static const QString close = QStringLiteral("Noto Sans Display");
	if(!fixed && QFontDatabase::hasFamily(close))
		return close;
	return QFontDatabase::systemFont(fixed ? QFontDatabase::FixedFont : QFontDatabase::GeneralFont).family();
#endif
}

bool OnGui() { return !G().thread || ::GetCurrentThreadId() == G().thread; }

// Шрифты Qt между потоками не делятся: у каждого потока свои. Набор закончившегося потока достаётся следующему
using Faces = std::map<std::string, FontFace>;
Faces &ThreadFaces()
{
	static std::vector<std::unique_ptr<Faces>> spare;
	struct Holder
	{
		std::unique_ptr<Faces> faces;
		Holder()
		{
			const std::lock_guard<std::recursive_mutex> lock(Tables());
			if(spare.empty())
			{
				faces = std::make_unique<Faces>();
			} else
			{
				faces = std::move(spare.back());
				spare.pop_back();
			}
		}
		~Holder()
		{
			const std::lock_guard<std::recursive_mutex> lock(Tables());
			spare.push_back(std::move(faces));
		}
	};
	if(OnGui())
	{
		static Faces *faces = new Faces;
		return *faces;
	}
	static thread_local Holder holder;
	return *holder.faces;
}

FontFace &InfoOf(HFONT handle)
{
	const bool gui = OnGui();
	auto *object = Get<FontObject>(handle);
	if(!object)
		object = Get<FontObject>(QS_GetStockObject(DEFAULT_GUI_FONT));
	if(gui && object->face)
		return *object->face;
	// Хвост имени после нуля — мусор, в ключ он попасть не должен
	LOGFONTW log = object->log;
	log.lfFaceName[LF_FACESIZE - 1] = L'\0';
	const int length = ::lstrlenW(log.lfFaceName);
	std::fill(log.lfFaceName + length, log.lfFaceName + LF_FACESIZE, L'\0');
	FontFace &info = ThreadFaces()[std::string(reinterpret_cast<const char *>(&log), sizeof(log))];
	if(gui)
		object->face = &info;
	if(info.height)
		return info;
	info.family = Family(log);
	// Знаки, которых в шрифте нет (▶ и подобные), берутся из второго
	info.font = QFont(QStringList{info.family, QStringLiteral("Segoe UI Symbol")});
	info.font.setWeight(static_cast<QFont::Weight>(log.lfWeight ? std::clamp<int>(log.lfWeight, 1, 1000) : 400));
	info.font.setItalic(log.lfItalic != 0);
	info.font.setUnderline(log.lfUnderline != 0);
	info.font.setStrikeOut(log.lfStrikeOut != 0);
	info.font.setKerning(false);
	info.font.setHintingPreference(QFont::PreferFullHinting);
	if(log.lfQuality == NONANTIALIASED_QUALITY)
		info.font.setStyleStrategy(QFont::NoAntialias);
	info.font.setPixelSize(16);
	const Measures measures(QRawFont::fromFont(info.font));
	const bool raster = !::lstrcmpiW(log.lfFaceName, L"System");
	int size = raster ? 13 : -log.lfHeight;
	if(!size)
		size = QS_GetDeviceCaps(MeasureDC(), LOGPIXELSY) / 6;
	std::pair<int, int> own = raster ? std::pair(13, 3) : std::pair(0, 0);
	if(size < 0)
	{
		// Положительная высота — это вся строка
		const int line = -size, all = std::max(1, measures.ascent + measures.descent);
		size = std::max(1, static_cast<int>((qint64(line) * measures.em * 2 + all) / (all * 2)));
		if(measures.exact.empty())
		{
			own = {(line * measures.ascent * 2 + all) / (all * 2), (line * measures.descent * 2 + all) / (all * 2)};
		} else
		{
			int before = 0;
			for(const auto &[pixels, parts] : measures.exact)
			{
				const int height = parts.first + parts.second;
				if(height > line)
					break;
				if(height != before)
					size = pixels;
				before = height;
				if(height == line)
					break;
			}
		}
	}
	size = std::max(size, 1);
	// Вместо точечного шрифта этот берётся в тех же размерах, а мелких у того всего два
	if(info.family == QLatin1String("Microsoft Sans Serif") && ::lstrcmpiW(log.lfFaceName, L"Microsoft Sans Serif") && size < 16)
		size = size < 13 ? 11 : 13;
	info.font.setPixelSize(size);
#ifndef _WIN32
	// Шрифт системы шире того, под который размечены окна, — сузить до него
	if(!measures.fixed && info.family != S(log.lfFaceName))
	{
		QFont probe(info.font);
		probe.setPixelSize(200);
		const qreal width = QFontMetricsF(probe).horizontalAdvance(QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz")) / 52;
		if(const int stretch = static_cast<int>(200 * 55.3 / std::max(width, 1.0)); stretch < 98)
			info.font.setStretch(std::max(stretch, 80));
	}
#endif
	const auto [above, below] = own.first ? own : measures.Line(size);
	// Жирного начертания у шрифта может не быть, тогда буквы утолщаются на точку
	const bool thickened = log.lfWeight > 550 && log.lfWeight - measures.weight > 150;
	const int weight = thickened || raster ? 700 : measures.weight;
	info.font.setWeight(static_cast<QFont::Weight>(std::clamp(weight, 1, 1000)));
	info.metrics = std::make_unique<QFontMetrics>(info.font);
	info.ascent = above ? above : info.metrics->ascent();
	info.height = std::max(1, above + below ? above + below : info.metrics->height());
	TEXTMETRICW &metrics = info.system;
	metrics = {};
	metrics.tmHeight = info.height;
	metrics.tmAscent = info.ascent;
	metrics.tmDescent = info.height - info.ascent;
	metrics.tmInternalLeading = info.height - size;
	metrics.tmExternalLeading = measures.Scale(measures.gap, size);
	metrics.tmAveCharWidth = std::max(1, measures.average ? measures.Scale(measures.average, size) + (thickened ? 1 : 0) : info.metrics->averageCharWidth());
	metrics.tmMaxCharWidth = std::max(1, measures.Scale(measures.widest, size));
	metrics.tmWeight = weight;
	metrics.tmDigitizedAspectX = metrics.tmDigitizedAspectY = QS_GetDeviceCaps(MeasureDC(), LOGPIXELSY);
	metrics.tmFirstChar = L' ';
	metrics.tmLastChar = 0xFFFC;
	metrics.tmDefaultChar = 0x1F;
	metrics.tmBreakChar = L' ';
	metrics.tmItalic = log.lfItalic;
	metrics.tmUnderlined = log.lfUnderline;
	metrics.tmStruckOut = log.lfStrikeOut;
	metrics.tmPitchAndFamily = static_cast<BYTE>((measures.fixed ? 0 : TMPF_FIXED_PITCH) | TMPF_VECTOR | TMPF_TRUETYPE | (measures.fixed ? FF_MODERN : FF_SWISS));
	metrics.tmCharSet = log.lfCharSet == DEFAULT_CHARSET ? ANSI_CHARSET : log.lfCharSet;
	for(int i = 0; i < 2; i++)
		info.sides[i] = measures.em ? static_cast<float>(measures.sides[i]) * size / measures.em : 0.0f;
	info.narrow.fill(-1);
	if(gui)
		KnownLines()[info.font.key()] = {info.height, info.ascent};
	return info;
}

}  // namespace

FontFace &FaceOf(HFONT font) { return InfoOf(font); }
QFont FontOf(HFONT font) { return InfoOf(font).font; }
int FontHeight(HFONT font) { return InfoOf(font).height; }

int BaseWidth(HFONT font)
{
	SIZE extent{};
	const HDC dc = MeasureDC();
	const HGDIOBJ old = QS_SelectObject(dc, font ? font : QS_GetStockObject(SYSTEM_FONT));
	QS_GetTextExtentPoint32(dc, L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", 52, &extent);
	QS_SelectObject(dc, old);
	return (extent.cx / 26 + 1) / 2;
}

FontLines LinesOf(const QFont &font)
{
	const auto found = KnownLines().find(font.key());
	if(found != KnownLines().end())
		return found->second;
	const QFontMetrics metrics(font);
	return {metrics.height(), metrics.ascent()};
}

}  // namespace qs

using namespace qs;

HFONT WINAPI QS_CreateFontIndirect(const LOGFONTW *log) { return static_cast<HFONT>(Register(std::make_unique<FontObject>(*log))); }

HFONT WINAPI QS_CreateFont(int height, int width, int escapement, int orientation, int weight, DWORD italic, DWORD underline, DWORD strikeOut, DWORD charSet, DWORD outPrecision, DWORD clipPrecision, DWORD quality, DWORD pitch, LPCWSTR face)
{
	LOGFONTW log{height, width, escapement, orientation, weight, static_cast<BYTE>(italic), static_cast<BYTE>(underline), static_cast<BYTE>(strikeOut), static_cast<BYTE>(charSet), static_cast<BYTE>(outPrecision), static_cast<BYTE>(clipPrecision), static_cast<BYTE>(quality), static_cast<BYTE>(pitch)};
	::lstrcpynW(log.lfFaceName, face ? face : L"", LF_FACESIZE);
	return QS_CreateFontIndirect(&log);
}
