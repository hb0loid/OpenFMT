/*
 * core.cpp
 * --------
 * Purpose: Windows of the layer on Qt: handles, classes, creation and destruction, properties, relatives.
 * Authors: OpenFMT
 */

#include "qs.h"

#include <algorithm>

namespace qs
{

/////////////////////////////////////////////////////////////////////////////
// Handles

namespace
{

// 0x5153 в старших битах: у настоящих окон Windows они всегда нулевые
constexpr UINT_PTR HandleMark = 0x5153;

struct Slot
{
	Win *win = nullptr;
	WORD generation = 1;
};

std::vector<Slot> &Slots()
{
	// Место сразу под все: другие потоки проверяют номера, пока главный создаёт окна
	static std::vector<Slot> slots = []
	{
		std::vector<Slot> list;
		list.reserve(0x10000);
		list.emplace_back();  // нулевой не выдаётся
		return list;
	}();
	return slots;
}

std::vector<WORD> freeSlots;

HWND NewHandle(Win *win)
{
	auto &slots = Slots();
	size_t index = 0;
	// Освобождённые места переиспользуются не сразу: устаревший номер окна не должен указать на чужое
	if(freeSlots.size() > 256)
	{
		index = freeSlots.front();
		freeSlots.erase(freeSlots.begin());
	} else
	{
		index = slots.size();
		slots.emplace_back();
	}
	slots[index].win = win;
	return reinterpret_cast<HWND>((HandleMark << 48) | (static_cast<UINT_PTR>(slots[index].generation) << 16) | index);
}

void FreeHandle(HWND wnd)
{
	const size_t index = reinterpret_cast<UINT_PTR>(wnd) & 0xFFFF;
	Slot &slot = Slots()[index];
	slot.win = nullptr;
	slot.generation = static_cast<WORD>(slot.generation == 0xFFFF ? 1 : slot.generation + 1);
	freeSlots.push_back(static_cast<WORD>(index));
}

// Место среди соседей, больше — выше. Windows рисует соседей от верхнего к нижнему, и тот, кто не велит себя
// обходить (WS_CLIPSIBLINGS), ложится поверх уже нарисованных: у таких выше последний, у остальных — первый.
// Рамки групп всегда внизу, подписи — под элементами управления, а поднятые самой программой — выше всех.
std::pair<int, int> PlaceOf(const Win &win, int index)
{
	const int layer = win.control ? win.control->Layer() : 2;
	if(win.raised)
		return {4, -index};
	if(layer == 0)
		return {0, index};
	return (win.style & WS_CLIPSIBLINGS) ? std::pair(1, -index) : std::pair(layer + 1, index);
}

}  // namespace

void Restack(Win &win)
{
	if(!win.outer || !win.Child() || !win.parent)
		return;
	const auto &list = win.parent->children;
	const auto own = PlaceOf(win, static_cast<int>(std::find(list.begin(), list.end(), &win) - list.begin()));
	const Win *above = nullptr;
	std::pair<int, int> nearest;
	for(int i = 0; i < static_cast<int>(list.size()); i++)
	{
		const Win *other = list[i];
		if(other == &win || !other->outer || other->outer->parentWidget() != win.outer->parentWidget())
			continue;
		if(const auto place = PlaceOf(*other, i); place > own && (!above || place < nearest))
		{
			above = other;
			nearest = place;
		}
	}
	if(above)
		win.outer->stackUnder(above->outer);
	else
		win.outer->raise();
}

bool IsFake(HWND wnd) { return (reinterpret_cast<UINT_PTR>(wnd) >> 48) == HandleMark; }

HWND FromNumber(DWORD number) { return reinterpret_cast<HWND>((HandleMark << 48) | number); }

Win *W(HWND wnd)
{
	if(!IsFake(wnd))
		return nullptr;
	const UINT_PTR value = reinterpret_cast<UINT_PTR>(wnd);
	const size_t index = value & 0xFFFF;
	const auto &slots = Slots();
	if(index >= slots.size() || slots[index].generation != static_cast<WORD>(value >> 16))
		return nullptr;
	return slots[index].win;
}

Shared &G()
{
	static Shared *shared = new Shared;  // живёт до конца процесса
	return *shared;
}

/////////////////////////////////////////////////////////////////////////////
// Window tree

Win *Win::Top()
{
	Win *win = this;
	while(win->Child() && win->parent)
		win = win->parent;
	return win;
}

bool Win::Shown() const
{
	for(const Win *win = this; win; win = win->Child() ? win->parent : nullptr)
	{
		if(!win->Visible())
			return false;
		if(win->Child() && !win->parent)
			return false;
	}
	return true;
}

HWND Win::Native() const { return (outer && outer->isWindow() && outer->internalWinId()) ? reinterpret_cast<HWND>(outer->internalWinId()) : nullptr; }

QPoint Win::OuterOrigin() const
{
	if(Child() && parent)
		return parent->Origin() + rect.topLeft();
	// Спрятанное окно Qt двигает и растягивает по-настоящему только перед показом
	const HWND native = Native();
	if(!native || !::IsWindowVisible(native))
		return outer ? outer->geometry().topLeft() : rect.topLeft();
	POINT point{};
	::ClientToScreen(native, &point);
	return Q(point);
}

QPoint Win::Origin() const { return OuterOrigin() + client.topLeft(); }

bool Win::Contains(const Win *other) const
{
	for(; other; other = other->Child() ? other->parent : nullptr)
	{
		if(other == this)
			return true;
	}
	return false;
}

int Win::ScrollWidth(int bar) const { return Metric(bar == SB_VERT ? SM_CXVSCROLL : SM_CYHSCROLL); }

Win *FromWidget(const QWidget *widget)
{
	for(; widget; widget = widget->parentWidget())
	{
		const QVariant value = widget->property("qsWin");
		if(value.isValid())
			return W(reinterpret_cast<HWND>(static_cast<UINT_PTR>(value.toULongLong())));
	}
	return nullptr;
}

/////////////////////////////////////////////////////////////////////////////
// Classes

namespace
{

std::map<std::wstring, std::unique_ptr<Class>> &Classes()
{
	static auto *classes = new std::map<std::wstring, std::unique_ptr<Class>>;
	return *classes;
}

std::wstring Lower(std::wstring text)
{
	::CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
	return text;
}

ATOM nextAtom = 0xD000;

}  // namespace

Class *FindClass(LPCWSTR name)
{
	if(!name)
		return nullptr;
	if(IS_INTRESOURCE(name))
	{
		for(const auto &[key, cls] : Classes())
		{
			if(cls->atom == LOWORD(reinterpret_cast<UINT_PTR>(name)))
				return cls.get();
		}
		if(LOWORD(reinterpret_cast<UINT_PTR>(name)) == 0x8002)
			return FindClass(L"#32770");
		return nullptr;
	}
	const auto found = Classes().find(Lower(name));
	return found != Classes().end() ? found->second.get() : nullptr;
}

Class *AddClass(const Class &cls)
{
	auto copy = std::make_unique<Class>(cls);
	copy->atom = nextAtom++;
	Class *result = copy.get();
	Classes()[Lower(cls.name)] = std::move(copy);
	return result;
}

bool ClassIs(const Win *win, const wchar_t *name) { return win && !::lstrcmpiW(win->cls->name.c_str(), name); }

/////////////////////////////////////////////////////////////////////////////
// Hooks: программа и её основа ставят их для создания окон, смены фокуса и перевода надписей

namespace
{

struct Hook
{
	int kind;
	HOOKPROC proc;
	bool removed = false;
};

std::vector<std::unique_ptr<Hook>> hooks;

}  // namespace

bool HasHooks(int kind)
{
	return std::any_of(hooks.begin(), hooks.end(), [kind](const auto &hook) { return hook->kind == kind && !hook->removed; });
}

LRESULT CallHooks(int kind, int code, WPARAM wParam, LPARAM lParam)
{
	// Последний поставленный — первый; дальше он сам зовёт следующего
	for(size_t i = hooks.size(); i-- > 0;)
	{
		if(hooks[i]->kind == kind && !hooks[i]->removed)
			return hooks[i]->proc(code, wParam, lParam);
	}
	return 0;
}

/////////////////////////////////////////////////////////////////////////////
// Messages

LRESULT Send(Win *win, UINT message, WPARAM wParam, LPARAM lParam)
{
	if(!win || !win->alive)
		return 0;
	const Depth depth;
	const DpiScope scope(win);
	const HWND wnd = win->hwnd;
	const LRESULT result = win->proc(wnd, message, wParam, lParam);
	if(HasHooks(WH_CALLWNDPROCRET))
	{
		CWPRETSTRUCT done{result, lParam, wParam, message, wnd};
		CallHooks(WH_CALLWNDPROCRET, HC_ACTION, 0, reinterpret_cast<LPARAM>(&done));
	}
	return result;
}

void Bury(QWidget *widget)
{
	if(!widget)
		return;
	widget->hide();
	G().buried.push_back(widget);
}

bool Handling::Inside(const QWidget *widget)
{
	for(const Handling *entry = G().handling; entry; entry = entry->m_below)
	{
		for(const QObject *object = entry->m_widget; object; object = object->parent())
		{
			if(object == widget)
				return true;
		}
	}
	return false;
}

void ReleaseDead()
{
	Shared &g = G();
	// Сначала виджеты: они ещё могут обратиться к своим элементам. Программа может долго стоять
	// в цикле открытого окна, поэтому ждать, пока она выйдет изо всех обработчиков, они не должны.
	const auto buried = std::exchange(g.buried, {});
	for(const QPointer<QWidget> &widget : buried)
	{
		if(widget && Handling::Inside(widget))
			g.buried.push_back(widget);
		else
			delete widget.data();
	}
	if(g.depth > 0 || g.dead.empty())
		return;
	const auto dead = std::exchange(g.dead, {});
	for(Win *win : dead)
		delete win;
	// То, что откладывает сам Qt
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

/////////////////////////////////////////////////////////////////////////////
// Creation

namespace
{

void Link(Win &win, bool top)
{
	auto &list = win.Child() ? win.parent->children : G().tops;
	if(top)
		list.insert(list.begin(), &win);
	else
		list.push_back(&win);
}

void Unlink(Win &win)
{
	auto &list = (win.Child() && win.parent) ? win.parent->children : G().tops;
	list.erase(std::remove(list.begin(), list.end(), &win), list.end());
}

Qt::WindowFlags TopFlags(const Win &win)
{
	if(ClassIs(&win, TOOLTIPS_CLASSW))
		return Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus | ((win.style & (TTS_BALLOON | TTS_CLOSE)) ? Qt::WindowFlags() : Qt::WindowTransparentForInput);
	Qt::WindowFlags flags = (win.exStyle & WS_EX_TOOLWINDOW) ? Qt::Tool : (win.owner ? Qt::Dialog : Qt::Window);
	if((win.style & WS_CAPTION) != WS_CAPTION)
	{
		flags |= Qt::FramelessWindowHint;
		if(!(win.cls->style & CS_DROPSHADOW))
			flags |= Qt::NoDropShadowWindowHint;
	} else
	{
		flags |= Qt::CustomizeWindowHint | Qt::WindowTitleHint;
		if(win.style & WS_SYSMENU)
			flags |= Qt::WindowSystemMenuHint | Qt::WindowCloseButtonHint;
		if(win.style & WS_MINIMIZEBOX)
			flags |= Qt::WindowMinimizeButtonHint;
		if(win.style & WS_MAXIMIZEBOX)
			flags |= Qt::WindowMaximizeButtonHint;
		if(!(win.style & WS_THICKFRAME))
			flags |= Qt::MSWindowsFixedSizeDialogHint;
	}
	if(win.exStyle & WS_EX_TOPMOST)
		flags |= Qt::WindowStaysOnTopHint;
	if(win.exStyle & WS_EX_NOACTIVATE)
		flags |= Qt::WindowDoesNotAcceptFocus;
	return flags;
}

void MakeWidgets(Win &win)
{
	if(win.Child())
	{
		CalcFrame(win, true);
		QWidget *parent = win.parent->area;
		if(win.client == QRect(QPoint(), win.rect.size()) && !(win.style & (WS_HSCROLL | WS_VSCROLL)))
		{
			win.area = win.outer = MakeArea(win, parent);
		} else
		{
			win.outer = MakeOuter(win, parent, {});
			win.area = MakeArea(win, win.outer);
			win.area->show();
		}
		// Иначе Qt покажет его сам вместе с родителем
		win.outer->hide();
	} else
	{
		Win *owner = win.owner;
		const QRect wanted = win.rect;
		win.outer = MakeOuter(win, owner ? owner->outer : nullptr, TopFlags(win));
		win.outer->winId();  // настоящее окно нужно сразу: по нему считаются рамка и место
		win.outer->setGeometry(wanted.marginsRemoved(NativeFrame(win)));
		NativeReady(win);
		win.area = MakeArea(win, win.outer);
		win.area->show();
		if(!win.text.empty())
			SetTitle(win);
		ShowIcon(win);
		CalcFrame(win, true);
	}
	Arrange(win);
	Restack(win);
}

}  // namespace

}  // namespace qs

using namespace qs;

// Настоящее окно: только для сообщений (в него пишут другие программы, например мост плагинов)
// или внутри окна другой программы (плагин в отдельном процессе)
static HWND RealWindow(const Class &cls, DWORD exStyle, LPCWSTR text, DWORD style, const QRect &place, HWND parent, LPVOID param)
{
	WNDCLASSEXW real{sizeof(WNDCLASSEXW)};
	if(!::GetClassInfoExW(cls.instance, cls.name.c_str(), &real))
	{
		real = {sizeof(WNDCLASSEXW), cls.style, cls.proc, cls.classExtra, cls.wndExtra, cls.instance, nullptr, nullptr, nullptr, nullptr, cls.name.c_str(), nullptr};
		if(!::RegisterClassExW(&real))
			return nullptr;
	}
	return ::CreateWindowExW(exStyle, cls.name.c_str(), text, style, place.x(), place.y(), place.width(), place.height(), parent, nullptr, cls.instance, param);
}

HWND WINAPI QS_CreateWindowEx(DWORD exStyle, LPCWSTR className, LPCWSTR text, DWORD style, int x, int y, int cx, int cy, HWND parentWnd, HMENU menuOrID, HINSTANCE instance, LPVOID param)
{
	Init();
	Class *cls = FindClass(className);
	if(!cls)
	{
		Log("unknown class: %ls", IS_INTRESOURCE(className) ? L"(atom)" : className);
		return nullptr;
	}
	if(parentWnd == HWND_MESSAGE)
	{
#ifdef _WIN32
		return RealWindow(*cls, exStyle, text, style, QRect(), HWND_MESSAGE, param);
#else
		parentWnd = nullptr;  // обычное спрятанное: чужие программы здесь окнам не пишут
#endif
	}
	Win *parent = W(parentWnd);
	const bool child = (style & WS_CHILD) != 0;
	if(child && !parent)
	{
#ifdef _WIN32
		if(parentWnd && !IsFake(parentWnd))
			return RealWindow(*cls, exStyle, text, style, QRect(x, y, cx, cy), parentWnd, param);
#endif
		Log("no parent for a child of class %ls", cls->name.c_str());
		return nullptr;
	}

	Win *win = new Win;
	win->hwnd = NewHandle(win);
	win->cls = cls;
	win->proc = cls->proc;
	win->instance = instance;
	win->extra.resize(cls->wndExtra);
	if(!child && !(style & WS_POPUP))
		style |= WS_CAPTION | WS_CLIPSIBLINGS;
	win->style = style & ~WS_VISIBLE;
	win->exStyle = exStyle;
	if(child)
	{
		win->parent = parent;
		win->id = reinterpret_cast<UINT_PTR>(menuOrID);
	} else
	{
		win->owner = parent ? parent->Top() : nullptr;
		win->dpi = DpiOf(win->owner);  // точно станет известно, когда появится настоящее окно
		win->menu = menuOrID;
		if(!win->menu && !cls->menu.empty())
			win->menu = ::LoadMenuW(cls->instance, cls->menu.c_str());
	}
	if(x == CW_USEDEFAULT || cx == CW_USEDEFAULT)
	{
		RECT work{};
		::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
		const int width = work.right - work.left, height = work.bottom - work.top;
		if(x == CW_USEDEFAULT)
		{
			x = child ? 0 : work.left + width / 8;
			y = child ? 0 : work.top + height / 8;
		}
		if(cx == CW_USEDEFAULT)
		{
			cx = child ? 0 : width * 3 / 4;
			cy = child ? 0 : height * 3 / 4;
		}
	}
	win->rect = QRect(x, y, std::max(cx, 0), std::max(cy, 0));
	if(cls->control)
		win->control = cls->control(*win);
	Link(*win, !child);

	const Depth depth;
	const DpiScope scope(win);
	const HWND wnd = win->hwnd;
	CREATESTRUCTW cs{param, instance, menuOrID, parentWnd, cy, cx, y, x, static_cast<LONG>(style), text, className, exStyle};
	if(HasHooks(WH_CBT))
	{
		CBT_CREATEWNDW create{&cs, HWND_TOP};
		if(CallHooks(WH_CBT, HCBT_CREATEWND, reinterpret_cast<WPARAM>(wnd), reinterpret_cast<LPARAM>(&create)))
		{
			QS_DestroyWindow(wnd);
			return nullptr;
		}
	}
	if(!Send(win, WM_NCCREATE, 0, reinterpret_cast<LPARAM>(&cs)))
	{
		QS_DestroyWindow(wnd);
		return nullptr;
	}
	if(!W(wnd))
		return nullptr;
	MakeWidgets(*win);
	if(win->control)
		win->control->Created();
	if(win->menu && !child)
		ShowMenuBar(*win);
	if(Send(win, WM_CREATE, 0, reinterpret_cast<LPARAM>(&cs)) == -1)
	{
		QS_DestroyWindow(wnd);
		return nullptr;
	}
	if(!W(wnd))
		return nullptr;
	const QSize size = win->ClientSize();
	Send(win, WM_SIZE, SIZE_RESTORED, Pack(QPoint(size.width(), size.height())));
	if(!W(wnd))
		return nullptr;
	Send(win, WM_MOVE, 0, Pack(child ? win->rect.topLeft() + win->client.topLeft() : win->Origin()));
	if(child && !(win->exStyle & WS_EX_NOPARENTNOTIFY) && W(wnd))
		Send(win->parent, WM_PARENTNOTIFY, MAKEWPARAM(WM_CREATE, win->id), reinterpret_cast<LPARAM>(wnd));
	if(!W(wnd))
		return nullptr;
	if(style & WS_VISIBLE)
		QS_ShowWindow(wnd, (style & WS_MAXIMIZE) ? SW_SHOWMAXIMIZED : (style & WS_MINIMIZE) ? SW_SHOWMINIMIZED : (child ? SW_SHOWNA : SW_SHOW));
	return W(wnd) ? wnd : nullptr;
}

/////////////////////////////////////////////////////////////////////////////
// Destruction

namespace
{

void SendDestroy(Win *win)
{
	const HWND wnd = win->hwnd;
	win->destroying = true;
	if(G().capture == win)
		DropCapture(nullptr);
	if(G().mouse == win)
		G().mouse = nullptr;
	Send(win, WM_DESTROY);
	if(!W(wnd))
		return;
	const std::vector<Win *> children = win->children;
	for(Win *child : children)
	{
		if(std::find(win->children.begin(), win->children.end(), child) != win->children.end())
			SendDestroy(child);
	}
}

void FreeWindow(Win *win)
{
	while(!win->children.empty())
		FreeWindow(win->children.front());
	Shared &g = G();
	if(g.focus == win)
		g.focus = nullptr;
	if(g.active == win)
		g.active = nullptr;
	Send(win, WM_NCDESTROY);
	const HWND wnd = win->hwnd;
	if(!win->alive)
		return;
	win->alive = false;
	Unlink(*win);
	PurgeQueue(wnd);
	if(win->dropTarget)
		std::exchange(win->dropTarget, nullptr)->Release();
	if(!win->Child() && win->menu)
		::DestroyMenu(std::exchange(win->menu, nullptr));
	if(win->control)
		g.dead.push_back(win), win->control->font = nullptr;
	else
		g.dead.push_back(win);
	// Виджет, возможно, сейчас сам обрабатывает событие: удалится, когда программа вернётся к очереди
	if(win->outer)
	{
		if(g.cursorTarget == win->area || g.cursorTarget == win->outer)
			g.cursorTarget = nullptr;
		win->outer->setProperty("qsWin", QVariant());
		if(win->area)
			win->area->setProperty("qsWin", QVariant());
		// Внутренние окна уйдут вместе с тем, в котором стоят
		if(!win->Child() || !win->parent || !win->parent->destroying)
			Bury(win->outer);
	}
	win->outer = win->area = nullptr;
	win->menuBar = nullptr;
	win->scroll[0].bar = win->scroll[1].bar = nullptr;
	win->parent = win->owner = nullptr;
	FreeHandle(wnd);
}

}  // namespace

BOOL WINAPI QS_DestroyWindow(HWND wnd)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::DestroyWindow(wnd);
	if(win->destroying)
		return FALSE;
	{
		const Depth depth;
		// Сначала уходят окна, которыми владеет это
		if(!win->Child())
		{
			for(;;)
			{
				const auto &tops = G().tops;
				const auto owned = std::find_if(tops.begin(), tops.end(), [win](const Win *top) { return top->owner == win && !top->destroying; });
				if(owned == tops.end())
					break;
				const HWND other = (*owned)->hwnd;
				QS_DestroyWindow(other);
				if(W(other))
					break;
			}
			if(!W(wnd))
				return TRUE;
		} else if(!(win->exStyle & WS_EX_NOPARENTNOTIFY) && win->parent)
		{
			Send(win->parent, WM_PARENTNOTIFY, MAKEWPARAM(WM_DESTROY, win->id), reinterpret_cast<LPARAM>(wnd));
			if(!W(wnd))
				return TRUE;
		}
		if(win->Visible())
		{
			if(win->Child())
				QS_ShowWindow(wnd, SW_HIDE);
			else
				QS_SetWindowPos(wnd, nullptr, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER);
			if(!W(wnd))
				return TRUE;
		} else if(G().active == win)
		{
			ActivateNext(win);
			if(!W(wnd))
				return TRUE;
		}
		if(G().focus && win->Contains(G().focus))
			ChangeFocus(win->Child() && win->parent && win->parent->Shown() ? win->parent : nullptr);
		if(!W(wnd))
			return TRUE;
		SendDestroy(win);
		if(W(wnd))
			FreeWindow(win);
	}
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Classes

ATOM WINAPI QS_RegisterClassEx(const WNDCLASSEXW *source)
{
	Init();
	if(FindClass(source->lpszClassName))
	{
		::SetLastError(ERROR_CLASS_ALREADY_EXISTS);
		return 0;
	}
	Class cls;
	cls.name = source->lpszClassName;
	cls.style = source->style;
	cls.proc = source->lpfnWndProc;
	cls.classExtra = source->cbClsExtra;
	cls.wndExtra = source->cbWndExtra;
	cls.instance = source->hInstance;
	cls.icon = source->hIcon;
	cls.smallIcon = source->hIconSm;
	cls.cursor = source->hCursor;
	cls.brush = source->hbrBackground;
	if(source->lpszMenuName && !IS_INTRESOURCE(source->lpszMenuName))
		cls.menu = source->lpszMenuName;
	return AddClass(cls)->atom;
}

ATOM WINAPI QS_RegisterClass(const WNDCLASSW *source)
{
	const WNDCLASSEXW cls{sizeof(WNDCLASSEXW), source->style, source->lpfnWndProc, source->cbClsExtra, source->cbWndExtra, source->hInstance, source->hIcon, source->hCursor, source->hbrBackground, source->lpszMenuName, source->lpszClassName, nullptr};
	return QS_RegisterClassEx(&cls);
}

BOOL WINAPI QS_UnregisterClass(LPCWSTR name, HINSTANCE) { return FindClass(name) != nullptr; }

BOOL WINAPI QS_GetClassInfo(HINSTANCE, LPCWSTR name, LPWNDCLASSW result)
{
	Init();
	const Class *cls = FindClass(name);
	if(!cls)
		return FALSE;
	*result = {cls->style, cls->proc, cls->classExtra, cls->wndExtra, cls->instance, cls->icon, cls->cursor, cls->brush, nullptr, cls->name.c_str()};
	return TRUE;
}

int WINAPI QS_GetClassName(HWND wnd, LPWSTR name, int size)
{
	const Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::GetClassNameW(wnd, name, size);
	if(size <= 0)
		return 0;
	::lstrcpynW(name, win->cls->name.c_str(), size);
	return ::lstrlenW(name);
}

ULONG_PTR WINAPI QS_GetClassLongPtr(HWND wnd, int index)
{
	const Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::GetClassLongPtrW(wnd, index);
	switch(index)
	{
	case GCLP_HBRBACKGROUND: return reinterpret_cast<ULONG_PTR>(win->cls->brush);
	case GCLP_HCURSOR: return reinterpret_cast<ULONG_PTR>(win->cls->cursor);
	case GCLP_HICON: return reinterpret_cast<ULONG_PTR>(win->cls->icon);
	case GCLP_HICONSM: return reinterpret_cast<ULONG_PTR>(win->cls->smallIcon);
	case GCLP_HMODULE: return reinterpret_cast<ULONG_PTR>(win->cls->instance);
	case GCLP_WNDPROC: return reinterpret_cast<ULONG_PTR>(win->cls->proc);
	case GCL_STYLE: return win->cls->style;
	case GCL_CBWNDEXTRA: return win->cls->wndExtra;
	case GCW_ATOM: return win->cls->atom;
	default: return 0;
	}
}

ULONG_PTR WINAPI QS_SetClassLongPtr(HWND wnd, int index, LONG_PTR value)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::SetClassLongPtrW(wnd, index, value);
	const ULONG_PTR old = QS_GetClassLongPtr(wnd, index);
	switch(index)
	{
	case GCLP_HBRBACKGROUND: win->cls->brush = reinterpret_cast<HBRUSH>(value); break;
	case GCLP_HCURSOR: win->cls->cursor = reinterpret_cast<HCURSOR>(value); break;
	case GCLP_HICON: win->cls->icon = reinterpret_cast<HICON>(value); break;
	case GCLP_HICONSM: win->cls->smallIcon = reinterpret_cast<HICON>(value); break;
	case GCL_STYLE: win->cls->style = static_cast<UINT>(value); break;
	}
	return old;
}

