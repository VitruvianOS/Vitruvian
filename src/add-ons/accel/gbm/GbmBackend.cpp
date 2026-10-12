/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#include "GbmBackend.h"

#include <libdrm/drm_fourcc.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <new>
#include <stdlib.h>

#ifndef VOS_BUFFER_HOST
#include <OS.h>
#endif


using std::nothrow;


static uint32
_gbm_format_for_fourcc(uint32 fourcc)
{
	switch (fourcc) {
		case B_BUFFER_FOURCC_AR24:
			return GBM_FORMAT_ARGB8888;
		case B_BUFFER_FOURCC_XR24:
			return GBM_FORMAT_XRGB8888;
		default:
			return 0;
	}
}


static uint32
_fourcc_for_gbm_format(uint32 format)
{
	switch (format) {
		case GBM_FORMAT_ARGB8888:
			return B_BUFFER_FOURCC_AR24;
		case GBM_FORMAT_XRGB8888:
			return B_BUFFER_FOURCC_XR24;
		default:
			return 0;
	}
}


GbmBuffer::GbmBuffer(BBufferBackend* backend, struct gbm_bo* bo, int fd,
	area_id area)
	:
	BBuffer(backend, NULL, 0, area, 0),
	fBo(bo),
	fMapData(NULL)
{
	fPlanes[0].fd = fd;
	fPlanes[0].stride = gbm_bo_get_stride(bo);
	fPlanes[0].offset = 0;
	fPlaneCount = 1;
	fModifier = gbm_bo_get_modifier(bo);
}


GbmBuffer::~GbmBuffer()
{
	if (fBo != NULL)
		gbm_bo_destroy(fBo);
}


void*
GbmBuffer::_Map(uint32 plane)
{
	if (plane != 0 || fBo == NULL || fMappings[0] != NULL)
		return BBuffer::_Map(plane);

	uint32 stride = 0;
	void* mapData = NULL;
	void* mapping = gbm_bo_map(fBo, 0, 0, gbm_bo_get_width(fBo),
		gbm_bo_get_height(fBo),
		GBM_BO_TRANSFER_READ | GBM_BO_TRANSFER_WRITE, &stride, &mapData);
	if (mapping == NULL)
		return BBuffer::_Map(plane);

	fMappings[0] = mapping;
	fMapData = mapData;
	fPlanes[0].stride = stride;
	return mapping;
}


void
GbmBuffer::_Unmap(uint32 plane)
{
	if (plane == 0 && fMappings[0] != NULL && fMapData != NULL) {
		gbm_bo_unmap(fBo, fMapData);
		fMappings[0] = NULL;
		fMapData = NULL;
		return;
	}
	BBuffer::_Unmap(plane);
}


GbmBackend::GbmBackend()
	:
	fDrmFd(-1),
	fOwnsDrmFd(false),
	fDevice(NULL)
{
}


GbmBackend::~GbmBackend()
{
	Shutdown();
}


status_t
GbmBackend::Init()
{
	const char* envFd = getenv("JANUS_DRM_FD");
	if (envFd != NULL && envFd[0] != '\0') {
		int inherited = atoi(envFd);
		if (inherited >= 0) {
			fDrmFd = dup(inherited);
			fOwnsDrmFd = true;
		}
	}

	if (fDrmFd < 0) {
		static const char* kDevices[] = {
			"/dev/dri/renderD128", "/dev/dri/renderD129",
			"/dev/dri/card0", "/dev/dri/card1",
			NULL
		};
		for (int32 i = 0; kDevices[i] != NULL; i++) {
			fDrmFd = open(kDevices[i], O_RDWR | O_CLOEXEC);
			if (fDrmFd >= 0) {
				fOwnsDrmFd = true;
				break;
			}
		}
	}

	if (fDrmFd < 0)
		return B_ERROR;

	fDevice = gbm_create_device(fDrmFd);
	if (fDevice == NULL) {
		Shutdown();
		return B_ERROR;
	}

	return B_OK;
}


