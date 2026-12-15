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
# Driver for the tests that run the dietrich examples.
#
# Runs one example in an empty work directory and checks what it promises: it ends with status 0,
# and every file it says it writes exists and holds the name of the plot given as LABEL, so the
# declared series reached the output of each backend the example writes to.
#
# Input (passed via -D):
#   EXE      the example's executable
#   WORKDIR  the work directory (emptied before the run)
#   FILES    the files the example writes, separated by commas
#   LABEL    the name of a plot that each of these files must contain
#
################################################################################

FOREACH(_var EXE WORKDIR FILES LABEL)
	IF(NOT ${_var})
		MESSAGE(FATAL_ERROR "RunExample.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()

FILE(REMOVE_RECURSE "${WORKDIR}")
FILE(MAKE_DIRECTORY "${WORKDIR}")

EXECUTE_PROCESS(
	COMMAND "${EXE}"
	WORKING_DIRECTORY "${WORKDIR}"
	RESULT_VARIABLE _rc
	OUTPUT_VARIABLE _out
	ERROR_VARIABLE _err
	TIMEOUT 100
)
IF(NOT _rc EQUAL 0)
	MESSAGE(FATAL_ERROR "${EXE} ended with status ${_rc}\nstdout:\n${_out}\nstderr:\n${_err}")
ENDIF()

STRING(HEX "${LABEL}" _label_hex)
STRING(REPLACE "," ";" _files "${FILES}")
FOREACH(_f IN LISTS _files)
	IF(NOT EXISTS "${WORKDIR}/${_f}")
		MESSAGE(FATAL_ERROR "${EXE} did not write ${_f}")
	ENDIF()
	FILE(SIZE "${WORKDIR}/${_f}" _size)
	IF(_size EQUAL 0)
		MESSAGE(FATAL_ERROR "${EXE} wrote an empty ${_f}")
	ENDIF()
	# The file is compared as hex digits, so that a binary file (a .npz is a zip archive whose
	# manifest holds the plot names) is searched like a text; a match counts only where it starts on
	# a byte, that is at an even digit.
	FILE(READ "${WORKDIR}/${_f}" _content HEX)
	SET(_found FALSE)
	WHILE(NOT _found)
		STRING(FIND "${_content}" "${_label_hex}" _pos)
		IF(_pos EQUAL -1)
			BREAK()
		ENDIF()
		MATH(EXPR _odd "${_pos} % 2")
		IF(_odd EQUAL 0)
			SET(_found TRUE)
		ELSE()
			MATH(EXPR _next "${_pos} + 1")
			STRING(SUBSTRING "${_content}" ${_next} -1 _content)
		ENDIF()
	ENDWHILE()
	IF(NOT _found)
		MESSAGE(FATAL_ERROR "${_f} written by ${EXE} does not contain the plot name \"${LABEL}\"")
	ENDIF()
ENDFOREACH()

MESSAGE(STATUS "${EXE}: exit status 0; ${FILES} written, each with the plot \"${LABEL}\"")
