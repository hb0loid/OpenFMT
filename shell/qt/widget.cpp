/*
 * widget.cpp
 * ----------
 * Purpose: From Qt events to window messages: input, painting, canvases for GDI.
 * Authors: OpenFMT
 */

#include "qs.h"
#include "draw.h"
#include "objects.h"
#include "theme.h"
#include "widgets.h"
#include "controls.h"

#include <QtGui/QInputMethodEvent>
#include <QtGui/QKeyEvent>
#include <QtGui/QPaintEngine>
#include <QtGui/QWindow>
#include <QtCore/QScopeGuard>
#include <QtGui/QWheelEvent>

#include <algorithm>
#include <optional>

namespace qs
{

NativeCall *currentCall = nullptr;

bool RunNative(Win &win, UINT message)
{
	for(NativeCall *call = currentCall; call; call = call->outer)
	{
		if(call->win == &win && call->msg.message == message && !call->used)
		{
			call->used = true;
			return call->base ? call->base(call->event) : false;
		}
	}
	return false;
}

/////////////////////////////////////////////////////////////////////////////
// Canvas

constexpr qsizetype LargePicture = 1 << 20;

// Окно, почти целиком закрытое другими (главное окно под панелями, песня под соседней), картинку не держит.
// Откроется — программа нарисует его снова.
static void FreeCovered(Win &win)
{
	if(win.area && win.canvas.Valid() && !win.canvas.Lent() && !win.painting && win.canvas.Image().sizeInBytes() >= LargePicture)
	{
		qint64 open = 0;
		for(const QRect &rect : win.area->visibleRegion())
			open += static_cast<qint64>(rect.width()) * rect.height();
		if(open * 8 < static_cast<qint64>(win.client.width()) * win.client.height())
			win.canvas.Free();
	}
	for(Win *child : win.children)
		FreeCovered(*child);
}

static void FreeCoveredLater()
{
	static bool asked = false;
	if(std::exchange(asked, true))
		return;
	QTimer::singleShot(3000, G().pump, []
	{
		asked = false;
		for(Win *top : G().tops)
			FreeCovered(*top);
	});
}

bool Canvas::Fit(QSize size)
{
	size = size.expandedTo(QSize(1, 1));
	if(m_draw && size == m_size)
		return true;
	// Запас, чтобы окно, которое тянут за край, не пересоздавало картинку на каждый пиксель
	const QSize have = m_image.size();
	if(!m_draw || size.width() > have.width() || size.height() > have.height() || have.width() - size.width() >= 512 || have.height() - size.height() >= 512)
	{
		const QSize wanted = m_draw ? QSize((size.width() + 127) & ~127, (size.height() + 127) & ~127) : size;
		QImage image(wanted, QImage::Format_RGB32);
		if(image.isNull())
			return m_draw != nullptr;
		image.fill(Qt::black);
		if(m_draw)
			m_draw->Stop();
		else
			m_draw = std::make_unique<DrawContext>();   // контекст остаётся тем же, им может пользоваться программа
		for(int y = 0; y < std::min(m_size.height(), wanted.height()); y++)
			std::memcpy(image.scanLine(y), m_image.constScanLine(y), std::min(m_size.width(), wanted.width()) * sizeof(quint32));
		m_image = std::move(image);
		if(m_image.sizeInBytes() >= LargePicture)
			FreeCoveredLater();
	}
	m_size = size;
	m_whole = true;
	m_draw->SetPicture(m_image.bits(), m_image.bytesPerLine(), m_size);
	return true;
}

void Canvas::Watch()
{
	if(!m_tiles)
		m_tiles = std::make_unique<Tiles>();
	m_tiles->Reset(m_image.size());
	m_whole = false;
	m_draw->tiles = m_tiles.get();
}

QRegion Canvas::Changed()
{
	const QRect all(QPoint(), m_size);
	if(!m_draw || !std::exchange(m_draw->tiles, nullptr) || m_whole)
		return all;
	return m_tiles->Changed() & all;
}

Canvas::Canvas() = default;
Canvas::~Canvas() { Free(); }
HDC Canvas::Handle() const { return m_draw ? m_draw->handle : nullptr; }

HDC Canvas::Begin()
{
	if(!m_draw)
		return nullptr;
	// Вложенный контекст начинает с чистого листа, как новый
	m_draw->saved.push_back(m_draw->s);
	m_saved.push_back(m_draw->saved.size());
	m_draw->Reset();
	return m_draw->handle;
}

QRect Canvas::End()
{
	if(m_saved.empty())
		return {};
	const size_t index = m_saved.back() - 1;
	m_saved.pop_back();
	m_draw->s = m_draw->saved[index];
	m_draw->saved.resize(index);
	m_draw->ClipChanged();
	if(m_saved.empty())
		m_draw->Stop();
	return std::exchange(m_draw->m_drawn, QRect()) & QRect(QPoint(), m_size);
}

void Canvas::Free()
{
	m_draw.reset();
	m_image = QImage();
	m_size = QSize();
	m_saved.clear();
}

ScratchDC::ScratchDC(QSize size) : image(size.expandedTo(QSize(1, 1)), QImage::Format_RGB32), m_draw(std::make_unique<DrawContext>())
{
	image.fill(Qt::black);
	m_draw->SetPicture(image.bits(), image.bytesPerLine(), image.size());
	dc = m_draw->handle;
}

ScratchDC::~ScratchDC() = default;

// Программа сама пишет точки с нулём в байте прозрачности, а Qt по нему решает, как сглаживать текст поверх
void Blit(QPainter &p, QPoint at, const QImage &image, const QRect &part)
{
	const QRect place = part & image.rect();
	if(place.isEmpty())
		return;
	for(int y = place.top(); y <= place.bottom(); y++)
	{
		auto *line = reinterpret_cast<quint32 *>(const_cast<uchar *>(image.constScanLine(y)));
		for(int x = place.left(); x <= place.right(); x++)
			line[x] |= 0xFF000000u;
	}
	p.drawImage(at + place.topLeft() - part.topLeft(), image, place);
}

// Полотно окна на экран. Область даёт paintEvent, она уже обрезана по соседям, поэтому точки копируются прямо в картинку окна.
static void ShowCanvas(QPainter &p, const QImage &image, const QRegion &region)
{
	QPaintEngine *engine = p.paintEngine();
	QPaintDevice *device = engine && engine->type() == QPaintEngine::Raster ? engine->paintDevice() : nullptr;
	const QTransform &matrix = p.deviceTransform();
	const QImage *target = device && device->devType() == QInternal::Image && matrix.type() <= QTransform::TxTranslate ? static_cast<const QImage *>(device) : nullptr;
	if(target && target->format() != QImage::Format_RGB32 && target->format() != QImage::Format_ARGB32_Premultiplied)
		target = nullptr;
	const QPoint shift(qRound(matrix.dx()), qRound(matrix.dy()));
	for(const QRect &rect : region)
	{
		if(!target)
		{
			Blit(p, rect.topLeft(), image, rect);
			continue;
		}
		const QRect to = (rect & image.rect()).translated(shift) & target->rect();
		const int width = to.width();
		for(int y = to.top(); y <= to.bottom(); y++)
		{
			const quint32 *from = reinterpret_cast<const quint32 *>(image.constScanLine(y - shift.y())) + (to.left() - shift.x());
			quint32 *line = reinterpret_cast<quint32 *>(const_cast<uchar *>(target->constScanLine(y))) + to.left();
			for(int x = 0; x < width; x++)
				line[x] = from[x] | 0xFF000000u;
		}
	}
}

HDC MeasureDC()
{
	static thread_local DrawContext context;
	return context.handle;
}

/////////////////////////////////////////////////////////////////////////////
// Widgets

Area::Area(Win &win, QWidget *parent) : QWidget(parent), m_wnd(win.hwnd)
{
	setMouseTracking(true);
	setFocusPolicy(Qt::NoFocus);
	setAttribute(Qt::WA_InputMethodEnabled);
	if(!win.control)
		setAttribute(Qt::WA_OpaquePaintEvent);
	else if(win.control->MouseTransparent())
		setAttribute(Qt::WA_TransparentForMouseEvents);
}

bool Area::event(QEvent *event)
{
	return HandleEvent(W(m_wnd), this, event, [this](QEvent *e) { return QWidget::event(e); });
}

Outer::Outer(Win &win, QWidget *parent, Qt::WindowFlags flags) : QWidget(parent, flags), m_wnd(win.hwnd)
{
	setMouseTracking(true);
	setFocusPolicy(Qt::NoFocus);
	if(win.control && win.control->MouseTransparent())
		setAttribute(Qt::WA_TransparentForMouseEvents);
}

bool Outer::event(QEvent *event)
{
	return HandleEvent(W(m_wnd), this, event, [this](QEvent *e) { return QWidget::event(e); });
}

void Outer::closeEvent(QCloseEvent *event)
{
	// Закрывать или нет, решает программа
	event->ignore();
	if(Win *win = W(m_wnd); win && !win->destroying)
	{
		MSG msg{m_wnd, WM_SYSCOMMAND, SC_CLOSE, 0};
		if(win->Enabled())
			QS_PostMessage(msg.hwnd, msg.message, msg.wParam, msg.lParam);
	}
}

QWidget *MakeOuter(Win &win, QWidget *parent, Qt::WindowFlags flags)
{
	auto *outer = new Outer(win, parent, flags);
	outer->setProperty("qsWin", static_cast<qulonglong>(reinterpret_cast<UINT_PTR>(win.hwnd)));
	ForgetFace(outer);
	if(!win.Child())
		outer->setAttribute(Qt::WA_OpaquePaintEvent);
	return outer;
}

QWidget *MakeArea(Win &win, QWidget *parent)
{
	QWidget *area = win.control ? win.control->MakeArea(parent) : nullptr;
	if(!area)
		area = new Area(win, parent);
	area->setProperty("qsWin", static_cast<qulonglong>(reinterpret_cast<UINT_PTR>(win.hwnd)));
	ForgetFace(area);
	return area;
}

/////////////////////////////////////////////////////////////////////////////
// Painting

static void MustShow(QWidget *widget, const QRegion &region);

void Area::paintEvent(QPaintEvent *event)
{
	Win *win = W(m_wnd);
	if(!win || win->painting)
		return;
	const QRegion exposed = event->region();
	win->painting = true;
	const Depth depth;
	// Элемент, который программа в прошлый раз нарисовала сама, просят рисовать, только когда он изменился: картинка у него есть
	if(win->control && !(win->begun && win->update.isEmpty() && win->canvas.Valid()))
	{
		// Элемент рисует Qt; если программа перехватила WM_PAINT, у него появится своё полотно
		QPainter p(this);
		if(IsMoving(this) && !win->canvas.Valid())
		{
			const QImage picture = MovingPicture(*win, !win->update.isEmpty());
			win->update = {};
			if(!picture.isNull())
			{
				p.setClipRegion(QRegion(rect()) - MovingArea(this));
				p.drawImage(0, 0, picture);
				p.setClipping(false);
				ShowMoving(p, this, picture);
				win->painting = false;
				return;
			}
		}
		win->painter = &p;
		win->update = {};
		win->begun = false;
		Send(win, WM_PAINT);
		if(!W(m_wnd))
			return;
		win->painter = nullptr;
		if(win->canvas.Valid())
			ShowCanvas(p, win->canvas.Image(), exposed);
		if(IsMoving(this))
			ShowMoving(p, this, PictureOf(*win));
		win->painting = false;
		return;
	}
	if(!win->canvas.Valid())
	{
		win->update = QRect(QPoint(), win->client.size());
		win->erase = true;
	}
	if(!win->update.isEmpty() && !win->ready)
	{
		win->begun = false;
		const QRegion asked = win->update;
		Send(win, WM_PAINT);
		if(!W(m_wnd))
			return;
		MustShow(this, asked - exposed);
		// BeginPaint забрал старую область; что появилось после него, попросили во время рисования — это уже следующий раз
		if(!win->begun)
			win->update = {};
	}
	QPainter p(this);
	if(win->canvas.Valid())
	{
		ShowCanvas(p, win->canvas.Image(), exposed - MovingArea(this));
		if(IsMoving(this))
			ShowMoving(p, this, win->canvas.Image());
	} else
	{
		p.fillRect(event->rect(), SysColor(COLOR_BTNFACE));
	}
	win->painting = false;
}

void Outer::paintEvent(QPaintEvent *event)
{
	Win *win = W(m_wnd);
	if(!win || win->painting)
		return;
	const Depth depth;
	QPainter p(this);
	if(!win->Child())
	{
		// Рамку окна с заголовком рисует система, здесь — только полоса под меню
		const Palette &c = Colors();
		p.fillRect(event->rect(), win->client.x() > 0 ? c.face : c.menu);
		if(win->client.x() > 0)
		{
			p.setPen(c.border);
			p.drawRect(rect().adjusted(0, 0, -1, -1));
		}
		return;
	}
	win->painting = true;
	win->painter = &p;
	Send(win, WM_NCPAINT, 1, 0);
	if(!W(m_wnd))
		return;
	win->painter = nullptr;
	if(win->frameCanvas.Valid())
	{
		QRegion frame(rect());
		frame -= win->client;
		ShowCanvas(p, win->frameCanvas.Image(), frame & event->region());
	}
	win->painting = false;
}

// Qt выводит на экран один прямоугольник вокруг всего, что изменилось: индикатор вверху и строка состояния внизу
// стоили бы целого окна на каждый кадр. Поэтому, как и в Windows, далёкие друг от друга окна рисуются порознь.
namespace
{

struct Waiting
{
	QPointer<QWidget> widget;
	QRegion region;
	QRegion forced;   // часть region, которой на экране ещё нет, хотя на полотне она уже есть
};
std::vector<Waiting> waiting;
bool passPosted = false;
constexpr auto PaintPass = static_cast<QEvent::Type>(QEvent::User + 2);
constexpr int MaxParts = 16;  // из скольких кусков область ещё стоит разбирать

qint64 AreaOf(const QRect &rect) { return static_cast<qint64>(rect.width()) * rect.height(); }

// Окно, которое рисует программа, рисуется на полотно ещё до вывода: в region остаётся только то, что изменилось
bool Prepare(QWidget *widget, QRegion &region, const QRegion &forced)
{
	Win *win = W(reinterpret_cast<HWND>(static_cast<UINT_PTR>(widget->property("qsWin").toULongLong())));
	if(!win || win->area != widget || win->control || win->painting || win->update.isEmpty() || !win->canvas.Valid() || win->canvas.Lent())
		return false;
	const QWindow *window = widget->window()->windowHandle();
	if(!window || !window->isExposed() || widget->visibleRegion().isEmpty())
		return false;
	const HWND wnd = win->hwnd;
	const QRegion asked = win->update;
	const Depth depth;
	win->painting = true;
	win->begun = false;
	win->canvas.Watch();
	Send(win, WM_PAINT);
	win = W(wnd);
	if(!win)
	{
		region = {};
		return false;
	}
	const QRegion changed = win->canvas.Changed();
	win->painting = false;
	if(!win->begun)
		win->update = {};
	region = (region - asked) | forced | changed;
	return win->ready = true;
}

// Мало прямоугольников вместо многих клеток; лишние точки по краям дешевле, чем лишние куски
std::vector<QRect> Pieces(const QRegion &region)
{
	std::vector<QRect> parts;
	for(qint64 slack = 6000;; slack *= 4)
	{
		const std::vector<QRect> from = parts.empty() ? std::vector<QRect>(region.begin(), region.end()) : std::exchange(parts, {});
		for(QRect part : from)
		{
			for(size_t i = parts.size(); i-- > 0;)
			{
				const QRect both = parts[i] | part;
				if(AreaOf(both) > AreaOf(parts[i]) + AreaOf(part) + slack)
					continue;
				part = both;
				parts.erase(parts.begin() + i);
				i = parts.size();
			}
			parts.push_back(part);
		}
		if(parts.size() <= MaxParts)
			return parts;
	}
}

void ShowAll(std::vector<Waiting> list)
{
	std::vector<HWND> ready;
	for(Waiting &item : list)
	{
		if(item.widget && item.widget->isVisible() && Prepare(item.widget, item.region, item.forced))
			ready.push_back(reinterpret_cast<HWND>(static_cast<UINT_PTR>(item.widget->property("qsWin").toULongLong())));
	}
	const auto finish = qScopeGuard([&ready]
	{
		for(const HWND wnd : ready)
		{
			if(Win *win = W(wnd))
				win->ready = false;
		}
	});
	struct Group
	{
		QWidget *window;
		QRect bounds;
		qint64 area;
		std::vector<Waiting> items;
	};
#ifdef Q_OS_WIN
	constexpr qint64 Slack = 60000;  // столько лишних точек стоят не дороже отдельного вывода
#else
	constexpr qint64 Slack = qint64(1) << 40;  // в X11 Qt выводит каждый прямоугольник сам, зато перед каждым repaint ждёт сервер
#endif
	std::vector<Group> groups;
	const auto add = [&groups](const Waiting &item, QWidget *window, const QRect &bounds)
	{
		Group group{window, bounds, AreaOf(bounds), {item}};
		for(size_t k = 0; k < groups.size();)
		{
			Group &other = groups[k];
			const QRect both = other.bounds | group.bounds;
			if(other.window != window || AreaOf(both) > other.area + group.area + Slack)
			{
				k++;
				continue;
			}
			group.items.insert(group.items.begin(), other.items.begin(), other.items.end());
			group.area = std::min(AreaOf(both), other.area + group.area);
			group.bounds = both;
			groups.erase(groups.begin() + k);
			k = 0;
		}
		groups.push_back(std::move(group));
	};
	for(const Waiting &item : list)
	{
		if(!item.widget || !item.widget->isVisible())
			continue;
		QWidget *window = item.widget->window();
		const QPoint origin = item.widget->mapTo(window, QPoint());
		for(const QRect &part : Pieces(item.region))
			add({item.widget, part, {}}, window, part.translated(origin));
	}
	for(Group &group : groups)
	{
		for(size_t i = 0; i < group.items.size(); i++)
		{
			Waiting &item = group.items[i];
			for(size_t k = group.items.size(); --k > i;)
			{
				if(group.items[k].widget != item.widget)
					continue;
				item.region += group.items[k].region;
				group.items.erase(group.items.begin() + k);
			}
			if(!item.widget)
				continue;
			if(i + 1 == group.items.size())
				item.widget->repaint(item.region);
			else
				item.widget->update(item.region);
		}
	}
}

}  // namespace

void PaintNow() { ShowAll(std::exchange(waiting, {})); }

namespace
{

class PaintPump : public QObject
{
protected:
	void customEvent(QEvent *event) override
	{
		if(event->type() != PaintPass)
			return;
		passPosted = false;
		PaintNow();
	}
};

// Нарисованное заодно с соседями второй раз не нужно
void Painted(QWidget *widget, const QRegion &region)
{
	for(size_t i = 0; i < waiting.size(); i++)
	{
		if(waiting[i].widget != widget)
			continue;
		waiting[i].region -= region;
		waiting[i].forced -= region;
		if(waiting[i].region.isEmpty())
			waiting.erase(waiting.begin() + i);
		return;
	}
}

}  // namespace

static void MustShow(QWidget *widget, const QRegion &region)
{
	for(Waiting &item : waiting)
	{
		if(item.widget == widget)
			item.forced += region & item.region;
	}
}

static void Repaint(QWidget *widget, const QRegion &region, bool forced)
{
	// Спрятанное при показе рисуется целиком
	if(!widget || !widget->isVisible())
		return;
	const QRegion part = region & widget->rect();
	if(part.isEmpty())
		return;
	const auto entry = std::find_if(waiting.begin(), waiting.end(), [widget](const Waiting &other) { return other.widget == widget; });
	if(entry != waiting.end())
	{
		entry->region += part;
		if(forced)
			entry->forced += part;
	} else
	{
		waiting.push_back({widget, part, forced ? part : QRegion()});
	}
	if(passPosted)
		return;
	passPosted = true;
	static PaintPump *pump = new PaintPump;
	QCoreApplication::postEvent(pump, new QEvent(PaintPass), Qt::LowEventPriority);
}

void Repaint(QWidget *widget, const QRegion &region) { Repaint(widget, region, true); }

void Invalidate(Win &win, const QRegion &region, bool erase)
{
	if(!win.area)
		return;
	const QRegion part = region & QRect(QPoint(), win.client.size());
	if(part.isEmpty() || !win.redraw)
		return;
	win.update += part;
	if(erase)
		win.erase = true;
	Repaint(win.area, part, false);
}

// UpdateWindow: только это окно и сразу
static void ShowWindowNow(Win &win)
{
	const QRegion region = win.update;
	for(size_t i = 0; i < waiting.size(); i++)
	{
		if(waiting[i].widget != win.area)
			continue;
		waiting[i].region -= region - waiting[i].forced;
		if(waiting[i].region.isEmpty())
			waiting.erase(waiting.begin() + i);
		break;
	}
	ShowAll({{win.area, region, {}}});
}

void InvalidateAll(Win &win, bool erase, bool deep)
{
	Invalidate(win, QRect(QPoint(), win.client.size()), erase);
	if(win.outer && win.outer != win.area)
		Repaint(win.outer, win.outer->rect());
	if(!deep)
		return;
	for(Win *child : win.children)
	{
		if(child->Visible())
			InvalidateAll(*child, erase, true);
	}
}

void ForgetPictures(Win &win)
{
	for(Canvas *canvas : {&win.canvas, &win.frameCanvas})
	{
		if(!canvas->Lent())
			canvas->Free();
	}
	for(Win *child : win.children)
		ForgetPictures(*child);
}

void RefreshFrame(Win &win)
{
	if(win.outer && win.outer != win.area)
		Repaint(win.outer, win.outer->rect());
	for(const ScrollState &state : win.scroll)
	{
		if(state.bar)
			Repaint(state.bar, state.bar->rect());
	}
}

namespace
{

// Выданные контексты: чьи они и как их возвращать
struct Lent
{
	HWND wnd;
	HDC dc;
	bool frame, paint, measure;
	int saved;
	QRegion region;   // что перерисовывается, если это WM_PAINT
};
std::vector<Lent> lent;

}  // namespace

}  // namespace qs

