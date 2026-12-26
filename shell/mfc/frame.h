/*
 * frame.h
 * -------
 * Purpose: Application, documents, frames, views, splitters and bars of the MFC replacement.
 * Authors: OpenFMT
 */

#pragma once

#include <afxres.h>

// Внутренние сообщения с теми же номерами, что и в MFC: код трекера шлёт часть из них сам.
#define WM_QUERYAFXWNDPROC 0x0360
#define WM_SIZEPARENT 0x0361
#define WM_SETMESSAGESTRING 0x0362
#define WM_IDLEUPDATECMDUI 0x0363
#define WM_INITIALUPDATE 0x0364
#define WM_COMMANDHELP 0x0365
#define WM_HELPHITTEST 0x0366
#define WM_EXITHELPMODE 0x0367
#define WM_RECALCPARENT 0x0368
#define WM_SIZECHILD 0x0369
#define WM_KICKIDLE 0x036A
#define WM_QUERYCENTERWND 0x036B
#define WM_DISABLEMODAL 0x036C
#define WM_FLOATSTATUS 0x036D
#define WM_ACTIVATETOPLEVEL 0x036E
#define WM_POPMESSAGESTRING 0x0375

#define WS_OVERLAPPEDWINDOW_MFC WS_OVERLAPPEDWINDOW
#define FWS_ADDTOTITLE 0x00008000L
#define FWS_PREFIXTITLE 0x00004000L
#define FWS_SNAPTOBARS 0x00002000L

#define TBBS_BUTTON MAKELONG(TBSTYLE_BUTTON, 0)
#define TBBS_SEPARATOR MAKELONG(TBSTYLE_SEP, 0)
#define TBBS_CHECKBOX MAKELONG(TBSTYLE_CHECK, 0)
#define TBBS_GROUP MAKELONG(TBSTYLE_GROUP, 0)
#define TBBS_CHECKGROUP (TBBS_GROUP | TBBS_CHECKBOX)
#define TBBS_DROPDOWN MAKELONG(TBSTYLE_DROPDOWN, 0)
#define TBBS_AUTOSIZE MAKELONG(TBSTYLE_AUTOSIZE, 0)
#define TBBS_NOPREFIX MAKELONG(TBSTYLE_NOPREFIX, 0)
#define TBBS_CHECKED MAKELONG(0, TBSTATE_CHECKED)
#define TBBS_PRESSED MAKELONG(0, TBSTATE_PRESSED)
#define TBBS_DISABLED MAKELONG(0, TBSTATE_ENABLED)
#define TBBS_INDETERMINATE MAKELONG(0, TBSTATE_INDETERMINATE)
#define TBBS_HIDDEN MAKELONG(0, TBSTATE_HIDDEN)
#define TBBS_WRAPPED MAKELONG(0, TBSTATE_WRAP)
#define TBBS_ELLIPSES MAKELONG(0, TBSTATE_ELIPSES)
#define TBBS_MARKED MAKELONG(0, TBSTATE_MARKED)

#define SBPS_NORMAL 0x0000
#define SBPS_NOBORDERS SBT_NOBORDERS
#define SBPS_POPOUT SBT_POPOUT
#define SBPS_OWNERDRAW SBT_OWNERDRAW
#define SBPS_DISABLED 0x04000000
#define SBPS_STRETCH 0x08000000

#define LM_STRETCH 0x01
#define LM_HORZ 0x02
#define LM_MRUWIDTH 0x04
#define LM_HORZDOCK 0x08
#define LM_VERTDOCK 0x10
#define LM_LENGTHY 0x20
#define LM_COMMIT 0x40

/////////////////////////////////////////////////////////////////////////////
// Threads and the application

struct AFX_FRAMELIST
{
	CFrameWnd *GetHead() const { return m_head; }
	void AddHead(CFrameWnd *frame);
	void Remove(CFrameWnd *frame);
	CFrameWnd *m_head = nullptr;
};

struct AFX_MODULE_THREAD_STATE
{
	AFX_FRAMELIST m_frameList;
	CWinThread *m_pCurrentWinThread = nullptr;
	CToolTipCtrl *m_pToolTip = nullptr;
	CWnd *m_pLastHit = nullptr;
	INT_PTR m_nLastHit = 0;
	INT_PTR m_nLastStatus = -1;  // пояснение к какой кнопке сейчас в строке состояния
	TOOLINFO m_lastInfo{};
};

AFX_MODULE_THREAD_STATE *AFXAPI AfxGetModuleThreadState();

class CWinThread : public CCmdTarget
{
	DECLARE_DYNAMIC(CWinThread)
public:
	CWnd *m_pMainWnd = nullptr;
	CWnd *m_pActiveWnd = nullptr;
	HANDLE m_hThread = nullptr;
	DWORD m_nThreadID = 0;
	MSG m_msgCur{};

	CWinThread() = default;
	virtual BOOL InitInstance() { return FALSE; }
	virtual int Run();
	virtual BOOL PreTranslateMessage(MSG *msg);
	virtual BOOL PumpMessage();
	virtual BOOL OnIdle(LONG count);
	virtual BOOL IsIdleMessage(MSG *msg);
	virtual int ExitInstance() { return static_cast<int>(m_msgCur.wParam); }
	virtual LRESULT ProcessWndProcException(CException *e, const MSG *msg);
	virtual CWnd *GetMainWnd() { return m_pMainWnd; }

protected:
	CPoint m_ptCursorLast;
	UINT m_nMsgLast = 0;
};

#define AFX_RESTART_MANAGER_SUPPORT_RESTART 0x01
#define AFX_RESTART_MANAGER_SUPPORT_RECOVERY 0x02
#define AFX_RESTART_MANAGER_AUTOSAVE_AT_RESTART 0x04
#define AFX_RESTART_MANAGER_AUTOSAVE_AT_INTERVAL 0x08
#define AFX_RESTART_MANAGER_REOPEN_PREVIOUS_FILES 0x10
#define AFX_RESTART_MANAGER_RESTORE_AUTOSAVED_FILES 0x20

// Имя песни -> имя автосохранения, с обходом в стиле MFC.
class CShellStringMap
{
public:
	CString &operator[](const CString &key);
	POSITION GetStartPosition() const { return m_items.empty() ? nullptr : reinterpret_cast<POSITION>(1); }
	void GetNextAssoc(POSITION &pos, CString &key, CString &value) const;
	void RemoveAll() { m_items.clear(); }
	BOOL IsEmpty() const { return m_items.empty(); }
private:
	std::vector<std::pair<CString, CString>> m_items;
};

