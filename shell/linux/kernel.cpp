/*
 * kernel.cpp
 * ----------
 * Purpose: Errors, memory, threads, waiting, time and processes the way Windows does them.
 * Authors: OpenFMT
 */

#include "relay.h"

#include <avrt.h>

#include <atomic>
#include <climits>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <functional>
#include <csignal>
#include <linux/futex.h>
#include <map>
#include <memory>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char **environ;

/////////////////////////////////////////////////////////////////////////////
// Errors

namespace
{

thread_local DWORD lastError = 0;

const struct
{
	int number;
	DWORD error;
} errorTable[] = {{0, ERROR_SUCCESS}, {ENOENT, ERROR_FILE_NOT_FOUND}, {ENOTDIR, ERROR_PATH_NOT_FOUND}, {EACCES, ERROR_ACCESS_DENIED}, {EPERM, ERROR_ACCESS_DENIED},
	{EEXIST, ERROR_ALREADY_EXISTS}, {EEXIST, ERROR_FILE_EXISTS}, {ENOMEM, ERROR_NOT_ENOUGH_MEMORY}, {EINVAL, ERROR_INVALID_PARAMETER}, {EBADF, ERROR_INVALID_HANDLE},
	{ENOSPC, ERROR_DISK_FULL}, {EROFS, ERROR_WRITE_PROTECT}, {ENOTEMPTY, ERROR_DIR_NOT_EMPTY}, {EXDEV, ERROR_NOT_SAME_DEVICE}, {EWOULDBLOCK, ERROR_LOCK_VIOLATION},
	{EBUSY, ERROR_BUSY}, {EMFILE, ERROR_TOO_MANY_OPEN_FILES}, {ENAMETOOLONG, ERROR_FILENAME_EXCED_RANGE}, {ENOSYS, ERROR_CALL_NOT_IMPLEMENTED}, {EISDIR, ERROR_ACCESS_DENIED}};

}  // namespace

int ErrnoOf(DWORD error)
{
	for(const auto &entry : errorTable)
	{
		if(entry.error == error)
			return entry.number;
	}
	return EIO;
}

DWORD ErrorOf(int number)
{
	for(const auto &entry : errorTable)
	{
		if(entry.number == number)
			return entry.error;
	}
	return ERROR_GEN_FAILURE;
}

BOOL Failed(int number)
{
	lastError = ErrorOf(number);
	return FALSE;
}

/////////////////////////////////////////////////////////////////////////////
// Waiting

std::mutex &WaitLock()
{
	static auto &lock = *new std::mutex;
	return lock;
}

std::condition_variable &WaitChanged()
{
	// Не удаляется: плагин может вызвать exit, пока другие потоки ждут, и удаление ждало бы их
	static auto &changed = *new std::condition_variable;
	return changed;
}

