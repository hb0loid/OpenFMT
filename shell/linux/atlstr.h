/*
 * atlstr.h
 * --------
 * Purpose: CString for builds without the libraries of Microsoft. Written from scratch, on top of std::basic_string.
 * Notes  : Unlike there, a CString cannot be passed to a function with "..." as is, use GetString().
 * Authors: OpenFMT
 */

#pragma once

#include <windows.h>
#include <oleauto.h>
#include "tchar.h"

#include <algorithm>
#include <string>

std::string NarrowText(const wchar_t *text, size_t length);
std::wstring WideText(const char *text, size_t length);
bool LoadText(HINSTANCE instance, UINT id, std::wstring &text);

template<typename Char>
class CStringT
{
	using Other = std::conditional_t<std::is_same_v<Char, wchar_t>, char, wchar_t>;
	using Text = std::basic_string<Char>;

public:
	using XCHAR = Char;
	using PCXSTR = const Char *;
	using PXSTR = Char *;

	CStringT() = default;
	CStringT(const CStringT &) = default;
	CStringT(CStringT &&other) noexcept : m_text(std::move(other.m_text)) { other.m_text.clear(); }
	CStringT(std::nullptr_t) {}
	CStringT(const Char *text) { *this = text; }
	CStringT(const Other *text) { *this = text; }
	CStringT(const Char *text, int length) : m_text(text ? Text(text, length) : Text()) {}
	explicit CStringT(Char c, int count = 1) : m_text(count, c) {}
	explicit CStringT(const Text &text) : m_text(text) {}

	CStringT &operator=(const CStringT &) = default;
	CStringT &operator=(CStringT &&other) noexcept { m_text = std::move(other.m_text); return *this; }
	CStringT &operator=(const Char *text)
	{
		if(!text)
			m_text.clear();
		else if constexpr(std::is_same_v<Char, wchar_t>)
			IS_INTRESOURCE(text) ? static_cast<void>(LoadString(static_cast<UINT>(reinterpret_cast<ULONG_PTR>(text)))) : static_cast<void>(m_text = Text(text));
		else
			m_text = Text(text);
		return *this;
	}
	CStringT &operator=(const Other *text)
	{
		m_text.clear();
		if(text)
			*this += text;
		return *this;
	}
	CStringT &operator=(Char c) { m_text.assign(1, c); return *this; }

	operator const Char *() const { return m_text.c_str(); }
	const Char *GetString() const { return m_text.c_str(); }
	int GetAllocLength() const { return static_cast<int>(m_text.size()); }
	int GetLength() const { return static_cast<int>(m_text.size()); }
	bool IsEmpty() const { return m_text.empty(); }
	void Empty() { m_text.clear(); }
	Char GetAt(int i) const { return m_text.c_str()[i]; }
	Char operator[](int i) const { return m_text.c_str()[i]; }
	void SetAt(int i, Char c) { m_text[i] = c; }
	void SetString(const Char *text) { *this = text; }
	void SetString(const Char *text, int length) { m_text = text ? Text(text, length) : Text(); }

	CStringT &operator+=(const CStringT &other) { m_text += other.m_text; return *this; }
	CStringT &operator+=(const Char *text) { if(text) m_text += Text(text); return *this; }
	CStringT &operator+=(const Other *text)
	{
		if(!text)
			return *this;
		if constexpr(std::is_same_v<Char, wchar_t>)
			m_text += WideText(text, std::char_traits<char>::length(text));
		else
			m_text += NarrowText(text, std::char_traits<wchar_t>::length(text));
		return *this;
	}
	CStringT &operator+=(Char c) { m_text += c; return *this; }
	void Append(const Char *text) { *this += text; }
	void Append(const Char *text, int length) { m_text.append(text, length); }
	void AppendChar(Char c) { m_text += c; }

	// Буфер на length букв; до ReleaseBuffer строка — весь буфер
	Char *GetBuffer(int length = 0)
	{
		m_text.resize(std::max(m_text.size(), static_cast<size_t>(length)));
		return m_text.data();
	}
	Char *GetBufferSetLength(int length) { m_text.resize(length); return m_text.data(); }
	void ReleaseBuffer(int length = -1) { m_text.resize(length < 0 ? std::char_traits<Char>::length(m_text.c_str()) : length); }
	void ReleaseBufferSetLength(int length) { m_text.resize(length); }
	void Preallocate(int length) { m_text.reserve(length); }
	void Truncate(int length) { m_text.resize(length); }
	void FreeExtra() {}

