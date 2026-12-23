/*
 * PatternView.h
 * -------------
 * Назначение: паттерн на экране: строки, шапка каналов с осциллографами, курсор.
 */

#pragma once

#include "PatternPainter.h"
#include "ScopePainter.h"

#include <QAbstractScrollArea>
#include <QImage>
#include <vector>

class Player;

class PatternView : public QAbstractScrollArea
{
	Q_OBJECT

public:
	explicit PatternView(const Player &player, QWidget *parent = nullptr);
	void SongChanged();
	// Встать на место песни. Во время игры полоса стоит, а строки под ней едут.
	void Show(int order, int pattern, int row, double rowPart, bool moving);
	// Где сейчас игра, если за ней не следят; pattern −1 — нигде.
	void ShowPlaying(int pattern, int row);

	int Order() const { return m_order; }
	int Row() const { return m_row; }
	int Channel() const { return m_channel; }
	// Во сколько раз увеличен шрифт; 0 — по масштабу экрана.
	int Zoom() const { return m_zoom; }
	void SetZoom(int zoom);
	void ZoomBy(int steps);
	unsigned Frames() const { return m_frames; }
	double PaintSeconds() const { return m_paintSeconds; }

Q_SIGNALS:
	// Пользователь сам ушёл на другое место.
	void Moved(int order, int row);
	void ToggleMute(int channel);
	void ToggleSolo(int channel);
	void ChannelMenu(int channel, const QPoint &place);

protected:
	bool viewportEvent(QEvent *event) override;
	void paintEvent(QPaintEvent *) override;
	void resizeEvent(QResizeEvent *event) override;
	void scrollContentsBy(int, int) override { }
	void keyPressEvent(QKeyEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	void contextMenuEvent(QContextMenuEvent *event) override;
	void focusInEvent(QFocusEvent *event) override;
	void focusOutEvent(QFocusEvent *event) override;
	bool focusNextPrevChild(bool) override { return false; }  // Tab ходит по каналам

private:
	// Нарисованная строка: строк на экране десятки, а меняются в кадре одна-две.
	struct Slot
	{
		PatternPainter::Row row;
		unsigned used = 0;  // Кадр, в котором строка понадобилась
		bool filled = false;
	};
	// Размеры в точках экрана.
	struct Layout
	{
		double ratio = 1.0;
		int scale = 2, width = 0, height = 0, line = 1;
		int numbers = 0, header = 0, stripe = 0, rowHeight = 0, bar = 0;  // bar — верх полосы игры
		int barRow = 0;                                                  // Сколько строк над ней
	};

	const Player &m_player;
	SongPatterns m_song;
	PatternPainter m_painter;
	ScopePainter m_scopes;
	int m_order = 0, m_pattern = 0, m_row = 0, m_channel = 0, m_column = 0;
	int m_playPattern = -1, m_playRow = 0;
	int m_first = 0;  // Левый видимый канал
	int m_zoom = 0;
	double m_rowPart = 0.0;
	bool m_moving = false, m_syncing = false;
	int m_pressed = -1, m_wheel = 0;

	Layout m_layout;
	QImage m_rows;
	std::vector<Slot> m_slots;
	std::vector<QString> m_labels;  // Имена каналов, как они влезают
	unsigned m_frame = 0, m_frames = 0;
	double m_paintSeconds = 0.0;

	void Arrange();
	void SetScrollBar(QScrollBar *bar, int last, int page, int value);
	void ShowChannel(int channel);
	QPoint ToPixels(const QPointF &point) const { return QPoint(static_cast<int>(point.x() * m_layout.ratio), static_cast<int>(point.y() * m_layout.ratio)); }
	int ChannelAt(int x) const;
	int ChannelLeft(int channel) const;
	const Slot &DrawnRow(const PatternPainter::Row &row);
	void DrawRow(QPainter &painter, const PatternPainter::Row &row, int y);
	bool RowAt(int distance, PatternPainter::Row &row) const;
	void DrawHeader(QPainter &painter);
	void DrawButton(QPainter &painter, const QRect &rect, const QString &text, bool disabled) const;
	void MoveTo(int order, int pattern, int row);
	void MoveRows(int rows, bool snap = false);
	void MoveColumn(int channel, int column);
	void MoveOrder(int order);
	void NextFilled(bool forward);
};