// Перезапуск программы самой Windows (обновления, зависание) с теми же открытыми песнями.
class CDataRecoveryHandler : public CObject
{
public:
	CDataRecoveryHandler(DWORD supportFlags, int autosaveInterval) : m_flags(supportFlags), m_interval(autosaveInterval) {}
	virtual BOOL Initialize();
	virtual BOOL SaveOpenDocumentList() { return FALSE; }
	virtual BOOL ReadOpenDocumentList() { return FALSE; }
	virtual BOOL ReopenPreviousDocuments();
	virtual BOOL RestoreAutosavedDocuments() { return FALSE; }
	virtual CString GetRestartIdentifier() const { return m_identifier; }
	void SetRestartIdentifier(const CString &identifier) { m_identifier = identifier; }
	void SetSaveDocumentInfoOnIdle(BOOL save) { m_saveOnIdle = save != FALSE; }
	void UpdateDocumentList();
	bool m_shutdownByRestartManager = false;
protected:
	CShellStringMap m_mapDocNameToAutosaveName;
	CString m_identifier;
	DWORD m_flags;
	int m_interval;
	bool m_saveOnIdle = false;
};

class CWinApp : public CWinThread
{
	DECLARE_DYNAMIC(CWinApp)
public:
	explicit CWinApp(LPCTSTR appName = nullptr);
	~CWinApp() override;

	HINSTANCE m_hInstance = nullptr;
	LPTSTR m_lpCmdLine = nullptr;
	int m_nCmdShow = SW_SHOWNORMAL;
	LPCTSTR m_pszAppName = nullptr;
	LPCTSTR m_pszExeName = nullptr;
	LPCTSTR m_pszHelpFilePath = nullptr;
	LPCTSTR m_pszProfileName = nullptr;
	LPCTSTR m_pszRegistryKey = nullptr;
	CDocManager *m_pDocManager = nullptr;
	DWORD m_dwRestartManagerSupportFlags = 0;
	int m_nAutosaveInterval = 5 * 60 * 1000;

	virtual BOOL InitApplication() { return TRUE; }
	BOOL InitInstance() override;
	int Run() override;
	int ExitInstance() override;
	BOOL OnIdle(LONG count) override;
	virtual BOOL SaveAllModified();
	virtual void AddToRecentFileList(LPCTSTR) {}
	virtual CDocument *OpenDocumentFile(LPCTSTR fileName);
	virtual CDocument *OpenDocumentFile(LPCTSTR fileName, BOOL addToMRU);
	virtual int DoMessageBox(LPCTSTR prompt, UINT type, UINT helpID);
	virtual void DoWaitCursor(int code);
	virtual void WinHelp(DWORD_PTR, UINT = HELP_CONTEXT) {}
	virtual CDataRecoveryHandler *GetDataRecoveryHandler() { return m_pDataRecoveryHandler; }
	BOOL SupportsRestartManager() const { return (m_dwRestartManagerSupportFlags & AFX_RESTART_MANAGER_SUPPORT_RESTART) != 0; }
	BOOL SupportsApplicationRecovery() const { return (m_dwRestartManagerSupportFlags & AFX_RESTART_MANAGER_SUPPORT_RECOVERY) != 0; }

	void ParseCommandLine(CCommandLineInfo &info);
	BOOL ProcessShellCommand(CCommandLineInfo &info);
	void AddDocTemplate(CDocTemplate *docTemplate);
	void CloseAllDocuments(BOOL endSession);
	void LoadStdProfileSettings(UINT = 4) {}
	void EnableShellOpen();
	void RegisterShellFileTypes(BOOL = FALSE) {}
	void HideApplication();
	void SetRegistryKey(LPCTSTR) {}

	HCURSOR LoadCursor(LPCTSTR name) const { return ::LoadCursor(m_hInstance, name); }
	HCURSOR LoadCursor(UINT id) const { return ::LoadCursor(m_hInstance, MAKEINTRESOURCE(id)); }
	HCURSOR LoadStandardCursor(LPCTSTR name) const { return ::LoadCursor(nullptr, name); }
	HICON LoadIcon(LPCTSTR name) const { return ::LoadIcon(m_hInstance, name); }
	HICON LoadIcon(UINT id) const { return ::LoadIcon(m_hInstance, MAKEINTRESOURCE(id)); }
	HICON LoadStandardIcon(LPCTSTR name) const { return ::LoadIcon(nullptr, name); }

	virtual UINT GetProfileInt(LPCTSTR section, LPCTSTR entry, int defaultValue);
	virtual BOOL WriteProfileInt(LPCTSTR section, LPCTSTR entry, int value);
	virtual CString GetProfileString(LPCTSTR section, LPCTSTR entry, LPCTSTR defaultValue = nullptr);
	virtual BOOL WriteProfileString(LPCTSTR section, LPCTSTR entry, LPCTSTR value);
	virtual BOOL GetProfileBinary(LPCTSTR section, LPCTSTR entry, LPBYTE *data, UINT *bytes);
	virtual BOOL WriteProfileBinary(LPCTSTR section, LPCTSTR entry, LPBYTE data, UINT bytes);

	afx_msg void OnFileNew();
	afx_msg void OnFileOpen();
	afx_msg void OnAppExit();

	void ShellSetNames();
	void ShellRegisterRestart(CString identifier);

	int m_waitCursorCount = 0;
	HCURSOR m_waitCursorRestore = nullptr;
	ATOM m_atomApp = 0, m_atomSystemTopic = 0;

protected:
	CDataRecoveryHandler *m_pDataRecoveryHandler = nullptr;
	DECLARE_MESSAGE_MAP()
};

class CNoTrackObject { };

