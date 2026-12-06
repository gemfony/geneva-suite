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
# Driver of the test StaleModulesRemoved: configuring a build tree removes the modules no target of
# the configuration builds (GemRemoveStaleModules.cmake). A small project with a module, a renamed
# module and a shared library, one of them in a subdirectory, is configured and built in WORK_DIR;
# then files named like modules that no target produces are planted beside them, and a second
# configure must remove exactly those, leaving the built libraries and a file of another kind.
#
# Inputs (via -D): SOURCE_DIR, WORK_DIR, CXX_COMPILER, GENERATOR, CMAKE_MIN.
#
################################################################################

FOREACH(_var SOURCE_DIR WORK_DIR CXX_COMPILER GENERATOR CMAKE_MIN)
	IF("${${_var}}" STREQUAL "")
		MESSAGE(FATAL_ERROR "CheckStaleModulesRemoved.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()
FILE(REMOVE_RECURSE ${WORK_DIR})
SET(_src ${WORK_DIR}/src)
SET(_bin ${WORK_DIR}/build)
FILE(WRITE ${_src}/m.cpp "int gem_stale_probe() { return 0; }\n")
FILE(WRITE ${_src}/CMakeLists.txt "CMAKE_MINIMUM_REQUIRED(VERSION ${CMAKE_MIN})
PROJECT(StaleModules LANGUAGES CXX)
SET(CMAKE_MODULE_PATH ${SOURCE_DIR}/CMakeModules)
ADD_LIBRARY(kept MODULE m.cpp)
ADD_LIBRARY(renamed MODULE m.cpp)
SET_TARGET_PROPERTIES(renamed PROPERTIES PREFIX lib OUTPUT_NAME renamed_new)
ADD_LIBRARY(shared SHARED m.cpp)
ADD_SUBDIRECTORY(sub)
INCLUDE(GemRemoveStaleModules)
CMAKE_LANGUAGE(DEFER CALL GEM_REMOVE_STALE_MODULES)
")
FILE(WRITE ${_src}/sub/CMakeLists.txt "ADD_LIBRARY(inner MODULE ../m.cpp)\n")

FUNCTION(_run)
	EXECUTE_PROCESS(COMMAND ${ARGN} RESULT_VARIABLE _status OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
	IF(NOT _status EQUAL 0)
		MESSAGE(FATAL_ERROR "'${ARGN}' failed (${_status}):\n${_out}")
	ENDIF()
ENDFUNCTION()
SET(_configure ${CMAKE_COMMAND} -S ${_src} -B ${_bin} -G ${GENERATOR}
	-DCMAKE_CXX_COMPILER=${CXX_COMPILER})
_run(${_configure})
_run(${CMAKE_COMMAND} --build ${_bin})

SET(_built ${_bin}/libkept.so ${_bin}/librenamed_new.so ${_bin}/libshared.so ${_bin}/sub/libinner.so)
SET(_stale ${_bin}/librenamed.so ${_bin}/libgone.so ${_bin}/sub/libinner_old.so)
SET(_other ${_bin}/notes.txt)
FOREACH(_file IN LISTS _stale _other)
	FILE(TOUCH ${_file})
ENDFOREACH()
_run(${_configure})

FOREACH(_file IN LISTS _built _other)
	IF(NOT EXISTS ${_file})
		MESSAGE(FATAL_ERROR "${_file} was removed, but the configuration builds it or it is no module")
	ENDIF()
ENDFOREACH()
FOREACH(_file IN LISTS _stale)
	IF(EXISTS ${_file})
		MESSAGE(FATAL_ERROR "${_file} is still there, though no target of the configuration builds it")
	ENDIF()
ENDFOREACH()
FILE(REMOVE_RECURSE ${WORK_DIR})
MESSAGE(STATUS "Configure removed the stale modules and kept the built ones")
