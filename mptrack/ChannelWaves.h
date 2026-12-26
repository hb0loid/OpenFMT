/*
 * ChannelWaves.h
 * --------------
 * Purpose: Draws the waves of the channels into memory, for a GpuLayer
 * Notes  : Used by the channel headers of the pattern and by the Scopes tab.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "ScopeStabilizer.h"
#include "../soundlib/ChannelScopes.h"
#include <array>
#include <bitset>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

class GpuPicture;
struct GpuDevice;

class ChannelWaves
{
public:
	// Имя заглушённого канала поверх волны
	static constexpr COLORREF MutedLabel = RGB(0x54, 0x5A, 0x66);

	struct Area
	{
		CRect rect;
		CHANNELINDEX channel = 0;
		bool muted = false;
	};

	struct Look
	{
		COLORREF back = 0, wave = 0, quiet = 0;
		int lineWidth = 1;   // Полоска панорамы
		int waveWidth = 1;
		// Подписи лежат поверх волн. Их маски — белым по чёрному — идут в картинке
		// под ней самой, по одной на цвет. Последний у заглушённых каналов заменяет MutedLabel.
		std::array<COLORREF, 2> labels{};
		int numLabels = 0;
	};

	ChannelWaves() { m_gain.fill(1.0f); }

	// Новая неподвижная часть: верхние height строк картинки, под ними маски подписей.
	void SetPicture(const GpuPicture &picture, int height, const std::vector<Area> &areas, const Look &look);
	// Рисует волны и отправляет изменившееся на видеокарту.
	bool Update(GpuDevice &device, size_t slot, const ChannelScopes &scopes, double heard);
	int Width() const { return m_width; }
	int Height() const { return m_height; }

private:
	struct LabelPixel
	{
		uint32 at = 0, cover = 0, color = 0;
	};
	struct Place
	{
		Area area;
		std::array<CRect, 2> drawn{};  // Что занято прошлым кадром: волна и полоска панорамы
		std::vector<LabelPixel> labels;
	};
	struct Column
	{
		int x, from, to;
	};

	void DrawArea(Place &place, const ChannelScopes &scopes, double heard);
	void Fill(const CRect &rect, COLORREF color);

	std::vector<uint32> m_base, m_pixels;
	std::vector<Place> m_places;
	std::vector<CRect> m_changed;
	bool m_allChanged = true;
	Look m_look;
	int m_width = 0, m_height = 0;

	std::vector<float> m_samples;
	std::vector<Column> m_columns;
	std::array<ScopeStabilizer, ChannelScopes::Channels> m_stabilizers;
	std::array<float, ChannelScopes::Channels> m_gain{}, m_pan{};
	std::bitset<ChannelScopes::Channels> m_audible;
};

OPENMPT_NAMESPACE_END
