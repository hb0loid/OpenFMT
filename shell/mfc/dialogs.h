/*
 * dialogs.h
 * ---------
 * Purpose: Property sheets and common dialogs of the MFC replacement.
 * Authors: OpenFMT
 */

#pragma once

class CPropertySheet;

class CPropertyPage : public CDialog
{
	DECLARE_DYNAMIC(CPropertyPage)
public:
	PROPSHEETPAGE m_psp{};

	CPropertyPage();
	explicit CPropertyPage(UINT templateID, UINT captionID = 0, DWORD size = sizeof(PROPSHEETPAGE));
	~CPropertyPage() override;
	void CancelToClose() {}
	void SetModified(BOOL changed = TRUE);
	virtual BOOL OnSetActive();
	virtual BOOL OnKillActive() { return UpdateData(); }
	virtual void OnReset() { OnCancel(); }
	virtual BOOL OnApply() { OnOK(); return TRUE; }
	virtual BOOL OnQueryCancel() { return TRUE; }
	void OnOK() override {}
	void OnCancel() override {}
	void EndDialog(int result);
	BOOL PreTranslateMessage(MSG *msg) override;
	CPropertySheet *GetParentSheet() const;

protected:
	friend class CPropertySheet;
	CString m_strCaption;
	CPropertySheet *m_sheet = nullptr;
	bool m_modified = false;
	bool m_shown = false;
	bool m_creating = false;
	DECLARE_MESSAGE_MAP()
};

// Окно с вкладками и кнопками OK, Cancel, Apply. Своё, без PropertySheet из Windows.
class CPropertySheet : public CWnd
{
	DECLARE_DYNAMIC(CPropertySheet)
public:
	PROPSHEETHEADER m_psh{};

	CPropertySheet();
	explicit CPropertySheet(LPCTSTR caption, CWnd *parent = nullptr, UINT selectPage = 0);
	explicit CPropertySheet(UINT captionID, CWnd *parent = nullptr, UINT selectPage = 0);
	~CPropertySheet() override;

	void AddPage(CPropertyPage *page);
	int GetPageCount() const { return static_cast<int>(m_pages.size()); }
	CPropertyPage *GetPage(int index) const { return m_pages[index]; }
	int GetActiveIndex() const { return m_active; }
	CPropertyPage *GetActivePage() const;
	BOOL SetActivePage(int index);
	BOOL SetActivePage(CPropertyPage *page);
	int GetPageIndex(CPropertyPage *page) const;
	CTabCtrl *GetTabControl() { return &m_tabs; }
	BOOL PressButton(int button);
	void EndDialog(int result);
	void PageModified();
	virtual INT_PTR DoModal();
	virtual BOOL OnInitDialog();
	BOOL PreTranslateMessage(MSG *msg) override;
	BOOL OnCmdMsg(UINT nID, int nCode, void *pExtra, AFX_CMDHANDLERINFO *pHandlerInfo) override;

protected:
	friend class CPropertyPage;
	BOOL OnCommand(WPARAM wParam, LPARAM lParam) override;
	BOOL OnNotify(WPARAM wParam, LPARAM lParam, LRESULT *result) override;
	LRESULT HandleInitDialog(WPARAM wParam, LPARAM lParam);
	LRESULT HandleDpiChanged(WPARAM wParam, LPARAM lParam);
	LRESULT OnKickIdle(WPARAM wParam, LPARAM lParam);
	afx_msg void OnClose();
	void CreateControls();
	void ArrangeControls();
	bool ShowPage(int index);
	bool Listed() const { return GetPageCount() > 5; }  // много страниц: список слева вместо вкладок
	bool CreatePage(CPropertyPage &page);
	bool Apply();
	void Cancel();
	void Reset();

	std::vector<CPropertyPage *> m_pages;
	CString m_caption;
	CWnd *m_parent = nullptr;
	CTabCtrl m_tabs;     // со списком спрятан, но страницы и их названия всё равно в нём
	CListBox m_list;
	CButton m_ok, m_cancel, m_apply;
	CSize m_pageSize{0, 0};  // в единицах диалога
	CRect m_pageRect;
	int m_active = -1;
	int m_first = 0;
	DECLARE_MESSAGE_MAP()
};

class CCommonDialog : public CDialog
{
public:
	explicit CCommonDialog(CWnd *parent = nullptr) { m_pParentWnd = parent; }
};

