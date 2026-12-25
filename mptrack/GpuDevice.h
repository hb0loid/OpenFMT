/*
 * GpuDevice.h
 * -----------
 * Purpose: Direct3D and Direct2D objects of a GpuLayer
 * Notes  : Only for the files that draw a layer: pulls in the DirectX headers.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include <array>
#if MPT_OS_WINDOWS
#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

OPENMPT_NAMESPACE_BEGIN

// Видеокарта глазами потока показа.
struct GpuDevice
{
	Microsoft::WRL::ComPtr<ID3D11Device> d3d;
	Microsoft::WRL::ComPtr<IDXGISwapChain2> chain;
	Microsoft::WRL::ComPtr<ID2D1Factory1> factory;
	Microsoft::WRL::ComPtr<ID2D1DeviceContext> context;
	Microsoft::WRL::ComPtr<ID2D1Bitmap1> target;
	std::array<Microsoft::WRL::ComPtr<ID2D1Bitmap>, 2> pictures;  // Что в них лежит, решает сам слой
	HANDLE frameReady = nullptr;
	int width = 0, height = 0;

	static constexpr UINT ChainFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
	static D2D1_PIXEL_FORMAT Format() { return D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE); }

	~GpuDevice()
	{
		// Пока старая цепочка кадров не отпущена до конца, новую на том же окне не создать.
		if(context)
			context->SetTarget(nullptr);
		target.Reset();
		pictures = {};
		context.Reset();
		factory.Reset();
		chain.Reset();
		if(d3d)
		{
			Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediate;
			d3d->GetImmediateContext(&immediate);
			immediate->ClearState();
			immediate->Flush();
		}
		if(frameReady)
			::CloseHandle(frameReady);
	}

	bool Create(HWND hwnd, int newWidth, int newHeight)
	{
		Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
		Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
		Microsoft::WRL::ComPtr<IDXGIFactory2> dxgiFactory;
		Microsoft::WRL::ComPtr<IDXGISwapChain1> firstChain;
		Microsoft::WRL::ComPtr<ID2D1Device> d2d;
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
		Microsoft::WRL::ComPtr<IDXGISurface> surface;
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

	bool Upload(Microsoft::WRL::ComPtr<ID2D1Bitmap> &bitmap, const uint32 *pixels, int newWidth, int newHeight)
	{
		const auto size = D2D1::SizeU(newWidth, newHeight);
		if(bitmap && bitmap->GetPixelSize().width == size.width && bitmap->GetPixelSize().height == size.height)
			return SUCCEEDED(bitmap->CopyFromMemory(nullptr, pixels, newWidth * 4));
		bitmap.Reset();
		return SUCCEEDED(context->CreateBitmap(size, pixels, newWidth * 4, D2D1::BitmapProperties(Format()), &bitmap));
	}

	// Только изменившиеся места.
	bool Upload(ID2D1Bitmap &bitmap, const uint32 *pixels, int pitch, const CRect &rect)
	{
		if(rect.IsRectEmpty())
			return true;
		const auto area = D2D1::RectU(rect.left, rect.top, rect.right, rect.bottom);
		return SUCCEEDED(bitmap.CopyFromMemory(&area, pixels + static_cast<size_t>(rect.top) * pitch + rect.left, pitch * 4));
	}

	void Draw(ID2D1Bitmap &bitmap, int width_, int height_)
	{
		context->DrawBitmap(&bitmap, D2D1::RectF(0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_)), 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
	}

	bool Present()
	{
		const HRESULT result = chain->Present(1, 0);
		occluded = (result == DXGI_STATUS_OCCLUDED);
		return SUCCEEDED(result);
	}

	bool occluded = false;  // Последний кадр никому не виден
};

OPENMPT_NAMESPACE_END
#else
OPENMPT_NAMESPACE_BEGIN
struct GpuDevice {};  // Без Direct3D слоёв нет: окна рисуют себя сами
OPENMPT_NAMESPACE_END
#endif
