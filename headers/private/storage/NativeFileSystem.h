/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _NATIVE_FILE_SYSTEM_H
#define _NATIVE_FILE_SYSTEM_H


#include <string.h>


namespace BPrivate {


// File systems that keep V\OS attributes and answer queries.
static inline bool
is_native_file_system(const char* contentType)
{
	static const char* const kNative[] = { "ext4", "xfs", "btrfs", NULL };

	if (contentType == NULL)
		return false;
	for (int i = 0; kNative[i] != NULL; i++) {
		if (strcmp(contentType, kNative[i]) == 0)
			return true;
	}
	return false;
}


}	// namespace BPrivate


#endif	// _NATIVE_FILE_SYSTEM_H