using namespace qs;

HDC WINAPI QS_GetDC(HWND wnd)
{
	Win *win = W(wnd);
	if(!win && wnd)
		return IsFake(wnd) ? nullptr : ::GetDC(wnd);
	if(!win || (!win->canvas.Valid() && (win->control || !win->Shown())))
	{
		// На экране, на элементах, которые рисует Qt, и в спрятанных окнах программа только измеряет текст
		static DrawContext *measure = new DrawContext;
		const HDC dc = measure->handle;
		lent.push_back({wnd, dc, false, false, true, QS_SaveDC(dc)});
		measure->Reset();
		return dc;
	}
	const bool fresh = !win->canvas.Valid();
	win->canvas.Fit(win->client.size());
	const HDC dc = win->canvas.Begin();
	lent.push_back({wnd, dc, false, false, false, 0});
	if(fresh)
		Invalidate(*win, QRect(QPoint(), win->client.size()), true);  // на картинке пока только то, что программа сейчас нарисует
	return dc;
}

HDC WINAPI QS_GetWindowDC(HWND wnd)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? nullptr : ::GetWindowDC(wnd);
	const bool fresh = !win->frameCanvas.Valid();
	win->frameCanvas.Fit(win->Child() ? win->rect.size() : win->outer->size());
	if(fresh)
	{
		// Своя обёртка тех же точек: общая при рисовании отделилась бы в копию
		const QImage &shared = win->frameCanvas.Image();
		QImage image(const_cast<uchar *>(shared.constBits()), shared.width(), shared.height(), shared.bytesPerLine(), shared.format());
		QPainter p(&image);
		PaintFrame(*win, p);
	}
	const HDC dc = win->frameCanvas.Begin();
	lent.push_back({wnd, dc, true, false, false, 0});
	return dc;
}

