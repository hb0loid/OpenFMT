/*
 * GpuLayer.cpp
 * ------------
 * Purpose: A window that is drawn through the graphics card, in a thread of its own
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "GpuLayer.h"
#include "GpuDevice.h"
#include "NativeWindow.h"
#include <dwmapi.h>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")

#ifdef OPENFMT_QT
// Кадры слоя показывает видеокарта, поэтому его окно — настоящее, и спрашивает о нём другой поток
#undef RegisterClass
#undef RegisterClassW
#undef CreateWindowExW
#undef IsWindowVisible
#undef IsIconic
#undef GetAncestor
#define RegisterClass RegisterClassW
#undef LoadCursor
#undef LoadCursorW
#define LoadCursor LoadCursorW
#endif

OPENMPT_NAMESPACE_BEGIN

static constexpr TCHAR WindowClass[] = _T("OpenFMTGpuLayer");
// Сколько скрытый слой держит видеокарту: у каждой вкладки каждой песни он свой.
static constexpr auto KeepDevice = std::chrono::seconds(60);

static LRESULT CALLBACK GpuWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch(msg)
	{
	case WM_NCHITTEST:
		return HTTRANSPARENT;
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT:
		::ValidateRect(hwnd, nullptr);
		return 0;
	case WM_MOVE:
		// Прокрутка окна под слоем (CScrollView делает её и сам, например когда следующий
		// паттерн короче) уносит с собой дочерние окна, а место слоя всегда в углу.
		if(lParam != 0)
			::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE);
		return 0;
	}
	return ::DefWindowProc(hwnd, msg, wParam, lParam);
}


HDC GpuPicture::Prepare(int width, int height)
{
	if(m_dc && width == m_width && height == m_height)
		return m_dc;
	Free();
	if(width <= 0 || height <= 0)
		return nullptr;
	BITMAPINFO info{};
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = width;
	info.bmiHeader.biHeight = -height;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	m_dc = ::CreateCompatibleDC(nullptr);
	m_bitmap = ::CreateDIBSection(m_dc, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&m_pixels), nullptr, 0);
	if(!m_dc || !m_bitmap)
	{
		Free();
		return nullptr;
	}
	m_old = ::SelectObject(m_dc, m_bitmap);
	m_width = width;
	m_height = height;
	return m_dc;
}


void GpuPicture::Free()
{
	if(m_old)
		::SelectObject(m_dc, m_old);
	if(m_bitmap)
		::DeleteObject(m_bitmap);
	if(m_dc)
		::DeleteDC(m_dc);
	m_dc = nullptr;
	m_bitmap = nullptr;
	m_old = nullptr;
	m_pixels = nullptr;
	m_width = m_height = 0;
}


void GpuLayer::Stop()
{
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		m_stop = true;
	}
	m_wake.notify_all();
	if(m_thread.joinable())
		m_thread.join();
	if(m_window.m_hWnd)
		m_window.DestroyWindow();
#ifdef OPENFMT_QT
	m_window.Detach();
#endif
	m_hwnd = nullptr;
	m_shown = false;
}


bool GpuLayer::Start(CWnd &parent, StreamClock &clock)
{
#if !MPT_OS_WINDOWS
	m_failed = true;
#endif
	if(m_failed)
		return false;
	if(m_hwnd)
		return true;
	static const ATOM windowClass = []()
	{
		WNDCLASS wc{};
		wc.lpfnWndProc = GpuWindowProc;
		wc.hInstance = AfxGetInstanceHandle();
		wc.hCursor = ::LoadCursor(nullptr, IDC_ARROW);
		wc.lpszClassName = WindowClass;
		return ::RegisterClass(&wc);
	}();
	CRect client;
	parent.GetClientRect(&client);
#ifdef OPENFMT_QT
	const bool created = windowClass && m_window.Attach(::CreateWindowExW(WS_EX_NOPARENTNOTIFY, WindowClass, _T(""), WS_CHILD, 0, 0, client.Width(), client.Height(), NativeArea(parent.m_hWnd), nullptr, AfxGetInstanceHandle(), nullptr));
#else
	const bool created = windowClass && m_window.CreateEx(0, WindowClass, _T(""), WS_CHILD, client, &parent, 0);
#endif
	if(!created)
	{
		m_failed = true;
		return false;
	}
	m_hwnd = m_window.m_hWnd;
	m_clock = &clock;
	m_thread = std::thread([this] { Run(); });
	return true;
}


void GpuLayer::Show(bool show, bool defer)
{
	if(show == m_shown || !m_hwnd)
		return;
	m_shown = show;
	++m_generation;
	m_live = false;
	m_peeking = false;
	m_deferred = show && defer;
	if(show && !defer)
	{
		CRect client;
		m_window.GetParent()->GetClientRect(&client);
		m_window.SetWindowPos(&CWnd::wndTop, 0, 0, client.Width(), client.Height(), SWP_NOACTIVATE | SWP_SHOWWINDOW);
	} else
	{
#ifdef OPENFMT_QT
		// Открывшееся под настоящим окном Windows просит перерисовать сама, а под нарисованным — некому
		if(m_window.ShowWindow(SW_HIDE))
			m_window.GetParent()->Invalidate(FALSE);
#else
		m_window.ShowWindow(SW_HIDE);
#endif
	}
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		m_running = show && !defer;
	}
	m_wake.notify_all();
}


void GpuLayer::StartPrepared()
{
	if(!m_shown || !m_deferred)
		return;
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		m_running = true;
	}
	m_wake.notify_all();
}


void GpuLayer::RevealPrepared()
{
	if(!m_shown || !m_deferred || m_presentedGeneration != m_generation || !m_live)
		return;
	// Скрытое окно DWM не показывает: после появления на экране сперва висит
	// последний кадр, показанный ещё в прошлый раз (где паттерн стоял тогда), пока
	// не придёт новый. Поэтому окно сначала открывается точкой 1×1 и разворачивается,
	// только когда в открытое окно ушли два свежих кадра.
	if(!m_peeking)
	{
		m_peeking = true;
		m_peekPresents = m_presents;
		m_window.SetWindowPos(&CWnd::wndTop, 0, 0, 1, 1, SWP_NOACTIVATE | SWP_SHOWWINDOW);
		return;
	}
	if(m_presents < m_peekPresents + 2)
		return;
	m_peeking = false;
	CRect client;
	m_window.GetParent()->GetClientRect(&client);
	m_window.SetWindowPos(&CWnd::wndTop, 0, 0, client.Width(), client.Height(), SWP_NOACTIVATE | SWP_SHOWWINDOW);
	m_deferred = false;
}


void GpuLayer::FitWindow(CSize size)
{
	if(!m_shown || m_deferred)
		return;
	CRect window;
	m_window.GetWindowRect(&window);
	m_window.GetParent()->ScreenToClient(&window);
	if(window != CRect{CPoint{0, 0}, size})
		m_window.SetWindowPos(nullptr, 0, 0, size.cx, size.cy, SWP_NOACTIVATE | SWP_NOZORDER);
}


void GpuLayer::Run()
{
#if MPT_OS_WINDOWS
	std::unique_ptr<GpuDevice> device;
	while(!m_stop)
	{
		{
			std::unique_lock<std::mutex> lock{m_mutex};
			const auto wanted = [this] { return m_stop || m_running; };
			if(device && !m_wake.wait_for(lock, KeepDevice, wanted))
			{
				m_live = false;
				lock.unlock();
				device.reset();
				lock.lock();
			}
			m_wake.wait(lock, wanted);
		}
		if(m_stop)
			break;
		// Вкладка скрыта или окно свёрнуто: показывать некому, но слой ещё может понадобиться.
		if(device && ((!m_deferred && !::IsWindowVisible(m_hwnd)) || ::IsIconic(::GetAncestor(m_hwnd, GA_ROOT))))
		{
			::Sleep(30);
			continue;
		}
		// Скрытая цепочка кадров не сообщает о готовности, и ожидание длилось 100 мс:
		// слой открывался с кадром, отставшим на несколько кадров, и паттерн на миг
		// прыгал назад. Пока слой готовится, кадры идут в такт монитору без ожидания.
		if(device && m_deferred)
			::DwmFlush();
		else if(device)
			::WaitForSingleObject(device->frameReady, 100);
		const uint64 generation = m_generation;
		if(!m_running)
			continue;
		const CSize size = TakeNew();
		if(size.cx <= 0 || size.cy <= 0)
		{
			::Sleep(1);
			continue;
		}
		bool ok = true;
		if(!device)
		{
			device = std::make_unique<GpuDevice>();
			ok = device->Create(m_hwnd, size.cx, size.cy);
			// Создание устройства занимает до сотни миллисекунд: взятая до него картинка
			// устарела на несколько строк, и первый кадр показал бы паттерн позади.
			// Берём свежую на следующем круге.
			if(ok)
				continue;
		}
		if(!ok || !device->Resize(size.cx, size.cy) || !Render(*device, HeardAtNextFrame()))
		{
			m_live = false;
			m_failed = true;
			break;
		}
		if(generation == m_generation && m_running)
		{
			m_presentedGeneration = generation;
			m_live = true;
			m_presents++;
		}
		// Экран заблокирован или открыт другой рабочий стол: Windows такт монитора больше
		// не держит, и кадры шли бы без остановки, занимая целое ядро.
		if(device->occluded && !m_deferred)
			::Sleep(30);
		for(uint32 skip = m_every; skip > 1 && !m_stop; skip--)
			::DwmFlush();
	}
#else
#endif
}


// Кадр готовится к ближайшему обновлению монитора: на этот момент и положение.
double GpuLayer::HeardAtNextFrame()
{
#if MPT_OS_WINDOWS
	LARGE_INTEGER freq, counter;
	::QueryPerformanceFrequency(&freq);
	::QueryPerformanceCounter(&counter);
	int64 shownAt = counter.QuadPart;
	DWM_TIMING_INFO timing{};
	timing.cbSize = sizeof(timing);
	if(SUCCEEDED(::DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.qpcRefreshPeriod > 0)
	{
		const int64 vblank = static_cast<int64>(timing.qpcVBlank), period = static_cast<int64>(timing.qpcRefreshPeriod);
		shownAt = (counter.QuadPart <= vblank) ? vblank : vblank + ((counter.QuadPart - vblank) / period + 1) * period;
		// Кадры идут на экран подряд, а поток просыпается то до обновления, то сразу после.
		// Пока расхождение не больше кадра, следующий кадр — ровно через одно обновление.
		const int64 off = mpt::saturate_round<int64>(static_cast<double>(shownAt - (m_lastShownAt + period)) / static_cast<double>(period));
		// Окно может стоять на мониторе с другой частотой — тогда считать по этому нельзя.
		m_framePeriod += (static_cast<double>(std::min(counter.QuadPart - m_lastFrame, 8 * period)) - m_framePeriod) * 0.05;
		m_lastFrame = counter.QuadPart;
		if(std::abs(off) <= 1 && std::abs(m_framePeriod - static_cast<double>(period)) < period * 0.1)
			shownAt -= off * period;
	}
	m_lastShownAt = shownAt;
	return m_clock->Heard(static_cast<double>(shownAt) / static_cast<double>(freq.QuadPart), m_reader);
#else
	return 0.0;
#endif
}

OPENMPT_NAMESPACE_END
