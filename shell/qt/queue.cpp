/*
 * queue.cpp
 * ---------
 * Purpose: Message queue, timers and sending between threads, next to the event loop of Qt.
 * Authors: OpenFMT
 */

#include "qs.h"
#include "theme.h"
#include "widgets.h"

#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QSemaphore>
#include <QtCore/QtPlugin>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>
#include <QtGui/QStyleHints>

#include <atomic>
#include <deque>
#include <mutex>

#ifdef _WIN32
Q_IMPORT_PLUGIN(QWindowsIntegrationPlugin)
#endif

namespace qs
{

namespace
{

struct Timer
{
	HWND wnd;
	UINT_PTR id;
	TIMERPROC proc;
	int qt = 0;
	bool due = false;
};

std::mutex queueLock;
std::deque<MSG> queue;
std::atomic<bool> wakePosted = false;
bool quitPosted = false;
int quitCode = 0;
int loopDepth = 0;              // вложенность вызовов окон в момент, когда наш цикл отдал управление Qt
std::vector<std::unique_ptr<Timer>> timers;
UINT_PTR nextTimer = 0x7000;
QElapsedTimer sinceEvents;
const QKeyEvent *currentKey = nullptr;

constexpr auto Wake = static_cast<QEvent::Type>(QEvent::User + 1);

void WakeUp()
{
	if(!wakePosted.exchange(true))
		QCoreApplication::postEvent(G().pump, new QEvent(Wake), Qt::HighEventPriority);
}

bool Matches(const MSG &msg, HWND wnd, UINT first, UINT last)
{
	if(wnd && msg.hwnd != wnd)
	{
		const Win *root = W(wnd), *target = W(msg.hwnd);
		if(!root || !target || !root->Contains(target))
			return false;
	}
	return (!first && !last) || (msg.message >= first && msg.message <= last);
}

// Кто смотрит сообщение раньше окна: программа, а в окне-вопросе — только обход его кнопок
bool Filtered(MSG &msg)
{
	const Shared &g = G();
	if(g.systemLoop)
		return g.loopDialog && QS_IsDialogMessage(g.loopDialog, &msg);
	return g.preTranslate && g.preTranslate(&msg);
}

struct LoopScope
{
	LoopScope(bool system, HWND dialog) : oldSystem(std::exchange(G().systemLoop, system)), oldDialog(std::exchange(G().loopDialog, dialog)) {}
	~LoopScope()
	{
		G().systemLoop = oldSystem;
		G().loopDialog = oldDialog;
	}
	bool oldSystem;
	HWND oldDialog;
};

void Dispatch(MSG &msg)
{
	const Depth depth;
	if(msg.hwnd && Filtered(msg))
		return;
	QS_TranslateMessage(&msg);
	QS_DispatchMessage(&msg);
}

class Pump : public QObject
{
protected:
	void customEvent(QEvent *event) override
	{
		if(event->type() != Wake)
			return;
		wakePosted = false;
		// Очередь разбирает цикл программы. Если управление сейчас у чужого цикла (меню, системный диалог, плагин), разобрать её некому, кроме нас.
		if(G().depth > loopDepth || G().modal > 0)
			DrainQueue();
	}
	void timerEvent(QTimerEvent *event) override
	{
		for(const auto &timer : timers)
		{
			if(timer->qt != event->timerId())
				continue;
			timer->due = true;
			if(G().depth > loopDepth || G().modal > 0)
				DrainQueue();
			return;
		}
	}
};

// Всё, что Qt меряет и рисует сама, считается по экрану своего окна.
// Пока виджет обрабатывает событие, удалять его нельзя.
class App : public QApplication
{
public:
	App(int &argc, char **argv) : QApplication(argc, argv) {}