/////////////////////////////////////////////////////////////////////////////
// Properties

LONG_PTR WINAPI QS_GetWindowLongPtr(HWND wnd, int index)
{
	const Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::GetWindowLongPtrW(wnd, index);
	switch(index)
	{
	case GWL_STYLE: return static_cast<LONG>(win->style);
	case GWL_EXSTYLE: return static_cast<LONG>(win->exStyle);
	case GWLP_ID: return static_cast<LONG_PTR>(win->id);
	case GWLP_USERDATA: return win->userData;
	case GWLP_WNDPROC: return reinterpret_cast<LONG_PTR>(win->proc);
	case GWLP_HINSTANCE: return reinterpret_cast<LONG_PTR>(win->instance);
	case GWLP_HWNDPARENT: return reinterpret_cast<LONG_PTR>(win->Child() ? (win->parent ? win->parent->hwnd : nullptr) : (win->owner ? win->owner->hwnd : nullptr));
	}
	if(index >= 0 && index + sizeof(LONG_PTR) <= win->extra.size())
	{
		LONG_PTR value = 0;
		memcpy(&value, win->extra.data() + index, sizeof(value));
		return value;
	}
	return 0;
}

LONG_PTR WINAPI QS_SetWindowLongPtr(HWND wnd, int index, LONG_PTR value)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::SetWindowLongPtrW(wnd, index, value);
	const LONG_PTR old = QS_GetWindowLongPtr(wnd, index);
	switch(index)
	{
	case GWL_STYLE:
	case GWL_EXSTYLE:
	{
		STYLESTRUCT change{static_cast<DWORD>(old), static_cast<DWORD>(value)};
		Send(win, WM_STYLECHANGING, index, reinterpret_cast<LPARAM>(&change));
		if(!W(wnd))
			return old;
		if(index == GWL_STYLE)
		{
			win->style = change.styleNew;
			if((change.styleOld ^ change.styleNew) & WS_VISIBLE)
				SyncVisible(*win);
		} else
		{
			win->exStyle = change.styleNew;
		}
		if(win->control && change.styleOld != change.styleNew)
			win->control->StyleChanged(change.styleOld);
		Send(win, WM_STYLECHANGED, index, reinterpret_cast<LPARAM>(&change));
		return old;
	}
	case GWLP_ID: win->id = static_cast<UINT_PTR>(value); return old;
	case GWLP_USERDATA: win->userData = value; return old;
	case GWLP_WNDPROC: win->proc = reinterpret_cast<WNDPROC>(value); return old;
	case GWLP_HINSTANCE: win->instance = reinterpret_cast<HINSTANCE>(value); return old;
	case GWLP_HWNDPARENT:
		if(!win->Child())
			win->owner = W(reinterpret_cast<HWND>(value));
		return old;
	}
	if(index >= 0 && index + sizeof(LONG_PTR) <= win->extra.size())
		memcpy(win->extra.data() + index, &value, sizeof(value));
	return old;
}

