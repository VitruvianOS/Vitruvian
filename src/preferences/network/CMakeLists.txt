Application(Network
	SOURCES
	Network.cpp
	NetworkWindow.cpp
	InterfaceDetailView.cpp
	JoinWiFiWindow.cpp
	MobileBroadbandView.cpp
	StaticIPView.cpp
	IPAddressControl.cpp
	NetworkHotspotSettings.cpp
	ProxyView.cpp
	ProxySettings.cpp
	LIBS be shared localestub tracker
	RDEF Network.rdef
)

UsePrivateHeaders(Network policy)

target_include_directories(Network PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_SOURCE_DIR}/src/kits/network/libnetapi
	${CMAKE_SOURCE_DIR}/src/kits/telephony/libtelephony
)
DoCatalogs("x-vnd.vos-Network" preferences/network)