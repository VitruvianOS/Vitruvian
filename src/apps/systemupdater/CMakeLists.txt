# The apt layer is compiled in from ../packagemanager, as Store does.
Application(SystemUpdater
	SOURCES
	SystemUpdater.cpp
	SystemUpdaterWindow.cpp
	UpdateWorker.cpp
	../packagemanager/AptBackend.cpp
	../packagemanager/PackageErrors.cpp
	../packagemanager/SystemUpdates.cpp
	LIBS be shared localestub vpackage apt-pkg
	RDEF SystemUpdater.rdef
)
UsePrivateHeaders(SystemUpdater app interface shared storage)
target_include_directories(SystemUpdater PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/../packagemanager
)
DoCatalogs("x-vnd.vos-SystemUpdater" apps/systemupdater)