LONG WINAPI QS_GetWindowLong(HWND wnd, int index) { return IsFake(wnd) ? static_cast<LONG>(QS_GetWindowLongPtr(wnd, index)) : ::GetWindowLongW(wnd, index); }

LONG WINAPI QS_SetWindowLong(HWND wnd, int index, LONG value) { return IsFake(wnd) ? static_cast<LONG>(QS_SetWindowLongPtr(wnd, index, value)) : ::SetWindowLongW(wnd, index, value); }

BOOL WINAPI QS_SetProp(HWND wnd, LPCWSTR name, HANDLE data)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::SetPropW(wnd, name, data);
	win->props[IS_INTRESOURCE(name) ? std::to_wstring(LOWORD(reinterpret_cast<UINT_PTR>(name))) : name] = data;
	return TRUE;
}

HANDLE WINAPI QS_GetProp(HWND wnd, LPCWSTR name)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? nullptr : ::GetPropW(wnd, name);
	const auto found = win->props.find(IS_INTRESOURCE(name) ? std::to_wstring(LOWORD(reinterpret_cast<UINT_PTR>(name))) : name);
	return found != win->props.end() ? found->second : nullptr;
}

HANDLE WINAPI QS_RemoveProp(HWND wnd, LPCWSTR name)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? nullptr : ::RemovePropW(wnd, name);
	const HANDLE old = QS_GetProp(wnd, name);
	win->props.erase(IS_INTRESOURCE(name) ? std::to_wstring(LOWORD(reinterpret_cast<UINT_PTR>(name))) : name);
	return old;
}

