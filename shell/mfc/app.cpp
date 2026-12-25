/*
 * app.cpp
 * -------
 * Purpose: Message loop, application object, documents and document templates of the MFC replacement.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"

#include <dde.h>

#include <algorithm>
#include <set>

using shell::State;

IMPLEMENT_DYNAMIC(CWinThread, CCmdTarget)
IMPLEMENT_DYNAMIC(CWinApp, CWinThread)
IMPLEMENT_DYNAMIC(CDocument, CCmdTarget)
IMPLEMENT_DYNAMIC(CDocTemplate, CCmdTarget)
IMPLEMENT_DYNAMIC(CMultiDocTemplate, CDocTemplate)
IMPLEMENT_DYNAMIC(CDocManager, CObject)

namespace
{

CWinApp *theOnlyApp = nullptr;

CString FullPath(LPCTSTR path)
{
	TCHAR full[32768];
	const DWORD length = ::GetFullPathName(path, static_cast<DWORD>(std::size(full)), full, nullptr);
	return (length > 0 && length < std::size(full)) ? CString(full) : CString(path);
}

}  // namespace

/////////////////////////////////////////////////////////////////////////////
// Global functions

AFX_MODULE_THREAD_STATE *AFXAPI AfxGetModuleThreadState() { return &State().module; }
CWinApp *AFXAPI AfxGetApp() { return theOnlyApp; }
CWinThread *AFXAPI AfxGetThread() { return State().module.m_pCurrentWinThread; }

CWnd *AFXAPI AfxGetMainWnd()
{
	CWinThread *thread = AfxGetThread();
	return thread ? thread->GetMainWnd() : nullptr;
}

HINSTANCE AFXAPI AfxGetInstanceHandle() { return ::GetModuleHandle(nullptr); }
HINSTANCE AFXAPI AfxGetResourceHandle() { return ::GetModuleHandle(nullptr); }
HINSTANCE AFXAPI AfxFindResourceHandle(LPCTSTR, LPCTSTR) { return AfxGetResourceHandle(); }
LPCTSTR AFXAPI AfxGetAppName() { return theOnlyApp ? theOnlyApp->m_pszAppName : nullptr; }

BOOL AFXAPI AfxOleInit() { return SUCCEEDED(::OleInitialize(nullptr)); }
void AFXAPI AfxOleTerm(BOOL) { ::OleUninitialize(); }

BOOL AFXAPI AfxPreTranslateMessage(MSG *msg)
{
	CWinThread *thread = AfxGetThread();
	return thread ? thread->PreTranslateMessage(msg) : FALSE;
}

int AFXAPI AfxMessageBox(LPCTSTR text, UINT type, UINT helpID) { return theOnlyApp->DoMessageBox(text, type, helpID); }

int AFXAPI AfxMessageBox(UINT promptID, UINT type, UINT helpID)
{
	CString text;
	text.LoadString(promptID);
	return AfxMessageBox(text, type, helpID == static_cast<UINT>(-1) ? promptID : helpID);
}

void AFXAPI AfxFormatString1(CString &result, UINT id, LPCTSTR text)
{
	result.LoadString(id);
	result.Replace(_T("%1"), text);
}

int AFXAPI AfxLoadString(UINT id, LPTSTR buffer, UINT maxLength)
{
	const int length = ::LoadString(AfxGetResourceHandle(), id, buffer, static_cast<int>(maxLength));
	if(length == 0)
		buffer[0] = 0;
	return length;
}

BOOL AFXAPI AfxExtractSubString(CString &result, LPCTSTR full, int index, TCHAR separator)
{
	result.Empty();
	if(full == nullptr)
		return FALSE;
	while(index-- > 0)
	{
		full = _tcschr(full, separator);
		if(full == nullptr)
			return FALSE;
		full++;
	}
	const TCHAR *end = _tcschr(full, separator);
	result = end ? CString(full, static_cast<int>(end - full)) : CString(full);
	return TRUE;
}

LPCTSTR AFXAPI AfxRegisterWndClass(UINT style, HCURSOR cursor, HBRUSH background, HICON icon)
{
	static std::set<CString> names;
	CString name;
	const HINSTANCE instance = AfxGetInstanceHandle();
	if(cursor == nullptr && background == nullptr && icon == nullptr)
		name.Format(_T("Afx:%p:%x"), instance, style);
	else
		name.Format(_T("Afx:%p:%x:%p:%p:%p"), instance, style, cursor, background, icon);
	WNDCLASS wc{};
	wc.style = style;
	wc.lpfnWndProc = ::DefWindowProc;
	wc.hInstance = instance;
	wc.hIcon = icon;
	wc.hCursor = cursor;
	wc.hbrBackground = background;
	wc.lpszClassName = name;
	if(!AfxRegisterClass(&wc))
		AfxThrowResourceException();
	return names.insert(name).first->GetString();
}

BOOL AFXAPI AfxRegisterClass(WNDCLASS *wndClass)
{
	WNDCLASS existing;
	return ::GetClassInfo(wndClass->hInstance, wndClass->lpszClassName, &existing) || ::RegisterClass(wndClass);
}

void AFXAPI AfxSetWindowText(HWND wnd, LPCTSTR text)
{
	if(text == nullptr)
		text = _T("");
	TCHAR old[256] = {};
	const int length = lstrlen(text);
	if(length >= static_cast<int>(std::size(old)) || ::GetWindowText(wnd, old, static_cast<int>(std::size(old))) != length || lstrcmp(old, text) != 0)
		::SetWindowText(wnd, text);
}

void AFXAPI AfxEndThread(UINT exitCode, BOOL) { ::ExitThread(exitCode); }
void AFXAPI AfxPostQuitMessage(int exitCode) { ::PostQuitMessage(exitCode); }

int AFXAPI AfxWinMain(HINSTANCE instance, HINSTANCE, LPTSTR cmdLine, int cmdShow)
{
	CWinApp *app = AfxGetApp();
	::SetErrorMode(::SetErrorMode(0) | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
	app->m_hInstance = instance;
	app->m_lpCmdLine = cmdLine;
	app->m_nCmdShow = cmdShow;
	app->ShellSetNames();
#ifdef OPENFMT_QT
	QS_SetPreTranslate(AfxPreTranslateMessage);
#endif
	if(!app->InitApplication())
		return -1;
	if(!app->InitInstance())
	{
		if(app->m_pMainWnd != nullptr)
			app->m_pMainWnd->DestroyWindow();
		return app->ExitInstance();
	}
	return app->Run();
}

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR cmdLine, int cmdShow) { return AfxWinMain(instance, previous, cmdLine, cmdShow); }

/////////////////////////////////////////////////////////////////////////////
// Threads

int CWinThread::Run()
{
	bool idle = true;
	LONG idleCount = 0;
	MSG &msg = State().current;
	for(;;)
	{
		while(idle && !::PeekMessage(&msg, nullptr, 0, 0, PM_NOREMOVE))
		{
			if(!OnIdle(idleCount++))
				idle = false;
		}
		do
		{
			if(!PumpMessage())
				return ExitInstance();
			if(IsIdleMessage(&msg))
			{
				idle = true;
				idleCount = 0;
			}
		} while(::PeekMessage(&msg, nullptr, 0, 0, PM_NOREMOVE));
	}
}

BOOL CWinThread::PumpMessage()
{
	MSG &msg = State().current;
	if(!::GetMessage(&msg, nullptr, 0, 0))
	{
		m_msgCur = msg;
		return FALSE;
	}
	if(msg.message != WM_KICKIDLE && !AfxPreTranslateMessage(&msg))
	{
		::TranslateMessage(&msg);
		::DispatchMessage(&msg);
	}
	return TRUE;
}

BOOL CWinThread::PreTranslateMessage(MSG *msg)
{
	CWnd *mainWnd = AfxGetMainWnd();
	if(CWnd::WalkPreTranslateTree(mainWnd->GetSafeHwnd(), msg))
		return TRUE;
	// Из немодального диалога сочетания клавиш доходят и до главного окна
	if(mainWnd != nullptr && msg->hwnd != nullptr && CWnd::FromHandle(msg->hwnd)->GetTopLevelParent() != mainWnd)
		return mainWnd->PreTranslateMessage(msg);
	return FALSE;
}

BOOL CWinThread::OnIdle(LONG count)
{
	if(count <= 0)
	{
		CWnd *mainWnd = m_pMainWnd;
		if(mainWnd != nullptr && mainWnd->m_hWnd != nullptr && mainWnd->IsWindowVisible())
		{
			AfxCallWndProc(mainWnd, mainWnd->m_hWnd, WM_IDLEUPDATECMDUI, TRUE, 0);
			mainWnd->SendMessageToDescendants(WM_IDLEUPDATECMDUI, TRUE, 0, TRUE, TRUE);
		}
		for(CFrameWnd *frame = State().module.m_frameList.GetHead(); frame != nullptr; frame = frame->m_pNextFrameWnd)
		{
			if(frame->m_hWnd == nullptr || frame == mainWnd)
				continue;
			if(frame->m_nShowDelay == SW_HIDE)
				frame->ShowWindow(SW_HIDE);
			if(frame->IsWindowVisible() || frame->m_nShowDelay >= 0)
			{
				AfxCallWndProc(frame, frame->m_hWnd, WM_IDLEUPDATECMDUI, TRUE, 0);
				frame->SendMessageToDescendants(WM_IDLEUPDATECMDUI, TRUE, 0, TRUE, TRUE);
			}
			if(frame->m_nShowDelay > SW_HIDE)
				frame->ShowWindow(frame->m_nShowDelay);
			frame->m_nShowDelay = -1;
		}
	} else
	{
		shell::CleanTemporary();
	}
	return count < 0;
}

BOOL CWinThread::IsIdleMessage(MSG *msg)
{
	if(msg->message == WM_MOUSEMOVE || msg->message == WM_NCMOUSEMOVE)
	{
		if(m_ptCursorLast == msg->pt && msg->message == m_nMsgLast)
			return FALSE;
		m_ptCursorLast = msg->pt;
		m_nMsgLast = msg->message;
		return TRUE;
	}
	return msg->message != WM_PAINT && msg->message != 0x0118 /* мигание курсора */;
}

