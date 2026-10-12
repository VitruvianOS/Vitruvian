/*
 * Copyright 2021-2026, Dario Casalinuovo
 * All rights reserved. Distributed under the terms of the GPL license.
 */
#ifndef DRM_BUFFER_H
#define DRM_BUFFER_H

#include <xf86drm.h>
#include <xf86drmMode.h>

#include "modeset.h"
#include "RenderingBuffer.h"


#if DEBUG
	#define CALLED() 			printf("CALLED %s\n",__PRETTY_FUNCTION__)
#else
  	#define CALLED() 			((void)0)
#endif


class DrmBuffer : public RenderingBuffer {
public:
							DrmBuffer(int fd, modeset_dev* dev,
								bool isBack = false);
							DrmBuffer(uint8_t* bits, uint32_t stride,
								uint32_t fbId, uint32_t width,
								uint32_t height);
	virtual					~DrmBuffer();

	// Wraps a dma-buf fd (GL, video decoder, another process) as a
	// scanout capable DRM framebuffer. No CPU mapping: Bits() is NULL.
	static	status_t		ImportDmaBuf(int drmFd, int dmaBufFd,
								uint32_t fourcc, uint32_t width,
								uint32_t height, uint32_t stride,
								DrmBuffer** _buffer);

	virtual	status_t			InitCheck() const;

	virtual	color_space			ColorSpace() const;
	virtual	void*				Bits() const;
	virtual	uint32				BytesPerRow() const;
	virtual	uint32				Width() const;
	virtual	uint32				Height() const;

			uint32				GetFbId() const;

private:
			modeset_dev*		fDev;
			bool				fIsBack;
			status_t			fErr;
			color_space			fColorSpace;
			uint8_t*			fBits;
			uint32				fStride;
			uint32				fFbId;
			uint32				fWidth;
			uint32				fHeight;
			int					fDrmFd;
			uint32				fGemHandle;

};

#endif
