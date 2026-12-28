find_package(ICU REQUIRED COMPONENTS i18n uc dt in io)

AddOn(
	be
	SHARED

	LIBS root icon ${ICU_LIBRARIES} agg ${ZLIB_LIBRARIES} ${PNG_LIBRARIES} ${OPENSSL_LIBRARIES} pthread localestub shared systemd

	RDEF
	CountryFlags.rdef
	LanguageFlags.rdef
	AlertIcons.rdef
)

UsePrivateHeaders(be app interface kernel print shared locale libroot shared system)

target_compile_options(be PRIVATE -std=c++17)
# agg is linked in statically; keep it out of the exports so apps that
# bundle their own agg do not bind to ours.
target_link_options(be PRIVATE
	-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/libbe.map)
set_property(TARGET be APPEND PROPERTY LINK_DEPENDS
	${CMAKE_CURRENT_SOURCE_DIR}/libbe.map)
# Debug-only vref tracing, off by default: set VREF_TRACE=/dir and re-add this.
# target_compile_definitions(be PRIVATE ENABLE_VREF_TRACKING)

# Both the network kit (libnm) and the bluetooth kit (BlueZBackend.cpp, via
# gio) talk D-Bus through glib. Declared once here rather than in each kit's
# own CMakeLists.txt so it isn't pulled in twice; PRIVATE to "be" is load-
# bearing -- it keeps GLib/GDBus headers out of src/apps and src/preferences,
# which is what stops those layers from calling D-Bus directly and bypassing
# NMBackend/BlueZBackend.
find_package(PkgConfig)
if(PKG_CONFIG_FOUND)
	pkg_check_modules(GIO REQUIRED gio-2.0)
	if(GIO_FOUND)
		target_include_directories(be PRIVATE ${GIO_INCLUDE_DIRS})
		target_link_libraries(be PRIVATE ${GIO_LIBRARIES})
		target_compile_options(be PRIVATE ${GIO_CFLAGS_OTHER})
	endif()

	# The USB kit (src/kits/device) enumerates through libudev and moves
	# data through libusb-1.0; libusb.h sits in its own include dir on
	# Debian, hence pkg-config rather than a bare -l.
	pkg_check_modules(USBKIT REQUIRED libusb-1.0 libudev)
	if(USBKIT_FOUND)
		target_include_directories(be PRIVATE ${USBKIT_INCLUDE_DIRS})
		target_link_libraries(be PRIVATE ${USBKIT_LIBRARIES})
		target_compile_options(be PRIVATE ${USBKIT_CFLAGS_OTHER})
	endif()
endif()

AddOn(
	be_bootstrap
	STATIC

	LIBS pthread ${ZLIB_LIBRARIES}
)

UsePrivateHeaders(be_bootstrap interface app support)

add_subdirectory(accounts)
add_subdirectory(app)
add_subdirectory(accel)
add_subdirectory(bluetooth)
add_subdirectory(device)
add_subdirectory(game)
add_subdirectory(glut)
add_subdirectory(hwaccel)
add_subdirectory(interface)
add_subdirectory(locale)
add_subdirectory(location)
add_subdirectory(media2)
add_subdirectory(midi)
add_subdirectory(midi2)
add_subdirectory(network)
add_subdirectory(opengl)
add_subdirectory(package)
add_subdirectory(screensaver)
add_subdirectory(shared)
add_subdirectory(storage)
add_subdirectory(support)
add_subdirectory(telephony)
add_subdirectory(textencoding)
add_subdirectory(translation)
add_subdirectory(tracker)
add_subdirectory(web)
DoCatalogs("x-vnd.vos-libbe" kits)
