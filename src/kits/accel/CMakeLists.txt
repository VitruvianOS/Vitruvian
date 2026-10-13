# accel — the shared hardware accelerated buffer layer.
#
# One buffer object (BBuffer) every GPU backend plugs into: GBM,
# area fallback and Tegra. Private kit API first, shaped to be published; nothing here
# is public API yet.
AddOn(accel
	SHARED

	SOURCES
		AreaBackend.cpp
		Buffer.cpp
		BufferBackend.cpp
		BufferFence.cpp
		BufferRoster.cpp
		NvBufCompat.cpp

	LIBS
		be
		root
)

UsePrivateHeaders(accel app interface kernel shared support)

# Our own private headers (Buffer.h and friends) live outside the
# UsePrivateHeaders() roster.
target_include_directories(accel PRIVATE
	"${PROJECT_SOURCE_DIR}/headers/private"
)
