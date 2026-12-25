/*
 * keyboard.cpp
 * ------------
 * Purpose: Keys of Linux under the numbers that Windows gives them.
 * Notes  : A letter is known by what the layout gives if that is Latin, any other key by its place on the keyboard.
 * Authors: OpenFMT
 */

#include "keyboard.h"

#include "system.h"

#include <QtGui/QGuiApplication>

namespace
{

struct Place
{
	WORD scan;      // набор 1; дополнительные + 0x100
	WORD evdev;     // код Linux
	BYTE key;
	wchar_t plain, shifted;
	const wchar_t *name;
};

const Place places[] = {
	{0x01, 1, VK_ESCAPE, 0x1B, 0x1B, L"Esc"}, {0x02, 2, '1', L'1', L'!', L"1"}, {0x03, 3, '2', L'2', L'@', L"2"}, {0x04, 4, '3', L'3', L'#', L"3"}, {0x05, 5, '4', L'4', L'$', L"4"},
	{0x06, 6, '5', L'5', L'%', L"5"}, {0x07, 7, '6', L'6', L'^', L"6"}, {0x08, 8, '7', L'7', L'&', L"7"}, {0x09, 9, '8', L'8', L'*', L"8"}, {0x0A, 10, '9', L'9', L'(', L"9"},
	{0x0B, 11, '0', L'0', L')', L"0"}, {0x0C, 12, VK_OEM_MINUS, L'-', L'_', L"-"}, {0x0D, 13, VK_OEM_PLUS, L'=', L'+', L"="}, {0x0E, 14, VK_BACK, 8, 8, L"Backspace"}, {0x0F, 15, VK_TAB, 9, 9, L"Tab"},
	{0x10, 16, 'Q', L'q', L'Q', L"Q"}, {0x11, 17, 'W', L'w', L'W', L"W"}, {0x12, 18, 'E', L'e', L'E', L"E"}, {0x13, 19, 'R', L'r', L'R', L"R"}, {0x14, 20, 'T', L't', L'T', L"T"},
	{0x15, 21, 'Y', L'y', L'Y', L"Y"}, {0x16, 22, 'U', L'u', L'U', L"U"}, {0x17, 23, 'I', L'i', L'I', L"I"}, {0x18, 24, 'O', L'o', L'O', L"O"}, {0x19, 25, 'P', L'p', L'P', L"P"},
	{0x1A, 26, VK_OEM_4, L'[', L'{', L"["}, {0x1B, 27, VK_OEM_6, L']', L'}', L"]"}, {0x1C, 28, VK_RETURN, 13, 13, L"Enter"}, {0x1D, 29, VK_CONTROL, 0, 0, L"Ctrl"},
	{0x1E, 30, 'A', L'a', L'A', L"A"}, {0x1F, 31, 'S', L's', L'S', L"S"}, {0x20, 32, 'D', L'd', L'D', L"D"}, {0x21, 33, 'F', L'f', L'F', L"F"}, {0x22, 34, 'G', L'g', L'G', L"G"},
	{0x23, 35, 'H', L'h', L'H', L"H"}, {0x24, 36, 'J', L'j', L'J', L"J"}, {0x25, 37, 'K', L'k', L'K', L"K"}, {0x26, 38, 'L', L'l', L'L', L"L"}, {0x27, 39, VK_OEM_1, L';', L':', L";"},
	{0x28, 40, VK_OEM_7, L'\'', L'"', L"'"}, {0x29, 41, VK_OEM_3, L'`', L'~', L"`"}, {0x2A, 42, VK_SHIFT, 0, 0, L"Shift"}, {0x2B, 43, VK_OEM_5, L'\\', L'|', L"\\"},
	{0x2C, 44, 'Z', L'z', L'Z', L"Z"}, {0x2D, 45, 'X', L'x', L'X', L"X"}, {0x2E, 46, 'C', L'c', L'C', L"C"}, {0x2F, 47, 'V', L'v', L'V', L"V"}, {0x30, 48, 'B', L'b', L'B', L"B"},
	{0x31, 49, 'N', L'n', L'N', L"N"}, {0x32, 50, 'M', L'm', L'M', L"M"}, {0x33, 51, VK_OEM_COMMA, L',', L'<', L","}, {0x34, 52, VK_OEM_PERIOD, L'.', L'>', L"."}, {0x35, 53, VK_OEM_2, L'/', L'?', L"/"},
	{0x36, 54, VK_SHIFT, 0, 0, L"Right Shift"}, {0x37, 55, VK_MULTIPLY, L'*', L'*', L"Num *"}, {0x38, 56, VK_MENU, 0, 0, L"Alt"}, {0x39, 57, VK_SPACE, L' ', L' ', L"Space"}, {0x3A, 58, VK_CAPITAL, 0, 0, L"Caps Lock"},
	{0x3B, 59, VK_F1, 0, 0, L"F1"}, {0x3C, 60, VK_F2, 0, 0, L"F2"}, {0x3D, 61, VK_F3, 0, 0, L"F3"}, {0x3E, 62, VK_F4, 0, 0, L"F4"}, {0x3F, 63, VK_F5, 0, 0, L"F5"}, {0x40, 64, VK_F6, 0, 0, L"F6"},
	{0x41, 65, VK_F7, 0, 0, L"F7"}, {0x42, 66, VK_F8, 0, 0, L"F8"}, {0x43, 67, VK_F9, 0, 0, L"F9"}, {0x44, 68, VK_F10, 0, 0, L"F10"}, {0x145, 69, VK_NUMLOCK, 0, 0, L"Num Lock"}, {0x46, 70, VK_SCROLL, 0, 0, L"Scroll Lock"},
	{0x47, 71, VK_NUMPAD7, L'7', L'7', L"Num 7"}, {0x48, 72, VK_NUMPAD8, L'8', L'8', L"Num 8"}, {0x49, 73, VK_NUMPAD9, L'9', L'9', L"Num 9"}, {0x4A, 74, VK_SUBTRACT, L'-', L'-', L"Num -"},
	{0x4B, 75, VK_NUMPAD4, L'4', L'4', L"Num 4"}, {0x4C, 76, VK_NUMPAD5, L'5', L'5', L"Num 5"}, {0x4D, 77, VK_NUMPAD6, L'6', L'6', L"Num 6"}, {0x4E, 78, VK_ADD, L'+', L'+', L"Num +"},
	{0x4F, 79, VK_NUMPAD1, L'1', L'1', L"Num 1"}, {0x50, 80, VK_NUMPAD2, L'2', L'2', L"Num 2"}, {0x51, 81, VK_NUMPAD3, L'3', L'3', L"Num 3"}, {0x52, 82, VK_NUMPAD0, L'0', L'0', L"Num 0"},
	{0x53, 83, VK_DECIMAL, L'.', L'.', L"Num Del"}, {0x56, 86, VK_OEM_102, L'\\', L'|', L"\\"}, {0x57, 87, VK_F11, 0, 0, L"F11"}, {0x58, 88, VK_F12, 0, 0, L"F12"},
	{0x11C, 96, VK_RETURN, 13, 13, L"Num Enter"}, {0x11D, 97, VK_CONTROL, 0, 0, L"Right Ctrl"}, {0x135, 98, VK_DIVIDE, L'/', L'/', L"Num /"}, {0x137, 99, VK_SNAPSHOT, 0, 0, L"Prnt Scrn"},
	{0x138, 100, VK_MENU, 0, 0, L"Right Alt"}, {0x147, 102, VK_HOME, 0, 0, L"Home"}, {0x148, 103, VK_UP, 0, 0, L"Up"}, {0x149, 104, VK_PRIOR, 0, 0, L"Page Up"}, {0x14B, 105, VK_LEFT, 0, 0, L"Left"},
	{0x14D, 106, VK_RIGHT, 0, 0, L"Right"}, {0x14F, 107, VK_END, 0, 0, L"End"}, {0x150, 108, VK_DOWN, 0, 0, L"Down"}, {0x151, 109, VK_NEXT, 0, 0, L"Page Down"}, {0x152, 110, VK_INSERT, 0, 0, L"Insert"},
	{0x153, 111, VK_DELETE, 0, 0, L"Delete"}, {0x45, 119, VK_PAUSE, 0, 0, L"Pause"}, {0x15B, 125, VK_LWIN, 0, 0, L"Left Windows"}, {0x15C, 126, VK_RWIN, 0, 0, L"Right Windows"}, {0x15D, 127, VK_APPS, 0, 0, L"Application"},
	{0x120, 113, VK_VOLUME_MUTE, 0, 0, L"Mute"}, {0x12E, 114, VK_VOLUME_DOWN, 0, 0, L"Volume Down"}, {0x130, 115, VK_VOLUME_UP, 0, 0, L"Volume Up"},
	{0x119, 163, VK_MEDIA_NEXT_TRACK, 0, 0, L"Next Track"}, {0x122, 164, VK_MEDIA_PLAY_PAUSE, 0, 0, L"Play/Pause"}, {0x110, 165, VK_MEDIA_PREV_TRACK, 0, 0, L"Previous Track"}, {0x124, 166, VK_MEDIA_STOP, 0, 0, L"Stop"},
	{0x16A, 158, VK_BROWSER_BACK, 0, 0, L"Back"}, {0x169, 159, VK_BROWSER_FORWARD, 0, 0, L"Forward"}, {0x64, 183, VK_F13, 0, 0, L"F13"}, {0x65, 184, VK_F14, 0, 0, L"F14"}, {0x66, 185, VK_F15, 0, 0, L"F15"}};

// Русские буквы на своих местах: по ним программа узнаёт, какая клавиша дала букву
const wchar_t russian[] = L"йцукенгшщзхъфывапролджэячсмитьбюё", places10[] = L"qwertyuiop[]asdfghjkl;'zxcvbnm,.`";

const Place *ByEvdev(quint32 code)
{
	for(const Place &place : places)
	{
		if(place.evdev == code)
			return &place;
	}
	return nullptr;
}

const Place *ByKey(UINT key)
{
	if(key == VK_LSHIFT || key == VK_RSHIFT)
		key = VK_SHIFT;
	else if(key == VK_LCONTROL || key == VK_RCONTROL)
		key = VK_CONTROL;
	else if(key == VK_LMENU || key == VK_RMENU)
		key = VK_MENU;
	for(const Place &place : places)
	{
		if(place.key == key)
			return &place;
	}
	return nullptr;
}

const Place *ByScan(UINT scan)
{
	const Place *other = nullptr;
	for(const Place &place : places)
	{
		if(place.scan == scan)
			return &place;
		if((place.scan & 0xFF) == (scan & 0xFF) && !other)
			other = &place;
	}
	return other;
}

const Place *Of(const QKeyEvent &event) { return event.nativeScanCode() > 8 ? ByEvdev(event.nativeScanCode() - 8) : nullptr; }

BYTE keys[256];
Qt::KeyboardModifiers held, seen;

Qt::KeyboardModifiers Held()
{
	// Щелчок мыши приносит более свежие сведения, чем последняя клавиша
	const Qt::KeyboardModifiers now = QGuiApplication::keyboardModifiers();
	return now != seen ? now : held;
}

bool Down(int key, Qt::KeyboardModifiers modifiers)
{
	switch(key)
	{
	case VK_SHIFT: return modifiers.testFlag(Qt::ShiftModifier);
	case VK_CONTROL: return modifiers.testFlag(Qt::ControlModifier);
	case VK_MENU: return modifiers.testFlag(Qt::AltModifier);
	case VK_LSHIFT: case VK_RSHIFT: return modifiers.testFlag(Qt::ShiftModifier) && ((keys[key] & 0x80) || (key == VK_LSHIFT && !(keys[VK_RSHIFT] & 0x80)));
	case VK_LCONTROL: case VK_RCONTROL: return modifiers.testFlag(Qt::ControlModifier) && ((keys[key] & 0x80) || (key == VK_LCONTROL && !(keys[VK_RCONTROL] & 0x80)));
	case VK_LMENU: case VK_RMENU: return modifiers.testFlag(Qt::AltModifier) && ((keys[key] & 0x80) || (key == VK_LMENU && !(keys[VK_RMENU] & 0x80)));
	case VK_LBUTTON: return QGuiApplication::mouseButtons().testFlag(Qt::LeftButton);
	case VK_RBUTTON: return QGuiApplication::mouseButtons().testFlag(Qt::RightButton);
	case VK_MBUTTON: return QGuiApplication::mouseButtons().testFlag(Qt::MiddleButton);
	case VK_XBUTTON1: return QGuiApplication::mouseButtons().testFlag(Qt::BackButton);
	case VK_XBUTTON2: return QGuiApplication::mouseButtons().testFlag(Qt::ForwardButton);
	default: return key > 0 && key < 256 && (keys[key] & 0x80);
	}
}

}  // namespace