// Системная область окна — в координатах экрана
int WINAPI QS_GetRandomRgn(HDC dc, HRGN region, INT code)
{
	for(size_t i = lent.size(); i-- > 0;)
	{
		const Lent &entry = lent[i];
		const Win *win = W(entry.wnd);
		if(entry.dc != dc || code != SYSRGN || !win)
			continue;
		const QPoint origin = entry.frame ? win->OuterOrigin() : win->Origin();
		SetRegion(region, (entry.paint ? entry.region : QRegion(QRect(QPoint(), entry.frame ? win->rect.size() : win->client.size()))).translated(origin));
		return 1;
	}
	return ContextOf(dc) ? 0 : ::GetRandomRgn(dc, region, code);
}

int WINAPI QS_ReleaseDC(HWND wnd, HDC dc)
{
	for(size_t i = lent.size(); i-- > 0;)
	{
		const Lent entry = lent[i];
		if(entry.dc != dc || entry.paint)
			continue;
		lent.erase(lent.begin() + i);
		if(entry.measure)
		{
			QS_RestoreDC(dc, entry.saved);
			return 1;
		}
		Win *win = W(entry.wnd);
		if(!win)
			return 1;
		const QRect drawn = (entry.frame ? win->frameCanvas : win->canvas).End();
		QWidget *widget = entry.frame ? win->outer : win->area;
		if(!drawn.isEmpty() && widget && !win->painting)
			Repaint(widget, drawn);
		return 1;
	}
	return IsFake(wnd) ? 0 : ::ReleaseDC(wnd, dc);
}

