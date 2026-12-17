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
#include "ScopeStabilizer.h"
#include "StreamClock.h"
#include "../soundlib/ChannelScopes.h"
#include <array>
#include <atomic>
#include <bitset>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

// Прозрачное для мыши окно поверх паттерна. Пока оно показано, паттерн рисует не
// на экран, а сюда; без видеокарты или при её отказе Usable() — false, и всё
// рисуется по-старому.
class PatternGpu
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

	struct ScopeArea
	{
		CRect rect;
		CHANNELINDEX channel = 0;
	};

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

	~PatternGpu();

	bool Start(CWnd &parent, StreamClock &clock, const ChannelScopes &scopes);
	void Show(bool show);
	bool IsShown() const { return m_shown; }
	bool Usable() const { return !m_failed; }

	// Картинка строк: сверху строки без полосы игры, под ними — те же строки в её цвете.
	HDC BeginBody(const Layout &layout);
	void EndBody(const Motion &motion);
	// Картинка шапки и под ней — маски подписей (тень и текст), которые лягут поверх волн.
	HDC BeginHeader(const Layout &layout);
	void EndHeader(std::vector<ScopeArea> &&scopes);
	void SetMotion(const Motion &motion);

protected:
	class Picture
	{
	public:
		Picture() = default;
		Picture(const Picture &) = delete;
		Picture &operator=(const Picture &) = delete;
		~Picture() { Free(); }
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
	struct Body
	{
		Picture picture;
		Layout layout;
		Motion motion;
	};
	struct Header
	{
		Picture picture;
		Layout layout;
		std::vector<ScopeArea> scopes;
	};
	// Окно рисует в один экземпляр, поток показывает другой, третий — готовый и ещё не взятый.
	template <typename T>
	struct Exchange
	{
		std::array<T, 3> items;
		size_t writing = 0, ready = 1, reading = 2;
		bool fresh = false;
	};

	struct Device;
	void Run();
	bool RenderFrame(Device &device);
	void CollectLabels();
	void ComposeHeader(double heard);
	void DrawScope(const ScopeArea &area, double heard, int lineWidth);

	std::mutex m_mutex;
	std::condition_variable m_wake;
	Exchange<Body> m_body;
	Exchange<Header> m_header;
	std::thread m_thread;
	CWnd m_window;
	HWND m_hwnd = nullptr;
	StreamClock *m_clock = nullptr;
	const ChannelScopes *m_scopes = nullptr;
	std::atomic<bool> m_stop{false}, m_running{false}, m_failed{false};
	bool m_shown = false;

	// Только поток показа.
	struct LabelPixel
	{
		uint32 at = 0, cover = 0, color = 0;
	};
	std::vector<LabelPixel> m_labels;
	std::vector<uint32> m_headerPixels;
	int m_headerWidth = 0, m_headerHeight = 0;
	double m_offset = 0.0;
	int64 m_lastShownAt = 0, m_lastFrame = 0;
	double m_framePeriod = 0.0;
	StreamClock::Reader m_reader;
	std::vector<float> m_samples;
	std::array<ScopeStabilizer, ChannelScopes::Channels> m_stabilizers;
	std::array<float, ChannelScopes::Channels> m_gain{}, m_pan{};
	std::bitset<ChannelScopes::Channels> m_audible;
};

OPENMPT_NAMESPACE_END
