/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#include "TegraBackend.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <new>

#include <Point.h>

#ifndef VOS_BUFFER_HOST
#include <OS.h>
#endif


using std::nothrow;


static bool
_machine_is_tegra()
{
	int fd = open("/proc/device-tree/compatible", O_RDONLY);
	if (fd < 0)
		return false;

	char compatible[512];
	ssize_t length = read(fd, compatible, sizeof(compatible) - 1);
	close(fd);
	if (length <= 0)
		return false;

	compatible[length] = '\0';
	return strstr(compatible, "tegra") != NULL;
}


static uint32
_color_format_for_fourcc(uint32 fourcc)
{
	switch (fourcc) {
		case B_BUFFER_FOURCC_AR24:
		case B_BUFFER_FOURCC_XR24:
			return VOS_NVBUF_COLOR_FORMAT_BGRA;
		default:
			return VOS_NVBUF_COLOR_FORMAT_INVALID;
	}
}


TegraBuffer::TegraBuffer(BBufferBackend* backend, NvBufSurfaceApi* api,
	NvBufSurface* surface, int fd, area_id area)
	:
	BBuffer(backend, NULL, 0, area, 0),
	fApi(api),
	fSurface(surface)
{
	fPlanes[0].fd = fd;
	fPlanes[0].stride = surface->surfaceList[0].pitch;
	fPlanes[0].offset = 0;
	fPlaneCount = 1;
	fModifier = B_BUFFER_MOD_UNKNOWN;
}


TegraBuffer::~TegraBuffer()
{
	// The backend outlives its buffers by roster policy, so its
	// dlsym'ed allocator entry stays valid for the destroy call.
	if (fSurface != NULL && fApi != NULL)
		fApi->Destroy(fSurface);
}


void*
TegraBuffer::_Map(uint32 plane)
{
	if (plane != 0 || fSurface == NULL || fMappings[0] != NULL)
		return BBuffer::_Map(plane);

	if (fApi->Map(fSurface, 0, 0, VOS_NVBUF_MAP_READ_WRITE) != 0)
		return BBuffer::_Map(plane);
	if (fApi->SyncForCpu(fSurface, 0, 0) != 0) {
		fApi->UnMap(fSurface, 0, 0);
		return BBuffer::_Map(plane);
	}

	fMappings[0] = fSurface->surfaceList[0].mappedAddr.addr[0];
	return fMappings[0];
}


void
TegraBuffer::_Unmap(uint32 plane)
{
	if (plane == 0 && fMappings[0] != NULL) {
		fApi->UnMap(fSurface, 0, 0);
		fMappings[0] = NULL;
		return;
	}
	BBuffer::_Unmap(plane);
}


TegraBackend::TegraBackend()
{
}


TegraBackend::~TegraBackend()
{
	Shutdown();
}


status_t
TegraBackend::Init()
{
	// The NvBufSurface stack exists on Tegra machines only; refusing
	// here is how every other board keeps its current behaviour.
	if (!_machine_is_tegra())
		return B_ERROR;

	if (!fSurfaceApi.Load())
		return B_ERROR;

	// VIC is an optimisation: without the transform library the
	// backend still allocates, exports and maps.
	fTransformApi.Load();

	return B_OK;
}


void
TegraBackend::Shutdown()
{
}


const char*
TegraBackend::Name() const
{
	return "tegra";
}


uint32
TegraBackend::Capabilities() const
{
	uint32 caps = B_BUFFER_CAP_DMA_BUF | B_BUFFER_CAP_CPU
		| B_BUFFER_CAP_VIDEO;
	if (fTransformApi.IsLoaded())
		caps |= B_BUFFER_CAP_HW_BLIT;
	return caps;
}


int32
TegraBackend::Rank() const
{
	// Vendor allocator above GBM on its own hardware; the area floor
	// stays below everything.
	return 150;
}


