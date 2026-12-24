/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * NVIDIA Tegra/Jetson EGL renderer for BGLView.
 */

#include "TegraEGLRenderer.h"

#include <fcntl.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

#include <Bitmap.h>
#include <GLView.h>
#include <OS.h>
#include <Rect.h>

#include <RendererProbe.h>


#ifndef EGL_PLATFORM_DEVICE_EXT
#define EGL_PLATFORM_DEVICE_EXT 0x313F
#endif
#ifndef EGL_NO_SYNC_KHR
#define EGL_NO_SYNC_KHR ((EGLSyncKHR)0)
#endif
#ifndef EGL_NO_IMAGE_KHR
#define EGL_NO_IMAGE_KHR ((EGLImageKHR)0)
#endif
#ifndef EGL_SYNC_FLUSH_COMMANDS_BIT_KHR
#define EGL_SYNC_FLUSH_COMMANDS_BIT_KHR 0x0001
#endif


static bool
_machine_is_tegra()
{
	int fd = open("/proc/device-tree/compatible", O_RDONLY);
	if (fd < 0)
		return false;

	char compatible[512];
	ssize_t length = read(fd, compatible, sizeof(compatible) - 1);
	close(fd);
	if (length <= 0)
		return false;

	compatible[length] = '\0';
	return strstr(compatible, "tegra") != NULL;
}


TegraEGLRenderer::TegraEGLRenderer(BGLView* view, ulong options,
	BGLDispatcher* dispatcher)
	:
	BGLRenderer(view, options, dispatcher),
	fDisplay(EGL_NO_DISPLAY),
	fContext(EGL_NO_CONTEXT),
	fConfig(NULL),
	fDevicePlatform(false),
	fFenceSupported(false),
	fCreateSync(NULL),
	fDestroySync(NULL),
	fClientWaitSync(NULL),
	fImageTarget(NULL),
	fFbo(0),
	fColorRb(0),
	fDepthRb(0),
	fRingIndex(0),
	fPresentSlot(-1),
	fZeroCopy(false),
	fWidth(1),
	fHeight(1),
	fInitialized(false),
	fFboReady(false),
	fReadbackBitmap(NULL)
{
	for (int32 i = 0; i < kRingSize; i++) {
		fRing[i] = NULL;
		fRingFbo[i] = 0;
		fRingTex[i] = 0;
		fRingSync[i] = EGL_NO_SYNC_KHR;
		fRingBitmap[i] = NULL;
		fRingArea[i] = -1;
	}
	memset(fVendor, 0, sizeof(fVendor));
	memset(fGlRenderer, 0, sizeof(fGlRenderer));
	strcpy(fDisplayPath, "default");

	pthread_mutex_init(&fBitmapLock, NULL);

	pthread_mutexattr_t attr;
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&fContextLock, &attr);
	pthread_mutexattr_destroy(&attr);

	if (view != NULL) {
		BRect bounds = view->Bounds();
		fWidth  = (int32)(bounds.Width()  + 1.0f);
		fHeight = (int32)(bounds.Height() + 1.0f);
		if (fWidth  < 1)
			fWidth  = 1;
		if (fHeight < 1)
			fHeight = 1;
	}

	if (_InitEgl() != B_OK)
		fprintf(stderr, "TegraEGLRenderer: initialization failed\n");
}


TegraEGLRenderer::~TegraEGLRenderer()
{
	_Cleanup();
	pthread_mutex_destroy(&fBitmapLock);
	pthread_mutex_destroy(&fContextLock);
}