LRESULT CWinThread::ProcessWndProcException(CException *e, const MSG *msg)
{
	if(msg->message == WM_CREATE)
		return -1;
	if(msg->message == WM_PAINT)
	{
		::ValidateRect(msg->hwnd, nullptr);
		return 0;
	}
	if(!e->IsKindOf(RUNTIME_CLASS(CUserException)))
		e->ReportError(MB_ICONSTOP, (msg->message == WM_COMMAND && msg->lParam == 0) ? AFX_IDP_COMMAND_FAILURE : AFX_IDP_INTERNAL_FAILURE);
	return msg->message == WM_COMMAND ? TRUE : 0;
}

void AFX_FRAMELIST::AddHead(CFrameWnd *frame)
{
	frame->m_pNextFrameWnd = m_head;
	m_head = frame;
}

void AFX_FRAMELIST::Remove(CFrameWnd *frame)
{
	for(CFrameWnd **link = &m_head; *link != nullptr; link = &(*link)->m_pNextFrameWnd)
	{
		if(*link == frame)
		{
			*link = frame->m_pNextFrameWnd;
			frame->m_pNextFrameWnd = nullptr;
			return;
		}
	}
}

/////////////////////////////////////////////////////////////////////////////
// Application

BEGIN_MESSAGE_MAP(CWinApp, CWinThread)
	ON_COMMAND(ID_APP_EXIT, &CWinApp::OnAppExit)
