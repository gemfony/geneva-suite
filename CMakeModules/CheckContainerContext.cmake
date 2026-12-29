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
# Driver for the test ContainerContextComplete.
#
# The container build (containers/geneva/Containerfile) copies only what .dockerignore lets in, and
# then configures, builds and tests. This driver fails when the build or a registered test reads an
# entry at the top of the sources that .dockerignore keeps out. Read are the top-level names that
# the CMake files of the tree (CMakeLists.txt, *.cmake, *.cmake.in) name in one of three ways:
#   - ${PROJECT_SOURCE_DIR}/<name> or ${CMAKE_SOURCE_DIR}/<name>, in any of them;
#   - ${<VAR>}/<name> in any of them, where some CMake file passes the top of the sources to a
#     script as -D<VAR>=${PROJECT_SOURCE_DIR} (or ${CMAKE_SOURCE_DIR});
#   - <name> as a word outside comments in the top-level CMakeLists.txt or a module that it includes
#     by its name, where a relative path starts at the top of the sources.
# A name with a wildcard or a variable in it is no single entry and is not counted. What a tool
# reads by itself (a configuration file it looks up) is seen only when its path is passed
# explicitly. .dockerignore is read in the form it has: "*", then "!<name>" lines for single
# top-level names; any other pattern stops the check, which would not know what it lets in.
#
# Input (passed via -D):
#   SOURCE_DIR   the top of the source tree
#
################################################################################

IF(NOT SOURCE_DIR)
	MESSAGE(FATAL_ERROR "CheckContainerContext.cmake needs -DSOURCE_DIR=<the top of the sources>")
ENDIF()

# What .dockerignore lets in
FILE(STRINGS "${SOURCE_DIR}/.dockerignore" _lines)
SET(_let_in "")
SET(_excludes_all FALSE)
FOREACH(_line IN LISTS _lines)
	STRING(STRIP "${_line}" _line)
	IF(_line STREQUAL "" OR _line MATCHES "^#")
		CONTINUE()
	ELSEIF(_line STREQUAL "*")
		SET(_excludes_all TRUE)
	ELSEIF(_line MATCHES "^!([^/*?[]+)$")
		LIST(APPEND _let_in "${CMAKE_MATCH_1}")
	ELSE()
		MESSAGE(FATAL_ERROR ".dockerignore has the pattern \"${_line}\", which this check does not "
			"read; it reads \"*\" and \"!<name>\" for single top-level names")
	ENDIF()
ENDFOREACH()
IF(NOT _excludes_all)
	MESSAGE(FATAL_ERROR ".dockerignore does not start from \"*\" (everything excluded)")
ENDIF()

# The CMake files of the tree (hidden top-level directories such as .git hold none)
FILE(GLOB_RECURSE _cmake_files RELATIVE "${SOURCE_DIR}"
	"${SOURCE_DIR}/CMakeLists.txt" "${SOURCE_DIR}/*.cmake" "${SOURCE_DIR}/*.cmake.in")
LIST(FILTER _cmake_files EXCLUDE REGEX "^\\.")
LIST(LENGTH _cmake_files _n_files)
IF(_n_files LESS 10)
	MESSAGE(FATAL_ERROR "Only ${_n_files} CMake files under ${SOURCE_DIR}: the search is broken.")
ENDIF()

SET(_name_chars "[^/ \t\r\n\"'(),;$*?<>]+")
SET(_root_vars "PROJECT_SOURCE_DIR|CMAKE_SOURCE_DIR")
SET(_read "")   # entries "<name>|<file>"
SET(_passed_vars "")
FOREACH(_file IN LISTS _cmake_files)
	FILE(READ "${SOURCE_DIR}/${_file}" _content_${_file})
	STRING(REGEX MATCHALL "-D[A-Za-z_][A-Za-z0-9_]*=\\$\\{(${_root_vars})\\}[ \t\r\n\")]"
		_passes "${_content_${_file}}")
	FOREACH(_pass IN LISTS _passes)
		STRING(REGEX REPLACE "^-D([A-Za-z0-9_]+)=.*" "\\1" _var "${_pass}")
		LIST(APPEND _passed_vars ${_var})
	ENDFOREACH()
ENDFOREACH()
LIST(REMOVE_DUPLICATES _passed_vars)
STRING(REPLACE ";" "|" _passed_vars "${_passed_vars}")

FOREACH(_file IN LISTS _cmake_files)
	STRING(REGEX MATCHALL "\\$\\{(${_root_vars}|${_passed_vars})\\}/${_name_chars}"
		_refs "${_content_${_file}}")
	FOREACH(_ref IN LISTS _refs)
		STRING(REGEX REPLACE "^\\$\\{[A-Za-z0-9_]+\\}/" "" _name "${_ref}")
		LIST(APPEND _read "${_name}|${_file}")
	ENDFOREACH()
ENDFOREACH()

# Relative paths in the top-level CMakeLists.txt and its modules: the top-level entries named as a word
FILE(GLOB _entries RELATIVE "${SOURCE_DIR}" "${SOURCE_DIR}/*")
STRING(REGEX MATCHALL "\nINCLUDE\\(Gem[A-Za-z]+" _top_files "${_content_CMakeLists.txt}")
LIST(TRANSFORM _top_files REPLACE "\nINCLUDE\\((.*)" "CMakeModules/\\1.cmake")
IF(NOT _top_files)
	MESSAGE(FATAL_ERROR "The top-level CMakeLists.txt includes no module: the search is broken.")
ENDIF()
LIST(APPEND _top_files CMakeLists.txt)
FOREACH(_file IN LISTS _top_files)
	STRING(REGEX REPLACE "(^|\n)[ \t]*#[^\n]*" "\\1" _top "${_content_${_file}}")
	FOREACH(_entry IN LISTS _entries)
		STRING(REGEX REPLACE "([][.+*?^$()|\\\\])" "\\\\\\1" _escaped "${_entry}")
		IF(_top MATCHES "(^|[ \t\r\n(\"])${_escaped}(/|[ \t\r\n)\"]|$)")
			LIST(APPEND _read "${_entry}|${_file}")
		ENDIF()
	ENDFOREACH()
ENDFOREACH()

SET(_missing "")
LIST(REMOVE_DUPLICATES _read)
FOREACH(_entry IN LISTS _read)
	STRING(REPLACE "|" ";" _pair "${_entry}")
	LIST(GET _pair 0 _name)
	LIST(GET _pair 1 _file)
	IF(NOT _name IN_LIST _let_in)
		STRING(APPEND _missing "\n  ${_name} (named in ${_file})")
	ENDIF()
ENDFOREACH()
IF(_missing)
	MESSAGE(FATAL_ERROR "The build or its tests read top-level entries that .dockerignore keeps out "
		"of the container build; let each in with a line \"!<name>\":${_missing}")
ENDIF()
LIST(LENGTH _let_in _n_let_in)
MESSAGE(STATUS "${_n_files} CMake files read; every top-level entry they name is among the "
	"${_n_let_in} that .dockerignore lets in")
