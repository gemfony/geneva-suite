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
# Driver for the test ProgramsAndTestsDeclared: every program and test of the tree is declared
# through GEM_ADD_PROGRAM, GEM_REGISTER_TEST or a function that uses them (GemPrograms.cmake),
# which give it its library's link line and a test its owner, size and time limit.
#
# The driver reads the top-level CMakeLists.txt, those under libs/ and the modules of the build
# (CMakeModules/*.cmake but for the drivers Check*.cmake, some of which write projects of their own) and
# fails, naming file and target, on a call of ADD_EXECUTABLE or ADD_TEST. A program that is really
# different keeps plain CMake and says why on the line above the call: "# Plain CMake: <reason>". A file
# below libs/ that calls PROJECT() is a project of its own, built with an installed Geneva, and is not
# read.
#
# Input (passed via -D):
#   SOURCE_DIR   the top of the source tree
#
################################################################################

IF(NOT SOURCE_DIR)
	MESSAGE(FATAL_ERROR "CheckProgramsDeclared.cmake needs -DSOURCE_DIR=<the top of the sources>")
ENDIF()

SET(_plain "(ADD_EXECUTABLE|ADD_TEST|add_executable|add_test)")
SET(_n_declared 0)
SET(_problems "")
FILE(GLOB_RECURSE _files RELATIVE "${SOURCE_DIR}" "${SOURCE_DIR}/libs/CMakeLists.txt")
FILE(GLOB _modules RELATIVE "${SOURCE_DIR}" "${SOURCE_DIR}/CMakeModules/*.cmake")
LIST(FILTER _modules EXCLUDE REGEX "/Check[^/]*$")
IF(NOT _files OR NOT _modules)
	MESSAGE(FATAL_ERROR "No CMake files of the libraries or no modules under ${SOURCE_DIR}: the search is broken")
ENDIF()
LIST(APPEND _files CMakeLists.txt ${_modules})
FOREACH(_file IN LISTS _files)
	FILE(READ "${SOURCE_DIR}/${_file}" _text)
	IF(_file MATCHES "^libs/" AND _text MATCHES "\n(PROJECT|project)[ \t]*\\(")
		CONTINUE()
	ENDIF()
	STRING(REGEX MATCHALL "GEM_(ADD_PROGRAM|REGISTER_TEST|ADD_CATCH2_TEST|ADD_CONVENTION_TEST)\\(" _declared "${_text}")
	LIST(LENGTH _declared _n)
	MATH(EXPR _n_declared "${_n_declared} + ${_n}")
	STRING(REGEX REPLACE "\n[ \t]*# Plain CMake: [^\n]+\n[ \t]*${_plain}" "" _text "${_text}")
	STRING(REGEX MATCHALL "\n[ \t]*${_plain}[ \t]*\\([ \t\n]*(NAME[ \t]+)?[^][; \t\n)]+" _calls "${_text}")
	FOREACH(_call IN LISTS _calls)
		STRING(REGEX REPLACE "[ \t\n]+" " " _call "${_call}")
		STRING(APPEND _problems "  ${_file}:${_call}\n")
	ENDFOREACH()
ENDFOREACH()

IF(_n_declared EQUAL 0)
	MESSAGE(FATAL_ERROR "No call of the helpers found under ${SOURCE_DIR}: the search is broken")
ENDIF()
IF(_problems)
	MESSAGE(FATAL_ERROR "Declare a program with GEM_ADD_PROGRAM and a test with GEM_REGISTER_TEST "
		"(CMakeModules/GemPrograms.cmake), or say why not on the line above the call "
		"(# Plain CMake: <reason>):\n${_problems}")
ENDIF()
MESSAGE(STATUS "${_n_declared} calls of the helpers, and no program or test declared without them")
