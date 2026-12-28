 #  Copyright 2019-2026, Dario Casalinuovo. All rights reserved.
 #  Distributed under the terms of the LGPL License.

include(CMakeParseArguments)

include(build/defs.cmake)
include(build/deps.cmake)
include(build/headers.cmake)

# Normalize BUILDTOOLS_DIR to an absolute path once at the entry point so
# every downstream macro/function can use ${BUILDTOOLS_DIR}/… directly
# without per-callsite IS_ABSOLUTE() guards.  The configure script passes
# paths relative to the build directory, so resolve against CMAKE_BINARY_DIR.
if(BUILDTOOLS_DIR AND NOT IS_ABSOLUTE "${BUILDTOOLS_DIR}")
	get_filename_component(BUILDTOOLS_DIR
		"${CMAKE_BINARY_DIR}/${BUILDTOOLS_DIR}" ABSOLUTE)
endif()

# Program interpreter path for RunnableAddOn (a .so that is also execve-able).
if(NOT DEFINED VOS_DYNAMIC_LINKER)
	execute_process(
		COMMAND ${CMAKE_C_COMPILER} -dumpmachine
		OUTPUT_VARIABLE _vos_triple OUTPUT_STRIP_TRAILING_WHITESPACE)
	if(_vos_triple STREQUAL "x86_64-linux-gnu")
		set(VOS_DYNAMIC_LINKER "/lib64/ld-linux-x86-64.so.2")
	elseif(_vos_triple STREQUAL "aarch64-linux-gnu")
		set(VOS_DYNAMIC_LINKER "/lib/ld-linux-aarch64.so.1")
	elseif(_vos_triple STREQUAL "riscv64-linux-gnu")
		set(VOS_DYNAMIC_LINKER "/lib/ld-linux-riscv64-lp64d.so.1")
	else()
		message(FATAL_ERROR "RunnableAddOn: unknown interpreter for ${_vos_triple}")
	endif()
endif()

# An explicit .interp section makes ld emit PT_INTERP for a -shared link (which
# -Wl,--dynamic-linker does not); same trick glibc uses to make libc.so.6 runnable.
set(VOS_RUNNABLE_INTERP_S "${CMAKE_BINARY_DIR}/runnable_addon_interp.S")
# The GNU-stack note keeps the object from asking for an executable stack:
# without it older binutils mark the whole link RWE, and glibc 2.41 refuses
# to dlopen such an object, so Deskbar could not load these add-ons.
file(WRITE "${VOS_RUNNABLE_INTERP_S}"
	".section .interp,\"a\"\n.asciz \"${VOS_DYNAMIC_LINKER}\"\n"
	".section .note.GNU-stack,\"\",%progbits\n")
# Pre-assemble to an object (the project enables only C/CXX, not ASM).
set(VOS_RUNNABLE_INTERP_O "${CMAKE_BINARY_DIR}/runnable_addon_interp.o")
execute_process(
	COMMAND ${CMAKE_C_COMPILER} -c "${VOS_RUNNABLE_INTERP_S}"
		-o "${VOS_RUNNABLE_INTERP_O}"
	RESULT_VARIABLE _vos_interp_rc)
if(NOT _vos_interp_rc EQUAL 0)
	message(FATAL_ERROR "RunnableAddOn: failed to assemble .interp object")
endif()

# TODO: Implement EnableWError( target )
# TODO: Add possibility to set compiler defs for a target
# TODO: Document macros

