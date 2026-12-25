/*
 * access.cpp
 * ----------
 * Purpose: What a screen reader hears: names, values, states and items of the windows.
 * Notes  : Controls are asked with the same messages the proxies of Windows use, so they know nothing about it.
 *          Windows itself asks a few questions even when no screen reader is running, so everything here has to be cheap.
 * Authors: OpenFMT
 */

#include "controls.h"
#include "../accessible.h"

#include <QtGui/QAccessible>
#include <QtWidgets/QAccessibleWidget>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/private/qaccessiblewidgets_p.h>
#include <QtWidgets/private/simplewidgets_p.h>
#include <QtGui/private/qaccessiblecache_p.h>

#include <uiautomation.h>

#include <optional>

namespace qs
{

namespace
{

enum class Kind { Window, Button, Text, Edit, Combo, List, Report, Tree, Tabs, Slider, Spin, Progress, Tools, Status, Links, Scroll, Header, Tip };

Kind KindOf(const Win &win)
{
	static constexpr std::pair<const wchar_t *, Kind> names[] =
	{
		{WC_BUTTONW, Kind::Button}, {WC_STATICW, Kind::Text}, {WC_EDITW, Kind::Edit}, {WC_COMBOBOXW, Kind::Combo}, {WC_COMBOBOXEXW, Kind::Combo},
		{WC_LISTBOXW, Kind::List}, {WC_LISTVIEWW, Kind::Report}, {WC_TREEVIEWW, Kind::Tree}, {WC_TABCONTROLW, Kind::Tabs},
		{TRACKBAR_CLASSW, Kind::Slider}, {UPDOWN_CLASSW, Kind::Spin}, {PROGRESS_CLASSW, Kind::Progress}, {TOOLBARCLASSNAMEW, Kind::Tools},
		{STATUSCLASSNAMEW, Kind::Status}, {WC_LINK, Kind::Links}, {WC_SCROLLBARW, Kind::Scroll}, {WC_HEADERW, Kind::Header}, {TOOLTIPS_CLASSW, Kind::Tip},
	};
	for(const auto &[name, kind] : names)
	{
		if(ClassIs(&win, name))
			return kind;
	}
	return Kind::Window;
}

LRESULT Ask(const Win &win, UINT message, WPARAM wParam = 0, LPARAM lParam = 0) { return QS_SendMessage(win.hwnd, message, wParam, lParam); }
template <typename T>
LRESULT Ask(const Win &win, UINT message, WPARAM wParam, T *data) { return QS_SendMessage(win.hwnd, message, wParam, reinterpret_cast<LPARAM>(data)); }

// Что велит прочитать сама программа (CWnd::get_accName и соседи)
struct Given
{
	QString name, value, description;
};
Given AskProgram(const Win &win)
{
	AccessibleText answer;
	QS_SendMessage(win.hwnd, WM_GETOBJECT, reinterpret_cast<WPARAM>(&answer), OBJID_OPENFMT_TEXT);
	const auto take = [](BSTR text)
	{
		const QString result = S(text);
		::SysFreeString(text);
		return result;
	};
	return {take(answer.name), take(answer.value), take(answer.description)};
}

// От чьего имени спрашивать текст подсказок: программа поднимает спросившее окно наверх
HWND Asker()
{
	static HWND tip = nullptr;
	if(!W(tip))
		tip = QS_CreateWindowEx(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
	return tip;
}

QString TipOf(const Win &win)
{
	if(!win.parent)
		return {};
	return S(AskTip(Asker(), win.parent->hwnd, reinterpret_cast<UINT_PTR>(win.hwnd), TTF_IDISHWND)).trimmed();
}

bool IsGroup(const Win &win, Kind kind) { return kind == Kind::Button && (win.style & BS_TYPEMASK) == BS_GROUPBOX; }

bool IsPicture(const Win &win)
{
	switch(win.style & SS_TYPEMASK)
	{
	case SS_LEFT: case SS_CENTER: case SS_RIGHT: case SS_SIMPLE: case SS_LEFTNOWORDWRAP: return false;
	}
	return true;
}

QString Plain(const std::wstring &text) { return S(StripMnemonic(text)).trimmed(); }

// Подпись: ближайшая надпись или рамка группы выше по порядку. Между ними может стоять то, куда клавишей Tab
// не попасть (ползунок и число справа от него подписаны одинаково), но не другое поле
const Win *LabelOf(const Win &win)
{
	if(!win.parent)
		return nullptr;
	const auto &all = win.parent->children;
	auto at = std::find(all.begin(), all.end(), &win);
	while(at != all.begin())
	{
		const Win &before = **--at;
		if(!before.Visible())
			continue;
		const Kind kind = KindOf(before);
		if(IsGroup(before, kind))
			return Plain(before.text).isEmpty() ? nullptr : &before;
		if(kind == Kind::Text && !IsPicture(before) && !Plain(before.text).isEmpty())
			return &before;
		if(before.style & WS_TABSTOP)
			return nullptr;
	}
	return nullptr;
}

QString WithoutTags(const QString &text)
{
	QString result;
	bool tag = false;
	for(const QChar ch : text)
	{
		if(ch == u'<')
			tag = true;
		else if(ch == u'>')
			tag = false;
		else if(!tag)
			result += ch;
	}
	return result.trimmed();
}

QString NameOf(const Win &win, Kind kind)
{
	if(const QString own = AskProgram(win).name; !own.isEmpty())
		return own;
	switch(kind)
	{
	case Kind::Button: case Kind::Text:
		if(const QString text = Plain(win.text); !text.isEmpty() && !(kind == Kind::Text && IsPicture(win)))
			return text;
		if(kind == Kind::Text || IsGroup(win, kind))
			return {};
		return TipOf(win);
	case Kind::Links: return WithoutTags(S(win.text));
	case Kind::Window: return win.Child() ? S(win.text).trimmed() : QString();  // заголовок читает само окно верхнего уровня
	case Kind::Tools:
		if(!ClassIs(win.parent, L"#32770"))
			return S(win.text).trimmed();  // в шаблонах диалогов вместо имени стоит заготовка вроде Toolbar1
		break;
	case Kind::Status: case Kind::Tip: return {};
	case Kind::Spin:
		if(const Win *buddy = W(reinterpret_cast<HWND>(Ask(win, UDM_GETBUDDY))); buddy && LabelOf(*buddy))
			return Plain(LabelOf(*buddy)->text);
		return {};
	}
	if(const Win *label = LabelOf(win))
		return Plain(label->text);
	return TipOf(win);
}

QString ComboText(const Win &win)
{
	std::wstring text(1024, L'\0');
	text.resize(static_cast<size_t>(std::max(0, QS_GetWindowText(win.hwnd, text.data(), static_cast<int>(text.size())))));
	return S(text).trimmed();
}

QString ValueOf(const Win &win, Kind kind)
{
	if(const QString own = AskProgram(win).value; !own.isEmpty())
		return own;
	return kind == Kind::Combo ? ComboText(win) : QString();
}

QAccessible::Role RoleOf(const Win &win, Kind kind)
{
	switch(kind)
	{
	case Kind::Button:
		switch(win.style & BS_TYPEMASK)
		{
		case BS_CHECKBOX: case BS_AUTOCHECKBOX: case BS_3STATE: case BS_AUTO3STATE: return QAccessible::CheckBox;
		case BS_RADIOBUTTON: case BS_AUTORADIOBUTTON: return QAccessible::RadioButton;
		case BS_GROUPBOX: return QAccessible::Grouping;
		case BS_SPLITBUTTON: case BS_DEFSPLITBUTTON: return QAccessible::ButtonDropDown;
		}
		return QAccessible::Button;
	case Kind::Text: return IsPicture(win) ? QAccessible::Graphic : QAccessible::StaticText;
	case Kind::Edit: return QAccessible::EditableText;
	case Kind::Combo: return QAccessible::ComboBox;
	case Kind::List: case Kind::Report: return QAccessible::List;
	case Kind::Tree: return QAccessible::Tree;
	case Kind::Tabs: return QAccessible::PageTabList;
	case Kind::Slider: return QAccessible::Slider;
	case Kind::Spin: return QAccessible::SpinBox;
	case Kind::Progress: return QAccessible::ProgressBar;
	case Kind::Tools: return QAccessible::ToolBar;
	case Kind::Status: return QAccessible::StatusBar;
	case Kind::Links: return QAccessible::Link;
	case Kind::Scroll: return QAccessible::ScrollBar;
	case Kind::Header: return QAccessible::ColumnHeader;
	case Kind::Tip: return QAccessible::ToolTip;
	}
	return QAccessible::Pane;
}

QAccessible::State StateOf(const Win &win, Kind kind)
{
	QAccessible::State state;
	bool enabled = true;
	for(const Win *at = &win; at; at = at->parent)
		enabled = enabled && at->Enabled();
	state.disabled = !enabled;
	state.invisible = !win.Shown();
	state.focused = G().focus == &win;
	switch(kind)
	{
	case Kind::Button:
	{
		const DWORD type = win.style & BS_TYPEMASK;
		state.focusable = enabled && type != BS_GROUPBOX;
		state.defaultButton = type == BS_DEFPUSHBUTTON;
		state.pressed = (Ask(win, BM_GETSTATE) & BST_PUSHED) != 0;
		if(const QAccessible::Role role = RoleOf(win, kind); role == QAccessible::CheckBox || role == QAccessible::RadioButton)
		{
			const LRESULT check = Ask(win, BM_GETCHECK);
			state.checkable = true;
			state.checked = check != BST_UNCHECKED;
			state.checkStateMixed = check == BST_INDETERMINATE;
		}
		break;
	}
	case Kind::Text: case Kind::Status: case Kind::Progress: case Kind::Spin: case Kind::Header: case Kind::Tip: case Kind::Tools: case Kind::Scroll:
		break;
	case Kind::Combo:
		state.focusable = enabled;
		state.hasPopup = state.expandable = true;
		state.expanded = Ask(win, CB_GETDROPPEDSTATE) != 0;
		state.collapsed = !state.expanded;
		state.editable = (win.style & 3) != CBS_DROPDOWNLIST;
		break;
	case Kind::Report: case Kind::List:
		state.focusable = enabled;
		state.multiSelectable = kind == Kind::Report ? !(win.style & LVS_SINGLESEL) : (win.style & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL)) != 0;
		break;
	case Kind::Window:
		state.focusable = enabled && ((win.style & WS_TABSTOP) || state.focused);
		break;
	default:
		state.focusable = enabled;
	}
	return state;
}

/////////////////////////////////////////////////////////////////////////////
// Пункты: строки списков, узлы деревьев, вкладки, кнопки панелей

using Key = LONG_PTR;  // номер, у дерева — HTREEITEM

struct Facts
{
	QString name;
	QRect rect;  // в рабочей области
	QAccessible::Role role = QAccessible::ListItem;
	QAccessible::State state;
};

HTREEITEM Node(Key key) { return reinterpret_cast<HTREEITEM>(key); }
Key Near(const Win &win, UINT which, Key key) { return static_cast<Key>(Ask(win, TVM_GETNEXTITEM, which, static_cast<LPARAM>(key))); }

int CountOf(const Win &win, Kind kind)
{
	switch(kind)
	{
	case Kind::List: return static_cast<int>(std::max<LRESULT>(0, Ask(win, LB_GETCOUNT)));
	case Kind::Report: return static_cast<int>(Ask(win, LVM_GETITEMCOUNT));
	case Kind::Tabs: return static_cast<int>(Ask(win, TCM_GETITEMCOUNT));
	case Kind::Tools: return static_cast<int>(Ask(win, TB_BUTTONCOUNT));
	case Kind::Status: return static_cast<int>(Ask(win, SB_GETPARTS));
	}
	return 0;
}

// Пункты по порядку
std::vector<Key> KeysOf(const Win &win, Kind kind)
{
	std::vector<Key> keys;
	const int count = CountOf(win, kind);
	for(int i = 0; i < count; i++)
	{
		if(kind == Kind::Tools)
		{
			TBBUTTON button{};
			if(!Ask(win, TB_GETBUTTON, static_cast<WPARAM>(i), &button) || (button.fsStyle & BTNS_SEP) || (button.fsState & TBSTATE_HIDDEN))
				continue;
		}
		keys.push_back(i);
	}
	return keys;
}

// Строк бывают тысячи, перечислять их все ради одной нельзя. У списков ключ — просто номер, а дерево отвечает само
bool Numbered(Kind kind) { return kind == Kind::List || kind == Kind::Report || kind == Kind::Tabs || kind == Kind::Status; }

int Amount(const Win &win, Kind kind, Key parent = 0)
{
	if(kind == Kind::Tree)
		return static_cast<int>(Ask(win, TreeAmount, 0, static_cast<LPARAM>(parent)));
	return Numbered(kind) ? CountOf(win, kind) : static_cast<int>(KeysOf(win, kind).size());
}

std::optional<Key> KeyAt(const Win &win, Kind kind, int index, Key parent = 0)
{
	if(index < 0)
		return std::nullopt;
	if(Numbered(kind))
		return index < CountOf(win, kind) ? std::optional<Key>(index) : std::nullopt;
	if(kind == Kind::Tree)
	{
		const Key key = static_cast<Key>(Ask(win, TreeChild, static_cast<WPARAM>(index), static_cast<LPARAM>(parent)));
		return key ? std::optional<Key>(key) : std::nullopt;
	}
	const auto keys = KeysOf(win, kind);
	return index < static_cast<int>(keys.size()) ? std::optional<Key>(keys[index]) : std::nullopt;
}

int IndexOf(const Win &win, Kind kind, Key key, Key parent = 0)
{
	if(Numbered(kind))
		return key >= 0 && key < CountOf(win, kind) ? static_cast<int>(key) : -1;
	if(kind == Kind::Tree)
		return Near(win, TVGN_PARENT, key) == parent ? static_cast<int>(Ask(win, TreePlace, 0, static_cast<LPARAM>(key))) : -1;
	const auto keys = KeysOf(win, kind);
	const auto at = std::find(keys.begin(), keys.end(), key);
	return at == keys.end() ? -1 : static_cast<int>(at - keys.begin());
}

// Пункт под точкой рабочей области
std::optional<Key> KeyUnder(const Win &win, Kind kind, QPoint point)
{
	Key key = -1;
	switch(kind)
	{
	case Kind::List:
	{
		const LRESULT at = Ask(win, LB_ITEMFROMPOINT, 0, Pack(point));
		key = HIWORD(at) ? -1 : LOWORD(at);
		break;
	}
	case Kind::Report:
	{
		LVHITTESTINFO hit{};
		hit.pt = {point.x(), point.y()};
		key = static_cast<int>(Ask(win, LVM_SUBITEMHITTEST, 0, &hit));
		break;
	}
	case Kind::Tree:
	{
		TVHITTESTINFO hit{};
		hit.pt = {point.x(), point.y()};
		key = static_cast<Key>(Ask(win, TVM_HITTEST, 0, &hit));
		return key ? std::optional<Key>(key) : std::nullopt;
	}
	case Kind::Tabs:
	{
		TCHITTESTINFO hit{};
		hit.pt = {point.x(), point.y()};
		key = static_cast<int>(Ask(win, TCM_HITTEST, 0, &hit));
		break;
	}
	case Kind::Tools:
	{
		POINT at{point.x(), point.y()};
		key = static_cast<int>(Ask(win, TB_HITTEST, 0, &at));
		break;
	}
	case Kind::Status:
		for(int i = CountOf(win, kind); i-- > 0;)
		{
			RECT rect{};
			if(Ask(win, SB_GETRECT, static_cast<WPARAM>(i), &rect) && Q(rect).contains(point))
				key = i;
		}
		break;
	default:
		return std::nullopt;
	}
	return key >= 0 && key < CountOf(win, kind) ? std::optional<Key>(key) : std::nullopt;
}

bool Exists(const Win &win, Kind kind, Key key)
{
	if(kind != Kind::Tree)
		return key >= 0 && key < CountOf(win, kind);
	TVITEMEXW item{};
	item.mask = TVIF_HANDLE;
	item.hItem = Node(key);
	return key && Ask(win, TVM_GETITEMW, 0, &item);
}

QString CellText(const Win &win, int row, int column)
{
	wchar_t text[1024]{};
	LVITEMW item{};
	item.iSubItem = column;
	item.pszText = text;
	item.cchTextMax = static_cast<int>(std::size(text));
	Ask(win, LVM_GETITEMTEXTW, static_cast<WPARAM>(row), &item);
	return S(item.pszText).trimmed();
}

QString RowText(const Win &win, int row)
{
	QString text = CellText(win, row, 0);
	if((win.style & LVS_TYPEMASK) != LVS_REPORT)
		return text;
	const Win *header = W(reinterpret_cast<HWND>(Ask(win, LVM_GETHEADER)));
	const int columns = header ? static_cast<int>(Ask(*header, HDM_GETITEMCOUNT)) : 0;
	for(int i = 1; i < columns; i++)
	{
		const QString cell = CellText(win, row, i);
		if(cell.isEmpty())
			continue;
		wchar_t title[256]{};
		LVCOLUMNW column{};
		column.mask = LVCF_TEXT;
		column.pszText = title;
		column.cchTextMax = static_cast<int>(std::size(title));
		Ask(win, LVM_GETCOLUMNW, static_cast<WPARAM>(i), &column);
		if(!text.isEmpty())
			text += QStringLiteral("; ");
		if(title[0])
			text += S(title).trimmed() + QStringLiteral(": ");
		text += cell;
	}
	return text;
}

QString ToolText(const Win &win, const TBBUTTON &button)
{
	const UINT_PTR id = static_cast<UINT_PTR>(button.idCommand);
	std::wstring text = AskTip(Asker(), win.hwnd, id, 0);
	if(text.empty() && win.parent)
		text = AskTip(Asker(), win.parent->hwnd, id, 0);
	if(text.empty() && button.iString && button.iString != -1 && !IS_INTRESOURCE(button.iString))
		text = StripMnemonic(reinterpret_cast<const wchar_t *>(button.iString));
	return S(text).trimmed();
}

Facts FactsOf(const Win &win, Kind kind, Key key)
{
	Facts facts;
	QAccessible::State &state = facts.state;
	RECT rect{};
	const bool focus = G().focus == &win;
	const int index = static_cast<int>(key);
	state.selectable = state.focusable = true;
	switch(kind)
	{
	case Kind::List:
		// У строк, которые рисует программа, вместо текста лежат её данные
		if(!(win.style & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE)) || (win.style & LBS_HASSTRINGS))
		{
			std::wstring text(static_cast<size_t>(std::max<LRESULT>(0, Ask(win, LB_GETTEXTLEN, static_cast<WPARAM>(key)))) + 1, L'\0');
			text.resize(static_cast<size_t>(std::max<LRESULT>(0, Ask(win, LB_GETTEXT, static_cast<WPARAM>(key), text.data()))));
			facts.name = S(text).trimmed();
		}
		Ask(win, LB_GETITEMRECT, static_cast<WPARAM>(key), &rect);
		state.selected = Ask(win, LB_GETSEL, static_cast<WPARAM>(key)) > 0;
		state.focused = focus && Ask(win, LB_GETCARETINDEX) == key;
		break;
	case Kind::Report:
	{
		facts.name = RowText(win, index);
		rect.left = LVIR_BOUNDS;
		Ask(win, LVM_GETITEMRECT, static_cast<WPARAM>(key), &rect);
		const UINT now = static_cast<UINT>(Ask(win, LVM_GETITEMSTATE, static_cast<WPARAM>(key), static_cast<LPARAM>(LVIS_SELECTED | LVIS_FOCUSED | LVIS_STATEIMAGEMASK)));
		state.selected = (now & LVIS_SELECTED) != 0;
		state.focused = focus && (now & LVIS_FOCUSED);
		state.checkable = (Ask(win, LVM_GETEXTENDEDLISTVIEWSTYLE) & LVS_EX_CHECKBOXES) != 0;
		state.checked = state.checkable && ((now & LVIS_STATEIMAGEMASK) >> 12) == 2;
		break;
	}
	case Kind::Tree:
	{
		wchar_t text[1024]{};
		TVITEMEXW item{};
		item.mask = TVIF_HANDLE | TVIF_TEXT | TVIF_STATE | TVIF_CHILDREN;
		item.hItem = Node(key);
		item.stateMask = TVIS_EXPANDED | TVIS_SELECTED;
		item.pszText = text;
		item.cchTextMax = static_cast<int>(std::size(text));
		Ask(win, TVM_GETITEMW, 0, &item);
		facts.role = QAccessible::TreeItem;
		facts.name = S(item.pszText).trimmed();
		state.expandable = item.cChildren != 0;
		state.expanded = state.expandable && (item.state & TVIS_EXPANDED);
		state.collapsed = state.expandable && !state.expanded;
		state.selected = Near(win, TVGN_CARET, 0) == key;
		state.focused = focus && state.selected;
		*reinterpret_cast<HTREEITEM *>(&rect) = Node(key);
		if(!Ask(win, TVM_GETITEMRECT, FALSE, &rect))
			rect = {};
		break;
	}
	case Kind::Tabs:
	{
		wchar_t text[256]{};
		TCITEMW item{};
		item.mask = TCIF_TEXT;
		item.pszText = text;
		item.cchTextMax = static_cast<int>(std::size(text));
		Ask(win, TCM_GETITEMW, static_cast<WPARAM>(key), &item);
		facts.role = QAccessible::PageTab;
		facts.name = Plain(item.pszText ? item.pszText : L"");
		Ask(win, TCM_GETITEMRECT, static_cast<WPARAM>(key), &rect);
		state.selected = Ask(win, TCM_GETCURSEL) == key;
		state.focused = focus && state.selected;
		break;
	}
	case Kind::Tools:
	{
		TBBUTTON button{};
		Ask(win, TB_GETBUTTON, static_cast<WPARAM>(key), &button);
		facts.name = ToolText(win, button);
		state.selectable = state.focusable = false;
		state.disabled = !(button.fsState & TBSTATE_ENABLED);
		state.pressed = (button.fsState & TBSTATE_PRESSED) != 0;
		if(button.fsStyle & BTNS_CHECK)
		{
			facts.role = QAccessible::CheckBox;
			state.checkable = true;
			state.checked = (button.fsState & TBSTATE_CHECKED) != 0;
		} else
		{
			facts.role = (button.fsStyle & (BTNS_DROPDOWN | BTNS_WHOLEDROPDOWN)) ? QAccessible::ButtonDropDown : QAccessible::Button;
		}
		Ask(win, TB_GETITEMRECT, static_cast<WPARAM>(key), &rect);
		break;
	}
	case Kind::Status:
	{
		std::wstring text(static_cast<size_t>(LOWORD(Ask(win, SB_GETTEXTLENGTHW, static_cast<WPARAM>(key)))) + 1, L'\0');
		text.resize(LOWORD(Ask(win, SB_GETTEXTW, static_cast<WPARAM>(key), text.data())));
		facts.role = QAccessible::StaticText;
		facts.name = S(text).trimmed();
		state.selectable = state.focusable = false;
		Ask(win, SB_GETRECT, static_cast<WPARAM>(key), &rect);
		break;
	}
	}
	facts.rect = Q(rect);
	if(!win.Enabled())
		state.disabled = true;
	if(facts.rect.isEmpty() || !facts.rect.intersects(QRect(QPoint(), win.client.size())))
		state.offscreen = true;
	return facts;
}

// Где сейчас курсор внутри списка, дерева или вкладок
std::optional<Key> CurrentOf(const Win &win, Kind kind)
{
	Key key = -1;
	switch(kind)
	{
	case Kind::List: key = static_cast<Key>(Ask(win, LB_GETCARETINDEX)); break;
	case Kind::Report: key = static_cast<Key>(static_cast<int>(Ask(win, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), static_cast<LPARAM>(LVNI_FOCUSED)))); break;
	case Kind::Tabs: key = static_cast<Key>(static_cast<int>(Ask(win, TCM_GETCURSEL))); break;
	case Kind::Tree:
		key = Near(win, TVGN_CARET, 0);
		if(!key)
			return std::nullopt;
		return key;
	default: return std::nullopt;
	}
	if(key < 0 || key >= CountOf(win, kind))
		return std::nullopt;
	return key;
}

