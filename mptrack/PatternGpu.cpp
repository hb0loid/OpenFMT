/*
 * PatternGpu.cpp
 * --------------
 * Purpose: Shows the playing pattern through the graphics card
 * Notes  : See PatternGpu.h
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "PatternGpu.h"
#include "ChannelScopeGrid.h"
#include "StreamClock.h"
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")

OPENMPT_NAMESPACE_BEGIN

using Microsoft::WRL::ComPtr;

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
	}
	return ::DefWindowProc(hwnd, msg, wParam, lParam);
}


HDC PatternGpu::Picture::Prepare(int width, int height)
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


void PatternGpu::Picture::Free()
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


struct PatternGpu::Device
{
	ComPtr<ID3D11Device> d3d;
	ComPtr<IDXGISwapChain2> chain;
	ComPtr<ID2D1Factory1> factory;
	ComPtr<ID2D1DeviceContext> context;
	ComPtr<ID2D1Bitmap1> target;
	ComPtr<ID2D1Bitmap> body, header;
	HANDLE frameReady = nullptr;
	int width = 0, height = 0;

	static constexpr UINT ChainFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
	static D2D1_PIXEL_FORMAT Format() { return D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE); }

	~Device()
	{
		if(frameReady)
			::CloseHandle(frameReady);
	}

	bool Create(HWND hwnd, int newWidth, int newHeight)
	{
		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> adapter;
		ComPtr<IDXGIFactory2> dxgiFactory;
		ComPtr<IDXGISwapChain1> firstChain;
		ComPtr<ID2D1Device> d2d;
		if(FAILED(::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr))
		   || FAILED(d3d.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory))))
			return false;
		DXGI_SWAP_CHAIN_DESC1 desc{};
		desc.Width = newWidth;
		desc.Height = newHeight;
		desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		desc.BufferCount = 2;
		desc.Scaling = DXGI_SCALING_NONE;
		desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
		desc.Flags = ChainFlags;
		if(FAILED(dxgiFactory->CreateSwapChainForHwnd(d3d.Get(), hwnd, &desc, nullptr, nullptr, &firstChain)) || FAILED(firstChain.As(&chain)))
			return false;
		dxgiFactory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
		chain->SetMaximumFrameLatency(1);
		frameReady = chain->GetFrameLatencyWaitableObject();
		if(FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()))
		   || FAILED(factory->CreateDevice(dxgi.Get(), &d2d)) || FAILED(d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context)))
			return false;
		context->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
		width = newWidth;
		height = newHeight;
		return Attach();
	}

	bool Attach()
	{
		ComPtr<IDXGISurface> surface;
		const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, Format());
		if(FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&surface))) || FAILED(context->CreateBitmapFromDxgiSurface(surface.Get(), &properties, &target)))
			return false;
		context->SetTarget(target.Get());
		return true;
	}

	bool Resize(int newWidth, int newHeight)
	{
		if(newWidth == width && newHeight == height)
			return true;
		context->SetTarget(nullptr);
		target.Reset();
		width = newWidth;
		height = newHeight;
		return SUCCEEDED(chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, ChainFlags)) && Attach();
	}

	bool Upload(ComPtr<ID2D1Bitmap> &bitmap, const uint32 *pixels, int newWidth, int newHeight)
	{
		const auto size = D2D1::SizeU(newWidth, newHeight);
		if(bitmap && bitmap->GetPixelSize().width == size.width && bitmap->GetPixelSize().height == size.height)
			return SUCCEEDED(bitmap->CopyFromMemory(nullptr, pixels, newWidth * 4));
		bitmap.Reset();
		return SUCCEEDED(context->CreateBitmap(size, pixels, newWidth * 4, D2D1::BitmapProperties(Format()), &bitmap));
	}
};


PatternGpu::~PatternGpu()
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
}


bool PatternGpu::Start(CWnd &parent, StreamClock &clock, const ChannelScopes &scopes)
{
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
		wc.lpszClassName = _T("OpenFMTPatternGpu");
		return ::RegisterClass(&wc);
	}();
	CRect client;
	parent.GetClientRect(&client);
	if(!windowClass || !m_window.CreateEx(0, _T("OpenFMTPatternGpu"), _T(""), WS_CHILD, client, &parent, 0))
	{
		m_failed = true;
		return false;
	}
	m_hwnd = m_window.m_hWnd;
	m_clock = &clock;
	m_scopes = &scopes;
	m_gain.fill(1.0f);
	m_thread = std::thread([this] { Run(); });
	return true;
}


void PatternGpu::Show(bool show)
{
	if(show == m_shown || !m_hwnd)
		return;
	m_shown = show;
	if(show)
	{
		CRect client;
		m_window.GetParent()->GetClientRect(&client);
		m_window.SetWindowPos(&CWnd::wndTop, 0, 0, client.Width(), client.Height(), SWP_NOACTIVATE | SWP_SHOWWINDOW);
	} else
	{
		m_window.ShowWindow(SW_HIDE);
	}
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		m_running = show;
	}
	m_wake.notify_all();
}


HDC PatternGpu::BeginBody(const Layout &layout)
{
	Body &body = m_body.items[m_body.writing];
	body.layout = layout;
	return body.picture.Prepare(layout.width, layout.BodyHeight() + layout.BarHeight());
}


void PatternGpu::EndBody(const Motion &motion)
{
	::GdiFlush();
	const Layout layout = m_body.items[m_body.writing].layout;
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		m_body.items[m_body.writing].motion = motion;
		std::swap(m_body.writing, m_body.ready);
		m_body.fresh = true;
	}
	CRect client;
	m_window.GetClientRect(&client);
	if(m_shown && (client.Width() != layout.width || client.Height() != layout.height))
		m_window.SetWindowPos(nullptr, 0, 0, layout.width, layout.height, SWP_NOACTIVATE | SWP_NOZORDER);
}


HDC PatternGpu::BeginHeader(const Layout &layout)
{
	Header &header = m_header.items[m_header.writing];
	header.layout = layout;
	HDC dc = header.picture.Prepare(layout.width, layout.headerHeight * 3);
	if(dc)
		::PatBlt(dc, 0, layout.headerHeight, layout.width, layout.headerHeight * 2, BLACKNESS);
	return dc;
}


void PatternGpu::EndHeader(std::vector<ScopeArea> &&scopes)
{
	::GdiFlush();
	std::lock_guard<std::mutex> lock{m_mutex};
	m_header.items[m_header.writing].scopes = std::move(scopes);
	std::swap(m_header.writing, m_header.ready);
	m_header.fresh = true;
}


void PatternGpu::SetMotion(const Motion &motion)
{
	std::lock_guard<std::mutex> lock{m_mutex};
	for(const size_t index : {m_body.ready, m_body.reading})
	{
		if(m_body.items[index].motion.SameRow(motion))
			m_body.items[index].motion = motion;
	}
}


void PatternGpu::Run()
{
	std::unique_ptr<Device> device;
	while(!m_stop)
	{
		{
			std::unique_lock<std::mutex> lock{m_mutex};
			m_wake.wait(lock, [this] { return m_stop || m_running; });
		}
		if(m_stop)
			break;
		// Вкладка скрыта: показывать некому, но слой ещё может понадобиться.
		if(device && !::IsWindowVisible(m_hwnd))
		{
			::Sleep(30);
			continue;
		}
		if(device)
			::WaitForSingleObject(device->frameReady, 100);
		Layout layout;
		{
			std::lock_guard<std::mutex> lock{m_mutex};
			if(m_body.fresh)
			{
				std::swap(m_body.ready, m_body.reading);
				m_body.fresh = false;
				layout = m_body.items[m_body.reading].layout;
			}
		}
		if(layout.width > 0)
		{
			bool ok = true;
			if(!device)
			{
				device = std::make_unique<Device>();
				ok = device->Create(m_hwnd, layout.width, layout.height);
			}
			const Picture &picture = m_body.items[m_body.reading].picture;
			if(!ok || !device->Resize(layout.width, layout.height) || !device->Upload(device->body, picture.Pixels(), picture.Width(), picture.Height()))
			{
				m_failed = true;
				break;
			}
		}
		if(!device)
		{
			::Sleep(1);
			continue;
		}
		if(!RenderFrame(*device))
		{
			m_failed = true;
			break;
		}
	}
}


bool PatternGpu::RenderFrame(Device &device)
{
	// Кадр готовится к ближайшему обновлению монитора: на этот момент и положение.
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
	const double heard = m_clock->Heard(static_cast<double>(shownAt) / static_cast<double>(freq.QuadPart), m_reader);

	Layout layout;
	Motion motion;
	bool newHeader = false;
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		layout = m_body.items[m_body.reading].layout;
		motion = m_body.items[m_body.reading].motion;
		if(m_header.fresh)
		{
			std::swap(m_header.ready, m_header.reading);
			m_header.fresh = false;
			newHeader = true;
		}
	}
	if(newHeader)
		CollectLabels();
	if(motion.direction == 0)
	{
		m_offset = 0.0;
	} else if(heard >= 0.0 && motion.length > 0.0)
	{
		const double passed = std::max(0.0, (heard - motion.start) / motion.length);
		if(motion.direction > 0)
			m_offset = std::min(passed, motion.ahead ? SpareRows - 1.0 : 1.0) * layout.rowHeight;
		else
			m_offset = std::max(0.0, 1.0 - passed) * layout.rowHeight;
	}

	ComposeHeader(heard);
	if(m_headerHeight > 0 && !device.Upload(device.header, m_headerPixels.data(), m_headerWidth, m_headerHeight))
		return false;

	ID2D1DeviceContext &context = *device.context.Get();
	context.BeginDraw();
	const float width = static_cast<float>(layout.width), top = static_cast<float>(layout.headerHeight), offset = static_cast<float>(m_offset);
	const float bodyHeight = static_cast<float>(layout.BodyHeight());
	const auto strip = [&](float from, float to, float sourceTop, float sourceHeight, float y)
	{
		context.PushAxisAlignedClip(D2D1::RectF(0.0f, from, width, to), D2D1_ANTIALIAS_MODE_ALIASED);
		const auto source = D2D1::RectF(0.0f, sourceTop, width, sourceTop + sourceHeight);
		context.DrawBitmap(device.body.Get(), D2D1::RectF(0.0f, y, width, y + sourceHeight), 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &source);
		context.PopAxisAlignedClip();
	};
	strip(top, static_cast<float>(layout.height), 0.0f, bodyHeight, top - offset);
	const float barTop = top + layout.barTop;
	strip(barTop, std::min(barTop + layout.rowHeight, static_cast<float>(layout.height)), bodyHeight, static_cast<float>(layout.BarHeight()), barTop - offset);
	if(device.header && m_headerHeight > 0)
		context.DrawBitmap(device.header.Get(), D2D1::RectF(0.0f, 0.0f, static_cast<float>(m_headerWidth), static_cast<float>(m_headerHeight)), 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
	if(FAILED(context.EndDraw()))
		return false;
	return SUCCEEDED(device.chain->Present(1, 0));
}


static uint32 Pixel(COLORREF color)
{
	return 0xFF000000u | (GetRValue(color) << 16) | (GetGValue(color) << 8) | GetBValue(color);
}


// Подписи занимают немногие точки, и те меняются редко: собираем их один раз на картинку.
// Маска — белым по чёрному: яркость каждой составляющей и есть её непрозрачность.
void PatternGpu::CollectLabels()
{
	const Header &header = m_header.items[m_header.reading];
	const int width = header.picture.Width(), height = header.layout.headerHeight;
	m_labels.clear();
	if(!header.picture.Pixels() || height <= 0)
		return;
	constexpr std::array<uint32, 2> colors{0x080A10, 0x96A2B0};
	for(size_t layer = 0; layer < colors.size(); layer++)
	{
		const uint32 *mask = header.picture.Pixels() + static_cast<size_t>(width) * height * (layer + 1);
		for(const ScopeArea &area : header.scopes)
		{
			const CRect rect = area.rect & CRect{0, 0, width, height};
			for(int y = rect.top; y < rect.bottom; y++)
			{
				for(int x = rect.left; x < rect.right; x++)
				{
					const uint32 at = static_cast<uint32>(y * width + x);
					if(const uint32 cover = mask[at] & 0xFFFFFF; cover != 0)
						m_labels.push_back({at, cover, colors[layer]});
				}
			}
		}
	}
}


// Шапка собирается в памяти: готовые кнопки, на них волны, поверх волн подписи.
void PatternGpu::ComposeHeader(double heard)
{
	const Header &header = m_header.items[m_header.reading];
	const Picture &picture = header.picture;
	m_headerWidth = picture.Width();
	m_headerHeight = header.layout.headerHeight;
	if(!picture.Pixels() || m_headerHeight <= 0)
	{
		m_headerHeight = 0;
		return;
	}
	const size_t size = static_cast<size_t>(m_headerWidth) * m_headerHeight;
	m_headerPixels.assign(picture.Pixels(), picture.Pixels() + size);
	for(const ScopeArea &area : header.scopes)
	{
		if(area.channel < ChannelScopes::Channels)
			DrawScope(area, heard, header.layout.lineWidth);
	}
	for(const LabelPixel &pixel : m_labels)
	{
		uint32 &to = m_headerPixels[pixel.at];
		uint32 result = 0xFF000000u;
		for(int shift = 0; shift < 24; shift += 8)
		{
			const uint32 cover = (pixel.cover >> shift) & 0xFF, from = (to >> shift) & 0xFF, color = (pixel.color >> shift) & 0xFF;
			result |= ((from * (255 - cover) + color * cover + 127) / 255) << shift;
		}
		to = result;
	}
}


void PatternGpu::DrawScope(const ScopeArea &scope, double heard, int lineWidth)
{
	const CRect bounds{0, 0, m_headerWidth, m_headerHeight};
	const auto fill = [&](const CRect &rect, COLORREF color)
	{
		const CRect area = rect & bounds;
		for(int y = area.top; y < area.bottom; y++)
		{
			const auto line = m_headerPixels.begin() + static_cast<size_t>(y) * m_headerWidth;
			std::fill(line + area.left, line + area.right, Pixel(color));
		}
	};
	constexpr COLORREF back = RGB(0x12, 0x14, 0x1C), wave = RGB(0x60, 0xE8, 0x90);
	fill(scope.rect, back);

	constexpr uint32 Span = ChannelScopes::ShownSpan, Search = ChannelScopes::ShownSearch;
	m_samples.resize(Span + Search);
	const CHANNELINDEX chn = scope.channel;
	float peak = 0.0f, pan = 0.0f;
	const bool audible = m_scopes->Read(chn, m_samples.data(), Span + Search, heard, peak, pan) && peak > ChannelScopes::SilencePeak;
	if(audible)
		ScopePan::Follow(m_pan[chn], pan, !m_audible[chn]);
	m_audible[chn] = audible;
	// Усиление своё у каждого канала: громкое ужимается сразу, тихое растягивается плавно.
	float &gain = m_gain[chn];
	const float wanted = audible ? 0.45f / peak : gain;
	gain = (wanted < gain) ? wanted : gain + (wanted - gain) * 0.05f;
	gain = std::clamp(gain, 0.2f, 0.45f / ChannelScopes::SilencePeak);

	const CRect area = ScopePan::DrawTo(fill, scope.rect, back, wave, m_pan[chn], audible, lineWidth);
	const int middle = area.top + area.Height() / 2;
	if(!audible)
	{
		m_stabilizers[chn].Reset();
		fill(CRect{scope.rect.left, middle, scope.rect.right, middle + 1}, RGB(0x38, 0x4C, 0x42));
		return;
	}
	const uint32 color = Pixel(ScopePan::Tint(wave, m_pan[chn]));
	const double start = m_stabilizers[chn].Find(m_samples.data(), Span, Search);
	const auto column = [&](int x, int from, int to)
	{
		if(x < bounds.left || x >= bounds.right)
			return;
		if(from > to)
			std::swap(from, to);
		for(int y = std::max<int>(from, bounds.top); y <= std::min<int>(to, bounds.bottom - 1); y++)
			m_headerPixels[static_cast<size_t>(y) * m_headerWidth + x] = color;
	};
	const auto place = [&](float value) { return std::clamp<int>(middle - static_cast<int>(value * gain * area.Height() * 0.5f), area.top, area.bottom - 1); };
	int previous = -1;
	ScopeStabilizer::ForEachColumn(m_samples.data(), Span + Search, start, Span, area.Width(), [&](int x, float low, float high)
	{
		const bool downwards = (x & 1) != 0;
		const int top = place(high), bottom = place(low);
		const int first = downwards ? top : bottom, last = downwards ? bottom : top;
		// Соседние столбцы соединяются на полпути, как у наклонной линии.
		if(previous >= 0)
		{
			const int half = (previous + first) / 2;
			column(area.left + x - 1, previous, half);
			column(area.left + x, half, first);
		}
		column(area.left + x, top, bottom);
		previous = last;
	});
}

OPENMPT_NAMESPACE_END
