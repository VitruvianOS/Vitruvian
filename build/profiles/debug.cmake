# Test binaries and test suites
set(TEST_BINARIES
	UnitTester
	compression_test
	string_utf8_tests
	PortLinkTest
	HandlerLooperMessageTest
	NodeMonitorTest
	PathMonitorTest
	PathMonitorTest2
	RegistrarTest1
)

set(TEST_VOS_BINARIES
	testlist
	testoskit
	testports
	testports2
	testsem
	testsemdeletion
	testthread
	testteam
	testfsinfo
	test_team_send_data
	set_port_owner
	test_load_image
	test_load_image2
	test_area
	testvref
	teststopwatch
	testinput
	testinject
	testwatch
	testsuspend
	testxkbfuzz
	#test_node_monitor
	#test_node_monitor2
	writer
	reader
	order
)

set(TEST_KERNEL_BINARIES
	fibo_load_image
	path_resolution_test
	port_close_test_1
	port_close_test_2
	port_delete_test
	port_multi_read_test
	port_wakeup_test_1
	port_wakeup_test_2
	port_wakeup_test_3
	port_wakeup_test_4
	port_wakeup_test_5
	port_wakeup_test_6
	port_wakeup_test_7
	port_wakeup_test_8
	port_wakeup_test_9
	sem_acquire_test1
	wait_for_objects_test
)

set(TEST_LIBROOT_BINARIES
	system_watching_test
)

# Interface kit manual tests. LookTest and ControlLookTest are widget
# galleries, the rest are drawing, input and timer checks that happen to
# live alongside them.
set(TEST_GUI_BINARIES
	LookTest
	ControlLookTest
	ChannelSliderTest
	ListViewTest
	MenuBeginningTest
	ScrollViewTest
	SimpleAlertTest
	SliderTest
	StatusBarTest
	TextViewTestManual
	ToolTipTest
	WindowStackTest
	ClippingPlusRedraw
	DrawBitmapTest
	GetMouseTest
	PulseTest
	ScreenTest
	SetDiskModeTest
	TruncateString
)

set(TEST_ADDONS
	supporttest
	storagetest
	apptest
	interfacetest
	sharedtest
	libexampletest
)

# Only the targets that were built are shipped, so a build without the
# legacy tests drops them from the image.
function(_built_targets out)
	set(_found)
	foreach(_t ${ARGN})
		if(TARGET ${_t})
			list(APPEND _found ${_t})
		endif()
	endforeach()
	set(${out} ${_found} PARENT_SCOPE)
endfunction()

get_property(_unit_tests GLOBAL PROPERTY VOS_UNIT_TESTS)
_built_targets(_tests ${_unit_tests} ${TEST_BINARIES} ${TEST_VOS_BINARIES} ${TEST_KERNEL_BINARIES} ${TEST_LIBROOT_BINARIES} cppunit)
_built_targets(_gui_tests ${TEST_GUI_BINARIES})
_built_targets(_test_addons ${TEST_ADDONS})
ImageInclude("/system/tests" ${_tests})
ImageInclude("/system/tests/interface" ${_gui_tests})
ImageInclude("/system/tests/lib" ${_test_addons})
ImageIncludeFile("src/tests/runsuite.sh" "/system/tests")
if(BUILD_OLD_TESTS)
	ImageIncludeDir("src/tests/kits/storage/resources" "/system/tests")
endif()