/////////////////////////////////////////////////////////////////////////////

class Element;
Element *ElementOf(const Win *win);
QAccessibleInterface *FaceOf(const Win *win);

class Item : public QAccessibleInterface, public QAccessibleActionInterface
{
public:
	Item(HWND wnd, Kind kind, Key key) : m_wnd(wnd), m_kind(kind), m_key(key) {}

	Key Which() const { return m_key; }
	HWND Handle() const { return m_wnd; }

	bool isValid() const override
	{
		const Win *win = W(m_wnd);
		return win && Exists(*win, m_kind, m_key);
	}
	QObject *object() const override { return nullptr; }
	QWindow *window() const override
	{
		const QAccessibleInterface *owner = FaceOf(W(m_wnd));
		return owner ? owner->window() : nullptr;
	}
	QAccessibleInterface *parent() const override;
	QAccessibleInterface *child(int index) const override;
	int childCount() const override
	{
		const Win *win = W(m_wnd);
		return win && m_kind == Kind::Tree ? Amount(*win, m_kind, m_key) : 0;
	}
	int indexOfChild(const QAccessibleInterface *child) const override;
	QAccessibleInterface *childAt(int, int) const override { return nullptr; }  // пункт под точкой находит само окно
	QAccessibleInterface *focusChild() const override { return nullptr; }
	QString text(QAccessible::Text which) const override
	{
		const Win *win = W(m_wnd);
		return win && which == QAccessible::Name ? FactsOf(*win, m_kind, m_key).name : QString();
	}
	void setText(QAccessible::Text, const QString &) override {}
	QRect rect() const override
	{
		const Win *win = W(m_wnd);
		return win ? FactsOf(*win, m_kind, m_key).rect.translated(win->Origin()) : QRect();
	}
	QAccessible::Role role() const override
	{
		const Win *win = W(m_wnd);
		return win ? FactsOf(*win, m_kind, m_key).role : QAccessible::NoRole;
	}
	QAccessible::State state() const override
	{
		const Win *win = W(m_wnd);
		return win ? FactsOf(*win, m_kind, m_key).state : QAccessible::State();
	}
	void *interface_cast(QAccessible::InterfaceType type) override;

