# vmtoolsd plugin for drag and drop from a VMware host. The protocol code is
# the one of open-vm-tools (LGPL 2.1), downloaded at configure time.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64")
	set(_vmware_dnd_default ON)
else()
	set(_vmware_dnd_default OFF)
endif()
option(VITRUVIAN_VMWARE_DND "Build the VMware drag and drop plugin"
	${_vmware_dnd_default})
if(NOT VITRUVIAN_VMWARE_DND)
	return()
endif()

include(FetchContent)
# SOURCE_SUBDIR names no directory, so nothing of theirs is configured.
FetchContent_Declare(open_vm_tools
	URL https://github.com/vmware/open-vm-tools/archive/ec3aeb7d90dcbb04604110f1c7a0ee60c7061cb0.tar.gz
	URL_HASH SHA256=948987d523b625e580db44c98811a827f398f7a8a5792555f04acad2184fa06a
	DOWNLOAD_EXTRACT_TIMESTAMP FALSE
	SOURCE_SUBDIR none)
FetchContent_MakeAvailable(open_vm_tools)

find_package(PkgConfig REQUIRED)
pkg_check_modules(VMWARE_DND REQUIRED glib-2.0 sigc++-2.0 libtirpc)
# The open-vm-tools package ships only the versioned names.
find_library(VMTOOLS_LIBRARY NAMES vmtools libvmtools.so.0 REQUIRED)
find_library(HGFS_LIBRARY NAMES hgfs libhgfs.so.0 REQUIRED)

set(_ovt "${open_vm_tools_SOURCE_DIR}/open-vm-tools")
set(_dndcp "${_ovt}/services/plugins/dndcp")

add_library(dndcpVos MODULE
	VosDnDPlugin.cpp

	${_dndcp}/dnd/dndClipboard.c
	${_dndcp}/dnd/dndCommon.c
	${_dndcp}/dnd/dndCPMsgV4.c
	${_dndcp}/dnd/dndLinux.c
	${_dndcp}/dnd/dndMsg.c
	${_dndcp}/dndGuestBase/dndFileList.cc
	${_dndcp}/dndGuestBase/dndRpcV3.cc
	${_dndcp}/dndGuestBase/guestDnDCPMgr.cc
	${_dndcp}/dndGuestBase/guestDnDDest.cc
	${_dndcp}/dndGuestBase/guestDnDSrc.cc
	${_dndcp}/dndGuestBase/guestDnDMgr.cc
	${_dndcp}/dndGuestBase/guestFileTransfer.cc
	${_dndcp}/dndGuest/copyPasteRpcV3.cc
	${_dndcp}/dndGuest/copyPasteRpcV4.cc
	${_dndcp}/dndGuest/guestCopyPasteDest.cc
	${_dndcp}/dndGuest/guestCopyPasteMgr.cc
	${_dndcp}/dndGuest/guestCopyPasteSrc.cc
	${_dndcp}/dndGuest/dndRpcV4.cc
	${_dndcp}/dndGuest/fileTransferRpcV4.cc
	${_dndcp}/dndGuest/rpcV3Util.cpp
	${_dndcp}/dndGuest/rpcV4Util.cpp
	${_dndcp}/dndGuest/dndCPTransportGuestRpc.cpp
	${_dndcp}/dndGuest/vmGuestDnDCPMgr.cc
	${_dndcp}/dndGuest/vmGuestDnDMgr.cc
	${_dndcp}/dndGuest/vmGuestDnDSrc.cc
	${_dndcp}/dndGuest/vmGuestFileTransfer.cc
)

target_include_directories(dndcpVos BEFORE PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}
	${_ovt}/lib/include
	${_ovt}/include
	${_dndcp}/dnd
	${_dndcp}/dndGuest
	${_dndcp}/dndGuestBase
	${_dndcp}/stringxx
	${_dndcp}
	${VMWARE_DND_INCLUDE_DIRS})
# StagedFiles.h needs std::filesystem.
set_target_properties(dndcpVos PROPERTIES CXX_STANDARD 17)
target_compile_definitions(dndcpVos PRIVATE
	DND_VM VMX86_TOOLS USING_AUTOCONF=1 VMTOOLS_USE_GLIB)
# Third-party code: its warnings are not ours to fix.
target_compile_options(dndcpVos PRIVATE -w)
target_link_libraries(dndcpVos PRIVATE
	${VMTOOLS_LIBRARY} ${HGFS_LIBRARY} ${VMWARE_DND_LIBRARIES})
# A missing symbol would otherwise only show when vmtoolsd loads the plugin.
target_link_options(dndcpVos PRIVATE -Wl,--no-undefined)

install(TARGETS dndcpVos
	LIBRARY DESTINATION /usr/lib/x86_64-linux-gnu/open-vm-tools/plugins/vmusr
	COMPONENT runtime)
