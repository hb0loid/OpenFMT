/*
 * theme.cpp
 * ---------
 * Purpose: Colours, fonts, pictures and shapes shared by all controls of the layer.
 * Authors: OpenFMT
 */

#include "theme.h"
#include "draw.h"

#include <QPainterPath>
#include <QtGui/QFontMetrics>
#include <QtGui/QPixmapCache>
#include <QtWidgets/QProxyStyle>
#include <QtWidgets/QStyleFactory>
#include <QtWidgets/QStyleOption>
#include <QtWidgets/QMenu>

#include <algorithm>

namespace qs
{

/////////////////////////////////////////////////////////////////////////////
// Conversions

QColor ColorOf(COLORREF color) { return QColor(GetRValue(color), GetGValue(color), GetBValue(color)); }

QColor SysColor(int index) { return ColorOf(::GetSysColor(index)); }

QRegion RegionOf(HRGN region)
{
	const DWORD size = ::GetRegionData(region, 0, nullptr);
	if(!size)
		return {};
	std::vector<BYTE> buffer(size);
	auto *data = reinterpret_cast<RGNDATA *>(buffer.data());
	::GetRegionData(region, size, data);
	const RECT *rects = reinterpret_cast<const RECT *>(data->Buffer);
	QList<QRect> list;
	list.reserve(data->rdh.nCount);
	for(DWORD i = 0; i < data->rdh.nCount; i++)
		list.push_back(Q(rects[i]));
	QRegion result;
	result.setRects(list);
	return result;
}

HRGN MakeRgn(const QRegion &region)
{
	const HRGN result = ::CreateRectRgn(0, 0, 0, 0);
	for(const QRect &rect : region)
	{
		const HRGN part = ::CreateRectRgn(rect.left(), rect.top(), rect.left() + rect.width(), rect.top() + rect.height());
		::CombineRgn(result, result, part, RGN_OR);
		::DeleteObject(part);
	}
	return result;
}

namespace
{

// Мерки GDI для шрифтов, которые отдаются Qt
std::map<QString, FontLines> &KnownLines()
{
	static std::map<QString, FontLines> known;
	return known;
}

FontFace &InfoOf(HFONT font)
{
	static std::map<std::string, FontFace> cache;
	LOGFONTW log{};
	if(!font || !::GetObjectW(font, sizeof(log), &log))
	{
		font = static_cast<HFONT>(::GetStockObject(DEFAULT_GUI_FONT));
		::GetObjectW(font, sizeof(log), &log);
	}
	// Хвост имени после нуля — мусор, в ключ он попасть не должен
	const int length = ::lstrlenW(log.lfFaceName);
	std::fill(log.lfFaceName + length, log.lfFaceName + LF_FACESIZE, L'\0');
	FontFace &info = cache[std::string(reinterpret_cast<const char *>(&log), sizeof(log))];
	if(info.height)
		return info;
	const HDC dc = MeasureDC();
	const HGDIOBJ old = ::SelectObject(dc, font);
	TEXTMETRICW metrics{};
	::GetTextMetricsW(dc, &metrics);
	wchar_t face[LF_FACESIZE + 1]{};
	::GetTextFaceW(dc, LF_FACESIZE, face);
	QString family = S(face);
	// У подставных имён («MS Shell Dlg») настоящее знает только сам шрифт
	if(const UINT size = ::GetOutlineTextMetricsW(dc, 0, nullptr))
	{
		std::vector<char> data(size);
		auto *outline = reinterpret_cast<OUTLINETEXTMETRICW *>(data.data());
		if(::GetOutlineTextMetricsW(dc, size, outline) && outline->otmpFamilyName)
			family = S(reinterpret_cast<const wchar_t *>(data.data() + reinterpret_cast<size_t>(outline->otmpFamilyName)));
	}
	::SelectObject(dc, old);
	info.height = std::max<int>(metrics.tmHeight, 1);
	// Знаки, которых в шрифте нет (▶ и подобные), GDI берёт отсюда же
	info.font = QFont(QStringList{family, QStringLiteral("Segoe UI Symbol")});
	info.font.setPixelSize(std::max<int>(metrics.tmHeight - metrics.tmInternalLeading, 1));
	info.font.setWeight(static_cast<QFont::Weight>(std::clamp<int>(metrics.tmWeight, 1, 1000)));
	info.font.setItalic(metrics.tmItalic != 0);
	info.font.setUnderline(log.lfUnderline != 0);
	info.font.setStrikeOut(log.lfStrikeOut != 0);
	info.font.setKerning(false);
	info.font.setHintingPreference(QFont::PreferFullHinting);
	info.ascent = metrics.tmAscent;
	info.system = metrics;
	info.metrics = std::make_unique<QFontMetrics>(info.font);
	info.narrow.fill(-1);
	KnownLines()[info.font.key()] = {static_cast<int>(metrics.tmHeight), static_cast<int>(metrics.tmAscent)};
	return info;
}

}  // namespace

FontFace &FaceOf(HFONT font) { return InfoOf(font); }
QFont FontOf(HFONT font) { return InfoOf(font).font; }
int FontHeight(HFONT font) { return InfoOf(font).height; }

int BaseWidth(HFONT font)
{
	const HDC dc = MeasureDC();
	const HGDIOBJ old = ::SelectObject(dc, font ? font : ::GetStockObject(SYSTEM_FONT));
	SIZE extent{};
	::GetTextExtentPoint32W(dc, L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", 52, &extent);
	::SelectObject(dc, old);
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

QImage ImageOf(HICON icon) { return icon ? QImage::fromHICON(icon) : QImage(); }

QImage ImageOf(HBITMAP bitmap)
{
	if(!bitmap)
		return {};
	BITMAP info{};
	if(!::GetObjectW(bitmap, sizeof(info), &info) || info.bmWidth <= 0 || info.bmHeight == 0)
		return {};
	QImage image(info.bmWidth, std::abs(info.bmHeight), QImage::Format_ARGB32_Premultiplied);
	BITMAPINFO target{};
	target.bmiHeader.biSize = sizeof(target.bmiHeader);
	target.bmiHeader.biWidth = image.width();
	target.bmiHeader.biHeight = -image.height();
	target.bmiHeader.biPlanes = 1;
	target.bmiHeader.biBitCount = 32;
	if(!::GetDIBits(MeasureDC(), bitmap, 0, image.height(), image.bits(), &target, DIB_RGB_COLORS))
		return {};
	// Есть ли прозрачность и умножены ли на неё цвета, битмап не говорит: видно только по точкам
	bool alpha = false, straight = false;
	for(int y = 0; y < image.height() && info.bmBitsPixel == 32 && !straight; y++)
	{
		const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
		for(int x = 0; x < image.width(); x++)
		{
			const int a = qAlpha(line[x]);
			alpha |= a != 0;
			straight |= a != 0 && (qRed(line[x]) > a || qGreen(line[x]) > a || qBlue(line[x]) > a);
		}
	}
	if(!alpha)
		image.reinterpretAsFormat(QImage::Format_RGB32);
	else if(straight)
		image.reinterpretAsFormat(QImage::Format_ARGB32);
	return image;
}

QSize ListImageSize(HIMAGELIST list)
{
	int width = 0, height = 0;
	if(list)
		::ImageList_GetIconSize(list, &width, &height);
	return QSize(width, height);
}

// Перевод значка в картинку дороже всего остального рисования списка, поэтому он делается один раз.
// О переменах говорят сами вызовы ImageList_*: у программы они идут через слой
static QHash<HIMAGELIST, QHash<int, QImage>> listImages;

QImage ListImage(HIMAGELIST list, int index)
{
	if(!list || index < 0)
		return {};
	auto &known = listImages[list];
	if(const auto found = known.constFind(index); found != known.constEnd())
		return *found;
	const HICON icon = ::ImageList_GetIcon(list, index, ILD_TRANSPARENT);
	if(!icon)
		return {};
	const QImage image = QImage::fromHICON(icon);
	::DestroyIcon(icon);
	known.insert(index, image);
	return image;
}

QCursor CursorOf(HCURSOR cursor)
{
	static QHash<HCURSOR, QCursor> cache;
	if(cache.isEmpty())
	{
		static const struct
		{
			LPCWSTR id;
			Qt::CursorShape shape;
		} known[] = {
			{IDC_ARROW, Qt::ArrowCursor}, {IDC_IBEAM, Qt::IBeamCursor}, {IDC_WAIT, Qt::WaitCursor}, {IDC_CROSS, Qt::CrossCursor}, {IDC_UPARROW, Qt::UpArrowCursor},
			{IDC_SIZENWSE, Qt::SizeFDiagCursor}, {IDC_SIZENESW, Qt::SizeBDiagCursor}, {IDC_SIZEWE, Qt::SizeHorCursor}, {IDC_SIZENS, Qt::SizeVerCursor},
			{IDC_SIZEALL, Qt::SizeAllCursor}, {IDC_NO, Qt::ForbiddenCursor}, {IDC_HAND, Qt::PointingHandCursor}, {IDC_APPSTARTING, Qt::BusyCursor}, {IDC_HELP, Qt::WhatsThisCursor}};
		for(const auto &entry : known)
			cache.insert(::LoadCursorW(nullptr, entry.id), QCursor(entry.shape));
	}
	if(!cursor)
		return QCursor(Qt::BlankCursor);
	const auto found = cache.constFind(cursor);
	if(found != cache.constEnd())
		return *found;
	QCursor result(Qt::ArrowCursor);
	ICONINFO info{};
	if(::GetIconInfo(cursor, &info))
	{
		const QImage image = QImage::fromHICON(cursor);
		if(!image.isNull())
			result = QCursor(QPixmap::fromImage(image), info.xHotspot, info.yHotspot);
		if(info.hbmMask)
			::DeleteObject(info.hbmMask);
		if(info.hbmColor)
			::DeleteObject(info.hbmColor);
	}
	cache.insert(cursor, result);
	return result;
}

std::wstring StripMnemonic(const std::wstring &text)
{
	std::wstring result;
	for(size_t i = 0; i < text.size(); i++)
	{
		if(text[i] == L'&' && ++i == text.size())
			break;
		result += text[i];
	}
	return result;
}

wchar_t MnemonicOf(const std::wstring &text)
{
	for(size_t i = 0; i + 1 < text.size(); i++)
	{
		if(text[i] != L'&')
			continue;
		if(text[i + 1] != L'&')
			return static_cast<wchar_t>(reinterpret_cast<UINT_PTR>(::CharUpperW(reinterpret_cast<LPWSTR>(static_cast<UINT_PTR>(text[i + 1])))));
		i++;
	}
	return 0;
}

/////////////////////////////////////////////////////////////////////////////
// Colours

namespace
{

Palette palette;
int cues = -1;

QColor Mix(const QColor &a, const QColor &b, int percent)
{
	const auto part = [percent](int x, int y) { return x + (y - x) * percent / 100; };
	return QColor(part(a.red(), b.red()), part(a.green(), b.green()), part(a.blue(), b.blue()));
}

}  // namespace

const Palette &Colors()
{
	// Тёмная тема подменяет системные цвета на ходу
	static COLORREF known[2] = {CLR_INVALID, CLR_INVALID};
	const COLORREF now[2] = {::GetSysColor(COLOR_BTNFACE), ::GetSysColor(COLOR_WINDOW)};
	if(known[0] == now[0] && known[1] == now[1])
		return palette;
	known[0] = now[0];
	known[1] = now[1];
	Palette &c = palette;
	c.face = SysColor(COLOR_BTNFACE);
	c.field = SysColor(COLOR_WINDOW);
	c.text = SysColor(COLOR_BTNTEXT);
	c.border = SysColor(COLOR_BTNSHADOW);
	c.selection = SysColor(COLOR_HIGHLIGHT);
	c.selectionText = SysColor(COLOR_HIGHLIGHTTEXT);
	c.muted = SysColor(COLOR_GRAYTEXT);
	c.link = SysColor(COLOR_HOTLIGHT);
	c.tip = SysColor(COLOR_INFOBK);
	c.tipText = SysColor(COLOR_INFOTEXT);
	c.dark = c.face.lightness() < 128;
	// Полосу меню тёмная тема системному цвету не доверяет
	c.menu = c.dark ? c.face : SysColor(COLOR_MENUBAR);
	c.menuText = c.dark ? c.text : SysColor(COLOR_MENUTEXT);
	c.page = c.dark ? c.face : QColor(249, 249, 249);
	c.group = c.dark ? c.border : Mix(c.page, Qt::black, 13);
	if(c.dark)
	{
		c.button = QColor(38, 41, 46);
		c.buttonHot = QColor(48, 52, 59);
		c.buttonDown = c.selection;
		c.buttonBorder = QColor(60, 64, 72);
		c.accent = QColor(86, 118, 156);
		c.accentHot = QColor(108, 142, 182);
		c.track = QColor(50, 54, 60);
		c.tick = QColor(66, 70, 78);
		c.off = c.face;
		c.offBorder = c.track;
		c.arrow = QColor(150, 156, 166);
		c.arrowOff = QColor(84, 89, 98);
	} else
	{
		c.border = Mix(c.face, Qt::black, 28);
		c.button = Mix(c.face, Qt::white, 70);
		c.buttonHot = QColor(229, 241, 251);
		c.buttonDown = QColor(204, 228, 247);
		c.buttonBorder = Mix(c.face, Qt::black, 26);
		c.accent = QColor(0, 103, 192);
		c.accentHot = QColor(26, 125, 212);
		c.track = Mix(c.face, Qt::black, 18);
		c.tick = Mix(c.face, Qt::black, 34);
		c.off = c.page;
		c.offBorder = Mix(c.page, Qt::black, 9);
		c.arrow = QColor(84, 84, 84);
		c.arrowOff = QColor(172, 172, 172);
	}
	return c;
}

bool ShowCues()
{
	if(cues < 0)
	{
		BOOL always = FALSE;
		::SystemParametersInfoW(SPI_GETKEYBOARDCUES, 0, &always, 0);
		cues = always ? 1 : 0;
	}
	return cues > 0;
}

void SetCues(bool show)
{
	if(ShowCues() == show)
		return;
	cues = show ? 1 : 0;
	const auto tops = G().tops;
	for(Win *top : tops)
	{
		if(top->outer && top->Visible())
		{
			const auto widgets = top->outer->findChildren<QWidget *>();
			for(QWidget *widget : widgets)
			{
				if(const Win *win = FromWidget(widget); win && win->control)
					widget->update();
			}
			if(top->menuBar)
				top->menuBar->update();
		}
	}
}

/////////////////////////////////////////////////////////////////////////////
// Text

size_t NextWord(const wchar_t *text, size_t at, size_t end)
{
	const auto wide = [](wchar_t c) { return (c >= 0x2E80 && c < 0xA000) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFF00 && c < 0xFFF0); };
	// Эти знаки строку не начинают (точки, закрывающие скобки, малая кана) и не заканчивают (открывающие скобки)
	constexpr std::wstring_view notFirst = L"\u3001\u3002\uFF0C\uFF0E\uFF01\uFF1F\uFF1A\uFF1B\uFF09\uFF3D\u300D\u300F\u3011\u30FC\u30FB\u3005"
		L"\u3041\u3043\u3045\u3047\u3049\u3063\u3083\u3085\u3087\u30A1\u30A3\u30A5\u30A7\u30A9\u30C3\u30E3\u30E5\u30E7.,:;!?)]}%";
	constexpr std::wstring_view notLast = L"\uFF08\uFF3B\u300C\u300E\u3010([{";
	while(at < end && text[at] == L' ')
		at++;
	if(at < end)
		at++;
	while(at < end && text[at] != L' ' && !((wide(text[at - 1]) || wide(text[at])) && notFirst.find(text[at]) == notFirst.npos && notLast.find(text[at - 1]) == notLast.npos))
		at++;
	return at;
}

QSize LabelSize(HFONT font, const std::wstring &text, UINT flags, int width)
{
	const HDC dc = MeasureDC();
	const HGDIOBJ old = ::SelectObject(dc, font ? font : ::GetStockObject(DEFAULT_GUI_FONT));
	RECT rect{0, 0, width, 0};
	::DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, flags | DT_CALCRECT);
	::SelectObject(dc, old);
	return QSize(rect.right, rect.bottom);
}

namespace
{

// Строки ставятся по меркам GDI: высоту и линию букв Qt считает по-своему, и подписи съезжали бы на точку
class TextLayout
{
public:
	TextLayout(const QFont &font, UINT flags) : m_metrics(font), m_tab(flags & DT_EXPANDTABS ? std::max(1, m_metrics.averageCharWidth() * 8) : 0) {}