namespace
{

std::vector<Waitable *> &Handles()
{
	static std::vector<Waitable *> list;
	return list;
}

double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Event : Waitable
{
	bool manual = false, set = false;
	bool Ready() override { return set; }
	void Taken() override { set = set && manual; }
};

struct Mutex : Waitable
{
	DWORD owner = 0;
	int count = 0;
	bool Ready() override { return !count || owner == GetCurrentThreadId(); }
	void Taken() override
	{
		owner = GetCurrentThreadId();
		count++;
	}
};

struct Timer : Waitable
{
	bool manual = false, set = false;
	double due = 0.0, period = 0.0;  // due 0 — не заведён
	bool Ready() override
	{
		if(due > 0.0 && Now() >= due)
		{
			set = true;
			due = period > 0.0 ? due + period * std::max(1.0, std::ceil((Now() - due) / period)) : 0.0;
		}
		return set;
	}
	void Taken() override { set = set && manual; }
	double Left() override { return due > 0.0 ? std::max(0.0, due - Now()) : -1.0; }
};

struct Thread : Waitable
{
	bool done = false, running = true;
	DWORD id = 0, code = STILL_ACTIVE;
	bool Ready() override { return done; }
};

struct Process : Waitable
{
	bool done = false;
	pid_t pid = 0;
	DWORD code = STILL_ACTIVE;
	bool Ready() override { return done; }
};

// Общая память двух процессов. Имя нужно, только пока его не открыл второй.
struct Mapping : Waitable
{
	int file = -1;
	std::string name;
	bool Ready() override { return true; }
	~Mapping() override
	{
		if(file >= 0)
			close(file);
		if(!name.empty())
			shm_unlink(name.c_str());
	}
};

// Событие двух процессов: слово в общей памяти, которого ждёт само ядро
struct SharedEvent : Waitable
{
	std::unique_ptr<Mapping> memory;
	std::atomic<uint32_t> *word = nullptr;
	bool manual = false;
	std::string name;
	std::shared_ptr<Relay> relay;  // другой процесс работает в Wine и слово видит, но ждать его не может
	unsigned id = 0;
	~SharedEvent() override
	{
		if(word)
			munmap(word, sizeof(*word));
	}
	bool Ready() override { return word->load() != 0; }
	void Taken() override
	{
		if(!manual)
			word->store(0);
	}
	void Set()
	{
		if(relay)
			return relay->Signal(id);
		Wake();
	}
	void Wake()
	{
		word->store(1);
		syscall(SYS_futex, word, FUTEX_WAKE, INT_MAX, nullptr, nullptr, 0);
	}
	void Wait(double seconds)
	{
		const timespec time{static_cast<time_t>(seconds), static_cast<long>((seconds - std::floor(seconds)) * 1e9)};
		syscall(SYS_futex, word, FUTEX_WAIT, 0, &time, nullptr, 0);
	}
};

std::string SharedName(LPCWSTR name)
{
	const std::string text = NarrowText(name, wcslen(name));
	return "/" + text.substr(text.rfind('\\') + 1);
}

std::unique_ptr<Mapping> OpenShared(LPCWSTR name, bool create, size_t size)
{
	auto mapping = std::make_unique<Mapping>();
	const std::string full = SharedName(name);
	mapping->file = shm_open(full.c_str(), O_RDWR | O_CLOEXEC | (create ? O_CREAT | O_EXCL : 0), 0600);
	if(mapping->file < 0)
		return Failed(errno), nullptr;
	if(create)
	{
		mapping->name = full;
		if(ftruncate(mapping->file, static_cast<off_t>(size)))
			return Failed(errno), nullptr;
	} else
	{
		shm_unlink(full.c_str());
	}
	return mapping;
}

HANDLE MakeSharedEvent(LPCWSTR name, bool create, bool manual, bool set)
{
	auto event = std::make_unique<SharedEvent>();
	event->memory = OpenShared(name, create, sizeof(*event->word));
	if(!event->memory)
		return nullptr;
	void *memory = mmap(nullptr, sizeof(*event->word), PROT_READ | PROT_WRITE, MAP_SHARED, event->memory->file, 0);
	if(memory == MAP_FAILED)
		return Failed(errno), nullptr;
	event->word = static_cast<std::atomic<uint32_t> *>(memory);
	event->manual = manual;
	event->name = SharedName(name);
	if(set)
		event->Set();
	lastError = ERROR_SUCCESS;
	return MakeHandle(event.release());
}

std::map<const void *, size_t> &Views()
{
	static std::map<const void *, size_t> views;
	return views;
}

thread_local Thread *currentThread = nullptr;

void Drop(Waitable *object)
{
	if(--object->users == 0)
		delete object;
}

void Finish(DWORD code)
{
	if(!currentThread)
		return;
	const std::lock_guard guard(WaitLock());
	currentThread->done = true;
	currentThread->code = code;
	Drop(std::exchange(currentThread, nullptr));
	WaitChanged().notify_all();
}

struct ThreadExit
{
	DWORD code;
};

}  // namespace

HANDLE MakeHandle(Waitable *object)
{
	const std::lock_guard guard(WaitLock());
	Handles().push_back(object);
	return reinterpret_cast<HANDLE>(object);
}

bool AttachEvent(const std::string &name, std::shared_ptr<Relay> relay, unsigned id)
{
	for(Waitable *object : Handles())
	{
		auto *event = dynamic_cast<SharedEvent *>(object);
		if(!event || event->relay || event->name != SharedName(WideText(name.data(), name.size()).c_str()))
			continue;
		event->relay = std::move(relay);
		event->id = id;
		event->memory.reset();  // имя тоже
		// Слово больше не понадобится, а событие могли дать и раньше, чем его открыли
		if(event->word->exchange(0))
			event->Set();
		return true;
	}
	return false;
}

void SignalFrom(const Relay &relay, unsigned id)
{
	for(Waitable *object : Handles())
	{
		auto *event = dynamic_cast<SharedEvent *>(object);
		if(!event || event->relay.get() != &relay || event->id != id)
			continue;
		event->Wake();
		WaitChanged().notify_all();
		return;
	}
}

// Чужое значение вместо предмета сюда попадает: программа закрывает и то, что не открылось
Waitable *FromHandle(HANDLE handle)
{
	const auto &list = Handles();
	const auto found = std::find(list.begin(), list.end(), reinterpret_cast<Waitable *>(handle));
	return found != list.end() ? *found : nullptr;
}