BOOL WINAPI QS_IsWindow(HWND wnd) { return IsFake(wnd) ? W(wnd) != nullptr : ::IsWindow(wnd); }

BOOL WINAPI QS_IsWindowVisible(HWND wnd)
{
	const Win *win = W(wnd);
	return win ? win->Shown() : (!IsFake(wnd) && ::IsWindowVisible(wnd));
}

BOOL WINAPI QS_IsWindowEnabled(HWND wnd)
{
	const Win *win = W(wnd);
	return win ? win->Enabled() : (!IsFake(wnd) && ::IsWindowEnabled(wnd));
}

BOOL WINAPI QS_IsIconic(HWND wnd)
{
	const Win *win = W(wnd);
	return win ? (win->style & WS_MINIMIZE) != 0 : (!IsFake(wnd) && ::IsIconic(wnd));
}

BOOL WINAPI QS_IsZoomed(HWND wnd)
{
	const Win *win = W(wnd);
	return win ? (win->style & WS_MAXIMIZE) != 0 : (!IsFake(wnd) && ::IsZoomed(wnd));
}

BOOL WINAPI QS_EnableWindow(HWND wnd, BOOL enable)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::EnableWindow(wnd, enable);
	const BOOL wasDisabled = !win->Enabled();
	if(wasDisabled == !enable)
		return wasDisabled;
	if(!enable)
	{
		Send(win, WM_CANCELMODE);
		if(!W(wnd))
			return wasDisabled;
		win->style |= WS_DISABLED;
	} else
	{
		win->style &= ~WS_DISABLED;
	}
	if(HWND native = win->Native())
		::EnableWindow(native, enable);
	if(win->control)
		win->control->EnabledChanged();
	if(!enable && G().focus && win->Contains(G().focus))
		ChangeFocus(nullptr);
	if(W(wnd))
		Send(win, WM_ENABLE, enable ? TRUE : FALSE);
	return wasDisabled;
}

