/*
 * PatternView.cpp
 * ---------------
 * Назначение: паттерн на экране: строки, шапка каналов с осциллографами, курсор.
 *
 * Раскладка и поведение — как у паттерна в трекере (mptrack/Draw_pat.cpp, View_pat.cpp).
 */

#include "PatternView.h"
#include "Player.h"
#include "Theme.h"

#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QPainter>
#include <QScrollBar>
#include <algorithm>
#include <cmath>
#include <utility>


static std::vector<uint8_t> FontPixels(QImage &image)
{
	image.load(QStringLiteral(":/view_pat.bmp"));
	std::vector<uint8_t> pixels;
	pixels.reserve(static_cast<size_t>(image.width()) * image.height());
	for(int y = 0; y < image.height(); y++)
	{
		for(int x = 0; x < image.width(); x++)
			pixels.push_back(static_cast<uint8_t>(image.pixelIndex(x, y)));
	}
	return pixels;
}


static PatternPainter MakePainter()
{
	QImage image;
	std::vector<uint8_t> pixels = FontPixels(image);
	return PatternPainter(std::move(pixels), image.width());
}


PatternView::PatternView(const Player &player, QWidget *parent)
	: QAbstractScrollArea(parent)
	, m_player(player)
	, m_painter(MakePainter())
	, m_scopes({QColor(Theme::PatternScopeBack), QColor(Theme::PatternScopeWave), QColor(Theme::PatternScopeQuiet), 0.08f})
{
	setFrameShape(QFrame::NoFrame);
	setFocusPolicy(Qt::StrongFocus);
	viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
	setMinimumSize(320, 160);
	// Полоса прокрутки по вертикали двигает курсор, по горизонтали — каналы.
	connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this](int value)
	{
		if(m_syncing || value == m_first)
			return;
		m_first = value;
		Arrange();
	});
	connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value)
	{
		if(!m_syncing && value != m_row)
			MoveTo(m_order, m_pattern, value);
	});
}


void PatternView::SongChanged()
{
	m_song = m_player.Patterns();
	m_painter.SetSong(m_song);
	m_scopes.Reset();
	m_channel = m_column = m_first = 0;
	m_playPattern = -1;
	m_moving = false;
	Arrange();
}


void PatternView::Show(int order, int pattern, int row, double rowPart, bool moving)
{
	m_order = order;
	m_pattern = pattern;
	m_row = row;
	m_rowPart = rowPart;
	m_moving = moving;
	m_playPattern = -1;
	SetScrollBar(verticalScrollBar(), m_song.Rows(pattern) - 1, 16, row);
	viewport()->update();
}


void PatternView::SetScrollBar(QScrollBar *bar, int last, int page, int value)
{
	const bool syncing = std::exchange(m_syncing, true);
	bar->setRange(0, std::max(0, last));
	bar->setPageStep(page);
	bar->setValue(value);
	m_syncing = syncing;
}


void PatternView::ShowPlaying(int pattern, int row)
{
	m_moving = false;
	m_playPattern = pattern;
	m_playRow = row;
	viewport()->update();
}


void PatternView::SetZoom(int zoom)
{
	m_zoom = std::clamp(zoom, 0, 8);
	Arrange();
}


void PatternView::ZoomBy(int steps)
{
	SetZoom(std::max(1, m_layout.scale + steps));
}


