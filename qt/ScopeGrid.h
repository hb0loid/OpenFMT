/*
 * ScopeGrid.h
 * -----------
 * Назначение: осциллографы каналов, как на вкладке Scopes трекера.
 */

#pragma once

#include "ScopePainter.h"

#include <QWidget>
#include <vector>

class Player;

class ScopeGrid : public QWidget
{
	Q_OBJECT

public:
	explicit ScopeGrid(const Player &player, QWidget *parent = nullptr);
	// Имена каналов; пустой список — песни нет, показывается подсказка.
	void SetChannels(std::vector<QString> labels);
	void SetHint(const QString &hint);
	// Сколько кадров нарисовано и сколько на них ушло, для --stats.
	unsigned Frames() const { return m_frames; }
	double PaintSeconds() const { return m_paintSeconds; }

Q_SIGNALS:
	void DoubleClicked();
	void ChannelMenu(int channel, const QPoint &place);

protected:
	void paintEvent(QPaintEvent *) override;
	void mouseDoubleClickEvent(QMouseEvent *) override { Q_EMIT DoubleClicked(); }
	void contextMenuEvent(QContextMenuEvent *event) override;

private:
	const Player &m_player;
	std::vector<QString> m_labels;
	QString m_hint;
	ScopePainter m_painter;
	unsigned m_frames = 0;
	double m_paintSeconds = 0.0;

	std::vector<QRect> Cells(QSize client, double scale) const;
};
