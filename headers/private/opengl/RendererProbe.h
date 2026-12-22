/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef OPENGL_RENDERER_PROBE_H
#define OPENGL_RENDERER_PROBE_H


#include <SupportDefs.h>
#include <string.h>


//! Ranks a renderer add-on can report from query_gl_renderer. Higher
//! wins; zero means the add-on refuses to run here.
enum {
	B_GL_RENDERER_RANK_REFUSE		= 0,
	B_GL_RENDERER_RANK_READBACK		= 50,
	B_GL_RENDERER_RANK_HARDWARE		= 100,
	B_GL_RENDERER_RANK_VENDOR		= 200,
};


//! Hardware and driver facts collected once per process and handed to
//! every add-on's probe so plugins rank against the same evidence.
struct BGLRendererFacts {
	bool	tegraCompatible;	// device tree compatible names tegra
	bool	drmDevice;			// a DRM render/card node could be opened
	bool	l4tEgl;				// NVIDIA's L4T EGL libraries are installed
	bool	l4tBufSurface;		// NvBufSurface era stack (JetPack 5+)
	bool	eglStreamEra;		// JetPack 4.x style stack, no NvBufSurface
	char	drmDriver[64];		// bound DRM driver, e.g. "nvidia"
	char	eglVendor[128];		// eglQueryString vendor, may be empty
};


//! Pure rank decision for the Tegra vendor plugin. Kept free of EGL
//! and syscalls so the host selection test can drive it with fake
//! hardware states.
static inline int32
gl_renderer_rank_tegra(const BGLRendererFacts& facts)
{
	if (!facts.tegraCompatible)
		return B_GL_RENDERER_RANK_REFUSE;

	// JetPack 4.x (Nano, TX2, old Xavier images): EGLStream era, no
	// NvBufSurface, no GBM platform. The old L4T EGL still runs the
	// readback renderer; the vendor plugin has nothing better to add.
	if (facts.eglStreamEra || !facts.l4tBufSurface)
		return B_GL_RENDERER_RANK_REFUSE;

	if (facts.eglVendor[0] != '\0'
			&& strcmp(facts.eglVendor, "NVIDIA Corporation") != 0) {
		// Tegra board whose EGL vendor is not NVIDIA (mesa over
		// mainline): the Mesa plugins own that combination.
		return B_GL_RENDERER_RANK_REFUSE;
	}

	return B_GL_RENDERER_RANK_VENDOR;
}


//! Rank for the Mesa GBM renderer: needs any usable DRM device. On a
//! Tegra box it stays below the vendor plugin, which is the intent.
static inline int32
gl_renderer_rank_mesa_egl(const BGLRendererFacts& facts)
{
	if (!facts.drmDevice)
		return B_GL_RENDERER_RANK_REFUSE;

	return B_GL_RENDERER_RANK_HARDWARE;
}


//! Rank for the surfaceless readback renderer: the floor that runs
//! wherever an EGL implementation exists, including Tegra on the old
//! L4T stack and software GL on machines with no DRM device.
static inline int32
gl_renderer_rank_mesa_surfaceless(const BGLRendererFacts& /*facts*/)
{
	return B_GL_RENDERER_RANK_READBACK;
}


//! Probe entry every renderer add-on exports. Given the shared facts
//! it reports the rank it believes it deserves; zero declines.
typedef void (*gl_renderer_probe)(const BGLRendererFacts* facts,
	int32* _rank, char* _description, int32 descriptionSize);


#endif	// OPENGL_RENDERER_PROBE_H
