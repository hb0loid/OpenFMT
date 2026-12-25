/*
 * ClapPlugin.cpp
 * --------------
 * Purpose: Hosting of CLAP plugins.
 * Notes  : x64 tracker only.
 *          CLAP distinguishes between a main thread, which is always our GUI thread, and an audio thread, which is whoever holds the
 *          critical section and has announced itself using AudioScope. Anything that has to be done by the main thread but is
 *          requested elsewhere has to wait for the next call of Idle.
 */

#include "stdafx.h"
#include "NativePlugin.h"

#ifdef OPENFMT_WITH_VST3

#include "../../misc/mptOSException.h"
#include "../../mptrack/ExceptionHandler.h"
#include "../../mptrack/Mptrack.h"
#include "../../mptrack/OpenFMTVersion.h"
#include "../AudioCriticalSection.h"
#include "../Sndfile.h"

#include <map>
#include <unordered_map>

#include "clap/entry.h"
#include "clap/events.h"
#include "clap/ext/audio-ports-activation.h"
#include "clap/ext/audio-ports.h"
#include "clap/ext/gui.h"
#include "clap/ext/latency.h"
#include "clap/ext/log.h"
#include "clap/ext/note-ports.h"
#include "clap/ext/params.h"
#include "clap/ext/state.h"
#include "clap/ext/thread-check.h"
#include "clap/ext/timer-support.h"
#include "clap/factory/plugin-factory.h"
#include "clap/plugin-features.h"
#include "clap/process.h"
#include "clap/stream.h"

#ifndef _WIN32
#include "clap/ext/posix-fd-support.h"
#include "../../shell/linux/events.h"
#endif

OPENMPT_NAMESPACE_BEGIN

namespace
{

using ClassID = decltype(VSTPluginLib::classID);

#ifdef _WIN32
constexpr const char *WindowApi = CLAP_WINDOW_API_WIN32;
#else
constexpr const char *WindowApi = CLAP_WINDOW_API_X11;
#endif

constexpr size_t MaxStateSize = 64 * 1024 * 1024;
constexpr uint32 MaxPorts = 64, MaxChannels = 64, MaxParameters = 32768;

// IDs of CLAP plugins are text of any length.
ClassID HashPluginID(std::string_view text)
{
	uint64 a = 0xCBF29CE484222325u, b = 0x6C62272E07BB0142u;
	for(char c : text)
	{
		a = (a ^ static_cast<uint8>(c)) * 0x100000001B3u;
		b = (b ^ static_cast<uint8>(c)) * 0x100000001B3u;
	}
	uint64le parts[2];
	parts[0] = a;
	parts[1] = b;
	ClassID id{};
	static_assert(sizeof(parts) == sizeof(id));
	std::memcpy(id.data(), parts, sizeof(id));
	return id;
}


CString ToText(const char *text)
{
	return text ? mpt::ToCString(mpt::Charset::UTF8, text) : CString();
}


template <size_t size>
CString ToText(const char (&text)[size])
{
	return mpt::ToCString(mpt::Charset::UTF8, std::string(text, strnlen(text, size)));
}


// Calls something that is known to fail badly in some plugins
template <typename Call>
bool TryCall(const Call &call)
{
	bool success = false;
	if(Windows::SEH::TryOrError([&] { success = call(); }))
	{
		ExceptionHandler::TaintProcess(ExceptionHandler::TaintReason::Plugin);
		return false;
	}
	return success;
}


// A loaded file. It is shared by all of its plugins, as it may only be initialized once.
class ClapModule
{
	HMODULE m_handle = nullptr;
	const clap_plugin_entry_t *m_entry = nullptr;

	static std::map<std::wstring, std::weak_ptr<ClapModule>> &Modules()
	{
		static std::map<std::wstring, std::weak_ptr<ClapModule>> modules;
		return modules;
	}

public:
	const clap_plugin_factory_t *factory = nullptr;

	explicit ClapModule(const mpt::PathString &path)
	{
		m_handle = LoadLibraryExW(path.AsNative().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		if(!m_handle)
			return;
		const auto entry = reinterpret_cast<const clap_plugin_entry_t *>(GetProcAddress(m_handle, "clap_entry"));
		if(!entry || !clap_version_is_compatible(entry->clap_version) || !entry->init(path.ToUTF8().c_str()))
			return;
		m_entry = entry;
		factory = static_cast<const clap_plugin_factory_t *>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
	}
	ClapModule(const ClapModule &) = delete;
	ClapModule &operator=(const ClapModule &) = delete;
	~ClapModule()
	{
		if(m_entry)
			m_entry->deinit();
		if(m_handle)
			FreeLibrary(m_handle);
	}

	static std::shared_ptr<ClapModule> Get(const mpt::PathString &path)
	{
		auto &known = Modules()[path.AsNative()];
		auto module = known.lock();
		if(!module)
		{
			module = std::make_shared<ClapModule>(path);
			known = module;
		}
		return module;
	}

	const clap_plugin_descriptor_t *Find(const ClassID &id) const
	{
		const uint32 count = factory ? factory->get_plugin_count(factory) : 0;
		for(uint32 i = 0; i < count; i++)
		{
			const auto *descriptor = factory->get_plugin_descriptor(factory, i);
			if(descriptor && descriptor->id && HashPluginID(descriptor->id) == id)
				return descriptor;
		}
		return nullptr;
	}
};


// Events for the plugin, sorted by time
class EventList
{
	union Event
	{
		clap_event_header_t header;
		clap_event_note_t note;
		clap_event_note_expression_t expression;
		clap_event_param_value_t param;
		clap_event_midi_t midi;
	};
	std::vector<Event> m_events;
	clap_input_events_t m_interface{this, &EventList::Size, &EventList::Get};

	static uint32_t CLAP_ABI Size(const clap_input_events_t *list) { return static_cast<uint32_t>(static_cast<const EventList *>(list->ctx)->m_events.size()); }
	static const clap_event_header_t *CLAP_ABI Get(const clap_input_events_t *list, uint32_t index)
	{
		const auto &events = static_cast<const EventList *>(list->ctx)->m_events;
		return index < events.size() ? &events[index].header : nullptr;
	}

public:
	EventList() = default;
	EventList(const EventList &) = delete;
	EventList &operator=(const EventList &) = delete;

	const clap_input_events_t *Interface() const { return &m_interface; }
	void Reserve(size_t size) { m_events.reserve(size); }
	void Clear() { m_events.clear(); }
	size_t Size() const { return m_events.size(); }
	// Remaining capacity that can be used without allocating memory
	size_t Room() const { return m_events.capacity() - m_events.size(); }

	template <typename T>
	bool Add(T event, uint16 type, uint32 time = 0, uint32 flags = 0)
	{
		static_assert(sizeof(T) <= sizeof(Event) && std::is_trivially_copyable_v<T>);
		if(!Room())
			return false;
		event.header = {sizeof(T), time, CLAP_CORE_EVENT_SPACE_ID, type, flags};
		Event stored{};
		std::memcpy(&stored, &event, sizeof(event));
		m_events.push_back(stored);
		return true;
	}

	void Append(const EventList &other)
	{
		m_events.insert(m_events.end(), other.m_events.begin(), other.m_events.begin() + std::min(other.m_events.size(), Room()));
	}

	// Restores the order after events have been added at different times, starting with the event at the given index
	void SortFrom(size_t first)
	{
		// The order of simultaneous events of the same parameter does not matter, as there is only one of them.
		std::sort(m_events.begin() + first, m_events.end(), [](const Event &a, const Event &b) { return a.header.time < b.header.time; });
	}

	template <typename Predicate>
	void EraseIf(Predicate predicate)
	{
		std::erase_if(m_events, [&](const Event &event) { return predicate(event.header); });
	}
};


class ClapPlugin final : public NativePlugin
{
	/////////////////////////////////////////////////////////////////////////
	// What the plugin sees of us

	struct Host
	{
		clap_host_t clap{};
		ClapPlugin *plugin = nullptr;
	};
	std::unique_ptr<Host> m_host = std::make_unique<Host>();

