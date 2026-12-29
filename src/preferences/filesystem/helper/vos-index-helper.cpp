/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Privileged helper for the Filesystem preflet's queries and indexes.
 * Invoked via pkexec; the volume comes from the kernel's mount table.
 */

#include <errno.h>
#include <limits.h>
#include <mntent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fs_index.h>
#include <fs_info.h>
#include <TypeConstants.h>

#include <VolumeIndexing.h>


using namespace BPrivate;


static void
Fail(const char* message)
{
	fprintf(stderr, "vos-index-helper: %s\n", message);
	exit(1);
}


static void
FailStatus(const char* what, status_t status)
{
	fprintf(stderr, "vos-index-helper: %s: %s\n", what,
		strerror(status < 0 ? -status : status));
	exit(1);
}


static void
Usage()
{
	fprintf(stderr,
		"usage: vos-index-helper rebuild MOUNT_POINT [NAME]\n"
		"       vos-index-helper policy MOUNT_POINT FLAGS\n"
		"       vos-index-helper add MOUNT_POINT NAME TYPE\n"
		"       vos-index-helper remove MOUNT_POINT NAME\n");
	exit(2);
}


// The mount point must be mounted right now.
static dev_t
VolumeFor(const char* mountPoint)
{
	char resolved[PATH_MAX];
	if (realpath(mountPoint, resolved) == NULL)
		Fail("no such mount point");

	FILE* mounts = setmntent("/proc/self/mounts", "r");
	if (mounts == NULL)
		Fail("cannot read the mount table");
	bool found = false;
	while (struct mntent* entry = getmntent(mounts)) {
		if (strcmp(entry->mnt_dir, resolved) == 0) {
			found = true;
			break;
		}
	}
	endmntent(mounts);
	if (!found)
		Fail("not a mount point");

	dev_t device = dev_for_path(resolved);
	if (device < 0)
		Fail("no volume at the mount point");
	return device;
}


static const char*
CheckName(const char* name)
{
	size_t length = strlen(name);
	if (length == 0 || length >= B_FILE_NAME_LENGTH
		|| strchr(name, '/') != NULL)
		Fail("bad index name");
	return name;
}


static uint32
ParseType(const char* text)
{
	static const struct {
		const char*	name;
		uint32		type;
	} kTypes[] = {
		{ "string", B_STRING_TYPE },
		{ "int32", B_INT32_TYPE },
		{ "uint32", B_UINT32_TYPE },
		{ "int64", B_INT64_TYPE },
		{ "uint64", B_UINT64_TYPE },
		{ "float", B_FLOAT_TYPE },
		{ "double", B_DOUBLE_TYPE },
		{ "bool", B_BOOL_TYPE }
	};
	for (size_t i = 0; i < sizeof(kTypes) / sizeof(kTypes[0]); i++) {
		if (strcmp(text, kTypes[i].name) == 0)
			return kTypes[i].type;
	}
	Fail("bad index type");
	return 0;
}


int
main(int argc, char** argv)
{
	if (geteuid() != 0)
		Fail("must run as root");
	if (argc < 3)
		Usage();

	const char* command = argv[1];
	dev_t device = VolumeFor(argv[2]);

	if (strcmp(command, "rebuild") == 0 && (argc == 3 || argc == 4)) {
		status_t status = rebuild_index(device,
			argc == 4 ? CheckName(argv[3]) : "");
		if (status != B_OK)
			FailStatus("rebuild", status);
	} else if (strcmp(command, "policy") == 0 && argc == 4) {
		char* end;
		unsigned long flags = strtoul(argv[3], &end, 0);
		if (*end != '\0'
			|| (flags & ~(unsigned long)(B_VOLUME_QUERIES_OFF
				| B_VOLUME_INDEXING_OFF)) != 0)
			Fail("bad policy flags");
		status_t status = set_volume_policy(device, (uint32)flags);
		if (status != B_OK)
			FailStatus("policy", status);
	} else if (strcmp(command, "add") == 0 && argc == 5) {
		if (fs_create_index(device, CheckName(argv[3]), ParseType(argv[4]),
				0) != 0)
			FailStatus("add", errno);
	} else if (strcmp(command, "remove") == 0 && argc == 4) {
		if (fs_remove_index(device, CheckName(argv[3])) != 0)
			FailStatus("remove", errno);
	} else
		Usage();

	return 0;
}
