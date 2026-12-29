// Copyright 2026, Angelo Scarnà. All rights reserved.

// Host test of GuestSettings.h. From the tree root:
//   g++ -std=c++11 -Wall -Isrc/preferences/vmware -o guest_settings_test src/tests/host/vmware_guest_settings_test.cpp
//   ./guest_settings_test

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <GuestSettings.h>


static int sFailures = 0;

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			printf("FAIL line %d: %s\n", __LINE__, #cond); \
			sFailures++; \
		} \
	} while (0)


int
main()
{
	char path[] = "/tmp/guest_settings_XXXXXX";
	int file = mkstemp(path);
	if (file < 0)
		return 1;
	close(file);

	// an empty file keeps everything on, and the Desktop
	VMware::GuestSettings settings;
	settings.Load(path);
	CHECK(settings.clipboard && settings.dragAndDrop && settings.deskbarIcon);
	CHECK(settings.sharedFolders);
	CHECK(settings.dropFolder.empty());

	settings.clipboard = false;
	settings.deskbarIcon = false;
	settings.sharedFolders = false;
	settings.dropFolder = "/home/u/My files = here";
	CHECK(settings.Save(path));
	VMware::GuestSettings loaded;
	loaded.Load(path);
	CHECK(!loaded.clipboard && loaded.dragAndDrop && !loaded.deskbarIcon);
	CHECK(!loaded.sharedFolders);
	CHECK(loaded.dropFolder == "/home/u/My files = here");

	CHECK(!settings.Save("/nonexistent/vmware_guest"));

	unlink(path);
	if (sFailures == 0)
		printf("guest_settings_test: all passed\n");
	return sFailures == 0 ? 0 : 1;
}