extern "C"
{

DWORD WINAPI GetLastError(void) { return lastError; }
void WINAPI SetLastError(DWORD error) { lastError = error; }

BOOL WINAPI CloseHandle(HANDLE handle)
{
	Waitable *last = nullptr;
	{
		const std::lock_guard guard(WaitLock());
		Waitable *object = FromHandle(handle);
		if(!object)
			return Failed(EBADF);
		auto &list = Handles();
		list.erase(std::find(list.begin(), list.end(), object));
		if(--object->users == 0)
			last = object;
	}
	delete last;
	return TRUE;
}

DWORD WINAPI WaitForMultipleObjects(DWORD count, const HANDLE *handles, BOOL all, DWORD timeout)
{
	std::unique_lock guard(WaitLock());
	std::vector<Waitable *> objects;
	for(DWORD i = 0; i < count; i++)
	{
		objects.push_back(FromHandle(handles[i]));
		if(!objects.back())
			return Failed(EBADF), WAIT_FAILED;
	}
	for(Waitable *object : objects)
		object->users++;
	const double end = Now() + timeout / 1000.0;
	DWORD result = WAIT_TIMEOUT;
	for(;;)
	{
		const size_t ready = std::count_if(objects.begin(), objects.end(), [](Waitable *object) { return object->Ready(); });
		if(ready > 0 && (!all || ready == objects.size()))
		{
			for(DWORD i = 0; i < count; i++)
			{
				if(!all && !objects[i]->Ready())
					continue;
				objects[i]->Taken();
				result = WAIT_OBJECT_0 + (all ? 0 : i);
				if(!all)
					break;
			}
			break;
		}
		double left = timeout == INFINITE ? 3600.0 : end - Now();
		if(left <= 0.0)
			break;
		for(Waitable *object : objects)
		{
			if(const double own = object->Left(); own >= 0.0)
				left = std::min(left, own);
		}
		// Другой процесс нашего замка не знает
		const auto shared = std::find_if(objects.begin(), objects.end(), [](Waitable *object)
		{
			const auto *event = dynamic_cast<SharedEvent *>(object);
			return event && !event->relay;
		});
		if(shared != objects.end())
		{
			guard.unlock();
			static_cast<SharedEvent *>(*shared)->Wait(objects.size() > 1 ? std::min(left, 0.1) : left);
			guard.lock();
			continue;
		}
		WaitChanged().wait_until(guard, std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(left)));
	}
	for(Waitable *object : objects)
		Drop(object);
	return result;
}

DWORD WINAPI WaitForSingleObject(HANDLE handle, DWORD timeout) { return WaitForMultipleObjects(1, &handle, FALSE, timeout); }

HANDLE WINAPI OpenEventW(DWORD, BOOL, LPCWSTR name) { return MakeSharedEvent(name, false, false, false); }

HANDLE WINAPI CreateEventW(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL set, LPCWSTR name)
{
	if(name)
		return MakeSharedEvent(name, true, manual != FALSE, set != FALSE);
	auto *event = new Event;
	event->manual = manual != FALSE;
	event->set = set != FALSE;
	lastError = ERROR_SUCCESS;
	return MakeHandle(event);
}

BOOL WINAPI SetEvent(HANDLE handle)
{
	const std::lock_guard guard(WaitLock());
	if(auto *shared = dynamic_cast<SharedEvent *>(FromHandle(handle)))
		return shared->Set(), TRUE;
	auto *event = dynamic_cast<Event *>(FromHandle(handle));
	if(!event)
		return Failed(EBADF);
	event->set = true;
	WaitChanged().notify_all();
	return TRUE;
}

BOOL WINAPI ResetEvent(HANDLE handle)
{
	const std::lock_guard guard(WaitLock());
	auto *event = dynamic_cast<Event *>(FromHandle(handle));
	if(!event)
		return Failed(EBADF);
	event->set = false;
	return TRUE;
}

HANDLE WINAPI CreateMutexW(LPSECURITY_ATTRIBUTES, BOOL own, LPCWSTR)
{
	auto *mutex = new Mutex;
	if(own)
		mutex->Taken();
	lastError = ERROR_SUCCESS;
	return MakeHandle(mutex);
}

BOOL WINAPI ReleaseMutex(HANDLE handle)
{
	const std::lock_guard guard(WaitLock());
	auto *mutex = dynamic_cast<Mutex *>(FromHandle(handle));
	if(!mutex || !mutex->count || mutex->owner != GetCurrentThreadId())
		return Failed(EPERM);
	mutex->count--;
	WaitChanged().notify_all();
	return TRUE;
}

HANDLE WINAPI CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD flags, DWORD)
{
	auto *timer = new Timer;
	timer->manual = (flags & CREATE_WAITABLE_TIMER_MANUAL_RESET) != 0;
	return MakeHandle(timer);
}

HANDLE WINAPI CreateWaitableTimerW(LPSECURITY_ATTRIBUTES security, BOOL manual, LPCWSTR name) { return CreateWaitableTimerExW(security, name, manual ? CREATE_WAITABLE_TIMER_MANUAL_RESET : 0, 0); }

BOOL WINAPI SetWaitableTimer(HANDLE handle, const LARGE_INTEGER *due, LONG period, PTIMERAPCROUTINE, LPVOID, BOOL)
{
	const std::lock_guard guard(WaitLock());
	auto *timer = dynamic_cast<Timer *>(FromHandle(handle));
	if(!timer)
		return Failed(EBADF);
	// Меньше нуля — срок от этой минуты, иначе время по часам
	double wait = -static_cast<double>(due->QuadPart) / 1e7;
	if(due->QuadPart > 0)
	{
		FILETIME now;
		GetSystemTimeAsFileTime(&now);
		wait = static_cast<double>(due->QuadPart - static_cast<LONGLONG>((static_cast<ULONGLONG>(now.dwHighDateTime) << 32) | now.dwLowDateTime)) / 1e7;
	}
	timer->set = false;
	timer->due = Now() + std::max(wait, 0.0);
	timer->period = period / 1000.0;
	WaitChanged().notify_all();
	return TRUE;
}