HWND WINAPI QS_WindowFromDC(HDC dc)
{
	for(size_t i = lent.size(); i-- > 0;)
	{
		if(lent[i].dc == dc)
			return lent[i].wnd;
	}
	return ContextOf(dc) ? nullptr : ::WindowFromDC(dc);
}

HDC WINAPI QS_BeginPaint(HWND wnd, LPPAINTSTRUCT paint)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? nullptr : ::BeginPaint(wnd, paint);
	*paint = {};
	win->begun = true;
	QRegion region = std::exchange(win->update, {});
	const bool erase = std::exchange(win->erase, false);
	const QRect all(QPoint(), win->client.size());
	if(win->control)
	{
		// Элемент, который программа рисует сама: полотно закрывает его целиком, и то, что под ним, рисовать незачем
		region = all;
		if(win->area && !win->area->testAttribute(Qt::WA_OpaquePaintEvent))
			win->area->setAttribute(Qt::WA_OpaquePaintEvent);
	}
	win->canvas.Fit(win->client.size());
	paint->hdc = win->canvas.Begin();
	lent.push_back({wnd, paint->hdc, false, true, false, 0, region});
	if(region != QRegion(all))
	{
		const HRGN clip = MakeRgn(region);
		QS_SelectClipRgn(paint->hdc, clip);
		QS_DeleteObject(clip);
	}
	paint->rcPaint = R(region.boundingRect());
	if(region.isEmpty())
		paint->rcPaint = {};
	if(erase || win->control)
	{
		win->erasing = true;
		paint->fErase = !Send(win, WM_ERASEBKGND, reinterpret_cast<WPARAM>(paint->hdc), 0);
		win->erasing = false;
	}
	return paint->hdc;
}

