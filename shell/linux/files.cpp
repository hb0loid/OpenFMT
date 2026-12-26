/*
 * files.cpp
 * ---------
 * Purpose: Files, folders, libraries, resources inside the program and .ini files the way Windows gives them.
 * Notes  : A path may come with either kind of slash; what goes back to the program has the slashes of Linux.
 * Authors: OpenFMT
 */

#include "system.h"

#include <shlobj.h>

#include <QtCore/QStandardPaths>

#include <climits>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <map>
#include <pwd.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;

std::string NativePath(const wchar_t *path)
{
	std::string native = NarrowText(path, wcslen(path));
	std::replace(native.begin(), native.end(), '\\', '/');
	return native;
}

namespace
{

struct File : Waitable
{
	int fd = -1;
	bool removeOnClose = false;
	std::string path;
	~File() override
	{
		close(fd);
		if(removeOnClose)
			unlink(path.c_str());
	}
	bool Ready() override { return true; }
};

int Fd(HANDLE handle)
{
	const std::lock_guard guard(WaitLock());
	auto *file = dynamic_cast<File *>(FromHandle(handle));
	return file ? file->fd : -1;
}

FILETIME FileTimeOf(const timespec &time)
{
	const ULONGLONG ticks = 116444736000000000ull + static_cast<ULONGLONG>(time.tv_sec) * 10000000 + time.tv_nsec / 100;
	return {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
}

DWORD AttributesOf(const struct stat &info, const std::string &name)
{
	DWORD attributes = S_ISDIR(info.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
	if(!(info.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)))
		attributes |= FILE_ATTRIBUTE_READONLY;
	if(name.size() > 1 && name[0] == '.' && name != "..")
		attributes |= FILE_ATTRIBUTE_HIDDEN;
	return attributes;
}

std::string NameOf(const std::string &path) { return path.substr(path.find_last_of('/') + 1); }

BOOL Give(const std::wstring &text, LPWSTR out, DWORD size, DWORD &result)
{
	result = static_cast<DWORD>(text.size());
	if(text.size() >= size)
	{
		result++;
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return FALSE;
	}
	wcscpy(out, text.c_str());
	return TRUE;
}

std::wstring Wide(const std::string &text) { return WideText(text.data(), text.size()); }

bool Matches(const wchar_t *name, const wchar_t *mask, const wchar_t *end)
{
	for(; mask != end; mask++, name++)
	{
		if(*mask == L'*')
		{
			while(mask != end && *mask == L'*')
				mask++;
			if(mask == end)
				return true;
			for(; *name; name++)
			{
				if(Matches(name, mask, end))
					return true;
			}
			return false;
		}
		if(!*name || (*mask != L'?' && towlower(*name) != towlower(*mask)))
			return false;
	}
	return !*name;
}

}  // namespace

extern "C"
{

/////////////////////////////////////////////////////////////////////////////
// Files

HANDLE WINAPI CreateFileW(LPCWSTR name, DWORD access, DWORD, LPSECURITY_ATTRIBUTES, DWORD disposition, DWORD flags, HANDLE)
{
	const bool write = (access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0;
	const bool read = !write || (access & (GENERIC_READ | GENERIC_ALL | FILE_READ_DATA)) != 0;
	int mode = (write ? (read ? O_RDWR : O_WRONLY) : O_RDONLY) | O_CLOEXEC;
	const std::string path = NativePath(name);
	const bool existed = access && (disposition == CREATE_ALWAYS || disposition == OPEN_ALWAYS) && ::access(path.c_str(), F_OK) == 0;
	switch(disposition)
	{
	case CREATE_NEW: mode |= O_CREAT | O_EXCL; break;
	case CREATE_ALWAYS: mode |= O_CREAT | O_TRUNC; break;
	case OPEN_ALWAYS: mode |= O_CREAT; break;
	case TRUNCATE_EXISTING: mode |= O_TRUNC; break;
	}
	const int fd = open(path.c_str(), mode, 0644);
	if(fd < 0)
	{
		const int number = errno;
		// Нет самой папки — это другая ошибка
		SetLastError((number == ENOENT && path.find('/') != std::string::npos && ::access(path.substr(0, path.find_last_of('/') + 1).c_str(), F_OK) != 0) ? ERROR_PATH_NOT_FOUND
			: (number == EEXIST) ? ERROR_FILE_EXISTS : ErrorOf(number));
		return INVALID_HANDLE_VALUE;
	}
	auto *file = new File;
	file->fd = fd;
	file->path = path;
	file->removeOnClose = (flags & FILE_FLAG_DELETE_ON_CLOSE) != 0;
	SetLastError(existed ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
	return MakeHandle(file);
}

BOOL WINAPI ReadFile(HANDLE handle, LPVOID data, DWORD size, LPDWORD done, LPOVERLAPPED)
{
	const int fd = Fd(handle);
	DWORD total = 0;
	while(total < size)
	{
		const ssize_t count = read(fd, static_cast<char *>(data) + total, size - total);
		if(count < 0 && errno == EINTR)
			continue;
		if(count < 0)
			return Failed(errno);
		if(!count)
			break;
		total += static_cast<DWORD>(count);
	}
	if(done)
		*done = total;
	return TRUE;
}

BOOL WINAPI WriteFile(HANDLE handle, LPCVOID data, DWORD size, LPDWORD done, LPOVERLAPPED)
{
	const int fd = Fd(handle);
	DWORD total = 0;
	while(total < size)
	{
		const ssize_t count = write(fd, static_cast<const char *>(data) + total, size - total);
		if(count < 0 && errno == EINTR)
			continue;
		if(count < 0)
			return Failed(errno);
		total += static_cast<DWORD>(count);
	}
	if(done)
		*done = total;
	return TRUE;
}

BOOL WINAPI SetFilePointerEx(HANDLE handle, LARGE_INTEGER distance, LARGE_INTEGER *place, DWORD from)
{
	const off_t at = lseek(Fd(handle), distance.QuadPart, from == FILE_BEGIN ? SEEK_SET : from == FILE_CURRENT ? SEEK_CUR : SEEK_END);
	if(at < 0)
		return Failed(errno);
	if(place)
		place->QuadPart = at;
	return TRUE;
}

BOOL WINAPI SetEndOfFile(HANDLE handle)
{
	const int fd = Fd(handle);
	return ftruncate(fd, lseek(fd, 0, SEEK_CUR)) == 0 ? TRUE : Failed(errno);
}

BOOL WINAPI FlushFileBuffers(HANDLE handle) { return fsync(Fd(handle)) == 0 ? TRUE : Failed(errno); }

BOOL WINAPI GetFileSizeEx(HANDLE handle, PLARGE_INTEGER size)
{
	struct stat info{};
	if(fstat(Fd(handle), &info) != 0)
		return Failed(errno);
	size->QuadPart = info.st_size;
	return TRUE;
}

DWORD WINAPI GetFileAttributesW(LPCWSTR name)
{
	const std::string path = NativePath(name);
	struct stat info{};
	if(stat(path.c_str(), &info) != 0)
		return Failed(errno), INVALID_FILE_ATTRIBUTES;
	return AttributesOf(info, NameOf(path));
}

BOOL WINAPI GetFileAttributesExW(LPCWSTR name, GET_FILEEX_INFO_LEVELS, LPVOID out)
{
	const std::string path = NativePath(name);
	struct stat info{};
	if(stat(path.c_str(), &info) != 0)
		return Failed(errno);
	auto &data = *static_cast<WIN32_FILE_ATTRIBUTE_DATA *>(out);
	data.dwFileAttributes = AttributesOf(info, NameOf(path));
	data.ftCreationTime = FileTimeOf(info.st_ctim);
	data.ftLastAccessTime = FileTimeOf(info.st_atim);
	data.ftLastWriteTime = FileTimeOf(info.st_mtim);
	data.nFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(info.st_size) >> 32);
	data.nFileSizeLow = static_cast<DWORD>(info.st_size);
	return TRUE;
}

BOOL WINAPI SetFileAttributesW(LPCWSTR name, DWORD attributes)
{
	const std::string path = NativePath(name);
	struct stat info{};
	if(stat(path.c_str(), &info) != 0)
		return Failed(errno);
	const mode_t mode = (attributes & FILE_ATTRIBUTE_READONLY) ? (info.st_mode & ~0222) : (info.st_mode | S_IWUSR);
	return chmod(path.c_str(), mode & 07777) == 0 ? TRUE : Failed(errno);
}

BOOL WINAPI DeleteFileW(LPCWSTR name) { return unlink(NativePath(name).c_str()) == 0 ? TRUE : Failed(errno); }
BOOL WINAPI CreateDirectoryW(LPCWSTR name, LPSECURITY_ATTRIBUTES) { return mkdir(NativePath(name).c_str(), 0755) == 0 ? TRUE : Failed(errno); }
BOOL WINAPI RemoveDirectoryW(LPCWSTR name) { return rmdir(NativePath(name).c_str()) == 0 ? TRUE : Failed(errno); }

BOOL WINAPI CopyFileW(LPCWSTR from, LPCWSTR to, BOOL onlyNew)
{
	std::error_code error;
	fs::copy_file(NativePath(from), NativePath(to), onlyNew ? fs::copy_options::none : fs::copy_options::overwrite_existing, error);
	return error ? Failed(error.value()) : TRUE;
}

BOOL WINAPI MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags)
{
	const std::string source = NativePath(from), target = NativePath(to);
	if(!(flags & MOVEFILE_REPLACE_EXISTING) && source != target && access(target.c_str(), F_OK) == 0)
	{
		SetLastError(ERROR_ALREADY_EXISTS);
		return FALSE;
	}
	if(rename(source.c_str(), target.c_str()) == 0)
		return TRUE;
	if(errno != EXDEV)
		return Failed(errno);
	// Другой диск: копия, затем удаление
	std::error_code error;
	fs::copy(source, target, fs::copy_options::recursive | fs::copy_options::overwrite_existing, error);
	if(error)
		return Failed(error.value());
	fs::remove_all(source, error);
	return TRUE;
}

BOOL WINAPI MoveFileW(LPCWSTR from, LPCWSTR to) { return MoveFileExW(from, to, 0); }

/////////////////////////////////////////////////////////////////////////////
// Looking through a folder

namespace
{

struct Search : Waitable
{
	std::string folder;
	std::vector<std::string> names;
	size_t next = 0;
	bool Ready() override { return true; }
};

bool NextFound(Search &search, WIN32_FIND_DATAW &data)
{
	while(search.next < search.names.size())
	{
		const std::string &name = search.names[search.next++];
		struct stat info{};
		if(stat((search.folder + name).c_str(), &info) != 0)
			continue;
		data = {};
		data.dwFileAttributes = AttributesOf(info, name);
		data.ftCreationTime = FileTimeOf(info.st_ctim);
		data.ftLastAccessTime = FileTimeOf(info.st_atim);
		data.ftLastWriteTime = FileTimeOf(info.st_mtim);
		data.nFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(info.st_size) >> 32);
		data.nFileSizeLow = static_cast<DWORD>(info.st_size);
		lstrcpynW(data.cFileName, Wide(name).c_str(), MAX_PATH);
		return true;
	}
	SetLastError(ERROR_NO_MORE_FILES);
	return false;
}

}  // namespace

HANDLE WINAPI FindFirstFileW(LPCWSTR mask, LPWIN32_FIND_DATAW data)
{
	const std::string path = NativePath(mask);
	const size_t slash = path.find_last_of('/');
	auto search = std::make_unique<Search>();
	search->folder = slash == std::string::npos ? "./" : path.substr(0, slash + 1);
	const std::wstring wanted = Wide(path.substr(slash == std::string::npos ? 0 : slash + 1));
	const bool all = wanted == L"*.*" || wanted == L"*";
	DIR *folder = opendir(search->folder.c_str());
	if(!folder)
	{
		SetLastError(errno == ENOENT ? ERROR_PATH_NOT_FOUND : ErrorOf(errno));
		return INVALID_HANDLE_VALUE;
	}
	while(const dirent *entry = readdir(folder))
	{
		if(all || Matches(Wide(entry->d_name).c_str(), wanted.c_str(), wanted.c_str() + wanted.size()))
			search->names.push_back(entry->d_name);
	}
	closedir(folder);
	// Точное имя важнее такого же с другими буквами
	std::sort(search->names.begin(), search->names.end(), [exact = NarrowText(wanted.data(), wanted.size())](const std::string &a, const std::string &b)
	{
		return (a == exact) != (b == exact) ? a == exact : a < b;
	});
	if(!NextFound(*search, *data))
	{
		SetLastError(ERROR_FILE_NOT_FOUND);
		return INVALID_HANDLE_VALUE;
	}
	return MakeHandle(search.release());
}

BOOL WINAPI FindNextFileW(HANDLE handle, LPWIN32_FIND_DATAW data)
{
	Search *search = nullptr;
	{
		const std::lock_guard guard(WaitLock());
		search = dynamic_cast<Search *>(FromHandle(handle));
	}
	return search ? NextFound(*search, *data) : Failed(EBADF);
}

BOOL WINAPI FindClose(HANDLE handle) { return CloseHandle(handle); }

/////////////////////////////////////////////////////////////////////////////
// Changes in a folder

namespace
{

struct Watch : Waitable
{
	int fd = -1, watch = -1;
	bool changed = false;
	~Watch() override { inotify_rm_watch(fd, watch); }
	bool Ready() override { return changed; }
};

std::vector<Watch *> watches;

int WatchFd()
{
	static const int fd = []
	{
		const int made = inotify_init1(IN_CLOEXEC);
		if(made < 0)
			return made;
		std::thread([made]
		{
			alignas(inotify_event) char buffer[16384];
			for(;;)
			{
				const ssize_t size = read(made, buffer, sizeof(buffer));
				if(size < 0 && errno == EINTR)
					continue;
				if(size <= 0)
					return;
				const std::lock_guard guard(WaitLock());
				for(ssize_t at = 0; at < size;)
				{
					const auto *event = reinterpret_cast<const inotify_event *>(buffer + at);
					for(Watch *watch : watches)
						watch->changed |= watch->watch == event->wd;
					at += sizeof(inotify_event) + event->len;
				}
				WaitChanged().notify_all();
			}
		}).detach();
		return made;
	}();
	return fd;
}

}  // namespace

HANDLE WINAPI FindFirstChangeNotificationW(LPCWSTR folder, BOOL, DWORD)
{
	const int fd = WatchFd();
	const int id = fd < 0 ? -1 : inotify_add_watch(fd, NativePath(folder).c_str(), IN_CREATE | IN_DELETE | IN_MOVE | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF | IN_MASK_CREATE);
	if(id < 0)
	{
		Failed(errno);
		return INVALID_HANDLE_VALUE;
	}
	auto *watch = new Watch;
	watch->fd = fd;
	watch->watch = id;
	const HANDLE handle = MakeHandle(watch);
	const std::lock_guard guard(WaitLock());
	watches.push_back(watch);
	return handle;
}

BOOL WINAPI FindNextChangeNotification(HANDLE handle)
{
	const std::lock_guard guard(WaitLock());
	auto *watch = dynamic_cast<Watch *>(FromHandle(handle));
	if(!watch)
		return Failed(EBADF);
	watch->changed = false;
	return TRUE;
}

BOOL WINAPI FindCloseChangeNotification(HANDLE handle)
{
	{
		const std::lock_guard guard(WaitLock());
		std::erase(watches, dynamic_cast<Watch *>(FromHandle(handle)));
	}
	return CloseHandle(handle);
}

/////////////////////////////////////////////////////////////////////////////
// Paths

DWORD WINAPI GetFullPathNameW(LPCWSTR name, DWORD size, LPWSTR out, LPWSTR *file)
{
	std::error_code error;
	const std::string source = NativePath(name);
	std::string path = fs::absolute(source, error).lexically_normal().native();
	const std::wstring wide = Wide(path);
	DWORD result = 0;
	if(Give(wide, out, size, result) && file)
	{
		wchar_t *slash = wcsrchr(out, L'/');
		*file = slash && slash[1] ? slash + 1 : nullptr;
	}
	return result;
}

DWORD WINAPI GetCurrentDirectoryW(DWORD size, LPWSTR out)
{
	std::error_code error;
	DWORD result = 0;
	Give(Wide(fs::current_path(error).native()), out, size, result);
	return result;
}

BOOL WINAPI SetCurrentDirectoryW(LPCWSTR name) { return chdir(NativePath(name).c_str()) == 0 ? TRUE : Failed(errno); }

DWORD WINAPI GetTempPathW(DWORD size, LPWSTR out)
{
	std::error_code error;
	std::string path = fs::temp_directory_path(error).native();
	if(path.empty())
		path = "/tmp";
	if(path.back() != '/')
		path += '/';
	DWORD result = 0;
	Give(Wide(path), out, size, result);
	return result;
}

DWORD WINAPI GetLogicalDrives(void) { return 0; }
UINT WINAPI GetDriveTypeW(LPCWSTR) { return DRIVE_FIXED; }

LPWSTR WINAPI PathFindFileNameW(LPCWSTR path)
{
	const wchar_t *name = path;
	for(const wchar_t *p = path; *p; p++)
	{
		if((*p == L'/' || *p == L'\\') && p[1])
			name = p + 1;
	}
	return const_cast<LPWSTR>(name);
}

LPWSTR WINAPI PathFindExtensionW(LPCWSTR path)
{
	const wchar_t *name = PathFindFileNameW(path), *dot = wcsrchr(name, L'.');
	return const_cast<LPWSTR>(dot ? dot : name + wcslen(name));
}

// Длинный путь короче size знаков: начало, многоточие, имя
BOOL WINAPI PathCompactPathExW(LPWSTR out, LPCWSTR path, UINT size, DWORD)
{
	if(size == 0)
		return FALSE;
	std::wstring text = path;
	const size_t room = size - 1;
	if(text.size() > room)
	{
		const std::wstring dots = L"...";
		const size_t split = PathFindFileNameW(path) - path;
		const std::wstring name = split > 0 ? text.substr(split - 1) : text;
		if(name.size() + dots.size() <= room)
			text = text.substr(0, room - dots.size() - name.size()) + dots + name;
		else if(room > 2 * dots.size())
			text = dots + name.substr(0, room - 2 * dots.size()) + dots;
		else
			text = dots.substr(0, room);
	}
	wmemcpy(out, text.c_str(), text.size() + 1);
	return TRUE;
}

BOOL WINAPI PathIsRelativeW(LPCWSTR path) { return path[0] != L'/' && path[0] != L'\\'; }

BOOL WINAPI PathMatchSpecW(LPCWSTR path, LPCWSTR masks)
{
	const wchar_t *name = PathFindFileNameW(path);
	for(const wchar_t *mask = masks; *mask;)
	{
		while(*mask == L' ' || *mask == L';')
			mask++;
		const wchar_t *end = mask + wcscspn(mask, L";");
		if(end - mask == 3 && !wcsncmp(mask, L"*.*", 3))
			return TRUE;
		if(end != mask && Matches(name, mask, end))
			return TRUE;
		mask = end;
	}
	return FALSE;
}

short WINAPI GetFileTitleW(LPCWSTR path, LPWSTR out, WORD size)
{
	DWORD result = 0;
	return Give(PathFindFileNameW(path), out, size, result) ? 0 : static_cast<short>(result);
}

HRESULT WINAPI SHGetFolderPathW(HWND, int folder, HANDLE, DWORD, LPWSTR out)
{
	QStandardPaths::StandardLocation where = QStandardPaths::HomeLocation;
	switch(folder & 0xFF)
	{
	case CSIDL_APPDATA:
	case CSIDL_COMMON_APPDATA: where = QStandardPaths::GenericConfigLocation; break;
	case CSIDL_LOCAL_APPDATA: where = QStandardPaths::GenericDataLocation; break;
	case CSIDL_MYMUSIC: where = QStandardPaths::MusicLocation; break;
	case CSIDL_PERSONAL: where = QStandardPaths::DocumentsLocation; break;
	case CSIDL_DESKTOPDIRECTORY: where = QStandardPaths::DesktopLocation; break;
	case CSIDL_FONTS: where = QStandardPaths::FontsLocation; break;
	case CSIDL_WINDOWS:
	case CSIDL_SYSTEM:
	case CSIDL_PROGRAM_FILES:
	case CSIDL_PROGRAM_FILES_COMMON: return E_FAIL;
	}
	const std::wstring path = QStandardPaths::writableLocation(where).toStdWString();
	if(path.empty() || path.size() >= MAX_PATH)
		return E_FAIL;
	if(folder & CSIDL_FLAG_CREATE)
	{
		std::error_code error;
		fs::create_directories(path, error);
	}
	wcscpy(out, path.c_str());
	return S_OK;
}

BOOL WINAPI SHGetSpecialFolderPathW(HWND wnd, LPWSTR out, int folder, BOOL create) { return SHGetFolderPathW(wnd, folder | (create ? CSIDL_FLAG_CREATE : 0), nullptr, 0, out) == S_OK; }

int WINAPI SHCreateDirectoryExW(HWND, LPCWSTR name, LPSECURITY_ATTRIBUTES)
{
	std::error_code error;
	fs::create_directories(NativePath(name), error);
	return static_cast<int>(error ? ErrorOf(error.value()) : ERROR_SUCCESS);
}

/////////////////////////////////////////////////////////////////////////////
// Libraries

namespace
{
char ownModule;
}

HMODULE WINAPI GetModuleHandleW(LPCWSTR name)
{
	if(!name)
		return reinterpret_cast<HMODULE>(&ownModule);
	SetLastError(ERROR_MOD_NOT_FOUND);
	return nullptr;
}

DWORD WINAPI GetModuleFileNameW(HMODULE module, LPWSTR out, DWORD size)
{
	std::string path;
	if(!module || module == reinterpret_cast<HMODULE>(&ownModule))
	{
		std::error_code error;
		path = fs::read_symlink("/proc/self/exe", error).native();
	} else
	{
		char *origin = nullptr;
		struct link_map *map = nullptr;
		if(dlinfo(module, RTLD_DI_LINKMAP, &map) == 0 && map)
			origin = *reinterpret_cast<char **>(reinterpret_cast<char *>(map) + sizeof(void *));
		path = origin ? origin : "";
	}
	DWORD result = 0;
	if(!Give(Wide(path), out, size, result))
	{
		wmemcpy(out, Wide(path).c_str(), size ? size - 1 : 0);
		if(size)
			out[size - 1] = 0;
		return size;
	}
	return result;
}

HMODULE WINAPI LoadLibraryExW(LPCWSTR name, HANDLE, DWORD)
{
	// Плагины оставляют после себя потоки и обработчики, поэтому библиотеки остаются в памяти
	void *library = dlopen(NativePath(name).c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
	if(!library)
		SetLastError(ERROR_MOD_NOT_FOUND);
	return static_cast<HMODULE>(library);
}

HMODULE WINAPI LoadLibraryW(LPCWSTR name) { return LoadLibraryExW(name, nullptr, 0); }
BOOL WINAPI FreeLibrary(HMODULE library) { return dlclose(library) == 0; }

FARPROC WINAPI GetProcAddress(HMODULE library, LPCSTR name)
{
	if(!library || library == reinterpret_cast<HMODULE>(&ownModule) || IS_INTRESOURCE(name))
		return nullptr;
	return reinterpret_cast<FARPROC>(dlsym(library, name));
}

/////////////////////////////////////////////////////////////////////////////
// Resources: the same .res file that goes into the program for Windows (see build.py)

extern const char OpenFMTResources[], OpenFMTResourcesEnd[];

namespace
{

struct ResourceId
{
	std::wstring name;
	WORD id = 0;

	ResourceId() = default;
	ResourceId(LPCWSTR from)
	{
		if(IS_INTRESOURCE(from))
			id = static_cast<WORD>(reinterpret_cast<ULONG_PTR>(from));
		else if(from[0] == L'#')
			id = static_cast<WORD>(wcstoul(from + 1, nullptr, 10));
		else
			name = from;
		for(wchar_t &c : name)
			c = static_cast<wchar_t>(towupper(c));
	}
	explicit ResourceId(const char *&at)
	{
		const auto *text = reinterpret_cast<const char16_t *>(at);
		if(*text == 0xFFFF)
		{
			id = text[1];
			at += 4;
			return;
		}
		for(; *text; text++)
			name += static_cast<wchar_t>(towupper(*text));
		at = reinterpret_cast<const char *>(text + 1);
	}
	bool operator==(const ResourceId &) const = default;
};

struct Resource
{
	ResourceId type, name;
	WORD language = 0;
	const char *data = nullptr;
	DWORD size = 0;
};

const std::vector<Resource> &Resources()
{
	static const std::vector<Resource> list = []
	{
		std::vector<Resource> made;
		for(const char *at = OpenFMTResources; at + 32 <= OpenFMTResourcesEnd;)
		{
			const DWORD size = reinterpret_cast<const DWORD *>(at)[0], header = reinterpret_cast<const DWORD *>(at)[1];
			const char *p = at + 8;
			Resource resource;
			resource.type = ResourceId(p);
			resource.name = ResourceId(p);
			p += (at - p) & 3;
			resource.language = reinterpret_cast<const WORD *>(p)[3];
			resource.data = at + header;
			resource.size = size;
			if(size)
				made.push_back(std::move(resource));
			at += (header + size + 3) & ~3u;
		}
		return made;
	}();
	return list;
}

}  // namespace

HRSRC WINAPI FindResourceExW(HMODULE, LPCWSTR type, LPCWSTR name, WORD language)
{
	const ResourceId wantedType(type), wantedName(name);
	const Resource *found = nullptr;
	for(const Resource &resource : Resources())
	{
		if(!(resource.type == wantedType) || !(resource.name == wantedName))
			continue;
		if(!found || resource.language == language)
			found = &resource;
	}
	if(!found)
		SetLastError(ERROR_RESOURCE_NAME_NOT_FOUND);
	return reinterpret_cast<HRSRC>(const_cast<Resource *>(found));
}

HRSRC WINAPI FindResourceW(HMODULE module, LPCWSTR name, LPCWSTR type) { return FindResourceExW(module, type, name, 0); }
HGLOBAL WINAPI LoadResource(HMODULE, HRSRC resource) { return resource ? const_cast<char *>(reinterpret_cast<const Resource *>(resource)->data) : nullptr; }
LPVOID WINAPI LockResource(HGLOBAL data) { return data; }
DWORD WINAPI SizeofResource(HMODULE, HRSRC resource) { return resource ? reinterpret_cast<const Resource *>(resource)->size : 0; }
BOOL WINAPI FreeResource(HGLOBAL) { return FALSE; }

/////////////////////////////////////////////////////////////////////////////
// .ini files

namespace
{

struct IniLine
{
	std::wstring name, value;
	std::wstring raw;     // не «имя=значение»: пустая строка или примечание
	bool pair = false;
};

struct IniSection
{
	std::wstring name;
	std::vector<IniLine> lines;
};

struct IniFile
{
	std::vector<IniSection> sections;  // первая — всё, что до первого заголовка
	timespec changed{};
	off_t size = -1;
};

std::mutex iniLock;
std::map<std::string, IniFile> iniFiles;

std::wstring Trim(const std::wstring &text)
{
	const size_t from = text.find_first_not_of(L" \t"), to = text.find_last_not_of(L" \t");
	return from == std::wstring::npos ? std::wstring() : text.substr(from, to - from + 1);
}

std::wstring DecodeIni(const std::string &raw)
{
	if(raw.size() >= 2 && raw[0] == '\xFF' && raw[1] == '\xFE')
	{
		std::wstring text;
		for(size_t i = 2; i + 1 < raw.size(); i += 2)
			text += static_cast<wchar_t>(static_cast<unsigned char>(raw[i]) | (static_cast<unsigned char>(raw[i + 1]) << 8));
		return WideText(NarrowText(text.data(), text.size()).data(), NarrowText(text.data(), text.size()).size());
	}
	const size_t skip = raw.starts_with("\xEF\xBB\xBF") ? 3 : 0;
	return WideText(raw.data() + skip, raw.size() - skip);
}

// Разобранный файл держим, пока он не изменился
IniFile &Ini(const std::string &path)
{
	IniFile &file = iniFiles[path];
	struct stat info{};
	const bool exists = stat(path.c_str(), &info) == 0;
	if(exists ? (file.size == info.st_size && file.changed.tv_sec == info.st_mtim.tv_sec && file.changed.tv_nsec == info.st_mtim.tv_nsec) : (file.size == -1 && !file.sections.empty()))
		return file;
	file.sections.assign(1, {});
	file.size = exists ? info.st_size : -1;
	file.changed = info.st_mtim;
	std::string raw;
	if(const int fd = exists ? open(path.c_str(), O_RDONLY | O_CLOEXEC) : -1; fd >= 0)
	{
		raw.resize(static_cast<size_t>(info.st_size));
		size_t done = 0;
		for(ssize_t count; done < raw.size() && (count = read(fd, raw.data() + done, raw.size() - done)) > 0;)
			done += static_cast<size_t>(count);
		raw.resize(done);
		close(fd);
	}
	const std::wstring text = DecodeIni(raw);
	for(size_t at = 0; at < text.size();)
	{
		const size_t end = std::min(text.find(L'\n', at), text.size());
		std::wstring line = text.substr(at, end - at);
		at = end + 1;
		if(!line.empty() && line.back() == L'\r')
			line.pop_back();
		const std::wstring clean = Trim(line);
		if(clean.size() > 1 && clean[0] == L'[' && clean.find(L']') != std::wstring::npos)
		{
			file.sections.push_back({Trim(clean.substr(1, clean.find(L']') - 1)), {}});
			continue;
		}
		const size_t equal = clean.find(L'=');
		if(clean.empty() || clean[0] == L';' || equal == std::wstring::npos)
			file.sections.back().lines.push_back({{}, {}, line, false});
		else
			file.sections.back().lines.push_back({Trim(clean.substr(0, equal)), Trim(clean.substr(equal + 1)), {}, true});
	}
	return file;
}

BOOL SaveIni(const std::string &path, IniFile &file)
{
	std::wstring text;
	for(size_t i = 0; i < file.sections.size(); i++)
	{
		if(i)
			text += L"[" + file.sections[i].name + L"]\n";
		for(const IniLine &line : file.sections[i].lines)
			text += (line.pair ? line.name + L"=" + line.value : line.raw) + L"\n";
	}
	const std::string raw = NarrowText(text.data(), text.size());
	const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if(fd < 0)
		return Failed(errno);
	size_t done = 0;
	for(ssize_t count; done < raw.size() && (count = write(fd, raw.data() + done, raw.size() - done)) > 0;)
		done += static_cast<size_t>(count);
	const bool good = done == raw.size() && ftruncate(fd, static_cast<off_t>(raw.size())) == 0;
	const int number = errno;
	struct stat info{};
	fstat(fd, &info);
	close(fd);
	file.size = good ? info.st_size : -2;
	file.changed = info.st_mtim;
	return good ? TRUE : Failed(number);
}

IniSection *Section(IniFile &file, LPCWSTR name)
{
	for(size_t i = 1; i < file.sections.size(); i++)
	{
		if(!wcscasecmp(file.sections[i].name.c_str(), name))
			return &file.sections[i];
	}
	return nullptr;
}

IniLine *Value(IniFile &file, LPCWSTR section, LPCWSTR name)
{
	if(IniSection *found = Section(file, section))
	{
		for(IniLine &line : found->lines)
		{
			if(line.pair && !wcscasecmp(line.name.c_str(), name))
				return &line;
		}
	}
	return nullptr;
}

// Список строк через ноль; не поместилось — обрезается, как в Windows
DWORD GiveList(const std::vector<std::wstring> &list, LPWSTR out, DWORD size)
{
	std::wstring all;
	for(const std::wstring &entry : list)
		all += entry + L'\0';
	if(size < 2)
		return 0;
	if(all.size() + 1 <= size)
	{
		wmemcpy(out, all.c_str(), all.size() + 1);
		return static_cast<DWORD>(all.size());
	}
	wmemcpy(out, all.data(), size - 2);
	out[size - 2] = out[size - 1] = 0;
	return size - 2;
}

}  // namespace

INT WINAPI GetPrivateProfileStringW(LPCWSTR section, LPCWSTR name, LPCWSTR other, LPWSTR out, DWORD size, LPCWSTR path)
{
	const std::lock_guard guard(iniLock);
	IniFile &file = Ini(NativePath(path));
	if(!section || !name)
	{
		std::vector<std::wstring> list;
		if(!section)
		{
			for(size_t i = 1; i < file.sections.size(); i++)
				list.push_back(file.sections[i].name);
		} else if(const IniSection *found = Section(file, section))
		{
			for(const IniLine &line : found->lines)
			{
				if(line.pair)
					list.push_back(line.name);
			}
		}
		return GiveList(list, out, size);
	}
	const IniLine *found = Value(file, section, name);
	std::wstring text = found ? found->value : other ? other : L"";
	if(found && text.size() >= 2 && (text[0] == L'"' || text[0] == L'\'') && text.back() == text[0])
		text = text.substr(1, text.size() - 2);
	if(!size)
		return 0;
	lstrcpynW(out, text.c_str(), static_cast<int>(size));
	return static_cast<DWORD>(std::min<size_t>(text.size(), size - 1));
}

UINT WINAPI GetPrivateProfileIntW(LPCWSTR section, LPCWSTR name, INT other, LPCWSTR path)
{
	const std::lock_guard guard(iniLock);
	const IniLine *found = Value(Ini(NativePath(path)), section, name);
	return found && !found->value.empty() ? static_cast<UINT>(wcstoll(found->value.c_str(), nullptr, 10)) : static_cast<UINT>(other);
}

DWORD WINAPI GetPrivateProfileSectionNamesW(LPWSTR out, DWORD size, LPCWSTR path) { return GetPrivateProfileStringW(nullptr, nullptr, nullptr, out, size, path); }

INT WINAPI GetPrivateProfileSectionW(LPCWSTR section, LPWSTR out, DWORD size, LPCWSTR path)
{
	const std::lock_guard guard(iniLock);
	std::vector<std::wstring> list;
	if(const IniSection *found = Section(Ini(NativePath(path)), section))
	{
		for(const IniLine &line : found->lines)
		{
			if(line.pair)
				list.push_back(line.name + L"=" + line.value);
		}
	}
	return GiveList(list, out, size);
}

BOOL WINAPI WritePrivateProfileStringW(LPCWSTR section, LPCWSTR name, LPCWSTR value, LPCWSTR path)
{
	const std::lock_guard guard(iniLock);
	const std::string native = NativePath(path);
	IniFile &file = Ini(native);
	if(!section)
		return TRUE;
	IniSection *found = Section(file, section);
	if(!name)
	{
		if(!found)
			return TRUE;
		file.sections.erase(file.sections.begin() + (found - file.sections.data()));
		return SaveIni(native, file);
	}
	IniLine *line = Value(file, section, name);
	if(!value)
	{
		if(!line)
			return TRUE;
		found->lines.erase(found->lines.begin() + (line - found->lines.data()));
		return SaveIni(native, file);
	}
	if(line)
	{
		if(line->value == value)
			return TRUE;
		line->value = value;
		return SaveIni(native, file);
	}
	if(!found)
	{
		file.sections.push_back({section, {}});
		found = &file.sections.back();
	}
	// Перед пустыми строками в конце раздела
	auto place = found->lines.end();
	while(place != found->lines.begin() && !(place - 1)->pair && Trim((place - 1)->raw).empty())
		--place;
	found->lines.insert(place, IniLine{name, value, {}, true});
	return SaveIni(native, file);
}

BOOL WINAPI WritePrivateProfileSectionW(LPCWSTR section, LPCWSTR data, LPCWSTR path)
{
	const std::lock_guard guard(iniLock);
	const std::string native = NativePath(path);
	IniFile &file = Ini(native);
	IniSection *found = Section(file, section);
	if(!found)
	{
		file.sections.push_back({section, {}});
		found = &file.sections.back();
	}
	found->lines.clear();
	for(const wchar_t *p = data; p && *p; p += wcslen(p) + 1)
	{
		const std::wstring line = p;
		const size_t equal = line.find(L'=');
		if(equal == std::wstring::npos)
			found->lines.push_back({{}, {}, line, false});
		else
			found->lines.push_back({Trim(line.substr(0, equal)), Trim(line.substr(equal + 1)), {}, true});
	}
	return SaveIni(native, file);
}

// Байты шестнадцатеричными цифрами, последний — их сумма
BOOL WINAPI GetPrivateProfileStructW(LPCWSTR section, LPCWSTR name, LPVOID out, UINT size, LPCWSTR path)
{
	std::vector<wchar_t> text(size * 2 + 4);
	if(GetPrivateProfileStringW(section, name, L"", text.data(), static_cast<DWORD>(text.size()), path) != size * 2 + 2)
		return FALSE;
	std::vector<BYTE> bytes(size + 1);
	BYTE sum = 0;
	for(size_t i = 0; i < bytes.size(); i++)
	{
		const wchar_t pair[3] = {text[i * 2], text[i * 2 + 1], 0};
		bytes[i] = static_cast<BYTE>(wcstoul(pair, nullptr, 16));
		if(i < size)
			sum = static_cast<BYTE>(sum + bytes[i]);
	}
	if(sum != bytes.back())
		return FALSE;
	memcpy(out, bytes.data(), size);
	return TRUE;
}

BOOL WINAPI WritePrivateProfileStructW(LPCWSTR section, LPCWSTR name, LPVOID data, UINT size, LPCWSTR path)
{
	std::wstring text;
	BYTE sum = 0;
	for(UINT i = 0; i <= size; i++)
	{
		const BYTE byte = i < size ? static_cast<const BYTE *>(data)[i] : sum;
		sum = static_cast<BYTE>(sum + (i < size ? byte : 0));
		text += L"0123456789ABCDEF"[byte >> 4];
		text += L"0123456789ABCDEF"[byte & 15];
	}
	return WritePrivateProfileStringW(section, name, text.c_str(), path);
}

}  // extern "C"
