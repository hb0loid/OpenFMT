/*
 * AudioOutput.h
 * -------------
 * Назначение: вывод звука в PulseAudio (или PipeWire через её же интерфейс).
 *
 * Звук просят из отдельного потока. Кроме самого звука, отсюда нужны часы:
 * какой отсчёт слышен прямо сейчас. По ним рисуются осциллографы и позиция,
 * иначе картинка опережала бы звук на длину буфера.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

struct pa_threaded_mainloop;
struct pa_context;
struct pa_stream;

class AudioOutput
{
public:
	static constexpr uint32_t SampleRate = 48000;

	// Просит frames отсчётов (стерео, float). at — номер первого из них от открытия вывода.
	using Render = std::function<void(float *out, size_t frames, int64_t at)>;

	AudioOutput() = default;
	~AudioOutput() { Close(); }
	AudioOutput(const AudioOutput &) = delete;
	AudioOutput &operator=(const AudioOutput &) = delete;

	bool Open(Render render, std::string &error);
	void Close();
	// Остановленный вывод не просит звук и не тратит процессор.
	void SetRunning(bool running);

	bool IsOpen() const { return m_stream != nullptr && !m_lost.load(std::memory_order_acquire); }
	bool IsRunning() const { return m_running; }
	// Отсчёт, который слышен сейчас; отрицательное — пока неизвестно.
	double HeardFrame() const;
	uint32_t Underruns() const { return m_underruns.load(std::memory_order_relaxed); }
	double LatencySeconds() const { return m_latency.load(std::memory_order_relaxed); }

private:
	pa_threaded_mainloop *m_loop = nullptr;
	pa_context *m_context = nullptr;
	pa_stream *m_stream = nullptr;
	Render m_render;
	bool m_running = false;
	int64_t m_written = 0;                // Трогает только поток звука
	bool m_clockValid = false;            // Он же
	std::atomic<bool> m_lost{false};      // Сервер звука пропал
	std::atomic<double> m_clock{-1e300};  // Слышимый отсчёт минус время в отсчётах
	std::atomic<double> m_latency{0.0};
	std::atomic<uint32_t> m_underruns{0};

	void Fill(size_t bytes);
	void UpdateClock();
};
