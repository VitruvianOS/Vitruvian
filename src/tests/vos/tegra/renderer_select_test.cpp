/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
//
// Host test for the renderer rank decisions, driven entirely by fake
// hardware states: no EGL, no devices, nothing but the pure scoring
// functions from RendererProbe.h.

#include <RendererProbe.h>

#include <stdio.h>
#include <string.h>

static int gFailures = 0;


static void
_Check(const char* name, int32 got, int32 expected)
{
	if (got == expected)
		printf("ok   %s -> %ld\n", name, (long)got);
	else {
		printf("FAIL %s -> %ld, expected %ld\n", name, (long)got,
			(long)expected);
		gFailures++;
	}
}


static BGLRendererFacts
_MakeFacts(bool tegra, const char* drmDriver, const char* eglVendor,
	bool l4tEgl, bool l4tBufSurface)
{
	BGLRendererFacts facts;
	memset(&facts, 0, sizeof(facts));
	facts.tegraCompatible = tegra;
	facts.drmDevice = drmDriver != NULL && drmDriver[0] != '\0';
	if (drmDriver != NULL)
		strncpy(facts.drmDriver, drmDriver, sizeof(facts.drmDriver) - 1);
	if (eglVendor != NULL)
		strncpy(facts.eglVendor, eglVendor, sizeof(facts.eglVendor) - 1);
	facts.l4tEgl = l4tEgl;
	facts.l4tBufSurface = l4tBufSurface;
	facts.eglStreamEra = l4tEgl && !l4tBufSurface;
	return facts;
}


int
main()
{
	// Orin on JetPack 5+: vendor plugin must win over both Mesa tiers.
	{
		BGLRendererFacts f = _MakeFacts(true, "nvidia",
			"NVIDIA Corporation", true, true);
		_Check("orin/jp5 tegra", gl_renderer_rank_tegra(f), 200);
		_Check("orin/jp5 mesa_egl", gl_renderer_rank_mesa_egl(f), 100);
		_Check("orin/jp5 surfaceless", gl_renderer_rank_mesa_surfaceless(f),
			50);
		if (gl_renderer_rank_tegra(f) <= gl_renderer_rank_mesa_egl(f)) {
			printf("FAIL orin/jp5: vendor rank must beat mesa\n");
			gFailures++;
		}
	}

	// Xavier on JetPack 5: same generation, same outcome.
	{
		BGLRendererFacts f = _MakeFacts(true, "nvidia",
			"NVIDIA Corporation", true, true);
		_Check("xavier/jp5 tegra", gl_renderer_rank_tegra(f), 200);
	}

	// Nano or TX2 on JetPack 4 (EGLStream era): the vendor plugin
	// must decline so the old L4T stack keeps the readback renderer.
	{
		BGLRendererFacts f = _MakeFacts(true, "nvidia", "NVIDIA Corporation",
			true, false);
		_Check("nano/jp4 tegra", gl_renderer_rank_tegra(f), 0);
		// With a DRM node present mesa_egl probes in, but its GBM
		// init fails on JP4 and the roster falls to surfaceless;
		// without any node surfaceless wins outright.
		_Check("nano/jp4 mesa_egl", gl_renderer_rank_mesa_egl(f), 100);
		_Check("nano/jp4 surfaceless", gl_renderer_rank_mesa_surfaceless(f),
			50);
	}

	// Tegra board on JetPack 4 with no DRM node bound: the readback
	// tier is the only claimant.
	{
		BGLRendererFacts f = _MakeFacts(true, NULL, "NVIDIA Corporation",
			true, false);
		_Check("nano/jp4 nodrm tegra", gl_renderer_rank_tegra(f), 0);
		_Check("nano/jp4 nodrm mesa_egl", gl_renderer_rank_mesa_egl(f), 0);
		_Check("nano/jp4 nodrm surfaceless",
			gl_renderer_rank_mesa_surfaceless(f), 50);
	}

	// Tegra with a mainline kernel and Mesa EGL: the Mesa plugins
	// own that combination, the vendor plugin stands down.
	{
		BGLRendererFacts f = _MakeFacts(true, "vgem", "Mesa", false, false);
		_Check("tegra+mesa tegra", gl_renderer_rank_tegra(f), 0);
		_Check("tegra+mesa mesa_egl", gl_renderer_rank_mesa_egl(f), 100);
	}

	// AMD or Intel desktop: untouched by the Tegra plugin.
	{
		BGLRendererFacts f = _MakeFacts(false, "amdgpu", "Mesa Project",
			false, false);
		_Check("desktop amd tegra", gl_renderer_rank_tegra(f), 0);
		_Check("desktop amd mesa_egl", gl_renderer_rank_mesa_egl(f), 100);
		_Check("desktop amd surfaceless",
			gl_renderer_rank_mesa_surfaceless(f), 50);
	}

	// No DRM device at all: software floor, loudly ranked lowest.
	{
		BGLRendererFacts f = _MakeFacts(false, NULL, "Mesa Project", false,
			false);
		_Check("no drm mesa_egl", gl_renderer_rank_mesa_egl(f), 0);
		_Check("no drm surfaceless", gl_renderer_rank_mesa_surfaceless(f),
			50);
	}

	if (gFailures == 0)
		printf("PASS: 0 failure(s)\n");
	else
		printf("FAIL: %d failure(s)\n", gFailures);
	return gFailures == 0 ? 0 : 1;
}
