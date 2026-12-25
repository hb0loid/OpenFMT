/*
 * atltime.h
 * ---------
 * Purpose: CTime for builds without the libraries of Microsoft. Written from scratch.
 * Authors: OpenFMT
 */

#pragma once

#include "atlbase.h"
#include <ctime>

class CTime
{
public:
	CTime() = default;
	CTime(time_t time) : m_time(time) {}
	CTime(const FILETIME &time) : m_time(static_cast<time_t>(((static_cast<uint64_t>(time.dwHighDateTime) << 32 | time.dwLowDateTime) / 10000000) - 11644473600ull)) {}
	static CTime GetCurrentTime() { return CTime(::time(nullptr)); }
	time_t GetTime() const { return m_time; }
	tm *GetLocalTm(tm *out) const { return localtime_r(&m_time, out); }
	int GetYear() const { return Local().tm_year + 1900; }
	int GetMonth() const { return Local().tm_mon + 1; }
	int GetDay() const { return Local().tm_mday; }
	int GetHour() const { return Local().tm_hour; }
	int GetMinute() const { return Local().tm_min; }
	int GetSecond() const { return Local().tm_sec; }
	CString Format(const wchar_t *format) const
	{
		const tm local = Local();
		wchar_t text[256];
		return CString(text, static_cast<int>(wcsftime(text, 256, format, &local)));
	}
	bool operator==(CTime other) const { return m_time == other.m_time; }
	bool operator<(CTime other) const { return m_time < other.m_time; }

private:
	tm Local() const
	{
		tm out{};
		localtime_r(&m_time, &out);
		return out;
	}
	time_t m_time = 0;
};
