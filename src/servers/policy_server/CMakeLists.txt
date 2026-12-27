find_package(PkgConfig REQUIRED)
pkg_check_modules(SYSTEMD REQUIRED IMPORTED_TARGET libsystemd)

Application(policy_server

	SOURCES
	policy_server.cpp
	../../apps/vos-polkit-grant-helper/grant_store.cpp

	LIBS be shared localestub ${SYSTEMD_LIBRARIES}

	RDEF policy_server.rdef
)

target_include_directories(policy_server PRIVATE
	${SYSTEMD_INCLUDE_DIRS}
	${CMAKE_CURRENT_SOURCE_DIR}/../../apps/vos-polkit-grant-helper
)
UsePrivateHeaders(policy_server app shared)
DoCatalogs("x-vnd.vos-policy_server" servers/policy_server)
