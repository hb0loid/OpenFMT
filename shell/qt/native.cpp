/*
 * native.cpp
 * ----------
 * Purpose: Where windows of the layer meet real ones: files dragged in, clipboard, title bar, windows of plugins.
 * Authors: OpenFMT
 */

#include "qs.h"
#include "theme.h"

#include <dwmapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>

#ifndef _WIN32
#include "../linux/events.h"
#endif

namespace qs
{

namespace
{

// Windows отдаёт перетаскиваемое настоящему окну верхнего уровня, а принять его может любое наше внутри
class DropSite final : public IDropTarget
{
public:
	explicit DropSite(HWND top) : m_top(top) {}

	STDMETHOD(QueryInterface)(REFIID id, void **object) override
	{
		if(id != IID_IUnknown && id != IID_IDropTarget)
			return *object = nullptr, E_NOINTERFACE;
		*object = this;
		AddRef();
		return S_OK;
	}
	STDMETHOD_(ULONG, AddRef)() override { return ++m_count; }
	STDMETHOD_(ULONG, Release)() override
	{
		const ULONG count = --m_count;
		if(!count)
			delete this;
		return count;
	}

	STDMETHOD(DragEnter)(IDataObject *data, DWORD keys, POINTL point, DWORD *effect) override
	{
		const Depth depth;
		Leave();
		data->AddRef();
		m_data = data;
		m_files = FilesIn(data);
		return Move(keys, point, effect);
	}
	STDMETHOD(DragOver)(DWORD keys, POINTL point, DWORD *effect) override
	{
		const Depth depth;
		return Move(keys, point, effect);
	}
	STDMETHOD(DragLeave)() override
	{
		const Depth depth;
		Leave();
		return S_OK;
	}
	STDMETHOD(Drop)(IDataObject *data, DWORD keys, POINTL point, DWORD *effect) override
	{
		const Depth depth;
		if(!m_data)
		{
			DWORD ignored = *effect;
			DragEnter(data, keys, point, &ignored);
		}
		HRESULT result = S_OK;
		if(Win *target = Find(point); !target)
		{
			*effect = DROPEFFECT_NONE;
		} else if(IDropTarget *drop = target->dropTarget)
		{
			m_over = nullptr;
			drop->AddRef();
			result = drop->Drop(data, keys, point, effect);
			drop->Release();
		} else
		{
			*effect &= DROPEFFECT_COPY;
			SendFiles(*target, data, QPoint(point.x, point.y));
		}
		Leave();
		return result;
	}

private:
	~DropSite() { Leave(); }