BOOL WINAPI CancelWaitableTimer(HANDLE handle)
{
	const std::lock_guard guard(WaitLock());
	auto *timer = dynamic_cast<Timer *>(FromHandle(handle));
	if(!timer)
		return Failed(EBADF);
	timer->due = 0.0;
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Threads

HANDLE WINAPI CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE proc, LPVOID data, DWORD flags, LPDWORD id)
{
	auto *thread = new Thread;
	thread->users = 2;  // описатель и сам поток
	thread->running = !(flags & CREATE_SUSPENDED);
	const HANDLE handle = MakeHandle(thread);
	try
	{
		std::thread([thread, proc, data]
		{
			currentThread = thread;
			{
				std::unique_lock guard(WaitLock());
				thread->id = GetCurrentThreadId();
				WaitChanged().notify_all();
				WaitChanged().wait(guard, [thread] { return thread->running; });
			}
			DWORD code = 0;
			try
			{
				code = proc(data);
			} catch(const ThreadExit &exit)
			{
				code = exit.code;
			}
			Finish(code);
		}).detach();
	} catch(const std::system_error &)
	{
		thread->users = 1;
		CloseHandle(handle);
		return Failed(ENOMEM), nullptr;
	}
	std::unique_lock guard(WaitLock());
	WaitChanged().wait(guard, [thread] { return thread->id != 0; });
	if(id)
		*id = thread->id;
	return handle;
}

DWORD WINAPI ResumeThread(HANDLE handle)
{
	const std::lock_guard guard(WaitLock());
	auto *thread = dynamic_cast<Thread *>(FromHandle(handle));
	if(!thread)
		return ~0u;
	const DWORD before = thread->running ? 0 : 1;
	thread->running = true;
	WaitChanged().notify_all();
	return before;
}

void WINAPI ExitThread(DWORD code) { throw ThreadExit{code}; }

BOOL WINAPI GetExitCodeThread(HANDLE handle, LPDWORD code)
{
	const std::lock_guard guard(WaitLock());
	auto *thread = dynamic_cast<Thread *>(FromHandle(handle));
	if(!thread)
		return Failed(EBADF);
	*code = thread->code;
	return TRUE;
}

DWORD WINAPI GetCurrentThreadId(void)
{
	static thread_local const DWORD id = static_cast<DWORD>(syscall(SYS_gettid));
	return id;
}

HANDLE WINAPI GetCurrentThread(void) { return reinterpret_cast<HANDLE>(static_cast<LONG_PTR>(-2)); }

// Поднимать важность обычной программе Linux не даёт, а опускать не будем: вернуть её тоже не дадут
BOOL WINAPI SetThreadPriority(HANDLE, INT) { return TRUE; }
INT WINAPI GetThreadPriority(HANDLE) { return THREAD_PRIORITY_NORMAL; }
BOOL WINAPI SetPriorityClass(HANDLE, DWORD) { return TRUE; }

void WINAPI Sleep(DWORD time)
{
	if(!time)
		sched_yield();
	else
		std::this_thread::sleep_for(std::chrono::milliseconds(time));
}

/////////////////////////////////////////////////////////////////////////////
// Processes

HANDLE WINAPI GetCurrentProcess(void) { return reinterpret_cast<HANDLE>(static_cast<LONG_PTR>(-1)); }
DWORD WINAPI GetCurrentProcessId(void) { return static_cast<DWORD>(getpid()); }

void WINAPI ExitProcess(DWORD code)
{
	std::fflush(nullptr);
	_exit(static_cast<int>(code));
}

BOOL WINAPI TerminateProcess(HANDLE handle, DWORD code)
{
	if(handle == GetCurrentProcess())
		_exit(static_cast<int>(code));
	const std::lock_guard guard(WaitLock());
	auto *process = dynamic_cast<Process *>(FromHandle(handle));
	if(!process || process->done)
		return Failed(EBADF);
	return kill(process->pid, SIGKILL) == 0 ? TRUE : Failed(errno);
}

BOOL WINAPI GetExitCodeProcess(HANDLE handle, LPDWORD code)
{
	const std::lock_guard guard(WaitLock());
	auto *process = dynamic_cast<Process *>(FromHandle(handle));
	if(!process)
		return Failed(EBADF);
	*code = process->code;
	return TRUE;
}

