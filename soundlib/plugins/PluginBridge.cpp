/*
 * PluginBridge.cpp
 * ----------------
 * Purpose: Runs VST3 and CLAP plugins in a separate process, so that a crashing plugin does not affect the tracker or the song.
 * Notes  : The other process is a second instance of the tracker's executable. It hosts exactly one plugin, using the same code as the tracker itself.
 *          Audio, notes and parameter changes are exchanged by the audio threads of both processes, everything else by their GUI threads.
 *          Both sides share one block of memory. As it is only used by two instances of the same executable, there is no need for a stable layout.
 */

#include "stdafx.h"
#include "NativePlugin.h"

#ifdef OPENFMT_WITH_VST3

#include "../../mptrack/Mptrack.h"
#include "../../mptrack/Reporting.h"
#include "../../mptrack/WindowMessages.h"
#include "../AudioCriticalSection.h"
#include "../Sndfile.h"

#ifdef _WIN32
#include "../../pluginBridge/WineRelay.h"
#else
#include "../../pluginBridge/RelayPacket.h"
#include "../../shell/linux/wine.h"
#endif

#include <avrt.h>
#include <mutex>
#include <shellapi.h>
#include <thread>

OPENMPT_NAMESPACE_BEGIN

namespace
{

constexpr uint32 MaxOperations = 4096, MaxEvents = 4096, PayloadSize = 1024 * 1024;
constexpr UINT WM_BRIDGE_COMMAND = WM_APP + 1;
constexpr UINT_PTR IdleTimer = 1;
constexpr const wchar_t *HostCommand = L"-openfmt-plugin-host";

// Something that has to happen in the right order before the next block of audio is rendered
struct Operation
{
	enum Type : uint8
	{
		SetParameter,
		SlideParameter,
		Midi,
		CutNotes,
		MoveNotes,
		SongPlaying,
		Resume,
		Suspend,
		PositionChanged,
		AllNotesOff,
	};
	Type type;
	uint8 size = 0;
	CHANNELINDEX channel = CHANNELINDEX_INVALID;
	uint32 index = 0;
	uint32 sequence = 0;
	float value = 0, from = 0, to = 0;
	std::array<std::byte, 8> data{};
};

// Something that the plugin has done by itself
struct Event
{
	enum Type : uint32
	{
		ParameterChanged,
		ParameterEdited,
		StateChanged,
		EditorRequested,
		ParametersChanged,
		ViewResized,
	};
	Type type;
	uint32 index;
	uint32 sequence;
	float value;
	int32 width, height;
};

enum class Command : uint32
{
	Create,
	Quit,
	GetInfo,
	GetParameters,
	GetValues,
	GetDisplay,
	GetAuxOutputName,
	State,
	ConfigureSidechain,
	ConfigureAuxOutput,
	SaveState,
	ReadData,
	WriteData,
	RestoreState,
	CreateView,
	AttachView,
	DetachView,
	ResizeView,
	ConstrainView,
	SetViewDpi,
	PassKeys,
};

struct PluginInfo
{
	int32 inputs, outputs, numParameters;
	uint8 receivesMidi, hasEditor, hasSidechain;
	std::array<uint8, MaxPluginAudioOutputs> auxChannels;
};

struct AudioBlock
{
	PluginTransport transport;
	uint32 frames, numOperations;
	uint32 processed;
	std::array<std::array<float, MIXBUFFERSIZE>, 2> input, sidechain, output;
	std::array<std::array<std::array<float, MIXBUFFERSIZE>, 2>, MaxPluginAudioOutputs> aux;
	std::array<Operation, MaxOperations> operations;
};

struct CommandBlock
{
	Command command;
	std::array<int32, 4> args;
	float value;
	int32 result;
	uint32 size;
	std::array<std::byte, PayloadSize> payload;
};

struct SharedMemory
{
	std::atomic<uint32> window;     // Receives commands in the plugin's process
	std::atomic<uint32> guiThread;  // GUI thread of the tracker
	std::atomic<uint32> latency;
	std::atomic<uint32> eventRead, eventWrite;
	std::array<Event, MaxEvents> events;
	AudioBlock audio;
	CommandBlock command;
};

// The process of a plugin for Windows on Linux has been built by another compiler.
static_assert(std::is_standard_layout_v<AudioBlock> && std::is_standard_layout_v<CommandBlock>);
static_assert(sizeof(Operation) == 32 && sizeof(Event) == 24 && sizeof(PluginInfo) == (15 + MaxPluginAudioOutputs + 3) / 4 * 4);
static_assert(sizeof(PluginTransport) == 40 && MIXBUFFERSIZE == 512 && offsetof(CommandBlock, payload) == 32);

#ifdef _WIN32
// The tracker for Linux, if it has started this process
WineRelay *GetRelay() { return IsPluginHostProcess() ? WineRelay::Get() : nullptr; }
#endif

void Signal(HANDLE event)
{
#ifdef _WIN32
	if(auto *relay = GetRelay(); relay && relay->Signal(event))
		return;
#endif
	SetEvent(event);
}

struct HandleCloser
{
	using pointer = HANDLE;
	void operator()(HANDLE handle) const { if(handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
};
using Handle = std::unique_ptr<HANDLE, HandleCloser>;

// Objects which are used by both processes
struct Connection
{
	Handle mapping, audioRequest, audioDone, commandDone;
	Handle commandRequest;  // Instead of a message to the window of the other process, if the tracker runs on Linux
	SharedMemory *shared = nullptr;

	Connection() = default;
	Connection(const Connection &) = delete;
	Connection &operator=(const Connection &) = delete;
	~Connection()
	{
		if(shared)
			UnmapViewOfFile(shared);
	}

	bool Open(const std::wstring &name, bool create)
	{
#ifdef _WIN32
		if(auto *relay = GetRelay(); relay && !create)
		{
			mapping.reset(relay->OpenMemory((name + L"-memory").c_str()));
			shared = mapping ? static_cast<SharedMemory *>(MapViewOfFile(mapping.get(), FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedMemory))) : nullptr;
			audioRequest.reset(relay->OpenEvent((name + L"-audio-request").c_str()));
			audioDone.reset(relay->OpenEvent((name + L"-audio-done").c_str()));
			commandDone.reset(relay->OpenEvent((name + L"-command-done").c_str()));
			commandRequest.reset(relay->OpenEvent((name + L"-command-request").c_str()));
			return shared && audioRequest && audioDone && commandDone && commandRequest;
		}
#endif
		const auto event = [&](const wchar_t *suffix)
		{
			const auto eventName = name + suffix;
			return create ? CreateEventW(nullptr, FALSE, FALSE, eventName.c_str()) : OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, eventName.c_str());
		};
		const auto memoryName = name + L"-memory";
		mapping.reset(create
			? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SharedMemory), memoryName.c_str())
			: OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, memoryName.c_str()));
		// Nobody else may have prepared an object of this name.
		if(!mapping || (create && GetLastError() == ERROR_ALREADY_EXISTS))
			return false;
		audioRequest.reset(event(L"-audio-request"));
		audioDone.reset(event(L"-audio-done"));
		commandDone.reset(event(L"-command-done"));
		if(!audioRequest || !audioDone || !commandDone)
			return false;
#ifndef _WIN32
		commandRequest.reset(event(L"-command-request"));
		if(!commandRequest)
			return false;
#endif
		shared = static_cast<SharedMemory *>(MapViewOfFile(mapping.get(), FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedMemory)));
		return shared != nullptr;
	}
};