// Размеры, список видимых каналов и подписи. Всё нарисованное раньше выбрасывается.
void PatternView::Arrange()
{
	const double ratio = viewport()->devicePixelRatioF();
	const auto scaled = [ratio](int size) { return static_cast<int>(std::lround(size * ratio)); };
	Layout &l = m_layout;
	l.ratio = ratio;
	l.scale = m_zoom ? m_zoom : std::max(1, scaled(2));
	l.line = std::max(1, scaled(1));
	l.width = static_cast<int>(std::ceil(viewport()->width() * ratio));
	l.height = static_cast<int>(std::ceil(viewport()->height() * ratio));
	l.numbers = scaled(32);
	l.stripe = scaled(4);
	l.header = scaled(20 + 13 * 4);
	l.rowHeight = PatternPainter::RowHeight(l.scale);
	l.barRow = std::max(0, l.height - l.header) / (l.rowHeight * 2);
	l.bar = l.header + l.barRow * l.rowHeight;

	const int channels = m_song.Channels(), space = l.width - l.numbers;
	int last = channels;
	for(int width = 0; last > 0; last--)
	{
		width += m_painter.ChannelWidth(last - 1, l.scale);
		if(width > space && last < channels)
			break;
	}
	m_first = std::clamp(m_first, 0, last);

	QFont font = this->font();
	font.setPixelSize(scaled(10));
	const QFontMetrics metrics(font);
	m_labels.assign(static_cast<size_t>(channels), QString());
	for(int channel = 0; channel < channels; channel++)
	{
		const int columns = m_painter.Columns(channel);
		QString label = QString::fromStdString(m_song.ChannelName(channel));
		if(!label.isEmpty())
			label = QStringLiteral("%1: %2").arg(channel + 1).arg(label);
		else
			label = ((columns < 5) ? QStringLiteral("Chn %1") : QStringLiteral("Channel %1")).arg(channel + 1);
		m_labels[static_cast<size_t>(channel)] = metrics.elidedText(label, Qt::ElideRight, m_painter.ChannelWidth(channel, l.scale) - 2 * l.line);
	}

	// Строки экрана, две под полосой и запас на прокрутку.
	const int slots = l.height / l.rowHeight + 8;
	m_slots.assign(static_cast<size_t>(slots), {});
	if(l.width > 0)
		m_rows = QImage(l.width, slots * l.rowHeight, QImage::Format_RGB32);
	viewport()->update();
	// В последнюю очередь: полоса может появиться или исчезнуть, и всё посчитается заново.
	SetScrollBar(horizontalScrollBar(), last, std::max(1, channels - last), m_first);
}


int PatternView::ChannelLeft(int channel) const
{
	int left = m_layout.numbers;
	for(int i = m_first; i < channel; i++)
		left += m_painter.ChannelWidth(i, m_layout.scale);
	return left;
}


int PatternView::ChannelAt(int x) const
{
	x -= m_layout.numbers;
	for(int channel = m_first; x >= 0 && channel < m_song.Channels(); channel++)
	{
		x -= m_painter.ChannelWidth(channel, m_layout.scale);
		if(x < 0)
			return channel;
	}
	return -1;
}


void PatternView::ShowChannel(int channel)
{
	int first = std::min(m_first, channel);
	int width = 0;
	for(int i = first; i <= channel; i++)
		width += m_painter.ChannelWidth(i, m_layout.scale);
	for(; first < channel && width > m_layout.width - m_layout.numbers; first++)
		width -= m_painter.ChannelWidth(first, m_layout.scale);
	horizontalScrollBar()->setValue(first);
}


void PatternView::DrawButton(QPainter &painter, const QRect &rect, const QString &text, bool disabled) const
{
	const int line = m_layout.line;
	painter.fillRect(rect, QColor(Theme::Surface));
	painter.fillRect(QRect(rect.left(), rect.top(), rect.width(), line), QColor(Theme::Raised));
	painter.fillRect(QRect(rect.left(), rect.top(), line, rect.height()), QColor(Theme::Raised));
	painter.fillRect(QRect(rect.left(), rect.bottom() + 1 - line, rect.width(), line), QColor(Theme::Border));
	painter.fillRect(QRect(rect.right() + 1 - line, rect.top(), line, rect.height()), QColor(Theme::Border));
	painter.setPen(QColor(disabled ? Theme::Muted : Theme::Text));
	painter.drawText(rect, Qt::AlignCenter | Qt::TextSingleLine, text);
}