CWinApp *AFXAPI AfxGetApp();
CWinThread *AFXAPI AfxGetThread();
CWnd *AFXAPI AfxGetMainWnd();
HINSTANCE AFXAPI AfxGetInstanceHandle();
HINSTANCE AFXAPI AfxGetResourceHandle();
HINSTANCE AFXAPI AfxFindResourceHandle(LPCTSTR name, LPCTSTR type);
LPCTSTR AFXAPI AfxGetAppName();
BOOL AFXAPI AfxOleInit();
void AFXAPI AfxOleTerm(BOOL justRevoke = FALSE);
BOOL AFXAPI AfxPreTranslateMessage(MSG *msg);
int AFXAPI AfxMessageBox(LPCTSTR text, UINT type = MB_OK, UINT helpID = 0);
int AFXAPI AfxMessageBox(UINT promptID, UINT type = MB_OK, UINT helpID = static_cast<UINT>(-1));
void AFXAPI AfxFormatString1(CString &result, UINT id, LPCTSTR text);
int AFXAPI AfxLoadString(UINT id, LPTSTR buffer, UINT maxLength = 256);
BOOL AFXAPI AfxExtractSubString(CString &result, LPCTSTR full, int index, TCHAR separator = _T('\n'));
LPCTSTR AFXAPI AfxRegisterWndClass(UINT style, HCURSOR cursor = nullptr, HBRUSH background = nullptr, HICON icon = nullptr);
BOOL AFXAPI AfxRegisterClass(WNDCLASS *wndClass);
void AFXAPI AfxSetWindowText(HWND wnd, LPCTSTR text);
void AFXAPI AfxEndThread(UINT exitCode, BOOL deleteObject = TRUE);
void AFXAPI AfxPostQuitMessage(int exitCode);
int AFXAPI AfxWinMain(HINSTANCE instance, HINSTANCE prevInstance, LPTSTR cmdLine, int cmdShow);
LRESULT CALLBACK AfxWndProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
WNDPROC AFXAPI AfxGetAfxWndProc();


/////////////////////////////////////////////////////////////////////////////
// Documents

class CDocument : public CCmdTarget
{
	DECLARE_DYNAMIC(CDocument)
public:
	CDocument() = default;
	~CDocument() override;

	const CString &GetTitle() const { return m_strTitle; }
	virtual void SetTitle(LPCTSTR title);
	const CString &GetPathName() const { return m_strPathName; }
	virtual void SetPathName(LPCTSTR pathName, BOOL addToMRU = TRUE);
	CDocTemplate *GetDocTemplate() const { return m_pDocTemplate; }
	virtual BOOL IsModified() { return m_bModified; }
	virtual void SetModifiedFlag(BOOL modified = TRUE) { m_bModified = modified; }

	void AddView(CView *view);
	void RemoveView(CView *view);
	virtual POSITION GetFirstViewPosition() const { return m_viewList.empty() ? nullptr : reinterpret_cast<POSITION>(1); }
	virtual CView *GetNextView(POSITION &pos) const;
	void UpdateAllViews(CView *sender, LPARAM hint = 0, CObject *hintObject = nullptr);
	virtual void SendInitialUpdate();
	virtual void OnChangedViewList();
	virtual void DeleteContents() {}
	virtual BOOL OnNewDocument();
	virtual BOOL OnOpenDocument(LPCTSTR pathName);
	virtual BOOL OnSaveDocument(LPCTSTR pathName);
	virtual void OnCloseDocument();
	virtual BOOL CanCloseFrame(CFrameWnd *frame);
	virtual BOOL SaveModified();
	virtual void PreCloseFrame(CFrameWnd *) {}
	virtual void OnIdle() {}
	virtual void UpdateFrameCounts();
	virtual BOOL DoSave(LPCTSTR pathName, BOOL replace = TRUE);
	virtual BOOL DoFileSave();
	BOOL OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo) override;
	virtual void OnFileCloseDocument() { OnFileClose(); }

	CDocTemplate *m_pDocTemplate = nullptr;
	BOOL m_bAutoDelete = TRUE;

protected:
	afx_msg void OnFileClose();
	afx_msg void OnFileSave() { DoFileSave(); }
	afx_msg void OnFileSaveAs() { DoSave(nullptr); }
	void DisconnectViews();

	CString m_strTitle;
	CString m_strPathName;
	BOOL m_bModified = FALSE;
	std::vector<CView *> m_viewList;
	DECLARE_MESSAGE_MAP()
};

class CDocTemplate : public CCmdTarget
{
	DECLARE_DYNAMIC(CDocTemplate)
public:
	enum DocStringIndex { windowTitle, docName, fileNewName, filterName, filterExt, regFileTypeId, regFileTypeName };
	enum Confidence { noAttempt, maybeAttemptForeign, maybeAttemptNative, yesAttemptForeign, yesAttemptNative, yesAlreadyOpen };

	CDocTemplate(UINT resourceID, CRuntimeClass *docClass, CRuntimeClass *frameClass, CRuntimeClass *viewClass);
	virtual void LoadTemplate();
	virtual BOOL GetDocString(CString &text, DocStringIndex index) const;
	virtual void AddDocument(CDocument *doc);
	virtual void RemoveDocument(CDocument *doc);
	virtual POSITION GetFirstDocPosition() const { return m_docList.empty() ? nullptr : reinterpret_cast<POSITION>(1); }
	virtual CDocument *GetNextDoc(POSITION &pos) const;
	virtual Confidence MatchDocType(LPCTSTR pathName, CDocument *&match);
	virtual CDocument *CreateNewDocument();
	virtual CFrameWnd *CreateNewFrame(CDocument *doc, CFrameWnd *other);
	virtual void InitialUpdateFrame(CFrameWnd *frame, CDocument *doc, BOOL makeVisible = TRUE);
	virtual BOOL SaveAllModified();
	virtual void CloseAllDocuments(BOOL endSession);
	virtual CDocument *OpenDocumentFile(LPCTSTR pathName, BOOL makeVisible) { return OpenDocumentFile(pathName, TRUE, makeVisible); }
	virtual CDocument *OpenDocumentFile(LPCTSTR pathName, BOOL addToMRU, BOOL makeVisible) = 0;
	virtual void SetDefaultTitle(CDocument *doc) = 0;
	virtual void OnIdle();

	HMENU m_hMenuShared = nullptr;
	HACCEL m_hAccelTable = nullptr;

protected:
	UINT m_nIDResource;
	CRuntimeClass *m_pDocClass, *m_pFrameClass, *m_pViewClass;
	CString m_strDocStrings;
	std::vector<CDocument *> m_docList;
	friend class CDocManager;
};

class CMultiDocTemplate : public CDocTemplate
{
	DECLARE_DYNAMIC(CMultiDocTemplate)
public:
	CMultiDocTemplate(UINT resourceID, CRuntimeClass *docClass, CRuntimeClass *frameClass, CRuntimeClass *viewClass) : CDocTemplate(resourceID, docClass, frameClass, viewClass) {}
	using CDocTemplate::OpenDocumentFile;
	CDocument *OpenDocumentFile(LPCTSTR pathName, BOOL addToMRU, BOOL makeVisible) override;
	void SetDefaultTitle(CDocument *doc) override;
protected:
	UINT m_nUntitledCount = 0;
};