class PayloadWriter
{
	CommandBlock &m_block;
public:
	explicit PayloadWriter(CommandBlock &block) : m_block(block) { m_block.size = 0; }
	bool Fits(size_t size) const { return size <= m_block.payload.size() - m_block.size; }
	void Raw(const void *data, size_t size)
	{
		if(!Fits(size))
			return;
		std::memcpy(m_block.payload.data() + m_block.size, data, size);
		m_block.size += static_cast<uint32>(size);
	}
	template <typename T>
	void Value(const T &value) { static_assert(std::is_trivially_copyable_v<T>); Raw(&value, sizeof(value)); }
	void String(const std::wstring &text)
	{
		// Characters of std::wstring do not have the same size everywhere.
		const auto portable = mpt::transcode<std::u16string>(text);
		const auto length = static_cast<uint32>(std::min<size_t>(portable.size(), 32767));
		if(!Fits(sizeof(length) + length * sizeof(char16_t)))
			return;
		Value(length);
		Raw(portable.data(), length * sizeof(char16_t));
	}
};

class PayloadReader
{
	mpt::const_byte_span m_data;
public:
	explicit PayloadReader(mpt::const_byte_span data) : m_data(data) {}
	template <typename T>
	T Value()
	{
		static_assert(std::is_trivially_copyable_v<T>);
		T value{};
		if(m_data.size() < sizeof(T))
		{
			m_data = {};
			return value;
		}
		std::memcpy(&value, m_data.data(), sizeof(T));
		m_data = m_data.subspan(sizeof(T));
		return value;
	}
	std::wstring String()
	{
		const auto length = Value<uint32>();
		if(length > m_data.size() / sizeof(char16_t))
			return {};
		std::u16string text(length, u'\0');
		std::memcpy(text.data(), m_data.data(), length * sizeof(char16_t));
		m_data = m_data.subspan(length * sizeof(char16_t));
		return mpt::transcode<std::wstring>(text);
	}
};


/////////////////////////////////////////////////////////////////////////////////
// Tracker side

