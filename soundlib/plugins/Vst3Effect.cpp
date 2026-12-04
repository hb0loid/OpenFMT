/*
 * Vst3Effect.cpp
 * Windows x64 VST 3 effect hosting using the Steinberg VST 3 interfaces.
 */
#include "stdafx.h"
#include "Vst3Effect.h"

#ifdef OPENFMT_WITH_VST3
#include "PlugInterface.h"
#include "../AudioCriticalSection.h"
#include "../Sndfile.h"
#include "mpt/fs/fs.hpp"
#include "../../common/mptFileTemporary.h"
#include <filesystem>
#include <fstream>
#include <shellapi.h>

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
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

class HostApplication final : public HostInterface<V3::IHostApplication>
{
public:
	HostApplication() : HostInterface(V3::IHostApplication_iid) {}
	SB::tresult PLUGIN_API getName(V3::String128 name) override
	{
		constexpr char16_t host[] = u"OpenFMT";
		std::fill_n(name, 128, 0);
		std::copy(std::begin(host), std::end(host), name);
		return SB::kResultOk;
	}
	SB::tresult PLUGIN_API createInstance(SB::TUID, SB::TUID, void **object) override
	{
		*object = nullptr;
		return SB::kNoInterface;
	}
};

class ParameterQueue final : public HostInterface<V3::IParamValueQueue>
{
public:
	V3::ParamID id = 0;
	V3::ParamValue value = 0;
	SB::int32 offset = 0, count = 0;
	ParameterQueue() : HostInterface(V3::IParamValueQueue_iid) {}
	V3::ParamID PLUGIN_API getParameterId() override { return id; }
	SB::int32 PLUGIN_API getPointCount() override { return count; }
	SB::tresult PLUGIN_API getPoint(SB::int32 index, SB::int32 &position, V3::ParamValue &paramValue) override
	{
		if(index != 0 || count != 1)
			return SB::kInvalidArgument;
		position = offset;
		paramValue = value;
		return SB::kResultOk;
	}
	SB::tresult PLUGIN_API addPoint(SB::int32 position, V3::ParamValue paramValue, SB::int32 &index) override
	{
		offset = position;
		value = paramValue;
		count = 1;
		index = 0;
		return SB::kResultOk;
	}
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
		queue.offset = 0;
		queue.value = value;
		queue.count = 1;
	}
};

CString ParameterText(const V3::String128 &text)
{
	const auto end = std::find(std::begin(text), std::end(text), 0);
	return CString(std::wstring(text, end).c_str());
}

class StateStream final : public HostInterface<SB::IBStream>
{
	size_t m_position = 0;
public:
	static constexpr size_t MaxSize = 64 * 1024 * 1024;
	std::vector<std::byte> data;
	StateStream() : HostInterface(SB::IBStream_iid) {}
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
	explicit Module(const mpt::PathString &path)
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

class Vst3Effect final : public IMixPlugin
{
	HostApplication m_host;
	Module m_module;
	SB::IPtr<V3::IComponent> m_component;
	SB::IPtr<V3::IAudioProcessor> m_processor;
	SB::IPtr<V3::IEditController> m_controller;
	SB::IPtr<V3::IConnectionPoint> m_componentConnection, m_controllerConnection;
	bool m_initialized = false, m_separateController = false, m_controllerInitialized = false;
	std::vector<V3::ParameterInfo> m_parameters;
	std::unique_ptr<std::atomic<float>[]> m_values, m_pending;
	ParameterChanges m_changes;
	uint32 m_sampleRate = 0;