const PatternView::Slot &PatternView::DrawnRow(const PatternPainter::Row &row)
{
	Slot *oldest = &m_slots.front();
	for(Slot &slot : m_slots)
	{
		if(slot.filled && slot.row == row)
		{
			slot.used = m_frame;
			return slot;
		}
		if(!slot.filled || (oldest->filled && slot.used < oldest->used))
			oldest = &slot;
	}

	const Layout &l = m_layout;
	const int top = static_cast<int>(oldest - m_slots.data()) * l.rowHeight;
	*oldest = {row, m_frame, true};
	const int right = std::min(l.width, ChannelLeft(m_song.Channels()));
	if(right > l.numbers)
	{
		auto *pixels = reinterpret_cast<uint32_t *>(m_rows.scanLine(top)) + l.numbers;
		m_painter.Draw(row, m_first, l.scale, pixels, static_cast<size_t>(m_rows.bytesPerLine()) / sizeof(uint32_t), right - l.numbers);
	}
	QPainter painter(&m_rows);
	QFont font = this->font();
	font.setPixelSize(static_cast<int>(std::lround(11 * l.ratio)));
	painter.setFont(font);
	DrawButton(painter, QRect(0, top, l.numbers, l.rowHeight), QString::number(row.row), row.dimmed);
	painter.fillRect(QRect(right, top, l.width - right, l.rowHeight), QColor(Theme::Surface));
	return *oldest;
}


void PatternView::DrawRow(QPainter &painter, const PatternPainter::Row &row, int y)
{
	const Slot &slot = DrawnRow(row);
	painter.drawImage(QPoint(0, y), m_rows, QRect(0, static_cast<int>(&slot - m_slots.data()) * m_layout.rowHeight, m_layout.width, m_layout.rowHeight));
}


// Строка через distance от текущей; за краями паттерна — строки соседних порядков.
bool PatternView::RowAt(int distance, PatternPainter::Row &row) const
{
	const int rows = m_song.Rows(m_pattern);
	row = {};
	row.pattern = m_pattern;
	row.row = m_row + distance;
	if(row.row >= 0 && row.row < rows)
		return true;
	if(m_song.PatternAt(m_order) != m_pattern)
		return false;
	const int order = (row.row < 0) ? m_song.PreviousOrder(m_order) : m_song.NextOrder(m_order);
	if(order == m_order)
		return false;
	row.pattern = m_song.PatternAt(order);
	row.dimmed = true;
	const int neighbours = m_song.Rows(row.pattern);
	row.row += (row.row < 0) ? neighbours : -rows;
	return row.row >= 0 && row.row < neighbours;
}


void PatternView::paintEvent(QPaintEvent *)
{
	QElapsedTimer timer;
	timer.start();
	if(viewport()->devicePixelRatioF() != m_layout.ratio)
		Arrange();
	const Layout &l = m_layout;
	QPainter painter(viewport());
	painter.scale(1.0 / l.ratio, 1.0 / l.ratio);
	if(!m_song.Rows(m_pattern))
	{
		painter.fillRect(QRect(0, 0, l.width, l.height), QColor(Theme::Surface));
		if(m_song)
			DrawHeader(painter);
		return;
	}

	m_frame++;
	const int offset = m_moving ? std::clamp(static_cast<int>(std::lround(m_rowPart * l.rowHeight)), 0, l.rowHeight - 1) : 0;
	PatternPainter::Row row;
	painter.setClipRect(QRect(0, l.header, l.width, l.height - l.header));
	for(int y = l.header - offset, distance = -l.barRow; y < l.height; y += l.rowHeight, distance++)
	{
		if(!RowAt(distance, row))
			painter.fillRect(QRect(0, y, l.width, l.rowHeight), QColor(Theme::Surface));
		else if(y != l.bar)
		{
			if(!row.dimmed && row.pattern == m_playPattern && row.row == m_playRow)
				row.mark = PatternPainter::Mark::Playing;
			DrawRow(painter, row, y);
		}
	}
	// Полоса стоит на месте, а строка игры и следующая за ней проезжают под ней.
	painter.setClipRect(QRect(0, l.bar, l.width, std::min(l.rowHeight, l.height - l.bar)));
	for(int distance = 0; distance <= (offset ? 1 : 0); distance++)
	{
		if(!RowAt(distance, row))
			continue;
		row.mark = (hasFocus() || !m_moving) ? PatternPainter::Mark::Cursor : PatternPainter::Mark::Playing;
		row.channel = m_channel;
		row.column = m_column;
		DrawRow(painter, row, l.bar - offset + distance * l.rowHeight);
	}
	painter.setClipping(false);
	DrawHeader(painter);
	m_frames++;
	m_paintSeconds += static_cast<double>(timer.nsecsElapsed()) * 1e-9;
}


