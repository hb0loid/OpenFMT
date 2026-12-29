/*
 * text.cpp
 * --------
 * Purpose: Text functions of Windows and of its C library: formatting, comparing, code pages, numbers and dates of the locale.
 * Notes  : Text of one byte per character is UTF-8, names inside songs are in the code page Windows would have.
 * Authors: OpenFMT
 */

#include "system.h"

#include <QtCore/QCollator>
#include <QtCore/QDateTime>
#include <QtCore/QLocale>

#include <clocale>
#include <iconv.h>
#include <string>
#include <vector>

/////////////////////////////////////////////////////////////////////////////
// UTF-8

std::string NarrowText(const wchar_t *text, size_t length)
{
	std::string out;
	out.reserve(length);
	for(size_t i = 0; i < length; i++)
	{
		uint32_t c = static_cast<uint32_t>(text[i]);
		// Из файлов Windows могли прийти половинки символов
		if(c >= 0xD800 && c < 0xDC00 && i + 1 < length && static_cast<uint32_t>(text[i + 1]) >= 0xDC00 && static_cast<uint32_t>(text[i + 1]) < 0xE000)
			c = 0x10000 + ((c - 0xD800) << 10) + (static_cast<uint32_t>(text[++i]) - 0xDC00);
		if(c < 0x80)
		{
			out += static_cast<char>(c);
		} else if(c < 0x800)
		{
			out += {static_cast<char>(0xC0 | (c >> 6)), static_cast<char>(0x80 | (c & 0x3F))};
		} else if(c < 0x10000)
		{
			out += {static_cast<char>(0xE0 | (c >> 12)), static_cast<char>(0x80 | ((c >> 6) & 0x3F)), static_cast<char>(0x80 | (c & 0x3F))};
		} else
		{
			out += {static_cast<char>(0xF0 | ((c >> 18) & 7)), static_cast<char>(0x80 | ((c >> 12) & 0x3F)), static_cast<char>(0x80 | ((c >> 6) & 0x3F)), static_cast<char>(0x80 | (c & 0x3F))};
		}
	}
	return out;
}

std::wstring WideText(const char *text, size_t length)
{
	std::wstring out;
	out.reserve(length);
	for(size_t i = 0; i < length;)
	{
		const unsigned char first = static_cast<unsigned char>(text[i]);
		const int more = first < 0x80 ? 0 : (first >= 0xC2 && first < 0xE0) ? 1 : (first >= 0xE0 && first < 0xF0) ? 2 : (first >= 0xF0 && first < 0xF5) ? 3 : -1;
		uint32_t c = more <= 0 ? first : first & (0x3F >> more);
		bool good = more >= 0 && i + more < length;
		for(int k = 1; good && k <= more; k++)
		{
			const unsigned char next = static_cast<unsigned char>(text[i + k]);
			good = (next & 0xC0) == 0x80;
			c = (c << 6) | (next & 0x3F);
		}
		out += good ? static_cast<wchar_t>(c) : L'\xFFFD';
		i += good ? more + 1 : 1;
	}
	return out;
}

/////////////////////////////////////////////////////////////////////////////
// Printing: in Windows %s of a wide format is wide text and a long has 32 bits

int FormatWide(wchar_t *out, size_t size, const wchar_t *format, va_list args)
{
	std::wstring own;
	for(const wchar_t *p = format; *p; p++)
	{
		own += *p;
		if(*p != L'%')
			continue;
		p++;
		while(*p && (wcschr(L"-+ #0123456789.*", *p)))
			own += *p++;
		std::wstring size;
		if(p[0] == L'I' && p[1] == L'6' && p[2] == L'4')
			size = L"ll", p += 3;
		else if(p[0] == L'I' && p[1] == L'3' && p[2] == L'2')
			p += 3;
		else if(*p == L'I')
			size = L"z", p++;
		else
			while(*p && wcschr(L"hlLqjztw", *p))
				size += *p++;
		if(!*p)
			break;
		switch(*p)
		{
		case L's':
		case L'c':
			own += (size == L"h") ? L"" : L"l";
			own += *p;
			break;
		case L'S':
		case L'C':
			own += (size == L"l" || size == L"w") ? L"l" : L"";
			own += *p == L'S' ? L's' : L'c';
			break;
		case L'd': case L'i': case L'u': case L'x': case L'X': case L'o':
			own += (size == L"l") ? L"" : size;
			own += *p;
			break;
		default:
			own += (size == L"l") ? L"" : size;
			own += *p;
		}
	}
	return vswprintf(out, size, own.c_str(), args);
}

