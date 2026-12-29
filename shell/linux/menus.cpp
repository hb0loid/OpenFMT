/*
 * menus.cpp
 * ---------
 * Purpose: Menus as lists of items, tables of shortcuts and strings out of the resources. shell/qt shows them.
 * Authors: OpenFMT
 */

#include "system.h"

#include <set>

namespace
{

struct Item
{
	UINT type = MFT_STRING, state = 0, id = 0;
	HMENU sub = nullptr;
	std::wstring text;
	HBITMAP picture = nullptr, checked = nullptr, unchecked = nullptr;
	ULONG_PTR data = 0;
};

struct Menu
{
	std::vector<Item> items;
	MENUINFO info{};
};

std::set<Menu *> menus;

Menu *M(HMENU handle)
{
	Menu *menu = reinterpret_cast<Menu *>(handle);
	return menus.count(menu) ? menu : nullptr;
}

HMENU H(Menu *menu) { return reinterpret_cast<HMENU>(menu); }

// Команда ищется и во вложенных меню, место — только в этом
bool Find(HMENU handle, UINT which, bool byPosition, Menu *&menu, size_t &index)
{
	menu = M(handle);
	if(!menu)
		return false;
	if(byPosition)
	{
		index = which;
		return index < menu->items.size();
	}
	Menu *const own = menu;
	for(index = 0; index < own->items.size(); index++)
	{
		if(!own->items[index].sub && own->items[index].id == which)
			return true;
	}
	for(const Item &item : own->items)
	{
		if(item.sub && Find(item.sub, which, false, menu, index))
			return true;
	}
	menu = own;
	index = own->items.size();
	return false;
}

Item FromFlags(UINT flags, UINT_PTR id, LPCWSTR text)
{
	Item item;
	item.type = flags & (MF_OWNERDRAW | MF_SEPARATOR | MF_MENUBREAK | MF_MENUBARBREAK | MFT_RADIOCHECK | MFT_RIGHTJUSTIFY);
	item.state = flags & (MF_GRAYED | MF_DISABLED | MF_CHECKED | MF_HILITE | MF_DEFAULT);
	if(flags & MF_POPUP)
		item.sub = reinterpret_cast<HMENU>(id);
	item.id = static_cast<UINT>(id);
	if(flags & MF_BITMAP)
		item.picture = reinterpret_cast<HBITMAP>(const_cast<LPWSTR>(text));
	else if(flags & MF_OWNERDRAW)
		item.data = reinterpret_cast<ULONG_PTR>(text);
	else if(!(flags & MF_SEPARATOR) && text)
		item.text = text;
	return item;
}

void FromInfo(Item &item, const MENUITEMINFOW &info)
{
	if(info.fMask & (MIIM_FTYPE | MIIM_TYPE))
		item.type = info.fType & ~MFT_BITMAP;
	if(info.fMask & MIIM_STATE)
		item.state = info.fState;
	if(info.fMask & MIIM_ID)
		item.id = info.wID;
	if(info.fMask & MIIM_SUBMENU)
		item.sub = info.hSubMenu;
	if(info.fMask & MIIM_CHECKMARKS)
	{
		item.checked = info.hbmpChecked;
		item.unchecked = info.hbmpUnchecked;
	}
	if(info.fMask & MIIM_DATA)
		item.data = info.dwItemData;
	if(info.fMask & MIIM_BITMAP)
		item.picture = info.hbmpItem;
	if(((info.fMask & MIIM_STRING) || ((info.fMask & MIIM_TYPE) && !(info.fType & (MFT_SEPARATOR | MFT_BITMAP | MFT_OWNERDRAW)))) && info.dwTypeData)
		item.text = info.dwTypeData;
}

void Drop(HMENU handle)
{
	Menu *menu = M(handle);
	if(!menu)
		return;
	menus.erase(menu);
	for(const Item &item : menu->items)
		Drop(item.sub);
	delete menu;
}

// Строка ресурса: по два байта на букву, до нуля
std::wstring ReadText(const char *&at)
{
	std::wstring text;
	const auto *p = reinterpret_cast<const char16_t *>(at);
	for(; *p; p++)
		text += static_cast<wchar_t>(*p);
	at = reinterpret_cast<const char *>(p + 1);
	return text;
}

WORD ReadWord(const char *&at)
{
	WORD value = 0;
	memcpy(&value, at, 2);
	at += 2;
	return value;
}

DWORD ReadLong(const char *&at)
{
	const DWORD low = ReadWord(at);
	return low | (static_cast<DWORD>(ReadWord(at)) << 16);
}

HMENU ReadMenu(const char *&at, const char *start, bool extended)
{
	auto *menu = new Menu;
	menus.insert(menu);
	for(bool last = false; !last;)
	{
		Item item;
		bool popup = false;
		if(extended)
		{
			at += (start - at) & 3;
			item.type = ReadLong(at);
			item.state = ReadLong(at);
			item.id = ReadLong(at);
			const WORD kind = ReadWord(at);
			popup = (kind & 1) != 0;
			last = (kind & 0x80) != 0;
			item.text = ReadText(at);
			at += (start - at) & 3;
			if(popup)
				at += 4;  // номер справки
		} else
		{
			const WORD flags = ReadWord(at);
			popup = (flags & MF_POPUP) != 0;
			last = (flags & MF_END) != 0;
			if(!popup)
				item.id = ReadWord(at);
			item.text = ReadText(at);
			item.type = flags & (MF_MENUBREAK | MF_MENUBARBREAK | MF_OWNERDRAW);
			item.state = flags & (MF_GRAYED | MF_DISABLED | MF_CHECKED);
			if(!popup && !item.id && item.text.empty())
				item.type |= MFT_SEPARATOR;
		}
		if(popup)
		{
			item.sub = ReadMenu(at, start, extended);
			if(!extended)
				item.id = static_cast<UINT>(reinterpret_cast<UINT_PTR>(item.sub));
		}
		menu->items.push_back(std::move(item));
	}
	return H(menu);
}

const char *Resource(HINSTANCE module, LPCWSTR name, LPCWSTR type, DWORD &size)
{
	const HRSRC found = FindResourceW(module, name, type);
	size = SizeofResource(module, found);
	return static_cast<const char *>(LockResource(LoadResource(module, found)));
}

std::vector<ACCEL> *Table(HACCEL table) { return reinterpret_cast<std::vector<ACCEL> *>(table); }

}  // namespace

