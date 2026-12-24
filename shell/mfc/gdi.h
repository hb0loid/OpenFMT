/*
 * gdi.h
 * -----
 * Purpose: Drawing classes of the MFC replacement.
 * Notes  : Thin wrappers around GDI handles.
 * Authors: OpenFMT
 */

#pragma once

class CGdiObject : public CObject
{
	DECLARE_DYNCREATE(CGdiObject)
public:
	HGDIOBJ m_hObject = nullptr;

	CGdiObject() = default;
	~CGdiObject() override { DeleteObject(); }
	operator HGDIOBJ() const { return m_hObject; }
	HGDIOBJ GetSafeHandle() const { return this ? m_hObject : nullptr; }
	BOOL Attach(HGDIOBJ object) { m_hObject = object; return object != nullptr; }
	HGDIOBJ Detach() { HGDIOBJ object = m_hObject; m_hObject = nullptr; return object; }
	BOOL DeleteObject();
	int GetObject(int count, LPVOID object) const { return ::GetObject(m_hObject, count, object); }
	UINT GetObjectType() const { return ::GetObjectType(m_hObject); }
	BOOL CreateStockObject(int index) { return Attach(::GetStockObject(index)); }
	static CGdiObject *PASCAL FromHandle(HGDIOBJ object);
	bool m_temporary = false;  // обёртка вокруг чужого объекта: удалять его нельзя
};

class CPen : public CGdiObject
{
	DECLARE_DYNAMIC(CPen)
public:
	CPen() = default;
	CPen(int style, int width, COLORREF color) { Attach(::CreatePen(style, width, color)); }
	operator HPEN() const { return static_cast<HPEN>(m_hObject); }
	BOOL CreatePen(int style, int width, COLORREF color) { return Attach(::CreatePen(style, width, color)); }
	BOOL CreatePen(int style, int width, const LOGBRUSH *brush, int count = 0, const DWORD *dashes = nullptr) { return Attach(::ExtCreatePen(style, width, brush, count, dashes)); }
	int GetLogPen(LOGPEN *pen) { return ::GetObject(m_hObject, sizeof(LOGPEN), pen); }
	static CPen *PASCAL FromHandle(HPEN pen) { return static_cast<CPen *>(CGdiObject::FromHandle(pen)); }
};

class CBrush : public CGdiObject
{
	DECLARE_DYNAMIC(CBrush)
public:
	CBrush() = default;
	explicit CBrush(COLORREF color) { Attach(::CreateSolidBrush(color)); }
	explicit CBrush(CBitmap *bitmap);
	operator HBRUSH() const { return static_cast<HBRUSH>(m_hObject); }
	BOOL CreateSolidBrush(COLORREF color) { return Attach(::CreateSolidBrush(color)); }
	BOOL CreateHatchBrush(int index, COLORREF color) { return Attach(::CreateHatchBrush(index, color)); }
	BOOL CreatePatternBrush(CBitmap *bitmap);
	BOOL CreateSysColorBrush(int index) { return Attach(::GetSysColorBrush(index)); }
	int GetLogBrush(LOGBRUSH *brush) { return ::GetObject(m_hObject, sizeof(LOGBRUSH), brush); }
	static CBrush *PASCAL FromHandle(HBRUSH brush) { return static_cast<CBrush *>(CGdiObject::FromHandle(brush)); }
};

class CFont : public CGdiObject
{
	DECLARE_DYNAMIC(CFont)
public:
	CFont() = default;
	operator HFONT() const { return static_cast<HFONT>(m_hObject); }
	BOOL CreateFontIndirect(const LOGFONT *font) { return Attach(::CreateFontIndirect(font)); }
	BOOL CreateFont(int height, int width, int escapement, int orientation, int weight, BYTE italic, BYTE underline, BYTE strikeOut, BYTE charSet, BYTE outPrecision, BYTE clipPrecision, BYTE quality, BYTE pitch, LPCTSTR face)
	{
		return Attach(::CreateFont(height, width, escapement, orientation, weight, italic, underline, strikeOut, charSet, outPrecision, clipPrecision, quality, pitch, face));
	}
	BOOL CreatePointFont(int pointSize, LPCTSTR face, CDC *dc = nullptr);
	int GetLogFont(LOGFONT *font) { return ::GetObject(m_hObject, sizeof(LOGFONT), font); }
	static CFont *PASCAL FromHandle(HFONT font) { return static_cast<CFont *>(CGdiObject::FromHandle(font)); }
};