	QStringList actionNames() const override
	{
		QStringList names;
		names << (m_kind == Kind::Tools ? pressAction() : setFocusAction());
		if(const QAccessible::State now = state(); now.checkable)
			names << toggleAction();
		else if(now.expandable)
			names << showMenuAction();
		return names;
	}
	void doAction(const QString &action) override
	{
		const Win *win = W(m_wnd);
		if(!win || !win->Enabled() || !Exists(*win, m_kind, m_key))
			return;
		const auto post = [this](UINT message, WPARAM wParam, LPARAM lParam) { QS_PostMessage(m_wnd, message, wParam, lParam); };
		switch(m_kind)
		{
		case Kind::Tools:
		{
			// Щелчок, а не команда: у кнопки бывает своё меню и своя отметка
			const QPoint middle = FactsOf(*win, m_kind, m_key).rect.center();
			post(WM_LBUTTONDOWN, MK_LBUTTON, Pack(middle));
			post(WM_LBUTTONUP, 0, Pack(middle));
			break;
		}
		case Kind::Tabs: post(TCM_SETCURFOCUS, static_cast<WPARAM>(m_key), 0); break;
		case Kind::Tree:
			if(action == showMenuAction() || action == toggleAction())
				post(TVM_EXPAND, TVE_TOGGLE, static_cast<LPARAM>(m_key));
			else
				post(TVM_SELECTITEM, TVGN_CARET, static_cast<LPARAM>(m_key));
			break;
		case Kind::Report: case Kind::List:
		{
			const QPoint middle(2, FactsOf(*win, m_kind, m_key).rect.center().y());
			if(action == toggleAction())
			{
				LVITEMW item{};
				item.stateMask = LVIS_STATEIMAGEMASK;
				item.state = INDEXTOSTATEIMAGEMASK(state().checked ? 1 : 2);
				Ask(*win, LVM_SETITEMSTATE, static_cast<WPARAM>(m_key), &item);
			} else if(m_kind == Kind::Report)
			{
				LVITEMW item{};
				item.state = item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
				Ask(*win, LVM_ENSUREVISIBLE, static_cast<WPARAM>(m_key), 0);
				Ask(*win, LVM_SETITEMSTATE, static_cast<WPARAM>(m_key), &item);
			} else
			{
				Ask(*win, LB_SETCURSEL, static_cast<WPARAM>(m_key));
				if(win->parent)
					QS_PostMessage(win->parent->hwnd, WM_COMMAND, MAKEWPARAM(win->id, LBN_SELCHANGE), reinterpret_cast<LPARAM>(m_wnd));
			}
			break;
		}
		}
	}
	QStringList keyBindingsForAction(const QString &) const override { return {}; }

private:
	const HWND m_wnd;
	const Kind m_kind;
	const Key m_key;
};