	static ClapPlugin *Self(const clap_host_t *host) { return host ? static_cast<const Host *>(host->host_data)->plugin : nullptr; }
	// Many functions may only be called by the main thread. Be safe if a plugin does not care.
	static ClapPlugin *MainSelf(const clap_host_t *host) { return theApp.InGuiThread() ? Self(host) : nullptr; }

	static const void *CLAP_ABI HostGetExtension(const clap_host_t *, const char *id)
	{
		static constexpr clap_host_thread_check_t threadCheck{
			[](const clap_host_t *) { return theApp.InGuiThread(); },
			[](const clap_host_t *host) { return audioThreadOf && audioThreadOf == Self(host); }};
		static constexpr clap_host_log_t log{&HostLog};
		static constexpr clap_host_params_t params{&HostParamsRescan, &HostParamsClear, [](const clap_host_t *host) { if(auto *self = Self(host)) self->m_flushRequested = true; }};
		static constexpr clap_host_state_t state{[](const clap_host_t *host) { if(auto *self = MainSelf(host); self && self->m_ready) self->StateChanged(); }};
		// The latency is always read after the plugin has been activated.
		static constexpr clap_host_latency_t latency{[](const clap_host_t *) {}};
		static constexpr clap_host_audio_ports_t audioPorts{
			[](const clap_host_t *, uint32_t flag) { return flag != 0; },
			[](const clap_host_t *host, uint32_t flags) { if(auto *self = Self(host); self && (flags & ~CLAP_AUDIO_PORTS_RESCAN_NAMES)) self->m_rescanPorts = true; }};
		static constexpr clap_host_note_ports_t notePorts{
			[](const clap_host_t *) -> uint32_t { return CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI; },
			[](const clap_host_t *host, uint32_t) { if(auto *self = Self(host)) self->m_rescanPorts = true; }};
		static constexpr clap_host_timer_support_t timerSupport{&HostRegisterTimer, &HostUnregisterTimer};
#ifndef _WIN32
		static constexpr clap_host_posix_fd_support_t fileSupport{&HostRegisterFile, &HostModifyFile, &HostUnregisterFile};
#endif
		static constexpr clap_host_gui_t gui{
			[](const clap_host_t *) {},
			&HostRequestResize,
			[](const clap_host_t *host) { if(auto *self = Self(host)) self->EditorRequested(); return true; },
			[](const clap_host_t *) { return false; },
			[](const clap_host_t *, bool) {}};
		static constexpr struct { const char *id; const void *extension; } extensions[] = {
			{CLAP_EXT_THREAD_CHECK, &threadCheck},
			{CLAP_EXT_LOG, &log},
			{CLAP_EXT_PARAMS, &params},
			{CLAP_EXT_STATE, &state},
			{CLAP_EXT_LATENCY, &latency},
			{CLAP_EXT_AUDIO_PORTS, &audioPorts},
			{CLAP_EXT_NOTE_PORTS, &notePorts},
			{CLAP_EXT_TIMER_SUPPORT, &timerSupport},
#ifndef _WIN32
			{CLAP_EXT_POSIX_FD_SUPPORT, &fileSupport},
#endif
			{CLAP_EXT_GUI, &gui},
		};
		for(const auto &known : extensions)
			if(id && !std::strcmp(id, known.id))
				return known.extension;
		return nullptr;
	}

	static void CLAP_ABI HostLog(const clap_host_t *host, clap_log_severity severity, const char *text)
	{
		const auto *self = Self(host);
		if(!self || severity < CLAP_LOG_WARNING)
			return;
		MPT_LOG_GLOBAL(severity == CLAP_LOG_WARNING ? LogWarning : LogError, "CLAP", MPT_UFORMAT("{}: {}")(self->m_Factory.libraryName, mpt::ToUnicode(mpt::Charset::UTF8, text ? text : "")));
	}

	static void CLAP_ABI HostParamsRescan(const clap_host_t *host, clap_param_rescan_flags flags)
	{
		auto *self = Self(host);
		if(!self || !self->m_ready)
			return;
		if(flags & (CLAP_PARAM_RESCAN_INFO | CLAP_PARAM_RESCAN_ALL))
			self->m_rescanParameters = true;
		// The plugin may still be in the middle of its own call.
		if(flags & (CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_ALL))
			self->m_rescanValues = true;
	}

	static void CLAP_ABI HostParamsClear(const clap_host_t *host, clap_id id, clap_param_clear_flags)
	{
		auto *self = MainSelf(host);
		if(!self)
			return;
		CriticalSection lock;
		if(const auto index = self->m_parameterIndex.find(id); index != self->m_parameterIndex.end())
			std::erase_if(self->m_ramps, [&](const Ramp &ramp) { return ramp.index == index->second; });
	}

	static bool CLAP_ABI HostRequestResize(const clap_host_t *host, uint32_t width, uint32_t height)
	{
		auto *self = Self(host);
		if(!self || !self->m_view || !PluginView::ValidSize(width, height))
			return false;
		const CSize size(static_cast<int>(width), static_cast<int>(height));
		if(theApp.InGuiThread())
			return self->m_view->Resize(size);
		self->m_requestedSize = (static_cast<uint64>(width) << 32) | height;
		return true;
	}


	/////////////////////////////////////////////////////////////////////////
	// Timers

	struct Timer
	{
		ClapPlugin *plugin;
		clap_id id;
	};
	static inline std::map<UINT_PTR, Timer> timers;
	static inline clap_id nextTimer = 0;

	static bool CLAP_ABI HostRegisterTimer(const clap_host_t *host, uint32_t period, clap_id *id)
	{
		auto *self = MainSelf(host);
		if(!self || !id)
			return false;
		const auto handle = SetTimer(nullptr, 0, std::clamp(period, uint32_t(USER_TIMER_MINIMUM), uint32_t(USER_TIMER_MAXIMUM)), [](HWND, UINT, UINT_PTR elapsed, DWORD)
		{
			const auto timer = timers.find(elapsed);
			if(timer == timers.end())
				return;
			// The timer may be removed by the plugin.
			const auto [plugin, timerID] = timer->second;
			if(plugin->m_timerSupport && plugin->m_ready)
				plugin->m_timerSupport->on_timer(plugin->m_plugin, timerID);
		});
		if(!handle)
			return false;
		*id = nextTimer++;
		timers[handle] = {self, *id};
		return true;
	}

	static bool CLAP_ABI HostUnregisterTimer(const clap_host_t *host, clap_id id)
	{
		auto *self = MainSelf(host);
		return self && self->RemoveTimers([id](const Timer &timer) { return timer.id == id; });
	}

	template <typename Predicate>
	bool RemoveTimers(Predicate predicate)
	{
		return std::erase_if(timers, [&](const auto &entry)
		{
			if(entry.second.plugin != this || !predicate(entry.second))
				return false;
			KillTimer(nullptr, entry.first);
			return true;
		}) != 0;
	}


#ifndef _WIN32
	/////////////////////////////////////////////////////////////////////////
	// Files, usually the connection to the X server

	std::map<int, int> m_files;  // File -> number of the watch
	const clap_plugin_posix_fd_support_t *m_fileSupport = nullptr;

	static bool CLAP_ABI HostRegisterFile(const clap_host_t *host, int file, clap_posix_fd_flags_t flags)
	{
		auto *self = MainSelf(host);
		if(!self || file < 0 || self->m_files.count(file))
			return false;
		static_assert(CLAP_POSIX_FD_READ == qs::FileRead && CLAP_POSIX_FD_WRITE == qs::FileWrite && CLAP_POSIX_FD_ERROR == qs::FileError);
		self->m_files[file] = qs::WatchFile(file, flags, [self, file](unsigned events)
		{
			if(self->m_fileSupport && self->m_ready)
				self->m_fileSupport->on_fd(self->m_plugin, file, events);
		});
		return true;
	}

