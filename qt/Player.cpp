/*
 * Player.cpp
 * ----------
 * Назначение: песня, её проигрывание и то, что о них показывает окно.
 */

#include "../common/stdafx.h"

#include "Player.h"

#include "../common/mptFileIO.h"
#include "../common/mptPathString.h"
#include "../libopenmpt/libopenmpt_internal.h"
#include "../libopenmpt/libopenmpt.hpp"
#include "../libopenmpt/libopenmpt_impl.hpp"
#include "../soundlib/Sndfile.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace Engine = OPENMPT_NAMESPACE;


namespace
{

class QuietLog final : public openmpt::log_interface
{
	void log(const std::string &) const override { }
};

}  // namespace


// Песня вместе с движком. Проигрывание, перемотка и длина — те же, что в
// libopenmpt, а сам движок открыт для окна.
class Song final : public openmpt::module_impl
{
public:
	explicit Song(const Engine::FileCursor &file)
		: openmpt::module_impl(file, std::make_unique<QuietLog>(), {})
	{
	}

	Engine::CSoundFile &Module() { return *m_sndFile; }

	double LoopStart()
	{
		const auto subsong = get_selected_subsong();
		return std::max(0.0, get_time_at_position(get_restart_order(subsong), get_restart_row(subsong)));
	}
};


Player::Player()
	: m_scopes{std::make_unique<Engine::ChannelScopes>()}
{
	m_scopes->AddUser();
}


Player::~Player()
{
	m_output.Close();
}


std::shared_ptr<Song> Player::Load(const std::string &path, SongInfo &info, std::string &error)
{
	try
	{
		mpt::IO::InputFile input(Engine::mpt::PathString::FromUTF8(path), true);
		if(!input.IsValid())
		{
			error.clear();
			return nullptr;
		}
		auto song = std::make_shared<Song>(Engine::GetFileReader(input));
		const Engine::CSoundFile &engine = song->Module();
		const auto text = [&engine](const std::string &from) { return Engine::mpt::ToCharset(Engine::mpt::Charset::UTF8, engine.GetCharsetInternal(), from); };
		info = {};
		info.title = song->get_metadata("title");
		info.artist = song->get_metadata("artist");
		info.type = song->get_metadata("type_long");
		info.tracker = song->get_metadata("tracker");
		for(Engine::CHANNELINDEX chn = 0; chn < engine.GetNumChannels(); chn++)
			info.channels.push_back(text(engine.ChnSettings[chn].szName));
		info.subsongs = song->get_subsong_names();
		for(int i = 0; i < song->get_num_subsongs(); i++)
		{
			song->select_subsong(i);
			info.durations.push_back(song->get_duration_seconds());
		}
		song->select_subsong(0);
		return song;
	} catch(const std::exception &e)
	{
		error = e.what();
		return nullptr;
	}
}


std::vector<std::string> Player::Extensions()
{
	return openmpt::module_impl::get_supported_extensions();
}


int Player::Subsong() const
{
	std::lock_guard lock(m_mutex);
	return m_song ? std::max(0, static_cast<int>(m_song->get_selected_subsong())) : 0;
}


void Player::SetSong(std::shared_ptr<Song> song)
{
	Pause();
	WaitSilent();
	m_finished.store(false);
	{
		std::lock_guard lock(m_mutex);
		if(m_song)
			m_song->Module().m_channelScopes = nullptr;
		m_song.swap(song);
		m_scopes->Clear();
		if(m_song)
		{
			m_song->Module().m_channelScopes = m_scopes.get();
			m_song->set_repeat_count(m_loop ? -1 : 0);
			m_duration = m_song->get_duration_seconds();
			m_loopStart = m_song->LoopStart();
		}
		AfterMove();
	}
	// Прежняя песня удаляется здесь, уже без замка: поток звука её не ждёт.
}


