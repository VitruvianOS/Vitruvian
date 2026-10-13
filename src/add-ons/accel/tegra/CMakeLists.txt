# tegra, the L4T NvBufSurface buffer backend (Jetson Orin/Xavier).
#
# Everything vendor specific is dlopen'ed: without the L4T libraries
# Init() refuses and the roster skips the add-on, so machines that are
# not Tegra behave exactly as before.
AddOn(accel_tegra
	MODULE

	SOURCES
		TegraBackend.cpp

	LIBS accel
)

UsePrivateHeaders(accel_tegra app interface kernel shared support)

# Private kit headers (Buffer.h, NvBufCompat.h).
target_include_directories(accel_tegra PRIVATE
	"${PROJECT_SOURCE_DIR}/headers/private"
)

set_target_properties(accel_tegra PROPERTIES
	PREFIX ""
	OUTPUT_NAME "accel_tegra"
	SUFFIX ".so"
)

# Shipped only when the image asks for the Tegra lane; the build
# itself happens everywhere so the compile lanes keep covering it.
if(VOS_TEGRA_IMAGE)
	install(TARGETS accel_tegra DESTINATION /system/add-ons/accel/)
endif()
