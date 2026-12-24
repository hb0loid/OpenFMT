/*
 * ole.cpp
 * -------
 * Purpose: Drag & drop from other programs for the MFC replacement.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"

/////////////////////////////////////////////////////////////////////////////
// COleDataObject

namespace
{

FORMATETC MemoryFormat(CLIPFORMAT format) { return {format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; }

}  // namespace

BOOL COleDataObject::IsDataAvailable(CLIPFORMAT format, LPFORMATETC etc)
{
	FORMATETC memory = MemoryFormat(format);
	return m_lpDataObject != nullptr && m_lpDataObject->QueryGetData(etc ? etc : &memory) == S_OK;
}

BOOL COleDataObject::GetData(CLIPFORMAT format, LPSTGMEDIUM medium, LPFORMATETC etc)
{
	FORMATETC any = MemoryFormat(format);
	any.tymed = static_cast<DWORD>(-1);
	return m_lpDataObject != nullptr && SUCCEEDED(m_lpDataObject->GetData(etc ? etc : &any, medium));
}

HGLOBAL COleDataObject::GetGlobalData(CLIPFORMAT format, LPFORMATETC etc)
{
	FORMATETC memory = MemoryFormat(format);
	STGMEDIUM medium{};
	if(m_lpDataObject == nullptr || FAILED(m_lpDataObject->GetData(etc ? etc : &memory, &medium)))
		return nullptr;
	if(medium.tymed == TYMED_HGLOBAL && medium.pUnkForRelease == nullptr)
		return medium.hGlobal;  // освободит тот, кто спросил
	HGLOBAL copy = nullptr;
	if(medium.tymed == TYMED_HGLOBAL)
	{
		const SIZE_T size = ::GlobalSize(medium.hGlobal);
		copy = ::GlobalAlloc(GMEM_MOVEABLE, size);
		if(copy != nullptr)
		{
			memcpy(::GlobalLock(copy), ::GlobalLock(medium.hGlobal), size);
			::GlobalUnlock(medium.hGlobal);
			::GlobalUnlock(copy);
		}
	}
	::ReleaseStgMedium(&medium);
	return copy;
}

/////////////////////////////////////////////////////////////////////////////
// COleDropTarget

class COleDropTarget::Interface final : public IDropTarget
{
public:
	explicit Interface(COleDropTarget &target) : m_target(target) {}
	~Interface() { Forget(); }

	STDMETHODIMP QueryInterface(REFIID id, void **object) override
	{
		if(id != IID_IUnknown && id != IID_IDropTarget)
		{
			*object = nullptr;
			return E_NOINTERFACE;
		}
		*object = static_cast<IDropTarget *>(this);
		return S_OK;
	}
	// Срок жизни — у COleDropTarget: он снимает регистрацию до удаления
	STDMETHODIMP_(ULONG) AddRef() override { return 2; }
	STDMETHODIMP_(ULONG) Release() override { return 1; }

	STDMETHODIMP DragEnter(IDataObject *data, DWORD keys, POINTL point, DWORD *effect) override
	{
		Forget();
		m_data.m_lpDataObject = data;
		if(data != nullptr)
			data->AddRef();
		*effect = Allowed(m_target.OnDragEnter(Window(), &m_data, keys, ToClient(point)), *effect);
		return S_OK;
	}
	STDMETHODIMP DragOver(DWORD keys, POINTL point, DWORD *effect) override
	{
		*effect = Allowed(m_target.OnDragOver(Window(), &m_data, keys, ToClient(point)), *effect);
		return S_OK;
	}
	STDMETHODIMP DragLeave() override
	{
		m_target.OnDragLeave(Window());
		Forget();
		return S_OK;
	}
	STDMETHODIMP Drop(IDataObject *data, DWORD keys, POINTL point, DWORD *effect) override
	{
		if(data != nullptr && data != m_data.m_lpDataObject)
		{
			Forget();
			m_data.m_lpDataObject = data;
			data->AddRef();
		}
		const CPoint client = ToClient(point);
		const DWORD chosen = Allowed(m_target.OnDragOver(Window(), &m_data, keys, client), *effect);
		DWORD done = m_target.OnDropEx(Window(), &m_data, chosen, *effect, client);
		if(done == static_cast<DWORD>(-1))
			done = (chosen != DROPEFFECT_NONE && m_target.OnDrop(Window(), &m_data, chosen, client)) ? chosen : DROPEFFECT_NONE;
		*effect = done;
		Forget();
		return S_OK;
	}

private:
	COleDropTarget &m_target;
	COleDataObject m_data;

	CWnd *Window() const { return CWnd::FromHandle(m_target.m_hWnd); }
	CPoint ToClient(POINTL point) const
	{
		CPoint client(point.x, point.y);
		::ScreenToClient(m_target.m_hWnd, &client);
		return client;
	}
	// Источник разрешает не всё: взять желаемое, иначе копирование, перенос или ссылку
	static DWORD Allowed(DWORD wanted, DWORD available)
	{
		if(wanted == DROPEFFECT_NONE || (wanted & available & ~static_cast<DWORD>(DROPEFFECT_SCROLL)))
			return wanted;
		for(const DWORD effect : {DROPEFFECT_COPY, DROPEFFECT_MOVE, DROPEFFECT_LINK})
		{
			if(effect & available)
				return effect;
		}
		return DROPEFFECT_NONE;
	}
	void Forget()
	{
		if(m_data.m_lpDataObject != nullptr)
			m_data.m_lpDataObject->Release();
		m_data.m_lpDataObject = nullptr;
	}
};

BOOL COleDropTarget::Register(CWnd *wnd)
{
	Revoke();
	auto object = std::make_unique<Interface>(*this);
	if(FAILED(::RegisterDragDrop(wnd->m_hWnd, object.get())))
		return FALSE;
	m_interface = object.release();
	m_hWnd = wnd->m_hWnd;
	return TRUE;
}

void COleDropTarget::Revoke()
{
	if(m_interface == nullptr)
		return;
	::RevokeDragDrop(m_hWnd);
	delete m_interface;
	m_interface = nullptr;
	m_hWnd = nullptr;
}