BOOL WINAPI QS_EndPaint(HWND wnd, const PAINTSTRUCT *paint)
{
	if(!IsFake(wnd))
		return ::EndPaint(wnd, paint);
	for(size_t i = lent.size(); i-- > 0;)
	{
		if(lent[i].dc != paint->hdc || !lent[i].paint)
			continue;
		lent.erase(lent.begin() + i);
		if(Win *win = W(wnd))
		{
			const QRect drawn = win->canvas.End();
			if(!win->painting && win->area && !drawn.isEmpty())
				Repaint(win->area, drawn);
		}
		return TRUE;
	}
	return TRUE;
}

BOOL WINAPI QS_InvalidateRect(HWND wnd, const RECT *rect, BOOL erase)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::InvalidateRect(wnd, rect, erase);
	Invalidate(*win, rect ? Q(*rect) : QRect(QPoint(), win->client.size()), erase != FALSE);
	return TRUE;
}

BOOL WINAPI QS_InvalidateRgn(HWND wnd, HRGN region, BOOL erase)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::InvalidateRgn(wnd, region, erase);
	Invalidate(*win, region ? RegionOf(region) : QRegion(QRect(QPoint(), win->client.size())), erase != FALSE);
	return TRUE;
}

BOOL WINAPI QS_ValidateRect(HWND wnd, const RECT *rect)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::ValidateRect(wnd, rect);
	if(rect)
		win->update -= Q(*rect);
	else
		win->update = {};
	if(win->update.isEmpty())
		win->erase = false;
	return TRUE;
}

BOOL WINAPI QS_UpdateWindow(HWND wnd)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::UpdateWindow(wnd);
	if(!win->update.isEmpty() && win->area && !win->painting && win->Shown() && win->area->isVisible())
	{
		const Depth depth;
		ShowWindowNow(*win);
	}
	return TRUE;
}

BOOL WINAPI QS_RedrawWindow(HWND wnd, const RECT *rect, HRGN region, UINT flags)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::RedrawWindow(wnd, rect, region, flags);
	const QRegion part = region ? RegionOf(region) : QRegion(rect ? Q(*rect) : QRect(QPoint(), win->client.size()));
	const std::function<void(Win &, const QRegion &)> mark = [&](Win &target, const QRegion &area)
	{
		if(flags & RDW_INVALIDATE)
		{
			Invalidate(target, area, (flags & RDW_ERASE) != 0);
			if((flags & RDW_FRAME) || !(flags & RDW_NOFRAME))
				RefreshFrame(target);
		} else if(flags & RDW_VALIDATE)
		{
			target.update -= area;
		}
		if((flags & RDW_NOCHILDREN) || (!(flags & RDW_ALLCHILDREN) && (target.style & WS_CLIPCHILDREN)))
			return;
		for(Win *child : target.children)
		{
			if(child->Visible() && area.intersects(child->rect))
				mark(*child, area.translated(-child->rect.topLeft() - child->client.topLeft()));
		}
	};
	mark(*win, part);
	if(flags & (RDW_UPDATENOW | RDW_ERASENOW))
	{
		const std::function<void(HWND)> flush = [&](HWND target)
		{
			QS_UpdateWindow(target);
			const Win *current = W(target);
			if(!current || (flags & RDW_NOCHILDREN))
				return;
			std::vector<HWND> children;
			for(const Win *child : current->children)
				children.push_back(child->hwnd);
			for(const HWND child : children)
				flush(child);
		};
		flush(wnd);
	}
	return TRUE;
}

