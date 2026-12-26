/*
 * wine.cpp
 * --------
 * Purpose: Plugins for Windows: starts their hosts in Wine and talks with them.
 * Authors: OpenFMT
 */

#include "wine.h"
#include "events.h"
#include "relay.h"
#include "../../pluginBridge/RelayPacket.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;

// Окна оболочки (qt/qs.h, qt/Win32Remap.h)
namespace qs { HWND FromNumber(DWORD number); }
LRESULT WINAPI QS_SendMessage(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);
BOOL WINAPI QS_PostMessage(HWND wnd, UINT message, WPARAM wParam, LPARAM lParam);

namespace
{

class WineHost;

struct Incoming
{
	std::shared_ptr<WineHost> host;
	RelayPacket packet;
};

std::mutex messageLock;
std::deque<Incoming> messages;  // от программ в Wine, для потока окон

HANDLE MessageArrived()
{
	static const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	return event;
}

bool InWindowThread() { return qApp && QThread::currentThread() == qApp->thread(); }

class WineHost final : public Relay, public std::enable_shared_from_this<WineHost>
{
	const int m_input, m_output;
	std::atomic<bool> m_closed{false};
	std::mutex m_lock;
	std::condition_variable m_changed;
	std::map<uint32_t, std::optional<LRESULT>> m_answers;
	uint32_t m_last = 0;

	bool Read(void *data, size_t size)
	{
		for(auto *at = static_cast<char *>(data); size;)
		{
			const ssize_t length = read(m_input, at, size);
			if(length < 0 && errno == EINTR)
				continue;
			if(length <= 0)
				return false;
			at += length;
			size -= static_cast<size_t>(length);
		}
		return true;
	}

	bool Handle(const RelayPacket &packet)
	{
		switch(packet.type)
		{
		case RelayPacket::OpenEvent:
		{
			std::string name(std::min<size_t>(packet.message, 256), '\0');
			if(!Read(name.data(), name.size()))
				return false;
			const std::lock_guard guard(WaitLock());
			AttachEvent(name, shared_from_this(), packet.id);
			return true;
		}
		case RelayPacket::Signal:
		{
			const std::lock_guard guard(WaitLock());
			SignalFrom(*this, packet.id);
			return true;
		}
		case RelayPacket::Reply:
		{
			const std::lock_guard guard(m_lock);
			if(const auto answer = m_answers.find(packet.id); answer != m_answers.end())
				answer->second = static_cast<LRESULT>(packet.wParam);
			m_changed.notify_all();
			return true;
		}
		case RelayPacket::Post:
		case RelayPacket::Send:
		{
			{
				const std::lock_guard guard(messageLock);
				messages.push_back({shared_from_this(), packet});
			}
			SetEvent(MessageArrived());
			{
				const std::lock_guard guard(m_lock);
				m_changed.notify_all();
			}
			if(qApp)
				QMetaObject::invokeMethod(qApp, DispatchMessages, Qt::QueuedConnection);
			return true;
		}
		default:
			return false;
		}
	}

	void Write(const RelayPacket &packet)
	{
		// Целиком: в канал помещается гораздо больше
		while(!m_closed && write(m_output, &packet, sizeof(packet)) < 0 && errno == EINTR)
			;
	}

public:
	WineHost(int input, int output) : m_input(input), m_output(output) {}
	~WineHost() override
	{
		close(m_input);
		close(m_output);
	}

	void Start(HANDLE process)
	{
		std::thread([self = shared_from_this()]
		{
			RelayPacket packet;
			while(self->Read(&packet, sizeof(packet)) && self->Handle(packet))
				;
			self->Close();
		}).detach();
		// Конца канала можно и не дождаться: он достаётся и службам Wine, которые программа запустила
		HANDLE own = nullptr;
		DuplicateHandle(nullptr, process, nullptr, &own, 0, FALSE, 0);
		std::thread([self = shared_from_this(), own]
		{
			WaitForSingleObject(own, INFINITE);
			CloseHandle(own);
			self->Close();
		}).detach();
	}

	void Close()
	{
		m_closed = true;
		const std::lock_guard guard(m_lock);
		m_changed.notify_all();
	}

	void Signal(unsigned id) override
	{
		RelayPacket packet;
		packet.id = id;
		Write(packet);
	}
	bool Closed() const override { return m_closed; }

	LRESULT Send(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		RelayPacket packet;
		packet.type = RelayPacket::Send;
		packet.window = static_cast<uint32_t>(HandleToLong(window));
		packet.message = message;
		packet.wParam = wParam;
		packet.lParam = static_cast<uint64_t>(lParam);
		std::unique_lock guard(m_lock);
		packet.id = ++m_last;
		m_answers[packet.id];
		Write(packet);
		const bool windows = InWindowThread();
		for(;;)
		{
			const auto answer = m_answers[packet.id];
			if(answer || m_closed)
			{
				m_answers.erase(packet.id);
				return answer.value_or(0);
			}
			if(windows)
			{
				guard.unlock();
				const bool any = DispatchMessages();
				guard.lock();
				if(any || m_answers[packet.id])
					continue;
				// Сообщение могло прийти между проверкой и ожиданием
				m_changed.wait_for(guard, std::chrono::milliseconds(20));
			} else
			{
				m_changed.wait(guard);
			}
		}
	}