// Пункты одного окна; создаются, когда о них спросили
class Items
{
public:
	Items() = default;
	Items(const Items &) = delete;
	~Items()
	{
		for(const auto &[key, id] : m_known)
			QAccessible::deleteAccessibleInterface(id);
	}

	QAccessibleInterface *At(HWND wnd, Kind kind, Key key)
	{
		if(const auto found = m_known.find(key); found != m_known.end())
			return QAccessible::accessibleInterface(found->second);
		auto *item = new Item(wnd, kind, key);
		m_known[key] = QAccessible::registerAccessibleInterface(item);
		return item;
	}

private:
	std::map<Key, QAccessible::Id> m_known;
};

// Дети окна: сначала окна внутри него, затем пункты
std::vector<Win *> WindowsIn(const Win &win, Kind kind)
{
	std::vector<Win *> result;
	if(kind == Kind::Report)
		return result;  // заголовок читается вместе со строками
	for(Win *child : win.children)
	{
		if(child->Visible() && child->area)
			result.push_back(child);
	}
	return result;
}

class Element : public QAccessibleWidget, public QAccessibleValueInterface, public QAccessibleSelectionInterface
{
public:
	Element(QWidget *widget, Win &win) : QAccessibleWidget(widget, RoleOf(win, KindOf(win))), m_wnd(win.hwnd), m_kind(KindOf(win)) {}