	static FORMATETC FileFormat() { return {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; }
	static bool FilesIn(IDataObject *data)
	{
		FORMATETC format = FileFormat();
		return data->QueryGetData(&format) == S_OK;
	}

	// Ближайшее вверх от указателя окно, которое принимает перетаскиваемое
	Win *Find(POINTL point) const
	{
		Win *top = W(m_top);
		if(!top || !top->Enabled())
			return nullptr;
		Win *win = HitTest(top, QPoint(point.x, point.y), false);
		if(!win)
			win = top;
		while(win && !win->dropTarget && !((win->exStyle & WS_EX_ACCEPTFILES) && m_files))
			win = win->Child() ? win->parent : nullptr;
		return win;
	}

	HRESULT Move(DWORD keys, POINTL point, DWORD *effect)
	{
		Win *target = Find(point);
		const HWND wnd = target ? target->hwnd : nullptr;
		IDropTarget *drop = target ? target->dropTarget : nullptr;
		if(drop)
			drop->AddRef();
		HRESULT result = S_OK;
		if(wnd != m_over)
		{
			LeaveWindow();
			m_over = wnd;
			if(drop)
				result = drop->DragEnter(m_data, keys, point, effect);
		} else if(drop)
		{
			result = drop->DragOver(keys, point, effect);
		}
		if(drop)
			drop->Release();
		else
			*effect = target ? (*effect & DROPEFFECT_COPY) : DROPEFFECT_NONE;
		return result;
	}

	void LeaveWindow()
	{
		if(Win *win = W(std::exchange(m_over, nullptr)); win && win->dropTarget)
			win->dropTarget->DragLeave();
	}
	void Leave()
	{
		LeaveWindow();
		if(m_data)
			std::exchange(m_data, nullptr)->Release();
		m_files = false;
	}

	static void SendFiles(Win &win, IDataObject *data, QPoint screen)
	{
		FORMATETC format = FileFormat();
		STGMEDIUM medium{};
		if(FAILED(data->GetData(&format, &medium)))
			return;
		const HGLOBAL copy = ::OleDuplicateData(medium.hGlobal, CF_HDROP, GMEM_MOVEABLE);
		::ReleaseStgMedium(&medium);
		if(!copy)
			return;
		// Место, где отпустили, программа читает из этого же блока памяти
		const QPoint point = screen - win.Origin();
		auto *drop = static_cast<DROPFILES *>(::GlobalLock(copy));
		drop->pt = {point.x(), point.y()};
		drop->fNC = !QRect(QPoint(), win.ClientSize()).contains(point);
		::GlobalUnlock(copy);
		QS_PostMessage(win.hwnd, WM_DROPFILES, reinterpret_cast<WPARAM>(copy), 0);
	}

	std::atomic<ULONG> m_count{1};
	const HWND m_top;
	HWND m_over = nullptr;
	IDataObject *m_data = nullptr;
	bool m_files = false;
};

}  // namespace

void ThemeTitle(Win &win)
{
	const HWND native = win.Native();
	if(!native || (win.style & WS_CAPTION) != WS_CAPTION)
		return;
	const BOOL dark = Colors().dark;
	::DwmSetWindowAttribute(native, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
	// Заголовок того же цвета, что и окно; в светлой теме — как у всех
	const COLORREF face = dark ? qsGetSysColor(COLOR_BTNFACE) : 0xFFFFFFFF, text = dark ? qsGetSysColor(COLOR_BTNTEXT) : 0xFFFFFFFF;
	::DwmSetWindowAttribute(native, DWMWA_CAPTION_COLOR, &face, sizeof(face));
	::DwmSetWindowAttribute(native, DWMWA_TEXT_COLOR, &text, sizeof(text));
}

void NativeReady(Win &win)
{
	const HWND native = win.Native();
	if(!native)
		return;
	ThemeTitle(win);
	if(!G().quiet)
		win.dpi = NativeDpi(native);
	if(win.dpi != SystemDpi())
		G().mixedDpi = true;
	if(ClassIs(&win, TOOLTIPS_CLASSW))
		return;
	// Qt ставит на каждое окно своего приёмника, наш его сменяет
	::RevokeDragDrop(native);
	auto *site = new DropSite(win.hwnd);
	::RegisterDragDrop(native, site);
	site->Release();
}

}  // namespace qs

using namespace qs;

HRESULT WINAPI QS_RegisterDragDrop(HWND wnd, LPDROPTARGET target)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? DRAGDROP_E_INVALIDHWND : ::RegisterDragDrop(wnd, target);
	if(win->dropTarget)
		return DRAGDROP_E_ALREADYREGISTERED;
	target->AddRef();
	win->dropTarget = target;
	return S_OK;
}

HRESULT WINAPI QS_RevokeDragDrop(HWND wnd)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? DRAGDROP_E_INVALIDHWND : ::RevokeDragDrop(wnd);
	if(!win->dropTarget)
		return DRAGDROP_E_NOTREGISTERED;
	std::exchange(win->dropTarget, nullptr)->Release();
	return S_OK;
}

void WINAPI QS_DragAcceptFiles(HWND wnd, BOOL accept)
{
	if(Win *win = W(wnd))
		win->exStyle = accept ? (win->exStyle | WS_EX_ACCEPTFILES) : (win->exStyle & ~WS_EX_ACCEPTFILES);
	else if(!IsFake(wnd))
		::DragAcceptFiles(wnd, accept);
}

// На проверках ни чужих программ, ни действий с файлами: рядом работает автор
HINSTANCE WINAPI QS_ShellExecute(HWND wnd, LPCWSTR verb, LPCWSTR file, LPCWSTR parameters, LPCWSTR directory, int show)
{
	if(G().quiet)
	{
		Log("ShellExecute %ls %ls", file ? file : L"", parameters ? parameters : L"");
		return reinterpret_cast<HINSTANCE>(static_cast<INT_PTR>(42));
	}
	return ::ShellExecuteW(QS_NativeWindow(wnd), verb, file, parameters, directory, show);
}

int WINAPI QS_SHFileOperation(LPSHFILEOPSTRUCTW operation)
{
	SHFILEOPSTRUCTW own = *operation;
	own.hwnd = QS_NativeWindow(own.hwnd);
	if(G().quiet)
	{
		Log("SHFileOperation %u %ls", own.wFunc, own.pFrom ? own.pFrom : L"");
		return ERROR_CANCELLED;
	}
	const int result = ::SHFileOperationW(&own);
	operation->fAnyOperationsAborted = own.fAnyOperationsAborted;
	return result;
}

