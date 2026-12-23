/*
 * MainWindow.cpp
 * --------------
 * Назначение: главное окно: песня, проигрывание, осциллографы.
 */

#include "MainWindow.h"
#include "Language.h"
#include "ScopeGrid.h"
#include "Theme.h"

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScreen>
#include <QSlider>
#include <QStyle>
#include <QThreadPool>
#include <QToolButton>
#include <cmath>
#include <cstdio>

using Language::Text;


static QString Time(double seconds)
{
	const int whole = static_cast<int>(std::max(0.0, seconds));
	return QStringLiteral("%1:%2").arg(whole / 60).arg(whole % 60, 2, 10, QLatin1Char('0'));
}


// Значки рисуются здесь: наборы значков в разных системах разные, а на тёмном фоне часть из них не видна.
enum class Glyph { Open, Play, Pause, Stop, Loop, Volume };

static QIcon MakeIcon(Glyph glyph)
{
	QIcon icon;
	for(const int size : {20, 40})
	{
		QPixmap picture(size, size);
		picture.fill(Qt::transparent);
		QPainter p(&picture);
		p.setRenderHint(QPainter::Antialiasing);
		p.scale(size / 20.0, size / 20.0);
		const QColor color(Theme::Text);
		p.setBrush(color);
		p.setPen(Qt::NoPen);
		const QPen line(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		switch(glyph)
		{
		case Glyph::Open:
			p.drawPolygon(QPolygonF{{2, 16}, {2, 4}, {8, 4}, {10, 6}, {16, 6}, {16, 8}, {5, 8}});
			p.drawPolygon(QPolygonF{{3.5, 16}, {6.5, 9.5}, {19, 9.5}, {16, 16}});
			break;
		case Glyph::Play:
			p.drawPolygon(QPolygonF{{5, 3}, {17, 10}, {5, 17}});
			break;
		case Glyph::Pause:
			p.drawRect(QRectF(4.5, 3, 4, 14));
			p.drawRect(QRectF(11.5, 3, 4, 14));
			break;
		case Glyph::Stop:
			p.drawRect(QRectF(4, 4, 12, 12));
			break;
		case Glyph::Loop:
			p.setBrush(Qt::NoBrush);
			p.setPen(line);
			p.drawPolyline(QPolygonF{{3, 9}, {3, 6}, {15, 6}});
			p.drawPolyline(QPolygonF{{17, 11}, {17, 14}, {5, 14}});
			p.setPen(Qt::NoPen);
			p.setBrush(color);
			p.drawPolygon(QPolygonF{{13.5, 2.5}, {18, 6}, {13.5, 9.5}});
			p.drawPolygon(QPolygonF{{6.5, 10.5}, {2, 14}, {6.5, 17.5}});
			break;
		case Glyph::Volume:
			p.drawPolygon(QPolygonF{{2, 7.5}, {5.5, 7.5}, {10, 3.5}, {10, 16.5}, {5.5, 12.5}, {2, 12.5}});
			p.setBrush(Qt::NoBrush);
			p.setPen(line);
			p.drawArc(QRectF(8, 6, 7, 8), -55 * 16, 110 * 16);
			p.drawArc(QRectF(7, 3, 11, 14), -55 * 16, 110 * 16);
			break;
		}
		icon.addPixmap(picture);
	}
	return icon;
}


// Ползунок, который встаёт туда, куда щёлкнули, а не шагает к этому месту.
class DirectSlider final : public QSlider
{
public:
	using QSlider::QSlider;

protected:
	void mousePressEvent(QMouseEvent *event) override
	{
		if(event->button() != Qt::LeftButton)
			return QSlider::mousePressEvent(event);
		setSliderDown(true);
		Follow(event);
	}
	void mouseMoveEvent(QMouseEvent *event) override
	{
		if(isSliderDown())
			Follow(event);
	}
	void mouseReleaseEvent(QMouseEvent *event) override
	{
		if(isSliderDown())
			setSliderDown(false);
		event->accept();
	}

	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing);
		painter.setPen(Qt::NoPen);
		const double middle = height() / 2.0, left = Handle / 2.0, length = width() - Handle;
		const double at = left + length * (sliderPosition() - minimum()) / std::max(1, maximum() - minimum());
		painter.setBrush(QColor(Theme::Track));
		painter.drawRoundedRect(QRectF(left, middle - 2, length, 4), 2, 2);
		if(!isEnabled())
			return;
		painter.setBrush(QColor(Theme::Thumb));
		painter.drawRoundedRect(QRectF(left, middle - 2, at - left, 4), 2, 2);
		painter.setBrush(QColor(underMouse() || isSliderDown() ? Theme::HandleHot : Theme::Handle));
		painter.drawEllipse(QPointF(at, middle), Handle / 2.0, Handle / 2.0);
	}