	QAccessibleInterface *parent() const override
	{
		const Win *win = W(m_wnd);
		if(!win)
			return nullptr;
		if(win->Child())
			return FaceOf(win->parent);
		return win->outer != widget() ? QAccessible::queryAccessibleInterface(win->outer) : QAccessible::queryAccessibleInterface(qApp);
	}
	int childCount() const override
	{
		const Win *win = W(m_wnd);
		return win ? static_cast<int>(WindowsIn(*win, m_kind).size()) + Amount(*win, m_kind) : 0;
	}
	QAccessibleInterface *child(int index) const override
	{
		const Win *win = W(m_wnd);
		if(!win || index < 0)
			return nullptr;
		const auto windows = WindowsIn(*win, m_kind);
		if(index < static_cast<int>(windows.size()))
			return FaceOf(windows[index]);
		const auto key = KeyAt(*win, m_kind, index - static_cast<int>(windows.size()));
		return key ? ItemAt(*key) : nullptr;
	}
	int indexOfChild(const QAccessibleInterface *child) const override
	{
		const Win *win = W(m_wnd);
		if(!win || !child)
			return -1;
		const auto windows = WindowsIn(*win, m_kind);
		if(const auto *widget = qobject_cast<QWidget *>(child->object()))
		{
			const auto at = std::find(windows.begin(), windows.end(), FromWidget(widget));
			return at == windows.end() ? -1 : static_cast<int>(at - windows.begin());
		}
		const auto *item = dynamic_cast<const Item *>(child);
		if(!item || item->Handle() != m_wnd)
			return -1;
		const int at = IndexOf(*win, m_kind, item->Which());
		return at < 0 ? -1 : static_cast<int>(windows.size()) + at;
	}
	QAccessibleInterface *childAt(int x, int y) const override
	{
		const Win *win = W(m_wnd);
		if(!win)
			return nullptr;
		QAccessibleInterface *frame = nullptr;
		for(const Win *child : WindowsIn(*win, m_kind))
		{
			if(!QRect(child->OuterOrigin(), child->rect.size()).contains(x, y))
				continue;
			if(child->control && child->control->MouseTransparent())
				frame = frame ? frame : FaceOf(child);
			else
				return FaceOf(child);
		}
		if(const auto key = KeyUnder(*win, m_kind, QPoint(x, y) - win->Origin()))
			return ItemAt(*key);
		return frame;
	}
	QAccessibleInterface *focusChild() const override
	{
		const Win *win = W(m_wnd), *focus = G().focus;
		if(!win || !focus)
			return nullptr;
		if(focus == win)
		{
			const auto current = CurrentOf(*win, m_kind);
			return current ? ItemAt(*current) : const_cast<Element *>(this);
		}
		if(!win->Contains(focus))
			return nullptr;
		QAccessibleInterface *face = FaceOf(focus);
		QAccessibleInterface *inside = face && face->childCount() ? face->focusChild() : nullptr;
		return inside ? inside : face;
	}