static void WatchChild(Process *process, pid_t pid)
{
	std::thread([process, pid]
	{
		int status = 0;
		while(waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
		const std::lock_guard guard(WaitLock());
		process->done = true;
		process->code = WIFEXITED(status) ? static_cast<DWORD>(WEXITSTATUS(status)) : 0xC0000005u;
		Drop(process);
		WaitChanged().notify_all();
	}).detach();
}

BOOL WINAPI CreateProcessW(LPCWSTR application, LPWSTR line, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR folder, LPSTARTUPINFOW, LPPROCESS_INFORMATION info)
{
	int count = 0;
	LPWSTR *parts = CommandLineToArgvW(line ? line : application, &count);
	std::vector<std::string> args;
	for(int i = 0; i < count; i++)
		args.push_back(NarrowText(parts[i], wcslen(parts[i])));
	LocalFree(parts);
	if(args.empty())
		return Failed(EINVAL);
	std::vector<char *> list;
	for(std::string &arg : args)
		list.push_back(arg.data());
	list.push_back(nullptr);
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	if(folder)
		posix_spawn_file_actions_addchdir_np(&actions, NativePath(folder).c_str());
	pid_t pid = 0;
	const int result = posix_spawnp(&pid, application ? NativePath(application).c_str() : args[0].c_str(), &actions, nullptr, list.data(), environ);
	posix_spawn_file_actions_destroy(&actions);
	if(result)
		return Failed(result);
	auto *process = new Process;
	process->users = 2;
	process->pid = pid;
	WatchChild(process, pid);
	info->hProcess = MakeHandle(process);
	info->hThread = nullptr;
	info->dwProcessId = static_cast<DWORD>(pid);
	info->dwThreadId = static_cast<DWORD>(pid);
	return TRUE;
}

}  // extern "C"

Started StartProcess(const std::vector<std::string> &arguments, const std::vector<std::string> &variables, int input, int output)
{
	std::vector<char *> list, environment;
	for(const std::string &argument : arguments)
		list.push_back(const_cast<char *>(argument.c_str()));
	list.push_back(nullptr);
	for(char **variable = environ; *variable; variable++)
	{
		const std::string_view text = *variable;
		if(std::none_of(variables.begin(), variables.end(), [text](const std::string &own) { return text.substr(0, own.find('=') + 1) == std::string_view(own).substr(0, own.find('=') + 1); }))
			environment.push_back(*variable);
	}
	for(const std::string &variable : variables)
		environment.push_back(const_cast<char *>(variable.c_str()));
	environment.push_back(nullptr);
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, input, STDIN_FILENO);
	posix_spawn_file_actions_adddup2(&actions, output, STDOUT_FILENO);
	posix_spawnattr_t attributes;
	posix_spawnattr_init(&attributes);
	sigset_t usual;
	sigemptyset(&usual);
	sigaddset(&usual, SIGPIPE);
	posix_spawnattr_setsigdefault(&attributes, &usual);
	posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF);
	pid_t pid = 0;
	const int result = posix_spawnp(&pid, list[0], &actions, &attributes, list.data(), environment.data());
	posix_spawnattr_destroy(&attributes);
	posix_spawn_file_actions_destroy(&actions);
	if(result)
		return Failed(result), Started{};
	auto *process = new Process;
	process->users = 2;
	process->pid = pid;
	WatchChild(process, pid);
	return {MakeHandle(process), pid};
}

extern "C"
{

// Процесс один, а закрывают каждую копию отдельно
BOOL WINAPI DuplicateHandle(HANDLE, HANDLE handle, HANDLE, HANDLE *copy, DWORD, BOOL, DWORD)
{
	const std::lock_guard guard(WaitLock());
	Waitable *object = FromHandle(handle);
	if(!object)
		return Failed(EBADF);
	object->users++;
	Handles().push_back(object);
	*copy = handle;
	return TRUE;
}

// Чужой процесс: можно только узнать, что он закончился
HANDLE WINAPI OpenProcess(DWORD, BOOL, DWORD id)
{
	const int file = static_cast<int>(syscall(SYS_pidfd_open, static_cast<pid_t>(id), 0));
	if(file < 0)
		return Failed(errno), nullptr;
	auto *process = new Process;
	process->users = 2;
	process->pid = static_cast<pid_t>(id);
	std::thread([process, file]
	{
		pollfd wait{file, POLLIN, 0};
		while(poll(&wait, 1, -1) < 0 && errno == EINTR)
			;
		close(file);
		const std::lock_guard guard(WaitLock());
		process->done = true;
		Drop(process);
		WaitChanged().notify_all();
	}).detach();
	return MakeHandle(process);
}

// Процесс плагина сам следит за тем, жив ли трекер
HANDLE WINAPI CreateJobObjectW(LPSECURITY_ATTRIBUTES, LPCWSTR) { return nullptr; }
BOOL WINAPI SetInformationJobObject(HANDLE, JOBOBJECTINFOCLASS, LPVOID, DWORD) { return FALSE; }
BOOL WINAPI AssignProcessToJobObject(HANDLE, HANDLE) { return FALSE; }
HANDLE WINAPI AvSetMmThreadCharacteristicsW(LPCWSTR, LPDWORD) { return nullptr; }

/////////////////////////////////////////////////////////////////////////////
// Shared memory (only between processes, not for files)

HANDLE WINAPI CreateFileMappingW(HANDLE file, LPSECURITY_ATTRIBUTES, DWORD, DWORD sizeHigh, DWORD sizeLow, LPCWSTR name)
{
	if(file != INVALID_HANDLE_VALUE || !name)
		return Failed(EINVAL), nullptr;
	auto mapping = OpenShared(name, true, (static_cast<size_t>(sizeHigh) << 32) | sizeLow);
	if(!mapping)
		return nullptr;
	lastError = ERROR_SUCCESS;
	return MakeHandle(mapping.release());
}

HANDLE WINAPI OpenFileMappingW(DWORD, BOOL, LPCWSTR name)
{
	auto mapping = OpenShared(name, false, 0);
	return mapping ? MakeHandle(mapping.release()) : nullptr;
}

LPVOID WINAPI MapViewOfFile(HANDLE handle, DWORD, DWORD, DWORD, SIZE_T size)
{
	const std::lock_guard guard(WaitLock());
	const auto *mapping = dynamic_cast<Mapping *>(FromHandle(handle));
	struct stat info{};
	if(!mapping || fstat(mapping->file, &info))
		return Failed(EBADF), nullptr;
	if(!size)
		size = static_cast<SIZE_T>(info.st_size);
	void *memory = size <= static_cast<SIZE_T>(info.st_size) ? mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, mapping->file, 0) : MAP_FAILED;
	if(memory == MAP_FAILED)
		return Failed(EINVAL), nullptr;
	Views()[memory] = size;
	return memory;
}

