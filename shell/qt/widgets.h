/*
 * widgets.h
 * ---------
 * Purpose: Qt widgets that windows of the layer consist of.
 * Authors: OpenFMT
 */

#pragma once

#include "qs.h"

namespace qs
{

// Действие самого Qt для события, которое сейчас обрабатывает окно: его вызывает
// обработчик элемента по умолчанию, если программа не забрала сообщение себе.
struct NativeCall
{
	Win *win;
	QEvent *event;
	std::function<bool(QEvent *)> base;
	MSG msg{};
	bool used = false;
	NativeCall *outer = nullptr;
};
extern NativeCall *currentCall;
bool RunNative(Win &win, UINT message);  // true: действие Qt выполнено

// Все события виджетов сходятся сюда
bool HandleEvent(Win *win, QWidget *widget, QEvent *event, const std::function<bool(QEvent *)> &base);

class Area : public QWidget
{
public:
	Area(Win &win, QWidget *parent);

protected:
	bool event(QEvent *event) override;
	void paintEvent(QPaintEvent *event) override;

private:
	HWND m_wnd;
};

class Outer : public QWidget
{
public:
	Outer(Win &win, QWidget *parent, Qt::WindowFlags flags);

protected:
	bool event(QEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	void closeEvent(QCloseEvent *event) override;

private:
	HWND m_wnd;
};

// Полоса прокрутки: и часть окна, и отдельный элемент
class ScrollBar : public QWidget
{
public:
	ScrollBar(Win &win, int bar, QWidget *parent);

	static void Paint(QPainter &p, const QRect &rect, const ScrollState &state, bool vertical, int hot, int pressed);
	static QRect Thumb(const QRect &rect, const ScrollState &state, bool vertical);
	static int Part(const QRect &rect, const ScrollState &state, bool vertical, QPoint point);

protected:
	bool event(QEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	void timerEvent(QTimerEvent *event) override;

private:
	void Press(QPoint point);
	void Drag(QPoint point);
	void Release();
	void Fire(int code);

	HWND m_wnd;
	int m_bar;
	int m_hot = 0, m_pressed = 0, m_grab = 0;
	QPoint m_last;
	QBasicTimer m_repeat;
	bool m_repeating = false;
};

}  // namespace qs
