/*
 * com.cpp
 * -------
 * Purpose: Objects, identifiers, files dragged in, opening files with other programs. No registry and no system objects here.
 * Authors: OpenFMT
 */

#include "system.h"

#include "../qt/qs.h"

#include <ole2.h>
#include <shlobj.h>
#include <shellapi.h>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QProcess>
#include <QtCore/QMimeData>
#include <QtCore/QUrl>
#include <QtCore/QUuid>
#include <QtGui/QDesktopServices>
#include <QtGui/QDropEvent>
#include <QtWidgets/QWidget>

#include <atomic>

extern "C"
{

/////////////////////////////////////////////////////////////////////////////
// Registry: empty

LSTATUS WINAPI RegOpenKeyExW(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY out) { return *out = nullptr, ERROR_FILE_NOT_FOUND; }
LSTATUS WINAPI RegOpenKeyW(HKEY, LPCWSTR, PHKEY out) { return *out = nullptr, ERROR_FILE_NOT_FOUND; }
LSTATUS WINAPI RegCreateKeyExW(HKEY, LPCWSTR, DWORD, LPWSTR, DWORD, REGSAM, LPSECURITY_ATTRIBUTES, PHKEY out, LPDWORD) { return *out = nullptr, ERROR_ACCESS_DENIED; }
LSTATUS WINAPI RegCloseKey(HKEY) { return ERROR_SUCCESS; }
LSTATUS WINAPI RegQueryValueExW(HKEY, LPCWSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD) { return ERROR_FILE_NOT_FOUND; }
LSTATUS WINAPI RegSetValueExW(HKEY, LPCWSTR, DWORD, DWORD, const BYTE *, DWORD) { return ERROR_ACCESS_DENIED; }
LSTATUS WINAPI RegEnumKeyW(HKEY, DWORD, LPWSTR, DWORD) { return ERROR_NO_MORE_ITEMS; }
LSTATUS WINAPI RegEnumKeyExW(HKEY, DWORD, LPWSTR, LPDWORD, LPDWORD, LPWSTR, LPDWORD, LPFILETIME) { return ERROR_NO_MORE_ITEMS; }

/////////////////////////////////////////////////////////////////////////////
// Objects

HRESULT WINAPI OleInitialize(LPVOID) { return S_OK; }
void WINAPI OleUninitialize(void) {}
HRESULT WINAPI CoInitialize(LPVOID) { return S_OK; }
HRESULT WINAPI CoInitializeEx(LPVOID, DWORD) { return S_OK; }
void WINAPI CoUninitialize(void) {}
HRESULT WINAPI CoCreateInstance(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *out) { return *out = nullptr, REGDB_E_CLASSNOTREG; }
LPVOID WINAPI CoTaskMemAlloc(SIZE_T size) { return malloc(size); }
LPVOID WINAPI CoTaskMemRealloc(LPVOID memory, SIZE_T size) { return realloc(memory, size); }
void WINAPI CoTaskMemFree(LPVOID memory) { free(memory); }

HRESULT WINAPI CoCreateGuid(GUID *out)
{
	const QUuid made = QUuid::createUuid();
	*out = {made.data1, made.data2, made.data3, {}};
	std::copy_n(made.data4, 8, out->Data4);
	return S_OK;
}

INT WINAPI StringFromGUID2(REFGUID id, LPOLESTR out, INT size)
{
	const std::wstring text = QUuid(id.Data1, id.Data2, id.Data3, id.Data4[0], id.Data4[1], id.Data4[2], id.Data4[3], id.Data4[4], id.Data4[5], id.Data4[6], id.Data4[7]).toString().toUpper().toStdWString();
	if(size <= static_cast<INT>(text.size()))
		return 0;
	wcscpy(out, text.c_str());
	return static_cast<INT>(text.size()) + 1;
}

HRESULT WINAPI StringFromCLSID(REFCLSID id, LPOLESTR *out)
{
	*out = static_cast<LPOLESTR>(CoTaskMemAlloc(40 * sizeof(OLECHAR)));
	StringFromGUID2(id, *out, 40);
	return S_OK;
}

HRESULT WINAPI CLSIDFromString(LPCOLESTR text, LPCLSID out)
{
	const QUuid made = QUuid::fromString(QString::fromWCharArray(text));
	*out = {made.data1, made.data2, made.data3, {}};
	std::copy_n(made.data4, 8, out->Data4);
	return made.isNull() ? CO_E_CLASSSTRING : S_OK;
}

HRESULT WINAPI IIDFromString(LPCOLESTR text, LPIID out) { return CLSIDFromString(text, out); }

// Перед текстом лежит его длина в байтах
BSTR WINAPI SysAllocStringLen(const OLECHAR *text, UINT length)
{
	auto *memory = static_cast<DWORD *>(calloc(1, 8 + (length + 1) * sizeof(OLECHAR)));
	memory[1] = static_cast<DWORD>(length * sizeof(OLECHAR));
	auto *made = reinterpret_cast<BSTR>(memory + 2);
	if(text)
		wmemcpy(made, text, length);
	return made;
}

BSTR WINAPI SysAllocString(const OLECHAR *text) { return text ? SysAllocStringLen(text, static_cast<UINT>(wcslen(text))) : nullptr; }
void WINAPI SysFreeString(BSTR text) { free(text ? reinterpret_cast<DWORD *>(text) - 2 : nullptr); }
UINT WINAPI SysStringLen(BSTR text) { return text ? reinterpret_cast<const DWORD *>(text)[-1] / sizeof(OLECHAR) : 0; }

HANDLE WINAPI OleDuplicateData(HANDLE source, CLIPFORMAT, UINT)
{
	const SIZE_T size = GlobalSize(source);
	const HGLOBAL made = GlobalAlloc(GMEM_MOVEABLE, size);
	if(made)
		memcpy(GlobalLock(made), GlobalLock(source), size);
	return made;
}

void WINAPI ReleaseStgMedium(STGMEDIUM *medium)
{
	if(medium->pUnkForRelease)
		medium->pUnkForRelease->Release();
	else if(medium->tymed == TYMED_HGLOBAL)
		GlobalFree(medium->hGlobal);
	*medium = {};
}

/////////////////////////////////////////////////////////////////////////////
// Files dragged in

namespace
{

class Files final : public IDataObject
{
public:
	explicit Files(const QMimeData &data)
	{
		for(const QUrl &url : data.urls())
		{
			if(url.isLocalFile())
				m_names += url.toLocalFile().toStdWString() + L'\0';
		}
		m_names += L'\0';
	}
	STDMETHOD(QueryInterface)(REFIID id, void **object) override
	{
		if(id != IID_IUnknown && id != IID_IDataObject)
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
	STDMETHOD(GetData)(FORMATETC *format, STGMEDIUM *medium) override
	{
		if(QueryGetData(format) != S_OK)
			return DV_E_FORMATETC;
		const size_t size = m_names.size() * sizeof(wchar_t);
		*medium = {};
		medium->tymed = TYMED_HGLOBAL;
		medium->hGlobal = GlobalAlloc(GHND, sizeof(DROPFILES) + size);
		auto *drop = static_cast<DROPFILES *>(GlobalLock(medium->hGlobal));
		drop->pFiles = sizeof(DROPFILES);
		drop->fWide = TRUE;
		memcpy(drop + 1, m_names.data(), size);
		return S_OK;
	}
	STDMETHOD(QueryGetData)(FORMATETC *format) override { return format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL) && m_names.size() > 1 ? S_OK : DV_E_FORMATETC; }
	STDMETHOD(GetDataHere)(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
	STDMETHOD(GetCanonicalFormatEtc)(FORMATETC *, FORMATETC *) override { return E_NOTIMPL; }
	STDMETHOD(SetData)(FORMATETC *, STGMEDIUM *, BOOL) override { return E_NOTIMPL; }
	STDMETHOD(EnumFormatEtc)(DWORD, IEnumFORMATETC **) override { return E_NOTIMPL; }
	STDMETHOD(DAdvise)(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override { return OLE_E_ADVISENOTSUPPORTED; }
	STDMETHOD(DUnadvise)(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
	STDMETHOD(EnumDAdvise)(IEnumSTATDATA **) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
	std::atomic<ULONG> m_count{1};
	std::wstring m_names;
};

// События Qt — тому, кто ждёт их в виде Windows
class DropFilter final : public QObject
{
public:
	DropFilter(QWidget *widget, IDropTarget *target) : QObject(widget), m_target(target) { m_target->AddRef(); }
	~DropFilter() override { m_target->Release(); }

	bool eventFilter(QObject *object, QEvent *event) override
	{
		auto *widget = static_cast<QWidget *>(object);
		switch(event->type())
		{
		case QEvent::DragEnter:
		case QEvent::DragMove:
		case QEvent::Drop:
		{
			auto &drop = *static_cast<QDropEvent *>(event);
			const QPoint at = widget->mapToGlobal(drop.position().toPoint());
			DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
			auto *data = new Files(*drop.mimeData());
			if(event->type() == QEvent::DragEnter)
				m_target->DragEnter(data, MK_LBUTTON, {at.x(), at.y()}, &effect);
			else if(event->type() == QEvent::DragMove)
				m_target->DragOver(MK_LBUTTON, {at.x(), at.y()}, &effect);
			else
				m_target->Drop(data, 0, {at.x(), at.y()}, &effect);
			data->Release();
			drop.setDropAction(effect & DROPEFFECT_COPY ? Qt::CopyAction : effect & DROPEFFECT_MOVE ? Qt::MoveAction : effect & DROPEFFECT_LINK ? Qt::LinkAction : Qt::IgnoreAction);
			// Вход принимается всегда: место, куда можно бросить, выяснится по дороге
			drop.setAccepted(event->type() == QEvent::DragEnter || drop.dropAction() != Qt::IgnoreAction);
			return true;
		}
		case QEvent::DragLeave:
			m_target->DragLeave();
			return true;
		default:
			return false;
		}
	}

private:
	IDropTarget *m_target;
};

}  // namespace

HRESULT WINAPI RegisterDragDrop(HWND wnd, LPDROPTARGET target)
{
	QWidget *widget = QWidget::find(reinterpret_cast<WId>(wnd));
	if(!widget)
		return DRAGDROP_E_INVALIDHWND;
	widget->setAcceptDrops(true);
	widget->installEventFilter(new DropFilter(widget, target));
	return S_OK;
}

HRESULT WINAPI RevokeDragDrop(HWND) { return S_OK; }

UINT WINAPI DragQueryFileW(HDROP handle, UINT index, LPWSTR out, UINT size)
{
	const auto *drop = reinterpret_cast<const DROPFILES *>(handle);
	const auto *name = reinterpret_cast<const wchar_t *>(reinterpret_cast<const char *>(drop) + drop->pFiles);
	UINT count = 0;
	for(; *name && count != index; name += wcslen(name) + 1)
		count++;
	if(index == ~0u)
		return count;
	if(!*name)
		return 0;
	if(out && size)
		lstrcpynW(out, name, static_cast<int>(size));
	return static_cast<UINT>(out ? wcslen(out) : wcslen(name));
}

BOOL WINAPI DragQueryPoint(HDROP handle, POINT *point)
{
	const auto *drop = reinterpret_cast<const DROPFILES *>(handle);
	*point = drop->pt;
	return !drop->fNC;
}

void WINAPI DragFinish(HDROP handle) { GlobalFree(reinterpret_cast<HGLOBAL>(handle)); }
void WINAPI DragAcceptFiles(HWND, BOOL) {}

/////////////////////////////////////////////////////////////////////////////
// Other programs and actions with files

HINSTANCE WINAPI ShellExecuteW(HWND, LPCWSTR, LPCWSTR file, LPCWSTR parameters, LPCWSTR, INT)
{
	QString what = QString::fromWCharArray(file ? file : L"");
	// «Показать в проводнике»: открывается папка с этим файлом
	if(what.compare(QLatin1String("explorer.exe"), Qt::CaseInsensitive) == 0 || what.compare(QLatin1String("explorer"), Qt::CaseInsensitive) == 0)
	{
		what = QString::fromWCharArray(parameters ? parameters : L"");
		if(what.startsWith(QLatin1String("/select,")))
			what = QFileInfo(what.mid(8).remove(QLatin1Char('"')).replace(QLatin1Char('\\'), QLatin1Char('/'))).path();
	}
	if(parameters && what.startsWith(QLatin1Char('/')) && QFileInfo(what).isExecutable() && !QFileInfo(what).isDir())
		return reinterpret_cast<HINSTANCE>(static_cast<INT_PTR>(QProcess::startDetached(what, QProcess::splitCommand(QString::fromWCharArray(parameters))) ? 42 : SE_ERR_ACCESSDENIED));
	const bool address = what.contains(QLatin1String("://")) || what.startsWith(QLatin1String("mailto:"));
	const bool good = QDesktopServices::openUrl(address ? QUrl(what) : QUrl::fromLocalFile(what.remove(QLatin1Char('"')).replace(QLatin1Char('\\'), QLatin1Char('/'))));
	return reinterpret_cast<HINSTANCE>(static_cast<INT_PTR>(good ? 42 : SE_ERR_NOASSOC));
}

int WINAPI SHFileOperationW(LPSHFILEOPSTRUCTW operation)
{
	const auto list = [](LPCWSTR text)
	{
		std::vector<std::string> names;
		for(; text && *text; text += wcslen(text) + 1)
			names.push_back(NativePath(text));
		return names;
	};
	const std::vector<std::string> from = list(operation->pFrom), to = list(operation->pTo);
	operation->fAnyOperationsAborted = FALSE;
	for(size_t i = 0; i < from.size(); i++)
	{
		const QString source = QString::fromStdString(from[i]);
		QString target = to.empty() ? QString() : QString::fromStdString(to[std::min(i, to.size() - 1)]);
		if(operation->wFunc != FO_DELETE && QFileInfo(target).isDir())
			target += QLatin1Char('/') + QFileInfo(source).fileName();
		bool good = false;
		switch(operation->wFunc)
		{
		case FO_DELETE:
			good = (operation->fFlags & FOF_ALLOWUNDO) ? QFile::moveToTrash(source) : QFileInfo(source).isDir() ? QDir(source).removeRecursively() : QFile::remove(source);
			break;
		case FO_MOVE:
		case FO_RENAME: good = MoveFileW(source.toStdWString().c_str(), target.toStdWString().c_str()) != FALSE; break;
		case FO_COPY: good = CopyFileW(source.toStdWString().c_str(), target.toStdWString().c_str(), FALSE) != FALSE; break;
		}
		if(!good)
			return static_cast<int>(ERROR_ACCESS_DENIED);
	}
	return 0;
}

HRESULT WINAPI SHCreateItemFromParsingName(PCWSTR, IBindCtx *, REFIID, void **out) { return *out = nullptr, E_NOTIMPL; }

}  // extern "C"
