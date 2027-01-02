macro( DeclareDependency name )
	set( _OPTIONS_ARGS )
	set( _ONE_VALUE_ARGS )
	set( _MULTI_VALUE_ARGS LIBRARIES INCLUDES PACKAGES RUNTIMES )

	cmake_parse_arguments(
		_DECLAREDEPENDENCY
		"${_OPTIONS_ARGS}"
		"${_ONE_VALUE_ARGS}"
		"${_MULTI_VALUE_ARGS}"
		${ARGN}
	)

	set ("${name}_LIBRARIES" "${_DECLAREDEPENDENCY_LIBRARIES}")
	set ("${name}_INCLUDES" "${_DECLAREDEPENDENCY_INCLUDES}")

	list (APPEND PACKAGES_LIST "${_DECLAREDEPENDENCY_PACKAGES}")
	set (DEP_LIST "${DEP_LIST} ${_DECLAREDEPENDENCY_PACKAGES}")
	set (RUN_LIST ${RUN_LIST} ${_DECLAREDEPENDENCY_RUNTIMES})
endmacro()

DeclareDependency(
	GNUC
	RUNTIMES	"libc6 (>= 2.31-13)"
)

DeclareDependency(
	GNUCPP
	RUNTIMES	"libstdc++6 (>= 10.2.1-6)"
)

DeclareDependency(
	FLEX
	LIBRARIES	"fl"
	PACKAGES	"libfl-dev"
	RUNTIMES	"libfl2 (>= 2.6.4-8)"
)

DeclareDependency(
	FREETYPE
	LIBRARIES	"freetype"
	PACKAGES	"libfreetype6-dev"
	RUNTIMES	"libfreetype6 (>= 2.10.4)"
	INCLUDES	"${HEADERS_PATH_BASE}/freetype2/"
)

DeclareDependency(
	ICU
	LIBRARIES	"icu"
	PACKAGES	"libicu-dev"
	RUNTIMES	"libicu76 (>= 76.1-4) | libicu78"
)

DeclareDependency(
	INPUT
	LIBRARIES	"input"
	PACKAGES	"libinput-dev"
	RUNTIMES	"libinput10 (>= 1.16.4-3)"
)

DeclareDependency(
	EVDEV
	LIBRARIES	"evdev"
	PACKAGES	"libevdev-dev"
	RUNTIMES	"libevdev2 (>= 1.13.4)"
	INCLUDES	"${HEADERS_PATH_BASE}/libevdev-1.0/"
)

DeclareDependency(
	FONTCONFIG
	LIBRARIES	"fontconfig"
	PACKAGES	"libfontconfig-dev"
	RUNTIMES	"libfontconfig1 (>= 2.15.0)"
)

DeclareDependency(
	XKBCOMMON
	LIBRARIES	"xkbcommon"
	PACKAGES	"libxkbcommon-dev"
	RUNTIMES	"libxkbcommon0 (>= 1.0.0)"
)

DeclareDependency(
	XKEYBOARD_CONFIG
	RUNTIMES	"xkb-data"
)

DeclareDependency(
	NOTO
	RUNTIMES	"fonts-noto-core;fonts-noto-mono;fonts-noto-cjk"
)

DeclareDependency(
	DRM
	LIBRARIES	"drm"
	PACKAGES	"libdrm-dev"
	INCLUDES	"${HEADERS_PATH_BASE}/libdrm/"
	RUNTIMES	"libdrm2 (>= 2.4.124-2)"
)

DeclareDependency(
	SEAT
	LIBRARIES	"seat"
	PACKAGES	"libseat-dev"
	RUNTIMES	"libseat1 (>= 0.9.1-1)"
)

DeclareDependency(
	GIF
	LIBRARIES	"gif"
	PACKAGES	"libgif-dev"
	RUNTIMES	"libgif7 (>= 5.1.9-2)"
)

DeclareDependency(
	TINFO
	RUNTIMES	"libtinfo6 (>= 6.2)"
)

DeclareDependency(
	UDEV
	LIBRARIES	"udev"
	PACKAGES	"libudev-dev"
	RUNTIMES	"libudev1 (>= 247.3-6)"
)