class CBitmap : public CGdiObject
{
	DECLARE_DYNAMIC(CBitmap)
public:
	CBitmap() = default;
	operator HBITMAP() const { return static_cast<HBITMAP>(m_hObject); }
	BOOL LoadBitmap(UINT id) { return Attach(::LoadBitmap(::GetModuleHandle(nullptr), MAKEINTRESOURCE(id))); }
	BOOL CreateBitmap(int width, int height, UINT planes, UINT bits, const void *data) { return Attach(::CreateBitmap(width, height, planes, bits, data)); }
	BOOL CreateCompatibleBitmap(CDC *dc, int width, int height);
	int GetBitmap(BITMAP *bitmap) const { return ::GetObject(m_hObject, sizeof(BITMAP), bitmap); }
	DWORD GetBitmapBits(DWORD count, LPVOID bits) const { return ::GetBitmapBits(static_cast<HBITMAP>(m_hObject), count, bits); }
	static CBitmap *PASCAL FromHandle(HBITMAP bitmap) { return static_cast<CBitmap *>(CGdiObject::FromHandle(bitmap)); }
};

class CRgn : public CGdiObject
{
	DECLARE_DYNAMIC(CRgn)
public:
	CRgn() = default;
	operator HRGN() const { return static_cast<HRGN>(m_hObject); }
	BOOL CreateRectRgn(int x1, int y1, int x2, int y2) { return Attach(::CreateRectRgn(x1, y1, x2, y2)); }
	BOOL CreateRectRgnIndirect(LPCRECT rect) { return Attach(::CreateRectRgnIndirect(rect)); }
	BOOL CreatePolygonRgn(const POINT *points, int count, int mode) { return Attach(::CreatePolygonRgn(points, count, mode)); }
	int CombineRgn(const CRgn *a, const CRgn *b, int mode) { return ::CombineRgn(*this, a ? static_cast<HRGN>(*a) : nullptr, b ? static_cast<HRGN>(*b) : nullptr, mode); }
	int GetRgnBox(LPRECT rect) const { return ::GetRgnBox(*this, rect); }
	int GetRegionData(LPRGNDATA data, int count) const { return ::GetRegionData(*this, count, data); }
	int OffsetRgn(int x, int y) { return ::OffsetRgn(*this, x, y); }
	int OffsetRgn(POINT p) { return ::OffsetRgn(*this, p.x, p.y); }
	BOOL PtInRegion(int x, int y) const { return ::PtInRegion(*this, x, y); }
	void SetRectRgn(LPCRECT r) { ::SetRectRgn(*this, r->left, r->top, r->right, r->bottom); }
	static CRgn *PASCAL FromHandle(HRGN rgn) { return static_cast<CRgn *>(CGdiObject::FromHandle(rgn)); }
};

class CDC : public CObject
{
	DECLARE_DYNCREATE(CDC)
public:
	HDC m_hDC = nullptr;
	HDC m_hAttribDC = nullptr;

	CDC() = default;
	~CDC() override;
	operator HDC() const { return m_hDC; }
	HDC GetSafeHdc() const { return this ? m_hDC : nullptr; }
	static CDC *PASCAL FromHandle(HDC dc);
	BOOL Attach(HDC dc) { m_hDC = m_hAttribDC = dc; return dc != nullptr; }
	HDC Detach() { HDC dc = m_hDC; m_hDC = m_hAttribDC = nullptr; return dc; }
	CWnd *GetWindow() const;

