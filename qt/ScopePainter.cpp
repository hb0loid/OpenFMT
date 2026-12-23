/*
 * ScopePainter.cpp
 * ----------------
 * Назначение: осциллограф одного канала: его рисуют и вкладка Scopes, и шапка паттерна.
 */

#include "ScopePainter.h"

#include <QPainter>
#include <cmath>

using OPENMPT_NAMESPACE::ChannelScopes;
using OPENMPT_NAMESPACE::ScopeStabilizer;


ScopePainter::ScopePainter(const Look &look)
	: m_look(look)
	, m_samples(ChannelScopes::ShownSpan + ChannelScopes::ShownSearch)
{
	Reset();
}


void ScopePainter::Reset()
{
	m_shown.fill({});
}


QColor ScopePainter::Mix(const QColor &a, const QColor &b, float weightB)
{
	const auto part = [weightB](int from, int to) { return from + static_cast<int>(std::lround(static_cast<float>(to - from) * weightB)); };
	return QColor(part(a.red(), b.red()), part(a.green(), b.green()), part(a.blue(), b.blue()));
}


// Цвет волны: слева синеет, справа желтеет, по центру свой.
static QColor Tint(const QColor &wave, float pan)
{
	return ScopePainter::Mix(wave, (pan < 0.0f) ? QColor(90, 170, 255) : QColor(255, 165, 80), std::min(std::fabs(pan), 1.0f));
}


void ScopePainter::Draw(QPainter &painter, const ChannelScopes &scopes, int channel, const QRect &cell, double heard, int lineWidth)
{
	constexpr auto Span = ChannelScopes::ShownSpan, Search = ChannelScopes::ShownSearch;
	const QColor &back = m_look.back, &wave = m_look.wave;
	painter.fillRect(cell, back);

	float peak = 0.0f, pan = 0.0f;
	const auto lane = static_cast<OPENMPT_NAMESPACE::CHANNELINDEX>(channel);
	const bool audible = channel < MaxChannels && scopes.Read(lane, m_samples.data(), Span + Search, heard, peak, pan) && peak > ChannelScopes::SilencePeak;
	Shown nothing;
	auto &[stabilizer, gain, shownPan, wasAudible] = (channel < MaxChannels) ? m_shown[static_cast<size_t>(channel)] : nothing;
	if(audible)
	{
		// Настоящий скачок панорамы виден сразу, дрожание сглаживается.
		if(!wasAudible || std::fabs(pan - shownPan) > 0.5f)
			shownPan = pan;
		else
			shownPan += (pan - shownPan) * 0.35f;
	}
	wasAudible = audible;
	// Усиление: быстро вниз на громком, медленно вверх на тихом.
	const float wanted = audible ? 0.45f / peak : gain;
	gain = std::clamp((wanted < gain) ? wanted : gain + (wanted - gain) * m_look.gainRise, 0.2f, 0.45f / ChannelScopes::SilencePeak);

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
		stabilizer.Reset();
		painter.fillRect(QRect(cell.left(), middle, cell.width(), lineWidth), m_look.quiet);
		return;
	}
	const double start = stabilizer.Find(m_samples.data(), Span, Search);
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