status_t
TegraEGLRenderer::_InitEgl()
{
	if (!_machine_is_tegra()) {
		fprintf(stderr, "TegraEGLRenderer: not Tegra hardware\n");
		return B_ERROR;
	}

	// The allocator powers the zero-copy ring; without it the
	// readback path still runs, so a missing library is not fatal.
	fSurfaceApi.Load();

	_InitDisplay();
	if (fDisplay == EGL_NO_DISPLAY) {
		fprintf(stderr, "TegraEGLRenderer: no EGL display\n");
		return B_ERROR;
	}

	EGLint major = 0;
	EGLint minor = 0;
	if (!eglInitialize(fDisplay, &major, &minor)) {
		fprintf(stderr, "TegraEGLRenderer: eglInitialize failed\n");
		_Cleanup();
		return B_ERROR;
	}

	const char* vendor = eglQueryString(fDisplay, EGL_VENDOR);
	if (vendor != NULL)
		strncpy(fVendor, vendor, sizeof(fVendor) - 1);

	eglBindAPI(EGL_OPENGL_API);

	const EGLint configAttribs[] = {
		EGL_SURFACE_TYPE,    EGL_DONT_CARE,
		EGL_RED_SIZE,        8,
		EGL_GREEN_SIZE,      8,
		EGL_BLUE_SIZE,       8,
		EGL_ALPHA_SIZE,      8,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
		EGL_NONE
	};
	EGLint numConfigs = 0;
	if (!eglChooseConfig(fDisplay, configAttribs, &fConfig, 1, &numConfigs)
			|| numConfigs == 0) {
		fprintf(stderr, "TegraEGLRenderer: no EGL config\n");
		_Cleanup();
		return B_ERROR;
	}

	if (_CreateContext() != B_OK) {
		_Cleanup();
		return B_ERROR;
	}

	// Surfaceless makeCurrent is the proven NVIDIA path; rendering
	// happens into FBOs we bind ourselves.
	if (!eglMakeCurrent(fDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE,
			fContext)) {
		fprintf(stderr, "TegraEGLRenderer: surfaceless makeCurrent "
			"failed: 0x%x\n", eglGetError());
		_Cleanup();
		return B_ERROR;
	}

	const char* glVendor = (const char*)glGetString(GL_VENDOR);
	const char* glRenderer = (const char*)glGetString(GL_RENDERER);
	if (glVendor != NULL && fVendor[0] == '\0')
		strncpy(fVendor, glVendor, sizeof(fVendor) - 1);
	if (glRenderer != NULL)
		strncpy(fGlRenderer, glRenderer, sizeof(fGlRenderer) - 1);

	fImageTarget = (gl_image_target_t)(void*)eglGetProcAddress(
		"glEGLImageTargetTexture2DOES");

	fCreateSync = (PFNEGLCREATESYNCKHRPROC)(void*)eglGetProcAddress(
		"eglCreateSyncKHR");
	fDestroySync = (PFNEGLDESTROYSYNCKHRPROC)(void*)eglGetProcAddress(
		"eglDestroySyncKHR");
	fClientWaitSync = (PFNEGLCLIENTWAITSYNCKHRPROC)(void*)eglGetProcAddress(
		"eglClientWaitSyncKHR");
	const char* displayExtensions = eglQueryString(fDisplay, EGL_EXTENSIONS);
	if (fCreateSync != NULL && fDestroySync != NULL
			&& fClientWaitSync != NULL && displayExtensions != NULL
			&& strstr(displayExtensions, "EGL_ANDROID_native_fence_sync")
				!= NULL) {
		fFenceSupported = true;
	}

	if (fSurfaceApi.IsLoaded() && _InitRing() == B_OK)
		fZeroCopy = true;
	else
		_InitReadbackFbo();

	if (!fZeroCopy && !fFboReady) {
		_Cleanup();
		return B_ERROR;
	}

	eglMakeCurrent(fDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

	fInitialized = true;
	_LogPath();
	printf("TegraEGLRenderer: ready %dx%d (%s)\n", fWidth, fHeight,
		fZeroCopy ? "nvbuf ring" : "readback");
	return B_OK;
}


void
TegraEGLRenderer::_InitDisplay()
{
	// Strongest display first: EGL_EXT_device_base, picking the
	// device whose vendor is NVIDIA. Anything less falls back to the
	// default display.
	PFNEGLQUERYDEVICESEXTPROC queryDevices =
		(PFNEGLQUERYDEVICESEXTPROC)(void*)eglGetProcAddress(
			"eglQueryDevicesEXT");
	PFNEGLGETPLATFORMDISPLAYEXTPROC getPlatformDisplay =
		(PFNEGLGETPLATFORMDISPLAYEXTPROC)(void*)eglGetProcAddress(
			"eglGetPlatformDisplayEXT");

	if (queryDevices != NULL && getPlatformDisplay != NULL) {
		EGLDeviceEXT devices[8];
		EGLint count = 0;
		if (queryDevices(8, devices, &count) && count > 0) {
			for (EGLint i = 0; i < count; i++) {
				EGLDisplay display = getPlatformDisplay(
					EGL_PLATFORM_DEVICE_EXT, devices[i], NULL);
				if (display == EGL_NO_DISPLAY)
					continue;

				EGLint major = 0;
				EGLint minor = 0;
				if (!eglInitialize(display, &major, &minor))
					continue;

				const char* vendor = eglQueryString(display,
					EGL_VENDOR);
				eglTerminate(display);
				if (vendor != NULL
						&& strstr(vendor, "NVIDIA") != NULL) {
					fDisplay = getPlatformDisplay(
						EGL_PLATFORM_DEVICE_EXT,
						devices[i], NULL);
					fDevicePlatform = true;
					strcpy(fDisplayPath, "device");
					return;
				}
			}
		}
	}

	fDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	strcpy(fDisplayPath, "default");
}


status_t
TegraEGLRenderer::_CreateContext()
{
	static const struct { int maj, min; } kVersions[] = {
		{4, 6}, {4, 5}, {4, 0}, {3, 3}, {3, 1}, {2, 0}, {0, 0}
	};
	for (int i = 0; kVersions[i].maj > 0; i++) {
		if (_TryCreateContext(kVersions[i].maj, kVersions[i].min))
			return B_OK;
	}

	fContext = eglCreateContext(fDisplay, fConfig, EGL_NO_CONTEXT, NULL);
	if (fContext == EGL_NO_CONTEXT) {
		fprintf(stderr, "TegraEGLRenderer: cannot create GL context\n");
		return B_ERROR;
	}
	return B_OK;
}


bool
TegraEGLRenderer::_TryCreateContext(int major, int minor)
{
	const EGLint attribs[] = {
		EGL_CONTEXT_MAJOR_VERSION, major,
		EGL_CONTEXT_MINOR_VERSION, minor,
		EGL_CONTEXT_OPENGL_PROFILE_MASK,
			EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT,
		EGL_NONE
	};
	fContext = eglCreateContext(fDisplay, fConfig, EGL_NO_CONTEXT, attribs);
	if (fContext != EGL_NO_CONTEXT)
		return true;
	return false;
}


status_t
TegraEGLRenderer::_InitRing()
{
	if (fImageTarget == NULL)
		return B_NOT_SUPPORTED;

	for (int32 i = 0; i < kRingSize; i++) {
		if (!_InitRingSlot(i)) {
			_DestroyGlObjects();
			return B_ERROR;
		}
	}

	glBindFramebuffer(GL_FRAMEBUFFER, fRingFbo[fRingIndex]);
	glViewport(0, 0, fWidth, fHeight);
	return B_OK;
}


bool
TegraEGLRenderer::_InitRingSlot(int32 slot)
{
	NvBufSurfaceCreateParams params;
	memset(&params, 0, sizeof(params));
	params.gpuId = 0;
	params.width = (uint32_t)fWidth;
	params.height = (uint32_t)fHeight;
	params.colorFormat = VOS_NVBUF_COLOR_FORMAT_BGRA;
	params.layout = VOS_NVBUF_LAYOUT_PITCH;
	params.memType = VOS_NVBUF_MEM_SURFACE_ARRAY;

	NvBufSurface* surface = NULL;
	if (fSurfaceApi.Create(&surface, 1, &params) != 0 || surface == NULL)
		return false;
	fRing[slot] = surface;

	// Some driver builds refuse dma-buf EGLImages as FBO targets
	// (observed on Orin); the status check below is what
	// turns that refusal into the readback path.
	if (fSurfaceApi.MapEglImage(surface, 0) != 0)
		return false;

	EGLImageKHR image = (EGLImageKHR)surface->surfaceList[0]
		.mappedAddr.eglImage;
	if (image == EGL_NO_IMAGE_KHR)
		return false;

	glGenTextures(1, &fRingTex[slot]);
	glBindTexture(GL_TEXTURE_2D, fRingTex[slot]);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	fImageTarget(GL_TEXTURE_2D, (void*)image);

	glGenFramebuffers(1, &fRingFbo[slot]);
	glBindFramebuffer(GL_FRAMEBUFFER, fRingFbo[slot]);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
		GL_TEXTURE_2D, fRingTex[slot], 0);

	GLuint depthRb = 0;
	glGenRenderbuffers(1, &depthRb);
	glBindRenderbuffer(GL_RENDERBUFFER, depthRb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, fWidth,
		fHeight);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
		GL_RENDERBUFFER, depthRb);
	glBindRenderbuffer(GL_RENDERBUFFER, 0);

	GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	if (status != GL_FRAMEBUFFER_COMPLETE) {
		fprintf(stderr, "TegraEGLRenderer: ring FBO refused 0x%x, "
			"falling back to readback\n", status);
		return false;
	}
	return true;
}