	BOOL CreateCompatibleDC(CDC *dc) { return Attach(::CreateCompatibleDC(dc ? dc->m_hDC : nullptr)); }
	BOOL CreateDC(LPCTSTR driver, LPCTSTR device, LPCTSTR output, const void *init) { return Attach(::CreateDC(driver, device, output, static_cast<const DEVMODE *>(init))); }
	BOOL DeleteDC() { return m_hDC != nullptr ? ::DeleteDC(Detach()) : FALSE; }
	int GetDeviceCaps(int index) const { return ::GetDeviceCaps(m_hDC, index); }
	int SaveDC() { return ::SaveDC(m_hDC); }
	BOOL RestoreDC(int saved) { return ::RestoreDC(m_hDC, saved); }

	CGdiObject *SelectStockObject(int index) { return CGdiObject::FromHandle(::SelectObject(m_hDC, ::GetStockObject(index))); }
	CPen *SelectObject(CPen *pen) { return static_cast<CPen *>(SelectGdi(pen)); }
	CBrush *SelectObject(CBrush *brush) { return static_cast<CBrush *>(SelectGdi(brush)); }
	CFont *SelectObject(CFont *font) { return static_cast<CFont *>(SelectGdi(font)); }
	CBitmap *SelectObject(CBitmap *bitmap) { return static_cast<CBitmap *>(SelectGdi(bitmap)); }
	int SelectObject(CRgn *rgn) { return static_cast<int>(reinterpret_cast<INT_PTR>(::SelectObject(m_hDC, *rgn))); }
	CGdiObject *SelectObject(CGdiObject *object) { return SelectGdi(object); }
	HGDIOBJ SelectObject(HGDIOBJ object) { return ::SelectObject(m_hDC, object); }

	COLORREF SetBkColor(COLORREF color) { return ::SetBkColor(m_hDC, color); }
	COLORREF GetBkColor() const { return ::GetBkColor(m_hDC); }
	int SetBkMode(int mode) { return ::SetBkMode(m_hDC, mode); }
	int GetBkMode() const { return ::GetBkMode(m_hDC); }
	COLORREF SetTextColor(COLORREF color) { return ::SetTextColor(m_hDC, color); }
	COLORREF GetTextColor() const { return ::GetTextColor(m_hDC); }
	UINT SetTextAlign(UINT flags) { return ::SetTextAlign(m_hDC, flags); }
	UINT GetTextAlign() const { return ::GetTextAlign(m_hDC); }
	int SetROP2(int mode) { return ::SetROP2(m_hDC, mode); }
	int SetStretchBltMode(int mode) { return ::SetStretchBltMode(m_hDC, mode); }
	int SetPolyFillMode(int mode) { return ::SetPolyFillMode(m_hDC, mode); }
	int SetGraphicsMode(int mode) { return ::SetGraphicsMode(m_hDC, mode); }
	COLORREF SetDCBrushColor(COLORREF color) { return ::SetDCBrushColor(m_hDC, color); }
	COLORREF SetDCPenColor(COLORREF color) { return ::SetDCPenColor(m_hDC, color); }
	int SetMapMode(int mode) { return ::SetMapMode(m_hDC, mode); }
	CPoint SetWindowOrg(int x, int y) { CPoint p; ::SetWindowOrgEx(m_hDC, x, y, &p); return p; }
	CPoint SetWindowOrg(POINT o) { return SetWindowOrg(o.x, o.y); }
	CPoint SetViewportOrg(int x, int y) { CPoint p; ::SetViewportOrgEx(m_hDC, x, y, &p); return p; }
	CPoint SetViewportOrg(POINT o) { return SetViewportOrg(o.x, o.y); }
	CPoint GetViewportOrg() const { CPoint p; ::GetViewportOrgEx(m_hDC, &p); return p; }
	CPoint SetBrushOrg(int x, int y) { CPoint p; ::SetBrushOrgEx(m_hDC, x, y, &p); return p; }
	BOOL DPtoLP(LPPOINT points, int count = 1) const { return ::DPtoLP(m_hDC, points, count); }
	BOOL DPtoLP(LPRECT rect) const { return ::DPtoLP(m_hDC, reinterpret_cast<LPPOINT>(rect), 2); }
	BOOL LPtoDP(LPPOINT points, int count = 1) const { return ::LPtoDP(m_hDC, points, count); }
	BOOL LPtoDP(LPRECT rect) const { return ::LPtoDP(m_hDC, reinterpret_cast<LPPOINT>(rect), 2); }

