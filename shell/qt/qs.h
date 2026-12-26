/*
 * qs.h
 * ----
 * Purpose: Inside of the window layer on Qt: what a window consists of and who may touch what.
 * Notes  : Only files of shell/qt include this. The tracker sees nothing but Win32Remap.h.
 *          Every window lives in the main thread; other threads may only post and send messages.
 * Authors: OpenFMT
 */

#pragma once

#ifndef OPENFMT_QT_LAYER
#define OPENFMT_QT_LAYER
#endif

#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include "Win32Remap.h"

#define QT_NO_KEYWORDS
#include <QtCore/QBasicTimer>
#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QIcon>
#include <QtGui/QImage>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>

#ifndef _WIN32
#include "../linux/keyboard.h"
#endif

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace qs
{

struct Win;
class Control;
class ScrollBar;

struct Class
{
	std::wstring name;
	UINT style = 0;
	WNDPROC proc = nullptr;
	int classExtra = 0, wndExtra = 0;
	HINSTANCE instance = nullptr;
	HICON icon = nullptr, smallIcon = nullptr;
	HCURSOR cursor = nullptr;
	HBRUSH brush = nullptr;
	std::wstring menu;
	ATOM atom = 0;
	std::unique_ptr<Control> (*control)(Win &win) = nullptr;  // у системных классов
};

class DrawContext;
class Tiles;

// Полотно. Окно, которое рисует себя средствами GDI, рисует сюда; Qt показывает готовую картинку.
class Canvas
{
public:
	Canvas();
	~Canvas();
	bool Fit(QSize size);     // содержимое сохраняется
	bool Valid() const { return m_draw != nullptr; }
	HDC Begin();              // контекст с настройками по умолчанию; вызовы вкладываются
	QRect End();              // что нарисовано с последнего Begin
	HDC Handle() const;
	const QImage &Image() const { return m_image; }
	QSize Size() const { return m_size; }
	void Watch();             // с этого места следить, что изменилось
	QRegion Changed();        // и сказать; при новой картинке — всё
	void Free();
	bool Lent() const { return !m_saved.empty(); }  // контекст сейчас у программы

private:
	std::unique_ptr<DrawContext> m_draw;
	QImage m_image;
	QSize m_size;
	std::vector<size_t> m_saved;
	std::unique_ptr<Tiles> m_tiles;
	bool m_whole = false;     // картинку сменили, пока следили
};

struct ScrollState
{
	int low = 0, high = 100, pos = 0, track = 0;
	UINT page = 0;
	bool enabled = true, tracking = false;
	ScrollBar *bar = nullptr;

	int Limit() const { return page > 0 ? std::max(low, high - static_cast<int>(page) + 1) : high; }
};

struct Subclass
{
	SUBCLASSPROC proc;
	UINT_PTR id;
	DWORD_PTR data;
};

struct Win
{
	HWND hwnd = nullptr;
	Class *cls = nullptr;
	WNDPROC proc = nullptr;
	DWORD style = 0, exStyle = 0;
	UINT_PTR id = 0;
	HMENU menu = nullptr;
	LONG_PTR userData = 0;
	HINSTANCE instance = nullptr;
	std::vector<BYTE> extra;
	Win *parent = nullptr;          // у дочерних
	Win *owner = nullptr;           // у окон верхнего уровня
	std::vector<Win *> children;    // сверху вниз
	std::wstring text;
	QRect rect;                     // в рабочей области родителя; у окон верхнего уровня её знает Windows
	QRect client;                   // рабочая область внутри outer
	int dpi = 0;                    // у окон верхнего уровня: разрешение экрана, по которому они сейчас размечены
	QWidget *outer = nullptr;       // всё окно
	QWidget *area = nullptr;        // рабочая область; если рамки нет, это тот же виджет
	Canvas canvas, frameCanvas;
	QRegion update;                 // что ждёт WM_PAINT
	bool erase = false;
	bool frameDrawn = false;        // рамку рисует сама программа (в frameCanvas)
	bool redraw = true;
	bool destroying = false;
	bool alive = true;
	bool captionActive = false;
	bool painting = false;          // внутри paintEvent
	bool ready = false;             // полотно уже нарисовано, осталось показать
	bool begun = false;             // этот WM_PAINT дошёл до BeginPaint
	bool erasing = false;
	bool trackLeave = false;
	bool subclassBusy = false;
	std::unique_ptr<Control> control;
	std::map<std::wstring, HANDLE> props;
	std::vector<Subclass> subclasses;
	ScrollState scroll[2];          // SB_HORZ, SB_VERT
	HICON icon[2] = {};
	QWidget *menuBar = nullptr;
	QPainter *painter = nullptr;    // пока идёт WM_PAINT или WM_NCPAINT элемента, который рисует Qt
	IDropTarget *dropTarget = nullptr;
	WINDOWPLACEMENT placement{};    // обычное место дочернего окна с заголовком, пока оно развёрнуто
	bool raised = false;            // программа сама подняла окно над соседями
	HWND lastFocus = nullptr;       // у диалогов: куда вернуть фокус
	HFONT font = nullptr;
	HWND sheetDefault = nullptr;
	QSize before;                   // размер рабочей области и места детей до смены разрешения
	std::vector<std::pair<HWND, QRect>> placesBefore;
	bool page = false;              // страница внутри вкладок: у светлой темы её фон — как у вкладки

	bool Child() const { return (style & WS_CHILD) != 0; }
	bool Visible() const { return (style & WS_VISIBLE) != 0; }
	bool Shown() const;             // видно ли вместе со всеми родителями
	bool Enabled() const { return !(style & WS_DISABLED); }
	Win *Top();
	HWND Native() const;            // настоящее окно; только у верхнего уровня
	QPoint Origin() const;          // угол рабочей области на экране
	QPoint OuterOrigin() const;
	QSize ClientSize() const { return client.size(); }
	bool Contains(const Win *other) const;
	int ScrollWidth(int bar) const;
};

// Элемент управления. Рисует себя через Qt, остальное ведёт себя как в Windows.
class Control
{
public:
	explicit Control(Win &win) : win(win) {}
	virtual ~Control() = default;
	virtual LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam);
	virtual void Paint(QPainter &p) { Q_UNUSED(p); }
	virtual QWidget *MakeArea(QWidget *parent) { Q_UNUSED(parent); return nullptr; }
	virtual void Created() {}
	virtual void StyleChanged(DWORD old) { Q_UNUSED(old); Refresh(); }
	virtual void Resized() {}
	virtual void Rescaled(int from, int to) { Q_UNUSED(from); Q_UNUSED(to); Refresh(); }  // окно теперь на экране с другим разрешением
	virtual void EnabledChanged();
	virtual bool Transparent() const { return false; }     // под элементом виден фон родителя
	virtual bool MouseTransparent() const { return false; }
	virtual QColor Backdrop() const { return {}; }         // свой цвет полей между рамкой и содержимым
	// Наложенные элементы диалога: рамка группы ниже подписей, подписи ниже остального
	virtual int Layer() const { return 2; }

	HWND Handle() const { return win.hwnd; }
	QSize Size() const { return win.client.size(); }
	QRect Rect() const { return QRect(QPoint(), win.client.size()); }
	bool Focused() const;
	void Refresh();
	void Refresh(const QRect &rect);
	LRESULT Command(UINT code) const;                      // WM_COMMAND родителю
	LRESULT Notify(NMHDR &header, UINT code) const;        // WM_NOTIFY родителю
	LRESULT Notify(UINT code) const;
	LRESULT Default(UINT message, WPARAM wParam, LPARAM lParam) const;
	QFont Font() const;
	int TextHeight() const;

	Win &win;
	HFONT font = nullptr;
};