DeclareDependency(
	USB
	LIBRARIES	"usb-1.0"
	PACKAGES	"libusb-1.0-0-dev"
	RUNTIMES	"libusb-1.0-0 (>= 2:1.0.26)"
)

DeclareDependency(
	HWDATA
	RUNTIMES	"hwdata | pci.ids"
)

DeclareDependency(
	BLKID
	LIBRARIES	"blkid"
	PACKAGES	"libblkid-dev"
	RUNTIMES	"libblkid1 (>= 2.41-5)"
)

DeclareDependency(
	FDISK
	LIBRARIES	"fdisk"
	PACKAGES	"libfdisk-dev"
	RUNTIMES	"libfdisk1 (>= 2.41-5)"
)

DeclareDependency(
	NCURSES
	LIBRARIES  "ncurses"
	PACKAGES  "libncurses-dev"
	RUNTIMES  "libncurses6 (>= 6.4)"
)

DeclareDependency(
	ZLIB
	LIBRARIES  "z"
	PACKAGES  "zlib1g-dev"
	RUNTIMES  "zlib1g (>= 1:1.2.11)"
)

DeclareDependency(
	OPENSSL
	LIBRARIES  "ssl;crypto"
	PACKAGES  "libssl-dev"
	RUNTIMES  "libssl3t64 (>= 3.0)"
)

DeclareDependency(
	ARGON2
	LIBRARIES  "argon2"
	PACKAGES   "libargon2-dev"
	RUNTIMES   "libargon2-1"
)

DeclareDependency(
	LIBDRM
	LIBRARIES  "drm"
	PACKAGES  "libdrm-dev"
	RUNTIMES  "libdrm2 (>= 2.4.114-1)"
)

DeclareDependency(
	ICNS
	LIBRARIES	"icns"
	PACKAGES	"libicns-dev"
	RUNTIMES	"libicns1 (>= 0.8.1-3.1)"
)

# EXR: translator source is OpenEXR 2.x era (halfFunction.h gone in 3.x);
# stays disabled until ported. See src/add-ons/translators/CMakeLists.txt.
#DeclareDependency(
#	EXR
#	LIBRARIES	"OpenEXR;Imath"
#	PACKAGES	"libopenexr-dev"
#	RUNTIMES	"libopenexr-3-1-30 (>= 3.1)"
#	INCLUDES	"${HEADERS_PATH_BASE}/OpenEXR/;${HEADERS_PATH_BASE}/Imath/"
#)

DeclareDependency(
	JPEG
	LIBRARIES	"jpeg"
	PACKAGES	"libjpeg-dev"
	RUNTIMES	"libjpeg62-turbo (>= 2.0.6-4)"
)

DeclareDependency(
	PNG
	LIBRARIES	"png"
	PACKAGES	"libpng-dev"
	RUNTIMES	"libpng16-16 (>= 1.6.37-3)"
	INCLUDES	"${HEADERS_PATH_BASE}/libpng/"
)

DeclareDependency(
	TIFF
	LIBRARIES	"tiff"
	PACKAGES	"libtiff-dev"
	RUNTIMES	"libtiff6 (>= 4.5.0-1)"
)

DeclareDependency(
	WEBP
	LIBRARIES	"webp"
	PACKAGES	"libwebp-dev"
	RUNTIMES	"libwebp7 (>= 1.2.0)"
)

DeclareDependency(
	AVIF
	LIBRARIES	"avif"
	PACKAGES	"libavif-dev"
	RUNTIMES	"libavif16 (>= 1.0)"
)

# JASPER (libjasper-dev) was removed from Debian for unfixed CVEs; the
# jpeg2000 translator that uses it stays disabled until ported to OpenJPEG.

DeclareDependency(
	GL
	LIBRARIES  "GL"
	PACKAGES  "libgl-dev"
	RUNTIMES  "libgl1 (>= 1.0)"
)

DeclareDependency(
	GLU
	LIBRARIES  "GLU"
	PACKAGES  "libglu1-mesa-dev"
	RUNTIMES  "libglu1-mesa"
)

DeclareDependency(
	EGL
	LIBRARIES  "EGL"
	PACKAGES  "libegl-dev"
	RUNTIMES  "libegl1 (>= 1.0)"
)

