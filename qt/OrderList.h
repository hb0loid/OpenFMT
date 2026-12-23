/*
 * OrderList.h
 * -----------
 * Назначение: список порядков полосой над паттерном.
 */

#pragma once

#include "SongPatterns.h"

#include <QWidget>

class OrderList : public QWidget
{
	Q_OBJECT

public:
	explicit OrderList(QWidget *parent = nullptr);
	void SetSong(SongPatterns song);
	// Открытый порядок и тот, что играет; −1 — ничего не играет.
	void Show(int order, int playing);
	QSize sizeHint() const override;

Q_SIGNALS:
	void Selected(int order);

protected:
	void paintEvent(QPaintEvent *) override;
	void resizeEvent(QResizeEvent *) override { ScrollTo(m_order); }
	void mousePressEvent(QMouseEvent *event) override { Pick(event); }
	void mouseMoveEvent(QMouseEvent *event) override { Pick(event); }
	void wheelEvent(QWheelEvent *event) override;

private:
	SongPatterns m_song;
	int m_order = 0, m_playing = -1, m_first = 0, m_wheel = 0;

	int CellWidth() const;
	int LastFirst() const;
	void ScrollTo(int order);
	void Pick(QMouseEvent *event);
};