struct Shared
{
	DWORD thread = 0;
	Win *focus = nullptr, *active = nullptr, *capture = nullptr, *mouse = nullptr;
	std::vector<Win *> tops;        // окна верхнего уровня, сверху вниз
	int depth = 0;                  // вложенность вызовов оконных процедур
	std::vector<Win *> dead;        // освобождаются, когда вызовов не осталось
	std::vector<QPointer<QWidget>> buried;  // их виджеты; эти — как только перестанут обрабатывать событие
	const class Handling *handling = nullptr;
	QObject *pump = nullptr;
	HWND lockedUpdate = nullptr;
	QPointer<QWidget> cursorTarget;
	int modal = 0;                  // вложенность системных диалогов
	bool inputSeen = false;
	BOOL (*preTranslate)(MSG *) = nullptr;
	int (*shortForm)(const wchar_t *, wchar_t *, int) = nullptr;
	int dpi = 0;                    // разрешение экрана окна, которым слой сейчас занят; 0 — системное
	int systemDpi = 0;              // системное, каким оно было при запуске
	DPI_AWARENESS_CONTEXT awareness = nullptr;  // как программа просила Windows обращаться с её окнами
	bool mixedDpi = false;          // бывают ли окна с разными
	bool systemLoop = false;        // сообщения разбирает цикл окна-вопроса, а не программа: её клавиши молчат
	HWND loopDialog = nullptr;      // чьё это окно
	bool quiet = false;             // проверки: ни одного окна на экране автора
	POINT cursor{};                 // на проверках мышь и клавиши свои, настоящими занят автор
	BYTE keys[256] = {};
};

