/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef ACCEL_GBM_BACKEND_H
#define ACCEL_GBM_BACKEND_H


#include <accel/BufferBackend.h>

#include <gbm.h>


class GbmBuffer : public BBuffer {
public:
								GbmBuffer(BBufferBackend* backend,
									struct gbm_bo* bo, int fd, area_id area);
	virtual						~GbmBuffer();

			struct gbm_bo*		Bo() const	{ return fBo; }

protected:
	virtual	void*				_Map(uint32 plane);
	virtual	void				_Unmap(uint32 plane);

private:
			struct gbm_bo*		fBo;
			void*				fMapData;
};


/*!	\class GbmBackend GbmBackend.h
	\brief Mesa GBM buffer backend (AMD, Intel, ARM Mesa drivers).

	Allocates on the render node, exports dma-bufs with real
	modifiers, and prefers scan-out capable objects so the compositor
	can flip client buffers directly. CPU access forces LINEAR, the
	same hint contract as B_BITMAP_SUPPORTS_GBM: fall through, never
	fail the desktop.
*/
class GbmBackend : public BBufferBackend {
public:
								GbmBackend();
	virtual						~GbmBackend();

	virtual	status_t			Init();
	virtual	void				Shutdown();

	virtual	const char*		Name() const;
	virtual	uint32				Capabilities() const;
	virtual	int32				Rank() const;

	virtual	status_t			GetSupportedFourcc(uint32* fourccs,
									uint32* count) const;
	virtual	status_t			GetSupportedModifiers(uint32 fourcc,
									uint64* modifiers, uint32* count) const;

	virtual	BBuffer*			CreateBuffer(const BBufferDescriptor& desc,
									status_t* _error = NULL);
	virtual	BBuffer*			ImportBuffer(const BBufferDescriptor& desc,
									status_t* _error = NULL);

			struct gbm_device*	Device() const	{ return fDevice; }

private:
			int					fDrmFd;
			bool				fOwnsDrmFd;
			struct gbm_device*	fDevice;
};


#endif	// ACCEL_GBM_BACKEND_H
