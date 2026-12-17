/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <stdio.h>
#include <string.h>

#include <Application.h>
#include <Path.h>
#include <String.h>
#include <Volume.h>
#include <VolumeRoster.h>

#include <fs_info.h>
#include <MountInfo.h>

#include "FsCapabilityTable.h"
#include "FilesystemView.h"
#include "FilesystemWindow.h"
#include "../../system/kernel/nexus/nexus/fs_caps.h"


static const char* kAppSignature = "application/x-vnd.vos-Filesystem";


static const char*
option_kind(uint32 type)
{
	switch (type) {
		case kFsOptionCheck:
			return "check";
		case kFsOptionEnum:
			return "enum";
		default:
			return "text";
	}
}


// One line per option of a filesystem type: what the panel would show.
static void
DumpCapability(const char* fsType)
{
	bool editable = FsCapabilityTable::IsEditable(fsType);
	const FsCapability* capability = FsCapabilityTable::Find(fsType);

	printf("fs=%s editable=%s\n", fsType, editable ? "yes" : "no");

	const BPrivate::FsCaps::Entry* entry = BPrivate::FsCaps::by_name(fsType);
	if (entry != NULL)
		printf("  fs_caps name=%s persistent=%d readonly=%d attr=%d "
			"query=%d nodemon=%d idmap=%d pseudo=%d\n",
			entry->name,
			(entry->flags & BPrivate::FsCaps::PERSISTENT) != 0,
			(entry->flags & BPrivate::FsCaps::READONLY) != 0,
			(entry->flags & BPrivate::FsCaps::ATTR) != 0,
			(entry->flags & BPrivate::FsCaps::QUERY) != 0,
			(entry->flags & BPrivate::FsCaps::NODEMON) != 0,
			(entry->flags & BPrivate::FsCaps::IDMAP) != 0,
			(entry->flags & BPrivate::FsCaps::PSEUDO) != 0);
	else
		printf("  fs_caps unknown\n");

	if (capability == NULL) {
		printf("  panel=no options known\n");
		return;
	}

	printf("  panel=%s options=%d\n", capability->summary,
		capability->optionCount);
	for (int32 i = 0; i < capability->optionCount; i++) {
		const FsOption* option = &capability->options[i];
		printf("    option=%s kind=%s label=\"%s\" values=%s "
			"default=%s off=%s\n",
			option->name, option_kind(option->type), option->label,
			option->values != NULL ? option->values : "-",
			option->defaultValue != NULL ? option->defaultValue : "-",
			option->offName != NULL ? option->offName : "-");
	}
}


// The list the preferences window shows, as text: one line per mounted
// volume with what the panel would offer for it.
static int
DumpVolumes(const char* fsFilter)
{
	if (fsFilter != NULL) {
		DumpCapability(fsFilter);
		return 0;
	}

	BVolumeRoster roster;
	roster.Rewind();

	BVolume volume;
	int32 count = 0;
	while (roster.GetNextVolume(&volume) == B_OK) {
		char name[B_FILE_NAME_LENGTH];
		name[0] = '\0';
		volume.GetName(name);

		fs_info info;
		memset(&info, 0, sizeof(info));
		BString fsType;
		if (fs_stat_dev(volume.Device(), &info) == 0)
			fsType = info.fsh_name;

		BString device;
		if (volume.DeviceNode(&device) != B_OK)
			device = info.device_name;

		BPath mountPoint;
		if (volume.MountPoint(&mountPoint) != B_OK)
			mountPoint.SetTo("");

		BString options;
		BPrivate::MountEntry entry;
		if (BPrivate::MountInfo::FindByDev(volume.Device(), &entry)) {
			if (fsType.Length() == 0)
				fsType = entry.fs_type;
			if (device.Length() == 0)
				device = entry.device_path;
			if (mountPoint.Path() == NULL || mountPoint.Path()[0] == '\0')
				mountPoint.SetTo(entry.mount_point.String());
		}
		if (mountPoint.Path() != NULL)
			options = FilesystemView::CurrentOptions(mountPoint.Path());

		printf("volume name=%s fs=%s device=%s mount=%s options=%s "
			"editable=%s\n",
			name[0] != '\0' ? name : "?",
			fsType.Length() > 0 ? fsType.String() : "?",
			device.Length() > 0 ? device.String() : "?",
			mountPoint.Path() != NULL ? mountPoint.Path() : "?",
			options.Length() > 0 ? options.String() : "-",
			FsCapabilityTable::IsEditable(fsType.String()) ? "yes" : "no");
		count++;
	}

	printf("volumes=%d\n", (int)count);

	// The capability of every filesystem type seen, so one run shows the
	// per-type screens as well as the list.
	roster.Rewind();
	BString seen;
	while (roster.GetNextVolume(&volume) == B_OK) {
		fs_info info;
		memset(&info, 0, sizeof(info));
		if (fs_stat_dev(volume.Device(), &info) != 0)
			continue;
		BString fsType(info.fsh_name);
		if (fsType.Length() == 0)
			continue;
		if (seen.FindFirst(fsType.String()) >= 0)
			continue;
		seen << fsType << " ";
		DumpCapability(fsType.String());
	}

	return 0;
}


int
main(int argc, char** argv)
{
	bool dump = false;
	const char* fsFilter = NULL;
	const char* select = NULL;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--dump") == 0)
			dump = true;
		else if (strncmp(argv[i], "--fs=", 5) == 0) {
			fsFilter = argv[i] + 5;
			dump = true;
		} else if (strncmp(argv[i], "--select=", 9) == 0)
			select = argv[i] + 9;
	}

	// The dump needs no window and no app_server: it only reads the mount
	// table and the capability table.
	if (dump)
		return DumpVolumes(fsFilter);

	BApplication app(kAppSignature);

	FilesystemWindow* window = new FilesystemWindow(select);
	window->Show();

	app.Run();
	return 0;
}