BOOL WINAPI UnmapViewOfFile(LPCVOID memory)
{
	const std::lock_guard guard(WaitLock());
	const auto view = Views().find(memory);
	if(view == Views().end())
		return Failed(EINVAL);
	munmap(const_cast<void *>(memory), view->second);
	Views().erase(view);
	return TRUE;
}

LPWSTR WINAPI GetCommandLineW(void)
{
	static std::wstring line;
	if(line.empty())
	{
		std::string raw;
		if(FILE *file = std::fopen("/proc/self/cmdline", "rb"))
		{
			char buffer[4096];
			while(const size_t size = std::fread(buffer, 1, sizeof(buffer), file))
				raw.append(buffer, size);
			std::fclose(file);
		}
		for(size_t at = 0; at < raw.size(); at += strlen(raw.c_str() + at) + 1)
		{
			// Кавычки внутри — так, как их потом разберёт CommandLineToArgvW
			std::wstring quoted;
			size_t slashes = 0;
			for(const wchar_t c : WideText(raw.c_str() + at, strlen(raw.c_str() + at)))
			{
				if(c == L'"')
					quoted.append(slashes + 1, L'\\');
				slashes = c == L'\\' ? slashes + 1 : 0;
				quoted += c;
			}
			quoted.append(slashes, L'\\');
			line += (at ? L" \"" : L"\"") + quoted + L"\"";
		}
	}
	return line.data();
}

LPWSTR *WINAPI CommandLineToArgvW(LPCWSTR line, int *count)
{
	std::vector<std::wstring> list;
	for(const wchar_t *p = line; *p;)
	{
		while(*p == L' ' || *p == L'\t')
			p++;
		if(!*p)
			break;
		std::wstring part;
		bool quoted = false;
		for(; *p && (quoted || (*p != L' ' && *p != L'\t')); p++)
		{
			size_t slashes = 0;
			while(p[slashes] == L'\\')
				slashes++;
			if(slashes && p[slashes] == L'"')
			{
				part.append(slashes / 2, L'\\');
				p += slashes;
				if(slashes % 2)
				{
					part += L'"';
					continue;
				}
			} else if(slashes)
			{
				part.append(slashes, L'\\');
				p += slashes - 1;
				continue;
			}
			if(*p == L'"')
				quoted = !quoted;
			else
				part += *p;
		}
		list.push_back(std::move(part));
	}
	size_t size = (list.size() + 1) * sizeof(wchar_t *);
	for(const std::wstring &part : list)
		size += (part.size() + 1) * sizeof(wchar_t);
	auto **out = static_cast<wchar_t **>(LocalAlloc(LMEM_FIXED, size));
	auto *text = reinterpret_cast<wchar_t *>(out + list.size() + 1);
	for(size_t i = 0; i < list.size(); i++)
	{
		out[i] = text;
		wcscpy(text, list[i].c_str());
		text += list[i].size() + 1;
	}
	out[list.size()] = nullptr;
	*count = static_cast<int>(list.size());
	return out;
}

BOOL WINAPI IsDebuggerPresent(void) { return FALSE; }
void WINAPI OutputDebugStringW(LPCWSTR text) { std::fprintf(stderr, "%s", NarrowText(text, wcslen(text)).c_str()); }
void WINAPI DebugBreak(void) { std::abort(); }
UINT WINAPI SetErrorMode(UINT) { return 0; }
UINT WINAPI GetErrorMode(void) { return 0; }
LPTOP_LEVEL_EXCEPTION_FILTER WINAPI SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER) { return nullptr; }
BOOL WINAPI IsProcessorFeaturePresent(DWORD) { return FALSE; }

DWORD WINAPI GetEnvironmentVariableW(LPCWSTR name, LPWSTR out, DWORD size)
{
	const char *value = getenv(NarrowText(name, wcslen(name)).c_str());
	if(!value)
		return Failed(ENOENT);
	const std::wstring text = WideText(value, strlen(value));
	if(text.size() >= size)
		return static_cast<DWORD>(text.size()) + 1;
	wcscpy(out, text.c_str());
	return static_cast<DWORD>(text.size());
}