	QString text(QAccessible::Text which) const override
	{
		const Win *win = W(m_wnd);
		if(!win)
			return {};
		switch(which)
		{
		case QAccessible::Name: return NameOf(*win, m_kind);
		case QAccessible::Value: return ValueOf(*win, m_kind);
		case QAccessible::Description: return AskProgram(*win).description;
		case QAccessible::Help: return TipOf(*win);
		case QAccessible::Identifier: return win->id ? QString::number(static_cast<int>(win->id)) : QString();
		case QAccessible::Accelerator:
			if(const wchar_t key = m_kind == Kind::Button ? MnemonicOf(win->text) : L'\0')
				return QStringLiteral("Alt+") + QChar(key).toUpper();
			return {};
		default: return {};
		}
	}
	QAccessible::Role role() const override
	{
		const Win *win = W(m_wnd);
		return win ? RoleOf(*win, m_kind) : QAccessible::NoRole;
	}
	QAccessible::State state() const override
	{
		const Win *win = W(m_wnd);
		return win ? StateOf(*win, m_kind) : QAccessible::State();
	}
	QRect rect() const override
	{
		const Win *win = W(m_wnd);
		return win ? QRect(win->OuterOrigin(), win->Child() ? win->rect.size() : win->client.size()) : QRect();
	}
	void *interface_cast(QAccessible::InterfaceType type) override
	{
		switch(type)
		{
		case QAccessible::ActionInterface: return actionNames().isEmpty() ? nullptr : static_cast<QAccessibleActionInterface *>(this);
		case QAccessible::ValueInterface:
			return m_kind == Kind::Slider || m_kind == Kind::Spin || m_kind == Kind::Progress ? static_cast<QAccessibleValueInterface *>(this) : nullptr;
		case QAccessible::SelectionInterface:
			return m_kind == Kind::List || m_kind == Kind::Report || m_kind == Kind::Tree || m_kind == Kind::Tabs ? static_cast<QAccessibleSelectionInterface *>(this) : nullptr;
		default: return nullptr;
		}
	}

	QStringList actionNames() const override
	{
		const Win *win = W(m_wnd);
		if(!win || !win->Enabled())
			return {};
		if(m_kind == Kind::Button && !IsGroup(*win, m_kind))
			return {RoleOf(*win, m_kind) == QAccessible::CheckBox ? toggleAction() : pressAction(), setFocusAction()};
		if(m_kind == Kind::Combo)
			return {showMenuAction(), setFocusAction()};
		return {};
	}
	void doAction(const QString &action) override
	{
		const Win *win = W(m_wnd);
		if(!win || !win->Enabled())
			return;
		if(action == setFocusAction())
			QS_SetFocus(m_wnd);
		else if(m_kind == Kind::Button)
			QS_PostMessage(m_wnd, BM_CLICK, 0, 0);
		else if(m_kind == Kind::Combo)
			QS_PostMessage(m_wnd, CB_SHOWDROPDOWN, Ask(*win, CB_GETDROPPEDSTATE) ? FALSE : TRUE, 0);
	}

	// QAccessibleValueInterface
	QVariant currentValue() const override { return Number(TBM_GETPOS, UDM_GETPOS32, PBM_GETPOS, 0, 0); }
	QVariant minimumValue() const override { return Number(TBM_GETRANGEMIN, UDM_GETRANGE32, PBM_GETRANGE, 0, TRUE); }
	QVariant maximumValue() const override { return Number(TBM_GETRANGEMAX, UDM_GETRANGE32, PBM_GETRANGE, 1, FALSE); }
	QVariant minimumStepSize() const override { return m_kind == Kind::Slider ? Number(TBM_GETLINESIZE, 0, 0, 0, 0) : QVariant(1); }
	void setCurrentValue(const QVariant &value) override
	{
		const Win *win = W(m_wnd);
		if(!win || !win->Enabled() || m_kind != Kind::Slider)
			return;
		// Программа узнаёт о новом месте так же, как от мыши
		Ask(*win, TBM_SETPOS, TRUE, static_cast<LPARAM>(value.toInt()));
		if(win->parent)
			QS_PostMessage(win->parent->hwnd, (win->style & TBS_VERT) ? WM_VSCROLL : WM_HSCROLL, TB_ENDTRACK, reinterpret_cast<LPARAM>(m_wnd));
	}

