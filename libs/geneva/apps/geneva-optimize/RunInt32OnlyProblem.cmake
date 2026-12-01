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
# Driver of the test GenevaOptimizeInt32OnlyProblem: geneva-optimize runs a module whose problem
# has int32 parameters only, for one iteration, in a fresh directory. The run must end with exit
# code 0 and print each of the three parameters.
#
# Inputs (passed via -D): PROGRAM (geneva-optimize), MODULE (the module), WORKDIR.
#
################################################################################

FOREACH(_var PROGRAM MODULE WORKDIR)
	IF(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
		MESSAGE(FATAL_ERROR "RunInt32OnlyProblem.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()

FILE(REMOVE_RECURSE "${WORKDIR}")
FILE(WRITE "${WORKDIR}/config/GEvolutionaryAlgorithm.json" "{ \"max_iterations\": { \"value\": 1 } }\n")

EXECUTE_PROCESS(
	COMMAND "${PROGRAM}" --individual "${MODULE}" -a ea
	WORKING_DIRECTORY "${WORKDIR}"
	OUTPUT_VARIABLE _out ERROR_VARIABLE _out
	RESULT_VARIABLE _rc
)
SET(_line "  int32\\[[0-9]\\] = [0-9]\n")
IF(NOT _rc EQUAL 0 OR NOT _out MATCHES "Best result found[^\n]*\n${_line}${_line}${_line}")
	MESSAGE(FATAL_ERROR "The run of the int32-only problem failed (rc=${_rc}):\n${_out}")
ENDIF()
MESSAGE(STATUS "geneva-optimize printed the int32 parameters of the best result")
