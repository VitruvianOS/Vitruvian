/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */


#include <AddOnDirectories.h>

#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <new>

#include <FindDirectory.h>

#include <driver_settings.h>
#include <safemode_defs.h>
#include <syscalls.h>


namespace BPrivate {


status_t
FindAddOnDirectories(const char* leafPath, BObjectList<BPath, true>& out,
	bool createMissing, bool applySafeMode)
{
	char parameter[32];
	size_t parameterLength = sizeof(parameter);
	uint32 start = 0;

	const directory_which addOnDirectories[] = {
		B_USER_NONPACKAGED_ADDONS_DIRECTORY,
		B_USER_ADDONS_DIRECTORY,
		B_SYSTEM_NONPACKAGED_ADDONS_DIRECTORY,
		B_SYSTEM_ADDONS_DIRECTORY
	};

	if (applySafeMode) {
		if (_kern_get_safemode_option(B_SAFEMODE_DISABLE_USER_ADD_ONS,
				parameter, &parameterLength) == B_OK) {
			if (!strcasecmp(parameter, "enabled")
				|| !strcasecmp(parameter, "on")
				|| !strcasecmp(parameter, "true")
				|| !strcasecmp(parameter, "yes")
				|| !strcasecmp(parameter, "enable")
				|| !strcmp(parameter, "1")) {
				// skip user add on directories
				start = 2;
			}
		}

		parameterLength = sizeof(parameter);
		if (_kern_get_safemode_option(B_SAFEMODE_SAFE_MODE, parameter,
				&parameterLength) == B_OK) {
			if (!strcasecmp(parameter, "enabled")
				|| !strcasecmp(parameter, "on")
				|| !strcasecmp(parameter, "true")
				|| !strcasecmp(parameter, "yes")
				|| !strcasecmp(parameter, "enable")
				|| !strcmp(parameter, "1")) {
				// safe mode, only B_SYSTEM_ADDONS_DIRECTORY is used
				start = 3;
			}
		}
	}

	for (uint32 i = start;
			i < sizeof(addOnDirectories) / sizeof(directory_which); i++) {
		BPath* path = new(std::nothrow) BPath;
		if (path == NULL)
			return B_NO_MEMORY;

		if (find_directory(addOnDirectories[i], path, createMissing) == B_OK
			&& path->Append(leafPath) == B_OK) {
			if (createMissing)
				mkdir(path->Path(), 0755);
			if (out.AddItem(path))
				continue;
		}
		delete path;
	}

	return B_OK;
}


}	// namespace BPrivate
