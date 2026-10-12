/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#include <accel/AreaBackend.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <new>

#ifndef VOS_BUFFER_HOST
#include <OS.h>
#endif


using std::nothrow;


AreaBuffer::AreaBuffer(BBufferBackend* backend, int fd, area_id area,
	int32 areaOffset)
	:
	BBuffer(backend, NULL, 0, area, areaOffset)
{
	fPlanes[0].fd = fd;
	fPlaneCount = 1;
}


AreaBuffer::~AreaBuffer()
{
}


void*
AreaBuffer::_Map(uint32 plane)
{
	return BBuffer::_Map(plane);
}


void
AreaBuffer::_Unmap(uint32 plane)
{
	BBuffer::_Unmap(plane);
}


AreaBackend::AreaBackend()
{
}


AreaBackend::~AreaBackend()
{
}


status_t
AreaBackend::Init()
{
	return B_OK;
}


void
AreaBackend::Shutdown()
{
}


const char*
AreaBackend::Name() const
{
	return "area";
}


uint32
AreaBackend::Capabilities() const
{
	return B_BUFFER_CAP_CPU | B_BUFFER_CAP_DMA_BUF;
}


int32
AreaBackend::Rank() const
{
	// Last resort: every request any backend can serve, this one can.
	return 10;
}


status_t
AreaBackend::GetSupportedFourcc(uint32* fourccs, uint32* count) const
{
	if (count == NULL)
		return B_BAD_VALUE;

	if (fourccs == NULL || *count == 0) {
		*count = 2;
		return B_OK;
	}

	uint32 supported[] = { B_BUFFER_FOURCC_AR24, B_BUFFER_FOURCC_XR24 };
	uint32 n = *count < 2 ? *count : 2;
	for (uint32 i = 0; i < n; i++)
		fourccs[i] = supported[i];
	*count = n;
	return B_OK;
}


BBuffer*
AreaBackend::CreateBuffer(const BBufferDescriptor& desc, status_t* _error)
{
	if (desc.width == 0 || desc.height == 0) {
		if (_error != NULL)
			*_error = B_BAD_VALUE;
		return NULL;
	}

	uint32 fourcc = desc.fourcc != 0
		? desc.fourcc : buffer_fourcc_for_color_space(desc.colorSpace);
	if (fourcc == 0)
		fourcc = B_BUFFER_FOURCC_AR24;

	uint32 stride = desc.planeCount > 0 && desc.planes[0].stride != 0
		? desc.planes[0].stride : desc.width * 4;
	size_t size = (size_t)stride * desc.height;

	int fd = (int)syscall(SYS_memfd_create, "vos-accel-buffer", 0);
	if (fd < 0) {
		if (_error != NULL)
			*_error = B_ERROR;
		return NULL;
	}

	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		if (_error != NULL)
			*_error = B_ERROR;
		return NULL;
	}

	area_id area = -1;
#ifndef VOS_BUFFER_HOST
	// Wrap the memfd in a cloneable area so the ordinary area id
	// protocol can hand the pixels to another team.
	char name[B_OS_NAME_LENGTH];
	snprintf(name, sizeof(name), "accel buffer %d", (int)getpid());
	area = create_area_from_fd(name, NULL, B_ANY_ADDRESS, size, 0,
		B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA, fd);
#endif

	AreaBuffer* buffer = new(nothrow) AreaBuffer(this, fd, area, 0);
	if (buffer == NULL) {
		if (area >= 0)
			delete_area(area);
		close(fd);
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	buffer->ImportMetadata(desc);
	buffer->SetSize(desc.width, desc.height, stride, fourcc,
		B_BUFFER_MOD_UNKNOWN, desc.usage,
		desc.colorSpace != B_NO_COLOR_SPACE
			? desc.colorSpace : buffer_color_space_for_fourcc(fourcc));

	if (_error != NULL)
		*_error = B_OK;
	return buffer;
}


BBuffer*
AreaBackend::ImportBuffer(const BBufferDescriptor& desc, status_t* _error)
{
	if (desc.planeCount == 0 || desc.planes[0].fd < 0) {
		if (_error != NULL)
			*_error = B_BAD_VALUE;
		return NULL;
	}

	int fd = dup(desc.planes[0].fd);
	if (fd < 0) {
		if (_error != NULL)
			*_error = B_ERROR;
		return NULL;
	}

	AreaBuffer* buffer = new(nothrow) AreaBuffer(this, fd, -1, 0);
	if (buffer == NULL) {
		close(fd);
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	buffer->ImportMetadata(desc);
	uint32 stride = desc.planes[0].stride != 0 ? desc.planes[0].stride
		: desc.width * 4;
	buffer->SetSize(desc.width, desc.height, stride,
		desc.fourcc != 0 ? desc.fourcc
			: buffer_fourcc_for_color_space(desc.colorSpace),
		desc.modifier, desc.usage, desc.colorSpace);

	if (_error != NULL)
		*_error = B_OK;
	return buffer;
}