/////////////////////////////////////////////////////////////////////////////
// Клавиши и мышь. На проверках их нажимает мост (bridge.cpp).

SHORT WINAPI QS_GetKeyState(int key) { return G().quiet ? static_cast<SHORT>(G().keys[key & 0xFF] & 0x80 ? 0x8000 : 0) : ::GetKeyState(key); }
SHORT WINAPI QS_GetAsyncKeyState(int key) { return G().quiet ? QS_GetKeyState(key) : ::GetAsyncKeyState(key); }

BOOL WINAPI QS_GetKeyboardState(PBYTE state)
{
	if(!G().quiet)
		return ::GetKeyboardState(state);
	std::copy(std::begin(G().keys), std::end(G().keys), state);
	return TRUE;
}

BOOL WINAPI QS_GetCursorPos(LPPOINT point)
{
	if(!G().quiet)
		return ::GetCursorPos(point);
	*point = G().cursor;
	return TRUE;
}

QPoint qs::CursorPos()
{
	POINT point{};
	QS_GetCursorPos(&point);
	return Q(point);
}

UINT WINAPI QS_SendInput(UINT count, LPINPUT input, int size) { return G().quiet ? count : ::SendInput(count, input, size); }

/////////////////////////////////////////////////////////////////////////////
// Буфер обмена

namespace
{

std::map<UINT, HANDLE> ownClipboard;

// На проверках буфер у каждой копии свой: буфер автора не трогаем.
// В отдельной станции окон он и так отдельный, там проверяется настоящий
bool PrivateClipboard()
{
	static const bool own = []
	{
		wchar_t station[64]{};
		::GetUserObjectInformationW(::GetProcessWindowStation(), UOI_NAME, station, sizeof(station), nullptr);
		return G().quiet && (!station[0] || !_wcsicmp(station, L"WinSta0"));
	}();
	return own;
}

}  // namespace

BOOL WINAPI QS_OpenClipboard(HWND owner) { return PrivateClipboard() || ::OpenClipboard(QS_NativeWindow(owner)); }
BOOL WINAPI QS_CloseClipboard() { return PrivateClipboard() || ::CloseClipboard(); }

BOOL WINAPI QS_EmptyClipboard()
{
	if(!PrivateClipboard())
		return ::EmptyClipboard();
	for(const auto &[format, data] : ownClipboard)
		::GlobalFree(data);
	ownClipboard.clear();
	return TRUE;
}

HANDLE WINAPI QS_SetClipboardData(UINT format, HANDLE data)
{
	if(!PrivateClipboard())
		return ::SetClipboardData(format, data);
	if(const auto old = ownClipboard.find(format); old != ownClipboard.end() && old->second != data)
		::GlobalFree(old->second);
	ownClipboard[format] = data;
	return data;
}

HANDLE WINAPI QS_GetClipboardData(UINT format)
{
	if(!PrivateClipboard())
		return ::GetClipboardData(format);
	if(const auto found = ownClipboard.find(format); found != ownClipboard.end())
		return found->second;
	// Текст одного вида Windows сама переводит в другой
	const auto other = ownClipboard.find(format == CF_UNICODETEXT ? CF_TEXT : CF_UNICODETEXT);
	if((format != CF_TEXT && format != CF_UNICODETEXT) || other == ownClipboard.end())
		return nullptr;
	const void *source = ::GlobalLock(other->second);
	HGLOBAL made = nullptr;
	if(format == CF_UNICODETEXT)
	{
		const int size = ::MultiByteToWideChar(CP_ACP, 0, static_cast<const char *>(source), -1, nullptr, 0);
		made = ::GlobalAlloc(GMEM_MOVEABLE, static_cast<size_t>(size) * sizeof(wchar_t));
		::MultiByteToWideChar(CP_ACP, 0, static_cast<const char *>(source), -1, static_cast<wchar_t *>(::GlobalLock(made)), size);
	} else
	{
		const int size = ::WideCharToMultiByte(CP_ACP, 0, static_cast<const wchar_t *>(source), -1, nullptr, 0, nullptr, nullptr);
		made = ::GlobalAlloc(GMEM_MOVEABLE, static_cast<size_t>(size));
		::WideCharToMultiByte(CP_ACP, 0, static_cast<const wchar_t *>(source), -1, static_cast<char *>(::GlobalLock(made)), size, nullptr, nullptr);
	}
	::GlobalUnlock(made);
	::GlobalUnlock(other->second);
	return ownClipboard[format] = made;
}

