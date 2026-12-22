/*
 * Vst3Effect.cpp
 * Windows x64 VST 3 effect hosting using the Steinberg VST 3 interfaces.
 */
#include "stdafx.h"
#include "Vst3Effect.h"

#ifdef OPENFMT_WITH_VST3
#include "PlugInterface.h"
#include "../../mptrack/AbstractVstEditor.h"
#include "../../mptrack/ExceptionHandler.h"
#include "../../misc/mptOSException.h"
#include "../../mptrack/HighDPISupport.h"
#include "../../mptrack/Mainfrm.h"
#include "../../mptrack/Mptrack.h"
#include "../../mptrack/resource.h"
#include "../../mptrack/Settings.h"
#include "../AudioCriticalSection.h"
#include "../Sndfile.h"
#include "mpt/fs/fs.hpp"
#include "mpt/binary/hex.hpp"
#include "../../common/mptFileTemporary.h"
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_map>
#include <variant>
#include <shellapi.h>

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstpluginterfacesupport.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

OPENMPT_NAMESPACE_BEGIN

namespace
{
namespace SB = Steinberg;
namespace V3 = Steinberg::Vst;
using ClassID = std::array<char, 16>;

template <typename Interface, typename Object>
SB::IPtr<Interface> Query(Object *object, const SB::TUID iid)
{
	Interface *result = nullptr;
	if(object && object->queryInterface(iid, reinterpret_cast<void **>(&result)) == SB::kResultOk)
		return SB::owned(result);
	return {};
}

template <typename Interface>
SB::IPtr<Interface> Create(SB::IPluginFactory *factory, const char *cid, const SB::TUID iid)
{
	Interface *result = nullptr;
	if(factory && factory->createInstance(cid, iid, reinterpret_cast<void **>(&result)) == SB::kResultOk)
		return SB::owned(result);
	return {};
}

// These host objects are owned by the effect and outlive all plug-in interfaces.
template <typename Interface>
class HostInterface : public Interface
{
	const char *m_iid;
public:
	explicit HostInterface(const SB::TUID iid) : m_iid(iid) {}
	SB::tresult PLUGIN_API queryInterface(const SB::TUID iid, void **object) override
	{
		*object = nullptr;
		if(std::memcmp(iid, m_iid, sizeof(SB::TUID)) && std::memcmp(iid, SB::FUnknown_iid, sizeof(SB::TUID)))
			return SB::kNoInterface;
		*object = static_cast<Interface *>(this);
		addRef();
		return SB::kResultOk;
	}
	SB::uint32 PLUGIN_API addRef() override { return 1; }
	SB::uint32 PLUGIN_API release() override { return 1; }
};

template <typename Interface>
class OwnedHostInterface : public HostInterface<Interface>
{
	std::atomic<SB::uint32> m_references{1};
public:
	explicit OwnedHostInterface(const SB::TUID iid) : HostInterface<Interface>(iid) {}
	virtual ~OwnedHostInterface() = default;
	SB::uint32 PLUGIN_API addRef() override { return ++m_references; }
	SB::uint32 PLUGIN_API release() override
	{
		const auto remaining = --m_references;
		if(!remaining)
			delete this;
		return remaining;
	}
};

class HostAttributeList final : public OwnedHostInterface<V3::IAttributeList>
{
	using Value = std::variant<SB::int64, double, std::basic_string<V3::TChar>, std::vector<std::byte>>;
	std::map<std::string, Value, std::less<>> m_values;

	template <typename T>
	SB::tresult Set(AttrID id, T &&value)
	{
		if(!id)
			return SB::kInvalidArgument;
		try
		{
			m_values.insert_or_assign(id, Value(std::forward<T>(value)));
			return SB::kResultOk;
		} catch(const std::bad_alloc &)
		{
			return SB::kOutOfMemory;
		}
	}

	template <typename T>
	const T *Get(AttrID id) const
	{
		const auto it = id ? m_values.find(id) : m_values.end();
		return it == m_values.end() ? nullptr : std::get_if<T>(&it->second);
	}

