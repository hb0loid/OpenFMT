/*
 * AudioOutput.cpp
 * ---------------
 * Назначение: вывод звука в PulseAudio (или PipeWire через её же интерфейс).
 */

#include "AudioOutput.h"

#include <pulse/pulseaudio.h>

#include <algorithm>
#include <chrono>
#include <cmath>

static constexpr size_t FrameBytes = 2 * sizeof(float);
static constexpr double BufferSeconds = 0.06;


static double NowFrames()
{
	const auto now = std::chrono::steady_clock::now().time_since_epoch();
	return std::chrono::duration<double>(now).count() * AudioOutput::SampleRate;
}


bool AudioOutput::Open(Render render, std::string &error)
{
	Close();
	m_render = std::move(render);
	m_written = 0;
	m_clockValid = false;
	m_clock.store(-1e300);
	m_lost.store(false);

	m_loop = pa_threaded_mainloop_new();
	if(!m_loop)
	{
		error = "pa_threaded_mainloop_new";
		return false;
	}
	const auto wake = [](auto *, void *loop) { pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop *>(loop), 0); };
	const auto fail = [&](const char *what)
	{
		error = std::string(what) + ": " + pa_strerror(m_context ? pa_context_errno(m_context) : PA_ERR_UNKNOWN);
		pa_threaded_mainloop_unlock(m_loop);
		Close();
		return false;
	};

	if(pa_threaded_mainloop_start(m_loop) < 0)
	{
		error = "pa_threaded_mainloop_start";
		Close();
		return false;
	}
	pa_threaded_mainloop_lock(m_loop);
	m_context = pa_context_new(pa_threaded_mainloop_get_api(m_loop), "OpenFMT");
	if(!m_context)
		return fail("pa_context_new");
	pa_context_set_state_callback(m_context, wake, m_loop);
	if(pa_context_connect(m_context, nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0)
		return fail("pa_context_connect");
	while(pa_context_get_state(m_context) != PA_CONTEXT_READY)
	{
		if(!PA_CONTEXT_IS_GOOD(pa_context_get_state(m_context)))
			return fail("pa_context_connect");
		pa_threaded_mainloop_wait(m_loop);
	}

	pa_sample_spec format{};
	format.format = PA_SAMPLE_FLOAT32NE;
	format.rate = SampleRate;
	format.channels = 2;
	m_stream = pa_stream_new(m_context, "OpenFMT", &format, nullptr);
	if(!m_stream)
		return fail("pa_stream_new");
	pa_stream_set_state_callback(m_stream, wake, m_loop);
	pa_buffer_attr buffer{};
	buffer.maxlength = buffer.prebuf = buffer.fragsize = static_cast<uint32_t>(-1);
	buffer.tlength = static_cast<uint32_t>(SampleRate * BufferSeconds) * FrameBytes;
	buffer.minreq = buffer.tlength / 6;
	const auto flags = static_cast<pa_stream_flags_t>(PA_STREAM_START_CORKED | PA_STREAM_INTERPOLATE_TIMING | PA_STREAM_AUTO_TIMING_UPDATE | PA_STREAM_ADJUST_LATENCY);
	if(pa_stream_connect_playback(m_stream, nullptr, &buffer, flags, nullptr, nullptr) < 0)
		return fail("pa_stream_connect_playback");
	while(pa_stream_get_state(m_stream) != PA_STREAM_READY)
	{
		if(!PA_STREAM_IS_GOOD(pa_stream_get_state(m_stream)))
			return fail("pa_stream_connect_playback");
		pa_threaded_mainloop_wait(m_loop);
	}

	pa_context_set_state_callback(m_context, [](pa_context *context, void *self)
	{
		if(!PA_CONTEXT_IS_GOOD(pa_context_get_state(context)))
			static_cast<AudioOutput *>(self)->m_lost.store(true, std::memory_order_release);
	}, this);
	pa_stream_set_state_callback(m_stream, [](pa_stream *stream, void *self)
	{
		if(!PA_STREAM_IS_GOOD(pa_stream_get_state(stream)))
			static_cast<AudioOutput *>(self)->m_lost.store(true, std::memory_order_release);
	}, this);
	pa_stream_set_underflow_callback(m_stream, [](pa_stream *, void *self)
	{
		static_cast<AudioOutput *>(self)->m_underruns.fetch_add(1, std::memory_order_relaxed);
	}, this);
	pa_stream_set_write_callback(m_stream, [](pa_stream *, size_t bytes, void *self)
	{
		static_cast<AudioOutput *>(self)->Fill(bytes);
	}, this);
	pa_threaded_mainloop_unlock(m_loop);
	m_running = false;
	return true;
}


