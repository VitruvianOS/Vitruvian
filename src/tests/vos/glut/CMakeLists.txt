Application(testglutview SOURCES testglutview.cpp LIBS glut opengl GL)

add_executable(testglut testglut.c)
target_link_libraries(testglut glut GL GLU)
