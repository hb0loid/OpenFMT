/*
 * Lang.cpp
 * --------
 * Purpose: Translation of the user interface.
 * Notes  : Строки в коде и ресурсах остаются английскими. Перевод подставляется там, где
 *          текст уходит в Windows: меню, надписи и кнопки, списки, вкладки, подсказки,
 *          сообщения. Для этого подменены функции в таблице импорта своего же exe (как цвета
 *          в DarkUI.cpp), поэтому новые окна переводить в коде не нужно — только дополнить словарь.
 *          Поля ввода, имена песен, сэмплов и плагинов в деревьях и таблицах не трогаются.
 *
 *          Формат res/lang/<код>.txt: строка по-английски, под ней с табуляции перевод.
 *          {} — место для числа или имени; в переводе {1}, {2}… ставят их в другом порядке.
 *          {!} — то же, но подставленный кусок тоже переводится: «Undo {!}», «Default ({!})».
 * Authors: OpenFMT
 */


#include "stdafx.h"
#include "Lang.h"
#include "ImportPatch.h"
#include "resource.h"
#include <unordered_map>
#include <unordered_set>


OPENMPT_NAMESPACE_BEGIN

namespace Lang
{
namespace
{

constexpr Language languages[] =
{
	{_T("en"), _T("English"), 0},
	{_T("ru"), _T("\u0420\u0443\u0441\u0441\u043A\u0438\u0439"), IDR_LANG_RU},
	{_T("uk"), _T("\u0423\u043A\u0440\u0430\u0457\u043D\u0441\u044C\u043A\u0430"), IDR_LANG_UK},
	{_T("de"), _T("Deutsch"), IDR_LANG_DE},
	{_T("es"), _T("Espa\u00F1ol"), IDR_LANG_ES},
	{_T("fr"), _T("Fran\u00E7ais"), IDR_LANG_FR},
	{_T("pl"), _T("Polski"), IDR_LANG_PL},
	{_T("pt"), _T("Portugu\u00EAs (Brasil)"), IDR_LANG_PT},
	{_T("ja"), _T("\u65E5\u672C\u8A9E"), IDR_LANG_JA},
	{_T("zh"), _T("\u7B80\u4F53\u4E2D\u6587"), IDR_LANG_ZH},
};

#ifdef UNICODE

struct Template
{
	std::vector<std::wstring> parts;  // Текст вокруг {}: на один больше, чем мест
	std::vector<bool> nested;         // Место переводится само ({!})
	std::wstring translation;
};

bool active = false;
HHOOK windowHook = nullptr;
std::unordered_map<std::wstring, std::wstring> dictionary;
// Строки с {} — по первому символу; начинающиеся с {} лежат под нулём.
std::unordered_map<wchar_t, std::vector<Template>> templates;
// Выданные переводы: место ищется только им (имена песен и сэмплов остаются как есть).
std::unordered_set<std::wstring> drawnTexts;

// Короткий вариант перевода — для мест, где полный не помещается
std::unordered_map<std::wstring, std::wstring> shortForms;

void Remember(const std::wstring &translation)
{
	if(drawnTexts.size() < 4096)
		drawnTexts.insert(translation);
}


std::wstring StripMnemonic(std::wstring_view text)
{
	std::wstring result;
	result.reserve(text.size());
	for(size_t i = 0; i < text.size(); i++)
	{
		if(text[i] == L'&' && i + 1 < text.size())
		{
			if(text[i + 1] != L'&')
				continue;
			result += L"&&";
			i++;
			continue;
		}
		result += text[i];
	}
	return result;
}


bool Translate(std::wstring_view source, std::wstring &result);


bool MatchTemplate(const Template &tmpl, const std::wstring &text, std::wstring &result)
{
	std::vector<std::wstring> values;
	const std::wstring_view view = text;
	const auto &parts = tmpl.parts;
	if(view.substr(0, parts.front().size()) != parts.front())
		return false;
	size_t pos = parts.front().size();
	for(size_t i = 1; i < parts.size(); i++)
	{
		size_t next = 0;
		if(i + 1 == parts.size())
		{
			// Последний кусок должен стоять в самом конце
			if(view.size() < pos + parts[i].size())
				return false;
			next = view.size() - parts[i].size();
			if(view.substr(next) != parts[i])
				return false;
		} else
		{
			next = parts[i].empty() ? pos : view.find(parts[i], pos);
			if(next == std::wstring_view::npos)
				return false;
		}
		values.emplace_back(view.substr(pos, next - pos));
		pos = next + parts[i].size();
	}
	for(size_t i = 0; i < values.size(); i++)
	{
		std::wstring translated;
		if(tmpl.nested[i] && Translate(values[i], translated))
			values[i] = std::move(translated);
	}
	size_t order = 0;
	const std::wstring &out = tmpl.translation;
	for(size_t i = 0; i < out.size(); i++)
	{
		if(out[i] == L'{')
		{
			size_t which = order;
			size_t close = i + 1;
			if(close < out.size() && out[close] >= L'1' && out[close] <= L'9')
				which = out[close++] - L'1';
			if(close < out.size() && out[close] == L'}')
			{
				order++;
				if(which < values.size())
					result += values[which];
				i = close;
				continue;
			}
		}
		result += out[i];
	}
	return true;
}


bool LookupExact(const std::wstring &text, std::wstring &result)
{
	if(const auto found = dictionary.find(text); found != dictionary.end())
	{
		result = found->second;
		return true;
	}
	return false;
}


// brackets: только шаблоны, в которых скобка — часть самой записи.
bool LookupTemplate(const std::wstring &text, std::wstring &result, bool brackets = false)
{
	for(const wchar_t key : {text.front(), L'\0'})
	{
		if(const auto found = templates.find(key); found != templates.end())
		{
			for(const auto &tmpl : found->second)
			{
				if(brackets && std::none_of(tmpl.parts.begin(), tmpl.parts.end(), [](const auto &part) { return part.find(L'(') != part.npos; }))
					continue;
				result.clear();
				if(MatchTemplate(tmpl, text, result))
					return true;
			}
		}
	}
	return false;
}


bool HasLetters(std::wstring_view text)
{
	return std::any_of(text.begin(), text.end(), [](wchar_t c) { return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z'); });
}


bool Translate(std::wstring_view source, std::wstring &result)
{
	if(source.size() < 2 || source.size() > 8192 || !HasLetters(source))
		return false;
	// Сочетание клавиш справа в пункте меню остаётся как есть
	if(const size_t tab = source.find(L'\t'); tab != std::wstring_view::npos && source.find(L'\n') == std::wstring_view::npos)
	{
		if(!Translate(source.substr(0, tab), result))
			return false;
		result += source.substr(tab);
		return true;
	}
	const std::wstring text = StripMnemonic(source);
	if(LookupExact(text, result))
		return true;

	// Пробелы, двоеточие и многоточие по краям не заводят в словаре вторую запись
	static constexpr std::wstring_view Space = L" \r\n";
	const size_t begin = text.find_first_not_of(Space);
	if(begin == std::wstring::npos)
		return false;
	size_t end = text.find_last_not_of(Space) + 1;
	if(begin > 0 || end < text.size())
	{
		if(const std::wstring inner = text.substr(begin, end - begin); LookupExact(inner, result) || LookupTemplate(inner, result))
		{
			result.insert(0, text, 0, begin);
			result.append(text, end);
			return true;
		}
	}
	const size_t tail = text.find_last_not_of(L".: ", end - 1);
	if(tail != std::wstring::npos && tail + 1 < end && LookupExact(text.substr(begin, tail + 1 - begin), result))
	{
		result.insert(0, text, 0, begin);
		result.append(text, tail + 1);
		return true;
	}
	if(LookupTemplate(text, result, true))
		return true;

	// Подсказка с сочетанием клавиш в скобках. До остальных шаблонов: «Pattern {}»
	// забрал бы и «Pattern Properties (Shift+Alt+P)».
	if(const size_t bracket = text.rfind(L" ("); bracket != std::wstring::npos && bracket > begin && text[end - 1] == L')'
		&& LookupExact(text.substr(begin, bracket - begin), result))
	{
		result.insert(0, text, 0, begin);
		result.append(text, bracket);
		return true;
	}
	if(LookupTemplate(text, result))
		return true;

	// Сообщение, собранное из нескольких строк
	if(text.find(L'\n') == std::wstring::npos)
		return false;
	bool any = false;
	result.clear();
	for(size_t pos = 0; pos <= text.size();)
	{
		size_t next = std::min(text.find(L'\n', pos), text.size());
		std::wstring line = text.substr(pos, next - pos), translated;
		if(line.size() > 1 && Translate(line, translated))
		{
			any = true;
			line = translated;
		}
		result += line;
		if(next < text.size())
			result += L'\n';
		pos = next + 1;
	}
	return any;
}


// Перевод для вызова Windows: живёт до конца вызова.
class Text
{
public:
	Text(const wchar_t *text)
		: m_text{text}
	{
		if(text && !IS_INTRESOURCE(text) && text != LPSTR_TEXTCALLBACKW && Translate(text, m_translation))
		{
			m_text = m_translation.c_str();
			Remember(m_translation);
		}
	}
	operator const wchar_t *() const { return m_text; }
	bool Changed() const { return !m_translation.empty(); }

private:
	std::wstring m_translation;
	const wchar_t *m_text;
};


// Подсказки хранят указатель и после вызова: строки складываются сюда по одному разу.
const wchar_t *Keep(const wchar_t *text)
{
	static std::unordered_map<std::wstring, std::wstring> kept;
	std::wstring translation;
	if(!text || IS_INTRESOURCE(text) || text == LPSTR_TEXTCALLBACKW || !Translate(text, translation))
		return nullptr;
	if(kept.size() > 4096)
		return nullptr;
	return kept.insert_or_assign(text, std::move(translation)).first->second.c_str();
}


enum class Control { Other, Label, Button, Dialog, Combo, ComboEx, List, Tabs };

Control KindOf(HWND window)
{
	wchar_t name[32] = {};
	::GetClassNameW(window, name, static_cast<int>(std::size(name)));
	if(!lstrcmpiW(name, L"Static")) return Control::Label;
	if(!lstrcmpiW(name, L"Button")) return Control::Button;
	if(!lstrcmpiW(name, L"#32770")) return Control::Dialog;
	if(!lstrcmpiW(name, L"ComboBox")) return Control::Combo;
	if(!lstrcmpiW(name, L"ComboBoxEx32")) return Control::ComboEx;
	if(!lstrcmpiW(name, L"ListBox")) return Control::List;
	if(!lstrcmpiW(name, L"SysTabControl32")) return Control::Tabs;
	return Control::Other;
}


bool HoldsStrings(HWND window)
{
	const auto style = ::GetWindowLongW(window, GWL_STYLE);
	switch(KindOf(window))
	{
	case Control::Combo: return !(style & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) || (style & CBS_HASSTRINGS);
	case Control::List: return !(style & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE)) || (style & LBS_HASSTRINGS);
	default: return false;
	}
}


using SetWindowTextFn = BOOL (WINAPI *)(HWND, LPCWSTR);
using SetDlgItemTextFn = BOOL (WINAPI *)(HWND, int, LPCWSTR);
using SendMessageFn = LRESULT (WINAPI *)(HWND, UINT, WPARAM, LPARAM);
using AppendMenuFn = BOOL (WINAPI *)(HMENU, UINT, UINT_PTR, LPCWSTR);
using InsertMenuFn = BOOL (WINAPI *)(HMENU, UINT, UINT, UINT_PTR, LPCWSTR);
using MenuItemInfoFn = BOOL (WINAPI *)(HMENU, UINT, BOOL, LPCMENUITEMINFOW);
using DrawTextFn = int (WINAPI *)(HDC, LPCWSTR, int, LPRECT, UINT);
using LoadMenuFn = HMENU (WINAPI *)(HINSTANCE, LPCWSTR);
using MessageBoxFn = int (WINAPI *)(HWND, LPCWSTR, LPCWSTR, UINT);
using CreateWindowExFn = HWND (WINAPI *)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);

SetWindowTextFn realSetWindowText = ::SetWindowTextW;
SetDlgItemTextFn realSetDlgItemText = ::SetDlgItemTextW;
SendMessageFn realSendMessage = ::SendMessageW;
AppendMenuFn realAppendMenu = ::AppendMenuW;
InsertMenuFn realInsertMenu = ::InsertMenuW;
InsertMenuFn realModifyMenu = ::ModifyMenuW;
MenuItemInfoFn realInsertMenuItem = ::InsertMenuItemW;
MenuItemInfoFn realSetMenuItemInfo = ::SetMenuItemInfoW;
LoadMenuFn realLoadMenu = ::LoadMenuW;
DrawTextFn realDrawText = ::DrawTextW;
MessageBoxFn realMessageBox = ::MessageBoxW;
CreateWindowExFn realCreateWindowEx = ::CreateWindowExW;


bool HasCaption(HWND window)
{
	const Control kind = KindOf(window);
	return kind == Control::Label || kind == Control::Button || kind == Control::Dialog;
}


BOOL WINAPI HookSetWindowText(HWND window, LPCWSTR text)
{
	return HasCaption(window) ? realSetWindowText(window, Text(text)) : realSetWindowText(window, text);
}


BOOL WINAPI HookSetDlgItemText(HWND dialog, int id, LPCWSTR text)
{
	const HWND window = ::GetDlgItem(dialog, id);
	return (window && HasCaption(window)) ? realSetDlgItemText(dialog, id, Text(text)) : realSetDlgItemText(dialog, id, text);
}


template <typename T>
LRESULT SendStruct(HWND window, UINT msg, WPARAM wParam, const T &source, wchar_t *T::*text, bool hasText)
{
	T copy = source;
	const Text translated(hasText ? source.*text : nullptr);
	if(translated.Changed())
		copy.*text = const_cast<wchar_t *>(static_cast<const wchar_t *>(translated));
	return realSendMessage(window, msg, wParam, reinterpret_cast<LPARAM>(&copy));
}


LRESULT WINAPI HookSendMessage(HWND window, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if(!lParam)
		return realSendMessage(window, msg, wParam, lParam);
	switch(msg)
	{
	case WM_SETTEXT:
		if(HasCaption(window))
			return realSendMessage(window, msg, wParam, reinterpret_cast<LPARAM>(static_cast<const wchar_t *>(Text(reinterpret_cast<LPCWSTR>(lParam)))));
		break;
	case CB_ADDSTRING:
	case CB_INSERTSTRING:
	case CB_FINDSTRING:
	case CB_FINDSTRINGEXACT:
	case CB_SELECTSTRING:
	case LB_ADDSTRING:
	case LB_INSERTSTRING:
	case LB_FINDSTRING:
	case LB_FINDSTRINGEXACT:
	case LB_SELECTSTRING:
		if(HoldsStrings(window))
			return realSendMessage(window, msg, wParam, reinterpret_cast<LPARAM>(static_cast<const wchar_t *>(Text(reinterpret_cast<LPCWSTR>(lParam)))));
		break;
	case CBEM_INSERTITEMW:
		if(KindOf(window) == Control::ComboEx)
		{
			const auto &item = *reinterpret_cast<const COMBOBOXEXITEMW *>(lParam);
			return SendStruct(window, msg, wParam, item, &COMBOBOXEXITEMW::pszText, (item.mask & CBEIF_TEXT) != 0);
		} else
		{
			// Тот же номер сообщения, что у SB_SETTEXTW
			static_assert(CBEM_INSERTITEMW == SB_SETTEXTW);
			wchar_t name[32] = {};
			::GetClassNameW(window, name, static_cast<int>(std::size(name)));
			if(!lstrcmpiW(name, STATUSCLASSNAMEW) && !(LOWORD(wParam) & SBT_OWNERDRAW))
				return realSendMessage(window, msg, wParam, reinterpret_cast<LPARAM>(static_cast<const wchar_t *>(Text(reinterpret_cast<LPCWSTR>(lParam)))));
		}
		break;
	case LVM_INSERTCOLUMNW:
	case LVM_SETCOLUMNW:
		{
			wchar_t name[32] = {};
			::GetClassNameW(window, name, static_cast<int>(std::size(name)));
			if(!lstrcmpiW(name, WC_LISTVIEWW))
			{
				const auto &column = *reinterpret_cast<const LVCOLUMNW *>(lParam);
				return SendStruct(window, msg, wParam, column, &LVCOLUMNW::pszText, (column.mask & LVCF_TEXT) != 0);
			}
		}
		break;
	case TCM_INSERTITEMW:
	case TCM_SETITEMW:
		if(KindOf(window) == Control::Tabs)
		{
			const auto &item = *reinterpret_cast<const TCITEMW *>(lParam);
			return SendStruct(window, msg, wParam, item, &TCITEMW::pszText, (item.mask & TCIF_TEXT) != 0);
		}
		break;
	case TTM_ADDTOOLW:
	case TTM_UPDATETIPTEXTW:
		{
			wchar_t name[32] = {};
			::GetClassNameW(window, name, static_cast<int>(std::size(name)));
			if(!lstrcmpiW(name, TOOLTIPS_CLASSW))
			{
				// Размер структуры зависит от версии: копировать её целиком нельзя
				auto &tool = *reinterpret_cast<TTTOOLINFOW *>(lParam);
				LPWSTR const original = tool.lpszText;
				const Text translated(original);
				if(translated.Changed())
					tool.lpszText = const_cast<wchar_t *>(static_cast<const wchar_t *>(translated));
				const LRESULT result = realSendMessage(window, msg, wParam, lParam);
				tool.lpszText = original;
				return result;
			}
		}
		break;
	}
	return realSendMessage(window, msg, wParam, lParam);
}


bool IsTextItem(UINT flags) { return !(flags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR)); }

BOOL WINAPI HookAppendMenu(HMENU menu, UINT flags, UINT_PTR id, LPCWSTR text)
{
	return IsTextItem(flags) ? realAppendMenu(menu, flags, id, Text(text)) : realAppendMenu(menu, flags, id, text);
}

BOOL WINAPI HookInsertMenu(HMENU menu, UINT position, UINT flags, UINT_PTR id, LPCWSTR text)
{
	return IsTextItem(flags) ? realInsertMenu(menu, position, flags, id, Text(text)) : realInsertMenu(menu, position, flags, id, text);
}

BOOL WINAPI HookModifyMenu(HMENU menu, UINT position, UINT flags, UINT_PTR id, LPCWSTR text)
{
	return IsTextItem(flags) ? realModifyMenu(menu, position, flags, id, Text(text)) : realModifyMenu(menu, position, flags, id, text);
}

BOOL CallMenuItem(MenuItemInfoFn function, HMENU menu, UINT item, BOOL byPosition, LPCMENUITEMINFOW info)
{
	const bool hasText = info && ((info->fMask & MIIM_STRING) || ((info->fMask & MIIM_TYPE) && !(info->fType & (MFT_BITMAP | MFT_OWNERDRAW | MFT_SEPARATOR))));
	const Text translated(hasText ? info->dwTypeData : nullptr);
	if(!translated.Changed())
		return function(menu, item, byPosition, info);
	MENUITEMINFOW copy = *info;
	copy.dwTypeData = const_cast<wchar_t *>(static_cast<const wchar_t *>(translated));
	return function(menu, item, byPosition, &copy);
}

BOOL WINAPI HookInsertMenuItem(HMENU menu, UINT item, BOOL byPosition, LPCMENUITEMINFOW info) { return CallMenuItem(realInsertMenuItem, menu, item, byPosition, info); }
BOOL WINAPI HookSetMenuItemInfo(HMENU menu, UINT item, BOOL byPosition, LPCMENUITEMINFOW info) { return CallMenuItem(realSetMenuItemInfo, menu, item, byPosition, info); }


void TranslateMenu(HMENU menu)
{
	const int count = ::GetMenuItemCount(menu);
	for(int i = 0; i < count; i++)
	{
		wchar_t text[256] = {};
		MENUITEMINFOW info{sizeof(info)};
		info.fMask = MIIM_STRING | MIIM_SUBMENU;
		info.dwTypeData = text;
		info.cch = static_cast<UINT>(std::size(text));
		if(!::GetMenuItemInfoW(menu, i, TRUE, &info))
			continue;
		if(info.hSubMenu)
			TranslateMenu(info.hSubMenu);
		if(const Text translated(text); translated.Changed())
		{
			MENUITEMINFOW change{sizeof(change)};
			change.fMask = MIIM_STRING;
			change.dwTypeData = const_cast<wchar_t *>(static_cast<const wchar_t *>(translated));
			realSetMenuItemInfo(menu, i, TRUE, &change);
		}
	}
}

HMENU WINAPI HookLoadMenu(HINSTANCE instance, LPCWSTR name)
{
	const HMENU menu = realLoadMenu(instance, name);
	if(menu)
		TranslateMenu(menu);
	return menu;
}


int WINAPI HookMessageBox(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type)
{
	return realMessageBox(owner, Text(text), Text(caption), type);
}


HWND WINAPI HookCreateWindowEx(DWORD exStyle, LPCWSTR className, LPCWSTR text, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE instance, LPVOID param)
{
	if(text && className && !IS_INTRESOURCE(className) && (!lstrcmpiW(className, L"Button") || !lstrcmpiW(className, L"Static")))
		return realCreateWindowEx(exStyle, className, Text(text), style, x, y, w, h, parent, menu, instance, param);
	return realCreateWindowEx(exStyle, className, text, style, x, y, w, h, parent, menu, instance, param);
}


SIZE MeasureCaption(HWND window, const wchar_t *text, HFONT font, int wrapWidth = 0)
{
	SIZE size{};
	const HDC dc = ::GetDC(window);
	const HGDIOBJ old = ::SelectObject(dc, font);
	RECT rect{0, 0, wrapWidth, 0};
	::DrawTextW(dc, text, -1, &rect, DT_CALCRECT | (wrapWidth ? DT_WORDBREAK : DT_SINGLELINE));
	size = {rect.right, rect.bottom};
	::SelectObject(dc, old);
	::ReleaseDC(window, dc);
	return size;
}


// Перевод часто длиннее английского текста. Шрифт при этом не меняется: место берётся
// у соседей. Порядок: пустое место рядом, поле ввода справа (вся его колонка сразу),
// вторая строка. Что не вошло и так, сокращается в словаре.
struct Caption
{
	enum Kind { None, Label, Box, Push, Group } kind = None;
	int extra = 0;         // Ширина галочки или полей кнопки
	bool toLeft = false;   // Прижата вправо: растёт влево
	bool canWrap = false;
};

Caption CaptionOf(HWND window)
{
	Caption caption;
	const Control kind = KindOf(window);
	const auto style = ::GetWindowLongW(window, GWL_STYLE);
	if(kind == Control::Label)
	{
		const auto type = style & SS_TYPEMASK;
		if(type != SS_LEFT && type != SS_RIGHT && type != SS_CENTER && type != SS_LEFTNOWORDWRAP && type != SS_SIMPLE)
			return caption;
		caption.kind = Caption::Label;
		caption.extra = 1;
		caption.toLeft = type == SS_RIGHT;
		caption.canWrap = type == SS_LEFT || type == SS_RIGHT || type == SS_CENTER;
	} else if(kind == Control::Button)
	{
		const auto type = style & BS_TYPEMASK;
		if(type == BS_OWNERDRAW || (style & (BS_ICON | BS_BITMAP)))
			return caption;
		if(type == BS_GROUPBOX)
		{
			caption.kind = Caption::Group;
			caption.extra = 14;
		} else if(type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON || (style & BS_PUSHLIKE))
		{
			caption.kind = Caption::Push;
			caption.extra = 10;
		} else
		{
			caption.kind = Caption::Box;
			caption.extra = ::GetSystemMetrics(SM_CXMENUCHECK) + 6;
		}
	}
	return caption;
}

RECT PlaceOf(HWND window, HWND parent)
{
	RECT rect{};
	::GetWindowRect(window, &rect);
	::MapWindowPoints(nullptr, parent, reinterpret_cast<POINT *>(&rect), 2);
	return rect;
}

void Place(HWND window, const RECT &rect)
{
	::SetWindowPos(window, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

bool SameRow(const RECT &a, const RECT &b) { return a.bottom > b.top + 1 && a.top < b.bottom - 1; }

// Соседи надписи: что стоит вокруг неё в том же окне.
struct Space
{
	int left = 0, right = 0, bottom = 0;
	HWND next = nullptr;  // Ближайшее окно справа в той же строке
};

Space SpaceAround(HWND window, HWND parent, const RECT &rect)
{
	RECT client{};
	::GetClientRect(parent, &client);
	Space space{client.left + 2, client.right - 2, client.bottom - 2, nullptr};
	for(HWND other = ::GetWindow(parent, GW_CHILD); other; other = ::GetWindow(other, GW_HWNDNEXT))
	{
		if(other == window || !(::GetWindowLongW(other, GWL_STYLE) & WS_VISIBLE))
			continue;
		const RECT r = PlaceOf(other, parent);
		if(r.left <= rect.left && r.right >= rect.right && r.top <= rect.top && r.bottom >= rect.bottom)
		{
			// Рамка группы вокруг
			space.left = std::max(space.left, static_cast<int>(r.left) + 4);
			space.right = std::min(space.right, static_cast<int>(r.right) - 4);
			space.bottom = std::min(space.bottom, static_cast<int>(r.bottom) - 3);
			continue;
		}
		if(SameRow(r, rect))
		{
			// Соседи иногда немного перекрываются уже в ресурсах
			const int overlap = (rect.right - rect.left) / 4;
			if(r.left >= rect.right - overlap)
			{
				if(r.left - 2 < space.right)
				{
					space.right = r.left - 2;
					space.next = other;
				}
			} else if(r.right <= rect.left + overlap)
			{
				space.left = std::max(space.left, static_cast<int>(r.right) + 2);
			}
		} else if(r.top >= rect.bottom - 1 && r.left < rect.right && r.right > rect.left)
		{
			space.bottom = std::min(space.bottom, static_cast<int>(r.top) - 1);
		}
	}
	return space;
}

bool IsField(HWND window)
{
	wchar_t name[32] = {};
	::GetClassNameW(window, name, static_cast<int>(std::size(name)));
	return !lstrcmpiW(name, L"Edit") || !lstrcmpiW(name, L"ComboBox") || !lstrcmpiW(name, TRACKBAR_CLASSW);
}

// Поле справа уступает место: левый край сдвигается у всей колонки полей.
int ShiftFields(HWND field, HWND parent, int wanted)
{
	const int edge = PlaceOf(field, parent).left;
	std::vector<HWND> column;
	for(HWND other = ::GetWindow(parent, GW_CHILD); other; other = ::GetWindow(other, GW_HWNDNEXT))
	{
		if(!(::GetWindowLongW(other, GWL_STYLE) & WS_VISIBLE) || !IsField(other))
			continue;
		const RECT r = PlaceOf(other, parent);
		if(std::abs(static_cast<int>(r.left) - edge) > 1)
			continue;
		const int width = r.right - r.left;
		wanted = std::min(wanted, std::max(0, std::min(width / 3, width - 40)));
		column.push_back(other);
	}
	if(wanted <= 0)
		return 0;
	for(const HWND other : column)
	{
		RECT r = PlaceOf(other, parent);
		// Высота выпадающего списка задаётся вместе с самим списком
		if(RECT dropped{}; KindOf(other) == Control::Combo && realSendMessage(other, CB_GETDROPPEDCONTROLRECT, 0, reinterpret_cast<LPARAM>(&dropped)))
			r.bottom = r.top + std::max(r.bottom - r.top, dropped.bottom - dropped.top);
		r.left += wanted;
		Place(other, r);
	}
	return wanted;
}

// Двоеточие и многоточие в конце могли прийти из программы, а не из словаря.
bool ShortForm(const std::wstring &text, std::wstring &result)
{
	const size_t end = text.find_last_not_of(L".: ") + 1;
	for(const size_t length : {text.size(), end})
	{
		if(const auto found = shortForms.find(text.substr(0, length)); found != shortForms.end())
		{
			result = found->second + text.substr(length);
			return true;
		}
	}
	return false;
}


// true — надпись поместилась
bool FitCaption(HWND window, bool moveNeighbours, bool wrap)
{
	const Caption caption = CaptionOf(window);
	if(caption.kind == Caption::None)
		return true;
	wchar_t text[1024] = {};
	if(!::GetWindowTextW(window, text, static_cast<int>(std::size(text))) || !drawnTexts.count(text))
		return true;
	const HWND parent = ::GetParent(window);
	const HFONT font = reinterpret_cast<HFONT>(realSendMessage(window, WM_GETFONT, 0, 0));
	const SIZE size = MeasureCaption(window, text, font);
	const int need = size.cx + caption.extra, line = size.cy;
	RECT rect = PlaceOf(window, parent);
	const auto width = [&]() { return static_cast<int>(rect.right - rect.left); };
	if(caption.kind == Caption::Group)
		return need <= width();
	const int seen = std::min(width(), SpaceAround(window, parent, rect).right + 2 - static_cast<int>(rect.left));
	if(need <= seen)
		return true;
	if(rect.bottom - rect.top >= line * 2 && caption.kind != Caption::Push)
	{
		// Уже многострочная: не хватает только высоты
		const int height = MeasureCaption(window, text, font, width() - caption.extra).cy;
		if(height <= rect.bottom - rect.top || !caption.canWrap)
			return true;
		rect.bottom = std::max(static_cast<int>(rect.bottom), std::min(static_cast<int>(rect.top) + height, SpaceAround(window, parent, rect).bottom));
		Place(window, rect);
		return rect.bottom - rect.top >= height;
	}
	Space space = SpaceAround(window, parent, rect);
	if(caption.kind == Caption::Push)
	{
		// Кнопки одной колонки остаются одной ширины
		std::vector<HWND> column;
		int left = space.left, right = space.right;
		for(HWND other = ::GetWindow(parent, GW_CHILD); other; other = ::GetWindow(other, GW_HWNDNEXT))
		{
			if(!(::GetWindowLongW(other, GWL_STYLE) & WS_VISIBLE) || CaptionOf(other).kind != Caption::Push)
				continue;
			const RECT r = PlaceOf(other, parent);
			if(r.left != rect.left || r.right != rect.right)
				continue;
			Space around = SpaceAround(other, parent, r);
			if(const int lacking = need + 4 - (around.right - static_cast<int>(r.left)); moveNeighbours && lacking > 0 && around.next && IsField(around.next))
				around.right += ShiftFields(around.next, parent, lacking);
			left = std::max(left, around.left);
			right = std::min(right, around.right);
			column.push_back(other);
		}
		// Между кнопками и у края окна остаётся просвет
		left = std::min(left + 4, static_cast<int>(rect.left));
		right = std::max(right - 4, static_cast<int>(rect.right));
		const int missing = need - width();
		const int toRight = std::min(missing, right - static_cast<int>(rect.right));
		const int toLeft = std::min(missing - toRight, static_cast<int>(rect.left) - left);
		for(const HWND other : column)
		{
			RECT r = PlaceOf(other, parent);
			r.left -= toLeft;
			r.right += toRight;
			Place(other, r);
		}
		return missing <= toLeft + toRight + 4;
	}
	if(caption.toLeft)
	{
		rect.left = std::min(static_cast<int>(rect.left), std::max(space.left, static_cast<int>(rect.right) - need));
	} else
	{
		if(moveNeighbours && space.next && space.right - rect.left < need && IsField(space.next))
			space.right += ShiftFields(space.next, parent, need - (space.right - rect.left));
		rect.right = std::max(static_cast<int>(rect.right), std::min(space.right, static_cast<int>(rect.left) + need));
	}
	if(wrap && need > width() && caption.canWrap && std::wcschr(text, L' '))
	{
		// Вторая строка: вниз, пока есть место, остальное вверх
		const int height = MeasureCaption(window, text, font, width() - caption.extra).cy;
		const Space around = SpaceAround(window, parent, rect);
		if(rect.top + height < around.bottom)
		{
			if(const auto style = ::GetWindowLongW(window, GWL_STYLE); KindOf(window) == Control::Label && (style & SS_CENTERIMAGE))
			{
				// Посередине рисуется только одна строка: две ставим вокруг прежней середины сами
				::SetWindowLongW(window, GWL_STYLE, style & ~SS_CENTERIMAGE);
				rect.top -= std::max(0, (height - static_cast<int>(rect.bottom - rect.top)) / 2);
			}
			rect.bottom = rect.top + height;
			Place(window, rect);
			return true;
		}
	}
	Place(window, rect);
	return need <= std::min(width(), space.right + 2 - static_cast<int>(rect.left)) + 1;
}


// Надпись, которой размер задал код окна: ничего не двигаем, только выбираем вариант.
std::unordered_map<HWND, std::pair<std::wstring, std::wstring>> shortened;  // Окно: полный и короткий тексты

void ChooseForm(HWND window)
{
	const Caption caption = CaptionOf(window);
	RECT client{};
	::GetClientRect(window, &client);
	if(caption.kind == Caption::None || client.right < 8)
		return;
	wchar_t text[1024] = {};
	if(!::GetWindowTextW(window, text, static_cast<int>(std::size(text))) || !drawnTexts.count(text))
		return;
	std::wstring full = text, brief;
	const auto old = shortened.find(window);
	if(old != shortened.end() && old->second.second == full)
		full = old->second.first;
	if(!ShortForm(full, brief))
		return;
	const HFONT font = reinterpret_cast<HFONT>(realSendMessage(window, WM_GETFONT, 0, 0));
	const SIZE size = MeasureCaption(window, full.c_str(), font);
	const bool fits = size.cx + (caption.kind == Caption::Push ? 6 : caption.extra) <= client.right
		|| (caption.canWrap && client.bottom >= size.cy * 2);
	const std::wstring &wanted = fits ? full : brief;
	if(!fits)
	{
		Remember(brief);
		if(shortened.size() < 4096)
			shortened.insert_or_assign(window, std::make_pair(full, brief));
	}
	if(wanted != text)
		realSetWindowText(window, wanted.c_str());
}


// Перемещение и смена текста снова приходят в OnMessageDone.
void Fit(HWND window, bool inDialog)
{
	static bool busy = false;
	if(busy)
		return;
	busy = true;
	// Сначала место рядом, потом короткий вариант, потом вторая строка
	if(!inDialog)
	{
		ChooseForm(window);
	} else if(!FitCaption(window, true, false))
	{
		wchar_t text[1024] = {};
		::GetWindowTextW(window, text, static_cast<int>(std::size(text)));
		if(std::wstring brief; ShortForm(text, brief))
		{
			Remember(brief);
			realSetWindowText(window, brief.c_str());
			FitCaption(window, true, true);
		} else
		{
			FitCaption(window, false, true);
		}
	}
	busy = false;
}


// Текст, который окно рисует само: вместо «…» — короткий вариант перевода.
int WINAPI HookDrawText(HDC dc, LPCWSTR text, int length, LPRECT rect, UINT format)
{
	if(text && rect && (format & DT_END_ELLIPSIS) && (format & DT_SINGLELINE) && !(format & (DT_CALCRECT | DT_MODIFYSTRING)))
	{
		const std::wstring string = (length < 0) ? std::wstring(text) : std::wstring(text, length);
		std::wstring brief;
		if(drawnTexts.count(string) && ShortForm(string, brief))
		{
			RECT size{};
			realDrawText(dc, text, length, &size, (format & DT_NOPREFIX) | DT_CALCRECT | DT_SINGLELINE);
			if(size.right > rect->right - rect->left)
				return realDrawText(dc, brief.c_str(), static_cast<int>(brief.size()), rect, format);
		}
	}
	return realDrawText(dc, text, length, rect, format);
}


void TranslateWindow(HWND window)
{
	const Control kind = KindOf(window);
	if(kind == Control::Tabs)
	{
		// Вкладки окна настроек создаёт сама comctl32
		const int count = static_cast<int>(realSendMessage(window, TCM_GETITEMCOUNT, 0, 0));
		for(int i = 0; i < count; i++)
		{
			wchar_t text[128] = {};
			TCITEMW item{};
			item.mask = TCIF_TEXT;
			item.pszText = text;
			item.cchTextMax = static_cast<int>(std::size(text));
			if(realSendMessage(window, TCM_GETITEMW, i, reinterpret_cast<LPARAM>(&item)))
				HookSendMessage(window, TCM_SETITEMW, i, reinterpret_cast<LPARAM>(&item));
		}
		return;
	}
	if(kind != Control::Label && kind != Control::Button && kind != Control::Dialog)
		return;
	wchar_t text[2048] = {};
	if(::GetWindowTextW(window, text, static_cast<int>(std::size(text))))
	{
		if(const Text translated(text); translated.Changed())
		{
			Remember(std::wstring(static_cast<const wchar_t *>(translated)));
			realSetWindowText(window, translated);
		}
	}
}


// Кнопки окна со вкладками создаёт comctl32 на языке Windows: возвращаем им английский исходник
void ResetSheetButtons(HWND dialog)
{
	constexpr int applyNow = 0x3021, tabControl = 0x3020;
	const HWND apply = ::GetDlgItem(dialog, applyNow), tabs = ::GetDlgItem(dialog, tabControl);
	if(!apply || !tabs || KindOf(apply) != Control::Button || KindOf(tabs) != Control::Tabs)
		return;
	realSetWindowText(apply, L"&Apply");
	if(const HWND cancel = ::GetDlgItem(dialog, IDCANCEL))
		realSetWindowText(cancel, L"Cancel");
	if(const HWND help = ::GetDlgItem(dialog, IDHELP))
		realSetWindowText(help, L"Help");
}


void TranslateDialog(HWND dialog)
{
	ResetSheetButtons(dialog);
	if(!active)
		return;
	TranslateWindow(dialog);
	::EnumChildWindows(dialog, [](HWND child, LPARAM) -> BOOL { TranslateWindow(child); return TRUE; }, 0);
	::EnumChildWindows(dialog, [](HWND child, LPARAM) -> BOOL { Fit(child, true); return TRUE; }, 0);
}


LRESULT CALLBACK OnMessageDone(int code, WPARAM wParam, LPARAM lParam)
{
	if(code >= 0)
	{
		const auto &message = *reinterpret_cast<const CWPRETSTRUCT *>(lParam);
		if(message.message == WM_INITDIALOG)
		{
			TranslateDialog(message.hwnd);
		} else if(!active)
		{
			// Английский: дальше переводить нечего
		} else if(message.message == WM_SETTEXT || message.message == WM_SETFONT || message.message == WM_SIZE)
		{
			// Надписи вне диалогов и те, что меняются на ходу
			Fit(message.hwnd, false);
		} else if(message.message == WM_NCDESTROY && !shortened.empty())
		{
			shortened.erase(message.hwnd);
		} else if(message.message == WM_NOTIFY && message.lParam && reinterpret_cast<const NMHDR *>(message.lParam)->code == TTN_GETDISPINFOW)
		{
			auto &info = *reinterpret_cast<NMTTDISPINFOW *>(message.lParam);
			if(const wchar_t *translated = Keep(info.lpszText))
			{
				info.lpszText = const_cast<wchar_t *>(translated);
				info.hinst = nullptr;
			}
		}
	}
	return ::CallNextHookEx(windowHook, code, wParam, lParam);
}


std::wstring Unescape(std::wstring_view text)
{
	std::wstring result;
	for(size_t i = 0; i < text.size(); i++)
	{
		if(text[i] == L'\\' && i + 1 < text.size() && (text[i + 1] == L'n' || text[i + 1] == L't' || text[i + 1] == L'r' || text[i + 1] == L'\\'))
		{
			i++;
			result += (text[i] == L'n') ? L'\n' : (text[i] == L't') ? L'\t' : (text[i] == L'r') ? L'\r' : L'\\';
		} else
		{
			result += text[i];
		}
	}
	return result;
}


void AddEntry(const std::wstring &source, const std::wstring &translation)
{
	Template entry;
	size_t pos = 0;
	for(size_t next = source.find(L'{'); next != std::wstring::npos; next = source.find(L'{', next + 1))
	{
		const bool nested = source.compare(next, 3, L"{!}") == 0;
		if(!nested && source.compare(next, 2, L"{}") != 0)
			continue;
		entry.parts.push_back(source.substr(pos, next - pos));
		entry.nested.push_back(nested);
		pos = next + (nested ? 3 : 2);
	}
	if(entry.parts.empty())
	{
		// Ищут без знака &, какой бы ни была запись в словаре
		dictionary.emplace(StripMnemonic(source), translation);
		return;
	}
	entry.translation = translation;
	entry.parts.push_back(source.substr(pos));
	const wchar_t key = entry.parts.front().empty() ? L'\0' : entry.parts.front().front();
	templates[key].push_back(std::move(entry));
}


bool Load(WORD resource)
{
	const HINSTANCE instance = AfxGetInstanceHandle();
	const HRSRC info = ::FindResource(instance, MAKEINTRESOURCE(resource), RT_RCDATA);
	const HGLOBAL data = info ? ::LoadResource(instance, info) : nullptr;
	const char *bytes = data ? static_cast<const char *>(::LockResource(data)) : nullptr;
	if(!bytes)
		return false;
	const int size = static_cast<int>(::SizeofResource(instance, info));
	std::wstring text(::MultiByteToWideChar(CP_UTF8, 0, bytes, size, nullptr, 0), L'\0');
	::MultiByteToWideChar(CP_UTF8, 0, bytes, size, text.data(), static_cast<int>(text.size()));
	std::wstring source;
	for(size_t pos = 0; pos < text.size();)
	{
		const size_t next = std::min(text.find(L'\n', pos), text.size());
		std::wstring_view line = std::wstring_view(text).substr(pos, next - pos);
		pos = next + 1;
		if(!line.empty() && line.back() == L'\r')
			line.remove_suffix(1);
		if(line.empty() || line.front() == L'#')
			continue;
		if(line.front() != L'\t')
		{
			source = Unescape(line);
		} else if(line.size() > 1 && line[1] == L'\t')
		{
			if(const auto full = dictionary.find(source); full != dictionary.end())
				shortForms.insert_or_assign(full->second, Unescape(line.substr(2)));
		} else if(!source.empty())
		{
			AddEntry(source, Unescape(line.substr(1)));
		}
	}
	// Из подходящих шаблонов нужен самый подробный
	for(auto &[key, list] : templates)
	{
		std::stable_sort(list.begin(), list.end(), [](const Template &a, const Template &b)
		{
			const auto letters = [](const Template &t) { size_t n = 0; for(const auto &part : t.parts) n += part.size(); return n; };
			return letters(a) > letters(b);
		});
	}
	return !dictionary.empty();
}

#endif // UNICODE

}  // namespace


mpt::span<const Language> Languages() { return mpt::as_span(languages); }


void Initialize(const CString &code)
{
#ifdef UNICODE
	WORD resource = 0;
	for(const auto &language : languages)
	{
		if(!code.CompareNoCase(language.code))
			resource = language.resource;
	}
	active = resource && Load(resource);
	windowHook = ::SetWindowsHookExW(WH_CALLWNDPROCRET, OnMessageDone, nullptr, ::GetCurrentThreadId());
	if(!active)
		return;
	const auto patch = [](const char *function, auto hook, auto &original) { PatchImport("user32.dll", function, reinterpret_cast<void *>(hook), original); };
	patch("SetWindowTextW", HookSetWindowText, realSetWindowText);
	patch("SetDlgItemTextW", HookSetDlgItemText, realSetDlgItemText);
	patch("SendMessageW", HookSendMessage, realSendMessage);
	patch("AppendMenuW", HookAppendMenu, realAppendMenu);
	patch("InsertMenuW", HookInsertMenu, realInsertMenu);
	patch("ModifyMenuW", HookModifyMenu, realModifyMenu);
	patch("InsertMenuItemW", HookInsertMenuItem, realInsertMenuItem);
	patch("SetMenuItemInfoW", HookSetMenuItemInfo, realSetMenuItemInfo);
	patch("LoadMenuW", HookLoadMenu, realLoadMenu);
	patch("MessageBoxW", HookMessageBox, realMessageBox);
	patch("CreateWindowExW", HookCreateWindowEx, realCreateWindowEx);
	patch("DrawTextW", HookDrawText, realDrawText);
#ifdef OPENFMT_QT
	// Списки и шапки таблиц новая оболочка рисует сама
	QS_SetShortForm([](const wchar_t *text, wchar_t *out, int size) -> int
	{
		std::wstring brief;
		if(!drawnTexts.count(text) || !ShortForm(text, brief) || brief.size() >= static_cast<size_t>(size))
			return 0;
		::lstrcpynW(out, brief.c_str(), size);
		return static_cast<int>(brief.size());
	});
#endif
#else
	MPT_UNREFERENCED_PARAMETER(code);
#endif
}


bool Active()
{
#ifdef UNICODE
	return active;
#else
	return false;
#endif
}


CString Tr(const CString &text)
{
#ifdef UNICODE
	std::wstring translation;
	if(active && Translate(std::wstring_view(text.GetString(), text.GetLength()), translation))
	{
		Remember(translation);
		return CString(translation.c_str(), static_cast<int>(translation.size()));
	}
#endif
	return text;
}

}  // namespace Lang

OPENMPT_NAMESPACE_END
