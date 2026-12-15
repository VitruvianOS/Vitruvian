/*
 * Copyright 2020-2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */

#include <fs_index.h>
#include <TypeConstants.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "Team.h"
#include <MountInfo.h>

#include "../../kernel/nexus/nexus/nexus.h"


static status_t
map_index_errno(int err)
{
	switch (err) {
		case ENOSYS:
			return B_NOT_SUPPORTED;
		case EPERM:
		case EACCES:
			return B_PERMISSION_DENIED;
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
	// A real directory fd: the nexus index ioctls use fget, which
	// refuses O_PATH descriptors.
	int volFd = open(e.mount_point.String(),
		O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (volFd < 0)
		errno = ENODEV;
	return volFd;
}


extern "C" status_t
fs_create_index(dev_t device, const char *name, uint32 type, uint32 flags)
{
	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0)
		return B_NO_INIT;

	int volFd = open_volume_root_for_dev(device);
	if (volFd < 0)
		return B_ENTRY_NOT_FOUND;

	struct nexus_index_create req;
	memset(&req, 0, sizeof(req));
	req.target_fd = volFd;
	req.type      = type;
	req.flags     = flags;
	strlcpy(req.name, name, sizeof(req.name));

	int ret = ioctl(nmfd, NEXUS_INDEX_CREATE, &req);
	close(volFd);

	if (ret < 0)
		return map_index_errno(errno);
	return B_OK;
}


extern "C" status_t
fs_remove_index(dev_t device, const char *name)
{
	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0)
		return B_NO_INIT;

	int volFd = open_volume_root_for_dev(device);
	if (volFd < 0)
		return B_ENTRY_NOT_FOUND;

	struct nexus_index_remove req;
	memset(&req, 0, sizeof(req));
	req.target_fd = volFd;
	strlcpy(req.name, name, sizeof(req.name));

	int ret = ioctl(nmfd, NEXUS_INDEX_REMOVE, &req);
	close(volFd);

	if (ret < 0)
		return map_index_errno(errno);
	return B_OK;
}


extern "C" int
fs_stat_index(dev_t device, const char *name, struct index_info *indexInfo)
{
	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0)
		return B_NO_INIT;

	int volFd = open_volume_root_for_dev(device);
	if (volFd < 0)
		return B_ENTRY_NOT_FOUND;

	struct nexus_index_stat req;
	memset(&req, 0, sizeof(req));
	req.target_fd = volFd;
	strlcpy(req.name, name, sizeof(req.name));

	int ret = ioctl(nmfd, NEXUS_INDEX_STAT, &req);
	close(volFd);

	if (ret < 0)
		return map_index_errno(errno);

	if (indexInfo != NULL) {
		indexInfo->type              = req.type;
		indexInfo->size              = (off_t)req.size;
		indexInfo->modification_time = (time_t)req.modification_time;
		indexInfo->creation_time     = (time_t)req.creation_time;
		indexInfo->uid               = (uid_t)req.uid;
		indexInfo->gid               = (gid_t)req.gid;
	}

	return 0;
}


struct index_dir {
	int				fd;
	size_t			pos;
	size_t			len;
	struct dirent	entry;
	char			buf[4096];
};


extern "C" DIR *
fs_open_index_dir(dev_t device)
{
	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0) {
		errno = EINVAL;
		return NULL;
	}

	int volFd = open_volume_root_for_dev(device);
	if (volFd < 0)
		return NULL;

	struct nexus_index_dir_open req;
	req.target_fd = volFd;

	int dirFd = ioctl(nmfd, NEXUS_INDEX_DIR_OPEN, &req);
	close(volFd);

	if (dirFd < 0)
		return NULL;

	index_dir* dir = (index_dir*)calloc(1, sizeof(index_dir));
	if (dir == NULL) {
		close(dirFd);
		errno = ENOMEM;
		return NULL;
	}
	dir->fd = dirFd;
	return (DIR*)dir;
}


extern "C" int
fs_close_index_dir(DIR *dir)
{
	if (dir == NULL)
		return B_BAD_VALUE;
	index_dir* d = (index_dir*)dir;
	int ret = close(d->fd);
	free(d);
	return ret;
}


extern "C" struct dirent *
fs_read_index_dir(DIR *dir)
{
	if (dir == NULL)
		return NULL;
	index_dir* d = (index_dir*)dir;
	for (;;) {
		if (d->pos >= d->len) {
			long n = syscall(SYS_getdents64, d->fd, d->buf, sizeof(d->buf));
			if (n <= 0)
				return NULL;
			d->len = (size_t)n;
			d->pos = 0;
		}
		struct dirent* src = (struct dirent*)(d->buf + d->pos);
		d->pos += src->d_reclen;
		if (strcmp(src->d_name, ".") == 0 || strcmp(src->d_name, "..") == 0)
			continue;
		size_t nameLen = strnlen(src->d_name, sizeof(d->entry.d_name) - 1);
		d->entry.d_ino = src->d_ino;
		d->entry.d_off = src->d_off;
		d->entry.d_reclen = sizeof(d->entry);
		d->entry.d_type = src->d_type;
		memcpy(d->entry.d_name, src->d_name, nameLen);
		d->entry.d_name[nameLen] = '\0';
		return &d->entry;
	}
}


extern "C" void
fs_rewind_index_dir(DIR *dir)
{
	if (dir == NULL)
		return;
	index_dir* d = (index_dir*)dir;
	lseek(d->fd, 0, SEEK_SET);
	d->pos = 0;
	d->len = 0;
}