DWORD WINAPI ExpandEnvironmentStringsW(LPCWSTR text, LPWSTR out, DWORD size)
{
	std::wstring made;
	for(const wchar_t *p = text; *p; p++)
	{
		const wchar_t *end = *p == L'%' ? wcschr(p + 1, L'%') : nullptr;
		const char *value = end ? getenv(NarrowText(p + 1, end - p - 1).c_str()) : nullptr;
		if(value)
		{
			made += WideText(value, strlen(value));
			p = end;
		} else
		{
			made += *p;
		}
	}
	if(made.size() < size)
		wcscpy(out, made.c_str());
	return static_cast<DWORD>(made.size()) + 1;
}

BOOL WINAPI GlobalMemoryStatusEx(LPMEMORYSTATUSEX status)
{
	struct sysinfo info{};
	sysinfo(&info);
	status->ullTotalPhys = static_cast<DWORDLONG>(info.totalram) * info.mem_unit;
	status->ullAvailPhys = static_cast<DWORDLONG>(info.freeram + info.bufferram) * info.mem_unit;
	status->ullTotalVirtual = status->ullAvailVirtual = 0x7FFFFFFFFFFFull;
	status->dwMemoryLoad = status->ullTotalPhys ? static_cast<DWORD>(100 - 100 * status->ullAvailPhys / status->ullTotalPhys) : 0;
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Memory. Перед куском лежит его размер; адрес куска служит и описателем.

namespace
{

struct alignas(16) Block
{
	size_t size;
};

void *Allocate(size_t size, bool clear)
{
	auto *block = static_cast<Block *>(clear ? calloc(1, sizeof(Block) + size) : malloc(sizeof(Block) + size));
	if(!block)
		return Failed(ENOMEM), nullptr;
	block->size = size;
	return block + 1;
}

void Free(void *memory)
{
	if(memory)
		free(static_cast<Block *>(memory) - 1);
}

size_t SizeOf(const void *memory) { return memory ? (static_cast<const Block *>(memory) - 1)->size : 0; }

void *Resize(void *memory, size_t size, bool clear)
{
	if(!memory)
		return Allocate(size, clear);
	const size_t old = SizeOf(memory);
	auto *block = static_cast<Block *>(realloc(static_cast<Block *>(memory) - 1, sizeof(Block) + size));
	if(!block)
		return Failed(ENOMEM), nullptr;
	block->size = size;
	if(clear && size > old)
		memset(reinterpret_cast<char *>(block + 1) + old, 0, size - old);
	return block + 1;
}

}  // namespace

HGLOBAL WINAPI GlobalAlloc(UINT flags, SIZE_T size) { return Allocate(size, (flags & GMEM_ZEROINIT) != 0); }
HGLOBAL WINAPI GlobalReAlloc(HGLOBAL memory, SIZE_T size, UINT flags) { return Resize(memory, size, (flags & GMEM_ZEROINIT) != 0); }
HGLOBAL WINAPI GlobalFree(HGLOBAL memory) { return Free(memory), nullptr; }
LPVOID WINAPI GlobalLock(HGLOBAL memory) { return memory; }
BOOL WINAPI GlobalUnlock(HGLOBAL) { return TRUE; }
SIZE_T WINAPI GlobalSize(HGLOBAL memory) { return SizeOf(memory); }
HLOCAL WINAPI LocalAlloc(UINT flags, SIZE_T size) { return Allocate(size, (flags & LMEM_ZEROINIT) != 0); }
HLOCAL WINAPI LocalFree(HLOCAL memory) { return Free(memory), nullptr; }
HANDLE WINAPI GetProcessHeap(void) { return reinterpret_cast<HANDLE>(1); }
LPVOID WINAPI HeapAlloc(HANDLE, DWORD flags, SIZE_T size) { return Allocate(size, (flags & HEAP_ZERO_MEMORY) != 0); }
LPVOID WINAPI HeapReAlloc(HANDLE, DWORD flags, LPVOID memory, SIZE_T size) { return Resize(memory, size, (flags & HEAP_ZERO_MEMORY) != 0); }
BOOL WINAPI HeapFree(HANDLE, DWORD, LPVOID memory) { return Free(memory), TRUE; }
SIZE_T WINAPI HeapSize(HANDLE, DWORD, LPCVOID memory) { return SizeOf(memory); }

INT WINAPI MulDiv(INT value, INT by, INT over)
{
	if(!over)
		return -1;
	const int64_t product = static_cast<int64_t>(value) * by, half = std::abs(static_cast<int64_t>(over)) / 2;
	return static_cast<INT>((product < 0 ? product - half : product + half) / over);
}

/////////////////////////////////////////////////////////////////////////////
// Time

namespace
{

constexpr ULONGLONG UnixStart = 116444736000000000ull;  // 1970 год в счёте Windows

ULONGLONG Ticks(const FILETIME &time) { return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime; }
FILETIME FromTicks(ULONGLONG ticks) { return {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)}; }

void ToSystem(const tm &from, int milliseconds, SYSTEMTIME &to)
{
	to.wYear = static_cast<WORD>(from.tm_year + 1900);
	to.wMonth = static_cast<WORD>(from.tm_mon + 1);
	to.wDayOfWeek = static_cast<WORD>(from.tm_wday);
	to.wDay = static_cast<WORD>(from.tm_mday);
	to.wHour = static_cast<WORD>(from.tm_hour);
	to.wMinute = static_cast<WORD>(from.tm_min);
	to.wSecond = static_cast<WORD>(from.tm_sec);
	to.wMilliseconds = static_cast<WORD>(milliseconds);
}

tm FromSystem(const SYSTEMTIME &from)
{
	tm to{};
	to.tm_year = from.wYear - 1900;
	to.tm_mon = from.wMonth - 1;
	to.tm_mday = from.wDay;
	to.tm_hour = from.wHour;
	to.tm_min = from.wMinute;
	to.tm_sec = from.wSecond;
	to.tm_isdst = -1;
	return to;
}

}  // namespace

