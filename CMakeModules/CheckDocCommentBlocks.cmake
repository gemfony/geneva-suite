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
# than one line is a /** ... */ block with "/**" and "*/" on lines of their own
# (CODING-STYLE.md, section 3).
#
# A comment of one line may be written "/// ..." above an entity, "///< ..."
# after it, or "/** ... */" on one line. The driver reads the C++ sources under
# SOURCE_DIR and fails with every file that holds a doc comment of several lines
# written otherwise: a line that begins with "///" right after another one, a
# "///<" line that continues the "///<" comment of the line before, a "/**" line
# whose text goes on over the next line, or a block whose "*/" follows text on
# its line. It names the first line of the first such comment of each file.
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
# The rest of a line that holds no "*/"
SET(_open_rest "([^*\n]|[*]+[^*/\n])*[*]*\n")
# A "/**" line with text that the line does not close ("/***..." banners and "/**/" are no doc
# comments); the opener stands at the start of its line, so "/**" in a string is not taken for one
SET(_text_after_open "(^|\n)[ \t]*/[*][*][ \t]*[^ \t\n*/]${_open_rest}")
# A block opened on a line of its own whose "*/" follows text on its line
SET(_text_before_close
	"(^|\n)[ \t]*/[*][*][ \t]*\n(${_open_rest})*[ \t]*([*][ \t]*)?[^ \t\n*/]([^*\n]|[*]+[^*/\n])*[*]+/")

SET(_n_files 0)
SET(_offenders "")
FOREACH(_file IN LISTS _sources)
	MATH(EXPR _n_files "${_n_files} + 1")
	FILE(READ "${_file}" _content)
	SET(_first "")
	FOREACH(_pattern _run _continued _text_after_open _text_before_close)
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
		"or with text on its /** or */ line (it belongs in a /** ... */ block with /** and */ on "
		"lines of their own):${_offenders}")
ENDIF()
MESSAGE(STATUS "CheckDocCommentBlocks: ${_n_files} file(s), every doc comment of several lines a block")