	static bool CLAP_ABI HostUnregisterFile(const clap_host_t *host, int file)
	{
		auto *self = MainSelf(host);
		const auto known = self ? self->m_files.find(file) : decltype(m_files)::iterator{};
		if(!self || known == self->m_files.end())
			return false;
		qs::StopWatching(known->second);
		self->m_files.erase(known);
		return true;
	}

	static bool CLAP_ABI HostModifyFile(const clap_host_t *host, int file, clap_posix_fd_flags_t flags)
	{
		return HostUnregisterFile(host, file) && HostRegisterFile(host, file, flags);
	}
#endif

	void RemoveWatches()
	{
		RemoveTimers([](const Timer &) { return true; });
#ifndef _WIN32
		for(const auto &[file, watch] : m_files)
			qs::StopWatching(watch);
		m_files.clear();
#endif
	}


	/////////////////////////////////////////////////////////////////////////
	// Threads

	static inline thread_local const ClapPlugin *audioThreadOf = nullptr;

	// This thread acts as the plugin's audio thread. It has to own the critical section.
	class AudioScope
	{
		const ClapPlugin *m_previous;
	public:
		explicit AudioScope(const ClapPlugin &plugin) : m_previous(std::exchange(audioThreadOf, &plugin)) {}
		~AudioScope() { audioThreadOf = m_previous; }
		AudioScope(const AudioScope &) = delete;
		AudioScope &operator=(const AudioScope &) = delete;
	};


	/////////////////////////////////////////////////////////////////////////
	// Editor

	class View final : public PluginView
	{
		ClapPlugin &m_owner;
		CSize m_size{0, 0};
		bool m_created = true, m_constraining = false;

	public:
		explicit View(ClapPlugin &owner) : m_owner(owner) { m_owner.m_view = this; m_owner.m_viewUsed = true; }
		~View() override
		{
			Detach();
			if(m_owner.m_view == this)
				m_owner.m_view = nullptr;
		}

		bool Attach(HWND parent) override
		{
			clap_window_t window{};
			window.api = WindowApi;
#ifdef _WIN32
			window.win32 = parent;
#else
			window.x11 = reinterpret_cast<clap_xwnd>(parent);
#endif
			if(!m_created || !m_owner.m_gui->set_parent(m_owner.m_plugin, &window))
				return false;
			// Some plugins are visible anyway and do not support this.
			m_owner.m_gui->show(m_owner.m_plugin);
			return true;
		}

		void Detach() override
		{
			if(!std::exchange(m_created, false))
				return;
			m_owner.m_gui->hide(m_owner.m_plugin);
			m_owner.m_gui->destroy(m_owner.m_plugin);
		}

		bool GetSize(CSize &size) override
		{
			uint32_t width = 0, height = 0;
			if(!m_created || !m_owner.m_gui->get_size(m_owner.m_plugin, &width, &height) || !ValidSize(width, height))
				return false;
			size = m_size = {static_cast<int>(width), static_cast<int>(height)};
			return true;
		}

		bool CanResize() override { return m_created && m_owner.m_gui->can_resize(m_owner.m_plugin); }

		bool Constrain(CSize &size) override
		{
			auto width = static_cast<uint32_t>(size.cx), height = static_cast<uint32_t>(size.cy);
			if(!CanResize())
				return false;
			m_constraining = true;
			const bool valid = m_owner.m_gui->adjust_size(m_owner.m_plugin, &width, &height) && ValidSize(width, height);
			// This is only a question, but some plugins take it as an order.
			uint32_t currentWidth = 0, currentHeight = 0;
			if(m_size.cx && m_owner.m_gui->get_size(m_owner.m_plugin, &currentWidth, &currentHeight) && CSize(static_cast<int>(currentWidth), static_cast<int>(currentHeight)) != m_size)
				m_owner.m_gui->set_size(m_owner.m_plugin, m_size.cx, m_size.cy);
			m_constraining = false;
			if(!valid)
				return false;
			size = {static_cast<int>(width), static_cast<int>(height)};
			return true;
		}

		void SetSize(CSize size) override
		{
			if(size == m_size || !CanResize())
				return;
			m_size = size;
			m_owner.m_gui->set_size(m_owner.m_plugin, size.cx, size.cy);
		}

		void SetDpi(int dpi) override
		{
			if(m_created)
				m_owner.m_gui->set_scale(m_owner.m_plugin, dpi / 96.0);
		}

		// The plugin already has this size if it is accepted, so it does not have to be told about it.
		bool Resize(CSize size)
		{
			if(m_constraining)
				return false;
			if(size == m_size)
				return true;
			const auto previous = std::exchange(m_size, size);
			if(onResize && onResize(size))
				return true;
			m_size = previous;
			return false;
		}
	};
	friend class View;


	/////////////////////////////////////////////////////////////////////////
	// Audio

	struct Port
	{
		uint32 channels = 0;
		CString name;
		std::vector<float> samples;  // MIXBUFFERSIZE for each channel
		std::vector<float *> pointers;

		float *Channel(uint32 channel) { return pointers[channel]; }
	};

	struct Ports
	{
		std::vector<Port> ports;
		std::vector<clap_audio_buffer_t> buffers;
		int32 main = -1, sidechain = -1;

		clap_audio_buffer_t *Prepare()
		{
			for(size_t i = 0; i < ports.size(); i++)
				buffers[i] = {ports[i].pointers.data(), nullptr, ports[i].channels, 0, 0};
			return buffers.empty() ? nullptr : buffers.data();
		}
	};

	// Automatable parameters come first, followed by the ones that only have a meaning for the plugin itself.
	struct Parameter
	{
		clap_id id;
		clap_param_info_flags flags;
		void *cookie;
		double low, high;
		CString name, module;

		double ToPlain(double value) const
		{
			value = low + std::clamp(value, 0.0, 1.0) * (high - low);
			return (flags & CLAP_PARAM_IS_STEPPED) ? std::round(value) : value;
		}
		float FromPlain(double value) const
		{
			return high > low ? static_cast<float>(std::clamp((value - low) / (high - low), 0.0, 1.0)) : 0.0f;
		}
		bool IsReadOnly() const { return (flags & CLAP_PARAM_IS_READONLY) != 0; }
		bool IsVisible() const { return (flags & CLAP_PARAM_IS_AUTOMATABLE) && !(flags & (CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_READONLY)); }
	};

	struct ParameterValue
	{
		std::atomic<float> value{0.0f};
		std::atomic<float> pending{-1.0f};  // Value that the plugin does not know yet
		std::atomic<bool> edited{false};    // The plugin has changed the value itself
	};

	// Parameters that move during the current tick, only used by the audio thread.
	struct Ramp
	{
		PlugParamIndex index;
		float from, to;
		uint32 position, length;  // In samples. The length is only known once the tick is being rendered.
	};
	// Distance between two values of a moving parameter
	static constexpr uint32 RampStep = 32;
	static constexpr size_t MaxRamps = 256, MaxNotes = 1024, MaxNoteEvents = 4096;

	struct Note
	{
		int32 id;
		CHANNELINDEX trackerChannel;
		uint8 channel, key;
	};

	std::shared_ptr<ClapModule> m_module;
	const clap_plugin_t *m_plugin = nullptr;
	const clap_plugin_params_t *m_params = nullptr;
	const clap_plugin_state_t *m_state = nullptr;
	const clap_plugin_latency_t *m_latencyInfo = nullptr;
	const clap_plugin_audio_ports_t *m_audioPorts = nullptr;
	const clap_plugin_audio_ports_activation_t *m_portActivation = nullptr;
	const clap_plugin_note_ports_t *m_notePorts = nullptr;
	const clap_plugin_timer_support_t *m_timerSupport = nullptr;
	const clap_plugin_gui_t *m_gui = nullptr;
	std::string m_id;
	View *m_view = nullptr;

	// Requests of the plugin, which may come from any thread
	std::atomic<bool> m_callbackRequested{false}, m_flushRequested{false}, m_restartRequested{false};
	std::atomic<bool> m_rescanParameters{false}, m_rescanValues{false}, m_rescanPorts{false}, m_hiddenEdit{false};
	std::atomic<uint64> m_requestedSize{0};