private:
	static constexpr int Handle = 12;

	void Follow(QMouseEvent *event)
	{
		setSliderPosition(QStyle::sliderValueFromPosition(minimum(), maximum(), static_cast<int>(event->position().x()) - Handle / 2, width() - Handle));
		event->accept();
	}
};


// Надпись, которая в узком окне кончается многоточием, а не обрывается на полуслове.
class ElidedLabel final : public QLabel
{
public:
	explicit ElidedLabel(QRgb color, QWidget *parent = nullptr)
		: QLabel(parent)
		, m_color(color)
	{
		// Имя любой длины не должно раздвигать окно.
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		setTextFormat(Qt::PlainText);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.setPen(QColor(m_color));
		painter.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, fontMetrics().elidedText(text(), Qt::ElideRight, width()));
	}

private:
	QRgb m_color;
};


// Общая громкость, левая и правая сторона.
class LevelMeter final : public QWidget
{
public:
	explicit LevelMeter(QWidget *parent = nullptr) : QWidget(parent) { setFixedSize(150, 14); }

	void Set(float left, float right)
	{
		const std::array<float, 2> level{left, right};
		for(size_t i = 0; i < 2; i++)
		{
			// От −48 дБ до полной шкалы; вверх сразу, вниз плавно.
			const float shown = (level[i] > 0.0f) ? std::clamp(1.0f + 20.0f * std::log10(level[i]) / 48.0f, 0.0f, 1.0f) : 0.0f;
			m_level[i] = std::max(shown, m_level[i] - 0.02f);
		}
		update();
	}

	void Reset()
	{
		m_level.fill(0.0f);
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		const int bar = height() / 2 - 1;
		QLinearGradient color(0, 0, width(), 0);
		color.setColorAt(0.0, QColor(40, 130, 60));
		color.setColorAt(0.75, QColor(200, 190, 60));
		color.setColorAt(1.0, QColor(225, 70, 50));
		for(int i = 0; i < 2; i++)
		{
			const QRect whole(0, i * (bar + 2), width(), bar);
			painter.fillRect(whole, QColor(Theme::Track));
			painter.fillRect(QRect(whole.left(), whole.top(), static_cast<int>(m_level[i] * static_cast<float>(width())), bar), color);
		}
	}

private:
	std::array<float, 2> m_level{};
};


MainWindow::MainWindow(bool stats)
	: m_stats(stats)
{
	setAcceptDrops(true);
	setWindowIcon(QIcon(QStringLiteral(":/openfmt.ico")));
	BuildMenu();
	BuildWindow();
	Retranslate();

	if(!restoreGeometry(m_settings.value(QStringLiteral("Window/Geometry")).toByteArray()))
		resize(1180, 760);
	m_volume->setValue(std::clamp(m_settings.value(QStringLiteral("Player/Volume"), 100).toInt(), 0, 100));
	m_loop->setChecked(m_settings.value(QStringLiteral("Player/Loop"), true).toBool());
	SetVolume(m_volume->value());
	m_player.SetLoop(m_loop->isChecked());
	ShowSong();

	m_frame.setTimerType(Qt::PreciseTimer);
	connect(&m_frame, &QTimer::timeout, this, &MainWindow::Tick);
	m_statsTimer.start();
}