END_MESSAGE_MAP()

CWinApp::CWinApp(LPCTSTR appName)
{
	theOnlyApp = this;
	if(appName != nullptr)
		m_pszAppName = _tcsdup(appName);
	State().module.m_pCurrentWinThread = this;
	m_hThread = ::GetCurrentThread();
	m_nThreadID = ::GetCurrentThreadId();
	m_hInstance = ::GetModuleHandle(nullptr);
}

CWinApp::~CWinApp()
{
	delete m_pDocManager;
	delete m_pDataRecoveryHandler;
	if(State().module.m_pCurrentWinThread == this)
		State().module.m_pCurrentWinThread = nullptr;
	theOnlyApp = nullptr;
}

void CWinApp::ShellSetNames()
{
	TCHAR path[MAX_PATH * 4] = {};
	::GetModuleFileName(nullptr, path, static_cast<DWORD>(std::size(path)));
	CString file = path;
	const int dot = file.ReverseFind(_T('.'));
	const int slash = std::max(file.ReverseFind(_T('\\')), file.ReverseFind(_T('/')));
	const CString exe = dot > slash ? file.Mid(slash + 1, dot - slash - 1) : file.Mid(slash + 1);
	if(m_pszExeName == nullptr)
		m_pszExeName = _tcsdup(exe);
	if(m_pszAppName == nullptr)
	{
		CString title;
		m_pszAppName = _tcsdup(title.LoadString(AFX_IDS_APP_TITLE) ? title : exe);
	}
	if(m_pszHelpFilePath == nullptr)
		m_pszHelpFilePath = _tcsdup(file.Left(slash + 1) + exe + _T(".CHM"));
	if(m_pszProfileName == nullptr)
		m_pszProfileName = _tcsdup(exe + _T(".INI"));
}

BOOL CWinApp::InitInstance()
{
	if(SupportsRestartManager())
		ShellRegisterRestart(CString());
	return TRUE;
}

int CWinApp::Run() { return CWinThread::Run(); }
int CWinApp::ExitInstance() { return CWinThread::ExitInstance(); }

BOOL CWinApp::OnIdle(LONG count)
{
	CWinThread::OnIdle(count);
	if(count <= 0 && m_pDocManager != nullptr)
	{
		POSITION pos = m_pDocManager->GetFirstDocTemplatePosition();
		while(pos != nullptr)
			m_pDocManager->GetNextDocTemplate(pos)->OnIdle();
	}
	return count < 1;
}

BOOL CWinApp::SaveAllModified() { return m_pDocManager ? m_pDocManager->SaveAllModified() : TRUE; }

CDocument *CWinApp::OpenDocumentFile(LPCTSTR fileName) { return m_pDocManager->OpenDocumentFile(fileName); }
CDocument *CWinApp::OpenDocumentFile(LPCTSTR fileName, BOOL addToMRU) { return m_pDocManager->OpenDocumentFile(fileName, addToMRU); }