class CDocManager : public CObject
{
	DECLARE_DYNAMIC(CDocManager)
public:
	CDocManager() = default;
	~CDocManager() override;
	virtual void AddDocTemplate(CDocTemplate *docTemplate) { docTemplate->LoadTemplate(); m_templates.push_back(docTemplate); }
	virtual POSITION GetFirstDocTemplatePosition() const { return m_templates.empty() ? nullptr : reinterpret_cast<POSITION>(1); }
	virtual CDocTemplate *GetNextDocTemplate(POSITION &pos) const;
	virtual BOOL SaveAllModified();
	virtual void CloseAllDocuments(BOOL endSession);
	virtual int GetOpenDocumentCount();
	virtual CDocument *OpenDocumentFile(LPCTSTR fileName, BOOL addToMRU);
	virtual CDocument *OpenDocumentFile(LPCTSTR fileName) { return OpenDocumentFile(fileName, TRUE); }
	virtual void OnFileNew();
	virtual void OnFileOpen() {}
	virtual BOOL OnDDECommand(LPTSTR command);
protected:
	std::vector<CDocTemplate *> m_templates;
};

/////////////////////////////////////////////////////////////////////////////
// Views

class CView : public CWnd
{
	DECLARE_DYNAMIC(CView)
public:
	CDocument *GetDocument() const { return m_pDocument; }
	virtual void OnInitialUpdate() { OnUpdate(nullptr, 0, nullptr); }
	virtual void OnUpdate(CView *, LPARAM, CObject *) { Invalidate(TRUE); }
	virtual void OnActivateView(BOOL activate, CView *activateView, CView *deactivateView);
	virtual void OnActivateFrame(UINT, CFrameWnd *) {}
	virtual BOOL OnScroll(UINT scrollCode, UINT pos, BOOL doScroll = TRUE);
	virtual BOOL OnScrollBy(CSize sizeScroll, BOOL doScroll = TRUE);
	virtual void OnPrepareDC(CDC *, CPrintInfo * = nullptr) {}
	virtual BOOL OnDragOver(COleDataObject *, DWORD, CPoint) { return DROPEFFECT_NONE; }
	virtual void OnDraw(CDC *) {}
	BOOL OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo) override;
	BOOL Create(LPCTSTR className, LPCTSTR windowName, DWORD style, const RECT &rect, CWnd *parent, UINT id, CCreateContext *context = nullptr) override { return CWnd::Create(className, windowName, style, rect, parent, id, context); }

	CDocument *m_pDocument = nullptr;

protected:
	CView() = default;
	~CView() override;
	BOOL PreCreateWindow(CREATESTRUCT &cs) override;
	void CalcWindowRect(LPRECT rect, UINT adjustType = 0) override;
	void PostNcDestroy() override { delete this; }
	CScrollBar *GetScrollBarCtrl(int bar) const override;

	afx_msg int OnCreate(LPCREATESTRUCT cs);
	afx_msg void OnDestroy();
	afx_msg void OnPaint();
	afx_msg LRESULT OnMouseActivate(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnMsgInitialUpdate(WPARAM, LPARAM) { OnInitialUpdate(); return 0; }
	friend class CDocument;
	friend class CDocTemplate;
	friend class CFrameWnd;
	DECLARE_MESSAGE_MAP()
};

class CScrollView : public CView
{
	DECLARE_DYNAMIC(CScrollView)
public:
	static const SIZE AFXAPI_DATA sizeDefault;

	void SetScaleToFitSize(SIZE) {}
	virtual void SetScrollSizes(int mapMode, SIZE total, const SIZE &page = sizeDefault, const SIZE &line = sizeDefault);
	CPoint GetScrollPosition() const { return GetDeviceScrollPosition(); }
	CPoint GetDeviceScrollPosition() const;
	CSize GetTotalSize() const { return m_totalLog; }
	void GetDeviceScrollSizes(int &mapMode, SIZE &total, SIZE &page, SIZE &line) const { mapMode = m_nMapMode; total = m_totalDev; page = m_pageDev; line = m_lineDev; }
	void ScrollToPosition(POINT point);
	void ResizeParentToFit(BOOL = TRUE) {}
	BOOL DoMouseWheel(UINT flags, short delta, CPoint point);
	BOOL OnScroll(UINT scrollCode, UINT pos, BOOL doScroll = TRUE) override;
	BOOL OnScrollBy(CSize sizeScroll, BOOL doScroll = TRUE) override;

protected:
	CScrollView();
	void CalcWindowRect(LPRECT rect, UINT adjustType = 0) override;
	void ScrollToDevicePosition(POINT point);
	void UpdateBars();
	void GetScrollBarState(CSize sizeClient, CSize &needSB, CSize &sizeRange, CPoint &move, BOOL insideClient);
	BOOL GetTrueClientSize(CSize &size, CSize &sizeSB);
	void GetScrollBarSizes(CSize &sizeSB);
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnHScroll(UINT code, UINT pos, CScrollBar *bar);
	afx_msg void OnVScroll(UINT code, UINT pos, CScrollBar *bar);
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint point);

	int m_nMapMode = 0;
	CSize m_totalLog, m_totalDev, m_pageDev, m_lineDev;
	BOOL m_bCenter = FALSE;
	BOOL m_bInsideUpdate = FALSE;
	DECLARE_MESSAGE_MAP()
};

class CFormView : public CScrollView
{
	DECLARE_DYNAMIC(CFormView)
protected:
	explicit CFormView(LPCTSTR templateName);
	explicit CFormView(UINT templateID);
public:
	void OnInitialUpdate() override;
	BOOL Create(LPCTSTR className, LPCTSTR windowName, DWORD style, const RECT &rect, CWnd *parent, UINT id, CCreateContext *context) override;
	BOOL PreTranslateMessage(MSG *msg) override;
protected:
	void OnDraw(CDC *) override {}
	void OnActivateView(BOOL activate, CView *activateView, CView *deactivateView) override;
	void OnActivateFrame(UINT state, CFrameWnd *frame) override;
	BOOL SaveFocusControl();
	afx_msg int OnCreate(LPCREATESTRUCT cs);
	afx_msg void OnSetFocus(CWnd *old);
	LRESULT HandleInitDialog(WPARAM, LPARAM);

	LPCTSTR m_lpszTemplateName;
	CCreateContext *m_pCreateContext = nullptr;
	HWND m_hWndFocus = nullptr;
	DECLARE_MESSAGE_MAP()
};

/////////////////////////////////////////////////////////////////////////////
// Control bars

class CControlBar : public CWnd
{
	DECLARE_DYNAMIC(CControlBar)
public:
	~CControlBar() override;