extern "C"
{

HMENU WINAPI CreateMenu(void)
{
	auto *menu = new Menu;
	menus.insert(menu);
	return H(menu);
}

HMENU WINAPI CreatePopupMenu(void) { return CreateMenu(); }

BOOL WINAPI DestroyMenu(HMENU handle)
{
	if(!M(handle))
		return FALSE;
	Drop(handle);
	return TRUE;
}

BOOL WINAPI IsMenu(HMENU handle) { return M(handle) != nullptr; }
HMENU WINAPI GetSystemMenu(HWND, BOOL) { return nullptr; }

static HMENU WINAPI DoLoadMenu(HINSTANCE module, LPCWSTR name)
{
	DWORD size = 0;
	const char *at = Resource(module, name, RT_MENU, size), *start = at;
	if(!at)
		return nullptr;
	const WORD version = ReadWord(at), offset = ReadWord(at);
	at += offset;
	return ReadMenu(at, start, version == 1);
}

static BOOL WINAPI DoInsertMenu(HMENU handle, UINT before, UINT flags, UINT_PTR id, LPCWSTR text)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, before, (flags & MF_BYPOSITION) != 0, menu, index) && !menu)
		return FALSE;
	menu->items.insert(menu->items.begin() + std::min(index, menu->items.size()), FromFlags(flags & ~MF_BYPOSITION, id, text));
	return TRUE;
}

static BOOL WINAPI DoAppendMenu(HMENU handle, UINT flags, UINT_PTR id, LPCWSTR text) { return DoInsertMenu(handle, ~0u, flags | MF_BYPOSITION, id, text); }

