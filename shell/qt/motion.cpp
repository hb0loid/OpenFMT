/*
 * motion.cpp
 * ----------
 * Purpose: Scrolling and zooming that glide instead of jumping. Only the picture moves: the window already is where it is going.
 * Authors: OpenFMT
 */

#include "controls.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QPointer>
#include <QtCore/QTimer>

#include <algorithm>
#include <cmath>

namespace qs
{

namespace
{

// Где на экране точка нового содержимого
struct Place
{
	double scaleX = 1, scaleY = 1, x = 0, y = 0;

	Place Part(double left) const { return {1 + (scaleX - 1) * left, 1 + (scaleY - 1) * left, x * left, y * left}; }
	bool Scaled() const { return std::abs(scaleX - 1) > 1e-6 || std::abs(scaleY - 1) > 1e-6; }
};

struct Motion
{
	QPointer<QWidget> widget;
	QSize size;
	QRect area;
	Place from;
	QImage before;         // что было видно в area
	QImage now;            // элемент, который рисует Qt: пока он не изменился, второй раз рисовать его незачем
	QElapsedTimer clock;
	double left = 1;       // меняется раз в кадр, и куски одного кадра не расходятся
};

std::vector<Motion> motions;
bool smooth = true;
int input = 0;

// Быстрый старт и мягкая остановка: через 16 мс пройдена половина пути, последняя десятая — ещё около 70 мс
double Left(double ms) { return 0.72 * std::exp(-ms / 16.0) + 0.28 * std::exp(-ms / 45.0); }

Motion *Find(const QWidget *widget)
{
	const auto it = std::find_if(motions.begin(), motions.end(), [widget](const Motion &m) { return m.widget == widget; });
	return it != motions.end() ? &*it : nullptr;
}

void Tick();

QTimer &Clock()
{
	static QTimer *timer = []
	{
		auto *result = new QTimer(G().pump);
		result->setTimerType(Qt::PreciseTimer);
		result->setInterval(7);
		QObject::connect(result, &QTimer::timeout, &Tick);
		return result;
	}();
	return *timer;
}

void Tick()
{
	for(size_t i = 0; i < motions.size();)
	{
		Motion &m = motions[i];
		const bool alive = m.widget && m.widget->isVisible() && m.widget->size() == m.size;
		m.left = Left(static_cast<double>(m.clock.nsecsElapsed()) / 1e6);
		const double rest = std::max({std::abs(m.from.x + (m.from.scaleX - 1) * m.area.right()), std::abs(m.from.x), std::abs(m.from.y + (m.from.scaleY - 1) * m.area.bottom()), std::abs(m.from.y)}) * m.left;
		const QPointer<QWidget> widget = m.widget;
		const QRect area = m.area;
		if(alive && rest >= 0.5)
			i++;
		else
			motions.erase(motions.begin() + static_cast<std::ptrdiff_t>(i));
		if(widget)
			Repaint(widget, area);
	}
	if(motions.empty())
		Clock().stop();
}

void Draw(QPainter &p, const Motion &m, const QImage &now)
{
	const Place place = m.from.Part(m.left);
	p.save();
	p.setClipRect(m.area, Qt::IntersectClip);
	p.setRenderHint(QPainter::SmoothPixmapTransform, place.Scaled() || m.from.Scaled());
	const auto after = [&]
	{
		if(!place.Scaled())
			Blit(p, m.area.topLeft() + QPoint(qRound(place.x), qRound(place.y)), now, m.area);
		else
			p.drawImage(QRectF(m.area.x() * place.scaleX + place.x, m.area.y() * place.scaleY + place.y, m.area.width() * place.scaleX, m.area.height() * place.scaleY), now, QRectF(m.area));
	};
	const auto before = [&]
	{
		// Прежняя картинка едет вместе с новой
		const double scaleX = place.scaleX / m.from.scaleX, scaleY = place.scaleY / m.from.scaleY;
		const double x = place.x - m.from.x * scaleX, y = place.y - m.from.y * scaleY;
		if(!place.Scaled() && !m.from.Scaled())
			p.drawImage(m.area.topLeft() + QPoint(qRound(place.x) - qRound(m.from.x), qRound(place.y) - qRound(m.from.y)), m.before);
		else
			p.drawImage(QRectF(m.area.x() * scaleX + x, m.area.y() * scaleY + y, m.area.width() * scaleX, m.area.height() * scaleY), m.before, QRectF(m.before.rect()));
	};
	// Сверху та картинка, что сейчас сжата: растянутая под ней только закрывает края
	if(m.from.scaleX * m.from.scaleY > 1 + 1e-6)
	{
		after();
		before();
	} else
	{
		before();
		after();
	}
	p.restore();
}

}  // namespace

InputScope::InputScope() { input++; }
InputScope::~InputScope() { input--; }

bool IsMoving(const QWidget *widget) { return !MovingArea(widget).isEmpty(); }

QRect MovingArea(const QWidget *widget)
{
	const Motion *m = Find(widget);
	return m && m->size == widget->size() ? m->area : QRect();
}

const QImage &MovingPicture(Win &win, bool changed)
{
	static const QImage none;
	Motion *m = Find(win.area);
	if(!m)
		return none;
	if(changed || m->now.isNull())
	{
		const QImage image = PictureOf(win);  // владелец элемента рисует строки сам и мог всё остановить
		m = Find(win.area);
		if(!m)
			return none;
		m->now = image;
	}
	return m->now;
}

void ShowMoving(QPainter &p, const QWidget *widget, const QImage &now)
{
	if(const Motion *m = Find(widget))
		Draw(p, *m, now);
}

void StopMoving(const QWidget *widget)
{
	if(!Find(widget))
		return;
	const QRect area = Find(widget)->area;
	motions.erase(std::remove_if(motions.begin(), motions.end(), [widget](const Motion &m) { return m.widget == widget; }), motions.end());
	Repaint(const_cast<QWidget *>(widget), area);
}

QImage PictureOf(Win &win)
{
	if(win.canvas.Valid() || !win.control || !win.area)
		return win.canvas.Image();
	QImage image(win.area->size(), QImage::Format_RGB32);
	if(image.isNull())
		return image;
	QPainter p(&image);
	p.fillRect(image.rect(), Colors().field);
	p.setFont(win.control->Font());
	win.control->Paint(p);
	return image;
}

Glide::Glide(QWidget *target, const std::function<QImage()> &picture, const QRect &part, bool force)
{
	if(!smooth || (!input && !force) || !target || !target->isVisible())
		return;
	area = part & target->rect();
	if(area.isEmpty())
		return;
	before = picture();
	if(before.isNull())
		return;
	widget = target;
	if(const Motion *m = Find(target); m && m->size == target->size())
	{
		// Уже едет: дальше — с того, что видно сейчас
		QImage seen = before.copy(target->rect());
		QPainter p(&seen);
		Draw(p, *m, before);
		p.end();
		before = seen;
	}
	before = before.copy(area);
}

Glide::Glide(Win &win, const QRect &part) : Glide(win.painting ? nullptr : win.area, [&win] { return PictureOf(win); }, part, false) {}

// Точка p нового содержимого стояла в p * scale + shift
void Glide::Go(double scaleX, double scaleY, double x, double y)
{
	QWidget *target = std::exchange(widget, nullptr);
	if(!target || !(scaleX > 0) || !(scaleY > 0))
		return;
	Place from{scaleX, scaleY, x, y};
	if(const Motion *m = Find(target); m && m->size == target->size())
	{
		if(m->area == area)
		{
			const Place now = m->from.Part(m->left);
			from = {scaleX * now.scaleX, scaleY * now.scaleY, x * now.scaleX + now.x, y * now.scaleY + now.y};
		}
	}
	if(!from.Scaled())
	{
		// Дальше своего размера ехать незачем: в середине зияла бы дыра
		from.x = std::clamp<double>(from.x, -area.width(), area.width());
		from.y = std::clamp<double>(from.y, -area.height(), area.height());
		if(std::abs(from.x) < 1 && std::abs(from.y) < 1)
			return StopMoving(target);
	} else if(from.scaleX > 64 || from.scaleX < 1 / 64.0 || from.scaleY > 64 || from.scaleY < 1 / 64.0 || std::abs(from.x) > 1e6 || std::abs(from.y) > 1e6)
	{
		return StopMoving(target);
	}
	motions.erase(std::remove_if(motions.begin(), motions.end(), [target](const Motion &m) { return !m.widget || m.widget == target; }), motions.end());
	Motion motion;
	motion.widget = target;
	motion.size = target->size();
	motion.area = area;
	motion.from = from;
	motion.before = std::move(before);
	motion.clock.start();
	motions.push_back(std::move(motion));
	if(!Clock().isActive())
		Clock().start();
	Repaint(target, area);
}

void SetSmooth(bool on)
{
	smooth = on;
	if(!on)
		motions.clear();
}

}  // namespace qs

using namespace qs;

static std::unique_ptr<Glide> pending;
static HWND pendingWindow = nullptr;

void WINAPI QS_GlideFrom(HWND wnd, const RECT *rect)
{
	pending.reset();
	pendingWindow = wnd;
	if(Win *win = W(wnd); win && win->area)
		pending = std::make_unique<Glide>(*win, rect ? Q(*rect) : win->area->rect());
}

void WINAPI QS_GlideTo(HWND wnd, double scaleX, double scaleY, double x, double y)
{
	if(const auto glide = std::move(pending); glide && wnd == pendingWindow && W(wnd))
		glide->Go(scaleX, scaleY, x, y);
}

void WINAPI QS_SetSmooth(bool on) { SetSmooth(on); }