void
TegraEGLRenderer::_InitReadbackFbo()
{
	glGenFramebuffers(1, &fFbo);
	glGenRenderbuffers(1, &fColorRb);
	glGenRenderbuffers(1, &fDepthRb);

	glBindRenderbuffer(GL_RENDERBUFFER, fColorRb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, fWidth, fHeight);

	glBindRenderbuffer(GL_RENDERBUFFER, fDepthRb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, fWidth,
		fHeight);

	glBindFramebuffer(GL_FRAMEBUFFER, fFbo);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
		GL_RENDERBUFFER, fColorRb);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
		GL_RENDERBUFFER, fDepthRb);

	GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	if (status != GL_FRAMEBUFFER_COMPLETE) {
		fprintf(stderr, "TegraEGLRenderer: FBO incomplete 0x%x\n",
			status);
		_DestroyGlObjects();
		return;
	}

	glViewport(0, 0, fWidth, fHeight);
	fFboReady = true;
}


void
TegraEGLRenderer::_DestroyGlObjects()
{
	if (fDisplay != EGL_NO_DISPLAY && fContext != EGL_NO_CONTEXT)
		eglMakeCurrent(fDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, fContext);

	for (int32 i = 0; i < kRingSize; i++) {
		if (fRingSync[i] != EGL_NO_SYNC_KHR && fDestroySync != NULL) {
			fDestroySync(fDisplay, fRingSync[i]);
			fRingSync[i] = EGL_NO_SYNC_KHR;
		}
		if (fRingFbo[i] != 0) {
			glDeleteFramebuffers(1, &fRingFbo[i]);
			fRingFbo[i] = 0;
		}
		if (fRingTex[i] != 0) {
			glDeleteTextures(1, &fRingTex[i]);
			fRingTex[i] = 0;
		}
		if (fRing[i] != NULL) {
			if (fRing[i]->surfaceList[0].mappedAddr.eglImage
					!= NULL) {
				fSurfaceApi.UnMapEglImage(fRing[i], 0);
			}
			fSurfaceApi.Destroy(fRing[i]);
			fRing[i] = NULL;
		}
	}
	if (fFbo != 0)      { glDeleteFramebuffers(1, &fFbo);      fFbo = 0; }
	if (fColorRb != 0)  { glDeleteRenderbuffers(1, &fColorRb); fColorRb = 0; }
	if (fDepthRb != 0)  { glDeleteRenderbuffers(1, &fDepthRb); fDepthRb = 0; }
	fFboReady = false;
	fZeroCopy = false;
	fPresentSlot = -1;

	pthread_mutex_lock(&fBitmapLock);
	delete fReadbackBitmap;
	fReadbackBitmap = NULL;
	for (int32 i = 0; i < kRingSize; i++) {
		delete fRingBitmap[i];
		fRingBitmap[i] = NULL;
		if (fRingArea[i] >= 0) {
			delete_area(fRingArea[i]);
			fRingArea[i] = -1;
		}
	}
	pthread_mutex_unlock(&fBitmapLock);
}


