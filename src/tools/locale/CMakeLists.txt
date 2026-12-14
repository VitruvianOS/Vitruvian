if(BUILDTOOLS_MODE STREQUAL "1")

set (LOCALE_SOURCES ${CMAKE_SOURCE_DIR}/src/kits/locale/)

BuildModeApplication(linkcatkeys
	SOURCES
	linkcatkeys.cpp
	PlainTextCatalog.cpp
	${LOCALE_SOURCES}HashMapCatalog.cpp
	DefaultCatalog.cpp
	Catalog.cpp
	CatalogData.cpp
)

UsePrivateBuildHeaders(linkcatkeys shared)
UsePrivateHeaders(linkcatkeys locale)

# linkcatkeys needs the REAL BCatalog class definition (headers/os/locale)
# — the buildtools-mode stub at headers/build/os/locale/Catalog.h only
# defines translation macros. BEFORE ordering puts the real header ahead
# of anything the buildtools stub would shadow.
target_include_directories(linkcatkeys BEFORE PRIVATE
	"${CMAKE_SOURCE_DIR}/headers/os/locale")

# Tracker's RegExp built apart: it needs the translation-macro stub, not the
# real catalog class.
add_library(collectcatkeys_regexp OBJECT
	${CMAKE_SOURCE_DIR}/src/kits/tracker/RegExp.cpp)
target_include_directories(collectcatkeys_regexp PRIVATE
	"${CMAKE_SOURCE_DIR}/headers/build/os/locale"
	"${CMAKE_SOURCE_DIR}/src/kits/tracker")

BuildModeApplication(collectcatkeys
	SOURCES
	collectcatkeys.cpp
	$<TARGET_OBJECTS:collectcatkeys_regexp>
	PlainTextCatalog.cpp
	${LOCALE_SOURCES}HashMapCatalog.cpp
	DefaultCatalog.cpp
	Catalog.cpp
	CatalogData.cpp
)

UsePrivateBuildHeaders(collectcatkeys shared)
UsePrivateHeaders(collectcatkeys locale)

# Tracker's RegExp.h, not the shared one; real Catalog.h as for linkcatkeys.
target_include_directories(collectcatkeys BEFORE PRIVATE
	"${CMAKE_SOURCE_DIR}/src/kits/tracker"
	"${CMAKE_SOURCE_DIR}/headers/os/locale")

endif()