int _snwprintf(wchar_t *out, size_t size, const wchar_t *format, ...)
{
	va_list args;
	va_start(args, format);
	const int length = FormatWide(out, size, format, args);
	va_end(args);
	return length;
}

extern "C" int WINAPIV wsprintfW(LPWSTR out, LPCWSTR format, ...)
{
	va_list args;
	va_start(args, format);
	const int length = FormatWide(out, 1024, format, args);
	va_end(args);
	return length;
}

/////////////////////////////////////////////////////////////////////////////
// C library

int _wcsicmp(const wchar_t *a, const wchar_t *b) { return wcscasecmp(a, b); }
int _wcsnicmp(const wchar_t *a, const wchar_t *b, size_t count) { return wcsncasecmp(a, b, count); }
long _wtol(const wchar_t *text) { return wcstol(text, nullptr, 10); }
int _wtoi(const wchar_t *text) { return static_cast<int>(wcstol(text, nullptr, 10)); }
double _wtof(const wchar_t *text) { return wcstod(text, nullptr); }
wchar_t *_wcslwr(wchar_t *text)
{
	for(wchar_t *p = text; *p; p++)
		*p = static_cast<wchar_t>(towlower(*p));
	return text;
}

extern "C"
{

int WINAPI lstrlenA(LPCSTR text) { return text ? static_cast<int>(strlen(text)) : 0; }
int WINAPI lstrlenW(LPCWSTR text) { return text ? static_cast<int>(wcslen(text)) : 0; }
int WINAPI lstrcmpA(LPCSTR a, LPCSTR b) { return strcmp(a ? a : "", b ? b : ""); }
int WINAPI lstrcmpiA(LPCSTR a, LPCSTR b) { return strcasecmp(a ? a : "", b ? b : ""); }
int WINAPI lstrcmpW(LPCWSTR a, LPCWSTR b) { return CompareStringW(LOCALE_USER_DEFAULT, 0, a ? a : L"", -1, b ? b : L"", -1) - CSTR_EQUAL; }
int WINAPI lstrcmpiW(LPCWSTR a, LPCWSTR b) { return CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, a ? a : L"", -1, b ? b : L"", -1) - CSTR_EQUAL; }
LPWSTR WINAPI lstrcpyW(LPWSTR to, LPCWSTR from) { return wcscpy(to, from); }

LPWSTR WINAPI lstrcpynW(LPWSTR to, LPCWSTR from, INT size)
{
	if(size <= 0)
		return to;
	const size_t count = std::min<size_t>(from ? wcslen(from) : 0, size - 1);
	wmemcpy(to, from, count);
	to[count] = 0;
	return to;
}

LPSTR WINAPI lstrcpynA(LPSTR to, LPCSTR from, INT size)
{
	if(size <= 0)
		return to;
	const size_t count = std::min<size_t>(from ? strlen(from) : 0, size - 1);
	memcpy(to, from, count);
	to[count] = 0;
	return to;
}

// Вместо указателя может прийти сам символ
LPWSTR WINAPI CharUpperW(LPWSTR text)
{
	if(IS_INTRESOURCE(text))
		return reinterpret_cast<LPWSTR>(static_cast<ULONG_PTR>(towupper(static_cast<wint_t>(reinterpret_cast<ULONG_PTR>(text)))));
	CharUpperBuffW(text, lstrlenW(text));
	return text;
}

LPWSTR WINAPI CharLowerW(LPWSTR text)
{
	if(IS_INTRESOURCE(text))
		return reinterpret_cast<LPWSTR>(static_cast<ULONG_PTR>(towlower(static_cast<wint_t>(reinterpret_cast<ULONG_PTR>(text)))));
	CharLowerBuffW(text, lstrlenW(text));
	return text;
}

DWORD WINAPI CharUpperBuffW(LPWSTR text, DWORD length)
{
	for(DWORD i = 0; i < length; i++)
		text[i] = static_cast<wchar_t>(towupper(text[i]));
	return length;
}

DWORD WINAPI CharLowerBuffW(LPWSTR text, DWORD length)
{
	for(DWORD i = 0; i < length; i++)
		text[i] = static_cast<wchar_t>(towlower(text[i]));
	return length;
}