MainWindow::~MainWindow()
{
	m_frame.stop();
	// Загрузка пользуется только своими данными, но её ответ идёт сюда.
	QThreadPool::globalInstance()->waitForDone();
}


void MainWindow::BuildMenu()
{
	m_open = new QAction(MakeIcon(Glyph::Open), QString(), this);
	m_open->setShortcut(QKeySequence::Open);
	connect(m_open, &QAction::triggered, this, &MainWindow::ChooseFile);
	m_play = new QAction(MakeIcon(Glyph::Play), QString(), this);
	m_play->setShortcuts({QKeySequence(Qt::Key_Space), QKeySequence(Qt::Key_F5)});
	connect(m_play, &QAction::triggered, this, &MainWindow::PlayPause);
	m_stop = new QAction(MakeIcon(Glyph::Stop), QString(), this);
	m_stop->setShortcut(QKeySequence(Qt::Key_F8));
	connect(m_stop, &QAction::triggered, this, &MainWindow::Stop);
	m_loop = new QAction(MakeIcon(Glyph::Loop), QString(), this);
	m_loop->setCheckable(true);
	m_loop->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_L));
	connect(m_loop, &QAction::toggled, this, [this](bool on) { m_player.SetLoop(on); });
	m_fullScreen = new QAction(this);
	m_fullScreen->setCheckable(true);
	m_fullScreen->setShortcut(QKeySequence(Qt::Key_F11));
	connect(m_fullScreen, &QAction::triggered, this, &MainWindow::ToggleFullScreen);
	// Во весь экран меню нет, а клавиши должны работать.
	addActions({m_open, m_play, m_stop, m_loop, m_fullScreen});
}


void MainWindow::Retranslate()
{
	m_open->setText(Text("Open"));
	m_stop->setText(Text("Stop"));
	m_loop->setText(Text("Loop Song"));
	m_fullScreen->setText(Text("Full Screen"));
	ShowPlaying();

	for(QMenu *old : menuBar()->findChildren<QMenu *>(QString(), Qt::FindDirectChildrenOnly))
		old->deleteLater();
	menuBar()->clear();
	QMenu *file = menuBar()->addMenu(Text("File"));
	file->addAction(m_open);
	m_recent = file->addMenu(Text("Recent Files"));
	ShowRecent();
	file->addSeparator();
	file->addAction(Text("Exit"), QKeySequence::Quit, this, &QWidget::close);
	QMenu *player = menuBar()->addMenu(Text("Player"));
	player->addActions({m_play, m_stop});
	player->addSeparator();
	player->addAction(m_loop);
	QMenu *view = menuBar()->addMenu(Text("View"));
	view->addAction(m_fullScreen);
	QMenu *languages = view->addMenu(Text("Interface language"));
	auto *group = new QActionGroup(languages);
	for(const auto &[code, name] : Language::List())
	{
		QAction *action = languages->addAction(name, this, [this, code = code]
		{
			m_settings.setValue(QStringLiteral("Window/Language"), code);
			Language::Select(code);
			// Меню, из которого это вызвано, пересоздаётся: пусть сначала закроется.
			QMetaObject::invokeMethod(this, [this] { Retranslate(); }, Qt::QueuedConnection);
		});
		action->setCheckable(true);
		action->setChecked(code == Language::Current());
		group->addAction(action);
	}

	m_openButton->setToolTip(Text("Open"));
	m_stopButton->setToolTip(Text("Stop"));
	m_loopButton->setToolTip(Text("Loop Song"));
	m_volume->setToolTip(Text("Volume"));
	m_scopes->SetHint(Text("Drop a song here or press Ctrl+O"));
	ShowSong();
}


