/*
 * Copyright 2019-2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 *
 * Attribute syscall wrappers — all operations are kernel-mediated via
 * NEXUS_ATTR_* ioctls on the node_monitor fd.  No userland xattr calls,
 * no global fake-fd map.
 */

#include <syscalls.h>
#include <fs_attr.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <AutoDeleterPosix.h>

#include "KernelDebug.h"
#include "Team.h"
#include "errno_status.h"

#include "../../kernel/nexus/nexus/nexus.h"


static bool
is_link_fd(int fd)
{
	int flags = fcntl(fd, F_GETFL);
	if (flags < 0 || (flags & O_PATH) == 0)
		return false;

	struct stat st;
	return fstat(fd, &st) == 0 && S_ISLNK(st.st_mode);
}


extern "C" int
_kern_open_attr_dir(int fd, const char *path, bool traverseLeafLink)
{
	CALLED();

	if (fd < 0 && path == NULL)
		return B_BAD_VALUE;

	if (fd >= 0 && is_link_fd(fd))
		return B_NOT_SUPPORTED;

	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0)
		return B_NO_INIT;

	int targetFd = fd;
	FileDescriptorCloser openedFd;

	if (path != NULL) {
		int flags = O_RDONLY | O_CLOEXEC;
		if (!traverseLeafLink)
			flags |= O_NOFOLLOW;
		openedFd.SetTo(open(path, flags));
		if (openedFd.Get() < 0)
			return (errno == ELOOP) ? B_NOT_SUPPORTED : B_ENTRY_NOT_FOUND;
		targetFd = openedFd.Get();
	}

	struct nexus_attr_dir_open req;
	req.target_fd = targetFd;
	req.flags = 0;

	int ret = ioctl(nmfd, NEXUS_ATTR_DIR_OPEN, &req);

	if (ret < 0)
		return vos_status_from_errno(errno);

	return ret;
}


extern "C" int fs_fopen_attr(int fd, const char *attribute, uint32 type,
	int openMode);


extern "C" int
_kern_open_attr(int fd, const char *path, const char *name,
		uint32 type, int openMode)
{
	if (path == NULL)
		return fs_fopen_attr(fd, name, type, openMode);

	FileDescriptorCloser nodeFd(openat(fd < 0 ? AT_FDCWD : fd, path,
		O_RDONLY | O_CLOEXEC | ((openMode & O_NOTRAVERSE) ? O_NOFOLLOW : 0)));
	if (nodeFd.Get() < 0)
		return (errno == ELOOP) ? B_NOT_SUPPORTED : B_ENTRY_NOT_FOUND;

	return fs_fopen_attr(nodeFd.Get(), name, type, openMode);
}


extern "C" ssize_t
fs_read_attr(int fd, const char *attribute, uint32 type,
		off_t pos, void *buffer, size_t readBytes)
{
	CALLED();

	if (fd < 0)
		return B_FILE_ERROR;
	if (is_link_fd(fd))
		return B_NOT_SUPPORTED;
	if (attribute == NULL || buffer == NULL)
		return B_BAD_VALUE;

	size_t nameLen = strlen(attribute);
	if (nameLen > NEXUS_ATTR_NAME_MAX)
		return B_NAME_TOO_LONG;

	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0)
		return B_NO_INIT;

	struct nexus_attr_io req;
	memset(&req, 0, sizeof(req));
	req.target_fd = fd;
	memcpy(req.name, attribute, nameLen + 1);
	req.type = 0;
	req.pos = pos;
	req.buf_addr = (uint64_t)(uintptr_t)buffer;
	req.buf_len = (uint64_t)readBytes;

	int ret = ioctl(nmfd, NEXUS_ATTR_READ, &req);
	if (ret < 0) {
		if (errno == ENODATA)
			return B_ENTRY_NOT_FOUND;
		if (errno == ERANGE)
			return B_BUFFER_OVERFLOW;
		return vos_status_from_errno(errno);
	}

	return (ssize_t)ret;
}