INT WINAPI CompareStringW(LCID, DWORD flags, LPCWSTR a, INT lengthA, LPCWSTR b, INT lengthB)
{
	QString first = QString::fromWCharArray(a, lengthA), second = QString::fromWCharArray(b, lengthB);
	// Без ICU (так собран Qt в пакете) QCollator не умеет ни отбрасывать регистр, ни сравнивать числа
	if(flags & (NORM_IGNORECASE | LINGUISTIC_IGNORECASE))
	{
		first = first.toLower();
		second = second.toLower();
	}
	if(first == second)
		return CSTR_EQUAL;
	static thread_local const QCollator collator;
	int order = 0;
	if(flags & SORT_DIGITSASNUMBERS)
	{
		const auto digit = [](QChar c) { return c >= QLatin1Char('0') && c <= QLatin1Char('9'); };
		// Кусок из одних цифр или из всего остального
		const auto piece = [&](const QString &text, qsizetype &at)
		{
			const qsizetype start = at;
			while(at < text.size() && digit(text[at]) == digit(text[start]))
				at++;
			return text.mid(start, at - start);
		};
		qsizetype i = 0, j = 0;
		while(!order && i < first.size() && j < second.size())
		{
			QString left = piece(first, i), right = piece(second, j);
			if(!digit(left[0]) || !digit(right[0]))
			{
				order = left == right ? 0 : collator.compare(left, right);
				continue;
			}
			const auto zeros = [](QString &text) { while(text.size() > 1 && text[0] == QLatin1Char('0')) text.remove(0, 1); };
			zeros(left);
			zeros(right);
			order = left.size() != right.size() ? (left.size() < right.size() ? -1 : 1) : left.compare(right);
		}
		if(!order)
			order = (i < first.size()) - (j < second.size());
	} else
	{
		order = collator.compare(first, second);
	}
	return order < 0 ? CSTR_LESS_THAN : order > 0 ? CSTR_GREATER_THAN : CSTR_EQUAL;
}

/////////////////////////////////////////////////////////////////////////////
// Code pages

BOOL WINAPI IsValidCodePage(UINT page)
{
	if(page == CP_ACP || page == CP_UTF8 || page == CP_OEMCP || page == CP_THREAD_ACP)
		return TRUE;
	const iconv_t convert = iconv_open("UTF-8", ("CP" + std::to_string(page)).c_str());
	if(convert == reinterpret_cast<iconv_t>(-1))
		return FALSE;
	iconv_close(convert);
	return TRUE;
}

}  // extern "C"