	int Width(const QString &text) const
	{
		if(!m_tab || !text.contains(QLatin1Char('\t')))
			return m_metrics.horizontalAdvance(text);
		int x = 0;
		for(qsizetype from = 0;;)
		{
			const qsizetype tab = text.indexOf(QLatin1Char('\t'), from);
			x += m_metrics.horizontalAdvance(text.mid(from, tab < 0 ? -1 : tab - from));
			if(tab < 0)
				return x;
			x = (x / m_tab + 1) * m_tab;
			from = tab + 1;
		}
	}

	void Draw(QPainter &p, int x, int baseline, const QString &text) const
	{
		if(!m_tab || !text.contains(QLatin1Char('\t')))
		{
			p.drawText(QPoint(x, baseline), text);
			return;
		}
		for(qsizetype from = 0;;)
		{
			const qsizetype tab = text.indexOf(QLatin1Char('\t'), from);
			p.drawText(QPoint(x + Width(text.left(from)), baseline), text.mid(from, tab < 0 ? -1 : tab - from));
			if(tab < 0)
				return;
			from = tab + 1;
		}
	}

	QString Elide(const QString &text, UINT flags, int width) const { return m_metrics.elidedText(text, (flags & DT_PATH_ELLIPSIS) ? Qt::ElideMiddle : Qt::ElideRight, width); }

private:
	const QFontMetrics m_metrics;
	const int m_tab;
};

struct TextLine
{
	QString text;
	qsizetype start;   // место строки во всей подписи
};

}  // namespace

void DrawLabel(QPainter &p, const QRect &rect, const std::wstring &source, UINT flags, const QColor &color)
{
	if(source.empty() || rect.isEmpty())
		return;
	QString text;
	qsizetype underline = -1;
	text.reserve(static_cast<qsizetype>(source.size()));
	for(size_t i = 0; i < source.size(); i++)
	{
		wchar_t c = source[i];
		if(c == L'&' && !(flags & DT_NOPREFIX))
		{
			// Хвостовой одиночный & не показывается
			if(++i == source.size())
				break;
			c = source[i];
			if(c != L'&')
				underline = text.size();
		}
		if(c == L'\r' && i + 1 < source.size() && source[i + 1] == L'\n')
			continue;
		if((flags & DT_SINGLELINE) && (c == L'\n' || c == L'\r'))
			c = L' ';
		text += QChar(c);
	}
	const TextLayout layout(p.font(), flags);
	const FontLines lines = LinesOf(p.font());
	std::vector<TextLine> list;
	if(flags & DT_SINGLELINE)
	{
		// Вместо «…» — короткий вариант перевода, если он есть
		if(wchar_t brief[256] = {}; (flags & DT_END_ELLIPSIS) && G().shortForm && layout.Width(text) > rect.width() && G().shortForm(source.c_str(), brief, static_cast<int>(std::size(brief))))
			text = QString::fromWCharArray(brief), underline = -1;
		list.push_back({text, 0});
	} else
	{
		for(qsizetype from = 0; from <= text.size();)
		{
			qsizetype end = text.indexOf(QLatin1Char('\n'), from);
			if(end < 0)
				end = text.size();
			if(!(flags & DT_WORDBREAK) || layout.Width(text.mid(from, end - from)) <= rect.width())
			{
				list.push_back({text.mid(from, end - from), from});
			} else
			{
				qsizetype start = from, fit = from;
				for(qsizetype at = from; at < end;)
				{
					const auto next = static_cast<qsizetype>(NextWord(reinterpret_cast<const wchar_t *>(text.utf16()), at, end));
					if(fit > start && layout.Width(text.mid(start, next - start)) > rect.width())
					{
						list.push_back({text.mid(start, fit - start), start});
						start = fit;
						while(start < end && text[start] == QLatin1Char(' '))
							start++;
						at = fit = start;
						continue;
					}
					at = fit = next;
				}
				if(start < end || start == from)
					list.push_back({text.mid(start, end - start), start});
			}
			from = end + 1;
		}
	}
	int y = rect.y();
	if((flags & DT_SINGLELINE) && (flags & DT_VCENTER))
		y += (rect.height() - lines.height) / 2;
	else if((flags & DT_SINGLELINE) && (flags & DT_BOTTOM))
		y += rect.height() - lines.height;
	p.setPen(color);
	const bool clip = !(flags & DT_NOCLIP);
	bool clipped = false;
	for(TextLine &line : list)
	{
		int width = layout.Width(line.text);
		if(width > rect.width() && (flags & (DT_END_ELLIPSIS | DT_PATH_ELLIPSIS | DT_WORD_ELLIPSIS)))
		{
			line.text = layout.Elide(line.text, flags, rect.width());
			width = layout.Width(line.text);
		}
		if(clip && !clipped && (width > rect.width() || y < rect.y() || y + lines.height > rect.y() + rect.height()))
		{
			clipped = true;
			p.save();
			p.setClipRect(rect, Qt::IntersectClip);
		}
		const int x = rect.x() + ((flags & DT_CENTER) ? (rect.width() - width) / 2 : (flags & DT_RIGHT) ? rect.width() - width : 0);
		layout.Draw(p, x, y + lines.ascent, line.text);
		if(underline >= line.start && underline < line.start + line.text.size() && ShowCues() && !(flags & DT_HIDEPREFIX))
		{
			const int left = layout.Width(line.text.left(underline - line.start)), right = layout.Width(line.text.left(underline - line.start + 1));
			p.fillRect(QRect(x + left, y + lines.ascent + 1, std::max(1, right - left), 1), color);
		}
		y += lines.height;
	}
	if(clipped)
		p.restore();
}

/////////////////////////////////////////////////////////////////////////////
// Shapes

void FillPanel(QPainter &p, const QRect &rect, const QColor &fill, const QColor &border, int radius, int corners)
{
	p.save();
	p.setRenderHint(QPainter::Antialiasing, radius > 0);
	p.setPen(border.isValid() ? QPen(border) : Qt::NoPen);
	p.setBrush(fill.isValid() ? QBrush(fill) : Qt::NoBrush);
	const QRectF shape = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);
	const qreal round = Scale(static_cast<qreal>(radius));
	if(radius > 0 && corners == 15)
	{
		p.drawRoundedRect(shape, round, round);
	} else if(radius > 0)
	{
		// Угол, прижатый к соседнему полю, остаётся прямым
		const qreal two = round * 2;
		QPainterPath path;
		path.moveTo(shape.left() + ((corners & 1) ? round : 0), shape.top());
		path.lineTo(shape.right() - ((corners & 2) ? round : 0), shape.top());
		if(corners & 2) path.arcTo(QRectF(shape.right() - two, shape.top(), two, two), 90, -90);
		path.lineTo(shape.right(), shape.bottom() - ((corners & 4) ? round : 0));
		if(corners & 4) path.arcTo(QRectF(shape.right() - two, shape.bottom() - two, two, two), 0, -90);
		path.lineTo(shape.left() + ((corners & 8) ? round : 0), shape.bottom());
		if(corners & 8) path.arcTo(QRectF(shape.left(), shape.bottom() - two, two, two), 270, -90);
		path.lineTo(shape.left(), shape.top() + ((corners & 1) ? round : 0));
		if(corners & 1) path.arcTo(QRectF(shape.left(), shape.top(), two, two), 180, -90);
		path.closeSubpath();
		p.drawPath(path);
	}
	else if(border.isValid())
		p.drawRect(rect.adjusted(0, 0, -1, -1));
	else
		p.fillRect(rect, fill);
	p.restore();
}

