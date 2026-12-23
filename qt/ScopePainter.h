/*
 * ScopePainter.h
 * --------------
 * Назначение: осциллограф одного канала: его рисуют и вкладка Scopes, и шапка паттерна.
 *
 * Данные, удержание волны на месте и цвета панорамы — те же, что в
 * mptrack/ChannelScopeGrid.cpp; здесь только рисование средствами Qt.
 */

#pragma once

#include "../common/stdafx.h"
#include "../mptrack/ScopeStabilizer.h"
#include "../soundlib/ChannelScopes.h"

#include <QColor>
#include <QPoint>
#include <QRect>
#include <array>
#include <vector>

class QPainter;

class ScopePainter
{
public:
	// У каналов дальше этого осциллографа нет: вместо волны рисуется тишина.
	static constexpr int MaxChannels = OPENMPT_NAMESPACE::ChannelScopes::Channels;

	struct Look
	{
		QColor back, wave, quiet;
		float gainRise;  // Как быстро усиление растёт на тихом
	};

	explicit ScopePainter(const Look &look);
	void Reset();
	void Draw(QPainter &painter, const OPENMPT_NAMESPACE::ChannelScopes &scopes, int channel, const QRect &cell, double heard, int lineWidth);

	static QColor Mix(const QColor &a, const QColor &b, float weightB);

private:
	// Как канал показан сейчас.
	struct Shown
	{
		OPENMPT_NAMESPACE::ScopeStabilizer stabilizer;
		float gain = 1.0f, pan = 0.0f;
		bool audible = false;
	};

	Look m_look;
	std::vector<float> m_samples;
	std::vector<QPoint> m_points;
	std::array<Shown, MaxChannels> m_shown;
};
