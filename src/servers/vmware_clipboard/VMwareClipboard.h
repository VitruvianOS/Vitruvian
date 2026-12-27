// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.

// The text clipboard of the VMware "backdoor" interface. The hypervisor call
// is passed in, so the framing is testable on any host.
#ifndef VMWARE_CLIPBOARD_H
#define VMWARE_CLIPBOARD_H


#include <stdint.h>

#include <string>


namespace VMware {


enum {
	kGetPointerLocation	= 4,
	kGetSelectionLength	= 6,
	kGetNextPiece		= 7,
	kSetSelectionLength	= 8,
	kSetNextPiece		= 9
};

// Longest text the host takes through this interface.
static const uint32_t kMaxClipboardLength = 65436;

// Returns EAX.
typedef uint32_t (*BackdoorCall)(uint16_t command, uint32_t argument,
	void* cookie);


// False while the pointer is out of the guest window: the host then reports
// an x of -100.
inline bool
IsPointerInGuest(BackdoorCall call, void* cookie)
{
	return (int16_t)(call(kGetPointerLocation, 0, cookie) >> 16) != -100;
}


// True when the host has a text it has not handed out yet. Windows hosts
// send CRLF line ends, which become LF.
inline bool
ReadHostClipboard(BackdoorCall call, void* cookie, std::string& text)
{
	uint32_t length = call(kGetSelectionLength, 0, cookie);
	// 0xffffffff means nothing new.
	if (length == 0 || length > kMaxClipboardLength)
		return false;

	std::string data;
	data.reserve(length);
	for (uint32_t offset = 0; offset < length; offset += 4) {
		uint32_t piece = call(kGetNextPiece, 0, cookie);
		for (uint32_t i = 0; i < 4 && offset + i < length; i++)
			data += (char)((piece >> (8 * i)) & 0xff);
	}

	text.clear();
	for (size_t i = 0; i < data.size() && data[i] != '\0'; i++) {
		if (data[i] == '\r' && i + 1 < data.size() && data[i + 1] == '\n')
			continue;
		text += data[i];
	}
	return !text.empty();
}


inline bool
WriteHostClipboard(BackdoorCall call, void* cookie, const std::string& text)
{
	if (text.size() > kMaxClipboardLength)
		return false;

	uint32_t length = (uint32_t)text.size();
	call(kSetSelectionLength, length, cookie);
	for (uint32_t offset = 0; offset < length; offset += 4) {
		uint32_t piece = 0;
		for (uint32_t i = 0; i < 4 && offset + i < length; i++)
			piece |= (uint32_t)(uint8_t)text[offset + i] << (8 * i);
		call(kSetNextPiece, piece, cookie);
	}
	return true;
}


}	// namespace VMware


#endif	// VMWARE_CLIPBOARD_H
