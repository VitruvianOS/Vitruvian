Application(Coder
	SOURCES
	CoderApp.cpp
	CoderWindow.cpp
	ConversationView.cpp
	JunoClient.cpp
	LIBS shared tracker localestub
	RDEF Coder.rdef
)

UsePrivateHeaders(Coder shared)
DoCatalogs("x-vnd.vos-Coder" apps/coder)
