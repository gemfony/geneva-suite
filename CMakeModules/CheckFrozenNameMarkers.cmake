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
# ------------------------------------------------------------------------------
#
# Note that other files in the Geneva library collection may use a different
# license. Please see the licensing information in each file.
#
################################################################################
#
# See the NOTICE file in the top-level directory of the Geneva library
# collection for a list of contributors and copyright information.
#
################################################################################
#
# Driver for the test FrozenNameMarkersCapped: the number of names that do not
# yet follow the naming rules of CODING-STYLE.md (section 4) may only fall.
#
# Such a name carries a suppression of readability-identifier-naming whose
# reason is "frozen public name" (or "names"). The driver counts the lines of
# the C++ sources under SOURCE_DIR that hold such a NOLINT, NOLINTNEXTLINE or
# NOLINTBEGIN and fails when the count is above CEILING, naming every marker.
# A count below the ceiling passes, with a reminder to lower the ceiling to it.
#
# Input (passed via -D):
#   SOURCE_DIR   the directory to search (the libs/ tree)
#   CEILING      the largest number of markers allowed
#
################################################################################

IF(NOT SOURCE_DIR OR NOT DEFINED CEILING)
	MESSAGE(FATAL_ERROR "CheckFrozenNameMarkers.cmake needs -DSOURCE_DIR=<directory> -DCEILING=<number>")
ENDIF()

FILE(GLOB_RECURSE _sources
	"${SOURCE_DIR}/*.cpp" "${SOURCE_DIR}/*.hpp" "${SOURCE_DIR}/*.h" "${SOURCE_DIR}/*.cu"
	"${SOURCE_DIR}/*.cuh")
LIST(SORT _sources)

SET(_n_found 0)
SET(_markers "")
FOREACH(_file IN LISTS _sources)
	FILE(STRINGS "${_file}" _lines REGEX "NOLINT(NEXTLINE|BEGIN)?\\(.*\\).*frozen public name")
	FOREACH(_line IN LISTS _lines)
		MATH(EXPR _n_found "${_n_found} + 1")
		FILE(RELATIVE_PATH _rel "${SOURCE_DIR}" "${_file}")
		STRING(STRIP "${_line}" _stripped)
		STRING(APPEND _markers "\n  ${_rel}: ${_stripped}")
	ENDFOREACH()
ENDFOREACH()

IF(_n_found GREATER CEILING)
	MESSAGE(FATAL_ERROR "CheckFrozenNameMarkers: ${_n_found} 'frozen public name' markers, more than "
		"the ceiling of ${CEILING}. A new name follows CODING-STYLE.md section 4 instead of carrying "
		"a marker:${_markers}")
ENDIF()
IF(_n_found LESS CEILING)
	MESSAGE(STATUS "CheckFrozenNameMarkers: ${_n_found} marker(s), below the ceiling of ${CEILING}: "
		"lower the ceiling (CMakeLists.txt, test FrozenNameMarkersCapped) to ${_n_found}")
ELSE()
	MESSAGE(STATUS "CheckFrozenNameMarkers: ${_n_found} marker(s), at the ceiling")
ENDIF()
