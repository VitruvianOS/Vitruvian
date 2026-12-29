include(${CMAKE_CURRENT_LIST_DIR}/apps.cmake)


set(SYSTEM_SERVERS
	janus
	janus_session
	janus_launch
	app_server
	input_server
	notification_server
	mount_server
	janus_mount
	registrar
	keystore_server
	notifications_bridge
)
ImageInclude("/system/servers" ${SYSTEM_SERVERS})
ImageIncludeFile("${CMAKE_SOURCE_DIR}/src/servers/notification/org.freedesktop.Notifications.service" "/usr/share/dbus-1/services")


set(INPUT_SERVER_ADDONS
	keyboard
	mouse
	gamepad
)
ImageInclude("/system/add-ons/input_server/devices" ${INPUT_SERVER_ADDONS})


# Every filter runs on every input message, so this list is hot-path.
set(INPUT_SERVER_FILTERS
	a11y
	switch_workspace
	minimize_all
	screen_saver
	xvitruvian
	shortcut_catcher
	brightness_hotkey
)
ImageInclude("/system/add-ons/input_server/filters" ${INPUT_SERVER_FILTERS})


# BGLView ranks every add-on by its own probe and tries best first;
# the list here is what the image ships. The Tegra plugins build on
# every architecture but ship only when the Tegra lane asks for them,
# so default images (including non-Tegra arm64) stay exactly as they
# were; their factories would refuse the hardware anyway. The L4T
# libraries themselves cannot be installed from a non-Jetson chroot
# (nvidia-l4t-core refuses off-target), so the lane documents them as
# an on-device step instead of an image package list.
option(VOS_TEGRA_IMAGE
	"Ship the NVIDIA Tegra GL renderer and buffer backend" OFF)

set(OPENGL_RENDERERS
	mesa_egl
	mesa_surfaceless
)
if(VOS_TEGRA_IMAGE AND TARGET tegra_egl)
	list(APPEND OPENGL_RENDERERS tegra_egl)
endif()
ImageInclude("/system/add-ons/opengl" ${OPENGL_RENDERERS})


# Account provider add-ons, enumerated by BAccountRoster.
set(ACCOUNT_PROVIDER_ADDONS
	ImapProvider
	Oauth2Provider
)
ImageInclude("/system/add-ons/accounts" ${ACCOUNT_PROVIDER_ADDONS})
# Buffer layer backends: probed and ranked by the accel roster, area
# fallback lives inside libaccel and needs no add-on. Both kits and
# add-ons are gated on their find_package probes, so the image only
# ships what the tree actually built.
set(ACCEL_BACKENDS)
if(TARGET accel_gbm)
	list(APPEND ACCEL_BACKENDS accel_gbm)
endif()
if(VOS_TEGRA_IMAGE AND TARGET accel_tegra)
	list(APPEND ACCEL_BACKENDS accel_tegra)
endif()
if(ACCEL_BACKENDS)
	ImageInclude("/system/add-ons/accel" ${ACCEL_BACKENDS})
endif()


set(SYSTEM_LIBS
	root
	be
	web
	game
	glut
	hwaccel
	media2
	opengl
	printcups
	libscan
	prefs
	screensaver
	textencoding
	tracker
	translation
	textencoding
	shared
	vpackage
	localestub
	midi
	midi2
	outputaddon
	vos_x_client
)
ImageInclude("/lib" ${SYSTEM_LIBS})


set(SYSTEM_TRANSLATORS
	AVIFTranslator
	BMPTranslator
	GIFTranslator
	HVIFTranslator
	ICNSTranslator
	ICOTranslator
	JPEGTranslator
	PCXTranslator
	PNGTranslator
	PPMTranslator
	PSDTranslator
	RAWTranslator
	RTFTranslator
	SGITranslator
	STXTTranslator
	TGATranslator
	TIFFTranslator
	WEBPTranslator
	WonderbrushTranslator
)
ImageInclude("/system/add-ons/Translators" ${SYSTEM_TRANSLATORS})


set(TRACKER_ADDONS
	FileType
	IconVader
	OpenTargetFolder
	OpenTerminal
	SendToBluetooth
	ZipOMatic
#	mark_as: needs libmail (not ported); skipped
)
ImageInclude("/system/add-ons/Tracker" ${TRACKER_ADDONS})

set(CATALOG_ADDONS
	plaintext
)
ImageInclude("/system/add-ons/locale/catalogs" ${CATALOG_ADDONS})

# media2 units and the LV2/LADSPA plugin adapter.
set(MEDIA_ADDONS
	equalizer
	plugin_adapter
)
ImageInclude("/system/add-ons/media" ${MEDIA_ADDONS})

set(DECORATORS
	BeDecorator
	FlatDecorator
	MacDecorator
	WinDecorator
)
ImageInclude("/system/add-ons/decorators" ${DECORATORS})

set(CONTROL_LOOKS
	BeControlLook
	FlatControlLook
)
ImageInclude("/system/add-ons/control_look" ${CONTROL_LOOKS})

