/*
 * ChannelScopes.h
 * ---------------
 * Назначение: звук каждого канала отдельно, для осциллографов по каналам.
 *
 * Общий осциллограф показывает сумму, в которой голоса не разобрать. Здесь у
 * каждого канала своё кольцо. За блок микширования источники — чипы и
 * сэмплы — прибавляют свой вклад в накопитель, в конце блока он уходит в
 * кольцо, рисование забирает последние отсчёты. Замка нет и быть не должно — аудиопоток ждать
 * не может, — поэтому счётчик публикуется один раз на блок, а не на отсчёт.
 *
 * Пока приёмник не включён, вся работа сводится к проверке указателя: платить
 * за то, чего не видно на экране, незачем.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "Snd_defs.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

OPENMPT_NAMESPACE_BEGIN

class ChannelScopes
{
public:
	// Столько каналов показываем: модули с микросхемами укладываются с запасом,
	// а память — это Channels * Size * 8 байт (левая и правая сторона).
	static constexpr uint32 Channels = 32;
	// Степень двойки: обход края это маска, без деления.
	static constexpr uint32 Size = 16384;
	static_assert((Size & (Size - 1)) == 0);

private:
	struct Lane
	{
		std::array<std::array<float, 2>, Size> samples{};
		uint32 head = 0;                 // Пишет только аудиопоток
		std::atomic<uint32> written{0};  // Публикуется раз в блок
	};
	std::array<Lane, Channels> m_lanes;
	// Смотрящих бывает несколько — сетка на вкладке Chips и шапки каналов в
	// редакторе, — поэтому не флаг, а счётчик: иначе закрытие одного окна
	// гасило бы картинку в другом.
	std::atomic<int> m_users{0};
	std::atomic<int64> m_streamOffset{0};  // Отсчёт потока устройства минус наш счётчик
	// Накопитель текущего блока; трогает только аудиопоток.
	std::array<std::array<std::array<float, 2>, 512>, Channels> m_pending{};
	std::array<bool, Channels> m_touched{};
	uint32 m_blockLength = 0;

public:
	// Громкость дорожек таймлайна: сумма голосов дорожки за блок, пик каждой стороны.
	static constexpr uint32 Meters = 64;

private:
	static constexpr uint32 MeterBlocks = 256;
	struct MeterBlock
	{
		uint32 end = 0;  // до какого отсчёта
		std::array<std::array<float, 2>, Meters> peaks{};
	};
	std::array<MeterBlock, MeterBlocks> m_meters;
	std::atomic<uint32> m_metersWritten{0};
	std::array<std::array<std::array<float, 2>, 512>, Meters> m_trackPending{};
	std::array<bool, Meters> m_trackTouched{};
	std::array<uint16, 256> m_trackOf{};  // дорожка канала микшера с единицы

public:
	void AddUser() { m_users.fetch_add(1, std::memory_order_acq_rel); }
	void RemoveUser() { if(m_users.load(std::memory_order_acquire) > 0) m_users.fetch_sub(1, std::memory_order_acq_rel); }
	bool IsEnabled() const { return m_users.load(std::memory_order_acquire) > 0; }

	// Блок микширования: сюда каждый источник прибавляет свой вклад в канал —
	// и чип, и сэмплы, и несколько голосов одного канала (фоновые ноты NNA).
	// Поэтому не «дописать отсчёт», а «прибавить к i-му отсчёту блока».
	static constexpr uint32 MaxBlock = 512;  // MIXBUFFERSIZE

	// Ниже этого пика (около −54 дБ от полной шкалы) канал считается тихим и
	// рисуется ровной линией. Иначе подстройка усиления (до ×400) раздувала
	// хвосты затухания и остатки молчащих голосов чипов в полноценную волну.
	static constexpr float SilencePeak = 0.002f;

	// Сколько отсчётов показывает окошко канала и сколько ещё берётся про запас,
	// чтобы подвинуть картинку и волна стояла на месте.
	static constexpr uint32 ShownSpan = 1024, ShownSearch = 2048;

	// Где в потоке устройства окажется следующий отсчёт: по этому рисование
	// находит звук, который слышен сейчас, а не последний записанный.
	void SetStreamPosition(int64 frames) { m_streamOffset.store(frames - static_cast<int64>(m_lanes[0].head), std::memory_order_release); }

	void BeginBlock(uint32 count)
	{
		m_blockLength = std::min(count, MaxBlock);
		m_touched.fill(false);
		m_trackTouched.fill(false);
	}

	void SetTrack(size_t channel, uint16 track)
	{
		if(channel < m_trackOf.size())
			m_trackOf[channel] = track;
	}
	uint16 TrackOf(size_t channel) const { return channel < m_trackOf.size() ? m_trackOf[channel] : uint16(0); }

	// Дорожку меряет выход плагина: что успели прибавить голоса, не в счёт.
	void ResetTrack(uint16 track)
	{
		if(track && track <= Meters)
			m_trackTouched[track - 1] = false;
	}

	inline void AddTrack(uint16 track, size_t index, float left, float right)
	{
		if(!track || track > Meters || index >= m_blockLength)
			return;
		auto &pending = m_trackPending[track - 1];
		if(!m_trackTouched[track - 1])
		{
			m_trackTouched[track - 1] = true;
			std::fill(pending.begin(), pending.begin() + m_blockLength, std::array<float, 2>{});
		}
		pending[index][0] += left;
		pending[index][1] += right;
	}

	// Пики дорожки (с нуля) за последние мгновения до слышимого отсчёта heard; отрицательное — до самого последнего.
	std::array<float, 2> TrackPeak(uint32 track, double heard) const
	{
		std::array<float, 2> peak{};
		if(track >= Meters)
			return peak;
		const uint32 written = m_metersWritten.load(std::memory_order_acquire);
		if(!written)
			return peak;
		uint32 end = m_meters[(written - 1) % MeterBlocks].end;
		if(heard >= 0.0)
			end -= static_cast<uint32>(std::clamp<int64>(m_streamOffset.load(std::memory_order_acquire) + end - static_cast<int64>(heard), 0, Size * 2));
		for(uint32 i = 1; i <= std::min(written, MeterBlocks - 8); i++)
		{
			const auto &block = m_meters[(written - i) % MeterBlocks];
			const int32 behind = static_cast<int32>(end - block.end);
			if(behind < -static_cast<int32>(MaxBlock))
				continue;
			if(behind > 1024)
				break;
			for(size_t side = 0; side < 2; side++)
				peak[side] = std::max(peak[side], block.peaks[track][side]);
		}
		return peak;
	}

	// Канал звучит в этом блоке, даже если вклад нулевой: картинка должна
	// показать тишину, а не застыть на прошлом.
	inline void Touch(CHANNELINDEX channel)
	{
		if(channel >= Channels || m_touched[channel])
			return;
		m_touched[channel] = true;
		std::fill(m_pending[channel].begin(), m_pending[channel].begin() + m_blockLength, std::array<float, 2>{});
	}

	inline void Add(CHANNELINDEX channel, size_t index, float left, float right)
	{
		if(channel < m_trackOf.size() && m_trackOf[channel])
			AddTrack(m_trackOf[channel], index, left, right);
		if(channel >= Channels || index >= m_blockLength)
			return;
		Touch(channel);
		m_pending[channel][index][0] += left;
		m_pending[channel][index][1] += right;
	}

	// Конец блока: отдать рисованию то, что набралось.
	void Publish()
	{
		for(uint32 channel = 0; channel < Channels; channel++)
		{
			Lane &lane = m_lanes[channel];
			// Канал, который в этом блоке ничего не дал, звучит тишиной: пишем
			// нули. Раньше его кольцо просто стояло, и осциллограф держал
			// последнюю волну, хотя канал давно замолчал.
			const bool touched = m_touched[channel];
			for(uint32 i = 0; i < m_blockLength; i++)
				lane.samples[(lane.head + i) & (Size - 1)] = touched ? m_pending[channel][i] : std::array<float, 2>{};
			lane.head += m_blockLength;
			lane.written.store(lane.head, std::memory_order_release);
		}
		m_touched.fill(false);
		const uint32 written = m_metersWritten.load(std::memory_order_relaxed);
		MeterBlock &block = m_meters[written % MeterBlocks];
		block.end = m_lanes[0].head;
		for(uint32 track = 0; track < Meters; track++)
		{
			auto &peak = block.peaks[track];
			peak = {};
			for(uint32 i = 0; m_trackTouched[track] && i < m_blockLength; i++)
			{
				peak[0] = std::max(peak[0], std::fabs(m_trackPending[track][i][0]));
				peak[1] = std::max(peak[1], std::fabs(m_trackPending[track][i][1]));
			}
		}
		m_metersWritten.store(written + 1, std::memory_order_release);
		m_trackTouched.fill(false);
	}

	void Clear()
	{
		for(auto &lane : m_lanes)
		{
			lane.samples.fill({});
			lane.head = 0;
			lane.written.store(0, std::memory_order_release);
		}
		m_metersWritten.store(0, std::memory_order_release);
	}

	uint32 Written(CHANNELINDEX channel) const
	{
		return (channel < Channels) ? m_lanes[channel].written.load(std::memory_order_acquire) : 0;
	}

	// count отсчётов канала одной волной до слышимого сейчас отсчёта потока heard
	// (отрицательное — самые последние). false, если их ещё не набралось или
	// аудиопоток успел переписать начало куска прямо во время копирования.
	// peak — пик более громкой стороны, и волна приведена к нему: канал, уведённый
	// в одно ухо, не ниже центрального. pan — где он слышен: −1 слева, 0 по центру, 1 справа.
	bool Read(CHANNELINDEX channel, float *out, uint32 count, double heard, float &peak, float &pan) const
	{
		peak = pan = 0.0f;
		if(!count || channel >= Channels || count > Size)
			return false;
		const Lane &lane = m_lanes[channel];
		uint32 end = lane.written.load(std::memory_order_acquire);
		if(heard >= 0.0)
		{
			const int64 behind = m_streamOffset.load(std::memory_order_acquire) + end - static_cast<int64>(heard);
			end -= static_cast<uint32>(std::clamp<int64>(behind, 0, (Size - count) * 3 / 4));
		}
		if(end < count)
			return false;
		const uint32 start = end - count;
		double sumL = 0.0, sumR = 0.0, squareL = 0.0, squareR = 0.0, cross = 0.0;
		float middlePeak = 0.0f;
		for(uint32 i = 0; i < count; i++)
		{
			const auto [left, right] = lane.samples[(start + i) & (Size - 1)];
			sumL += left;
			sumR += right;
			squareL += static_cast<double>(left) * left;
			squareR += static_cast<double>(right) * right;
			cross += static_cast<double>(left) * right;
			peak = std::max({peak, std::fabs(left), std::fabs(right)});
			out[i] = (left + right) * 0.5f;
			middlePeak = std::max(middlePeak, std::fabs(out[i]));
		}
		// Постоянная составляющая (её даёт ЦАП YM2612) в громкость сторон не входит.
		const double powerL = std::max(0.0, squareL - sumL * sumL / count), powerR = std::max(0.0, squareR - sumR * sumR / count);
		const double levelL = std::sqrt(powerL), levelR = std::sqrt(powerR);
		if(levelL + levelR > 0.0)
			pan = static_cast<float>((levelR - levelL) / (levelR + levelL));
		// Стороны в противофазе (Surround) в сумме гасят друг друга — тогда показываем громкую.
		if((squareL + squareR + 2.0 * cross) * 0.25 < std::max(squareL, squareR) * 0.1)
		{
			const size_t side = (squareR > squareL) ? 1 : 0;
			middlePeak = 0.0f;
			for(uint32 i = 0; i < count; i++)
			{
				out[i] = lane.samples[(start + i) & (Size - 1)][side];
				middlePeak = std::max(middlePeak, std::fabs(out[i]));
			}
		}
		if(middlePeak > 0.0f)
		{
			const float scale = peak / middlePeak;
			for(uint32 i = 0; i < count; i++)
				out[i] *= scale;
		}
		return lane.written.load(std::memory_order_acquire) - start <= Size;
	}
};

OPENMPT_NAMESPACE_END