void PatternView::DrawHeader(QPainter &painter)
{
	const Layout &l = m_layout;
	QFont font = this->font();
	font.setPixelSize(static_cast<int>(std::lround(11 * l.ratio)));
	painter.setFont(font);
	DrawButton(painter, QRect(0, 0, l.numbers, l.header), QStringLiteral("#%1").arg(m_pattern), false);
	font.setPixelSize(static_cast<int>(std::lround(10 * l.ratio)));

	const double heard = m_player.HeardFrame();
	int left = l.numbers;
	for(int channel = m_first; channel < m_song.Channels() && left < l.width; channel++)
	{
		const QRect button(left, 0, m_painter.ChannelWidth(channel, l.scale), l.header);
		left += button.width();
		DrawButton(painter, button, QString(), false);
		if(const auto color = m_song.ChannelColor(channel))
			painter.fillRect(QRect(button.left() + l.stripe / 2, l.stripe / 2, button.width() - l.stripe, l.stripe), QColor(*color));

		const QRect scope = button.adjusted(l.line, l.stripe + l.line, -l.line, -l.line);
		m_scopes.Draw(painter, m_player.Scopes(), channel, scope, heard, l.line);
		// Имя заглушенного канала зачёркнуто.
		const bool muted = m_song.IsMuted(channel);
		font.setStrikeOut(muted);
		painter.setFont(font);
		const QRect label = scope.adjusted(0, l.line, 0, 0);
		const QString &text = m_labels[static_cast<size_t>(channel)];
		painter.setPen(QColor(Theme::PatternLabelShadow));
		painter.drawText(label.translated(l.line, l.line), Qt::AlignHCenter | Qt::AlignTop | Qt::TextSingleLine, text);
		painter.setPen(QColor(muted ? Theme::Muted : Theme::PatternLabel));
		painter.drawText(label, Qt::AlignHCenter | Qt::AlignTop | Qt::TextSingleLine, text);
	}
	if(left < l.width)
		painter.fillRect(QRect(left, 0, l.width - left, l.header), QColor(Theme::Surface));
}


bool PatternView::viewportEvent(QEvent *event)
{
	// Окно переехало на экран с другим масштабом.
	if(event->type() == QEvent::DevicePixelRatioChange)
		Arrange();
	return QAbstractScrollArea::viewportEvent(event);
}


void PatternView::resizeEvent(QResizeEvent *event)
{
	QAbstractScrollArea::resizeEvent(event);
	Arrange();
}


void PatternView::focusInEvent(QFocusEvent *event)
{
	QAbstractScrollArea::focusInEvent(event);
	viewport()->update();
}


void PatternView::focusOutEvent(QFocusEvent *event)
{
	QAbstractScrollArea::focusOutEvent(event);
	viewport()->update();
}


void PatternView::MoveTo(int order, int pattern, int row)
{
	if(!m_song.Rows(pattern) || (order == m_order && pattern == m_pattern && row == m_row))
		return;
	const int playPattern = m_playPattern;
	Show(order, pattern, std::clamp(row, 0, m_song.Rows(pattern) - 1), 0.0, m_moving);
	m_playPattern = playPattern;
	Q_EMIT Moved(m_order, m_row);
}