function( DoCatalogs signature subdir )
	set( _catalogs_src "${CMAKE_SOURCE_DIR}/data/catalogs/${subdir}" )
	if( NOT EXISTS "${_catalogs_src}" )
		return()
	endif()

	file( GLOB _catkeys_files "${_catalogs_src}/*.catkeys" )
	list( LENGTH _catkeys_files _catkeys_count )
	if( _catkeys_count EQUAL 0 )
		return()
	endif()

	set( _catalog_dir "${CMAKE_BINARY_DIR}/catalogs/${signature}" )
	if( BUILDTOOLS_DIR )
		set( _linkcatkeys "${BUILDTOOLS_DIR}/src/tools/locale/linkcatkeys" )
	else()
		# Self-hosting on Vitruvian: use the linkcatkeys installed system-wide.
		set( _linkcatkeys "linkcatkeys" )
	endif()

	foreach( _catkeys ${_catkeys_files} )
		get_filename_component( _lang ${_catkeys} NAME_WE )
		set( _catalog_output "${_catalog_dir}/${_lang}.catalog" )

		add_custom_command(
			OUTPUT "${_catalog_output}"
			COMMAND ${CMAKE_COMMAND} -E make_directory "${_catalog_dir}"
			COMMAND "${_linkcatkeys}" -s "${signature}" -l "${_lang}" -tf -o "${_catalog_output}" "${_catkeys}"
			DEPENDS "${_linkcatkeys}" "${_catkeys}"
			COMMENT "Building catalog ${signature}/${_lang}"
		)

		list( APPEND _catalog_outputs "${_catalog_output}" )
	endforeach()

	add_custom_target( catalogs_${signature} ALL DEPENDS ${_catalog_outputs} )

	install( DIRECTORY "${_catalog_dir}/"
		DESTINATION "/system/data/locale/catalogs/${signature}"
		COMPONENT data
		FILES_MATCHING PATTERN "*.catalog"
	)
endfunction()

# Compile a single .rdef to a .rsrc file (POST_BUILD), and record the output
# path in the target property RDEF_RSRC_FILES so LinkRdefs can embed them all
# in one xres call.
function( CompileRdef target rdef_file )
	cmake_parse_arguments(_ARG "STAGING" "" "" ${ARGN})

	set(_src    "${CMAKE_CURRENT_SOURCE_DIR}/${rdef_file}")
	set(_pp     "${CMAKE_CURRENT_BINARY_DIR}/${rdef_file}.pp")
	set(_rsrc   "${CMAKE_CURRENT_BINARY_DIR}/${rdef_file}.rsrc")
	if(BUILDTOOLS_DIR)
		set(_rc "${BUILDTOOLS_DIR}/src/bin/rc/rc")
	else()
		set(_rc "rc")
	endif()

	if(NOT EXISTS "${_src}")
		message(FATAL_ERROR "${_src} not found")
	endif()

	# Haiku's jam runs cpp on .rdef files before rc; mirror that so rdefs
	# can use #ifdef HAIKU_TARGET_PLATFORM_HAIKU etc.
	# TODO maybe we should clean that
	add_custom_command(TARGET ${target} POST_BUILD
		COMMENT "Compiling rdef ${rdef_file}"
		COMMAND "${CMAKE_C_COMPILER}" -E -x c -DHAIKU_TARGET_PLATFORM_HAIKU
			-D__VOS__ -P "${_src}" -o "${_pp}"
		COMMAND "${_rc}" "${_pp}" -o "${_rsrc}"
	)

	# An rdef edit relinks, so the resources are embedded again.
	set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${_src}")

	# Accumulate rsrc paths and the staging flag on the target.
	set_property(TARGET ${target} APPEND PROPERTY RDEF_RSRC_FILES "${_rsrc}")
	if(_ARG_STAGING)
		set_property(TARGET ${target} PROPERTY RDEF_STAGING TRUE)
	endif()

	set_property(DIRECTORY APPEND PROPERTY ADDITIONAL_CLEAN_FILES "${_rsrc}")
endfunction()

# Embed all accumulated .rsrc files into the binary in a single xres call.
# Must be called after all CompileRdef() calls for a given target.
function( LinkRdefs target )
	set(_bin    "$<TARGET_FILE:${target}>")
	if(BUILDTOOLS_DIR)
		set(_xres   "${BUILDTOOLS_DIR}/src/bin/xres")
		set(_rsattr "${BUILDTOOLS_DIR}/src/bin/resattr")
	else()
		set(_xres   "xres")
		set(_rsattr "resattr")
	endif()

	get_property(_rsrc_files TARGET ${target} PROPERTY RDEF_RSRC_FILES)
	get_property(_staging    TARGET ${target} PROPERTY RDEF_STAGING)

	# attrs-staging placeholder for apps_attrs (build/profiles/base.cmake);
	# must run BEFORE the no-rsrcs early return below.
	if(_staging)
		string(HEX "application/x-vnd.Be-elfexecutable" _elf_type_hex)
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/apps_attrs_staging"
			COMMAND ${CMAKE_COMMAND} -E rm -f           "${CMAKE_BINARY_DIR}/apps_attrs_staging/${target}"
			COMMAND ${CMAKE_COMMAND} -E touch           "${CMAKE_BINARY_DIR}/apps_attrs_staging/${target}"
			COMMAND setfattr -n user.beos.BEOS:TYPE -v "0x534d494d${_elf_type_hex}00"
				"${CMAKE_BINARY_DIR}/apps_attrs_staging/${target}"
		)
	endif()

	if(NOT _rsrc_files)
		return()
	endif()

	add_custom_command(TARGET ${target} POST_BUILD
		COMMENT "Embedding resources into ${target}"
		COMMAND "${_xres}" -o "${_bin}" ${_rsrc_files}
	)

	foreach(_rsrc IN LISTS _rsrc_files)
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND "${_rsattr}" -m -O -o "${_bin}" "${_rsrc}"
		)
	endforeach()

	if(_staging)
		foreach(_rsrc IN LISTS _rsrc_files)
			add_custom_command(TARGET ${target} POST_BUILD
				COMMAND "${_rsattr}" -m -O -o "${CMAKE_BINARY_DIR}/apps_attrs_staging/${target}" "${_rsrc}"
			)
		endforeach()
	endif()
