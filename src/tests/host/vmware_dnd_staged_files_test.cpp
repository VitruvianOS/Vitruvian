// Copyright 2026, Angelo Scarnà. All rights reserved.

// Host test of StagedFiles.h. From the tree root:
//   g++ -std=c++17 -Wall -Isrc/add-ons/vmware_dnd -o staged_files_test src/tests/host/vmware_dnd_staged_files_test.cpp
//   ./staged_files_test

#include <stdio.h>
#include <stdlib.h>

#include <fstream>

#include <StagedFiles.h>


namespace fs = std::filesystem;

static int sFailures = 0;

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			printf("FAIL line %d: %s\n", __LINE__, #cond); \
			sFailures++; \
		} \
	} while (0)


static void
write_file(const fs::path& path, const char* text)
{
	std::ofstream(path) << text;
}


static std::string
read_file(const fs::path& path)
{
	std::ifstream stream(path);
	std::string text;
	std::getline(stream, text);
	return text;
}


int
main()
{
	char temporary[] = "/tmp/staged_files_XXXXXX";
	if (mkdtemp(temporary) == NULL)
		return 1;
	fs::path root(temporary);
	fs::path staging = root / "staging";
	fs::path desktop = root / "home/Desktop";

	fs::create_directories(staging / "folder/inner");
	write_file(staging / "a.txt", "new");
	write_file(staging / "folder/inner/b", "deep");
	fs::create_directories(desktop);
	write_file(desktop / "a.txt", "old");
	write_file(desktop / "a 2.txt", "older");

	CHECK(VMwareDnD::MoveStagedFiles(staging, desktop) == 0);
	// nothing replaced
	CHECK(read_file(desktop / "a.txt") == "old");
	CHECK(read_file(desktop / "a 2.txt") == "older");
	CHECK(read_file(desktop / "a 3.txt") == "new");
	CHECK(read_file(desktop / "folder/inner/b") == "deep");
	CHECK(fs::is_empty(staging));

	CHECK(VMwareDnD::MoveStagedFiles(root / "missing", desktop) == 1);

	fs::path home = root / "home";
	fs::path settings = home / "config/settings/vmware_guest";
	CHECK(VMwareDnD::DropFolder(home) == desktop);
	fs::create_directories(settings.parent_path());
	write_file(settings, "drop_folder=");
	CHECK(VMwareDnD::DropFolder(home) == desktop);
	write_file(settings, "drop_folder=relative");
	CHECK(VMwareDnD::DropFolder(home) == desktop);
	write_file(settings, "clipboard=off\ndrop_folder=/srv/in box");
	CHECK(VMwareDnD::DropFolder(home) == "/srv/in box");

	fs::remove_all(root);
	if (sFailures == 0)
		printf("staged_files_test: all passed\n");
	return sFailures == 0 ? 0 : 1;
}
