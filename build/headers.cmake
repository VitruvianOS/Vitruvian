set(
	PUBLIC_HEADERS

	"headers/"
	"headers/os"
	"headers/os/account"
	"headers/os/app"
	"headers/os/drivers"
	"headers/os/kernel"
	"headers/os/support"
	"headers/os/storage"
	"headers/os/translation"

	"headers/os/config"
	"headers/os/add-ons/file_system"
	"headers/os/add-ons/graphics"
	"headers/os/add-ons/registrar"
	"headers/os/add-ons/screen_saver"
	"headers/os/add-ons/network_settings"
	"headers/os/app"
	"headers/os/device"
	"headers/os/drivers/bus"
	"headers/os/game"
	"headers/os/interface"
	"headers/os/kernel"
	"headers/os/locale/"
	"headers/os/location"
	"headers/os/locale/tools"
	"headers/os/mail"
	"headers/os/net"
	"headers/os/storage"
	"headers/os/support"
	"headers/os/telephony"
	"headers/os/posix/compat/sys"

	"headers/os/add-ons/input_server"
	"headers/os/add-ons/tracker"

	"headers/os/hwaccel"
	"headers/os/opengl"

	"headers/os/media2"

	"headers/os/web"
	"headers/os/midi"
	"headers/os/midi2"

	"headers/os/experimental"
	"headers/os/experimental/package"

	"headers/posix"
)

set(
	PRIVATE_HEADERS

	"headers/private/"

	"headers/private/opengl"
	"headers/private/hwaccel"
	"headers/private/input"
	"headers/private/shared"
	"headers/private/storage"

	"headers/libs/agg/"
	"headers/libs/linprog/"

	"src/kits/tracker/"
	"src/system/libroot/os/"
)

set(
	BUILD_HEADERS
	"headers/build"
	"headers/build/config_headers"
	"headers/config"
)

set(
	BUILDTOOLS_MODE_HEADERS
	"headers/build"
	"headers/build/config_headers"
	"headers/config"

	"headers/build/os"
	"headers/build/os/app"
	"headers/build/os/drivers"
	"headers/build/os/interface"
	"headers/build/os/kernel"
	"headers/build/os/support"
	"headers/build/os/storage"
	"headers/build/os/storage/mime"
	"headers/build/os/storage/sniffer"
	"headers/build/os/add-ons/registrar/"
	"headers/private/libroot/"
)

if(NOT BUILDTOOLS_MODE STREQUAL "1")
# Standard include directories
include_directories(
	AFTER
	"headers"
	${BUILD_HEADERS}
	${PRIVATE_HEADERS}
	${PUBLIC_HEADERS}
)
else()
include_directories(
	AFTER
	"headers"
	${BUILDTOOLS_MODE_HEADERS}
)
endif()

# Header dirs exported to external builds only (not in-tree include paths:
# be_apps/Tracker/RecentItems.h differs from src/kits/tracker/RecentItems.h).
set(EXPORTED_EXTRA_HEADERS
	"headers/os/be_apps/Tracker"
)
