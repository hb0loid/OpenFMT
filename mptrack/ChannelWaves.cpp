/*
 * ChannelWaves.cpp
 * ----------------
 * Purpose: Draws the waves of the channels into memory, for a GpuLayer
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "ChannelWaves.h"
#include "ChannelScopeGrid.h"
#include "GpuDevice.h"
#include "GpuLayer.h"

OPENMPT_NAMESPACE_BEGIN

static uint32 Pixel(COLORREF color)
{
	return 0xFF000000u | (GetRValue(color) << 16) | (GetGValue(color) << 8) | GetBValue(color);
}


static CRect Union(const CRect &a, const CRect &b)
{
	CRect result;
	result.UnionRect(&a, &b);
	return result;
}


void ChannelWaves::SetPicture(const GpuPicture &picture, int height, const std::vector<Area> &areas, const Look &look)
{
	m_look = look;
	m_width = picture.Width();
	m_height = picture.Pixels() ? height : 0;
	m_places.clear();
	m_allChanged = true;
	if(m_height <= 0)
		return;
	const size_t size = static_cast<size_t>(m_width) * m_height;
	m_pixels.assign(picture.Pixels(), picture.Pixels() + size);
	const CRect bounds{0, 0, m_width, m_height};
	for(const Area &area : areas)
	{
		if(area.channel >= ChannelScopes::Channels)
			continue;
		Fill(area.rect, m_look.back);
		Place place;
		place.area = area;
		// Точек в подписях немного: собираем их один раз на картинку.
		const CRect rect = area.rect & bounds;
		for(int layer = 0; layer < m_look.numLabels; layer++)
		{
			const uint32 *mask = picture.Pixels() + size * (layer + 1);
			const uint32 color = Pixel((area.muted && layer == m_look.numLabels - 1) ? MutedLabel : m_look.labels[layer]);
			for(int y = rect.top; y < rect.bottom; y++)
			{
				for(int x = rect.left; x < rect.right; x++)
				{
					const uint32 at = static_cast<uint32>(y * m_width + x);
					if(const uint32 cover = mask[at] & 0xFFFFFF; cover != 0)
						place.labels.push_back({at, cover, color});
				}
			}
		}
		m_places.push_back(std::move(place));
	}
	m_base = m_pixels;
}


bool ChannelWaves::Update(GpuDevice &device, size_t slot, const ChannelScopes &scopes, double heard)
{
#if MPT_OS_WINDOWS
	if(m_height <= 0)
		return true;
	auto &bitmap = device.pictures[slot];
	m_changed.clear();
	for(Place &place : m_places)
		DrawArea(place, scopes, heard);
	if(m_allChanged || !bitmap)
	{
		m_allChanged = false;
		return device.Upload(bitmap, m_pixels.data(), m_width, m_height);
	}
	for(const CRect &rect : m_changed)
	{
		if(!device.Upload(*bitmap.Get(), m_pixels.data(), m_width, rect))
			return false;
	}
	return true;
#else
	MPT_UNUSED_VARIABLE(device);
	MPT_UNUSED_VARIABLE(slot);
	MPT_UNUSED_VARIABLE(scopes);
	MPT_UNUSED_VARIABLE(heard);
	return false;
#endif
}


void ChannelWaves::Fill(const CRect &rect, COLORREF color)
{
	const CRect area = rect & CRect{0, 0, m_width, m_height};
	for(int y = area.top; y < area.bottom; y++)
	{
		const auto line = m_pixels.begin() + static_cast<size_t>(y) * m_width;
		std::fill(line + area.left, line + area.right, Pixel(color));
	}
}


void ChannelWaves::DrawArea(Place &place, const ChannelScopes &scopes, double heard)
{
	const CRect bounds{0, 0, m_width, m_height}, rect = place.area.rect;
	constexpr uint32 Span = ChannelScopes::ShownSpan, Search = ChannelScopes::ShownSearch;
	m_samples.resize(Span + Search);
	const CHANNELINDEX chn = place.area.channel;
	float peak = 0.0f, pan = 0.0f;
	const bool audible = scopes.Read(chn, m_samples.data(), Span + Search, heard, peak, pan) && peak > ChannelScopes::SilencePeak;
	if(audible)
		ScopePan::Follow(m_pan[chn], pan, !m_audible[chn]);
	m_audible[chn] = audible;
	// Усиление своё у каждого канала: громкое ужимается сразу, тихое растягивается плавно.
	float &gain = m_gain[chn];
	const float wanted = audible ? 0.45f / peak : gain;
	gain = (wanted < gain) ? wanted : gain + (wanted - gain) * 0.05f;
	gain = std::clamp(gain, 0.2f, 0.45f / ChannelScopes::SilencePeak);

	// Сначала считаем, что куда ляжет, потом стираем прошлый кадр только там.
	std::array<CRect, 2> drawn{};
	const CRect area = ScopePan::DrawTo([&](const CRect &part, COLORREF) { drawn[1] = Union(drawn[1], part); },
		rect, m_look.back, m_look.wave, m_pan[chn], audible, m_look.lineWidth);
	const int middle = area.top + area.Height() / 2;
	m_columns.clear();
	if(audible)
	{
		const double start = m_stabilizers[chn].Find(m_samples.data(), Span, Search);
		const int thickness = m_look.waveWidth;
		int top = area.bottom, bottom = area.top;
		const auto column = [&](int x, int from, int to)
		{
			if(from > to)
				std::swap(from, to);
			m_columns.push_back({x, from, to + thickness});
			top = std::min(top, from);
			bottom = std::max(bottom, to + thickness);
		};
		const auto at = [&](float value) { return std::clamp<int>(middle - static_cast<int>(value * gain * area.Height() * 0.5f), area.top, area.bottom - 1); };
		int previous = -1;
		ScopeStabilizer::ForEachColumn(m_samples.data(), Span + Search, start, Span, area.Width(), [&](int x, float low, float high)
		{
			const bool downwards = (x & 1) != 0;
			const int upper = at(high), lower = at(low);
			const int first = downwards ? upper : lower, last = downwards ? lower : upper;
			// Соседние столбцы соединяются на полпути, как у наклонной линии.
			if(previous >= 0)
			{
				const int half = (previous + first) / 2;
				column(area.left + x - 1, previous, half);
				column(area.left + x, half, first);
			}
			column(area.left + x, upper, lower);
			previous = last;
		});
		if(top < bottom)
			drawn[0] = CRect{area.left, top, area.right, bottom} & rect;
	} else
	{
		m_stabilizers[chn].Reset();
		drawn[0] = CRect{rect.left, middle, rect.right, middle + m_look.waveWidth} & rect;
	}

	const size_t firstChanged = m_changed.size();
	for(size_t i = 0; i < drawn.size(); i++)
	{
		const CRect changed = Union(place.drawn[i], drawn[i]) & bounds;
		place.drawn[i] = drawn[i];
		for(int y = changed.top; y < changed.bottom; y++)
		{
			const size_t line = static_cast<size_t>(y) * m_width;
			std::copy(m_base.begin() + line + changed.left, m_base.begin() + line + changed.right, m_pixels.begin() + line + changed.left);
		}
		if(!changed.IsRectEmpty())
			m_changed.push_back(changed);
	}

	ScopePan::DrawTo([this](const CRect &part, COLORREF color) { Fill(part, color); }, rect, m_look.back, m_look.wave, m_pan[chn], audible, m_look.lineWidth);
	if(!audible)
		Fill(drawn[0], m_look.quiet);
	const uint32 color = Pixel(ScopePan::Tint(m_look.wave, m_pan[chn]));
	const CRect visible = rect & bounds;
	for(const Column &column : m_columns)
	{
		const int right = std::min<int>(column.x + m_look.waveWidth, visible.right), bottom = std::min<int>(column.to, visible.bottom);
		for(int x = std::max<int>(column.x, visible.left); x < right; x++)
		{
			for(int y = std::max<int>(column.from, visible.top); y < bottom; y++)
				m_pixels[static_cast<size_t>(y) * m_width + x] = color;
		}
	}

	// Подпись ложится заново только там, где под ней всё стёрто, иначе она густела бы.
	for(const LabelPixel &pixel : place.labels)
	{
		if(!m_allChanged)
		{
			const CPoint point(pixel.at % m_width, pixel.at / m_width);
			if(std::none_of(m_changed.begin() + firstChanged, m_changed.end(), [&](const CRect &changed) { return changed.PtInRect(point); }))
				continue;
		}
		uint32 &to = m_pixels[pixel.at];
		uint32 result = 0xFF000000u;
		for(int shift = 0; shift < 24; shift += 8)
		{
			const uint32 cover = (pixel.cover >> shift) & 0xFF, from = (to >> shift) & 0xFF, part = (pixel.color >> shift) & 0xFF;
			result |= ((from * (255 - cover) + part * cover + 127) / 255) << shift;
		}
		to = result;
	}
}

OPENMPT_NAMESPACE_END
