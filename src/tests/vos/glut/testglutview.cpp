/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <Application.h>
#include <GLView.h>
#include <Window.h>

#include <GL/glut.h>


class TeapotView : public BGLView {
public:
	TeapotView(BRect frame)
		:
		BGLView(frame, "teapot", B_FOLLOW_ALL_SIDES, 0,
			BGL_RGB | BGL_DOUBLE | BGL_DEPTH)
	{
	}

	void Draw(BRect)
	{
		BRect bounds = Bounds();
		LockGL();
		glViewport(0, 0, bounds.IntegerWidth() + 1,
			bounds.IntegerHeight() + 1);
		glClearColor(0.1f, 0.1f, 0.2f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glEnable(GL_DEPTH_TEST);
		glEnable(GL_LIGHTING);
		glEnable(GL_LIGHT0);
		glMatrixMode(GL_PROJECTION);
		glLoadIdentity();
		glOrtho(-1.5, 1.5, -1.5, 1.5, -10, 10);
		glMatrixMode(GL_MODELVIEW);
		glLoadIdentity();
		glRotatef(30, 1, 1, 0);
		glutSolidTeapot(0.8);
		glDisable(GL_LIGHTING);
		glColor3f(1, 1, 1);
		glRasterPos2f(-1.4f, -1.4f);
		for (const char* s = "no glutInit"; *s != '\0'; s++)
			glutBitmapCharacter(GLUT_BITMAP_HELVETICA_12, *s);
		SwapBuffers();
		UnlockGL();
	}
};


int
main()
{
	BApplication app("application/x-vnd.vos-testglutview");
	BWindow* window = new BWindow(BRect(100, 100, 499, 399),
		"BGLView teapot", B_TITLED_WINDOW, B_QUIT_ON_WINDOW_CLOSE);
	window->AddChild(new TeapotView(window->Bounds()));
	window->Show();
	app.Run();
	return 0;
}
