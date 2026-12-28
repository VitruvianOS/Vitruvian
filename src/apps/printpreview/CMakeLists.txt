Application(PrintPreview
	SOURCES
		PrintPreviewApp.cpp
		PrintPreviewWindow.cpp
		SpoolFile.cpp
	LIBS be printcups localestub
	INCLUDES ${CMAKE_SOURCE_DIR}/src/libs/printcups
	RDEF PrintPreview.rdef
)
UsePrivateHeaders(PrintPreview print interface support)
DoCatalogs("x-vnd.vos-PrintPreview" apps/printpreview)
