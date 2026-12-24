add_subdirectory(vos)

# The cppunit tests are the legacy suite. Configure with
# -DBUILD_OLD_TESTS=ON to build them.
if(BUILD_OLD_TESTS)
	add_subdirectory(apps)
	add_subdirectory(kits)
	add_subdirectory(libs)
	add_subdirectory(servers)
	add_subdirectory(system)

	add_definitions(-DNO_ELF_SYMBOL_PATCHING)

	include_directories("${PROJECT_SOURCE_DIR}/headers/tools/cppunit")

	AddOn(libexampletest SHARED SOURCES ExampleTestAddon.cpp ExampleTest.cpp)
	Application(UnitTester SOURCES UnitTester.cpp LIBS cppunit RDEF UnitTester.rdef)
endif()
