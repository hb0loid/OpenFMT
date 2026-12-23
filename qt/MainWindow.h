/*
 * MainWindow.h
 * ------------
 * Назначение: главное окно: песня, проигрывание, паттерны, осциллографы.
 */

#pragma once

#include "Player.h"

#include <QElapsedTimer>
#include <QMainWindow>
#include <QSettings>
#include <QStringList>
#include <QTimer>

class QAction;
class QComboBox;
class QLabel;
class QMenu;
class QSlider;
class QStackedWidget;
class QTabBar;
class QToolButton;
class LevelMeter;
class OrderList;
class PatternView;
class ScopeGrid;

class MainWindow : public QMainWindow
{
	Q_OBJECT

public:
	explicit MainWindow(bool stats);
	~MainWindow() override;
	void Open(const QString &path);

protected:
	void closeEvent(QCloseEvent *event) override;
	void dragEnterEvent(QDragEnterEvent *event) override;
	void dropEvent(QDropEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	QSettings m_settings;
	Player m_player;
	SongInfo m_info;
	QString m_path;
	unsigned m_loading = 0;  // Номер последней начатой загрузки: опоздавшие отбрасываются

	enum Page { PatternPage, ScopePage };

	PatternView *m_pattern = nullptr;
	OrderList *m_orders = nullptr;
	ScopeGrid *m_scopes = nullptr;
	QTabBar *m_tabs = nullptr;
	QStackedWidget *m_pages = nullptr;
	LevelMeter *m_meter = nullptr;
	QWidget *m_header = nullptr, *m_tabRow = nullptr, *m_controls = nullptr;
	QLabel *m_title = nullptr, *m_details = nullptr, *m_place = nullptr, *m_time = nullptr, *m_length = nullptr;
	QComboBox *m_subsongs = nullptr;
	QSlider *m_seek = nullptr, *m_volume = nullptr;
	QToolButton *m_openButton = nullptr, *m_playButton = nullptr, *m_stopButton = nullptr, *m_loopButton = nullptr, *m_followButton = nullptr, *m_volumeIcon = nullptr;
	QAction *m_open = nullptr, *m_play = nullptr, *m_stop = nullptr, *m_loop = nullptr, *m_follow = nullptr, *m_fullScreen = nullptr;
	QAction *m_playFromStart = nullptr, *m_playFromCursor = nullptr, *m_unmute = nullptr, *m_zoomIn = nullptr, *m_zoomOut = nullptr;
	QMenu *m_recent = nullptr;
	QTimer m_frame;
	struct
	{
		int order = 0, row = 0;
		unsigned after = 0;
	} m_move;  // Куда пользователь ушёл, пока игра туда ещё не переставлена
	QTimer m_moveTimer;

	bool m_stats;
	QElapsedTimer m_statsTimer;
	unsigned m_statsFrames = 0;
	double m_statsPaint = 0.0;

	void BuildMenu();
	void BuildWindow();
	void Retranslate();
	void ChooseFile();
	void Loaded(std::shared_ptr<Song> song, const SongInfo &info, const QString &path, const QString &error);
	void ShowSong();
	void ShowRecent();
	void PlayPause();
	void Play();
	void PlayFrom(int order, int row);
	void MoveTo(int order, int row);
	void FinishMove();
	void ShowPage(int page);
	void ShowPlace(const Player::Place &place, bool jumped);
	void ToggleMute(int channel);
	void ToggleSolo(int channel);
	void UnmuteAll();
	void ShowChannelMenu(int channel, const QPoint &place);
	void Stop();
	void ToggleFullScreen();
	void Tick();
	void ShowPlaying();
	void SkipBy(double seconds);
	void SetVolume(int percent);
	void PrintStats();
};
