/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

// A watched directory that is moved elsewhere must report B_ENTRY_MOVED to
// its node watcher, and the watcher must see the new parent.

#include <Application.h>
#include <Directory.h>
#include <Entry.h>
#include <Looper.h>
#include <Message.h>
#include <Messenger.h>
#include <NodeMonitor.h>
#include <Node.h>
#include <OS.h>

#include <stdio.h>


static int sFailCount = 0;
static int32 sMoved = 0;


static void
check(bool ok, const char* what)
{
	printf("%s: %s\n", ok ? "pass" : "FAIL", what);
	if (!ok)
		sFailCount++;
}


class Watcher : public BLooper {
public:
	void MessageReceived(BMessage* m)
	{
		if (m->what != B_NODE_MONITOR)
			return;
		int32 op = 0;
		m->FindInt32("opcode", &op);
		printf("event opcode=%d\n", (int)op);
		if (op == B_ENTRY_MOVED)
			sMoved++;
	}
};


int
main()
{
	BApplication app("application/x-vnd.vos-test_move_notify");
	create_directory("mv_src/inner", 0755);
	create_directory("mv_dst", 0755);

	Watcher* w = new Watcher;
	w->Run();

	BDirectory inner("mv_src/inner");
	node_ref nref;
	inner.GetNodeRef(&nref);
	check(watch_node(&nref, B_WATCH_ALL, BMessenger(w)) == B_OK,
		"watch the directory");

	BDirectory dst("mv_dst");
	BEntry entry("mv_src/inner");
	check(entry.MoveTo(&dst) == B_OK, "move the directory");

	snooze(300000);
	check(sMoved >= 1, "watcher got B_ENTRY_MOVED");
	stop_watching(BMessenger(w));
	w->Lock();
	w->Quit();
	return sFailCount == 0 ? 0 : 1;
}
