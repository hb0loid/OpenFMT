/*
 * dialog.cpp
 * ----------
 * Purpose: Dialogs and data exchange of the MFC replacement.
 * Authors: OpenFMT
 */

#include "stdafx.h"
#include "state.h"

using shell::State;

IMPLEMENT_DYNAMIC(CDialog, CWnd)

BEGIN_MESSAGE_MAP(CDialog, CWnd)
	ON_COMMAND(IDOK, &CDialog::OnOK)
	ON_COMMAND(IDCANCEL, &CDialog::OnCancel)
	ON_MESSAGE(WM_INITDIALOG, &CDialog::HandleInitDialog)
	ON_MESSAGE(WM_SETFONT, &CDialog::HandleSetFont)
END_MESSAGE_MAP()

namespace
{

const DLGTEMPLATE *LoadTemplate(LPCTSTR name)
{
	HINSTANCE instance = AfxGetResourceHandle();
	HRSRC resource = ::FindResource(instance, name, RT_DIALOG);
	return resource ? static_cast<const DLGTEMPLATE *>(::LockResource(::LoadResource(instance, resource))) : nullptr;
}

struct TemplateHead
{
	DWORD style;
	short x, y;
};

TemplateHead ReadHead(const DLGTEMPLATE *source)
{
	#pragma pack(push, 1)
	struct Extended
	{
		WORD version, signature;
		DWORD help, exStyle, style;
		WORD items;
		short x, y, cx, cy;
	};
	#pragma pack(pop)
	const auto *extended = reinterpret_cast<const Extended *>(source);
	if(extended->version == 1 && extended->signature == 0xFFFF)
		return {extended->style, extended->x, extended->y};
	return {source->style, source->x, source->y};
}

INT_PTR CALLBACK DialogProc(HWND wnd, UINT message, WPARAM, LPARAM)
{
	if(message != WM_INITDIALOG)
		return FALSE;
	CDialog *dialog = dynamic_cast<CDialog *>(CWnd::FromHandlePermanent(wnd));
	return dialog ? dialog->OnInitDialog() : TRUE;
}

}  // namespace

bool shell::CreateDialogWindow(CWnd *wnd, LPCTSTR templateName, CWnd *parent)
{
	const DLGTEMPLATE *source = LoadTemplate(templateName);
	if(source == nullptr)
		return false;
	HookCreate(wnd);
	const HWND created = ::CreateDialogIndirect(AfxGetInstanceHandle(), source, parent->GetSafeHwnd(), DialogProc);
	if(!UnhookCreate())
		ShellWndAccess::NcDestroy(wnd);
	return created != nullptr;
}

CDialog::CDialog(LPCTSTR templateName, CWnd *parent) : m_lpszTemplateName(templateName), m_pParentWnd(parent)
{
	if(IS_INTRESOURCE(templateName))
		m_nIDHelp = LOWORD(reinterpret_cast<UINT_PTR>(templateName));
}

CDialog::CDialog(UINT templateID, CWnd *parent) : CDialog(MAKEINTRESOURCE(templateID), parent) {}

CDialog::~CDialog()
{
	if(m_hWnd != nullptr)
		DestroyWindow();
}

bool CDialog::ShellAutoCenter() const
{
	const DLGTEMPLATE *source = m_indirect ? m_indirect : (m_lpszTemplateName ? LoadTemplate(m_lpszTemplateName) : nullptr);
	if(source == nullptr)
		return true;
	const TemplateHead head = ReadHead(source);
	return !(head.style & (DS_ABSALIGN | DS_CENTER | DS_CENTERMOUSE)) && head.x == 0 && head.y == 0;
}

BOOL CDialog::Create(LPCTSTR templateName, CWnd *parent)
{
	m_lpszTemplateName = templateName;
	if(IS_INTRESOURCE(templateName) && m_nIDHelp == 0)
		m_nIDHelp = LOWORD(reinterpret_cast<UINT_PTR>(templateName));
	const DLGTEMPLATE *source = LoadTemplate(templateName);
	return source ? CreateIndirect(source, parent) : FALSE;
}

BOOL CDialog::CreateIndirect(LPCDLGTEMPLATE dialogTemplate, CWnd *parent, void *)
{
	if(parent == nullptr)
		parent = AfxGetMainWnd();
	return ShellCreate(dialogTemplate, parent->GetSafeHwnd());
}

BOOL CDialog::ShellCreate(LPCDLGTEMPLATE dialogTemplate, HWND parent)
{
	m_nModalResult = -1;
	m_nFlags |= WF_CONTINUEMODAL;
	shell::HookCreate(this);
	const HWND wnd = ::CreateDialogIndirect(AfxGetInstanceHandle(), dialogTemplate, parent, DialogProc);
	if(!shell::UnhookCreate())
		PostNcDestroy();
	return wnd != nullptr;
}