// Замок уже взят.
void Player::AfterMove()
{
	m_placed = {};
	if(m_song)
	{
		m_placed.seconds = m_song->get_position_seconds();
		m_placed.order = m_song->get_current_order();
		m_placed.pattern = m_song->get_current_pattern();
		m_placed.row = m_song->get_current_row();
		m_placed.speed = m_song->get_current_speed();
		m_placed.tempo = static_cast<float>(m_song->get_current_tempo2());
	}
	m_placedAt = m_numMarks.load(std::memory_order_acquire);
}


bool Player::Play(std::string &error)
{
	if(!m_song)
		return false;
	if(!m_output.IsOpen() && !m_output.Open([this](float *out, size_t frames, int64_t at) { Render(out, frames, at); }, error))
		return false;
	m_finished.store(false);
	m_silent.store(false, std::memory_order_release);
	m_playing.store(true, std::memory_order_release);
	m_output.SetRunning(true);
	return true;
}


// Перестановка сразу после паузы дала бы услышать обрывок с нового места:
// громкость гаснет несколько миллисекунд, а звук просят раз в десяток-другой.
void Player::WaitSilent() const
{
	for(int i = 0; i < 80 && m_output.IsRunning() && !m_silent.load(std::memory_order_acquire); i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
}


void Player::Stop()
{
	Pause();
	WaitSilent();
	Seek(0.0);
	std::lock_guard lock(m_mutex);
	m_scopes->Clear();
}


void Player::Seek(double seconds)
{
	std::lock_guard lock(m_mutex);
	if(!m_song)
		return;
	m_finished.store(false);
	m_song->set_position_seconds(std::clamp(seconds, 0.0, std::max(0.0, m_duration - 0.05)));
	m_gain = 0.0f;
	AfterMove();
}


void Player::SelectSubsong(int subsong)
{
	Pause();
	WaitSilent();
	std::lock_guard lock(m_mutex);
	if(!m_song || subsong < 0 || subsong >= m_song->get_num_subsongs())
		return;
	m_song->select_subsong(subsong);
	m_duration = m_song->get_duration_seconds();
	m_loopStart = m_song->LoopStart();
	m_scopes->Clear();
	AfterMove();
}


void Player::SetLoop(bool loop)
{
	std::lock_guard lock(m_mutex);
	m_loop = loop;
	if(m_song)
		m_song->set_repeat_count(loop ? -1 : 0);
}


// Движок считает время подряд, без возврата к началу повтора.
double Player::Wrap(double seconds) const
{
	const double length = m_duration - m_loopStart;
	if(!m_loop || seconds <= m_duration || length <= 0.0)
		return std::min(seconds, m_duration);
	return m_loopStart + std::fmod(seconds - m_duration, length);
}


Player::Place Player::Heard() const
{
	const uint32_t count = m_numMarks.load(std::memory_order_acquire);
	const double heard = m_output.HeardFrame();
	for(uint32_t back = 1; back < NumMarks && back <= count; back++)
	{
		const uint32_t index = count - back;
		if(static_cast<int32_t>(index - m_placedAt) < 0)
			break;
		const Mark &mark = m_marks[index % NumMarks];
		const int64_t frame = mark.frame.load(std::memory_order_acquire);
		if(frame > heard)
			continue;
		Place place;
		const double since = std::min((heard - static_cast<double>(frame)) / AudioOutput::SampleRate, static_cast<double>(Chunk) / AudioOutput::SampleRate);
		place.seconds = Wrap(mark.seconds.load(std::memory_order_relaxed) + std::max(0.0, since));
		place.order = mark.order.load(std::memory_order_relaxed);
		place.pattern = mark.pattern.load(std::memory_order_relaxed);
		place.row = mark.row.load(std::memory_order_relaxed);
		place.speed = mark.speed.load(std::memory_order_relaxed);
		place.tempo = mark.tempo.load(std::memory_order_relaxed);
		if(IsPlaying())
		{
			place.left = mark.left.load(std::memory_order_relaxed);
			place.right = mark.right.load(std::memory_order_relaxed);
		}
		return place;
	}
	return m_placed;
}


bool Player::Idle()
{
	// Вывод выключается через полсекунды тишины: к этому времени буфер точно доигран.
	if(m_output.IsRunning() && !IsPlaying() && m_silent.load(std::memory_order_acquire)
		&& m_output.HeardFrame() > static_cast<double>(m_silentSince.load(std::memory_order_relaxed)) + AudioOutput::SampleRate / 2)
		m_output.SetRunning(false);
	// Конец посчитан раньше, чем прозвучал: последние миллисекунды ещё в буфере.
	return m_finished.load(std::memory_order_acquire) && m_silent.load(std::memory_order_acquire)
		&& m_output.HeardFrame() >= static_cast<double>(m_silentSince.load(std::memory_order_relaxed)) && m_finished.exchange(false);
}


// Поток звука.
void Player::Render(float *out, size_t frames, int64_t at)
{
	std::unique_lock lock(m_mutex, std::try_to_lock);
	const bool playing = m_playing.load(std::memory_order_acquire);
	size_t done = 0;
	if(lock && m_song && (playing || m_gain > 0.0f))
	{
		m_silent.store(false, std::memory_order_relaxed);
		while(done < frames)
		{
			const size_t count = std::min(frames - done, Chunk);
			float *const part = out + done * 2;
			m_scopes->SetStreamPosition(at + static_cast<int64_t>(done));

			const uint32_t index = m_numMarks.load(std::memory_order_relaxed);
			Mark &mark = m_marks[index % NumMarks];
			mark.frame.store(at + static_cast<int64_t>(done), std::memory_order_relaxed);
			mark.seconds.store(m_song->get_position_seconds(), std::memory_order_relaxed);
			const size_t read = m_song->read_interleaved_stereo(AudioOutput::SampleRate, count, part);

			// Громкость и пауза меняются плавно, за несколько миллисекунд: без щелчков.
			const float target = playing ? m_volume.load(std::memory_order_relaxed) : 0.0f;
			constexpr float step = 1.0f / (AudioOutput::SampleRate * 0.005f);
			float left = 0.0f, right = 0.0f;
			for(size_t i = 0; i < read; i++)
			{
				m_gain = (m_gain < target) ? std::min(target, m_gain + step) : std::max(target, m_gain - step);
				left = std::max(left, std::fabs(part[i * 2] *= m_gain));
				right = std::max(right, std::fabs(part[i * 2 + 1] *= m_gain));
			}
			mark.order.store(m_song->get_current_order(), std::memory_order_relaxed);
			mark.pattern.store(m_song->get_current_pattern(), std::memory_order_relaxed);
			mark.row.store(m_song->get_current_row(), std::memory_order_relaxed);
			mark.speed.store(m_song->get_current_speed(), std::memory_order_relaxed);
			mark.tempo.store(static_cast<float>(m_song->get_current_tempo2()), std::memory_order_relaxed);
			mark.left.store(left, std::memory_order_relaxed);
			mark.right.store(right, std::memory_order_relaxed);
			m_numMarks.store(index + 1, std::memory_order_release);

			done += read;
			if(read < count)
			{
				if(playing)
				{
					m_playing.store(false, std::memory_order_release);
					m_finished.store(true, std::memory_order_release);
				}
				m_gain = 0.0f;
				break;
			}
			if(!playing && m_gain <= 0.0f)
				break;
		}
	}
	if(done < frames)
	{
		std::fill(out + done * 2, out + frames * 2, 0.0f);
		if(!m_silent.load(std::memory_order_relaxed))
		{
			m_silentSince.store(at + static_cast<int64_t>(done), std::memory_order_relaxed);
			m_silent.store(true, std::memory_order_release);
		}
	}
}