void PaintButtonFace(QPainter &p, const QRect &rect, bool enabled, bool hot, bool pressed, bool strong)
{
	const Palette &c = Colors();
	const QColor fill = !enabled ? (pressed ? Mix(c.face, c.buttonDown, 45) : c.off) : pressed ? c.buttonDown : hot ? c.buttonHot : c.button;
	const QColor border = !enabled ? c.offBorder : (strong || (pressed && !c.dark)) ? c.accent : (hot && c.dark) ? Mix(c.buttonBorder, c.accent, 40) : hot ? c.accent : c.buttonBorder;
	FillPanel(p, rect, fill, border, 3);
}

int CheckBoxSize() { return Scale(13); }

void PaintCheckMark(QPainter &p, const QRect &box, int state, bool radio, bool enabled, bool hot)
{
	const Palette &c = Colors();
	const bool on = state != BST_UNCHECKED;
	const QColor border = !enabled ? (c.dark ? c.track : c.arrowOff) : hot ? c.accentHot : (on ? c.accent : (c.dark ? QColor(88, 94, 104) : c.muted));
	const QColor fill = !enabled ? (on ? c.track : c.off) : on && !(radio && !c.dark) ? (hot ? c.accentHot : c.accent) : c.field;
	const QColor mark = !enabled ? c.muted : (c.dark ? QColor(240, 243, 247) : (radio ? c.accent : QColor(Qt::white)));
	p.save();
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(border);
	p.setBrush(fill);
	const QRectF shape = QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5);
	if(radio)
	{
		p.drawEllipse(shape);
		if(on)
		{
			p.setPen(Qt::NoPen);
			p.setBrush(mark);
			const qreal inset = box.width() * 0.31;
			p.drawEllipse(QRectF(box).adjusted(inset, inset, -inset, -inset));
		}
	} else
	{
		p.drawRoundedRect(shape, Scale(2.0), Scale(2.0));
		if(state == BST_CHECKED)
		{
			const qreal u = box.width() / 13.0;
			QPen pen(mark, 1.7 * u, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
			p.drawPolyline(QPolygonF{QPointF(box.x() + 3.3 * u, box.y() + 6.7 * u), QPointF(box.x() + 5.6 * u, box.y() + 9.1 * u), QPointF(box.x() + 9.9 * u, box.y() + 4.1 * u)});
		} else if(state == BST_INDETERMINATE)
		{
			p.setPen(Qt::NoPen);
			p.setBrush(mark);
			const qreal inset = box.width() * 0.28;
			p.drawRect(QRectF(box).adjusted(inset, inset, -inset, -inset));
		}
	}
	p.restore();
}

