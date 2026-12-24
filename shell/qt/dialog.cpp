/*
 * dialog.cpp
 * ----------
 * Purpose: Dialogs from resources, keyboard inside of them, message boxes.
 * Authors: OpenFMT
 */

#include "qs.h"
#include "theme.h"
#include "widgets.h"

#include <algorithm>

using namespace qs;

namespace
{

struct DialogData
{
	LRESULT result;
	DLGPROC proc;
	LONG_PTR user;
	HWND focus;
	int def;
	int baseX, baseY;
	int dpi;
};
static_assert(offsetof(DialogData, proc) == DWLP_DLGPROC && offsetof(DialogData, user) == DWLP_USER);

DialogData *DataOf(Win *win) { return (win && win->extra.size() >= sizeof(DialogData)) ? reinterpret_cast<DialogData *>(win->extra.data()) : nullptr; }

bool IsButton(const Win *win) { return ClassIs(win, WC_BUTTONW); }

/////////////////////////////////////////////////////////////////////////////
// Template

class Reader
{
public:
	explicit Reader(const void *data) : m_data(static_cast<const BYTE *>(data)), m_start(m_data) {}
	WORD Word() { return Take<WORD>(); }
	DWORD Dword() { return Take<DWORD>(); }
	short Short() { return Take<short>(); }
	void Align() { m_data = m_start + ((m_data - m_start + 3) & ~static_cast<ptrdiff_t>(3)); }
	// Номер ресурса или строка
	std::wstring Name(WORD &id)
	{
		id = 0;
		if(*reinterpret_cast<const WORD *>(m_data) == 0xFFFF)
		{
			Word();
			id = Word();
			return {};
		}
		return Text();
	}
	std::wstring Text()
	{
		std::wstring text;
		while(const wchar_t c = static_cast<wchar_t>(Word()))
			text += c;
		return text;
	}
	const BYTE *Here() const { return m_data; }
	void Skip(size_t bytes) { m_data += bytes; }

private:
	template <typename T>
	T Take()
	{
		T value;
		memcpy(&value, m_data, sizeof(T));
		m_data += sizeof(T);
		return value;
	}
	const BYTE *m_data, *m_start;
};

struct ItemTemplate
{
	DWORD helpID, style, exStyle, id;
	short x, y, cx, cy;
};

ItemTemplate ReadItem(Reader &in, bool extended)
{
	ItemTemplate item{};
	if(extended)
	{
		item.helpID = in.Dword();
		item.exStyle = in.Dword();
		item.style = in.Dword();
	} else
	{
		item.style = in.Dword();
		item.exStyle = in.Dword();
	}
	item.x = in.Short();
	item.y = in.Short();
	item.cx = in.Short();
	item.cy = in.Short();
	item.id = extended ? in.Dword() : in.Word();
	return item;
}

void BaseUnits(HFONT font, int &baseX, int &baseY)
{
	const HDC dc = MeasureDC();
	const HGDIOBJ old = QS_SelectObject(dc, font ? font : QS_GetStockObject(SYSTEM_FONT));
	TEXTMETRICW metrics{};
	QS_GetTextMetrics(dc, &metrics);
	QS_SelectObject(dc, old);
	baseX = BaseWidth(font);
	baseY = metrics.tmHeight;
}

constexpr const wchar_t *Predefined(WORD atom)
{
	switch(atom)
	{
	case 0x80: return WC_BUTTONW;
	case 0x81: return WC_EDITW;
	case 0x82: return WC_STATICW;
	case 0x83: return WC_LISTBOXW;
	case 0x84: return WC_SCROLLBARW;
	case 0x85: return WC_COMBOBOXW;
	default: return L"";
	}
}

// Экран с другим разрешением: шрифт и элементы растут вместе с диалогом
void Rescale(Win &win, DialogData &data)
{
	const int dpi = DpiOf(&win);
	if(!data.dpi || dpi == data.dpi)
		return;
	const auto places = std::move(win.placesBefore);
	win.placesBefore.clear();
	const HFONT before = win.font;
	HFONT font = nullptr;
	int baseX = ::MulDiv(data.baseX, dpi, data.dpi), baseY = ::MulDiv(data.baseY, dpi, data.dpi);
	const auto own = win.props.find(L"qsOwnFont");
	if(before && own != win.props.end() && own->second == before)
	{
		LOGFONTW log{};
		QS_GetObject(before, sizeof(log), &log);
		// Размер в пунктах точнее, чем уже округлённый до точек экрана
		const auto points = win.props.find(L"qsPoints");
		log.lfHeight = (points != win.props.end() && points->second) ? -::MulDiv(static_cast<int>(reinterpret_cast<INT_PTR>(points->second)), dpi, 72) : ::MulDiv(log.lfHeight, dpi, data.dpi);
		font = QS_CreateFontIndirect(&log);
		BaseUnits(font, baseX, baseY);
		own->second = font;
	}
	const int oldX = std::exchange(data.baseX, baseX), oldY = std::exchange(data.baseY, baseY);
	data.dpi = dpi;
	if(font)
		Send(&win, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
	for(const auto &[item, place] : places)
	{
		if(font && W(item) && reinterpret_cast<HFONT>(QS_SendMessage(item, WM_GETFONT, 0, 0)) == before)
			QS_SendMessage(item, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
		if(!W(item))
			continue;
		const int left = ::MulDiv(place.x(), baseX, oldX), top = ::MulDiv(place.y(), baseY, oldY);
		QS_SetWindowPos(item, nullptr, left, top, ::MulDiv(place.x() + place.width(), baseX, oldX) - left, ::MulDiv(place.y() + place.height(), baseY, oldY) - top, SWP_NOZORDER | SWP_NOACTIVATE);
	}
	win.before = QSize(::MulDiv(win.before.width(), baseX, oldX), ::MulDiv(win.before.height(), baseY, oldY));
	if(font)
		QS_DeleteObject(before);
}

}  // namespace

HWND WINAPI QS_CreateDialogIndirectParam(HINSTANCE instance, LPCDLGTEMPLATEW source, HWND owner, DLGPROC proc, LPARAM param)
{
	Init();
	const DpiScope scope(W(owner));
	Reader in(source);
	const bool extended = reinterpret_cast<const WORD *>(source)[1] == 0xFFFF;
	DWORD style = 0, exStyle = 0;
	if(extended)
	{
		in.Word();
		in.Word();
		in.Dword();
		exStyle = in.Dword();
		style = in.Dword();
	} else
	{
		style = in.Dword();
		exStyle = in.Dword();
	}
	const WORD count = in.Word();
	const short x = in.Short(), y = in.Short(), cx = in.Short(), cy = in.Short();
	WORD menuID = 0, classID = 0;
	const std::wstring menuName = in.Name(menuID), className = in.Name(classID), caption = in.Text();
	HFONT font = nullptr;
	short points = 0;
	if(style & DS_SETFONT)
	{
		LOGFONTW log{};
		points = in.Short();
		if(extended)
		{
			log.lfWeight = in.Word();
			const WORD italic = in.Word();
			log.lfItalic = LOBYTE(italic);
			log.lfCharSet = HIBYTE(italic);
		} else
		{
			log.lfWeight = FW_NORMAL;
			log.lfCharSet = DEFAULT_CHARSET;
		}
		std::wstring face = in.Text();
		// Вместе с этими двумя признаками имя означает Tahoma, без них — старый Microsoft Sans Serif
		if((style & DS_SHELLFONT) == DS_SHELLFONT && ::lstrcmpiW(face.c_str(), L"MS Shell Dlg") == 0)
			face = L"MS Shell Dlg 2";
		::lstrcpynW(log.lfFaceName, face.c_str(), LF_FACESIZE);
		log.lfHeight = -::MulDiv(points, Dpi(), 72);
		font = QS_CreateFontIndirect(&log);
	}
	int baseX = 0, baseY = 0;
	BaseUnits(font, baseX, baseY);

	const bool child = (style & WS_CHILD) != 0;
	const bool visible = (style & WS_VISIBLE) != 0;
	if(style & DS_MODALFRAME)
		exStyle |= WS_EX_DLGMODALFRAME;
	if(style & DS_CONTROL)
	{
		exStyle |= WS_EX_CONTROLPARENT;
		style &= ~(WS_CAPTION | WS_SYSMENU);
	}
	HMENU menu = nullptr;
	if(menuID)
		menu = ::LoadMenuW(instance, MAKEINTRESOURCEW(menuID));
	else if(!menuName.empty())
		menu = ::LoadMenuW(instance, menuName.c_str());

	RECT rect{0, 0, ::MulDiv(cx, baseX, 4), ::MulDiv(cy, baseY, 8)};
	AddFrame(rect, style, menu != nullptr, exStyle);
	const int width = rect.right - rect.left, height = rect.bottom - rect.top;
	POINT place{::MulDiv(x, baseX, 4), ::MulDiv(y, baseY, 8)};
	Win *ownerWin = W(owner);
	if(!child)
	{
		MONITORINFO monitor{};
		monitor.cbSize = sizeof(monitor);
		::GetMonitorInfoW(ownerWin ? QS_MonitorFromWindow(owner, MONITOR_DEFAULTTOPRIMARY) : ::MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &monitor);
		const RECT &work = monitor.rcWork;
		if(style & DS_CENTER)
		{
			place = {(work.left + work.right - width) / 2, (work.top + work.bottom - height) / 2};
		} else if(style & DS_CENTERMOUSE)
		{
			// Под указателем, но целиком на его экране
			POINT mouse{};
			QS_GetCursorPos(&mouse);
			::GetMonitorInfoW(::MonitorFromPoint(mouse, MONITOR_DEFAULTTONEAREST), &monitor);
			place.x = std::max(work.left, std::min<LONG>(mouse.x - width / 2, work.right - width));
			place.y = std::max(work.top, std::min<LONG>(mouse.y - height / 2, work.bottom - height));
		} else
		{
			if(!(style & DS_ABSALIGN) && ownerWin)
				QS_ClientToScreen(owner, &place);
			place.x += rect.left;
			place.y += rect.top;
			// Целиком на экран, если помещается
			place.x = std::max(work.left, std::min<LONG>(place.x, work.right - width));
			place.y = std::max(work.top, std::min<LONG>(place.y, work.bottom - height));
		}
	} else
	{
		place.x += rect.left;
		place.y += rect.top;
	}
	LPCWSTR windowClass = L"#32770";
	if(classID)
		windowClass = MAKEINTRESOURCEW(classID);
	else if(!className.empty())
		windowClass = className.c_str();
	const HWND wnd = QS_CreateWindowEx(exStyle, windowClass, caption.c_str(), style & ~WS_VISIBLE, place.x, place.y, width, height, owner, menu, instance, nullptr);
	Win *win = W(wnd);
	// Класс, который завела программа, просит память только под свои три поля
	if(win && win->extra.size() < sizeof(DialogData))
		win->extra.resize(sizeof(DialogData));
	DialogData *data = DataOf(win);
	if(!data)
	{
		if(font)
			QS_DeleteObject(font);
		if(win)
			QS_DestroyWindow(wnd);
		return nullptr;
	}
	const Depth depth;
	data->proc = proc;
	data->def = IDOK;
	data->baseX = baseX;
	data->baseY = baseY;
	data->dpi = Dpi();
	win->font = font;
	win->props[L"qsOwnFont"] = font;
	win->props[L"qsPoints"] = reinterpret_cast<HANDLE>(static_cast<INT_PTR>(points));
	if(font)
		Send(win, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);

	for(WORD i = 0; i < count; i++)
	{
		in.Align();
		const ItemTemplate item = ReadItem(in, extended);
		WORD itemClassID = 0, textID = 0;
		const std::wstring itemClass = in.Name(itemClassID), itemText = in.Name(textID);
		const WORD extra = in.Word();
		std::vector<BYTE> creation;
		if(extra)
		{
			// Размер данных у обычного шаблона считается вместе с самим словом
			const size_t bytes = extended ? extra : extra;
			creation.assign(in.Here(), in.Here() + bytes);
			in.Skip(bytes);
		}
		const std::wstring name = itemClassID ? Predefined(itemClassID) : itemClass;
		DWORD itemEx = item.exStyle | WS_EX_NOPARENTNOTIFY, itemStyle = item.style | WS_CHILD;
		// Обычную рамку поля система в диалоге меняет на объёмную: от неё зависит размер рабочей области
		if((itemStyle & WS_BORDER) && itemClassID != 0x82 && itemClassID != 0x80)
		{
			itemStyle &= ~WS_BORDER;
			itemEx |= WS_EX_CLIENTEDGE;
		}
		// Края элемента округляются от его начала и конца, как делает система
		const int left = ::MulDiv(item.x, baseX, 4), top = ::MulDiv(item.y, baseY, 8);
		const HWND ctrl = QS_CreateWindowEx(itemEx, name.c_str(), textID ? MAKEINTRESOURCEW(textID) : itemText.c_str(), itemStyle, left, top, ::MulDiv(item.cx, baseX, 4), ::MulDiv(item.cy, baseY, 8), wnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(item.id)), instance, creation.empty() ? nullptr : creation.data());
		if(!ctrl)
		{
			if(style & DS_NOFAILCREATE)
				continue;
			QS_DestroyWindow(wnd);
			return nullptr;
		}
		if(font)
			QS_SendMessage(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
		if(!(child && (style & DS_CONTROL)) && (QS_SendMessage(ctrl, WM_GETDLGCODE, 0, 0) & DLGC_DEFPUSHBUTTON))
			data->def = static_cast<int>(item.id);
	}

	// Диалог размечен по экрану владельца, а попасть мог на соседний
	if(const int real = DpiOf(win); !child && real != data->dpi)
	{
		win->dpi = data->dpi;
		DpiChanging(*win);
		RECT now{};
		QS_GetWindowRect(wnd, &now);
		DpiChanged(*win, real, now);
	}

	HWND focus = QS_GetNextDlgTabItem(wnd, nullptr, FALSE);
	if(!focus)
		focus = QS_GetNextDlgGroupItem(wnd, nullptr, FALSE);
	const LRESULT wantsFocus = QS_SendMessage(wnd, WM_INITDIALOG, reinterpret_cast<WPARAM>(focus), param);
	if(!W(wnd))
		return nullptr;
	if(wantsFocus && (!(style & DS_CONTROL) || visible))
	{
		focus = QS_GetNextDlgTabItem(wnd, nullptr, FALSE);
		if(!focus)
			focus = QS_GetNextDlgGroupItem(wnd, nullptr, FALSE);
		if(focus)
		{
			if(QS_SendMessage(focus, WM_GETDLGCODE, 0, 0) & DLGC_HASSETSEL)
				QS_SendMessage(focus, EM_SETSEL, 0, -1);
			QS_SetFocus(focus);
		}
	}
	if(!W(wnd))
		return nullptr;
	if(visible && !win->Visible())
	{
		QS_ShowWindow(wnd, SW_SHOWNORMAL);
		if(W(wnd))
			QS_UpdateWindow(wnd);
	}
	return W(wnd) ? wnd : nullptr;
}

BOOL WINAPI QS_EndDialog(HWND dialog, INT_PTR)
{
	Win *win = W(dialog);
	if(!win)
		return FALSE;
	// Сначала включить владельца, иначе система отдаст активность чужой программе
	if(win->owner && !win->owner->Enabled())
		QS_EnableWindow(win->owner->hwnd, TRUE);
	QS_SetWindowPos(dialog, nullptr, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
	QS_PostMessage(dialog, WM_NULL, 0, 0);
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Items

HWND WINAPI QS_GetDlgItem(HWND dialog, int id)
{
	const Win *win = W(dialog);
	if(!win)
		return IsFake(dialog) ? nullptr : ::GetDlgItem(dialog, id);
	for(const Win *child : win->children)
	{
		if(static_cast<int>(child->id) == id)
			return child->hwnd;
	}
	return nullptr;
}

int WINAPI QS_GetDlgCtrlID(HWND wnd)
{
	const Win *win = W(wnd);
	return win ? static_cast<int>(win->id) : (IsFake(wnd) ? 0 : ::GetDlgCtrlID(wnd));
}

LRESULT WINAPI QS_SendDlgItemMessage(HWND dialog, int id, UINT message, WPARAM wParam, LPARAM lParam)
{
	const HWND item = QS_GetDlgItem(dialog, id);
	return item ? QS_SendMessage(item, message, wParam, lParam) : 0;
}

UINT WINAPI QS_GetDlgItemInt(HWND dialog, int id, BOOL *translated, BOOL isSigned)
{
	if(translated)
		*translated = FALSE;
	wchar_t text[80]{};
	if(!QS_SendDlgItemMessage(dialog, id, WM_GETTEXT, 80, reinterpret_cast<LPARAM>(text)))
		return 0;
	const wchar_t *from = text;
	while(::iswspace(*from))
		from++;
	const bool negative = isSigned && *from == L'-';
	if(negative || *from == L'+')
		from++;
	if(!::iswdigit(*from))
		return 0;
	unsigned long long value = 0;
	for(; *from; from++)
	{
		if(!::iswdigit(*from))
		{
			if(*from == L',' || *from == L'.' || *from == L'\u00A0')
				continue;  // разделитель тысяч
			if(::iswspace(*from))
				break;
			return 0;
		}
		value = value * 10 + (*from - L'0');
		if(value > 0xFFFFFFFFull)
			return 0;
	}
	if(translated)
		*translated = TRUE;
	return negative ? static_cast<UINT>(-static_cast<long long>(value)) : static_cast<UINT>(value);
}

BOOL WINAPI QS_SetDlgItemInt(HWND dialog, int id, UINT value, BOOL isSigned)
{
	return QS_SetDlgItemText(dialog, id, (isSigned ? std::to_wstring(static_cast<int>(value)) : std::to_wstring(value)).c_str());
}

UINT WINAPI QS_GetDlgItemText(HWND dialog, int id, LPWSTR text, int size)
{
	if(size > 0)
		text[0] = 0;
	const HWND item = QS_GetDlgItem(dialog, id);
	return item ? QS_GetWindowText(item, text, size) : 0;
}

BOOL WINAPI QS_SetDlgItemText(HWND dialog, int id, LPCWSTR text)
{
	const HWND item = QS_GetDlgItem(dialog, id);
	return item ? QS_SetWindowText(item, text) : FALSE;
}

BOOL WINAPI QS_CheckDlgButton(HWND dialog, int id, UINT check)
{
	QS_SendDlgItemMessage(dialog, id, BM_SETCHECK, check, 0);
	return TRUE;
}

UINT WINAPI QS_IsDlgButtonChecked(HWND dialog, int id) { return static_cast<UINT>(QS_SendDlgItemMessage(dialog, id, BM_GETCHECK, 0, 0)); }

BOOL WINAPI QS_CheckRadioButton(HWND dialog, int first, int last, int check)
{
	const Win *win = W(dialog);
	if(!win)
		return IsFake(dialog) ? FALSE : ::CheckRadioButton(dialog, first, last, check);
	const std::vector<Win *> children = win->children;
	for(const Win *child : children)
	{
		const int id = static_cast<int>(child->id);
		if(id >= first && id <= last && IsButton(child))
			QS_SendMessage(child->hwnd, BM_SETCHECK, id == check ? BST_CHECKED : BST_UNCHECKED, 0);
	}
	return TRUE;
}

BOOL WINAPI QS_MapDialogRect(HWND dialog, LPRECT rect)
{
	const DialogData *data = DataOf(W(dialog));
	if(!data)
		return IsFake(dialog) ? FALSE : ::MapDialogRect(dialog, rect);
	rect->left = ::MulDiv(rect->left, data->baseX, 4);
	rect->right = ::MulDiv(rect->right, data->baseX, 4);
	rect->top = ::MulDiv(rect->top, data->baseY, 8);
	rect->bottom = ::MulDiv(rect->bottom, data->baseY, 8);
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Moving through a dialog

namespace
{

bool IsContainer(const Win *win) { return (win->exStyle & WS_EX_CONTROLPARENT) != 0; }

// Все элементы по порядку обхода; вложенные страницы раскрываются
void Flatten(const Win *win, std::vector<Win *> &list, bool deep)
{
	for(Win *child : win->children)
	{
		if(IsContainer(child) && deep)
		{
			if(child->Visible() && child->Enabled())
				Flatten(child, list, deep);
		} else
		{
			list.push_back(child);
		}
	}
}

bool CanTake(const Win *win) { return win->Visible() && win->Enabled(); }

HWND NextTab(Win *dialog, Win *from, bool previous)
{
	std::vector<Win *> list;
	Flatten(dialog, list, true);
	if(list.empty())
		return nullptr;
	const int count = static_cast<int>(list.size());
	int index = -1;
	for(int i = 0; i < count; i++)
	{
		if(list[i] == from || (from && list[i]->Contains(from)))
			index = i;
	}
	if(index < 0 && previous)
		index = 0;
	for(int step = 0; step < count; step++)
	{
		index = previous ? (index - 1 + count) % count : (index + 1) % count;
		if(CanTake(list[index]) && (list[index]->style & WS_TABSTOP))
			return list[index]->hwnd;
	}
	return from ? from->hwnd : nullptr;
}

}  // namespace

HWND WINAPI QS_GetNextDlgTabItem(HWND dialog, HWND ctrl, BOOL previous)
{
	Win *win = W(dialog);
	if(!win)
		return IsFake(dialog) ? nullptr : ::GetNextDlgTabItem(dialog, ctrl, previous);
	return NextTab(win, W(ctrl), previous != FALSE);
}

HWND WINAPI QS_GetNextDlgGroupItem(HWND dialog, HWND ctrl, BOOL previous)
{
	Win *win = W(dialog), *from = W(ctrl);
	if(!win)
		return IsFake(dialog) ? nullptr : ::GetNextDlgGroupItem(dialog, ctrl, previous);
	const Win *parent = from && from->parent ? from->parent : win;
	const auto &list = parent->children;
	const int count = static_cast<int>(list.size());
	if(!count)
		return nullptr;
	int index = 0;
	for(int i = 0; i < count; i++)
	{
		if(list[i] == from)
			index = i;
	}
	// Группа: от ближайшего сверху WS_GROUP до следующего
	int first = index, last = index;
	while(first > 0 && !(list[first]->style & WS_GROUP))
		first--;
	while(last + 1 < count && !(list[last + 1]->style & WS_GROUP))
		last++;
	if(!from)
		return CanTake(list[first]) ? list[first]->hwnd : nullptr;
	for(int i = previous ? index - 1 : index + 1, steps = last - first + 1; steps > 0; steps--, i += previous ? -1 : 1)
	{
		if(i < first)
			i = last;
		if(i > last)
			i = first;
		if(i == index)
			break;
		if(CanTake(list[i]) && !(QS_SendMessage(list[i]->hwnd, WM_GETDLGCODE, 0, 0) & DLGC_STATIC))
			return list[i]->hwnd;
	}
	return ctrl;
}

namespace
{

int DefaultID(HWND dialog)
{
	const LRESULT result = QS_SendMessage(dialog, DM_GETDEFID, 0, 0);
	return HIWORD(result) == DC_HASDEFID ? static_cast<short>(LOWORD(result)) : 0;
}

// Кнопка со стрелкой — тоже кнопка по умолчанию
bool IsDefault(const Win &button)
{
	const DWORD type = button.style & BS_TYPEMASK;
	return type == BS_DEFPUSHBUTTON || type == BS_DEFSPLITBUTTON;
}
bool IsPush(const Win &button)
{
	const DWORD type = button.style & BS_TYPEMASK;
	return type == BS_PUSHBUTTON || type == BS_SPLITBUTTON || IsDefault(button);
}

void ShowDefault(HWND button, bool on)
{
	Win *win = W(button);
	if(!win || !IsButton(win))
		return;
	if(IsPush(*win) && IsDefault(*win) != on)
		QS_SendMessage(button, BM_SETSTYLE, on ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON, TRUE);
}

// Обводка кнопки по умолчанию переезжает на кнопку с фокусом и обратно
void MoveDefault(HWND dialog, HWND focus)
{
	Win *win = W(dialog);
	if(!win)
		return;
	Win *target = W(focus);
	const bool button = target && IsButton(target) && IsPush(*target);
	const HWND def = button ? focus : QS_GetDlgItem(dialog, DefaultID(dialog));
	std::vector<Win *> list;
	Flatten(win, list, true);
	for(Win *item : list)
	{
		if(IsButton(item) && item->hwnd != def && IsDefault(*item))
			ShowDefault(item->hwnd, false);
	}
	if(def)
		ShowDefault(def, true);
}

void FocusItem(HWND dialog, HWND item)
{
	if(!item)
		return;
	if(QS_SendMessage(item, WM_GETDLGCODE, 0, 0) & DLGC_HASSETSEL)
		QS_SendMessage(item, EM_SETSEL, 0, -1);
	QS_SetFocus(item);
	MoveDefault(dialog, item);
}

void SaveFocus(Win *win, DialogData *data)
{
	const HWND focus = QS_GetFocus();
	if(focus && focus != win->hwnd && QS_IsChild(win->hwnd, focus))
		data->focus = focus;
}

bool RestoreFocus(Win *win, DialogData *data)
{
	if(win->style & WS_MINIMIZE)
		return true;
	const HWND focus = std::exchange(data->focus, nullptr);
	if(!focus || !QS_IsWindow(focus))
		return false;
	QS_SetFocus(focus);
	return true;
}

// Когда диалог сам выбирает, куда поставить фокус, текст поля выделяется целиком
bool FocusFirst(HWND dialog)
{
	const HWND first = QS_GetNextDlgTabItem(dialog, nullptr, FALSE);
	if(!first)
		return false;
	if(QS_SendMessage(first, WM_GETDLGCODE, 0, 0) & DLGC_HASSETSEL)
		QS_SendMessage(first, EM_SETSEL, 0, -1);
	QS_SetFocus(first);
	return true;
}

}  // namespace

/////////////////////////////////////////////////////////////////////////////
// Dialog procedure

LRESULT WINAPI QS_DefDlgProc(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	Win *win = W(wnd);
	DialogData *data = DataOf(win);
	if(!data)
		return win ? QS_DefWindowProc(wnd, message, wParam, lParam) : (IsFake(wnd) ? 0 : ::DefDlgProcW(wnd, message, wParam, lParam));
	INT_PTR handled = 0;
	data->result = 0;
	if(data->proc)
	{
		handled = data->proc(wnd, message, wParam, lParam);
		if(!W(wnd))
			return handled;
	}
	switch(message)
	{
	case WM_CTLCOLORMSGBOX: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: case WM_CTLCOLORBTN: case WM_CTLCOLORDLG: case WM_CTLCOLORSCROLLBAR: case WM_CTLCOLORSTATIC:
		return handled ? handled : QS_DefWindowProc(wnd, message, wParam, lParam);
	case WM_COMPAREITEM: case WM_VKEYTOITEM: case WM_CHARTOITEM: case WM_QUERYDRAGICON: case WM_INITDIALOG:
		return handled;
	}
	if(handled)
		return data->result;
	switch(message)
	{
	case WM_ERASEBKGND:
	{
		const HDC dc = reinterpret_cast<HDC>(wParam);
		const auto brush = reinterpret_cast<HBRUSH>(Send(win, WM_CTLCOLORDLG, wParam, reinterpret_cast<LPARAM>(wnd)));
		RECT clip{};
		QS_GetClipBox(dc, &clip);
		QS_FillRect(dc, &clip, brush ? brush : qsGetSysColorBrush(COLOR_3DFACE));
		return 1;
	}
	case WM_NCDESTROY:
		if(const auto font = win->props.find(L"qsOwnFont"); font != win->props.end())
		{
			QS_DeleteObject(font->second);
			win->props.erase(font);
		}
		win->font = nullptr;
		data->proc = nullptr;
		return QS_DefWindowProc(wnd, message, wParam, lParam);
	case WM_DPICHANGED:
	{
		const RECT place = *reinterpret_cast<const RECT *>(lParam);
		Rescale(*win, *data);
		if(!W(wnd))
			return 0;
		RECT rect{0, 0, win->before.width(), win->before.height()};
		AddFrame(rect, win->style, win->menu != nullptr, win->exStyle);
		QS_SetWindowPos(wnd, nullptr, place.left, place.top, rect.right - rect.left, rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
		return 0;
	}
	case WM_DPICHANGED_AFTERPARENT:
		Rescale(*win, *data);
		// Программа могла разложить элементы сама, пока диалог ещё считал по-старому
		if(W(wnd))
			Send(win, WM_SIZE, SIZE_RESTORED, Pack(QPoint(win->client.width(), win->client.height())));
		return 0;
	case WM_SETFONT:
		win->font = reinterpret_cast<HFONT>(wParam);
		return 0;
	case WM_GETFONT: return reinterpret_cast<LRESULT>(win->font);
	case WM_SHOWWINDOW:
		if(!wParam)
			SaveFocus(win, data);
		return QS_DefWindowProc(wnd, message, wParam, lParam);
	case WM_ACTIVATE:
		if(LOWORD(wParam) != WA_INACTIVE)
		{
			if(!RestoreFocus(win, data) && !FocusFirst(wnd))
				QS_SetFocus(wnd);
		} else
		{
			SaveFocus(win, data);
		}
		return 0;
	case WM_SETFOCUS:
		if(!RestoreFocus(win, data))
			FocusFirst(wnd);
		return 0;
	case DM_SETDEFID:
	{
		if(const HWND old = QS_GetDlgItem(wnd, data->def); old && data->def != static_cast<int>(wParam))
			ShowDefault(old, false);
		data->def = static_cast<int>(wParam);
		if(const HWND now = QS_GetDlgItem(wnd, data->def))
			ShowDefault(now, true);
		return TRUE;
	}
	case DM_GETDEFID:
	{
		if(data->def)
			return MAKELRESULT(data->def, DC_HASDEFID);
		return 0;
	}
	case WM_NEXTDLGCTL:
	{
		const HWND target = LOWORD(lParam) ? reinterpret_cast<HWND>(wParam) : QS_GetNextDlgTabItem(wnd, QS_GetFocus(), wParam != 0);
		FocusItem(wnd, target);
		return 0;
	}
	case WM_ENTERMENULOOP: case WM_LBUTTONDOWN: case WM_NCLBUTTONDOWN:
		return QS_DefWindowProc(wnd, message, wParam, lParam);
	case WM_CLOSE:
	{
		const HWND cancel = QS_GetDlgItem(wnd, IDCANCEL);
		if(cancel && !QS_IsWindowEnabled(cancel))
			Beep();
		else
			QS_PostMessage(wnd, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), reinterpret_cast<LPARAM>(cancel));
		return 0;
	}
	default: return QS_DefWindowProc(wnd, message, wParam, lParam);
	}
}

/////////////////////////////////////////////////////////////////////////////
// Keyboard

namespace
{

wchar_t Upper(wchar_t c) { return static_cast<wchar_t>(reinterpret_cast<UINT_PTR>(::CharUpperW(reinterpret_cast<LPWSTR>(static_cast<UINT_PTR>(c))))); }

// Та же клавиша на другой раскладке: Alt+Ы находит &S
bool SameLetter(wchar_t mnemonic, wchar_t typed)
{
	if(!mnemonic)
		return false;
	if(mnemonic == Upper(typed))
		return true;
	const SHORT key = ::VkKeyScanW(typed);
	if(key == -1)
		return false;
	static const HKL english = ::LoadKeyboardLayoutW(L"00000409", KLF_NOTELLSHELL | KLF_SUBSTITUTE_OK);
	return ::MapVirtualKeyExW(LOBYTE(key), MAPVK_VK_TO_CHAR, english) == static_cast<UINT>(mnemonic);
}

bool PressMnemonic(HWND dialog, HWND from, wchar_t letter)
{
	Win *win = W(dialog);
	std::vector<Win *> list;
	Flatten(win, list, true);
	if(list.empty())
		return false;
	int start = -1;
	for(size_t i = 0; i < list.size(); i++)
	{
		if(list[i]->hwnd == from || list[i]->Contains(W(from)))
			start = static_cast<int>(i);
	}
	const int count = static_cast<int>(list.size());
	for(int step = 1; step <= count; step++)
	{
		const int index = (start + step + count) % count;
		Win *item = list[index];
		if(!CanTake(item))
			continue;
		const LRESULT code = QS_SendMessage(item->hwnd, WM_GETDLGCODE, 0, 0);
		if(!IsButton(item) && !(code & DLGC_STATIC))
			continue;
		if(ClassIs(item, WC_STATICW) && (item->style & SS_NOPREFIX))
			continue;
		if(!SameLetter(MnemonicOf(item->text), letter))
			continue;
		if(code & DLGC_STATIC)
		{
			// Буква подписи ведёт в элемент за ней
			for(int next = index + 1; next < count; next++)
			{
				if(CanTake(list[next]) && !(QS_SendMessage(list[next]->hwnd, WM_GETDLGCODE, 0, 0) & DLGC_STATIC))
				{
					FocusItem(dialog, list[next]->hwnd);
					return true;
				}
			}
			continue;
		}
		if((item->style & BS_TYPEMASK) == BS_GROUPBOX)
			continue;
		FocusItem(dialog, item->hwnd);
		if(W(item->hwnd) && !(code & DLGC_RADIOBUTTON))
			QS_SendMessage(item->hwnd, BM_CLICK, 0, 0);
		else if(W(item->hwnd))
			QS_SendMessage(item->hwnd, BM_CLICK, 0, 0);
		return true;
	}
	return false;
}

}  // namespace

BOOL WINAPI QS_IsDialogMessage(HWND dialog, LPMSG msg)
{
	Win *win = W(dialog);
	if(!win)
		return IsFake(dialog) ? FALSE : ::IsDialogMessageW(dialog, msg);
	if(!msg->hwnd || (msg->hwnd != dialog && !QS_IsChild(dialog, msg->hwnd)))
		return FALSE;
	const Depth depth;
	switch(msg->message)
	{
	case WM_KEYDOWN:
	{
		const LRESULT code = QS_SendMessage(msg->hwnd, WM_GETDLGCODE, msg->wParam, reinterpret_cast<LPARAM>(msg));
		if(code & DLGC_WANTMESSAGE)
			break;
		switch(msg->wParam)
		{
		case VK_TAB:
			if(code & DLGC_WANTTAB)
				break;
			if(QS_GetKeyState(VK_CONTROL) < 0)
				break;
			SetCues(true);
			QS_SendMessage(dialog, WM_NEXTDLGCTL, QS_GetKeyState(VK_SHIFT) < 0, 0);
			return TRUE;
		case VK_RIGHT: case VK_DOWN: case VK_LEFT: case VK_UP:
			if(!(code & DLGC_WANTARROWS))
			{
				const HWND next = QS_GetNextDlgGroupItem(dialog, msg->hwnd, msg->wParam == VK_LEFT || msg->wParam == VK_UP);
				SetCues(true);
				if(next && next != msg->hwnd)
				{
					QS_SendMessage(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(next), 1);
					const Win *target = W(next);
					if(target && IsButton(target) && (target->style & BS_TYPEMASK) == BS_AUTORADIOBUTTON && QS_SendMessage(next, BM_GETCHECK, 0, 0) != BST_CHECKED)
						QS_SendMessage(next, BM_CLICK, 0, 0);
				}
				return TRUE;
			}
			break;
		case VK_CANCEL: case VK_ESCAPE:
			QS_SendMessage(dialog, WM_COMMAND, IDCANCEL, reinterpret_cast<LPARAM>(QS_GetDlgItem(dialog, IDCANCEL)));
			return TRUE;
		case VK_EXECUTE: case VK_RETURN:
		{
			HWND target = nullptr;
			int id = 0;
			const HWND focus = QS_GetFocus();
			if(focus && (QS_SendMessage(focus, WM_GETDLGCODE, 0, 0) & DLGC_DEFPUSHBUTTON))
			{
				target = focus;
				id = QS_GetDlgCtrlID(focus);
			} else if(const int def = DefaultID(dialog))
			{
				id = def;
				target = QS_GetDlgItem(dialog, def);
			} else
			{
				id = IDOK;
				target = QS_GetDlgItem(dialog, IDOK);
			}
			if(target && !QS_IsWindowEnabled(target))
				Beep();
			else
				QS_SendMessage(dialog, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(target));
			return TRUE;
		}
		}
		break;
	}
	case WM_CHAR:
	{
		const LRESULT code = QS_SendMessage(msg->hwnd, WM_GETDLGCODE, msg->wParam, reinterpret_cast<LPARAM>(msg));
		if(code & (DLGC_WANTCHARS | DLGC_WANTMESSAGE))
			break;
		if(msg->wParam == L'\t')
			return TRUE;
		if(PressMnemonic(dialog, msg->hwnd, static_cast<wchar_t>(msg->wParam)))
			return TRUE;
		break;
	}
	case WM_SYSKEYDOWN:
		if(msg->wParam == VK_MENU)
			SetCues(true);
		break;
	case WM_SYSCHAR:
		if(PressMnemonic(dialog, msg->hwnd, static_cast<wchar_t>(msg->wParam)))
			return TRUE;
		break;
	}
	QS_TranslateMessage(msg);
	QS_DispatchMessage(msg);
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Message box: the same dialog as every other one, so it follows the theme

namespace
{

struct BoxState
{
	int result = 0;
	bool done = false;
	int cancel = 0;
};

std::wstring SystemText(int button)
{
	using GetString = LPCWSTR(WINAPI *)(UINT);
	static const auto get = reinterpret_cast<GetString>(::GetProcAddress(::GetModuleHandleW(L"user32.dll"), "MB_GetString"));
	static constexpr const wchar_t *fallback[] = {L"OK", L"Cancel", L"&Abort", L"&Retry", L"&Ignore", L"&Yes", L"&No", L"&Close", L"Help", L"&Try Again", L"&Continue"};
	const wchar_t *text = get ? get(button - 1) : nullptr;
	return text ? text : fallback[button - 1];
}

INT_PTR CALLBACK BoxProc(HWND wnd, UINT message, WPARAM wParam, LPARAM)
{
	auto *state = static_cast<BoxState *>(QS_GetProp(wnd, L"qsBox"));
	if(message != WM_COMMAND || !state)
		return FALSE;
	int id = LOWORD(wParam);
	if(id == IDCANCEL && !QS_GetDlgItem(wnd, IDCANCEL))
		id = state->cancel;
	if(!id)
		return TRUE;
	state->result = id;
	state->done = true;
	QS_PostMessage(wnd, WM_NULL, 0, 0);
	return TRUE;
}

}  // namespace

int WINAPI QS_MessageBox(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type)
{
	if(!G().pump || ::GetCurrentThreadId() != G().thread)
	{
		if(G().quiet)
		{
			// Окно Windows подаёт звуковой сигнал, проверки обязаны молчать
			Log("message box of another thread: %ls", text ? text : L"");
			return (type & MB_TYPEMASK) == MB_YESNO ? IDNO : (type & MB_TYPEMASK) == MB_OK ? IDOK : IDCANCEL;
		}
		const Win *win = W(owner);
		return ::MessageBoxW(win ? win->Native() : (IsFake(owner) ? nullptr : owner), text, caption, type);
	}
	Win *ownerWin = W(owner);
	if(ownerWin)
		ownerWin = ownerWin->Top();
	struct Button
	{
		int id;
		std::wstring text;
	};
	std::vector<Button> buttons;
	const auto add = [&](int id) { buttons.push_back({id, SystemText(id)}); };
	switch(type & MB_TYPEMASK)
	{
	case MB_OKCANCEL: add(IDOK), add(IDCANCEL); break;
	case MB_ABORTRETRYIGNORE: add(IDABORT), add(IDRETRY), add(IDIGNORE); break;
	case MB_YESNOCANCEL: add(IDYES), add(IDNO), add(IDCANCEL); break;
	case MB_YESNO: add(IDYES), add(IDNO); break;
	case MB_RETRYCANCEL: add(IDRETRY), add(IDCANCEL); break;
	case MB_CANCELTRYCONTINUE: add(IDCANCEL), add(IDTRYAGAIN), add(IDCONTINUE); break;
	default: add(IDOK); break;
	}
	const DpiScope scope(ownerWin);
	LOGFONTW log{};
	QS_GetObject(FontFor(SystemFont::Message), sizeof(log), &log);
	const HFONT font = QS_CreateFontIndirect(&log);
	const std::wstring message = text ? text : L"";
	LPCWSTR iconID = nullptr;
	switch(type & MB_ICONMASK)
	{
	case MB_ICONERROR: iconID = IDI_ERROR; break;
	case MB_ICONQUESTION: iconID = IDI_QUESTION; break;
	case MB_ICONWARNING: iconID = IDI_WARNING; break;
	case MB_ICONINFORMATION: iconID = IDI_INFORMATION; break;
	}
	const int margin = Scale(14), icon = iconID ? Scale(32) : 0, gap = iconID ? Scale(12) : 0;
	MONITORINFO monitor{};
	monitor.cbSize = sizeof(monitor);
	::GetMonitorInfoW(ownerWin ? QS_MonitorFromWindow(ownerWin->hwnd, MONITOR_DEFAULTTONEAREST) : ::MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &monitor);
	const int limit = std::min<int>(Scale(520), (monitor.rcWork.right - monitor.rcWork.left) / 2);
	const QSize label = LabelSize(font, message, DT_WORDBREAK | DT_EXPANDTABS | DT_NOPREFIX, limit);
	const int buttonHeight = Scale(26);
	int buttonWidth = Scale(80);
	for(const Button &button : buttons)
		buttonWidth = std::max(buttonWidth, LabelSize(font, button.text, DT_SINGLELINE).width() + Scale(24));
	const int row = static_cast<int>(buttons.size()) * (buttonWidth + Scale(8)) - Scale(8);
	const int title = LabelSize(font, caption ? caption : L"", DT_SINGLELINE | DT_NOPREFIX).width() + Scale(60);
	const int width = std::min<int>(std::max({margin * 2 + icon + gap + label.width() + Scale(8), margin * 2 + row, title}), monitor.rcWork.right - monitor.rcWork.left - Scale(40));
	const int body = std::max(label.height(), icon);
	const int height = margin * 2 + body + Scale(8) + buttonHeight + Scale(20);
	DWORD style = WS_POPUP | WS_CAPTION | DS_MODALFRAME | WS_CLIPSIBLINGS;
	const bool closable = (type & MB_TYPEMASK) == MB_OK || std::any_of(buttons.begin(), buttons.end(), [](const Button &button) { return button.id == IDCANCEL; });
	if(closable)
		style |= WS_SYSMENU;
	const DWORD exStyle = WS_EX_DLGMODALFRAME | ((type & (MB_TOPMOST | MB_SYSTEMMODAL)) ? WS_EX_TOPMOST : 0);
	RECT rect{0, 0, width, height};
	AddFrame(rect, style, false, exStyle);
	const int fullWidth = rect.right - rect.left, fullHeight = rect.bottom - rect.top;
	RECT over = monitor.rcWork;
	if(ownerWin && ownerWin->Visible() && !(ownerWin->style & WS_MINIMIZE))
		QS_GetWindowRect(ownerWin->hwnd, &over);
	const int x = std::clamp<int>((over.left + over.right - fullWidth) / 2, monitor.rcWork.left, std::max<int>(monitor.rcWork.left, monitor.rcWork.right - fullWidth));
	const int y = std::clamp<int>((over.top + over.bottom - fullHeight) / 2, monitor.rcWork.top, std::max<int>(monitor.rcWork.top, monitor.rcWork.bottom - fullHeight));
	const HINSTANCE instance = ::GetModuleHandleW(nullptr);
	const HWND wnd = QS_CreateWindowEx(exStyle, L"#32770", caption ? caption : SystemText(IDABORT).c_str(), style, x, y, fullWidth, fullHeight, ownerWin ? ownerWin->hwnd : nullptr, nullptr, instance, nullptr);
	if(!wnd)
	{
		QS_DeleteObject(font);
		return 0;
	}
	W(wnd)->props[L"qsOwnFont"] = font;
	DialogData &data = *DataOf(W(wnd));
	BaseUnits(font, data.baseX, data.baseY);
	data.dpi = Dpi();
	BoxState state;
	state.cancel = buttons.size() == 1 ? buttons[0].id : (closable ? IDCANCEL : 0);
	QS_SetProp(wnd, L"qsBox", &state);
	QS_SendMessage(wnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
	if(iconID)
	{
		const HWND picture = QS_CreateWindowEx(0, WC_STATICW, L"", WS_CHILD | WS_VISIBLE | SS_ICON | SS_CENTERIMAGE, margin, margin, icon, icon, wnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(20)), instance, nullptr);
		QS_SendMessage(picture, STM_SETICON, reinterpret_cast<WPARAM>(QS_LoadIcon(nullptr, iconID)), 0);
	}
	const HWND static_ = QS_CreateWindowEx(0, WC_STATICW, message.c_str(), WS_CHILD | WS_VISIBLE | SS_NOPREFIX, margin + icon + gap, margin + std::max(0, (body - label.height()) / 2), std::max(label.width() + Scale(4), width - margin * 2 - icon - gap), label.height() + Scale(2), wnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(0xFFFF)), instance, nullptr);
	QS_SendMessage(static_, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
	const size_t def = std::min<size_t>((type & MB_DEFMASK) >> 8, buttons.size() - 1);
	int left = width - margin - row;
	HWND defWnd = nullptr;
	for(size_t i = 0; i < buttons.size(); i++)
	{
		const HWND button = QS_CreateWindowEx(0, WC_BUTTONW, buttons[i].text.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | (i == 0 ? WS_GROUP : 0) | (i == def ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), left, height - margin - buttonHeight, buttonWidth, buttonHeight, wnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(buttons[i].id)), instance, nullptr);
		QS_SendMessage(button, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
		if(i == def)
			defWnd = button;
		left += buttonWidth + Scale(8);
	}
	DataOf(W(wnd))->proc = BoxProc;
	DataOf(W(wnd))->def = buttons[def].id;
	DataOf(W(wnd))->focus = defWnd;
	const HWND previous = QS_GetActiveWindow();
	const bool disable = ownerWin && ownerWin->Enabled();
	const HWND ownerWnd = ownerWin ? ownerWin->hwnd : nullptr;
	QS_ReleaseCapture();
	if(disable)
		QS_EnableWindow(ownerWnd, FALSE);
	Beep(type & MB_ICONMASK);
	QS_ShowWindow(wnd, SW_SHOW);
	QS_SetFocus(defWnd);
	MSG msg{};
	bool quit = false;
	while(!state.done && QS_IsWindow(wnd))
	{
		if(!NextMessage(msg, wnd))
		{
			quit = true;
			break;
		}
		if(!QS_IsDialogMessage(wnd, &msg))
		{
			QS_TranslateMessage(&msg);
			QS_DispatchMessage(&msg);
		}
	}
	if(disable && QS_IsWindow(ownerWnd))
		QS_EnableWindow(ownerWnd, TRUE);
	if(QS_IsWindow(wnd))
	{
		QS_RemoveProp(wnd, L"qsBox");
		QS_DestroyWindow(wnd);
	}
	if(QS_IsWindow(previous))
		QS_SetActiveWindow(previous);
	if(quit)
		QS_PostQuitMessage(static_cast<int>(msg.wParam));
	return state.result;
}