void WINAPI GetSystemTimeAsFileTime(LPFILETIME out)
{
	timespec now{};
	clock_gettime(CLOCK_REALTIME, &now);
	*out = FromTicks(UnixStart + static_cast<ULONGLONG>(now.tv_sec) * 10000000 + now.tv_nsec / 100);
}

void WINAPI GetSystemTime(LPSYSTEMTIME out)
{
	timespec now{};
	clock_gettime(CLOCK_REALTIME, &now);
	tm parts{};
	gmtime_r(&now.tv_sec, &parts);
	ToSystem(parts, static_cast<int>(now.tv_nsec / 1000000), *out);
}

void WINAPI GetLocalTime(LPSYSTEMTIME out)
{
	timespec now{};
	clock_gettime(CLOCK_REALTIME, &now);
	tm parts{};
	localtime_r(&now.tv_sec, &parts);
	ToSystem(parts, static_cast<int>(now.tv_nsec / 1000000), *out);
}

BOOL WINAPI FileTimeToSystemTime(const FILETIME *time, LPSYSTEMTIME out)
{
	const ULONGLONG ticks = Ticks(*time);
	const time_t seconds = static_cast<time_t>(static_cast<LONGLONG>(ticks / 10000000) - static_cast<LONGLONG>(UnixStart / 10000000));
	tm parts{};
	gmtime_r(&seconds, &parts);
	ToSystem(parts, static_cast<int>(ticks / 10000 % 1000), *out);
	return TRUE;
}

BOOL WINAPI SystemTimeToFileTime(const SYSTEMTIME *time, LPFILETIME out)
{
	tm parts = FromSystem(*time);
	*out = FromTicks(UnixStart + static_cast<ULONGLONG>(timegm(&parts)) * 10000000 + time->wMilliseconds * 10000ull);
	return TRUE;
}

BOOL WINAPI SystemTimeToTzSpecificLocalTime(const TIME_ZONE_INFORMATION *, const SYSTEMTIME *time, LPSYSTEMTIME out)
{
	tm parts = FromSystem(*time), local{};
	const time_t seconds = timegm(&parts);
	localtime_r(&seconds, &local);
	ToSystem(local, time->wMilliseconds, *out);
	return TRUE;
}

BOOL WINAPI TzSpecificLocalTimeToSystemTime(const TIME_ZONE_INFORMATION *, const SYSTEMTIME *time, LPSYSTEMTIME out)
{
	tm parts = FromSystem(*time), world{};
	const time_t seconds = mktime(&parts);
	gmtime_r(&seconds, &world);
	ToSystem(world, time->wMilliseconds, *out);
	return TRUE;
}

BOOL WINAPI FileTimeToLocalFileTime(const FILETIME *time, LPFILETIME out)
{
	const time_t seconds = static_cast<time_t>(Ticks(*time) / 10000000 - UnixStart / 10000000);
	tm local{};
	localtime_r(&seconds, &local);
	*out = FromTicks(Ticks(*time) + static_cast<LONGLONG>(local.tm_gmtoff) * 10000000);
	return TRUE;
}

BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER *out)
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	out->QuadPart = static_cast<LONGLONG>(now.tv_sec) * 1000000000 + now.tv_nsec;
	return TRUE;
}

BOOL WINAPI QueryPerformanceFrequency(LARGE_INTEGER *out)
{
	out->QuadPart = 1000000000;
	return TRUE;
}

ULONGLONG WINAPI GetTickCount64(void)
{
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return static_cast<ULONGLONG>(now.QuadPart) / 1000000;
}

DWORD WINAPI GetTickCount(void) { return static_cast<DWORD>(GetTickCount64()); }
DWORD WINAPI timeGetTime(void) { return GetTickCount(); }
MMRESULT WINAPI timeBeginPeriod(UINT) { return TIMERR_NOERROR; }
MMRESULT WINAPI timeEndPeriod(UINT) { return TIMERR_NOERROR; }

MMRESULT WINAPI timeGetDevCaps(LPTIMECAPS caps, UINT)
{
	caps->wPeriodMin = 1;
	caps->wPeriodMax = 1000000;
	return TIMERR_NOERROR;
}

}  // extern "C"