Shared &G();

// Клавиша под номером Windows, её место на клавиатуре и состояние для GetKeyState
#ifdef _WIN32
inline UINT KeyCodeOf(const QKeyEvent &event) { return event.nativeVirtualKey(); }
inline UINT ScanCodeOf(const QKeyEvent &event) { return event.nativeScanCode(); }
inline void NoteKey(const QKeyEvent &) {}
#else
using ::KeyCodeOf;
using ::NoteKey;
using ::ScanCodeOf;
#endif

void Init();
bool IsFake(HWND wnd);
HWND FromNumber(DWORD number);  // по младшей половине: другим программам передают только её
Win *W(HWND wnd);
Class *FindClass(LPCWSTR name);
Class *AddClass(const Class &cls);
void RegisterControls();
bool ClassIs(const Win *win, const wchar_t *name);

// Сообщения
LRESULT Send(Win *win, UINT message, WPARAM wParam = 0, LPARAM lParam = 0);
void Deliver(MSG &msg);             // ввод от Qt: фильтры программы, затем окно
bool TakeMessage(MSG &msg, HWND wnd, UINT first, UINT last, bool remove);
bool NextMessage(MSG &msg, HWND dialog);   // для циклов, которые в Windows крутит она сама
void DrainQueue();
void PurgeQueue(HWND wnd);
void Bury(QWidget *widget);         // вместо deleteLater(): общего цикла Qt у слоя нет, сам он не сработает
void ReleaseDead();
LRESULT CallHooks(int kind, int code, WPARAM wParam, LPARAM lParam);
bool HasHooks(int kind);

// Виджеты, события которых сейчас обрабатываются
class Handling
{
public:
	explicit Handling(QWidget *widget) : m_widget(widget), m_below(std::exchange(G().handling, this)) {}
	~Handling() { G().handling = m_below; }
	Handling(const Handling &) = delete;
	static bool Inside(const QWidget *widget);  // сам виджет или что-нибудь внутри него

private:
	const QPointer<QWidget> m_widget;
	const Handling *const m_below;
};

struct Depth
{
	Depth() { G().depth++; }
	~Depth() { G().depth--; }
};
// Пока открыт системный диалог или меню Qt, очередь разбирает не наш цикл
struct ModalScope
{
	ModalScope() { G().modal++; }
	~ModalScope() { G().modal--; }
};

// Пока программа запоминает место главного окна, она просит Windows считать экран обычным.
// Наших настоящих окон это касаться не должно.
class RealContext
{
public:
	RealContext() : m_old(G().awareness ? ::SetThreadDpiAwarenessContext(G().awareness) : nullptr) {}
	~RealContext() { if(m_old) ::SetThreadDpiAwarenessContext(m_old); }
	RealContext(const RealContext &) = delete;
	RealContext &operator=(const RealContext &) = delete;

private:
	const DPI_AWARENESS_CONTEXT m_old;
};
RECT RealRect(const RECT &rect);  // из координат, в которых сейчас считает программа, в настоящие
RECT SeenRect(const RECT &rect);  // и обратно

// Разрешение экранов. Все размеры считаются по экрану того окна, которым слой сейчас занят.
int SystemDpi();
int NativeDpi(HWND native);
int DpiOf(const Win *win);
int Dpi();
class DpiScope
{
public:
	explicit DpiScope(const Win *win);
	~DpiScope() { G().dpi = m_saved; }
	DpiScope(const DpiScope &) = delete;

private:
	int m_saved;
};
int Scale(int value);               // точки при 100% → точки экрана
qreal Scale(qreal value);
int Metric(int index);              // то же, что GetSystemMetrics
BOOL AddFrame(RECT &rect, DWORD style, bool menu, DWORD exStyle);   // то же, что AdjustWindowRectEx
void DpiChanging(Win &win);         // экран вот-вот сменится на экран с другим разрешением: всё ещё на старых местах
void DpiChanged(Win &win, int dpi, const RECT &place);
enum class SystemFont { Menu, Status, Message, Views };  // Views — списки и деревья, пока программа не дала свой
HFONT FontFor(SystemFont which);    // не удалять

