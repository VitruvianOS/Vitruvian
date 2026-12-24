/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef TEGRA_EGL_RENDERER_H
#define TEGRA_EGL_RENDERER_H

#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES 1
#endif

#include <GLRenderer.h>

#include <pthread.h>
#include <BFutexLocker.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>

#include <accel/NvBufCompat.h>

class BBitmap;


/*!	\class TegraEGLRenderer TegraEGLRenderer.h
	\brief NVIDIA Tegra/Jetson GL renderer for BGLView.

	Presents through the L4T stack at its best: an EGL device platform
	display when the driver offers one, frames handed to app_server as
	dma-buf backed bitmaps over NvBufSurface memory (no glReadPixels),
	and EGL native fence sync for pacing where it exists. Every
	optimisation is capability checked and the FBO plus glReadPixels
	path keeps the display alive when a step is refused.
*/
class TegraEGLRenderer : public BGLRenderer {
public:
								TegraEGLRenderer(BGLView* view,
									ulong options, BGLDispatcher* dispatcher);
	virtual						~TegraEGLRenderer();

	bool						IsInitialized() const { return fInitialized; }

	virtual void				LockGL();
	virtual void				UnlockGL();
	virtual void				SwapBuffers(bool vSync = false);
	virtual void*				GetGLProcAddress(const char* name);
	virtual status_t			CopyPixelsOut(BPoint source, BBitmap* dest);
	virtual status_t			CopyPixelsIn(BBitmap* source, BPoint dest);
	virtual void				Draw(BRect updateRect);
	virtual void				AttachedToWindow();
	virtual void				DetachedFromWindow();
	virtual void				FrameResized(float width, float height);

private:
	static const int32			kRingSize = 3;

	status_t					_InitEgl();
	status_t					_CreateContext();
	bool						_TryCreateContext(int major, int minor);
	void						_InitDisplay();
	status_t					_InitRing();
	bool						_InitRingSlot(int32 slot);
	void						_InitReadbackFbo();
	void						_DestroyGlObjects();
	void						_Cleanup();
	void						_RecreateTargets(int32 width, int32 height);
	bool						_PresentRing(bool vSync);
	void						_PresentReadback();
	void						_LogPath();

private:
	NvBufSurfaceApi				fSurfaceApi;

	EGLDisplay					fDisplay;
	EGLContext					fContext;
	EGLConfig					fConfig;
	bool						fDevicePlatform;

	bool						fFenceSupported;
	PFNEGLCREATESYNCKHRPROC		fCreateSync;
	PFNEGLDESTROYSYNCKHRPROC	fDestroySync;
	PFNEGLCLIENTWAITSYNCKHRPROC	fClientWaitSync;
	typedef void (*gl_image_target_t)(GLenum target, void* image);
	gl_image_target_t			fImageTarget;

	GLuint						fFbo;
	GLuint						fColorRb;
	GLuint						fDepthRb;

	NvBufSurface*				fRing[kRingSize];
	GLuint						fRingFbo[kRingSize];
	GLuint						fRingTex[kRingSize];
	EGLSyncKHR					fRingSync[kRingSize];
	int32						fRingIndex;
	int32						fPresentSlot;
	bool						fZeroCopy;

	int32						fWidth;
	int32						fHeight;
	bool						fInitialized;
	bool						fFboReady;

	BBitmap*					fReadbackBitmap;
	BBitmap*					fRingBitmap[kRingSize];
	area_id						fRingArea[kRingSize];

	char						fVendor[128];
	char						fGlRenderer[128];
	char						fDisplayPath[32];

	BFutexLocker				fBitmapLock;
	pthread_mutex_t				fContextLock;
};


extern "C" BGLRenderer* instantiate_gl_renderer(BGLView* view, ulong options,
	BGLDispatcher* dispatcher);

#endif // TEGRA_EGL_RENDERER_H
