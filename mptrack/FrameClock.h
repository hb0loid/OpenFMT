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

// Кадры окон, которые рисуют себя сами.
inline constexpr UINT WM_PIANOROLL_FRAME = WM_APP + 0x371, WM_TIMELINE_FRAME = WM_APP + 0x372;
inline bool IsFrameMessage(UINT message) { return message == WM_PIANOROLL_FRAME || message == WM_TIMELINE_FRAME; }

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
		m_frequency = freq.QuadPart;
		m_instant = freq.QuadPart / 2000;
	}
	FrameClock(const FrameClock &) = delete;
	FrameClock &operator=(const FrameClock &) = delete;
	~FrameClock()
	{
		if(m_timer)
			::CloseHandle(m_timer);
	}

	// DWM composition timing follows the primary display. Use a local
	// deadline on other outputs, without accumulating timer rounding errors.
	int Wait(HWND hwnd)
	{
		const DWORD now = ::GetTickCount();
		if(!m_monitor || now - m_lastCheck >= 200)
		{
			m_lastCheck = now;
			const HMONITOR monitor = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
			if(monitor != m_monitor || now - m_lastMode >= 2000)
			{
				m_monitor = monitor;
				m_lastMode = now;
				MONITORINFOEXW info{};
				info.cbSize = sizeof(info);
				DEVMODEW mode{};
				mode.dmSize = sizeof(mode);
				int rate = 0;
				if(::GetMonitorInfoW(monitor, reinterpret_cast<MONITORINFO *>(&info)) && !(info.dwFlags & MONITORINFOF_PRIMARY)
				   && ::EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)
				   && mode.dmDisplayFrequency >= 24 && mode.dmDisplayFrequency <= 1000)
					rate = static_cast<int>(mode.dmDisplayFrequency);
				if(m_rate != rate)
					m_deadline = 0;
				m_rate = rate;
			}
		}
		if(!m_rate)
		{
			WaitForComposition();
			return 0;
		}
		LARGE_INTEGER counter;
		::QueryPerformanceCounter(&counter);
		const int64 period = m_frequency / m_rate;
		if(!m_deadline || counter.QuadPart >= m_deadline + period)
			m_deadline = counter.QuadPart;
		m_deadline += period;
		Sleep((m_deadline - counter.QuadPart) * 10000000 / m_frequency);
		return m_rate;
	}

private:
	// DwmFlush возвращается на следующем кадре монитора. Когда монитор спит, она
	// возвращается успешно, но сразу же: без своего ожидания поток крутился бы
	// тысячи раз в секунду. Один быстрый возврат бывает и при работающем мониторе
	// (поток опоздал к кадру), поэтому ждём сами только после нескольких подряд.
	void WaitForComposition()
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

	HMONITOR m_monitor = nullptr;
	DWORD m_lastCheck = 0, m_lastMode = 0;
	int m_rate = 0;
	int64 m_deadline = 0, m_frequency = 0;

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