unsigned KeyCodeOf(const QKeyEvent &event)
{
	const int key = event.key();
	const bool pad = event.modifiers().testFlag(Qt::KeypadModifier);
	if(!pad && ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9)))
		return static_cast<unsigned>(key);
	const Place *place = Of(event);
	if(place && place->key >= VK_NUMPAD0 && place->key <= VK_NUMPAD9 && !(key >= Qt::Key_0 && key <= Qt::Key_9))
	{
		// Цифровой блок без Num Lock
		static constexpr BYTE plain[] = {VK_INSERT, VK_END, VK_DOWN, VK_NEXT, VK_LEFT, VK_CLEAR, VK_RIGHT, VK_HOME, VK_UP, VK_PRIOR};
		return plain[place->key - VK_NUMPAD0];
	}
	if(place && place->key == VK_DECIMAL && key == Qt::Key_Delete)
		return VK_DELETE;
	if(place)
		return place->key;
	// Событие без места на клавиатуре (программная клавиатура, проверки)
	switch(key)
	{
	case Qt::Key_Escape: return VK_ESCAPE;
	case Qt::Key_Tab: case Qt::Key_Backtab: return VK_TAB;
	case Qt::Key_Backspace: return VK_BACK;
	case Qt::Key_Return: case Qt::Key_Enter: return VK_RETURN;
	case Qt::Key_Insert: return VK_INSERT;
	case Qt::Key_Delete: return VK_DELETE;
	case Qt::Key_Home: return VK_HOME;
	case Qt::Key_End: return VK_END;
	case Qt::Key_Left: return VK_LEFT;
	case Qt::Key_Up: return VK_UP;
	case Qt::Key_Right: return VK_RIGHT;
	case Qt::Key_Down: return VK_DOWN;
	case Qt::Key_PageUp: return VK_PRIOR;
	case Qt::Key_PageDown: return VK_NEXT;
	case Qt::Key_Space: return VK_SPACE;
	case Qt::Key_Shift: return VK_SHIFT;
	case Qt::Key_Control: return VK_CONTROL;
	case Qt::Key_Alt: return VK_MENU;
	}
	return key >= Qt::Key_F1 && key <= Qt::Key_F24 ? static_cast<unsigned>(VK_F1 + key - Qt::Key_F1) : 0;
}

