/*
 * tchar.h
 * -------
 * Purpose: The _t names of the C library of Windows, always for wide characters.
 * Authors: OpenFMT
 */

#pragma once

#include <cwchar>
#include <cwctype>
#include <algorithm>
#include <cstdarg>
#include <cstring>
#include <strings.h>
#include <cerrno>

#undef __T
#undef _T
#define __T(x) L##x
#define _T(x) __T(x)
#ifndef _TEXT
#define _TEXT(x) _T(x)
#endif

typedef wchar_t _TCHAR;

int _wcsicmp(const wchar_t *a, const wchar_t *b);
int _wcsnicmp(const wchar_t *a, const wchar_t *b, size_t count);
long _wtol(const wchar_t *text);
int _wtoi(const wchar_t *text);
double _wtof(const wchar_t *text);
wchar_t *_wcslwr(wchar_t *text);
// Правила Windows для %s, %S, %c и %I64d
int FormatWide(wchar_t *out, size_t size, const wchar_t *format, va_list args);
int _snwprintf(wchar_t *out, size_t size, const wchar_t *format, ...);

#define _tcslen wcslen
#define _tcscmp wcscmp
#define _tcsncmp wcsncmp
#define _tcsicmp _wcsicmp
#define _tcsnicmp _wcsnicmp
#define _tcscpy wcscpy
#define _tcsncpy wcsncpy
#define _tcscat wcscat
#define _tcschr wcschr
#define _tcsrchr wcsrchr
#define _tcsstr wcsstr
#define _tcspbrk wcspbrk
#define _tcstol wcstol
#define _tcstoul wcstoul
#define _tcstod wcstod
#define _tstoi(x) static_cast<int>(_wtol(x))
#define _ttoi(x) static_cast<int>(_wtol(x))
#define _tstol _wtol
#define _tstof _wtof
#define _istdigit iswdigit
#define _istspace iswspace
#define _istalpha iswalpha
#define _istalnum iswalnum
#define _istxdigit iswxdigit
#define _istprint iswprint
#define _istpunct iswpunct
#define _totupper towupper
#define _totlower towlower
#define _sntprintf _snwprintf
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _tcsdup wcsdup
#define _tcstoll wcstoll
#define _tcstoull wcstoull
#define _ltow_s _itow_s
#define _tcscpy_s wcscpy_s
#define _tcsncpy_s wcsncpy_s
#define _tcscat_s wcscat_s
#define _stprintf_s swprintf_s
#define _tsplitpath _wsplitpath

// Копирование с проверкой места: не поместившееся отрезается
inline int wcsncpy_s(wchar_t *to, size_t size, const wchar_t *from, size_t count)
{
	if(!to || !size)
		return EINVAL;
	const size_t length = std::min({from ? wcslen(from) : size_t(0), count, size - 1});
	wmemcpy(to, from ? from : L"", length);
	to[length] = L'\0';
	return 0;
}
inline int wcscpy_s(wchar_t *to, size_t size, const wchar_t *from) { return wcsncpy_s(to, size, from, static_cast<size_t>(-1)); }
inline int wcscat_s(wchar_t *to, size_t size, const wchar_t *from) { const size_t used = wcslen(to); return wcsncpy_s(to + used, size - used, from, static_cast<size_t>(-1)); }
inline int strncpy_s(char *to, size_t size, const char *from, size_t count)
{
	if(!to || !size)
		return EINVAL;
	const size_t length = std::min({from ? strlen(from) : size_t(0), count, size - 1});
	memcpy(to, from ? from : "", length);
	to[length] = '\0';
	return 0;
}
inline int strcpy_s(char *to, size_t size, const char *from) { return strncpy_s(to, size, from, static_cast<size_t>(-1)); }
template<size_t N> int wcsncpy_s(wchar_t (&to)[N], const wchar_t *from, size_t count) { return wcsncpy_s(to, N, from, count); }
template<size_t N> int wcscpy_s(wchar_t (&to)[N], const wchar_t *from) { return wcscpy_s(to, N, from); }
template<size_t N> int wcscat_s(wchar_t (&to)[N], const wchar_t *from) { return wcscat_s(to, N, from); }
template<size_t N> int strncpy_s(char (&to)[N], const char *from, size_t count) { return strncpy_s(to, N, from, count); }
template<size_t N> int strcpy_s(char (&to)[N], const char *from) { return strcpy_s(to, N, from); }
template<size_t N, typename... Args> int swprintf_s(wchar_t (&to)[N], const wchar_t *format, Args... args) { return _snwprintf(to, N, format, args...); }
template<typename... Args> int swprintf_s(wchar_t *to, size_t size, const wchar_t *format, Args... args) { return _snwprintf(to, size, format, args...); }

// Доводы запуска, широкими строками
extern int __argc;
extern wchar_t **__wargv;

// Цифры числа без точки, как у C для Windows
#include <cstdlib>
#define _CVTBUFSIZE 349
#define _MAX_PATH 260
#define _wcsdup wcsdup
template<size_t N> int _fcvt_s(char (&to)[N], double value, int digits, int *point, int *sign) { return fcvt_r(value, digits, point, sign, to, N); }
template<size_t N> int _ecvt_s(char (&to)[N], double value, int digits, int *point, int *sign) { return ecvt_r(value, digits, point, sign, to, N); }
inline int _fcvt_s(char *to, size_t size, double value, int digits, int *point, int *sign) { return fcvt_r(value, digits, point, sign, to, size); }
inline int _ecvt_s(char *to, size_t size, double value, int digits, int *point, int *sign) { return ecvt_r(value, digits, point, sign, to, size); }
