AddOn(glut
	SHARED

	SOURCES
	Glut.cpp
	fg_font.c
	fg_font_data.c
	fg_geometry.c
	fg_stroke_mono_roman.c
	fg_stroke_roman.c
	fg_teapot.c

	LIBS be opengl GL m
)

set_target_properties(glut PROPERTIES VERSION 3.7.0 SOVERSION 3)
target_compile_definitions(glut PRIVATE GL_GLEXT_PROTOTYPES)