# Menu label is the file name; the kit loads from .../Screen Savers/<name>.
set(SCREEN_SAVERS
	butterfly
	debugnow
	flurry
	glife
	gravity
	icons
	ifs
	leaves
	MessageSaver
	nebula
	shelf
	simpleclock
	slideshowsaver
	spider
)
ImageInclude("/system/add-ons/Screen Savers" ${SCREEN_SAVERS})


include(${CMAKE_CURRENT_LIST_DIR}/preferences.cmake)


include(${CMAKE_CURRENT_LIST_DIR}/bin.cmake)


# App attrs tarball: each Application/Server/AddOn macro creates a zero-byte
# placeholder at apps_attrs_staging/${name} with BeOS xattrs written by
# resattr -O. Here we arrange them into install paths and tar with --xattrs.
# postinst extracts to a temp dir and applies attrs to the real installed binaries.
set(_FLAT   "${CMAKE_BINARY_DIR}/apps_attrs_staging")
set(_FINAL  "${CMAKE_BINARY_DIR}/apps_attrs_final")
set(_TAR    "${CMAKE_BINARY_DIR}/apps_attrs.tar")

set(_ARRANGE_CMDS
    COMMAND ${CMAKE_COMMAND} -E rm -rf   "${_FINAL}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_FINAL}/system/apps"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_FINAL}/system"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_FINAL}/system/servers"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_FINAL}/system/preferences"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_FINAL}/system/add-ons/Tracker"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_FINAL}/system/add-ons/Translators"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_FINAL}/system/add-ons/VMware"
)

foreach(_app ${SYSTEM_APPS})
    list(APPEND _ARRANGE_CMDS
        COMMAND cp -a "${_FLAT}/${_app}" "${_FINAL}/system/apps/${_app}"
    )
endforeach()

foreach(_app ${SYSTEM_APPS_UNLISTED})
    list(APPEND _ARRANGE_CMDS
        COMMAND cp -a "${_FLAT}/${_app}" "${_FINAL}/system/apps/${_app}"
    )
endforeach()

foreach(_app ${SYSTEM_APPS_PREFS})
    list(APPEND _ARRANGE_CMDS
        COMMAND cp -a "${_FLAT}/${_app}" "${_FINAL}/system/apps/${_app}"
    )
endforeach()

foreach(_app ${DESKBAR_DEMOS_TARGETS})
    list(APPEND _ARRANGE_CMDS
        COMMAND cp -a "${_FLAT}/${_app}" "${_FINAL}/system/apps/${_app}"
    )
endforeach()

foreach(_app ${DESKBAR_APPLETS})
    list(APPEND _ARRANGE_CMDS
        COMMAND cp -a "${_FLAT}/${_app}" "${_FINAL}/system/apps/${_app}"
    )
endforeach()

foreach(_app ${CORE_APPLICATIONS})
    list(APPEND _ARRANGE_CMDS
        COMMAND cp -a "${_FLAT}/${_app}" "${_FINAL}/system/${_app}"
    )
endforeach()

foreach(_server ${SYSTEM_SERVERS})
    list(APPEND _ARRANGE_CMDS
        COMMAND cp -a "${_FLAT}/${_server}" "${_FINAL}/system/servers/${_server}"
    )
endforeach()

# SYSTEM_PREFERENCES_TARGETS and SYSTEM_PREFERENCES are parallel lists:
# targets have cmake-unique names; SYSTEM_PREFERENCES has the installed output names.
# (Deskbar_prefs/Tracker_prefs clash with the app targets of the same name in Jam,
# which uses per-subdirectory scoping — cmake uses a single global target namespace.)
list(LENGTH SYSTEM_PREFERENCES_TARGETS _nprefs)
math(EXPR _nprefs_last "${_nprefs} - 1")
foreach(_i RANGE ${_nprefs_last})
    list(GET SYSTEM_PREFERENCES_TARGETS ${_i} _target)
    list(GET SYSTEM_PREFERENCES         ${_i} _outname)
    list(APPEND _ARRANGE_CMDS
        COMMAND cp -a "${_FLAT}/${_target}" "${_FINAL}/system/preferences/${_outname}"
    )
endforeach()

foreach(_addon ${TRACKER_ADDONS})
    list(APPEND _ARRANGE_CMDS
        COMMAND cp -a "${_FLAT}/${_addon}" "${_FINAL}/system/add-ons/Tracker/${_addon}"
    )
endforeach()

foreach(_translator ${SYSTEM_TRANSLATORS})
    list(APPEND _ARRANGE_CMDS
        COMMAND cp -a "${_FLAT}/${_translator}" "${_FINAL}/system/add-ons/Translators/${_translator}"
    )
endforeach()

list(APPEND _ARRANGE_CMDS
    COMMAND cp -a "${_FLAT}/VMware" "${_FINAL}/system/add-ons/VMware/VMware"
    COMMAND cp -a "${_FLAT}/VMwareStatus" "${_FINAL}/system/add-ons/VMware/VMwareStatus"
)

# The Screenshot app finds its command line helper by signature.
list(APPEND _ARRANGE_CMDS
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_FINAL}/usr/bin"
    COMMAND cp -a "${_FLAT}/screenshot_cli" "${_FINAL}/usr/bin/screenshot"
)

