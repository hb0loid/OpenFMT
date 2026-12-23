/*
 * Player.h
 * --------
 * Назначение: песня, её проигрывание и то, что о них показывает окно.
 *
 * Всё, что связано с движком, спрятано в Player.cpp: окну не нужны его
 * заголовки, а движку — заголовки Qt.
 */

#pragma once

#include "AudioOutput.h"
#include "SongPatterns.h"

#include "../common/stdafx.h"
#include "../soundlib/ChannelScopes.h"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Всё, что окно пишет о песне. Строки в UTF-8.
struct SongInfo
{
	std::string title, artist, type, tracker;
	std::vector<std::string> channels;  // Имена каналов, пустые — без имени
	std::vector<std::string> subsongs;
	std::vector<double> durations;      // По одной на подпесню, в секундах
};

class Song;

class Player
{
public:
	// Место в песне, которое сейчас слышно.
	struct Place
	{
		double seconds = 0.0;
		int order = 0, pattern = 0, row = 0, speed = 0;
		double rowPart = 0.0;  // Сколько строки уже прозвучало, 0..1
		float tempo = 0.0f, left = 0.0f, right = 0.0f;
	};

	Player();
	~Player();

	// Читает файл. Долгая работа: зовётся из фонового потока и плеер не трогает.
	static std::shared_ptr<Song> Load(const std::string &path, SongInfo &info, std::string &error);
	static std::vector<std::string> Extensions();
	void SetSong(std::shared_ptr<Song> song);
	bool HasSong() const { return m_song != nullptr; }
	SongPatterns Patterns() const;

	bool Play(std::string &error);
	void Pause() { m_playing.store(false, std::memory_order_release); }
	void Stop();
	void Seek(double seconds);
	// На начало строки. Если до порядка доходит только другая подпесня, выбирает её.
	void Seek(int order, int row);
	void SelectSubsong(int subsong);
	int Subsong() const;
	void Mute(int channel, bool mute);
	void SetLoop(bool loop);
	void SetVolume(float gain) { m_volume.store(gain, std::memory_order_relaxed); }

	bool IsPlaying() const { return m_playing.load(std::memory_order_acquire); }
	double Duration() const { return m_duration; }
	unsigned Moves() const { return m_moves; }  // Сколько раз песню переставляли
	Place Heard() const;
	double HeardFrame() const { return m_output.HeardFrame(); }
	const OPENMPT_NAMESPACE::ChannelScopes &Scopes() const { return *m_scopes; }
	const AudioOutput &Output() const { return m_output; }
	// Зовётся из окна раз в кадр: выключает вывод, когда тишина уже доиграна.
	// true — песня только что дошла до конца.
	bool Idle();

private:
	// Записи о месте в песне: поток звука добавляет, окно ищет слышимую.
	struct Mark
	{
		std::atomic<int64_t> frame{-1};
		std::atomic<double> seconds{0.0};
		std::atomic<int> order{0}, pattern{0}, row{0}, speed{0};
		std::atomic<double> rowStart{0.0}, rowLength{1.0};  // Когда строка началась и сколько длится, в кадрах
		std::atomic<float> tempo{0.0f}, left{0.0f}, right{0.0f};
	};
	static constexpr uint32_t NumMarks = 256;
	static constexpr size_t Chunk = 480;  // 10 мс: так часто записывается место

	AudioOutput m_output;
	std::unique_ptr<OPENMPT_NAMESPACE::ChannelScopes> m_scopes;
	mutable std::mutex m_mutex;  // Песня: играет поток звука, переставляет окно
	std::shared_ptr<Song> m_song;
	std::array<Mark, NumMarks> m_marks;
	std::atomic<uint32_t> m_numMarks{0};
	std::atomic<bool> m_playing{false}, m_finished{false}, m_silent{true};
	std::atomic<float> m_volume{1.0f};
	std::atomic<int64_t> m_silentSince{0};
	float m_gain = 0.0f;  // Текущее усиление; под замком
	bool m_loop = false;
	double m_duration = 0.0, m_loopStart = 0.0;
	// После перестановки показывается новое место, пока не послышится звук оттуда.
	Place m_placed;
	unsigned m_moves = 0;
	uint32_t m_placedAt = 0;

	void Render(float *out, size_t frames, int64_t at);
	void AfterMove();
	void ReadLength();
	void WaitSilent() const;
	double Wrap(double seconds) const;
};