	int GetClipBox(LPRECT rect) const { return ::GetClipBox(m_hDC, rect); }
	BOOL PtVisible(int x, int y) const { return ::PtVisible(m_hDC, x, y); }
	BOOL RectVisible(LPCRECT rect) const { return ::RectVisible(m_hDC, rect); }
	int SelectClipRgn(CRgn *rgn) { return ::SelectClipRgn(m_hDC, rgn ? static_cast<HRGN>(*rgn) : nullptr); }
	int SelectClipRgn(CRgn *rgn, int mode) { return ::ExtSelectClipRgn(m_hDC, rgn ? static_cast<HRGN>(*rgn) : nullptr, mode); }
	int ExcludeClipRect(int x1, int y1, int x2, int y2) { return ::ExcludeClipRect(m_hDC, x1, y1, x2, y2); }
	int ExcludeClipRect(LPCRECT r) { return ::ExcludeClipRect(m_hDC, r->left, r->top, r->right, r->bottom); }
	int IntersectClipRect(int x1, int y1, int x2, int y2) { return ::IntersectClipRect(m_hDC, x1, y1, x2, y2); }
	int IntersectClipRect(LPCRECT r) { return ::IntersectClipRect(m_hDC, r->left, r->top, r->right, r->bottom); }

	CPoint MoveTo(int x, int y) { CPoint p; ::MoveToEx(m_hDC, x, y, &p); return p; }
	CPoint MoveTo(POINT to) { return MoveTo(to.x, to.y); }
	BOOL LineTo(int x, int y) { return ::LineTo(m_hDC, x, y); }
	BOOL LineTo(POINT to) { return ::LineTo(m_hDC, to.x, to.y); }
	BOOL Polyline(const POINT *points, int count) { return ::Polyline(m_hDC, points, count); }
	BOOL PolyBezier(const POINT *points, int count) { return ::PolyBezier(m_hDC, points, count); }
	BOOL PolyPolyline(const POINT *points, const DWORD *counts, int count) { return ::PolyPolyline(m_hDC, points, counts, count); }
	BOOL Polygon(const POINT *points, int count) { return ::Polygon(m_hDC, points, count); }
	BOOL PolyPolygon(const POINT *points, const INT *counts, int count) { return ::PolyPolygon(m_hDC, points, counts, count); }
	BOOL Rectangle(int x1, int y1, int x2, int y2) { return ::Rectangle(m_hDC, x1, y1, x2, y2); }
	BOOL Rectangle(LPCRECT r) { return ::Rectangle(m_hDC, r->left, r->top, r->right, r->bottom); }
	BOOL RoundRect(int x1, int y1, int x2, int y2, int w, int h) { return ::RoundRect(m_hDC, x1, y1, x2, y2, w, h); }
	BOOL RoundRect(LPCRECT r, POINT p) { return ::RoundRect(m_hDC, r->left, r->top, r->right, r->bottom, p.x, p.y); }
	BOOL Ellipse(int x1, int y1, int x2, int y2) { return ::Ellipse(m_hDC, x1, y1, x2, y2); }
	BOOL Ellipse(LPCRECT r) { return ::Ellipse(m_hDC, r->left, r->top, r->right, r->bottom); }
	BOOL Arc(LPCRECT r, POINT a, POINT b) { return ::Arc(m_hDC, r->left, r->top, r->right, r->bottom, a.x, a.y, b.x, b.y); }
	BOOL Arc(int x1, int y1, int x2, int y2, int x3, int y3, int x4, int y4) { return ::Arc(m_hDC, x1, y1, x2, y2, x3, y3, x4, y4); }
	COLORREF GetPixel(int x, int y) const { return ::GetPixel(m_hDC, x, y); }
	COLORREF GetPixel(POINT p) const { return ::GetPixel(m_hDC, p.x, p.y); }
	COLORREF SetPixel(int x, int y, COLORREF color) { return ::SetPixel(m_hDC, x, y, color); }
	COLORREF SetPixel(POINT p, COLORREF color) { return ::SetPixel(m_hDC, p.x, p.y, color); }
	BOOL SetPixelV(int x, int y, COLORREF color) { return ::SetPixelV(m_hDC, x, y, color); }

