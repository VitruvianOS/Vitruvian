/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

// Ref edge cases: more refs than the per-message cap limit in one folder,
// entries removed or renamed after the ref was made, a folder that may be
// searched but not read, and link entries (to file, dangling, loop).

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <Application.h>
#include <Directory.h>
#include <Entry.h>
#include <Looper.h>
#include <Message.h>
#include <Messenger.h>
#include <OS.h>

static const uint32 kRefs = 'tref';
static const uint32 kPing = 'ping';

static int sFailures = 0;


static void
check(bool ok, const char* what)
{
	if (!ok) {
		printf("FAIL: %s\n", what);
		sFailures++;
	}
}


class RefLooper : public BLooper {
public:
	RefLooper() : BLooper("ref looper"), fSem(create_sem(0, "refs done")),
		fGot(0) {}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kRefs:
			{
				entry_ref ref;
				fGot = 0;
				while (message->FindRef("refs", fGot, &ref) == B_OK)
					fGot++;
				release_sem(fSem);
				break;
			}
			default:
				BLooper::MessageReceived(message);
		}
	}

	sem_id fSem;
	int32 fGot;
};


int
main()
{
	BApplication app("application/x-vnd.vos-test-message-refs-edge");

	RefLooper* looper = new RefLooper;
	looper->Run();
	BMessenger target(looper);

	char base[64];
	snprintf(base, sizeof(base), "/tmp/test_refs_edge_%d", (int)getpid());
	create_directory(base, 0755);

	// 1: more refs than the cap limit, all in one folder
	static const int kMany = 1500;
	BMessage many(kRefs);
	char path[B_PATH_NAME_LENGTH];
	for (int i = 0; i < kMany; i++) {
		snprintf(path, sizeof(path), "%s/m%d", base, i);
		FILE* f = fopen(path, "w");
		if (f != NULL)
			fclose(f);
		entry_ref ref;
		if (get_ref_for_path(path, &ref) == B_OK)
			many.AddRef("refs", &ref);
	}
	check(target.SendMessage(&many) == B_OK, "send many refs");
	check(acquire_sem_etc(looper->fSem, 1, B_RELATIVE_TIMEOUT, 5000000)
		== B_OK, "many refs delivered");
	check(looper->fGot == kMany, "all many refs arrived");

	// 2: removed and renamed while the message is queued
	entry_ref gone, moved;
	snprintf(path, sizeof(path), "%s/gone", base);
	fclose(fopen(path, "w"));
	get_ref_for_path(path, &gone);
	snprintf(path, sizeof(path), "%s/moved", base);
	fclose(fopen(path, "w"));
	get_ref_for_path(path, &moved);
	BMessage flight(kRefs);
	flight.AddRef("refs", &gone);
	flight.AddRef("refs", &moved);
	check(target.SendMessage(&flight) == B_OK, "send in-flight refs");
	BEntry(&gone).Remove();
	BEntry(&moved).Rename("moved2");
	check(acquire_sem_etc(looper->fSem, 1, B_RELATIVE_TIMEOUT, 5000000)
		== B_OK, "in-flight refs delivered");
	check(looper->fGot == 2, "in-flight refs arrived");
	check(BEntry(&gone).InitCheck() == B_OK, "removed ref still inits");
	check(!BEntry(&gone).Exists(), "removed ref does not exist");

	// 3: folder with search but no read permission
	snprintf(path, sizeof(path), "%s/dark", base);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/dark/f", base);
	fclose(fopen(path, "w"));
	entry_ref dark;
	get_ref_for_path(path, &dark);
	snprintf(path, sizeof(path), "%s/dark", base);
	chmod(path, 0311);
	check(BEntry(&dark).InitCheck() == B_OK, "entry in unreadable folder");
	chmod(path, 0000);
	if (geteuid() != 0)
		check(BEntry(&dark).Exists() == false, "closed folder hides entry");
	chmod(path, 0755);

	// 5: links
	snprintf(path, sizeof(path), "%s/real", base);
	fclose(fopen(path, "w"));
	char link[B_PATH_NAME_LENGTH];
	snprintf(link, sizeof(link), "%s/tofile", base);
	symlink(path, link);
	entry_ref toFile;
	get_ref_for_path(link, &toFile);
	BEntry linkEntry(&toFile);
	check(linkEntry.IsSymLink(), "ref names the link itself");
	check(BEntry(&toFile, true).IsFile(), "traversed link is the file");

	snprintf(link, sizeof(link), "%s/dangling", base);
	symlink("/nonexistent/target", link);
	entry_ref dangling;
	get_ref_for_path(link, &dangling);
	check(BEntry(&dangling).IsSymLink(), "dangling link is a link");
	check(BEntry(&dangling, true).InitCheck() != B_OK
		|| !BEntry(&dangling, true).Exists(), "dangling traverse fails");

	snprintf(link, sizeof(link), "%s/loop", base);
	symlink(link, link);
	entry_ref loop;
	get_ref_for_path(link, &loop);
	check(BEntry(&loop).IsSymLink(), "loop link is a link");
	check(BEntry(&loop, true).InitCheck() != B_OK, "loop traverse fails");

	char command[128];
	snprintf(command, sizeof(command), "rm -rf %s", base);
	system(command);

	looper->Lock();
	looper->Quit();
	printf(sFailures == 0 ? "PASS\n" : "FAIL\n");
	return sFailures == 0 ? 0 : 1;
}
