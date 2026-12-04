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
# Driver for the test GlobalAllocationFunctionsInHookOnly.
#
# A program replaces the global operator new, operator new[], operator delete and operator delete[]
# (every form) only by including weft/testing/GAllocationHook.hpp, which defines them all on one
# allocation function and lets tests count or fail allocations. A second definition in the tree
# would either fail to link beside the hook or replace only some forms, so that memory allocated by
# one function is released by another. This driver reads every C++ and CUDA file under libs/ and
# fails, naming file and line, on a definition of one of these functions outside the hook.
#
# A global replacement stands at file scope, which .clang-format (checked by FormatClean) does not
# indent, while class members are indented: a definition is "operator new" or "operator delete" at
# the start of a line, or after a return type there that does not end in "::" (an out-of-line
# member), whose parameter list is followed by a body "{" before any ";". A class-scope operator
# new, a declaration and a call therefore pass.
#
# Input (passed via -D):
#   SOURCE_DIR   the libs/ directory
#
################################################################################

IF(NOT SOURCE_DIR)
	MESSAGE(FATAL_ERROR "CheckGlobalAllocationFunctions.cmake needs -DSOURCE_DIR=<the libs directory>")
ENDIF()
SET(_hook "weft/include/weft/testing/GAllocationHook.hpp")

FILE(GLOB_RECURSE _files RELATIVE "${SOURCE_DIR}"
	"${SOURCE_DIR}/*.hpp" "${SOURCE_DIR}/*.cpp" "${SOURCE_DIR}/*.h" "${SOURCE_DIR}/*.cu" "${SOURCE_DIR}/*.cuh")
LIST(SORT _files)
SET(_problems "")
SET(_n_hook 0)
FOREACH(_file IN LISTS _files)
	FILE(READ "${SOURCE_DIR}/${_file}" _text)
	STRING(PREPEND _text "\n")
	# The line start, an optional return type on that line, the name, and a parameter list up to a body
	STRING(REGEX MATCHALL "\n([^ \t\n#/*}][^\n;{}]*[^:A-Za-z0-9_\n])?operator[ \t]*(new|delete)[^;{]*{"
		_hits "${_text}")
	# Each hit is looked for after the one before; its line is one more than the newlines before it
	SET(_offset 0)
	SET(_nl 0)
	FOREACH(_hit IN LISTS _hits)
		STRING(SUBSTRING "${_text}" ${_offset} -1 _rest)
		STRING(FIND "${_rest}" "${_hit}" _pos)
		STRING(SUBSTRING "${_rest}" 0 ${_pos} _before)
		STRING(REGEX MATCHALL "\n" _newlines "${_before}")
		LIST(LENGTH _newlines _n)
		MATH(EXPR _line "${_nl} + ${_n} + 1")
		MATH(EXPR _offset "${_offset} + ${_pos} + 1")
		MATH(EXPR _nl "${_nl} + ${_n} + 1")
		IF(_file STREQUAL _hook)
			MATH(EXPR _n_hook "${_n_hook} + 1")
		ELSE()
			STRING(APPEND _problems "  ${_file}:${_line}: defines a global allocation function\n")
		ENDIF()
	ENDFOREACH()
ENDFOREACH()

IF(_n_hook EQUAL 0)
	MESSAGE(FATAL_ERROR "No definition found in ${_hook}: the search is broken.")
ENDIF()
IF(NOT _problems STREQUAL "")
	MESSAGE(FATAL_ERROR "The global operator new/delete are replaced only by including ${_hook}:\n${_problems}")
ENDIF()
LIST(LENGTH _files _n_files)
MESSAGE(STATUS "${_n_files} files under libs/: the ${_n_hook} global allocation functions are defined only in ${_hook}")