	bool notify(QObject *receiver, QEvent *event) override
	{
		if(!receiver->isWidgetType())
			return QApplication::notify(receiver, event);
		QWidget *widget = static_cast<QWidget *>(receiver);
		const Handling handling(widget);
		if(!G().mixedDpi)
			return QApplication::notify(receiver, event);
		const DpiScope scope(FromWidget(widget));
		return QApplication::notify(receiver, event);
	}
};

// Клавиши в настоящих окнах внутри наших (редакторы плагинов) тоже сначала видит программа
class ForeignKeys : public QAbstractNativeEventFilter
{
public:
	bool nativeEventFilter(const QByteArray &type, void *message, qintptr *result) override
	{
		if(type != "windows_generic_MSG")
			return false;
		MSG *msg = static_cast<MSG *>(message);
		if(msg->message == WM_DPICHANGED)
		{
			if(Win *top = TopOf(msg->hwnd))
			{
				DpiChanging(*top);
				// Настоящее окно сперва подгонит Qt
				QMetaObject::invokeMethod(G().pump, [wnd = top->hwnd]
				{
					Win *win = W(wnd);
					const HWND native = win ? win->Native() : nullptr;
					RECT place{};
					if(native && ::GetWindowRect(native, &place))
						DpiChanged(*win, NativeDpi(native), place);
				}, Qt::QueuedConnection);
			}
			return false;
		}
		if(msg->message == WM_DEVICECHANGE || msg->message == WM_SYSCOLORCHANGE)
		{
			// О новых устройствах и цветах Windows говорит только настоящим окнам
			if(Win *top = TopOf(msg->hwnd))
			{
				const Depth depth;
				const HWND wnd = top->hwnd;
				Send(top, msg->message, msg->wParam, msg->lParam);
				if(msg->message == WM_SYSCOLORCHANGE && W(wnd))
					InvalidateAll(*W(wnd), true, true);
			}
			return false;
		}
		if((msg->message >= WM_USER && msg->message < 0xC000) || msg->message == WM_QUERYENDSESSION || msg->message == WM_ENDSESSION)
		{
			// Своё сообщение, присланное настоящему окну: редактор плагина в чужом процессе знает только его.
			// Выключение компьютера: несохранённая песня должна его остановить, а настройки — успеть записаться.
			Win *top = TopOf(msg->hwnd);
			if(!top)
				return false;
			const Depth depth;
			const LRESULT answer = Send(top, msg->message, msg->wParam, msg->lParam);
			if(result)
				*result = answer;
			return true;
		}
		if(msg->message < WM_KEYFIRST || msg->message > WM_KEYLAST || !G().preTranslate || G().systemLoop || QWidget::find(reinterpret_cast<WId>(msg->hwnd)) || busy)
			return false;
		busy = true;
		MSG copy = *msg;
		const Depth depth;
		const bool done = G().preTranslate(&copy) != FALSE;
		busy = false;
		if(done && result)
			*result = 0;
		return done;
	}

private:
	static Win *TopOf(HWND native)
	{
		for(Win *top : G().tops)
		{
			if(top->Native() == native)
				return top;
		}
		return nullptr;
	}