	void FillRect(LPCRECT rect, CBrush *brush) { ::FillRect(m_hDC, rect, *brush); }
	void FrameRect(LPCRECT rect, CBrush *brush) { ::FrameRect(m_hDC, rect, *brush); }
	void InvertRect(LPCRECT rect) { ::InvertRect(m_hDC, rect); }
	void FillSolidRect(LPCRECT rect, COLORREF color)
	{
		const COLORREF old = ::SetBkColor(m_hDC, color);
		::ExtTextOut(m_hDC, 0, 0, ETO_OPAQUE, rect, nullptr, 0, nullptr);
		::SetBkColor(m_hDC, old);
	}
	void FillSolidRect(int x, int y, int cx, int cy, COLORREF color) { const RECT r{x, y, x + cx, y + cy}; FillSolidRect(&r, color); }
	void Draw3dRect(int x, int y, int cx, int cy, COLORREF topLeft, COLORREF bottomRight)
	{
		FillSolidRect(x, y, cx - 1, 1, topLeft);
		FillSolidRect(x, y, 1, cy - 1, topLeft);
		FillSolidRect(x + cx, y, -1, cy, bottomRight);
		FillSolidRect(x, y + cy, cx, -1, bottomRight);
	}
	void Draw3dRect(LPCRECT r, COLORREF topLeft, COLORREF bottomRight) { Draw3dRect(r->left, r->top, r->right - r->left, r->bottom - r->top, topLeft, bottomRight); }
	BOOL DrawEdge(LPRECT rect, UINT edge, UINT flags) { return ::DrawEdge(m_hDC, rect, edge, flags); }
	BOOL DrawFrameControl(LPRECT rect, UINT type, UINT state) { return ::DrawFrameControl(m_hDC, rect, type, state); }
	void DrawFocusRect(LPCRECT rect) { ::DrawFocusRect(m_hDC, rect); }
	BOOL DrawIcon(int x, int y, HICON icon) { return ::DrawIcon(m_hDC, x, y, icon); }
	BOOL DrawIcon(POINT p, HICON icon) { return ::DrawIcon(m_hDC, p.x, p.y, icon); }

	BOOL PatBlt(int x, int y, int w, int h, DWORD rop) { return ::PatBlt(m_hDC, x, y, w, h, rop); }
	BOOL BitBlt(int x, int y, int w, int h, CDC *src, int xs, int ys, DWORD rop) { return ::BitBlt(m_hDC, x, y, w, h, src ? src->m_hDC : nullptr, xs, ys, rop); }
	BOOL StretchBlt(int x, int y, int w, int h, CDC *src, int xs, int ys, int ws, int hs, DWORD rop) { return ::StretchBlt(m_hDC, x, y, w, h, src ? src->m_hDC : nullptr, xs, ys, ws, hs, rop); }
	BOOL TransparentBlt(int x, int y, int w, int h, CDC *src, int xs, int ys, int ws, int hs, UINT color) { return ::TransparentBlt(m_hDC, x, y, w, h, src->GetSafeHdc(), xs, ys, ws, hs, color); }
	BOOL AlphaBlend(int x, int y, int w, int h, CDC *src, int xs, int ys, int ws, int hs, BLENDFUNCTION blend) { return ::AlphaBlend(m_hDC, x, y, w, h, src->GetSafeHdc(), xs, ys, ws, hs, blend); }
	BOOL GradientFill(TRIVERTEX *vertices, ULONG vertexCount, void *mesh, ULONG meshCount, DWORD mode) { return ::GradientFill(m_hDC, vertices, vertexCount, mesh, meshCount, mode); }