	Vst3Effect(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
		: IMixPlugin(factory, song, slot), m_module(ResolveVst3Binary(factory.dllPath))
	{
	}

	void ReadControllerState()
	{
		for(size_t i = 0; i < m_parameters.size(); i++)
		{
			m_values[i].store(static_cast<float>(m_controller->getParamNormalized(m_parameters[i].id)), std::memory_order_relaxed);
			m_pending[i].store(-1.0f, std::memory_order_relaxed);
		}
	}

	void CollectParameterChanges()
	{
		m_changes.Clear();
		for(size_t i = 0; i < m_parameters.size(); i++)
		{
			const float value = m_pending[i].exchange(-1.0f, std::memory_order_relaxed);
			if(value >= 0.0f)
				m_changes.Add(m_parameters[i].id, value);
		}
	}

	bool Initialize()
	{
		m_component = Create<V3::IComponent>(m_module.factory.get(), m_Factory.vst3Class.data(), V3::IComponent_iid);
		if(!m_component || m_component->initialize(&m_host) != SB::kResultOk)
			return false;
		m_initialized = true;
		m_processor = Query<V3::IAudioProcessor>(m_component.get(), V3::IAudioProcessor_iid);
		if(!m_processor || m_processor->canProcessSampleSize(V3::kSample32) != SB::kResultOk
			|| m_component->getBusCount(V3::kAudio, V3::kInput) != 1
			|| m_component->getBusCount(V3::kAudio, V3::kOutput) != 1)
			return false;
		V3::SpeakerArrangement inputs = V3::SpeakerArr::kStereo, outputs = V3::SpeakerArr::kStereo;
		m_processor->setBusArrangements(&inputs, 1, &outputs, 1);
		if(m_processor->getBusArrangement(V3::kInput, 0, inputs) != SB::kResultOk || inputs != V3::SpeakerArr::kStereo
			|| m_processor->getBusArrangement(V3::kOutput, 0, outputs) != SB::kResultOk || outputs != V3::SpeakerArr::kStereo
			|| m_component->activateBus(V3::kAudio, V3::kInput, 0, true) != SB::kResultOk
			|| m_component->activateBus(V3::kAudio, V3::kOutput, 0, true) != SB::kResultOk
			|| !m_mixBuffer.Initialize(2, 2))
			return false;

		m_controller = Query<V3::IEditController>(m_component.get(), V3::IEditController_iid);
		if(!m_controller)
		{
			SB::TUID controllerID;
			if(m_component->getControllerClassId(controllerID) == SB::kResultOk)
				m_controller = Create<V3::IEditController>(m_module.factory.get(), controllerID, V3::IEditController_iid);
			m_separateController = m_controller != nullptr;
			if(m_controller && m_controller->initialize(&m_host) != SB::kResultOk)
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
			const auto count = std::min<SB::int32>(m_controller->getParameterCount(), 32768);
			for(SB::int32 i = 0; i < count; i++)
			{
				V3::ParameterInfo info{};
				if(m_controller->getParameterInfo(i, info) == SB::kResultOk && !(info.flags & (V3::ParameterInfo::kIsReadOnly | V3::ParameterInfo::kIsHidden)))
					m_parameters.push_back(info);
			}
			m_values = std::make_unique<std::atomic<float>[]>(m_parameters.size());
			m_pending = std::make_unique<std::atomic<float>[]>(m_parameters.size());
			m_changes.queues.resize(m_parameters.size());
			StateStream state;
			if(m_component->getState(&state) == SB::kResultOk)
			{
				state.seek(0, SB::IBStream::kIBSeekSet, nullptr);
				m_controller->setComponentState(&state);
			}
			ReadControllerState();
		}

		Resume();
		if(!m_isResumed)
			return false;
		// Persist the full class ID even if the component supplies no state.
		if(m_pMixStruct->pluginData.size() <= m_Factory.vst3Class.size())
			SaveAllParameters();
		return true;
	}
public:
	~Vst3Effect() override
	{
		CloseEditor();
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

	static IMixPlugin *CreateEffect(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
	{
		auto effect = std::unique_ptr<Vst3Effect>(new Vst3Effect(factory, song, slot));
		return effect->Initialize() ? effect.release() : nullptr;
	}

	int32 GetUID() const override { return m_Factory.pluginId2; }
	int32 GetVersion() const override { return 1; }
	void Idle() override {}
	uint32 GetLatency() const override { return m_processor->getLatencySamples(); }
	int32 GetNumPrograms() const override { return 0; }
	int32 GetCurrentProgram() override { return 0; }
	void SetCurrentProgram(int32) override {}
	int GetNumInputChannels() const override { return 2; }
	int GetNumOutputChannels() const override { return 2; }
	bool IsInstrument() const override { return false; }
	bool CanRecieveMidiEvents() override { return false; }
	bool ShouldProcessSilence() override { return true; }
	bool HasEditor() const override { return false; }

	PlugParamIndex GetNumParameters() const override { return static_cast<PlugParamIndex>(m_parameters.size()); }
	PlugParamValue GetParameter(PlugParamIndex index) override
	{
		return index < m_parameters.size() ? m_values[index].load(std::memory_order_relaxed) : 0.f;
	}
	void SetParameter(PlugParamIndex index, PlugParamValue value, PlayState *, CHANNELINDEX) override
	{
		if(index < m_parameters.size() && std::isfinite(value))
		{
			value = std::clamp(value, 0.f, 1.f);
			m_values[index].store(value, std::memory_order_relaxed);
			m_pending[index].store(value, std::memory_order_relaxed);
		}
	}
	CString GetParamName(PlugParamIndex index) override { return index < m_parameters.size() ? ParameterText(m_parameters[index].title) : CString(); }
	CString GetParamLabel(PlugParamIndex index) override { return index < m_parameters.size() ? ParameterText(m_parameters[index].units) : CString(); }
	CString GetParamDisplay(PlugParamIndex index) override
	{
		V3::String128 text{};
		if(index < m_parameters.size() && m_controller->getParamStringByValue(m_parameters[index].id, GetParameter(index), text) == SB::kResultOk)
			return ParameterText(text);
		return {};
	}
	CString GetCurrentProgramName() override { return {}; }
	void SetCurrentProgramName(const CString &) override {}
	CString GetProgramName(int32) override { return {}; }
	CString GetDefaultEffectName() override { return m_Factory.libraryName.ToCString(); }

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
		if(!m_isResumed)
			return;
		Suspend();
		Resume();
	}

	void Process(float *left, float *right, uint32 frames) override
	{
		if(m_sampleRate != m_SndFile.GetSampleRate())
		{
			Suspend();
			Resume();
		}
		if(!frames)
			return;
		if(!m_isResumed)
		{
			ProcessMixOps(left, right, m_mixBuffer.GetInputBuffer(0), m_mixBuffer.GetInputBuffer(1), frames);
			return;
		}

		V3::AudioBusBuffers input{}, output{};
		input.numChannels = output.numChannels = 2;
		input.channelBuffers32 = m_mixBuffer.GetInputBufferArray();
		output.channelBuffers32 = m_mixBuffer.GetOutputBufferArray();
		for(int ch = 0; ch < 2; ch++)
		{
			if(std::all_of(input.channelBuffers32[ch], input.channelBuffers32[ch] + frames, [](float sample) { return sample == 0.f; }))
				input.silenceFlags |= uint64(1) << ch;
			std::fill_n(output.channelBuffers32[ch], frames, 0.f);
		}
		V3::ProcessContext context{};
		context.sampleRate = m_sampleRate;
		context.projectTimeSamples = m_SndFile.m_PlayState.m_lTotalSampleCount;
		context.tempo = m_SndFile.m_PlayState.m_nMusicTempo.ToDouble();
		context.state = V3::ProcessContext::kTempoValid | (IsSongPlaying() ? V3::ProcessContext::kPlaying : 0);
		V3::ProcessData data;
		data.processMode = V3::kRealtime;
		data.symbolicSampleSize = V3::kSample32;
		data.numSamples = frames;
		data.numInputs = data.numOutputs = 1;
		data.inputs = &input;
		data.outputs = &output;
		data.processContext = &context;
		CollectParameterChanges();
		data.inputParameterChanges = &m_changes;
		if(m_processor->process(data) == SB::kResultOk)
			ProcessMixOps(left, right, output.channelBuffers32[0], output.channelBuffers32[1], frames);
		else
			ProcessMixOps(left, right, input.channelBuffers32[0], input.channelBuffers32[1], frames);
	}

	void SaveAllParameters() override
	{
		CriticalSection lock;
		if(m_isResumed)
		{
			CollectParameterChanges();
			if(m_changes.getParameterCount())
			{
				V3::ProcessData flush;
				flush.processMode = V3::kRealtime;
				flush.symbolicSampleSize = V3::kSample32;
				flush.inputParameterChanges = &m_changes;
				m_processor->process(flush);
			}
		}
		StateStream component, controller;
		const bool gotComponent = m_component->getState(&component) == SB::kResultOk;
		if(!gotComponent && m_pMixStruct->pluginData.size() > m_Factory.vst3Class.size())
			return;
		if(!gotComponent)
			component.data.clear();
		if(!m_controller || m_controller->getState(&controller) != SB::kResultOk)
			controller.data.clear();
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
		const auto &data = m_pMixStruct->pluginData;
		if(data.size() < 24 || std::memcmp(data.data(), m_Factory.vst3Class.data(), 16))
			return;
		uint32le componentSize{}, controllerSize{};
		std::memcpy(&componentSize, data.data() + 16, 4);
		std::memcpy(&controllerSize, data.data() + 20, 4);
		if(componentSize > StateStream::MaxSize || controllerSize > StateStream::MaxSize
			|| componentSize > data.size() - 24 || controllerSize > data.size() - 24 - componentSize)
			return;
		CriticalSection lock;
		const bool resumed = m_isResumed;
		Suspend();
		if(componentSize)
		{
			StateStream component({data.data() + 24, componentSize});
			if(m_component->setState(&component) == SB::kResultOk && m_controller)
			{
				component.seek(0, SB::IBStream::kIBSeekSet, nullptr);
				m_controller->setComponentState(&component);
			}
		}
		if(m_controller && controllerSize)
		{
			StateStream controller({data.data() + 24 + componentSize, controllerSize});
			m_controller->setState(&controller);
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

static std::vector<VSTPluginLib> ProbeVst3Effects(const mpt::PathString &path)
{
	std::vector<VSTPluginLib> result;
	Module module(ResolveVst3Binary(path));
	if(!module.factory)
		return result;
	const auto extended = Query<SB::IPluginFactory2>(module.factory.get(), SB::IPluginFactory2_iid);
	const auto count = std::min<SB::int32>(module.factory->countClasses(), 4096);
	for(SB::int32 i = 0; i < count; i++)
	{
		SB::PClassInfo info{};
		if(module.factory->getClassInfo(i, &info) != SB::kResultOk || std::strncmp(info.category, kVstAudioEffectClass, sizeof(info.category)))
			continue;
		if(extended)
		{
			SB::PClassInfo2 info2{};
			if(extended->getClassInfo2(i, &info2) == SB::kResultOk
				&& std::string_view(info2.subCategories, strnlen(info2.subCategories, sizeof(info2.subCategories))).find("Instrument") != std::string_view::npos)
				continue;
		}
		auto &plugin = result.emplace_back(&Vst3Effect::CreateEffect, false, path,
			mpt::PathString::FromUTF8(std::string(info.name, strnlen(info.name, sizeof(info.name)))));
		std::copy_n(info.cid, plugin.vst3Class.size(), plugin.vst3Class.begin());
		plugin.pluginId1 = kVst3Magic;
		plugin.pluginId2 = static_cast<int32>(HashClass(plugin.vst3Class));
		plugin.shellPluginID = HashClass(plugin.vst3Class);
		plugin.category = PluginCategory::Effect;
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
		std::ofstream out{std::filesystem::path(args[3]), std::ios::binary | std::ios::trunc};
		for(const auto &plugin : plugins)
		{
			const auto name = plugin.libraryName.ToUTF8();
			uint32le size{};
			size = static_cast<uint32>(name.size());
			out.write(plugin.vst3Class.data(), plugin.vst3Class.size());
			out.write(reinterpret_cast<const char *>(&size), sizeof(size));
			out.write(name.data(), name.size());
		}
		if(SUCCEEDED(initialized))
			CoUninitialize();
	}
	LocalFree(args);
	return scan;
}

std::vector<VSTPluginLib> ScanVst3Effects(const mpt::PathString &path)
{
	std::vector<VSTPluginLib> result;
	wchar_t exe[32768]{};
	const DWORD exeLength = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
	std::error_code error;
	const auto absolutePath = std::filesystem::absolute(std::filesystem::path(path.WithoutTrailingSlash().AsNative()), error).native();
	if(!exeLength || exeLength >= std::size(exe) || error)
		return result;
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
			std::ifstream input{std::filesystem::path(tempFile), std::ios::binary};
			while(result.size() < 4096)
			{
				ClassID cid{};
				uint32le size{};
				if(!input.read(cid.data(), cid.size()) || !input.read(reinterpret_cast<char *>(&size), sizeof(size)) || size > 1024)
					break;
				std::string name(size, '\0');
				if(!input.read(name.data(), name.size()))
					break;
				auto &plugin = result.emplace_back(&Vst3Effect::CreateEffect, false, path, mpt::PathString::FromUTF8(name));
				plugin.vst3Class = cid;
				plugin.pluginId1 = kVst3Magic;
				plugin.pluginId2 = static_cast<int32>(HashClass(cid));
				plugin.shellPluginID = HashClass(cid);
				plugin.category = PluginCategory::Effect;
			}
		}
	}
	return result;
}

OPENMPT_NAMESPACE_END
#endif
