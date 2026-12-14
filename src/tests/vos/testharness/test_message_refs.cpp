/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

// Sends BMessages carrying 0, 1, 16, 17 and 300 entry_refs (files,
// directories, symlinks, dangling links) through a looper port and checks
// that every ref arrives and the looper keeps serving afterwards.

#include <stdio.h>
#include <stdlib.h>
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
static const int kKinds = 5;


static void
check(bool ok, const char* what, int count)
{
	if (!ok) {
		printf("FAIL: %s (%d refs)\n", what, count);
		sFailures++;
	}
}


class RefLooper : public BLooper {
public:
	RefLooper() : BLooper("ref looper"), fSem(create_sem(0, "refs done")) {}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kRefs:
			{
				int32 expected = message->GetInt32("expected", -1);
				int32 got = 0;
				entry_ref ref;
				while (message->FindRef("refs", got, &ref) == B_OK) {
					BEntry entry(&ref);
					if (entry.InitCheck() != B_OK)
						check(false, "entry from ref", expected);
					got++;
				}
				check(got == expected, "all refs arrived", expected);
				printf("received %d of %d refs\n", (int)got, (int)expected);
				break;
			}
			case kPing:
				release_sem(fSem);
				break;
			default:
				BLooper::MessageReceived(message);
		}
	}

	sem_id fSem;
};


static void
make_entries(const char* base, int count, entry_ref* refs)
{
	BDirectory dir;
	create_directory(base, 0755);
	char path[B_PATH_NAME_LENGTH];
	for (int i = 0; i < count; i++) {
		snprintf(path, sizeof(path), "%s/e%d", base, i);
		switch (i % kKinds) {
			case 0:
			{
				FILE* f = fopen(path, "w");
				if (f != NULL)
					fclose(f);
				break;
			}
			case 1:
				mkdir(path, 0755);
				break;
			case 2:
			{
				char target[B_PATH_NAME_LENGTH];
				snprintf(target, sizeof(target), "%s/e%d", base, i - 2);
				symlink(target, path);
				break;
			}
			case 3:
			{
				char target[B_PATH_NAME_LENGTH];
				snprintf(target, sizeof(target), "%s/e%d", base, i - 2);
				symlink(target, path);
				break;
			}
			default:
				symlink("/nonexistent/target", path);
				break;
		}
		get_ref_for_path(path, &refs[i]);
	}
}


int
main()
{
	BApplication app("application/x-vnd.vos-test-message-refs");

	RefLooper* looper = new RefLooper;
	looper->Run();
	BMessenger target(looper);

	char base[64];
	snprintf(base, sizeof(base), "/tmp/test_message_refs_%d", (int)getpid());

	static const int kCounts[] = { 0, 1, 16, 17, 300 };
	for (size_t c = 0; c < sizeof(kCounts) / sizeof(kCounts[0]); c++) {
		int count = kCounts[c];
		entry_ref* refs = (entry_ref*)calloc(count + 1, sizeof(entry_ref));
		make_entries(base, count, refs);

		BMessage message(kRefs);
		message.AddInt32("expected", count);
		for (int i = 0; i < count; i++)
			message.AddRef("refs", &refs[i]);
		check(target.SendMessage(&message) == B_OK, "send refs", count);

		// the looper must still be alive for the next message
		check(target.SendMessage(kPing) == B_OK, "send ping", count);
		check(acquire_sem_etc(looper->fSem, 1, B_RELATIVE_TIMEOUT, 5000000)
			== B_OK, "looper alive after refs", count);
		free(refs);
	}

	char command[128];
	snprintf(command, sizeof(command), "rm -rf %s", base);
	system(command);

	looper->Lock();
	looper->Quit();
	printf(sFailures == 0 ? "PASS\n" : "FAIL\n");
	return sFailures == 0 ? 0 : 1;
}