	BOOL TextOut(int x, int y, LPCTSTR text, int count) { return ::TextOut(m_hDC, x, y, text, count); }
	BOOL TextOut(int x, int y, const CString &text) { return ::TextOut(m_hDC, x, y, text, text.GetLength()); }
	BOOL ExtTextOut(int x, int y, UINT options, LPCRECT rect, LPCTSTR text, UINT count, LPINT dx) { return ::ExtTextOut(m_hDC, x, y, options, rect, text, count, dx); }
	BOOL ExtTextOut(int x, int y, UINT options, LPCRECT rect, const CString &text, LPINT dx) { return ::ExtTextOut(m_hDC, x, y, options, rect, text, text.GetLength(), dx); }
	int DrawText(LPCTSTR text, int count, LPRECT rect, UINT format) { return ::DrawText(m_hDC, text, count, rect, format); }
	int DrawText(const CString &text, LPRECT rect, UINT format) { return ::DrawText(m_hDC, text, text.GetLength(), rect, format); }
	CSize GetTextExtent(LPCTSTR text, int count) const { CSize s; ::GetTextExtentPoint32(m_hDC, text, count, &s); return s; }
	CSize GetTextExtent(const CString &text) const { return GetTextExtent(text, text.GetLength()); }
	BOOL GetTextMetrics(LPTEXTMETRIC metrics) const { return ::GetTextMetrics(m_hDC, metrics); }
	int GetTextFace(CString &face) const;
	DWORD GetLayout() const { return ::GetLayout(m_hDC); }

	BOOL BeginPath() { return ::BeginPath(m_hDC); }
	BOOL EndPath() { return ::EndPath(m_hDC); }
	BOOL CloseFigure() { return ::CloseFigure(m_hDC); }
	BOOL FillPath() { return ::FillPath(m_hDC); }
	BOOL StrokePath() { return ::StrokePath(m_hDC); }
	BOOL StrokeAndFillPath() { return ::StrokeAndFillPath(m_hDC); }

	CPen *GetCurrentPen() const { return CPen::FromHandle(static_cast<HPEN>(::GetCurrentObject(m_hDC, OBJ_PEN))); }
	CBrush *GetCurrentBrush() const { return CBrush::FromHandle(static_cast<HBRUSH>(::GetCurrentObject(m_hDC, OBJ_BRUSH))); }
	CFont *GetCurrentFont() const { return CFont::FromHandle(static_cast<HFONT>(::GetCurrentObject(m_hDC, OBJ_FONT))); }
	CBitmap *GetCurrentBitmap() const { return CBitmap::FromHandle(static_cast<HBITMAP>(::GetCurrentObject(m_hDC, OBJ_BITMAP))); }

	static CBrush *PASCAL GetHalftoneBrush();

	bool m_temporary = false;

private:
	CGdiObject *SelectGdi(const CGdiObject *object) { return CGdiObject::FromHandle(::SelectObject(m_hDC, object ? object->m_hObject : nullptr)); }
};

class CPaintDC : public CDC
{
	DECLARE_DYNAMIC(CPaintDC)
public:
	explicit CPaintDC(CWnd *wnd);
	~CPaintDC() override;
	PAINTSTRUCT m_ps{};
protected:
	HWND m_hWnd = nullptr;
};

class CClientDC : public CDC
{
	DECLARE_DYNAMIC(CClientDC)
public:
	explicit CClientDC(CWnd *wnd);
	~CClientDC() override;
protected:
	HWND m_hWnd = nullptr;
};