int CWinApp::DoMessageBox(LPCTSTR prompt, UINT type, UINT)
{
	HWND disabledTop = nullptr;
	const HWND owner = shell::SafeOwner(nullptr, &disabledTop);
	if((type & MB_ICONMASK) == 0)
	{
		const UINT buttons = type & MB_TYPEMASK;
		if(buttons == MB_OK || buttons == MB_OKCANCEL || buttons == MB_YESNO || buttons == MB_YESNOCANCEL)
			type |= MB_ICONEXCLAMATION;
	}
	const int result = ::MessageBox(owner, prompt, m_pszAppName, type);
	if(disabledTop != nullptr)
		::EnableWindow(disabledTop, TRUE);
	return result;
}

void CWinApp::DoWaitCursor(int code)
{
	m_waitCursorCount += code;
	if(m_waitCursorCount > 0)
	{
		const HCURSOR previous = ::SetCursor(::LoadCursor(nullptr, IDC_WAIT));
		if(code > 0 && m_waitCursorCount == 1)
			m_waitCursorRestore = previous;
	} else
	{
		m_waitCursorCount = 0;
		::SetCursor(m_waitCursorRestore);
	}
}

void CWinApp::ParseCommandLine(CCommandLineInfo &info)
{
	for(int i = 1; i < __argc; i++)
	{
		const TCHAR *param = __wargv[i];
#ifdef _WIN32
		const BOOL flag = param[0] == _T('-') || param[0] == _T('/');
#else
		const BOOL flag = param[0] == _T('-');  // с косой черты начинаются пути
#endif
		info.ParseParam(flag ? param + 1 : param, flag, i + 1 == __argc);
	}
}

BOOL CWinApp::ProcessShellCommand(CCommandLineInfo &info)
{
	switch(info.m_nShellCommand)
	{
	case CCommandLineInfo::RestartByRestartManager:
	{
		ShellRegisterRestart(info.m_strRestartIdentifier);
		CDataRecoveryHandler *handler = GetDataRecoveryHandler();
		if(handler != nullptr && handler->ReadOpenDocumentList() && handler->ReopenPreviousDocuments())
			return TRUE;
	}
		[[fallthrough]];
	case CCommandLineInfo::FileNew:
		if(!OnCmdMsg(ID_FILE_NEW, CN_COMMAND, nullptr, nullptr))
			OnFileNew();
		return m_pMainWnd != nullptr;
	case CCommandLineInfo::FileOpen:
		return OpenDocumentFile(info.m_strFileName) != nullptr;
	case CCommandLineInfo::FileDDE:
		// Окно покажет тот, кто пришлёт команду
		m_nCmdShow = SW_HIDE;
		return TRUE;
	default:
		return TRUE;
	}
}

void CWinApp::ShellRegisterRestart(CString identifier)
{
	if(identifier.IsEmpty())
	{
		GUID guid{};
		if(FAILED(::CoCreateGuid(&guid)))
			return;
		OLECHAR text[64] = {};
		::StringFromGUID2(guid, text, static_cast<int>(std::size(text)));
		identifier = CString(text).Trim(_T("{}"));
	}
	const CString argument = _T("RestartByRestartManager:") + identifier;
	CString line = m_lpCmdLine;
	if(line.Find(argument) < 0)
		line += _T(" /") + argument;
	if(CDataRecoveryHandler *handler = GetDataRecoveryHandler())
		handler->SetRestartIdentifier(identifier);
#ifdef _WIN32
	::RegisterApplicationRestart(CStringW(line), 0);
#endif
}

void CWinApp::AddDocTemplate(CDocTemplate *docTemplate)
{
	if(m_pDocManager == nullptr)
		m_pDocManager = new CDocManager;
	m_pDocManager->AddDocTemplate(docTemplate);
}

void CWinApp::CloseAllDocuments(BOOL endSession)
{
	if(m_pDocManager != nullptr)
		m_pDocManager->CloseAllDocuments(endSession);
}

void CWinApp::EnableShellOpen()
{
	m_atomApp = ::GlobalAddAtom(m_pszExeName);
	m_atomSystemTopic = ::GlobalAddAtom(_T("system"));
}

