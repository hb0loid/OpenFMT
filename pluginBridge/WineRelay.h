/*
 * WineRelay.h
 * -----------
 * Purpose: Connects a plugin host in Wine with the tracker for Linux, in place of the named objects and window messages of Windows.
 * Notes  : Only used by the hosts. Get() returns nullptr unless the tracker for Linux has started this process.
 * Authors: OpenFMT
 */

#pragma once

#include "RelayPacket.h"

#include <windows.h>

#include <cwchar>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>

class WineRelay
{
	struct Waiting
	{
		HANDLE done;
		LRESULT result;
	};

	const HANDLE m_input = GetStdHandle(STD_INPUT_HANDLE), m_output = GetStdHandle(STD_OUTPUT_HANDLE);
	const HANDLE m_closed = CreateEventW(nullptr, TRUE, FALSE, nullptr), m_incoming = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	const DWORD m_guiThread = GetCurrentThreadId();
	DWORD m_number = 0;
	HWND m_window = nullptr;
	std::mutex m_lock;
	std::map<HANDLE, uint32_t> m_ids;
	std::map<uint32_t, HANDLE> m_events;
	std::map<uint32_t, Waiting *> m_waiting;
	std::deque<RelayPacket> m_messages;
	uint32_t m_lastID = 0;

	WineRelay()
	{
		wchar_t number[16]{};
		if(!GetEnvironmentVariableW(L"" OPENFMT_RELAY_VARIABLE, number, 16))
			return;
		m_number = wcstoul(number, nullptr, 10);
		// Programs that the plugin starts have nothing to do with it.
		SetEnvironmentVariableW(L"" OPENFMT_RELAY_VARIABLE, nullptr);
		WNDCLASSW windowClass{};
		windowClass.lpfnWndProc = WindowProc;
		windowClass.hInstance = GetModuleHandleW(nullptr);
		windowClass.lpszClassName = L"OpenFMTWineRelay";
		RegisterClassW(&windowClass);
		m_window = CreateWindowExW(0, windowClass.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, windowClass.hInstance, nullptr);
		SetWindowLongPtrW(m_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
		if(const HANDLE thread = CreateThread(nullptr, 0, &ReaderThread, this, 0, nullptr))
		{
			SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);
			CloseHandle(thread);
		}
	}

	void Write(const void *data, DWORD size)
	{
		DWORD written = 0;
		WriteFile(m_output, data, size, &written, nullptr);  // Fits into a pipe as a whole
	}

	bool Read(RelayPacket &packet)
	{
		for(DWORD size = 0; size < sizeof(packet);)
		{
			DWORD read = 0;
			if(!ReadFile(m_input, reinterpret_cast<char *>(&packet) + size, sizeof(packet) - size, &read, nullptr) || !read)
				return false;
			size += read;
		}
		return true;
	}

	static DWORD WINAPI ReaderThread(LPVOID data)
	{
		static_cast<WineRelay *>(data)->Reader();
		return 0;
	}

	void Reader()
	{
		RelayPacket packet;
		while(Read(packet))
		{
			const std::lock_guard<std::mutex> guard(m_lock);
			if(packet.type == RelayPacket::Signal)
			{
				if(const auto event = m_events.find(packet.id); event != m_events.end())
					SetEvent(event->second);
			} else if(packet.type == RelayPacket::Reply)
			{
				if(const auto waiting = m_waiting.find(packet.id); waiting != m_waiting.end())
				{
					waiting->second->result = static_cast<LRESULT>(packet.wParam);
					SetEvent(waiting->second->done);
				}
			} else if(packet.type == RelayPacket::Post || packet.type == RelayPacket::Send)
			{
				m_messages.push_back(packet);
				SetEvent(m_incoming);
				PostMessageW(m_window, WM_USER, 0, 0);
			}
		}
		SetEvent(m_closed);
	}

	// Messages of the tracker, in the thread that owns the windows
	void Dispatch()
	{
		for(;;)
		{
			RelayPacket packet;
			{
				const std::lock_guard<std::mutex> guard(m_lock);
				if(m_messages.empty())
					return;
				packet = m_messages.front();
				m_messages.pop_front();
			}
			const HWND window = static_cast<HWND>(LongToHandle(static_cast<long>(packet.window)));
			if(packet.message == RelayShowWindow)
				ShowWindow(window, SW_SHOWNA);
			const LRESULT result = SendMessageW(window, packet.message, static_cast<WPARAM>(packet.wParam), static_cast<LPARAM>(packet.lParam));
			if(packet.type != RelayPacket::Send)
				continue;
			packet.type = RelayPacket::Reply;
			packet.wParam = static_cast<uint64_t>(static_cast<int64_t>(result));
			Write(&packet, sizeof(packet));
		}
	}

	static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		auto *relay = reinterpret_cast<WineRelay *>(GetWindowLongPtrW(window, GWLP_USERDATA));
		if(!relay || message != WM_USER)
			return DefWindowProcW(window, message, wParam, lParam);
		relay->Dispatch();
		return 0;
	}

	static std::wstring FileName(const wchar_t *name)
	{
		const wchar_t *last = wcsrchr(name, L'\\');
		return std::wstring(L"\\\\?\\unix\\dev\\shm\\") + (last ? last + 1 : name);
	}

