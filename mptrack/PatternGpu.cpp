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
#include "GpuDevice.h"

OPENMPT_NAMESPACE_BEGIN

bool PatternGpu::Start(CWnd &parent, StreamClock &clock, const ChannelScopes &scopes)
{
	m_scopes = &scopes;
	return GpuLayer::Start(parent, clock);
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
		m_body.items[m_body.writing].generation = Generation();
		m_body.Publish();
	}
	FitWindow(CSize{layout.width, layout.height});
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
	m_header.items[m_header.writing].generation = Generation();
	m_header.Publish();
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


CSize PatternGpu::TakeNew()
{
	bool newHeader = false;
	CSize size;
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		m_newBody |= m_body.Take();
		newHeader = m_header.Take();
		const Layout &layout = m_body.items[m_body.reading].layout;
		size = CSize{layout.width, layout.height};
		// В начале игры в буферах ещё лежат строки и шапка прошлого показа (там, где
		// паттерн стоял раньше). Пока окно не нарисовало новые, кадр не выводим.
		if(m_body.items[m_body.reading].generation != Generation() || m_header.items[m_header.reading].generation != Generation())
			size = {};
	}
	if(newHeader)
	{
		const Header &header = m_header.items[m_header.reading];
		ChannelWaves::Look look;
		look.back = RGB(0x12, 0x14, 0x1C);
		look.wave = RGB(0x60, 0xE8, 0x90);
		look.quiet = RGB(0x38, 0x4C, 0x42);
		look.lineWidth = header.layout.lineWidth;
		look.labels = {RGB(0x08, 0x0A, 0x10), RGB(0x96, 0xA2, 0xB0)};
		look.numLabels = 2;
		m_waves.SetPicture(header.picture, header.layout.headerHeight, header.scopes, look);
	}
	return size;
}


bool PatternGpu::Render(GpuDevice &device, double heard)
{
#if MPT_OS_WINDOWS
	Layout layout;
	Motion motion;
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		layout = m_body.items[m_body.reading].layout;
		motion = m_body.items[m_body.reading].motion;
	}
	if(m_newBody || !device.pictures[0])
	{
		const GpuPicture &picture = m_body.items[m_body.reading].picture;
		if(!device.Upload(device.pictures[0], picture.Pixels(), picture.Width(), picture.Height()))
			return false;
		m_newBody = false;
	}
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

	if(!m_waves.Update(device, 1, *m_scopes, heard))
		return false;

	ID2D1DeviceContext &context = *device.context.Get();
	context.BeginDraw();
	const float width = static_cast<float>(layout.width), top = static_cast<float>(layout.headerHeight), offset = static_cast<float>(m_offset);
	const float bodyHeight = static_cast<float>(layout.BodyHeight());
	const auto strip = [&](float from, float to, float sourceTop, float sourceHeight, float y)
	{
		context.PushAxisAlignedClip(D2D1::RectF(0.0f, from, width, to), D2D1_ANTIALIAS_MODE_ALIASED);
		const auto source = D2D1::RectF(0.0f, sourceTop, width, sourceTop + sourceHeight);
		context.DrawBitmap(device.pictures[0].Get(), D2D1::RectF(0.0f, y, width, y + sourceHeight), 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &source);
		context.PopAxisAlignedClip();
	};
	strip(top, static_cast<float>(layout.height), 0.0f, bodyHeight, top - offset);
	const float barTop = top + layout.barTop;
	strip(barTop, std::min(barTop + layout.rowHeight, static_cast<float>(layout.height)), bodyHeight, static_cast<float>(layout.BarHeight()), barTop - offset);
	if(device.pictures[1] && m_waves.Height() > 0)
		device.Draw(*device.pictures[1].Get(), m_waves.Width(), m_waves.Height());
	return SUCCEEDED(context.EndDraw()) && device.Present();
#else
	MPT_UNUSED_VARIABLE(device);
	MPT_UNUSED_VARIABLE(heard);
	return false;
#endif
}

OPENMPT_NAMESPACE_END
