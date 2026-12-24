/*
 * gdi.cpp
 * -------
 * Purpose: Drawing classes of the MFC replacement.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"

using shell::State;

IMPLEMENT_DYNCREATE(CGdiObject, CObject)
IMPLEMENT_DYNAMIC(CPen, CGdiObject)
IMPLEMENT_DYNAMIC(CBrush, CGdiObject)
IMPLEMENT_DYNAMIC(CFont, CGdiObject)
IMPLEMENT_DYNAMIC(CBitmap, CGdiObject)
IMPLEMENT_DYNAMIC(CRgn, CGdiObject)
IMPLEMENT_DYNCREATE(CDC, CObject)
IMPLEMENT_DYNAMIC(CPaintDC, CDC)
IMPLEMENT_DYNAMIC(CClientDC, CDC)
IMPLEMENT_DYNAMIC(CWindowDC, CDC)
IMPLEMENT_DYNCREATE(CMenu, CObject)
IMPLEMENT_DYNCREATE(CImageList, CObject)

namespace
{

// Обёртки вокруг чужих описателей живут до ближайшего простоя (см. shell::CleanTemporary).
template <class Object, class Handle, class Map>
Object *Temporary(Map &map, Handle handle, Handle Object::*member)
{
	if(handle == nullptr)
		return nullptr;
	Object *&object = map[handle];
	if(object == nullptr)
	{
		object = new Object;
		object->*member = handle;
		object->m_temporary = true;
	}
	return object;
}

template <class Map>
void DeleteAll(Map &map)
{
	for(auto &item : map)
		delete item.second;
	map.clear();
}

}  // namespace

namespace shell
{

void CleanTemporary()
{
	ThreadState &state = State();
	DeleteAll(state.tempObjects);
	DeleteAll(state.tempDCs);
	DeleteAll(state.tempMenus);
	DeleteAll(state.tempImageLists);
	for(auto &item : state.tempWindows)
	{
		item.second->m_hWnd = nullptr;
		delete item.second;
	}
	state.tempWindows.clear();
}

}  // namespace shell

/////////////////////////////////////////////////////////////////////////////
// Objects

BOOL CGdiObject::DeleteObject()
{
	if(m_hObject == nullptr)
		return FALSE;
	HGDIOBJ object = Detach();
	return m_temporary ? TRUE : ::DeleteObject(object);
}

CGdiObject *PASCAL CGdiObject::FromHandle(HGDIOBJ object)
{
	return Temporary(State().tempObjects, object, &CGdiObject::m_hObject);
}

CBrush::CBrush(CBitmap *bitmap) { CreatePatternBrush(bitmap); }

BOOL CBrush::CreatePatternBrush(CBitmap *bitmap) { return Attach(::CreatePatternBrush(*bitmap)); }

BOOL CFont::CreatePointFont(int pointSize, LPCTSTR face, CDC *dc)
{
	HDC screen = dc ? nullptr : ::GetDC(nullptr);
	LOGFONT font{};
	font.lfCharSet = DEFAULT_CHARSET;
	font.lfHeight = -::MulDiv(pointSize, ::GetDeviceCaps(dc ? dc->m_hDC : screen, LOGPIXELSY), 720);
	lstrcpyn(font.lfFaceName, face, LF_FACESIZE);
	if(screen)
		::ReleaseDC(nullptr, screen);
	return CreateFontIndirect(&font);
}

BOOL CBitmap::CreateCompatibleBitmap(CDC *dc, int width, int height) { return Attach(::CreateCompatibleBitmap(dc->m_hDC, width, height)); }

/////////////////////////////////////////////////////////////////////////////
// Device contexts

CDC::~CDC()
{
	if(m_hDC != nullptr && !m_temporary)
		::DeleteDC(Detach());
}

CDC *PASCAL CDC::FromHandle(HDC dc)
{
	CDC *object = Temporary(State().tempDCs, dc, &CDC::m_hDC);
	if(object)
		object->m_hAttribDC = dc;
	return object;
}

CWnd *CDC::GetWindow() const { return CWnd::FromHandle(::WindowFromDC(m_hDC)); }

int CDC::GetTextFace(CString &face) const
{
	const int length = ::GetTextFace(m_hDC, 0, nullptr);
	const int result = ::GetTextFace(m_hDC, length, face.GetBuffer(length));
	face.ReleaseBuffer();
	return result;
}

CBrush *PASCAL CDC::GetHalftoneBrush()
{
	static HBRUSH brush = nullptr;
	if(brush == nullptr)
	{
		WORD pattern[8];
		for(int i = 0; i < 8; i++)
			pattern[i] = static_cast<WORD>(0x5555 << (i & 1));
		if(HBITMAP bitmap = ::CreateBitmap(8, 8, 1, 1, pattern))
		{
			brush = ::CreatePatternBrush(bitmap);
			::DeleteObject(bitmap);
		}
	}
	return CBrush::FromHandle(brush);
}

CPaintDC::CPaintDC(CWnd *wnd) : m_hWnd(wnd->m_hWnd) { Attach(::BeginPaint(m_hWnd, &m_ps)); }

CPaintDC::~CPaintDC()
{
	::EndPaint(m_hWnd, &m_ps);
	Detach();
}

CClientDC::CClientDC(CWnd *wnd) : m_hWnd(wnd->GetSafeHwnd()) { Attach(::GetDC(m_hWnd)); }

CClientDC::~CClientDC() { ::ReleaseDC(m_hWnd, Detach()); }

CWindowDC::CWindowDC(CWnd *wnd) : m_hWnd(wnd->GetSafeHwnd()) { Attach(::GetWindowDC(m_hWnd)); }

CWindowDC::~CWindowDC() { ::ReleaseDC(m_hWnd, Detach()); }

/////////////////////////////////////////////////////////////////////////////
// Menus

CMenu *PASCAL CMenu::FromHandle(HMENU menu) { return Temporary(State().tempMenus, menu, &CMenu::m_hMenu); }

BOOL CMenu::DestroyMenu()
{
	if(m_hMenu == nullptr)
		return FALSE;
	HMENU menu = Detach();
	return m_temporary ? TRUE : ::DestroyMenu(menu);
}

BOOL CMenu::TrackPopupMenu(UINT flags, int x, int y, CWnd *wnd, LPCRECT rect)
{
	HMENU &tracking = State().trackingMenu;
	HMENU previous = std::exchange(tracking, m_hMenu);
	const BOOL result = ::TrackPopupMenu(m_hMenu, flags, x, y, 0, wnd->GetSafeHwnd(), rect);
	tracking = previous;
	return result;
}

BOOL CMenu::TrackPopupMenuEx(UINT flags, int x, int y, CWnd *wnd, LPTPMPARAMS params)
{
	HMENU &tracking = State().trackingMenu;
	HMENU previous = std::exchange(tracking, m_hMenu);
	const BOOL result = ::TrackPopupMenuEx(m_hMenu, flags, x, y, wnd->GetSafeHwnd(), params);
	tracking = previous;
	return result;
}

int CMenu::GetMenuString(UINT id, CString &text, UINT flags) const
{
	const int length = ::GetMenuString(m_hMenu, id, nullptr, 0, flags);
	text.Empty();
	if(length > 0)
	{
		::GetMenuString(m_hMenu, id, text.GetBuffer(length + 1), length + 1, flags);
		text.ReleaseBuffer();
	}
	return length;
}

/////////////////////////////////////////////////////////////////////////////
// Image lists

CImageList *PASCAL CImageList::FromHandle(HIMAGELIST list) { return Temporary(State().tempImageLists, list, &CImageList::m_hImageList); }

BOOL CImageList::DeleteImageList()
{
	if(m_hImageList == nullptr)
		return FALSE;
	HIMAGELIST list = Detach();
	return m_temporary ? TRUE : ::ImageList_Destroy(list);
}