	template <typename T>
	SB::tresult Read(AttrID id, T &value) const
	{
		if(const auto *stored = Get<T>(id))
		{
			value = *stored;
			return SB::kResultOk;
		}
		return SB::kResultFalse;
	}

public:
	HostAttributeList() : OwnedHostInterface(V3::IAttributeList_iid) {}
	SB::tresult PLUGIN_API setInt(AttrID id, SB::int64 value) override { return Set(id, value); }
	SB::tresult PLUGIN_API getInt(AttrID id, SB::int64 &value) override { return Read(id, value); }
	SB::tresult PLUGIN_API setFloat(AttrID id, double value) override { return Set(id, value); }
	SB::tresult PLUGIN_API getFloat(AttrID id, double &value) override { return Read(id, value); }
	SB::tresult PLUGIN_API setString(AttrID id, const V3::TChar *text) override
	{
		if(!text)
			return SB::kInvalidArgument;
		try
		{
			return Set(id, std::basic_string<V3::TChar>(text));
		} catch(const std::bad_alloc &)
		{
			return SB::kOutOfMemory;
		}
	}
	SB::tresult PLUGIN_API getString(AttrID id, V3::TChar *text, SB::uint32 bytes) override
	{
		const auto *stored = Get<std::basic_string<V3::TChar>>(id);
		const size_t capacity = bytes / sizeof(V3::TChar);
		if(!text || !capacity)
			return SB::kInvalidArgument;
		text[0] = 0;
		if(!stored)
			return SB::kResultFalse;
		const size_t length = std::min(stored->size(), capacity - 1);
		std::copy_n(stored->data(), length, text);
		text[length] = 0;
		return SB::kResultOk;
	}
	SB::tresult PLUGIN_API setBinary(AttrID id, const void *data, SB::uint32 bytes) override
	{
		if((!data && bytes) || bytes > 64 * 1024 * 1024)
			return SB::kInvalidArgument;
		try
		{
			std::vector<std::byte> value(bytes);
			if(bytes)
				std::memcpy(value.data(), data, bytes);
			return Set(id, std::move(value));
		} catch(const std::bad_alloc &)
		{
			return SB::kOutOfMemory;
		}
	}
	SB::tresult PLUGIN_API getBinary(AttrID id, const void *&data, SB::uint32 &bytes) override
	{
		const auto *stored = Get<std::vector<std::byte>>(id);
		data = stored ? stored->data() : nullptr;
		bytes = stored ? static_cast<SB::uint32>(stored->size()) : 0;
		return stored ? SB::kResultOk : SB::kResultFalse;
	}
};

class HostMessage final : public OwnedHostInterface<V3::IMessage>
{
	std::string m_id;
	SB::IPtr<HostAttributeList> m_attributes;
public:
	HostMessage() : OwnedHostInterface(V3::IMessage_iid), m_attributes(SB::owned(new HostAttributeList)) {}
	SB::FIDString PLUGIN_API getMessageID() override { return m_id.c_str(); }
	void PLUGIN_API setMessageID(SB::FIDString id) override
	{
		try
		{
			m_id = id ? id : "";
		} catch(const std::bad_alloc &)
		{
			m_id.clear();
		}
	}
	V3::IAttributeList *PLUGIN_API getAttributes() override { return m_attributes.get(); }
};

class HostApplication final : public HostInterface<V3::IHostApplication>, public V3::IPlugInterfaceSupport
{
public:
	HostApplication() : HostInterface(V3::IHostApplication_iid) {}
	SB::tresult PLUGIN_API queryInterface(const SB::TUID iid, void **object) override
	{
		if(std::memcmp(iid, V3::IPlugInterfaceSupport_iid, sizeof(SB::TUID)))
			return HostInterface::queryInterface(iid, object);
		*object = static_cast<V3::IPlugInterfaceSupport *>(this);
		return SB::kResultOk;
	}
	SB::uint32 PLUGIN_API addRef() override { return HostInterface::addRef(); }
	SB::uint32 PLUGIN_API release() override { return HostInterface::release(); }
	SB::tresult PLUGIN_API isPlugInterfaceSupported(const SB::TUID iid) override
	{
		const char *const supported[] =
		{
			V3::IComponent_iid, V3::IAudioProcessor_iid, V3::IEditController_iid, V3::IConnectionPoint_iid,
			V3::IMidiMapping_iid, SB::IPlugView_iid, SB::IPlugViewContentScaleSupport_iid,
		};
		return std::any_of(std::begin(supported), std::end(supported), [iid](const char *known) { return !std::memcmp(iid, known, sizeof(SB::TUID)); })
			? SB::kResultTrue : SB::kResultFalse;
	}
	SB::tresult PLUGIN_API getName(V3::String128 name) override
	{
		constexpr char16_t host[] = u"OpenFMT";
		std::fill_n(name, 128, 0);
		std::copy(std::begin(host), std::end(host), name);
		return SB::kResultOk;
	}
	SB::tresult PLUGIN_API createInstance(SB::TUID cid, SB::TUID interfaceId, void **object) override
	{
		*object = nullptr;
		try
		{
			if(!std::memcmp(cid, V3::IMessage_iid, sizeof(SB::TUID))
				&& !std::memcmp(interfaceId, V3::IMessage_iid, sizeof(SB::TUID)))
				*object = static_cast<V3::IMessage *>(new HostMessage);
			else if(!std::memcmp(cid, V3::IAttributeList_iid, sizeof(SB::TUID))
				&& !std::memcmp(interfaceId, V3::IAttributeList_iid, sizeof(SB::TUID)))
				*object = static_cast<V3::IAttributeList *>(new HostAttributeList);
		} catch(const std::bad_alloc &)
		{
			return SB::kOutOfMemory;
		}
		return *object ? SB::kResultOk : SB::kNoInterface;
	}
};

V3::IHostApplication &GetHostApplication()
{
	static HostApplication host;
	return host;
}

class ParameterQueue final : public HostInterface<V3::IParamValueQueue>
{
	struct Point
	{
		SB::int32 offset;
		V3::ParamValue value;
	};
	std::array<Point, 4> m_points{};
public:
	V3::ParamID id = 0;
	SB::int32 count = 0;
	ParameterQueue() : HostInterface(V3::IParamValueQueue_iid) {}
	V3::ParamID PLUGIN_API getParameterId() override { return id; }
	SB::int32 PLUGIN_API getPointCount() override { return count; }
	SB::tresult PLUGIN_API getPoint(SB::int32 index, SB::int32 &position, V3::ParamValue &paramValue) override
	{
		if(index < 0 || index >= count)
			return SB::kInvalidArgument;
		position = m_points[index].offset;
		paramValue = m_points[index].value;
		return SB::kResultOk;
	}
	SB::tresult PLUGIN_API addPoint(SB::int32 position, V3::ParamValue paramValue, SB::int32 &index) override
	{
		// Points are sorted by offset, and there is only one per offset.
		const auto end = m_points.begin() + count;
		const auto at = std::lower_bound(m_points.begin(), end, position, [](const Point &point, SB::int32 offset) { return point.offset < offset; });
		if(at == end || at->offset != position)
		{
			if(count == static_cast<SB::int32>(m_points.size()))
			{
				// Plug-ins may report more points than the host needs: keep the latest ones.
				if(at == m_points.begin())
					return SB::kResultFalse;
				std::move(m_points.begin() + 1, at, m_points.begin());
				m_points[at - m_points.begin() - 1] = {position, paramValue};
				index = static_cast<SB::int32>(at - m_points.begin()) - 1;
				return SB::kResultOk;
			}
			std::move_backward(at, end, end + 1);
			count++;
		}
		*at = {position, paramValue};
		index = static_cast<SB::int32>(at - m_points.begin());
		return SB::kResultOk;
	}
	V3::ParamValue Last() const { return count ? m_points[count - 1].value : 0.0; }
};

class ParameterChanges final : public HostInterface<V3::IParameterChanges>
{
	size_t m_count = 0;
public:
	std::vector<ParameterQueue> queues;
	ParameterChanges() : HostInterface(V3::IParameterChanges_iid) {}
	void Clear() { m_count = 0; }
	SB::int32 PLUGIN_API getParameterCount() override { return static_cast<SB::int32>(m_count); }
	V3::IParamValueQueue *PLUGIN_API getParameterData(SB::int32 index) override
	{
		return index >= 0 && static_cast<size_t>(index) < m_count ? &queues[index] : nullptr;
	}
	V3::IParamValueQueue *PLUGIN_API addParameterData(const V3::ParamID &id, SB::int32 &index) override
	{
		for(size_t i = 0; i < m_count; i++)
		{
			if(queues[i].id == id)
			{
				index = static_cast<SB::int32>(i);
				return &queues[i];
			}
		}
		if(m_count == queues.size())
			return nullptr;
		index = static_cast<SB::int32>(m_count);
		auto &queue = queues[m_count++];
		queue.id = id;
		queue.count = 0;
		return &queue;
	}
	void Add(V3::ParamID id, float value)
	{
		// The caller adds at most one point for each parameter, in index order.
		auto &queue = queues[m_count++];
		queue.id = id;
		queue.count = 0;
		SB::int32 index = 0;
		queue.addPoint(0, value, index);
	}
};

class EventList final : public HostInterface<V3::IEventList>
{
public:
	static constexpr size_t Capacity = 4096;
	std::vector<V3::Event> events;
	EventList() : HostInterface(V3::IEventList_iid) { events.reserve(Capacity); }
	SB::int32 PLUGIN_API getEventCount() override { return static_cast<SB::int32>(events.size()); }
	SB::tresult PLUGIN_API getEvent(SB::int32 index, V3::Event &event) override
	{
		if(index < 0 || static_cast<size_t>(index) >= events.size())
			return SB::kInvalidArgument;
		event = events[index];
		return SB::kResultOk;
	}
	SB::tresult PLUGIN_API addEvent(V3::Event &event) override
	{
		if(events.size() >= Capacity)
			return SB::kOutOfMemory;
		events.push_back(event);
		return SB::kResultOk;
	}
};

CString ParameterText(const V3::String128 &text)
{
	const auto end = std::find(std::begin(text), std::end(text), 0);
	return CString(std::wstring(text, end).c_str());
}

class StateStream final : public HostInterface<SB::IBStream>, public SB::ISizeableStream, public V3::IStreamAttributes
{
	size_t m_position = 0;
	SB::IPtr<HostAttributeList> m_attributes;
public:
	static constexpr size_t MaxSize = 64 * 1024 * 1024;
	std::vector<std::byte> data;
	StateStream() : HostInterface(SB::IBStream_iid), m_attributes(SB::owned(new HostAttributeList))
	{
		m_attributes->setString("StateType", u"Project");
	}
	SB::tresult PLUGIN_API queryInterface(const SB::TUID iid, void **object) override
	{
		if(!std::memcmp(iid, SB::ISizeableStream_iid, sizeof(SB::TUID)))
			*object = static_cast<SB::ISizeableStream *>(this);
		else if(!std::memcmp(iid, V3::IStreamAttributes_iid, sizeof(SB::TUID)))
			*object = static_cast<V3::IStreamAttributes *>(this);
		else
			return HostInterface::queryInterface(iid, object);
		addRef();
		return SB::kResultOk;
	}
	SB::uint32 PLUGIN_API addRef() override { return HostInterface::addRef(); }
	SB::uint32 PLUGIN_API release() override { return HostInterface::release(); }
	SB::tresult PLUGIN_API getFileName(V3::String128 name) override
	{
		name[0] = 0;
		return SB::kResultFalse;
	}
	V3::IAttributeList *PLUGIN_API getAttributes() override { return m_attributes.get(); }
	SB::tresult PLUGIN_API getStreamSize(SB::int64 &size) override
	{
		size = static_cast<SB::int64>(data.size());
		return SB::kResultOk;
	}
	SB::tresult PLUGIN_API setStreamSize(SB::int64 size) override
	{
		if(size < 0 || size > static_cast<SB::int64>(MaxSize))
			return SB::kInvalidArgument;
		try
		{
			data.resize(static_cast<size_t>(size));
		} catch(const std::bad_alloc &)
		{
			return SB::kOutOfMemory;
		}
		return SB::kResultOk;
	}
	explicit StateStream(mpt::const_byte_span state) : StateStream() { data.assign(state.begin(), state.end()); }
	SB::tresult PLUGIN_API read(void *dest, SB::int32 count, SB::int32 *readCount) override
	{
		if(count < 0)
			return SB::kInvalidArgument;
		const size_t size = std::min<size_t>(count, data.size() - std::min(m_position, data.size()));
		if(size)
			std::memcpy(dest, data.data() + m_position, size);
		m_position += size;
		if(readCount)
			*readCount = static_cast<SB::int32>(size);
		return SB::kResultOk;
	}
	SB::tresult PLUGIN_API write(void *source, SB::int32 count, SB::int32 *written) override
	{
		if(written)
			*written = 0;
		if(count < 0 || static_cast<size_t>(count) > MaxSize - m_position)
			return SB::kInvalidArgument;
		try
		{
			const size_t size = static_cast<size_t>(count);
			if(m_position + size > data.size())
				data.resize(m_position + size);
			if(size)
				std::memcpy(data.data() + m_position, source, size);
			m_position += size;
			if(written)
				*written = count;
		} catch(const std::bad_alloc &)
		{
			return SB::kOutOfMemory;
		}
		return SB::kResultOk;
	}
	SB::tresult PLUGIN_API seek(SB::int64 pos, SB::int32 mode, SB::int64 *result) override
	{
		if(mode < kIBSeekSet || mode > kIBSeekEnd || pos < -static_cast<SB::int64>(MaxSize) || pos > static_cast<SB::int64>(MaxSize))
			return SB::kInvalidArgument;
		pos += mode == kIBSeekCur ? static_cast<SB::int64>(m_position) : mode == kIBSeekEnd ? static_cast<SB::int64>(data.size()) : 0;
		if(pos < 0 || pos > static_cast<SB::int64>(MaxSize))
			return SB::kInvalidArgument;
		m_position = static_cast<size_t>(pos);
		if(result)
			*result = pos;
		return SB::kResultOk;
	}
	SB::tresult PLUGIN_API tell(SB::int64 *pos) override
	{
		*pos = m_position;
		return SB::kResultOk;
	}
};

class Module
{
	HMODULE m_handle = nullptr;
	bool m_entered = false;
public:
	SB::IPtr<SB::IPluginFactory> factory;
	Module() = default;
	explicit Module(const mpt::PathString &path) { Open(path); }
	void Open(const mpt::PathString &path)
	{
		m_handle = LoadLibraryExW(path.AsNative().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		if(!m_handle)
			return;
		auto get = reinterpret_cast<GetFactoryProc>(GetProcAddress(m_handle, "GetPluginFactory"));
		if(!get)
			return;
		auto init = reinterpret_cast<bool (PLUGIN_API *)()>(GetProcAddress(m_handle, "InitDll"));
		if(init && !init())
			return;
		m_entered = true;
		factory = SB::owned(get());
	}
	void Abandon()
	{
		factory.take();
		m_handle = nullptr;
		m_entered = false;
	}
	Module(const Module &) = delete;
	Module &operator=(const Module &) = delete;
	~Module()
	{
		factory = nullptr;
		if(m_entered)
		{
			auto exit = reinterpret_cast<bool (PLUGIN_API *)()>(GetProcAddress(m_handle, "ExitDll"));
			if(exit)
				exit();
		}
		if(m_handle)
			FreeLibrary(m_handle);
	}
};

uint32 HashClass(const ClassID &cid)
{
	uint32 hash = 2166136261u;
	for(char byte : cid)
		hash = (hash ^ static_cast<uint8>(byte)) * 16777619u;
	return hash ? hash : 1;
}

class Vst3Editor final : public CAbstractVstEditor, private HostInterface<SB::IPlugFrame>
{
	SB::IPtr<SB::IPlugView> m_view;
	SB::IPtr<SB::IPlugViewContentScaleSupport> m_scale;
	CStatic m_viewParent;
	bool m_frameSet = false, m_attached = false, m_resizing = false;
	int m_width = 0, m_height = 0;

	static bool ValidSize(int64 width, int64 height)
	{
		return width > 0 && height > 0 && width <= 16384 && height <= 16384;
	}

	CSize FrameSizeDelta() const
	{
		CRect window, client;
		GetWindowRect(&window);
		GetClientRect(&client);
		return {window.Width() - client.Width(), window.Height() - client.Height()};
	}

	bool ConstrainSize(SB::ViewRect &rect) const
	{
		return m_view->checkSizeConstraint(&rect) == SB::kResultOk
			&& ValidSize(static_cast<int64>(rect.right) - rect.left, static_cast<int64>(rect.bottom) - rect.top);
	}

	void Detach()
	{
		const bool frameSet = std::exchange(m_frameSet, false);
		if(std::exchange(m_attached, false))
			m_view->removed();
		if(frameSet)
			m_view->setFrame(nullptr);
	}

	void NotifySize(int width, int height)
	{
		if(width == m_width && height == m_height)
			return;
		m_width = width;
		m_height = height;
		SB::ViewRect rect(0, 0, width, height);
		m_view->onSize(&rect);
	}

