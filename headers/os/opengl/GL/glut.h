/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef __glut_h__
#define __glut_h__


#include <GL/gl.h>
#include <GL/glu.h>


#ifdef __cplusplus
extern "C" {
#endif

#define GLUT_API_VERSION		3
#define GLUT_XLIB_IMPLEMENTATION	13

#define GLUT_RGB				0
#define GLUT_RGBA				GLUT_RGB
#define GLUT_INDEX				1
#define GLUT_SINGLE				0
#define GLUT_DOUBLE				2
#define GLUT_ACCUM				4
#define GLUT_ALPHA				8
#define GLUT_DEPTH				16
#define GLUT_STENCIL			32
#define GLUT_MULTISAMPLE		128
#define GLUT_STEREO				256
#define GLUT_LUMINANCE			512

#define GLUT_LEFT_BUTTON		0
#define GLUT_MIDDLE_BUTTON		1
#define GLUT_RIGHT_BUTTON		2

#define GLUT_DOWN				0
#define GLUT_UP					1

#define GLUT_KEY_F1				1
#define GLUT_KEY_F2				2
#define GLUT_KEY_F3				3
#define GLUT_KEY_F4				4
#define GLUT_KEY_F5				5
#define GLUT_KEY_F6				6
#define GLUT_KEY_F7				7
#define GLUT_KEY_F8				8
#define GLUT_KEY_F9				9
#define GLUT_KEY_F10			10
#define GLUT_KEY_F11			11
#define GLUT_KEY_F12			12
#define GLUT_KEY_LEFT			100
#define GLUT_KEY_UP				101
#define GLUT_KEY_RIGHT			102
#define GLUT_KEY_DOWN			103
#define GLUT_KEY_PAGE_UP		104
#define GLUT_KEY_PAGE_DOWN		105
#define GLUT_KEY_HOME			106
#define GLUT_KEY_END			107
#define GLUT_KEY_INSERT			108

#define GLUT_LEFT				0
#define GLUT_ENTERED			1

#define GLUT_MENU_NOT_IN_USE	0
#define GLUT_MENU_IN_USE		1

#define GLUT_NOT_VISIBLE		0
#define GLUT_VISIBLE			1

#define GLUT_HIDDEN				0
#define GLUT_FULLY_RETAINED		1
#define GLUT_PARTIALLY_RETAINED	2
#define GLUT_FULLY_COVERED		3

extern void* glutStrokeRoman;
extern void* glutStrokeMonoRoman;
extern void* glutBitmap9By15;
extern void* glutBitmap8By13;
extern void* glutBitmapTimesRoman10;
extern void* glutBitmapTimesRoman24;
extern void* glutBitmapHelvetica10;
extern void* glutBitmapHelvetica12;
extern void* glutBitmapHelvetica18;

#define GLUT_STROKE_ROMAN			((void*)&glutStrokeRoman)
#define GLUT_STROKE_MONO_ROMAN		((void*)&glutStrokeMonoRoman)
#define GLUT_BITMAP_9_BY_15			((void*)&glutBitmap9By15)
#define GLUT_BITMAP_8_BY_13			((void*)&glutBitmap8By13)
#define GLUT_BITMAP_TIMES_ROMAN_10	((void*)&glutBitmapTimesRoman10)
#define GLUT_BITMAP_TIMES_ROMAN_24	((void*)&glutBitmapTimesRoman24)
#define GLUT_BITMAP_HELVETICA_10	((void*)&glutBitmapHelvetica10)
#define GLUT_BITMAP_HELVETICA_12	((void*)&glutBitmapHelvetica12)
#define GLUT_BITMAP_HELVETICA_18	((void*)&glutBitmapHelvetica18)

#define GLUT_WINDOW_X				100
#define GLUT_WINDOW_Y				101
#define GLUT_WINDOW_WIDTH			102
#define GLUT_WINDOW_HEIGHT			103
#define GLUT_WINDOW_BUFFER_SIZE		104
#define GLUT_WINDOW_STENCIL_SIZE	105
#define GLUT_WINDOW_DEPTH_SIZE		106
#define GLUT_WINDOW_RED_SIZE		107
#define GLUT_WINDOW_GREEN_SIZE		108
#define GLUT_WINDOW_BLUE_SIZE		109
#define GLUT_WINDOW_ALPHA_SIZE		110
#define GLUT_WINDOW_ACCUM_RED_SIZE	111
#define GLUT_WINDOW_ACCUM_GREEN_SIZE	112
#define GLUT_WINDOW_ACCUM_BLUE_SIZE	113
#define GLUT_WINDOW_ACCUM_ALPHA_SIZE	114
#define GLUT_WINDOW_DOUBLEBUFFER	115
#define GLUT_WINDOW_RGBA			116
#define GLUT_WINDOW_PARENT			117
#define GLUT_WINDOW_NUM_CHILDREN	118
#define GLUT_WINDOW_COLORMAP_SIZE	119
#define GLUT_WINDOW_NUM_SAMPLES		120
#define GLUT_WINDOW_STEREO			121
#define GLUT_WINDOW_CURSOR			122
#define GLUT_SCREEN_WIDTH			200
#define GLUT_SCREEN_HEIGHT			201
#define GLUT_SCREEN_WIDTH_MM		202
#define GLUT_SCREEN_HEIGHT_MM		203
#define GLUT_MENU_NUM_ITEMS			300
#define GLUT_DISPLAY_MODE_POSSIBLE	400
#define GLUT_INIT_WINDOW_X			500
#define GLUT_INIT_WINDOW_Y			501
#define GLUT_INIT_WINDOW_WIDTH		502
#define GLUT_INIT_WINDOW_HEIGHT		503
#define GLUT_INIT_DISPLAY_MODE		504
#define GLUT_ELAPSED_TIME			700
#define GLUT_WINDOW_FORMAT_ID		123

#define GLUT_ACTIVE_SHIFT			1
#define GLUT_ACTIVE_CTRL			2
#define GLUT_ACTIVE_ALT				4

#define GLUT_CURSOR_RIGHT_ARROW		0
#define GLUT_CURSOR_LEFT_ARROW		1
#define GLUT_CURSOR_INFO			2
#define GLUT_CURSOR_DESTROY			3
#define GLUT_CURSOR_HELP			4
#define GLUT_CURSOR_CYCLE			5
#define GLUT_CURSOR_SPRAY			6
#define GLUT_CURSOR_WAIT			7
#define GLUT_CURSOR_TEXT			8
#define GLUT_CURSOR_CROSSHAIR		9
#define GLUT_CURSOR_UP_DOWN			10
#define GLUT_CURSOR_LEFT_RIGHT		11
#define GLUT_CURSOR_TOP_SIDE		12
#define GLUT_CURSOR_BOTTOM_SIDE		13
#define GLUT_CURSOR_LEFT_SIDE		14
#define GLUT_CURSOR_RIGHT_SIDE		15
#define GLUT_CURSOR_TOP_LEFT_CORNER	16
#define GLUT_CURSOR_TOP_RIGHT_CORNER	17
#define GLUT_CURSOR_BOTTOM_RIGHT_CORNER	18
#define GLUT_CURSOR_BOTTOM_LEFT_CORNER	19
#define GLUT_CURSOR_INHERIT			100
#define GLUT_CURSOR_NONE			101
#define GLUT_CURSOR_FULL_CROSSHAIR	102

/* Initialization */
void	glutInit(int* argcp, char** argv);
void	glutInitDisplayMode(unsigned int mode);
void	glutInitDisplayString(const char* string);
void	glutInitWindowPosition(int x, int y);
void	glutInitWindowSize(int width, int height);
void	glutMainLoop(void);

/* Windows */
int		glutCreateWindow(const char* title);
int		glutCreateSubWindow(int win, int x, int y, int width, int height);
void	glutDestroyWindow(int win);
void	glutPostRedisplay(void);
void	glutPostWindowRedisplay(int win);
void	glutSwapBuffers(void);
int		glutGetWindow(void);
void	glutSetWindow(int win);
void	glutSetWindowTitle(const char* title);
void	glutSetIconTitle(const char* title);
void	glutPositionWindow(int x, int y);
void	glutReshapeWindow(int width, int height);
void	glutPopWindow(void);
void	glutPushWindow(void);
void	glutIconifyWindow(void);
void	glutShowWindow(void);
void	glutHideWindow(void);
void	glutFullScreen(void);
void	glutSetCursor(int cursor);
void	glutWarpPointer(int x, int y);

/* Menus */
int		glutCreateMenu(void (*func)(int value));
void	glutDestroyMenu(int menu);
int		glutGetMenu(void);
void	glutSetMenu(int menu);
void	glutAddMenuEntry(const char* label, int value);
void	glutAddSubMenu(const char* label, int submenu);
void	glutChangeToMenuEntry(int item, const char* label, int value);
void	glutChangeToSubMenu(int item, const char* label, int submenu);
void	glutRemoveMenuItem(int item);
void	glutAttachMenu(int button);
void	glutDetachMenu(int button);

/* Callbacks */
void	glutDisplayFunc(void (*func)(void));
void	glutReshapeFunc(void (*func)(int width, int height));
void	glutKeyboardFunc(void (*func)(unsigned char key, int x, int y));
void	glutKeyboardUpFunc(void (*func)(unsigned char key, int x, int y));
void	glutSpecialFunc(void (*func)(int key, int x, int y));
void	glutSpecialUpFunc(void (*func)(int key, int x, int y));
void	glutMouseFunc(void (*func)(int button, int state, int x, int y));
void	glutMotionFunc(void (*func)(int x, int y));
void	glutPassiveMotionFunc(void (*func)(int x, int y));
void	glutEntryFunc(void (*func)(int state));
void	glutVisibilityFunc(void (*func)(int state));
void	glutWindowStatusFunc(void (*func)(int state));
void	glutIdleFunc(void (*func)(void));
void	glutTimerFunc(unsigned int millis, void (*func)(int value),
			int value);
void	glutMenuStateFunc(void (*func)(int state));
void	glutMenuStatusFunc(void (*func)(int status, int x, int y));

/* State */
int		glutGet(GLenum type);
int		glutDeviceGet(GLenum type);
int		glutGetModifiers(void);
int		glutExtensionSupported(const char* name);

/* Fonts */
void	glutBitmapCharacter(void* font, int character);
int		glutBitmapWidth(void* font, int character);
int		glutBitmapLength(void* font, const unsigned char* string);
void	glutStrokeCharacter(void* font, int character);
int		glutStrokeWidth(void* font, int character);
int		glutStrokeLength(void* font, const unsigned char* string);

/* Geometry */
void	glutWireSphere(GLdouble radius, GLint slices, GLint stacks);
void	glutSolidSphere(GLdouble radius, GLint slices, GLint stacks);
void	glutWireCone(GLdouble base, GLdouble height, GLint slices,
			GLint stacks);
void	glutSolidCone(GLdouble base, GLdouble height, GLint slices,
			GLint stacks);
void	glutWireCube(GLdouble size);
void	glutSolidCube(GLdouble size);
void	glutWireTorus(GLdouble innerRadius, GLdouble outerRadius,
			GLint sides, GLint rings);
void	glutSolidTorus(GLdouble innerRadius, GLdouble outerRadius,
			GLint sides, GLint rings);
void	glutWireDodecahedron(void);
void	glutSolidDodecahedron(void);
void	glutWireTeapot(GLdouble size);
void	glutSolidTeapot(GLdouble size);
void	glutWireOctahedron(void);
void	glutSolidOctahedron(void);
void	glutWireTetrahedron(void);
void	glutSolidTetrahedron(void);
void	glutWireIcosahedron(void);
void	glutSolidIcosahedron(void);

#ifdef __cplusplus
}
#endif

#endif	/* __glut_h__ */
