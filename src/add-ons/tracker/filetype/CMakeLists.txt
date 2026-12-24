TrackerAddOn(
	FileType SHARED

	SOURCES
	FileType.cpp

	LIBS be tracker

	RDEF FileType.rdef
)

UsePrivateHeaders(FileType tracker shared interface storage support)