INT_PTR CDialog::DoModal()
{
	const DLGTEMPLATE *source = m_indirect ? m_indirect : LoadTemplate(m_lpszTemplateName);
	if(source == nullptr)
		return -1;

	HWND disabledTop = nullptr;
	const HWND parent = shell::SafeOwner(m_pParentWnd->GetSafeHwnd(), &disabledTop);
	bool parentDisabled = false, mainDisabled = false;
	CWnd *mainWnd = nullptr;
	if(parent != nullptr && parent != ::GetDesktopWindow() && ::IsWindowEnabled(parent))
	{
		::EnableWindow(parent, FALSE);
		parentDisabled = true;
		mainWnd = AfxGetMainWnd();
		if(mainWnd != nullptr && mainWnd->IsFrameWnd() && mainWnd->IsWindowEnabled())
		{
			mainWnd->EnableWindow(FALSE);
			mainDisabled = true;
		}
	}

	try
	{
		if(ShellCreate(source, parent))
		{
			if(m_nFlags & WF_CONTINUEMODAL)
				RunModalLoop(0x04 /* показать окно при первом простое */);
			if(m_hWnd != nullptr)
				SetWindowPos(nullptr, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER);
		}
	} catch(CException *e)
	{
		e->Delete();
		m_nModalResult = -1;
	}

	if(mainDisabled)
		mainWnd->EnableWindow(TRUE);
	if(parentDisabled)
		::EnableWindow(parent, TRUE);
	if(parent != nullptr && ::GetActiveWindow() == m_hWnd)
		::SetActiveWindow(parent);
	DestroyWindow();
	if(disabledTop != nullptr)
		::EnableWindow(disabledTop, TRUE);
	return m_nModalResult;
}

void CDialog::EndDialog(int result)
{
	if(m_nFlags & (WF_MODALLOOP | WF_CONTINUEMODAL))
		EndModalLoop(result);
	::EndDialog(m_hWnd, result);
}

LRESULT CDialog::HandleInitDialog(WPARAM, LPARAM)
{
	return Default();  // внутри — процедура диалога, она вызывает OnInitDialog
}

LRESULT CDialog::HandleSetFont(WPARAM wParam, LPARAM)
{
	OnSetFont(CFont::FromHandle(reinterpret_cast<HFONT>(wParam)));
	return Default();
}

BOOL CDialog::OnInitDialog()
{
	if(m_lpszTemplateName != nullptr)
	{
		ExecuteDlgInit(m_lpszTemplateName);
		LoadDynamicLayoutResource(m_lpszTemplateName);
	}
	if(!UpdateData(FALSE))
	{
		EndDialog(-1);
		return FALSE;
	}
	return TRUE;
}

void CDialog::OnOK()
{
	if(!UpdateData(TRUE))
		return;
	EndDialog(IDOK);
}

void CDialog::OnCancel() { EndDialog(IDCANCEL); }

BOOL CDialog::PreTranslateMessage(MSG *msg)
{
	if(CWnd::PreTranslateMessage(msg))
		return TRUE;
	// Escape в многострочном поле закрывает диалог, если Cancel в нём не запрещён
	if(msg->message == WM_KEYDOWN && (msg->wParam == VK_ESCAPE || msg->wParam == VK_CANCEL) && (::GetWindowLongPtr(msg->hwnd, GWL_STYLE) & ES_MULTILINE) && shell::IsClass(msg->hwnd, _T("Edit")))
	{
		HWND cancel = ::GetDlgItem(m_hWnd, IDCANCEL);
		if(cancel == nullptr || ::IsWindowEnabled(cancel))
		{
			SendMessage(WM_COMMAND, IDCANCEL);
			return TRUE;
		}
	}
	return PreTranslateInput(msg);
}

BOOL CDialog::OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo)
{
	if(CWnd::OnCmdMsg(nID, nCode, pExtra, pHandlerInfo))
		return TRUE;
	if((nCode != CN_COMMAND && nCode != static_cast<int>(CN_UPDATE_COMMAND_UI)) || !(nID & 0x8000) || nID >= 0xF000)
		return FALSE;
	if(CWnd *owner = GetParent(); owner != nullptr && owner->OnCmdMsg(nID, nCode, pExtra, pHandlerInfo))
		return TRUE;
	CWinThread *thread = AfxGetThread();
	return thread != nullptr && thread->OnCmdMsg(nID, nCode, pExtra, pHandlerInfo);
}