DeclareDependency(
	GBM
	LIBRARIES  "gbm"
	PACKAGES  "libgbm-dev"
	RUNTIMES  "libgbm1 (>= 21.0)"
)

DeclareDependency(
	SHELL_ATTR
	PACKAGES  "attr"
	RUNTIMES  "attr"
)

DeclareDependency(
	PIPEWIRE
	LIBRARIES  "pipewire-0.3"
	PACKAGES   "libpipewire-0.3-dev"
	RUNTIMES   "libpipewire-0.3-0 (>= 0.3.40)"
	INCLUDES   "${HEADERS_PATH_BASE}/pipewire-0.3/"
)

DeclareDependency(
	ALSA
	LIBRARIES  "asound"
	PACKAGES   "libasound2-dev"
	RUNTIMES   "libasound2 (>= 1.2.2)"
)

DeclareDependency(
	SPA
	PACKAGES   "libspa-0.2-dev"
	INCLUDES   "${HEADERS_PATH_BASE}/spa-0.2/"
)

DeclareDependency(
	GSTREAMER
	LIBRARIES  "gstreamer-1.0;gstapp-1.0;gstaudio-1.0;gstvideo-1.0;gstpbutils-1.0;gobject-2.0;glib-2.0"
	PACKAGES   "libgstreamer1.0-dev;libgstreamer-plugins-base1.0-dev"
	RUNTIMES   "libgstreamer1.0-0 (>= 1.18);gstreamer1.0-plugins-base;gstreamer1.0-plugins-good;gstreamer1.0-plugins-bad;gstreamer1.0-plugins-ugly;gstreamer1.0-libav"
	INCLUDES   "${HEADERS_PATH_BASE}/gstreamer-1.0/;${HEADERS_PATH_BASE}/glib-2.0/;${VITRUVIAN_CHROOT_PATH}/usr/lib/${VITRUVIAN_MULTIARCH_TRIPLE}/glib-2.0/include/"
)

# Softsynth engine. Debian packages fluidsynth 2.x as libfluidsynth3;
# the -dev package supplies fluidsynth.h. Runtime name verified against
# Debian trixie packaging; a missing SF3 bank falls back to the SF2 GM bank.
DeclareDependency(
	FLUIDSYNTH
	LIBRARIES  "fluidsynth"
	PACKAGES   "libfluidsynth-dev"
	RUNTIMES   "libfluidsynth3 (>= 2.3)"
	INCLUDES   "${HEADERS_PATH_BASE}/fluidsynth/"
)

DeclareDependency(
	BLUETOOTH
	PACKAGES   "libbluetooth-dev"
	RUNTIMES   "bluez;bluez-obexd"
)

DeclareDependency(
	NETWORKMANAGER
	PACKAGES   "libnm-dev"
	RUNTIMES   "network-manager;modemmanager"
)

DeclareDependency(
	GLIB
	PACKAGES   "libglib2.0-dev"
	RUNTIMES   "libglib2.0-0"
)

DeclareDependency(
	CUPS
	LIBRARIES  "cups"
	PACKAGES   "libcups2-dev"
	RUNTIMES   "libcups2t64"
)

DeclareDependency(
	CAIRO
	LIBRARIES	"cairo"
	PACKAGES	"libcairo2-dev"
	RUNTIMES	"libcairo2"
)

# iconraw renders SVG icons with it, loaded on demand
DeclareDependency(
	RSVG
	RUNTIMES	"librsvg2-2"
)

DeclareDependency(
	SANE
	LIBRARIES	"sane"
	PACKAGES	"libsane-dev"
	RUNTIMES	"libsane1"
)

DeclareDependency(
	LILV
	LIBRARIES  "lilv-0"
	PACKAGES   "liblilv-dev"
	RUNTIMES   "liblilv-0-0"
	INCLUDES   "${HEADERS_PATH_BASE}/lilv-0/"
)

DeclareDependency(
	SUIL
	LIBRARIES  "suil-0"
	PACKAGES   "libsuil-dev"
	RUNTIMES   "libsuil-0-0"
	INCLUDES   "${HEADERS_PATH_BASE}/suil-0/"
)

DeclareDependency(
	LV2
	PACKAGES   "lv2-dev"
	INCLUDES   "${HEADERS_PATH_BASE}/lv2/"
)

