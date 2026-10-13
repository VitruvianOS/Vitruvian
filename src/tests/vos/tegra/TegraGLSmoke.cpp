/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
//
// GL smoke for a real Jetson: clear plus triangle, read the frame
// back, and print which renderer won. The syslog line from the
// renderer add-on ("tegra_egl: vendor ... path ...") is the second
// half of the proof; this program prints the GL side.

#include <Application.h>
#include <Bitmap.h>
#include <GLView.h>
#include <Rect.h>
#include <Window.h>

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <GL/gl.h>


static status_t gResult = B_ERROR;


class SmokeView : public BGLView {
public:
								SmokeView(BRect frame)
									:
									BGLView(frame, "smoke", B_FOLLOW_ALL,
										B_WILL_DRAW, 0)
								{
			}

	virtual	void				Draw(BRect /*updateRect*/) {}
};


static void*
_SmokeThread(void* arg)
{
	SmokeView* view = (SmokeView*)arg;

	// Give the window a moment to map so the renderer has a size.
	sleep(1);

	view->LockGL();

	const char* vendor = (const char*)glGetString(GL_VENDOR);
	const char* renderer = (const char*)glGetString(GL_RENDERER);
	const char* version = (const char*)glGetString(GL_VERSION);
	printf("TegraGLSmoke: vendor \"%s\" renderer \"%s\" version \"%s\"\n",
		vendor != NULL ? vendor : "?",
		renderer != NULL ? renderer : "?",
		version != NULL ? version : "?");

	BRect bounds = view->Bounds();
	int32 width = (int32)(bounds.Width() + 1.0f);
	int32 height = (int32)(bounds.Height() + 1.0f);

	glViewport(0, 0, width, height);
	glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	glColor3f(1.0f, 0.0f, 0.0f);
	glBegin(GL_TRIANGLES);
	glVertex2f(0.0f, -0.6f);
	glVertex2f(0.6f, 0.6f);
	glVertex2f(-0.6f, 0.6f);
	glEnd();
	glFinish();

	BBitmap bitmap(BRect(0.0f, 0.0f, (float)(width - 1),
		(float)(height - 1)), B_RGBA32);
	if (!bitmap.IsValid()) {
		printf("TegraGLSmoke: FAIL cannot allocate readback bitmap\n");
		view->UnlockGL();
		return NULL;
	}

	view->CopyPixelsOut(BPoint(0.0f, 0.0f), &bitmap);

	// The frame must contain the blue clear colour and the red
	// triangle; anything else means the path silently broke.
	const uint8* bits = (const uint8*)bitmap.Bits();
	int32 bpr = bitmap.BytesPerRow();
	int32 blue = 0;
	int32 red = 0;
	for (int32 y = 0; y < height; y += 4) {
		const uint8* row = bits + y * bpr;
		for (int32 x = 0; x < width; x += 4) {
			const uint8* p = row + x * 4;
			if (p[0] > 200 && p[1] < 40 && p[2] < 40)
				red++;
			if (p[2] > 200 && p[0] < 40 && p[1] < 40)
				blue++;
		}
	}

	view->SwapBuffers(false);
	view->UnlockGL();

	if (red > 0 && blue > 0) {
		printf("TegraGLSmoke: readback has clear (%d) and triangle (%d)\n",
			blue, red);
		printf("TegraGLSmoke: PASS\n");
		gResult = B_OK;
	} else {
		printf("TegraGLSmoke: FAIL readback clear=%d triangle=%d\n",
			blue, red);
	}
	return NULL;
}


class SmokeApp : public BApplication {
public:
								SmokeApp()
									:
									BApplication(
										"application/x-vnd.vos-tegra-gl-smoke")
								{
			}

	virtual	void				ReadyToRun()
								{
				BRect frame(50.0f, 50.0f, 50.0f + 319.0f,
					50.0f + 239.0f);
				fWindow = new BWindow(frame, "Tegra GL smoke",
					B_TITLED_WINDOW, B_QUIT_ON_WINDOW_CLOSE);
				fView = new SmokeView(fWindow->Bounds());
				fWindow->AddChild(fView);
				fWindow->Show();

				pthread_t thread;
				pthread_create(&thread, NULL, _SmokeThread, fView);
				pthread_detach(thread);
			}

private:
	BWindow*					fWindow;
	SmokeView*					fView;
};


int
main()
{
	SmokeApp app;
	app.Run();
	return gResult == B_OK ? 0 : 1;
}
