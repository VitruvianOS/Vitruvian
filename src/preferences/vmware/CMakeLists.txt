# A runnable add-on, so that Deskbar can load its tray icon from it. Installed
# outside /system/preferences: vos-vmware-menu links it there under VMware.
RunnableAddOn(VMware
	SOURCES
	VMware.cpp
	VMwareTray.cpp
	LIBS tracker localestub
	RDEF VMware.rdef
)

target_include_directories(VMware PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_SOURCE_DIR}/src/servers/vmware_clipboard
)
UsePrivateHeaders(VMware interface shared)

# The entry under "Desktop applets", linked there under VMware only.
Application(VMwareStatus
	SOURCES
	VMwareStatus.cpp
	RDEF VMwareStatus.rdef
)

target_include_directories(VMwareStatus PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_SOURCE_DIR}/src/servers/vmware_clipboard
)
UsePrivateHeaders(VMwareStatus interface)
