/*
 * base.h
 * ------
 * Purpose: Object model, message maps and collections of the MFC replacement.
 * Notes  : Same names as in MFC, so the sources of the tracker compile unchanged. Written from scratch.
 * Authors: OpenFMT
 */

#pragma once

#define OPENFMT_SHELL 1

#ifndef STRICT
#define STRICT 1
#endif
#ifndef _MFC_VER
#define _MFC_VER 0x0E00
#endif

#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include <intsafe.h>
#undef GetNextWindow
#undef SubclassWindow
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <ole2.h>
#include <oleacc.h>
#include <tchar.h>
#include <htmlhelp.h>
#include <atlstr.h>
#include <atltypes.h>
#include <atltime.h>

#include <cassert>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef OPENFMT_QT
#include "../qt/Win32Remap.h"
#endif

#define AFXAPI __stdcall
#define AFX_CDECL __cdecl
#define AFXAPI_DATA
#define AFX_INLINE inline
#define AFX_MSG_CALL
#define AFX_NOVTABLE
#define afx_msg
#ifndef PASCAL
#define PASCAL __stdcall
#endif

#ifdef MPT_BUILD_DEBUG
#define ASSERT(f) assert(f)
#define VERIFY(f) assert(f)
#else
#define ASSERT(f) ((void)0)
#define VERIFY(f) ((void)(f))
#endif
#define ASSERT_VALID(p) ((void)0)
#define ENSURE(f) ((void)(f))
#define TRACE(...) ((void)0)
#define TRACE0(...) ((void)0)
#define TRACE1(...) ((void)0)
#define TRACE2(...) ((void)0)
#define THIS_FILE __FILE__
#define DEBUG_NEW new

typedef DWORD DROPEFFECT;

struct __POSITION {};
typedef __POSITION *POSITION;

class CObject;
class CArchive;
class CDumpContext { };
class __single_inheritance CCmdTarget;
class CCmdUI;
class __single_inheritance CWnd;
class CDC;
class CGdiObject;
class CPen;
class CBrush;
class CFont;
class CBitmap;
class CRgn;
class CMenu;
class CDataExchange;
class CDialog;
class CButton;
class CEdit;
class CScrollBar;
class CFrameWnd;
class CMDIFrameWnd;
class CMDIChildWnd;
class CControlBar;
class CView;
class CDocument;
class CDocTemplate;
class CDocManager;
class CWinThread;
class CWinApp;
class CPrintInfo;
struct CCreateContext;

/////////////////////////////////////////////////////////////////////////////
// CObject

struct CRuntimeClass
{
	LPCSTR m_lpszClassName;
	int m_nObjectSize;
	UINT m_wSchema;
	CObject *(PASCAL *m_pfnCreateObject)();
	const CRuntimeClass *m_pBaseClass;

	CObject *CreateObject() const { return m_pfnCreateObject ? m_pfnCreateObject() : nullptr; }
	BOOL IsDerivedFrom(const CRuntimeClass *base) const
	{
		for(const CRuntimeClass *c = this; c != nullptr; c = c->m_pBaseClass)
			if(c == base)
				return TRUE;
		return FALSE;
	}
};

class CObject
{
public:
	virtual CRuntimeClass *GetRuntimeClass() const { return const_cast<CRuntimeClass *>(&classCObject); }
	virtual ~CObject() = default;
	BOOL IsKindOf(const CRuntimeClass *cls) const { return GetRuntimeClass()->IsDerivedFrom(cls); }
	virtual void Serialize(CArchive &) {}
	virtual void AssertValid() const {}
	virtual void Dump(CDumpContext &) const {}
	static const CRuntimeClass classCObject;

protected:
	CObject() = default;
	CObject(const CObject &) = delete;
	CObject &operator=(const CObject &) = delete;
};

#define RUNTIME_CLASS(class_name) (const_cast<CRuntimeClass *>(&class_name::class##class_name))

#define DECLARE_DYNAMIC(class_name) \
public: \
	static const CRuntimeClass class##class_name; \
	virtual CRuntimeClass *GetRuntimeClass() const;
