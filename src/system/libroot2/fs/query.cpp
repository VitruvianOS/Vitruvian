/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */

#include <syscalls.h>
#include <fs_query.h>
#include <fs_info.h>
#include <TypeConstants.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "KernelDebug.h"
#include "Team.h"
#include <MountInfo.h>

#include "../../kernel/nexus/nexus/nexus.h"


static status_t
map_query_errno(int err)
{
	switch (err) {
		case ENOSYS:
			return B_NOT_SUPPORTED;
		case EPERM:
		case EACCES:
			return B_PERMISSION_DENIED;
		case EINVAL:
			return B_BAD_VALUE;
		case EOPNOTSUPP:
			return B_NOT_SUPPORTED;
		case ENODEV:
			return B_ENTRY_NOT_FOUND;
		case ENOSPC:
			// The kernel's result cap: the query itself is
			// fine, the answer would not fit.
			return B_ERROR;
		case EROFS:
			return B_READ_ONLY_DEVICE;
		case EINTR:
			return B_INTERRUPTED;
		default:
			return -err;
	}
}


static int
open_volume_root_for_dev(dev_t dev)
{
	BPrivate::MountEntry e;
	if (!BPrivate::MountInfo::FindByDev(dev, &e)) {
		errno = ENODEV;
		return -1;
	}
	// A real directory fd: the kernel query ioctl uses fget, which
	// refuses O_PATH descriptors. The ioctl re-checks st_dev against
	// the requested device, so a mount over this path cannot aim the
	// query at the wrong volume.
	int volFd = open(e.mount_point.String(),
		O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (volFd < 0)
		errno = ENODEV;
	return volFd;
}


int
_kern_open_query(dev_t device, const char* query, size_t queryLength,
	uint32 flags, port_id port, int32 token)
{
	if (query == NULL || queryLength == 0)
		return B_BAD_VALUE;

	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0)
		return B_NO_INIT;

	int volFd = open_volume_root_for_dev(device);
	if (volFd < 0)
		return B_ENTRY_NOT_FOUND;

	struct nexus_query_open req;
	memset(&req, 0, sizeof(req));
	req.target_fd      = volFd;
	req.predicate_len  = (uint32_t)queryLength;
	req.predicate_addr = (uint64_t)(uintptr_t)query;
	req.flags          = flags;
	req.port           = port;
	req.token          = token;
	req.device         = (uint64_t)device;

	int ret = ioctl(nmfd, NEXUS_QUERY_OPEN, &req);
	close(volFd);

	if (ret < 0)
		return map_query_errno(errno);

	return ret;
}
