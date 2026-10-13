/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef ACCEL_TEGRA_BACKEND_H
#define ACCEL_TEGRA_BACKEND_H


#include <accel/BufferBackend.h>
#include <accel/NvBufCompat.h>


class TegraBuffer : public BBuffer {
public:
								TegraBuffer(BBufferBackend* backend,
									NvBufSurfaceApi* api,
									NvBufSurface* surface, int fd,
									area_id area);
	virtual						~TegraBuffer();

			NvBufSurface*		Surface() const	{ return fSurface; }

protected:
	virtual	void*				_Map(uint32 plane);
	virtual	void				_Unmap(uint32 plane);

private:
			NvBufSurfaceApi*	fApi;
			NvBufSurface*		fSurface;
};


/*!	\class TegraBackend TegraBackend.h
	\brief Tegra buffer backend on the L4T NvBufSurface allocator.

	Pitch-linear BGRA surfaces from NvBufSurface, exported as dma-buf
	fds and CPU mapped through the vendor cache sync calls; the VIC 2D
	engine serves Blit when the transform library is present. On any
	other machine the library probe fails and the roster never sees
	this backend, so desktop images are untouched.
*/
class TegraBackend : public BBufferBackend {
public:
								TegraBackend();
	virtual						~TegraBackend();

	virtual	status_t			Init();
	virtual	void				Shutdown();

	virtual	const char*		Name() const;
	virtual	uint32				Capabilities() const;
	virtual	int32				Rank() const;

	virtual	status_t			GetSupportedFourcc(uint32* fourccs,
									uint32* count) const;

	virtual	BBuffer*			CreateBuffer(const BBufferDescriptor& desc,
									status_t* _error = NULL);
	virtual	BBuffer*			ImportBuffer(const BBufferDescriptor& desc,
									status_t* _error = NULL);

	virtual	status_t			Blit(BBuffer* dst, BBuffer* src,
									const BRect& srcRect,
									const BPoint& dstOrigin);

private:
			NvBufSurfaceApi		fSurfaceApi;
			NvBufTransformApi	fTransformApi;
};


#endif	// ACCEL_TEGRA_BACKEND_H