endfunction()

# Usage:
# Application(
# 	{targetname}
#	LIBS
#	{libslist}
#	INCLUDES
#	{includesList}
# )
#
# TODO: translators under src/add-ons/translators/ build as SHARED add-ons only
# and lose their config GUI. Flip them to RunnableAddOn to restore dual-mode.

macro( Application name )

	set( _OPTIONS_ARGS )
	set( _ONE_VALUE_ARGS )
	set( _MULTI_VALUE_ARGS SOURCES LIBS INCLUDES RDEF )

	cmake_parse_arguments( _APPLICATION "${_OPTIONS_ARGS}" "${_ONE_VALUE_ARGS}" "${_MULTI_VALUE_ARGS}" ${ARGN} )

	if( _APPLICATION_SOURCES )
		add_executable(${name} ${_APPLICATION_SOURCES})
	else()
		message( FATAL_ERROR "APPLICATION: 'SOURCES' argument required." )
	endif()

	list (INSERT _APPLICATION_LIBS 0 be)
	list (INSERT _APPLICATION_LIBS 0 root)
	target_link_libraries(${name} PUBLIC ${_APPLICATION_LIBS})
	# Keep libroot in DT_NEEDED, ahead of libc, for its strerror.
	target_link_options(${name} PRIVATE -Wl,--no-as-needed)

	# Add current dir headers
	list (APPEND _APPLICATION_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})
	target_include_directories(${name} PRIVATE ${_APPLICATION_INCLUDES})

	set_target_properties(${name} PROPERTIES COMPILE_FLAGS "-include LinuxBuildCompatibility.h")

	foreach( RDEF_FILE ${_APPLICATION_RDEF} )
		CompileRdef(${name} ${RDEF_FILE} STAGING)
	endforeach()
	# Ship-invariant: every Application stages an attrs placeholder, even
	# without RDEF (build/profiles/base.cmake cp's it for listed apps).
	set_property(TARGET ${name} PROPERTY RDEF_STAGING TRUE)
	LinkRdefs(${name})
endmacro()

macro( Server name )

	set( _OPTIONS_ARGS )
	set( _ONE_VALUE_ARGS )
	set( _MULTI_VALUE_ARGS SOURCES LIBS INCLUDES RDEF )

	cmake_parse_arguments( _SERVER "${_OPTIONS_ARGS}" "${_ONE_VALUE_ARGS}" "${_MULTI_VALUE_ARGS}" ${ARGN} )

	add_executable(${name} ${_SERVER_SOURCES})

	list (INSERT _SERVER_LIBS 0 be)
	list (INSERT _SERVER_LIBS 0 root)
	target_link_libraries(${name} PUBLIC ${_SERVER_LIBS})
	# Same DT_NEEDED rule as Application.
	target_link_options(${name} PRIVATE -Wl,--no-as-needed)

	list (APPEND _SERVER_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})
	target_include_directories(${name} PRIVATE ${_SERVER_INCLUDES})

	set_target_properties(${name} PROPERTIES COMPILE_FLAGS "-include LinuxBuildCompatibility.h")

	foreach( RDEF_FILE ${_SERVER_RDEF} )
		CompileRdef(${name} ${RDEF_FILE} STAGING)
	endforeach()
	# Every server stages an attrs placeholder, like Application.
	set_property(TARGET ${name} PROPERTY RDEF_STAGING TRUE)
	LinkRdefs(${name})