void PaintChevron(QPainter &p, const QRect &rect, int direction, const QColor &color, int size)
{
	const qreal half = size > 0 ? size / 2.0 : std::max(Scale(2.5), std::min(rect.width(), rect.height()) * 0.22);
	const QPointF center = QRectF(rect).center();
	QPolygonF line;
	switch(direction)
	{
	case 0: line << center + QPointF(-half, -half / 2) << center + QPointF(0, half / 2) << center + QPointF(half, -half / 2); break;
	case 1: line << center + QPointF(-half, half / 2) << center + QPointF(0, -half / 2) << center + QPointF(half, half / 2); break;
	case 2: line << center + QPointF(half / 2, -half) << center + QPointF(-half / 2, 0) << center + QPointF(half / 2, half); break;
	default: line << center + QPointF(-half / 2, -half) << center + QPointF(half / 2, 0) << center + QPointF(-half / 2, half); break;
	}
	p.save();
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(QPen(color, Scale(1.4), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	p.setBrush(Qt::NoBrush);
	p.drawPolyline(line);
	p.restore();
}

void PaintFocus(QPainter &p, const QRect &rect)
{
	FillPanel(p, rect, QColor(), Colors().accentHot, 2);
}

/////////////////////////////////////////////////////////////////////////////
// Menus, tips and everything Qt draws by itself

namespace
{

class Style : public QProxyStyle
{
public:
	Style() : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}

	int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override
	{
		switch(metric)
		{
		case PM_MenuPanelWidth: return 1;
		case PM_MenuHMargin: return 0;
		case PM_MenuVMargin: return Scale(3);
		case PM_MenuBarItemSpacing: case PM_MenuBarHMargin: case PM_MenuBarVMargin: case PM_MenuBarPanelWidth: return 0;
		case PM_SmallIconSize: return Scale(16);
		case PM_SubMenuOverlap: return -1;
		case PM_LayoutHorizontalSpacing: return -1;
		case PM_ToolTipLabelFrameWidth: return 1;
		default: return QProxyStyle::pixelMetric(metric, option, widget);
		}
	}

	int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget, QStyleHintReturn *data) const override
	{
		switch(hint)
		{
		case SH_UnderlineShortcut: return ShowCues();
		case SH_Menu_FlashTriggeredItem: case SH_Menu_FadeOutOnHide: return 0;
		case SH_Menu_SubMenuPopupDelay:
		{
			DWORD delay = 400;
			::SystemParametersInfoW(SPI_GETMENUSHOWDELAY, 0, &delay, 0);
			return static_cast<int>(std::min<DWORD>(delay, 400));
		}
		case SH_Menu_MouseTracking: case SH_MenuBar_MouseTracking: return 1;
		case SH_Menu_Scrollable: return 1;
		case SH_MenuBar_AltKeyNavigation: return 0;  // Alt ведёт оконная процедура
		case SH_Menu_SelectionWrap: return 1;
		case SH_Widget_Animation_Duration: return 0;
		case SH_EtchDisabledText: return 0;
		default: return QProxyStyle::styleHint(hint, option, widget, data);
		}
	}

	QSize sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size, const QWidget *widget) const override
	{
		if(type == CT_MenuItem)
		{
			const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
			if(!item)
				return size;
			if(item->menuItemType == QStyleOptionMenuItem::Separator)
				return QSize(Scale(10), Scale(7));
			if(item->text.startsWith(QLatin1Char('\x01')))
			{
				// Размер назвала программа, которая рисует этот пункт
				const qsizetype comma = item->text.indexOf(QLatin1Char(','));
				return QSize(item->text.mid(1, comma - 1).toInt(), item->text.mid(comma + 1).toInt());
			}
			const QFontMetrics metrics(item->font);
			const qsizetype tab = item->text.indexOf(QLatin1Char('\t'));
			int width = metrics.size(Qt::TextSingleLine | Qt::TextShowMnemonic, tab >= 0 ? item->text.left(tab) : item->text).width();
			if(tab >= 0 || item->reservedShortcutWidth > 0)
				width += Scale(24) + (tab >= 0 ? metrics.horizontalAdvance(item->text.mid(tab + 1)) : item->reservedShortcutWidth);
			return QSize(width + Scale(28) + Scale(24), std::max(metrics.height() + Scale(8), Scale(22)));
		}
		if(type == CT_MenuBarItem)
		{
			const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
			const QFontMetrics metrics(widget ? widget->font() : QFont());
			const int width = item ? metrics.size(Qt::TextSingleLine | Qt::TextShowMnemonic, item->text).width() : size.width();
			return QSize(width + Scale(14), Metric(SM_CYMENU));
		}
		return QProxyStyle::sizeFromContents(type, option, size, widget);
	}

	void drawControl(ControlElement element, const QStyleOption *option, QPainter *p, const QWidget *widget) const override
	{
		const Palette &c = Colors();
		if(element == CE_MenuItem)
		{
			const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
			if(!item)
				return;
			const QRect rect = item->rect;
			if(item->menuItemType == QStyleOptionMenuItem::Separator)
			{
				p->fillRect(QRect(rect.x() + Scale(6), rect.center().y(), rect.width() - Scale(12), 1), c.buttonBorder);
				return;
			}
			// Пункт, который рисует владелец меню
			if(const auto *menu = qobject_cast<const QMenu *>(widget))
			{
				if(const QAction *action = menu->actionAt(rect.center()))
				{
					if(auto *draw = static_cast<const std::function<void(QPainter *, const QRect &, bool)> *>(action->property("qsDraw").value<void *>()))
					{
						(*draw)(p, rect, (item->state & State_Selected) != 0);
						return;
					}
				}
			}
			const bool enabled = (item->state & State_Enabled) != 0, selected = (item->state & State_Selected) != 0;
			if(selected)
				FillPanel(*p, rect.adjusted(Scale(2), 0, -Scale(2), 0), enabled ? c.selection : Mix(c.face, c.selection, 40), QColor(), 3);
			const QColor text = !enabled ? c.muted : selected ? c.selectionText : SysColor(COLOR_MENUTEXT);
			const QRect gutter(rect.x() + Scale(3), rect.y(), Scale(22), rect.height());
			if(item->checked)
			{
				if(!item->icon.isNull())
					FillPanel(*p, QRect(0, 0, Scale(20), Scale(20)).translated(gutter.center() - QPoint(Scale(10), Scale(10))), Mix(c.face, c.accent, 35), c.accent, 2);
				else if(item->checkType == QStyleOptionMenuItem::Exclusive)
				{
					p->save();
					p->setRenderHint(QPainter::Antialiasing);
					p->setPen(Qt::NoPen);
					p->setBrush(text);
					p->drawEllipse(QRectF(gutter).center() + QPointF(0.5, 0.5), Scale(3), Scale(3));
					p->restore();
				} else
				{
					const QPointF center = QRectF(gutter).center();
					const qreal u = Scale(13) / 13.0;
					p->save();
					p->setRenderHint(QPainter::Antialiasing);
					p->setPen(QPen(text, 1.6 * u, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
					p->drawPolyline(QPolygonF{center + QPointF(-4, 0) * u, center + QPointF(-1.2, 2.8) * u, center + QPointF(4, -3.2) * u});
					p->restore();
				}
			}
			if(!item->icon.isNull())
			{
				const int size = Scale(16);
				const QPixmap pixmap = item->icon.pixmap(QSize(size, size), enabled ? QIcon::Normal : QIcon::Disabled);
				p->drawPixmap(gutter.center() - QPoint(pixmap.width() / 2, pixmap.height() / 2), pixmap);
			}
			p->setFont(item->font);
			p->setPen(text);
			const QRect label = rect.adjusted(Scale(28), 0, -Scale(20), 0);
			const qsizetype tab = item->text.indexOf(QLatin1Char('\t'));
			const int flags = Qt::AlignVCenter | Qt::TextSingleLine | (ShowCues() ? Qt::TextShowMnemonic : (Qt::TextShowMnemonic | Qt::TextHideMnemonic));
			p->drawText(label, flags | Qt::AlignLeft, tab >= 0 ? item->text.left(tab) : item->text);
			if(tab >= 0)
			{
				p->setPen(enabled ? (selected ? text : c.muted) : c.muted);
				p->drawText(label, Qt::AlignVCenter | Qt::TextSingleLine | Qt::AlignRight, item->text.mid(tab + 1));
			}
			if(item->menuItemType == QStyleOptionMenuItem::SubMenu)
				PaintChevron(*p, QRect(rect.right() - Scale(18), rect.y(), Scale(14), rect.height()), 3, text, Scale(7));
			return;
		}
		if(element == CE_MenuBarItem)
		{
			const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
			if(!item)
				return;
			const bool enabled = (item->state & State_Enabled) != 0, selected = (item->state & State_Selected) != 0, down = (item->state & State_Sunken) != 0;
			p->fillRect(item->rect, c.menu);
			if(selected || down)
				FillPanel(*p, item->rect.adjusted(1, 1, -1, -1), down ? c.selection : c.buttonHot, QColor(), 3);
			DrawLabel(*p, item->rect, WS(item->text), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOCLIP, enabled ? (down ? c.selectionText : c.menuText) : c.muted);
			return;
		}
		if(element == CE_MenuBarEmptyArea)
		{
			p->fillRect(option->rect, c.menu);
			return;
		}
		if(element == CE_MenuEmptyArea)
			return;
		QProxyStyle::drawControl(element, option, p, widget);
	}

	void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *p, const QWidget *widget) const override
	{
		const Palette &c = Colors();
		if(element == PE_PanelMenu)
		{
			p->fillRect(option->rect, SysColor(COLOR_MENU));
			return;
		}
		if(element == PE_FrameMenu)
		{
			p->setPen(c.border);
			p->setBrush(Qt::NoBrush);
			p->drawRect(option->rect.adjusted(0, 0, -1, -1));
			return;
		}
		if(element == PE_PanelMenuBar || element == PE_FrameFocusRect || element == PE_PanelLineEdit || element == PE_FrameLineEdit)
			return;
		if(element == PE_PanelTipLabel)
		{
			p->fillRect(option->rect, c.tip);
			p->setPen(c.border);
			p->drawRect(option->rect.adjusted(0, 0, -1, -1));
			return;
		}
		QProxyStyle::drawPrimitive(element, option, p, widget);
	}
};

}  // namespace

