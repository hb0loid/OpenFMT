/*
 * NativePlugin.cpp
 * ----------------
 * Purpose: Common base of the plugin formats which are hosted directly (VST3, CLAP), and of their stand-in for a plugin that runs in another process.
 * Notes  : Windows x64 tracker only.
 */

#include "stdafx.h"
#include "NativePlugin.h"

#ifdef OPENFMT_WITH_VST3

#include "../../mptrack/HighDPISupport.h"
#include "../../mptrack/Mainfrm.h"
#include "../../mptrack/Mptrack.h"
#include "../../mptrack/NativeWindow.h"
#include "../../mptrack/resource.h"
#include "../../mptrack/WindowMessages.h"
#include "../AudioCriticalSection.h"
#include "../Sndfile.h"

OPENMPT_NAMESPACE_BEGIN

namespace
{

// Editor window for plugins that bring their own user interface
class NativeEditor final : public CAbstractVstEditor
{
	std::unique_ptr<PluginView> m_view;
	CStatic m_viewParent;
	bool m_attached = false, m_resizing = false;
	CSize m_size{0, 0};

	CSize FrameSizeDelta() const
	{
		CRect window, client;
		GetWindowRect(&window);
		GetClientRect(&client);
		return {window.Width() - client.Width(), window.Height() - client.Height()};
	}

	bool ConstrainSize(CSize &size) const
	{
		return m_view->Constrain(size) && PluginView::ValidSize(size.cx, size.cy);
	}

	void Detach()
	{
		if(std::exchange(m_attached, false))
			m_view->Detach();
	}

	void NotifySize(CSize size)
	{
		if(size == m_size)
			return;
		m_size = size;
		m_view->SetSize(size);
	}

	void UpdateScale() { m_view->SetDpi(HighDPISupport::GetDpiForWindow(m_hWnd)); }

public:
	NativeEditor(IMixPlugin &plugin, std::unique_ptr<PluginView> view)
		: CAbstractVstEditor(plugin), m_view(std::move(view))
	{
		m_view->onResize = [this](CSize size) { return PluginView::ValidSize(size.cx, size.cy) && theApp.InGuiThread() && SetSize(size.cx, size.cy); };
	}

	~NativeEditor() override { Detach(); }

	bool IsResizable() const override { return m_view->CanResize(); }

	bool OpenEditor(CWnd *parent) override
	{
		if(!Create(IDD_PLUGINEDITOR, parent))
			return false;
		if(IsResizable())
			ModifyStyle(DS_MODALFRAME, WS_THICKFRAME, SWP_FRAMECHANGED);
		ModifyStyle(0, WS_CLIPCHILDREN);
		if(!m_viewParent.Create(nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, CRect(0, 0, 100, 100), this))
			return false;
		UpdateScale();
		m_attached = true;
		CSize size;
		if(!m_view->Attach(NativeArea(m_viewParent.GetSafeHwnd())) || !m_view->GetSize(size) || !PluginView::ValidSize(size.cx, size.cy))
			return false;
		if(!SetSize(size.cx, size.cy))
			return false;
		m_resizing = true;
		const bool opened = CAbstractVstEditor::OpenEditor(parent);
		m_resizing = false;
		return opened && SetSize(m_size.cx, m_size.cy);
	}