DWORD WINAPI QS_GetWindowThreadProcessId(HWND wnd, LPDWORD process)
{
	if(!W(wnd))
		return IsFake(wnd) ? 0 : ::GetWindowThreadProcessId(wnd, process);
	if(process)
		*process = ::GetCurrentProcessId();
	return G().thread;
}

/////////////////////////////////////////////////////////////////////////////
// Text

BOOL WINAPI QS_SetWindowText(HWND wnd, LPCWSTR text)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::SetWindowTextW(wnd, text);
	return static_cast<BOOL>(QS_SendMessage(wnd, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text)));
}

BOOL WINAPI QS_SetWindowTextA(HWND wnd, LPCSTR text)
{
	const int size = ::MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
	std::wstring wide(std::max(size, 1), 0);
	::MultiByteToWideChar(CP_ACP, 0, text, -1, wide.data(), size);
	return QS_SetWindowText(wnd, wide.c_str());
}

int WINAPI QS_GetWindowText(HWND wnd, LPWSTR text, int size)
{
	if(!IsFake(wnd))
		return ::GetWindowTextW(wnd, text, size);
	if(size <= 0 || !text)
		return 0;
	*text = 0;
	return static_cast<int>(QS_SendMessage(wnd, WM_GETTEXT, size, reinterpret_cast<LPARAM>(text)));
}