// За краем паттерна ходьба продолжается в соседнем порядке.
void PatternView::MoveRows(int distance, bool snap)
{
	int order = m_order, pattern = m_pattern, row = m_row, rows = m_song.Rows(pattern);
	if(!rows)
		return;
	if(snap)
	{
		// До границы такта или доли, а не ровно на столько строк.
		const int step = std::abs(distance), past = row % step;
		distance = (distance < 0) ? -(past ? past : step) : step - past;
	}
	row += distance;
	while(row < 0 || row >= rows)
	{
		const bool back = row < 0;
		const int next = (m_song.PatternAt(order) != pattern) ? order : back ? m_song.PreviousOrder(order) : m_song.NextOrder(order);
		if(next == order || !m_song.Rows(m_song.PatternAt(next)))
		{
			row = back ? 0 : rows - 1;
			break;
		}
		if(!back)
			row -= rows;
		order = next;
		pattern = m_song.PatternAt(order);
		rows = m_song.Rows(pattern);
		if(back)
			row += rows;
	}
	MoveTo(order, pattern, row);
}


void PatternView::MoveColumn(int channel, int column)
{
	const int channels = m_song.Channels();
	if(!channels)
		return;
	m_channel = std::clamp(channel, 0, channels - 1);
	m_column = std::clamp(column, 0, m_painter.Columns(m_channel) - 1);
	ShowChannel(m_channel);
	viewport()->update();
}


void PatternView::MoveOrder(int order)
{
	if(order >= 0 && m_song.Rows(m_song.PatternAt(order)))
		MoveTo(order, m_song.PatternAt(order), 0);
}


// К следующей занятой ячейке той же колонки.
void PatternView::NextFilled(bool forward)
{
	for(int row = m_row + (forward ? 1 : -1); row >= 0 && row < m_song.Rows(m_pattern); row += forward ? 1 : -1)
	{
		if(m_song.IsFilled(m_pattern, row, m_channel, m_column))
			return MoveTo(m_order, m_pattern, row);
	}
}


// Клавиши — как в трекере (mptrack/DefaultKeyBindings.h).
void PatternView::keyPressEvent(QKeyEvent *event)
{
	const bool ctrl = event->modifiers() & Qt::ControlModifier, alt = event->modifiers() & Qt::AltModifier;
	const int channels = m_song.Channels(), lastRow = m_song.Rows(m_pattern) - 1;
	if(!channels || lastRow < 0)
		return event->ignore();
	const int lastColumn = m_painter.Columns(channels - 1) - 1;
	const bool atStart = (m_channel == 0 && m_column == 0), atEnd = (m_channel == channels - 1 && m_column == lastColumn);
	const int page = std::max(1, alt ? m_song.RowsPerBeat(m_pattern) : m_song.RowsPerMeasure(m_pattern));
	const bool snap = ctrl && alt;
	switch(event->key())
	{
	case Qt::Key_Up:
	case Qt::Key_Down:
	{
		const bool down = event->key() == Qt::Key_Down;
		if(ctrl)
			NextFilled(down);
		else
			MoveRows(down ? 1 : -1);
		break;
	}
	case Qt::Key_PageUp: MoveRows(-page, snap); break;
	case Qt::Key_PageDown: MoveRows(page, snap); break;
	case Qt::Key_Left:
		if(ctrl)
			MoveOrder(m_song.PreviousOrder(m_order));
		else if(m_column > 0)
			MoveColumn(m_channel, m_column - 1);
		else if(m_channel > 0)
			MoveColumn(m_channel - 1, m_painter.Columns(m_channel - 1) - 1);
		break;
	case Qt::Key_Right:
		if(ctrl)
			MoveOrder(m_song.NextOrder(m_order));
		else if(m_column + 1 < m_painter.Columns(m_channel))
			MoveColumn(m_channel, m_column + 1);
		else if(m_channel + 1 < channels)
			MoveColumn(m_channel + 1, 0);
		break;
	case Qt::Key_Tab: MoveColumn((m_channel + 1) % channels, m_column); break;
	case Qt::Key_Backtab: MoveColumn((m_channel + channels - 1) % channels, m_column); break;
	case Qt::Key_Home:
		if(!ctrl ? atStart : (alt || m_row > 0))
			MoveTo(m_order, m_pattern, 0);
		else
			MoveColumn(0, 0);
		if(ctrl && alt)
			MoveColumn(0, 0);
		break;
	case Qt::Key_End:
		if(!ctrl ? atEnd : (alt || m_row < lastRow))
			MoveTo(m_order, m_pattern, lastRow);
		else
			MoveColumn(channels - 1, lastColumn);
		if(ctrl && alt)
			MoveColumn(channels - 1, lastColumn);
		break;
	case Qt::Key_Minus:
	case Qt::Key_Plus:
	{
		if(ctrl)
			return event->ignore();
		// Соседний по номеру паттерн, играет он где-нибудь или нет.
		const int step = (event->key() == Qt::Key_Plus) ? 1 : -1, count = m_song.PatternCount();
		int pattern = m_pattern;
		do
		{
			pattern = (pattern + step + count) % count;
		} while(pattern != m_pattern && !m_song.Rows(pattern));
		const int order = m_song.FindOrder(pattern, m_order, step > 0);
		MoveTo((order >= 0) ? order : m_order, pattern, std::min(m_row, m_song.Rows(pattern) - 1));
		break;
	}
	default: event->ignore();
	}
}


