/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <GL/glut.h>

#include <stdlib.h>


static float sAngle = 0;
static int sShape = 0;


static void
Display(void)
{
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glLoadIdentity();
	glTranslatef(0, 0, -5);
	glRotatef(sAngle, 0, 1, 0);
	switch (sShape) {
		case 0: glutSolidTeapot(1.0); break;
		case 1: glutWireSphere(1.0, 16, 16); break;
		case 2: glutSolidTorus(0.3, 1.0, 16, 32); break;
		case 3: glutWireIcosahedron(); break;
	}
	glutSwapBuffers();
}


static void
Reshape(int width, int height)
{
	glViewport(0, 0, width, height);
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	gluPerspective(45, (double)width / (height > 0 ? height : 1), 1, 20);
	glMatrixMode(GL_MODELVIEW);
}


static void
Keyboard(unsigned char key, int x, int y)
{
	if (key == 27 || key == 'q')
		exit(0);
	sShape = (sShape + 1) % 4;
	glutPostRedisplay();
}


static void
Timer(int value)
{
	sAngle += 2;
	glutPostRedisplay();
	glutTimerFunc(16, Timer, value);
}


static void
Menu(int value)
{
	if (value < 0)
		exit(0);
	sShape = value;
	glutPostRedisplay();
}


int
main(int argc, char** argv)
{
	glutInit(&argc, argv);
	glutInitDisplayMode(GLUT_RGB | GLUT_DOUBLE | GLUT_DEPTH);
	glutInitWindowSize(400, 400);
	glutCreateWindow("GLUT sample");

	glEnable(GL_DEPTH_TEST);
	glEnable(GL_LIGHTING);
	glEnable(GL_LIGHT0);

	glutDisplayFunc(Display);
	glutReshapeFunc(Reshape);
	glutKeyboardFunc(Keyboard);
	glutTimerFunc(16, Timer, 0);

	glutCreateMenu(Menu);
	glutAddMenuEntry("Teapot", 0);
	glutAddMenuEntry("Sphere", 1);
	glutAddMenuEntry("Torus", 2);
	glutAddMenuEntry("Icosahedron", 3);
	glutAddMenuEntry("Quit", -1);
	glutAttachMenu(GLUT_RIGHT_BUTTON);

	glutMainLoop();
	return 0;
}