extern "C" ssize_t
fs_write_attr(int fd, const char *attribute, uint32 type,
		off_t pos, const void *buffer, size_t writeBytes)
{
	CALLED();

	if (fd < 0)
		return B_FILE_ERROR;
	if (is_link_fd(fd))
		return B_NOT_SUPPORTED;
	if (attribute == NULL || (buffer == NULL && writeBytes > 0))
		return B_BAD_VALUE;

	size_t nameLen = strlen(attribute);
	if (nameLen > NEXUS_ATTR_NAME_MAX)
		return B_NAME_TOO_LONG;

	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0)
		return B_NO_INIT;

	struct nexus_attr_io req;
	memset(&req, 0, sizeof(req));
	req.target_fd = fd;
	memcpy(req.name, attribute, nameLen + 1);
	req.type = type;
	req.pos = pos;
	req.buf_addr = (uint64_t)(uintptr_t)buffer;
	req.buf_len = (uint64_t)writeBytes;

	int ret = ioctl(nmfd, NEXUS_ATTR_WRITE, &req);
	if (ret < 0) {
		if (errno == ENODATA)
			return B_ENTRY_NOT_FOUND;
		// the 4-byte type word shares the xattr size limit with the data
		if (errno == E2BIG)
			return B_FILE_TOO_LARGE;
		return vos_status_from_errno(errno);
	}

	return (ssize_t)ret;
}


extern "C" status_t
fs_stat_attr(int fd, const char *attribute, struct attr_info *attrInfo)
{
	CALLED();

	if (fd < 0)
		return B_FILE_ERROR;
	if (is_link_fd(fd))
		return B_NOT_SUPPORTED;
	if (attribute == NULL)
		return B_BAD_VALUE;

	size_t nameLen = strlen(attribute);
	if (nameLen > NEXUS_ATTR_NAME_MAX)
		return B_NAME_TOO_LONG;

	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0)
		return B_NO_INIT;

	struct nexus_attr_stat req;
	memset(&req, 0, sizeof(req));
	req.target_fd = fd;
	memcpy(req.name, attribute, nameLen + 1);

	int ret = ioctl(nmfd, NEXUS_ATTR_STAT, &req);
	if (ret < 0) {
		if (errno == ENODATA)
			return B_ENTRY_NOT_FOUND;
		return vos_status_from_errno(errno);
	}

	if (attrInfo != NULL) {
		attrInfo->type = req.type_out;
		attrInfo->size = (off_t)req.size_out;
	}

	return B_OK;
}


extern "C" status_t
_kern_remove_attr(int fd, const char *attribute)
{
	CALLED();

	if (fd < 0)
		return B_FILE_ERROR;
	if (is_link_fd(fd))
		return B_NOT_SUPPORTED;
	if (attribute == NULL)
		return B_BAD_VALUE;

	size_t nameLen = strlen(attribute);
	if (nameLen > NEXUS_ATTR_NAME_MAX)
		return B_NAME_TOO_LONG;

	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0)
		return B_NO_INIT;

	struct nexus_attr_remove req;
	memset(&req, 0, sizeof(req));
	req.target_fd = fd;
	memcpy(req.name, attribute, nameLen + 1);

	int ret = ioctl(nmfd, NEXUS_ATTR_REMOVE, &req);
	if (ret < 0) {
		if (errno == ENODATA)
			return B_ENTRY_NOT_FOUND;
		return vos_status_from_errno(errno);
	}

	return B_OK;
}


extern "C" status_t
fs_remove_attr(int fd, const char *name)
{
	return _kern_remove_attr(fd, name);
}


