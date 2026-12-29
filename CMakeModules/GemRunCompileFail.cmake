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
# The run of a test that GEM_ADD_COMPILE_FAIL_TEST registered (CMakeModules/GemCompileFailTest.cmake
# says what it checks):
#
#   cmake -DBUILD_DIR=<build dir> -DBUILD_TARGET=<target> -DKIND=fails|control [-DEXPECT=<regex>]
#         -P GemRunCompileFail.cmake
#
# It builds the target, which compiles the one file of the case. KIND fails: the build must fail
# and its output match EXPECT. KIND control: the build must succeed without a warning.
#
################################################################################

IF(NOT BUILD_DIR OR NOT BUILD_TARGET OR NOT (KIND MATCHES "^(fails|control)$"))
	MESSAGE(FATAL_ERROR
		"GemRunCompileFail.cmake needs -DBUILD_DIR, -DBUILD_TARGET and -DKIND=fails|control")
ENDIF()

# In the C locale: a compiler translates its messages and sets typographic quotes as the user's locale
# says, and EXPECT is the English text with straight ones
EXECUTE_PROCESS(
	COMMAND ${CMAKE_COMMAND} -E env LC_ALL=C ${CMAKE_COMMAND} --build ${BUILD_DIR} --target ${BUILD_TARGET}
	RESULT_VARIABLE _status
	OUTPUT_VARIABLE _output
	ERROR_VARIABLE _output
)
# Without the colours of make and of the compiler, so that the expected text is matched as written
STRING(ASCII 27 _escape)
STRING(REGEX REPLACE "${_escape}\\[[0-9;]*[mK]" "" _output "${_output}")

IF(KIND STREQUAL "control")
	IF(NOT _status EQUAL 0)
		MESSAGE(FATAL_ERROR "${BUILD_TARGET}: the right use does not compile, so the case proves "
			"nothing:\n${_output}")
	ENDIF()
	IF(_output MATCHES "warning:")
		MESSAGE(FATAL_ERROR "${BUILD_TARGET}: the right use compiles with a warning:\n${_output}")
	ENDIF()
	MESSAGE(STATUS "${BUILD_TARGET}: the right use compiles")
ELSE()
	IF(_status EQUAL 0)
		MESSAGE(FATAL_ERROR "${BUILD_TARGET}: the mistake compiles -- the guard that refused it is "
			"gone:\n${_output}")
	ENDIF()
	IF(NOT _output MATCHES "${EXPECT}")
		MESSAGE(FATAL_ERROR "${BUILD_TARGET}: the mistake does not compile, but the output does not "
			"match '${EXPECT}' -- it failed for another reason:\n${_output}")
	ENDIF()
	MESSAGE(STATUS "${BUILD_TARGET}: the mistake does not compile, with the expected message")
ENDIF()
