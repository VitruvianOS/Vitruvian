/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _VOLUME_INDEXING_H
#define _VOLUME_INDEXING_H


#include <SupportDefs.h>
#include <sys/types.h>


namespace BPrivate {


enum {
	B_INDEX_UP_TO_DATE	= 0,
	B_INDEX_DIRTY		= 1,
	B_INDEX_REBUILDING	= 2
};

enum {
	B_VOLUME_QUERIES_OFF	= 0x1,
	B_VOLUME_INDEXING_OFF	= 0x2
};


// All return B_OK or a negative errno value.
status_t	get_index_details(dev_t device, const char* name,
				uint64* entries, uint64* storeBytes, uint32* state);
status_t	get_index_details(const char* path, const char* name,
				uint64* entries, uint64* storeBytes, uint32* state);

// An empty name rebuilds every index of the volume.
status_t	rebuild_index(dev_t device, const char* name);

status_t	get_volume_policy(dev_t device, uint32* flags);
status_t	set_volume_policy(dev_t device, uint32 flags);


}	// namespace BPrivate


#endif	// _VOLUME_INDEXING_H