	DWORD GetBarStyle() const { return m_dwStyle; }
	void SetBarStyle(DWORD style);
	CFrameWnd *GetDockingFrame() const;
	BOOL IsFloating() const { return m_floating != nullptr; }
	void SetBorders(int left = 0, int top = 0, int right = 0, int bottom = 0) { m_cxLeftBorder = left; m_cyTopBorder = top; m_cxRightBorder = right; m_cyBottomBorder = bottom; }
	void SetBorders(LPCRECT r) { SetBorders(r->left, r->top, r->right, r->bottom); }
	CRect GetBorders() const { return CRect(m_cxLeftBorder, m_cyTopBorder, m_cxRightBorder, m_cyBottomBorder); }
	int GetCount() const { return m_nCount; }
	void EnableDocking(DWORD dockStyle);
	BOOL IsVisible() const;
	virtual CSize CalcFixedLayout(BOOL stretch, BOOL horz);
	virtual CSize CalcDynamicLayout(int length, DWORD mode);
	virtual void OnUpdateCmdUI(CFrameWnd *target, BOOL disableIfNoHandler) = 0;
	virtual void DelayShow(BOOL show);
	void RecalcDelayShow(HDWP &defer);
	virtual void DoPaint(CDC *dc);
	void CalcInsideRect(CRect &rect, BOOL horz) const;
	void DrawBorders(CDC *dc, const CRect &rect);

	int m_cxLeftBorder = 6, m_cxRightBorder = 6, m_cyTopBorder = 1, m_cyBottomBorder = 1;
	int m_nCount = 0;
	DWORD m_dwStyle = 0;
	DWORD m_dwDockStyle = 0;
	CFrameWnd *m_pDockSite = nullptr;
	bool m_docked = false;  // прижата к краю окна: рамка отделяет её линией
	bool m_moving = false;  // панель тащат мышью к другому краю окна
	class BarFrame *m_floating = nullptr;  // своё окошко, когда панель оторвана от края
	int m_floatWidth = 0;                  // ширина, которую ему задали мышью
	void Float(CPoint corner);
	void Unfloat();
	void ShowFloating();
	BOOL m_bAutoDelete = FALSE;
	enum StateFlags { delayHide = 1, delayShow = 2, tempHide = 4, statusSet = 8 };
	UINT m_nStateFlags = 0;

protected:
	CControlBar() = default;
	virtual void OnBarStyleChange(DWORD oldStyle, DWORD newStyle);
	virtual bool IsEmptyPlace(CPoint) const { return true; }
	DWORD SideAt(CPoint screen) const;
	void MoveBar(CPoint screen);
	void StartMoving(CPoint screen);
	bool CanMove(CPoint point) const { return (m_dwDockStyle & CBRS_ALIGN_ANY) && (m_docked || m_floating != nullptr) && m_pDockSite != nullptr && IsEmptyPlace(point); }
	void EraseNonClient();
	void ShowHelpLine(INT_PTR hit);
	void ResetHelpTimer(UINT_PTR id, UINT time);
	BOOL PreCreateWindow(CREATESTRUCT &cs) override;
	BOOL PreTranslateMessage(MSG *msg) override;
	LRESULT WindowProc(UINT message, WPARAM wParam, LPARAM lParam) override;
	void PostNcDestroy() override { if(m_bAutoDelete) delete this; }

