/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef ACCEL_BUFFER_H
#define ACCEL_BUFFER_H


#include <GraphicsDefs.h>
#include <OS.h>
#include <Rect.h>
#include <SupportDefs.h>

#include <Referenceable.h>


class BBufferBackend;
class BBufferFence;


//! What a consumer intends to do with a buffer. Backends translate
//! these into allocation flags and refuse what they cannot honour.
enum {
	B_BUFFER_CPU_READ		= 1 << 0,
	B_BUFFER_CPU_WRITE		= 1 << 1,
	B_BUFFER_GPU_RENDER		= 1 << 2,
	B_BUFFER_GPU_SAMPLE		= 1 << 3,
	B_BUFFER_SCAN_OUT		= 1 << 4,
	B_BUFFER_VIDEO			= 1 << 5,
};


//! What a backend offers beyond the minimum. Callers must check caps
//! before using an optimisation; every cap has a working fallback.
enum {
	B_BUFFER_CAP_DMA_BUF	= 1 << 0,	// exports dma-buf descriptors
	B_BUFFER_CAP_MODIFIERS	= 1 << 1,	// real DRM_FORMAT_MOD_* values
	B_BUFFER_CAP_SCAN_OUT	= 1 << 2,	// KMS scan-out capable
	B_BUFFER_CAP_HW_BLIT	= 1 << 3,	// 2D engine blits
	B_BUFFER_CAP_VIDEO		= 1 << 4,	// video decode targets
	B_BUFFER_CAP_FENCES		= 1 << 5,	// sync_file fences
	B_BUFFER_CAP_CPU		= 1 << 6,	// CPU mappable
};


//! DRM fourccs the layer understands natively.
#define B_BUFFER_FOURCC_AR24	0x34325241	// DRM_FORMAT_ARGB8888
#define B_BUFFER_FOURCC_XR24	0x34325258	// DRM_FORMAT_XRGB8888

#define B_BUFFER_MOD_UNKNOWN	UINT64_MAX


struct BBufferPlane {
	int			fd;			// dma-buf descriptor, -1 = none
	uint32		stride;		// bytes per row
	uint32		offset;		// byte offset into the plane object
};


//! The wire contract shape: geometry plus one plane per fd, so one
//! BMessage encoding carries any backend's buffer.
struct BBufferDescriptor {
	uint32		width;
	uint32		height;
	uint32		fourcc;			// B_BUFFER_FOURCC_*, 0 = from colorSpace
	uint64		modifier;		// B_BUFFER_MOD_UNKNOWN = implicit
	uint32		usage;
	color_space	colorSpace;		// B_NO_COLOR_SPACE = from fourcc
	uint32		planeCount;		// 0 = area only
	BBufferPlane planes[4];
	area_id		area;			// carrying area, -1 = none
	int32		areaOffset;
};


/*!	\class BBuffer Buffer.h
	\brief One shared, hardware accelerated memory buffer.

	A buffer is size, format (fourcc + modifier), stride, usage flags,
	and one or more dma-buf descriptors or one area as backing. GPU
	backends allocate and export; the area backend is today's shared
	memory behaviour and is always available. Cross team sharing passes
	the descriptor (or the area id) over the existing messaging; the
	receiver imports it once and every later frame is zero copy.

	Lifetime: a buffer keeps its own references on whatever it was
	imported from, so it survives the creator's death as long as any
	team holds it. Fences ride separately (BBufferFence).
*/
class BBuffer : public BReferenceable {
public:
								//! Import is backend mediated; use
								//! BBufferBackend::ImportBuffer().
								BBuffer(BBufferBackend* backend,
									const BBufferPlane* planes,
									uint32 planeCount,
									area_id area, int32 areaOffset);
	virtual						~BBuffer();

			uint32				Width() const	{ return fWidth; }
			uint32				Height() const	{ return fHeight; }
			uint32				Stride(uint32 plane = 0) const;
			uint32				Fourcc() const	{ return fFourcc; }
			uint64				Modifier() const { return fModifier; }
			uint32				Usage() const	{ return fUsage; }
			color_space			ColorSpace() const { return fColorSpace; }

			uint32				PlaneCount() const { return fPlaneCount; }
			int					Fd(uint32 plane = 0) const;

			//! Area carrying the pixels when one exists (area backend,
			//! or a dma-buf wrapped for the ordinary bitmap protocol).
			area_id				Area() const	{ return fArea; }
			int32				AreaOffset() const { return fAreaOffset; }

			bool				IsValid() const
									{ return fWidth > 0 && fHeight > 0; }

			const char*			BackendName() const;
			BBufferBackend*		Backend() const	{ return fBackend; }

	//! Explicit CPU access with cache synchronisation. The returned
	//! pointer is valid until the matching EndCpuAccess(). acquire
	//! (optional) is waited before the CPU may read the pixels.
			void*				BeginCpuAccess(bool write,
									BBufferFence* acquire = NULL);
			status_t			EndCpuAccess(bool write,
									BBufferFence** release = NULL);

	//! Fill (or read) the wire contract shape. The same fields cross
	//! the message link for bitmaps, GL views and video frames.
			status_t			Export(BBufferDescriptor* descriptor) const;
			status_t			ImportMetadata(const BBufferDescriptor& d);

			void				SetSize(uint32 width, uint32 height,
									uint32 stride, uint32 fourcc,
									uint64 modifier, uint32 usage,
									color_space colorSpace);

protected:
	virtual	void*				_Map(uint32 plane);
	virtual	void				_Unmap(uint32 plane);
	virtual	void*				_AcquireGpuAccess(BBufferFence* acquire);
	virtual	status_t			_ReleaseGpuAccess(BBufferFence** release);

protected:
			BBufferBackend*		fBackend;
			BBufferPlane		fPlanes[4];
			uint32				fPlaneCount;
			area_id				fArea;
			int32				fAreaOffset;
			uint32				fWidth;
			uint32				fHeight;
			uint32				fFourcc;
			uint64				fModifier;
			uint32				fUsage;
			color_space			fColorSpace;
			void*				fMappings[4];
			void*				fCpuAddress;
			int32				fMapCount;
};


//! Message keys for the descriptor, stable across producers.
#define B_BUFFER_KEY_WIDTH		"buf:width"
#define B_BUFFER_KEY_HEIGHT		"buf:height"
#define B_BUFFER_KEY_FOURCC		"buf:fourcc"
#define B_BUFFER_KEY_MODIFIER	"buf:modifier"
#define B_BUFFER_KEY_USAGE		"buf:usage"
#define B_BUFFER_KEY_CSPACE		"buf:cspace"
#define B_BUFFER_KEY_STRIDE		"buf:stride"
#define B_BUFFER_KEY_AREA		"buf:area"
#define B_BUFFER_KEY_AREAOFF	"buf:areaoff"
#define B_BUFFER_KEY_FENCE		"buf:fence"


//! Legacy color space to fourcc mapping used by every producer that
//! only speaks color_space (BBitmap and friends).
uint32		buffer_fourcc_for_color_space(color_space space);
color_space	buffer_color_space_for_fourcc(uint32 fourcc);


#endif	// ACCEL_BUFFER_H
