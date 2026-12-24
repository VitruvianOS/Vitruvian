/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */


#include <ReplaceFile.h>

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <DataIO.h>
#include <Message.h>


namespace BPrivate {


status_t
replace_file_contents(const char* path, const void* data, size_t size)
{
	if (path == NULL || (data == NULL && size > 0))
		return B_BAD_VALUE;

	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0)
		return -errno;

	status_t status = B_OK;
	struct stat st;
	if (fstat(fd, &st) != 0)
		status = -errno;

	if (status == B_OK && (off_t)size > st.st_size
		&& fallocate(fd, 0, 0, size) != 0
		&& errno != EOPNOTSUPP) {
		status = -errno;
	}

	const char* bytes = (const char*)data;
	size_t done = 0;
	while (status == B_OK && done < size) {
		ssize_t written = pwrite(fd, bytes + done, size - done, done);
		if (written < 0) {
			if (errno != EINTR)
				status = -errno;
			continue;
		}
		done += written;
	}

	if (status == B_OK && ftruncate(fd, size) != 0)
		status = -errno;

	close(fd);
	return status;
}


status_t
replace_file_contents(const char* path, const BMessage& message)
{
	BMallocIO buffer;
	status_t status = message.Flatten(&buffer);
	if (status != B_OK)
		return status;

	return replace_file_contents(path, buffer.Buffer(), buffer.BufferLength());
}


}	// namespace BPrivate
