Application(Filesystem
	SOURCES
	Filesystem.cpp
	FilesystemView.cpp
	FilesystemWindow.cpp
	IndexesView.cpp
	FsCapabilityTable.cpp
	LIBS be shared localestub
	RDEF Filesystem.rdef
)

UsePrivateHeaders(Filesystem shared storage interface)

# Privileged helper for queries and indexes.
add_executable(vos-index-helper
	helper/vos-index-helper.cpp
)
target_link_libraries(vos-index-helper PRIVATE be root)
target_link_options(vos-index-helper PRIVATE -Wl,--no-as-needed)
set_target_properties(vos-index-helper PROPERTIES
	COMPILE_FLAGS "-include LinuxBuildCompatibility.h"
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/libexec"
)
UsePrivateHeaders(vos-index-helper storage)
