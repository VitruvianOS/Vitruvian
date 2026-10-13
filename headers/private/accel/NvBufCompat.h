/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef ACCEL_NVBUF_COMPAT_H
#define ACCEL_NVBUF_COMPAT_H


#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>


// Minimal NvBufSurface declarations. The struct layouts and enum
// values match NVIDIA's public L4T header (r35/r36), which we cannot
// redistribute, so the few facts we need are restated here; a layout
// check against the real header is part of the job's verification.
// Every entry point is resolved with dlsym, so nothing links against
// the L4T libraries at build time and non-Tegra builds stay clean.

#define VOS_NVBUF_MAX_PLANES		4
#define VOS_NVBUF_STRUCTURE_PADDING	4


enum {
	VOS_NVBUF_MEM_DEFAULT			= 0,
	VOS_NVBUF_MEM_CUDA_PINNED		= 1,
	VOS_NVBUF_MEM_CUDA_DEVICE		= 2,
	VOS_NVBUF_MEM_CUDA_UNIFIED		= 3,
	VOS_NVBUF_MEM_SURFACE_ARRAY		= 4,
	VOS_NVBUF_MEM_HANDLE			= 5,
	VOS_NVBUF_MEM_SYSTEM			= 6,
};


enum {
	VOS_NVBUF_LAYOUT_PITCH			= 0,
	VOS_NVBUF_LAYOUT_BLOCK_LINEAR	= 1,
};


// Values verified against the L4T r36.2 header's enumeration order.
enum {
	VOS_NVBUF_COLOR_FORMAT_INVALID	= 0,
	VOS_NVBUF_COLOR_FORMAT_RGBA		= 19,
	VOS_NVBUF_COLOR_FORMAT_BGRA		= 20,
};


enum {
	VOS_NVBUF_MAP_READ				= 0,
	VOS_NVBUF_MAP_WRITE				= 1,
	VOS_NVBUF_MAP_READ_WRITE		= 2,
};


struct NvBufSurfacePlaneParams {
	uint32_t	num_planes;
	uint32_t	width[VOS_NVBUF_MAX_PLANES];
	uint32_t	height[VOS_NVBUF_MAX_PLANES];
	uint32_t	pitch[VOS_NVBUF_MAX_PLANES];
	uint32_t	offset[VOS_NVBUF_MAX_PLANES];
	uint32_t	psize[VOS_NVBUF_MAX_PLANES];
	uint32_t	bytesPerPix[VOS_NVBUF_MAX_PLANES];
	void*		_reserved[VOS_NVBUF_STRUCTURE_PADDING
				* VOS_NVBUF_MAX_PLANES];
};


struct NvBufSurfaceMappedAddr {
	void*		addr[VOS_NVBUF_MAX_PLANES];
	void*		eglImage;
	void*		_reserved[VOS_NVBUF_STRUCTURE_PADDING];
};


struct NvBufSurfaceParams {
	uint32_t	width;
	uint32_t	height;
	uint32_t	pitch;
	uint32_t	colorFormat;
	uint32_t	layout;
	uint64_t	bufferDesc;		// dmabuf fd for surface array memory
	uint32_t	dataSize;
	void*		dataPtr;
	NvBufSurfacePlaneParams planeParams;
	NvBufSurfaceMappedAddr mappedAddr;
	void*		paramex;
	void*		_reserved[VOS_NVBUF_STRUCTURE_PADDING - 1];
};


struct NvBufSurface {
	uint32_t	gpuId;
	uint32_t	batchSize;
	uint32_t	numFilled;
	bool		isContiguous;
	uint32_t	memType;
	NvBufSurfaceParams* surfaceList;
	void*		_reserved[VOS_NVBUF_STRUCTURE_PADDING];
};


struct NvBufSurfaceCreateParams {
	uint32_t	gpuId;
	uint32_t	width;
	uint32_t	height;
	uint32_t	size;
	bool		isContiguous;
	uint32_t	colorFormat;
	uint32_t	layout;
	uint32_t	memType;
};


//! dlopen'd handle on libnvbufsurface, the allocator, mapper and
//! dma-buf exporter. Absent on non-Tegra machines; Load() failing is
//! the backend's and renderer's cue to refuse, never an error.
class NvBufSurfaceApi {
public:
							NvBufSurfaceApi();
							~NvBufSurfaceApi();

	bool					Load();
	bool					IsLoaded() const { return fHandle != NULL; }

	int						Create(NvBufSurface** surf, uint32_t batchSize,
								NvBufSurfaceCreateParams* params);
	int						Destroy(NvBufSurface* surf);
	int						Map(NvBufSurface* surf, int index, int plane,
								int type);
	int						UnMap(NvBufSurface* surf, int index, int plane);
	int						SyncForCpu(NvBufSurface* surf, int index,
								int plane);
	int						SyncForDevice(NvBufSurface* surf, int index,
								int plane);
	int						FromFd(int dmabufFd, void** buffer);
	int						MapEglImage(NvBufSurface* surf, int index);
	int						UnMapEglImage(NvBufSurface* surf, int index);

private:
	bool					_Resolve();

private:
	void*					fHandle;
	int						(*fCreate)(NvBufSurface**, uint32_t,
								NvBufSurfaceCreateParams*);
	int						(*fDestroy)(NvBufSurface*);
	int						(*fMap)(NvBufSurface*, int, int, int);
	int						(*fUnMap)(NvBufSurface*, int, int);
	int						(*fSyncForCpu)(NvBufSurface*, int, int);
	int						(*fSyncForDevice)(NvBufSurface*, int, int);
	int						(*fFromFd)(int, void**);
	int						(*fMapEglImage)(NvBufSurface*, int);
	int						(*fUnMapEglImage)(NvBufSurface*, int);
};


// VIC 2D engine transform, the hardware blit behind the backend's
// Blit(). Separate library from the allocator.
struct NvBufSurfTransformRect {
	uint32_t	top;
	uint32_t	left;
	uint32_t	width;
	uint32_t	height;
};


enum {
	VOS_NVBUFSURF_TRANSFORM_NONE		= 0,
	VOS_NVBUFSURF_TRANSFORM_FILTER_NONE	= 6,	// Inter_Default
	VOS_NVBUFSURF_FLAG_CROP_SRC			= 1,
	VOS_NVBUFSURF_FLAG_CROP_DST			= 1 << 1,
	VOS_NVBUFSURF_FLAG_FILTER			= 1 << 2,
	VOS_NVBUFSURF_TRANSFORM_SUCCESS		= 0,
};


struct NvBufSurfTransformParams {
	uint32_t	transform_flag;
	int			transform_flip;
	int			transform_filter;
	NvBufSurfTransformRect* src_rect;
	NvBufSurfTransformRect* dst_rect;
};


class NvBufTransformApi {
public:
							NvBufTransformApi();
							~NvBufTransformApi();

	bool					Load();
	bool					IsLoaded() const { return fHandle != NULL; }

	int						Transform(NvBufSurface* src, NvBufSurface* dst,
								NvBufSurfTransformParams* params);

private:
	void*					fHandle;
	int						(*fTransform)(NvBufSurface*, NvBufSurface*,
								NvBufSurfTransformParams*);
};


#endif	// ACCEL_NVBUF_COMPAT_H
