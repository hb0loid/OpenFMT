/*
 * mdi.cpp
 * -------
 * Purpose: Work area with song windows inside the main window.
 * Authors: OpenFMT
 */

#include "qs.h"
#include "theme.h"
#include "widgets.h"

#include <algorithm>

using namespace qs;

namespace
{

struct ClientData
{
	HWND active = nullptr;
	HMENU windowMenu = nullptr;
	UINT firstChild = 0xFF00;
	bool switching = false;
	HWND maximized = nullptr;    // чьи кнопки сейчас в строке меню
};

std::map<HWND, ClientData> clients;

ClientData *DataOf(HWND client)
{
	const auto found = clients.find(client);
	return found != clients.end() ? &found->second : nullptr;
}

HWND ClientOf(const Win *child) { return child && child->parent && DataOf(child->parent->hwnd) ? child->parent->hwnd : nullptr; }

bool IsMdiChild(const Win *win) { return win && (win->exStyle & WS_EX_MDICHILD) && ClientOf(win); }

}  // namespace

HWND qs::MaximizedChild(HWND frame)
{
	for(const auto &[client, data] : clients)
	{
		Win *win = W(client);
		if(win && win->Top()->hwnd == frame && W(data.maximized))
			return data.maximized;
	}
	return nullptr;
}

