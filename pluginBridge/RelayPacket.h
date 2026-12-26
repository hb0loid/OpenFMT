/*
 * RelayPacket.h
 * -------------
 * Purpose: What the tracker for Linux and the plugin hosts that it runs in Wine tell each other.
 * Notes  : Both sides share files in /dev/shm as their memory. Neither can wait for the events of the other or send messages to its windows,
 *          so this goes through the standard input and output of the host.
 * Authors: OpenFMT
 */

#pragma once

#include <cstdint>

struct RelayPacket
{
	enum Type : uint32_t
	{
		OpenEvent,  // Wine → Linux: the host will use this event; followed by its name (UTF-8, as many bytes as message says)
		Signal,     // the event has been set
		Post,       // for a window of the other side, nobody waits for the answer
		Send,       // for a window of the other side, to be answered
		Reply,      // wParam is the answer
	};
	uint32_t type = Signal;
	uint32_t id = 0;       // of the event or of the message to be answered
	uint32_t window = 0;
	uint32_t message = 0;
	uint64_t wParam = 0;
	uint64_t lParam = 0;
};
static_assert(sizeof(RelayPacket) == 32);

// Set to a number which is different for each host
#define OPENFMT_RELAY_VARIABLE "OPENFMT_PLUGIN_RELAY"

// Message for a window of a host, once the tracker has put it into its own window
inline constexpr unsigned int RelayShowWindow = 0x8000 + 77;
