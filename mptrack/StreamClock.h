/*
 * StreamClock.h
 * -------------
 * Purpose: Tells which frame of the sound is being heard at a given moment.
 * Notes  : The audio thread reports every block it delivers; everything that
 *          moves with the sound (pattern scrolling, oscilloscopes) asks here.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>

OPENMPT_NAMESPACE_BEGIN

// Звук отдаётся порциями, а слышен ровно. Порция приходит тогда, когда в буфере
// устройства освободилось место, поэтому «сколько отдано минус время» у всех порций
// почти одинаково. Опоздать порция может, прийти раньше срока — нет, так что
// верна самая ранняя из последних.
//
// Запинка — это пропавшее время: все порции после неё отстают от прежнего хода.
// Поэтому порции до большого перерыва забываются сразу. Раньше ход искали по
// последней секунде, и после каждой запинки прокрутка эту секунду стояла.
class StreamClock
{
	struct Block
	{
		double time = 0.0;    // Когда порция отдана, секунды
		double frames = 0.0;  // Сколько отдано всего вместе с ней
	};

	static constexpr size_t NumBlocks = 12;
	static constexpr double Memory = 0.12;   // Столько секунд порция считается свежей
	static constexpr double Step = 0.03;     // Расхождение больше этого догоняется сразу, меньшее — плавно

	mutable std::mutex m_mutex;
	std::array<Block, NumBlocks> m_blocks{};
	size_t m_count = 0, m_next = 0;
	double m_latency = 0.0, m_blockFrames = 0.0;
	double m_rate = 0.0;
	uint32 m_generation = 0;  // Меняется с каждой порцией

	// Только для рисования: ход, по которому показывают, и показанное место.
	double m_base = 0.0;
	uint32 m_seen = 0;
	bool m_running = false;
	bool m_stalled = false;  // После запинки ход берётся заново, без сглаживания
	uint32 m_stream = 1;  // Меняется, когда звук начался заново

public:
	// Кто рисует, помнит сам, докуда дошёл: окно и видеокарта готовят разные кадры,
	// и общая отметка заставляла бы одного ждать другого.
	struct Reader
	{
		double shown = 0.0;
		uint32 stream = 0;
	};

	void Reset()
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		m_count = m_next = 0;
		m_generation = m_seen = 0;
		m_running = false;
		m_stream++;
	}

	// Из звукового потока: к моменту time отдано всего frames отсчётов, из них
	// последние block — сейчас; latency — сколько из отданного ещё не слышно.
	void Deliver(double time, double frames, double block, double latency, double rate)
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		const Block *last = m_count ? &m_blocks[(m_next + NumBlocks - 1) % NumBlocks] : nullptr;
		if(last && (frames < last->frames || rate != m_rate))
		{
			m_count = 0;
			m_running = false;
			m_stream++;
			last = nullptr;
		}
		if(last && time - last->time > std::max(0.025, 2.5 * std::max(m_blockFrames, block) / rate))
		{
			m_count = 0;
			m_stalled = true;
		}
		m_rate = rate;
		m_latency = last ? m_latency + (latency - m_latency) * 0.02 : latency;
		m_blockFrames = block;
		m_blocks[m_next] = Block{time, frames};
		m_next = (m_next + 1) % NumBlocks;
		m_count = std::min(m_count + 1, NumBlocks);
		m_generation++;
	}

	// Какой отсчёт слышен в момент time. Назад не идёт. Отрицательное — звука ещё не было.
	double Heard(double time, Reader &reader)
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		if(!m_count)
			return -1.0;
		const Block &last = m_blocks[(m_next + NumBlocks - 1) % NumBlocks];
		double best = last.frames - last.time * m_rate;
		for(size_t i = 1; i < m_count; i++)
		{
			const Block &block = m_blocks[(m_next + NumBlocks - 1 - i) % NumBlocks];
			if(last.time - block.time > std::max(Memory, 4.0 * m_blockFrames / m_rate))
				break;
			best = std::max(best, block.frames - block.time * m_rate);
		}
		if(!m_running)
		{
			m_base = best;
		} else if(m_seen != m_generation)
		{
			// Порции приходят то раньше, то позже на несколько миллисекунд. Сразу верить
			// каждой — прокрутка дёргалась бы на кадр вперёд и назад.
			const double error = best - m_base;
			m_base += (m_stalled || std::abs(error) > Step * m_rate) ? error : error * 0.05;
		}
		m_seen = m_generation;
		m_stalled = false;
		// Дальше отданного звука слышать нечего: при запинке ждём вместе с ней.
		const double heard = std::min(m_base + time * m_rate - m_latency, last.frames);
		m_running = true;
		reader.shown = (reader.stream == m_stream) ? std::max(reader.shown, heard) : heard;
		reader.stream = m_stream;
		return reader.shown;
	}
};

OPENMPT_NAMESPACE_END