status_t
TegraBackend::GetSupportedFourcc(uint32* fourccs, uint32* count) const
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
TegraBackend::CreateBuffer(const BBufferDescriptor& desc, status_t* _error)
{
	if (desc.width == 0 || desc.height == 0) {
		if (_error != NULL)
			*_error = B_BAD_VALUE;
		return NULL;
	}

	uint32 fourcc = desc.fourcc != 0
		? desc.fourcc : buffer_fourcc_for_color_space(desc.colorSpace);
	uint32 colorFormat = _color_format_for_fourcc(fourcc);
	if (colorFormat == VOS_NVBUF_COLOR_FORMAT_INVALID) {
		if (_error != NULL)
			*_error = B_NOT_SUPPORTED;
		return NULL;
	}

	NvBufSurfaceCreateParams params;
	memset(&params, 0, sizeof(params));
	params.gpuId = 0;
	params.width = desc.width;
	params.height = desc.height;
	params.colorFormat = colorFormat;
	params.layout = VOS_NVBUF_LAYOUT_PITCH;
	params.memType = VOS_NVBUF_MEM_SURFACE_ARRAY;

	NvBufSurface* surface = NULL;
	if (fSurfaceApi.Create(&surface, 1, &params) != 0 || surface == NULL) {
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	int fd = (int)surface->surfaceList[0].bufferDesc;
	if (fd <= 0) {
		fSurfaceApi.Destroy(surface);
		if (_error != NULL)
			*_error = B_NOT_SUPPORTED;
		return NULL;
	}

	area_id area = -1;
#ifndef VOS_BUFFER_HOST
	char name[B_OS_NAME_LENGTH];
	snprintf(name, sizeof(name), "tegra buffer %d", (int)getpid());
	uint32 pitch = surface->surfaceList[0].pitch;
	size_t size = (size_t)pitch * desc.height;
	area = create_area_from_fd(name, NULL, B_ANY_ADDRESS, size, 0,
		B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA, fd);
#endif

	TegraBuffer* buffer = new(nothrow) TegraBuffer(this, &fSurfaceApi,
		surface, fd, area);
	if (buffer == NULL) {
		if (area >= 0)
			delete_area(area);
		fSurfaceApi.Destroy(surface);
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	buffer->ImportMetadata(desc);
	buffer->SetSize(desc.width, desc.height, surface->surfaceList[0].pitch,
		fourcc, B_BUFFER_MOD_UNKNOWN, desc.usage,
		desc.colorSpace != B_NO_COLOR_SPACE
			? desc.colorSpace : buffer_color_space_for_fourcc(fourcc));

	if (_error != NULL)
		*_error = B_OK;
	return buffer;
}


BBuffer*
TegraBackend::ImportBuffer(const BBufferDescriptor& desc, status_t* _error)
{
	if (desc.planeCount == 0 || desc.planes[0].fd < 0) {
		if (_error != NULL)
			*_error = B_BAD_VALUE;
		return NULL;
	}

	void* imported = NULL;
	if (fSurfaceApi.FromFd(desc.planes[0].fd, &imported) != 0
			|| imported == NULL) {
		if (_error != NULL)
			*_error = B_NOT_SUPPORTED;
		return NULL;
	}

	NvBufSurface* surface = (NvBufSurface*)imported;
	int fd = dup(desc.planes[0].fd);
	if (fd < 0) {
		fSurfaceApi.Destroy(surface);
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	TegraBuffer* buffer = new(nothrow) TegraBuffer(this, &fSurfaceApi,
		surface, fd, -1);
	if (buffer == NULL) {
		close(fd);
		fSurfaceApi.Destroy(surface);
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	uint32 fourcc = desc.fourcc != 0
		? desc.fourcc : buffer_fourcc_for_color_space(desc.colorSpace);
	buffer->ImportMetadata(desc);
	buffer->SetSize(surface->surfaceList[0].width,
		surface->surfaceList[0].height, surface->surfaceList[0].pitch,
		fourcc != 0 ? fourcc : B_BUFFER_FOURCC_AR24,
		B_BUFFER_MOD_UNKNOWN, desc.usage, desc.colorSpace);

	if (_error != NULL)
		*_error = B_OK;
	return buffer;
}


status_t
TegraBackend::Blit(BBuffer* dst, BBuffer* src, const BRect& srcRect,
	const BPoint& dstOrigin)
{
	if (!fTransformApi.IsLoaded())
		return B_NOT_SUPPORTED;

	TegraBuffer* tegraDst = dynamic_cast<TegraBuffer*>(dst);
	TegraBuffer* tegraSrc = dynamic_cast<TegraBuffer*>(src);
	if (tegraDst == NULL || tegraSrc == NULL)
		return B_NOT_SUPPORTED;

	NvBufSurfTransformRect source;
	source.top = (uint32)srcRect.top;
	source.left = (uint32)srcRect.left;
	source.width = (uint32)(srcRect.Width() + 1);
	source.height = (uint32)(srcRect.Height() + 1);

	NvBufSurfTransformRect target;
	target.top = (uint32)dstOrigin.y;
	target.left = (uint32)dstOrigin.x;
	target.width = source.width;
	target.height = source.height;

	NvBufSurfTransformParams params;
	memset(&params, 0, sizeof(params));
	params.transform_flag = VOS_NVBUFSURF_FLAG_CROP_SRC
		| VOS_NVBUFSURF_FLAG_CROP_DST;
	params.transform_flip = VOS_NVBUFSURF_TRANSFORM_NONE;
	params.transform_filter = VOS_NVBUFSURF_TRANSFORM_FILTER_NONE;
	params.src_rect = &source;
	params.dst_rect = &target;

	// VIC reads device memory: make sure both sides are synced out of
	// any CPU cache before the engine touches them.
	fSurfaceApi.SyncForDevice(tegraSrc->Surface(), 0, 0);
	fSurfaceApi.SyncForDevice(tegraDst->Surface(), 0, 0);

	if (fTransformApi.Transform(tegraSrc->Surface(), tegraDst->Surface(),
			&params) != VOS_NVBUFSURF_TRANSFORM_SUCCESS) {
		return B_ERROR;
	}

	fSurfaceApi.SyncForCpu(tegraDst->Surface(), 0, 0);
	return B_OK;
}


extern "C" BBufferBackend*
instantiate_buffer_backend()
{
	// Init() refuses anything that is not a Tegra machine with the
	// L4T allocator present; the roster then skips the add-on.
	return new(std::nothrow) TegraBackend();
}