DeclareDependency(
	LADSPA
	PACKAGES   "ladspa-sdk"
	INCLUDES   "${HEADERS_PATH_BASE}/ladspa/"
)

# WPE WebKit2 dependencies (web kit / net+ browser)
# The kit's native WPEPlatform backend (WPE >= 2.54, the testing lane)
# renders straight into app_server and links neither wpebackend-fdo nor
# libwayland-server. The FDO fallback (older WPE, the trixie lane) still
# needs both; list only the runtimes of the lane this configure picks.
find_package(PkgConfig QUIET)
set(VOS_WEB_FDO_FALLBACK FALSE)
if(PKG_CONFIG_FOUND)
	pkg_check_modules(_VOS_WPE_PLATFORM QUIET wpe-platform-2.0)
	pkg_check_modules(_VOS_WPE_FDO QUIET wpebackend-fdo-1.0)
	if(NOT _VOS_WPE_PLATFORM_FOUND AND _VOS_WPE_FDO_FOUND)
		set(VOS_WEB_FDO_FALLBACK TRUE)
	endif()
endif()

if(VOS_WEB_FDO_FALLBACK)
	DeclareDependency(
		WPE_WEBKIT
		LIBRARIES  "wpe-webkit-2.0"
		PACKAGES   "libwpewebkit-2.0-dev;libwpe-1.0-dev;libwpebackend-fdo-1.0-dev"
		RUNTIMES   "libwpewebkit-2.0-1;libwpe-1.0-1;libwpebackend-fdo-1.0-1"
	)
else()
	DeclareDependency(
		WPE_WEBKIT
		LIBRARIES  "wpe-webkit-2.0"
		PACKAGES   "libwpewebkit-2.0-dev;libwpe-1.0-dev"
		RUNTIMES   "libwpewebkit-2.0-1;libwpe-1.0-1"
	)
endif()

# IMAP4/POP3/SMTP and MIME for the WebMail app.
DeclareDependency(
	LIBETPAN
	LIBRARIES  "etpan"
	PACKAGES   "libetpan-dev"
	RUNTIMES   "libetpan20t64"
)

# SIP stack and VP8 codec for the telephony kit.
DeclareDependency(
	LIBRE
	LIBRARIES  "re"
	PACKAGES   "libre-dev"
	RUNTIMES   "libre1"
)

DeclareDependency(
	LIBVPX
	LIBRARIES  "vpx"
	PACKAGES   "libvpx-dev"
	RUNTIMES   "libvpx9 | libvpx12"
)

# HTTPS for the WebMail OAuth2 token exchange and ISPDB autoconfig.
DeclareDependency(
	CURL
	LIBRARIES  "curl"
	PACKAGES   "libcurl4-gnutls-dev"
	RUNTIMES   "libcurl3t64-gnutls"
)

DeclareDependency(
	GLESV2
	LIBRARIES  "GLESv2"
	PACKAGES   "libgles-dev"
	RUNTIMES   "libgles2"
)

# In-process Wayland display: only the FDO fallback backend uses it.
# Optional there, absent from the WPEPlatform lane entirely.
if(VOS_WEB_FDO_FALLBACK)
	DeclareDependency(
		WAYLAND_SERVER
		LIBRARIES  "wayland-server"
		PACKAGES   "libwayland-dev"
		RUNTIMES   "libwayland-server0"
	)
else()
	DeclareDependency(
		WAYLAND_SERVER
		LIBRARIES  "wayland-server"
		PACKAGES   "libwayland-dev"
	)
endif()

# Dependencies for Debug builds

if(CMAKE_BUILD_TYPE STREQUAL "Debug")

DeclareDependency(
	BACKTRACE
	LIBRARIES  "backtrace"
	PACKAGES  "libbacktrace-dev"
	RUNTIMES  "libbacktrace0 (>= 0.1-4)"
)

DeclareDependency(
	GDB
	PACKAGES  "gdb"
	RUNTIMES  "gdb"
)

DeclareDependency(
	STRACE
	PACKAGES  "strace"
	RUNTIMES  "strace"
)

endif()

# TODO
file(WRITE ${CMAKE_BINARY_DIR}/build_deps.txt "${DEP_LIST}")