#define DECLARE_DYNCREATE(class_name) \
	DECLARE_DYNAMIC(class_name) \
	static CObject *PASCAL CreateObject();
#define DECLARE_SERIAL(class_name) DECLARE_DYNCREATE(class_name)

#define IMPLEMENT_RUNTIMECLASS(class_name, base_class_name, schema, create) \
	const CRuntimeClass class_name::class##class_name = {#class_name, sizeof(class class_name), schema, create, &base_class_name::class##base_class_name}; \
	CRuntimeClass *class_name::GetRuntimeClass() const { return RUNTIME_CLASS(class_name); }
#define IMPLEMENT_DYNAMIC(class_name, base_class_name) IMPLEMENT_RUNTIMECLASS(class_name, base_class_name, 0xFFFF, nullptr)
#define IMPLEMENT_DYNCREATE(class_name, base_class_name) \
	CObject *PASCAL class_name::CreateObject() { return new class_name; } \
	IMPLEMENT_RUNTIMECLASS(class_name, base_class_name, 0xFFFF, class_name::CreateObject)
#define IMPLEMENT_SERIAL(class_name, base_class_name, schema) \
	CObject *PASCAL class_name::CreateObject() { return new class_name; } \
	IMPLEMENT_RUNTIMECLASS(class_name, base_class_name, schema, class_name::CreateObject)

/////////////////////////////////////////////////////////////////////////////
// Exceptions

class CException : public CObject
{
	DECLARE_DYNAMIC(CException)
public:
	CException() = default;
	explicit CException(BOOL autoDelete) : m_autoDelete(autoDelete != FALSE) {}
	void Delete() { if(m_autoDelete) delete this; }
	virtual BOOL GetErrorMessage(LPTSTR text, UINT maxLength, UINT *helpContext = nullptr) const;
	virtual int ReportError(UINT type = MB_OK, UINT messageID = 0);
protected:
	bool m_autoDelete = true;
};

class CSimpleException : public CException
{
	DECLARE_DYNAMIC(CSimpleException)
public:
	CSimpleException() = default;
	explicit CSimpleException(BOOL autoDelete) : CException(autoDelete) {}
};

class CMemoryException : public CSimpleException
{
	DECLARE_DYNAMIC(CMemoryException)
public:
	CMemoryException() = default;
	explicit CMemoryException(BOOL autoDelete) : CSimpleException(autoDelete) {}
	BOOL GetErrorMessage(LPTSTR text, UINT maxLength, UINT *helpContext = nullptr) const override;
};

class CNotSupportedException : public CSimpleException
{
	DECLARE_DYNAMIC(CNotSupportedException)
};

class CResourceException : public CSimpleException
{
	DECLARE_DYNAMIC(CResourceException)
};

class CUserException : public CSimpleException
{
	DECLARE_DYNAMIC(CUserException)
};

[[noreturn]] void AFXAPI AfxThrowMemoryException();
[[noreturn]] void AFXAPI AfxThrowNotSupportedException();
[[noreturn]] void AFXAPI AfxThrowResourceException();
[[noreturn]] void AFXAPI AfxThrowUserException();

/////////////////////////////////////////////////////////////////////////////
// Command line

class CCommandLineInfo : public CObject
{
public:
	CCommandLineInfo() = default;
	virtual void ParseParam(const TCHAR *param, BOOL isFlag, BOOL isLast);

	enum { FileNew, FileOpen, FilePrint, FilePrintTo, FileDDE, AppRegister, AppUnregister, RestartByRestartManager, FileNothing = -1 } m_nShellCommand = FileNew;
	BOOL m_bShowSplash = TRUE;
	BOOL m_bRunEmbedded = FALSE;
	BOOL m_bRunAutomated = FALSE;
	CString m_strFileName;
	CString m_strPrinterName;
	CString m_strDriverName;
	CString m_strPortName;
	CString m_strRestartIdentifier;

protected:
	void ParseParamFlag(LPCTSTR param);
	void ParseParamNotFlag(LPCTSTR param);
	void ParseLast(BOOL isLast);
};

/////////////////////////////////////////////////////////////////////////////
// Message maps

typedef void (CCmdTarget::*AFX_PMSG)();
typedef void (CWnd::*AFX_PMSGW)();