	static bool DispatchMessages()
	{
		bool any = false;
		for(;;)
		{
			Incoming next;
			{
				const std::lock_guard guard(messageLock);
				if(messages.empty())
					return any;
				next = std::move(messages.front());
				messages.pop_front();
			}
			any = true;
			RelayPacket &packet = next.packet;
			const HWND window = qs::FromNumber(packet.window);
			if(packet.type == RelayPacket::Post)
			{
				QS_PostMessage(window, packet.message, packet.wParam, static_cast<LPARAM>(packet.lParam));
				continue;
			}
			packet.wParam = static_cast<uint64_t>(QS_SendMessage(window, packet.message, packet.wParam, static_cast<LPARAM>(packet.lParam)));
			packet.type = RelayPacket::Reply;
			next.host->Write(packet);
		}
	}
};

std::vector<std::pair<HANDLE, std::shared_ptr<WineHost>>> &Hosts()
{
	static std::vector<std::pair<HANDLE, std::shared_ptr<WineHost>>> hosts;
	return hosts;
}

// Папка окружения Wine, внутри диска C которого лежит файл
fs::path PrefixOf(const fs::path &file)
{
	std::error_code error;
	for(fs::path folder = file.parent_path(); folder.has_relative_path(); folder = folder.parent_path())
	{
		if(folder.filename() == "drive_c" && fs::is_regular_file(folder.parent_path() / "system.reg", error))
			return folder.parent_path();
	}
	return {};
}

QString WineProgram() { return QStandardPaths::findExecutable(QStringLiteral("wine")); }

}  // namespace

bool HasWine() { return !WineProgram().isEmpty(); }

bool IsWindowsBinary(const std::wstring &path)
{
	std::ifstream file(NativePath(path.c_str()), std::ios::binary);
	char start[2]{};
	return file.read(start, 2) && start[0] == 'M' && start[1] == 'Z';
}

std::wstring WinePath(const std::wstring &path)
{
	const fs::path file = fs::absolute(NativePath(path.c_str()));
	const fs::path prefix = PrefixOf(file);
	std::string name = prefix.empty() ? "Z:" + file.native() : "C:/" + file.lexically_relative(prefix / "drive_c").native();
	std::replace(name.begin(), name.end(), '/', '\\');
	return WideText(name.data(), name.size());
}

std::wstring FindWindowsHost(const wchar_t *name)
{
	std::error_code error;
	const std::string file = (fs::read_symlink("/proc/self/exe", error).parent_path() / "windows" / NarrowText(name, wcslen(name))).native();
	return fs::is_regular_file(file, error) ? WideText(file.data(), file.size()) : std::wstring();
}

HANDLE RunInWine(const std::wstring &program, const std::vector<std::wstring> &arguments, const std::wstring &plugin)
{
	const std::string wine = WineProgram().toStdString();
	int toHost[2], fromHost[2];
	if(wine.empty() || program.empty())
		return SetLastError(ERROR_FILE_NOT_FOUND), nullptr;
	if(pipe2(toHost, O_CLOEXEC))
		return nullptr;
	if(pipe2(fromHost, O_CLOEXEC))
		return close(toHost[0]), close(toHost[1]), nullptr;
	std::signal(SIGPIPE, SIG_IGN);  // программа может закончиться и посреди записи
	const auto host = std::make_shared<WineHost>(fromHost[0], toHost[1]);
	static std::atomic<unsigned> count{0};
	std::vector<std::string> variables{OPENFMT_RELAY_VARIABLE "=" + std::to_string(1000000000u + (static_cast<unsigned>(getpid()) % 100000u) * 1000u + count++ % 1000u)};
	if(!std::getenv("WINEDEBUG"))
		variables.push_back("WINEDEBUG=-all");
	if(const fs::path prefix = PrefixOf(fs::absolute(NativePath(plugin.c_str()))); !prefix.empty())
		variables.push_back("WINEPREFIX=" + prefix.native());
	std::vector<std::string> list{wine, NativePath(program.c_str())};
	for(const std::wstring &argument : arguments)
		list.push_back(NarrowText(argument.data(), argument.size()));
	const Started started = StartProcess(list, variables, toHost[0], fromHost[1]);
	close(toHost[0]);
	close(fromHost[1]);
	if(!started.process)
		return nullptr;
	host->Start(started.process);
	{
		const std::lock_guard guard(messageLock);
		std::erase_if(Hosts(), [](const auto &entry) { return entry.second->Closed(); });
		Hosts().emplace_back(started.process, host);
	}
	return started.process;
}

LRESULT SendToWine(HANDLE process, HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
	std::shared_ptr<WineHost> host;
	{
		const std::lock_guard guard(messageLock);
		for(const auto &entry : Hosts())
			if(entry.first == process && !entry.second->Closed())
				host = entry.second;
	}
	return host ? host->Send(window, message, wParam, lParam) : 0;
}

// Пока поток окон ждёт, он отвечает и программам в Wine: иначе ждали бы друг друга
extern "C" DWORD WINAPI MsgWaitForMultipleObjects(DWORD count, const HANDLE *handles, BOOL all, DWORD timeout, DWORD mask)
{
	if(all || !(mask & QS_SENDMESSAGE) || !InWindowThread())
		return WaitForMultipleObjects(count, handles, all, timeout);
	std::vector<HANDLE> list(handles, handles + count);
	list.push_back(MessageArrived());
	const DWORD result = WaitForMultipleObjects(count + 1, list.data(), FALSE, timeout);
	if(result == WAIT_OBJECT_0 + count)
		WineHost::DispatchMessages();
	return result;
}