namespace
{

// Заголовок главного окна: своё имя и имя развёрнутой песни
void FrameTitle(HWND frame, HWND client)
{
	Win *win = W(frame);
	if(!win || !win->outer)
		return;
	const ClientData *data = DataOf(client);
	const Win *child = data ? W(data->maximized) : nullptr;
	std::wstring title = win->text;
	if(child && !child->text.empty())
		title += L" - [" + child->text + L"]";
	win->outer->setWindowTitle(S(title));
}

// Кнопки развёрнутого окна в строке меню: пункты с номерами системных команд, как их ставит Windows
void MenuButtons(HWND client, HWND child)
{
	ClientData *data = DataOf(client);
	Win *win = W(client);
	if(!data || !win || data->maximized == child)
		return;
	data->maximized = child;
	Win *frame = win->Top();
	if(HMENU menu = frame->menu)
	{
		for(int i = ::GetMenuItemCount(menu); i-- > 0;)
		{
			const UINT id = ::GetMenuItemID(menu, i);
			if(id == SC_CLOSE || id == SC_RESTORE || id == SC_MINIMIZE)
				::RemoveMenu(menu, i, MF_BYPOSITION);
		}
		if(child)
		{
			::AppendMenuW(menu, MF_STRING | MF_HELP, SC_MINIMIZE, L"");
			::AppendMenuW(menu, MF_STRING | MF_HELP, SC_RESTORE, L"");
			::AppendMenuW(menu, MF_STRING | MF_HELP, SC_CLOSE, L"");
		}
		QS_DrawMenuBar(frame->hwnd);
	}
	FrameTitle(frame->hwnd, client);
}

void RefreshWindowMenu(HWND client)
{
	const ClientData *data = DataOf(client);
	const Win *win = W(client);
	if(!data || !win || !data->windowMenu || !::IsMenu(data->windowMenu))
		return;
	const HMENU menu = data->windowMenu;
	// Прежний список окон — в конце меню, после черты
	for(int i = ::GetMenuItemCount(menu); i-- > 0;)
	{
		const UINT id = ::GetMenuItemID(menu, i);
		if(id >= data->firstChild && id < data->firstChild + 10 && id != 0xFFFFFFFF)
		{
			::DeleteMenu(menu, i, MF_BYPOSITION);
			if(i > 0 && id == data->firstChild && (::GetMenuState(menu, i - 1, MF_BYPOSITION) & MF_SEPARATOR))
				::DeleteMenu(menu, --i, MF_BYPOSITION);
		}
	}
	std::vector<const Win *> list;
	for(const Win *child : win->children)
	{
		if(child->id >= data->firstChild)
			list.push_back(child);
	}
	std::sort(list.begin(), list.end(), [](const Win *a, const Win *b) { return a->id < b->id; });
	if(list.empty())
		return;
	::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	for(size_t i = 0; i < list.size() && i < 9; i++)
		::AppendMenuW(menu, MF_STRING | (list[i]->hwnd == data->active ? MF_CHECKED : 0), list[i]->id, (L"&" + std::to_wstring(i + 1) + L" " + list[i]->text).c_str());
}

void ActivateChild(HWND client, HWND child)
{
	ClientData *data = DataOf(client);
	if(!data || data->active == child)
		return;
	const Depth depth;
	const HWND old = data->active;
	Win *next = W(child);
	if(next && (!next->Enabled() || !IsMdiChild(next)))
		return;  // внутри области могут лежать и обычные окна, например диалог быстрого старта
	const Win *previous = W(old);
	const bool maximize = previous && (previous->style & WS_MAXIMIZE) && next && (next->style & WS_MAXIMIZEBOX);
	data->active = child;
	const HWND frame = W(client)->Top()->hwnd;
	if(QS_IsWindow(old))
	{
		QS_SendMessage(old, WM_NCACTIVATE, FALSE, 0);
		QS_SendMessage(old, WM_MDIACTIVATE, reinterpret_cast<WPARAM>(old), reinterpret_cast<LPARAM>(child));
	}
	if(!W(client))
		return;
	if(!(next = W(child)))
	{
		if((data = DataOf(client)))
			MenuButtons(client, nullptr);
		RefreshWindowMenu(client);
		return;
	}
	QS_SetWindowPos(child, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	if(maximize && !(next->style & WS_MAXIMIZE))
		QS_ShowWindow(child, SW_SHOWMAXIMIZED);
	if(maximize && QS_IsWindow(old) && old != child)
	{
		// Развёрнутым остаётся одно окно
		QS_SendMessage(old, WM_SETREDRAW, FALSE, 0);
		QS_ShowWindow(old, SW_SHOWNOACTIVATE);
		if(Win *still = W(old); still && (still->style & WS_MAXIMIZE))
		{
			still->style &= ~WS_MAXIMIZE;
			const QRect rect = Q(still->placement.rcNormalPosition);
			QS_SetWindowPos(old, nullptr, rect.x(), rect.y(), rect.width(), rect.height(), SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
		}
		QS_SendMessage(old, WM_SETREDRAW, TRUE, 0);
	}
	if(!W(child))
		return;
	MenuButtons(client, (W(child)->style & WS_MAXIMIZE) ? child : nullptr);
	const bool frameActive = QS_GetActiveWindow() == frame;
	QS_SendMessage(child, WM_NCACTIVATE, TRUE, 0);
	QS_SendMessage(child, WM_MDIACTIVATE, reinterpret_cast<WPARAM>(old), reinterpret_cast<LPARAM>(child));
	if(W(client) && frameActive)
	{
		if(QS_GetFocus() == client)
			QS_SendMessage(client, WM_SETFOCUS, reinterpret_cast<WPARAM>(client), 0);
		else
			QS_SetFocus(client);
	}
	RefreshWindowMenu(client);
}

HWND NextChild(const Win *client, HWND from, bool previous)
{
	std::vector<HWND> list;
	for(const Win *child : client->children)
	{
		if(child->Visible() && child->Enabled() && IsMdiChild(child))
			list.push_back(child->hwnd);
	}
	if(list.empty())
		return nullptr;
	const auto place = std::find(list.begin(), list.end(), from);
	if(place == list.end())
		return list.front();
	const size_t index = place - list.begin();
	return list[(index + (previous ? list.size() - 1 : 1)) % list.size()];
}

void Cascade(Win *client)
{
	const QSize size = client->ClientSize();
	const int step = ::GetSystemMetrics(SM_CYCAPTION) + ::GetSystemMetrics(SM_CYSIZEFRAME);
	std::vector<HWND> list;
	for(size_t i = client->children.size(); i-- > 0;)
	{
		if(client->children[i]->Visible() && !(client->children[i]->style & WS_MINIMIZE) && IsMdiChild(client->children[i]))
			list.push_back(client->children[i]->hwnd);
	}
	int index = 0;
	for(const HWND child : list)
	{
		if(QS_IsZoomed(child))
			QS_ShowWindow(child, SW_RESTORE);
		const int shift = step * (index++ % std::max(1, size.height() / 3 / step));
		QS_SetWindowPos(child, HWND_TOP, shift, shift, size.width() * 3 / 4, size.height() * 3 / 4, SWP_NOACTIVATE);
	}
}

void Tile(Win *client, bool horizontal)
{
	const QSize size = client->ClientSize();
	std::vector<HWND> list;
	for(const Win *child : client->children)
	{
		if(child->Visible() && !(child->style & WS_MINIMIZE) && IsMdiChild(child))
			list.push_back(child->hwnd);
	}
	const int count = static_cast<int>(list.size());
	if(!count)
		return;
	int first = 1;
	while((first + 1) * (first + 1) <= count)
		first++;
	int columns = horizontal ? first : (count + first - 1) / first;
	if(horizontal)
		columns = count / std::max(1, (count + first - 1) / first);
	columns = std::max(1, columns);
	int index = 0;
	for(int column = 0; column < columns; column++)
	{
		const int rows = (count - index + (columns - column) - 1) / (columns - column);
		const int left = size.width() * column / columns, right = size.width() * (column + 1) / columns;
		for(int row = 0; row < rows && index < count; row++, index++)
		{
			if(QS_IsZoomed(list[index]))
				QS_ShowWindow(list[index], SW_RESTORE);
			const int top = size.height() * row / rows, bottom = size.height() * (row + 1) / rows;
			QS_SetWindowPos(list[index], nullptr, left, top, right - left, bottom - top, SWP_NOACTIVATE | SWP_NOZORDER);
		}
	}
}

LRESULT CALLBACK ClientProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	Win *win = W(wnd);
	ClientData *data = DataOf(wnd);
	if(!win)
		return 0;
	switch(message)
	{
	case WM_NCCREATE:
	{
		const auto &cs = *reinterpret_cast<const CREATESTRUCTW *>(lParam);
		ClientData created;
		if(const auto *info = static_cast<const CLIENTCREATESTRUCT *>(cs.lpCreateParams))
		{
			created.windowMenu = static_cast<HMENU>(info->hWindowMenu);
			created.firstChild = info->idFirstChild;
		}
		clients[wnd] = created;
		win->exStyle |= WS_EX_CONTROLPARENT;
		return QS_DefWindowProc(wnd, message, wParam, lParam);
	}
	case WM_NCDESTROY:
		clients.erase(wnd);
		return QS_DefWindowProc(wnd, message, wParam, lParam);
	case WM_MDICREATE:
	{
		const auto &create = *reinterpret_cast<const MDICREATESTRUCTW *>(lParam);
		return reinterpret_cast<LRESULT>(QS_CreateWindowEx(WS_EX_MDICHILD, create.szClass, create.szTitle, create.style, create.x, create.y, create.cx, create.cy, wnd, nullptr, static_cast<HINSTANCE>(create.hOwner), const_cast<MDICREATESTRUCTW *>(&create)));
	}
	case WM_MDIDESTROY:
	{
		const HWND child = reinterpret_cast<HWND>(wParam);
		Win *target = W(child);
		if(!target)
			return 0;
		if(data && data->active == child)
		{
			const HWND next = NextChild(win, child, false);
			if(next && next != child)
			{
				ActivateChild(wnd, next);
			} else
			{
				QS_ShowWindow(child, SW_HIDE);
				ActivateChild(wnd, nullptr);
			}
		}
		QS_DestroyWindow(child);
		RefreshWindowMenu(wnd);
		return 0;
	}
	case WM_MDIACTIVATE:
		ActivateChild(wnd, reinterpret_cast<HWND>(wParam));
		return 0;
	case WM_MDIGETACTIVE:
		if(!data)
			return 0;
		if(lParam)
			*reinterpret_cast<BOOL *>(lParam) = QS_IsZoomed(data->active);
		return reinterpret_cast<LRESULT>(data->active);
	case WM_MDIMAXIMIZE: QS_ShowWindow(reinterpret_cast<HWND>(wParam), SW_SHOWMAXIMIZED); return 0;
	case WM_MDIRESTORE: QS_ShowWindow(reinterpret_cast<HWND>(wParam), SW_SHOWNORMAL); return 0;
	case WM_MDINEXT:
	{
		const HWND from = wParam ? reinterpret_cast<HWND>(wParam) : (data ? data->active : nullptr);
		const HWND next = NextChild(win, from, lParam != 0);
		if(next && next != from)
		{
			// При переходе вперёд прежнее окно уходит вниз, чтобы круг прошёл по всем
			if(!lParam)
				QS_SetWindowPos(from, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			ActivateChild(wnd, next);
		}
		return 0;
	}
	case WM_MDICASCADE: Cascade(win); return TRUE;
	case WM_MDITILE: Tile(win, (wParam & MDITILE_HORIZONTAL) != 0); return TRUE;
	case WM_MDIICONARRANGE: return 0;
	case WM_MDISETMENU:
	{
		if(!data)
			return 0;
		const HWND frame = win->Top()->hwnd;
		const HMENU old = QS_GetMenu(frame);
		if(lParam)
			data->windowMenu = reinterpret_cast<HMENU>(lParam);
		if(wParam && reinterpret_cast<HMENU>(wParam) != old)
		{
			const HWND maximized = data->maximized;
			MenuButtons(wnd, nullptr);
			QS_SetMenu(frame, reinterpret_cast<HMENU>(wParam));
			MenuButtons(wnd, maximized);
		}
		RefreshWindowMenu(wnd);
		return reinterpret_cast<LRESULT>(old);
	}
	case WM_MDIREFRESHMENU: RefreshWindowMenu(wnd); return 0;
	case WM_SETFOCUS:
		if(data && QS_IsWindow(data->active) && !QS_IsIconic(data->active))
			QS_SetFocus(data->active);
		return 0;
	case WM_NCACTIVATE:
		if(data && data->active)
			QS_SendMessage(data->active, message, wParam, lParam);
		return TRUE;
	case WM_PARENTNOTIFY:
		if(data && (LOWORD(wParam) == WM_LBUTTONDOWN || LOWORD(wParam) == WM_RBUTTONDOWN || LOWORD(wParam) == WM_MBUTTONDOWN))
		{
			const QPoint point = Unpack(lParam);
			for(const Win *child : win->children)
			{
				if(child->Visible() && child->rect.contains(point))
				{
					if(child->hwnd != data->active)
						ActivateChild(wnd, child->hwnd);
					break;
				}
			}
		}
		return 0;
	case WM_SIZE:
		if(data && QS_IsZoomed(data->active))
		{
			// Развёрнутая песня занимает всю область и после смены её размера
			Win *child = W(data->active);
			RECT area{0, 0, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
			::AdjustWindowRectEx(&area, child->style, FALSE, child->exStyle);
			QS_SetWindowPos(child->hwnd, nullptr, area.left, area.top, area.right - area.left, area.bottom - area.top, SWP_NOZORDER | SWP_NOACTIVATE);
		}
		return 0;
	default: return QS_DefWindowProc(wnd, message, wParam, lParam);
	}
}

}  // namespace

namespace qs
{

void RegisterMdi()
{
	Class cls;
	cls.name = L"MDIClient";
	cls.proc = ClientProc;
	cls.cursor = ::LoadCursorW(nullptr, IDC_ARROW);
	cls.brush = reinterpret_cast<HBRUSH>(COLOR_APPWORKSPACE + 1);
	AddClass(cls);
}

}  // namespace qs

LRESULT WINAPI QS_DefFrameProc(HWND frame, HWND mdiClient, UINT message, WPARAM wParam, LPARAM lParam)
{
	ClientData *data = DataOf(mdiClient);
	if(data)
	{
		switch(message)
		{
		case WM_COMMAND:
		{
			const UINT id = LOWORD(wParam);
			if(id >= data->firstChild)
			{
				if(HWND child = QS_GetDlgItem(mdiClient, id))
				{
					ActivateChild(mdiClient, child);
					return 0;
				}
			}
			if((id & 0xF000) == 0xF000 && (id == SC_CLOSE || id == SC_RESTORE || id == SC_MINIMIZE || id == SC_NEXTWINDOW || id == SC_PREVWINDOW) && data->active)
			{
				QS_SendMessage(data->active, WM_SYSCOMMAND, id, lParam);
				return 0;
			}
			break;
		}
		case WM_NCACTIVATE:
			QS_SendMessage(mdiClient, message, wParam, lParam);
			break;
		case WM_SETTEXT:
			QS_DefWindowProc(frame, message, wParam, lParam);
			FrameTitle(frame, mdiClient);
			return 1;
		case WM_SETFOCUS:
			QS_SetFocus(mdiClient);
			return 0;
		case WM_SIZE:
			QS_MoveWindow(mdiClient, 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
			break;
		}
	}
	return QS_DefWindowProc(frame, message, wParam, lParam);
}

LRESULT WINAPI QS_DefMDIChildProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	Win *win = W(wnd);
	const HWND client = ClientOf(win);
	ClientData *data = DataOf(client);
	if(!win || !data)
		return QS_DefWindowProc(wnd, message, wParam, lParam);
	switch(message)
	{
	case WM_NCCREATE:
	{
		// Номер окна для меню «Window»
		UINT id = data->firstChild;
		while(QS_GetDlgItem(client, id) && id < data->firstChild + 0x0E00)
			id++;
		win->id = id;
		win->exStyle |= WS_EX_MDICHILD;
		return QS_DefWindowProc(wnd, message, wParam, lParam);
	}
	case WM_SETTEXT:
		QS_DefWindowProc(wnd, message, wParam, lParam);
		if(data->maximized == wnd)
			FrameTitle(W(client)->Top()->hwnd, client);
		RefreshWindowMenu(client);
		return 1;
	case WM_GETMINMAXINFO:
	{
		auto &info = *reinterpret_cast<MINMAXINFO *>(lParam);
		RECT area{};
		QS_GetClientRect(client, &area);
		::AdjustWindowRectEx(&area, win->style, FALSE, win->exStyle);
		info.ptMaxPosition = {area.left, area.top};
		info.ptMaxSize = {area.right - area.left, area.bottom - area.top};
		return 0;
	}
	case WM_CHILDACTIVATE:
		if(data->active != wnd)
			ActivateChild(client, wnd);
		return 0;
	case WM_SHOWWINDOW:
		// Первый показ песни делает её активной
		if(wParam && !lParam && data->active != wnd && !data->switching)
		{
			const LRESULT result = QS_DefWindowProc(wnd, message, wParam, lParam);
			ActivateChild(client, wnd);
			return result;
		}
		break;
	case WM_SIZE:
		if(data->active == wnd)
			MenuButtons(client, wParam == SIZE_MAXIMIZED ? wnd : nullptr);
		return QS_DefWindowProc(wnd, message, wParam, lParam);
	case WM_CLOSE:
		QS_SendMessage(client, WM_MDIDESTROY, reinterpret_cast<WPARAM>(wnd), 0);
		return 0;
	case WM_SETFOCUS:
		if(data->active != wnd)
			ActivateChild(client, wnd);
		break;
	case WM_NCLBUTTONDOWN:
		if(data->active != wnd)
			ActivateChild(client, wnd);
		break;
	case WM_DESTROY:
		if(data->maximized == wnd)
			MenuButtons(client, nullptr);
		if(data->active == wnd)
			data->active = nullptr;
		break;
	case WM_MENUCHAR: case WM_NEXTMENU: return 0;
	}
	return QS_DefWindowProc(wnd, message, wParam, lParam);
}

BOOL WINAPI QS_TranslateMDISysAccel(HWND mdiClient, LPMSG msg)
{
	ClientData *data = DataOf(mdiClient);
	if(!data || !data->active || (msg->message != WM_KEYDOWN && msg->message != WM_SYSKEYDOWN) || !QS_IsWindowEnabled(data->active))
		return FALSE;
	if(QS_GetKeyState(VK_CONTROL) >= 0 || QS_GetKeyState(VK_MENU) < 0)
		return FALSE;
	WPARAM command = 0;
	switch(msg->wParam)
	{
	case VK_F6: case VK_TAB: command = QS_GetKeyState(VK_SHIFT) < 0 ? SC_PREVWINDOW : SC_NEXTWINDOW; break;
	case VK_F4: case VK_RBUTTON:
		if(!(QS_GetWindowLong(data->active, GWL_STYLE) & WS_SYSMENU))
			return FALSE;
		command = SC_CLOSE;
		break;
	default: return FALSE;
	}
	QS_SendMessage(data->active, WM_SYSCOMMAND, command, static_cast<LPARAM>(msg->wParam));
	return TRUE;
}
