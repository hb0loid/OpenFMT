/*
 * OrderList.cpp
 * -------------
 * Назначение: список порядков полосой над паттерном, как в трекере (mptrack/Ctrl_seq.cpp).
 */

#include "OrderList.h"
#include "Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <algorithm>


OrderList::OrderList(QWidget *parent)
	: QWidget(parent)
{
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	setAttribute(Qt::WA_OpaquePaintEvent);
}


QSize OrderList::sizeHint() const
{
	return QSize(CellWidth() * 8, fontMetrics().height() + 12);
}


int OrderList::CellWidth() const
{
	return fontMetrics().horizontalAdvance(QStringLiteral("0000")) + 6;
}


void OrderList::SetSong(SongPatterns song)
{
	m_song = song;
	m_first = m_order = 0;
	m_playing = -1;
	update();
}


void OrderList::Show(int order, int playing)
{
	if(order == m_order && playing == m_playing)
		return;
	const bool moved = (order != m_order);
	m_order = order;
	m_playing = playing;
	if(moved)
		ScrollTo(order);
	update();
}


int OrderList::LastFirst() const
{
	return std::max(0, m_song.Orders() - width() / CellWidth());
}


// Открытый порядок виден всегда, с парой соседей по бокам.
void OrderList::ScrollTo(int order)
{
	const int shown = std::max(1, width() / CellWidth()), margin = std::min(3, (shown - 1) / 2);
	m_first = std::clamp(m_first, order + margin - shown + 1, std::max(order - margin, order + margin - shown + 1));
	m_first = std::clamp(m_first, 0, LastFirst());
}


void OrderList::paintEvent(QPaintEvent *)
{
	QPainter painter(this);
	painter.fillRect(rect(), QColor(Theme::Canvas));
	const int cell = CellWidth();
	for(int order = m_first, x = 0; order < m_song.Orders() && x < width(); order++, x += cell)
	{
		const QRect area(x, 0, cell - 1, height());
		const int pattern = m_song.PatternAt(order);
		if(order == m_order)
			painter.fillRect(area, QColor(Theme::Selection));
		if(const auto color = m_song.PatternColor(pattern))
			painter.fillRect(QRect(area.left(), 0, area.width(), height() / 5), QColor(*color));
		if(order == m_order)
		{
			painter.setPen(QColor(Theme::Muted));
			painter.drawRect(area.adjusted(1, 1, -2, -2));
		}
		if(order == m_playing)
			painter.fillRect(QRect(area.left() + 5, 3, area.width() - 10, 2), QColor(Theme::HandleHot));
		painter.fillRect(QRect(area.right() + 1, 0, 1, height()), QColor(Theme::Border));
		const QString text = (pattern == SongPatterns::SkipPattern) ? QStringLiteral("+++") : (pattern == SongPatterns::NoPattern) ? QStringLiteral("---") : QString::number(pattern);
		painter.setPen(QColor(m_song.Rows(pattern) ? Theme::Text : Theme::Muted));
		painter.drawText(area, Qt::AlignCenter, text);
	}
}


void OrderList::Pick(QMouseEvent *event)
{
	if(!(event->buttons() & Qt::LeftButton))
		return;
	const int order = m_first + static_cast<int>(event->position().x()) / CellWidth();
	if(event->position().x() >= 0 && order != m_order && m_song.Rows(m_song.PatternAt(order)))
		Q_EMIT Selected(order);
}


void OrderList::wheelEvent(QWheelEvent *event)
{
	const QPoint angle = event->angleDelta();
	m_wheel += angle.y() ? angle.y() : angle.x();
	m_first = std::clamp(m_first - m_wheel / QWheelEvent::DefaultDeltasPerStep * 3, 0, LastFirst());
	m_wheel %= QWheelEvent::DefaultDeltasPerStep;
	event->accept();
	update();
}
