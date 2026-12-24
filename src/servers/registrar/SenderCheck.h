/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef SENDER_CHECK_H
#define SENDER_CHECK_H


#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <Message.h>

#include <MessagePrivate.h>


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


// Messages the registrar posts to itself carry neither a team nor a uid.
static inline bool
sender_is_internal(BMessage* message)
{
	BMessage::Private privateMessage(message);
	return privateMessage.SenderTeam() == (team_id)-1
		&& message->SenderUid() == (uid_t)-1;
}


// True when the sender is the given team, root or the registrar itself.
static inline bool
sender_may_act_for_team(BMessage* message, team_id team)
{
	if (sender_is_internal(message) || message->SenderUid() == 0)
		return true;

	team_id sender = BMessage::Private(message).SenderTeam();
	return sender == team || sender == getpid();
}


// True when the sender is the app_server, root or the registrar itself.
static inline bool
sender_is_app_server(BMessage* message)
{
	if (sender_is_internal(message) || message->SenderUid() == 0)
		return true;
	if (BMessage::Private(message).SenderTeam() == getpid())
		return true;

	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/exe",
		(int)BMessage::Private(message).SenderTeam());
	char target[256];
	ssize_t length = readlink(path, target, sizeof(target) - 1);
	if (length < 0)
		return false;
	target[length] = '\0';
	return strcmp(target, "/system/servers/app_server") == 0;
}


#endif	// SENDER_CHECK_H
