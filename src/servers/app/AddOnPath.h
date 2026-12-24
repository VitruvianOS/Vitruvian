/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef ADD_ON_PATH_H
#define ADD_ON_PATH_H


#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <FindDirectory.h>
#include <Path.h>


// A client names the add-on app_server loads: only files inside the standard
// add-on directories of the given kind qualify, after links are resolved.
static inline bool
is_add_on_path_allowed(const char* path, const char* kind)
{
	if (path == NULL || path[0] != '/')
		return false;

	char resolved[PATH_MAX];
	if (realpath(path, resolved) == NULL)
		return false;

	static const directory_which kDirectories[] = {
		B_SYSTEM_ADDONS_DIRECTORY, B_SYSTEM_NONPACKAGED_ADDONS_DIRECTORY,
		B_USER_ADDONS_DIRECTORY, B_USER_NONPACKAGED_ADDONS_DIRECTORY
	};

	const size_t count = sizeof(kDirectories) / sizeof(kDirectories[0]);
	for (size_t i = 0; i < count; i++) {
		BPath base;
		if (find_directory(kDirectories[i], &base) != B_OK
			|| base.Append(kind) != B_OK) {
			continue;
		}

		char resolvedBase[PATH_MAX];
		if (realpath(base.Path(), resolvedBase) == NULL)
			continue;

		size_t length = strlen(resolvedBase);
		if (strncmp(resolved, resolvedBase, length) == 0
			&& resolved[length] == '/') {
			return true;
		}
	}

	return false;
}


#endif	// ADD_ON_PATH_H
