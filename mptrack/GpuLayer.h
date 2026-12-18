/*
 * GpuLayer.h
 * ----------
 * Purpose: A window that is drawn through the graphics card, in a thread of its own
 * Notes  : Lies over an ordinary window, which keeps the mouse and draws by itself
 *          whenever the graphics card is of no use.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "StreamClock.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

OPENMPT_NAMESPACE_BEGIN

struct GpuDevice;

// Картинка в памяти, в которую рисует обычный GDI.
// Годится и без видеокарты: сглаженные линии GDI+ ложатся сюда в разы быстрее, чем в
// CreateCompatibleBitmap, — там каждую приходится гонять через ядро.
class GpuPicture
{
public:
	GpuPicture() = default;
	GpuPicture(const GpuPicture &) = delete;
	GpuPicture &operator=(const GpuPicture &) = delete;
	~GpuPicture() { Free(); }
	HDC Prepare(int width, int height);
	const uint32 *Pixels() const { return m_pixels; }
	int Width() const { return m_width; }
	int Height() const { return m_height; }

private:
	void Free();
	HDC m_dc = nullptr;
	HBITMAP m_bitmap = nullptr;
	HGDIOBJ m_old = nullptr;
	uint32 *m_pixels = nullptr;
	int m_width = 0, m_height = 0;
};


// Окно рисует в один экземпляр, поток показывает другой, третий — готовый и ещё не взятый.
template <typename T>
struct GpuExchange
{
	std::array<T, 3> items;
	size_t writing = 0, ready = 1, reading = 2;
	bool fresh = false;

	void Publish()
	{
		std::swap(writing, ready);
		fresh = true;
	}
	bool Take()
	{
		if(!fresh)
			return false;
		std::swap(ready, reading);
		fresh = false;
		return true;
	}
};


class GpuLayer
{
public:
	virtual ~GpuLayer() { Stop(); }

	bool Start(CWnd &parent, StreamClock &clock);
	void Show(bool show, bool defer = false);
	void StartPrepared();
	void RevealPrepared();
	bool IsShown() const { return m_shown; }
	bool IsPreparing() const { return m_shown && m_deferred; }
	// Номер текущего показа: растёт при каждом Show. Картинки, отданные до него, устарели.
	uint64 Generation() const { return m_generation; }
	bool Usable() const { return !m_failed; }
	// Первый кадр уже на экране. До него сквозь слой видно то, что нарисовало окно под ним.
	bool IsLive() const { return m_shown && m_live; }
	// Показывать каждый n-й кадр монитора.
	void SetEvery(uint32 every) { m_every = std::max<uint32>(every, 1); }

protected:
	// Наследник останавливает поток в своём деструкторе, пока его данные ещё целы.
	void Stop();
	void FitWindow(CSize size);

	// Дальше — из потока показа.
	// Забирает новое у окна и говорит, какого размера кадр; пустой — показывать пока нечего.
	virtual CSize TakeNew() = 0;
	// heard — отсчёт потока устройства, который будет слышен, когда кадр появится на экране.
	virtual bool Render(GpuDevice &device, double heard) = 0;

	std::mutex m_mutex;

private:
	void Run();
	double HeardAtNextFrame();

	std::condition_variable m_wake;
	std::thread m_thread;
	CWnd m_window;
	HWND m_hwnd = nullptr;
	StreamClock *m_clock = nullptr;
	std::atomic<bool> m_stop{false}, m_running{false}, m_failed{false}, m_live{false};
	std::atomic<uint32> m_every{1};
	bool m_shown = false;
	// A hidden layer can keep its old swap chain. Reveal only a frame from the new activation.
	std::atomic<bool> m_deferred{false};
	std::atomic<uint64> m_generation{0}, m_presentedGeneration{0};
	std::atomic<uint64> m_presents{0};  // кадров, ушедших на экран
	uint64 m_peekPresents = 0;
	bool m_peeking = false;  // окно открыто точкой, ждём свежих кадров

	int64 m_lastShownAt = 0, m_lastFrame = 0;
	double m_framePeriod = 0.0;
	StreamClock::Reader m_reader;
};

OPENMPT_NAMESPACE_END