	SB::tresult PLUGIN_API resizeView(SB::IPlugView *view, SB::ViewRect *rect) override
	{
		if(!m_frameSet || view != m_view.get() || !rect || !theApp.InGuiThread())
			return SB::kInvalidArgument;
		const auto width = static_cast<int64>(rect->right) - rect->left;
		const auto height = static_cast<int64>(rect->bottom) - rect->top;
		if(!ValidSize(width, height))
			return SB::kInvalidArgument;
		return SetSize(static_cast<int>(width), static_cast<int>(height)) ? SB::kResultOk : SB::kResultFalse;
	}

	void UpdateScale()
	{
		if(m_scale)
			m_scale->setContentScaleFactor(HighDPISupport::GetDpiForWindow(m_hWnd) / 96.0f);
	}

public:
	Vst3Editor(IMixPlugin &plugin, SB::IPtr<SB::IPlugView> view)
		: CAbstractVstEditor(plugin), HostInterface(SB::IPlugFrame_iid), m_view(std::move(view))
	{
	}

	~Vst3Editor() override { Detach(); }

	bool IsResizable() const override { return m_view->canResize() == SB::kResultTrue; }

	bool OpenEditor(CWnd *parent) override
	{
		if(!Create(IDD_PLUGINEDITOR, parent))
			return false;
		if(IsResizable())
			ModifyStyle(DS_MODALFRAME, WS_THICKFRAME, SWP_FRAMECHANGED);
		ModifyStyle(0, WS_CLIPCHILDREN);
		if(!m_viewParent.Create(nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, CRect(0, 0, 100, 100), this))
			return false;
		m_scale = Query<SB::IPlugViewContentScaleSupport>(m_view.get(), SB::IPlugViewContentScaleSupport_iid);
		UpdateScale();
		m_frameSet = true;
		m_view->setFrame(this);
		if(m_view->attached(m_viewParent.GetSafeHwnd(), SB::kPlatformTypeHWND) != SB::kResultOk)
			return false;
		m_attached = true;
		SB::ViewRect rect{};
		if(m_view->getSize(&rect) != SB::kResultOk
			|| !ValidSize(static_cast<int64>(rect.right) - rect.left, static_cast<int64>(rect.bottom) - rect.top))
			return false;
		if(!SetSize(rect.getWidth(), rect.getHeight()))
			return false;
		m_resizing = true;
		const bool opened = CAbstractVstEditor::OpenEditor(parent);
		m_resizing = false;
		return opened && SetSize(m_width, m_height);
	}

