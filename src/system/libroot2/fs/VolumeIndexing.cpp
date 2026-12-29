/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include <VolumeIndexing.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "Team.h"
#include <MountInfo.h>

#include "../../kernel/nexus/nexus/nexus.h"


namespace BPrivate {


static int
open_root_for_dev(dev_t dev)
{
	MountEntry entry;
	if (!MountInfo::FindByDev(dev, &entry))
		return -ENODEV;

	// The nexus ioctls use fget, which refuses O_PATH descriptors.
	int fd = open(entry.mount_point.String(),
		O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	return fd < 0 ? -errno : fd;
}


static int
open_root_for_path(const char* path)
{
	int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	return fd < 0 ? -errno : fd;
}


static status_t
issue(int volFd, unsigned long request, void* req)
{
	if (volFd < 0)
		return volFd;

	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	status_t status = B_OK;
	if (nmfd < 0)
		status = -ENXIO;
	else if (ioctl(nmfd, request, req) < 0)
		status = -errno;

	close(volFd);
	return status;
}


static status_t
stat_index(int volFd, const char* name, uint64* entries, uint64* storeBytes,
	uint32* state)
{
	if (name == NULL) {
		if (volFd >= 0)
			close(volFd);
		return -EINVAL;
	}

	struct nexus_index_stat2 req;
	memset(&req, 0, sizeof(req));
	req.base.target_fd = volFd;
	strlcpy(req.base.name, name, sizeof(req.base.name));

	status_t status = issue(volFd, NEXUS_INDEX_STAT2, &req);
	if (status != B_OK)
		return status;

	if (entries != NULL)
		*entries = req.entries;
	if (storeBytes != NULL)
		*storeBytes = req.store_bytes;
	if (state != NULL)
		*state = req.state;
	return B_OK;
}


status_t
get_index_details(dev_t device, const char* name, uint64* entries,
	uint64* storeBytes, uint32* state)
{
	return stat_index(open_root_for_dev(device), name, entries, storeBytes,
		state);
}


status_t
get_index_details(const char* path, const char* name, uint64* entries,
	uint64* storeBytes, uint32* state)
{
	return stat_index(open_root_for_path(path), name, entries, storeBytes,
		state);
}


status_t
rebuild_index(dev_t device, const char* name)
{
	struct nexus_index_rebuild req;
	memset(&req, 0, sizeof(req));
	int volFd = open_root_for_dev(device);
	req.target_fd = volFd;
	if (name != NULL)
		strlcpy(req.name, name, sizeof(req.name));
	return issue(volFd, NEXUS_INDEX_REBUILD, &req);
}


status_t
get_volume_policy(dev_t device, uint32* flags)
{
	struct nexus_volume_policy req;
	memset(&req, 0, sizeof(req));
	int volFd = open_root_for_dev(device);
	req.target_fd = volFd;
	status_t status = issue(volFd, NEXUS_VOLUME_GET_POLICY, &req);
	if (status == B_OK && flags != NULL)
		*flags = req.flags;
	return status;
}


status_t
set_volume_policy(dev_t device, uint32 flags)
{
	struct nexus_volume_policy req;
	memset(&req, 0, sizeof(req));
	int volFd = open_root_for_dev(device);
	req.target_fd = volFd;
	req.flags = flags;
	return issue(volFd, NEXUS_VOLUME_SET_POLICY, &req);
}


}	// namespace BPrivate