// Строки списков, записанные прямо в ресурсах диалога (RT_DLGINIT)
BOOL CWnd::ExecuteDlgInit(LPCTSTR templateName)
{
	HINSTANCE instance = AfxGetResourceHandle();
	HRSRC resource = ::FindResource(instance, templateName, RT_DLGINIT);
	if(resource == nullptr)
		return TRUE;
	const BYTE *data = static_cast<const BYTE *>(::LockResource(::LoadResource(instance, resource)));
	const BYTE *end = data + ::SizeofResource(instance, resource);
	#pragma pack(push, 1)
	struct Entry
	{
		WORD id, message;
		DWORD length;
	};
	#pragma pack(pop)
	while(data != nullptr && data + sizeof(Entry) <= end)
	{
		const auto *entry = reinterpret_cast<const Entry *>(data);
		if(entry->id == 0)
			break;
		const char *text = reinterpret_cast<const char *>(entry + 1);
		if(entry->message == 0x0403 || entry->message == 0x0401)  // CB_ADDSTRING и LB_ADDSTRING шестнадцатиразрядной Windows
			SendDlgItemMessage(entry->id, entry->message == 0x0403 ? CB_ADDSTRING : LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(static_cast<LPCWSTR>(CA2W(text, 1252))));
		data += sizeof(Entry) + entry->length;
	}
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Data exchange

HWND CDataExchange::PrepareCtrl(int id)
{
	HWND ctrl = ::GetDlgItem(m_pDlgWnd->m_hWnd, id);
	if(ctrl == nullptr)
		AfxThrowNotSupportedException();
	m_idLastControl = 0;
	return ctrl;
}

void CDataExchange::Fail()
{
	if(m_bSaveAndValidate && m_idLastControl != 0)
	{
		// Вернуться к полю, в котором ошибка
		HWND ctrl = ::GetDlgItem(m_pDlgWnd->m_hWnd, m_idLastControl);
		::SetFocus(ctrl);
		::SendMessage(ctrl, EM_SETSEL, 0, -1);
	}
	AfxThrowUserException();
}

void AFXAPI DDX_Control(CDataExchange *dx, int id, CWnd &control)
{
	if(control.m_hWnd != nullptr)
		return;
	if(!control.SubclassWindow(dx->PrepareCtrl(id)))
		AfxThrowNotSupportedException();
}

void AFXAPI DDX_Text(CDataExchange *dx, int id, CString &value)
{
	HWND ctrl = dx->PrepareEditCtrl(id);
	if(dx->m_bSaveAndValidate)
		CWnd::FromHandle(ctrl)->GetWindowText(value);
	else
		AfxSetWindowText(ctrl, value);
}

namespace
{

template <class T>
void ExchangeNumber(CDataExchange *dx, int id, T &value, UINT errorID)
{
	HWND ctrl = dx->PrepareEditCtrl(id);
	TCHAR text[32] = {};
	if(!dx->m_bSaveAndValidate)
	{
		_stprintf_s(text, std::is_signed_v<T> ? _T("%d") : _T("%u"), value);
		AfxSetWindowText(ctrl, text);
		return;
	}
	::GetWindowText(ctrl, text, static_cast<int>(std::size(text)));
	const TCHAR *start = text;
	while(*start == _T(' ') || *start == _T('\t'))
		start++;
	TCHAR *end = nullptr;
	const long long number = _tcstoll(start, &end, 10);
	while(end != nullptr && (*end == _T(' ') || *end == _T('\t')))
		end++;
	if(end == start || *end != 0 || number < static_cast<long long>(std::numeric_limits<T>::min()) || number > static_cast<long long>(std::numeric_limits<T>::max()))
	{
		AfxMessageBox(errorID);
		dx->Fail();
	}
	value = static_cast<T>(number);
}

}  // namespace

void AFXAPI DDX_Text(CDataExchange *dx, int id, int &value) { ExchangeNumber(dx, id, value, AFX_IDP_PARSE_INT); }
void AFXAPI DDX_Text(CDataExchange *dx, int id, UINT &value) { ExchangeNumber(dx, id, value, AFX_IDP_PARSE_UINT); }

void AFXAPI DDX_Check(CDataExchange *dx, int id, int &value)
{
	HWND ctrl = dx->PrepareCtrl(id);
	if(dx->m_bSaveAndValidate)
		value = static_cast<int>(::SendMessage(ctrl, BM_GETCHECK, 0, 0));
	else
		::SendMessage(ctrl, BM_SETCHECK, (value < 0 || value > 2) ? 0 : value, 0);
}

void AFXAPI DDX_Radio(CDataExchange *dx, int id, int &value)
{
	HWND ctrl = dx->PrepareCtrl(id);
	if(dx->m_bSaveAndValidate)
		value = -1;
	int button = 0;
	// Группа — от первой кнопки до следующего элемента с WS_GROUP
	do
	{
		if(::SendMessage(ctrl, WM_GETDLGCODE, 0, 0) & DLGC_RADIOBUTTON)
		{
			if(!dx->m_bSaveAndValidate)
				::SendMessage(ctrl, BM_SETCHECK, button == value, 0);
			else if(::SendMessage(ctrl, BM_GETCHECK, 0, 0))
				value = button;
			button++;
		}
		ctrl = ::GetWindow(ctrl, GW_HWNDNEXT);
	} while(ctrl != nullptr && !(::GetWindowLongPtr(ctrl, GWL_STYLE) & WS_GROUP));
}

void AFXAPI DDX_CBIndex(CDataExchange *dx, int id, int &index)
{
	HWND ctrl = dx->PrepareCtrl(id);
	if(dx->m_bSaveAndValidate)
		index = static_cast<int>(::SendMessage(ctrl, CB_GETCURSEL, 0, 0));
	else
		::SendMessage(ctrl, CB_SETCURSEL, index, 0);
}