class CFileDialog : public CCommonDialog
{
	DECLARE_DYNAMIC(CFileDialog)
public:
	CFileDialog(BOOL openFile, LPCTSTR defaultExt = nullptr, LPCTSTR fileName = nullptr, DWORD flags = OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT, LPCTSTR filter = nullptr, CWnd *parent = nullptr, DWORD size = 0, BOOL vistaStyle = TRUE);
	OPENFILENAME m_ofn{};
	OPENFILENAME &GetOFN() { return m_ofn; }
	INT_PTR DoModal() override;
	CString GetPathName() const { return m_results.empty() ? CString() : m_results.front(); }
	CString GetFileName() const;
	CString GetFolderPath() const;
	POSITION GetStartPosition() const { return m_results.empty() ? nullptr : reinterpret_cast<POSITION>(1); }
	CString GetNextPathName(POSITION &pos) const;
	IShellItemArray *GetResults() { return m_items; }
	virtual void OnFileNameChange() {}
	~CFileDialog() override;

protected:
	BOOL m_bOpenFileDialog;
	BOOL m_bVistaStyle = FALSE;
	BOOL m_bPickFoldersMode = FALSE;
	BOOL m_bPickNonFileSysFoldersMode = FALSE;
	CString m_defaultExt, m_filter;
	std::vector<TCHAR> m_fileName, m_pairs;
	std::vector<CString> m_results;
	IFileDialog *m_pIFileDialog = nullptr;
	IShellItemArray *m_items = nullptr;
	friend class ShellFileDialogEvents;

private:
	bool ShowShellDialog(HWND owner);
	bool ShowCommonDialog(HWND owner);
	static UINT_PTR CALLBACK CommonDialogHook(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
};

class CFontDialog : public CCommonDialog
{
	DECLARE_DYNAMIC(CFontDialog)
public:
	CFontDialog(LPLOGFONT initial = nullptr, DWORD flags = CF_EFFECTS | CF_SCREENFONTS, CDC *printer = nullptr, CWnd *parent = nullptr);
	CHOOSEFONT m_cf{};
	LOGFONT m_lf{};
	INT_PTR DoModal() override;
	void GetCurrentFont(LPLOGFONT font) { *font = m_lf; }
	CString GetFaceName() const { return m_lf.lfFaceName; }
	int GetSize() const { return m_cf.iPointSize; }
	COLORREF GetColor() const { return m_cf.rgbColors; }
	int GetWeight() const { return m_lf.lfWeight; }
	BOOL IsItalic() const { return m_lf.lfItalic; }
	BOOL IsBold() const { return m_lf.lfWeight >= FW_BOLD; }
	BOOL IsUnderline() const { return m_lf.lfUnderline; }
	BOOL IsStrikeOut() const { return m_lf.lfStrikeOut; }
};

class CTaskDialog : public CObject
{
public:
	CTaskDialog(const CString &content, const CString &mainInstruction, const CString &title, int commonButtons = TDCBF_OK_BUTTON | TDCBF_CANCEL_BUTTON, int options = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION, const CString &footer = _T(""));
	static BOOL IsSupported() { return TRUE; }
	void SetContent(const CString &text) { m_content = text; }
	void SetMainIcon(HICON icon) { m_icon = icon; m_iconID = nullptr; }
	void SetMainIcon(LPCWSTR icon) { m_iconID = icon; }
	void SetVerificationCheckboxText(const CString &text) { m_verification = text; }
	void SetVerificationCheckbox(bool check) { m_checked = check; }
	bool GetVerificationCheckboxState() const { return m_checked; }
	void SetDefaultCommandControl(int id) { m_default = id; }
	void AddCommandControl(int id, const CString &text, BOOL = TRUE, BOOL = FALSE) { m_commands.push_back({id, text}); }
	void SetCommonButtonOptions(int, int = 0) {}
	INT_PTR DoModal(HWND parent = nullptr);
	static INT_PTR ShowDialog(const CString &content, const CString &mainInstruction, const CString &title, int commandFirst, int commandLast, int commonButtons = TDCBF_YES_BUTTON | TDCBF_NO_BUTTON, int options = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION, const CString &footer = _T(""));

private:
	struct Command { int id; CString text; };
	CString m_content, m_instruction, m_title, m_footer, m_verification;
	int m_buttons, m_options, m_default = 0;
	HICON m_icon = nullptr;
	LPCWSTR m_iconID = nullptr;
	bool m_checked = false;
	std::vector<Command> m_commands;
};