// Processes in this job end together with the tracker, even if it crashes.
HANDLE GetPluginJob()
{
	static const HANDLE job = []
	{
		const HANDLE handle = CreateJobObjectW(nullptr, nullptr);
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		if(handle)
			SetInformationJobObject(handle, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
		return handle;
	}();
	return job;
}


class BridgedPlugin final : public NativePlugin
{
	enum class WaitResult
	{
		Done,
		Died,
		Timeout,
	};

	class View final : public PluginView
	{
		BridgedPlugin &m_plugin;
		const uint32 m_instance;
		CSize m_size{0, 0};
		const bool m_canResize;

		// The process may have been replaced since this view has been created.
		bool IsCurrent() const { return m_plugin.m_instance == m_instance; }

	public:
		View(BridgedPlugin &plugin, bool canResize) : m_plugin(plugin), m_instance(plugin.m_instance), m_canResize(canResize) { m_plugin.m_view = this; }
		~View() override
		{
			Detach();
			if(m_plugin.m_view == this)
				m_plugin.m_view = nullptr;
		}
		bool Attach(HWND parent) override
		{
			CallResult reply;
			if(!IsCurrent() || !m_plugin.Call(Command::AttachView, {static_cast<int32>(HandleToLong(parent)), static_cast<int32>(HandleToLong(::GetParent(parent)))}, {}, &reply))
				return false;
			m_size = {reply.args[0], reply.args[1]};
#ifndef _WIN32
			if(m_plugin.m_inWine)
			{
				EmbedWineWindow(parent, static_cast<uint32>(reply.args[2]));
				SendToWine(m_plugin.m_process.get(), static_cast<HWND>(LongToHandle(reply.args[3])), RelayShowWindow, 0, 0);
			}
#endif
			return true;
		}
		void Detach() override
		{
			if(IsCurrent())
				m_plugin.Call(Command::DetachView);
		}
		bool GetSize(CSize &size) override
		{
			size = m_size;
			return ValidSize(size.cx, size.cy);
		}
		bool CanResize() override { return m_canResize; }
		bool Constrain(CSize &size) override
		{
			CallResult reply;
			if(!IsCurrent() || !m_plugin.Call(Command::ConstrainView, {size.cx, size.cy}, {}, &reply))
				return false;
			size = {reply.args[0], reply.args[1]};
			return true;
		}
		void SetSize(CSize size) override
		{
			m_size = size;
			if(IsCurrent())
				m_plugin.Call(Command::ResizeView, {size.cx, size.cy});
		}
		void SetDpi(int dpi) override
		{
			if(IsCurrent())
				m_plugin.Call(Command::SetViewDpi, {dpi});
		}
	};

	struct CallResult
	{
		int32 result = 0;
		std::array<int32, 4> args{};
		std::vector<std::byte> payload;
	};

	struct ParameterInfo
	{
		CString name, label;
	};

	std::unique_ptr<Connection> m_connection;
	Handle m_process;
	std::atomic<bool> m_alive{false};
	bool m_reported = false;
	uint32 m_instance = 0;

	// Only one thread at a time may use each of the two connections to the plugin.
	Handle m_audioMutex{CreateMutexW(nullptr, FALSE, nullptr)}, m_commandMutex{CreateMutexW(nullptr, FALSE, nullptr)};
	std::atomic<DWORD> m_audioOwner{0}, m_commandOwner{0};

	std::mutex m_operationMutex;
	std::vector<Operation> m_operations;
	uint32 m_sequence = 0;
	std::atomic<uint32> m_lastExchange{0};

	PluginInfo m_info{};
	std::vector<ParameterInfo> m_parameters;
	std::vector<CString> m_auxNames;
	struct ParameterValue
	{
		std::atomic<float> value{0};
		std::atomic<uint32> sequence{0};
		std::atomic<bool> modified{false};  // Since the state has been saved or loaded
	};
	std::unique_ptr<ParameterValue[]> m_values;
	View *m_view = nullptr;
	bool m_passKeys = false;
	const bool m_inWine;

	BridgedPlugin(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
		: NativePlugin(factory, song, slot)
#ifndef _WIN32
		, m_inWine(!factory.IsNative())
#else
		, m_inWine(false)
#endif
	{
		m_operations.reserve(MaxOperations);
	}

	// While the GUI thread waits, it has to answer messages that the plugin's window sends to its parent.
	WaitResult Wait(HANDLE object, DWORD timeout)
	{
		const HANDLE objects[] = {object, m_process.get()};
		const DWORD count = m_process ? 2 : 1;
		const bool gui = theApp.InGuiThread();
		const auto start = GetTickCount64();
		for(;;)
		{
			const auto passed = GetTickCount64() - start;
			if(passed > timeout)
				return WaitResult::Timeout;
			const auto remaining = static_cast<DWORD>(timeout - passed);
			const DWORD result = gui ? MsgWaitForMultipleObjects(count, objects, FALSE, remaining, QS_SENDMESSAGE) : WaitForMultipleObjects(count, objects, FALSE, remaining);
			if(result == WAIT_OBJECT_0 || result == WAIT_ABANDONED_0)
				return WaitResult::Done;
			if(result == WAIT_FAILED || (count == 2 && result == WAIT_OBJECT_0 + 1))
				return WaitResult::Died;
			if(gui && result == WAIT_OBJECT_0 + count)
			{
				MSG msg;
				PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
			}
		}
	}

	class ConnectionLock
	{
		HANDLE m_mutex = nullptr;
		std::atomic<DWORD> &m_owner;
	public:
		ConnectionLock(BridgedPlugin &plugin, HANDLE mutex, std::atomic<DWORD> &owner) : m_owner(owner)
		{
			// Can happen if a message is answered while waiting for the plugin.
			if(owner == GetCurrentThreadId())
				return;
			for(;;)
			{
				const auto result = plugin.Wait(mutex, 1000);
				if(result == WaitResult::Died)
					return;
				if(result == WaitResult::Done)
					break;
			}
			m_mutex = mutex;
			m_owner = GetCurrentThreadId();
		}
		~ConnectionLock()
		{
			if(!m_mutex)
				return;
			m_owner = 0;
			ReleaseMutex(m_mutex);
		}
		ConnectionLock(const ConnectionLock &) = delete;
		ConnectionLock &operator=(const ConnectionLock &) = delete;
		explicit operator bool() const { return m_mutex != nullptr; }
	};

	void Fail()
	{
		m_alive = false;
		if(m_process)
			TerminateProcess(m_process.get(), 1);
	}

	// Sends the operations which have been collected so far and optionally renders some audio.
	bool Exchange(uint32 frames)
	{
		const ConnectionLock lock(*this, m_audioMutex.get(), m_audioOwner);
		if(!lock || !m_alive)
			return false;
		auto &audio = m_connection->shared->audio;
		for(bool more = true; more;)
		{
			{
				const std::lock_guard<std::mutex> guard(m_operationMutex);
				const auto count = std::min<size_t>(m_operations.size(), MaxOperations);
				std::copy_n(m_operations.begin(), count, audio.operations.begin());
				m_operations.erase(m_operations.begin(), m_operations.begin() + count);
				audio.numOperations = static_cast<uint32>(count);
				more = !m_operations.empty();
			}
			audio.transport = GetTransport();
			audio.frames = more ? 0 : frames;
			if(!audio.frames && !audio.numOperations)
				return true;
			Signal(m_connection->audioRequest.get());
			for(int seconds = 0;; seconds++)
			{
				const auto result = Wait(m_connection->audioDone.get(), 1000);
				if(result == WaitResult::Done)
					break;
				// Loading a state may take a while, and nothing can be rendered during that time.
				if(m_commandOwner)
					seconds = 0;
				if(result == WaitResult::Died || seconds >= 10)
				{
					Fail();
					return false;
				}
			}
		}
		m_lastExchange = GetTickCount();
		return true;
	}

	bool Call(Command command, std::array<int32, 4> args = {}, mpt::const_byte_span payload = {}, CallResult *reply = nullptr, float value = 0)
	{
		if(!m_alive || payload.size() > PayloadSize)
			return false;
		const bool gui = theApp.InGuiThread();
		bool done = false;
		int32 callResult = 0;
		{
			const ConnectionLock lock(*this, m_commandMutex.get(), m_commandOwner);
			if(!lock || !m_alive)
				return false;
			auto &block = m_connection->shared->command;
			block.command = command;
			block.args = args;
			block.value = value;
			block.result = 0;
			block.size = static_cast<uint32>(payload.size());
			std::copy(payload.begin(), payload.end(), block.payload.begin());
#ifdef _WIN32
			PostMessageW(static_cast<HWND>(LongToHandle(static_cast<long>(m_connection->shared->window.load()))), WM_BRIDGE_COMMAND, 0, 0);
#else
			Signal(m_connection->commandRequest.get());
#endif
			for(int seconds = 0; !done; seconds++)
			{
				const auto result = Wait(m_connection->commandDone.get(), 1000);
				if(result == WaitResult::Done)
				{
					done = true;
				} else if(result == WaitResult::Died)
				{
					break;
				} else if(seconds >= 30)
				{
					// The plugin may legitimately be busy, for example because it loads samples or asks the user something.
					DWORD_PTR ignored = 0;
					seconds = 0;
					if(gui && !SendMessageTimeoutW(static_cast<HWND>(LongToHandle(static_cast<long>(m_connection->shared->window.load()))), WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1000, &ignored)
						&& Reporting::Confirm(MPT_CFORMAT("The plugin \"{}\" is not responding. Do you want to stop it?")(m_Factory.libraryName.ToCString()), _T("Plugin"), false, true) == cnfYes)
						break;
				}
			}
			if(done)
			{
				callResult = block.result;
				if(reply)
				{
					reply->result = block.result;
					reply->args = block.args;
					reply->payload.assign(block.payload.begin(), block.payload.begin() + std::min(block.size, PayloadSize));
				}
			}
		}
		if(!done)
		{
			Fail();
			return false;
		}
		return callResult != 0;
	}

	bool Launch()
	{
		static std::atomic<uint32> counter{0};
		const auto name = MPT_UFORMAT("Local\\OpenFMT-Plugin-{}-{}-{}")(GetCurrentProcessId(), counter++, mpt::ufmt::hex(mpt::random<uint64>(theApp.PRNG())));
		m_alive = false;
		m_instance++;
		m_process.reset();
		m_connection = std::make_unique<Connection>();
		if(!m_connection->Open(mpt::ToWide(name), true))
			return false;
		m_connection->shared->guiThread = GetCurrentThreadId();

#ifndef _WIN32
		if(m_inWine)
		{
			m_process.reset(RunInWine(FindWindowsHost(L"OpenFMT.exe"), {HostCommand, mpt::ToWide(name), std::to_wstring(GetCurrentProcessId())}, m_Factory.dllPath.AsNative()));
			if(!m_process)
				return false;
		} else
#endif
		{
			wchar_t exe[32768]{};
			const DWORD exeLength = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
			if(!exeLength || exeLength >= std::size(exe))
				return false;
			std::wstring commandLine = L"\"" + std::wstring(exe) + L"\" " + HostCommand + L" " + mpt::ToWide(name) + L" " + std::to_wstring(GetCurrentProcessId());
			STARTUPINFOW startup{};
			startup.cb = sizeof(startup);
			PROCESS_INFORMATION child{};
			if(!CreateProcessW(exe, commandLine.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &startup, &child))
				return false;
			m_process.reset(child.hProcess);
			if(const auto job = GetPluginJob())
				AssignProcessToJobObject(job, child.hProcess);
			// The plugin's windows may come to the front just like those of the tracker.
			AllowSetForegroundWindow(child.dwProcessId);
			ResumeThread(child.hThread);
			CloseHandle(child.hThread);
		}
		// Wine may have to prepare its environment first.
		if(Wait(m_connection->commandDone.get(), m_inWine ? 90000 : 30000) != WaitResult::Done)
		{
			Fail();
			return false;
		}
		m_alive = true;

		auto payload = std::make_unique<CommandBlock>();
		PayloadWriter writer(*payload);
		writer.Value(m_Factory.pluginId1);
		writer.Value(m_Factory.pluginId2);
		writer.Value(m_Factory.shellPluginID);
		writer.Value(m_Factory.classID);
		writer.Value<uint8>(m_Factory.isInstrument ? 1 : 0);
		writer.Value(GetTransport());
#ifndef _WIN32
		if(m_inWine)
			writer.String(WinePath(m_Factory.dllPath.AsNative()));
		else
#endif
			writer.String(m_Factory.dllPath.AsNative());
		writer.String(m_Factory.libraryName.AsNative());
		if(!Call(Command::Create, {}, mpt::as_span(payload->payload).first(payload->size)) || !ReadInfo())
		{
			Fail();
			return false;
		}
		return true;
	}

	bool ReadInfo()
	{
		CallResult reply;
		if(!Call(Command::GetInfo, {}, {}, &reply))
			return false;
		const auto info = PayloadReader(mpt::as_span(reply.payload)).Value<PluginInfo>();
		std::vector<ParameterInfo> parameters;
		while(parameters.size() < static_cast<size_t>(info.numParameters))
		{
			if(!Call(Command::GetParameters, {static_cast<int32>(parameters.size())}, {}, &reply) || reply.result < 0)
				return false;
			PayloadReader reader(mpt::as_span(reply.payload));
			for(int32 i = 0; i < reply.result; i++)
			{
				auto &parameter = parameters.emplace_back();
				parameter.name = mpt::ToCString(reader.String());
				parameter.label = mpt::ToCString(reader.String());
			}
		}
		std::vector<CString> auxNames(info.auxChannels.size());
		for(size_t bus = 0; bus < info.auxChannels.size(); bus++)
			if(info.auxChannels[bus] && Call(Command::GetAuxOutputName, {static_cast<int32>(bus)}, {}, &reply))
				auxNames[bus] = mpt::ToCString(PayloadReader(mpt::as_span(reply.payload)).String());
		auto values = std::make_unique<ParameterValue[]>(parameters.size());
		{
			CriticalSection cs;
			const std::lock_guard<std::mutex> guard(m_operationMutex);
			m_info = info;
			m_parameters = std::move(parameters);
			m_auxNames = std::move(auxNames);
			m_values = std::move(values);
		}
		return ReadValues();
	}

	bool ReadValues()
	{
		CallResult reply;
		uint32 sequence;
		{
			const std::lock_guard<std::mutex> guard(m_operationMutex);
			sequence = m_sequence;
		}
		if(m_parameters.empty())
			return true;
		if(!Call(Command::GetValues, {}, {}, &reply))
			return false;
		PayloadReader reader(mpt::as_span(reply.payload));
		for(size_t i = 0; i < std::min(m_parameters.size(), reply.payload.size() / sizeof(float)); i++)
		{
			const float value = reader.Value<float>();
			if(m_values[i].sequence <= sequence)
				m_values[i].value = value;
		}
		return true;
	}

	void Queue(Operation operation)
	{
		if(!m_alive)
			return;
		const std::lock_guard<std::mutex> guard(m_operationMutex);
		operation.sequence = ++m_sequence;
		if((operation.type == Operation::SetParameter || operation.type == Operation::SlideParameter) && operation.index < m_parameters.size())
		{
			auto &parameter = m_values[operation.index];
			parameter.value = operation.type == Operation::SlideParameter ? operation.to : operation.value;
			parameter.sequence = operation.sequence;
			parameter.modified = true;
		}
		m_operations.push_back(operation);
	}

	// Changes that plugins expect to happen in their GUI thread if possible
	// Returns false if the plugin refuses to run.
	bool ChangeState(Operation::Type type)
	{
		if(!theApp.InGuiThread())
		{
			Queue({type});
			return true;
		}
		Exchange(0);
		// The sample rate may have changed since the last block of audio.
		const auto transport = GetTransport();
		return Call(Command::State, {static_cast<int32>(type)}, mpt::const_byte_span(reinterpret_cast<const std::byte *>(&transport), sizeof(transport))) || !m_alive;
	}

	void HandleEvents()
	{
		auto &shared = *m_connection->shared;
		while(shared.eventRead != shared.eventWrite)
		{
			const auto event = shared.events[shared.eventRead % MaxEvents];
			shared.eventRead++;
			switch(event.type)
			{
			case Event::ParameterChanged:
			case Event::ParameterEdited:
				if(event.index < m_parameters.size())
				{
					auto &parameter = m_values[event.index];
					// The plugin may not have received the latest value yet when it sent this one.
					if(parameter.sequence <= event.sequence)
						parameter.value = event.value;
					if(event.type == Event::ParameterEdited)
					{
						parameter.modified = true;
						AutomateParameter(event.index);
					}
				}
				break;
			case Event::StateChanged:
				SetModified();
				break;
			case Event::EditorRequested:
				m_openEditor = true;
				break;
			case Event::ParametersChanged:
				ReadInfo();
				break;
			case Event::ViewResized:
				if(m_view && m_view->onResize)
					m_view->onResize({event.width, event.height});
				break;
			}
		}
	}

	bool WriteState()
	{
		const auto data = mpt::as_span(m_pMixStruct->pluginData);
		if(data.empty())
			return true;
		for(size_t offset = 0; offset < data.size(); offset += PayloadSize)
			if(!Call(Command::WriteData, {static_cast<int32>(offset), static_cast<int32>(data.size())}, data.subspan(offset, std::min<size_t>(PayloadSize, data.size() - offset))))
				return false;
		return Call(Command::RestoreState);
	}

	// Start the plugin again after it has crashed and bring it back into the state in which it was.
	bool Restart()
	{
		CloseEditor();
		std::vector<std::pair<PlugParamIndex, float>> modified;
		for(PlugParamIndex i = 0; i < m_parameters.size(); i++)
			if(m_values[i].modified)
				modified.emplace_back(i, m_values[i].value.load());
		const bool resumed = m_isResumed, playing = IsSongPlaying();
		{
			CriticalSection cs;
			const std::lock_guard<std::mutex> guard(m_operationMutex);
			m_operations.clear();
			m_isResumed = false;
		}
		if(!Launch() || !WriteState())
			return false;
		for(const auto &[index, value] : modified)
			if(index < m_parameters.size())
				SetParameter(index, value, nullptr, CHANNELINDEX_INVALID);
		if(m_sidechain)
			Call(Command::ConfigureSidechain, {1});
		for(size_t bus = 0; bus < m_auxOutputs.size(); bus++)
			if(m_auxOutputs[bus])
				Call(Command::ConfigureAuxOutput, {static_cast<int32>(bus), 1});
		CriticalSection cs;
		ResetMidiState(static_cast<uint8>(m_MidiCh.size()));
		NotifySongPlaying(playing);
		if(resumed)
			Resume();
		return true;
	}

public:
	~BridgedPlugin() override
	{
		CloseEditor();
		if(m_alive)
		{
			Call(Command::Quit);
			// Some plugins need a moment to clean up after themselves.
			if(Wait(m_process.get(), 5000) == WaitResult::Timeout)
				Fail();
		}
	}

	static IMixPlugin *CreateInstance(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
	{
		auto plugin = std::unique_ptr<BridgedPlugin>(new BridgedPlugin(factory, song, slot));
		if(!plugin->m_mixBuffer.Initialize(2, 2) || !plugin->Launch())
			return nullptr;
		if(slot.HasSidechain() && plugin->HasSidechainInput())
			plugin->ConfigureSidechain(true);
		for(size_t bus = 0; bus < slot.outputChannels.size(); bus++)
			if(slot.outputChannels[bus] && slot.outputChannels[bus] <= song.GetNumChannels())
				plugin->ConfigureAuxOutput(bus, true);
		if(plugin->IsInstrument())
			plugin->RecalculateGain();
		plugin->Resume();
		if(!plugin->m_isResumed)
			return nullptr;
		// New slots only need the class ID. Query state when the project is saved.
		if(slot.pluginData.empty())
		{
			slot.pluginData.resize(factory.classID.size());
			std::memcpy(slot.pluginData.data(), factory.classID.data(), factory.classID.size());
		}
		return plugin.release();
	}

	void Idle() override
	{
		if(!theApp.InGuiThread() || m_commandOwner || m_audioOwner == GetCurrentThreadId())
			return;
		NativePlugin::Idle();
		if(m_alive && WaitForSingleObject(m_process.get(), 0) == WAIT_OBJECT_0)
			m_alive = false;
		if(m_connection && m_connection->shared)
			HandleEvents();
		if(!m_alive)
		{
			// The plugin's part of the window is gone.
			CloseEditor();
			if(!std::exchange(m_reported, true)
				&& Reporting::Confirm(MPT_CFORMAT("The plugin \"{}\" has stopped working. OpenFMT and your song are not affected.\nDo you want to load the plugin again?")(m_Factory.libraryName.ToCString()), _T("Plugin")) == cnfYes)
			{
				if(Restart())
					m_reported = false;
				else
					Reporting::Error(MPT_CFORMAT("The plugin \"{}\" could not be loaded again.")(m_Factory.libraryName.ToCString()), _T("Plugin"));
			}
			return;
		}
		if(m_passKeys != m_passKeypressesToPlug)
		{
			m_passKeys = m_passKeypressesToPlug;
			Call(Command::PassKeys, {m_passKeys ? 1 : 0});
		}
		// Nothing is being played, but the plugin still has to know about its new parameters.
		if(GetTickCount() - m_lastExchange > 50)
			Exchange(0);
	}

	uint32 GetLatency() const override { return m_alive ? m_connection->shared->latency.load() : 0; }
	int GetNumInputChannels() const override { return m_info.inputs; }
	int GetNumOutputChannels() const override { return m_info.outputs; }
	bool CanRecieveMidiEvents() override { return m_info.receivesMidi != 0; }
	bool HasEditor() const override { return m_info.hasEditor != 0; }
	bool HasSidechainInput() const override { return m_info.hasSidechain != 0; }
	int GetAuxOutputChannels(size_t bus) const override { return bus < m_info.auxChannels.size() ? m_info.auxChannels[bus] : 0; }
	CString GetAuxOutputName(size_t bus) const override { return (CanRouteAuxOutput(bus) && bus < m_auxNames.size()) ? m_auxNames[bus] : CString(); }

	PlugParamIndex GetNumParameters() const override { return static_cast<PlugParamIndex>(m_parameters.size()); }
	PlugParamValue GetParameter(PlugParamIndex index) override { return index < m_parameters.size() ? m_values[index].value.load() : 0.0f; }
	void SetParameter(PlugParamIndex index, PlugParamValue value, PlayState *, CHANNELINDEX) override
	{
		if(index >= m_parameters.size() || !std::isfinite(value))
			return;
		Operation operation{Operation::SetParameter};
		operation.index = index;
		operation.value = std::clamp(value, 0.0f, 1.0f);
		Queue(operation);
	}
	void SlideParameter(PlugParamIndex index, PlugParamValue value, PlugParamValue from, PlugParamValue to, PlayState &, CHANNELINDEX) override
	{
		if(index >= m_parameters.size() || !std::isfinite(value) || !std::isfinite(from) || !std::isfinite(to))
			return;
		Operation operation{Operation::SlideParameter};
		operation.index = index;
		operation.value = std::clamp(value, 0.0f, 1.0f);
		operation.from = std::clamp(from, 0.0f, 1.0f);
		operation.to = std::clamp(to, 0.0f, 1.0f);
		Queue(operation);
	}
	CString GetParamName(PlugParamIndex index) override { return index < m_parameters.size() ? m_parameters[index].name : CString(); }
	CString GetParamLabel(PlugParamIndex index) override { return index < m_parameters.size() ? m_parameters[index].label : CString(); }
	CString GetDisplayOf(PlugParamIndex index, PlugParamValue value) override
	{
		CallResult reply;
		if(index >= m_parameters.size() || !Call(Command::GetDisplay, {static_cast<int32>(index)}, {}, &reply, value))
			return {};
		return mpt::ToCString(PayloadReader(mpt::as_span(reply.payload)).String());
	}

	bool SendMidi(mpt::const_byte_span data, CHANNELINDEX trackerChannel) override
	{
		Operation operation{Operation::Midi};
		if(!CanRecieveMidiEvents() || data.empty() || data.size() > operation.data.size())
			return false;
		operation.size = static_cast<uint8>(data.size());
		operation.channel = trackerChannel;
		std::copy(data.begin(), data.end(), operation.data.begin());
		Queue(operation);
		ResetSilence();
		return true;
	}
	void CutNotes(CHANNELINDEX trackerChannel) override
	{
		Operation operation{Operation::CutNotes};
		operation.channel = trackerChannel;
		Queue(operation);
	}
	void MoveNotes(CHANNELINDEX from, CHANNELINDEX to) override
	{
		Operation operation{Operation::MoveNotes};
		operation.channel = from;
		operation.index = to;
		Queue(operation);
	}
	void HardAllNotesOff() override
	{
		if(!CanRecieveMidiEvents())
			return;
		ResetMidiState(static_cast<uint8>(m_MidiCh.size()));
		Queue({Operation::AllNotesOff});
		if(theApp.InGuiThread())
			Exchange(0);
	}
	void NotifySongPlaying(bool playing) override
	{
		NativePlugin::NotifySongPlaying(playing);
		Operation operation{Operation::SongPlaying};
		operation.index = playing ? 1 : 0;
		Queue(operation);
	}

	void Resume() override
	{
		if(!m_isResumed)
			m_isResumed = ChangeState(Operation::Resume);
	}
	void Suspend() override
	{
		if(m_isResumed)
			ChangeState(Operation::Suspend);
		m_isResumed = false;
	}
	void PositionChanged() override
	{
		if(m_isResumed)
			ChangeState(Operation::PositionChanged);
	}

	bool ActivateSidechain(bool enabled) override { return Call(Command::ConfigureSidechain, {enabled ? 1 : 0}); }
	bool ActivateAuxOutput(size_t bus, bool enabled) override { return Call(Command::ConfigureAuxOutput, {static_cast<int32>(bus), enabled ? 1 : 0}); }

	bool ProcessAudio(uint32 frames) override
	{
		if(!frames || frames > MIXBUFFERSIZE || !m_isResumed || !m_alive)
			return false;
		auto &audio = m_connection->shared->audio;
		if(m_info.inputs)
		{
			for(int ch = 0; ch < 2; ch++)
				std::copy_n(m_mixBuffer.GetInputBuffer(ch), frames, audio.input[ch].data());
		}
		if(m_sidechain)
		{
			PrepareSidechain(frames);
			std::copy_n(m_sidechain->left.data(), frames, audio.sidechain[0].data());
			std::copy_n(m_sidechain->right.data(), frames, audio.sidechain[1].data());
		}
		if(!Exchange(frames) || !audio.processed)
			return false;
		for(int ch = 0; ch < 2; ch++)
			std::copy_n(audio.output[ch].data(), frames, m_mixBuffer.GetOutputBuffer(ch));
		for(size_t bus = 0; m_numAuxOutputs && bus < m_auxOutputs.size(); bus++)
		{
			if(!m_auxOutputs[bus])
				continue;
			std::copy_n(audio.aux[bus][0].data(), frames, m_auxOutputs[bus]->left.data());
			std::copy_n(audio.aux[bus][1].data(), frames, m_auxOutputs[bus]->right.data());
		}
		return true;
	}

	std::unique_ptr<PluginView> CreateView() override
	{
		CallResult reply;
		if(!Call(Command::CreateView, {}, {}, &reply))
			return nullptr;
		return std::make_unique<View>(*this, reply.args[0] != 0);
	}

	void SaveAllParameters() override
	{
		Exchange(0);
		CallResult reply;
		// Keep the last known state if the plugin is gone.
		if(!Call(Command::SaveState, {}, {}, &reply))
			return;
		std::vector<std::byte> data(reply.args[0]);
		for(size_t offset = 0; offset < data.size();)
		{
			if(!Call(Command::ReadData, {static_cast<int32>(offset)}, {}, &reply) || reply.payload.empty() || reply.payload.size() > data.size() - offset)
				return;
			std::copy(reply.payload.begin(), reply.payload.end(), data.begin() + offset);
			offset += reply.payload.size();
		}
		m_pMixStruct->pluginData = std::move(data);
		for(size_t i = 0; i < m_parameters.size(); i++)
			m_values[i].modified = false;
	}
	void RestoreAllParameters(int32) override
	{
		Exchange(0);
		if(!WriteState())
			return;
		for(size_t i = 0; i < m_parameters.size(); i++)
			m_values[i].modified = false;
		ReadValues();
	}
};


/////////////////////////////////////////////////////////////////////////////////
// Plugin side

bool isPluginHostProcess = false;

class PluginHost final : private NativePlugin::Listener
{
	Connection m_connection;
	Handle m_parent;
	HWND m_window = nullptr, m_container = nullptr, m_editor = nullptr;
	PluginTransport m_transport;
	std::unique_ptr<VSTPluginLib> m_factory;
	std::unique_ptr<CSoundFile> m_song;
	NativePlugin *m_plugin = nullptr;
	std::unique_ptr<PluginView> m_view;
	CSize m_viewSize{0, 0};
	int m_dpi = 96;
	bool m_passKeys = false;
	uint32 m_revision = 0;
	std::vector<std::byte> m_data;  // State that is being received
	// What the tracker knows about the parameters
	std::unique_ptr<std::atomic<float>[]> m_known;
	size_t m_numKnown = 0;
	std::atomic<uint32> m_sequence{0};

	bool Send(Event event)
	{
		auto &shared = *m_connection.shared;
		if(shared.eventWrite - shared.eventRead >= MaxEvents)
			return false;
		shared.events[shared.eventWrite % MaxEvents] = event;
		shared.eventWrite++;
		// The tracker looks for events when it is idle.
		PostThreadMessageW(shared.guiThread, WM_NULL, 0, 0);
		return true;
	}

	void ParameterEdited(PlugParamIndex index) override
	{
		if(index >= m_numKnown)
			return;
		const uint32 sequence = m_sequence;
		const float value = m_plugin->GetParameter(index);
		m_known[index] = value;
		Send({Event::ParameterEdited, index, sequence, value});
	}
	void StateChanged() override { Send({Event::StateChanged}); }
	void EditorRequested() override { Send({Event::EditorRequested}); }

	void SetNumKnown()
	{
		CriticalSection cs;
		const size_t count = m_plugin->GetNumParameters();
		m_known = std::make_unique<std::atomic<float>[]>(count);
		m_numKnown = count;
		for(size_t i = 0; i < count; i++)
			m_known[i] = m_plugin->GetParameter(static_cast<PlugParamIndex>(i));
	}

	void Publish()
	{
		if(!m_plugin)
			return;
		m_connection.shared->latency = m_plugin->GetLatency();
		if(m_revision != m_plugin->GetRevision())
		{
			m_revision = m_plugin->GetRevision();
			SetNumKnown();
			Send({Event::ParametersChanged});
			return;
		}
		for(size_t i = 0; i < m_numKnown; i++)
		{
			const uint32 sequence = m_sequence;
			const float value = m_plugin->GetParameter(static_cast<PlugParamIndex>(i)), known = m_known[i];
			if(value == known || (value != value && known != known))
				continue;
			if(!Send({Event::ParameterChanged, static_cast<uint32>(i), sequence, value}))
				return;
			m_known[i] = value;
		}
	}

	void ChangeState(Operation::Type type)
	{
		CriticalSection cs;
		switch(type)
		{
		case Operation::Resume: m_plugin->Resume(); break;
		case Operation::Suspend: m_plugin->Suspend(); break;
		case Operation::PositionChanged: m_plugin->PositionChanged(); break;
		default: break;
		}
	}

	void Apply(const Operation &operation)
	{
		switch(operation.type)
		{
		case Operation::SetParameter:
			m_plugin->SetParameter(operation.index, operation.value);
			if(operation.index < m_numKnown)
				m_known[operation.index] = operation.value;
			break;
		case Operation::SlideParameter:
			m_plugin->SlideParameter(operation.index, operation.value, operation.from, operation.to, m_song->m_PlayState, CHANNELINDEX_INVALID);
			if(operation.index < m_numKnown)
				m_known[operation.index] = operation.to;
			break;
		case Operation::Midi: m_plugin->SendMidi(mpt::as_span(operation.data).first(std::min<size_t>(operation.size, operation.data.size())), operation.channel); break;
		case Operation::CutNotes: m_plugin->CutNotes(operation.channel); break;
		case Operation::MoveNotes: m_plugin->MoveNotes(operation.channel, static_cast<CHANNELINDEX>(operation.index)); break;
		case Operation::SongPlaying: m_plugin->NotifySongPlaying(operation.index != 0); break;
		case Operation::AllNotesOff: m_plugin->HardAllNotesOff(); break;
		default: ChangeState(operation.type); break;
		}
		m_sequence = operation.sequence;
	}

	void HandleAudio()
	{
		CriticalSection cs;
		auto &audio = m_connection.shared->audio;
		const uint32 frames = std::min<uint32>(audio.frames, MIXBUFFERSIZE);
		// If there is nothing to render, the audio thread of the tracker may still be reading the previous result.
		if(frames)
			audio.processed = 0;
		if(!m_plugin)
			return;
		m_transport = audio.transport;
		for(uint32 i = 0; i < std::min(audio.numOperations, MaxOperations); i++)
			Apply(audio.operations[i]);
		if(!frames)
			return;
		if(m_plugin->GetNumInputChannels())
		{
			for(int ch = 0; ch < 2; ch++)
				std::copy_n(audio.input[ch].data(), frames, m_plugin->m_mixBuffer.GetInputBuffer(ch));
		}
		if(auto *sidechain = m_plugin->GetSidechain())
		{
			std::copy_n(audio.sidechain[0].data(), frames, sidechain->left.data());
			std::copy_n(audio.sidechain[1].data(), frames, sidechain->right.data());
		}
		if(!m_plugin->ProcessAudio(frames))
			return;
		for(int ch = 0; ch < 2; ch++)
			std::copy_n(m_plugin->m_mixBuffer.GetOutputBuffer(ch), frames, audio.output[ch].data());
		for(size_t bus = 0; m_plugin->HasRoutedAuxOutputs() && bus < audio.aux.size(); bus++)
		{
			if(const auto *buffer = m_plugin->GetAuxBuffer(bus))
			{
				std::copy_n(buffer->left.data(), frames, audio.aux[bus][0].data());
				std::copy_n(buffer->right.data(), frames, audio.aux[bus][1].data());
			}
		}
		audio.processed = 1;
	}

	void AudioThread()
	{
		DWORD task = 0;
		const HANDLE characteristics = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
		if(!characteristics)
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
		const HANDLE objects[] = {m_connection.audioRequest.get(), m_parent.get()};
		while(WaitForMultipleObjects(2, objects, FALSE, INFINITE) == WAIT_OBJECT_0)
		{
			HandleAudio();
			Signal(m_connection.audioDone.get());
		}
		// Without the tracker, there is nothing left to do.
		TerminateProcess(GetCurrentProcess(), 0);
	}

	bool Create(PayloadReader reader)
	{
		const auto id1 = reader.Value<int32>(), id2 = reader.Value<int32>();
		const auto shellID = reader.Value<uint32>();
		const auto cid = reader.Value<std::array<char, 16>>();
		const bool isInstrument = reader.Value<uint8>() != 0;
		m_transport = reader.Value<PluginTransport>();
		const auto path = mpt::PathString::FromNative(reader.String()), name = mpt::PathString::FromNative(reader.String());
		m_factory = std::make_unique<VSTPluginLib>(nullptr, false, path, name);
		m_factory->pluginId1 = id1;
		m_factory->pluginId2 = id2;
		m_factory->shellPluginID = shellID;
		m_factory->classID = cid;
		m_factory->isInstrument = isInstrument;
		m_song = std::make_unique<CSoundFile>();
		m_song->Create(MOD_TYPE_MPT, 4);
		MixerSettings mixer = m_song->m_MixerSettings;
		mixer.gdwMixingFreq = m_transport.sampleRate;
		m_song->SetMixerSettings(mixer);
		auto &slot = m_song->m_MixPlugins[0];
		IMixPlugin *plugin = CreateNativePlugin(*m_factory, *m_song, slot);
		if(!plugin)
			return false;
		CriticalSection cs;
		m_plugin = static_cast<NativePlugin *>(plugin);
		slot.pMixPlugin = plugin;
		m_plugin->SetRemote(*this, m_transport);
		m_revision = m_plugin->GetRevision();
		SetNumKnown();
		return true;
	}

	void DetachView()
	{
		if(auto view = std::exchange(m_view, nullptr))
			view->Detach();
#ifdef _WIN32
		if(m_container)
			DestroyWindow(m_container);
#endif
		m_container = nullptr;
		m_editor = nullptr;
	}

	bool ResizeView(CSize size)
	{
		if(!m_view || !m_container || !PluginView::ValidSize(size.cx, size.cy))
			return false;
		if(size == m_viewSize)
			return true;
		m_viewSize = size;
#ifdef _WIN32
		SetWindowPos(m_container, nullptr, 0, 0, size.cx, size.cy, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
#endif
		m_view->SetSize(size);
		return true;
	}

	bool AttachView(HWND parent, HWND editor, std::array<int32, 4> &args)
	{
		if(!m_view || m_container)
			return false;
#ifdef _WIN32
		uint32 serverWindow = 0;
		if(GetRelay())
		{
			m_container = WineRelay::CreateOuterWindow(WindowClass, serverWindow);
			args[2] = static_cast<int32>(serverWindow);
			args[3] = static_cast<int32>(HandleToLong(m_container));
		} else
			m_container = CreateWindowExW(WS_EX_NOPARENTNOTIFY, WindowClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 100, 100, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
#else
		m_container = parent;  // Windows of the X server may contain those of any program.
#endif
		if(!m_container)
			return false;
		m_editor = editor;
		m_viewSize = {0, 0};
		m_view->onResize = [this](CSize size)
		{
			// Do not report a size that has just been set by the tracker, as both sides would keep correcting each other.
			if(size == m_viewSize)
				return true;
			if(!ResizeView(size))
				return false;
			Send({Event::ViewResized, 0, 0, 0.0f, size.cx, size.cy});
			return true;
		};
		CSize size;
		if(!m_view->Attach(m_container) || !m_view->GetSize(size))
			return false;
		ResizeView(size);
		args[0] = size.cx;
		args[1] = size.cy;
		return true;
	}

	int32 HandleCommand(CommandBlock &block)
	{
		const auto payload = mpt::const_byte_span(block.payload.data(), std::min(block.size, PayloadSize));
		const auto command = block.command;
		if(command == Command::Create)
		{
			// Keep the string data, as the block is used for the answer.
			const std::vector<std::byte> data(payload.begin(), payload.end());
			block.size = 0;
			return Create(PayloadReader(mpt::as_span(data))) ? 1 : 0;
		}
		if(!m_plugin)
			return 0;
		if(command == Command::State && payload.size() >= sizeof(PluginTransport))
		{
			CriticalSection cs;
			m_transport = PayloadReader(payload).Value<PluginTransport>();
		}
		if(command == Command::WriteData)
		{
			const size_t offset = block.args[0], total = block.args[1];
			if(!offset)
				m_data.assign(total, std::byte{0});
			if(offset > m_data.size() || payload.size() > m_data.size() - offset)
				return 0;
			std::copy(payload.begin(), payload.end(), m_data.begin() + offset);
			block.size = 0;
			return 1;
		}
		PayloadWriter writer(block);
		auto &pluginData = m_song->m_MixPlugins[0].pluginData;
		switch(command)
		{
		case Command::Quit:
			PostQuitMessage(0);
			return 1;
		case Command::GetInfo:
		{
			PluginInfo info{};
			info.inputs = m_plugin->GetNumInputChannels();
			info.outputs = m_plugin->GetNumOutputChannels();
			info.numParameters = static_cast<int32>(m_plugin->GetNumParameters());
			info.receivesMidi = m_plugin->CanRecieveMidiEvents();
			info.hasEditor = m_plugin->HasEditor();
			info.hasSidechain = m_plugin->HasSidechainInput();
			for(size_t bus = 0; bus < info.auxChannels.size(); bus++)
				info.auxChannels[bus] = m_plugin->CanRouteAuxOutput(bus) ? static_cast<uint8>(m_plugin->GetAuxOutputChannels(bus)) : 0;
			writer.Value(info);
			return 1;
		}
		case Command::GetParameters:
		{
			int32 count = 0;
			for(auto index = static_cast<PlugParamIndex>(block.args[0]); index < m_plugin->GetNumParameters(); index++)
			{
				const std::wstring name = mpt::ToWide(m_plugin->GetParamName(index)), label = mpt::ToWide(m_plugin->GetParamLabel(index));
				if(!writer.Fits((name.size() + label.size()) * sizeof(wchar_t) + 2 * sizeof(uint32)))
					break;
				writer.String(name);
				writer.String(label);
				count++;
			}
			return count;
		}
		case Command::GetValues:
			for(PlugParamIndex index = 0; index < m_plugin->GetNumParameters(); index++)
				writer.Value(m_plugin->GetParameter(index));
			return 1;
		case Command::GetDisplay:
			writer.String(mpt::ToWide(m_plugin->GetDisplayOf(block.args[0], block.value)));
			return 1;
		case Command::GetAuxOutputName:
			writer.String(mpt::ToWide(m_plugin->GetAuxOutputName(block.args[0])));
			return 1;
		case Command::State:
			ChangeState(static_cast<Operation::Type>(block.args[0]));
			return m_plugin->IsResumed() ? 1 : 0;
		case Command::ConfigureSidechain:
		{
			CriticalSection cs;
			return m_plugin->ConfigureSidechain(block.args[0] != 0) ? 1 : 0;
		}
		case Command::ConfigureAuxOutput:
		{
			CriticalSection cs;
			return m_plugin->ConfigureAuxOutput(block.args[0], block.args[1] != 0) ? 1 : 0;
		}
		case Command::SaveState:
			m_plugin->SaveAllParameters();
			block.args[0] = static_cast<int32>(pluginData.size());
			return 1;
		case Command::ReadData:
		{
			const size_t offset = block.args[0];
			if(offset > pluginData.size())
				return 0;
			writer.Raw(pluginData.data() + offset, std::min<size_t>(pluginData.size() - offset, PayloadSize));
			return 1;
		}
		case Command::RestoreState:
			pluginData = std::move(m_data);
			m_data.clear();
			m_plugin->RestoreAllParameters(0);
			SetNumKnown();
			return 1;
		case Command::CreateView:
			DetachView();
			m_view = m_plugin->CreateView();
			if(!m_view)
				return 0;
			block.args[0] = m_view->CanResize() ? 1 : 0;
			return 1;
		case Command::AttachView:
			if(AttachView(static_cast<HWND>(LongToHandle(block.args[0])), static_cast<HWND>(LongToHandle(block.args[1])), block.args))
				return 1;
			DetachView();
			return 0;
		case Command::DetachView:
			DetachView();
			return 1;
		case Command::ResizeView:
			return ResizeView({block.args[0], block.args[1]}) ? 1 : 0;
		case Command::ConstrainView:
		{
			CSize size(block.args[0], block.args[1]);
			if(!m_view || !m_view->Constrain(size))
				return 0;
			block.args[0] = size.cx;
			block.args[1] = size.cy;
			return 1;
		}
		case Command::SetViewDpi:
			if(m_view)
				m_view->SetDpi(block.args[0]);
			return 1;
		case Command::PassKeys:
			m_passKeys = block.args[0] != 0;
			return 1;
		default:
			return 0;
		}
	}

	void OnCommand()
	{
		auto &block = m_connection.shared->command;
		block.result = HandleCommand(block);
		if(m_plugin)
			m_connection.shared->latency = m_plugin->GetLatency();
		Signal(m_connection.commandDone.get());
	}

	static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		auto *host = reinterpret_cast<PluginHost *>(GetWindowLongPtrW(window, GWLP_USERDATA));
		if(host && message == WM_BRIDGE_COMMAND)
		{
			host->OnCommand();
			return 0;
		}
		if(host && message == WM_TIMER && wParam == IdleTimer)
		{
			if(host->m_plugin)
				host->m_plugin->Idle();
			host->Publish();
			return 0;
		}
		return DefWindowProcW(window, message, wParam, lParam);
	}

	// Let the tracker handle its keyboard shortcuts while the plugin's window is active
	bool HandleKey(const MSG &msg) const
	{
		if(m_passKeys || !m_editor || (msg.hwnd != m_container && !IsChild(m_container, msg.hwnd)))
			return false;
		if(msg.message != WM_KEYDOWN && msg.message != WM_KEYUP && msg.message != WM_SYSKEYDOWN && msg.message != WM_SYSKEYUP)
			return false;
#ifdef _WIN32
		if(auto *relay = GetRelay())
			return relay->Send(m_editor, WM_MOD_BRIDGE_KEYFIRST + msg.message - WM_KEYFIRST, msg.wParam, msg.lParam) != 0;
#endif
		DWORD_PTR handled = 0;
		return SendMessageTimeoutW(m_editor, WM_MOD_BRIDGE_KEYFIRST + msg.message - WM_KEYFIRST, msg.wParam, msg.lParam, SMTO_ABORTIFHUNG, 500, &handled) && handled;
	}

public:
	static constexpr const wchar_t *WindowClass = L"OpenFMTPluginHost";

	int Run(const std::wstring &name, DWORD parent)
	{
#ifdef _WIN32
		if(const auto *relay = GetRelay())
			m_parent.reset(relay->Tracker());
		else
#endif
			m_parent.reset(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent));
		if(!m_parent || !m_connection.Open(name, false))
			return 1;
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		if(const auto user32 = GetModuleHandleW(L"user32.dll"))
		{
			// The plugin's window becomes a part of the tracker's window.
			const auto getContext = reinterpret_cast<HANDLE(WINAPI *)(HANDLE)>(GetProcAddress(user32, "GetDpiAwarenessContextForProcess"));
			const auto setContext = reinterpret_cast<BOOL(WINAPI *)(HANDLE)>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
			if(getContext && setContext && !m_connection.commandRequest)
				setContext(getContext(m_parent.get()));
		}
		const HRESULT initialized = OleInitialize(nullptr);

		WNDCLASSEXW windowClass{};
		windowClass.cbSize = sizeof(windowClass);
		windowClass.lpfnWndProc = WindowProc;
		windowClass.hInstance = GetModuleHandleW(nullptr);
		windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		windowClass.lpszClassName = WindowClass;
		RegisterClassExW(&windowClass);
		m_window = CreateWindowExW(0, WindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, windowClass.hInstance, nullptr);
		if(!m_window)
			return 1;
		SetWindowLongPtrW(m_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
		SetTimer(m_window, IdleTimer, 15, nullptr);
		m_connection.shared->window = static_cast<uint32>(HandleToLong(m_window));

		std::thread([this] { AudioThread(); }).detach();
		if(m_connection.commandRequest)
		{
			std::thread([this]
			{
				while(WaitForSingleObject(m_connection.commandRequest.get(), INFINITE) == WAIT_OBJECT_0)
					PostMessageW(m_window, WM_BRIDGE_COMMAND, 0, 0);
			}).detach();
		}
		Signal(m_connection.commandDone.get());

		MSG msg;
		while(GetMessageW(&msg, nullptr, 0, 0) > 0)
		{
			if(HandleKey(msg))
				continue;
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}

		KillTimer(m_window, IdleTimer);
		DetachView();
		NativePlugin *plugin;
		{
			CriticalSection cs;
			plugin = std::exchange(m_plugin, nullptr);
		}
		if(plugin)
		{
			plugin->Suspend();
			plugin->Release();
		}
		if(SUCCEEDED(initialized))
			OleUninitialize();
		return 0;
	}
};

}  // namespace


bool IsPluginHostProcess()
{
	return isPluginHostProcess;
}


IMixPlugin *CreateBridgedPlugin(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
{
	return BridgedPlugin::CreateInstance(factory, song, slot);
}


bool RunPluginHostCommand()
{
	int count = 0;
	const auto args = CommandLineToArgvW(GetCommandLineW(), &count);
	if(!args)
		return false;
	isPluginHostProcess = count == 4 && std::wstring_view(args[1]) == HostCommand;
	int result = 0;
	if(isPluginHostProcess)
	{
		const std::wstring name = args[2];
		const DWORD parent = wcstoul(args[3], nullptr, 10);
		theApp.InitPluginHost();
		// Threads of the plugin may still be running when the process ends, so nothing is cleaned up.
		auto *host = new PluginHost;
		result = host->Run(name, parent);
	}
	LocalFree(args);
	if(isPluginHostProcess)
		TerminateProcess(GetCurrentProcess(), result);
	return false;
}

OPENMPT_NAMESPACE_END

#endif // OPENFMT_WITH_VST3
