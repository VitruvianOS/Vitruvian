/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

// Renaming an attribute onto its own name must succeed and keep the data;
// an ordinary rename must move it.

#include <File.h>
#include <fs_attr.h>
#include <Node.h>
#include <TypeConstants.h>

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
	const char* path = "test_attr_rename.tmp";
	BFile file(path, B_READ_WRITE | B_CREATE_FILE | B_ERASE_FILE);
	if (file.InitCheck() != B_OK) {
		printf("FAIL: cannot create %s\n", path);
		return 1;
	}

	char data[4] = { 'x', 'y', 'z', 0 };
	attr_info info;

	check(file.WriteAttr("a", B_STRING_TYPE, 0, data, 4) == 4, "write attr");

	check(file.RenameAttr("a", "a") == B_OK, "rename onto itself");
	check(file.GetAttrInfo("a", &info) == B_OK && info.size == 4,
		"attribute kept after self-rename");

	check(file.RenameAttr("a", "b") == B_OK, "rename a to b");
	check(file.GetAttrInfo("a", &info) != B_OK, "old name gone");
	check(file.GetAttrInfo("b", &info) == B_OK && info.size == 4,
		"new name present");

	unlink(path);
	return sFailCount == 0 ? 0 : 1;
}