void MainWindow::BuildWindow()
{
	auto *body = new QWidget;
	auto *column = new QVBoxLayout(body);
	column->setContentsMargins(0, 0, 0, 0);
	column->setSpacing(0);

	m_header = new QWidget;
	auto *header = new QHBoxLayout(m_header);
	header->setContentsMargins(12, 8, 12, 8);
	auto *names = new QVBoxLayout;
	names->setSpacing(2);
	m_title = new ElidedLabel(Theme::Text);
	QFont font = m_title->font();
	font.setPointSizeF(font.pointSizeF() * 1.35);
	font.setBold(true);
	m_title->setFont(font);
	m_details = new ElidedLabel(Theme::Muted);
	names->addWidget(m_title);
	names->addWidget(m_details);
	header->addLayout(names, 1);
	m_subsongs = new QComboBox;
	m_subsongs->setFocusPolicy(Qt::ClickFocus);
	connect(m_subsongs, &QComboBox::activated, this, [this](int index)
	{
		const bool playing = m_player.IsPlaying();
		m_player.SelectSubsong(index);
		ShowPlaying();
		if(playing)
			PlayPause();
		Tick();
	});
	header->addWidget(m_subsongs);
	auto *right = new QVBoxLayout;
	m_place = new QLabel;
	m_place->setAlignment(Qt::AlignRight);
	m_meter = new LevelMeter;
	right->addWidget(m_place);
	right->addWidget(m_meter, 0, Qt::AlignRight);
	header->addLayout(right);
	column->addWidget(m_header);

	m_scopes = new ScopeGrid(m_player);
	connect(m_scopes, &ScopeGrid::DoubleClicked, this, [this]
	{
		if(m_player.HasSong())
			ToggleFullScreen();
		else
			ChooseFile();
	});
	column->addWidget(m_scopes, 1);

	m_controls = new QWidget;
	auto *controls = new QHBoxLayout(m_controls);
	controls->setContentsMargins(10, 6, 12, 6);
	const auto button = [&](QAction *action)
	{
		auto *widget = new QToolButton;
		widget->setDefaultAction(action);
		widget->setToolButtonStyle(Qt::ToolButtonIconOnly);
		widget->setIconSize(QSize(20, 20));
		widget->setFocusPolicy(Qt::NoFocus);
		controls->addWidget(widget);
		return widget;
	};
	m_openButton = button(m_open);
	m_playButton = button(m_play);
	m_stopButton = button(m_stop);
	m_loopButton = button(m_loop);
	const auto clock = [&]
	{
		auto *label = new QLabel(QStringLiteral("0:00"));
		label->setMinimumWidth(label->fontMetrics().horizontalAdvance(QStringLiteral("00:00")) + 8);
		label->setAlignment(Qt::AlignCenter);
		return label;
	};
	controls->addWidget(m_time = clock());
	m_seek = new DirectSlider(Qt::Horizontal);
	m_seek->setRange(0, 10000);
	m_seek->setMinimumWidth(80);
	m_seek->setFocusPolicy(Qt::NoFocus);
	// Пока ползунок ведут, песня играет дальше: место меняется, когда отпустили.
	connect(m_seek, &QSlider::sliderReleased, this, [this]
	{
		m_player.Seek(m_player.Duration() * m_seek->value() / m_seek->maximum());
		Tick();
	});
	connect(m_seek, &QSlider::sliderMoved, this, [this](int value) { m_time->setText(Time(m_player.Duration() * value / m_seek->maximum())); });
	controls->addWidget(m_seek, 1);
	controls->addWidget(m_length = clock());
	m_volumeIcon = new QToolButton;
	m_volumeIcon->setIcon(MakeIcon(Glyph::Volume));
	m_volumeIcon->setIconSize(QSize(20, 20));
	m_volumeIcon->setFocusPolicy(Qt::NoFocus);
	connect(m_volumeIcon, &QToolButton::clicked, this, [this]
	{
		// Щелчок по значку глушит звук, второй возвращает прежнюю громкость.
		if(m_volume->value() > 0)
			m_settings.setValue(QStringLiteral("Player/VolumeBeforeMute"), m_volume->value());
		m_volume->setValue(m_volume->value() > 0 ? 0 : std::max(1, m_settings.value(QStringLiteral("Player/VolumeBeforeMute"), 100).toInt()));
	});
	controls->addWidget(m_volumeIcon);
	m_volume = new DirectSlider(Qt::Horizontal);
	m_volume->setRange(0, 100);
	m_volume->setFocusPolicy(Qt::NoFocus);
	connect(m_volume, &QSlider::valueChanged, this, &MainWindow::SetVolume);
	controls->addWidget(m_volume);
	column->addWidget(m_controls);
	setCentralWidget(body);
}


