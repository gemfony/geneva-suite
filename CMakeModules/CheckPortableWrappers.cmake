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
# Driver for the test PortableWrappersUsed.
#
# Some standard library facilities exist in one supported standard library and not yet in another
# (libc++ lacks std::views::enumerate and std::move_only_function). For each, common has one
# portable name that is the standard facility where it exists and a fallback elsewhere. A direct use
# of the standard name builds with one library and breaks the build with the other, which a
# per-commit gate on one compiler does not see. This driver reads every C++ and CUDA file under
# libs/ and fails, naming file and line, on a code line that uses such a standard name outside the
# one file that wraps it. Comment lines (starting with //, /* or *) are not checked.
#
# Input (passed via -D):
#   SOURCE_DIR   the libs/ directory
#
################################################################################

IF(NOT SOURCE_DIR)
	MESSAGE(FATAL_ERROR "CheckPortableWrappers.cmake needs -DSOURCE_DIR=<the libs directory>")
ENDIF()

# Each rule: a regular expression for the use of the standard name; the one file that may use it;
# the portable name to use instead
SET(_patterns "std::(ranges::)?views::enumerate[ \t]*\\(" "std::move_only_function[ \t]*<")
SET(_wrappers "common/include/common/GEnumerate.hpp" "common/include/common/GMoveOnlyFunctionT.hpp")
SET(_instead "Gem::Common::enumerate()" "Gem::Common::GMoveOnlyFunctionT")

FILE(GLOB_RECURSE _files RELATIVE "${SOURCE_DIR}"
	"${SOURCE_DIR}/*.hpp" "${SOURCE_DIR}/*.cpp" "${SOURCE_DIR}/*.h" "${SOURCE_DIR}/*.cu" "${SOURCE_DIR}/*.cuh")
LIST(SORT _files)
LIST(LENGTH _patterns _n_rules)
MATH(EXPR _last "${_n_rules} - 1")
SET(_problems "")
FOREACH(_r RANGE ${_last})
	LIST(GET _patterns ${_r} _pattern)
	LIST(GET _wrappers ${_r} _wrapper)
	LIST(GET _instead ${_r} _name)
	SET(_n_wrapper 0)
	FOREACH(_file IN LISTS _files)
		FILE(STRINGS "${SOURCE_DIR}/${_file}" _lines REGEX "${_pattern}")
		IF(NOT _lines)
			CONTINUE()
		ENDIF()
		# The line numbers: FILE(STRINGS) without a filter, counted (only for files with a hit)
		FILE(STRINGS "${SOURCE_DIR}/${_file}" _all)
		SET(_line 0)
		FOREACH(_text IN LISTS _all)
			MATH(EXPR _line "${_line} + 1")
			IF(NOT _text MATCHES "${_pattern}" OR _text MATCHES "^[ \t]*(//|/\\*|\\*)")
				CONTINUE()
			ENDIF()
			IF(_file STREQUAL _wrapper)
				MATH(EXPR _n_wrapper "${_n_wrapper} + 1")
			ELSE()
				STRING(APPEND _problems "  ${_file}:${_line}: uses the standard name; use ${_name}\n")
			ENDIF()
		ENDFOREACH()
	ENDFOREACH()
	IF(_n_wrapper EQUAL 0)
		MESSAGE(FATAL_ERROR "No use of '${_pattern}' found in ${_wrapper}: the search is broken.")
	ENDIF()
ENDFOREACH()

IF(NOT _problems STREQUAL "")
	MESSAGE(FATAL_ERROR "A standard facility that one supported library lacks is used only through its "
		"portable name in common:\n${_problems}")
ENDIF()
LIST(LENGTH _files _n_files)
MESSAGE(STATUS "${_n_files} files under libs/: ${_n_rules} standard facilities are used only through their portable names")
