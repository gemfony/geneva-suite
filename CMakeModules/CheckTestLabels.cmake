################################################################################
#
# This file is part of the Geneva library collection. The following license
# applies to this file:
#
# ------------------------------------------------------------------------------
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
# Driver of the test TestsCarryOwner: every registered test of the build tree carries the label of
# its owner -- the library it belongs to (the table in GemLibraries.cmake) or, for a
# test of the tree as a whole, conventions, install or harness (INSTALL, "Running the test suite").
# The registrations are read from ctest --show-only=json-v1.
# Inputs (via -D): CTEST (the ctest program), BUILD_DIR (the build tree).
################################################################################

FOREACH(_var CTEST BUILD_DIR)
	IF(NOT DEFINED ${_var})
		MESSAGE(FATAL_ERROR "CheckTestLabels.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()

INCLUDE("${CMAKE_CURRENT_LIST_DIR}/GemLibraries.cmake")
SET(_owners ${GEM_LIBRARIES} conventions install harness)
LIST(JOIN _owners "|" _owner_regex)

EXECUTE_PROCESS(COMMAND ${CTEST} --show-only=json-v1 WORKING_DIRECTORY ${BUILD_DIR}
	OUTPUT_VARIABLE _json RESULT_VARIABLE _rc ERROR_VARIABLE _err)
IF(NOT _rc EQUAL 0)
	MESSAGE(FATAL_ERROR "ctest --show-only=json-v1 failed (${_rc}): ${_err}")
ENDIF()
STRING(JSON _tests GET "${_json}" tests)
STRING(JSON _count LENGTH "${_tests}")
IF(_count EQUAL 0)
	MESSAGE(FATAL_ERROR "No test registered in ${BUILD_DIR}: the search is broken")
ENDIF()
MATH(EXPR _last "${_count} - 1")
SET(_without "")
FOREACH(_i RANGE ${_last})
	STRING(JSON _test GET "${_tests}" ${_i})
	STRING(JSON _name GET "${_test}" name)
	SET(_labels "")
	STRING(JSON _properties ERROR_VARIABLE _none GET "${_test}" properties)
	IF(NOT _none)
		STRING(JSON _n LENGTH "${_properties}")
		MATH(EXPR _plast "${_n} - 1")
		FOREACH(_j RANGE ${_plast})
			STRING(JSON _property GET "${_properties}" ${_j} name)
			IF(_property STREQUAL "LABELS")
				STRING(JSON _labels GET "${_properties}" ${_j} value)
			ENDIF()
		ENDFOREACH()
	ENDIF()
	IF(NOT _labels MATCHES "\"(${_owner_regex})\"")
		LIST(APPEND _without ${_name})
	ENDIF()
ENDFOREACH()
IF(_without)
	LIST(LENGTH _without _n)
	LIST(JOIN _without ", " _without)
	MESSAGE(FATAL_ERROR "${_n} of ${_count} tests carry no owner label (${_owner_regex}): ${_without}")
ENDIF()
MESSAGE(STATUS "All ${_count} tests carry an owner label")