namespace
{

bool AnsiPage(UINT page) { return page == CP_ACP || page == CP_OEMCP || page == CP_THREAD_ACP; }

// Кодовая страница, которая была бы у Windows на языке этой системы
const std::string &SystemPage()
{
	static const std::string page = []() -> const char *
	{
		const QLocale locale = QLocale::system();
		switch(locale.language())
		{
		case QLocale::Russian: case QLocale::Ukrainian: case QLocale::Belarusian: case QLocale::Bulgarian: case QLocale::Macedonian: return "CP1251";
		case QLocale::Serbian: return locale.script() == QLocale::LatinScript ? "CP1250" : "CP1251";
		case QLocale::Polish: case QLocale::Czech: case QLocale::Slovak: case QLocale::Hungarian: case QLocale::Slovenian: case QLocale::Croatian: case QLocale::Romanian: return "CP1250";
		case QLocale::Greek: return "CP1253";
		case QLocale::Turkish: return "CP1254";
		case QLocale::Hebrew: return "CP1255";
		case QLocale::Arabic: case QLocale::Persian: return "CP1256";
		case QLocale::Estonian: case QLocale::Latvian: case QLocale::Lithuanian: return "CP1257";
		case QLocale::Vietnamese: return "CP1258";
		case QLocale::Thai: return "CP874";
		case QLocale::Japanese: return "CP932";
		case QLocale::Korean: return "CP949";
		case QLocale::Chinese: return (locale.script() == QLocale::TraditionalChineseScript || locale.territory() == QLocale::Taiwan || locale.territory() == QLocale::HongKong) ? "CP950" : "CP936";
		default: return "CP1252";
		}
	}();
	return page;
}

// Похоже ли на UTF-8: есть хотя бы один целый длинный символ и нет чужих байтов. Последний мог не поместиться в поле.
bool LooksUtf8(const char *text, size_t length)
{
	bool any = false;
	for(size_t i = 0; i < length;)
	{
		const unsigned char first = static_cast<unsigned char>(text[i]);
		const size_t more = first < 0x80 ? 0 : (first >= 0xC2 && first < 0xE0) ? 1 : (first >= 0xE0 && first < 0xF0) ? 2 : (first >= 0xF0 && first < 0xF5) ? 3 : 4;
		if(more == 4)
			return false;
		for(size_t k = 1; k <= more; k++)
		{
			if(i + k >= length || !text[i + k])
				return any;
			if((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80)
				return false;
		}
		any |= more > 0;
		i += more + 1;
	}
	return any;
}

// Через iconv; чего в таблице нет — знаком вопроса
std::string Convert(const char *to, const char *from, const char *data, size_t bytes, size_t step, const char *unknown, size_t unknownSize)
{
	std::string out;
	const iconv_t convert = iconv_open(to, from);
	if(convert == reinterpret_cast<iconv_t>(-1))
		return out;
	char *in = const_cast<char *>(data);
	while(bytes > 0)
	{
		char buffer[4096];
		char *place = buffer;
		size_t room = sizeof(buffer);
		const size_t result = iconv(convert, &in, &bytes, &place, &room);
		out.append(buffer, sizeof(buffer) - room);
		if(result != static_cast<size_t>(-1) || errno == E2BIG)
			continue;
		out.append(unknown, unknownSize);
		in += std::min(step, bytes);
		bytes -= std::min(step, bytes);
	}
	iconv_close(convert);
	return out;
}

std::wstring FromPage(const char *page, const char *text, size_t length)
{
	const wchar_t unknown = L'?';
	const std::string raw = Convert("WCHAR_T", page, text, length, 1, reinterpret_cast<const char *>(&unknown), sizeof(unknown));
	return std::wstring(reinterpret_cast<const wchar_t *>(raw.data()), raw.size() / sizeof(wchar_t));
}

}  // namespace

// Имена внутри песен. В Windows они лежат в кодовой странице системы, и песни ходят туда и обратно:
// читается и она, и UTF-8, пишется она, а то, чего в ней нет, — в UTF-8.
std::wstring WideAnsiText(const char *text, size_t length)
{
	if(std::all_of(text, text + length, [](char c) { return static_cast<signed char>(c) >= 0; }))
		return std::wstring(text, text + length);
	return LooksUtf8(text, length) ? WideText(text, length) : FromPage(SystemPage().c_str(), text, length);
}

std::string AnsiText(const wchar_t *text, size_t length)
{
	if(std::all_of(text, text + length, [](wchar_t c) { return c >= 0 && c < 0x80; }))
		return std::string(text, text + length);
	std::string out = Convert(SystemPage().c_str(), "WCHAR_T", reinterpret_cast<const char *>(text), length * sizeof(wchar_t), sizeof(wchar_t), "?", 1);
	return WideAnsiText(out.data(), out.size()) == std::wstring_view(text, length) ? out : NarrowText(text, length);
}

extern "C"
{

INT WINAPI MultiByteToWideChar(UINT page, DWORD, LPCSTR text, INT length, LPWSTR out, INT size)
{
	const size_t count = length < 0 ? strlen(text) + 1 : length;
	std::wstring wide;
	if(AnsiPage(page))
		wide = WideAnsiText(text, count);
	else if(page == CP_UTF8)
		wide = WideText(text, count);
	else
		wide = FromPage(("CP" + std::to_string(page)).c_str(), text, count);
	const int need = static_cast<int>(wide.size());
	if(!size)
		return need;
	if(need > size)
	{
		wmemcpy(out, wide.data(), size);
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return 0;
	}
	wmemcpy(out, wide.data(), need);
	return need;
}

INT WINAPI WideCharToMultiByte(UINT page, DWORD, LPCWSTR text, INT length, LPSTR out, INT size, LPCSTR unknown, LPBOOL used)
{
	const size_t count = length < 0 ? wcslen(text) + 1 : length;
	const std::string narrow = AnsiPage(page) ? AnsiText(text, count) : page == CP_UTF8 ? NarrowText(text, count)
		: Convert(("CP" + std::to_string(page)).c_str(), "WCHAR_T", reinterpret_cast<const char *>(text), count * sizeof(wchar_t), sizeof(wchar_t), unknown ? unknown : "?", 1);
	if(used)
		*used = FALSE;
	const int need = static_cast<int>(narrow.size());
	if(!size)
		return need;
	memcpy(out, narrow.data(), std::min(need, size));
	if(need > size)
	{
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return 0;
	}
	return need;
}

BOOL WINAPI IsTextUnicode(LPCVOID data, INT size, LPINT)
{
	// Текст из латиницы в UTF-16: каждый второй байт нулевой
	const auto *bytes = static_cast<const unsigned char *>(data);
	int zeros = 0;
	for(int i = 1; i < size; i += 2)
		zeros += !bytes[i];
	return size >= 4 && size % 2 == 0 && zeros > size / 4;
}

/////////////////////////////////////////////////////////////////////////////
// Locale

INT WINAPI GetLocaleInfoW(LCID, LCTYPE type, LPWSTR out, INT size)
{
	const QLocale locale = QLocale::system();
	QString text;
	switch(type & 0xFFFF)
	{
	case LOCALE_SDECIMAL: text = locale.decimalPoint(); break;
	case LOCALE_STHOUSAND: text = locale.groupSeparator(); break;
	case LOCALE_SLIST: text = locale.decimalPoint() == QLatin1String(",") ? QStringLiteral(";") : QStringLiteral(","); break;
	case LOCALE_SISO639LANGNAME: text = locale.name().section(QLatin1Char('_'), 0, 0); break;
	case LOCALE_SISO3166CTRYNAME: text = locale.name().section(QLatin1Char('_'), 1, 1); break;
	case LOCALE_SSHORTDATE: text = locale.dateFormat(QLocale::ShortFormat); break;
	case LOCALE_STIMEFORMAT: text = locale.timeFormat(QLocale::ShortFormat); break;
	default: return 0;
	}
	const std::wstring wide = text.toStdWString();
	if(size > static_cast<int>(wide.size()))
		wcscpy(out, wide.c_str());
	else if(size)
		return 0;
	return static_cast<int>(wide.size()) + 1;
}

LANGID WINAPI GetUserDefaultUILanguage()
{
	// Номера языков Windows; нужны только те, на которых говорит трекер
	static const struct
	{
		QLocale::Language language;
		LANGID id;
	} table[] = {{QLocale::Russian, 0x0419}, {QLocale::German, 0x0407}, {QLocale::French, 0x040C}, {QLocale::Spanish, 0x0C0A}, {QLocale::Italian, 0x0410},
		{QLocale::Polish, 0x0415}, {QLocale::Portuguese, 0x0416}, {QLocale::Japanese, 0x0411}, {QLocale::Chinese, 0x0804}, {QLocale::Ukrainian, 0x0422}};
	const QLocale::Language language = QLocale::system().language();
	for(const auto &entry : table)
	{
		if(entry.language == language)
			return entry.id;
	}
	return 0x0409;
}

INT WINAPI GetDateFormatW(LCID, DWORD flags, const SYSTEMTIME *time, LPCWSTR format, LPWSTR out, INT size)
{
	const QDate date = time ? QDate(time->wYear, time->wMonth, time->wDay) : QDate::currentDate();
	const std::wstring text = (format ? QLocale::system().toString(date, QString::fromWCharArray(format)) : QLocale::system().toString(date, (flags & DATE_LONGDATE) ? QLocale::LongFormat : QLocale::ShortFormat)).toStdWString();
	if(size > static_cast<int>(text.size()))
		wcscpy(out, text.c_str());
	return static_cast<int>(text.size()) + 1;
}

INT WINAPI GetTimeFormatW(LCID, DWORD, const SYSTEMTIME *time, LPCWSTR format, LPWSTR out, INT size)
{
	const QTime clock = time ? QTime(time->wHour, time->wMinute, time->wSecond) : QTime::currentTime();
	const std::wstring text = (format ? QLocale::system().toString(clock, QString::fromWCharArray(format)) : QLocale::system().toString(clock, QLocale::ShortFormat)).toStdWString();
	if(size > static_cast<int>(text.size()))
		wcscpy(out, text.c_str());
	return static_cast<int>(text.size()) + 1;
}

DWORD WINAPI FormatMessageW(DWORD flags, LPCVOID source, DWORD code, DWORD, LPWSTR out, DWORD size, __ms_va_list *)
{
	std::wstring text;
	if(flags & FORMAT_MESSAGE_FROM_STRING)
		text = static_cast<const wchar_t *>(source);
	else if(const char *known = strerror(ErrnoOf(code)))
		text = WideText(known, strlen(known));
	if(flags & FORMAT_MESSAGE_ALLOCATE_BUFFER)
	{
		auto *made = static_cast<wchar_t *>(LocalAlloc(LMEM_FIXED, (text.size() + 1) * sizeof(wchar_t)));
		wcscpy(made, text.c_str());
		*reinterpret_cast<wchar_t **>(out) = made;
	} else
	{
		lstrcpynW(out, text.c_str(), static_cast<int>(size));
	}
	return static_cast<DWORD>(text.size());
}

}  // extern "C"