endmacro()

macro( AddOn name type )

	set( _OPTIONS_ARGS )
	set( _ONE_VALUE_ARGS )
	set( _MULTI_VALUE_ARGS SOURCES LIBS INCLUDES RDEF )

	cmake_parse_arguments( _ADDON "${_OPTIONS_ARGS}" "${_ONE_VALUE_ARGS}" "${_MULTI_VALUE_ARGS}" ${ARGN} )

	add_library(${name} ${type} ${_ADDON_SOURCES})

	target_link_libraries(${name} PRIVATE ${_ADDON_LIBS})

	# Add current dir headers
	list ( APPEND _ADDON_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR} )
	target_include_directories(${name} PRIVATE ${_ADDON_INCLUDES})

	# -fvisibility-inlines-hidden: keep inline/template instantiations add-on-local
	# so they don't collide with same-named symbols exported by libbe.so.
	# The flag is C++-only; passing it to C sources makes cc1 warn.
	target_compile_options(${name} PRIVATE
		-include LinuxBuildCompatibility.h
		"$<$<COMPILE_LANGUAGE:CXX>:-fvisibility-inlines-hidden>")

	foreach( RDEF_FILE ${_ADDON_RDEF} )
		CompileRdef(${name} ${RDEF_FILE} STAGING)
	endforeach()
	LinkRdefs(${name})
endmacro()

# Bare output name (no "lib" prefix, no ".so" suffix) — Tracker's
# add-on menu and BTranslatorRoster enumerate by directory walk and use
# the filename as the menu label.
macro( TrackerAddOn name )
	AddOn(${name} ${ARGN})
	set_target_properties(${name} PROPERTIES PREFIX "" SUFFIX "")
endmacro()

