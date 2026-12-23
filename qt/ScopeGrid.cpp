/*
 * ScopeGrid.cpp
 * -------------
 * Назначение: осциллографы каналов, как на вкладке Scopes трекера.
 */

#include "ScopeGrid.h"
#include "Player.h"
#include "Theme.h"

#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QPainter>
#include <cmath>

ScopeGrid::ScopeGrid(const Player &player, QWidget *parent)
	: QWidget(parent)
	, m_player(player)
	, m_painter({QColor(Theme::ScopeBack), QColor(Theme::ScopeWave), ScopePainter::Mix(QColor(Theme::ScopeBack), QColor(Theme::ScopeWave), 3.0f / 8.0f), 0.05f})
{
	setAttribute(Qt::WA_OpaquePaintEvent);
	setMinimumSize(320, 160);
}


void ScopeGrid::SetChannels(std::vector<QString> labels)
{
	m_labels = std::move(labels);
	if(m_labels.size() > ScopePainter::MaxChannels)
		m_labels.resize(ScopePainter::MaxChannels);
	m_painter.Reset();
	update();
}


void ScopeGrid::SetHint(const QString &hint)
{
	m_hint = hint;
	update();
}


std::vector<QRect> ScopeGrid::Cells(QSize client, double scale) const
{
	// Число столбцов — то, при котором окошко ближе всего к привычным
	// пропорциям осциллографа, вдвое шире, чем выше.
	const int count = static_cast<int>(m_labels.size());
	std::vector<QRect> cells;
	if(!count)
		return cells;
	int columns = 1;
	double bestScore = -1.0;
	for(int candidate = 1; candidate <= count; candidate++)
	{
		const double w = static_cast<double>(client.width()) / candidate, h = static_cast<double>(client.height()) / ((count + candidate - 1) / candidate);
		if(w < 90 * scale && candidate > 1)
			continue;
		double score = std::fabs(std::log((w / std::max(h, 1.0)) / 2.2));
		if(h < 28 * scale)
			score += 4.0;
		if(bestScore < 0.0 || score < bestScore)
		{
			bestScore = score;
			columns = candidate;
		}
	}
	const int rows = (count + columns - 1) / columns, margin = static_cast<int>(std::lround(2 * scale));
	for(int channel = 0; channel < count; channel++)
	{
		// Края делятся по всей ширине: остаток не копится пустой полосой справа и снизу.
		const int column = channel % columns, row = channel / columns;
		const int left = client.width() * column / columns, right = client.width() * (column + 1) / columns;
		const int top = client.height() * row / rows, bottom = client.height() * (row + 1) / rows;
		cells.emplace_back(QPoint(left + margin, top + margin), QPoint(right - margin - 1, bottom - margin - 1));
	}
	return cells;
}


void ScopeGrid::contextMenuEvent(QContextMenuEvent *event)
{
	const double ratio = devicePixelRatioF();
	const std::vector<QRect> cells = Cells((QSizeF(size()) * ratio).toSize(), ratio);
	const QPoint point = (QPointF(event->pos()) * ratio).toPoint();
	for(size_t channel = 0; channel < cells.size(); channel++)
	{
		if(cells[channel].contains(point))
			Q_EMIT ChannelMenu(static_cast<int>(channel), event->globalPos());
	}
}


void ScopeGrid::paintEvent(QPaintEvent *)
{
	QElapsedTimer timer;
	timer.start();
	// Рисуем в точках экрана, а не в условных: линии остаются чёткими при любом масштабе.
	const double ratio = devicePixelRatioF();
	const QSize client = (QSizeF(size()) * ratio).toSize();
	QPainter painter(this);
	painter.scale(1.0 / ratio, 1.0 / ratio);
	painter.fillRect(QRect(QPoint(0, 0), client), ScopePainter::Mix(QColor(Theme::ScopeBack), Qt::black, 3.0f / 8.0f));

	if(m_labels.empty())
	{
		painter.resetTransform();
		painter.scale(ratio, ratio);
		painter.setPen(QColor(Theme::Muted));
		QFont font = painter.font();
		font.setPointSizeF(font.pointSizeF() * 1.4);
		painter.setFont(font);
		painter.drawText(QRect(QPoint(0, 0), size()), Qt::AlignCenter | Qt::TextWordWrap, m_hint);
		return;
	}

	const double heard = m_player.HeardFrame();
	const int lineWidth = std::max(1, static_cast<int>(std::lround(ratio)));
	QFont font = painter.font();
	font.setPixelSize(static_cast<int>(std::lround(11 * ratio)));
	painter.setFont(font);
	const int labelHeight = painter.fontMetrics().height();
	const std::vector<QRect> cells = Cells(client, ratio);
	for(int channel = 0; channel < static_cast<int>(cells.size()); channel++)
	{
		const QRect &cell = cells[channel];
		m_painter.Draw(painter, m_player.Scopes(), channel, cell, heard, lineWidth);
		// Имя заглушенного канала зачёркнуто.
		const bool muted = m_player.Patterns().IsMuted(channel);
		painter.setPen(QColor(muted ? Theme::Muted : Theme::ScopeLabel));
		font.setStrikeOut(muted);
		painter.setFont(font);
		const int inset = static_cast<int>(std::lround(4 * ratio));
		painter.drawText(QRect(cell.left() + inset, cell.top() + inset / 2, cell.width() - 2 * inset, labelHeight), Qt::AlignLeft | Qt::TextSingleLine, m_labels[channel]);
	}
	m_frames++;
	m_paintSeconds += static_cast<double>(timer.nsecsElapsed()) * 1e-9;
}
