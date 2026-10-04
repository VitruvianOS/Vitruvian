/*
 *  Copyright 2025-2026, Dario Casalinuovo. All rights reserved.
 *  Distributed under the terms of the LGPL License.
 */

#include <NodeMonitor.h>
#include <OS.h>

#include <pthread.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#include <unistd.h>

#include <private/system/node_monitor_private.h>

#include "disk_monitor.h"
#include "fs_type_filter.h"
#include "../kernel/nexus/nexus/nexus.h"
#include "../kernel/nexus/nexus/node_monitor.h"
#include "Team.h"
#include <VRefCache.h>


static bool
_supports_watches(int fd)
{
	struct statfs st;
	if (fstatfs(fd, &st) != 0)
		return false;
	return fs_statfs_supports_watches(st.f_type);
}


extern "C" {


status_t
_kern_start_watching(dev_t device, ino_t node, uint32 flags,
	port_id port, uint32 token)
{
	if (flags & B_WATCH_MOUNT) {
		status_t err = BKernelPrivate::start_mount_watching(port, token);
		if (err != B_OK)
			return err;

		if ((flags & ~B_WATCH_MOUNT) == 0)
			return B_OK;

		flags &= ~B_WATCH_MOUNT;
	}

	if (flags & B_WATCH_VOLUME) {
		status_t err = BKernelPrivate::start_volume_watching(device, port,
			token);
		if (err != B_OK)
			return err;

		if ((flags & ~B_WATCH_VOLUME) == 0)
			return B_OK;

		flags &= ~B_WATCH_VOLUME;
	}

	int nodeMonitor = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nodeMonitor < 0)
		return B_ENTRY_NOT_FOUND;

	if (device != get_vref_dev())
		return B_BAD_VALUE;

	int nodeFD = BPrivate::VRefCache::OpenPath(node);
	if (nodeFD < 0)
		return B_BAD_VALUE;

	if (!_supports_watches(nodeFD)) {
		close(nodeFD);
		return B_NOT_SUPPORTED;
	}

	struct nexus_watch_fd req = {
		.fd = nodeFD,
		.flags = flags,
		.port = port,
		.token = token,
		.vref_id = (int32_t)node,
		._pad = 0,
	};

	status_t ret = nexus_io(nodeMonitor, NEXUS_START_WATCHING, &req);
	close(nodeFD);
	return ret;
}


status_t
_kern_stop_watching(dev_t device, ino_t node, port_id port, uint32 token)
{
	BKernelPrivate::stop_mount_watching(port, token);
	BKernelPrivate::stop_volume_watching(device, port, token);

	int nodeMonitor = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nodeMonitor < 0)
		return B_ENTRY_NOT_FOUND;

	// The kernel keys marks by the real (s_dev, i_ino); the caller holds
	// the virtual device and a vref id. s_dev is (major << 20) | minor.
	if (device != get_vref_dev())
		return B_BAD_VALUE;

	int nodeFD = BPrivate::VRefCache::OpenPath(node);
	if (nodeFD < 0)
		return B_ENTRY_NOT_FOUND;

	struct stat st;
	int statResult = fstat(nodeFD, &st);
	close(nodeFD);
	if (statResult != 0)
		return B_ENTRY_NOT_FOUND;

	struct nexus_unwatch_fd req = {
		.device = ((uint64_t)major(st.st_dev) << 20) | minor(st.st_dev),
		.node = (uint64_t)st.st_ino,
		.port = port,
		.token = token
	};

	return nexus_io(nodeMonitor, NEXUS_STOP_WATCHING, &req);
}


status_t
_kern_stop_notifying(port_id port, uint32 token)
{
	BKernelPrivate::stop_all_watching_for_target(port, token);

	int nodeMonitor = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nodeMonitor < 0)
		return B_ENTRY_NOT_FOUND;

	struct nexus_stop_notifying req = { .port = port, .token = token };
	return nexus_io(nodeMonitor, NEXUS_STOP_NOTIFYING, &req);
}


} // extern "C"