void InstallStyle()
{
	QApplication::setStyle(new Style);
	QApplication::setFont(FontOf(FontFor(SystemFont::Message)));
	QApplication::setFont(FontOf(FontFor(SystemFont::Menu)), "QMenu");
	QApplication::setFont(FontOf(FontFor(SystemFont::Menu)), "QMenuBar");
}

}  // namespace qs

/////////////////////////////////////////////////////////////////////////////
// Списки значков

using namespace qs;

HIMAGELIST WINAPI QS_ImageList_Create(int cx, int cy, UINT flags, int initial, int grow)
{
	const HIMAGELIST list = ::ImageList_Create(cx, cy, flags, initial, grow);
	listImages.remove(list);
	return list;
}
BOOL WINAPI QS_ImageList_Destroy(HIMAGELIST list) { listImages.remove(list); return ::ImageList_Destroy(list); }
int WINAPI QS_ImageList_Add(HIMAGELIST list, HBITMAP image, HBITMAP mask) { listImages.remove(list); return ::ImageList_Add(list, image, mask); }
int WINAPI QS_ImageList_AddMasked(HIMAGELIST list, HBITMAP image, COLORREF mask) { listImages.remove(list); return ::ImageList_AddMasked(list, image, mask); }
BOOL WINAPI QS_ImageList_Replace(HIMAGELIST list, int index, HBITMAP image, HBITMAP mask) { listImages.remove(list); return ::ImageList_Replace(list, index, image, mask); }
int WINAPI QS_ImageList_ReplaceIcon(HIMAGELIST list, int index, HICON icon) { listImages.remove(list); return ::ImageList_ReplaceIcon(list, index, icon); }
BOOL WINAPI QS_ImageList_Remove(HIMAGELIST list, int index) { listImages.remove(list); return ::ImageList_Remove(list, index); }
BOOL WINAPI QS_ImageList_SetIconSize(HIMAGELIST list, int cx, int cy) { listImages.remove(list); return ::ImageList_SetIconSize(list, cx, cy); }
BOOL WINAPI QS_ImageList_SetImageCount(HIMAGELIST list, UINT count) { listImages.remove(list); return ::ImageList_SetImageCount(list, count); }