	bool busy = false;
};

void ProcessEvents(QEventLoop::ProcessEventsFlags flags)
{
	const int saved = std::exchange(loopDepth, G().depth);
	QCoreApplication::processEvents(flags);
	loopDepth = saved;
	sinceEvents.restart();
	ReleaseDead();
}

bool TakeTimer(MSG &msg, HWND wnd, UINT first, UINT last, bool remove)
{
	for(const auto &timer : timers)
	{
		if(!timer->due)
			continue;
		MSG found{};
		found.hwnd = timer->wnd;
		found.message = WM_TIMER;
		found.wParam = timer->id;
		found.lParam = reinterpret_cast<LPARAM>(timer->proc);
		if(!Matches(found, wnd, first, last))
			continue;
		if(remove)
			timer->due = false;
		found.time = ::GetTickCount();
		QS_GetCursorPos(&found.pt);
		msg = found;
		return true;
	}
	return false;
}

}  // namespace

bool TakeMessage(MSG &msg, HWND wnd, UINT first, UINT last, bool remove)
{
	{
		const std::lock_guard lock(queueLock);
		for(auto entry = queue.begin(); entry != queue.end(); ++entry)
		{
			if(!Matches(*entry, wnd, first, last))
				continue;
			msg = *entry;
			if(remove)
				queue.erase(entry);
			return true;
		}
	}
	if(quitPosted && !wnd && ((!first && !last) || (first <= WM_QUIT && last >= WM_QUIT)))
	{
		msg = {};
		msg.message = WM_QUIT;
		msg.wParam = quitCode;
		if(remove)
			quitPosted = false;
		return true;
	}
	return false;
}

void DrainQueue()
{
	const Depth depth;
	const auto take = [](MSG &msg)
	{
		const std::lock_guard lock(queueLock);
		if(queue.empty())
			return false;
		msg = queue.front();
		queue.pop_front();
		return true;
	};
	size_t count = 0;
	{
		const std::lock_guard lock(queueLock);
		count = queue.size();
	}
	MSG msg{};
	for(size_t i = 0; i < count && take(msg); i++)
		Dispatch(msg);
	for(size_t i = 0; i < timers.size() && TakeTimer(msg, nullptr, 0, 0, true); i++)
		Dispatch(msg);
	const std::lock_guard lock(queueLock);
	if(!queue.empty())
		WakeUp();
}

void PurgeQueue(HWND wnd)
{
	{
		const std::lock_guard lock(queueLock);
		std::erase_if(queue, [wnd](const MSG &msg) { return msg.hwnd == wnd; });
	}
	for(size_t i = timers.size(); i-- > 0;)
	{
		if(timers[i]->wnd == wnd)
		{
			G().pump->killTimer(timers[i]->qt);
			timers.erase(timers.begin() + i);
		}
	}
}

/////////////////////////////////////////////////////////////////////////////
// Input from Qt goes the same way as messages from the queue

void Deliver(MSG &msg)
{
	const Depth depth;
	const HWND wnd = msg.hwnd;
	const bool key = msg.message >= WM_KEYFIRST && msg.message <= WM_KEYLAST;
	const QKeyEvent *savedKey = currentKey;
	if(key && currentCall && currentCall->event && (currentCall->event->type() == QEvent::KeyPress || currentCall->event->type() == QEvent::KeyRelease))
		currentKey = static_cast<const QKeyEvent *>(currentCall->event);
	if(!Filtered(msg))
	{
		QS_TranslateMessage(&msg);
		QS_DispatchMessage(&msg);
	}
	if(key)
	{
		// Символ, который дала клавиша, идёт сразу за ней
		MSG text{};
		while(TakeMessage(text, nullptr, WM_CHAR, WM_DEADCHAR, true) || TakeMessage(text, nullptr, WM_SYSCHAR, WM_SYSDEADCHAR, true))
			Dispatch(text);
	}
	currentKey = savedKey;
	Q_UNUSED(wnd);
}

/////////////////////////////////////////////////////////////////////////////
// Start

void Init()
{
	static bool done = false;
	if(done)
		return;
	done = true;
	Shared &g = G();
	g.thread = ::GetCurrentThreadId();
	g.systemDpi = SystemDpi();
	g.awareness = ::GetThreadDpiAwarenessContext();
	qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
	qputenv("QT_LOGGING_RULES", "qt.qpa.*=false");
#ifdef _WIN32
	static int argc = 3;
	// Текст рисует GDI, как в старом трекере: те же ширины, и список шрифтов собирается сразу (DirectWrite — полсекунды)
	static char name[] = "OpenFMT", option[] = "-platform", platform[] = "windows:fontengine=gdi:nodirectwrite";
	static char *argv[] = {name, option, platform, nullptr};
#else
	static int argc = 1;
	static char name[] = "OpenFMT";
	static char *argv[] = {name, nullptr};
#endif
	QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
	QCoreApplication::setAttribute(Qt::AA_CompressHighFrequencyEvents);
	QCoreApplication::setAttribute(Qt::AA_DontUseNativeMenuBar);
	new App(argc, argv);
#ifndef _WIN32
	// Экран Linux известен только теперь, а числа с запятой программа пишет с точкой
	g.systemDpi = 0;
	g.systemDpi = SystemDpi();
	setlocale(LC_NUMERIC, "C");
#endif
	QGuiApplication::setQuitOnLastWindowClosed(false);
	InstallStyle();
	g.pump = new Pump;
	QCoreApplication::instance()->installNativeEventFilter(new ForeignKeys);
	QObject::connect(qGuiApp, &QGuiApplication::focusWindowChanged, g.pump, [](QWindow *window)
	{
		// Какое окно система сделала активным
		Win *top = nullptr;
		for(Win *candidate : G().tops)
		{
			if(window && candidate->outer && candidate->outer->windowHandle() == window)
				top = candidate;
		}
		if(window && !top)
			return;  // окно самого Qt: меню или список
		if(!window)
		{
			// На скрытом столе Windows отнимает активность когда попало, проверкам это ни к чему
			if(QApplication::activePopupWidget() || G().quiet)
				return;
			// Клавиатуру могло забрать окно плагина внутри нашего
			for(HWND real = ::GetFocus(); real; real = ::GetParent(real))
			{
				for(Win *candidate : G().tops)
				{
					if(candidate->Native() == real)
						return;
				}
			}
		}
		const Depth depth;
		if(top && !top->Enabled())
		{
			// Щелчок по окну под диалогом: активным становится диалог
			for(Win *candidate : G().tops)
			{
				if(candidate->Visible() && candidate->Enabled() && candidate->owner && candidate->outer)
				{
					candidate->outer->activateWindow();
					return;
				}
			}
			return;
		}
		Activate(top, false, false);
	});
	sinceEvents.start();
	RegisterControls();
	OpenAccess();
	OpenBridge();
}

}  // namespace qs

