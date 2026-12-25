/*
 * Copyright 2001-2009, Haiku.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Pahtz <pahtz@yahoo.com.au>
 *		Axel Dörfler, axeld@pinc-software.de
 */


/*!	Class for low-overhead port-based messaging */


#include <ServerLink.h>

#include <stdlib.h>
#include <string.h>
#include <new>

#include <ServerProtocol.h>


namespace BPrivate {


ServerLink::ServerLink()
{
}


ServerLink::~ServerLink()
{
}


void
ServerLink::SetTo(port_id sender, port_id receiver)
{
	fSender->SetPort(sender);
	fReceiver->SetPort(receiver);
}


status_t
ServerLink::FlushWithReply(int32& code)
{
	const port_id sender = SenderPort();
	const port_id receiver = ReceiverPort();

	status_t status = Flush(B_INFINITE_TIMEOUT, true);
	if (status < B_OK)
		return status;

	// The reply port is ours and outlives the server: a request to a dead
	// server, or one overtaken by a reconnect that moved the link to new
	// ports, would wait forever.
	static const bigtime_t kReplyPollInterval = 500000;
	for (;;) {
		status = GetNextMessage(code, kReplyPollInterval);
		if (status != B_TIMED_OUT)
			return status;

		if (SenderPort() != sender || ReceiverPort() != receiver)
			return B_BAD_PORT_ID;

		port_info info;
		team_info team;
		if (get_port_info(SenderPort(), &info) != B_OK
			|| get_team_info(info.team, &team) != B_OK) {
			return B_BAD_PORT_ID;
		}
	}
}


}	// namespace BPrivate
