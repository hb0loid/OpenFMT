/*
 * PatternGpu.h
 * ------------
 * Purpose: Shows the playing pattern through the graphics card
 * Notes  : The pattern view draws its rows once per row into a picture. A thread
 *          of its own moves that picture with the sound and draws the channel
 *          oscilloscopes, on every frame of the monitor, so that a busy window
 *          does not hold the scrolling up.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "ChannelWaves.h"
#include "GpuLayer.h"
#include <vector>

OPENMPT_NAMESPACE_BEGIN

// Пока слой показан, паттерн рисует не на экран, а сюда; без видеокарты или при её
// отказе Usable() — false, и всё рисуется по-старому.
class PatternGpu final : public GpuLayer
{
public:
	// Когда началась строка игры и сколько она длится, в отсчётах потока устройства.
	struct Motion
	{
		ROWINDEX row = ROWINDEX_INVALID;
		ORDERINDEX order = 0;
		PATTERNINDEX pattern = 0;
		double start = 0.0, length = 0.0;
		int direction = 0;   // 1 — дальше следующая строка, -1 — предыдущая, 0 — строка стоит
		bool ahead = false;  // Следующая строка уже нарисована ниже, можно ехать и за конец этой
		bool SameRow(const Motion &other) const { return row == other.row && order == other.order && pattern == other.pattern; }
	};

	using ScopeArea = ChannelWaves::Area;

	// Запас строк ниже окна: картинка едет дальше, даже если новая строка ещё не нарисована.
	// Столько же строк лежит в полосе игры.
	static constexpr int SpareRows = 3;

	struct Layout
	{
		int width = 0, height = 0, headerHeight = 0, rowHeight = 0;
		int barTop = 0;  // Место полосы игры от верха строк
		int lineWidth = 1;
		int BarHeight() const { return SpareRows * rowHeight; }
		int BodyHeight() const { return std::max(0, height - headerHeight) + SpareRows * rowHeight; }
	};

	~PatternGpu() { Stop(); }

	bool Start(CWnd &parent, StreamClock &clock, const ChannelScopes &scopes);

	// Картинка строк: сверху строки без полосы игры, под ними — те же строки в её цвете.
	HDC BeginBody(const Layout &layout);
	void EndBody(const Motion &motion);
	// Картинка шапки и под ней — маски подписей (тень и текст), которые лягут поверх волн.
	HDC BeginHeader(const Layout &layout);
	void EndHeader(std::vector<ScopeArea> &&scopes);
	void SetMotion(const Motion &motion);

protected:
	struct Body
	{
		GpuPicture picture;
		Layout layout;
		Motion motion;
		uint64 generation = 0;  // при каком показе нарисована
	};
	struct Header
	{
		GpuPicture picture;
		Layout layout;
		std::vector<ScopeArea> scopes;
		uint64 generation = 0;
	};

	CSize TakeNew() override;
	bool Render(GpuDevice &device, double heard) override;

	GpuExchange<Body> m_body;
	GpuExchange<Header> m_header;
	const ChannelScopes *m_scopes = nullptr;

	// Только поток показа.
	ChannelWaves m_waves;
	double m_offset = 0.0;
	bool m_newBody = false;
};

OPENMPT_NAMESPACE_END