/////////////////////////////////////////////////////////////////////////////
// The same shapes for windows that the program draws itself

template<typename Draw>
static void DrawOver(HDC dc, const RECT &place, const Draw &draw)
{
	qs::DrawContext *d = qs::ContextOf(dc);
	const QRect rect = qs::Q(place);
	if(!d || !d->Drawable() || rect.isEmpty())
		return;
	// Сглаженный край смешивается с тем, что уже нарисовано
	QPainter &p = d->Painter();
	p.save();
	draw(p, rect.translated(d->Shift()));
	p.restore();
	d->Touch(rect.translated(d->Shift()));
}

void WINAPI QS_DrawPanel(HDC dc, const RECT *rect, COLORREF fill, COLORREF border)
{
	const auto color = [](COLORREF value) { return value == CLR_NONE ? QColor() : qs::ColorOf(value); };
	DrawOver(dc, *rect, [&](QPainter &p, const QRect &all) { qs::FillPanel(p, all, color(fill), color(border), 3); });
}

void WINAPI QS_DrawFrame(HDC dc, const RECT *rect, COLORREF outside, COLORREF border)
{
	DrawOver(dc, *rect, [&](QPainter &p, const QRect &all)
	{
		const qreal round = qs::Scale(3.0);
		QPainterPath corners;
		corners.addRect(all);
		corners.addRoundedRect(QRectF(all).adjusted(0.5, 0.5, -0.5, -0.5), round, round);
		p.setRenderHint(QPainter::Antialiasing);
		p.fillPath(corners, qs::ColorOf(outside));
		qs::FillPanel(p, all, QColor(), qs::ColorOf(border), 3);
	});
}

void WINAPI QS_DrawToolButton(HDC dc, const RECT *rect, BOOL enabled, BOOL hot, BOOL pressed, BOOL checked)
{
	DrawOver(dc, *rect, [&](QPainter &p, const QRect &all)
	{
		p.fillRect(all, qs::Colors().face);
		if(hot || pressed || checked)
			qs::PaintButtonFace(p, all, enabled != FALSE, hot != FALSE, pressed || checked, checked != FALSE);
	});
}