BOOL WINAPI QS_IsClipboardFormatAvailable(UINT format)
{
	if(!PrivateClipboard())
		return ::IsClipboardFormatAvailable(format);
	return ownClipboard.count(format) || ((format == CF_TEXT || format == CF_UNICODETEXT) && (ownClipboard.count(CF_TEXT) || ownClipboard.count(CF_UNICODETEXT)));
}

namespace qs
{

void SetClipboardText(HWND owner, const std::wstring &text)
{
	if(!QS_OpenClipboard(owner))
		return;
	QS_EmptyClipboard();
	const size_t size = (text.size() + 1) * sizeof(wchar_t);
	const HGLOBAL data = ::GlobalAlloc(GMEM_MOVEABLE, size);
	std::memcpy(::GlobalLock(data), text.c_str(), size);
	::GlobalUnlock(data);
	QS_SetClipboardData(CF_UNICODETEXT, data);
	QS_CloseClipboard();
}

std::wstring ClipboardText(HWND owner)
{
	std::wstring text;
	if(!QS_OpenClipboard(owner))
		return text;
	if(const HANDLE data = QS_GetClipboardData(CF_UNICODETEXT))
	{
		if(const auto *source = static_cast<const wchar_t *>(::GlobalLock(data)))
			text.assign(source, ::wcsnlen(source, ::GlobalSize(data) / sizeof(wchar_t)));
		::GlobalUnlock(data);
	}
	QS_CloseClipboard();
	return text;
}

}  // namespace qs

// Настоящее окно верхнего уровня, внутри которого лежит наше
HWND WINAPI QS_NativeWindow(HWND wnd)
{
	Win *win = W(wnd);
	return win ? win->Top()->Native() : (IsFake(wnd) ? nullptr : wnd);
}

// Настоящее дочернее окно на месте нашего: в нём рисует чужой код, например редактор плагина
HWND WINAPI QS_NativeArea(HWND wnd)
{
	Win *win = W(wnd);
	if(!win || !win->area)
		return IsFake(wnd) ? nullptr : wnd;
	win->area->setAttribute(Qt::WA_DontCreateNativeAncestors);
	win->area->setAttribute(Qt::WA_NativeWindow);
	const HWND native = reinterpret_cast<HWND>(win->area->winId());
	AddNativeArea(*win);
#ifndef _WIN32
	QGuiApplication::sync();  // у плагина своя связь с X-сервером, окно должно уже быть там
	WatchEmbedded(win->area->winId());
#endif
	return native;
}

#ifndef _WIN32
extern "C" void **MenuFunction(const char *name);  // shell/linux/menus.cpp
#endif

decltype(&QS_CreateWindowEx) qsCreateWindowEx = QS_CreateWindowEx;
decltype(&QS_SetWindowText) qsSetWindowText = QS_SetWindowText;
decltype(&QS_SetDlgItemText) qsSetDlgItemText = QS_SetDlgItemText;
decltype(&QS_SendMessage) qsSendMessage = QS_SendMessage;
decltype(&QS_MessageBox) qsMessageBox = QS_MessageBox;
decltype(&QS_DrawText) qsDrawText = QS_DrawText;

bool WINAPI QS_HookFunction(const char *name, void *hook, void **original)
{
	const struct
	{
		const char *name;
		void **place;
	} table[] = {
		{"CreateWindowExW", reinterpret_cast<void **>(&qsCreateWindowEx)},
		{"SetWindowTextW", reinterpret_cast<void **>(&qsSetWindowText)},
		{"SetDlgItemTextW", reinterpret_cast<void **>(&qsSetDlgItemText)},
		{"SendMessageW", reinterpret_cast<void **>(&qsSendMessage)},
		{"MessageBoxW", reinterpret_cast<void **>(&qsMessageBox)},
		{"DrawTextW", reinterpret_cast<void **>(&qsDrawText)},
		{"GetSysColor", reinterpret_cast<void **>(&qsGetSysColor)},
		{"GetSysColorBrush", reinterpret_cast<void **>(&qsGetSysColorBrush)}};
	for(const auto &entry : table)
	{
		if(::lstrcmpA(entry.name, name))
			continue;
		*original = std::exchange(*entry.place, hook);
		return true;
	}
#ifndef _WIN32
	if(void **const place = MenuFunction(name))
	{
		*original = std::exchange(*place, hook);
		return true;
	}
#endif
	return false;
}

void WINAPI QS_SetShortForm(int (*shorter)(const wchar_t *text, wchar_t *out, int size)) { G().shortForm = shorter; }

void WINAPI QS_SetPreTranslate(BOOL (*filter)(MSG *msg)) { G().preTranslate = filter; }
