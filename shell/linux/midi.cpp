/*
 * midi.cpp
 * --------
 * Purpose: MIDI input the way Windows gives it, on top of RtMidi.
 * Authors: OpenFMT
 */

#include "system.h"

#include "../../include/rtmidi/RtMidi.h"

#include <chrono>
#include <deque>
#include <memory>

namespace
{

struct Input
{
	std::unique_ptr<RtMidiIn> device;
	std::mutex lock;
	std::deque<MIDIHDR *> buffers;
	DWORD_PTR proc = 0, user = 0;
	std::chrono::steady_clock::time_point start;
	bool running = false;

	void Tell(UINT message, DWORD_PTR first, DWORD_PTR second)
	{
		if(proc)
			reinterpret_cast<void(CALLBACK *)(HMIDIIN, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR)>(proc)(reinterpret_cast<HMIDIIN>(this), message, user, first, second);
	}
};

Input *I(HMIDIIN handle) { return reinterpret_cast<Input *>(handle); }

std::unique_ptr<RtMidiIn> Open()
{
	try
	{
		return std::make_unique<RtMidiIn>(RtMidi::UNSPECIFIED, "OpenFMT");
	} catch(const RtMidiError &)
	{
		return nullptr;
	}
}

// Спрашивать список портов заново при каждом обращении дорого: каждый раз подключаться к ALSA
RtMidiIn *Lister()
{
	static const std::unique_ptr<RtMidiIn> lister = Open();
	return lister.get();
}

void Received(double, std::vector<unsigned char> *message, void *data)
{
	auto &input = *static_cast<Input *>(data);
	if(message->empty() || !input.running)
		return;
	const DWORD time = static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - input.start).count());
	if(message->front() != 0xF0)
	{
		DWORD packed = 0;
		for(size_t i = 0; i < std::min<size_t>(message->size(), 3); i++)
			packed |= static_cast<DWORD>((*message)[i]) << (8 * i);
		input.Tell(MIM_DATA, packed, time);
		return;
	}
	for(size_t at = 0; at < message->size();)
	{
		MIDIHDR *buffer = nullptr;
		{
			const std::lock_guard guard(input.lock);
			if(input.buffers.empty())
				return;
			buffer = input.buffers.front();
			input.buffers.pop_front();
		}
		const size_t count = std::min<size_t>(message->size() - at, buffer->dwBufferLength);
		memcpy(buffer->lpData, message->data() + at, count);
		buffer->dwBytesRecorded = static_cast<DWORD>(count);
		buffer->dwFlags = (buffer->dwFlags & ~MHDR_INQUEUE) | MHDR_DONE;
		at += count;
		input.Tell(MIM_LONGDATA, reinterpret_cast<DWORD_PTR>(buffer), time);
	}
}

}  // namespace

extern "C"
{

UINT WINAPI midiInGetNumDevs(void)
{
	try
	{
		return Lister() ? Lister()->getPortCount() : 0;
	} catch(const RtMidiError &)
	{
		return 0;
	}
}

MMRESULT WINAPI midiInGetDevCapsW(UINT_PTR index, LPMIDIINCAPSW caps, UINT)
{
	if(index >= midiInGetNumDevs())
		return MMSYSERR_BADDEVICEID;
	*caps = {};
	const std::string name = Lister()->getPortName(static_cast<unsigned int>(index));
	lstrcpynW(caps->szPname, WideText(name.data(), name.size()).c_str(), MAXPNAMELEN);
	return MMSYSERR_NOERROR;
}

MMRESULT WINAPI midiInOpen(HMIDIIN *out, UINT index, DWORD_PTR proc, DWORD_PTR user, DWORD)
{
	auto input = std::make_unique<Input>();
	input->device = Open();
	if(!input->device)
		return MMSYSERR_NODRIVER;
	try
	{
		if(index >= input->device->getPortCount())
			return MMSYSERR_BADDEVICEID;
		input->device->ignoreTypes(false, false, true);
		input->device->setCallback(Received, input.get());
		input->device->openPort(index, "Input");
	} catch(const RtMidiError &)
	{
		return MMSYSERR_ALLOCATED;
	}
	input->proc = proc;
	input->user = user;
	*out = reinterpret_cast<HMIDIIN>(input.release());
	I(*out)->Tell(MIM_OPEN, 0, 0);
	return MMSYSERR_NOERROR;
}

MMRESULT WINAPI midiInStart(HMIDIIN handle)
{
	I(handle)->start = std::chrono::steady_clock::now();
	I(handle)->running = true;
	return MMSYSERR_NOERROR;
}

MMRESULT WINAPI midiInStop(HMIDIIN handle)
{
	I(handle)->running = false;
	return MMSYSERR_NOERROR;
}

MMRESULT WINAPI midiInReset(HMIDIIN handle)
{
	I(handle)->running = false;
	const std::lock_guard guard(I(handle)->lock);
	for(MIDIHDR *buffer : I(handle)->buffers)
		buffer->dwFlags = (buffer->dwFlags & ~MHDR_INQUEUE) | MHDR_DONE;
	I(handle)->buffers.clear();
	return MMSYSERR_NOERROR;
}

MMRESULT WINAPI midiInClose(HMIDIIN handle)
{
	I(handle)->device.reset();
	I(handle)->Tell(MIM_CLOSE, 0, 0);
	delete I(handle);
	return MMSYSERR_NOERROR;
}

MMRESULT WINAPI midiInPrepareHeader(HMIDIIN, LPMIDIHDR buffer, UINT)
{
	buffer->dwFlags |= MHDR_PREPARED;
	return MMSYSERR_NOERROR;
}

MMRESULT WINAPI midiInUnprepareHeader(HMIDIIN, LPMIDIHDR buffer, UINT)
{
	buffer->dwFlags &= ~MHDR_PREPARED;
	return MMSYSERR_NOERROR;
}

MMRESULT WINAPI midiInAddBuffer(HMIDIIN handle, LPMIDIHDR buffer, UINT)
{
	const std::lock_guard guard(I(handle)->lock);
	buffer->dwFlags = (buffer->dwFlags & ~MHDR_DONE) | MHDR_INQUEUE;
	I(handle)->buffers.push_back(buffer);
	return MMSYSERR_NOERROR;
}

}  // extern "C"