unsigned ScanCodeOf(const QKeyEvent &event)
{
	const Place *place = Of(event);
	if(!place)
		place = ByKey(KeyCodeOf(event));
	return place ? place->scan : 0;
}

void NoteKey(const QKeyEvent &event)
{
	const unsigned key = KeyCodeOf(event), scan = ScanCodeOf(event);
	const bool press = event.type() == QEvent::KeyPress;
	const auto set = [press](unsigned which)
	{
		if(which && which < 256)
			keys[which] = static_cast<BYTE>(press ? ((keys[which] ^ ((keys[which] & 0x80) ? 0 : 1)) | 0x80) : (keys[which] & 1));
	};
	set(key);
	if(key == VK_SHIFT)
		set(scan == 0x36 ? VK_RSHIFT : VK_LSHIFT);
	else if(key == VK_CONTROL)
		set(scan & 0x100 ? VK_RCONTROL : VK_LCONTROL);
	else if(key == VK_MENU)
		set(scan & 0x100 ? VK_RMENU : VK_LMENU);
	held = event.modifiers();
	seen = QGuiApplication::keyboardModifiers();
}

extern "C"
{

SHORT WINAPI GetKeyState(INT key) { return static_cast<SHORT>((Down(key, Held()) ? 0x8000 : 0) | (key > 0 && key < 256 ? keys[key] & 1 : 0)); }
SHORT WINAPI GetAsyncKeyState(INT key) { return static_cast<SHORT>(Down(key, QGuiApplication::queryKeyboardModifiers()) ? 0x8000 : 0); }

BOOL WINAPI GetKeyboardState(LPBYTE state)
{
	for(int key = 0; key < 256; key++)
		state[key] = static_cast<BYTE>((Down(key, Held()) ? 0x80 : 0) | (keys[key] & 1));
	return TRUE;
}

UINT WINAPI SendInput(UINT, LPINPUT, int) { return 0; }

// Раскладка здесь одна: переключение видно по самим буквам
HKL WINAPI GetKeyboardLayout(DWORD) { return reinterpret_cast<HKL>(static_cast<ULONG_PTR>(0x04090409)); }
HKL WINAPI LoadKeyboardLayoutW(LPCWSTR, UINT) { return GetKeyboardLayout(0); }

UINT WINAPI GetKeyboardLayoutList(INT count, HKL *out)
{
	if(count > 0)
		*out = GetKeyboardLayout(0);
	return 1;
}

UINT WINAPI MapVirtualKeyExW(UINT code, UINT kind, HKL)
{
	switch(kind)
	{
	case MAPVK_VK_TO_VSC:
	case MAPVK_VK_TO_VSC_EX:
		if(const Place *place = ByKey(code))
			return place->scan & 0xFF;
		return 0;
	case MAPVK_VSC_TO_VK:
	case MAPVK_VSC_TO_VK_EX:
		if(const Place *place = ByScan(code))
			return place->key;
		return 0;
	case MAPVK_VK_TO_CHAR:
		if(const Place *place = ByKey(code))
			return towupper(place->plain);
		return 0;
	}
	return 0;
}

UINT WINAPI MapVirtualKeyW(UINT code, UINT kind) { return MapVirtualKeyExW(code, kind, nullptr); }

SHORT WINAPI VkKeyScanW(WCHAR c)
{
	const wchar_t lower = static_cast<wchar_t>(towlower(c));
	const wchar_t *own = c ? wcschr(russian, lower) : nullptr;
	const bool capital = own && lower != c;
	if(own)
		c = places10[own - russian];
	for(const Place &place : places)
	{
		if(!place.plain)
			continue;
		if(place.plain == c)
			return static_cast<SHORT>(place.key | (capital ? 0x100 : 0));
		if(place.shifted == c)
			return static_cast<SHORT>(place.key | 0x100);
	}
	return -1;
}

WORD WINAPI VkKeyScanExW(WCHAR c, HKL) { return static_cast<WORD>(VkKeyScanW(c)); }

INT WINAPI ToUnicodeEx(UINT key, UINT, const BYTE *state, LPWSTR out, int size, UINT, HKL)
{
	const Place *place = ByKey(key);
	if(!place || !place->plain || size < 1)
		return 0;
	const bool shift = (state[VK_SHIFT] & 0x80) != 0, control = (state[VK_CONTROL] & 0x80) != 0;
	if(control && !(state[VK_MENU] & 0x80))
	{
		if(place->key < 'A' || place->key > 'Z')
			return 0;
		*out = static_cast<wchar_t>(place->key - 'A' + 1);
		return 1;
	}
	*out = shift ? place->shifted : place->plain;
	return 1;
}

INT WINAPI GetKeyNameTextW(LONG code, LPWSTR out, INT size)
{
	const Place *place = ByScan(((code >> 16) & 0xFF) | ((code & 0x1000000) ? 0x100 : 0));
	lstrcpynW(out, place ? place->name : L"", size);
	return lstrlenW(out);
}

}  // extern "C"
