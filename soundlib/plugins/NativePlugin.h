/*
 * NativePlugin.h
 * --------------
 * Purpose: Common base of the plugin formats which are hosted directly (VST3, CLAP), and of their stand-in for a plugin that runs in another process.
 * Notes  : Windows x64 tracker only.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "Vst3Effect.h"

#ifdef OPENFMT_WITH_VST3

#include "PlugInterface.h"
#include "../../mptrack/AbstractVstEditor.h"

#include <functional>
#include <optional>

OPENMPT_NAMESPACE_BEGIN

// Playback position as seen by a plugin
struct PluginTransport
{
	double tempo = 125.0, beat = 0.0;
	int64 samplePosition = 0;
	uint32 sampleRate = 48000;
	uint32 samplesPerTick = 0;
	uint32 playing = 0;
};


// Contents of a plugin's editor window
class PluginView
{
public:
	virtual ~PluginView() = default;
	virtual bool Attach(HWND parent) = 0;
	virtual void Detach() = 0;
	virtual bool GetSize(CSize &size) = 0;
	virtual bool CanResize() = 0;
	// Adjusts the size to the nearest one that the plugin supports
	virtual bool Constrain(CSize &size) = 0;
	virtual void SetSize(CSize size) = 0;
	virtual void SetDpi(int dpi) = 0;

	static bool ValidSize(int64 width, int64 height) { return width > 0 && height > 0 && width <= 16384 && height <= 16384; }

	// The plugin wants to have its window resized
	std::function<bool(CSize)> onResize;
};


class NativePlugin : public IMidiPlugin
{
public:
	// The process which hosts a bridged plugin passes these on to the tracker.
	class Listener
	{
	public:
		virtual ~Listener() = default;
		virtual void ParameterEdited(PlugParamIndex index) = 0;
		virtual void StateChanged() = 0;
		virtual void EditorRequested() = 0;
	};

	struct SidechainBuffer
	{
		std::array<mixsample_t, MIXBUFFERSIZE * 2> mix{};
		std::array<float, MIXBUFFERSIZE> left{}, right{};
		std::array<float *, 2> channels{left.data(), right.data()};
	};
	struct OutputBuffer
	{
		std::array<float, MIXBUFFERSIZE> left{}, right{};
		std::array<float *, 2> channels{left.data(), right.data()};
	};

protected:
	std::unique_ptr<SidechainBuffer> m_sidechain;
	std::array<std::unique_ptr<OutputBuffer>, MaxPluginAudioOutputs> m_auxOutputs;
	size_t m_numAuxOutputs = 0;
	std::optional<bool> m_preparedInstrument;
	std::atomic<bool> m_openEditor{false};
	std::atomic<uint32> m_revision{0};

private:
	Listener *m_listener = nullptr;
	const PluginTransport *m_remoteTransport = nullptr;
	CHANNELINDEX m_midiTrackerChannel = CHANNELINDEX_INVALID;

public:
	using IMidiPlugin::IMidiPlugin;

	// Used in the process which only hosts this plugin
	void SetRemote(Listener &listener, const PluginTransport &transport)
	{
		m_listener = &listener;
		m_remoteTransport = &transport;
	}
	PluginTransport GetTransport() const;
	// Changes whenever the plugin gets different parameters or buses
	uint32 GetRevision() const { return m_revision; }

	// Renders m_mixBuffer, the sidechain and the additional outputs. Returns false if there is no output.
	virtual bool ProcessAudio(uint32 frames) = 0;
	// Some plugins only take over changes together with audio. For plugins that are not being played at the moment.
	void ProcessSilence();
	virtual std::unique_ptr<PluginView> CreateView() = 0;
	// Text for any value of a parameter, not only for the current one
	virtual CString GetDisplayOf(PlugParamIndex index, PlugParamValue value) = 0;
	CString GetParamDisplay(PlugParamIndex index) override { return GetDisplayOf(index, GetParameter(index)); }

	virtual bool SendMidi(mpt::const_byte_span data, CHANNELINDEX trackerChannel) = 0;
	virtual void CutNotes(CHANNELINDEX trackerChannel) = 0;
	virtual void MoveNotes(CHANNELINDEX from, CHANNELINDEX to) = 0;

	SidechainBuffer *GetSidechain() { return m_sidechain.get(); }
	OutputBuffer *GetAuxBuffer(size_t bus) { return bus < m_auxOutputs.size() ? m_auxOutputs[bus].get() : nullptr; }

	// Number of channels of an additional output, or 0 if there is no such output
	virtual int GetAuxOutputChannels(size_t bus) const = 0;
	bool CanRouteAuxOutput(size_t bus) const { return SupportsInstrumentSend() && GetAuxOutputChannels(bus) > 0; }

	void Idle() override;
	int32 GetUID() const override { return m_Factory.pluginId2; }
	int32 GetVersion() const override { return 1; }
	int32 GetNumPrograms() const override { return 0; }
	int32 GetCurrentProgram() override { return 0; }
	void SetCurrentProgram(int32) override {}
	CString GetCurrentProgramName() override { return {}; }
	void SetCurrentProgramName(const CString &) override {}
	CString GetProgramName(int32) override { return {}; }
	CString GetDefaultEffectName() override { return m_Factory.libraryName.ToCString(); }
	bool IsInstrument() const override { return m_Factory.isInstrument; }
	bool ShouldProcessSilence() override { return true; }
	CAbstractVstEditor *OpenEditor() override;

	void MidiCommand(const ModInstrument &instr, uint16 note, uint16 vol, CHANNELINDEX trackChannel) override;
	void MoveChannel(CHANNELINDEX from, CHANNELINDEX to) override;
	bool MidiSend(mpt::const_byte_span data) override { return SendMidi(data, m_midiTrackerChannel); }

	mixsample_t *GetSidechainBuffer() override { return m_sidechain ? m_sidechain->mix.data() : nullptr; }
	bool ConfigureSidechain(bool enabled) override;
	bool SupportsInstrumentSend() const override { return IsInstrument() && GetNumInputChannels() == 0; }
	void RenderInstrumentSend(float *left, float *right, uint32 frames) override;
	bool ConfigureAuxOutput(size_t bus, bool enabled) override;
	bool HasRoutedAuxOutputs() const override { return m_numAuxOutputs != 0; }
	bool RenderAuxOutputs(uint32 frames) override;
	std::array<const float *, 2> GetAuxOutput(size_t bus) const override;
	void Process(float *left, float *right, uint32 frames) override;

protected:
	// Switch the bus while the plugin is suspended
	virtual bool ActivateSidechain(bool enabled) = 0;
	virtual bool ActivateAuxOutput(size_t bus, bool enabled) = 0;
	// m_sidechain or m_auxOutputs have changed
	virtual void UpdateBuffers() {}

	// Converts the mix of the sidechain source to floating point
	void PrepareSidechain(uint32 frames);
	// All notes have been turned off: forget the state of the MIDI channels
	void ResetMidiState(uint8 channels);

	void ParameterEdited(PlugParamIndex index);
	void StateChanged();
	void EditorRequested();
};


// Creates a stand-in for a plugin that runs in its own process
IMixPlugin *CreateBridgedPlugin(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot);
// The application handles this command before initializing the tracker or loading settings.
bool RunPluginHostCommand();
// This process only hosts a single plugin for the tracker
bool IsPluginHostProcess();

// Creates a plugin of any native format, in a process of its own if the user wants that
IMixPlugin *CreateNativePlugin(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot);
// In-process creation of the individual formats
IMixPlugin *CreateVst3Effect(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot);
IMixPlugin *CreateClapPlugin(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot);


// One of the plugins in a file
struct NativePluginClass
{
	decltype(VSTPluginLib::classID) id{};
	std::string name;  // UTF-8
	bool isInstrument = false;
};
// Lists the plugins in a file, or returns nothing if the file is not a valid plugin. Loads the file into the current process.
std::optional<std::vector<NativePluginClass>> ProbeVst3Effects(const mpt::PathString &path);
std::optional<std::vector<NativePluginClass>> ProbeClapPlugins(const mpt::PathString &path);
// Does the same in another process, unless the result is already known
std::vector<VSTPluginLib> ScanNativePlugins(const mpt::PathString &path, bool fromCache);
// The application handles this command before initializing the tracker or loading settings.
#ifndef _WIN32
// Loads a VST2 plugin in a separate process: a library that breaks the process is not a plugin
bool IsWorkingVst2Plugin(const mpt::PathString &path);
#endif

bool RunPluginScanCommand();
// The file that contains the code of a plugin, which may be a folder
mpt::PathString ResolveNativePluginBinary(const mpt::PathString &path);

OPENMPT_NAMESPACE_END

#endif // OPENFMT_WITH_VST3
