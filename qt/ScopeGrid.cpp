/*
 * ScopeGrid.cpp
 * -------------
 * Назначение: осциллографы каналов, как на вкладке Scopes трекера.
 *
 * Данные, удержание волны на месте, раскладка и цвета — те же, что в
 * mptrack/ChannelScopeGrid.cpp; здесь только рисование средствами Qt.
 */

#include "ScopeGrid.h"
#include "Player.h"
#include "Theme.h"

#include <QElapsedTimer>
#include <QPainter>
#include <cmath>

using OPENMPT_NAMESPACE::ChannelScopes;
using OPENMPT_NAMESPACE::ScopeStabilizer;


static QColor Mix(const QColor &a, const QColor &b, float weightB)
{
	const auto part = [weightB](int from, int to) { return from + static_cast<int>(std::lround(static_cast<float>(to - from) * weightB)); };
	return QColor(part(a.red(), b.red()), part(a.green(), b.green()), part(a.blue(), b.blue()));
}


// Цвет волны: слева синеет, справа желтеет, по центру свой.
static QColor Tint(const QColor &wave, float pan)
{
	return Mix(wave, (pan < 0.0f) ? QColor(90, 170, 255) : QColor(255, 165, 80), std::min(std::fabs(pan), 1.0f));
}


ScopeGrid::ScopeGrid(const Player &player, QWidget *parent)
	: QWidget(parent)
	, m_player(player)
	, m_samples(ChannelScopes::ShownSpan + ChannelScopes::ShownSearch)
{
	setAttribute(Qt::WA_OpaquePaintEvent);
	setMinimumSize(320, 160);
}


void ScopeGrid::SetChannels(std::vector<QString> labels)
{
	m_labels = std::move(labels);
	if(m_labels.size() > MaxChannels)
		m_labels.resize(MaxChannels);
	for(auto &stabilizer : m_stabilizers)
		stabilizer.Reset();
	m_gain.fill(1.0f);
	m_audible.reset();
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


void ScopeGrid::DrawChannel(QPainter &painter, int channel, const QRect &cell, double heard, int lineWidth)
{
	constexpr auto Span = ChannelScopes::ShownSpan, Search = ChannelScopes::ShownSearch;
	const QColor back(Theme::ScopeBack), wave(Theme::ScopeWave);
	painter.fillRect(cell, back);

	float peak = 0.0f, pan = 0.0f;
	const auto lane = static_cast<OPENMPT_NAMESPACE::CHANNELINDEX>(channel);
	const bool audible = m_player.Scopes().Read(lane, m_samples.data(), Span + Search, heard, peak, pan) && peak > ChannelScopes::SilencePeak;
	float &shownPan = m_pan[channel], &gain = m_gain[channel];
	if(audible)
	{
		// Настоящий скачок панорамы виден сразу, дрожание сглаживается.
		if(!m_audible[channel] || std::fabs(pan - shownPan) > 0.5f)
			shownPan = pan;
		else
			shownPan += (pan - shownPan) * 0.35f;
	}
	m_audible[channel] = audible;
	// Усиление: быстро вниз на громком, медленно вверх на тихом.
	const float wanted = audible ? 0.45f / peak : gain;
	gain = std::clamp((wanted < gain) ? wanted : gain + (wanted - gain) * 0.05f, 0.2f, 0.45f / ChannelScopes::SilencePeak);

	// Полоска панорамы внизу окошка.
	QRect area = cell;
	const int thickness = 3 * lineWidth;
	if(cell.height() >= 6 * thickness && cell.width() >= 8 * thickness)
	{
		const QRect track(cell.left() + thickness, cell.bottom() + 1 - thickness - lineWidth, cell.width() - 2 * thickness, thickness);
		painter.fillRect(track, Mix(back, Qt::white, 0.16f));
		const int center = track.left() + track.width() / 2;
		if(audible)
		{
			const int end = center + static_cast<int>(std::lround(std::clamp(shownPan, -1.0f, 1.0f) * static_cast<float>(track.width()) * 0.5f));
			if(end != center)
				painter.fillRect(QRect(std::min(center, end), track.top(), std::abs(end - center), thickness) & track, Tint(wave, shownPan));
		}
		painter.fillRect(QRect(center, track.top() - lineWidth, lineWidth, cell.bottom() + 1 - track.top() + lineWidth), Mix(back, Qt::white, audible ? 0.85f : 0.4f));
		area.setBottom(track.top() - lineWidth - 1);
	}

	const int middle = area.top() + area.height() / 2;
	if(!audible)
	{
		m_stabilizers[channel].Reset();
		painter.fillRect(QRect(cell.left(), middle, cell.width(), lineWidth), Mix(back, wave, 3.0f / 8.0f));
		return;
	}
	const double start = m_stabilizers[channel].Find(m_samples.data(), Span, Search);
	const float height = gain * static_cast<float>(area.height()) * 0.5f;
	const auto place = [&](float value) { return std::clamp(middle - static_cast<int>(value * height), area.top(), area.bottom()); };
	// Через верх и низ каждого столбца: одна точка на столбец у высокой ноты
	// попадала бы то на гребень, то на впадину, и волна мерцала бы.
	m_points.clear();
	ScopeStabilizer::ForEachColumn(m_samples.data(), Span + Search, start, Span, area.width(), [&](int x, float low, float high)
	{
		const int top = place(high), bottom = place(low);
		const bool downwards = (x & 1) != 0;
		m_points.emplace_back(area.left() + x, downwards ? top : bottom);
		if(top != bottom)
			m_points.emplace_back(area.left() + x, downwards ? bottom : top);
	});
	painter.setPen(QPen(Tint(wave, shownPan), lineWidth));
	painter.drawPolyline(m_points.data(), static_cast<int>(m_points.size()));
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
	painter.fillRect(QRect(QPoint(0, 0), client), Mix(QColor(Theme::ScopeBack), Qt::black, 3.0f / 8.0f));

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
		DrawChannel(painter, channel, cell, heard, lineWidth);
		painter.setPen(QColor(Theme::ScopeLabel));
		const int inset = static_cast<int>(std::lround(4 * ratio));
		painter.drawText(QRect(cell.left() + inset, cell.top() + inset / 2, cell.width() - 2 * inset, labelHeight), Qt::AlignLeft | Qt::TextSingleLine, m_labels[channel]);
	}
	m_frames++;
	m_paintSeconds += static_cast<double>(timer.nsecsElapsed()) * 1e-9;
}