	bool m_ready = false;  // Initialization is complete
	bool m_active = false, m_processing = false;
	uint32 m_sampleRate = 0;
	std::atomic<uint32> m_latency{0};
	std::atomic<DWORD> m_lastProcess{0};
	std::atomic<bool> m_viewUsed{false};  // The plugin has not been processed since its window was open
	int64 m_steadyTime = 0;

	Ports m_inputs, m_outputs;

	std::vector<Parameter> m_parameters;
	std::unordered_map<clap_id, PlugParamIndex> m_parameterIndex;
	std::unique_ptr<ParameterValue[]> m_values;
	PlugParamIndex m_numVisibleParameters = 0;
	std::vector<Ramp> m_ramps;

	EventList m_events, m_noteEvents;
	std::vector<Note> m_notes;
	bool m_receivesNotes = false, m_receivesMidi = false;  // Notes and expressions of CLAP itself, or MIDI messages
	bool m_midiNotes = false;                              // The plugin prefers to receive notes as MIDI messages
	uint16 m_notePort = 0;
	int32 m_nextNote = 0;


	ClapPlugin(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
		: NativePlugin(factory, song, slot)
	{
	}

	template <typename T>
	const T *GetExtension(const char *id) const { return static_cast<const T *>(m_plugin->get_extension(m_plugin, id)); }

	Ports ReadAudioPorts(bool isInput) const
	{
		Ports result;
		const uint32 count = std::min<uint32>(m_audioPorts->count(m_plugin, isInput), MaxPorts);
		for(uint32 i = 0; i < count; i++)
		{
			clap_audio_port_info_t info{};
			auto &port = result.ports.emplace_back();
			if(!m_audioPorts->get(m_plugin, i, isInput, &info))
				continue;
			port.channels = std::min<uint32>(info.channel_count, MaxChannels);
			port.name = ToText(info.name);
			if((info.flags & CLAP_AUDIO_PORT_IS_MAIN) && port.channels && result.main < 0)
				result.main = static_cast<int32>(i);
		}
		// Some effects forget to declare their main port.
		if(result.main < 0 && count && result.ports[0].channels && !(isInput && IsInstrument()))
			result.main = 0;
		for(size_t i = 0; i < result.ports.size(); i++)
		{
			auto &port = result.ports[i];
			port.samples.resize(size_t(port.channels) * MIXBUFFERSIZE);
			for(uint32 channel = 0; channel < port.channels; channel++)
				port.pointers.push_back(port.samples.data() + size_t(channel) * MIXBUFFERSIZE);
			if(isInput && result.sidechain < 0 && static_cast<int32>(i) != result.main && (port.channels == 1 || port.channels == 2))
				result.sidechain = static_cast<int32>(i);
		}
		result.buffers.resize(result.ports.size());
		return result;
	}

	static bool SameLayout(const Ports &a, const Ports &b)
	{
		return a.main == b.main && a.sidechain == b.sidechain && std::equal(a.ports.begin(), a.ports.end(), b.ports.begin(), b.ports.end(),
			[](const Port &x, const Port &y) { return x.channels == y.channels; });
	}

	// The plugin does not have to calculate what nobody listens to.
	bool SetPortActive(bool isInput, uint32 index, bool active)
	{
		return !m_portActivation || TryCall([&] { return m_portActivation->set_active(m_plugin, isInput, index, active, 32); });
	}

	void ActivatePorts()
	{
		for(size_t i = 0; i < m_inputs.ports.size(); i++)
			SetPortActive(true, static_cast<uint32>(i), static_cast<int32>(i) == m_inputs.main || (static_cast<int32>(i) == m_inputs.sidechain && m_sidechain));
		for(size_t i = 0; i < m_outputs.ports.size(); i++)
			SetPortActive(false, static_cast<uint32>(i), static_cast<int32>(i) == m_outputs.main || GetAuxBuffer(i));
	}

	void ReadNotePorts()
	{
		m_receivesNotes = m_receivesMidi = m_midiNotes = false;
		const uint32 count = m_notePorts ? std::min<uint32>(m_notePorts->count(m_plugin, true), MaxPorts) : 0;
		for(uint32 i = 0; i < count; i++)
		{
			clap_note_port_info_t info{};
			if(!m_notePorts->get(m_plugin, i, true, &info))
				continue;
			constexpr uint32 midi = CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_MIDI_MPE;
			if(!(info.supported_dialects & (CLAP_NOTE_DIALECT_CLAP | midi)))
				continue;
			m_receivesNotes = (info.supported_dialects & CLAP_NOTE_DIALECT_CLAP) != 0;
			m_receivesMidi = (info.supported_dialects & midi) != 0;
			m_midiNotes = m_receivesMidi && (!m_receivesNotes || (info.preferred_dialect & midi));
			m_notePort = static_cast<uint16>(i);
			break;
		}
	}


	/////////////////////////////////////////////////////////////////////////
	// Parameters

	void ReadParameters()
	{
		std::vector<Parameter> visible, hidden;
		const uint32 count = m_params ? std::min<uint32>(m_params->count(m_plugin), MaxParameters) : 0;
		for(uint32 i = 0; i < count; i++)
		{
			clap_param_info_t info{};
			if(!m_params->get_info(m_plugin, i, &info) || !std::isfinite(info.min_value) || !std::isfinite(info.max_value))
				continue;
			Parameter parameter{info.id, info.flags, info.cookie, info.min_value, info.max_value, ToText(info.name), ToText(info.module)};
			(parameter.IsVisible() ? visible : hidden).push_back(std::move(parameter));
		}
		// The names of parameters in different modules may be the same.
		std::map<CString, size_t> names;
		for(const auto &parameter : visible)
			names[parameter.name]++;
		for(auto &parameter : visible)
			if(names[parameter.name] > 1 && !parameter.module.IsEmpty())
				parameter.name = parameter.module + _T("/") + parameter.name;

		const auto numVisible = static_cast<PlugParamIndex>(visible.size());
		visible.insert(visible.end(), std::make_move_iterator(hidden.begin()), std::make_move_iterator(hidden.end()));
		std::unordered_map<clap_id, PlugParamIndex> index;
		for(PlugParamIndex i = 0; i < visible.size(); i++)
			index.emplace(visible[i].id, i);
		m_values = std::make_unique<ParameterValue[]>(visible.size());
		m_parameters = std::move(visible);
		m_parameterIndex = std::move(index);
		m_numVisibleParameters = numVisible;
		m_ramps.clear();
		m_ramps.reserve(MaxRamps);
		m_events.Reserve(m_parameters.size() + MaxRamps * (MIXBUFFERSIZE / RampStep + 1) + MaxNoteEvents);
		m_revision++;
		ReadValues();
	}

	void ReadValues()
	{
		m_ramps.clear();
		for(size_t i = 0; i < m_parameters.size(); i++)
		{
			double value = 0;
			if(m_params->get_value(m_plugin, m_parameters[i].id, &value) && std::isfinite(value))
				m_values[i].value = m_parameters[i].FromPlain(value);
			m_values[i].pending = -1.0f;
		}
	}

	void AddParameterEvent(PlugParamIndex index, double value, uint32 time)
	{
		const auto &parameter = m_parameters[index];
		clap_event_param_value_t event{};
		event.param_id = parameter.id;
		event.cookie = parameter.cookie;
		event.note_id = event.port_index = event.channel = event.key = -1;
		event.value = parameter.ToPlain(value);
		m_events.Add(event, CLAP_EVENT_PARAM_VALUE, time);
	}

	void CollectPending()
	{
		// A value that was set after the ramp has been started replaces it.
		std::erase_if(m_ramps, [this](const Ramp &ramp) { return m_values[ramp.index].pending >= 0.0f; });
		for(PlugParamIndex i = 0; i < m_parameters.size(); i++)
		{
			const float value = m_values[i].pending.exchange(-1.0f, std::memory_order_relaxed);
			if(value >= 0.0f)
				AddParameterEvent(i, value, 0);
		}
	}

	// Plugins do not interpolate between values, so they receive them often enough. The positions only depend on the tick, not on the size of the blocks.
	void CollectRamps(uint32 frames, uint32 samplesPerTick)
	{
		for(auto &ramp : m_ramps)
		{
			if(!ramp.length)
				ramp.length = std::max(samplesPerTick, uint32(1));
			const uint32 end = std::min(ramp.position + frames, ramp.length);
			for(uint32 at = mpt::align_up(ramp.position, RampStep); at < end; at += RampStep)
			{
				const double progress = static_cast<double>(std::min(at + RampStep, ramp.length)) / ramp.length;
				AddParameterEvent(ramp.index, ramp.from + (ramp.to - ramp.from) * progress, at - ramp.position);
			}
			ramp.position += frames;
		}
		std::erase_if(m_ramps, [](const Ramp &ramp) { return ramp.position >= ramp.length; });
	}

	// Ramps end early if playback continues somewhere else.
	void FinishRamps()
	{
		for(const auto &ramp : m_ramps)
		{
			float expected = -1.0f;
			m_values[ramp.index].pending.compare_exchange_strong(expected, ramp.to);
		}
		m_ramps.clear();
	}

	static bool CLAP_ABI ReceiveEvent(const clap_output_events_t *list, const clap_event_header_t *header)
	{
		auto &self = *static_cast<ClapPlugin *>(list->ctx);
		if(!header || header->space_id != CLAP_CORE_EVENT_SPACE_ID || header->type != CLAP_EVENT_PARAM_VALUE || header->size < sizeof(clap_event_param_value_t))
			return true;
		const auto &event = *reinterpret_cast<const clap_event_param_value_t *>(header);
		const auto index = self.m_parameterIndex.find(event.param_id);
		if(index == self.m_parameterIndex.end() || !std::isfinite(event.value) || event.note_id >= 0 || event.key >= 0)
			return true;
		const auto &parameter = self.m_parameters[index->second];
		auto &stored = self.m_values[index->second];
		// A newer value is already on its way to the plugin.
		if(stored.pending >= 0.0f)
			return true;
		const float value = parameter.FromPlain(event.value);
		if(stored.value.exchange(value) == value || parameter.IsReadOnly())
			return true;
		if(index->second < self.m_numVisibleParameters)
			stored.edited = true;
		else
			self.m_hiddenEdit = true;
		return true;
	}

	clap_output_events_t OutputEvents() { return {this, &ClapPlugin::ReceiveEvent}; }

	bool HasPending() const
	{
		return std::any_of(m_values.get(), m_values.get() + m_parameters.size(), [](const ParameterValue &value) { return value.pending >= 0.0f; });
	}

	// Exchange parameters while there is no audio to be processed
	void Flush()
	{
		m_flushRequested = false;
		if(!m_params)
			return;
		m_events.Clear();
		CollectPending();
		const auto output = OutputEvents();
		if(m_active)
		{
			const AudioScope scope(*this);
			m_params->flush(m_plugin, m_events.Interface(), &output);
		} else
		{
			m_params->flush(m_plugin, m_events.Interface(), &output);
		}
	}


	/////////////////////////////////////////////////////////////////////////
	// State of the plugin

	void StopProcessing()
	{
		if(!std::exchange(m_processing, false))
			return;
		const AudioScope scope(*this);
		m_plugin->stop_processing(m_plugin);
	}

	void Deactivate()
	{
		StopProcessing();
		if(std::exchange(m_active, false))
			m_plugin->deactivate(m_plugin);
	}

	bool Activate()
	{
		Deactivate();
		m_restartRequested = false;
		m_sampleRate = GetTransport().sampleRate;
		m_active = m_plugin->activate(m_plugin, m_sampleRate, 1, MIXBUFFERSIZE);
		if(m_active)
			m_latency = m_latencyInfo ? m_latencyInfo->get(m_plugin) : 0;
		return m_active;
	}

	// The layout of a plugin's ports may only change while it is inactive.
	bool RefreshPorts()
	{
		auto inputs = ReadAudioPorts(true), outputs = ReadAudioPorts(false);
		ReadNotePorts();
		m_revision++;
		if(outputs.main < 0)
			return false;
		if(SameLayout(inputs, m_inputs) && SameLayout(outputs, m_outputs))
			return true;
		const bool sidechain = m_sidechain != nullptr;
		std::array<bool, MaxPluginAudioOutputs> routed{};
		for(size_t bus = 0; bus < routed.size(); bus++)
			routed[bus] = std::exchange(m_auxOutputs[bus], nullptr) != nullptr;
		m_sidechain.reset();
		m_numAuxOutputs = 0;
		m_inputs = std::move(inputs);
		m_outputs = std::move(outputs);
		ActivatePorts();
		if(sidechain && HasSidechainInput())
			ConfigureSidechain(true);
		for(size_t bus = 0; bus < routed.size(); bus++)
			if(routed[bus])
				ConfigureAuxOutput(bus, true);
		return true;
	}

	bool Initialize()
	{
		m_module = ClapModule::Get(m_Factory.dllPath);
		const auto *descriptor = m_module->Find(m_Factory.classID);
		if(!descriptor)
			return false;
		m_id = descriptor->id;
		m_host->plugin = this;
		auto &host = m_host->clap;
		host.clap_version = CLAP_VERSION;
		host.host_data = m_host.get();
		host.name = OPENFMT_NAME;
		host.vendor = OPENFMT_NAME;
		host.url = "https://github.com/hb0loid/OpenFMT";
		host.version = OPENFMT_VERSION_A;
		host.get_extension = &HostGetExtension;
		host.request_restart = [](const clap_host_t *from) { if(auto *self = Self(from)) self->m_restartRequested = true; };
		// Plugins are always processed anyway.
		host.request_process = [](const clap_host_t *) {};
		host.request_callback = [](const clap_host_t *from) { if(auto *self = Self(from)) self->m_callbackRequested = true; };

		m_plugin = m_module->factory->create_plugin(m_module->factory, &host, m_id.c_str());
		if(!m_plugin || !m_plugin->init(m_plugin))
			return false;
		m_params = GetExtension<clap_plugin_params_t>(CLAP_EXT_PARAMS);
		m_state = GetExtension<clap_plugin_state_t>(CLAP_EXT_STATE);
		m_latencyInfo = GetExtension<clap_plugin_latency_t>(CLAP_EXT_LATENCY);
		m_audioPorts = GetExtension<clap_plugin_audio_ports_t>(CLAP_EXT_AUDIO_PORTS);
		m_notePorts = GetExtension<clap_plugin_note_ports_t>(CLAP_EXT_NOTE_PORTS);
		m_timerSupport = GetExtension<clap_plugin_timer_support_t>(CLAP_EXT_TIMER_SUPPORT);
#ifndef _WIN32
		m_fileSupport = GetExtension<clap_plugin_posix_fd_support_t>(CLAP_EXT_POSIX_FD_SUPPORT);
#endif
		m_gui = GetExtension<clap_plugin_gui_t>(CLAP_EXT_GUI);
		m_portActivation = GetExtension<clap_plugin_audio_ports_activation_t>(CLAP_EXT_AUDIO_PORTS_ACTIVATION);
		if(!m_portActivation)
			m_portActivation = GetExtension<clap_plugin_audio_ports_activation_t>(CLAP_EXT_AUDIO_PORTS_ACTIVATION_COMPAT);
		if(!m_audioPorts)
			return false;

		m_inputs = ReadAudioPorts(true);
		m_outputs = ReadAudioPorts(false);
		if(m_outputs.main < 0 || (m_inputs.main < 0 && !IsInstrument()) || !m_mixBuffer.Initialize(2, 2))
			return false;
		ActivatePorts();
		ReadNotePorts();
		m_notes.reserve(MaxNotes);
		m_noteEvents.Reserve(MaxNoteEvents);
		ReadParameters();
		m_ready = true;

		if(m_pMixStruct->HasSidechain() && HasSidechainInput())
			ConfigureSidechain(true);
		for(size_t bus = 0; bus < m_pMixStruct->outputChannels.size(); bus++)
			if(m_pMixStruct->outputChannels[bus] && m_pMixStruct->outputChannels[bus] <= m_SndFile.GetNumChannels())
				ConfigureAuxOutput(bus, true);
		if(IsInstrument())
		{
			if(!CanRecieveMidiEvents())
				return false;
			RecalculateGain();
		}
		// In a separate process, the tracker decides when the plugin starts.
		if(!IsPluginHostProcess())
		{
			Resume();
			if(!m_isResumed)
				return false;
		}
		// New slots only need the class ID. Query state when the project is saved.
		if(m_pMixStruct->pluginData.empty())
		{
			auto &data = m_pMixStruct->pluginData;
			data.resize(m_Factory.classID.size());
			std::memcpy(data.data(), m_Factory.classID.data(), data.size());
		}
		return true;
	}

	// The plugin can no longer be trusted, so it stays in memory without ever being used again.
	void AbandonAfterInitFault()
	{
		RemoveWatches();
		m_isResumed = m_active = m_processing = m_ready = false;
		m_plugin = nullptr;
		m_host->plugin = nullptr;
		m_host.release();
		if(m_module)
			new std::shared_ptr<ClapModule>(std::move(m_module));
	}


	/////////////////////////////////////////////////////////////////////////
	// Notes

	// Leave some space so that all notes can be turned off at any time
	bool HasNoteRoom() const { return m_noteEvents.Room() > 2 * m_notes.size() + 4; }

	void AddMidi(uint8 status, uint8 data1, uint8 data2)
	{
		clap_event_midi_t event{};
		event.port_index = m_notePort;
		event.data[0] = status;
		event.data[1] = data1;
		event.data[2] = data2;
		m_noteEvents.Add(event, CLAP_EVENT_MIDI, 0, IsSongPlaying() ? 0 : CLAP_EVENT_IS_LIVE);
	}

	void AddNote(uint16 type, const Note &note, double velocity)
	{
		if(m_midiNotes)
		{
			if(type != CLAP_EVENT_NOTE_CHOKE)
				AddMidi((type == CLAP_EVENT_NOTE_ON ? 0x90 : 0x80) | note.channel, note.key, static_cast<uint8>(mpt::saturate_round<int>(velocity * 127.0)));
			return;
		}
		clap_event_note_t event{};
		event.note_id = note.id;
		event.port_index = m_notePort;
		event.channel = note.channel;
		event.key = note.key;
		event.velocity = velocity;
		m_noteEvents.Add(event, type, 0, IsSongPlaying() ? 0 : CLAP_EVENT_IS_LIVE);
	}

	void AddExpression(clap_note_expression expression, int16 channel, int16 key, double value)
	{
		clap_event_note_expression_t event{};
		event.expression_id = expression;
		event.note_id = -1;
		event.port_index = m_notePort;
		event.channel = channel;
		event.key = key;
		event.value = value;
		m_noteEvents.Add(event, CLAP_EVENT_NOTE_EXPRESSION);
	}

	template <typename Predicate>
	void ReleaseNotes(bool cut, Predicate predicate)
	{
		std::erase_if(m_notes, [&](const Note &note)
		{
			if(!predicate(note))
				return false;
			AddNote(CLAP_EVENT_NOTE_OFF, note, 0.0);
			if(cut)
				AddNote(CLAP_EVENT_NOTE_CHOKE, note, 0.0);
			return true;
		});
	}

public:
	~ClapPlugin() override
	{
		CloseEditor();
		if(!m_plugin)
			return;
		{
			CriticalSection lock;
			Deactivate();
			m_isResumed = false;
		}
		m_plugin->destroy(m_plugin);
		RemoveWatches();
		m_plugin = nullptr;
	}

	static IMixPlugin *Create(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
	{
		auto plugin = std::unique_ptr<ClapPlugin>(new ClapPlugin(factory, song, slot));
		bool initialized = false;
		if(Windows::SEH::TryOrError([&] { initialized = plugin->Initialize(); }))
		{
			ExceptionHandler::TaintProcess(ExceptionHandler::TaintReason::Plugin);
			plugin->AbandonAfterInitFault();
			return nullptr;
		}
		return initialized ? plugin.release() : nullptr;
	}

	void Idle() override
	{
		NativePlugin::Idle();
		if(!m_ready || !theApp.InGuiThread())
			return;
		if(m_callbackRequested.exchange(false))
			m_plugin->on_main_thread(m_plugin);
		if(m_restartRequested || m_rescanPorts || m_rescanParameters || m_rescanValues)
		{
			CriticalSection lock;
			const bool ports = m_rescanPorts.exchange(false);
			bool usable = true;
			if(m_restartRequested.exchange(false) || ports)
			{
				const bool resumed = m_isResumed;
				Suspend();
				if(ports)
					usable = RefreshPorts();
				if(resumed && usable)
					Resume();
			}
			const bool values = m_rescanValues.exchange(false);
			if(m_rescanParameters.exchange(false))
				ReadParameters();
			else if(values)
				ReadValues();
			if(values)
				StateChanged();
		}
		if(const uint64 size = m_requestedSize.exchange(0); size && m_view)
			m_view->Resize({static_cast<int>(size >> 32), static_cast<int>(size & uint32_max)});
		// Some plugins do not tell about changes that were made in their window.
		if((m_flushRequested || HasPending() || m_view) && (!m_isResumed || GetTickCount() - m_lastProcess > 50))
		{
			CriticalSection lock;
			Flush();
		}
		for(PlugParamIndex i = 0; i < m_numVisibleParameters; i++)
			if(m_values[i].edited.exchange(false))
				ParameterEdited(i);
		if(m_hiddenEdit.exchange(false))
			StateChanged();
	}

	uint32 GetLatency() const override { return m_latency; }
	int GetNumInputChannels() const override { return m_inputs.main >= 0 ? 2 : 0; }
	int GetNumOutputChannels() const override { return m_outputs.main >= 0 ? static_cast<int>(std::min(m_outputs.ports[m_outputs.main].channels, uint32(2))) : 0; }
	bool CanRecieveMidiEvents() override { return m_receivesNotes || m_receivesMidi; }

	void CutNotes(CHANNELINDEX trackerChannel) override
	{
		CriticalSection lock;
		ReleaseNotes(true, [=](const Note &note) { return note.trackerChannel == trackerChannel; });
	}

	void MoveNotes(CHANNELINDEX from, CHANNELINDEX to) override
	{
		for(auto &note : m_notes)
			if(note.trackerChannel == from)
				note.trackerChannel = to;
	}

	bool SendMidi(mpt::const_byte_span bytes, CHANNELINDEX trackerChannel) override
	{
		if(!CanRecieveMidiEvents() || bytes.size() < 2)
			return false;
		CriticalSection lock;
		const uint8 status = mpt::byte_cast<uint8>(bytes[0]);
		const uint8 channel = status & 0x0F, type = status & 0xF0;
		const uint8 key = mpt::byte_cast<uint8>(bytes[1]) & 0x7F;
		const uint8 value = bytes.size() >= 3 ? mpt::byte_cast<uint8>(bytes[2]) & 0x7F : 0;
		if(type == MIDIEvents::evNoteOn && value)
		{
			if(m_notes.size() >= MaxNotes || !HasNoteRoom())
				return false;
			const Note note{m_nextNote, trackerChannel, channel, key};
			m_nextNote = (m_nextNote == int32_max) ? 0 : m_nextNote + 1;
			m_notes.push_back(note);
			AddNote(CLAP_EVENT_NOTE_ON, note, value / 127.0);
		} else if(type == MIDIEvents::evNoteOff || type == MIDIEvents::evNoteOn)
		{
			const auto note = std::find_if(m_notes.begin(), m_notes.end(), [&](const Note &active)
			{
				return active.channel == channel && active.key == key && (trackerChannel == CHANNELINDEX_INVALID || active.trackerChannel == trackerChannel);
			});
			if(note != m_notes.end())
			{
				AddNote(CLAP_EVENT_NOTE_OFF, *note, value / 127.0);
				m_notes.erase(note);
			}
		} else if(type == MIDIEvents::evControllerChange && (key == MIDIEvents::MIDICC_AllNotesOff || key == MIDIEvents::MIDICC_AllSoundOff))
		{
			// The notes of a single tracker channel are handled by CutNotes.
			if(trackerChannel == CHANNELINDEX_INVALID)
				ReleaseNotes(key == MIDIEvents::MIDICC_AllSoundOff, [=](const Note &note) { return note.channel == channel; });
		} else if(!HasNoteRoom() || type < MIDIEvents::evNoteOff || type >= MIDIEvents::evSystem)
		{
			return false;
		} else if(m_receivesMidi)
		{
			AddMidi(status, key, value);
		} else
		{
			// Translate what has an equivalent
			switch(type)
			{
			case MIDIEvents::evPitchBend:
				// The usual range of two semitones
				AddExpression(CLAP_NOTE_EXPRESSION_TUNING, channel, -1, ((key | (value << 7)) - 8192) / 8192.0 * 2.0);
				break;
			case MIDIEvents::evChannelAftertouch: AddExpression(CLAP_NOTE_EXPRESSION_PRESSURE, channel, -1, key / 127.0); break;
			case MIDIEvents::evPolyAftertouch: AddExpression(CLAP_NOTE_EXPRESSION_PRESSURE, channel, key, value / 127.0); break;
			case MIDIEvents::evControllerChange:
				switch(key)
				{
				case MIDIEvents::MIDICC_ModulationWheel_Coarse: AddExpression(CLAP_NOTE_EXPRESSION_VIBRATO, channel, -1, value / 127.0); break;
				case MIDIEvents::MIDICC_Volume_Coarse: AddExpression(CLAP_NOTE_EXPRESSION_VOLUME, channel, -1, (value / 127.0) * (value / 127.0)); break;
				case MIDIEvents::MIDICC_Panposition_Coarse: AddExpression(CLAP_NOTE_EXPRESSION_PAN, channel, -1, std::max(value - 1, 0) / 126.0); break;
				case MIDIEvents::MIDICC_Expression_Coarse: AddExpression(CLAP_NOTE_EXPRESSION_EXPRESSION, channel, -1, value / 127.0); break;
				case MIDIEvents::MIDICC_SoundBrightness: AddExpression(CLAP_NOTE_EXPRESSION_BRIGHTNESS, channel, -1, value / 127.0); break;
				default: return false;
				}
				break;
			default:
				return false;
			}
		}
		ResetSilence();
		return true;
	}

	void HardAllNotesOff() override
	{
		if(!CanRecieveMidiEvents())
			return;
		CriticalSection lock;
		m_noteEvents.EraseIf([](const clap_event_header_t &event) { return event.type != CLAP_EVENT_NOTE_OFF && event.type != CLAP_EVENT_NOTE_CHOKE; });
		ReleaseNotes(true, [](const Note &) { return true; });
		ResetMidiState(static_cast<uint8>(m_MidiCh.size()));
		if(m_receivesMidi)
		{
			for(uint8 channel = 0; channel < m_MidiCh.size(); channel++)
			{
				AddMidi(MIDIEvents::evControllerChange | channel, MIDIEvents::MIDICC_HoldPedal_OnOff, 0);
				AddMidi(MIDIEvents::evControllerChange | channel, MIDIEvents::MIDICC_AllNotesOff, 0);
				AddMidi(MIDIEvents::evControllerChange | channel, MIDIEvents::MIDICC_AllSoundOff, 0);
				AddMidi(MIDIEvents::evPitchBend | channel, 0, 0x40);
			}
		} else
		{
			AddExpression(CLAP_NOTE_EXPRESSION_TUNING, -1, -1, 0.0);
		}
		if(m_isResumed)
		{
			std::array<float, 64> left{}, right{};
			Process(left.data(), right.data(), static_cast<uint32>(left.size()));
		}
	}

	bool HasEditor() const override { return m_gui || m_params; }
	std::unique_ptr<PluginView> CreateView() override
	{
		if(!m_gui || m_view || !m_gui->is_api_supported(m_plugin, WindowApi, false) || !m_gui->create(m_plugin, WindowApi, false))
			return nullptr;
		return std::make_unique<View>(*this);
	}

	PlugParamIndex GetNumParameters() const override { return m_numVisibleParameters; }
	PlugParamValue GetParameter(PlugParamIndex index) override { return index < GetNumParameters() ? m_values[index].value.load() : 0.0f; }
	void SetParameter(PlugParamIndex index, PlugParamValue value, PlayState *, CHANNELINDEX) override
	{
		if(index >= GetNumParameters() || !std::isfinite(value))
			return;
		value = std::clamp(value, 0.0f, 1.0f);
		m_values[index].value = value;
		m_values[index].pending = value;
	}
	void SlideParameter(PlugParamIndex index, PlugParamValue value, PlugParamValue from, PlugParamValue to, PlayState &playState, CHANNELINDEX chn) override
	{
		if(index >= GetNumParameters() || !std::isfinite(from) || !std::isfinite(to))
			return;
		const auto ramp = std::find_if(m_ramps.begin(), m_ramps.end(), [index](const Ramp &other) { return other.index == index; });
		// Switches and lists have nothing between their values.
		if(from == to || (m_parameters[index].flags & CLAP_PARAM_IS_STEPPED) || (ramp == m_ramps.end() && m_ramps.size() == MaxRamps))
		{
			SetParameter(index, value, &playState, chn);
			return;
		}
		const Ramp slide{index, std::clamp(from, 0.0f, 1.0f), std::clamp(to, 0.0f, 1.0f), 0, 0};
		if(ramp == m_ramps.end())
			m_ramps.push_back(slide);
		else
			*ramp = slide;
		m_values[index].value = slide.to;
		m_values[index].pending = -1.0f;
	}
	CString GetParamName(PlugParamIndex index) override { return index < GetNumParameters() ? m_parameters[index].name : CString(); }
	CString GetParamLabel(PlugParamIndex) override { return {}; }
	CString GetDisplayOf(PlugParamIndex index, PlugParamValue value) override
	{
		char text[CLAP_NAME_SIZE]{};
		if(index < GetNumParameters() && m_params->value_to_text(m_plugin, m_parameters[index].id, m_parameters[index].ToPlain(value), text, static_cast<uint32_t>(std::size(text))))
			return ToText(text);
		return {};
	}

	bool HasSidechainInput() const override { return m_inputs.sidechain >= 0; }
	bool ActivateSidechain(bool enabled) override
	{
		auto &samples = m_inputs.ports[m_inputs.sidechain].samples;
		std::fill(samples.begin(), samples.end(), 0.0f);
		return SetPortActive(true, m_inputs.sidechain, enabled);
	}
	bool ActivateAuxOutput(size_t bus, bool enabled) override { return SetPortActive(false, static_cast<uint32>(bus), enabled); }
	int GetAuxOutputChannels(size_t bus) const override
	{
		if(bus >= m_outputs.ports.size() || static_cast<int32>(bus) == m_outputs.main || m_outputs.ports[bus].channels > 2)
			return 0;
		return static_cast<int>(m_outputs.ports[bus].channels);
	}
	CString GetAuxOutputName(size_t bus) const override
	{
		if(!CanRouteAuxOutput(bus))
			return {};
		const auto &name = m_outputs.ports[bus].name;
		return name.IsEmpty() ? MPT_CFORMAT("Output {}")(bus + 1) : name;
	}

	void Resume() override
	{
		if(m_isResumed)
			return;
		if(theApp.InGuiThread())
			m_isResumed = (m_active && m_sampleRate == GetTransport().sampleRate) || Activate();
		else
			m_isResumed = true;  // Processing starts once the main thread has activated the plugin.
	}
	void Suspend() override
	{
		if(!m_isResumed)
			return;
		if(theApp.InGuiThread())
			Deactivate();
		else
			StopProcessing();
		m_isResumed = false;
	}
	void PositionChanged() override
	{
		FinishRamps();
		if(!m_active)
			return;
		const AudioScope scope(*this);
		m_plugin->reset(m_plugin);
	}

	bool ProcessAudio(uint32 frames) override
	{
		if(!frames || frames > MIXBUFFERSIZE || !m_isResumed)
			return false;
		const auto transport = GetTransport();
		if(!m_active || m_sampleRate != transport.sampleRate)
		{
			if(!theApp.InGuiThread())
			{
				m_restartRequested = true;
				return false;
			}
			if(!Activate())
				return false;
		}
		const AudioScope scope(*this);
		if(!m_processing && !(m_processing = m_plugin->start_processing(m_plugin)))
			return false;
		m_lastProcess = GetTickCount();
		m_viewUsed = m_view != nullptr;

		clap_process_t process{};
		process.audio_inputs = m_inputs.Prepare();
		process.audio_outputs = m_outputs.Prepare();
		process.audio_inputs_count = static_cast<uint32_t>(m_inputs.ports.size());
		process.audio_outputs_count = static_cast<uint32_t>(m_outputs.ports.size());
		if(m_inputs.main >= 0)
			FillInput(m_inputs.main, m_mixBuffer.GetInputBuffer(0), m_mixBuffer.GetInputBuffer(1), frames);
		if(m_sidechain)
		{
			PrepareSidechain(frames);
			FillInput(m_inputs.sidechain, m_sidechain->left.data(), m_sidechain->right.data(), frames);
		}
		for(size_t i = 0; i < m_inputs.ports.size(); i++)
		{
			auto &port = m_inputs.ports[i];
			for(uint32 channel = 0; channel < port.channels; channel++)
				if(std::all_of(port.Channel(channel), port.Channel(channel) + frames, [](float sample) { return sample == 0.0f; }))
					m_inputs.buffers[i].constant_mask |= uint64(1) << channel;
		}
		for(auto &port : m_outputs.ports)
			for(uint32 channel = 0; channel < port.channels; channel++)
				std::fill_n(port.Channel(channel), frames, 0.0f);

		clap_event_transport_t time{};
		time.header = {sizeof(time), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0};
		time.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_SECONDS_TIMELINE | (transport.playing ? CLAP_TRANSPORT_IS_PLAYING : 0);
		time.song_pos_beats = mpt::saturate_round<int64>(transport.beat * CLAP_BEATTIME_FACTOR);
		time.song_pos_seconds = mpt::saturate_round<int64>(static_cast<double>(transport.samplePosition) / m_sampleRate * CLAP_SECTIME_FACTOR);
		time.tempo = transport.tempo;
		time.tsig_num = time.tsig_denom = 4;

		// Notes start with the parameters that were set at the same time.
		m_events.Clear();
		CollectPending();
		const auto numFixed = m_events.Size();
		m_events.Append(m_noteEvents);
		m_noteEvents.Clear();
		if(!m_ramps.empty())
		{
			CollectRamps(frames, transport.samplesPerTick);
			m_events.SortFrom(numFixed);
		}
		const auto output = OutputEvents();
		process.steady_time = m_steadyTime;
		process.frames_count = frames;
		process.transport = &time;
		process.in_events = m_events.Interface();
		process.out_events = &output;
		m_flushRequested = false;
		const auto status = m_plugin->process(m_plugin, &process);
		m_steadyTime += frames;
		if(status == CLAP_PROCESS_ERROR)
			return false;

		ReadOutput(m_outputs.main, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), frames);
		for(size_t bus = 0; m_numAuxOutputs && bus < m_auxOutputs.size(); bus++)
			if(auto *aux = m_auxOutputs[bus].get())
				ReadOutput(bus, aux->left.data(), aux->right.data(), frames);
		return true;
	}

	void SaveAllParameters() override
	{
		{
			CriticalSection lock;
			if((m_view || m_viewUsed || HasPending()) && GetTickCount() - m_lastProcess > 500)
				ProcessSilence();
			else
				Flush();
		}
		std::vector<std::byte> state;
		if(m_state)
		{
			clap_ostream_t stream{&state, [](const clap_ostream_t *to, const void *bytes, uint64_t size) -> int64_t
			{
				auto &data = *static_cast<std::vector<std::byte> *>(to->ctx);
				if(size > MaxStateSize - data.size())
					return -1;
				const auto *begin = static_cast<const std::byte *>(bytes);
				data.insert(data.end(), begin, begin + size);
				return static_cast<int64_t>(size);
			}};
			// Keep the previous state if there is one.
			if(!TryCall([&] { return m_state->save(m_plugin, &stream); }))
				return;
		}
		uint32le idSize{};
		idSize = static_cast<uint32>(m_id.size());
		std::vector<std::byte> data;
		const auto append = [&data](const void *bytes, size_t size) { const auto *begin = static_cast<const std::byte *>(bytes); data.insert(data.end(), begin, begin + size); };
		append(m_Factory.classID.data(), m_Factory.classID.size());
		append(&idSize, sizeof(idSize));
		append(m_id.data(), m_id.size());
		append(state.data(), state.size());
		m_pMixStruct->pluginData = std::move(data);
	}

	void RestoreAllParameters(int32) override
	{
		auto data = mpt::const_byte_span(mpt::as_span(m_pMixStruct->pluginData));
		uint32le idSize{};
		constexpr size_t headerSize = sizeof(ClassID) + sizeof(idSize);
		if(!m_state || data.size() <= headerSize || std::memcmp(data.data(), m_Factory.classID.data(), m_Factory.classID.size()))
			return;
		std::memcpy(&idSize, data.data() + sizeof(ClassID), sizeof(idSize));
		if(idSize >= data.size() - headerSize)
			return;
		data = data.subspan(headerSize + idSize);
		clap_istream_t stream{&data, [](const clap_istream_t *from, void *bytes, uint64_t size) -> int64_t
		{
			auto &remaining = *static_cast<mpt::const_byte_span *>(from->ctx);
			const auto count = static_cast<size_t>(std::min<uint64_t>(size, remaining.size()));
			if(count)
				std::memcpy(bytes, remaining.data(), count);
			remaining = remaining.subspan(count);
			return static_cast<int64_t>(count);
		}};
		TryCall([&] { return m_state->load(m_plugin, &stream); });
		CriticalSection lock;
		ReadValues();
		m_rescanValues = false;
	}

private:
	void FillInput(int32 index, const float *left, const float *right, uint32 frames)
	{
		auto &port = m_inputs.ports[index];
		if(port.channels == 1)
		{
			for(uint32 i = 0; i < frames; i++)
				port.Channel(0)[i] = (left[i] + right[i]) * 0.5f;
		} else
		{
			std::copy_n(left, frames, port.Channel(0));
			std::copy_n(right, frames, port.Channel(1));
		}
	}

	void ReadOutput(size_t index, float *left, float *right, uint32 frames)
	{
		auto &port = m_outputs.ports[index];
		std::copy_n(port.Channel(0), frames, left);
		std::copy_n(port.Channel(port.channels == 1 ? 0 : 1), frames, right);
	}
};

}  // namespace


IMixPlugin *CreateClapPlugin(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
{
	return ClapPlugin::Create(factory, song, slot);
}


std::optional<std::vector<NativePluginClass>> ProbeClapPlugins(const mpt::PathString &path)
{
	const ClapModule module(path);
	if(!module.factory)
		return std::nullopt;
	std::vector<NativePluginClass> result;
	const uint32 count = std::min<uint32>(module.factory->get_plugin_count(module.factory), 4096);
	for(uint32 i = 0; i < count; i++)
	{
		const auto *descriptor = module.factory->get_plugin_descriptor(module.factory, i);
		if(!descriptor || !descriptor->id || !descriptor->name)
			continue;
		auto &plugin = result.emplace_back();
		plugin.id = HashPluginID(descriptor->id);
		plugin.name = descriptor->name;
		for(auto feature = descriptor->features; feature && *feature; feature++)
			plugin.isInstrument |= !std::strcmp(*feature, CLAP_PLUGIN_FEATURE_INSTRUMENT);
	}
	return result;
}

OPENMPT_NAMESPACE_END

#endif // OPENFMT_WITH_VST3