# The welcome page shows the book icon (also on its Desktop link).
# BEOS:ICON is the 'VICN' type code followed by the HVIF data.
file(READ "${CMAKE_SOURCE_DIR}/data/artwork/icons/Misc_Book.hvif" _WELCOME_ICON HEX)
list(APPEND _ARRANGE_CMDS
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_FINAL}/system/data/welcome"
    COMMAND ${CMAKE_COMMAND} -E touch "${_FINAL}/system/data/welcome/index.html"
    COMMAND setfattr -n user.beos.BEOS:ICON -v "0x4e434956${_WELCOME_ICON}"
        "${_FINAL}/system/data/welcome/index.html"
)

# The samples sit in a read-only directory, so Tracker can't store
# the sniffed type; give them one. BEOS:TYPE is 'MIMS' plus the string.
set(_SAMPLE_TYPES
    "C major scale (MIDI).mid=audio/midi"
    "Color bars (VP9).webm=video/webm"
    "Pink noise (FLAC).flac=audio/x-flac"
    "Rising chord (Vorbis).ogg=audio/ogg"
    "Test pattern (H.264).mp4=video/mp4"
    "Tone C5 (MP3).mp3=audio/mpeg"
)
list(APPEND _ARRANGE_CMDS
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_FINAL}/system/data/samples"
)
foreach(_entry ${_SAMPLE_TYPES})
    string(REGEX REPLACE "=.*" "" _file "${_entry}")
    string(REGEX REPLACE ".*=" "" _type "${_entry}")
    string(HEX "${_type}" _type_hex)
    list(APPEND _ARRANGE_CMDS
        COMMAND ${CMAKE_COMMAND} -E touch "${_FINAL}/system/data/samples/${_file}"
        COMMAND setfattr -n user.beos.BEOS:TYPE -v "0x534d494d${_type_hex}00"
            "${_FINAL}/system/data/samples/${_file}"
    )
endforeach()

list(APPEND _ARRANGE_CMDS
    COMMAND tar --xattrs -cf "${_TAR}" -C "${_FINAL}" .
)

add_custom_target(apps_attrs ALL
    ${_ARRANGE_CMDS}
    DEPENDS ${SYSTEM_APPS} ${SYSTEM_APPS_UNLISTED} ${SYSTEM_APPS_PREFS} ${DESKBAR_DEMOS_TARGETS} ${DESKBAR_APPLETS} ${CORE_APPLICATIONS} ${SYSTEM_SERVERS} ${SYSTEM_PREFERENCES_TARGETS} ${TRACKER_ADDONS} ${SYSTEM_TRANSLATORS} VMware VMwareStatus screenshot_cli web
    COMMENT "Packaging app attrs"
    VERBATIM
)

install(FILES "${_TAR}" DESTINATION /usr/share/vos COMPONENT data)


# Tracker "New" templates need BEOS:TYPE xattrs so Tracker's New submenu
# can classify them and pick the right MIME icon. Source files in the tree
# carry no xattrs (git doesn't preserve them); stage + tar with --xattrs.
set(_TPL_SRC    "${CMAKE_SOURCE_DIR}/src/data/settings/tracker_new_templates")
set(_TPL_STAGE  "${CMAKE_BINARY_DIR}/templates_staging")
set(_TPL_TAR    "${CMAKE_BINARY_DIR}/templates_attrs.tar")

# Template -> BEOS:TYPE mapping. SMIM prefix is the B_MIME_STRING_TYPE
# type code (see Haiku's TypeConstants.h).
set(_TPL_NAMES        "C++ header" "C++ source" "Makefile" "Person"          "text file")
set(_TPL_MIME_TYPES   "text/x-source-code"
                      "text/x-source-code"
                      "text/x-makefile"
                      "application/x-person"
                      "text/plain")

set(_TPL_CMDS
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${_TPL_STAGE}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_TPL_STAGE}"
)
list(LENGTH _TPL_NAMES _ntpl)
math(EXPR _ntpl_last "${_ntpl} - 1")
foreach(_i RANGE ${_ntpl_last})
    list(GET _TPL_NAMES      ${_i} _name)
    list(GET _TPL_MIME_TYPES ${_i} _mime)
    string(HEX "${_mime}" _mime_hex)
    list(APPEND _TPL_CMDS
        COMMAND ${CMAKE_COMMAND} -E copy "${_TPL_SRC}/${_name}" "${_TPL_STAGE}/${_name}"
        COMMAND setfattr -n user.beos.BEOS:TYPE -v "0x534d494d${_mime_hex}00" "${_TPL_STAGE}/${_name}"
    )
endforeach()
list(APPEND _TPL_CMDS
    COMMAND tar --xattrs -cf "${_TPL_TAR}" -C "${_TPL_STAGE}" .
)

add_custom_target(templates_attrs ALL
    ${_TPL_CMDS}
    COMMENT "Packaging Tracker template attrs"
)

install(FILES "${_TPL_TAR}" DESTINATION /usr/share/vos COMPONENT data)