// Окна
QWidget *MakeOuter(Win &win, QWidget *parent, Qt::WindowFlags flags);
QWidget *MakeArea(Win &win, QWidget *parent);
void EnsureFrame(Win &win);
QMargins NativeFrame(const Win &win);   // настоящая рамка окна верхнего уровня, вместе с невидимыми краями
void CalcFrame(Win &win, bool messages);
void Arrange(Win &win);             // виджеты — по местам
void AddNativeArea(Win &win);       // область окна стала настоящим окном Windows
void Repaint(QWidget *widget, const QRegion &region);  // вместо QWidget::update()
void PaintNow();                    // всё, что ждёт перерисовки
void TopResized(Win &win);
void Invalidate(Win &win, const QRegion &region, bool erase);
void InvalidateAll(Win &win, bool erase, bool deep);
void ForgetPictures(Win &win);      // спрятанному окну картинка не нужна: при показе оно рисуется заново
void RefreshFrame(Win &win);
void SyncVisible(Win &win);
void SetTitle(Win &win);
void ShowIcon(Win &win);
void Restack(Win &win);                    // место виджета среди соседей
HWND MaximizedChild(HWND frame);        // песня, развёрнутая во всю рабочую область
void PaintFrame(Win &win, QPainter &p);
int HitTestFrame(Win &win, QPoint screen);
void Beep(UINT type = MB_OK);       // в проверках молчит
void ChangeFocus(Win *win);
void Activate(Win *top, bool mouse, bool native);
void ActivateNext(Win *win);  // активность уходящего окна берёт владелец или следующее окно
void DropCapture(Win *win);
bool TrackFrame(Win &win, UINT message, WPARAM hit, LPARAM pos);  // перетаскивание рамки дочернего окна
LRESULT SysCommand(Win &win, WPARAM command, LPARAM lParam);
Win *FromWidget(const QWidget *widget);
Win *HitTest(Win *root, QPoint screen, bool skipDisabled);
void NativeReady(Win &win);         // у окна верхнего уровня появилось (или сменилось) настоящее
void ThemeTitle(Win &win);
int OpenMenus();                    // сколько меню сейчас открыто
void OpenBridge();                  // окно для проверок; в обычной работе его нет
void SetClipboardText(HWND owner, const std::wstring &text);
std::wstring ClipboardText(HWND owner);
void OpenAccess();                  // программы чтения с экрана: имена и значения для них
void ForgetFace(QWidget *widget);   // виджет только что получил своё окно
void Renamed(HWND wnd);             // программа сообщила, что о её окне теперь надо читать другое
void TellChanges();                 // раз в круг очереди
void Log(const char *format, ...);  // пишет только в проверках, в файл shell.log

// Меню
void ShowMenuBar(Win &win);
int MenuBarHeight(const Win &win, int width);
bool MenuBarKey(Win &win, wchar_t key);
bool MenuModeKey(UINT key, const QString &text, bool press);  // строка меню ждёт выбора с клавиатуры
void LeaveMenuMode();
void LayoutMenuBar(Win &win);

// Перевод между мирами
inline QRect Q(const RECT &r) { return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top); }
inline RECT R(const QRect &r) { return {r.left(), r.top(), r.left() + r.width(), r.top() + r.height()}; }
inline QPoint Q(POINT p) { return QPoint(p.x, p.y); }
inline LPARAM Pack(QPoint p) { return MAKELPARAM(static_cast<WORD>(p.x()), static_cast<WORD>(p.y())); }
inline QPoint Unpack(LPARAM l) { return QPoint(GET_X_LPARAM(l), GET_Y_LPARAM(l)); }
QPoint CursorPos();
inline QString S(const std::wstring &s) { return QString::fromWCharArray(s.c_str(), static_cast<int>(s.size())); }
inline QString S(const wchar_t *s) { return s ? QString::fromWCharArray(s) : QString(); }
inline std::wstring WS(const QString &s) { return s.toStdWString(); }
QRegion RegionOf(HRGN region);
HRGN MakeRgn(const QRegion &region);
QFont FontOf(HFONT font);
int FontHeight(HFONT font);
struct FontLines { int height, ascent; };
int BaseWidth(HFONT font);              // средняя ширина буквы — единица размеров диалогов
FontLines LinesOf(const QFont &font);  // высота строки и линия букв, как у программы
QCursor CursorOf(HCURSOR cursor);
QImage ImageOf(HICON icon);
QImage ImageOf(HBITMAP bitmap);
QImage ListImage(HIMAGELIST list, int index);
QSize ListImageSize(HIMAGELIST list);
QColor SysColor(int index);
QColor ColorOf(COLORREF color);
std::wstring StripMnemonic(const std::wstring &text);
wchar_t MnemonicOf(const std::wstring &text);

// Временное полотно для элементов, которые рисует владелец
class ScratchDC
{
public:
	explicit ScratchDC(QSize size);
	~ScratchDC();
	HDC dc = nullptr;
	QImage image;

private:
	std::unique_ptr<DrawContext> m_draw;
};
HDC MeasureDC();   // контекст без картинки: мерки шрифтов
void Blit(QPainter &p, QPoint at, const QImage &image, const QRect &part);

}  // namespace qs
