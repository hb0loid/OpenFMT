/*
 * ScopeCtrl.h
 * -----------
 * Purpose: Oscilloscope showing the shape of the sound that is playing
 * Notes  : Sits in the unused right-hand part of the Patterns and Samples
 *          control bars, so the waveform is visible while the chip editors are
 *          being tweaked.
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "ScopeBuffer.h"
#include "ScopeStabilizer.h"

OPENMPT_NAMESPACE_BEGIN

class ScopeCtrl : public CWnd
{
public:
	// Сколько отсчётов видно разом: не меньше двух на столбец пикселей, иначе
	// соседние столбцы берут один и тот же отсчёт и линия рассыпается в точки.
	static constexpr uint32 MinSpan = 1024, MaxSpan = 8192;

	bool Create(CWnd *parent, UINT id);
	// Следующий кадр всем видимым осциллографам. Свой таймер им не нужен: кадры
	// идут от главного окна вместе с прокруткой паттерна, в такт монитору.
	static void DrawFrames();
	// Панель вкладки говорит, где осциллографу стоять и есть ли для него место;
	// показаться он решает сам, с оглядкой на переключатель в меню.
	void Place(const CRect &rect, bool fits);
	// Переключатель в меню один, а панелей несколько, поэтому каждая живая
	// копия перекладывается сама: лезть за раскладкой в чужой диалог нельзя,
	// она там не для посторонних.
	static void RefreshAll();
	~ScopeCtrl();

protected:
	const ScopeBuffer *m_buffer = nullptr;
	// Усиление подбирается само: одна нота чипа тише полной шкалы в десятки раз
	// и без этого была бы неразличимой чертой посреди экрана.
	float m_gain = 1.0f;
	float m_peak = 0.0f;
	CRect m_place;
	bool m_fits = false;
	void Apply();
	// Холст и буфер отсчётов живут между кадрами: при шестидесяти кадрах в
	// секунду заводить их заново значит занимать процессор впустую.
	CDC m_offScreenDC;
	CBitmap m_offScreenBitmap;
	CSize m_offScreenSize;
	std::vector<float> m_samples;
	std::vector<CPoint> m_points;

	// Выбирает начало картинки так, чтобы волна стояла на месте, а не ездила.
	ScopeStabilizer m_stabilizer;
	bool m_haveFrame = false;
	// Сколько отсчётов показывать: либо по заданному окну в миллисекундах,
	// либо по ширине окна, как было до появления настроек.
	uint32 Span(int width) const;
	afx_msg void OnDestroy();
	afx_msg void OnPaint();
	afx_msg void OnRButtonUp(UINT flags, CPoint point);
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