class CWindowDC : public CDC
{
	DECLARE_DYNAMIC(CWindowDC)
public:
	explicit CWindowDC(CWnd *wnd);
	~CWindowDC() override;
protected:
	HWND m_hWnd = nullptr;
};

class CMenu : public CObject
{
	DECLARE_DYNCREATE(CMenu)
public:
	HMENU m_hMenu = nullptr;

	CMenu() = default;
	~CMenu() override { DestroyMenu(); }
	operator HMENU() const { return m_hMenu; }
	HMENU GetSafeHmenu() const { return this ? m_hMenu : nullptr; }
	static CMenu *PASCAL FromHandle(HMENU menu);
	static CMenu *PASCAL FromHandlePermanent(HMENU) { return nullptr; }
	BOOL Attach(HMENU menu) { m_hMenu = menu; return menu != nullptr; }
	HMENU Detach() { HMENU menu = m_hMenu; m_hMenu = nullptr; return menu; }
	BOOL CreateMenu() { return Attach(::CreateMenu()); }
	BOOL CreatePopupMenu() { return Attach(::CreatePopupMenu()); }
	BOOL LoadMenu(LPCTSTR name) { return Attach(::LoadMenu(::GetModuleHandle(nullptr), name)); }
	BOOL LoadMenu(UINT id) { return LoadMenu(MAKEINTRESOURCE(id)); }
	BOOL DestroyMenu();
	BOOL DeleteMenu(UINT position, UINT flags) { return ::DeleteMenu(m_hMenu, position, flags); }
	BOOL TrackPopupMenu(UINT flags, int x, int y, CWnd *wnd, LPCRECT rect = nullptr);
	BOOL TrackPopupMenuEx(UINT flags, int x, int y, CWnd *wnd, LPTPMPARAMS params);
	BOOL AppendMenu(UINT flags, UINT_PTR id = 0, LPCTSTR text = nullptr) { return ::AppendMenu(m_hMenu, flags, id, text); }
	BOOL AppendMenu(UINT flags, UINT_PTR id, const CBitmap *bitmap) { return ::AppendMenu(m_hMenu, flags | MF_BITMAP, id, reinterpret_cast<LPCTSTR>(bitmap->GetSafeHandle())); }
	BOOL InsertMenu(UINT position, UINT flags, UINT_PTR id = 0, LPCTSTR text = nullptr) { return ::InsertMenu(m_hMenu, position, flags, id, text); }
	BOOL ModifyMenu(UINT position, UINT flags, UINT_PTR id = 0, LPCTSTR text = nullptr) { return ::ModifyMenu(m_hMenu, position, flags, id, text); }
	BOOL RemoveMenu(UINT position, UINT flags) { return ::RemoveMenu(m_hMenu, position, flags); }
	UINT CheckMenuItem(UINT id, UINT check) { return ::CheckMenuItem(m_hMenu, id, check); }
	UINT EnableMenuItem(UINT id, UINT enable) { return ::EnableMenuItem(m_hMenu, id, enable); }
	BOOL CheckMenuRadioItem(UINT first, UINT last, UINT item, UINT flags) { return ::CheckMenuRadioItem(m_hMenu, first, last, item, flags); }
	BOOL SetDefaultItem(UINT item, BOOL byPosition = FALSE) { return ::SetMenuDefaultItem(m_hMenu, item, byPosition); }
	UINT GetMenuItemCount() const { return ::GetMenuItemCount(m_hMenu); }
	UINT GetMenuItemID(int position) const { return ::GetMenuItemID(m_hMenu, position); }
	UINT GetMenuState(UINT id, UINT flags) const { return ::GetMenuState(m_hMenu, id, flags); }
	int GetMenuString(UINT id, CString &text, UINT flags) const;
	BOOL GetMenuItemInfo(UINT item, LPMENUITEMINFO info, BOOL byPosition = FALSE) { return ::GetMenuItemInfo(m_hMenu, item, byPosition, info); }
	BOOL SetMenuItemInfo(UINT item, LPMENUITEMINFO info, BOOL byPosition = FALSE) { return ::SetMenuItemInfo(m_hMenu, item, byPosition, info); }
	BOOL InsertMenuItem(UINT item, LPMENUITEMINFO info, BOOL byPosition = FALSE) { return ::InsertMenuItem(m_hMenu, item, byPosition, info); }
	CMenu *GetSubMenu(int position) const { return FromHandle(::GetSubMenu(m_hMenu, position)); }
	bool m_temporary = false;
};