using namespace qs;

/////////////////////////////////////////////////////////////////////////////
// Sending and posting

namespace
{
// Сообщение из другого потока: он ждёт, пока окно его обработает или ответит раньше через ReplyMessage
struct Incoming
{
	QSemaphore done;
	LRESULT value = 0;
	bool replied = false;
};
std::vector<Incoming *> incoming;  // что обрабатывается сейчас, только для потока окон

std::shared_ptr<Incoming> SendFromThread(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	const auto state = std::make_shared<Incoming>();
	// Ждущий поток отпускается и тогда, когда программа закрылась, не дойдя до сообщения
	const std::shared_ptr<void> finish(nullptr, [state](void *) { state->done.release(); });
	QMetaObject::invokeMethod(G().pump, [=, keep = finish]
	{
		const Depth depth;
		incoming.push_back(state.get());
		const LRESULT value = Send(W(wnd), message, wParam, lParam);
		incoming.pop_back();
		if(!state->replied)
			state->value = value;
	}, Qt::QueuedConnection);
	return state;
}
}  // namespace

LRESULT WINAPI QS_SendMessage(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if(!IsFake(wnd))
	{
		if(wnd != HWND_BROADCAST)
			return ::SendMessageW(wnd, message, wParam, lParam);
		return 0;
	}
	if(::GetCurrentThreadId() == G().thread)
		return Send(W(wnd), message, wParam, lParam);
	const auto state = SendFromThread(wnd, message, wParam, lParam);
	state->done.acquire();
	return state->value;
}

BOOL WINAPI QS_PostMessage(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if(wnd && !IsFake(wnd))
		return ::PostMessageW(wnd, message, wParam, lParam);
	if(!wnd && ::GetCurrentThreadId() != G().thread)
		return ::PostMessageW(nullptr, message, wParam, lParam);
	MSG msg{};
	msg.hwnd = wnd;
	msg.message = message;
	msg.wParam = wParam;
	msg.lParam = lParam;
	msg.time = ::GetTickCount();
	QS_GetCursorPos(&msg.pt);
	{
		const std::lock_guard lock(queueLock);
		if(queue.size() > 100000)
			return FALSE;
		queue.push_back(msg);
	}
	WakeUp();
	return TRUE;
}

LRESULT WINAPI QS_SendMessageTimeout(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam, UINT flags, UINT timeout, PDWORD_PTR result)
{
	if(!IsFake(wnd))
		return ::SendMessageTimeoutW(wnd, message, wParam, lParam, flags, timeout, result);
	if(::GetCurrentThreadId() == G().thread)
	{
		const LRESULT value = Send(W(wnd), message, wParam, lParam);
		if(result)
			*result = value;
		return TRUE;
	}
	const auto state = SendFromThread(wnd, message, wParam, lParam);
	if(!state->done.tryAcquire(1, static_cast<int>(timeout)))
	{
		::SetLastError(ERROR_TIMEOUT);
		return 0;
	}
	if(result)
		*result = state->value;
	return TRUE;
}

BOOL WINAPI QS_SendNotifyMessage(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if(!IsFake(wnd))
		return ::SendNotifyMessageW(wnd, message, wParam, lParam);
	if(::GetCurrentThreadId() == G().thread)
		return Send(W(wnd), message, wParam, lParam), TRUE;
	QMetaObject::invokeMethod(G().pump, [=] { const Depth depth; Send(W(wnd), message, wParam, lParam); }, Qt::QueuedConnection);
	return TRUE;
}

BOOL WINAPI QS_PostThreadMessage(DWORD thread, UINT message, WPARAM wParam, LPARAM lParam)
{
	if(thread != G().thread)
		return ::PostThreadMessageW(thread, message, wParam, lParam);
	MSG msg{};
	msg.message = message;
	msg.wParam = wParam;
	msg.lParam = lParam;
	msg.time = ::GetTickCount();
	{
		const std::lock_guard lock(queueLock);
		queue.push_back(msg);
	}
	WakeUp();
	return TRUE;
}

