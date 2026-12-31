/*
 * bridge.cpp
 * ----------
 * Purpose: Lets the test scripts see and drive windows of the layer from another process. Off in normal use.
 * Authors: OpenFMT
 */

#include "qs.h"

#ifndef _WIN32

#include <cstdarg>
#include <cstdio>

namespace qs
{

void Log(const char *format, ...)
{
	if(!G().quiet)
		return;
	va_list args;
	va_start(args, format);
	std::vfprintf(stderr, format, args);
	va_end(args);
	std::fputc('\n', stderr);
}

void OpenBridge() {}

}  // namespace qs

#else

#include "draw.h"
#include "widgets.h"

#include <QtGui/QBackingStore>
#include <QtGui/QKeyEvent>
#include <QtGui/QWheelEvent>

#include <cstdarg>
#include <cstdio>
#include <share.h>

#pragma warning(push)
#pragma warning(disable : 4091)
#include <DbgHelp.h>
#include <ShlObj.h>
#pragma warning(pop)

namespace qs
{

namespace
{

constexpr size_t MemorySize = 48 * 1024 * 1024;

// Команда лежит в общей памяти; указатели внутри неё — смещения от её начала
struct Request
{
	quint64 wnd, wParam, lParam;
	qint64 result;
	quint32 op, message, flags, length;   // flags: 1 — wParam, 2 — lParam есть смещение
	qint32 x, y, button, delta;
	wchar_t text[64];
};

enum Op : quint32 { OpTree = 1, OpSend, OpPost, OpMouse, OpKey, OpWheel, OpPicture, OpState, OpActivate, OpNativeKey, OpStale, OpDrop, OpActive, OpDpi, OpTemplate };

BYTE *memory = nullptr;

void Describe(const Win &win, QString &out)
{
	const QPoint outer = win.OuterOrigin(), inner = win.Origin();
	const qint64 bytes = win.canvas.Image().sizeInBytes() + win.frameCanvas.Image().sizeInBytes();
	out += QStringLiteral("%1\t%2\t%3\t%4\t%5\t%6\t%7\t%8,%9,%10,%11\t%12,%13,%14,%15\t%17\t%16\n")
		.arg(reinterpret_cast<quint64>(win.hwnd)).arg(reinterpret_cast<quint64>(win.Child() ? (win.parent ? win.parent->hwnd : nullptr) : nullptr)).arg(static_cast<quint32>(win.id))
		.arg(win.style).arg(win.exStyle).arg(win.Shown() ? 1 : 0).arg(S(win.cls->name))
		.arg(outer.x()).arg(outer.y()).arg(outer.x() + win.rect.width()).arg(outer.y() + win.rect.height())
		.arg(inner.x()).arg(inner.y()).arg(inner.x() + win.client.width()).arg(inner.y() + win.client.height())
		.arg(bytes).arg(S(win.text).left(400).replace(QLatin1Char('\\'), QLatin1String("\\\\")).replace(QLatin1Char('\n'), QLatin1String("\\n")).replace(QLatin1Char('\r'), QString()).replace(QLatin1Char('\t'), QLatin1String("\\t")));
	for(const Win *child : win.children)
		Describe(*child, out);
}

QWidget *WidgetAt(QPoint screen)
{
	if(QWidget *popup = QApplication::activePopupWidget())
	{
		QWidget *child = popup->childAt(popup->mapFromGlobal(screen));
		return child ? child : popup;
	}
	for(const Win *top : G().tops)
	{
		if(!top->Visible() || !top->outer || !top->outer->frameGeometry().contains(screen) || top->outer->testAttribute(Qt::WA_TransparentForMouseEvents) || top->outer->windowFlags().testFlag(Qt::WindowTransparentForInput))
			continue;
		QWidget *child = top->outer->childAt(top->outer->mapFromGlobal(screen));
		return child ? child : top->outer;
	}
	return nullptr;
}

// Пока открыто системное окно (выбор файла и т. п.), наше окно под ним ввода не получает
bool Reachable(const QWidget *widget)
{
	const HWND native = reinterpret_cast<HWND>(widget->window()->internalWinId());
	return !native || QApplication::activePopupWidget() || ::IsWindowEnabled(native);
}

QPointer<QWidget> pressed;
Qt::MouseButtons buttons;

// Что программа увидит, если спросит о клавишах сама
Qt::KeyboardModifiers HoldKeys(const Request &request)
{
	const auto modifiers = static_cast<Qt::KeyboardModifiers>(static_cast<int>(request.flags));
	BYTE *keys = G().keys;
	keys[VK_SHIFT] = keys[VK_LSHIFT] = modifiers & Qt::ShiftModifier ? 0x80 : 0;
	keys[VK_CONTROL] = keys[VK_LCONTROL] = modifiers & Qt::ControlModifier ? 0x80 : 0;
	keys[VK_MENU] = keys[VK_LMENU] = modifiers & Qt::AltModifier ? 0x80 : 0;
	return modifiers;
}

void HoldButtons()
{
	G().keys[VK_LBUTTON] = buttons & Qt::LeftButton ? 0x80 : 0;
	G().keys[VK_RBUTTON] = buttons & Qt::RightButton ? 0x80 : 0;
	G().keys[VK_MBUTTON] = buttons & Qt::MiddleButton ? 0x80 : 0;
}

void Mouse(const Request &request)
{
	const QPoint screen(request.x, request.y);
	const auto button = static_cast<Qt::MouseButton>(request.button);
	const Qt::KeyboardModifiers modifiers = HoldKeys(request);
	G().cursor = {request.x, request.y};
	QWidget *widget = QWidget::mouseGrabber() ? QWidget::mouseGrabber() : pressed ? pressed.data() : WidgetAt(screen);
	// Настоящая мышь прощается с тем, над кем была
	static QPointer<QWidget> last;
	if(last && last != widget)
	{
		QEvent leave(QEvent::Leave);
		QCoreApplication::sendEvent(last, &leave);
	}
	last = widget;
	if(!widget || !Reachable(widget))
		return;
	// 0 — движение, 1 — нажатие, 2 — отпускание, 3 — двойной щелчок
	static constexpr QEvent::Type types[] = {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick};
	const quint32 kind = request.message & 3;
	if(kind == 1 || kind == 3)
	{
		buttons |= button;
		if(!pressed)
			pressed = widget;
	} else if(kind == 2)
	{
		buttons &= ~Qt::MouseButtons(button);
	}
	HoldButtons();
	QMouseEvent event(types[kind], widget->mapFromGlobal(QPointF(screen)), QPointF(screen), kind ? button : Qt::NoButton, buttons, modifiers);
	event.setTimestamp(::GetTickCount());
	if(kind == 2 && !buttons)
		pressed = nullptr;
	QCoreApplication::sendEvent(widget, &event);
}

void Key(const Request &request)
{
	Win *target = G().focus ? G().focus : G().active;
	QWidget *widget = QApplication::activePopupWidget() ? QApplication::activePopupWidget() : target ? target->area : nullptr;
	if(!widget || !Reachable(widget))
		return;
	const Qt::KeyboardModifiers modifiers = HoldKeys(request);
	G().keys[request.message & 0xFF] = request.button ? 0 : 0x80;
	const quint32 scan = ::MapVirtualKeyW(request.message, MAPVK_VK_TO_VSC);
	QKeyEvent event(request.button ? QEvent::KeyRelease : QEvent::KeyPress, request.delta, modifiers, scan, request.message, 0, QString::fromWCharArray(request.text), false);
	QCoreApplication::sendEvent(widget, &event);
}

// Тот же путь, что у настоящей клавиатуры: сообщение Windows, перевод его в Qt и дальше
void NativeKey(const Request &request)
{
	const Win *target = G().focus ? G().focus->Top() : G().active;
	const HWND native = target ? target->Native() : nullptr;
	if(!native || !::IsWindowEnabled(native))
		return;
	const UINT key = request.message & 0xFF;
	const bool up = request.button != 0;
	HoldKeys(request);
	BYTE *keys = G().keys;
	keys[key] = up ? 0 : 0x80;
	::SetKeyboardState(keys);
	const bool alt = (keys[VK_MENU] & 0x80) != 0, control = (keys[VK_CONTROL] & 0x80) != 0;
	const bool system = (alt && !control) || key == VK_F10 || key == VK_MENU;
	static constexpr BYTE extended[] = {VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_PRIOR, VK_NEXT, VK_HOME, VK_END, VK_INSERT, VK_DELETE, VK_APPS, VK_DIVIDE, VK_NUMLOCK, VK_RCONTROL, VK_RMENU};
	LPARAM flags = 1 | (static_cast<LPARAM>(::MapVirtualKeyW(key, MAPVK_VK_TO_VSC)) << 16);
	if(std::find(std::begin(extended), std::end(extended), key) != std::end(extended))
		flags |= static_cast<LPARAM>(KF_EXTENDED) << 16;
	if(system && alt)
		flags |= static_cast<LPARAM>(KF_ALTDOWN) << 16;
	if(up)
		flags |= static_cast<LPARAM>(KF_UP | KF_REPEAT) << 16;
	::PostMessageW(native, up ? (system ? WM_SYSKEYUP : WM_KEYUP) : (system ? WM_SYSKEYDOWN : WM_KEYDOWN), key, flags);
}

void Wheel(const Request &request)
{
	const QPoint screen(request.x, request.y);
	const Qt::KeyboardModifiers modifiers = HoldKeys(request);
	G().cursor = {request.x, request.y};
	QWidget *widget = WidgetAt(screen);
	if(!widget || !Reachable(widget))
		return;
	QWheelEvent event(widget->mapFromGlobal(QPointF(screen)), QPointF(screen), QPoint(), QPoint(0, request.delta), buttons, modifiers, Qt::NoScrollPhase, false);
	QCoreApplication::sendEvent(widget, &event);
}

// Что нарисовано сейчас и что получается после полной перерисовки: разница — место, которое забыли обновить
// Диалог прямо из ресурсов, без его кода: встают ли элементы так же, как в Windows
LRESULT Template(int id)
{
	const HINSTANCE module = ::GetModuleHandleW(nullptr);
	const HRSRC found = ::FindResourceW(module, MAKEINTRESOURCEW(id), RT_DIALOG);
	if(!found)
		return 0;
	const BYTE *data = static_cast<const BYTE *>(::LockResource(::LoadResource(module, found)));
	std::vector<BYTE> copy(data, data + ::SizeofResource(module, found));
	const bool extended = copy[0] == 1 && copy[2] == 0xFF;
	DWORD &style = *reinterpret_cast<DWORD *>(copy.data() + (extended ? 12 : 0));
	style = (style & ~WS_CHILD) | WS_POPUP | DS_NOFAILCREATE;
	const HWND dialog = QS_CreateDialogIndirectParam(module, reinterpret_cast<LPCDLGTEMPLATEW>(copy.data()), nullptr, [](HWND, UINT, WPARAM, LPARAM) -> INT_PTR { return FALSE; }, 0);
	if(dialog)
		QS_ShowWindow(dialog, SW_SHOWNOACTIVATE);
	return reinterpret_cast<LRESULT>(dialog);
}

LRESULT Stale(Win *win)
{
	if(!win || win->Child() || !win->outer || !win->outer->isVisible())
		return 0;
	const HWND wnd = win->hwnd;
	const auto settle = [] { PaintNow(); QCoreApplication::sendPostedEvents(nullptr, QEvent::UpdateRequest); };
	const auto copy = [wnd](size_t part) -> LRESULT
	{
		const Win *win = W(wnd);
		QBackingStore *store = win && win->outer ? win->outer->backingStore() : nullptr;
		QPaintDevice *device = store ? store->paintDevice() : nullptr;
		if(!device || device->devType() != QInternal::Image)
			return 0;
		const QImage &image = *static_cast<const QImage *>(device);
		const size_t line = static_cast<size_t>(image.width()) * 4, size = line * image.height();
		if(image.depth() != 32 || size * 2 > MemorySize - sizeof(Request))
			return 0;
		for(int y = 0; y < image.height(); y++)
			memcpy(memory + sizeof(Request) + part * size + y * line, image.constScanLine(y), line);
		return MAKELRESULT(image.width(), image.height());
	};
	settle();
	if(!copy(0))
		return 0;
	QS_RedrawWindow(wnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
	// Вывести и то, что на полотне не изменилось: вдруг на экран оно не попало
	const std::function<void(Win &)> show = [&show](Win &win)
	{
		if(win.area)
			Repaint(win.area, win.area->rect());
		for(Win *child : win.children)
			show(*child);
	};
	if(Win *top = W(wnd))
		show(*top);
	settle();
	return copy(1);
}

// Файл, брошенный из другой программы: тем же путём, что у Windows, через приёмник настоящего окна
LRESULT Drop(const Request &request)
{
	const Win *top = W(reinterpret_cast<HWND>(request.wnd));
	auto *target = top && top->Native() ? static_cast<IDropTarget *>(::GetPropW(top->Native(), L"OleDropTargetInterface")) : nullptr;
	const auto *path = reinterpret_cast<const wchar_t *>(memory + sizeof(Request));
	IDataObject *data = nullptr;
	// Несколько файлов одной папки — через «|»
	std::vector<PIDLIST_ABSOLUTE> items;
	std::wstring list = path;
	for(size_t from = 0; target && from <= list.size();)
	{
		const size_t end = std::min(list.find(L'|', from), list.size());
		PIDLIST_ABSOLUTE item = nullptr;
		if(SUCCEEDED(::SHParseDisplayName(list.substr(from, end - from).c_str(), nullptr, &item, 0, nullptr)))
			items.push_back(item);
		from = end + 1;
	}
	if(items.empty())
		return -1;
	IShellFolder *folder = nullptr;
	PCUITEMID_CHILD child = nullptr;
	if(SUCCEEDED(::SHBindToParent(items[0], IID_IShellFolder, reinterpret_cast<void **>(&folder), &child)))
	{
		std::vector<PCUITEMID_CHILD> children;
		for(const auto item : items)
			children.push_back(::ILFindLastID(item));
		folder->GetUIObjectOf(nullptr, static_cast<UINT>(children.size()), children.data(), IID_IDataObject, nullptr, reinterpret_cast<void **>(&data));
		folder->Release();
	}
	for(const auto item : items)
		::CoTaskMemFree(item);
	if(!data)
		return -2;
	const POINTL point{request.x, request.y};
	G().cursor = {request.x, request.y};
	DWORD effect = DROPEFFECT_COPY | DROPEFFECT_LINK | DROPEFFECT_MOVE;
	target->AddRef();
	target->DragEnter(data, MK_LBUTTON, point, &effect);
	effect = DROPEFFECT_COPY | DROPEFFECT_LINK | DROPEFFECT_MOVE;
	target->DragOver(MK_LBUTTON, point, &effect);
	if(effect)
	{
		effect = DROPEFFECT_COPY | DROPEFFECT_LINK | DROPEFFECT_MOVE;
		target->Drop(data, 0, point, &effect);
	} else
	{
		target->DragLeave();
	}
	target->Release();
	data->Release();
	return static_cast<LRESULT>(effect);
}

LRESULT Run(Request &request)
{
	const Depth depth;
	switch(request.op)
	{
	case OpTree:
	{
		QString out;
		for(const Win *top : G().tops)
			Describe(*top, out);
		const std::wstring text = WS(out);
		const size_t length = std::min(text.size(), (MemorySize - sizeof(Request)) / sizeof(wchar_t) - 1);
		memcpy(memory + sizeof(Request), text.data(), length * sizeof(wchar_t));
		return static_cast<LRESULT>(length);
	}
	case OpSend: case OpPost:
	{
		const HWND wnd = reinterpret_cast<HWND>(request.wnd);
		const WPARAM wParam = (request.flags & 1) ? reinterpret_cast<WPARAM>(memory + request.wParam) : request.wParam;
		const LPARAM lParam = (request.flags & 2) ? reinterpret_cast<LPARAM>(memory + request.lParam) : static_cast<LPARAM>(request.lParam);
		return request.op == OpPost ? QS_PostMessage(wnd, request.message, wParam, lParam) : QS_SendMessage(wnd, request.message, wParam, lParam);
	}
	case OpMouse: Mouse(request); return 0;
	case OpKey: Key(request); return 0;
	case OpWheel: Wheel(request); return 0;
	case OpNativeKey: NativeKey(request); return 0;
	case OpStale: return Stale(W(reinterpret_cast<HWND>(request.wnd)));
	case OpDrop: return Drop(request);
	case OpDpi:
	{
		// Окно «переезжает» на экран с другим разрешением: сначала подгонка размера, как у Windows, потом известие
		Win *win = W(reinterpret_cast<HWND>(request.wnd));
		if(!win || win->Child())
			return 0;
		const int from = DpiOf(win), to = static_cast<int>(request.wParam);
		RECT place{};
		QS_GetWindowRect(win->hwnd, &place);
		if(!(request.flags & 1))
		{
			place.right = place.left + ::MulDiv(place.right - place.left, to, from);
			place.bottom = place.top + ::MulDiv(place.bottom - place.top, to, from);
		}
		DpiChanging(*win);
		QS_SetWindowPos(win->hwnd, nullptr, place.left, place.top, place.right - place.left, place.bottom - place.top, SWP_NOZORDER | SWP_NOACTIVATE);
		DpiChanged(*win, to, place);
		return DpiOf(W(reinterpret_cast<HWND>(request.wnd)));
	}
	case OpTemplate: return Template(static_cast<int>(request.wParam));
	case OpActive: Activate(W(reinterpret_cast<HWND>(request.wnd)), false, false); return 0;  // 0 — ушли в другую программу
	case OpPicture:
	{
		QWidget *widget = nullptr;
		if(const Win *win = W(reinterpret_cast<HWND>(request.wnd)))
			widget = win->outer;
		else if(!request.wnd)
			widget = QApplication::activePopupWidget();
		if(!widget)
			return 0;
		const QImage image = widget->grab().toImage().convertToFormat(QImage::Format_RGB32);
		if(image.sizeInBytes() > static_cast<qsizetype>(MemorySize - sizeof(Request)))
			return 0;
		for(int y = 0; y < image.height(); y++)
			memcpy(memory + sizeof(Request) + y * image.width() * 4, image.constScanLine(y), static_cast<size_t>(image.width()) * 4);
		return MAKELRESULT(image.width(), image.height());
	}
	case OpActivate: return QS_SetForegroundWindow(reinterpret_cast<HWND>(request.wnd));
	case OpState:
		request.wnd = reinterpret_cast<quint64>(G().focus ? G().focus->hwnd : nullptr);
		request.wParam = reinterpret_cast<quint64>(G().active ? G().active->hwnd : nullptr);
		request.lParam = reinterpret_cast<quint64>(G().capture ? G().capture->hwnd : nullptr);
		if(const QWidget *popup = QApplication::activePopupWidget())
		{
			const QPoint corner = popup->mapToGlobal(QPoint());
			request.x = corner.x();
			request.y = corner.y();
			request.button = popup->width();
			request.delta = popup->height();
		} else
		{
			request.x = request.y = request.button = request.delta = 0;
		}
		return OpenMenus();
	}
	return -1;
}

LRESULT CALLBACK BridgeProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if((message != WM_APP && message != WM_APP + 1) || !memory)
		return ::DefWindowProcW(wnd, message, wParam, lParam);
	Request &request = *reinterpret_cast<Request *>(memory);
	if(message == WM_APP + 1)
	{
		// Не ждать конца: щелчок может открыть диалог
		QMetaObject::invokeMethod(G().pump, [copy = request]() mutable { Run(copy); }, Qt::QueuedConnection);
		return 1;
	}
	const LRESULT result = Run(request);
	request.result = result;
	return result;
}

}  // namespace

void Log(const char *format, ...)
{
	if(!G().quiet)
		return;
	static FILE *file = _wfsopen(L"shell.log", L"w", _SH_DENYNO);
	if(!file)
		return;
	va_list args;
	va_start(args, format);
	vfprintf(file, format, args);
	va_end(args);
	fputc('\n', file);
	fflush(file);
}

namespace
{

// Стек падения с именами функций: библиотека отладки берётся из системы, только в проверках
void LogStack(CONTEXT context, HANDLE thread)
{
	const HMODULE library = ::LoadLibraryW(L"dbghelp.dll");
	if(!library)
		return;
	const auto init = reinterpret_cast<decltype(&::SymInitializeW)>(::GetProcAddress(library, "SymInitializeW"));
	const auto options = reinterpret_cast<decltype(&::SymSetOptions)>(::GetProcAddress(library, "SymSetOptions"));
	const auto walk = reinterpret_cast<decltype(&::StackWalk64)>(::GetProcAddress(library, "StackWalk64"));
	const auto table = reinterpret_cast<decltype(&::SymFunctionTableAccess64)>(::GetProcAddress(library, "SymFunctionTableAccess64"));
	const auto base = reinterpret_cast<decltype(&::SymGetModuleBase64)>(::GetProcAddress(library, "SymGetModuleBase64"));
	const auto symbolOf = reinterpret_cast<decltype(&::SymFromAddr)>(::GetProcAddress(library, "SymFromAddr"));
	const auto lineOf = reinterpret_cast<decltype(&::SymGetLineFromAddr64)>(::GetProcAddress(library, "SymGetLineFromAddr64"));
	if(!init || !options || !walk || !table || !base || !symbolOf || !lineOf)
		return;
	const HANDLE process = ::GetCurrentProcess();
	options(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
	init(process, nullptr, TRUE);
	STACKFRAME64 frame{};
	frame.AddrPC = {context.Rip, 0, AddrModeFlat};
	frame.AddrFrame = {context.Rbp, 0, AddrModeFlat};
	frame.AddrStack = {context.Rsp, 0, AddrModeFlat};
	for(int i = 0; i < 40 && walk(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr, table, base, nullptr) && frame.AddrPC.Offset; i++)
	{
		alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 400]{};
		auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
		symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
		symbol->MaxNameLen = 399;
		DWORD64 shift = 0;
		IMAGEHLP_LINE64 line{sizeof(line)};
		DWORD column = 0;
		const bool named = symbolOf(process, frame.AddrPC.Offset - (i ? 1 : 0), &shift, symbol) != FALSE, placed = lineOf(process, frame.AddrPC.Offset - (i ? 1 : 0), &column, &line) != FALSE;
		Log("  %02d %s %s:%lu", i, named ? symbol->Name : "?", placed ? line.FileName : "", placed ? line.LineNumber : 0);
	}
}

LONG CALLBACK OnException(EXCEPTION_POINTERS *info)
{
	const DWORD code = info->ExceptionRecord->ExceptionCode;
	static LONG count = 0;
	if((code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_STACK_OVERFLOW || code == EXCEPTION_ILLEGAL_INSTRUCTION || code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == 0xC0000374 || code == 0xC0000409) && ::InterlockedIncrement(&count) <= 2)
	{
		Log("exception %08lx at %p, address %p", code, info->ExceptionRecord->ExceptionAddress, reinterpret_cast<void *>(info->ExceptionRecord->NumberParameters > 1 ? info->ExceptionRecord->ExceptionInformation[1] : 0));
		// Разбор — в отдельном потоке: после переполнения стека на своём места уже нет
		static struct { CONTEXT context; HANDLE thread; } job;
		job.context = *info->ContextRecord;
		::DuplicateHandle(::GetCurrentProcess(), ::GetCurrentThread(), ::GetCurrentProcess(), &job.thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
		if(const HANDLE worker = ::CreateThread(nullptr, 0, [](void *) -> DWORD { LogStack(job.context, job.thread); return 0; }, nullptr, 0, nullptr))
			::WaitForSingleObject(worker, 20000);
	}
	return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

void OpenBridge()
{
	if(!::GetEnvironmentVariableW(L"OPENFMT_PERF_SILENT", nullptr, 0))
		return;
	G().quiet = true;
	::AddVectoredExceptionHandler(1, OnException);
	const std::wstring name = L"OpenFMTShell-" + std::to_wstring(::GetCurrentProcessId());
	const HANDLE mapping = ::CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, static_cast<DWORD>(MemorySize), name.c_str());
	if(!mapping)
		return;
	memory = static_cast<BYTE *>(::MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, MemorySize));
	WNDCLASSW cls{};
	cls.lpfnWndProc = BridgeProc;
	cls.hInstance = ::GetModuleHandleW(nullptr);
	cls.lpszClassName = L"OpenFMTShellBridge";
	::RegisterClassW(&cls);
	::CreateWindowExW(0, cls.lpszClassName, name.c_str(), WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, cls.hInstance, nullptr);
}

}  // namespace qs

#endif  // _WIN32