void MainWindow::ChooseFile()
{
	QStringList masks;
	for(const std::string &extension : Player::Extensions())
	{
		masks << QStringLiteral("*.") + QString::fromStdString(extension);
		masks << masks.back().toUpper();
	}
	const QString path = QFileDialog::getOpenFileName(this, Text("Open"), m_settings.value(QStringLiteral("Player/Folder")).toString(),
		Text("Songs") + QStringLiteral(" (") + masks.join(QLatin1Char(' ')) + QStringLiteral(");;") + Text("All Files") + QStringLiteral(" (*)"));
	if(!path.isEmpty())
		Open(path);
}


void MainWindow::Open(const QString &path)
{
	// Большие песни читаются секундами, поэтому не в потоке окна.
	const unsigned number = ++m_loading;
	setCursor(Qt::BusyCursor);
	QThreadPool::globalInstance()->start([this, number, path = QFileInfo(path).absoluteFilePath()]
	{
		SongInfo info;
		std::string error;
		std::shared_ptr<Song> song = Player::Load(path.toStdString(), info, error);
		QMetaObject::invokeMethod(this, [this, number, path, info, song = std::move(song), error]
		{
			if(number != m_loading)
				return;
			unsetCursor();
			Loaded(song, info, path, QString::fromStdString(error));
		}, Qt::QueuedConnection);
	});
}


void MainWindow::Loaded(std::shared_ptr<Song> song, const SongInfo &info, const QString &path, const QString &)
{
	QStringList recent = m_settings.value(QStringLiteral("Player/Recent")).toStringList();
	recent.removeAll(path);
	if(song)
	{
		recent.prepend(path);
		m_settings.setValue(QStringLiteral("Player/Folder"), QFileInfo(path).absolutePath());
	}
	m_settings.setValue(QStringLiteral("Player/Recent"), recent.mid(0, 12));
	ShowRecent();
	if(!song)
	{
		QMessageBox::warning(this, QStringLiteral("OpenFMT"), Text("Unable to open file.") + QStringLiteral("\n\n") + path);
		return;
	}
	m_player.SetSong(std::move(song));
	m_info = info;
	m_path = path;
	ShowSong();
	PlayPause();
}


void MainWindow::ShowRecent()
{
	m_recent->clear();
	for(const QString &path : m_settings.value(QStringLiteral("Player/Recent")).toStringList())
		m_recent->addAction(QFileInfo(path).fileName().replace(QLatin1Char('&'), QLatin1String("&&")), this, [this, path] { Open(path); })->setToolTip(path);
	m_recent->setToolTipsVisible(true);
	m_recent->setEnabled(!m_recent->isEmpty());
}


