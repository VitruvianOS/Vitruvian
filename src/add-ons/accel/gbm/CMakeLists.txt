# gbm — Mesa GBM buffer backend (AMD, Intel, ARM Mesa drivers).
#
# Probes the render node (or the JANUS_DRM_FD janus hands the
# session); without /dev/dri the factory still loads and Init fails,
# so the roster skips it and the area floor keeps the desktop alive.
AddOn(accel_gbm
	MODULE

	SOURCES
		GbmBackend.cpp

	LIBS accel ${GBM_LIBRARIES} ${DRM_LIBRARIES}
)

UsePrivateHeaders(accel_gbm app interface kernel shared support)

target_include_directories(accel_gbm PRIVATE
	"${PROJECT_SOURCE_DIR}/headers/private"
)

set_target_properties(accel_gbm PROPERTIES
	PREFIX ""
	OUTPUT_NAME "accel_gbm"
	SUFFIX ".so"
)

install(TARGETS accel_gbm DESTINATION /system/add-ons/accel/)
