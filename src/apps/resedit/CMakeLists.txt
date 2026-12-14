Application(ResEdit
	SOURCES
	App.cpp
	BitmapView.cpp
	ImageEditor.cpp
	InlineEditor.cpp
	MiscEditors.cpp
	NumberEditors.cpp
	PreviewColumn.cpp
	ResFields.cpp
	ResListView.cpp
	ResourceData.cpp
	ResourceRoster.cpp
	ResView.cpp
	ResWindow.cpp
	LIBS tracker translation localestub
	RDEF ResEdit.rdef
)
UsePrivateHeaders(ResEdit shared interface)
DoCatalogs("x-vnd.vos-ResEdit" apps/resedit)