void
GbmBackend::Shutdown()
{
	if (fDevice != NULL) {
		gbm_device_destroy(fDevice);
		fDevice = NULL;
	}
	if (fOwnsDrmFd && fDrmFd >= 0)
		close(fDrmFd);
	fDrmFd = -1;
	fOwnsDrmFd = false;
}


const char*
GbmBackend::Name() const
{
	return "gbm";
}


uint32
GbmBackend::Capabilities() const
{
	return B_BUFFER_CAP_DMA_BUF | B_BUFFER_CAP_MODIFIERS
		| B_BUFFER_CAP_SCAN_OUT | B_BUFFER_CAP_CPU | B_BUFFER_CAP_FENCES;
}


int32
GbmBackend::Rank() const
{
	// Real hardware beats the area floor; vendor backends rank higher.
	return 100;
}


status_t
GbmBackend::GetSupportedFourcc(uint32* fourccs, uint32* count) const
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


status_t
GbmBackend::GetSupportedModifiers(uint32 fourcc, uint64* modifiers,
	uint32* count) const
{
	if (fDevice == NULL || count == NULL)
		return B_BAD_VALUE;

	uint32 format = _gbm_format_for_fourcc(fourcc);
	if (format == 0)
		return B_BAD_VALUE;

	// gbm_device has no portable modifier enumerator; probe by
	// allocating one object and reading its modifier back.
	struct gbm_bo* bo = gbm_bo_create(fDevice, 64, 64, format,
		GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT);
	if (bo == NULL) {
		*count = 0;
		return B_NOT_SUPPORTED;
	}

	uint64 modifier = gbm_bo_get_modifier(bo);
	gbm_bo_destroy(bo);

	if (modifier == DRM_FORMAT_MOD_INVALID) {
		*count = 0;
		return B_NOT_SUPPORTED;
	}

	if (modifiers == NULL || *count == 0) {
		*count = 1;
		return B_OK;
	}

	modifiers[0] = modifier;
	*count = 1;
	return B_OK;
}


