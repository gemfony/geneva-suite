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
# Driver of the test RunBestOfRetries: GemRunBestOf.cmake runs a program again only when it says, with the
# exit code 75, that its search did not reach the expected result this time. Four small programs, each a
# shell script that notes its runs in a file, stand for the cases: one that succeeds in the third run, one
# that never does, one with another exit code and one that crashes.
#
# Inputs (via -D): SOURCE_DIR, WORK_DIR.
#
################################################################################

FOREACH(_var SOURCE_DIR WORK_DIR)
	IF("${${_var}}" STREQUAL "")
		MESSAGE(FATAL_ERROR "CheckRunBestOf.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()
FILE(REMOVE_RECURSE ${WORK_DIR})

# _check(<name> <the end of the program> <PASSES|FAILS> <the runs expected> <a text of the output>)
FUNCTION(_check _name _end _expected _n_expected _text)
	SET(_runs ${WORK_DIR}/${_name}.runs)
	SET(_program ${WORK_DIR}/${_name}.sh)
	FILE(WRITE ${_program} "echo run >> ${_runs}\nn=$(wc -l < ${_runs})\n${_end}\n")
	EXECUTE_PROCESS(COMMAND ${CMAKE_COMMAND} -DPROGRAM=/bin/sh -DARGS=${_program} -DATTEMPTS=3
			-P ${SOURCE_DIR}/CMakeModules/GemRunBestOf.cmake
		RESULT_VARIABLE _status OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
	SET(_result FAILS)
	IF(_status EQUAL 0)
		SET(_result PASSES)
	ENDIF()
	FILE(STRINGS ${_runs} _lines)
	LIST(LENGTH _lines _n)
	# A message of CMake is broken into lines
	STRING(REGEX REPLACE "[ \n]+" " " _out "${_out}")
	STRING(FIND "${_out}" "${_text}" _at)
	IF(NOT _result STREQUAL _expected OR NOT _n EQUAL _n_expected OR _at EQUAL -1)
		MESSAGE(FATAL_ERROR "${_name}: it ${_result} after ${_n} run(s), expected: ${_expected} after "
			"${_n_expected} with the text '${_text}':\n${_out}")
	ENDIF()
ENDFUNCTION()

_check(third-time "[ $n -lt 3 ] && exit 75; exit 0" PASSES 3 "attempt 2 of 3 failed (exit 75)")
_check(never "exit 75" FAILS 3 "all 3 attempts")
_check(other-code "exit 1" FAILS 1 "attempt 1 of 3")
_check(crash "kill -SEGV $$" FAILS 1 "attempt 1 of 3")
