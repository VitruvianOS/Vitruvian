/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _FS_CAPABILITY_TABLE_H
#define _FS_CAPABILITY_TABLE_H


#include <SupportDefs.h>


// The one place this app knows what a filesystem type offers. The kernel's
// FsCaps table (nexus/fs_caps.h) stays the authority for what a filesystem
// *is*; this table only says which mount options the user may edit on top of
// it, and it asks FsCaps for the READONLY / PSEUDO filtering.

enum {
	kFsOptionCheck,		// present or absent: noatime, discard, ...
	kFsOptionEnum,		// one of a fixed set: errors=, compress=, ...
	kFsOptionText		// free-form value: commit=, subvol=, ...
};


struct FsOption {
	const char*	name;		// option key as it goes on the mount line
	const char*	label;		// control label, English; view translates
	uint32		type;		// kFsOption*
	const char*	values;		// kFsOptionEnum only, '|' separated
	const char*	defaultValue;	// initial value; NULL for kFsOptionCheck
	const char*	offName;	// kFsOptionCheck only: written when unticked
	const char*	hint;		// one line of help
};


struct FsCapability {
	const char*	fsType;		// canonical FsCaps name
	const char*	summary;	// shown above the controls
	const FsOption*	options;	// NULL, 0 for read-only filesystems
	int32		optionCount;
};


class FsCapabilityTable {
public:
	static	const FsCapability*	Find(const char* fsType);
	static	bool				IsEditable(const char* fsType);
	static	bool				IsKnown(const char* fsType);
};


#endif	// _FS_CAPABILITY_TABLE_H
