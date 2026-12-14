# Uses Tracker's RegExp, not the shared one: the include path is target-local.
Application(collectcatkeys
	SOURCES
	../../tools/locale/collectcatkeys.cpp
	../../kits/tracker/RegExp.cpp
	../../tools/locale/PlainTextCatalog.cpp
	LIBS localestub
)

# linkcatkeys is in src/tools/locale for buildtools mode

Application(linkcatkeys
	SOURCES
	linkcatkeys.cpp
)

Application(dumpcatalog
	SOURCES
	dumpcatalog.cpp
)

Application(locale
	SOURCES
	locale.cpp
)

UsePrivateHeaders(linkcatkeys locale shared)
UsePrivateHeaders(collectcatkeys locale)
target_include_directories(collectcatkeys BEFORE PRIVATE
	"${CMAKE_SOURCE_DIR}/src/kits/tracker")
UsePrivateHeaders(dumpcatalog locale shared)
UsePrivateHeaders(locale locale shared)
