/*
 * state.h
 * -------
 * Purpose: Internal state of the MFC replacement, shared by its .cpp files.
 * Authors: OpenFMT
 */

#pragma once

#include "mfc.h"

namespace shell
{

// Состояние потока. Живёт до конца процесса, чтобы деструкторы статических окон могли им пользоваться.
struct ThreadState
{
	MSG lastSent{};                 // сообщение, которое сейчас обрабатывает окно (для Default)
	MSG current{};                  // последнее сообщение из очереди
	CWnd *creating = nullptr;       // окно, которое создаётся прямо сейчас и ждёт свой HWND
	HHOOK createHook = nullptr;
	HWND lockoutNotify = nullptr;   // во время UpdateData уведомления элементов этого окна молчат
	HMENU trackingMenu = nullptr;
	int inDispatch = 0;
	AFX_MODULE_THREAD_STATE module;
	std::unordered_map<HWND, CWnd *> windows;
	std::unordered_map<HWND, CWnd *> tempWindows;
	std::unordered_map<HGDIOBJ, CGdiObject *> tempObjects;
	std::unordered_map<HDC, CDC *> tempDCs;
	std::unordered_map<HMENU, CMenu *> tempMenus;
	std::unordered_map<HIMAGELIST, CImageList *> tempImageLists;
};

ThreadState &State();
CWnd *Permanent(HWND wnd);
void HookCreate(CWnd *wnd);
bool UnhookCreate();  // true: окно получило свой HWND
void CleanTemporary();
HWND SafeOwner(HWND parent, HWND *disabledTop);
bool IsClass(HWND wnd, LPCTSTR name);
int ControlID(HWND wnd);

// Оконные классы рамок и видов, главного окна и панелей. Имена начинаются с Afx: по ним тёмная тема узнаёт свои окна
LPCTSTR FrameOrViewClass();
LPCTSTR MDIFrameClass();
LPCTSTR ControlBarClass();
// Немодальный диалог из ресурса как окно wnd (виды и панели с раскладкой из ресурса)
bool CreateDialogWindow(CWnd *wnd, LPCTSTR templateName, CWnd *parent);
// Окно, которое можно отдать системе как владельца её диалога
HWND NativeWindow(HWND wnd);
// Щелчок мимо раскрытого списка закрывает его
void CancelCombo(HWND receiver);

struct CtlColorInfo
{
	HDC dc;
	HWND wnd;
	UINT type;
};

}  // namespace shell

// Раскладка элементов диалога из ресурса AFX_DIALOG_LAYOUT
struct ShellDialogLayout
{
	struct Item
	{
		HWND wnd;
		CRect rect;
		CMFCDynamicLayout::MoveSettings move;
		CMFCDynamicLayout::SizeSettings size;
	};
	CSize client;
	CSize units;  // размер ста букв диалога: с ним растут и окно, и элементы, когда меняется масштаб экрана
	std::vector<Item> items;
};

#ifndef WM_CTLCOLOR
#define WM_CTLCOLOR 0x0019
#endif

// Доступ к закрытым частям CWnd для функций этого каталога
struct ShellWndAccess
{
	static BOOL WndMsg(CWnd *wnd, UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result) { return wnd->OnWndMsg(message, wParam, lParam, result); }
	static BOOL ChildNotify(CWnd *wnd, UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result) { return wnd->OnChildNotify(message, wParam, lParam, result); }
	static void NcDestroy(CWnd *wnd) { wnd->PostNcDestroy(); }
	static BOOL PreCreate(CWnd *wnd, CREATESTRUCT &cs) { return wnd->PreCreateWindow(cs); }
	static void CalcRect(CWnd *wnd, LPRECT rect) { wnd->CalcWindowRect(rect); }
};