// Всё, что нужно обработчику: он сам берёт отсюда параметры в том виде, в каком объявлен.
struct AFX_MSGARGS
{
	CCmdTarget *target = nullptr;
	WPARAM wParam = 0;
	LPARAM lParam = 0;
	LRESULT result = 0;
	UINT id = 0;
	UINT code = 0;
	void *extra = nullptr;  // CCmdUI* или AFX_NOTIFY*
};

struct AFX_NOTIFY
{
	LRESULT *pResult;
	NMHDR *pNMHDR;
};

typedef BOOL (*AFX_DISPATCH)(AFX_PMSG handler, AFX_MSGARGS &args);

struct AFX_MSGMAP_ENTRY
{
	UINT nMessage;
	UINT nCode;
	UINT nID;
	UINT nLastID;
	AFX_DISPATCH dispatch;
	AFX_PMSG pfn;
};

struct AFX_MSGMAP
{
	const AFX_MSGMAP *(PASCAL *pfnGetBaseMap)();
	const AFX_MSGMAP_ENTRY *lpEntries;
};

struct AFX_CMDHANDLERINFO
{
	CCmdTarget *pTarget;
	AFX_PMSG pmf;
};

#define CN_COMMAND 0
#define CN_UPDATE_COMMAND_UI ((UINT)(-1))
#define WM_REFLECT_BASE 0xBC00

#define DECLARE_MESSAGE_MAP() \
protected: \
	static const AFX_MSGMAP *PASCAL GetThisMessageMap(); \
	virtual const AFX_MSGMAP *GetMessageMap() const;

#define BEGIN_MESSAGE_MAP(theClass, baseClass) \
	const AFX_MSGMAP *theClass::GetMessageMap() const { return GetThisMessageMap(); } \
	const AFX_MSGMAP *PASCAL theClass::GetThisMessageMap() \
	{ \
		typedef theClass ThisClass; \
		typedef baseClass TheBaseClass; \
		static const AFX_MSGMAP_ENTRY _messageEntries[] = \
		{

#define END_MESSAGE_MAP() \
			{0, 0, 0, 0, nullptr, nullptr} \
		}; \
		static const AFX_MSGMAP messageMap = {&TheBaseClass::GetThisMessageMap, &_messageEntries[0]}; \
		return &messageMap; \
	}

class CCmdTarget : public CObject
{
	DECLARE_DYNAMIC(CCmdTarget)
public:
	CCmdTarget() = default;
	virtual BOOL OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo);
	void BeginWaitCursor();
	void EndWaitCursor();
	void RestoreWaitCursor();

protected:
	friend class CWnd;
	static const AFX_MSGMAP *PASCAL GetThisMessageMap();
	virtual const AFX_MSGMAP *GetMessageMap() const;
};

const AFX_MSGMAP_ENTRY *AfxFindMessageEntry(const AFX_MSGMAP_ENTRY *entries, UINT message, UINT code, UINT id);

/////////////////////////////////////////////////////////////////////////////
// CCmdUI

class CCmdUI
{
public:
	virtual ~CCmdUI() = default;
	virtual void Enable(BOOL on = TRUE);
	virtual void SetCheck(int check = 1);
	virtual void SetRadio(BOOL on = TRUE);
	virtual void SetText(LPCTSTR text);
	void ContinueRouting() { m_bContinueRouting = TRUE; }
	BOOL DoUpdate(CCmdTarget *target, BOOL disableIfNoHandler);

	UINT m_nID = 0;
	UINT m_nIndex = 0;
	CMenu *m_pMenu = nullptr;
	CMenu *m_pSubMenu = nullptr;
	CMenu *m_pParentMenu = nullptr;
	CWnd *m_pOther = nullptr;
	BOOL m_bEnableChanged = FALSE;
	BOOL m_bContinueRouting = FALSE;
	UINT m_nIndexMax = 0;
};

/////////////////////////////////////////////////////////////////////////////
// Collections (the few that are used)

template <class T>
class CTypedPtrListLite
{
public:
	T *GetHead() const { return m_head; }
	T *m_head = nullptr;
};