static BOOL WINAPI DoInsertMenuItem(HMENU handle, UINT before, BOOL byPosition, LPCMENUITEMINFOW info)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, before, byPosition != FALSE, menu, index) && !menu)
		return FALSE;
	Item item;
	FromInfo(item, *info);
	menu->items.insert(menu->items.begin() + std::min(index, menu->items.size()), std::move(item));
	return TRUE;
}

static BOOL WINAPI DoModifyMenu(HMENU handle, UINT which, UINT flags, UINT_PTR id, LPCWSTR text)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, which, (flags & MF_BYPOSITION) != 0, menu, index))
		return FALSE;
	Item made = FromFlags(flags & ~MF_BYPOSITION, id, text);
	Item &old = menu->items[index];
	if(old.sub && old.sub != made.sub)
		Drop(old.sub);
	made.checked = old.checked;
	made.unchecked = old.unchecked;
	old = std::move(made);
	return TRUE;
}

BOOL WINAPI RemoveMenu(HMENU handle, UINT which, UINT flags)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, which, (flags & MF_BYPOSITION) != 0, menu, index))
		return FALSE;
	menu->items.erase(menu->items.begin() + index);
	return TRUE;
}

BOOL WINAPI DeleteMenu(HMENU handle, UINT which, UINT flags)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, which, (flags & MF_BYPOSITION) != 0, menu, index))
		return FALSE;
	Drop(menu->items[index].sub);
	menu->items.erase(menu->items.begin() + index);
	return TRUE;
}

DWORD WINAPI CheckMenuItem(HMENU handle, UINT which, UINT flags)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, which, (flags & MF_BYPOSITION) != 0, menu, index))
		return ~0u;
	UINT &state = menu->items[index].state;
	const DWORD old = state & MF_CHECKED;
	state = (state & ~MF_CHECKED) | (flags & MF_CHECKED);
	return old;
}

BOOL WINAPI EnableMenuItem(HMENU handle, UINT which, UINT flags)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, which, (flags & MF_BYPOSITION) != 0, menu, index))
		return -1;
	UINT &state = menu->items[index].state;
	const BOOL old = static_cast<BOOL>(state & (MF_GRAYED | MF_DISABLED));
	state = (state & ~(MF_GRAYED | MF_DISABLED)) | (flags & (MF_GRAYED | MF_DISABLED));
	return old;
}

BOOL WINAPI CheckMenuRadioItem(HMENU handle, UINT first, UINT last, UINT chosen, UINT flags)
{
	bool done = false;
	for(UINT i = first; i <= last; i++)
	{
		Menu *menu = nullptr;
		size_t index = 0;
		if(!Find(handle, i, (flags & MF_BYPOSITION) != 0, menu, index))
			continue;
		Item &item = menu->items[index];
		if(i == chosen)
		{
			item.type |= MFT_RADIOCHECK;
			item.state |= MFS_CHECKED;
			done = true;
		} else
		{
			item.state &= ~MFS_CHECKED;
		}
	}
	return done;
}

BOOL WINAPI SetMenuDefaultItem(HMENU handle, UINT which, UINT byPosition)
{
	Menu *menu = M(handle);
	if(!menu)
		return FALSE;
	for(size_t i = 0; i < menu->items.size(); i++)
	{
		Item &item = menu->items[i];
		item.state = (item.state & ~MFS_DEFAULT) | ((byPosition ? i == which : item.id == which) ? MFS_DEFAULT : 0);
	}
	return TRUE;
}

INT WINAPI GetMenuItemCount(HMENU handle)
{
	const Menu *menu = M(handle);
	return menu ? static_cast<INT>(menu->items.size()) : -1;
}

UINT WINAPI GetMenuItemID(HMENU handle, INT position)
{
	const Menu *menu = M(handle);
	if(!menu || position < 0 || position >= static_cast<INT>(menu->items.size()) || menu->items[position].sub)
		return ~0u;
	return menu->items[position].id;
}

HMENU WINAPI GetSubMenu(HMENU handle, INT position)
{
	const Menu *menu = M(handle);
	return menu && position >= 0 && position < static_cast<INT>(menu->items.size()) ? menu->items[position].sub : nullptr;
}