class CImageList : public CObject
{
	DECLARE_DYNCREATE(CImageList)
public:
	HIMAGELIST m_hImageList = nullptr;

	CImageList() = default;
	~CImageList() override { DeleteImageList(); }
	operator HIMAGELIST() const { return m_hImageList; }
	HIMAGELIST GetSafeHandle() const { return this ? m_hImageList : nullptr; }
	static CImageList *PASCAL FromHandle(HIMAGELIST list);
	static CImageList *PASCAL FromHandlePermanent(HIMAGELIST) { return nullptr; }
	BOOL Attach(HIMAGELIST list) { m_hImageList = list; return list != nullptr; }
	HIMAGELIST Detach() { HIMAGELIST list = m_hImageList; m_hImageList = nullptr; return list; }
	BOOL Create(int cx, int cy, UINT flags, int initial, int grow) { return Attach(::ImageList_Create(cx, cy, flags, initial, grow)); }
	BOOL DeleteImageList();
	int GetImageCount() const { return ::ImageList_GetImageCount(m_hImageList); }
	BOOL SetImageCount(UINT count) { return ::ImageList_SetImageCount(m_hImageList, count); }
	int Add(CBitmap *image, CBitmap *mask) { return ::ImageList_Add(m_hImageList, *image, mask ? static_cast<HBITMAP>(*mask) : nullptr); }
	int Add(CBitmap *image, COLORREF mask) { return ::ImageList_AddMasked(m_hImageList, *image, mask); }
	int Add(HICON icon) { return ::ImageList_AddIcon(m_hImageList, icon); }
	BOOL Remove(int image) { return ::ImageList_Remove(m_hImageList, image); }
	BOOL Replace(int image, CBitmap *bitmap, CBitmap *mask) { return ::ImageList_Replace(m_hImageList, image, *bitmap, mask ? static_cast<HBITMAP>(*mask) : nullptr); }
	int Replace(int image, HICON icon) { return ::ImageList_ReplaceIcon(m_hImageList, image, icon); }
	COLORREF SetBkColor(COLORREF color) { return ::ImageList_SetBkColor(m_hImageList, color); }
	BOOL Draw(CDC *dc, int image, POINT p, UINT style) { return ::ImageList_Draw(m_hImageList, image, dc->GetSafeHdc(), p.x, p.y, style); }
	BOOL DrawEx(CDC *dc, int image, POINT p, SIZE s, COLORREF back, COLORREF fore, UINT style) { return ::ImageList_DrawEx(m_hImageList, image, dc->GetSafeHdc(), p.x, p.y, s.cx, s.cy, back, fore, style); }
	BOOL DrawIndirect(IMAGELISTDRAWPARAMS *params) { params->himl = m_hImageList; return ::ImageList_DrawIndirect(params); }
	HICON ExtractIcon(int image) { return ::ImageList_GetIcon(m_hImageList, image, ILD_NORMAL); }
	BOOL GetImageInfo(int image, IMAGEINFO *info) const { return ::ImageList_GetImageInfo(m_hImageList, image, info); }
	BOOL SetOverlayImage(int image, int overlay) { return ::ImageList_SetOverlayImage(m_hImageList, image, overlay); }
	bool m_temporary = false;
};

class CWaitCursor
{
public:
	CWaitCursor();
	~CWaitCursor();
	void Restore();
};
