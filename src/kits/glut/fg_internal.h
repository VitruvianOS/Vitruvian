/*
 * Copyright (c) 1999-2000 Pawel W. Olszta. All Rights Reserved.
 * Written by Pawel W. Olszta, <olszta@sourceforge.net>
 * Creation date: Thu Dec 16 1999
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included
 * in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * PAWEL W. OLSZTA BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
/* Internal declarations for the geometry and font sources. */
#ifndef FREEGLUT_INTERNAL_H
#define FREEGLUT_INTERNAL_H

#include <GL/gl.h>
#include <GL/glext.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>

#define FGAPI
#define FGAPIENTRY

#define FGH_ARRAY_BUFFER			GL_ARRAY_BUFFER
#define FGH_STATIC_DRAW				GL_STATIC_DRAW
#define FGH_ELEMENT_ARRAY_BUFFER	GL_ELEMENT_ARRAY_BUFFER

#define fghGenBuffers				glGenBuffers
#define fghDeleteBuffers			glDeleteBuffers
#define fghBindBuffer				glBindBuffer
#define fghBufferData				glBufferData
#define fghEnableVertexAttribArray	glEnableVertexAttribArray
#define fghDisableVertexAttribArray	glDisableVertexAttribArray
#define fghVertexAttribPointer		glVertexAttribPointer

/* Only the fixed-function paths run: no window, no shader attributes. */
typedef struct tagSFG_Window SFG_Window;
struct tagSFG_Window
{
	struct {
		GLint		attribute_v_coord;
		GLint		attribute_v_normal;
		GLint		attribute_v_texture;
	} Window;
	struct {
		GLboolean	VisualizeNormals;
	} State;
};

struct tagSFG_State
{
	GLboolean		Initialised;
	GLboolean		HasOpenGL20;
	GLboolean		StrokeFontDrawJoinDots;
};

struct tagSFG_Structure
{
	SFG_Window*		CurrentWindow;
};

static const struct tagSFG_State fgState = { GL_TRUE, GL_FALSE, GL_FALSE };
static const struct tagSFG_Structure fgStructure = { NULL };

#define FREEGLUT_EXIT_IF_NOT_INITIALISED(string)

#define freeglut_return_if_fail(expr) \
	if (!(expr)) \
		return;
#define freeglut_return_val_if_fail(expr, val) \
	if (!(expr)) \
		return val;

void fgError(const char* fmt, ...);
void fgWarning(const char* fmt, ...);

typedef struct tagSFG_Font SFG_Font;
struct tagSFG_Font
{
	char*			Name;
	int				Quantity;
	int				Height;
	const GLubyte**	Characters;
	float			xorig, yorig;
};

typedef struct tagSFG_StrokeVertex SFG_StrokeVertex;
struct tagSFG_StrokeVertex
{
	GLfloat			X, Y;
};

typedef struct tagSFG_StrokeStrip SFG_StrokeStrip;
struct tagSFG_StrokeStrip
{
	int						Number;
	const SFG_StrokeVertex*	Vertices;
};

typedef struct tagSFG_StrokeChar SFG_StrokeChar;
struct tagSFG_StrokeChar
{
	GLfloat					Right;
	int						Number;
	const SFG_StrokeStrip*	Strips;
};

typedef struct tagSFG_StrokeFont SFG_StrokeFont;
struct tagSFG_StrokeFont
{
	char*					Name;
	int						Quantity;
	GLfloat					Height;
	const SFG_StrokeChar**	Characters;
};

void fghDrawGeometryWire(GLfloat* vertices, GLfloat* normals,
	GLsizei numVertices, GLushort* vertIdxs, GLsizei numParts,
	GLsizei numVertPerPart, GLenum vertexMode, GLushort* vertIdxs2,
	GLsizei numParts2, GLsizei numVertPerPart2);
void fghDrawGeometrySolid(GLfloat* vertices, GLfloat* normals,
	GLfloat* textcs, GLsizei numVertices, GLushort* vertIdxs,
	GLsizei numParts, GLsizei numVertIdxsPerPart);

#endif
