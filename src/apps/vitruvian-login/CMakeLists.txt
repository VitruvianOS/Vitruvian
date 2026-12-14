Application(vitruvian-login
	SOURCES
	vitruvian-login.cpp
	LIBS shared localestub
)
UsePrivateHeaders(vitruvian-login app interface system kernel shared)
DoCatalogs("x-vnd.vos-login" apps/vitruvian-login)
