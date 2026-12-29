/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "FsCapabilityTable.h"

#include <string.h>
#include <strings.h>

#include "../../system/kernel/nexus/nexus/fs_caps.h"


// Mount options the user may edit, per filesystem type. Labels are English
// here; the view wraps them in B_TRANSLATE() when it builds the controls.
// For kFsOptionCheck, defaultValue "1" starts the box ticked, offName is what
// goes on the mount line when the box is unticked (NULL: drop the option).

static const FsOption kExtOptions[] = {
	{ "ro",		"Mount read-only",		kFsOptionCheck,
		NULL,	"0",	"rw",
		"Nothing on this volume can be changed." },
	{ "noatime",	"Don't update access times",	kFsOptionCheck,
		NULL,	"0",	NULL,
		"Faster reads; \"last opened\" stops updating." },
	{ "discard",	"Discard freed blocks (TRIM)",	kFsOptionCheck,
		NULL,	"0",	NULL,
		"Hands deleted space back to the device; slower deletes on some SSDs." },
	{ "acl",	"POSIX access control lists",	kFsOptionCheck,
		NULL,	"1",	"noacl",
		"Fine-grained permissions beside the mode bits." },
	{ "user_xattr",	"User extended attributes",	kFsOptionCheck,
		NULL,	"1",	"nouser_xattr",
		"Needed for MIME types and attributes on files." },
	{ "errors",	"On error",			kFsOptionEnum,
		"remount-ro|continue|panic",	"remount-ro",	NULL,
		"What the kernel does after a filesystem error." },
	{ "data",	"Journal data mode",		kFsOptionEnum,
		"ordered|writeback|journal",	"ordered",	NULL,
		"ordered is the safe middle; journal is safest and slowest." },
	{ "commit",	"Commit interval (seconds)",	kFsOptionText,
		NULL,	"5",	NULL,
		"Seconds between journal commits." }
};


static const FsOption kXfsOptions[] = {
	{ "ro",		"Mount read-only",		kFsOptionCheck,
		NULL,	"0",	"rw",
		"Nothing on this volume can be changed." },
	{ "noatime",	"Don't update access times",	kFsOptionCheck,
		NULL,	"0",	NULL,
		"Faster reads; \"last opened\" stops updating." },
	{ "discard",	"Discard freed blocks (TRIM)",	kFsOptionCheck,
		NULL,	"0",	NULL,
		"Hands deleted space back to the device." },
	{ "attr2",	"Attribute version 2",		kFsOptionCheck,
		NULL,	"1",	"noattr2",
		"Large attribute handling; untick to force the version 1 format." },
	{ "usrquota",	"User quota",			kFsOptionCheck,
		NULL,	"0",	NULL,
		"Track per-user block usage on this volume." },
	{ "grpquota",	"Group quota",			kFsOptionCheck,
		NULL,	"0",	NULL,
		"Track per-group block usage on this volume." }
};


static const FsOption kBtrfsOptions[] = {
	{ "ro",		"Mount read-only",		kFsOptionCheck,
		NULL,	"0",	"rw",
		"Nothing on this volume can be changed." },
	{ "compress",	"Compression",	kFsOptionEnum,
		"no|zlib|lzo|zstd",	"no",	NULL,
		"Compresses data written from now on; existing files keep their "
		"current setting." },
	{ "subvol",	"Subvolume",			kFsOptionText,
		NULL,	NULL,	NULL,
		"Subvolume to mount here; leave empty to keep the current one." },
	{ "noatime",	"Don't update access times",	kFsOptionCheck,
		NULL,	"0",	NULL,
		"Faster reads; \"last opened\" stops updating." },
	{ "discard",	"Discard freed blocks (TRIM)",	kFsOptionCheck,
		NULL,	"0",	NULL,
		"Hands deleted space back to the device." },
	{ "ssd",	"Optimise for SSD",		kFsOptionCheck,
		NULL,	"0",	"nossd",
		"Skips the rotational seek optimisations." }
};


static const FsCapability kCapabilities[] = {
	{ "ext2",	"EXT2 mount options",
		kExtOptions,	(int32)(sizeof(kExtOptions) / sizeof(kExtOptions[0])) },
	{ "ext3",	"EXT3 mount options",
		kExtOptions,	(int32)(sizeof(kExtOptions) / sizeof(kExtOptions[0])) },
	{ "ext4",	"EXT4 mount options",
		kExtOptions,	(int32)(sizeof(kExtOptions) / sizeof(kExtOptions[0])) },
	{ "xfs",	"XFS mount options",
		kXfsOptions,	(int32)(sizeof(kXfsOptions) / sizeof(kXfsOptions[0])) },
	{ "btrfs",	"Btrfs mount options",
		kBtrfsOptions,	(int32)(sizeof(kBtrfsOptions)
			/ sizeof(kBtrfsOptions[0])) },
	{ "squashfs",	"SquashFS is read-only; there is nothing to apply.",
		NULL,	0 }
};


const FsCapability*
FsCapabilityTable::Find(const char* fsType)
{
	if (fsType == NULL)
		return NULL;

	// Resolve aliases and case through FsCaps first: "FAT" and "btrfs" have
	// to reach the same row.
	const char* key = fsType;
	const BPrivate::FsCaps::Entry* entry = BPrivate::FsCaps::by_name(fsType);
	if (entry != NULL)
		key = entry->name;

	for (unsigned int i = 0;
		i < sizeof(kCapabilities) / sizeof(kCapabilities[0]); i++) {
		if (strcmp(key, kCapabilities[i].fsType) == 0)
			return &kCapabilities[i];
	}
	return NULL;
}


bool
FsCapabilityTable::IsEditable(const char* fsType)
{
	// Pseudo filesystems are never volumes the user configures, and a
	// read-only one has nothing to write back: FsCaps decides both.
	if (fsType == NULL || BPrivate::FsCaps::is_pseudo(fsType))
		return false;

	return !BPrivate::FsCaps::is_readonly(fsType);
}


bool
FsCapabilityTable::IsKnown(const char* fsType)
{
	return Find(fsType) != NULL;
}
