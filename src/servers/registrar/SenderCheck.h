/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef SENDER_CHECK_H
#define SENDER_CHECK_H


#include <unistd.h>

#include <Message.h>


// The registrar serves the processes of its own login: root and the user it
// runs as may talk to it. A message that never crossed a port has no
// attested sender and was posted inside the registrar itself.
static inline bool
sender_is_trusted(BMessage* message)
{
	uid_t sender = message->SenderUid();
	if (sender == (uid_t)-1 || sender == 0 || sender == geteuid())
		return true;

	if (message->IsSourceWaiting()) {
		BMessage reply(B_NOT_ALLOWED);
		message->SendReply(&reply);
	}
	return false;
}


#endif	// SENDER_CHECK_H
