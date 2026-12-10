add_subdirectory(support)

# NetPlus URL bar unit tests: the sources under test are plain C++
# shared with the app.
include_directories(${PROJECT_SOURCE_DIR}/src/apps/netplus)
UnitTest(netplus-urlbar-test
	SOURCES
		${PROJECT_SOURCE_DIR}/src/apps/netplus/SuggestModel.cpp
		${PROJECT_SOURCE_DIR}/src/apps/netplus/UrlInput.cpp
		${PROJECT_SOURCE_DIR}/src/apps/netplus/HistoryStore.cpp
		netplus-urlbar-test.cpp
)