int WINAPI QS_GetWindowTextLength(HWND wnd) { return IsFake(wnd) ? static_cast<int>(QS_SendMessage(wnd, WM_GETTEXTLENGTH, 0, 0)) : ::GetWindowTextLengthW(wnd); }

int WINAPI QS_GetWindowTextA(HWND wnd, LPSTR text, int size)
{
	if(!IsFake(wnd))
		return ::GetWindowTextA(wnd, text, size);
	std::wstring wide(QS_GetWindowTextLength(wnd) + 1, 0);
	QS_GetWindowText(wnd, wide.data(), static_cast<int>(wide.size()));
	if(size <= 0)
		return 0;
	std::string narrow(wide.size() * 4, 0);
	const int length = ::WideCharToMultiByte(CP_ACP, 0, wide.c_str(), -1, narrow.data(), static_cast<int>(narrow.size()), nullptr, nullptr);
	::lstrcpynA(text, narrow.c_str(), std::min(size, std::max(length, 1)));
	return ::lstrlenA(text);
}

int WINAPI QS_GetWindowTextLengthA(HWND wnd) { return IsFake(wnd) ? QS_GetWindowTextLength(wnd) * 2 : ::GetWindowTextLengthA(wnd); }

/////////////////////////////////////////////////////////////////////////////
// Relatives

BOOL WINAPI QS_IsChild(HWND parent, HWND wnd)
{
	const Win *p = W(parent), *c = W(wnd);
	if(p && c)
		return p != c && p->Contains(c);
	if(p && !IsFake(wnd))
	{
		// Настоящее окно внутри нашего: редактор плагина
		const HWND native = const_cast<Win *>(p)->Top()->Native();
		return native && ::IsChild(native, wnd) && p->area && p->area->internalWinId() && ::IsChild(reinterpret_cast<HWND>(p->area->internalWinId()), wnd);
	}
	return (!IsFake(parent) && !IsFake(wnd)) ? ::IsChild(parent, wnd) : FALSE;
}

HWND WINAPI QS_GetParent(HWND wnd)
{
	const Win *win = W(wnd);
	if(!win)
	{
		if(IsFake(wnd))
			return nullptr;
		const HWND parent = ::GetParent(wnd);
		// Подняться от настоящего окна к нашему
		if(QWidget *widget = parent ? QWidget::find(reinterpret_cast<WId>(parent)) : nullptr)
		{
			if(Win *ours = FromWidget(widget))
				return ours->hwnd;
		}
		return parent;
	}
	if(win->Child())
		return win->parent ? win->parent->hwnd : nullptr;
	return (win->style & WS_POPUP) && win->owner ? win->owner->hwnd : nullptr;
}

HWND WINAPI QS_SetParent(HWND wnd, HWND parentWnd)
{
	Win *win = W(wnd), *parent = W(parentWnd);
	if(!win)
		return ::SetParent(wnd, parentWnd);
	const HWND old = QS_GetParent(wnd);
	if(!parent || !win->Child() || win->parent == parent)
		return old;
	const bool visible = win->Visible();
	Unlink(*win);
	win->parent = parent;
	Link(*win, true);
	win->raised = true;
	win->outer->setParent(parent->area);
	win->outer->setGeometry(win->rect);
	Restack(*win);
	if(visible)
		win->outer->show();
	return old;
}

HWND WINAPI QS_GetTopWindow(HWND wnd) { return QS_GetWindow(wnd, GW_CHILD); }

HWND WINAPI QS_GetWindow(HWND wnd, UINT command)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? nullptr : ::GetWindow(wnd, command);
	if(command == GW_CHILD)
	{
		if(!win->children.empty())
			return win->children.front()->hwnd;
		if(win->area && win->area->internalWinId() && win->area->testAttribute(Qt::WA_NativeWindow))
			return ::GetWindow(reinterpret_cast<HWND>(win->area->internalWinId()), GW_CHILD);
		return nullptr;
	}
	if(command == GW_OWNER)
		return win->owner ? win->owner->hwnd : nullptr;
	if(command == GW_ENABLEDPOPUP)
	{
		for(Win *top : G().tops)
		{
			if(top->owner == win && top->Visible() && top->Enabled())
				return top->hwnd;
		}
		return wnd;
	}
	const auto &list = (win->Child() && win->parent) ? win->parent->children : G().tops;
	const auto place = std::find(list.begin(), list.end(), win);
	if(place == list.end())
		return nullptr;
	switch(command)
	{
	case GW_HWNDFIRST: return list.front()->hwnd;
	case GW_HWNDLAST: return list.back()->hwnd;
	case GW_HWNDNEXT: return place + 1 != list.end() ? (*(place + 1))->hwnd : nullptr;
	case GW_HWNDPREV: return place != list.begin() ? (*(place - 1))->hwnd : nullptr;
	default: return nullptr;
	}
}