BOOL WINAPI QS_ReplyMessage(LRESULT result)
{
	if(incoming.empty() || ::GetCurrentThreadId() != G().thread)
#ifdef _WIN32
		return ::ReplyMessage(result);
#else
		return FALSE;
#endif
	Incoming &state = *incoming.back();
	if(!std::exchange(state.replied, true))
	{
		state.value = result;
		state.done.release();
	}
	return TRUE;
}

void WINAPI QS_PostQuitMessage(int code)
{
	quitPosted = true;
	quitCode = code;
	if(G().pump)
		WakeUp();
}

/////////////////////////////////////////////////////////////////////////////
// Loop

BOOL WINAPI QS_PeekMessage(LPMSG msg, HWND wnd, UINT first, UINT last, UINT remove)
{
	if((wnd && !IsFake(wnd)) || ::GetCurrentThreadId() != G().thread)
		return ::PeekMessageW(msg, wnd, first, last, remove);
	const LoopScope scope(false, nullptr);
	// Поиск определённого сообщения не должен запускать обработку ввода
	const bool narrow = wnd || first || last || (HIWORD(remove) & QS_POSTMESSAGE);
	if(!narrow && sinceEvents.elapsed() > 8)
		ProcessEvents(QEventLoop::AllEvents);
	if(TakeMessage(*msg, wnd, first, last, (remove & PM_REMOVE) != 0))
		return TRUE;
	if(!narrow)
	{
		ProcessEvents(QEventLoop::AllEvents);
		if(TakeMessage(*msg, wnd, first, last, (remove & PM_REMOVE) != 0))
			return TRUE;
	}
	return TakeTimer(*msg, wnd, first, last, (remove & PM_REMOVE) != 0);
}

namespace
{

BOOL WaitMessage(LPMSG msg, HWND wnd, UINT first, UINT last)
{
	Shared &g = G();
	if(sinceEvents.elapsed() > 8)
		ProcessEvents(QEventLoop::AllEvents);
	for(;;)
	{
		if(TakeMessage(*msg, wnd, first, last, true))
			return msg->message != WM_QUIT;
		g.inputSeen = false;
		ProcessEvents(QEventLoop::AllEvents);
		if(TakeMessage(*msg, wnd, first, last, true))
			return msg->message != WM_QUIT;
		if(TakeTimer(*msg, wnd, first, last, true))
			return TRUE;
		TellChanges();
		if(!g.inputSeen)
			ProcessEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents);
		if(g.inputSeen && !wnd && !first && !last)
		{
			// Ввод уже обработан; пустое сообщение даёт программе сделать отложенные дела
			if(TakeMessage(*msg, wnd, first, last, true))
				return msg->message != WM_QUIT;
			*msg = {};
			return TRUE;
		}
	}
}

}  // namespace

bool qs::NextMessage(MSG &msg, HWND dialog)
{
	const LoopScope scope(true, dialog);
	return WaitMessage(&msg, nullptr, 0, 0) != FALSE;
}

BOOL WINAPI QS_GetMessage(LPMSG msg, HWND wnd, UINT first, UINT last)
{
	if((wnd && !IsFake(wnd)) || ::GetCurrentThreadId() != G().thread)
		return ::GetMessageW(msg, wnd, first, last);
	const LoopScope scope(false, nullptr);
	return WaitMessage(msg, wnd, first, last);
}

LRESULT WINAPI QS_DispatchMessage(const MSG *msg)
{
	if(msg->message == WM_TIMER && msg->lParam)
	{
		const Depth depth;
		reinterpret_cast<TIMERPROC>(msg->lParam)(msg->hwnd, WM_TIMER, msg->wParam, ::GetTickCount());
		return 0;
	}
	if(!msg->hwnd)
		return 0;
	if(!IsFake(msg->hwnd))
		return ::DispatchMessageW(msg);
	return Send(W(msg->hwnd), msg->message, msg->wParam, msg->lParam);
}