public:
	// Has to be called first by the thread that owns the windows
	static WineRelay *Get()
	{
		static WineRelay *const relay = []() -> WineRelay *
		{
			auto *instance = new WineRelay;
			return instance->m_window ? instance : nullptr;
		}();
		return relay;
	}

	// The process number that Wine knows is not unique among all hosts.
	DWORD Number() const { return m_number; }

	// Is set when the tracker is gone. A new handle, to be closed like that of a process
	HANDLE Tracker() const
	{
		HANDLE copy = nullptr;
		DuplicateHandle(GetCurrentProcess(), m_closed, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS);
		return copy;
	}

	HANDLE OpenEvent(const wchar_t *name)
	{
		const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		struct
		{
			RelayPacket packet;
			char name[256];
		} data{};
		const int size = WideCharToMultiByte(CP_UTF8, 0, name, -1, data.name, sizeof(data.name), nullptr, nullptr);
		if(!event || size <= 1)
			return nullptr;
		{
			const std::lock_guard<std::mutex> guard(m_lock);
			data.packet.id = ++m_lastID;
			// The handle may have belonged to an event that has been closed since.
			if(const auto old = m_ids.find(event); old != m_ids.end())
				m_events.erase(old->second);
			m_ids[event] = data.packet.id;
			m_events[data.packet.id] = event;
		}
		data.packet.type = RelayPacket::OpenEvent;
		data.packet.message = static_cast<uint32_t>(size - 1);
		Write(&data, sizeof(data.packet) + data.packet.message);
		return event;
	}

	// Returns false if the event is not shared with the tracker
	bool Signal(HANDLE event)
	{
		RelayPacket packet;
		{
			const std::lock_guard<std::mutex> guard(m_lock);
			const auto found = m_ids.find(event);
			if(found == m_ids.end())
				return false;
			packet.id = found->second;
		}
		Write(&packet, sizeof(packet));
		return true;
	}

	void Forget(HANDLE event)
	{
		const std::lock_guard<std::mutex> guard(m_lock);
		const auto found = m_ids.find(event);
		if(found == m_ids.end())
			return;
		m_events.erase(found->second);
		m_ids.erase(found);
	}

	// Creates the memory if a size is given
	HANDLE OpenMemory(const wchar_t *name, DWORD size = 0)
	{
		const HANDLE file = CreateFileW(FileName(name).c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, size ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if(file == INVALID_HANDLE_VALUE)
			return nullptr;
		// The name is not needed anymore as soon as both sides have opened it.
		if(!size)
			DeleteFileW(FileName(name).c_str());
		const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, size, nullptr);
		CloseHandle(file);
		return mapping;
	}

	void Post(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		RelayPacket packet;
		packet.type = RelayPacket::Post;
		packet.window = static_cast<uint32_t>(HandleToLong(window));
		packet.message = message;
		packet.wParam = wParam;
		packet.lParam = static_cast<uint64_t>(static_cast<int64_t>(lParam));
		Write(&packet, sizeof(packet));
	}

	// Sends a message to a window of the tracker
	LRESULT Send(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		Waiting waiting{CreateEventW(nullptr, TRUE, FALSE, nullptr), 0};
		RelayPacket packet;
		{
			const std::lock_guard<std::mutex> guard(m_lock);
			packet.id = ++m_lastID;
			m_waiting[packet.id] = &waiting;
		}
		packet.type = RelayPacket::Send;
		packet.window = static_cast<uint32_t>(HandleToLong(window));
		packet.message = message;
		packet.wParam = wParam;
		packet.lParam = static_cast<uint64_t>(static_cast<int64_t>(lParam));
		Write(&packet, sizeof(packet));
		const HANDLE objects[] = {waiting.done, m_closed, m_incoming};
		const bool gui = GetCurrentThreadId() == m_guiThread;
		for(;;)
		{
			// The tracker may ask something before it answers.
			const DWORD result = gui ? MsgWaitForMultipleObjects(3, objects, FALSE, INFINITE, QS_SENDMESSAGE) : WaitForMultipleObjects(2, objects, FALSE, INFINITE);
			if(result == WAIT_OBJECT_0 || result == WAIT_OBJECT_0 + 1 || result == WAIT_FAILED)
				break;
			if(result == WAIT_OBJECT_0 + 2)
				Dispatch();
			MSG msg;
			PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
		}
		{
			const std::lock_guard<std::mutex> guard(m_lock);
			m_waiting.erase(packet.id);
		}
		CloseHandle(waiting.done);
		return waiting.result;
	}

	// The tracker puts the window of the X server that belongs to this one into its own window, and shows it afterwards.
	static HWND CreateOuterWindow(const wchar_t *windowClass, uint32_t &serverWindow)
	{
		const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass, L"", WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 100, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
		serverWindow = window ? static_cast<uint32_t>(HandleToLong(GetPropW(window, L"__wine_x11_whole_window"))) : 0;
		if(window && !serverWindow)
		{
			DestroyWindow(window);
			return nullptr;
		}
		return window;
	}
};
