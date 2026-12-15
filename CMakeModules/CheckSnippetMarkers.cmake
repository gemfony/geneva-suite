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
# Driver for the test SnippetMarkersPaired: every snippet marker of the tree has
# its partner in the same file.
#
# The manual extracts the regions between two equal marker lines, "//! [name]"
# in C++ and "#! [name]" in CMake and scripts, each alone on its line (Invariant
# 27). A marker without its partner breaks the manual's build, which runs
# elsewhere; this test catches it in the tree. A marker mentioned inside a
# sentence is not a marker line and is not counted.
#
# The driver reads the files under SOURCE_DIR that can carry markers, collects
# the names of the marker lines of each file, and fails with the list of files
# and names that occur an odd number of times there.
#
# Input (passed via -D):
#   SOURCE_DIR   the directory to search (the libs/ tree)
#
################################################################################

IF(NOT SOURCE_DIR)
	MESSAGE(FATAL_ERROR "CheckSnippetMarkers.cmake needs -DSOURCE_DIR=<directory>")
ENDIF()

FILE(GLOB_RECURSE _sources
	"${SOURCE_DIR}/*.cpp" "${SOURCE_DIR}/*.hpp" "${SOURCE_DIR}/*.h" "${SOURCE_DIR}/*.cu"
	"${SOURCE_DIR}/*.cuh" "${SOURCE_DIR}/*.txt" "${SOURCE_DIR}/*.cmake" "${SOURCE_DIR}/*.in"
	"${SOURCE_DIR}/*.json" "${SOURCE_DIR}/*.py" "${SOURCE_DIR}/*.sh")

# A marker line: only the marker and white space. A name holds no bracket and no semicolon, so it
# can live in a CMake list.
SET(_marker "^[ \t]*(//|#)! \\[([^];[]+)\\][ \t]*$")

SET(_n_markers 0)
SET(_offenders "")
FOREACH(_file IN LISTS _sources)
	FILE(STRINGS "${_file}" _lines REGEX "^[ \t]*(//|#)! \\[")
	IF(NOT _lines)
		CONTINUE()
	ENDIF()
	SET(_names "")
	FOREACH(_line IN LISTS _lines)
		IF("${_line}" MATCHES "${_marker}")
			LIST(APPEND _names "${CMAKE_MATCH_2}")
			MATH(EXPR _n_markers "${_n_markers} + 1")
		ENDIF()
	ENDFOREACH()
	SET(_distinct ${_names})
	LIST(REMOVE_DUPLICATES _distinct)
	FOREACH(_name IN LISTS _distinct)
		SET(_count 0)
		FOREACH(_n IN LISTS _names)
			IF("${_n}" STREQUAL "${_name}")
				MATH(EXPR _count "${_count} + 1")
			ENDIF()
		ENDFOREACH()
		MATH(EXPR _odd "${_count} % 2")
		IF(_odd)
			FILE(RELATIVE_PATH _rel "${SOURCE_DIR}" "${_file}")
			STRING(APPEND _offenders "  ${_rel}: [${_name}] ${_count} time(s)\n")
		ENDIF()
	ENDFOREACH()
ENDFOREACH()

IF(_n_markers EQUAL 0)
	MESSAGE(FATAL_ERROR "No snippet marker found under ${SOURCE_DIR}: the search is broken.")
ENDIF()
IF(NOT _offenders STREQUAL "")
	MESSAGE(FATAL_ERROR
		"Of ${_n_markers} snippet markers, these have no partner in their file (a region opens and\n"
		"closes with the same marker line; the manual's extraction fails on a lone one):\n"
		"${_offenders}")
ENDIF()
MESSAGE(STATUS "${_n_markers} snippet markers, every one paired in its file")