HWND WINAPI QS_GetAncestor(HWND wnd, UINT flags)
{
	Win *win = W(wnd);
	if(!win)
	{
		if(IsFake(wnd))
			return nullptr;
		const HWND root = ::GetAncestor(wnd, flags);
		if(QWidget *widget = (root && root != wnd) ? QWidget::find(reinterpret_cast<WId>(root)) : nullptr)
		{
			if(Win *ours = FromWidget(widget))
				return ours->hwnd;
		}
		return root;
	}
	switch(flags)
	{
	case GA_PARENT: return win->Child() ? (win->parent ? win->parent->hwnd : nullptr) : ::GetDesktopWindow();
	case GA_ROOT: return win->Top()->hwnd;
	case GA_ROOTOWNER:
	{
		Win *top = win->Top();
		while(top->owner)
			top = top->owner->Top();
		return top->hwnd;
	}
	default: return nullptr;
	}
}

HWND WINAPI QS_GetLastActivePopup(HWND wnd)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? wnd : ::GetLastActivePopup(wnd);
	for(Win *top : G().tops)
	{
		if(!top->Visible() || top == win || !(top->style & (WS_CAPTION | WS_POPUP)) || ClassIs(top, TOOLTIPS_CLASSW))
			continue;
		for(const Win *owner = top->owner; owner; owner = owner->owner)
		{
			if(owner == win)
				return top->hwnd;
		}
	}
	return wnd;
}

namespace
{

bool EnumTree(const Win *win, WNDENUMPROC proc, LPARAM lParam)
{
	std::vector<HWND> list;
	for(const Win *child : win->children)
		list.push_back(child->hwnd);
	for(const HWND child : list)
	{
		if(!W(child))
			continue;
		if(!proc(child, lParam))
			return false;
		if(const Win *still = W(child); still && !EnumTree(still, proc, lParam))
			return false;
	}
	return true;
}

}  // namespace

BOOL WINAPI QS_EnumChildWindows(HWND parent, WNDENUMPROC proc, LPARAM lParam)
{
	const Win *win = W(parent);
	if(!win)
		return IsFake(parent) ? FALSE : ::EnumChildWindows(parent, proc, lParam);
	const Depth depth;
	EnumTree(win, proc, lParam);
	return TRUE;
}

BOOL WINAPI QS_EnumThreadWindows(DWORD thread, WNDENUMPROC proc, LPARAM lParam)
{
	if(thread != G().thread)
		return ::EnumThreadWindows(thread, proc, lParam);
	std::vector<HWND> list;
	for(const Win *top : G().tops)
		list.push_back(top->hwnd);
	for(const HWND top : list)
	{
		if(W(top) && !proc(top, lParam))
			return FALSE;
	}
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Points

BOOL WINAPI QS_GetWindowRect(HWND wnd, LPRECT rect)
{
	const Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::GetWindowRect(wnd, rect);
#ifdef _WIN32
	const HWND native = win->Child() ? nullptr : win->Native();
	if(native && ::IsWindowVisible(native))
		return ::GetWindowRect(native, rect);
#endif
	if(!win->Child())
		*rect = R(win->outer ? win->outer->geometry().marginsAdded(NativeFrame(*win)) : win->rect);
	else
		*rect = R(QRect(win->OuterOrigin(), win->rect.size()));
	return TRUE;
}

BOOL WINAPI QS_GetClientRect(HWND wnd, LPRECT rect)
{
	const Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::GetClientRect(wnd, rect);
	*rect = {0, 0, win->client.width(), win->client.height()};
	return TRUE;
}

BOOL WINAPI QS_ClientToScreen(HWND wnd, LPPOINT point)
{
	const Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::ClientToScreen(wnd, point);
	const QPoint origin = win->Origin();
	point->x += origin.x();
	point->y += origin.y();
	return TRUE;
}

BOOL WINAPI QS_ScreenToClient(HWND wnd, LPPOINT point)
{
	const Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::ScreenToClient(wnd, point);
	const QPoint origin = win->Origin();
	point->x -= origin.x();
	point->y -= origin.y();
	return TRUE;
}

int WINAPI QS_MapWindowPoints(HWND from, HWND to, LPPOINT points, UINT count)
{
	POINT a{}, b{};
	if(from)
		QS_ClientToScreen(from, &a);
	if(to)
		QS_ClientToScreen(to, &b);
	const int dx = a.x - b.x, dy = a.y - b.y;
	for(UINT i = 0; i < count; i++)
	{
		points[i].x += dx;
		points[i].y += dy;
	}
	return MAKELONG(dx, dy);
}

namespace qs
{

// Какое окно под точкой экрана. Прозрачные для мыши пропускаются.
Win *HitTest(Win *root, QPoint screen, bool skipDisabled)
{
	if(!root->Visible() || (skipDisabled && !root->Enabled()))
		return nullptr;
	const QPoint inside = screen - root->OuterOrigin();
	const QSize size = root->Child() ? root->rect.size() : (root->outer ? root->outer->size() : QSize());
	if(!QRect(QPoint(), size).contains(inside))
		return nullptr;
	if(root->client.contains(inside))
	{
		const std::vector<Win *> children = root->children;
		for(Win *child : children)
		{
			if(Win *found = HitTest(child, screen, skipDisabled))
				return found;
		}
	}
	if(root->control && root->control->MouseTransparent())
		return nullptr;
	return root;
}

}  // namespace qs

HWND WINAPI QS_WindowFromPoint(POINT point)
{
	HWND real = ::WindowFromPoint(point);
	QWidget *widget = real ? QWidget::find(reinterpret_cast<WId>(real)) : nullptr;
	Win *top = widget ? FromWidget(widget) : nullptr;
	if(!top)
		return real;
	Win *found = HitTest(top->Top(), Q(point), false);
	return found ? found->hwnd : top->hwnd;
}

HWND WINAPI QS_ChildWindowFromPointEx(HWND parent, POINT point, UINT flags)
{
	const Win *win = W(parent);
	if(!win)
		return IsFake(parent) ? nullptr : ::ChildWindowFromPointEx(parent, point, flags);
	if(!QRect(QPoint(), win->client.size()).contains(Q(point)))
		return nullptr;
	for(const Win *child : win->children)
	{
		if(((flags & CWP_SKIPINVISIBLE) && !child->Visible()) || ((flags & CWP_SKIPDISABLED) && !child->Enabled()) || ((flags & CWP_SKIPTRANSPARENT) && (child->exStyle & WS_EX_TRANSPARENT)))
			continue;
		if(child->rect.contains(Q(point)))
			return child->hwnd;
	}
	return parent;
}

HWND WINAPI QS_ChildWindowFromPoint(HWND parent, POINT point) { return QS_ChildWindowFromPointEx(parent, point, CWP_ALL); }

/////////////////////////////////////////////////////////////////////////////
// Hooks

HHOOK WINAPI QS_SetWindowsHookEx(int kind, HOOKPROC proc, HINSTANCE module, DWORD thread)
{
	if(kind != WH_CBT && kind != WH_CALLWNDPROCRET && kind != WH_CALLWNDPROC)
		return ::SetWindowsHookExW(kind, proc, module, thread);
	hooks.push_back(std::make_unique<Hook>(Hook{kind, proc}));
	return reinterpret_cast<HHOOK>(hooks.back().get());
}

BOOL WINAPI QS_UnhookWindowsHookEx(HHOOK hook)
{
	for(auto &entry : hooks)
	{
		if(entry.get() == reinterpret_cast<Hook *>(hook))
		{
			entry->removed = true;
			if(G().depth == 0)
				hooks.erase(std::remove_if(hooks.begin(), hooks.end(), [](const auto &item) { return item->removed; }), hooks.end());
			return TRUE;
		}
	}
	return ::UnhookWindowsHookEx(hook);
}

LRESULT WINAPI QS_CallNextHookEx(HHOOK hook, int code, WPARAM wParam, LPARAM lParam)
{
	for(size_t i = 0; i < hooks.size(); i++)
	{
		if(hooks[i].get() != reinterpret_cast<Hook *>(hook))
			continue;
		for(size_t next = i; next-- > 0;)
		{
			if(hooks[next]->kind == hooks[i]->kind && !hooks[next]->removed)
				return hooks[next]->proc(code, wParam, lParam);
		}
		return 0;
	}
	return ::CallNextHookEx(hook, code, wParam, lParam);
}

/////////////////////////////////////////////////////////////////////////////
// Subclassing by comctl32 functions

namespace
{

struct SubclassCall
{
	Win *win;
	size_t index;
};
std::vector<SubclassCall> subclassCalls;
std::map<Win *, WNDPROC> subclassOriginal;

LRESULT CALLBACK SubclassProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	Win *win = W(wnd);
	if(!win)
		return 0;
	subclassCalls.push_back({win, win->subclasses.size()});
	const LRESULT result = QS_DefSubclassProc(wnd, message, wParam, lParam);
	subclassCalls.pop_back();
	if(message == WM_NCDESTROY)
		subclassOriginal.erase(win);
	return result;
}

}  // namespace

