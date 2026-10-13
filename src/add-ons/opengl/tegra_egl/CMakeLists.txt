# tegra_egl, the NVIDIA Tegra/Jetson GL renderer for BGLView.
#
# The NvBufSurface allocator is dlopen'ed through libaccel's glue, so
# nothing links against L4T at build time: the add-on builds on every
# architecture and its factory refuses to run on anything that is not
# Tegra hardware with the JetPack 5+ stack.
AddOn(tegra_egl
	MODULE

	SOURCES
		TegraEGLRenderer.cpp

	LIBS opengl accel ${EGL_LIBRARIES} ${GL_LIBRARIES}
)

# Private kit headers (RendererProbe.h, NvBufCompat.h).
target_include_directories(tegra_egl PRIVATE
	"${PROJECT_SOURCE_DIR}/headers/private"
)

set_target_properties(tegra_egl PROPERTIES
	PREFIX ""
	OUTPUT_NAME "tegra_egl"
	SUFFIX ".so"
)

install(TARGETS tegra_egl DESTINATION /system/add-ons/opengl/)
