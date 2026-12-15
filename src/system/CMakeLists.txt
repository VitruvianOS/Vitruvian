AddOn(
	root
	SHARED

	LIBS be_bootstrap rt dl pthread ${ZLIB_LIBRARIES} ${UDEV_LIBRARIES} ${BLKID_LIBRARIES}
)

# The build number comes from the environment, allocated by whatever ran
# the build. It is deliberately not read from a git tag here: the counter
# is not kept in this repo's history.
if(DEFINED ENV{VOS_PKG_REV} AND NOT "$ENV{VOS_PKG_REV}" STREQUAL "")
	set(VOS_REVISION "rev-$ENV{VOS_PKG_REV}")
else()
	set(VOS_REVISION "dev")
endif()
# libbe owns the support kit; keep root's private copy out of its exports.
target_link_options(root PRIVATE "LINKER:--exclude-libs,libbe_bootstrap.a")

target_compile_definitions(root PRIVATE VOS_REVISION="${VOS_REVISION}")
message(STATUS "VOS revision:                    ${VOS_REVISION}")

find_library(BACKTRACE_LIBRARY backtrace)

if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT BACKTRACE_LIBRARY)
	message(FATAL_ERROR "Building in Debug mode requires libbacktrace-dev. Feel free to disable Debug build.")
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
	target_compile_definitions(root PRIVATE HAVE_LIBBACKTRACE)
	target_link_libraries(root PRIVATE ${BACKTRACE_LIBRARY})
	target_compile_options(root PRIVATE -fno-omit-frame-pointer)
	target_link_options(root PRIVATE -rdynamic)
endif()

# TODO: get rid of runtime loader
UsePrivateHeaders(root app shared libroot2 system kernel runtime_loader)

add_subdirectory(kernel)
add_subdirectory(libroot)
add_subdirectory(libroot2)