BOOL WINAPI QS_GetUpdateRect(HWND wnd, LPRECT rect, BOOL erase)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::GetUpdateRect(wnd, rect, erase);
	if(rect)
		*rect = win->update.isEmpty() ? RECT{} : R(win->update.boundingRect());
	return !win->update.isEmpty();
}

int WINAPI QS_GetUpdateRgn(HWND wnd, HRGN region, BOOL erase)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? ERROR : ::GetUpdateRgn(wnd, region, erase);
	return SetRegion(region, win->update) ? RegionKind(win->update) : ERROR;
}

int WINAPI QS_ScrollWindowEx(HWND wnd, int dx, int dy, const RECT *rect, const RECT *clip, HRGN updateRegion, LPRECT updateRect, UINT flags)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? ERROR : ::ScrollWindowEx(wnd, dx, dy, rect, clip, updateRegion, updateRect, flags);
	if(!dx && !dy)
	{
		if(updateRegion)
			SetRegion(updateRegion, {});
		if(updateRect)
			*updateRect = {};
		return NULLREGION;
	}
	const QRect all(QPoint(), win->client.size());
	const QRect bounds = clip ? (Q(*clip) & all) : (rect ? (Q(*rect) & all) : all);
	const QRect source = (rect ? Q(*rect) : all) & bounds;
	const QRect target = source.translated(dx, dy) & bounds;
	const QRegion exposed = QRegion(source) - target;
	// Дочерние окна переезжают сами и сразу: такую картинку плавно не сдвинуть
	const bool children = std::any_of(win->children.begin(), win->children.end(), [&](const Win *child) { return child->Visible() && child->rect.intersects(bounds); });
	Glide glide(children ? nullptr : win->area, [win] { return PictureOf(*win); }, source == bounds ? bounds : QRect(), false);
	if(win->canvas.Valid() && !target.isEmpty())
	{
		const HDC dc = win->canvas.Begin();
		QS_BitBlt(dc, target.x(), target.y(), target.width(), target.height(), dc, target.x() - dx, target.y() - dy, SRCCOPY);
		win->canvas.End();
	}
	// Ещё не нарисованное едет вместе с картинкой
	if(const QRegion waiting = win->update & source; !waiting.isEmpty())
	{
		win->update -= source;
		win->update += waiting.translated(dx, dy) & bounds;
	}
	if(win->area)
		Repaint(win->area, bounds);
	glide.Go(-dx, -dy);
	if(flags & SW_SCROLLCHILDREN)
	{
		const std::vector<Win *> children = win->children;
		for(Win *child : children)
		{
			if(!rect || child->rect.intersects(Q(*rect)))
				QS_SetWindowPos(child->hwnd, nullptr, child->rect.x() + dx, child->rect.y() + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
		}
	}
	if(!W(wnd))
		return NULLREGION;
	if(flags & SW_INVALIDATE)
		Invalidate(*win, win->canvas.Valid() ? exposed : QRegion(bounds), (flags & SW_ERASE) != 0);
	if(updateRect)
		*updateRect = exposed.isEmpty() ? RECT{} : R(exposed.boundingRect());
	if(updateRegion)
		SetRegion(updateRegion, exposed);
	return exposed.isEmpty() ? NULLREGION : (exposed.rectCount() == 1 ? SIMPLEREGION : COMPLEXREGION);
}

BOOL WINAPI QS_ScrollWindow(HWND wnd, int dx, int dy, const RECT *rect, const RECT *clip)
{
	return QS_ScrollWindowEx(wnd, dx, dy, rect, clip, nullptr, nullptr, SW_ERASE | SW_INVALIDATE | (rect ? 0 : SW_SCROLLCHILDREN)) != ERROR;
}