extern "C" status_t
_kern_rename_attr(int fromFile, const char *fromName,
		int toFile, const char *toName)
{
	CALLED();

	if (fromFile < 0 || toFile < 0)
		return B_FILE_ERROR;
	if (is_link_fd(fromFile) || is_link_fd(toFile))
		return B_NOT_SUPPORTED;
	if (fromName == NULL || toName == NULL)
		return B_BAD_VALUE;

	if (strlen(fromName) > NEXUS_ATTR_NAME_MAX
			|| strlen(toName) > NEXUS_ATTR_NAME_MAX)
		return B_NAME_TOO_LONG;

	int nmfd = BKernelPrivate::Team::GetNodeMonitorDescriptor();
	if (nmfd < 0)
		return B_NO_INIT;

	struct nexus_attr_rename req;
	memset(&req, 0, sizeof(req));
	req.from_fd = fromFile;
	req.to_fd = toFile;
	strncpy(req.from_name, fromName, sizeof(req.from_name) - 1);
	strncpy(req.to_name, toName, sizeof(req.to_name) - 1);

	int ret = ioctl(nmfd, NEXUS_ATTR_RENAME, &req);
	if (ret < 0) {
		if (errno == ENODATA)
			return B_ENTRY_NOT_FOUND;
		return vos_status_from_errno(errno);
	}

	return B_OK;
}


extern "C" status_t
fs_rename_attr(int fromFile, const char *fromName,
		int toFile, const char *toName)
{
	return _kern_rename_attr(fromFile, fromName, toFile, toName);
}


struct attr_dir {
	int				fd;
	size_t			pos;
	size_t			len;
	struct dirent	entry;
	char			buf[4096];
};


extern "C" DIR *
fs_open_attr_dir(const char *path)
{
	if (path == NULL)
		return NULL;

	FileDescriptorCloser pathFd(open(path, O_RDONLY | O_CLOEXEC));
	if (pathFd.Get() < 0)
		return NULL;

	int attrFd = _kern_open_attr_dir(pathFd.Get(), NULL, true);
	if (attrFd < 0)
		return NULL;

	attr_dir* dir = (attr_dir*)calloc(1, sizeof(attr_dir));
	if (dir == NULL) {
		close(attrFd);
		errno = ENOMEM;
		return NULL;
	}
	dir->fd = attrFd;
	return (DIR*)dir;
}


extern "C" DIR *
fs_fopen_attr_dir(int fd)
{
	int attrFd = _kern_open_attr_dir(fd, NULL, true);
	if (attrFd < 0)
		return NULL;

	attr_dir* dir = (attr_dir*)calloc(1, sizeof(attr_dir));
	if (dir == NULL) {
		close(attrFd);
		errno = ENOMEM;
		return NULL;
	}
	dir->fd = attrFd;
	return (DIR*)dir;
}


