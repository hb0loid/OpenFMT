/*
 * instances.cpp
 * -------------
 * Purpose: Talking to another running copy of the tracker: opening files in it, bringing it to the front.
 *          In Windows this is a hidden window (mptrack/IPCWindow.cpp), here a socket in the user's runtime folder.
 * Authors: OpenFMT
 */

#include "stdafx.h"

#include "../../common/version.h"
#include "../../mptrack/IPCWindow.h"
#include "../../mptrack/Mainfrm.h"
#include "../../mptrack/Mptrack.h"
#include "events.h"

#include <atomic>
#include <dirent.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

OPENMPT_NAMESPACE_BEGIN

namespace IPCWindow
{

namespace
{

constexpr Function GetLastUsed = static_cast<Function>(0x100);
constexpr char Prefix[] = "openfmt-";
constexpr size_t LargestRequest = 1 << 20;

struct Header
{
	uint32 function = 0, size = 0;
};

int listener = -1, watch = 0;
std::string ownName;
std::atomic<int64> lastUsed{0};

// Папка, в которую пишет только сам пользователь
std::string Folder()
{
	if(const char *runtime = getenv("XDG_RUNTIME_DIR"); runtime && *runtime == '/')
		return std::string(runtime) + "/";
	const std::string folder = "/tmp/openfmt-" + std::to_string(getuid());
	mkdir(folder.c_str(), 0700);
	struct stat info{};
	if(lstat(folder.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) || info.st_uid != getuid() || (info.st_mode & 077) != 0)
		return {};
	return folder + "/";
}

bool Address(const std::string &name, sockaddr_un &address)
{
	address = {};
	address.sun_family = AF_UNIX;
	if(name.empty() || name.size() >= sizeof(address.sun_path))
		return false;
	memcpy(address.sun_path, name.c_str(), name.size());
	return true;
}

void Patience(int file, int seconds)
{
	const timeval time{seconds, 0};
	setsockopt(file, SOL_SOCKET, SO_RCVTIMEO, &time, sizeof(time));
	setsockopt(file, SOL_SOCKET, SO_SNDTIMEO, &time, sizeof(time));
}

bool Receive(int file, void *data, size_t size)
{
	return size == 0 || recv(file, data, size, MSG_WAITALL) == static_cast<ssize_t>(size);
}

bool Send(int file, const void *data, size_t size)
{
	for(auto *at = static_cast<const char *>(data); size > 0;)
	{
		const ssize_t sent = send(file, at, size, MSG_NOSIGNAL);
		if(sent <= 0)
			return false;
		at += sent;
		size -= sent;
	}
	return true;
}

int64 Handle(Function function, const std::string &text)
{
	CMainFrame *frame = CMainFrame::GetMainFrame();
	switch(function)
	{
	case Function::Open:
		return theApp.OpenDocumentFile(mpt::PathString::FromUTF8(text).AsNative().c_str()) ? 1 : 2;
	case Function::SetWindowForeground:
		if(frame == nullptr)
			return 0;
		if(frame->IsIconic())
			frame->ShowWindow(SW_RESTORE);
		frame->SetForegroundWindow();
		return 1;
	case Function::GetVersion:
		return Version::Current().GetRawVersion();
	case Function::GetArchitecture:
		return -1;
	case Function::HasSameBinaryPath:
		return theApp.GetInstallBinArchPath().ToUTF8() == text;
	case Function::HasSameSettingsPath:
		return theApp.GetConfigPath().ToUTF8() == text;
	case Function::PlayCurrent:
		return frame && frame->PlayMod(frame->GetActiveDoc());
	case GetLastUsed:
		return lastUsed + 1;
	}
	return 0;
}

void Accept()
{
	const int file = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
	if(file < 0)
		return;
	Patience(file, 2);
	Header header;
	std::string text;
	bool good = Receive(file, &header, sizeof(header)) && header.size <= LargestRequest;
	if(good)
	{
		text.resize(header.size);
		good = Receive(file, text.data(), text.size());
	}
	const Function function = static_cast<Function>(header.function);
	// Песня может грузиться долго или о чём-нибудь спросить: вторая копия этого не ждёт
	const bool answerFirst = function == Function::Open || function == Function::PlayCurrent;
	int64 result = 1;
	if(good && !answerFirst)
		result = Handle(function, text);
	if(good)
		Send(file, &result, sizeof(result));
	close(file);
	if(good && answerFirst)
		Handle(function, text);
}

int64 Ask(const std::string &name, Function function, const std::string &text = {})
{
	sockaddr_un address;
	if(!Address(name, address))
		return 0;
	const int file = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if(file < 0)
		return 0;
	Patience(file, 10);
	int64 result = 0;
	if(connect(file, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0)
	{
		const Header header{static_cast<uint32>(function), static_cast<uint32>(text.size())};
		if(!Send(file, &header, sizeof(header)) || !Send(file, text.data(), text.size()) || !Receive(file, &result, sizeof(result)))
			result = 0;
	} else if(errno == ECONNREFUSED)
	{
		unlink(name.c_str());  // осталось от упавшей копии
	}
	close(file);
	return result;
}

// Копия, которой пользовались последней
std::string Find()
{
	const std::string folder = Folder();
	std::vector<std::string> names;
	if(DIR *dir = folder.empty() ? nullptr : opendir(folder.c_str()))
	{
		while(const dirent *entry = readdir(dir))
		{
			if(strncmp(entry->d_name, Prefix, sizeof(Prefix) - 1) == 0)
				names.push_back(folder + entry->d_name);
		}
		closedir(dir);
	}
	std::string best;
	int64 bestTime = 0;
	for(const std::string &name : names)
	{
		if(name == ownName)
			continue;
		if(const int64 time = Ask(name, GetLastUsed); time > bestTime)
		{
			best = name;
			bestTime = time;
		}
	}
	return best;
}

}  // namespace

void Open(HINSTANCE)
{
	const std::string folder = Folder();
	if(folder.empty() || listener >= 0)
		return;
	const std::string name = folder + Prefix + std::to_string(getpid());
	sockaddr_un address;
	const int file = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if(file < 0)
		return;
	unlink(name.c_str());
	if(!Address(name, address) || bind(file, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0 || listen(file, 16) != 0)
	{
		close(file);
		return;
	}
	chmod(name.c_str(), 0600);
	listener = file;
	ownName = name;
	UpdateLastUsed();
	watch = qs::WatchFile(listener, qs::FileRead, [](unsigned) { Accept(); });
}

void Close()
{
	if(listener < 0)
		return;
	qs::StopWatching(watch);
	close(std::exchange(listener, -1));
	unlink(ownName.c_str());
	ownName.clear();
}

void UpdateLastUsed() { lastUsed = ::GetTickCount64() / 100; }

// В Linux эти двое нужны только проверке обновлений Windows-версии
LRESULT SendIPC(HWND, Function, mpt::const_byte_span) { return 0; }
HWND FindIPCWindow(FlagSet<InstanceRequirements>) { return nullptr; }

bool SendToIPC(const std::vector<mpt::PathString> &filenames, bool autoplay)
{
	const std::string name = Find();
	if(name.empty() || Ask(name, Function::SetWindowForeground) == 0)
		return false;
	for(const mpt::PathString &filename : filenames)
	{
		if(Ask(name, Function::Open, filename.ToUTF8()) == 0)
			return false;
	}
	if(autoplay)
		Ask(name, Function::PlayCurrent);
	return true;
}

}  // namespace IPCWindow

OPENMPT_NAMESPACE_END