	// QAccessibleSelectionInterface
	int selectedItemCount() const override { return static_cast<int>(selectedItems().size()); }
	QList<QAccessibleInterface *> selectedItems() const override
	{
		QList<QAccessibleInterface *> items;
		const Win *win = W(m_wnd);
		if(!win)
			return items;
		if(m_kind == Kind::Tree || m_kind == Kind::Tabs)
		{
			if(const auto current = CurrentOf(*win, m_kind))
				items << ItemAt(*current);
			return items;
		}
		const int count = CountOf(*win, m_kind);
		for(int i = 0; i < count; i++)
		{
			const bool selected = m_kind == Kind::Report ? Ask(*win, LVM_GETITEMSTATE, static_cast<WPARAM>(i), static_cast<LPARAM>(LVIS_SELECTED)) != 0 : Ask(*win, LB_GETSEL, static_cast<WPARAM>(i)) > 0;
			if(selected)
				items << ItemAt(i);
		}
		return items;
	}
	bool isSelected(QAccessibleInterface *item) const override { return item && item->state().selected; }
	bool select(QAccessibleInterface *item) override
	{
		if(!item || !item->actionInterface())
			return false;
		item->actionInterface()->doAction(setFocusAction());
		return true;
	}
	bool unselect(QAccessibleInterface *) override { return false; }
	bool selectAll() override { return false; }
	bool clear() override
	{
		const Win *win = W(m_wnd);
		if(!win || !win->Enabled())
			return false;
		if(m_kind == Kind::Report)
		{
			LVITEMW item{};
			item.stateMask = LVIS_SELECTED;
			Ask(*win, LVM_SETITEMSTATE, static_cast<WPARAM>(-1), &item);
		}
		return true;
	}

	QAccessibleInterface *ItemAt(Key key) const { return m_items.At(m_wnd, m_kind, key); }

private:
	QVariant Number(UINT slider, UINT spin, UINT progress, int end, WPARAM low) const
	{
		const Win *win = W(m_wnd);
		if(!win)
			return 0;
		if(m_kind == Kind::Slider)
			return static_cast<int>(Ask(*win, slider));
		if(m_kind == Kind::Progress)
			return static_cast<int>(Ask(*win, progress, low));
		if(spin == UDM_GETPOS32)
			return static_cast<int>(Ask(*win, spin));
		int range[2]{};
		QS_SendMessage(win->hwnd, spin, reinterpret_cast<WPARAM>(&range[0]), reinterpret_cast<LPARAM>(&range[1]));
		return range[end];
	}

	const HWND m_wnd;
	const Kind m_kind;
	mutable Items m_items;
};

// Поля ввода читает сам Qt: текст, курсор, выделение. От нас — подпись и место в дереве
template <typename Base, typename Widget>
class Field : public Base
{
public:
	Field(Widget *widget, const Win &win) : Base(widget), m_wnd(win.hwnd) {}

	QAccessibleInterface *parent() const override
	{
		const Win *win = W(m_wnd);
		return win ? FaceOf(win->parent) : nullptr;
	}
	int childCount() const override { return 0; }
	QAccessibleInterface *child(int) const override { return nullptr; }
	QAccessibleInterface *childAt(int, int) const override { return nullptr; }
	int indexOfChild(const QAccessibleInterface *) const override { return -1; }
	QAccessibleInterface *focusChild() const override
	{
		return G().focus && G().focus->hwnd == m_wnd ? const_cast<Field *>(this) : nullptr;
	}
	QString text(QAccessible::Text which) const override
	{
		const Win *win = W(m_wnd);
		if(!win)
			return {};
		switch(which)
		{
		case QAccessible::Name: return NameOf(*win, Kind::Edit);
		case QAccessible::Description: return AskProgram(*win).description;
		case QAccessible::Help: return TipOf(*win);
		case QAccessible::Identifier: return win->id ? QString::number(static_cast<int>(win->id)) : QString();
		case QAccessible::Value:
			if(const QString own = AskProgram(*win).value; !own.isEmpty())
				return own;
			break;
		default: break;
		}
		return Base::text(which);
	}
	QAccessible::State state() const override
	{
		QAccessible::State state = Base::state();
		if(const Win *win = W(m_wnd))
		{
			const QAccessible::State own = StateOf(*win, Kind::Edit);
			state.disabled = own.disabled;
			state.invisible = own.invisible;
			state.focused = own.focused;
			state.focusable = own.focusable;
			state.readOnly = (win->style & ES_READONLY) != 0;
			state.editable = !state.readOnly;
		}
		return state;
	}

private:
	const HWND m_wnd;
};

// Окно верхнего уровня: заголовок, строка меню и рабочая область
class Top : public QAccessibleWidget
{
public:
	Top(QWidget *widget, const Win &win) : QAccessibleWidget(widget, QAccessible::Window), m_wnd(win.hwnd) {}

	QAccessibleInterface *parent() const override { return QAccessible::queryAccessibleInterface(qApp); }
	int childCount() const override { return static_cast<int>(Parts().size()); }
	QAccessibleInterface *child(int index) const override
	{
		const auto parts = Parts();
		return index >= 0 && index < static_cast<int>(parts.size()) ? QAccessible::queryAccessibleInterface(parts[index]) : nullptr;
	}
	int indexOfChild(const QAccessibleInterface *child) const override
	{
		const auto parts = Parts();
		const auto at = std::find(parts.begin(), parts.end(), child ? child->object() : nullptr);
		return at == parts.end() ? -1 : static_cast<int>(at - parts.begin());
	}
	QAccessibleInterface *childAt(int x, int y) const override
	{
		for(QWidget *part : Parts())
		{
			if(QRect(part->mapToGlobal(QPoint()), part->size()).contains(x, y))
				return QAccessible::queryAccessibleInterface(part);
		}
		return nullptr;
	}
	QAccessibleInterface *focusChild() const override
	{
		const Win *win = W(m_wnd);
		QAccessibleInterface *area = win && win->area ? QAccessible::queryAccessibleInterface(win->area) : nullptr;
		return area ? area->focusChild() : nullptr;
	}
	QString text(QAccessible::Text which) const override
	{
		return W(m_wnd) && which == QAccessible::Name ? widget()->windowTitle() : QString();
	}
	QAccessible::Role role() const override
	{
		const Win *win = W(m_wnd);
		return ClassIs(win, L"#32770") ? QAccessible::Dialog : QAccessible::Window;
	}
	QAccessible::State state() const override
	{
		QAccessible::State state;
		if(const Win *win = W(m_wnd))
		{
			state.active = G().active == win;
			state.disabled = !win->Enabled();
			state.invisible = !win->Visible();
			state.focusable = true;
			state.modal = win->owner && !win->owner->Enabled();
		}
		return state;
	}
	void *interface_cast(QAccessible::InterfaceType) override { return nullptr; }

private:
	std::vector<QWidget *> Parts() const
	{
		std::vector<QWidget *> parts;
		if(const Win *win = W(m_wnd))
		{
			if(win->menuBar && win->menuBar->isVisible())
				parts.push_back(win->menuBar);
			if(win->area && win->area != win->outer)
				parts.push_back(win->area);
		}
		return parts;
	}