# A .so that is dlopen-able as an add-on and ALSO execve-able (PT_INTERP + _start
# -> main()).
macro( RunnableAddOn name )
	AddOn(${name} SHARED ${ARGN})

	# Auto-link be+root like Application (plain AddOn does not); --no-undefined
	# turns any missing symbol into a link error instead of a runtime crash.
	target_link_libraries(${name} PUBLIC be root)
	target_link_options(${name} PRIVATE "-Wl,--no-undefined")

	set_target_properties(${name} PROPERTIES PREFIX "" SUFFIX "")

	# riscv64: _start references __global_pointer$; a -shared link defines it
	# only when a small-data section exists, and --no-undefined then rejects
	# the reference ("undefined reference to __global_pointer$"). PIC code
	# addresses through pc-relative forms and never reads the gp register, so
	# defining it to 0 is safe. Verified against the trixie cross toolchain
	# 2026-09-17: --no-undefined fails without the defsym, links with it.
	# Set BEFORE target_link_options uses it below.
	if(_vos_triple STREQUAL "riscv64-linux-gnu")
		set(VOS_RUNNABLE_GP_DEF "-Wl,--defsym=__global_pointer$=0")
	endif()
	target_link_options(${name} PRIVATE
		"-Wl,-e,_start"                                # entry -> CRT _start
		"-nostartfiles"                                # we add Scrt1.o ourselves
		"-Wl,-z,noexecstack"                           # must stay dlopen-able
		${VOS_RUNNABLE_GP_DEF}                         # riscv64 only, see above
		)
	# Stock PIE CRT: Scrt1.o provides _start -> __libc_start_main(main,...);
	# crti/crtn re-added because -nostartfiles dropped them.
	execute_process(COMMAND ${CMAKE_C_COMPILER} -print-file-name=Scrt1.o
		OUTPUT_VARIABLE _vos_scrt1 OUTPUT_STRIP_TRAILING_WHITESPACE)
	# riscv64: recent glibc Scrt1.o carries .preinit_array(+.rela), which ld
	# refuses inside a -shared link ("nonrepresentable section on output");
	# amd64/arm64 CRTs have no such section. Strip both into a copy — nothing
	# in these add-ons uses preinit constructors. Verified 2026-09-16 by
	# linking a test DSO both ways with the trixie riscv64 cross toolchain.
	if(_vos_triple STREQUAL "" )
		execute_process(COMMAND ${CMAKE_C_COMPILER} -dumpmachine
			OUTPUT_VARIABLE _vos_triple OUTPUT_STRIP_TRAILING_WHITESPACE)
	endif()
	if(_vos_triple STREQUAL "riscv64-linux-gnu")
		find_program(VOS_RISCV64_OBJCOPY riscv64-linux-gnu-objcopy REQUIRED)
		set(VOS_SCRT1_NOPI "${CMAKE_BINARY_DIR}/Scrt1.nopreinit.o")
		execute_process(
			COMMAND ${VOS_RISCV64_OBJCOPY}
				-R .preinit_array -R .rela.preinit_array
				"${_vos_scrt1}" "${VOS_SCRT1_NOPI}"
			RESULT_VARIABLE _vos_nopi_rc)
		if(NOT _vos_nopi_rc EQUAL 0)
			message(FATAL_ERROR "RunnableAddOn: failed to strip .preinit_array from Scrt1.o")
		endif()
		set(_vos_scrt1 "${VOS_SCRT1_NOPI}")
	endif()
	execute_process(COMMAND ${CMAKE_C_COMPILER} -print-file-name=crti.o
		OUTPUT_VARIABLE _vos_crti OUTPUT_STRIP_TRAILING_WHITESPACE)
	execute_process(COMMAND ${CMAKE_C_COMPILER} -print-file-name=crtn.o
		OUTPUT_VARIABLE _vos_crtn OUTPUT_STRIP_TRAILING_WHITESPACE)
	# crtbeginS.o/crtendS.o (the -shared CRT bookends, also dropped by
	# -nostartfiles) define __dso_handle, needed by static-local dtors.
	execute_process(COMMAND ${CMAKE_C_COMPILER} -print-file-name=crtbeginS.o
		OUTPUT_VARIABLE _vos_crtbeginS OUTPUT_STRIP_TRAILING_WHITESPACE)
	execute_process(COMMAND ${CMAKE_C_COMPILER} -print-file-name=crtendS.o
		OUTPUT_VARIABLE _vos_crtendS OUTPUT_STRIP_TRAILING_WHITESPACE)
	target_link_options(${name} PRIVATE
		"${VOS_RUNNABLE_INTERP_O}"                     # .interp -> PT_INTERP
		"${_vos_crti}" "${_vos_scrt1}" "${_vos_crtbeginS}"
		"${_vos_crtendS}" "${_vos_crtn}")

	# double-clickable / execve-able on disk
	set_target_properties(${name} PROPERTIES
		LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endmacro()

# Translators that define main() are built runnable so a double-click opens
# their settings window; the others stay plain add-ons.
macro( TranslatorAddOn name )
	cmake_parse_arguments( _TRANS "" "" "SOURCES;LIBS;INCLUDES;RDEF" ${ARGN} )
	set( _trans_has_main FALSE )
	foreach( _trans_src ${_TRANS_SOURCES} )
		file( READ "${CMAKE_CURRENT_SOURCE_DIR}/${_trans_src}" _trans_text )
		if( _trans_text MATCHES "\n(int[ \t]+)?main[ \t]*\\(" )
			set( _trans_has_main TRUE )
		endif()
	endforeach()
	if( _trans_has_main )
		set( _trans_args ${ARGN} )
		list( REMOVE_ITEM _trans_args SHARED )
		RunnableAddOn(${name} ${_trans_args})
	else()
		AddOn(${name} ${ARGN})
	endif()
	set_target_properties(${name} PROPERTIES PREFIX "" SUFFIX "")
endmacro()

macro( Test name )

	set( _OPTIONS_ARGS )
	set( _ONE_VALUE_ARGS )
	set( _MULTI_VALUE_ARGS SOURCES LIBS INCLUDES RDEF )

	cmake_parse_arguments( _TEST "${_OPTIONS_ARGS}" "${_ONE_VALUE_ARGS}" "${_MULTI_VALUE_ARGS}" ${ARGN} )

	# TODO support for resources (rdef)

	if( _TEST_SOURCES )
		if (NOT "${name}" STREQUAL "GLOBAL")
			add_executable(${name} ${_TEST_SOURCES})
		endif()
	else()
		message( FATAL_ERROR "TEST: 'SOURCES' argument required." )
	endif()

	list (INSERT _TEST_LIBS 0 be)
	list (INSERT _TEST_LIBS 0 root)
	target_link_libraries(${name} PUBLIC ${_TEST_LIBS})

	# Add current dir headers
	list (APPEND _TEST_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})
	target_include_directories(${name} PRIVATE ${_TEST_INCLUDES})

	set_target_properties(${name} PROPERTIES COMPILE_FLAGS "-include LinuxBuildCompatibility.h")

	foreach( RDEF_FILE ${_TEST_RDEF} )
		CompileRdef(${name} ${RDEF_FILE})
	endforeach()
	LinkRdefs(${name})
