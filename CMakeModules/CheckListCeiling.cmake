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
# Driver of the ceiling tests: a count that may only fall.
#
#   GenomeThisMembersCapped    the number of members a class derived from GGenomeT sees on this->
#                              (docs/api-surface/genome-this.txt, one member per line)
#   FrozenNameMarkersCapped    the number of lines under libs/ that suppress readability-identifier-naming
#                              with the reason "frozen public name" (CODING-STYLE.md, section 4.4)
#
# The driver counts either the lines of LIST_FILE, or the lines of the C++ sources under SOURCE_DIR that
# match the regular expression PATTERN, and fails when the count is above CEILING. A count below the
# ceiling passes, with a reminder to lower the ceiling to it.
#
# Input (passed via -D):
#   LIST_FILE    the list to count, or
#   SOURCE_DIR   the directory to search, with
#   PATTERN      the regular expression a counted line matches
#   CEILING      the largest number of lines allowed
#   TEST_NAME    the name of the test, for the messages
#   HINT         what to do when the ceiling is exceeded
#
################################################################################

IF(NOT DEFINED CEILING OR NOT (LIST_FILE OR (SOURCE_DIR AND PATTERN)))
	MESSAGE(FATAL_ERROR "CheckListCeiling.cmake needs -DCEILING=<number> and -DLIST_FILE=<file>, "
		"or -DSOURCE_DIR=<directory> -DPATTERN=<regular expression>")
ENDIF()

SET(_n_found 0)
SET(_listed "")
IF(LIST_FILE)
	IF(NOT EXISTS "${LIST_FILE}")
		MESSAGE(FATAL_ERROR "${TEST_NAME}: no file ${LIST_FILE}: the count is broken.")
	ENDIF()
	SET(_what "${LIST_FILE}")
	FILE(STRINGS "${LIST_FILE}" _lines)
	LIST(LENGTH _lines _n_found)
	FOREACH(_line IN LISTS _lines)
		STRING(APPEND _listed "\n  ${_line}")
	ENDFOREACH()
ELSE()
	IF(NOT IS_DIRECTORY "${SOURCE_DIR}")
		MESSAGE(FATAL_ERROR "${TEST_NAME}: no directory ${SOURCE_DIR}: the search is broken.")
	ENDIF()
	SET(_what "${SOURCE_DIR}")
	FILE(GLOB_RECURSE _sources
		"${SOURCE_DIR}/*.cpp" "${SOURCE_DIR}/*.hpp" "${SOURCE_DIR}/*.h" "${SOURCE_DIR}/*.cu"
		"${SOURCE_DIR}/*.cuh")
	LIST(SORT _sources)
	# A counted line may contain a semicolon, so it is counted one by one and never held in a list
	FOREACH(_file IN LISTS _sources)
		FILE(STRINGS "${_file}" _found REGEX "${PATTERN}")
		FOREACH(_line IN LISTS _found)
			FILE(RELATIVE_PATH _rel "${SOURCE_DIR}" "${_file}")
			STRING(STRIP "${_line}" _stripped)
			MATH(EXPR _n_found "${_n_found} + 1")
			STRING(APPEND _listed "\n  ${_rel}: ${_stripped}")
		ENDFOREACH()
	ENDFOREACH()
ENDIF()

IF(_n_found GREATER CEILING)
	MESSAGE(FATAL_ERROR "${TEST_NAME}: ${_what} has ${_n_found} lines counted, more than the ceiling of "
		"${CEILING}. ${HINT}${_listed}")
ENDIF()
IF(_n_found LESS CEILING)
	MESSAGE(STATUS "${TEST_NAME}: ${_n_found} line(s), below the ceiling of ${CEILING}: lower the ceiling "
		"(CMakeLists.txt, test ${TEST_NAME}) to ${_n_found}")
ELSE()
	MESSAGE(STATUS "${TEST_NAME}: ${_n_found} line(s), at the ceiling")
ENDIF()