	const HWND m_wnd;
};

QAccessibleInterface *Make(const QString &, QObject *object)
{
	// Спрашивают и о виджете, который ещё создаётся. Его окно пока неизвестно, а у родителя брать нельзя:
	// ответ запомнят. Когда виджет готов, случайный ответ выбрасывает ForgetFace
	auto *widget = qobject_cast<QWidget *>(object);
	Win *win = widget && widget->property("qsWin").isValid() ? FromWidget(widget) : nullptr;
	if(!win)
		return nullptr;
	if(dynamic_cast<Outer *>(widget))
		return win->Child() ? nullptr : new Top(widget, *win);
#ifdef _WIN32
	if(auto *line = qobject_cast<QLineEdit *>(widget))
		return new Field<QAccessibleLineEdit, QLineEdit>(line, *win);
	if(auto *sheet = qobject_cast<QPlainTextEdit *>(widget))
		return new Field<QAccessiblePlainTextEdit, QPlainTextEdit>(sheet, *win);
#else
	// Описания полей ввода общая библиотека Qt наследовать не даёт, хватит её собственных
	if(qobject_cast<QLineEdit *>(widget) || qobject_cast<QPlainTextEdit *>(widget))
		return nullptr;
#endif
	return new Element(widget, *win);
}

QAccessibleInterface *FaceOf(const Win *win) { return win && win->area ? QAccessible::queryAccessibleInterface(win->area) : nullptr; }
Element *ElementOf(const Win *win) { return dynamic_cast<Element *>(FaceOf(win)); }

QAccessibleInterface *Item::parent() const
{
	const Win *win = W(m_wnd);
	if(!win)
		return nullptr;
	if(m_kind == Kind::Tree)
	{
		if(const Key above = Near(*win, TVGN_PARENT, m_key))
			return ElementOf(win)->ItemAt(above);
	}
	return FaceOf(win);
}

void *Item::interface_cast(QAccessible::InterfaceType type)
{
	if(type == QAccessible::ActionInterface && m_kind != Kind::Status)
		return static_cast<QAccessibleActionInterface *>(this);
	// Ветку дерева тоже спрашивают, что внутри неё выбрано
	if(Element *tree = type == QAccessible::SelectionInterface && m_kind == Kind::Tree ? ElementOf(W(m_wnd)) : nullptr)
		return static_cast<QAccessibleSelectionInterface *>(tree);
	return nullptr;
}

QAccessibleInterface *Item::child(int index) const
{
	const Win *win = W(m_wnd);
	const auto key = win && m_kind == Kind::Tree ? KeyAt(*win, m_kind, index, m_key) : std::nullopt;
	return key ? ElementOf(win)->ItemAt(*key) : nullptr;
}

int Item::indexOfChild(const QAccessibleInterface *child) const
{
	const Win *win = W(m_wnd);
	const auto *item = dynamic_cast<const Item *>(child);
	return win && m_kind == Kind::Tree && item && item->Handle() == m_wnd ? IndexOf(*win, m_kind, item->Which(), m_key) : -1;
}

/////////////////////////////////////////////////////////////////////////////
// Что изменилось с прошлого раза у элемента, на котором человек стоит

struct Heard
{
	HWND wnd = nullptr;
	Key item = -1;
	QString value;
	QAccessible::State state;
};
Heard heard;
HWND renamed = nullptr;

Heard Listen(const Win &win, Kind kind)
{
	Heard now;
	now.wnd = win.hwnd;
	now.item = CurrentOf(win, kind).value_or(-1);
	if(kind == Kind::Combo)
		now.value = ComboText(win);
	else if(kind == Kind::Slider)
		now.value = QString::number(static_cast<int>(Ask(win, TBM_GETPOS)));
	if(now.item != -1)
		now.state = FactsOf(win, kind, now.item).state;
	else if(kind == Kind::Button)
		now.state = StateOf(win, kind);
	return now;
}

}  // namespace

void OpenAccess() { QAccessible::installFactory(Make); }

void ForgetFace(QWidget *widget)
{
	// Спрашивать isActive() нельзя: Qt запоминает ответы и до того, как кто-то начал слушать
	QAccessibleCache *cache = QAccessibleCache::instance();
	if(cache->containsObject(widget))
		cache->deleteInterface(cache->idForObject(widget), widget);
}

void Renamed(HWND wnd)
{
	if(QAccessible::isActive())
		renamed = wnd;
}

void TellChanges()
{
	if(!QAccessible::isActive() || !UiaClientsAreListening())
		return;
	const Win *win = G().focus;
	const HWND named = std::exchange(renamed, nullptr);
	if(!win || !win->area || win->destroying)
	{
		heard = {};
		return;
	}
	if(named == win->hwnd)
	{
		QAccessibleEvent event(win->area, QAccessible::NameChanged);
		QAccessible::updateAccessibility(&event);
	}
	const Kind kind = KindOf(*win);
	if(kind == Kind::Edit || kind == Kind::Window)
	{
		heard = {};
		heard.wnd = win->hwnd;
		return;
	}
	const Heard before = std::exchange(heard, Listen(*win, kind));
	if(before.wnd != heard.wnd)
		return;  // о смене фокуса сообщил Qt
	const HWND wnd = win->hwnd;
	QAccessibleInterface *face = FaceOf(win);
	if(heard.item != -1 && face)
	{
		auto *element = dynamic_cast<Element *>(face);
		face = element ? element->ItemAt(heard.item) : face;
	}
	if(!face)
		return;
	if(before.item != heard.item)
	{
		QAccessibleEvent focus(face, QAccessible::Focus);
		QAccessible::updateAccessibility(&focus);
		QAccessibleEvent chosen(face, QAccessible::SelectionAdd);
		QAccessible::updateAccessibility(&chosen);
		return;
	}
	QAccessible::State changed;
	changed.checked = before.state.checked != heard.state.checked;
	changed.checkStateMixed = before.state.checkStateMixed != heard.state.checkStateMixed;
	changed.expanded = before.state.expanded != heard.state.expanded;
	if(changed.checked || changed.checkStateMixed || changed.expanded)
	{
		QAccessibleStateChangeEvent event(face, changed);
		QAccessible::updateAccessibility(&event);
	}
	if(before.value != heard.value && W(wnd))
	{
		QAccessibleValueChangeEvent event(W(wnd)->area, kind == Kind::Slider ? QVariant(heard.value.toInt()) : QVariant(heard.value));
		QAccessible::updateAccessibility(&event);
	}
}

}  // namespace qs
