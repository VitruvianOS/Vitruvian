/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

// Locks and unlocks the screen through app_server the way janus does; only
// root may. As an ordinary user the request must be refused.

#include <Message.h>
#include <Messenger.h>
#include <OS.h>

#include <stdio.h>
#include <unistd.h>


static int sFailCount = 0;


static void
check(bool ok, const char* what)
{
	printf("%s: %s\n", ok ? "pass" : "FAIL", what);
	if (!ok)
		sFailCount++;
}


int
main()
{
	BMessenger server("application/x-vnd.vos-app_server");
	check(server.IsValid(), "app_server found");
	if (!server.IsValid())
		return 1;

	bool root = geteuid() == 0;

	BMessage lock(B_SESSION_LOCK);
	BMessage reply;
	status_t err = server.SendMessage(&lock, &reply, 2000000LL, 2000000LL);
	if (root) {
		check(err == B_OK && reply.what == B_REPLY, "root lock accepted");
		snooze(1000000);
		BMessage unlock(B_SESSION_UNLOCK);
		BMessage reply2;
		err = server.SendMessage(&unlock, &reply2, 2000000LL, 2000000LL);
		check(err == B_OK && reply2.what == B_REPLY, "root unlock accepted");
	} else {
		check(err != B_OK || reply.what != B_REPLY,
			"lock from an ordinary user refused");
	}

	return sFailCount == 0 ? 0 : 1;
}