BBuffer*
GbmBackend::CreateBuffer(const BBufferDescriptor& desc, status_t* _error)
{
	if (fDevice == NULL || desc.width == 0 || desc.height == 0) {
		if (_error != NULL)
			*_error = B_NOT_SUPPORTED;
		return NULL;
	}

	uint32 fourcc = desc.fourcc != 0
		? desc.fourcc : buffer_fourcc_for_color_space(desc.colorSpace);
	uint32 format = _gbm_format_for_fourcc(fourcc);
	if (format == 0) {
		if (_error != NULL)
			*_error = B_BAD_VALUE;
		return NULL;
	}

	uint32 usage = 0;
	if ((desc.usage & B_BUFFER_GPU_RENDER) != 0
			|| (desc.usage & B_BUFFER_GPU_SAMPLE) != 0)
		usage |= GBM_BO_USE_RENDERING;
	if ((desc.usage & B_BUFFER_SCAN_OUT) != 0)
		usage |= GBM_BO_USE_SCANOUT;
	if ((desc.usage & (B_BUFFER_CPU_READ | B_BUFFER_CPU_WRITE)) != 0) {
		// LINEAR keeps the server blitters and client CPU access
		// valid; without it this request is not ours to serve.
		usage |= GBM_BO_USE_WRITE | GBM_BO_USE_LINEAR;
	}
	if (usage == 0)
		usage = GBM_BO_USE_RENDERING;

	struct gbm_bo* bo = gbm_bo_create(fDevice, desc.width, desc.height,
		format, usage);
	if (bo == NULL && (usage & GBM_BO_USE_SCANOUT) != 0) {
		// Scan-out is an optimisation, never a requirement.
		usage &= ~GBM_BO_USE_SCANOUT;
		bo = gbm_bo_create(fDevice, desc.width, desc.height, format, usage);
	}
	if (bo == NULL) {
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	int fd = gbm_bo_get_fd(bo);
	if (fd < 0) {
		gbm_bo_destroy(bo);
		if (_error != NULL)
			*_error = B_NOT_SUPPORTED;
		return NULL;
	}

	area_id area = -1;
#ifndef VOS_BUFFER_HOST
	char name[B_OS_NAME_LENGTH];
	snprintf(name, sizeof(name), "gbm buffer %d", (int)getpid());
	size_t size = (size_t)gbm_bo_get_stride(bo) * gbm_bo_get_height(bo);
	area = create_area_from_fd(name, NULL, B_ANY_ADDRESS, size, 0,
		B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA, fd);
#endif

	GbmBuffer* buffer = new(nothrow) GbmBuffer(this, bo, fd, area);
	if (buffer == NULL) {
		if (area >= 0)
			delete_area(area);
		close(fd);
		gbm_bo_destroy(bo);
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	buffer->ImportMetadata(desc);
	buffer->SetSize(desc.width, desc.height, gbm_bo_get_stride(bo),
		fourcc, gbm_bo_get_modifier(bo), desc.usage,
		desc.colorSpace != B_NO_COLOR_SPACE
			? desc.colorSpace : buffer_color_space_for_fourcc(fourcc));

	if (_error != NULL)
		*_error = B_OK;
	return buffer;
}


BBuffer*
GbmBackend::ImportBuffer(const BBufferDescriptor& desc, status_t* _error)
{
	if (fDevice == NULL || desc.planeCount == 0 || desc.planes[0].fd < 0) {
		if (_error != NULL)
			*_error = B_BAD_VALUE;
		return NULL;
	}

	uint32 fourcc = desc.fourcc != 0
		? desc.fourcc : buffer_fourcc_for_color_space(desc.colorSpace);
	uint32 format = _gbm_format_for_fourcc(fourcc);

	uint32 usage = GBM_BO_USE_RENDERING | GBM_BO_USE_WRITE;
	if ((desc.usage & B_BUFFER_SCAN_OUT) != 0)
		usage |= GBM_BO_USE_SCANOUT;

	struct gbm_import_fd_modifier_data data;
	memset(&data, 0, sizeof(data));
	data.width = desc.width;
	data.height = desc.height;
	data.format = format != 0 ? format : GBM_FORMAT_ARGB8888;
	data.num_fds = 1;
	data.fds[0] = desc.planes[0].fd;
	data.strides[0] = desc.planes[0].stride;
	data.offsets[0] = desc.planes[0].offset;
	data.modifier = desc.modifier;

	struct gbm_bo* bo = gbm_bo_import(fDevice, GBM_BO_IMPORT_FD_MODIFIER,
		&data, usage);
	if (bo == NULL && desc.modifier == B_BUFFER_MOD_UNKNOWN) {
		struct gbm_import_fd_data legacy;
		memset(&legacy, 0, sizeof(legacy));
		legacy.fd = desc.planes[0].fd;
		legacy.width = desc.width;
		legacy.height = desc.height;
		legacy.stride = desc.planes[0].stride;
		legacy.format = data.format;
		bo = gbm_bo_import(fDevice, GBM_BO_IMPORT_FD, &legacy, usage);
	}
	if (bo == NULL) {
		if (_error != NULL)
			*_error = B_NOT_SUPPORTED;
		return NULL;
	}

	int fd = dup(desc.planes[0].fd);
	if (fd < 0) {
		gbm_bo_destroy(bo);
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	GbmBuffer* buffer = new(nothrow) GbmBuffer(this, bo, fd, -1);
	if (buffer == NULL) {
		close(fd);
		gbm_bo_destroy(bo);
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	buffer->ImportMetadata(desc);
	buffer->SetSize(desc.width, desc.height, desc.planes[0].stride,
		fourcc, gbm_bo_get_modifier(bo), desc.usage, desc.colorSpace);

	if (_error != NULL)
		*_error = B_OK;
	return buffer;
}


extern "C" BBufferBackend*
instantiate_buffer_backend()
{
	// The roster probes and calls Init(); a NULL device there means
	// no render node and the backend is skipped silently.
	return new(std::nothrow) GbmBackend();
}
