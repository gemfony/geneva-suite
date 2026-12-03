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
# Driver for the test MultiLineDocCommentsAreBlocks: a Doxygen comment of more
# than one line is a /** ... */ block (CODING-STYLE.md, section 3).
#
# A comment of one line may be written "/// ..." above an entity or "///< ..."
# after it. The driver reads the C++ sources under SOURCE_DIR and fails with
# every file in which such a comment goes on over a second line: a line that
# begins with "///" right after another one, or a "///<" line that continues
# the "///<" comment of the line before. It names the first line of the first
# such comment of each file.
#
# Input (passed via -D):
#   SOURCE_DIR   the directory to search (the libs/ tree)
#
################################################################################

IF(NOT SOURCE_DIR)
	MESSAGE(FATAL_ERROR "CheckDocCommentBlocks.cmake needs -DSOURCE_DIR=<directory>")
ENDIF()

FILE(GLOB_RECURSE _sources
	"${SOURCE_DIR}/*.cpp" "${SOURCE_DIR}/*.hpp" "${SOURCE_DIR}/*.h" "${SOURCE_DIR}/*.cu"
	"${SOURCE_DIR}/*.cuh")

# Two "///" lines in a row ("////..." is no doc comment), or a "///<" comment continued on the next line
SET(_doc_line "[ \t]*///([^/\n][^\n]*)?")
SET(_run "(^|\n)${_doc_line}\n[ \t]*///([^/]|\n|$)")
SET(_continued "\n[^\n]*///<[^\n]*\n[ \t]*///<")

SET(_n_files 0)
SET(_offenders "")
FOREACH(_file IN LISTS _sources)
	MATH(EXPR _n_files "${_n_files} + 1")
	FILE(READ "${_file}" _content)
	SET(_first "")
	FOREACH(_pattern _run _continued)
		STRING(REGEX MATCH "${${_pattern}}" _match "${_content}")
		IF(NOT _match STREQUAL "")
			STRING(FIND "${_content}" "${_match}" _pos)
			IF(_first STREQUAL "" OR _pos LESS _first)
				SET(_first ${_pos})
			ENDIF()
		ENDIF()
	ENDFOREACH()
	IF(NOT _first STREQUAL "")
		# The match begins with the newline that ends the line before the comment (if any)
		MATH(EXPR _pos "${_first} + 1")
		STRING(SUBSTRING "${_content}" 0 ${_pos} _before)
		STRING(REGEX REPLACE "[^\n]" "" _newlines "${_before}")
		STRING(LENGTH "${_newlines}" _line)
		IF(NOT _first EQUAL 0)
			MATH(EXPR _line "${_line} + 1")
		ELSE()
			SET(_line 1)
		ENDIF()
		FILE(RELATIVE_PATH _rel "${SOURCE_DIR}" "${_file}")
		STRING(APPEND _offenders "\n  ${_rel}:${_line}")
	ENDIF()
ENDFOREACH()

IF(NOT "${_offenders}" STREQUAL "")
	MESSAGE(FATAL_ERROR "CheckDocCommentBlocks: a doc comment of several lines written with /// "
		"(it belongs in a /** ... */ block):${_offenders}")
ENDIF()
MESSAGE(STATUS "CheckDocCommentBlocks: ${_n_files} file(s), no doc comment of several /// lines")