	CStringT Left(int count) const { return CStringT(m_text.substr(0, std::max(count, 0))); }
	CStringT Right(int count) const { return CStringT(count >= GetLength() ? m_text : m_text.substr(m_text.size() - std::max(count, 0))); }
	CStringT Mid(int first) const { return Mid(first, GetLength()); }
	CStringT Mid(int first, int count) const
	{
		first = std::max(first, 0);
		return first >= GetLength() ? CStringT() : CStringT(m_text.substr(first, std::max(count, 0)));
	}
	CStringT SpanIncluding(const Char *set) const { return CStringT(m_text.substr(0, m_text.find_first_not_of(set))); }
	CStringT SpanExcluding(const Char *set) const { return CStringT(m_text.substr(0, m_text.find_first_of(set))); }

	int Find(const Char *part, int start = 0) const { return At(m_text.find(part, start)); }
	int Find(Char c, int start = 0) const { return At(m_text.find(c, start)); }
	int ReverseFind(Char c) const { return At(m_text.rfind(c)); }
	int FindOneOf(const Char *set) const { return At(m_text.find_first_of(set)); }

	int Replace(const Char *from, const Char *to)
	{
		const size_t length = std::char_traits<Char>::length(from), added = to ? std::char_traits<Char>::length(to) : 0;
		int count = 0;
		for(size_t i = 0; length && (i = m_text.find(from, i)) != Text::npos; i += added, count++)
			m_text.replace(i, length, to ? to : m_text.c_str() + m_text.size());
		return count;
	}
	int Replace(Char from, Char to)
	{
		const int count = static_cast<int>(std::count(m_text.begin(), m_text.end(), from));
		std::replace(m_text.begin(), m_text.end(), from, to);
		return count;
	}
	int Remove(Char c)
	{
		const size_t before = m_text.size();
		m_text.erase(std::remove(m_text.begin(), m_text.end(), c), m_text.end());
		return static_cast<int>(before - m_text.size());
	}
	int Insert(int at, const Char *text) { m_text.insert(Place(at), text); return GetLength(); }
	int Insert(int at, Char c) { m_text.insert(Place(at), 1, c); return GetLength(); }
	int Delete(int at, int count = 1)
	{
		if(at < GetLength() && count > 0)
			m_text.erase(std::max(at, 0), count);
		return GetLength();
	}

	CStringT &TrimLeft() { m_text.erase(0, Start()); return *this; }
	CStringT &TrimRight()
	{
		while(!m_text.empty() && Space(m_text.back()))
			m_text.pop_back();
		return *this;
	}
	CStringT &Trim() { return TrimRight().TrimLeft(); }
	CStringT &TrimLeft(const Char *set) { m_text.erase(0, m_text.find_first_not_of(set)); return *this; }
	CStringT &TrimRight(const Char *set) { m_text.erase(m_text.find_last_not_of(set) + 1); return *this; }
	CStringT &Trim(const Char *set) { return TrimRight(set).TrimLeft(set); }
	CStringT &TrimLeft(Char c) { const Char set[] = {c, 0}; return TrimLeft(set); }
	CStringT &TrimRight(Char c) { const Char set[] = {c, 0}; return TrimRight(set); }
	CStringT &Trim(Char c) { const Char set[] = {c, 0}; return Trim(set); }

	CStringT Tokenize(const Char *set, int &start) const
	{
		const size_t from = start < 0 ? Text::npos : m_text.find_first_not_of(set, start);
		if(from == Text::npos)
		{
			start = -1;
			return CStringT();
		}
		const size_t to = m_text.find_first_of(set, from);
		start = to == Text::npos ? GetLength() : static_cast<int>(to) + 1;
		return CStringT(m_text.substr(from, to == Text::npos ? to : to - from));
	}

	CStringT &MakeLower() { return Each([](Char c) { return std::is_same_v<Char, wchar_t> ? static_cast<Char>(towlower(c)) : static_cast<Char>(tolower(static_cast<unsigned char>(c))); }); }
	CStringT &MakeUpper() { return Each([](Char c) { return std::is_same_v<Char, wchar_t> ? static_cast<Char>(towupper(c)) : static_cast<Char>(toupper(static_cast<unsigned char>(c))); }); }
	CStringT &MakeReverse() { std::reverse(m_text.begin(), m_text.end()); return *this; }