BOOL WINAPI QS_TranslateMessage(const MSG *msg)
{
	if(msg->hwnd && !IsFake(msg->hwnd))
		return ::TranslateMessage(msg);
	if(msg->message != WM_KEYDOWN && msg->message != WM_SYSKEYDOWN)
		return msg->message == WM_KEYUP || msg->message == WM_SYSKEYUP;
	std::wstring text;
	if(currentKey && currentKey->type() == QEvent::KeyPress && KeyCodeOf(*currentKey) == msg->wParam)
	{
		text = currentKey->text().toStdWString();
	} else
	{
		BYTE keys[256]{};
		QS_GetKeyboardState(keys);
		wchar_t buffer[8]{};
		// Флаг 4: не трогать состояние мёртвых клавиш
		const int count = ::ToUnicodeEx(static_cast<UINT>(msg->wParam), (msg->lParam >> 16) & 0xFF, keys, buffer, 8, 4, ::GetKeyboardLayout(0));
		if(count > 0)
			text.assign(buffer, count);
	}
	if(text.empty())
		return TRUE;
	const std::lock_guard lock(queueLock);
	for(size_t i = text.size(); i-- > 0;)
	{
		MSG character = *msg;
		character.message = msg->message == WM_KEYDOWN ? WM_CHAR : WM_SYSCHAR;
		character.wParam = text[i];
		queue.push_front(character);
	}
	return TRUE;
}

int WINAPI QS_TranslateAccelerator(HWND wnd, HACCEL table, LPMSG msg)
{
	if(!IsFake(wnd))
		return ::TranslateAcceleratorW(wnd, table, msg);
	if(!table || (msg->message != WM_KEYDOWN && msg->message != WM_SYSKEYDOWN && msg->message != WM_CHAR && msg->message != WM_SYSCHAR))
		return 0;
	std::vector<ACCEL> list(::CopyAcceleratorTableW(table, nullptr, 0));
	::CopyAcceleratorTableW(table, list.data(), static_cast<int>(list.size()));
	const BYTE modifiers = static_cast<BYTE>((QS_GetKeyState(VK_CONTROL) < 0 ? FCONTROL : 0) | (QS_GetKeyState(VK_MENU) < 0 ? FALT : 0) | (QS_GetKeyState(VK_SHIFT) < 0 ? FSHIFT : 0));
	for(const ACCEL &entry : list)
	{
		const bool keyDown = msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN;
		if(entry.key != msg->wParam || ((entry.fVirt & FVIRTKEY) != 0) != keyDown)
			continue;
		if(keyDown && (entry.fVirt & (FCONTROL | FALT | FSHIFT)) != modifiers)
			continue;
		QS_SendMessage(wnd, WM_COMMAND, MAKEWPARAM(entry.cmd, 1), 0);
		return TRUE;
	}
	return 0;
}

DWORD WINAPI QS_MsgWaitForMultipleObjects(DWORD count, const HANDLE *handles, BOOL waitAll, DWORD timeout, DWORD wakeMask)
{
	return ::MsgWaitForMultipleObjects(count, handles, waitAll, timeout, wakeMask);
}

/////////////////////////////////////////////////////////////////////////////
// Timers

UINT_PTR WINAPI QS_SetTimer(HWND wnd, UINT_PTR id, UINT elapse, TIMERPROC proc)
{
	if((wnd && !IsFake(wnd)) || ::GetCurrentThreadId() != G().thread)
		return ::SetTimer(wnd, id, elapse, proc);
	if(wnd && !W(wnd))
		return 0;
	Timer *timer = nullptr;
	for(const auto &entry : timers)
	{
		if(entry->wnd == wnd && entry->id == id && (wnd || id))
			timer = entry.get();
	}
	if(!timer)
	{
		timers.push_back(std::make_unique<Timer>(Timer{wnd, wnd ? id : nextTimer++, proc}));
		timer = timers.back().get();
	} else
	{
		G().pump->killTimer(timer->qt);
		timer->proc = proc;
		timer->due = false;
	}
	const int interval = static_cast<int>(std::clamp<UINT>(elapse, USER_TIMER_MINIMUM, 0x7FFFFFFF));
	timer->qt = G().pump->startTimer(interval, interval <= 50 ? Qt::PreciseTimer : Qt::CoarseTimer);
	return timer->id ? timer->id : 1;
}

BOOL WINAPI QS_KillTimer(HWND wnd, UINT_PTR id)
{
	if((wnd && !IsFake(wnd)) || ::GetCurrentThreadId() != G().thread)
		return ::KillTimer(wnd, id);
	for(size_t i = 0; i < timers.size(); i++)
	{
		if(timers[i]->wnd == wnd && timers[i]->id == id)
		{
			G().pump->killTimer(timers[i]->qt);
			timers.erase(timers.begin() + i);
			return TRUE;
		}
	}
	return FALSE;
}
