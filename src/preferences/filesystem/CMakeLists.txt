Application(Filesystem
	SOURCES
	Filesystem.cpp
	FilesystemView.cpp
	FilesystemWindow.cpp
	FsCapabilityTable.cpp
	LIBS be shared localestub
	RDEF Filesystem.rdef
)

UsePrivateHeaders(Filesystem policy shared storage)
