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
# Driver of the tests ConfigureRefuses_<case>: the sources, configured once more into a new
# directory with the case's settings, stop the configure with a message that matches EXPECT --
# a setting the build cannot honour is refused at configure time, not met later by a broken build
# or a broken test. Nothing is built. CUDA is skipped in every case.
# Inputs (via -D): SOURCE_DIR, WORK_DIR (removed and created anew), CXX_COMPILER, BOOST_DIR,
# ARGS (the case's settings, separated by "|"), EXPECT (a regular expression).
################################################################################

FOREACH(_var SOURCE_DIR WORK_DIR CXX_COMPILER BOOST_DIR ARGS EXPECT)
	IF(NOT DEFINED ${_var})
		MESSAGE(FATAL_ERROR "CheckConfigureRefuses.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()

STRING(REPLACE "|" ";" _args "${ARGS}")
FILE(REMOVE_RECURSE "${WORK_DIR}")
FILE(MAKE_DIRECTORY "${WORK_DIR}")
EXECUTE_PROCESS(
	COMMAND ${CMAKE_COMMAND} -S "${SOURCE_DIR}" -B "${WORK_DIR}/tree"
		-DCMAKE_CXX_COMPILER=${CXX_COMPILER} -DBoost_DIR=${BOOST_DIR} -DGEM_SKIP_CUDA=ON ${_args}
	OUTPUT_VARIABLE _out ERROR_VARIABLE _out
	RESULT_VARIABLE _rc)
FILE(WRITE "${WORK_DIR}/configure.log" "${_out}")
IF(_rc EQUAL 0)
	MESSAGE(FATAL_ERROR "The configure with ${_args} succeeded; it must stop with '${EXPECT}' "
		"(${WORK_DIR}/configure.log)")
ENDIF()
# CMake breaks the lines of a message: compare without the line breaks and indentation
STRING(REGEX REPLACE "\n *" " " _flat "${_out}")
IF(NOT _flat MATCHES "${EXPECT}")
	MESSAGE(FATAL_ERROR "The configure with ${_args} stopped, but not with '${EXPECT}' "
		"(${WORK_DIR}/configure.log)")
ENDIF()
MESSAGE(STATUS "The configure with ${_args} stops with '${EXPECT}'")