void PatternView::mousePressEvent(QMouseEvent *event)
{
	const QPoint point = ToPixels(event->position());
	const int channel = ChannelAt(point.x());
	m_pressed = -1;
	if(event->button() != Qt::LeftButton || !m_song)
		return;
	if(point.y() < m_layout.header)
	{
		m_pressed = channel;
		return;
	}
	if(channel >= 0)
		MoveColumn(channel, m_painter.ColumnAt(channel, point.x() - ChannelLeft(channel), m_layout.scale));
	// На ходу строка под мышью уже другая: щелчок выбирает только канал.
	if(m_moving)
		return;
	PatternPainter::Row row;
	if(const int distance = (point.y() - m_layout.header) / m_layout.rowHeight - m_layout.barRow; RowAt(distance, row))
		MoveRows(distance);
}


void PatternView::mouseReleaseEvent(QMouseEvent *event)
{
	const QPoint point = ToPixels(event->position());
	const int channel = std::exchange(m_pressed, -1);
	if(event->button() != Qt::LeftButton || channel < 0 || point.y() >= m_layout.header || ChannelAt(point.x()) != channel)
		return;
	if(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
		Q_EMIT ToggleSolo(channel);
	else
		Q_EMIT ToggleMute(channel);
}


void PatternView::contextMenuEvent(QContextMenuEvent *event)
{
	if(event->reason() == QContextMenuEvent::Keyboard)
		Q_EMIT ChannelMenu(m_channel, viewport()->mapToGlobal(QPoint(static_cast<int>(ChannelLeft(m_channel) / m_layout.ratio), static_cast<int>(m_layout.header / m_layout.ratio))));
	else if(const int channel = ChannelAt(ToPixels(event->pos()).x()); channel >= 0)
		Q_EMIT ChannelMenu(channel, event->globalPos());
}


void PatternView::wheelEvent(QWheelEvent *event)
{
	const QPoint angle = event->angleDelta();
	// Тачпад шлёт дробные щелчки: копим до целого.
	const bool sideways = std::abs(angle.x()) > std::abs(angle.y()) || (event->modifiers() & Qt::ShiftModifier);
	m_wheel += (angle.x() && std::abs(angle.x()) > std::abs(angle.y())) ? angle.x() : angle.y();
	const int notches = m_wheel / QWheelEvent::DefaultDeltasPerStep;
	m_wheel %= QWheelEvent::DefaultDeltasPerStep;
	event->accept();
	if(!notches)
		return;
	if(event->modifiers() & Qt::ControlModifier)
		ZoomBy(notches);
	else if(sideways)
		horizontalScrollBar()->setValue(m_first - notches);
	else
		MoveRows(-notches * (m_moving ? 1 : 3));
}
