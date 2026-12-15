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
################################################################################
#
# Driver of tests that run geneva-optimize once in a fresh, empty directory and check what it
# leaves there: exit code 0, the files of EXPECT_FILES present, the files of ABSENT_FILES absent,
# and none of the texts of FORBIDDEN_TEXTS in its output.
#
# Inputs (passed via -D): PROGRAM (geneva-optimize), WORKDIR, ARGS (the command-line arguments,
# separated by ';'); optional EXPECT_FILES, ABSENT_FILES (paths below WORKDIR, separated by
# ';') and FORBIDDEN_TEXTS (separated by ';').
#
################################################################################

FOREACH(_var PROGRAM WORKDIR ARGS)
	IF(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
		MESSAGE(FATAL_ERROR "RunInEmptyDirectory.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()

FILE(REMOVE_RECURSE "${WORKDIR}")
FILE(MAKE_DIRECTORY "${WORKDIR}")

EXECUTE_PROCESS(
	COMMAND "${PROGRAM}" ${ARGS}
	WORKING_DIRECTORY "${WORKDIR}"
	OUTPUT_VARIABLE _out ERROR_VARIABLE _out
	RESULT_VARIABLE _rc
)
IF(NOT _rc EQUAL 0)
	MESSAGE(FATAL_ERROR "geneva-optimize ${ARGS} ended with ${_rc}:\n${_out}")
ENDIF()
FOREACH(_file IN LISTS EXPECT_FILES)
	IF(NOT EXISTS "${WORKDIR}/${_file}")
		MESSAGE(FATAL_ERROR "geneva-optimize ${ARGS} wrote no ${_file}:\n${_out}")
	ENDIF()
ENDFOREACH()
FOREACH(_file IN LISTS ABSENT_FILES)
	IF(EXISTS "${WORKDIR}/${_file}")
		MESSAGE(FATAL_ERROR "geneva-optimize ${ARGS} wrote ${_file}:\n${_out}")
	ENDIF()
ENDFOREACH()
FOREACH(_text IN LISTS FORBIDDEN_TEXTS)
	STRING(FIND "${_out}" "${_text}" _at)
	IF(NOT _at EQUAL -1)
		MESSAGE(FATAL_ERROR "geneva-optimize ${ARGS} printed \"${_text}\":\n${_out}")
	ENDIF()
ENDFOREACH()
MESSAGE(STATUS "geneva-optimize ${ARGS} left the directory as expected")
