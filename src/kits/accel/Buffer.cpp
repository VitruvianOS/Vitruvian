/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#include <accel/Buffer.h>

#include <accel/BufferBackend.h>
#include <accel/BufferFence.h>

#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <new>

#ifndef VOS_BUFFER_HOST
#include <OS.h>
#endif


using std::nothrow;


uint32
buffer_fourcc_for_color_space(color_space space)
{
	switch (space) {
		case B_RGBA32:
		case B_RGB32:
			// BGRA byte order in memory on little endian
			return B_BUFFER_FOURCC_AR24;
		default:
			return 0;
	}
}


color_space
buffer_color_space_for_fourcc(uint32 fourcc)
{
	switch (fourcc) {
		case B_BUFFER_FOURCC_AR24:
			return B_RGBA32;
		case B_BUFFER_FOURCC_XR24:
			return B_RGB32;
		default:
			return B_NO_COLOR_SPACE;
	}
}


static void
_start_dma_sync(int fd)
{
	if (fd < 0)
		return;

	struct dma_buf_sync sync;
	memset(&sync, 0, sizeof(sync));
	sync.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW;
	// Not every fd is a dma-buf; the ioctl failing is expected then.
	ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
}


static void
_end_dma_sync(int fd)
{
	if (fd < 0)
		return;

	struct dma_buf_sync sync;
	memset(&sync, 0, sizeof(sync));
	sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW;
	ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
}


BBuffer::BBuffer(BBufferBackend* backend, const BBufferPlane* planes,
	uint32 planeCount, area_id area, int32 areaOffset)
	:
	fBackend(backend),
	fPlaneCount(0),
	fArea(area),
	fAreaOffset(areaOffset),
	fWidth(0),
	fHeight(0),
	fFourcc(0),
	fModifier(B_BUFFER_MOD_UNKNOWN),
	fUsage(0),
	fColorSpace(B_NO_COLOR_SPACE),
	fCpuAddress(NULL),
	fMapCount(0)
{
	for (uint32 i = 0; i < 4; i++) {
		fPlanes[i].fd = -1;
		fPlanes[i].stride = 0;
		fPlanes[i].offset = 0;
		fMappings[i] = NULL;
	}

	if (planes != NULL) {
		for (uint32 i = 0; i < 4 && i < planeCount; i++)
			fPlanes[i] = planes[i];
		fPlaneCount = planeCount > 4 ? 4 : planeCount;
	}
}


BBuffer::~BBuffer()
{
	EndCpuAccess(false);

	for (uint32 i = 0; i < fPlaneCount; i++) {
		if (fPlanes[i].fd >= 0)
			close(fPlanes[i].fd);
	}
}


uint32
BBuffer::Stride(uint32 plane) const
{
	return plane < fPlaneCount ? fPlanes[plane].stride : 0;
}


int
BBuffer::Fd(uint32 plane) const
{
	return plane < fPlaneCount ? fPlanes[plane].fd : -1;
}


const char*
BBuffer::BackendName() const
{
	return fBackend != NULL ? fBackend->Name() : "none";
}


void*
BBuffer::BeginCpuAccess(bool write, BBufferFence* acquire)
{
	if (acquire != NULL) {
		if (acquire->Wait() != B_OK)
			return NULL;
	}

	if (fCpuAddress != NULL) {
		fMapCount++;
		return fCpuAddress;
	}

	void* address = _Map(0);
#ifndef VOS_BUFFER_HOST
	if (address == NULL && fArea >= 0) {
		// The pixels already live in an area this team mapped.
		area_info info;
		if (_get_area_info(fArea, &info, sizeof(info)) == B_OK)
			address = (uint8*)info.address + fAreaOffset;
	}
#endif

	if (address == NULL)
		return NULL;

	fCpuAddress = address;
	fMapCount = 1;

	if (write)
		_start_dma_sync(fPlanes[0].fd);

	return fCpuAddress;
}


status_t
BBuffer::EndCpuAccess(bool write, BBufferFence** release)
{
	if (fCpuAddress == NULL)
		return B_OK;

	if (--fMapCount > 0)
		return B_OK;

	if (write)
		_end_dma_sync(fPlanes[0].fd);

	_Unmap(0);
	fCpuAddress = NULL;

	return _ReleaseGpuAccess(release);
}


status_t
BBuffer::Export(BBufferDescriptor* descriptor) const
{
	if (descriptor == NULL)
		return B_BAD_VALUE;

	memset(descriptor, 0, sizeof(*descriptor));
	descriptor->width = fWidth;
	descriptor->height = fHeight;
	descriptor->fourcc = fFourcc;
	descriptor->modifier = fModifier;
	descriptor->usage = fUsage;
	descriptor->colorSpace = fColorSpace;
	descriptor->planeCount = fPlaneCount;
	for (uint32 i = 0; i < fPlaneCount; i++)
		descriptor->planes[i] = fPlanes[i];
	descriptor->area = fArea;
	descriptor->areaOffset = fAreaOffset;
	return B_OK;
}


status_t
BBuffer::ImportMetadata(const BBufferDescriptor& d)
{
	fWidth = d.width;
	fHeight = d.height;
	fFourcc = d.fourcc != 0
		? d.fourcc : buffer_fourcc_for_color_space(d.colorSpace);
	fModifier = d.modifier;
	fUsage = d.usage;
	fColorSpace = d.colorSpace != B_NO_COLOR_SPACE
		? d.colorSpace : buffer_color_space_for_fourcc(d.fourcc);
	return B_OK;
}


void
BBuffer::SetSize(uint32 width, uint32 height, uint32 stride, uint32 fourcc,
	uint64 modifier, uint32 usage, color_space colorSpace)
{
	fWidth = width;
	fHeight = height;
	if (fPlaneCount == 0) {
		fPlanes[0].fd = -1;
		fPlanes[0].stride = stride;
		fPlanes[0].offset = 0;
		fPlaneCount = 1;
	} else
		fPlanes[0].stride = stride;
	fFourcc = fourcc;
	fModifier = modifier;
	fUsage = usage;
	fColorSpace = colorSpace;
}


void*
BBuffer::_Map(uint32 plane)
{
	if (plane >= fPlaneCount || fPlanes[plane].fd < 0)
		return NULL;
	if (fMappings[plane] != NULL)
		return fMappings[plane];

	uint32 stride = fPlanes[plane].stride != 0 ? fPlanes[plane].stride
		: fWidth * 4;
	size_t size = (size_t)stride * fHeight + fPlanes[plane].offset;

	void* mapping = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED,
		fPlanes[plane].fd, 0);
	if (mapping == MAP_FAILED)
		return NULL;

	fMappings[plane] = mapping;
	return mapping;
}


void
BBuffer::_Unmap(uint32 plane)
{
	if (plane >= fPlaneCount || fMappings[plane] == NULL)
		return;

	uint32 stride = fPlanes[plane].stride != 0 ? fPlanes[plane].stride
		: fWidth * 4;
	size_t size = (size_t)stride * fHeight + fPlanes[plane].offset;
	munmap(fMappings[plane], size);
	fMappings[plane] = NULL;
}


void*
BBuffer::_AcquireGpuAccess(BBufferFence* /*acquire*/)
{
	return NULL;
}


status_t
BBuffer::_ReleaseGpuAccess(BBufferFence** release)
{
	if (release != NULL) {
		*release = BBufferFence::CreateNull();
		if (*release == NULL)
			return B_NO_MEMORY;
	}
	return B_OK;
}
