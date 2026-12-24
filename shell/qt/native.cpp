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
		while(win && !win->dropTarget && !(win->acceptFiles && m_files))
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
	const COLORREF face = dark ? ::GetSysColor(COLOR_BTNFACE) : 0xFFFFFFFF, text = dark ? ::GetSysColor(COLOR_BTNTEXT) : 0xFFFFFFFF;
	::DwmSetWindowAttribute(native, DWMWA_CAPTION_COLOR, &face, sizeof(face));
	::DwmSetWindowAttribute(native, DWMWA_TEXT_COLOR, &text, sizeof(text));
}

void NativeReady(Win &win)
{
	const HWND native = win.Native();
	if(!native)
		return;
	ThemeTitle(win);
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
		win->acceptFiles = accept != FALSE;
	else if(!IsFake(wnd))
		::DragAcceptFiles(wnd, accept);
}

BOOL WINAPI QS_OpenClipboard(HWND owner) { return ::OpenClipboard(QS_NativeWindow(owner)); }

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
	return reinterpret_cast<HWND>(win->area->winId());
}

decltype(&QS_CreateWindowEx) qsCreateWindowEx = QS_CreateWindowEx;
decltype(&QS_SetWindowText) qsSetWindowText = QS_SetWindowText;
decltype(&QS_SetDlgItemText) qsSetDlgItemText = QS_SetDlgItemText;
decltype(&QS_SendMessage) qsSendMessage = QS_SendMessage;
decltype(&QS_MessageBox) qsMessageBox = QS_MessageBox;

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
		{"MessageBoxW", reinterpret_cast<void **>(&qsMessageBox)}};
	for(const auto &entry : table)
	{
		if(::lstrcmpA(entry.name, name))
			continue;
		*original = std::exchange(*entry.place, hook);
		return true;
	}
	return false;
}

void WINAPI QS_SetPreTranslate(BOOL (*filter)(MSG *msg)) { G().preTranslate = filter; }