void
TegraEGLRenderer::_Cleanup()
{
	if (fDisplay != EGL_NO_DISPLAY) {
		_DestroyGlObjects();
		eglMakeCurrent(fDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE,
			EGL_NO_CONTEXT);
		if (fContext != EGL_NO_CONTEXT) {
			eglDestroyContext(fDisplay, fContext);
			fContext = EGL_NO_CONTEXT;
		}
		eglTerminate(fDisplay);
		fDisplay = EGL_NO_DISPLAY;
	}
}


void
TegraEGLRenderer::_RecreateTargets(int32 width, int32 height)
{
	eglMakeCurrent(fDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, fContext);
	_DestroyGlObjects();

	fWidth  = width;
	fHeight = height;
	fRingIndex = 0;

	if (fSurfaceApi.IsLoaded() && _InitRing() == B_OK)
		fZeroCopy = true;
	else
		_InitReadbackFbo();

	eglMakeCurrent(fDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}


void
TegraEGLRenderer::_LogPath()
{
	// One line with everything an operator needs: who makes the EGL
	// stack, which GL implementation answered, how the display was
	// obtained and which frame handoff is active.
	syslog(LOG_INFO, "tegra_egl: vendor \"%s\" renderer \"%s\" display %s "
		"path %s", fVendor, fGlRenderer, fDisplayPath,
		fZeroCopy ? "nvbuf-dma-buf ring" : "glReadPixels fallback");
}


void
TegraEGLRenderer::LockGL()
{
	pthread_mutex_lock(&fContextLock);
	if (fInitialized) {
		eglMakeCurrent(fDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, fContext);
		if (fZeroCopy && fRingFbo[fRingIndex] != 0) {
			glBindFramebuffer(GL_FRAMEBUFFER, fRingFbo[fRingIndex]);
			glViewport(0, 0, fWidth, fHeight);
		} else if (fFboReady)
			glBindFramebuffer(GL_FRAMEBUFFER, fFbo);
	}
}


void
TegraEGLRenderer::UnlockGL()
{
	if (fInitialized)
		eglMakeCurrent(fDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE,
			EGL_NO_CONTEXT);
	pthread_mutex_unlock(&fContextLock);
}


void
TegraEGLRenderer::SwapBuffers(bool vSync)
{
	if (!fInitialized)
		return;

	// The app's draw is queued behind us; finish it so the slot we
	// hand over holds the final pixels.
	glFinish();

	if (fZeroCopy) {
		_PresentRing(vSync);
		return;
	}

	_PresentReadback();
}


bool
TegraEGLRenderer::_PresentRing(bool vSync)
{
	if (fRing[fRingIndex] == NULL)
		return false;

	int32 slot = fRingIndex;

	// Pace against the previous occupant of this slot when the driver
	// gave us fences; without them the three deep ring absorbs it.
	if (fFenceSupported && fRingSync[slot] != EGL_NO_SYNC_KHR) {
		EGLTimeKHR timeout = vSync ? 10000000ull : 0ull;
		fClientWaitSync(fDisplay, fRingSync[slot],
			EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, timeout);
		fDestroySync(fDisplay, fRingSync[slot]);
		fRingSync[slot] = EGL_NO_SYNC_KHR;
	}

	NvBufSurface* surface = fRing[slot];
	if (surface == NULL)
		return false;

	// CPU and VIC consumers read the pages: pull them out of the GPU
	// cache before the descriptor changes hands.
	fSurfaceApi.SyncForCpu(surface, 0, 0);

	int ownedFd = dup((int)surface->surfaceList[0].bufferDesc);
	if (ownedFd < 0)
		return false;

	uint32 pitch = surface->surfaceList[0].pitch;
	size_t size = (size_t)pitch * (size_t)fHeight;

	pthread_mutex_lock(&fBitmapLock);

	if (fRingArea[slot] >= 0) {
		delete_area(fRingArea[slot]);
		fRingArea[slot] = -1;
	}
	if (fRingBitmap[slot] != NULL) {
		delete fRingBitmap[slot];
		fRingBitmap[slot] = NULL;
	}

	char name[B_OS_NAME_LENGTH];
	snprintf(name, sizeof(name), "tegra egl front %d", (int)getpid());
	fRingArea[slot] = create_area_from_fd(name, NULL, B_ANY_ADDRESS, size, 0,
		B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA, ownedFd);
	close(ownedFd);
	if (fRingArea[slot] < 0) {
		pthread_mutex_unlock(&fBitmapLock);
		return false;
	}

	fRingBitmap[slot] = new(std::nothrow) BBitmap(fRingArea[slot], 0,
		BRect(0.0f, 0.0f, (float)(fWidth - 1), (float)(fHeight - 1)), 0,
		B_RGBA32, (int32)pitch);
	if (fRingBitmap[slot] == NULL || !fRingBitmap[slot]->IsValid()) {
		delete fRingBitmap[slot];
		fRingBitmap[slot] = NULL;
		delete_area(fRingArea[slot]);
		fRingArea[slot] = -1;
		pthread_mutex_unlock(&fBitmapLock);
		return false;
	}

	fPresentSlot = slot;
	pthread_mutex_unlock(&fBitmapLock);

	// Recycle marker for this slot: the wait at its next reuse is the
	// point a ring wrap would otherwise race the server's blit.
	if (fFenceSupported) {
		fRingSync[slot] = fCreateSync(fDisplay,
			EGL_SYNC_NATIVE_FENCE_ANDROID, NULL);
	}

	fRingIndex = (fRingIndex + 1) % kRingSize;
	if (fRingFbo[fRingIndex] != 0) {
		glBindFramebuffer(GL_FRAMEBUFFER, fRingFbo[fRingIndex]);
		glViewport(0, 0, fWidth, fHeight);
	}

	BGLView* view = GLView();
	if (view != NULL && view->LockLooperWithTimeout(0) == B_OK) {
		view->Invalidate();
		view->UnlockLooper();
	}
	return true;
}


void
TegraEGLRenderer::_PresentReadback()
{
	if (!fFboReady)
		return;

	pthread_mutex_lock(&fBitmapLock);

	if (fReadbackBitmap == NULL
			|| (int32)(fReadbackBitmap->Bounds().Width() + 1.0f)
				!= fWidth
			|| (int32)(fReadbackBitmap->Bounds().Height() + 1.0f)
				!= fHeight) {
		delete fReadbackBitmap;
		fReadbackBitmap = new(std::nothrow) BBitmap(
			BRect(0.0f, 0.0f, (float)(fWidth - 1), (float)(fHeight - 1)),
			B_RGBA32);
	}

	if (fReadbackBitmap != NULL && fReadbackBitmap->IsValid()) {
		glPixelStorei(GL_PACK_ALIGNMENT, 4);
		glPixelStorei(GL_PACK_ROW_LENGTH,
			(GLint)(fReadbackBitmap->BytesPerRow() / 4));
		glReadPixels(0, 0, fWidth, fHeight, GL_BGRA, GL_UNSIGNED_BYTE,
			fReadbackBitmap->Bits());
		glPixelStorei(GL_PACK_ROW_LENGTH, 0);

		// glReadPixels returns bottom-up; flip in place.
		uint8_t* bits = (uint8_t*)fReadbackBitmap->Bits();
		uint32 bpr = (uint32)fReadbackBitmap->BytesPerRow();
		for (int32 y = 0; y < fHeight / 2; y++) {
			uint8_t* a = bits + y * bpr;
			uint8_t* b = bits + (fHeight - 1 - y) * bpr;
			for (uint32 x = 0; x < bpr; x++) {
				uint8_t t = a[x]; a[x] = b[x]; b[x] = t;
			}
		}
	}

	pthread_mutex_unlock(&fBitmapLock);

	BGLView* view = GLView();
	if (view != NULL && view->LockLooperWithTimeout(0) == B_OK) {
		view->Invalidate();
		view->UnlockLooper();
	}
}


void*
TegraEGLRenderer::GetGLProcAddress(const char* name)
{
	return (void*)eglGetProcAddress(name);
}


status_t
TegraEGLRenderer::CopyPixelsOut(BPoint source, BBitmap* dest)
{
	if (!fInitialized || dest == NULL)
		return B_ERROR;

	LockGL();

	BRect bounds = dest->Bounds();
	int32 w = (int32)(bounds.Width()  + 1);
	int32 h = (int32)(bounds.Height() + 1);
	glReadPixels((GLint)source.x, (GLint)source.y, (GLsizei)w, (GLsizei)h,
		GL_BGRA, GL_UNSIGNED_BYTE, dest->Bits());

	UnlockGL();
	return B_OK;
}


status_t
TegraEGLRenderer::CopyPixelsIn(BBitmap* source, BPoint dest)
{
	if (!fInitialized || source == NULL)
		return B_ERROR;

	LockGL();

	BRect bounds = source->Bounds();
	int32 w = (int32)(bounds.Width()  + 1);
	int32 h = (int32)(bounds.Height() + 1);

	GLuint tex;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
		GL_BGRA, GL_UNSIGNED_BYTE, source->Bits());
	glDeleteTextures(1, &tex);

	UnlockGL();
	return B_OK;
}


