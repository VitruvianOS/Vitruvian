/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

// Paths the file manager and the shell depend on: entry renames and moves,
// message runners and a menu with shared items.

#include <Application.h>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <Menu.h>
#include <MenuItem.h>
#include <MessageRunner.h>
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


static void
touch(const char* path)
{
	BFile file(path, B_READ_WRITE | B_CREATE_FILE);
}


int
main()
{
	BApplication app("application/x-vnd.vos-test_desktop_paths");

	BDirectory root;
	create_directory("dp_root", 0755);
	root.SetTo("dp_root");
	create_directory("dp_root/a", 0755);
	create_directory("dp_root/b", 0755);
	create_directory("dp_root/full", 0755);
	touch("dp_root/full/x");
	touch("dp_root/f1");
	touch("dp_root/f2");

	BEntry a("dp_root/a");
	BEntry b("dp_root/b");
	check(a.Rename("c") == B_OK, "rename dir to new name");
	BEntry c("dp_root/c");
	check(c.Exists(), "renamed dir exists");

	BEntry f1("dp_root/f1");
	check(f1.Rename("f2", false) == B_FILE_EXISTS,
		"rename onto file without clobber refused");
	check(f1.Rename("f2", true) == B_OK,
		"rename onto file with clobber");

	BEntry f2("dp_root/f2");
	check(f2.Rename("b", true) != B_OK,
		"file over a directory refused");
	check(BEntry("dp_root/b").Exists(), "directory still there");

	BEntry cc("dp_root/c");
	status_t err = cc.Rename("full", true);
	check(err != B_OK, "directory over non-empty directory refused");
	check(BEntry("dp_root/full/x").Exists(), "non-empty target untouched");
	check(BEntry("dp_root/c").Exists(), "source kept after failed rename");

	BEntry cd("dp_root/c");
	check(cd.Rename("b", true) == B_OK,
		"directory over empty directory with clobber");

	// A message runner from a normal user, then its own params.
	BMessenger self(&app);
	BMessage msg('tick');
	BMessageRunner runner(self, &msg, 50000, 2);
	check(runner.InitCheck() == B_OK, "message runner registers");
	bigtime_t interval = 0;
	int32 count = 0;
	check(runner.GetInfo(&interval, &count) == B_OK && interval == 50000,
		"message runner info readable by owner");
	check(runner.SetInterval(100000) == B_OK, "owner sets interval");

	// Menu items: one item per menu.
	BMenu m1("m1"), m2("m2");
	BMenuItem* item = new BMenuItem("one", new BMessage('one'));
	check(m1.AddItem(item), "menu add item");
	check(!m2.AddItem(item), "same item refused by second menu");
	check(m1.CountItems() == 1 && m2.CountItems() == 0, "menus intact");

	// Clipboard-free sanity: remove everything.
	create_directory("dp_root", 0755);
	BEntry("dp_root/b").Remove();
	BEntry("dp_root/f2").Remove();
	BEntry("dp_root/full/x").Remove();
	BEntry("dp_root/full").Remove();
	BEntry("dp_root").Remove();

	return sFailCount == 0 ? 0 : 1;
}