	bool SetSize(int width, int height) override
	{
		if(!PluginView::ValidSize(width, height) || !m_hWnd || !m_viewParent.GetSafeHwnd())
			return false;
		if(m_resizing)
			return CSize(width, height) == m_size;
		m_resizing = true;
		const auto border = FrameSizeDelta();
		{
			WindowSizeAdjuster adjuster(*this);
			SetWindowPos(nullptr, 0, 0, border.cx + width, border.cy + height, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
		}
		m_viewParent.SetWindowPos(nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
		NotifySize({width, height});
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
		if(!m_attached || m_resizing || m_isMinimized || type == SIZE_MINIMIZED || !PluginView::ValidSize(width, height))
			return;
		m_viewParent.SetWindowPos(nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
		NotifySize({width, height});
	}

	afx_msg void OnSizing(UINT edge, LPRECT bounds)
	{
		CAbstractVstEditor::OnSizing(edge, bounds);
		if(!m_attached || !IsResizable() || m_isMinimized)
			return;
		const auto border = FrameSizeDelta();
		CSize size(std::max<LONG>(1, bounds->right - bounds->left - border.cx), std::max<LONG>(1, bounds->bottom - bounds->top - border.cy));
		if(!ConstrainSize(size))
			return;
		size += border;
		if(edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT)
			bounds->left = bounds->right - size.cx;
		else
			bounds->right = bounds->left + size.cx;
		if(edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT)
			bounds->top = bounds->bottom - size.cy;
		else
			bounds->bottom = bounds->top + size.cy;
	}

	afx_msg void OnGetMinMaxInfo(MINMAXINFO *info)
	{
		// The plugin supplies the content limits instead of the dialog template.
		DialogBase::OnGetMinMaxInfo(info);
		if(!m_attached || m_resizing || m_isMinimized || !IsResizable())
			return;
		CSize extent(1, 1);
		if(ConstrainSize(extent))
		{
			extent += FrameSizeDelta();
			info->ptMinTrackSize = {extent.cx, extent.cy};
		}
	}

	afx_msg LRESULT OnDpiChanged(WPARAM, LPARAM position)
	{
		UpdateScale();
		const auto &bounds = *reinterpret_cast<const RECT *>(position);
		SetWindowPos(nullptr, bounds.left, bounds.top, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
		return 0;
	}

	// Key press in the window of a plugin that lives in another process
	afx_msg LRESULT OnBridgeKey(WPARAM wParam, LPARAM lParam)
	{
		const MSG &current = *GetCurrentMessage();
		MSG msg{m_hWnd, current.message - WM_MOD_BRIDGE_KEYFIRST + WM_KEYFIRST, wParam, lParam, current.time, current.pt};
		return HandleKeyMessage(msg, true) ? 1 : 0;
	}

	DECLARE_MESSAGE_MAP()
};

BEGIN_MESSAGE_MAP(NativeEditor, CAbstractVstEditor)
	ON_WM_DESTROY()
	ON_WM_SIZE()
	ON_WM_SIZING()
	ON_WM_GETMINMAXINFO()
	ON_MESSAGE(WM_DPICHANGED, &NativeEditor::OnDpiChanged)
	ON_MESSAGE(WM_MOD_BRIDGE_KEYFIRST + WM_KEYDOWN - WM_KEYFIRST, &NativeEditor::OnBridgeKey)
	ON_MESSAGE(WM_MOD_BRIDGE_KEYFIRST + WM_KEYUP - WM_KEYFIRST, &NativeEditor::OnBridgeKey)
	ON_MESSAGE(WM_MOD_BRIDGE_KEYFIRST + WM_SYSKEYDOWN - WM_KEYFIRST, &NativeEditor::OnBridgeKey)
	ON_MESSAGE(WM_MOD_BRIDGE_KEYFIRST + WM_SYSKEYUP - WM_KEYFIRST, &NativeEditor::OnBridgeKey)
END_MESSAGE_MAP()

}  // namespace


PluginTransport NativePlugin::GetTransport() const
{
	if(m_remoteTransport)
		return *m_remoteTransport;
	const auto &state = m_SndFile.m_PlayState;
	return {state.m_nMusicTempo.ToDouble(), state.PPQPos(), static_cast<int64>(state.m_lTotalSampleCount), m_SndFile.GetSampleRate(), state.m_nSamplesPerTick, IsSongPlaying() ? 1u : 0u};
}


void NativePlugin::ParameterEdited(PlugParamIndex index)
{
	if(m_listener)
		m_listener->ParameterEdited(index);
	else
		AutomateParameter(index);
}


void NativePlugin::StateChanged()
{
	if(m_listener)
		m_listener->StateChanged();
	else
		SetModified();
}


void NativePlugin::EditorRequested()
{
	if(m_listener)
		m_listener->EditorRequested();
	else
		m_openEditor = true;
}


void NativePlugin::Idle()
{
	if(m_openEditor.exchange(false) && !GetEditor() && CMainFrame::GetMainFrame())
		ToggleEditor();
}


CAbstractVstEditor *NativePlugin::OpenEditor()
{
	if(auto view = CreateView())
		return new NativeEditor(*this, std::move(view));
	return IMixPlugin::OpenEditor();
}


void NativePlugin::MidiCommand(const ModInstrument &instr, uint16 note, uint16 vol, CHANNELINDEX trackChannel)
{
	if(!CanRecieveMidiEvents())
		return;
	CriticalSection lock;
	const auto previous = std::exchange(m_midiTrackerChannel, trackChannel);
	if(note == NOTE_NOTECUT && trackChannel < MAX_CHANNELS)
		CutNotes(trackChannel);
	IMidiPlugin::MidiCommand(instr, note, vol, trackChannel);
	m_midiTrackerChannel = previous;
}


void NativePlugin::MoveChannel(CHANNELINDEX from, CHANNELINDEX to)
{
	if(!CanRecieveMidiEvents())
		return;
	IMidiPlugin::MoveChannel(from, to);
	MoveNotes(from, to);
}


void NativePlugin::ResetMidiState(uint8 channels)
{
	for(uint8 channel = 0; channel < channels; channel++)
	{
		auto &state = m_MidiCh[channel];
		for(auto &key : state.noteOnMap)
			std::fill(std::begin(key), std::end(key), uint8(0));
		state.ResetProgram(m_SndFile.m_playBehaviour[kPluginDefaultProgramAndBank1]);
		state.midiPitchBendPos = EncodePitchBendParam(MIDIEvents::pitchBendCentre);
	}
}


bool NativePlugin::ConfigureSidechain(bool enabled)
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
	const bool activated = ActivateSidechain(enabled);
	if(activated)
	{
		m_sidechain.swap(buffer);
		UpdateBuffers();
	}
	if(wasResumed)
	{
		Resume();
		if(activated && !m_isResumed)
		{
			ActivateSidechain(!enabled);
			m_sidechain.swap(buffer);
			UpdateBuffers();
			Resume();
			return false;
		}
	}
	return activated;
}


void NativePlugin::PrepareSidechain(uint32 frames)
{
	// The process that hosts a bridged plugin has already received the result.
	if(!m_sidechain || m_remoteTransport)
		return;
#ifdef MPT_INTMIXER
	const float scale = m_SndFile.GetPlayConfig().getIntToFloat();
#else
	const float scale = 1.0f;
#endif
	for(uint32 i = 0; i < frames; i++)
	{
		m_sidechain->left[i] = static_cast<float>(m_sidechain->mix[2 * i]) * scale;
		m_sidechain->right[i] = static_cast<float>(m_sidechain->mix[2 * i + 1]) * scale;
	}
}


bool NativePlugin::ConfigureAuxOutput(size_t bus, bool enabled)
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
	const bool activated = ActivateAuxOutput(bus, enabled);
	if(activated)
	{
		m_auxOutputs[bus].swap(buffer);
		UpdateBuffers();
	}
	if(wasResumed)
	{
		Resume();
		if(activated && !m_isResumed)
		{
			ActivateAuxOutput(bus, !enabled);
			m_auxOutputs[bus].swap(buffer);
			UpdateBuffers();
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


void NativePlugin::RenderInstrumentSend(float *left, float *right, uint32 frames)
{
	if(!m_preparedInstrument)
		m_preparedInstrument = ProcessAudio(frames);
	if(*m_preparedInstrument)
		ProcessMixOps(left, right, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), frames, false);
}


bool NativePlugin::RenderAuxOutputs(uint32 frames)
{
	if(!HasRoutedAuxOutputs())
		return false;
	// The main output may be silent while a routed bus still carries audio.
	ResetSilence();
	m_preparedInstrument = ProcessAudio(frames);
	return true;
}


std::array<const float *, 2> NativePlugin::GetAuxOutput(size_t bus) const
{
	if(!m_preparedInstrument.value_or(false) || bus >= m_auxOutputs.size() || !m_auxOutputs[bus])
		return {};
	const auto &out = *m_auxOutputs[bus];
	return {out.left.data(), GetAuxOutputChannels(bus) == 1 ? out.left.data() : out.right.data()};
}


void NativePlugin::Process(float *left, float *right, uint32 frames)
{
	const auto prepared = std::exchange(m_preparedInstrument, std::nullopt);
	const bool processed = prepared ? *prepared : ProcessAudio(frames);
	if(processed)
		ProcessMixOps(left, right, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), frames);
	else if(GetNumInputChannels())  // There is nothing to pass through if the plugin only generates sound.
		ProcessMixOps(left, right, m_mixBuffer.GetInputBuffer(0), m_mixBuffer.GetInputBuffer(1), frames);
}


void NativePlugin::ProcessSilence()
{
	constexpr uint32 frames = 64;
	const bool wasResumed = m_isResumed;
	Resume();
	for(uint32 ch = 0; ch < 2; ch++)
		std::fill_n(m_mixBuffer.GetInputBuffer(ch), frames, 0.0f);
	if(m_sidechain)
	{
		std::fill_n(m_sidechain->left.data(), frames, 0.0f);
		std::fill_n(m_sidechain->right.data(), frames, 0.0f);
	}
	ProcessAudio(frames);
	if(!wasResumed)
		Suspend();
}


IMixPlugin *CreateNativePlugin(VSTPluginLib &factory, CSoundFile &song, SNDMIXPLUGIN &slot)
{
#ifndef _WIN32
	// Plugins for Windows run in Wine
	if(!factory.IsNative())
		return CreateBridgedPlugin(factory, song, slot);
#endif
	if(factory.useBridge && !IsPluginHostProcess())
		return CreateBridgedPlugin(factory, song, slot);
	return factory.pluginId1 == kClapMagic ? CreateClapPlugin(factory, song, slot) : CreateVst3Effect(factory, song, slot);
}

OPENMPT_NAMESPACE_END

#endif // OPENFMT_WITH_VST3