UINT WINAPI GetMenuState(HMENU handle, UINT which, UINT flags)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, which, (flags & MF_BYPOSITION) != 0, menu, index))
		return ~0u;
	const Item &item = menu->items[index];
	const UINT state = (item.type | item.state) & 0xFFFF;
	if(!item.sub)
		return state;
	return (state & 0xFF) | MF_POPUP | (static_cast<UINT>(GetMenuItemCount(item.sub)) << 8);
}

INT WINAPI GetMenuStringW(HMENU handle, UINT which, LPWSTR out, INT size, UINT flags)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(size > 0 && out)
		out[0] = 0;
	if(!Find(handle, which, (flags & MF_BYPOSITION) != 0, menu, index))
		return 0;
	const std::wstring &text = menu->items[index].text;
	if(!size || !out)
		return static_cast<INT>(text.size());
	lstrcpynW(out, text.c_str(), size);
	return lstrlenW(out);
}

BOOL WINAPI GetMenuItemInfoW(HMENU handle, UINT which, BOOL byPosition, LPMENUITEMINFOW info)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, which, byPosition != FALSE, menu, index))
		return FALSE;
	const Item &item = menu->items[index];
	if(info->fMask & (MIIM_FTYPE | MIIM_TYPE))
		info->fType = item.type;
	if(info->fMask & MIIM_STATE)
		info->fState = item.state;
	if(info->fMask & MIIM_ID)
		info->wID = item.id;
	if(info->fMask & MIIM_SUBMENU)
		info->hSubMenu = item.sub;
	if(info->fMask & MIIM_CHECKMARKS)
	{
		info->hbmpChecked = item.checked;
		info->hbmpUnchecked = item.unchecked;
	}
	if(info->fMask & MIIM_DATA)
		info->dwItemData = item.data;
	if(info->fMask & MIIM_BITMAP)
		info->hbmpItem = item.picture;
	if((info->fMask & MIIM_STRING) || ((info->fMask & MIIM_TYPE) && !(item.type & (MFT_SEPARATOR | MFT_OWNERDRAW))))
	{
		if(info->dwTypeData && info->cch)
		{
			lstrcpynW(info->dwTypeData, item.text.c_str(), static_cast<int>(info->cch));
			info->cch = static_cast<UINT>(lstrlenW(info->dwTypeData));
		} else
		{
			info->cch = static_cast<UINT>(item.text.size());
		}
	}
	return TRUE;
}

static BOOL WINAPI DoSetMenuItemInfo(HMENU handle, UINT which, BOOL byPosition, const MENUITEMINFOW *info)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, which, byPosition != FALSE, menu, index))
		return FALSE;
	FromInfo(menu->items[index], *info);
	return TRUE;
}

// Тексты меню переводятся по дороге (mptrack/Lang.cpp). В Windows подменяется таблица импорта, здесь — эти указатели.
static decltype(&LoadMenuW) loadMenu = DoLoadMenu;
static decltype(&InsertMenuW) insertMenu = DoInsertMenu, modifyMenu = DoModifyMenu;
static decltype(&AppendMenuW) appendMenu = DoAppendMenu;
static decltype(&InsertMenuItemW) insertMenuItem = DoInsertMenuItem;
static decltype(&SetMenuItemInfoW) setMenuItemInfo = DoSetMenuItemInfo;

HMENU WINAPI LoadMenuW(HINSTANCE module, LPCWSTR name) { return loadMenu(module, name); }
BOOL WINAPI InsertMenuW(HMENU handle, UINT before, UINT flags, UINT_PTR id, LPCWSTR text) { return insertMenu(handle, before, flags, id, text); }
BOOL WINAPI AppendMenuW(HMENU handle, UINT flags, UINT_PTR id, LPCWSTR text) { return appendMenu(handle, flags, id, text); }
BOOL WINAPI ModifyMenuW(HMENU handle, UINT which, UINT flags, UINT_PTR id, LPCWSTR text) { return modifyMenu(handle, which, flags, id, text); }
BOOL WINAPI InsertMenuItemW(HMENU handle, UINT before, BOOL byPosition, LPCMENUITEMINFOW info) { return insertMenuItem(handle, before, byPosition, info); }
BOOL WINAPI SetMenuItemInfoW(HMENU handle, UINT which, BOOL byPosition, const MENUITEMINFOW *info) { return setMenuItemInfo(handle, which, byPosition, info); }