	afx_msg int OnCreate(LPCREATESTRUCT cs);
	afx_msg void OnDestroy();
	afx_msg void OnPaint();
	afx_msg HBRUSH OnCtlColor(CDC *dc, CWnd *wnd, UINT ctlColor);
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint point);
	afx_msg void OnTimer(UINT_PTR id);
	afx_msg LRESULT OnWindowPosChanging(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnIdleUpdateCmdUI(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnInitialUpdate(WPARAM, LPARAM);
	CPoint m_grab;  // за какое место держат оторванную панель
	friend class CFrameWnd;
	friend class BarFrame;
	DECLARE_MESSAGE_MAP()
};

class CToolBar : public CControlBar
{
	DECLARE_DYNAMIC(CToolBar)
public:
	CToolBar();
	~CToolBar() override;
	BOOL Create(CWnd *parent, DWORD style = WS_CHILD | WS_VISIBLE | CBRS_TOP, UINT id = AFX_IDW_TOOLBAR) { return CreateEx(parent, 0, style, CRect(m_cxLeftBorder, m_cyTopBorder, m_cxRightBorder, m_cyBottomBorder), id); }
	BOOL CreateEx(CWnd *parent, DWORD ctrlStyle = TBSTYLE_FLAT, DWORD style = WS_CHILD | WS_VISIBLE | CBRS_ALIGN_TOP, CRect borders = CRect(0, 0, 0, 0), UINT id = AFX_IDW_TOOLBAR);

	void SetSizes(SIZE button, SIZE image);
	BOOL SetButtons(const UINT *ids, int count);
	int CommandToIndex(UINT id) const;
	UINT GetItemID(int index) const;
	void GetItemRect(int index, LPRECT rect) const;
	UINT GetButtonStyle(int index) const;
	void SetButtonStyle(int index, UINT style);
	void GetButtonInfo(int index, UINT &id, UINT &style, int &image) const;
	void SetButtonInfo(int index, UINT id, UINT style, int image);
	CToolBarCtrl &GetToolBarCtrl() const { return *const_cast<CToolBarCtrl *>(&m_ctrl); }

	CSize CalcFixedLayout(BOOL stretch, BOOL horz) override;
	CSize CalcDynamicLayout(int length, DWORD mode) override;
	void OnUpdateCmdUI(CFrameWnd *target, BOOL disableIfNoHandler) override;
	INT_PTR OnToolHitTest(CPoint point, TOOLINFO *info) const override;
	void DoPaint(CDC *) override {}

protected:
	afx_msg LRESULT OnNcHitTest(CPoint) { return HTCLIENT; }
	afx_msg void OnNcPaint();
	afx_msg void OnPaint();
	afx_msg void OnNcCalcSize(BOOL calcValidRects, NCCALCSIZE_PARAMS *params);
	afx_msg BOOL OnEraseBkgnd(CDC *) { return static_cast<BOOL>(Default()); }
	afx_msg LRESULT OnSetButtonSize(WPARAM, LPARAM lParam);
	afx_msg LRESULT OnSetBitmapSize(WPARAM, LPARAM lParam);
	afx_msg LRESULT OnPreserveZeroBorder(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnSetImageList(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnWindowPosChanging(WPARAM wParam, LPARAM lParam);
	void OnBarStyleChange(DWORD oldStyle, DWORD newStyle) override;
	bool IsEmptyPlace(CPoint point) const override { return m_ctrl.HitTest(&point) < 0; }

	using Buttons = std::vector<TBBUTTON>;
	TBBUTTON GetButton(int index) const;
	void SetButton(int index, TBBUTTON button);
	void Layout();
	CSize CalcLayout(DWORD mode, int length = -1);
	CSize CalcSize(const Buttons &buttons);
	int Wrap(Buttons &buttons, int width);
	void Narrow(Buttons &buttons, int width);

	CToolBarCtrl m_ctrl;  // то же окно под другим классом
	CSize m_sizeButton, m_sizeImage;
	BOOL m_bDelayedButtonLayout = TRUE;
	int m_dropDownWidth = 0, m_dropDownSize = 0;
	LRESULT WindowProc(UINT message, WPARAM wParam, LPARAM lParam) override;
	DECLARE_MESSAGE_MAP()
};

class CDialogBar : public CControlBar
{
	DECLARE_DYNAMIC(CDialogBar)
public:
	CDialogBar() = default;
	BOOL Create(CWnd *parent, LPCTSTR templateName, UINT style, UINT id);
	BOOL Create(CWnd *parent, UINT templateID, UINT style, UINT id) { return Create(parent, MAKEINTRESOURCE(templateID), style, id); }
	CSize m_sizeDefault;
	CSize CalcFixedLayout(BOOL stretch, BOOL horz) override;
	void OnUpdateCmdUI(CFrameWnd *target, BOOL disableIfNoHandler) override { UpdateDialogControls(reinterpret_cast<CCmdTarget *>(target), disableIfNoHandler); }
protected:
	LRESULT HandleInitDialog(WPARAM wParam, LPARAM lParam);
	DECLARE_MESSAGE_MAP()
};

class CStatusBarCtrl : public CWnd
{
	DECLARE_DYNAMIC(CStatusBarCtrl)
};

class CStatusBar : public CControlBar
{
	DECLARE_DYNAMIC(CStatusBar)
public:
	CStatusBar();
	~CStatusBar() override = default;
	BOOL Create(CWnd *parent, DWORD style = WS_CHILD | WS_VISIBLE | CBRS_BOTTOM, UINT id = AFX_IDW_STATUS_BAR);
	BOOL SetIndicators(const UINT *ids, int count);
	int CommandToIndex(UINT id) const;
	UINT GetItemID(int index) const { return m_panes[index].id; }
	void GetItemRect(int index, LPRECT rect) const;
	void GetPaneText(int index, CString &text) const { text = m_panes[index].text; }
	CString GetPaneText(int index) const { return (index >= 0 && index < static_cast<int>(m_panes.size())) ? m_panes[index].text : CString(); }
	BOOL SetPaneText(int index, LPCTSTR text, BOOL update = TRUE);
	void GetPaneInfo(int index, UINT &id, UINT &style, int &width) const;
	void SetPaneInfo(int index, UINT id, UINT style, int width);
	UINT GetPaneStyle(int index) const { return m_panes[index].style; }
	void SetPaneStyle(int index, UINT style);
	CSize CalcFixedLayout(BOOL stretch, BOOL horz) override;
	void OnUpdateCmdUI(CFrameWnd *target, BOOL disableIfNoHandler) override;

protected:
	struct Pane
	{
		UINT id = 0;
		int width = 0;
		UINT style = 0;
		bool dirty = false;
		CString text;
	};
	void UpdateAllPanes(BOOL updateRects, BOOL updateText);
	void DoPaint(CDC *) override {}
	void CalcStatusRect(CRect &rect) const;
	afx_msg LRESULT OnNcHitTest(CPoint point);
	afx_msg void OnNcPaint() {}
	afx_msg void OnNcCalcSize(BOOL, NCCALCSIZE_PARAMS *) {}
	afx_msg void OnPaint();
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg LRESULT OnSetText(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnGetText(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnGetTextLength(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnSetMinHeight(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnWindowPosChanging(WPARAM wParam, LPARAM lParam);
	std::vector<Pane> m_panes;
	int m_nMinHeight = 0;
	DECLARE_MESSAGE_MAP()
};

/////////////////////////////////////////////////////////////////////////////
// Splitter

class CSplitterWnd : public CWnd
{
	DECLARE_DYNAMIC(CSplitterWnd)
public:
	CSplitterWnd();
	~CSplitterWnd() override = default;
	enum ESplitType { splitBox, splitBar, splitIntersection, splitBorder };

	virtual BOOL CreateStatic(CWnd *parent, int rows, int cols, DWORD style = WS_CHILD | WS_VISIBLE, UINT id = AFX_IDW_PANE_FIRST);
	virtual BOOL CreateView(int row, int col, CRuntimeClass *viewClass, SIZE sizeInit, CCreateContext *context);
	virtual void DeleteView(int row, int col);
	int GetRowCount() const { return m_nRows; }
	int GetColumnCount() const { return m_nCols; }
	void GetRowInfo(int row, int &cur, int &minimum) const { cur = m_rows[row].current; minimum = m_rows[row].minimum; }
	void SetRowInfo(int row, int ideal, int minimum) { m_rows[row].ideal = ideal; m_rows[row].minimum = minimum; }
	void GetColumnInfo(int col, int &cur, int &minimum) const { cur = m_cols[col].current; minimum = m_cols[col].minimum; }
	void SetColumnInfo(int col, int ideal, int minimum) { m_cols[col].ideal = ideal; m_cols[col].minimum = minimum; }
	CWnd *GetPane(int row, int col) const { return GetDlgItem(IdFromRowCol(row, col)); }
	BOOL IsChildPane(CWnd *wnd, int *row, int *col);
	int IdFromRowCol(int row, int col) const { return AFX_IDW_PANE_FIRST + row * 16 + col; }
	virtual CWnd *GetActivePane(int *row = nullptr, int *col = nullptr);
	virtual void SetActivePane(int row, int col, CWnd *wnd = nullptr);
	virtual void RecalcLayout();
	virtual void OnDrawSplitter(CDC *dc, ESplitType type, const CRect &rect);
	virtual void ActivateNext(BOOL previous = FALSE);

protected:
	struct Cross { int minimum = 0, ideal = 0, current = 0; };
	virtual void StartTracking(int ht);
	virtual void StopTracking(BOOL accept);
	void ApplyTracking();
	virtual int HitTest(CPoint point) const;
	virtual void SetSplitCursor(int ht);
	virtual void TrackRowSize(int y, int row);
	virtual void TrackColumnSize(int x, int col);
	virtual void DrawAllSplitBars(CDC *dc, int cxInside, int cyInside);
	void GetInsideRect(CRect &rect) const;
	BOOL PreTranslateMessage(MSG *msg) override;
	BOOL OnCommand(WPARAM wParam, LPARAM lParam) override;
	BOOL OnNotify(WPARAM wParam, LPARAM lParam, LRESULT *result) override;

	afx_msg void OnPaint();
	afx_msg BOOL OnSetCursor(CWnd *wnd, UINT hitTest, UINT message);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint point);
	afx_msg void OnLButtonUp(UINT flags, CPoint point);
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnCaptureChanged(CWnd *wnd);
	afx_msg LRESULT OnCancelMode(WPARAM, LPARAM) { StopTracking(FALSE); return 0; }
	afx_msg void OnKeyDown(UINT key, UINT repeat, UINT flags);
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint point);
	afx_msg LRESULT OnNcCreate(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnDisplayChange(WPARAM, LPARAM);

	int m_nRows = 0, m_nCols = 0;
	std::vector<Cross> m_rows, m_cols;
	int m_cxSplitter = 7, m_cySplitter = 7, m_cxBorderShare = 0, m_cyBorderShare = 0, m_cxSplitterGap = 7, m_cySplitterGap = 7, m_cxBorder = 2, m_cyBorder = 2;
	BOOL m_bTracking = FALSE;
	int m_htTrack = 0, m_idealBefore = 0;
	CPoint m_ptTrackOffset;
	CRect m_rectTracker, m_rectLimit;
	HWND m_focusBeforeTracking = nullptr;
	DECLARE_MESSAGE_MAP()
};

/////////////////////////////////////////////////////////////////////////////
// Frames

class CFrameWnd : public CWnd
{
	DECLARE_DYNCREATE(CFrameWnd)
public:
	static const CRect rectDefault;

	CFrameWnd();
	~CFrameWnd() override;

	BOOL Create(LPCTSTR className, LPCTSTR windowName, DWORD style, const RECT &rect, CWnd *parent, LPCTSTR menuName, DWORD exStyle, CCreateContext *context);
	virtual BOOL LoadFrame(UINT resourceID, DWORD style = WS_OVERLAPPEDWINDOW | FWS_ADDTOTITLE, CWnd *parent = nullptr, CCreateContext *context = nullptr);
	virtual void ActivateFrame(int cmdShow = -1);
	virtual CFrameWnd *GetActiveFrame() { return this; }
	CView *GetActiveView() const { return m_pViewActive; }
	void SetActiveView(CView *view, BOOL notify = TRUE);
	virtual CDocument *GetActiveDocument();
	CWnd *CreateView(CCreateContext *context, UINT id = AFX_IDW_PANE_FIRST);
	void SetTitle(LPCTSTR title) { m_strTitle = title; }
	CString GetTitle() const { return m_strTitle; }
	void InitialUpdateFrame(CDocument *doc, BOOL makeVisible);
	virtual void GetMessageString(UINT id, CString &text) const;
	void SetMessageText(LPCTSTR text);
	void SetMessageText(UINT id);
	virtual CWnd *GetMessageBar();
	virtual void OnUpdateFrameTitle(BOOL addToTitle);
	virtual void OnUpdateFrameMenu(HMENU menu);
	virtual HACCEL GetDefaultAccelerator() { return m_hAccelTable; }
	BOOL IsFrameWnd() const override { return TRUE; }

	void EnableDocking(DWORD dockStyle);
	void DockControlBar(CControlBar *bar, UINT dockBarID = 0, LPCRECT rect = nullptr);
	void MoveControlBar(CControlBar *bar, DWORD side);  // side — одно из CBRS_ALIGN_*
	void ShowControlBar(CControlBar *bar, BOOL show, BOOL delay);
	void AddControlBar(CControlBar *bar);
	void RemoveControlBar(CControlBar *bar);
	CControlBar *GetControlBar(UINT id);
	void LoadBarState(LPCTSTR profileName);
	void SaveBarState(LPCTSTR profileName) const;
	virtual void RecalcLayout(BOOL notify = TRUE);
	virtual void DelayRecalcLayout(BOOL notify = TRUE);

	BOOL PreTranslateMessage(MSG *msg) override;
	BOOL OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo) override;
	int GetWindowNumber() const { return m_nWindow; }
	BOOL IsTracking() const { return m_nIDTracking != 0 && m_nIDTracking != AFX_IDS_IDLEMESSAGE; }

	BOOL m_bAutoMenuEnable = TRUE;
	CFrameWnd *m_pNextFrameWnd = nullptr;
	int m_nShowDelay = -1;
	int m_nWindow = -1;
	CString m_strTitle;
	HACCEL m_hAccelTable = nullptr;
	HMENU m_hMenuDefault = nullptr;
	CRect m_rectBorder;
	UINT m_nIDTracking = 0;
	UINT m_nIDLastMessage = 0;

protected:
	enum { idleMenu = 1, idleTitle = 2, idleNotify = 4, idleLayout = 8 };
	virtual BOOL OnCreateClient(LPCREATESTRUCT cs, CCreateContext *context);
	virtual void UpdateFrameTitleForDocument(LPCTSTR docName);
	int OnCreateHelper(LPCREATESTRUCT cs, CCreateContext *context);
	BOOL PreCreateWindow(CREATESTRUCT &cs) override;
	void PostNcDestroy() override;
	void RemoveFrameWnd();
	void AddFrameWnd();
	void BringToTop(int cmdShow);
	void PlaceChild(HWND child, const CRect &rect, HDWP &defer);
	void LayoutBars(CRect &rect, HDWP &defer);
	LPCTSTR GetIconWndClass(DWORD style, UINT resourceID);

	afx_msg int OnCreate(LPCREATESTRUCT cs);
	afx_msg void OnDestroy();
	afx_msg void OnClose();
	afx_msg void OnInitMenuPopup(CMenu *menu, UINT index, BOOL sysMenu);
	afx_msg void OnMenuSelect(UINT id, UINT flags, HMENU menu);
	afx_msg LRESULT OnPopMessageString(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnSetMessageString(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnIdleUpdateCmdUI(WPARAM, LPARAM);
	afx_msg LRESULT OnEnabled(WPARAM, LPARAM);
	void UpdateFloatingBars();
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnSetFocus(CWnd *old);
	afx_msg void OnActivate(UINT state, CWnd *other, BOOL minimized);
	afx_msg LRESULT OnActivateTopLevel(WPARAM wParam, LPARAM lParam);
	afx_msg BOOL OnNcActivate(BOOL active);
	afx_msg LRESULT OnEnterIdle(WPARAM wParam, LPARAM lParam);
	afx_msg BOOL OnQueryEndSession();
	afx_msg LRESULT OnEndSession(WPARAM wParam, LPARAM lParam);
	afx_msg void OnDropFiles(HDROP drop);
	afx_msg BOOL OnEraseBkgnd(CDC *dc);
	afx_msg BOOL OnBarCheck(UINT id);
	afx_msg void OnUpdateControlBarMenu(CCmdUI *ui);
	afx_msg BOOL OnToolTipText(UINT id, NMHDR *header, LRESULT *result);

	CView *m_pViewActive = nullptr;
	std::vector<CControlBar *> m_bars;
	CRect m_dockLine;
	BOOL m_bInRecalcLayout = FALSE;
	UINT m_nIdleFlags = 0;
	UINT m_nIDHelp = 0;
	friend class CControlBar;
	friend class CSplitterWnd;
	friend class CDocument;
	DECLARE_MESSAGE_MAP()
};

class CMDIFrameWnd : public CFrameWnd
{
	DECLARE_DYNCREATE(CMDIFrameWnd)
public:
	CMDIFrameWnd() = default;
	HWND m_hWndMDIClient = nullptr;

	BOOL LoadFrame(UINT resourceID, DWORD style = WS_OVERLAPPEDWINDOW | FWS_ADDTOTITLE, CWnd *parent = nullptr, CCreateContext *context = nullptr) override;
	void MDIActivate(CWnd *wnd) { ::SendMessage(m_hWndMDIClient, WM_MDIACTIVATE, reinterpret_cast<WPARAM>(wnd->GetSafeHwnd()), 0); }
	CMDIChildWnd *MDIGetActive(BOOL *maximized = nullptr) const;
	void MDIIconArrange() { ::SendMessage(m_hWndMDIClient, WM_MDIICONARRANGE, 0, 0); }
	void MDIMaximize(CWnd *wnd) { ::SendMessage(m_hWndMDIClient, WM_MDIMAXIMIZE, reinterpret_cast<WPARAM>(wnd->GetSafeHwnd()), 0); }
	void MDIRestore(CWnd *wnd) { ::SendMessage(m_hWndMDIClient, WM_MDIRESTORE, reinterpret_cast<WPARAM>(wnd->GetSafeHwnd()), 0); }
	void MDINext() { ::SendMessage(m_hWndMDIClient, WM_MDINEXT, 0, 0); }
	void MDIPrev() { ::SendMessage(m_hWndMDIClient, WM_MDINEXT, 0, 1); }
	void MDICascade(int type = 0) { ::SendMessage(m_hWndMDIClient, WM_MDICASCADE, type, 0); }
	void MDITile(int type = 0) { ::SendMessage(m_hWndMDIClient, WM_MDITILE, type, 0); }
	virtual BOOL CreateClient(LPCREATESTRUCT cs, CMenu *windowMenu);
	virtual HMENU GetWindowMenuPopup(HMENU menuBar);

	CFrameWnd *GetActiveFrame() override;
	BOOL PreTranslateMessage(MSG *msg) override;
	BOOL OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo) override;
	void OnUpdateFrameTitle(BOOL addToTitle) override;
	void OnUpdateFrameMenu(HMENU menu) override;
	void DelayUpdateFrameMenu(HMENU menu);

protected:
	BOOL OnCreateClient(LPCREATESTRUCT cs, CCreateContext *context) override;
	LRESULT DefWindowProc(UINT message, WPARAM wParam, LPARAM lParam) override;
	BOOL PreCreateWindow(CREATESTRUCT &cs) override;
	BOOL OnCommand(WPARAM wParam, LPARAM lParam) override;
	afx_msg void OnDestroy();
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg LRESULT OnIdleUpdateCmdUI(WPARAM, LPARAM);
	afx_msg void OnUpdateMDIWindowCmd(CCmdUI *ui);
	afx_msg BOOL OnMDIWindowCmd(UINT id);
	afx_msg void OnWindowNew();
	DECLARE_MESSAGE_MAP()
};

class CMDIChildWnd : public CFrameWnd
{
	DECLARE_DYNCREATE(CMDIChildWnd)
public:
	CMDIChildWnd() = default;
	virtual BOOL Create(LPCTSTR className, LPCTSTR windowName, DWORD style, const RECT &rect, CMDIFrameWnd *parent, CCreateContext *context);
	BOOL LoadFrame(UINT resourceID, DWORD style, CWnd *parent, CCreateContext *context = nullptr) override;
	BOOL DestroyWindow() override;
	void MDIDestroy() { ::SendMessage(::GetParent(m_hWnd), WM_MDIDESTROY, reinterpret_cast<WPARAM>(m_hWnd), 0); }
	void MDIActivate() { ::SendMessage(::GetParent(m_hWnd), WM_MDIACTIVATE, reinterpret_cast<WPARAM>(m_hWnd), 0); }
	void MDIMaximize() { ::SendMessage(::GetParent(m_hWnd), WM_MDIMAXIMIZE, reinterpret_cast<WPARAM>(m_hWnd), 0); }
	void MDIRestore() { ::SendMessage(::GetParent(m_hWnd), WM_MDIRESTORE, reinterpret_cast<WPARAM>(m_hWnd), 0); }
	CMDIFrameWnd *GetMDIFrame();
	void ActivateFrame(int cmdShow = -1) override;
	using CFrameWnd::OnUpdateFrameMenu;
	void OnUpdateFrameMenu(BOOL activate, CWnd *activateWnd, HMENU menu);
	void OnUpdateFrameTitle(BOOL addToTitle) override;
	CWnd *GetMessageBar() override;
	BOOL PreTranslateMessage(MSG *msg) override;
	HMENU m_hMenuShared = nullptr;

protected:
	BOOL PreCreateWindow(CREATESTRUCT &cs) override;
	LRESULT DefWindowProc(UINT message, WPARAM wParam, LPARAM lParam) override;
	BOOL UpdateClientEdge(LPRECT rect = nullptr);
	afx_msg void OnMDIActivate(BOOL activate, CWnd *activateWnd, CWnd *deactivateWnd);
	afx_msg LRESULT OnMouseActivate(WPARAM wParam, LPARAM lParam);
	afx_msg int OnCreate(LPCREATESTRUCT cs);
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnDestroy();
	afx_msg LRESULT OnWindowPosChanging(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnNcCreate(WPARAM wParam, LPARAM lParam);
	afx_msg BOOL OnNcActivate(BOOL active);
	afx_msg BOOL OnToolTipText(UINT id, NMHDR *header, LRESULT *result);
	BOOL m_bPseudoInactive = FALSE;
	friend class CMDIFrameWnd;
	DECLARE_MESSAGE_MAP()
};