void MainWindow::ShowSong()
{
	const bool has = m_player.HasSong();
	for(QAction *action : {m_play, m_stop})
		action->setEnabled(has);
	m_seek->setEnabled(has);
	m_subsongs->clear();
	m_place->clear();
	if(!has)
	{
		m_title->setText(QStringLiteral("OpenFMT"));
		m_details->clear();
		m_subsongs->hide();
		setWindowTitle(QStringLiteral("OpenFMT"));
		m_scopes->SetChannels({});
		return;
	}

	const QString file = QFileInfo(m_path).fileName(), title = QString::fromStdString(m_info.title).simplified();
	QString heading = title.isEmpty() ? file : title;
	if(!m_info.artist.empty())
		heading = QString::fromStdString(m_info.artist) + QStringLiteral(" — ") + heading;
	m_title->setText(heading);
	QStringList details{file, QString::fromStdString(m_info.type), Text("Channels") + QStringLiteral(": ") + QString::number(m_info.channels.size())};
	if(!m_info.tracker.empty() && m_info.tracker != m_info.type)
		details.insert(2, QString::fromStdString(m_info.tracker));
	details.removeAll(QString());
	m_details->setText(details.join(QStringLiteral("  ·  ")));
	m_details->setToolTip(m_path);
	setWindowTitle(file + QStringLiteral(" - OpenFMT"));

	for(size_t i = 0; i < m_info.durations.size(); i++)
	{
		const QString name = (i < m_info.subsongs.size()) ? QString::fromStdString(m_info.subsongs[i]) : QString();
		m_subsongs->addItem(QStringLiteral("%1. %2 (%3)").arg(i + 1).arg(name.isEmpty() ? Text("Song") : name, Time(m_info.durations[i])));
	}
	m_subsongs->setVisible(m_subsongs->count() > 1);
	m_subsongs->setCurrentIndex(m_player.Subsong());

	std::vector<QString> labels;
	for(size_t i = 0; i < m_info.channels.size(); i++)
	{
		const QString name = QString::fromStdString(m_info.channels[i]);
		labels.push_back(name.isEmpty() ? QString::number(i + 1) : name);
	}
	m_scopes->SetChannels(std::move(labels));
	Tick();
}


void MainWindow::PlayPause()
{
	if(m_player.IsPlaying())
	{
		m_player.Pause();
	} else if(std::string error; m_player.HasSong() && !m_player.Play(error))
	{
		QMessageBox::warning(this, QStringLiteral("OpenFMT"), Text("Unable to open sound device '{}'.", QStringLiteral("PulseAudio")) + QStringLiteral("\n\n") + QString::fromStdString(error));
	}
	ShowPlaying();
}


void MainWindow::Stop()
{
	m_player.Stop();
	ShowPlaying();
	Tick();
	m_scopes->update();
}


void MainWindow::ShowPlaying()
{
	const bool playing = m_player.IsPlaying();
	m_play->setText(playing ? Text("Pause") : Text("Play"));
	m_play->setIcon(MakeIcon(playing ? Glyph::Pause : Glyph::Play));
	if(playing && !m_frame.isActive())
	{
		const double rate = screen() ? screen()->refreshRate() : 60.0;
		m_frame.start(std::clamp(static_cast<int>(1000.0 / std::max(rate, 30.0)), 4, 33));
	}
}


void MainWindow::Tick()
{
	if(m_player.Idle())
	{
		m_player.Stop();
		ShowPlaying();
		m_scopes->update();
	}
	// Сервер звука перезапустили: песня стоит на месте, продолжить можно кнопкой.
	if(m_player.IsPlaying() && !m_player.Output().IsOpen())
	{
		m_player.Pause();
		ShowPlaying();
	}

	const Player::Place place = m_player.Heard();
	const double duration = m_player.Duration();
	if(!m_seek->isSliderDown())
	{
		m_seek->setValue(duration > 0.0 ? static_cast<int>(std::lround(place.seconds / duration * m_seek->maximum())) : 0);
		m_time->setText(Time(place.seconds));
	}
	m_length->setText(Time(duration));
	if(m_player.HasSong())
	{
		m_place->setText(QStringLiteral("%1 %2   %3 %4   %5 %6   %7 %8")
			.arg(Text("Order")).arg(place.order).arg(Text("Pattern")).arg(place.pattern)
			.arg(Text("Row")).arg(place.row, 3).arg(Text("Tempo")).arg(static_cast<double>(place.tempo), 0, 'f', 1));
	}
	m_meter->Set(place.left, place.right);

	const bool active = m_player.IsPlaying() || m_player.Output().IsRunning();
	if(m_frame.isActive() && isVisible() && !isMinimized())
		m_scopes->update();
	if(!active)
	{
		m_frame.stop();
		m_meter->Reset();
	}
	if(m_stats && m_statsTimer.elapsed() >= 1000)
		PrintStats();
}


