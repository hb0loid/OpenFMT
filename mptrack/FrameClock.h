/*
 * FrameClock.h
 * ------------
 * Purpose: Waits for the next monitor frame in a background thread.
 * Notes  : (currently none)
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <dwmapi.h>

OPENMPT_NAMESPACE_BEGIN

class FrameClock
{
public:
	// fallback: шаг в единицах 100 нс, когда композитор недоступен
	explicit FrameClock(int64 fallback)
		: m_fallback{fallback}
	{
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
		// Таймер высокого разрешения (Windows 10 1803+) не меняет разрешение
		// системного таймера для всех программ; если его нет — обычный.
		m_timer = ::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
		if(!m_timer)
			m_timer = ::CreateWaitableTimerW(nullptr, FALSE, nullptr);
		LARGE_INTEGER freq;
		::QueryPerformanceFrequency(&freq);
		m_instant = freq.QuadPart / 2000;
	}
	FrameClock(const FrameClock &) = delete;
	FrameClock &operator=(const FrameClock &) = delete;
	~FrameClock()
	{
		if(m_timer)
			::CloseHandle(m_timer);
	}

	// DwmFlush возвращается на следующем кадре монитора. Когда монитор спит, она
	// возвращается успешно, но сразу же: без своего ожидания поток крутился бы
	// тысячи раз в секунду. Один быстрый возврат бывает и при работающем мониторе
	// (поток опоздал к кадру), поэтому ждём сами только после нескольких подряд.
	void Wait()
	{
		LARGE_INTEGER before, after;
		::QueryPerformanceCounter(&before);
		const bool failed = FAILED(::DwmFlush());
		::QueryPerformanceCounter(&after);
		if(failed)
			Sleep(m_fallback);
		else if(after.QuadPart - before.QuadPart >= m_instant)
			m_instantReturns = 0;
		else if(m_instantReturns < 8)
			m_instantReturns++;
		else
			Sleep(std::max(m_fallback, int64(80000)));
	}

private:
	void Sleep(int64 duration)
	{
		LARGE_INTEGER due;
		due.QuadPart = -duration;
		if(m_timer && ::SetWaitableTimer(m_timer, &due, 0, nullptr, nullptr, FALSE))
			::WaitForSingleObject(m_timer, 50);
		else
			::Sleep(static_cast<DWORD>(duration / 10000));
	}

	HANDLE m_timer = nullptr;
	const int64 m_fallback;
	int64 m_instant = 0;
	int m_instantReturns = 0;
};

OPENMPT_NAMESPACE_END
