/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef ACCEL_BUFFER_BACKEND_H
#define ACCEL_BUFFER_BACKEND_H


#include <accel/Buffer.h>


/*!	\class BBufferBackend BufferBackend.h
	\brief Plugin interface every buffer allocator speaks.

	Backends are add-ons (same model as the GL renderers): a self
-contained shared library exporting instantiate_buffer_backend().
The roster probes each add-on, asks its rank, and the first backend
that can satisfy a request wins.
*/
class BBufferBackend {
public:
	virtual						~BBufferBackend();

	//! Probe hardware and prepare the backend. Failure means the
	//! roster skips it; never a user visible error.
	virtual	status_t			Init() = 0;
	virtual	void				Shutdown() = 0;

	virtual	const char*		Name() const = 0;

	//! B_BUFFER_CAP_* bits.
	virtual	uint32				Capabilities() const = 0;

	//! Higher rank wins among backends that can serve a request.
	virtual	int32				Rank() const = 0;

	//! Enumerated for client allocation hints (dmabuf feedback idea:
	//! clients pick scanout friendly formats only when it helps).
	virtual	status_t			GetSupportedFourcc(uint32* fourccs,
									uint32* count) const;
	virtual	status_t			GetSupportedModifiers(uint32 fourcc,
									uint64* modifiers, uint32* count) const;

	//! Allocate a new buffer. desc->planes/fd/area are inputs for
	//! import-style creation where the backend supports it, otherwise
	//! outputs. NULL with the error in the descriptor shape.
	virtual	BBuffer*			CreateBuffer(const BBufferDescriptor& desc,
									status_t* _error = NULL) = 0;

	//! Import descriptors the producer exported (dma-buf fd or area).
	virtual	BBuffer*			ImportBuffer(const BBufferDescriptor& desc,
									status_t* _error = NULL) = 0;

	//! Hardware 2D engine copy; B_NOT_SUPPORTED when the backend has
	//! none (callers fall back to the CPU memcpy, today's cost).
	virtual	status_t			Blit(BBuffer* dst, BBuffer* src,
									const BRect& srcRect,
									const BPoint& dstOrigin);

	//! A GPU progress fence for work the backend queued; NULL when
	//! the backend has no async engine.
	virtual	BBufferFence*		CreateFence();
};


extern "C" {
	//! Add-on factory, same shape as instantiate_gl_renderer.
	BBufferBackend*		instantiate_buffer_backend();
}

typedef BBufferBackend* (*buffer_backend_factory)();


#endif	// ACCEL_BUFFER_BACKEND_H