void MainWindow::SkipBy(double seconds)
{
	m_player.Seek(m_player.Heard().seconds + seconds);
	Tick();
}


void MainWindow::SetVolume(int percent)
{
	// Слух ощущает громкость не по прямой: квадрат ближе к ней, чем сам ход ползунка.
	const float part = static_cast<float>(percent) / 100.0f;
	m_player.SetVolume(part * part);
}


void MainWindow::ToggleFullScreen()
{
	const bool on = !isFullScreen();
	for(QWidget *widget : std::initializer_list<QWidget *>{menuBar(), m_header, m_controls})
		widget->setVisible(!on);
	setWindowState(windowState() ^ Qt::WindowFullScreen);
	m_fullScreen->setChecked(on);
}


void MainWindow::keyPressEvent(QKeyEvent *event)
{
	switch(event->key())
	{
	case Qt::Key_Escape:
		if(isFullScreen())
			ToggleFullScreen();
		break;
	case Qt::Key_Left: SkipBy(-5.0); break;
	case Qt::Key_Right: SkipBy(5.0); break;
	case Qt::Key_Up: m_volume->setValue(m_volume->value() + 5); break;
	case Qt::Key_Down: m_volume->setValue(m_volume->value() - 5); break;
	default: QMainWindow::keyPressEvent(event);
	}
}


void MainWindow::resizeEvent(QResizeEvent *event)
{
	QMainWindow::resizeEvent(event);
	// В узком окне название важнее номера паттерна.
	const bool narrow = width() < 640;
	m_place->setVisible(!narrow);
	m_volume->setFixedWidth(narrow ? 60 : 110);
}


void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
	if(event->mimeData()->hasUrls())
		event->acceptProposedAction();
}


void MainWindow::dropEvent(QDropEvent *event)
{
	for(const QUrl &url : event->mimeData()->urls())
	{
		if(url.isLocalFile())
		{
			event->acceptProposedAction();
			Open(url.toLocalFile());
			return;
		}
	}
}


void MainWindow::closeEvent(QCloseEvent *event)
{
	if(isFullScreen())
		ToggleFullScreen();
	m_settings.setValue(QStringLiteral("Window/Geometry"), saveGeometry());
	m_settings.setValue(QStringLiteral("Player/Volume"), m_volume->value());
	m_settings.setValue(QStringLiteral("Player/Loop"), m_loop->isChecked());
	event->accept();
}


void MainWindow::PrintStats()
{
	const double seconds = static_cast<double>(m_statsTimer.restart()) / 1000.0;
	const unsigned frames = m_scopes->Frames() - m_statsFrames;
	const double paint = m_scopes->PaintSeconds() - m_statsPaint;
	std::printf("frames %.1f/s  paint %.2f ms  latency %.1f ms  underruns %u  position %.3f s\n", frames / seconds, frames ? paint * 1000.0 / frames : 0.0,
		m_player.Output().LatencySeconds() * 1000.0, m_player.Output().Underruns(), m_player.Heard().seconds);
	std::fflush(stdout);
	m_statsFrames += frames;
	m_statsPaint += paint;
}