namespace qs
{

/////////////////////////////////////////////////////////////////////////////
// Input

namespace
{

WPARAM MouseKeys(Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers)
{
	WPARAM keys = 0;
	if(buttons & Qt::LeftButton) keys |= MK_LBUTTON;
	if(buttons & Qt::RightButton) keys |= MK_RBUTTON;
	if(buttons & Qt::MiddleButton) keys |= MK_MBUTTON;
	if(buttons & Qt::BackButton) keys |= MK_XBUTTON1;
	if(buttons & Qt::ForwardButton) keys |= MK_XBUTTON2;
	if(modifiers & Qt::ShiftModifier) keys |= MK_SHIFT;
	if(modifiers & Qt::ControlModifier) keys |= MK_CONTROL;
	return keys;
}

UINT ButtonMessage(Qt::MouseButton button, QEvent::Type type)
{
	const int step = type == QEvent::MouseButtonPress ? 0 : (type == QEvent::MouseButtonRelease ? 1 : 2);
	switch(button)
	{
	case Qt::LeftButton: return WM_LBUTTONDOWN + step;
	case Qt::RightButton: return WM_RBUTTONDOWN + step;
	case Qt::MiddleButton: return WM_MBUTTONDOWN + step;
	default: return WM_XBUTTONDOWN + step;
	}
}

void TrackMouse(Win *now)
{
	Shared &g = G();
	if(g.mouse == now)
		return;
	Win *old = std::exchange(g.mouse, now);
	// Элементы под указателем и рядом с ним выглядят иначе
	for(Win *win : {old, now})
	{
		if(win && win->control)
			win->control->Refresh();
	}
	if(old && old->trackLeave)
	{
		old->trackLeave = false;
		QS_PostMessage(old->hwnd, WM_MOUSELEAVE, 0, 0);
	}
}

bool MouseEvent(Win *win, QWidget *widget, QMouseEvent *event, const std::function<bool(QEvent *)> &base)
{
	Shared &g = G();
	const Depth depth;
	const QEvent::Type type = event->type();
	const bool press = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick;
	const QPoint screen = event->globalPosition().toPoint();
	if(press)
	{
		LeaveMenuMode();
		StopMoving(widget);  // щелчок — туда, где всё уже стоит
	}
	Win *target = win;
	int hit = HTCLIENT;
	if(g.capture)
	{
		target = g.capture;
	} else
	{
		Win *top = win->Top();
		if(!top->Enabled())
		{
			// Окно закрыто диалогом: щелчок поднимает его
			if(press)
				Send(target, WM_SETCURSOR, reinterpret_cast<WPARAM>(target->hwnd), MAKELPARAM(static_cast<WORD>(HTERROR), ButtonMessage(event->button(), QEvent::MouseButtonPress)));
			return true;
		}
		if(widget != win->area && widget != win->outer && !win->area->isAncestorOf(widget))
			return false;
		// Щелчок по недоступному элементу достаётся его родителю
		for(Win *up = win; up; up = up->Child() ? up->parent : nullptr)
		{
			if(!up->Enabled())
				target = up->Child() ? up->parent : nullptr;
		}
		if(!target)
			return true;
		for(std::vector<Win *> passed;;)
		{
			const HWND wnd = target->hwnd;
			hit = static_cast<int>(Send(target, WM_NCHITTEST, 0, Pack(screen)));
			if(!W(wnd))
				return true;
			if(hit != HTTRANSPARENT || !target->Child())
				break;
			// Прозрачное для мыши окно уступает соседям под ним, а если их нет — родителю
			passed.push_back(target);
			Win *next = nullptr;
			for(Win *other : target->parent->children)
			{
				if(std::find(passed.begin(), passed.end(), other) != passed.end())
					continue;
				if((next = HitTest(other, screen, true)))
					break;
			}
			target = next ? next : target->parent;
		}
		// С нажатой кнопкой Qt держит мышь у того же окна, даже когда она уже ушла с него
		TrackMouse(QRect(target->OuterOrigin(), target->rect.size()).contains(screen) ? target : nullptr);
	}
	const HWND wnd = target->hwnd;
	if(press && !g.capture)
	{
		// Родители узнают о щелчке раньше самого окна
		if(target->Child())
		{
			for(Win *child = target, *up = target->parent; up; child = up, up = up->Child() ? up->parent : nullptr)
			{
				if(child->exStyle & WS_EX_NOPARENTNOTIFY)
					break;
				Send(up, WM_PARENTNOTIFY, ButtonMessage(event->button(), QEvent::MouseButtonPress), Pack(screen - up->Origin()));
				if(!W(wnd))
					return true;
			}
		}
		Win *top = target->Top();
		const LRESULT activate = Send(target, WM_MOUSEACTIVATE, reinterpret_cast<WPARAM>(top->hwnd), MAKELPARAM(hit, ButtonMessage(event->button(), QEvent::MouseButtonPress)));
		if(!W(wnd))
			return true;
		if(activate != MA_NOACTIVATE && activate != MA_NOACTIVATEANDEAT && g.active != target->Top())
			Activate(target->Top(), true, false);
		if(!W(wnd) || activate == MA_ACTIVATEANDEAT || activate == MA_NOACTIVATEANDEAT)
			return true;
	}
	UINT message = type == QEvent::MouseMove ? WM_MOUSEMOVE : ButtonMessage(event->button(), type);
	if(type == QEvent::MouseButtonDblClick && !(target->cls->style & CS_DBLCLKS))
		message = ButtonMessage(event->button(), QEvent::MouseButtonPress);
	if(!g.capture && (type == QEvent::MouseMove || press))
	{
		g.cursorTarget = widget;
		Send(target, WM_SETCURSOR, reinterpret_cast<WPARAM>(target->hwnd), MAKELPARAM(hit, message));
		if(!W(wnd))
			return true;
	}
	MSG msg{};
	msg.hwnd = wnd;
	msg.time = static_cast<DWORD>(event->timestamp());
	msg.pt = {screen.x(), screen.y()};
	if(hit == HTCLIENT || g.capture)
	{
		msg.message = message;
		msg.wParam = MouseKeys(event->buttons(), event->modifiers());
		if(event->button() == Qt::BackButton || event->button() == Qt::ForwardButton)
			msg.wParam |= MAKEWPARAM(0, event->button() == Qt::BackButton ? XBUTTON1 : XBUTTON2);
		msg.lParam = Pack(screen - target->Origin());
	} else
	{
		msg.message = message - WM_MOUSEMOVE + WM_NCMOUSEMOVE;
		if(message >= WM_XBUTTONDOWN && message <= WM_XBUTTONDBLCLK)
			msg.message = message - WM_XBUTTONDOWN + WM_NCXBUTTONDOWN;
		msg.wParam = hit;
		msg.lParam = Pack(screen);
	}
	// Рамку дочернего окна тянет сам слой
	if(g.capture && TrackFrame(*target, message, 0, Pack(screen)))
		return true;
	NativeCall call{target, event, target == win ? base : std::function<bool(QEvent *)>(), msg};
	call.outer = currentCall;
	currentCall = &call;
	Deliver(msg);
	currentCall = call.outer;
	return true;
}

bool WheelEvent(Win *win, QWheelEvent *event, const std::function<bool(QEvent *)> &base)
{
	Win *target = G().capture ? G().capture : win;
	if(!target->Top()->Enabled())
		return true;
	while(target && !target->Enabled())
		target = target->Child() ? target->parent : nullptr;
	if(!target)
		return true;
	const Depth depth;
	const QPoint screen = event->globalPosition().toPoint(), delta = event->angleDelta();
	for(const bool horizontal : {false, true})
	{
		const int amount = horizontal ? -delta.x() : delta.y();
		if(!amount || !W(target->hwnd))
			continue;
		MSG msg{};
		msg.hwnd = target->hwnd;
		msg.message = horizontal ? WM_MOUSEHWHEEL : WM_MOUSEWHEEL;
		// С Alt Qt считает прокрутку горизонтальной, Windows — нет
		if(horizontal && (event->modifiers() & Qt::AltModifier) && !delta.y())
			msg.message = WM_MOUSEWHEEL;
		msg.wParam = MAKEWPARAM(MouseKeys(event->buttons(), event->modifiers()), msg.message == WM_MOUSEWHEEL && horizontal ? -amount : amount);
		msg.lParam = Pack(screen);
		msg.pt = {screen.x(), screen.y()};
		NativeCall call{target, event, target == win ? base : std::function<bool(QEvent *)>(), msg};
		call.outer = currentCall;
		currentCall = &call;
		const InputScope scope;
		Deliver(msg);
		currentCall = call.outer;
	}
	event->accept();
	return true;
}

bool KeyEvent(Win *win, QKeyEvent *event, const std::function<bool(QEvent *)> &base)
{
	Shared &g = G();
	Win *target = g.focus ? g.focus : win->Top();
	if(!target->Top()->Enabled())
		return true;
	const Depth depth;
	const bool press = event->type() == QEvent::KeyPress;
	NoteKey(*event);
	UINT key = KeyCodeOf(*event);
	if(MenuModeKey(key, event->text(), press))
		return true;
	if(key == 0)
	{
		// Событие без кода Windows (ввод собранного символа)
		if(press)
		{
			for(const QChar c : event->text())
				QS_PostMessage(target->hwnd, WM_CHAR, c.unicode(), 1);
		}
		return true;
	}
	const UINT scan = ScanCodeOf(*event);
	const bool alt = (event->modifiers() & Qt::AltModifier) || key == VK_MENU, ctrl = (event->modifiers() & Qt::ControlModifier) != 0;
	const bool system = (alt && !ctrl) || key == VK_F10;
	MSG msg{};
	msg.hwnd = target->hwnd;
	msg.message = press ? (system ? WM_SYSKEYDOWN : WM_KEYDOWN) : (system ? WM_SYSKEYUP : WM_KEYUP);
	msg.wParam = key;
	DWORD flags = 1 | ((scan & 0xFF) << 16) | ((scan & 0x100) ? KF_EXTENDED << 16 : 0);
	if(system && alt)
		flags |= KF_ALTDOWN << 16;
	if(!press)
		flags |= static_cast<DWORD>(KF_UP | KF_REPEAT) << 16;
	else if(event->isAutoRepeat())
		flags |= KF_REPEAT << 16;
	msg.lParam = static_cast<LPARAM>(flags);
	msg.time = static_cast<DWORD>(event->timestamp());
	QS_GetCursorPos(&msg.pt);
	std::optional<InputScope> scope;
	if(press)
		scope.emplace();
	NativeCall call{target, event, target == win ? base : std::function<bool(QEvent *)>(), msg};
	call.outer = currentCall;
	currentCall = &call;
	Deliver(msg);
	currentCall = call.outer;
	event->accept();
	return true;
}

}  // namespace

bool HandleEvent(Win *win, QWidget *widget, QEvent *event, const std::function<bool(QEvent *)> &base)
{
	if(!win || !win->alive)
		return base(event);
	Shared &g = G();
	switch(event->type())
	{
	case QEvent::Paint:
		Painted(widget, static_cast<QPaintEvent *>(event)->region());
		return base(event);
	case QEvent::MouseButtonPress: case QEvent::MouseButtonRelease: case QEvent::MouseButtonDblClick:
		g.inputSeen = true;
		event->accept();
		return MouseEvent(win, widget, static_cast<QMouseEvent *>(event), base);
	case QEvent::MouseMove:
		g.inputSeen = true;
		event->accept();
		return MouseEvent(win, widget, static_cast<QMouseEvent *>(event), base);
	case QEvent::Wheel:
		g.inputSeen = true;
		return WheelEvent(win, static_cast<QWheelEvent *>(event), base);
	case QEvent::KeyPress: case QEvent::KeyRelease:
		g.inputSeen = true;
		return KeyEvent(win, static_cast<QKeyEvent *>(event), base);
	case QEvent::ShortcutOverride:
		event->accept();
		return true;
	case QEvent::InputMethod:
	{
		const auto *input = static_cast<QInputMethodEvent *>(event);
		if(win->control && base(event))
			return true;
		Win *target = g.focus ? g.focus : win;
		for(const QChar c : input->commitString())
			QS_PostMessage(target->hwnd, WM_CHAR, c.unicode(), 1);
		event->accept();
		return true;
	}
	case QEvent::Leave:
		if(g.mouse == win && !g.capture)
			TrackMouse(nullptr);
		if(g.cursorTarget == widget)
			g.cursorTarget = nullptr;
		return base(event);
	case QEvent::ContextMenu: case QEvent::ToolTip: case QEvent::StatusTip: case QEvent::WhatsThis:
		event->accept();
		return true;
	case QEvent::Resize: case QEvent::Move: case QEvent::WindowStateChange:
	{
		const bool result = base(event);
		if(widget == win->outer && !win->Child())
		{
			TopResized(*win);
			g.inputSeen = true;
		}
		return result;
	}
	case QEvent::UngrabMouse:
		if(g.capture == win && !(QGuiApplication::mouseButtons()))
			DropCapture(nullptr);
		return base(event);
	default:
		return base(event);
	}
}

}  // namespace qs

