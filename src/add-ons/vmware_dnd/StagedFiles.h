// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.

// Chooses where dragged files go, and moves there what the host left in a
// staging directory, without replacing anything already there. C++17.
#ifndef VMWARE_DND_STAGED_FILES_H
#define VMWARE_DND_STAGED_FILES_H


#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>


namespace VMwareDnD {


// The Desktop, unless "drop_folder=" in the VMware guest settings of this user
// names another absolute path.
inline std::filesystem::path
DropFolder(const std::filesystem::path& home)
{
	static const std::string kKey = "drop_folder=";

	std::filesystem::path folder = home / "Desktop";
	std::ifstream file(home / "config/settings/vmware_guest");
	std::string line;
	while (std::getline(file, line)) {
		if (line.compare(0, kKey.size(), kKey) != 0)
			continue;
		std::filesystem::path chosen = line.substr(kKey.size());
		if (chosen.is_absolute())
			folder = chosen;
	}
	return folder;
}


// "a.txt", then "a 2.txt", "a 3.txt"...
inline std::filesystem::path
FreeName(const std::filesystem::path& directory,
	const std::filesystem::path& name)
{
	namespace fs = std::filesystem;
	fs::path candidate = directory / name;
	std::error_code error;
	for (int i = 2; fs::exists(fs::symlink_status(candidate, error)); i++) {
		candidate = directory / (name.stem().string() + " "
			+ std::to_string(i) + name.extension().string());
	}
	return candidate;
}


// Returns how many entries could not be moved; those stay where they are.
inline int
MoveStagedFiles(const std::filesystem::path& staging,
	const std::filesystem::path& destination)
{
	namespace fs = std::filesystem;
	std::error_code error;
	fs::create_directories(destination, error);

	std::vector<fs::path> entries;
	for (fs::directory_iterator it(staging, error), end;
			!error && it != end; it.increment(error)) {
		entries.push_back(it->path());
	}
	if (error)
		return 1;

	int failed = 0;
	for (const fs::path& entry : entries) {
		fs::path target = FreeName(destination, entry.filename());
		fs::rename(entry, target, error);
		if (!error)
			continue;

		// The staging directory is usually on another file system.
		fs::copy(entry, target, fs::copy_options::recursive
			| fs::copy_options::copy_symlinks, error);
		if (error) {
			// The name was free, so this only removes the partial copy.
			std::error_code ignored;
			fs::remove_all(target, ignored);
			failed++;
			continue;
		}
		fs::remove_all(entry, error);
	}
	return failed;
}


}	// namespace VMwareDnD


#endif	// VMWARE_DND_STAGED_FILES_H