	bool SetSize(int width, int height) override
	{
		if(!ValidSize(width, height) || !m_hWnd || !m_viewParent.GetSafeHwnd())
			return false;
		if(m_resizing)
			return width == m_width && height == m_height;
		m_resizing = true;
		const auto border = FrameSizeDelta();
		{
			WindowSizeAdjuster adjuster(*this);
			SetWindowPos(nullptr, 0, 0, border.cx + width, border.cy + height, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
		}
		m_viewParent.SetWindowPos(nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
		NotifySize(width, height);
		m_resizing = false;
		return true;
	}

	void DoClose() override
	{
		Detach();
		CAbstractVstEditor::DoClose();
	}

protected:
	afx_msg void OnDestroy()
	{
		Detach();
		CAbstractVstEditor::OnDestroy();
	}

	afx_msg void OnSize(UINT type, int width, int height)
	{
		CAbstractVstEditor::OnSize(type, width, height);
		if(!m_attached || m_resizing || m_isMinimized || type == SIZE_MINIMIZED || !ValidSize(width, height))
			return;
		m_viewParent.SetWindowPos(nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
		NotifySize(width, height);
	}

	afx_msg void OnSizing(UINT edge, LPRECT bounds)
	{
		CAbstractVstEditor::OnSizing(edge, bounds);
		if(!m_attached || !IsResizable() || m_isMinimized)
			return;
		const auto border = FrameSizeDelta();
		SB::ViewRect rect(0, 0, std::max(1L, bounds->right - bounds->left - border.cx),
			std::max(1L, bounds->bottom - bounds->top - border.cy));
		if(!ConstrainSize(rect))
			return;
		const int width = rect.getWidth() + border.cx;
		const int height = rect.getHeight() + border.cy;
		if(edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT)
			bounds->left = bounds->right - width;
		else
			bounds->right = bounds->left + width;
		if(edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT)
			bounds->top = bounds->bottom - height;
		else
			bounds->bottom = bounds->top + height;
	}

	afx_msg void OnGetMinMaxInfo(MINMAXINFO *info)
	{
		// The plug-in supplies the content limits instead of the dialog template.
		DialogBase::OnGetMinMaxInfo(info);
		if(!m_attached || m_resizing || m_isMinimized || !IsResizable())
			return;
		SB::ViewRect extent(0, 0, 1, 1);
		if(ConstrainSize(extent))
		{
			const auto border = FrameSizeDelta();
			info->ptMinTrackSize = {extent.getWidth() + border.cx, extent.getHeight() + border.cy};
		}
	}

	afx_msg LRESULT OnDpiChanged(WPARAM, LPARAM position)
	{
		UpdateScale();
		const auto &bounds = *reinterpret_cast<const RECT *>(position);
		SetWindowPos(nullptr, bounds.left, bounds.top, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
		return 0;
	}

	DECLARE_MESSAGE_MAP()
};

BEGIN_MESSAGE_MAP(Vst3Editor, CAbstractVstEditor)
	ON_WM_DESTROY()
	ON_WM_SIZE()
	ON_WM_SIZING()
	ON_WM_GETMINMAXINFO()
	ON_MESSAGE(WM_DPICHANGED, OnDpiChanged)
END_MESSAGE_MAP()

struct SlotState
{
	mpt::const_byte_span component, controller;
};

SlotState ReadSlotState(mpt::const_byte_span data, const ClassID &cid)
{
	constexpr size_t headerSize = 24;
	if(data.size() < headerSize || std::memcmp(data.data(), cid.data(), cid.size()))
		return {};
	uint32le componentSize{}, controllerSize{};
	std::memcpy(&componentSize, data.data() + 16, 4);
	std::memcpy(&controllerSize, data.data() + 20, 4);
	if(componentSize > StateStream::MaxSize || controllerSize > StateStream::MaxSize
		|| componentSize > data.size() - headerSize || controllerSize > data.size() - headerSize - componentSize)
		return {};
	return {data.subspan(headerSize, componentSize), data.subspan(headerSize + componentSize, controllerSize)};
}

template <typename Call>
bool TryStateOperation(const Call &call)
{
	bool success = false;
	if(Windows::SEH::TryOrError([&] { success = call() == SB::kResultOk; }))
		ExceptionHandler::TaintProcess(ExceptionHandler::TaintReason::Plugin);
	return success;
}

class Vst3Effect final : public IMidiPlugin
{
	class ComponentHandler final : public HostInterface<V3::IComponentHandler>, public V3::IComponentHandler2
	{
		Vst3Effect *m_effect;
	public:
		explicit ComponentHandler(Vst3Effect &effect) : HostInterface(V3::IComponentHandler_iid), m_effect(&effect) {}
		SB::tresult PLUGIN_API queryInterface(const SB::TUID iid, void **object) override
		{
			if(std::memcmp(iid, V3::IComponentHandler2_iid, sizeof(SB::TUID)))
				return HostInterface::queryInterface(iid, object);
			*object = static_cast<V3::IComponentHandler2 *>(this);
			return SB::kResultOk;
		}
		SB::uint32 PLUGIN_API addRef() override { return HostInterface::addRef(); }
		SB::uint32 PLUGIN_API release() override { return HostInterface::release(); }
		SB::tresult PLUGIN_API setDirty(SB::TBool state) override
		{
			if(m_effect && state && theApp.InGuiThread())
				m_effect->SetModified();
			return SB::kResultOk;
		}
		SB::tresult PLUGIN_API requestOpenEditor(SB::FIDString name) override
		{
			if(!m_effect || (name && std::strcmp(name, V3::ViewType::kEditor)))
				return SB::kNotImplemented;
			m_effect->m_openEditor = true;
			return SB::kResultOk;
		}
		SB::tresult PLUGIN_API startGroupEdit() override { return SB::kResultOk; }
		SB::tresult PLUGIN_API finishGroupEdit() override { return SB::kResultOk; }
		void Detach() { m_effect = nullptr; }
		SB::tresult PLUGIN_API beginEdit(V3::ParamID) override { return SB::kResultOk; }
		SB::tresult PLUGIN_API endEdit(V3::ParamID) override { return SB::kResultOk; }

		SB::tresult PLUGIN_API performEdit(V3::ParamID id, V3::ParamValue value) override
		{
			if(!m_effect || !theApp.InGuiThread() || !std::isfinite(value))
				return SB::kInvalidArgument;
			const auto param = m_effect->m_parameterIndex.find(id);
			if(param == m_effect->m_parameterIndex.end())
				return SB::kResultFalse;
			m_effect->QueueParameter(param->second, static_cast<float>(std::clamp(value, 0.0, 1.0)), true);
			// Hidden parameters only have a meaning for the plug-in itself.
			if(param->second < m_effect->GetNumParameters())
				m_effect->AutomateParameter(param->second);
			else
				m_effect->SetModified();
			return SB::kResultOk;
		}

		SB::tresult PLUGIN_API restartComponent(SB::int32 flags) override
		{
			if(!m_effect || !m_effect->m_controller)
				return SB::kResultFalse;
			if((flags & V3::kParamValuesChanged) && theApp.InGuiThread())
			{
				m_effect->ReadChangedValues();
				flags &= ~V3::kParamValuesChanged;
			}
			// The plug-in may still be in the middle of its own call, so everything that
			// stops or queries it again has to wait for the next idle time.
			m_effect->m_restartFlags |= flags;
			return SB::kResultOk;
		}
	};
	std::atomic<SB::int32> m_restartFlags{0};
	std::atomic<bool> m_openEditor{false};
	std::unique_ptr<ComponentHandler> m_handler = std::make_unique<ComponentHandler>(*this);
	bool m_handlerOffered = false;

	Module m_module;
	SB::IPtr<V3::IComponent> m_component;
	SB::IPtr<V3::IAudioProcessor> m_processor;
	SB::IPtr<V3::IEditController> m_controller;
	SB::IPtr<V3::IConnectionPoint> m_componentConnection, m_controllerConnection;
	bool m_initialized = false, m_separateController = false, m_controllerInitialized = false;
	// Automatable parameters come first, followed by hidden and read-only ones.
	std::vector<V3::ParameterInfo> m_parameters;
	std::unordered_map<V3::ParamID, PlugParamIndex> m_parameterIndex;
	PlugParamIndex m_numVisibleParameters = 0;
	std::unique_ptr<std::atomic<float>[]> m_values, m_pending, m_controllerPending;
	ParameterChanges m_changes, m_outputChanges;
	// Parameters that move during the current tick, only used by the audio thread.
	struct Ramp
	{
		PlugParamIndex index;
		float from, to;
		uint32 position, length;  // In samples. The length is only known once the tick is being rendered.
	};
	std::vector<Ramp> m_ramps;
	// Inactive buses preserve their declared channel counts with null sample buffers.
	std::array<V3::Sample32 *, 64> m_inactiveChannels{};
	std::vector<V3::AudioBusBuffers> m_inputs, m_outputs;
	SB::int32 m_mainInput = -1, m_mainOutput = -1, m_sidechainInput = -1;
	struct SidechainBuffer
	{
		std::array<mixsample_t, MIXBUFFERSIZE * 2> mix{};
		std::array<float, MIXBUFFERSIZE> left{}, right{};
		std::array<float *, 2> channels{left.data(), right.data()};
	};
	std::unique_ptr<SidechainBuffer> m_sidechain;
	struct MidiInput
	{
		struct Note
		{
			SB::int32 id;
			CHANNELINDEX trackerChannel;
			uint8 channel, pitch;
		};
		static constexpr size_t MaxNotes = 1024;
		using ControllerMap = std::array<V3::ParamID, V3::kCtrlProgramChange + 1>;
		EventList eventList;
		std::vector<Note> notes;
		std::array<ControllerMap, 16> mapping;
		std::vector<std::pair<V3::ParamID, float>> pending;
		SB::int32 bus = 0;
		SB::int32 nextID = 1;
		int channels = 1;
		CHANNELINDEX trackerChannel = CHANNELINDEX_INVALID;
		MidiInput()
		{
			notes.reserve(MaxNotes);
			pending.reserve(mapping.size() * mapping[0].size());
			for(auto &map : mapping)
				map.fill(V3::kNoParamId);
		}
	};
	std::unique_ptr<MidiInput> m_midi;
	int m_outputChannels = 2;
	std::optional<bool> m_preparedInstrument;
	struct OutputBuffer
	{
		std::array<float, MIXBUFFERSIZE> left{}, right{};
		std::array<float *, 2> channels{left.data(), right.data()};
	};
	std::array<std::unique_ptr<OutputBuffer>, MaxPluginAudioOutputs> m_auxOutputs;
	size_t m_numAuxOutputs = 0;

	bool CanRouteAuxOutput(size_t bus) const
	{
		return IsInstrument() && m_mainInput < 0 && bus < m_outputs.size()
			&& static_cast<SB::int32>(bus) != m_mainOutput
			&& (m_outputs[bus].numChannels == 1 || m_outputs[bus].numChannels == 2);
	}
	uint32 m_sampleRate = 0;


	Vst3Effect(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
		: IMidiPlugin(factory, song, slot)
	{
	}

	// The set of parameters is fixed in most plug-ins, but some of them can change it at any time.
	void ReadParameters()
	{
		std::vector<V3::ParameterInfo> visible, hidden;
		const auto count = std::min<SB::int32>(m_controller->getParameterCount(), 32768);
		for(SB::int32 i = 0; i < count; i++)
		{
			V3::ParameterInfo info{};
			if(m_controller->getParameterInfo(i, info) == SB::kResultOk)
				((info.flags & (V3::ParameterInfo::kIsReadOnly | V3::ParameterInfo::kIsHidden)) ? hidden : visible).push_back(info);
		}
		const auto numVisible = static_cast<PlugParamIndex>(visible.size());
		visible.insert(visible.end(), hidden.begin(), hidden.end());
		const bool sameSet = numVisible == m_numVisibleParameters && std::equal(visible.begin(), visible.end(), m_parameters.begin(), m_parameters.end(),
			[](const auto &a, const auto &b) { return a.id == b.id; });
		if(sameSet)
		{
			m_parameters = std::move(visible);
			return;
		}
		std::unordered_map<V3::ParamID, PlugParamIndex> index;
		for(PlugParamIndex i = 0; i < visible.size(); i++)
			index.emplace(visible[i].id, i);
		auto values = std::make_unique<std::atomic<float>[]>(visible.size());
		auto pending = std::make_unique<std::atomic<float>[]>(visible.size());
		auto controllerPending = std::make_unique<std::atomic<float>[]>(visible.size());
		m_changes.Clear();
		m_changes.queues.resize(visible.size());
		m_outputChanges.Clear();
		m_outputChanges.queues.resize(visible.size());
		m_ramps.clear();
		m_ramps.reserve(std::min<size_t>(visible.size(), 256));
		m_values = std::move(values);
		m_pending = std::move(pending);
		m_controllerPending = std::move(controllerPending);
		m_parameters = std::move(visible);
		m_parameterIndex = std::move(index);
		m_numVisibleParameters = numVisible;
		ReadControllerState();
	}

	void ReadChangedValues()
	{
		for(PlugParamIndex i = 0; i < m_parameters.size(); i++)
		{
			const auto value = m_controller->getParamNormalized(m_parameters[i].id);
			if(std::isfinite(value) && !(m_parameters[i].flags & V3::ParameterInfo::kIsReadOnly))
				QueueParameter(i, static_cast<float>(std::clamp(value, 0.0, 1.0)), true);
		}
		SetModified();
	}

	void ReadControllerState()
	{
		m_ramps.clear();
		for(size_t i = 0; i < m_parameters.size(); i++)
		{
			m_values[i].store(static_cast<float>(m_controller->getParamNormalized(m_parameters[i].id)), std::memory_order_relaxed);
			m_pending[i].store(-1.0f, std::memory_order_relaxed);
			m_controllerPending[i].store(-1.0f, std::memory_order_relaxed);
		}
	}

	void QueueParameter(PlugParamIndex index, float value, bool fromController)
	{
		m_values[index].store(value, std::memory_order_relaxed);
		m_pending[index].store(value, std::memory_order_relaxed);
		m_controllerPending[index].store(fromController ? -1.0f : value, std::memory_order_relaxed);
	}

	void SlideParameter(PlugParamIndex index, PlugParamValue value, PlugParamValue from, PlugParamValue to, PlayState &playState, CHANNELINDEX chn) override
	{
		if(index >= GetNumParameters() || !std::isfinite(from) || !std::isfinite(to))
			return;
		const auto ramp = std::find_if(m_ramps.begin(), m_ramps.end(), [index](const Ramp &other) { return other.index == index; });
		// Switches and lists have nothing between their values.
		if(from == to || m_parameters[index].stepCount || (ramp == m_ramps.end() && m_ramps.size() == m_ramps.capacity()))
		{
			SetParameter(index, value, &playState, chn);
			return;
		}
		const Ramp slide{index, std::clamp(from, 0.0f, 1.0f), std::clamp(to, 0.0f, 1.0f), 0, 0};
		if(ramp == m_ramps.end())
			m_ramps.push_back(slide);
		else
			*ramp = slide;
		m_values[index].store(slide.to, std::memory_order_relaxed);
		m_pending[index].store(-1.0f, std::memory_order_relaxed);
		m_controllerPending[index].store(slide.to, std::memory_order_relaxed);
	}

	// Ramps end early if playback continues somewhere else.
	void FinishRamps()
	{
		for(const auto &ramp : m_ramps)
		{
			float expected = -1.0f;
			m_pending[ramp.index].compare_exchange_strong(expected, ramp.to, std::memory_order_relaxed);
		}
		m_ramps.clear();
	}

	void CollectRamps(uint32 frames)
	{
		for(auto &ramp : m_ramps)
		{
			if(!ramp.length)
				ramp.length = std::max(m_SndFile.m_PlayState.m_nSamplesPerTick, uint32(1));
			const auto valueAt = [&ramp](uint32 position)
			{
				return ramp.from + (ramp.to - ramp.from) * (static_cast<double>(std::min(position, ramp.length)) / ramp.length);
			};
			SB::int32 queueIndex = 0, pointIndex = 0;
			if(auto *queue = m_changes.addParameterData(m_parameters[ramp.index].id, queueIndex))
			{
				// Plug-ins interpolate between the points.
				queue->addPoint(0, valueAt(ramp.position + 1), pointIndex);
				const uint32 last = std::min(frames, ramp.length - ramp.position);
				if(last > 1)
					queue->addPoint(static_cast<SB::int32>(last - 1), valueAt(ramp.position + last), pointIndex);
			}
			ramp.position += frames;
		}
		std::erase_if(m_ramps, [](const Ramp &ramp) { return ramp.position >= ramp.length; });
	}

	// Values that the plug-in calculates itself, for example its meters.
	void ForwardOutputChanges()
	{
		for(SB::int32 i = 0; i < m_outputChanges.getParameterCount(); i++)
		{
			const auto &queue = m_outputChanges.queues[i];
			const auto param = m_parameterIndex.find(queue.id);
			if(!queue.count || param == m_parameterIndex.end() || !std::isfinite(queue.Last()))
				continue;
			// A newer value is already on its way to the plug-in.
			if(m_pending[param->second].load(std::memory_order_relaxed) >= 0.0f)
				continue;
			const auto value = static_cast<float>(std::clamp(queue.Last(), 0.0, 1.0));
			m_values[param->second].store(value, std::memory_order_relaxed);
			m_controllerPending[param->second].store(value, std::memory_order_relaxed);
		}
		m_outputChanges.Clear();
	}

	void CollectParameterChanges(uint32 frames)
	{
		m_changes.Clear();
		// A value that was set after the ramp has been started replaces it.
		std::erase_if(m_ramps, [this](const Ramp &ramp) { return m_pending[ramp.index].load(std::memory_order_relaxed) >= 0.0f; });
		for(size_t i = 0; i < m_parameters.size(); i++)
		{
			const float value = m_pending[i].exchange(-1.0f, std::memory_order_relaxed);
			if(value >= 0.0f)
				m_changes.Add(m_parameters[i].id, value);
		}
		if(frames)
			CollectRamps(frames);
		if(m_midi)
		{
			for(const auto &[id, value] : m_midi->pending)
			{
				SB::int32 queueIndex = 0, pointIndex = 0;
				if(auto *queue = m_changes.addParameterData(id, queueIndex))
					queue->addPoint(0, value, pointIndex);
			}
			m_midi->pending.clear();
		}
	}

	bool ConfigureEventInput()
	{
		const auto count = std::min<SB::int32>(m_component->getBusCount(V3::kEvent, V3::kInput), 64);
		for(SB::int32 bus = 0; bus < count; bus++)
		{
			V3::BusInfo info{};
			if(m_component->getBusInfo(V3::kEvent, V3::kInput, bus, info) != SB::kResultOk)
				continue;
			if(info.busType != V3::kMain || info.channelCount < 1)
				continue;
			if(m_component->activateBus(V3::kEvent, V3::kInput, bus, true) != SB::kResultOk)
				continue;
			m_midi = std::make_unique<MidiInput>();
			m_midi->bus = bus;
			m_midi->channels = std::min<int>(info.channelCount, static_cast<int>(m_midi->mapping.size()));
			ReadMidiMapping();
			return true;
		}
		return false;
	}

	void ReadMidiMapping()
	{
		m_midi->pending.clear();
		size_t assignments = 0;
		const auto mapping = Query<V3::IMidiMapping>(m_controller.get(), V3::IMidiMapping_iid);
		for(SB::int16 ch = 0; ch < m_midi->channels; ch++)
		{
			for(V3::CtrlNumber ctl = 0; ctl <= V3::kCtrlProgramChange; ctl++)
			{
				V3::ParamID id = V3::kNoParamId;
				if(mapping && mapping->getMidiControllerAssignment(m_midi->bus, ch, ctl, id) == SB::kResultOk && id != V3::kNoParamId)
					assignments++;
				else
					id = V3::kNoParamId;
				m_midi->mapping[ch][ctl] = id;
			}
		}
		m_changes.Clear();
		m_changes.queues.resize(m_parameters.size() + assignments);
	}

	// Returns false if the plug-in can no longer be used with a stereo signal.
	bool RefreshAudioBuses()
	{
		std::vector<V3::SpeakerArrangement> inputs, outputs;
		SB::int32 mainInput = -1, mainOutput = -1;
		if(!ReadAudioBuses(V3::kInput, inputs, mainInput) || !ReadAudioBuses(V3::kOutput, outputs, mainOutput))
			return false;
		const auto same = [](const auto &arrangements, const auto &buses)
		{
			return std::equal(arrangements.begin(), arrangements.end(), buses.begin(), buses.end(),
				[](const auto arrangement, const auto &bus) { return V3::SpeakerArr::getChannelCount(arrangement) == bus.numChannels; });
		};
		if(mainInput == m_mainInput && mainOutput == m_mainOutput && same(inputs, m_inputs) && same(outputs, m_outputs))
			return true;

		const bool sidechain = m_sidechain != nullptr;
		std::array<bool, MaxPluginAudioOutputs> routed{};
		for(size_t bus = 0; bus < routed.size(); bus++)
			routed[bus] = m_auxOutputs[bus] != nullptr;
		m_sidechain.reset();
		m_sidechainInput = -1;
		for(auto &buffer : m_auxOutputs)
			buffer.reset();
		m_numAuxOutputs = 0;
		m_mainInput = mainInput;
		m_mainOutput = mainOutput;
		if(m_mainInput >= 0)
			inputs[m_mainInput] = V3::SpeakerArr::kStereo;
		outputs[m_mainOutput] = V3::SpeakerArr::kStereo;
		m_processor->setBusArrangements(inputs.data(), static_cast<SB::int32>(inputs.size()), outputs.data(), static_cast<SB::int32>(outputs.size()));
		if(!ConfigureAudioBuses(V3::kInput, inputs.size(), m_mainInput, m_inputs)
			|| !ConfigureAudioBuses(V3::kOutput, outputs.size(), m_mainOutput, m_outputs))
			return false;
		m_outputChannels = m_outputs[m_mainOutput].numChannels;
		if(sidechain && HasSidechainInput())
			ConfigureSidechain(true);
		for(size_t bus = 0; bus < routed.size(); bus++)
			if(routed[bus])
				ConfigureAuxOutput(bus, true);
		return true;
	}

	// The plug-in has asked for something that is only allowed while it is stopped.
	void ApplyRestart(SB::int32 flags)
	{
		constexpr SB::int32 stop = V3::kReloadComponent | V3::kIoChanged | V3::kLatencyChanged;
		CriticalSection lock;
		const bool resumed = m_isResumed && (flags & stop);
		if(resumed)
			Suspend();
		if(flags & (V3::kReloadComponent | V3::kParamTitlesChanged))
		{
			ReadParameters();
			if(m_midi)
				ReadMidiMapping();
		} else if(m_midi && (flags & V3::kMidiCCAssignmentChanged))
		{
			ReadMidiMapping();
		}
		const bool usable = !(flags & (V3::kReloadComponent | V3::kIoChanged)) || RefreshAudioBuses();
		if(resumed && usable)
			Resume();
		if(flags & (V3::kReloadComponent | V3::kParamValuesChanged))
			ReadChangedValues();
	}

	void QueueMappedController(uint8 channel, V3::CtrlNumber controller, float value)
	{
		const auto id = m_midi->mapping[channel][controller];
		if(id == V3::kNoParamId)
			return;
		auto &pending = m_midi->pending;
		const auto existing = std::find_if(pending.begin(), pending.end(), [id](const auto &item) { return item.first == id; });
		if(existing != pending.end())
			existing->second = value;
		else if(pending.size() < pending.capacity())
			pending.emplace_back(id, value);
	}

	V3::Event NoteOff(const MidiInput::Note &note, float velocity) const
	{
		V3::Event event{};
		event.busIndex = m_midi->bus;
		event.type = V3::Event::kNoteOffEvent;
		event.noteOff.channel = note.channel;
		event.noteOff.pitch = note.pitch;
		event.noteOff.noteId = note.id;
		event.noteOff.velocity = velocity;
		return event;
	}

	bool ReadAudioBuses(V3::BusDirection direction, std::vector<V3::SpeakerArrangement> &arrangements, SB::int32 &main)
	{
		const auto count = m_component->getBusCount(V3::kAudio, direction);
		if(count < 0 || count > 64)
			return false;
		arrangements.resize(count);
		for(SB::int32 bus = 0; bus < count; bus++)
		{
			V3::BusInfo info{};
			if(m_component->getBusInfo(V3::kAudio, direction, bus, info) != SB::kResultOk
				|| m_processor->getBusArrangement(direction, bus, arrangements[bus]) != SB::kResultOk)
				return false;
			if(info.busType == V3::kMain && main < 0)
				main = bus;
		}
		return main >= 0 || (IsInstrument() && direction == V3::kInput);
	}

	bool ConfigureAudioBuses(V3::BusDirection direction, size_t count, SB::int32 main, std::vector<V3::AudioBusBuffers> &buffers)
	{
		buffers.resize(count);
		for(SB::int32 bus = 0; bus < static_cast<SB::int32>(count); bus++)
		{
			V3::SpeakerArrangement arrangement{};
			if(m_processor->getBusArrangement(direction, bus, arrangement) != SB::kResultOk
				|| (bus == main && arrangement != V3::SpeakerArr::kStereo
					&& !(IsInstrument() && direction == V3::kOutput && arrangement == V3::SpeakerArr::kMono)))
				return false;
			const bool active = bus == main;
			if(m_component->activateBus(V3::kAudio, direction, bus, active) != SB::kResultOk)
			{
				V3::BusInfo info{};
				if(active || m_component->getBusInfo(V3::kAudio, direction, bus, info) != SB::kResultOk
					|| (info.flags & V3::BusInfo::kDefaultActive))
					return false;
			}
			buffers[bus].numChannels = V3::SpeakerArr::getChannelCount(arrangement);
			if(direction == V3::kInput && m_sidechainInput < 0 && !active
				&& (buffers[bus].numChannels == 1 || buffers[bus].numChannels == 2))
			{
				V3::BusInfo info{};
				if(m_component->getBusInfo(V3::kAudio, direction, bus, info) == SB::kResultOk && info.busType == V3::kAux)
					m_sidechainInput = bus;
			}
			buffers[bus].channelBuffers32 = m_inactiveChannels.data();
		}
		return true;
	}

	bool Initialize()
	{
		m_module.Open(ResolveVst3Binary(m_Factory.dllPath));
		m_component = Create<V3::IComponent>(m_module.factory.get(), m_Factory.vst3Class.data(), V3::IComponent_iid);
		if(!m_component || m_component->initialize(&GetHostApplication()) != SB::kResultOk)
			return false;
		m_initialized = true;
		m_processor = Query<V3::IAudioProcessor>(m_component.get(), V3::IAudioProcessor_iid);
		if(!m_processor || m_processor->canProcessSampleSize(V3::kSample32) != SB::kResultOk)
			return false;
		std::vector<V3::SpeakerArrangement> inputs, outputs;
		if(!ReadAudioBuses(V3::kInput, inputs, m_mainInput)
			|| !ReadAudioBuses(V3::kOutput, outputs, m_mainOutput))
			return false;
		if(m_mainInput >= 0)
			inputs[m_mainInput] = V3::SpeakerArr::kStereo;
		outputs[m_mainOutput] = V3::SpeakerArr::kStereo;
		m_processor->setBusArrangements(inputs.data(), static_cast<SB::int32>(inputs.size()), outputs.data(), static_cast<SB::int32>(outputs.size()));
		if(!ConfigureAudioBuses(V3::kInput, inputs.size(), m_mainInput, m_inputs)
			|| !ConfigureAudioBuses(V3::kOutput, outputs.size(), m_mainOutput, m_outputs)
			|| !m_mixBuffer.Initialize(2, 2))
			return false;

		m_outputChannels = m_outputs[m_mainOutput].numChannels;
		if(m_pMixStruct->HasSidechain() && HasSidechainInput())
			ConfigureSidechain(true);
		for(size_t bus = 0; bus < m_pMixStruct->outputChannels.size(); bus++)
			if(m_pMixStruct->outputChannels[bus] && m_pMixStruct->outputChannels[bus] <= m_SndFile.GetNumChannels())
				ConfigureAuxOutput(bus, true);

		m_controller = Query<V3::IEditController>(m_component.get(), V3::IEditController_iid);
		if(!m_controller)
		{
			SB::TUID controllerID;
			if(m_component->getControllerClassId(controllerID) == SB::kResultOk)
				m_controller = Create<V3::IEditController>(m_module.factory.get(), controllerID, V3::IEditController_iid);
			m_separateController = m_controller != nullptr;
			if(m_controller && m_controller->initialize(&GetHostApplication()) != SB::kResultOk)
				m_controller = nullptr;
			m_controllerInitialized = m_controller != nullptr;
			if(m_controller)
			{
				m_componentConnection = Query<V3::IConnectionPoint>(m_component.get(), V3::IConnectionPoint_iid);
				m_controllerConnection = Query<V3::IConnectionPoint>(m_controller.get(), V3::IConnectionPoint_iid);
				if(m_componentConnection && m_controllerConnection)
				{
					m_componentConnection->connect(m_controllerConnection);
					m_controllerConnection->connect(m_componentConnection);
				}
			}
		}

		if(m_controller)
		{
			ReadParameters();
			StateStream state;
			if(TryStateOperation([&] { return m_component->getState(&state); }))
			{
				state.seek(0, SB::IBStream::kIBSeekSet, nullptr);
				TryStateOperation([&] { return m_controller->setComponentState(&state); });
			}
			ReadControllerState();
		}

		if(IsInstrument())
		{
			if(!ConfigureEventInput())
				return false;
			RecalculateGain();
		}
		Resume();
		if(!m_isResumed)
			return false;
		if(m_controller)
		{
			m_handlerOffered = true;
			m_controller->setComponentHandler(m_handler.get());
		}
		// New slots only need the class ID. Query state when the project is saved.
		if(m_pMixStruct->pluginData.empty())
		{
			auto &data = m_pMixStruct->pluginData;
			data.resize(m_Factory.vst3Class.size());
			std::memcpy(data.data(), m_Factory.vst3Class.data(), data.size());
		}
		return true;
	}
public:
	~Vst3Effect() override
	{
		CloseEditor();
		if(m_handlerOffered)
			m_controller->setComponentHandler(nullptr);
		Suspend();
		if(m_componentConnection && m_controllerConnection)
		{
			m_controllerConnection->disconnect(m_componentConnection);
			m_componentConnection->disconnect(m_controllerConnection);
		}
		if(m_separateController && m_controllerInitialized)
			m_controller->terminate();
		if(m_initialized)
			m_component->terminate();
	}

	// A structured exception can leave the module with invalid COM objects.
	// Keep it mapped until exit instead of calling its destructors or ExitDll.
	void AbandonAfterInitFault()
	{
		m_isResumed = m_initialized = m_controllerInitialized = false;
		if(m_handlerOffered)
		{
			m_handler->Detach();
			m_handler.release();
			m_handlerOffered = false;
		}
		m_componentConnection.take();
		m_controllerConnection.take();
		m_controller.take();
		m_processor.take();
		m_component.take();
		m_module.Abandon();
	}

	static IMixPlugin *CreateEffect(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
	{
		auto effect = std::unique_ptr<Vst3Effect>(new Vst3Effect(factory, song, slot));
		bool initialized = false;
		if(Windows::SEH::TryOrError([&] { initialized = effect->Initialize(); }))
		{
			ExceptionHandler::TaintProcess(ExceptionHandler::TaintReason::Plugin);
			effect->AbandonAfterInitFault();
			return nullptr;
		}
		return initialized ? effect.release() : nullptr;
	}

	int32 GetUID() const override { return m_Factory.pluginId2; }
	int32 GetVersion() const override { return 1; }
	void Idle() override
	{
		if(!m_controller || !theApp.InGuiThread())
			return;
		if(const auto flags = m_restartFlags.exchange(0))
			ApplyRestart(flags);
		if(m_openEditor.exchange(false) && !GetEditor() && CMainFrame::GetMainFrame())
			ToggleEditor();
		for(size_t i = 0; i < m_parameters.size(); i++)
		{
			const float value = m_controllerPending[i].exchange(-1.0f, std::memory_order_relaxed);
			if(value >= 0.0f)
				m_controller->setParamNormalized(m_parameters[i].id, value);
		}
	}
	uint32 GetLatency() const override { return m_processor->getLatencySamples(); }
	int32 GetNumPrograms() const override { return 0; }
	int32 GetCurrentProgram() override { return 0; }
	void SetCurrentProgram(int32) override {}
	int GetNumInputChannels() const override { return m_mainInput >= 0 ? 2 : 0; }
	int GetNumOutputChannels() const override { return m_outputChannels; }
	bool IsInstrument() const override { return m_Factory.isInstrument; }
	bool CanRecieveMidiEvents() override { return m_midi != nullptr; }

	void MidiCommand(const ModInstrument &instr, uint16 note, uint16 vol, CHANNELINDEX trackChannel) override
	{
		if(!m_midi)
			return;
		CriticalSection lock;
		const auto previous = std::exchange(m_midi->trackerChannel, trackChannel);
		if(note == NOTE_NOTECUT && trackChannel < MAX_CHANNELS)
		{
			std::erase_if(m_midi->notes, [&](const auto &active)
			{
				if(active.trackerChannel != trackChannel)
					return false;
				auto event = NoteOff(active, 0.0f);
				m_midi->eventList.addEvent(event);
				return true;
			});
		}
		IMidiPlugin::MidiCommand(instr, note, vol, trackChannel);
		m_midi->trackerChannel = previous;
	}

	void MoveChannel(CHANNELINDEX from, CHANNELINDEX to) override
	{
		if(!m_midi)
			return;
		IMidiPlugin::MoveChannel(from, to);
		for(auto &note : m_midi->notes)
			if(note.trackerChannel == from)
				note.trackerChannel = to;
	}

	bool MidiSend(mpt::const_byte_span bytes) override
	{
		if(!m_midi || bytes.empty())
			return false;
		CriticalSection lock;
		auto &midi = *m_midi;
		const uint8 status = mpt::byte_cast<uint8>(bytes[0]);
		const uint8 channel = status & 0x0f, type = status & 0xf0;
		if(channel >= midi.channels || bytes.size() < 2)
			return false;
		const uint8 key = mpt::byte_cast<uint8>(bytes[1]) & 0x7f;
		const uint8 value = bytes.size() >= 3 ? mpt::byte_cast<uint8>(bytes[2]) & 0x7f : 0;
		const float normalized = value / 127.0f;
		const auto room = [&] { return midi.eventList.events.size() + midi.notes.size() + 2 <= EventList::Capacity; };
		if(type == MIDIEvents::evNoteOn && value)
		{
			if(midi.notes.size() >= MidiInput::MaxNotes || !room())
				return false;
			const auto id = midi.nextID;
			if(midi.nextID == std::numeric_limits<SB::int32>::max())
				midi.nextID = 1;
			else
				midi.nextID++;
			V3::Event event{};
			event.busIndex = midi.bus;
			event.type = V3::Event::kNoteOnEvent;
			event.noteOn.channel = channel;
			event.noteOn.pitch = key;
			event.noteOn.noteId = id;
			event.noteOn.velocity = normalized;
			if(!IsSongPlaying())
				event.flags = V3::Event::kIsLive;
			midi.notes.push_back({id, midi.trackerChannel, channel, key});
			midi.eventList.addEvent(event);
		} else if(type == MIDIEvents::evNoteOff || type == MIDIEvents::evNoteOn)
		{
			const auto note = std::find_if(midi.notes.begin(), midi.notes.end(), [&](const auto &active)
			{
				return active.channel == channel && active.pitch == key
					&& (midi.trackerChannel == CHANNELINDEX_INVALID || active.trackerChannel == midi.trackerChannel);
			});
			if(note != midi.notes.end())
			{
				auto event = NoteOff(*note, normalized);
				midi.eventList.addEvent(event);
				midi.notes.erase(note);
			}
		} else if(type == MIDIEvents::evControllerChange)
		{
			if(midi.trackerChannel == CHANNELINDEX_INVALID && (key == MIDIEvents::MIDICC_AllNotesOff || key == MIDIEvents::MIDICC_AllSoundOff))
			{
				std::erase_if(midi.notes, [&](const auto &note)
				{
					if(note.channel != channel)
						return false;
					auto event = NoteOff(note, 0.0f);
					midi.eventList.addEvent(event);
					return true;
				});
			}
			if(midi.trackerChannel == CHANNELINDEX_INVALID || (key != MIDIEvents::MIDICC_AllNotesOff && key != MIDIEvents::MIDICC_AllSoundOff))
				QueueMappedController(channel, key, normalized);
		} else if(type == MIDIEvents::evPitchBend)
		{
			QueueMappedController(channel, V3::kPitchBend, (key | (value << 7)) / 16383.0f);
		} else if(type == MIDIEvents::evChannelAftertouch)
		{
			QueueMappedController(channel, V3::kAfterTouch, key / 127.0f);
		} else if(type == MIDIEvents::evProgramChange)
		{
			QueueMappedController(channel, V3::kCtrlProgramChange, key / 127.0f);
		} else if(type == MIDIEvents::evPolyAftertouch && room())
		{
			V3::Event event{};
			event.busIndex = midi.bus;
			event.type = V3::Event::kPolyPressureEvent;
			event.polyPressure.channel = channel;
			event.polyPressure.pitch = key;
			event.polyPressure.pressure = normalized;
			event.polyPressure.noteId = -1;
			midi.eventList.addEvent(event);
		} else
		{
			return false;
		}
		ResetSilence();
		return true;
	}

	void HardAllNotesOff() override
	{
		if(!m_midi)
			return;
		CriticalSection lock;
		std::erase_if(m_midi->eventList.events, [](const auto &event) { return event.type != V3::Event::kNoteOffEvent; });
		for(const auto &note : m_midi->notes)
		{
			auto event = NoteOff(note, 0.0f);
			m_midi->eventList.addEvent(event);
		}
		m_midi->notes.clear();
		for(uint8 channel = 0; channel < m_midi->channels; channel++)
		{
			auto &state = m_MidiCh[channel];
			for(auto &key : state.noteOnMap)
				std::fill(std::begin(key), std::end(key), 0);
			state.ResetProgram(m_SndFile.m_playBehaviour[kPluginDefaultProgramAndBank1]);
			state.midiPitchBendPos = EncodePitchBendParam(MIDIEvents::pitchBendCentre);
			QueueMappedController(channel, V3::kPitchBend, 0.5f);
			QueueMappedController(channel, MIDIEvents::MIDICC_HoldPedal_OnOff, 0.0f);
		}
		if(m_isResumed)
		{
			std::array<float, 64> left{}, right{};
			Process(left.data(), right.data(), static_cast<uint32>(left.size()));
		}
	}

	bool ShouldProcessSilence() override { return true; }
	bool HasEditor() const override { return m_controller != nullptr; }
	CAbstractVstEditor *OpenEditor() override
	{
		if(m_controller)
		{
			auto view = SB::owned(m_controller->createView(V3::ViewType::kEditor));
			if(view && view->isPlatformTypeSupported(SB::kPlatformTypeHWND) == SB::kResultOk)
				return new Vst3Editor(*this, std::move(view));
		}
		return IMixPlugin::OpenEditor();
	}

	PlugParamIndex GetNumParameters() const override { return m_numVisibleParameters; }
	PlugParamValue GetParameter(PlugParamIndex index) override
	{
		return index < GetNumParameters() ? m_values[index].load(std::memory_order_relaxed) : 0.f;
	}
	void SetParameter(PlugParamIndex index, PlugParamValue value, PlayState *, CHANNELINDEX) override
	{
		if(index < GetNumParameters() && std::isfinite(value))
			QueueParameter(index, std::clamp(value, 0.f, 1.f), false);
	}
	CString GetParamName(PlugParamIndex index) override { return index < GetNumParameters() ? ParameterText(m_parameters[index].title) : CString(); }
	CString GetParamLabel(PlugParamIndex index) override { return index < GetNumParameters() ? ParameterText(m_parameters[index].units) : CString(); }
	CString GetParamDisplay(PlugParamIndex index) override
	{
		V3::String128 text{};
		if(index < GetNumParameters() && m_controller->getParamStringByValue(m_parameters[index].id, GetParameter(index), text) == SB::kResultOk)
			return ParameterText(text);
		return {};
	}
	CString GetCurrentProgramName() override { return {}; }
	void SetCurrentProgramName(const CString &) override {}
	CString GetProgramName(int32) override { return {}; }
	CString GetDefaultEffectName() override { return m_Factory.libraryName.ToCString(); }

	bool HasSidechainInput() const override { return m_sidechainInput >= 0; }
	mixsample_t *GetSidechainBuffer() override { return m_sidechain ? m_sidechain->mix.data() : nullptr; }
	bool ConfigureSidechain(bool enabled) override
	{
		if(enabled == static_cast<bool>(m_sidechain))
			return true;
		if(!HasSidechainInput() || (enabled && HasRoutedAuxOutputs()))
			return false;
		std::unique_ptr<SidechainBuffer> buffer;
		if(enabled)
		{
			buffer.reset(new(std::nothrow) SidechainBuffer);
			if(!buffer)
				return false;
		}
		const bool wasResumed = m_isResumed;
		Suspend();
		const auto activate = [&](bool state)
		{
			return TryStateOperation([&] { return m_component->activateBus(V3::kAudio, V3::kInput, m_sidechainInput, state); });
		};
		const bool activated = activate(enabled);
		if(activated)
		{
			m_sidechain.swap(buffer);
			auto &bus = m_inputs[m_sidechainInput];
			bus.channelBuffers32 = m_sidechain ? m_sidechain->channels.data() : m_inactiveChannels.data();
			bus.silenceFlags = 0;
		}
		if(wasResumed)
		{
			Resume();
			if(activated && !m_isResumed)
			{
				activate(!enabled);
				m_sidechain.swap(buffer);
				auto &bus = m_inputs[m_sidechainInput];
				bus.channelBuffers32 = m_sidechain ? m_sidechain->channels.data() : m_inactiveChannels.data();
				Resume();
				return false;
			}
		}
		return activated;
	}

	void Resume() override
	{
		if(m_isResumed)
			return;
		V3::ProcessSetup setup{};
		setup.processMode = V3::kRealtime;
		setup.symbolicSampleSize = V3::kSample32;
		setup.maxSamplesPerBlock = MIXBUFFERSIZE;
		setup.sampleRate = m_SndFile.GetSampleRate();
		if(m_processor->setupProcessing(setup) != SB::kResultOk || m_component->setActive(true) != SB::kResultOk)
			return;
		// Some plug-ins only update their latency when they are asked for it after having been activated.
		m_processor->getLatencySamples();
		const auto processing = m_processor->setProcessing(true);
		if(processing != SB::kResultOk && processing != SB::kNotImplemented)
		{
			m_component->setActive(false);
			return;
		}
		m_sampleRate = m_SndFile.GetSampleRate();
		m_isResumed = true;
	}
	void Suspend() override
	{
		if(!m_isResumed)
			return;
		m_processor->setProcessing(false);
		m_component->setActive(false);
		m_isResumed = false;
	}
	void PositionChanged() override
	{
		FinishRamps();
		if(!m_isResumed)
			return;
		Suspend();
		Resume();
	}

	bool ProcessAudio(uint32 frames)
	{
		if(m_sampleRate != m_SndFile.GetSampleRate())
		{
			Suspend();
			Resume();
		}
		if(!frames || !m_isResumed)
			return false;

		for(size_t bus = 0; bus < m_outputs.size(); bus++)
		{
			if(auto *aux = m_auxOutputs[bus].get())
			{
				std::fill_n(aux->left.data(), frames, 0.0f);
				if(m_outputs[bus].numChannels == 2)
					std::fill_n(aux->right.data(), frames, 0.0f);
				m_outputs[bus].silenceFlags = 0;
			}
		}
		auto &output = m_outputs[m_mainOutput];
		output.silenceFlags = 0;
		output.channelBuffers32 = m_mixBuffer.GetOutputBufferArray();
		for(int ch = 0; ch < 2; ch++)
			std::fill_n(output.channelBuffers32[ch], frames, 0.f);
		if(m_mainInput >= 0)
		{
			auto &input = m_inputs[m_mainInput];
			input.silenceFlags = 0;
			input.channelBuffers32 = m_mixBuffer.GetInputBufferArray();
			for(int ch = 0; ch < 2; ch++)
				if(std::all_of(input.channelBuffers32[ch], input.channelBuffers32[ch] + frames, [](float sample) { return sample == 0.f; }))
					input.silenceFlags |= uint64(1) << ch;
		}
		if(m_sidechain)
		{
			auto &side = m_inputs[m_sidechainInput];
#ifdef MPT_INTMIXER
			const float scale = m_SndFile.GetPlayConfig().getIntToFloat();
#else
			const float scale = 1.0f;
#endif
			side.silenceFlags = (uint64(1) << side.numChannels) - 1;
			for(uint32 i = 0; i < frames; i++)
			{
				const float l = static_cast<float>(m_sidechain->mix[2 * i]) * scale;
				const float r = static_cast<float>(m_sidechain->mix[2 * i + 1]) * scale;
				if(side.numChannels == 1)
				{
					m_sidechain->left[i] = (l + r) * 0.5f;
					if(m_sidechain->left[i] != 0)
						side.silenceFlags = 0;
				} else
				{
					m_sidechain->left[i] = l;
					m_sidechain->right[i] = r;
					if(l != 0)
						side.silenceFlags &= ~uint64(1);
					if(r != 0)
						side.silenceFlags &= ~uint64(2);
				}
			}
		}
		V3::ProcessContext context{};
		context.sampleRate = m_sampleRate;
		context.projectTimeSamples = m_SndFile.m_PlayState.m_lTotalSampleCount;
		context.tempo = m_SndFile.m_PlayState.m_nMusicTempo.ToDouble();
		context.state = V3::ProcessContext::kTempoValid | (IsSongPlaying() ? V3::ProcessContext::kPlaying : 0);
		if(IsInstrument())
		{
			context.projectTimeMusic = m_SndFile.m_PlayState.PPQPos();
			context.state |= V3::ProcessContext::kProjectTimeMusicValid;
		}
		V3::ProcessData data;
		data.processMode = V3::kRealtime;
		data.symbolicSampleSize = V3::kSample32;
		data.numSamples = frames;
		data.numInputs = static_cast<SB::int32>(m_inputs.size());
		data.numOutputs = static_cast<SB::int32>(m_outputs.size());
		data.inputs = m_inputs.empty() ? nullptr : m_inputs.data();
		data.outputs = m_outputs.data();
		data.processContext = &context;
		CollectParameterChanges(frames);
		data.inputParameterChanges = &m_changes;
		data.outputParameterChanges = &m_outputChanges;
		data.inputEvents = m_midi ? &m_midi->eventList : nullptr;
		const bool processed = m_processor->process(data) == SB::kResultOk;
		ForwardOutputChanges();
		if(m_midi)
			m_midi->eventList.events.clear();
		if(processed && m_outputChannels == 1)
			std::copy_n(output.channelBuffers32[0], frames, output.channelBuffers32[1]);
		return processed;
	}

	bool SupportsInstrumentSend() const override { return IsInstrument() && m_mainInput < 0; }
	void RenderInstrumentSend(float *left, float *right, uint32 frames) override
	{
		if(!m_preparedInstrument)
			m_preparedInstrument = ProcessAudio(frames);
		if(*m_preparedInstrument)
			ProcessMixOps(left, right, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), frames, false);
	}

	CString GetAuxOutputName(size_t bus) const override
	{
		if(!CanRouteAuxOutput(bus))
			return {};
		V3::BusInfo info{};
		if(m_component->getBusInfo(V3::kAudio, V3::kOutput, static_cast<SB::int32>(bus), info) == SB::kResultOk)
		{
			const auto name = ParameterText(info.name);
			if(!name.IsEmpty())
				return name;
		}
		return MPT_CFORMAT("Output {}")(bus + 1);
	}

	bool ConfigureAuxOutput(size_t bus, bool enabled) override
	{
		if(!CanRouteAuxOutput(bus) || (enabled && m_sidechain))
			return false;
		if(static_cast<bool>(m_auxOutputs[bus]) == enabled)
			return true;
		std::unique_ptr<OutputBuffer> buffer;
		if(enabled)
		{
			buffer.reset(new(std::nothrow) OutputBuffer);
			if(!buffer)
				return false;
		}
		const bool wasResumed = m_isResumed;
		Suspend();
		const auto activate = [&](bool state)
		{
			return TryStateOperation([&] { return m_component->activateBus(V3::kAudio, V3::kOutput, static_cast<SB::int32>(bus), state); });
		};
		const auto updateBuffer = [&]
		{
			m_auxOutputs[bus].swap(buffer);
			m_outputs[bus].channelBuffers32 = m_auxOutputs[bus] ? m_auxOutputs[bus]->channels.data() : m_inactiveChannels.data();
		};
		const bool activated = activate(enabled);
		if(activated)
			updateBuffer();
		if(wasResumed)
		{
			Resume();
			if(activated && !m_isResumed)
			{
				activate(!enabled);
				updateBuffer();
				Resume();
				return false;
			}
		}
		if(activated)
		{
			if(enabled)
			{
				m_numAuxOutputs++;
				ResetSilence();
			} else
			{
				m_numAuxOutputs--;
			}
		}
		return activated;
	}

	bool HasRoutedAuxOutputs() const override { return m_numAuxOutputs != 0; }
	bool RenderAuxOutputs(uint32 frames) override
	{
		if(!HasRoutedAuxOutputs())
			return false;
		// The main output may be silent while a routed bus still carries audio.
		ResetSilence();
		m_preparedInstrument = ProcessAudio(frames);
		return true;
	}

	std::array<const float *, 2> GetAuxOutput(size_t bus) const override
	{
		if(!m_preparedInstrument.value_or(false) || bus >= m_auxOutputs.size() || !m_auxOutputs[bus])
			return {};
		const auto &out = *m_auxOutputs[bus];
		return {out.left.data(), m_outputs[bus].numChannels == 1 ? out.left.data() : out.right.data()};
	}

	void Process(float *left, float *right, uint32 frames) override
	{
		const auto prepared = std::exchange(m_preparedInstrument, std::nullopt);
		const bool processed = prepared ? *prepared : ProcessAudio(frames);
		if(processed)
			ProcessMixOps(left, right, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), frames);
		else
			ProcessMixOps(left, right, m_mixBuffer.GetInputBuffer(0), m_mixBuffer.GetInputBuffer(1), frames);
	}

	void SaveAllParameters() override
	{
		CriticalSection lock;
		if(m_isResumed)
		{
			CollectParameterChanges(0);
			if(m_changes.getParameterCount())
			{
				V3::ProcessData flush;
				flush.processMode = V3::kRealtime;
				flush.symbolicSampleSize = V3::kSample32;
				flush.inputParameterChanges = &m_changes;
				if(!TryStateOperation([&] { return m_processor->process(flush); }))
					return;
			}
		}
		StateStream component, controller;
		const auto &previous = m_pMixStruct->pluginData;
		if(!TryStateOperation([&] { return m_component->getState(&component); }))
		{
			if(previous.size() > m_Factory.vst3Class.size())
				return;
			component.data.clear();
		}
		if(!m_controller || !TryStateOperation([&] { return m_controller->getState(&controller); }))
		{
			const auto stored = ReadSlotState(mpt::as_span(previous), m_Factory.vst3Class).controller;
			controller.data.assign(stored.begin(), stored.end());
		}
		uint32le componentSize{};
		componentSize = static_cast<uint32>(component.data.size());
		uint32le controllerSize{};
		controllerSize = static_cast<uint32>(controller.data.size());
		auto &data = m_pMixStruct->pluginData;
		data.resize(24 + component.data.size() + controller.data.size());
		std::memcpy(data.data(), m_Factory.vst3Class.data(), 16);
		std::memcpy(data.data() + 16, &componentSize, 4);
		std::memcpy(data.data() + 20, &controllerSize, 4);
		std::copy(component.data.begin(), component.data.end(), data.begin() + 24);
		std::copy(controller.data.begin(), controller.data.end(), data.begin() + 24 + component.data.size());
	}

	void RestoreAllParameters(int32) override
	{
		const auto state = ReadSlotState(mpt::as_span(m_pMixStruct->pluginData), m_Factory.vst3Class);
		if(state.component.empty() && state.controller.empty())
			return;
		CriticalSection lock;
		const bool resumed = m_isResumed;
		Suspend();
		if(!state.component.empty())
		{
			StateStream component(state.component);
			if(TryStateOperation([&] { return m_component->setState(&component); }) && m_controller)
			{
				component.seek(0, SB::IBStream::kIBSeekSet, nullptr);
				TryStateOperation([&] { return m_controller->setComponentState(&component); });
			}
		}
		if(m_controller && !state.controller.empty())
		{
			StateStream controller(state.controller);
			TryStateOperation([&] { return m_controller->setState(&controller); });
		}
		ReadControllerState();
		if(resumed)
			Resume();
	}
};
} // namespace

mpt::PathString ResolveVst3Binary(const mpt::PathString &path)
{
	if(mpt::native_fs{}.is_directory(path))
		return path.WithTrailingSlash() + P_("Contents\\x86_64-win\\") + path.WithoutTrailingSlash().GetFilename();
	return path;
}

static std::optional<std::vector<VSTPluginLib>> ProbeVst3Effects(const mpt::PathString &path)
{
	std::vector<VSTPluginLib> result;
	Module module(ResolveVst3Binary(path));
	if(!module.factory)
		return std::nullopt;
	const auto extended = Query<SB::IPluginFactory2>(module.factory.get(), SB::IPluginFactory2_iid);
	const auto count = std::min<SB::int32>(module.factory->countClasses(), 4096);
	for(SB::int32 i = 0; i < count; i++)
	{
		SB::PClassInfo info{};
		if(module.factory->getClassInfo(i, &info) != SB::kResultOk || std::strncmp(info.category, kVstAudioEffectClass, sizeof(info.category)))
			continue;
		bool instrument = false;
		if(extended)
		{
			SB::PClassInfo2 info2{};
			if(extended->getClassInfo2(i, &info2) == SB::kResultOk)
				instrument = std::string_view(info2.subCategories, strnlen(info2.subCategories, sizeof(info2.subCategories))).find("Instrument") != std::string_view::npos;
		}
		auto &plugin = result.emplace_back(&Vst3Effect::CreateEffect, false, path,
			mpt::PathString::FromUTF8(std::string(info.name, strnlen(info.name, sizeof(info.name)))));
		std::copy_n(info.cid, plugin.vst3Class.size(), plugin.vst3Class.begin());
		plugin.pluginId1 = kVst3Magic;
		plugin.pluginId2 = static_cast<int32>(HashClass(plugin.vst3Class));
		plugin.shellPluginID = HashClass(plugin.vst3Class);
		plugin.isInstrument = instrument;
		plugin.category = instrument ? PluginCategory::Synth : PluginCategory::Effect;
	}
	return result;
}

// The application handles this command before initializing the tracker or loading settings.
bool RunVst3ScanCommand()
{
	int count = 0;
	const auto args = CommandLineToArgvW(GetCommandLineW(), &count);
	if(!args)
		return false;
	const bool scan = count == 4 && std::wstring_view(args[1]) == L"-openfmt-vst3-scan";
	if(scan)
	{
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		const auto plugins = ProbeVst3Effects(mpt::PathString::FromNative(args[2]));
		if(plugins)
		{
			std::ofstream out{std::filesystem::path(args[3]), std::ios::binary | std::ios::trunc};
			for(const auto &plugin : *plugins)
			{
				const auto name = plugin.libraryName.ToUTF8();
				uint32le size{};
				size = static_cast<uint32>(name.size());
				out.write(plugin.vst3Class.data(), plugin.vst3Class.size());
				out.write(reinterpret_cast<const char *>(&size), sizeof(size));
				out.put(plugin.isInstrument ? 1 : 0);
				out.write(name.data(), name.size());
			}
			out.close();
			if(!out)
				DeleteFileW(args[3]);
		}
		if(SUCCEEDED(initialized))
			CoUninitialize();
	}
	LocalFree(args);
	return scan;
}

static std::optional<std::string> ScanVst3Catalog(const mpt::PathString &path)
{
	wchar_t exe[32768]{};
	const DWORD exeLength = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
	std::error_code error;
	const auto absolutePath = std::filesystem::absolute(std::filesystem::path(path.WithoutTrailingSlash().AsNative()), error).native();
	if(!exeLength || exeLength >= std::size(exe) || error)
		return std::nullopt;
	const mpt::TempFileGuard output;
	const auto tempFile = output.GetFilename().AsNative();
	std::wstring command = L"\"" + std::wstring(exe) + L"\" -openfmt-vst3-scan \"" + absolutePath + L"\" \"" + tempFile + L"\"";
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION child{};
	if(CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child))
	{
		if(WaitForSingleObject(child.hProcess, 15000) != WAIT_OBJECT_0)
		{
			TerminateProcess(child.hProcess, 1);
			WaitForSingleObject(child.hProcess, 1000);
		}
		DWORD exitCode = 1;
		GetExitCodeProcess(child.hProcess, &exitCode);
		CloseHandle(child.hThread);
		CloseHandle(child.hProcess);
		if(!exitCode)
		{
			constexpr size_t maxCatalogSize = 4096 * (16 + 4 + 1 + 1024);
			const auto size = std::filesystem::file_size(std::filesystem::path(tempFile), error);
			if(!error && size <= maxCatalogSize)
			{
				std::ifstream input{std::filesystem::path(tempFile), std::ios::binary};
				std::string bytes(static_cast<size_t>(size), '\0');
				if(input.read(bytes.data(), bytes.size()))
					return bytes;
			}
		}
	}
	return std::nullopt;
}

static std::optional<std::vector<VSTPluginLib>> ReadVst3Catalog(const mpt::PathString &path, std::string_view bytes)
{
	std::vector<VSTPluginLib> result;
	while(!bytes.empty())
	{
		ClassID cid{};
		uint32le size{};
		const size_t headerSize = cid.size() + sizeof(size) + 1;
		if(bytes.size() < headerSize || result.size() >= 4096)
			return std::nullopt;
		std::memcpy(cid.data(), bytes.data(), cid.size());
		std::memcpy(&size, bytes.data() + cid.size(), sizeof(size));
		if(size > 1024 || size > bytes.size() - headerSize)
			return std::nullopt;
		const auto name = bytes.substr(headerSize, size);
		auto &plugin = result.emplace_back(&Vst3Effect::CreateEffect, false, path, mpt::PathString::FromUTF8(std::string(name)));
		plugin.vst3Class = cid;
		plugin.pluginId1 = kVst3Magic;
		plugin.pluginId2 = static_cast<int32>(HashClass(cid));
		plugin.shellPluginID = HashClass(cid);
		plugin.isInstrument = bytes[headerSize - 1] != 0;
		plugin.category = plugin.isInstrument ? PluginCategory::Synth : PluginCategory::Effect;
		bytes.remove_prefix(headerSize + size);
	}
	return result;
}

static mpt::ustring Vst3BinaryStamp(const mpt::PathString &path)
{
	WIN32_FILE_ATTRIBUTE_DATA data{};
	if(!GetFileAttributesExW(mpt::support_long_path(ResolveVst3Binary(path).AsNative()).c_str(), GetFileExInfoStandard, &data))
		return {};
	return mpt::ufmt::HEX0<8>(data.ftLastWriteTime.dwHighDateTime)
		+ mpt::ufmt::HEX0<8>(data.ftLastWriteTime.dwLowDateTime)
		+ mpt::ufmt::HEX0<8>(data.nFileSizeHigh)
		+ mpt::ufmt::HEX0<8>(data.nFileSizeLow) + UL_(":");
}

std::vector<VSTPluginLib> ScanVst3Effects(const mpt::PathString &path, bool fromCache)
{
	constexpr size_t maxCachedCatalogSize = 12000;
	const auto section = U_("VST3 Cache v2");
	auto &cache = theApp.GetPluginCache();
	const auto key = path.WithoutTrailingSlash().ToUnicode();
	const auto stamp = Vst3BinaryStamp(path);
	if(fromCache && !stamp.empty())
	{
		const auto record = cache.Read<mpt::ustring>(section, key, U_(""));
		if(record.size() <= stamp.size() + 2 * maxCachedCatalogSize && record.starts_with(stamp))
		{
			const auto encoded = record.substr(stamp.size());
			const auto bytes = mpt::decode_hex(encoded);
			if(bytes.size() * 2 == encoded.size())
			{
				if(auto plugins = ReadVst3Catalog(path, std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size())))
					return std::move(*plugins);
			}
		}
	}

	const auto bytes = ScanVst3Catalog(path);
	if(bytes)
	{
		if(auto plugins = ReadVst3Catalog(path, *bytes))
		{
			if(!stamp.empty() && bytes->size() <= maxCachedCatalogSize && stamp == Vst3BinaryStamp(path))
				cache.Write(section, key, stamp + mpt::encode_hex(mpt::as_span(*bytes)));
			else
				cache.Remove(section, key);
			return std::move(*plugins);
		}
	}
	cache.Remove(section, key);
	return {};
}

OPENMPT_NAMESPACE_END
#endif
