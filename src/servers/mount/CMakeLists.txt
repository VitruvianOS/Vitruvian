Server(
	mount_server

	SOURCES
	AutoMounter.cpp

	INCLUDES
	LIBS tracker localestub systemd
	RDEF mount_server.rdef
)

Server(
	janus_mount

	SOURCES
	MountDaemon.cpp

	LIBS systemd
)

UsePrivateHeaders(mount_server app mount shared storage system)
UsePrivateHeaders(janus_mount app mount shared storage system)
DoCatalogs("x-vnd.vos-mount_server" servers/mount)