endmacro()

function( UsePrivateHeaders target )
	set(_private_headers
		app
		add-ons/input_server/
		binary_compatibility
		graphics
		graphics/common
		graphics/vesa
		input
		interface
		kernel
		libroot
		libroot2
		locale
		media2
		mount
		notification
		print
		runtime_loader
		scan
		shared
		storage
		storage/mime
		storage/sniffer
		support
		system
		textencoding
		tracker
		net
		screen_saver
		preferences
	)

	foreach(arg IN LISTS ARGN)
		if ("${arg}" IN_LIST _private_headers)
			if("${target}" STREQUAL "GLOBAL")
				include_directories("${PROJECT_SOURCE_DIR}/headers/private/${arg}/")
			else()
				target_include_directories(
					${target}
					PRIVATE
					"${PROJECT_SOURCE_DIR}/headers/private/${arg}/"
				)
			endif()
			#message(STATUS "\n ${target} ${arg} \n")
		endif()
	endforeach()
	if(NOT "${target}" STREQUAL "GLOBAL")
		target_include_directories(
			${target}
			PRIVATE
			"${PROJECT_SOURCE_DIR}/headers/private/"
		)
	endif()
endfunction()

# TODO we can probably merge the buildtools-mode functions with the normal
# ones.
function( UsePrivateBuildHeaders target )
	set(_private_headers
		app
		add-ons/input_server/
		binary_compatibility
		graphics
		graphics/common
		graphics/vesa
		input
		interface
		kernel
		libroot
		libroot2
		locale
		mount
		notification
		print
		runtime_loader
		shared
		storage
		storage/mime
		storage/sniffer
		support
		system
		textencoding
		tracker
		net
		screen_saver
		preferences
	)

	foreach(arg IN LISTS ARGN)
		if ("${arg}" IN_LIST _private_headers)
			if("${target}" STREQUAL "GLOBAL")
				include_directories("${PROJECT_SOURCE_DIR}/headers/build/private/${arg}/")
			else()
				target_include_directories(
					${target}
					PRIVATE
					"${PROJECT_SOURCE_DIR}/headers/build/private/${arg}/"
				)
			endif()
			#message(STATUS "\n ${target} ${arg} \n")
		endif()
	endforeach()
	if(NOT "${target}" STREQUAL "GLOBAL")
		target_include_directories(
			${target}
			PRIVATE
			"${PROJECT_SOURCE_DIR}/headers/build/private/"
		)
	endif()
endfunction()

macro( BuildModeApplication name )
	set( _OPTIONS_ARGS )
	set( _ONE_VALUE_ARGS )
	set( _MULTI_VALUE_ARGS SOURCES LIBS INCLUDES RDEF )

	cmake_parse_arguments( _APPLICATION "${_OPTIONS_ARGS}" "${_ONE_VALUE_ARGS}" "${_MULTI_VALUE_ARGS}" ${ARGN} )

	if( _APPLICATION_SOURCES )
		add_executable(${name} ${_APPLICATION_SOURCES})
	else()
		message( FATAL_ERROR "APPLICATION: 'SOURCES' argument required." )
	endif()

	list (INSERT _APPLICATION_LIBS 0 be_build)
	list (INSERT _APPLICATION_LIBS 0 root_build)
	target_link_libraries(${name} PUBLIC ${_APPLICATION_LIBS})

	# Add current dir headers
	list (APPEND _APPLICATION_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})
	target_include_directories(${name} PRIVATE ${_APPLICATION_INCLUDES})

	set_target_properties(${name} PROPERTIES COMPILE_FLAGS "-include LinuxBuildCompatibility.h")

	# I suppose RDEFs are not needed here, but in case feel free to add it.
endmacro()
