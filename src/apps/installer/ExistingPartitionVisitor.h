/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef EXISTING_PARTITION_VISITOR_H
#define EXISTING_PARTITION_VISITOR_H


#include <string.h>
#include <strings.h>

#include <DiskDevice.h>
#include <DiskDeviceVisitor.h>
#include <DiskSystem.h>
#include <Menu.h>
#include <MenuItem.h>
#include <Message.h>
#include <Partition.h>
#include <Path.h>
#include <String.h>

#include "PartitionMenuItem.h"


// Unmounted partitions holding a file system, other than an ESP or swap.
class ExistingPartitionVisitor : public BDiskDeviceVisitor {
public:
	ExistingPartitionVisitor(BMenu* menu, BString* diskPathOut,
		const char* excludeDevnode = NULL, const char* excludeDisk = NULL,
		uint32 what = TARGET_PARTITION)
		:
		fMenu(menu),
		fDiskPathOut(diskPathOut),
		fExcludeDevnode(excludeDevnode),
		fExcludeDisk(excludeDisk),
		fWhat(what)
	{
	}

	virtual bool Visit(BDiskDevice* device)
	{
		if (device == NULL)
			return false;
		BPath path;
		if (device->GetPath(&path) != B_OK)
			return false;
		fCurrentDisk = path.Path();
		return false;
	}

	virtual bool Visit(BPartition* partition, int32 /*level*/)
	{
		if (partition == NULL || partition->ContentSize() <= 0)
			return false;
		if (partition->IsDevice() || partition->IsMounted())
			return false;
		BDiskSystem diskSystem;
		if (partition->GetDiskSystem(&diskSystem) != B_OK
			|| !diskSystem.IsFileSystem()) {
			return false;
		}
		const char* type = partition->Type();
		if (type != NULL) {
			if (strcmp(type, "0657fd6d-a4ab-43c4-84e5-0933c84b4f4f") == 0
				|| strcmp(type, "c12a7328-f81f-11d2-ba4b-00a0c93ec93b") == 0
				|| strcasecmp(type, "EFI") == 0)
				return false;
		}
		if (partition->ContentType() == NULL)
			return false;
		BPath path;
		if (partition->GetPath(&path) != B_OK)
			return false;
		if (fExcludeDevnode != NULL
			&& strcmp(path.Path(), fExcludeDevnode) == 0)
			return false;
		if (fExcludeDisk != NULL
			&& strcmp(fCurrentDisk, fExcludeDisk) == 0)
			return false;
		BString label;
		BString contentName = partition->ContentName();
		if (!contentName.IsEmpty())
			label.SetToFormat("%s (%s)", contentName.String(),
				path.Path());
		else
			label = path.Path();
		BMessage* message = new BMessage(fWhat);
		message->AddString("devnode", path.Path());
		message->AddString("disk", fCurrentDisk);
		fMenu->AddItem(new BMenuItem(label.String(), message));
		if (fDiskPathOut->IsEmpty())
			*fDiskPathOut = fCurrentDisk;
		return false;
	}

private:
	BMenu*		fMenu;
	BString*	fDiskPathOut;
	const char*	fExcludeDevnode;
	const char*	fExcludeDisk;
	BString		fCurrentDisk;
	uint32		fWhat;
};


#endif	// EXISTING_PARTITION_VISITOR_H
