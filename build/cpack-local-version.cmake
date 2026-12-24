# Copyright 2026, Dario Casalinuovo. All rights reserved.
# Distributed under the terms of the MIT License.
#
# Local builds: fill in the packaging time and the nexus-dkms built beside vos.

string(TIMESTAMP _vos_stamp "%Y%m%d%H%M%S" UTC)
get_cmake_property(_vos_vars VARIABLES)
foreach(_vos_var IN LISTS _vos_vars)
	if(NOT _vos_var MATCHES "^CPACK_DEBIAN_")
		continue()
	endif()
	if("${${_vos_var}}" MATCHES "VOSLOCALSTAMP")
		string(REPLACE "VOSLOCALSTAMP" "${_vos_stamp}" ${_vos_var} "${${_vos_var}}")
	endif()
	if("${${_vos_var}}" MATCHES "VOSLOCALNEXUS")
		if(NOT DEFINED _vos_nexus_local)
			if(NOT EXISTS "${CPACK_VOS_NEXUS_LOCAL_VERSION}")
				message(FATAL_ERROR "no nexus-dkms local build recorded in ${CPACK_VOS_NEXUS_LOCAL_VERSION}; build the nexus target first")
			endif()
			file(STRINGS "${CPACK_VOS_NEXUS_LOCAL_VERSION}" _vos_nexus_local LIMIT_COUNT 1)
		endif()
		string(REPLACE "VOSLOCALNEXUS" "${_vos_nexus_local}" ${_vos_var} "${${_vos_var}}")
	endif()
endforeach()
