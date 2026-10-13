/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#include <accel/NvBufCompat.h>

#include <SupportDefs.h>


static const char* kSurfaceLibraries[] = {
	"libnvbufsurface.so.1.0.0",
	"libnvbufsurface.so",
	"/usr/lib/aarch64-linux-gnu/nvidia/libnvbufsurface.so.1.0.0",
	"/usr/lib/aarch64-linux-gnu/tegra/libnvbufsurface.so.1.0.0",
	"/usr/lib/arm-linux-gnueabihf/nvidia/libnvbufsurface.so.1.0.0",
	NULL
};


static const char* kTransformLibraries[] = {
	"libnvbufsurftransform.so.1.0.0",
	"libnvbufsurftransform.so",
	"/usr/lib/aarch64-linux-gnu/nvidia/libnvbufsurftransform.so.1.0.0",
	"/usr/lib/aarch64-linux-gnu/tegra/libnvbufsurftransform.so.1.0.0",
	"/usr/lib/arm-linux-gnueabihf/nvidia/libnvbufsurftransform.so.1.0.0",
	NULL
};


static void*
_load_library(const char* const* names)
{
	for (int32 i = 0; names[i] != NULL; i++) {
		void* handle = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
		if (handle != NULL)
			return handle;
	}
	return NULL;
}


NvBufSurfaceApi::NvBufSurfaceApi()
	:
	fHandle(NULL),
	fCreate(NULL),
	fDestroy(NULL),
	fMap(NULL),
	fUnMap(NULL),
	fSyncForCpu(NULL),
	fSyncForDevice(NULL),
	fFromFd(NULL),
	fMapEglImage(NULL),
	fUnMapEglImage(NULL)
{
}


NvBufSurfaceApi::~NvBufSurfaceApi()
{
	if (fHandle != NULL)
		dlclose(fHandle);
}


bool
NvBufSurfaceApi::Load()
{
	if (fHandle != NULL)
		return true;

	fHandle = _load_library(kSurfaceLibraries);
	if (fHandle == NULL)
		return false;

	if (!_Resolve()) {
		dlclose(fHandle);
		fHandle = NULL;
		return false;
	}
	return true;
}


bool
NvBufSurfaceApi::_Resolve()
{
	fCreate = (int (*)(NvBufSurface**, uint32_t,
		NvBufSurfaceCreateParams*))dlsym(fHandle, "NvBufSurfaceCreate");
	fDestroy = (int (*)(NvBufSurface*))dlsym(fHandle, "NvBufSurfaceDestroy");
	fMap = (int (*)(NvBufSurface*, int, int, int))dlsym(fHandle,
		"NvBufSurfaceMap");
	fUnMap = (int (*)(NvBufSurface*, int, int))dlsym(fHandle,
		"NvBufSurfaceUnMap");
	fSyncForCpu = (int (*)(NvBufSurface*, int, int))dlsym(fHandle,
		"NvBufSurfaceSyncForCpu");
	fSyncForDevice = (int (*)(NvBufSurface*, int, int))dlsym(fHandle,
		"NvBufSurfaceSyncForDevice");
	fFromFd = (int (*)(int, void**))dlsym(fHandle, "NvBufSurfaceFromFd");
	fMapEglImage = (int (*)(NvBufSurface*, int))dlsym(fHandle,
		"NvBufSurfaceMapEglImage");
	fUnMapEglImage = (int (*)(NvBufSurface*, int))dlsym(fHandle,
		"NvBufSurfaceUnMapEglImage");

	// MapEglImage gates the zero-copy present, but a stack without it
	// can still allocate and export, so only the allocator is mandatory.
	return fCreate != NULL && fDestroy != NULL && fMap != NULL
		&& fUnMap != NULL && fSyncForCpu != NULL && fSyncForDevice != NULL
		&& fFromFd != NULL;
}


int
NvBufSurfaceApi::Create(NvBufSurface** surf, uint32_t batchSize,
	NvBufSurfaceCreateParams* params)
{
	return fCreate(surf, batchSize, params);
}


int
NvBufSurfaceApi::Destroy(NvBufSurface* surf)
{
	return fDestroy(surf);
}


int
NvBufSurfaceApi::Map(NvBufSurface* surf, int index, int plane, int type)
{
	return fMap(surf, index, plane, type);
}


int
NvBufSurfaceApi::UnMap(NvBufSurface* surf, int index, int plane)
{
	return fUnMap(surf, index, plane);
}


int
NvBufSurfaceApi::SyncForCpu(NvBufSurface* surf, int index, int plane)
{
	return fSyncForCpu(surf, index, plane);
}


int
NvBufSurfaceApi::SyncForDevice(NvBufSurface* surf, int index, int plane)
{
	return fSyncForDevice(surf, index, plane);
}


int
NvBufSurfaceApi::FromFd(int dmabufFd, void** buffer)
{
	return fFromFd(dmabufFd, buffer);
}


int
NvBufSurfaceApi::MapEglImage(NvBufSurface* surf, int index)
{
	if (fMapEglImage == NULL)
		return -1;
	return fMapEglImage(surf, index);
}


int
NvBufSurfaceApi::UnMapEglImage(NvBufSurface* surf, int index)
{
	if (fUnMapEglImage == NULL)
		return -1;
	return fUnMapEglImage(surf, index);
}


NvBufTransformApi::NvBufTransformApi()
	:
	fHandle(NULL),
	fTransform(NULL)
{
}


NvBufTransformApi::~NvBufTransformApi()
{
	if (fHandle != NULL)
		dlclose(fHandle);
}


bool
NvBufTransformApi::Load()
{
	if (fHandle != NULL)
		return true;

	fHandle = _load_library(kTransformLibraries);
	if (fHandle == NULL)
		return false;

	fTransform = (int (*)(NvBufSurface*, NvBufSurface*,
		NvBufSurfTransformParams*))dlsym(fHandle, "NvBufSurfTransform");
	if (fTransform == NULL) {
		dlclose(fHandle);
		fHandle = NULL;
		return false;
	}
	return true;
}


int
NvBufTransformApi::Transform(NvBufSurface* src, NvBufSurface* dst,
	NvBufSurfTransformParams* params)
{
	return fTransform(src, dst, params);
}
