/*
 * Copyright 2021-2026, Dario Casalinuovo.
 * Distributed under the terms of the GPL License.
 */

#include "DrmBuffer.h"

#include <errno.h>
#include <new>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <drm_fourcc.h>



DrmBuffer::DrmBuffer(int fd, modeset_dev* dev, bool isBack)
	:
	fDev(dev),
	fIsBack(isBack),
	fErr(B_ERROR),
	fColorSpace(B_RGB32),
	fBits(NULL),
	fStride(0),
	fFbId(0),
	fWidth(0),
	fHeight(0),
	fDrmFd(-1),
	fGemHandle(0)
{
	fErr = B_OK;
}


DrmBuffer::DrmBuffer(uint8_t* bits, uint32_t stride, uint32_t fbId,
	uint32_t width, uint32_t height)
	:
	fDev(NULL),
	fIsBack(false),
	fErr(B_OK),
	fColorSpace(B_RGB32),
	fBits(bits),
	fStride(stride),
	fFbId(fbId),
	fWidth(width),
	fHeight(height),
	fDrmFd(-1),
	fGemHandle(0)
{
}


DrmBuffer::~DrmBuffer()
{
	CALLED();

	if (fDrmFd >= 0) {
		if (fFbId != 0)
			drmModeRmFB(fDrmFd, fFbId);
		if (fGemHandle != 0) {
			struct drm_gem_close closeArg;
			memset(&closeArg, 0, sizeof(closeArg));
			closeArg.handle = fGemHandle;
			drmIoctl(fDrmFd, DRM_IOCTL_GEM_CLOSE, &closeArg);
		}
	}
}


/* static */
status_t
DrmBuffer::ImportDmaBuf(int drmFd, int dmaBufFd, uint32_t fourcc,
	uint32_t width, uint32_t height, uint32_t stride, DrmBuffer** _buffer)
{
	if (drmFd < 0 || dmaBufFd < 0 || width == 0 || height == 0
		|| stride == 0 || _buffer == NULL) {
		return B_BAD_VALUE;
	}

	uint32_t handle = 0;
	if (drmPrimeFDToHandle(drmFd, dmaBufFd, &handle) != 0)
		return B_ERROR;

	uint32_t handles[4] = { handle, 0, 0, 0 };
	uint32_t pitches[4] = { stride, 0, 0, 0 };
	uint32_t offsets[4] = { 0, 0, 0, 0 };
	uint32_t fbId = 0;
	if (drmModeAddFB2(drmFd, width, height, fourcc, handles, pitches,
			offsets, &fbId, 0) != 0) {
		struct drm_gem_close closeArg;
		memset(&closeArg, 0, sizeof(closeArg));
		closeArg.handle = handle;
		drmIoctl(drmFd, DRM_IOCTL_GEM_CLOSE, &closeArg);
		return B_ERROR;
	}

	DrmBuffer* buffer = new(std::nothrow) DrmBuffer(NULL, stride, fbId,
		width, height);
	if (buffer == NULL) {
		drmModeRmFB(drmFd, fbId);
		struct drm_gem_close closeArg;
		memset(&closeArg, 0, sizeof(closeArg));
		closeArg.handle = handle;
		drmIoctl(drmFd, DRM_IOCTL_GEM_CLOSE, &closeArg);
		return B_NO_MEMORY;
	}

	buffer->fDrmFd = drmFd;
	buffer->fGemHandle = handle;
	*_buffer = buffer;
	return B_OK;
}


status_t
DrmBuffer::InitCheck() const
{
	CALLED();
	return fErr;
}


color_space
DrmBuffer::ColorSpace() const
{
	CALLED();
	return fColorSpace;
}


void*
DrmBuffer::Bits() const
{
	CALLED();
	if (fBits != NULL)
		return (void*)fBits;
	if (fDev == NULL)
		return NULL;
	return (void*)(fIsBack ? fDev->back_map : fDev->map);
}


uint32
DrmBuffer::BytesPerRow() const
{
	CALLED();
	return fStride != 0 ? fStride
		: (fIsBack ? fDev->back_stride : fDev->stride);
}


uint32
DrmBuffer::GetFbId() const
{
	return fFbId != 0 ? fFbId
		: (fIsBack ? fDev->back_fb : fDev->fb);
}


uint32
DrmBuffer::Width() const
{
	CALLED();
	return fWidth != 0 ? fWidth : fDev->width;
}


uint32
DrmBuffer::Height() const
{
	CALLED();
	return fHeight != 0 ? fHeight : fDev->height;
}