BOOL WINAPI QS_SetWindowSubclass(HWND wnd, SUBCLASSPROC proc, UINT_PTR id, DWORD_PTR data)
{
	Win *win = W(wnd);
	if(!win)
		return ::SetWindowSubclass(wnd, proc, id, data);
	for(auto &entry : win->subclasses)
	{
		if(entry.proc == proc && entry.id == id)
		{
			entry.data = data;
			return TRUE;
		}
	}
	// Однажды поставленная процедура остаётся до конца окна: после неё могли встать другие
	if(subclassOriginal.find(win) == subclassOriginal.end())
	{
		subclassOriginal[win] = win->proc;
		win->proc = SubclassProc;
	}
	win->subclasses.push_back({proc, id, data});
	return TRUE;
}

BOOL WINAPI QS_RemoveWindowSubclass(HWND wnd, SUBCLASSPROC proc, UINT_PTR id)
{
	Win *win = W(wnd);
	if(!win)
		return ::RemoveWindowSubclass(wnd, proc, id);
	auto &list = win->subclasses;
	const auto place = std::find_if(list.begin(), list.end(), [&](const Subclass &entry) { return entry.proc == proc && entry.id == id; });
	if(place == list.end())
		return FALSE;
	list.erase(place);
	return TRUE;
}

LRESULT WINAPI QS_DefSubclassProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::DefSubclassProc(wnd, message, wParam, lParam);
	if(!subclassCalls.empty() && subclassCalls.back().win == win)
	{
		SubclassCall &call = subclassCalls.back();
		const size_t saved = call.index;
		call.index = std::min(call.index, win->subclasses.size());
		if(call.index > 0)
		{
			const Subclass entry = win->subclasses[--call.index];
			const LRESULT result = entry.proc(wnd, message, wParam, lParam, entry.id, entry.data);
			subclassCalls.back().index = saved;
			return result;
		}
		call.index = saved;
	}
	const auto original = subclassOriginal.find(win);
	return original != subclassOriginal.end() ? original->second(wnd, message, wParam, lParam) : QS_DefWindowProc(wnd, message, wParam, lParam);
}

LRESULT WINAPI QS_CallWindowProc(WNDPROC proc, HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if(!IsFake(wnd))
		return ::CallWindowProcW(proc, wnd, message, wParam, lParam);
	const DpiScope scope(W(wnd));
	return proc(wnd, message, wParam, lParam);
}

int WINAPI QS_SetWindowRgn(HWND wnd, HRGN region, BOOL redraw)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? 0 : ::SetWindowRgn(wnd, region, redraw);
	if(win->outer)
	{
		if(region)
			win->outer->setMask(RegionOf(region));
		else
			win->outer->clearMask();
	}
	if(region)
		QS_DeleteObject(region);
	return 1;
}

BOOL WINAPI QS_GetGUIThreadInfo(DWORD thread, PGUITHREADINFO info)
{
	if(!::GetGUIThreadInfo(thread, info))
		return FALSE;
	if(thread == 0 || thread == G().thread)
	{
		if(OpenMenus() > 0)
			info->flags |= GUI_INMENUMODE | GUI_POPUPMENUMODE;
		info->hwndActive = QS_GetActiveWindow();
		info->hwndFocus = QS_GetFocus();
		info->hwndCapture = QS_GetCapture();
	}
	return TRUE;
}
