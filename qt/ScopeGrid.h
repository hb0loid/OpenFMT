/*
 * ScopeGrid.h
 * -----------
 * Назначение: осциллографы каналов, как на вкладке Scopes трекера.
 */

#pragma once

#include "../common/stdafx.h"
#include "../mptrack/ScopeStabilizer.h"
#include "../soundlib/ChannelScopes.h"

#include <QWidget>
#include <array>
#include <bitset>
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

protected:
	void paintEvent(QPaintEvent *) override;
	void mouseDoubleClickEvent(QMouseEvent *) override { Q_EMIT DoubleClicked(); }

private:
	static constexpr int MaxChannels = OPENMPT_NAMESPACE::ChannelScopes::Channels;

	const Player &m_player;
	std::vector<QString> m_labels;
	QString m_hint;
	std::vector<float> m_samples;
	std::vector<QPoint> m_points;
	std::array<OPENMPT_NAMESPACE::ScopeStabilizer, MaxChannels> m_stabilizers;
	std::array<float, MaxChannels> m_gain{}, m_pan{};
	std::bitset<MaxChannels> m_audible;
	unsigned m_frames = 0;
	double m_paintSeconds = 0.0;

	std::vector<QRect> Cells(QSize client, double scale) const;
	void DrawChannel(QPainter &painter, int channel, const QRect &cell, double heard, int lineWidth);
};
