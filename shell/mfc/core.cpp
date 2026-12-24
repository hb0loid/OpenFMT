/*
 * core.cpp
 * --------
 * Purpose: Runtime classes, exceptions, command line, message map search and command updates.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"

namespace shell
{

ThreadState &State()
{
	thread_local ThreadState *state = new ThreadState;
	return *state;
}

}  // namespace shell

using shell::State;

/////////////////////////////////////////////////////////////////////////////
// Runtime classes

const CRuntimeClass CObject::classCObject = {"CObject", sizeof(CObject), 0xFFFF, nullptr, nullptr};

IMPLEMENT_DYNAMIC(CException, CObject)
IMPLEMENT_DYNAMIC(CSimpleException, CException)
IMPLEMENT_DYNAMIC(CMemoryException, CSimpleException)
IMPLEMENT_DYNAMIC(CNotSupportedException, CSimpleException)
IMPLEMENT_DYNAMIC(CResourceException, CSimpleException)
IMPLEMENT_DYNAMIC(CUserException, CSimpleException)
IMPLEMENT_DYNAMIC(CCmdTarget, CObject)

/////////////////////////////////////////////////////////////////////////////
// Exceptions

BOOL CException::GetErrorMessage(LPTSTR text, UINT maxLength, UINT *helpContext) const
{
	if(helpContext)
		*helpContext = 0;
	if(text && maxLength)
		text[0] = 0;
	return FALSE;
}

int CException::ReportError(UINT type, UINT messageID)
{
	TCHAR text[512];
	if(GetErrorMessage(text, static_cast<UINT>(std::size(text))))
		return AfxMessageBox(text, type);
	return AfxMessageBox(messageID ? messageID : AFX_IDP_NO_ERROR_AVAILABLE, type);
}

BOOL CMemoryException::GetErrorMessage(LPTSTR text, UINT maxLength, UINT *helpContext) const
{
	if(helpContext)
		*helpContext = 0;
	if(!text || !maxLength)
		return FALSE;
	lstrcpyn(text, _T("Out of memory."), static_cast<int>(maxLength));
	return TRUE;
}

[[noreturn]] void AFXAPI AfxThrowMemoryException() { throw new CMemoryException; }
[[noreturn]] void AFXAPI AfxThrowNotSupportedException() { throw new CNotSupportedException; }
[[noreturn]] void AFXAPI AfxThrowResourceException() { throw new CResourceException; }
[[noreturn]] void AFXAPI AfxThrowUserException() { throw new CUserException; }

/////////////////////////////////////////////////////////////////////////////
// Command line

void CCommandLineInfo::ParseParam(const TCHAR *param, BOOL isFlag, BOOL isLast)
{
	if(isFlag)
		ParseParamFlag(param);
	else
		ParseParamNotFlag(param);
	ParseLast(isLast);
}

void CCommandLineInfo::ParseParamFlag(LPCTSTR param)
{
	if(!lstrcmpi(param, _T("dde")))
		m_nShellCommand = FileDDE;
	else if(!lstrcmpi(param, _T("Embedding")))
		m_bRunEmbedded = TRUE, m_bShowSplash = FALSE;
	else if(!lstrcmpi(param, _T("Automation")))
		m_bRunAutomated = TRUE, m_bShowSplash = FALSE;
	else if(static constexpr TCHAR restart[] = _T("RestartByRestartManager"); !_tcsnicmp(param, restart, std::size(restart) - 1))
	{
		m_nShellCommand = RestartByRestartManager;
		if(const TCHAR *identifier = _tcschr(param, _T(':')))
			m_strRestartIdentifier = identifier + 1;
	}
}

void CCommandLineInfo::ParseParamNotFlag(LPCTSTR param)
{
	if(m_strFileName.IsEmpty())
		m_strFileName = param;
}

void CCommandLineInfo::ParseLast(BOOL isLast)
{
	if(!isLast)
		return;
	if(m_nShellCommand == FileNew && !m_strFileName.IsEmpty())
		m_nShellCommand = FileOpen;
	m_bShowSplash = !m_bRunEmbedded && !m_bRunAutomated;
}

/////////////////////////////////////////////////////////////////////////////
// Message maps

const AFX_MSGMAP *PASCAL CCmdTarget::GetThisMessageMap()
{
	static const AFX_MSGMAP_ENTRY entries[] = {{0, 0, 0, 0, nullptr, nullptr}};
	static const AFX_MSGMAP map = {nullptr, entries};
	return &map;
}

const AFX_MSGMAP *CCmdTarget::GetMessageMap() const { return GetThisMessageMap(); }

const AFX_MSGMAP_ENTRY *AfxFindMessageEntry(const AFX_MSGMAP_ENTRY *entries, UINT message, UINT code, UINT id)
{
	for(const AFX_MSGMAP_ENTRY *e = entries; e->dispatch != nullptr; e++)
	{
		if(e->nMessage == message && e->nCode == code && id >= e->nID && id <= e->nLastID)
			return e;
	}
	return nullptr;
}

BOOL CCmdTarget::OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo)
{
	// Старшее слово кода — само сообщение (WM_NOTIFY, отражённое сообщение), ноль — WM_COMMAND.
	UINT message = WM_COMMAND, code = CN_UPDATE_COMMAND_UI;
	if(nCode != static_cast<int>(CN_UPDATE_COMMAND_UI))
	{
		if(HIWORD(nCode) != 0)
			message = HIWORD(nCode);
		code = LOWORD(nCode);
	}
	for(const AFX_MSGMAP *map = GetMessageMap(); map != nullptr; map = map->pfnGetBaseMap ? (*map->pfnGetBaseMap)() : nullptr)
	{
		const AFX_MSGMAP_ENTRY *entry = AfxFindMessageEntry(map->lpEntries, message, code, nID);
		if(entry == nullptr)
			continue;
		if(pHandlerInfo != nullptr)
		{
			pHandlerInfo->pTarget = this;
			pHandlerInfo->pmf = entry->pfn;
			return TRUE;
		}
		AFX_MSGARGS args;
		args.target = this;
		args.id = nID;
		args.code = code;
		args.extra = pExtra;
		return entry->dispatch(entry->pfn, args);
	}
	return FALSE;
}

void CCmdTarget::BeginWaitCursor() { AfxGetApp()->DoWaitCursor(1); }
void CCmdTarget::EndWaitCursor() { AfxGetApp()->DoWaitCursor(-1); }
void CCmdTarget::RestoreWaitCursor() { AfxGetApp()->DoWaitCursor(0); }

CWaitCursor::CWaitCursor() { AfxGetApp()->DoWaitCursor(1); }
CWaitCursor::~CWaitCursor() { AfxGetApp()->DoWaitCursor(-1); }
void CWaitCursor::Restore() { AfxGetApp()->DoWaitCursor(0); }

/////////////////////////////////////////////////////////////////////////////
// CCmdUI

void CCmdUI::Enable(BOOL on)
{
	if(m_pMenu != nullptr)
	{
		if(m_pSubMenu != nullptr)
			return;  // вложенное меню целиком не гасим
		m_pMenu->EnableMenuItem(m_nIndex, MF_BYPOSITION | (on ? MF_ENABLED : (MF_DISABLED | MF_GRAYED)));
	} else if(m_pOther != nullptr)
	{
		// Гасимый элемент сначала отдаёт фокус соседу
		if(!on && ::GetFocus() == m_pOther->m_hWnd)
			::SendMessage(::GetParent(m_pOther->m_hWnd), WM_NEXTDLGCTL, 0, FALSE);
		m_pOther->EnableWindow(on);
	}
	m_bEnableChanged = TRUE;
}

void CCmdUI::SetCheck(int check)
{
	if(m_pMenu != nullptr)
	{
		if(m_pSubMenu == nullptr)
			m_pMenu->CheckMenuItem(m_nIndex, MF_BYPOSITION | (check ? MF_CHECKED : MF_UNCHECKED));
	} else if(m_pOther != nullptr && (m_pOther->SendMessage(WM_GETDLGCODE) & DLGC_BUTTON))
	{
		m_pOther->SendMessage(BM_SETCHECK, check);
	}
}

void CCmdUI::SetRadio(BOOL on)
{
	SetCheck(on);
	if(on && m_pMenu != nullptr && m_pSubMenu == nullptr)
		m_pMenu->CheckMenuRadioItem(m_nIndex, m_nIndex, m_nIndex, MF_BYPOSITION);
}

void CCmdUI::SetText(LPCTSTR text)
{
	if(m_pMenu != nullptr)
	{
		if(m_pSubMenu != nullptr)
			return;
		const UINT state = m_pMenu->GetMenuState(m_nIndex, MF_BYPOSITION) & ~(MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR);
		m_pMenu->ModifyMenu(m_nIndex, MF_BYPOSITION | MF_STRING | state, m_nID, text);
	} else if(m_pOther != nullptr)
	{
		AfxSetWindowText(m_pOther->m_hWnd, text);
	}
}

BOOL CCmdUI::DoUpdate(CCmdTarget *target, BOOL disableIfNoHandler)
{
	if(m_nID == 0 || LOWORD(m_nID) == 0xFFFF)
		return TRUE;
	m_bEnableChanged = FALSE;
	const BOOL handled = target->OnCmdMsg(m_nID, static_cast<int>(CN_UPDATE_COMMAND_UI), this, nullptr);
	if(disableIfNoHandler && !m_bEnableChanged)
	{
		// Никто не сказал, доступна ли команда: доступна, если есть кому её выполнить
		AFX_CMDHANDLERINFO info{};
		Enable(target->OnCmdMsg(m_nID, CN_COMMAND, this, &info));
	}
	return handled;
}