	int Compare(const Char *other) const { return m_text.compare(other); }
	int CompareNoCase(const Char *other) const
	{
		if constexpr(std::is_same_v<Char, wchar_t>)
			return _wcsicmp(m_text.c_str(), other);
		else
			return strcasecmp(m_text.c_str(), other);
	}

	void Format(const Char *format, ...)
	{
		va_list args;
		va_start(args, format);
		FormatV(format, args);
		va_end(args);
	}
	void Format(UINT id, ...)
	{
		CStringT format;
		format.LoadString(id);
		va_list args;
		va_start(args, id);
		FormatV(format, args);
		va_end(args);
	}
	void AppendFormat(const Char *format, ...)
	{
		CStringT more;
		va_list args;
		va_start(args, format);
		more.FormatV(format, args);
		va_end(args);
		m_text += more.m_text;
	}
	void FormatV(const Char *format, va_list args)
	{
		for(size_t size = 256;; size *= 4)
		{
			Text text(size, Char(0));
			va_list copy;
			va_copy(copy, args);
			int length;
			if constexpr(std::is_same_v<Char, wchar_t>)
				length = FormatWide(text.data(), size, format, copy);
			else
				length = vsnprintf(text.data(), size, format, copy);
			va_end(copy);
			if((length < 0 || static_cast<size_t>(length) >= size) && size < 0x1000000)
				continue;
			text.resize(std::max(length, 0));
			m_text = std::move(text);
			return;
		}
	}

	BOOL LoadString(UINT id) { return LoadString(nullptr, id); }
	BOOL LoadString(HINSTANCE instance, UINT id)
	{
		std::wstring text;
		const bool found = LoadText(instance, id, text);
		if constexpr(std::is_same_v<Char, wchar_t>)
			m_text = std::move(text);
		else
			m_text = NarrowText(text.data(), text.size());
		return found;
	}
	BSTR AllocSysString() const { return ::SysAllocStringLen(m_text.data(), static_cast<UINT>(m_text.size())); }

	friend CStringT operator+(CStringT a, const CStringT &b) { a += b; return a; }
	friend CStringT operator+(CStringT a, const Char *b) { a += b; return a; }
	friend CStringT operator+(const Char *a, const CStringT &b) { CStringT r(a); r += b; return r; }
	friend CStringT operator+(CStringT a, Char b) { a += b; return a; }
	friend CStringT operator+(Char a, const CStringT &b) { CStringT r(a); r += b; return r; }
	friend bool operator==(const CStringT &a, const CStringT &b) { return a.m_text == b.m_text; }
	friend bool operator==(const CStringT &a, const Char *b) { return !a.m_text.compare(b ? b : Text().c_str()); }
	friend bool operator==(const Char *a, const CStringT &b) { return b == a; }
	friend bool operator!=(const CStringT &a, const CStringT &b) { return !(a == b); }
	friend bool operator!=(const CStringT &a, const Char *b) { return !(a == b); }
	friend bool operator!=(const Char *a, const CStringT &b) { return !(b == a); }
	friend bool operator<(const CStringT &a, const CStringT &b) { return a.m_text < b.m_text; }
	friend bool operator>(const CStringT &a, const CStringT &b) { return b < a; }
	friend bool operator<=(const CStringT &a, const CStringT &b) { return !(b < a); }
	friend bool operator>=(const CStringT &a, const CStringT &b) { return !(a < b); }

private:
	static int At(size_t i) { return i == Text::npos ? -1 : static_cast<int>(i); }
	static bool Space(Char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
	size_t Place(int at) const { return static_cast<size_t>(std::clamp(at, 0, GetLength())); }
	size_t Start() const
	{
		size_t i = 0;
		while(i < m_text.size() && Space(m_text[i]))
			i++;
		return i;
	}
	template<typename F> CStringT &Each(F change)
	{
		std::transform(m_text.begin(), m_text.end(), m_text.begin(), change);
		return *this;
	}

	Text m_text;
};

using CStringW = CStringT<wchar_t>;
using CStringA = CStringT<char>;
using CString = CStringW;