/////////////////////////////////////////////////////////////////////////////
// Mouse helpers

BOOL WINAPI QS_TrackMouseEvent(LPTRACKMOUSEEVENT track)
{
	Win *win = W(track->hwndTrack);
	if(!win)
		return IsFake(track->hwndTrack) ? FALSE : ::TrackMouseEvent(track);
	if(track->dwFlags & TME_LEAVE)
		win->trackLeave = !(track->dwFlags & TME_CANCEL);
	if((track->dwFlags & TME_HOVER) && !(track->dwFlags & TME_CANCEL))
	{
		const HWND wnd = win->hwnd;
		const QPoint start = CursorPos();
		const DWORD time = (track->dwHoverTime == HOVER_DEFAULT || !track->dwHoverTime) ? 400 : track->dwHoverTime;
		QTimer::singleShot(static_cast<int>(time), G().pump, [wnd, start]
		{
			Win *target = W(wnd);
			if(target && G().mouse == target && (CursorPos() - start).manhattanLength() <= 4)
				QS_PostMessage(wnd, WM_MOUSEHOVER, 0, Pack(CursorPos() - target->Origin()));
		});
	}
	return TRUE;
}

HCURSOR WINAPI QS_SetCursor(HCURSOR cursor)
{
	static HCURSOR current = nullptr;
	const HCURSOR previous = current;
	current = cursor;
	if(::GetCurrentThreadId() != G().thread)
		return ::SetCursor(cursor);
	if(QWidget *widget = G().cursorTarget)
	{
		const QCursor wanted = CursorOf(cursor);
		if(!widget->testAttribute(Qt::WA_SetCursor) || widget->cursor() != wanted)
			widget->setCursor(wanted);
	}
	::SetCursor(cursor);
	return previous;
}
