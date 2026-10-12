/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#include <accel/BufferFence.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <new>

#ifndef VOS_BUFFER_HOST
#include <OS.h>
#endif


using std::nothrow;


BBufferFence::BBufferFence(int fd, bool takeOwnership)
	:
	fFd(fd)
{
	if (fFd >= 0 && !takeOwnership)
		fFd = dup(fFd);
}


BBufferFence::~BBufferFence()
{
	if (fFd >= 0)
		close(fFd);
}


BBufferFence*
BBufferFence::CreateNull()
{
	return new(nothrow) BBufferFence(-1, true);
}


BBufferFence*
BBufferFence::ImportFd(int fd, bool takeOwnership)
{
	if (fd < 0)
		return CreateNull();

	BBufferFence* fence = new(nothrow) BBufferFence(fd, takeOwnership);
	if (fence == NULL)
		return NULL;
	if (fence->Fd() < 0) {
		delete fence;
		return NULL;
	}
	return fence;
}


bool
BBufferFence::IsSignaled() const
{
	if (fFd < 0)
		return true;

	struct pollfd pfd = { fFd, POLLIN, 0 };
	int result = poll(&pfd, 1, 0);
	if (result < 0)
		return false;
	return (pfd.revents & (POLLIN | POLLERR | POLLHUP)) != 0;
}


status_t
BBufferFence::Wait(bigtime_t timeout)
{
	if (fFd < 0)
		return B_OK;

	int waitMs;
	if (timeout < 0)
		waitMs = -1;
	else if (timeout == 0)
		waitMs = 0;
	else {
		bigtime_t ms = (timeout + 999) / 1000;
		waitMs = ms > INT_MAX ? INT_MAX : (int)ms;
	}

	struct pollfd pfd = { fFd, POLLIN, 0 };
	for (;;) {
		int result = poll(&pfd, 1, waitMs);
		if (result > 0) {
			if (pfd.revents & (POLLIN | POLLHUP))
				return B_OK;
			return B_ERROR;
		}
		if (result == 0)
			return B_TIMED_OUT;
		if (errno != EINTR)
			return B_ERROR;
	}
}


BBufferFence*
BBufferFence::Merge(BBufferFence* other)
{
	if (other == NULL || other->IsNull() || IsNull()) {
		AcquireReference();
		return this;
	}

	struct sync_merge_data merge;
	memset(&merge, 0, sizeof(merge));
	strncpy(merge.name, "vos-merge", sizeof(merge.name) - 1);
	merge.fd2 = other->Fd();

	int fd = ioctl(fFd, SYNC_IOC_MERGE, &merge);
	if (fd < 0) {
		// Merging is an optimisation; the consumer simply waits both.
		AcquireReference();
		return this;
	}
	return new(nothrow) BBufferFence(fd, true);
}


#ifndef VOS_BUFFER_HOST

area_id
BBufferFence::Share(char* namePrefix)
{
	if (fFd < 0) {
		// Null fences are synchronous; nothing to transport.
		return -1;
	}

	char name[B_OS_NAME_LENGTH];
	snprintf(name, sizeof(name), "%s fence %d",
		namePrefix != NULL ? namePrefix : "buffer", (int)getpid());

	// Descriptor-only carrier area: sync_file fds cannot be mapped.
	return create_area_from_fd(name, NULL, B_ANY_ADDRESS, 0, 0,
		B_READ_AREA | B_CLONEABLE_AREA, fFd);
}


BBufferFence*
BBufferFence::Accept(area_id area)
{
	if (area < 0)
		return CreateNull();

	char name[B_OS_NAME_LENGTH];
	snprintf(name, sizeof(name), "fence accept %d", area);

	int fd = -1;
	if (clone_area_with_fd(name, NULL, B_ANY_ADDRESS, B_READ_AREA, area,
			&fd) < 0)
		return NULL;

	BBufferFence* fence = ImportFd(fd, true);
	if (fence == NULL && fd >= 0)
		close(fd);
	return fence;
}

#else	// VOS_BUFFER_HOST

area_id
BBufferFence::Share(char*)
{
	// No areas on the host; tests pass the fd through fork/exec.
	return -1;
}


BBufferFence*
BBufferFence::Accept(area_id)
{
	return CreateNull();
}

#endif	// VOS_BUFFER_HOST