void **MenuFunction(const char *name)
{
	const struct
	{
		const char *name;
		void **place;
	} table[] = {
		{"LoadMenuW", reinterpret_cast<void **>(&loadMenu)},
		{"InsertMenuW", reinterpret_cast<void **>(&insertMenu)},
		{"AppendMenuW", reinterpret_cast<void **>(&appendMenu)},
		{"ModifyMenuW", reinterpret_cast<void **>(&modifyMenu)},
		{"InsertMenuItemW", reinterpret_cast<void **>(&insertMenuItem)},
		{"SetMenuItemInfoW", reinterpret_cast<void **>(&setMenuItemInfo)}};
	for(const auto &entry : table)
	{
		if(!strcmp(entry.name, name))
			return entry.place;
	}
	return nullptr;
}

BOOL WINAPI SetMenuItemBitmaps(HMENU handle, UINT which, UINT flags, HBITMAP unchecked, HBITMAP checked)
{
	Menu *menu = nullptr;
	size_t index = 0;
	if(!Find(handle, which, (flags & MF_BYPOSITION) != 0, menu, index))
		return FALSE;
	menu->items[index].unchecked = unchecked;
	menu->items[index].checked = checked;
	return TRUE;
}

BOOL WINAPI SetMenuInfo(HMENU handle, LPCMENUINFO info)
{
	Menu *menu = M(handle);
	if(menu)
		menu->info = *info;
	return menu != nullptr;
}

BOOL WINAPI GetMenuInfo(HMENU handle, LPMENUINFO info)
{
	const Menu *menu = M(handle);
	if(menu)
		*info = menu->info;
	return menu != nullptr;
}

/////////////////////////////////////////////////////////////////////////////
// Shortcuts

HACCEL WINAPI LoadAcceleratorsW(HINSTANCE module, LPCWSTR name)
{
	DWORD size = 0;
	const char *at = Resource(module, name, RT_ACCELERATOR, size);
	if(!at)
		return nullptr;
	auto *table = new std::vector<ACCEL>;
	for(DWORD i = 0; i + 8 <= size; i += 8)
	{
		const WORD flags = ReadWord(at), key = ReadWord(at), command = ReadWord(at);
		at += 2;
		table->push_back({static_cast<BYTE>(flags & 0x7F), key, command});
	}
	return reinterpret_cast<HACCEL>(table);
}

INT WINAPI CopyAcceleratorTableW(HACCEL handle, LPACCEL out, INT count)
{
	const auto *table = Table(handle);
	if(!table)
		return 0;
	if(!out)
		return static_cast<INT>(table->size());
	const INT given = std::min(count, static_cast<INT>(table->size()));
	std::copy_n(table->begin(), given, out);
	return given;
}

HACCEL WINAPI CreateAcceleratorTableW(LPACCEL list, INT count) { return reinterpret_cast<HACCEL>(new std::vector<ACCEL>(list, list + count)); }

BOOL WINAPI DestroyAcceleratorTable(HACCEL handle)
{
	delete Table(handle);
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Strings

INT WINAPI LoadStringW(HINSTANCE module, UINT id, LPWSTR out, INT size)
{
	std::wstring text;
	LoadText(module, id, text);
	if(size > 0)
		lstrcpynW(out, text.c_str(), size);
	return size > 0 ? lstrlenW(out) : 0;
}

}  // extern "C"

bool LoadText(HINSTANCE module, UINT id, std::wstring &text)
{
	text.clear();
	DWORD size = 0;
	const char *at = Resource(module, MAKEINTRESOURCEW((id >> 4) + 1), RT_STRING, size), *const end = at + size;
	if(!at)
		return false;
	for(UINT skip = id & 15; skip > 0 && at < end; skip--)
	{
		const WORD length = ReadWord(at);
		at += length * 2;
	}
	if(at >= end)
		return false;
	for(WORD length = ReadWord(at); length > 0; length--)
		text += static_cast<wchar_t>(ReadWord(at));
	return !text.empty();
}