extern "C" struct dirent *
fs_read_attr_dir(DIR *dir)
{
	if (dir == NULL)
		return NULL;
	attr_dir* d = (attr_dir*)dir;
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
fs_rewind_attr_dir(DIR *dir)
{
	if (dir == NULL)
		return;
	attr_dir* d = (attr_dir*)dir;
	lseek(d->fd, 0, SEEK_SET);
	d->pos = d->len = 0;
}


extern "C" int
fs_close_attr_dir(DIR *dir)
{
	if (dir == NULL)
		return B_BAD_VALUE;
	attr_dir* d = (attr_dir*)dir;
	int ret = close(d->fd);
	free(d);
	return ret;
}


struct OpenAttribute {
	int		fd;
	int		nodeFd;
	char	name[NEXUS_ATTR_NAME_MAX + 1];
	uint32	type;
	bool	writable;
};

static const int kMaxOpenAttributes = 256;
static OpenAttribute sOpenAttributes[kMaxOpenAttributes];
static int sOpenAttributeCount = 0;
static pthread_mutex_t sOpenAttributeLock = PTHREAD_MUTEX_INITIALIZER;


extern "C" int
fs_fopen_attr(int fd, const char *attribute, uint32 type, int openMode)
{
	CALLED();

	if (fd < 0)
		return B_FILE_ERROR;
	if (is_link_fd(fd))
		return B_NOT_SUPPORTED;
	if (attribute == NULL || strlen(attribute) > NEXUS_ATTR_NAME_MAX)
		return B_BAD_VALUE;

	struct attr_info info;
	bool exists = fs_stat_attr(fd, attribute, &info) == B_OK;
	if (!exists && (openMode & O_CREAT) == 0)
		return B_ENTRY_NOT_FOUND;

	int accMode = openMode & O_ACCMODE;
	bool writable = accMode == O_WRONLY || accMode == O_RDWR;
	bool truncate = exists && (openMode & O_TRUNC) != 0 && writable;
	if (exists && type == 0)
		type = info.type;

	FileDescriptorCloser memFd(memfd_create(attribute, MFD_CLOEXEC));
	if (memFd.Get() < 0)
		return -errno;

	if (exists && !truncate && info.size > 0) {
		MemoryDeleter buffer(malloc(info.size));
		if (buffer.Get() == NULL)
			return B_NO_MEMORY;

		ssize_t got = fs_read_attr(fd, attribute, info.type, 0,
			buffer.Get(), info.size);
		if (got < 0 || write(memFd.Get(), buffer.Get(), got) != got)
			return got < 0 ? (int)got : B_IO_ERROR;

		lseek(memFd.Get(), 0, SEEK_SET);
	}

	FileDescriptorCloser nodeFd(dup(fd));
	if (nodeFd.Get() < 0)
		return -errno;

	pthread_mutex_lock(&sOpenAttributeLock);
	if (sOpenAttributeCount >= kMaxOpenAttributes) {
		pthread_mutex_unlock(&sOpenAttributeLock);
		return B_NO_MEMORY;
	}
	OpenAttribute& entry = sOpenAttributes[sOpenAttributeCount++];
	entry.fd = memFd.Detach();
	entry.nodeFd = nodeFd.Detach();
	strcpy(entry.name, attribute);
	entry.type = type;
	entry.writable = writable;
	pthread_mutex_unlock(&sOpenAttributeLock);

	if (!exists || truncate) {
		fs_write_attr(fd, attribute, type, 0, "", 0);
	}

	return entry.fd;
}


extern "C" int
fs_open_attr(const char *path, const char *attribute,
		uint32 type, int openMode)
{
	if (path == NULL)
		return B_BAD_VALUE;

	FileDescriptorCloser nodeFd(open(path,
		O_RDONLY | O_CLOEXEC | ((openMode & O_NOTRAVERSE) ? O_NOFOLLOW : 0)));
	if (nodeFd.Get() < 0)
		return (errno == ELOOP) ? B_NOT_SUPPORTED : B_ENTRY_NOT_FOUND;

	return fs_fopen_attr(nodeFd.Get(), attribute, type, openMode);
}


extern "C" int
fs_close_attr(int fd)
{
	CALLED();

	OpenAttribute entry;
	bool found = false;

	pthread_mutex_lock(&sOpenAttributeLock);
	for (int i = 0; i < sOpenAttributeCount; i++) {
		if (sOpenAttributes[i].fd != fd)
			continue;
		entry = sOpenAttributes[i];
		sOpenAttributes[i] = sOpenAttributes[--sOpenAttributeCount];
		found = true;
		break;
	}
	pthread_mutex_unlock(&sOpenAttributeLock);

	if (!found)
		return B_FILE_ERROR;

	status_t status = B_OK;
	if (entry.writable) {
		struct stat st;
		if (fstat(fd, &st) != 0) {
			status = -errno;
		} else {
			MemoryDeleter buffer(
				malloc(st.st_size > 0 ? st.st_size : 1));
			if (buffer.Get() == NULL) {
				status = B_NO_MEMORY;
			} else {
				ssize_t got = pread(fd, buffer.Get(), st.st_size, 0);
				if (got < 0) {
					status = -errno;
				} else {
					fs_remove_attr(entry.nodeFd, entry.name);
					ssize_t written = fs_write_attr(entry.nodeFd, entry.name,
						entry.type, 0, buffer.Get(), got);
					if (written < 0)
						status = (status_t)written;
				}
			}
		}
	}

	close(entry.nodeFd);
	close(fd);
	return status;
}