void CWinApp::HideApplication()
{
	if(m_pMainWnd == nullptr)
		return;
	m_pMainWnd->ShowWindow(SW_HIDE);
	::ShowOwnedPopups(m_pMainWnd->m_hWnd, FALSE);
	m_pMainWnd->SetWindowPos(&CWnd::wndBottom, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void CWinApp::OnFileNew()
{
	if(m_pDocManager != nullptr)
		m_pDocManager->OnFileNew();
}

void CWinApp::OnFileOpen()
{
	if(m_pDocManager != nullptr)
		m_pDocManager->OnFileOpen();
}

void CWinApp::OnAppExit() { m_pMainWnd->SendMessage(WM_CLOSE); }

UINT CWinApp::GetProfileInt(LPCTSTR section, LPCTSTR entry, int defaultValue) { return ::GetPrivateProfileInt(section, entry, defaultValue, m_pszProfileName); }

BOOL CWinApp::WriteProfileInt(LPCTSTR section, LPCTSTR entry, int value)
{
	TCHAR text[16];
	_stprintf_s(text, _T("%d"), value);
	return ::WritePrivateProfileString(section, entry, text, m_pszProfileName);
}

CString CWinApp::GetProfileString(LPCTSTR section, LPCTSTR entry, LPCTSTR defaultValue)
{
	TCHAR text[4096] = {};
	::GetPrivateProfileString(section, entry, defaultValue ? defaultValue : _T(""), text, static_cast<DWORD>(std::size(text)), m_pszProfileName);
	return text;
}

BOOL CWinApp::WriteProfileString(LPCTSTR section, LPCTSTR entry, LPCTSTR value) { return ::WritePrivateProfileString(section, entry, value, m_pszProfileName); }

BOOL CWinApp::GetProfileBinary(LPCTSTR section, LPCTSTR entry, LPBYTE *data, UINT *bytes)
{
	*data = nullptr;
	*bytes = 0;
	const CString text = GetProfileString(section, entry);
	if(text.IsEmpty())
		return FALSE;
	const int length = text.GetLength() / 2;
	*data = new BYTE[length];
	*bytes = length;
	for(int i = 0; i < length; i++)
		(*data)[i] = static_cast<BYTE>(((text[i * 2 + 1] - _T('A')) << 4) + (text[i * 2] - _T('A')));
	return TRUE;
}

BOOL CWinApp::WriteProfileBinary(LPCTSTR section, LPCTSTR entry, LPBYTE data, UINT bytes)
{
	CString text;
	for(UINT i = 0; i < bytes; i++)
	{
		text += static_cast<TCHAR>((data[i] & 0x0F) + _T('A'));
		text += static_cast<TCHAR>((data[i] >> 4) + _T('A'));
	}
	return WriteProfileString(section, entry, text);
}

/////////////////////////////////////////////////////////////////////////////
// Restart by Windows

CString &CShellStringMap::operator[](const CString &key)
{
	for(auto &item : m_items)
	{
		if(item.first == key)
			return item.second;
	}
	return m_items.emplace_back(key, CString()).second;
}

void CShellStringMap::GetNextAssoc(POSITION &pos, CString &key, CString &value) const
{
	const size_t index = reinterpret_cast<size_t>(pos) - 1;
	key = m_items[index].first;
	value = m_items[index].second;
	pos = (index + 1 < m_items.size()) ? reinterpret_cast<POSITION>(index + 2) : nullptr;
}

BOOL CDataRecoveryHandler::Initialize() { return TRUE; }

void CDataRecoveryHandler::UpdateDocumentList()
{
	m_mapDocNameToAutosaveName.RemoveAll();
	CDocManager *manager = AfxGetApp()->m_pDocManager;
	if(manager == nullptr || !(m_flags & AFX_RESTART_MANAGER_REOPEN_PREVIOUS_FILES))
		return;
	for(POSITION pos = manager->GetFirstDocTemplatePosition(); pos != nullptr;)
	{
		CDocTemplate *docTemplate = manager->GetNextDocTemplate(pos);
		for(POSITION doc = docTemplate->GetFirstDocPosition(); doc != nullptr;)
		{
			CDocument *document = docTemplate->GetNextDoc(doc);
			m_mapDocNameToAutosaveName[document->GetPathName().IsEmpty() ? document->GetTitle() : document->GetPathName()] = _T("");
		}
	}
}

BOOL CDataRecoveryHandler::ReopenPreviousDocuments()
{
	if(!(m_flags & AFX_RESTART_MANAGER_REOPEN_PREVIOUS_FILES))
		return FALSE;
	BOOL opened = FALSE;
	for(POSITION pos = m_mapDocNameToAutosaveName.GetStartPosition(); pos != nullptr;)
	{
		CString document, autosave;
		m_mapDocNameToAutosaveName.GetNextAssoc(pos, document, autosave);
		if(document.FindOneOf(_T(":/\\")) >= 0 && AfxGetApp()->OpenDocumentFile(document, TRUE) != nullptr)
			opened = TRUE;
	}
	return opened;
}

/////////////////////////////////////////////////////////////////////////////
// Documents

BEGIN_MESSAGE_MAP(CDocument, CCmdTarget)
	ON_COMMAND(ID_FILE_CLOSE, &CDocument::OnFileClose)
	ON_COMMAND(ID_FILE_SAVE, &CDocument::OnFileSave)
	ON_COMMAND(ID_FILE_SAVE_AS, &CDocument::OnFileSaveAs)
END_MESSAGE_MAP()

CDocument::~CDocument()
{
	DisconnectViews();
	if(m_pDocTemplate != nullptr)
		m_pDocTemplate->RemoveDocument(this);
}

void CDocument::DisconnectViews()
{
	for(CView *view : m_viewList)
		view->m_pDocument = nullptr;
	m_viewList.clear();
}

BOOL CDocument::OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo)
{
	return CCmdTarget::OnCmdMsg(nID, nCode, pExtra, pHandlerInfo) || (m_pDocTemplate != nullptr && m_pDocTemplate->OnCmdMsg(nID, nCode, pExtra, pHandlerInfo));
}

void CDocument::SetTitle(LPCTSTR title)
{
	m_strTitle = title;
	UpdateFrameCounts();
}

void CDocument::SetPathName(LPCTSTR pathName, BOOL addToMRU)
{
	m_strPathName = FullPath(pathName);
	TCHAR title[MAX_PATH] = {};
	if(::GetFileTitle(m_strPathName, title, static_cast<WORD>(std::size(title))) != 0)
		lstrcpyn(title, ::PathFindFileName(m_strPathName), static_cast<int>(std::size(title)));
	SetTitle(title);
	if(addToMRU)
		AfxGetApp()->AddToRecentFileList(m_strPathName);
}

void CDocument::AddView(CView *view)
{
	m_viewList.push_back(view);
	view->m_pDocument = this;
	OnChangedViewList();
}

void CDocument::RemoveView(CView *view)
{
	m_viewList.erase(std::remove(m_viewList.begin(), m_viewList.end(), view), m_viewList.end());
	view->m_pDocument = nullptr;
	OnChangedViewList();  // может удалить сам документ
}

CView *CDocument::GetNextView(POSITION &pos) const
{
	const size_t index = reinterpret_cast<size_t>(pos) - 1;
	pos = (index + 1 < m_viewList.size()) ? reinterpret_cast<POSITION>(index + 2) : nullptr;
	return index < m_viewList.size() ? m_viewList[index] : nullptr;
}

void CDocument::UpdateAllViews(CView *sender, LPARAM hint, CObject *hintObject)
{
	for(POSITION pos = GetFirstViewPosition(); pos != nullptr;)
	{
		CView *view = GetNextView(pos);
		if(view != nullptr && view != sender)
			view->OnUpdate(sender, hint, hintObject);
	}
}

void CDocument::SendInitialUpdate()
{
	for(POSITION pos = GetFirstViewPosition(); pos != nullptr;)
		GetNextView(pos)->OnInitialUpdate();
}

void CDocument::OnChangedViewList()
{
	if(m_viewList.empty() && m_bAutoDelete)
	{
		OnCloseDocument();
		return;
	}
	UpdateFrameCounts();
}

void CDocument::UpdateFrameCounts()
{
	// Окна одной песни нумеруются, если их больше одного
	std::vector<CFrameWnd *> frames;
	for(POSITION pos = GetFirstViewPosition(); pos != nullptr;)
	{
		CView *view = GetNextView(pos);
		CFrameWnd *frame = view->GetSafeHwnd() && view->IsWindowVisible() ? view->GetParentFrame() : nullptr;
		if(frame != nullptr && std::find(frames.begin(), frames.end(), frame) == frames.end())
			frames.push_back(frame);
	}
	int number = 1;
	for(CFrameWnd *frame : frames)
	{
		frame->m_nWindow = frames.size() == 1 ? 0 : number;
		frame->OnUpdateFrameTitle(TRUE);
		number++;
	}
}

BOOL CDocument::OnNewDocument()
{
	DeleteContents();
	m_strPathName.Empty();
	SetModifiedFlag(FALSE);
	return TRUE;
}

BOOL CDocument::OnOpenDocument(LPCTSTR)
{
	DeleteContents();
	SetModifiedFlag(FALSE);
	return TRUE;
}

BOOL CDocument::OnSaveDocument(LPCTSTR)
{
	SetModifiedFlag(FALSE);
	return TRUE;
}

void CDocument::OnCloseDocument()
{
	const BOOL autoDelete = std::exchange(m_bAutoDelete, FALSE);  // чтобы последнее окно не удалило документ раньше времени
	while(!m_viewList.empty())
	{
		CFrameWnd *frame = m_viewList.front()->GetParentFrame();
		if(frame == nullptr)
		{
			m_viewList.erase(m_viewList.begin());
			continue;
		}
		PreCloseFrame(frame);
		frame->DestroyWindow();
	}
	m_bAutoDelete = autoDelete;
	DeleteContents();
	if(m_bAutoDelete)
		delete this;
}

BOOL CDocument::CanCloseFrame(CFrameWnd *frameToClose)
{
	for(POSITION pos = GetFirstViewPosition(); pos != nullptr;)
	{
		CFrameWnd *frame = GetNextView(pos)->GetParentFrame();
		if(frame != nullptr && frame != frameToClose)
			return TRUE;  // песня остаётся открытой в другом окне
	}
	return SaveModified();
}

BOOL CDocument::SaveModified()
{
	if(!IsModified())
		return TRUE;
	CString name = m_strPathName.IsEmpty() ? m_strTitle : CString(::PathFindFileName(m_strPathName)), prompt;
	AfxFormatString1(prompt, AFX_IDP_ASK_TO_SAVE, name);
	switch(AfxMessageBox(prompt, MB_YESNOCANCEL, AFX_IDP_ASK_TO_SAVE))
	{
	case IDCANCEL: return FALSE;
	case IDYES: return DoFileSave();
	default: return TRUE;
	}
}

BOOL CDocument::DoSave(LPCTSTR pathName, BOOL replace)
{
	if(pathName == nullptr || *pathName == 0 || !OnSaveDocument(pathName))
		return FALSE;
	if(replace)
		SetPathName(pathName);
	return TRUE;
}

BOOL CDocument::DoFileSave()
{
	const DWORD attributes = ::GetFileAttributes(m_strPathName);
	return DoSave((attributes & FILE_ATTRIBUTE_READONLY) ? nullptr : m_strPathName.GetString());
}

void CDocument::OnFileClose()
{
	if(SaveModified())
		OnCloseDocument();
}

/////////////////////////////////////////////////////////////////////////////
// Document templates

CDocTemplate::CDocTemplate(UINT resourceID, CRuntimeClass *docClass, CRuntimeClass *frameClass, CRuntimeClass *viewClass)
	: m_nIDResource(resourceID), m_pDocClass(docClass), m_pFrameClass(frameClass), m_pViewClass(viewClass)
{
}

void CDocTemplate::LoadTemplate()
{
	if(m_strDocStrings.IsEmpty())
		m_strDocStrings.LoadString(m_nIDResource);
	m_hMenuShared = ::LoadMenu(AfxGetResourceHandle(), MAKEINTRESOURCE(m_nIDResource));
	m_hAccelTable = ::LoadAccelerators(AfxGetResourceHandle(), MAKEINTRESOURCE(m_nIDResource));
}

BOOL CDocTemplate::GetDocString(CString &text, DocStringIndex index) const { return AfxExtractSubString(text, m_strDocStrings, static_cast<int>(index)); }

void CDocTemplate::AddDocument(CDocument *doc)
{
	doc->m_pDocTemplate = this;
	m_docList.push_back(doc);
}

void CDocTemplate::RemoveDocument(CDocument *doc)
{
	doc->m_pDocTemplate = nullptr;
	m_docList.erase(std::remove(m_docList.begin(), m_docList.end(), doc), m_docList.end());
}

CDocument *CDocTemplate::GetNextDoc(POSITION &pos) const
{
	const size_t index = reinterpret_cast<size_t>(pos) - 1;
	pos = (index + 1 < m_docList.size()) ? reinterpret_cast<POSITION>(index + 2) : nullptr;
	return index < m_docList.size() ? m_docList[index] : nullptr;
}

CDocTemplate::Confidence CDocTemplate::MatchDocType(LPCTSTR pathName, CDocument *&match)
{
	match = nullptr;
	const CString full = FullPath(pathName);
	for(CDocument *doc : m_docList)
	{
		if(!doc->GetPathName().IsEmpty() && !doc->GetPathName().CompareNoCase(full))
		{
			match = doc;
			return yesAlreadyOpen;
		}
	}
	CString extension;
	if(GetDocString(extension, filterExt) && !extension.IsEmpty() && !extension.CompareNoCase(::PathFindExtension(pathName)))
		return yesAttemptNative;
	return yesAttemptForeign;
}

CDocument *CDocTemplate::CreateNewDocument()
{
	CDocument *doc = static_cast<CDocument *>(m_pDocClass->CreateObject());
	if(doc != nullptr)
		AddDocument(doc);
	return doc;
}

CFrameWnd *CDocTemplate::CreateNewFrame(CDocument *doc, CFrameWnd *other)
{
	CCreateContext context;
	context.m_pCurrentFrame = other;
	context.m_pCurrentDoc = doc;
	context.m_pNewViewClass = m_pViewClass;
	context.m_pNewDocTemplate = this;
	CFrameWnd *frame = static_cast<CFrameWnd *>(m_pFrameClass->CreateObject());
	if(frame == nullptr || !frame->LoadFrame(m_nIDResource, WS_OVERLAPPEDWINDOW | FWS_ADDTOTITLE, nullptr, &context))
		return nullptr;  // рамка удалила себя сама в PostNcDestroy
	return frame;
}

void CDocTemplate::InitialUpdateFrame(CFrameWnd *frame, CDocument *doc, BOOL makeVisible) { frame->InitialUpdateFrame(doc, makeVisible); }

BOOL CDocTemplate::SaveAllModified()
{
	for(POSITION pos = GetFirstDocPosition(); pos != nullptr;)
	{
		if(!GetNextDoc(pos)->SaveModified())
			return FALSE;
	}
	return TRUE;
}

void CDocTemplate::CloseAllDocuments(BOOL)
{
	const std::vector<CDocument *> docs = m_docList;
	for(CDocument *doc : docs)
	{
		if(std::find(m_docList.begin(), m_docList.end(), doc) != m_docList.end())
			doc->OnCloseDocument();
	}
}

void CDocTemplate::OnIdle()
{
	const std::vector<CDocument *> docs = m_docList;
	for(CDocument *doc : docs)
		doc->OnIdle();
}

CDocument *CMultiDocTemplate::OpenDocumentFile(LPCTSTR pathName, BOOL addToMRU, BOOL makeVisible)
{
	CDocument *doc = CreateNewDocument();
	if(doc == nullptr)
	{
		AfxMessageBox(AFX_IDP_FAILED_TO_CREATE_DOC);
		return nullptr;
	}
	const BOOL autoDelete = std::exchange(doc->m_bAutoDelete, FALSE);
	CFrameWnd *frame = CreateNewFrame(doc, nullptr);
	doc->m_bAutoDelete = autoDelete;
	if(frame == nullptr)
	{
		AfxMessageBox(AFX_IDP_FAILED_TO_CREATE_DOC);
		delete doc;
		return nullptr;
	}
	if(pathName == nullptr)
	{
		SetDefaultTitle(doc);
		if(!doc->OnNewDocument())
		{
			frame->DestroyWindow();
			return nullptr;
		}
		m_nUntitledCount++;
	} else
	{
		CWaitCursor wait;
		if(!doc->OnOpenDocument(pathName))
		{
			frame->DestroyWindow();
			return nullptr;
		}
		doc->SetPathName(pathName, addToMRU);
	}
	InitialUpdateFrame(frame, doc, makeVisible);
	return doc;
}

void CMultiDocTemplate::SetDefaultTitle(CDocument *doc)
{
	CString name;
	if(GetDocString(name, docName) && !name.IsEmpty())
	{
		CString number;
		number.Format(_T("%u"), m_nUntitledCount + 1);
		name += number;
	} else
	{
		name.LoadString(AFX_IDS_UNTITLED);
	}
	doc->SetTitle(name);
}

CDocManager::~CDocManager()
{
	for(CDocTemplate *docTemplate : m_templates)
		delete docTemplate;
}

CDocTemplate *CDocManager::GetNextDocTemplate(POSITION &pos) const
{
	const size_t index = reinterpret_cast<size_t>(pos) - 1;
	pos = (index + 1 < m_templates.size()) ? reinterpret_cast<POSITION>(index + 2) : nullptr;
	return m_templates[index];
}

BOOL CDocManager::SaveAllModified()
{
	for(CDocTemplate *docTemplate : m_templates)
	{
		if(!docTemplate->SaveAllModified())
			return FALSE;
	}
	return TRUE;
}

void CDocManager::CloseAllDocuments(BOOL endSession)
{
	for(CDocTemplate *docTemplate : m_templates)
		docTemplate->CloseAllDocuments(endSession);
}

int CDocManager::GetOpenDocumentCount()
{
	int count = 0;
	for(CDocTemplate *docTemplate : m_templates)
	{
		for(POSITION pos = docTemplate->GetFirstDocPosition(); pos != nullptr;)
		{
			docTemplate->GetNextDoc(pos);
			count++;
		}
	}
	return count;
}

CDocument *CDocManager::OpenDocumentFile(LPCTSTR fileName, BOOL addToMRU)
{
	CString path = fileName;
	path.Trim(_T('"'));
	path = FullPath(path);
	CDocTemplate *best = nullptr;
	CDocument *open = nullptr;
	int bestMatch = CDocTemplate::noAttempt;
	for(CDocTemplate *docTemplate : m_templates)
	{
		CDocument *match = nullptr;
		const int confidence = docTemplate->MatchDocType(path, match);
		if(confidence > bestMatch)
		{
			bestMatch = confidence;
			best = docTemplate;
			open = match;
		}
		if(confidence == CDocTemplate::yesAlreadyOpen)
			break;
	}
	if(open != nullptr)
	{
		if(POSITION pos = open->GetFirstViewPosition(); pos != nullptr)
		{
			CFrameWnd *frame = open->GetNextView(pos)->GetParentFrame();
			if(frame != nullptr)
				frame->ActivateFrame();
			CFrameWnd *mainFrame = static_cast<CFrameWnd *>(AfxGetApp()->m_pMainWnd);
			if(frame != mainFrame)
				mainFrame->ActivateFrame();
		}
		return open;
	}
	if(best == nullptr)
	{
		AfxMessageBox(AFX_IDP_FAILED_TO_OPEN_DOC);
		return nullptr;
	}
	return best->OpenDocumentFile(path, addToMRU, TRUE);
}

void CDocManager::OnFileNew()
{
	if(!m_templates.empty())
		m_templates.front()->OpenDocumentFile(nullptr, TRUE, TRUE);
}

BOOL CDocManager::OnDDECommand(LPTSTR) { return FALSE; }
