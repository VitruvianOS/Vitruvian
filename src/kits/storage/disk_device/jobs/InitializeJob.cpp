/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Copyright 2007, Ingo Weinhold, ingo_weinhold@gmx.de.
 * Distributed under the terms of the MIT License.
 */


#include "InitializeJob.h"

#include <string.h>
#include <strings.h>

#include <driver_settings.h>

#include <ddm_userland_interface_defs.h>
#include <syscalls.h>

#include "DiskDeviceUtils.h"
#include "PartitionPlanBuilder.h"
#include "PartitionReference.h"


// constructor
InitializeJob::InitializeJob(PartitionReference* partition)
	:
	DiskDeviceJob(partition),
	fDiskSystem(NULL),
	fName(NULL),
	fParameters(NULL),
	fIsDevice(false)
{
}


// destructor
InitializeJob::~InitializeJob()
{
	free(fDiskSystem);
	free(fName);
	free(fParameters);
}


// Init
status_t
InitializeJob::Init(const char* diskSystem, const char* name,
	const char* parameters)
{
	SET_STRING_RETURN_ON_ERROR(fDiskSystem, diskSystem);
	SET_STRING_RETURN_ON_ERROR(fName, name);
	SET_STRING_RETURN_ON_ERROR(fParameters, parameters);

	return B_OK;
}


// Do
status_t
InitializeJob::Do()
{
	int32 changeCounter = fPartition->ChangeCounter();

	status_t error = _kern_initialize_partition(fPartition->PartitionID(),
		&changeCounter, fDiskSystem, fName, fParameters);
	if (error != B_OK)
		return error;

	fPartition->SetChangeCounter(changeCounter);

	return B_OK;
}


// SetPlanMetadata
void
InitializeJob::SetPlanMetadata(bool isDevice, const char* role,
	const BMessage& options)
{
	fIsDevice = isDevice;
	fRole = role;
	fOptions = options;
}


// The format record takes its options as key/value pairs, and the
// driver-settings string the panel builds is the only channel that carries
// them this far. "name" already travelled as the format label; the btrfs
// feature keys are renamed to the plan keys the helper reads.
static void
add_parameter_options(const char* parameters, BMessage& options)
{
	if (parameters == NULL || parameters[0] == '\0')
		return;

	void* handle = parse_driver_settings_string(parameters);
	if (handle == NULL)
		return;

	const driver_settings* settings = get_driver_settings(handle);
	if (settings != NULL) {
		for (int i = 0; i < settings->parameter_count; i++) {
			const driver_parameter* parameter
				= &settings->parameters[i];
			if (parameter == NULL || parameter->name == NULL
				|| strcmp(parameter->name, "name") == 0) {
				continue;
			}
			const char* key = parameter->name;
			if (strcmp(key, "compress") == 0)
				key = "btrfs_compress";
			else if (strcmp(key, "raid") == 0)
				key = "btrfs_raid";
			for (int j = 0; j < parameter->value_count; j++) {
				if (parameter->values[j] != NULL)
					options.AddString(key, parameter->values[j]);
			}
		}
	}

	unload_driver_settings(handle);
}


// AddToPlan
status_t
InitializeJob::AddToPlan(PartitionPlanBuilder& plan, const BString& opID,
	PartitionOpIdMap& createdIds)
{
	// create a table only when fDiskSystem is a partitioning system
	bool isPartitioningSystem = false;
	user_disk_system_info info;
	if (_kern_find_disk_system(fDiskSystem, &info) == B_OK)
		isPartitioningSystem = (info.flags & B_DISK_SYSTEM_IS_FILE_SYSTEM) == 0;

	if (isPartitioningSystem) {
		// plan format knows "mbr"/"gpt", not Haiku short names
		const char* type = strcasecmp(fDiskSystem, "intel") == 0
			? "mbr" : fDiskSystem;
		plan.AddCreateTable(opID.String(), type);
		return B_OK;
	}

	BString targetRef;
	if (const BString* createID = createdIds.Get(fPartition))
		targetRef = *createID;
	else {
		char devPath[B_PATH_NAME_LENGTH];
		status_t error = _kern_get_partition_path(fPartition->PartitionID(),
			devPath, sizeof(devPath));
		if (error != B_OK)
			return error;
		targetRef = devPath;
	}

	// plan format says "fat32"/"swap", not "fat"/"linux-swap"
	const char* filesystem = fDiskSystem;
	if (strcasecmp(fDiskSystem, "fat") == 0)
		filesystem = "fat32";
	else if (strcasecmp(fDiskSystem, "linux-swap") == 0)
		filesystem = "swap";

	BMessage options(fOptions);
	add_parameter_options(fParameters, options);

	plan.AddFormat(opID.String(), targetRef.String(), filesystem, fName,
		fRole.String(), &options);
	return B_OK;
}