void AudioOutput::Close()
{
	if(!m_loop)
		return;
	pa_threaded_mainloop_lock(m_loop);
	if(m_stream)
	{
		pa_stream_set_state_callback(m_stream, nullptr, nullptr);
		pa_stream_set_write_callback(m_stream, nullptr, nullptr);
		pa_stream_set_underflow_callback(m_stream, nullptr, nullptr);
		pa_stream_disconnect(m_stream);
		pa_stream_unref(m_stream);
		m_stream = nullptr;
	}
	if(m_context)
	{
		pa_context_set_state_callback(m_context, nullptr, nullptr);
		pa_context_disconnect(m_context);
		pa_context_unref(m_context);
		m_context = nullptr;
	}
	pa_threaded_mainloop_unlock(m_loop);
	pa_threaded_mainloop_stop(m_loop);
	pa_threaded_mainloop_free(m_loop);
	m_loop = nullptr;
	m_running = false;
}


void AudioOutput::SetRunning(bool running)
{
	if(!m_stream || running == m_running)
		return;
	pa_threaded_mainloop_lock(m_loop);
	m_clockValid = false;
	if(running)
	{
		// После остановки сервер сам звук не попросит, пока буфер полон, а пустой надо наполнить.
		if(const size_t space = pa_stream_writable_size(m_stream); space != static_cast<size_t>(-1) && space > 0)
			Fill(space);
	}
	if(pa_operation *operation = pa_stream_cork(m_stream, running ? 0 : 1, nullptr, nullptr))
		pa_operation_unref(operation);
	pa_threaded_mainloop_unlock(m_loop);
	m_running = running;
}


void AudioOutput::UpdateClock()
{
	pa_usec_t latency = 0;
	int negative = 0;
	if(pa_stream_get_latency(m_stream, &latency, &negative) < 0)
		return;
	const double behind = (negative ? -1.0 : 1.0) * static_cast<double>(latency) * 1e-6 * SampleRate;
	const double measured = static_cast<double>(m_written) - behind - NowFrames();
	const double shown = m_clock.load(std::memory_order_relaxed);
	// Замеры дрожат на миллисекунду-другую, а волна на экране должна идти ровно.
	const bool jump = !m_clockValid || std::fabs(measured - shown) > SampleRate * 0.02;
	m_clock.store(jump ? measured : shown + (measured - shown) * 0.05, std::memory_order_release);
	m_latency.store(behind / SampleRate, std::memory_order_relaxed);
	m_clockValid = true;
}


void AudioOutput::Fill(size_t bytes)
{
	UpdateClock();
	while(bytes >= FrameBytes)
	{
		void *data = nullptr;
		size_t size = bytes;
		if(pa_stream_begin_write(m_stream, &data, &size) < 0 || !data)
			return;
		const size_t frames = std::min(size, bytes) / FrameBytes;
		if(!frames)
		{
			pa_stream_cancel_write(m_stream);
			return;
		}
		m_render(static_cast<float *>(data), frames, m_written);
		if(pa_stream_write(m_stream, data, frames * FrameBytes, nullptr, 0, PA_SEEK_RELATIVE) < 0)
			return;
		m_written += static_cast<int64_t>(frames);
		bytes -= frames * FrameBytes;
	}
}


double AudioOutput::HeardFrame() const
{
	const double clock = m_clock.load(std::memory_order_acquire);
	return (clock > -1e299) ? std::max(0.0, clock + NowFrames()) : -1.0;
}