void
TegraEGLRenderer::Draw(BRect /*updateRect*/)
{
	BGLView* view = GLView();
	if (view == NULL)
		return;

	pthread_mutex_lock(&fBitmapLock);
	BBitmap* bitmap = NULL;
	if (fZeroCopy && fPresentSlot >= 0)
		bitmap = fRingBitmap[fPresentSlot];
	else if (!fZeroCopy)
		bitmap = fReadbackBitmap;

	if (bitmap != NULL && bitmap->IsValid())
		view->DrawBitmap(bitmap, BPoint(0.0f, 0.0f));
	pthread_mutex_unlock(&fBitmapLock);
}


void
TegraEGLRenderer::AttachedToWindow()
{
}


void
TegraEGLRenderer::DetachedFromWindow()
{
}


void
TegraEGLRenderer::FrameResized(float width, float height)
{
	if (!fInitialized)
		return;

	int32 newW = (int32)(width  + 1.0f);
	int32 newH = (int32)(height + 1.0f);
	if (newW < 1)
		newW = 1;
	if (newH < 1)
		newH = 1;
	if (newW == fWidth && newH == fHeight)
		return;

	pthread_mutex_lock(&fContextLock);
	_RecreateTargets(newW, newH);
	pthread_mutex_unlock(&fContextLock);
}


// ---------------------------------------------------------------------------
// Probe and add-on factory
// ---------------------------------------------------------------------------

// Probe: the vendor plugin claims Tegra hardware on the NvBufSurface
// era L4T stack and declines everywhere else, so Mesa keeps the rest.
extern "C" void
query_gl_renderer(const BGLRendererFacts* facts, int32* rank,
	char* description, int32 descriptionSize)
{
	*rank = gl_renderer_rank_tegra(*facts);
	snprintf(description, descriptionSize,
		"NVIDIA Tegra EGL, NvBufSurface ring, DRM driver \"%s\"",
		facts->drmDriver);
}


extern "C" BGLRenderer*
instantiate_gl_renderer(BGLView* view, ulong options, BGLDispatcher* dispatcher)
{
	TegraEGLRenderer* renderer = new TegraEGLRenderer(view, options,
		dispatcher);
	if (!renderer->IsInitialized()) {
		delete renderer;
		return NULL;
	}
	return renderer;
}
