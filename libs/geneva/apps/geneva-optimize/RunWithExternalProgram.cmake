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
# Driver of the test GenevaOptimizeExternalProgram: geneva-optimize optimizes an external program
# through the shipped module GExternalEvaluatorIndividual, named by its plain name, as a user
# without a compiler does. In a fresh directory the program writes its configuration files
# (--update_configs), the key program_name of GExternalEvaluatorIndividual.json is set to the
# evaluator and max_iterations of GEvolutionaryAlgorithm.json to 3, and the run must end with a result.
#
# Inputs (passed via -D): PROGRAM (geneva-optimize), EVALUATOR (the external program), WORKDIR.
#
################################################################################

FOREACH(_var PROGRAM EVALUATOR WORKDIR)
	IF(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
		MESSAGE(FATAL_ERROR "RunWithExternalProgram.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()

FILE(REMOVE_RECURSE "${WORKDIR}")
FILE(MAKE_DIRECTORY "${WORKDIR}")

EXECUTE_PROCESS(
	COMMAND "${PROGRAM}" --individual GExternalEvaluatorIndividual --update_configs
	WORKING_DIRECTORY "${WORKDIR}"
	OUTPUT_VARIABLE _out ERROR_VARIABLE _out
	RESULT_VARIABLE _rc
)
SET(_config "${WORKDIR}/config/GExternalEvaluatorIndividual.json")
IF(NOT _rc EQUAL 0 OR NOT EXISTS "${_config}")
	MESSAGE(FATAL_ERROR "--update_configs failed (rc=${_rc}) or wrote no ${_config}:\n${_out}")
ENDIF()

FILE(READ "${_config}" _json)
STRING(JSON _json SET "${_json}" program_name value "\"${EVALUATOR}\"")
FILE(WRITE "${_config}" "${_json}")
# A few iterations: the limit is a key of the algorithm's file
SET(_ea_config "${WORKDIR}/config/GEvolutionaryAlgorithm.json")
FILE(READ "${_ea_config}" _json)
STRING(JSON _json SET "${_json}" max_iterations value 3)
FILE(WRITE "${_ea_config}" "${_json}")

EXECUTE_PROCESS(
	COMMAND "${PROGRAM}" --individual GExternalEvaluatorIndividual -a ea
	WORKING_DIRECTORY "${WORKDIR}"
	OUTPUT_VARIABLE _out ERROR_VARIABLE _out
	RESULT_VARIABLE _rc
)
IF(NOT _rc EQUAL 0 OR NOT _out MATCHES "Best result found[^\n]*\n  x\\[0\\] = [^\n]*\n  x\\[1\\] = ")
	MESSAGE(FATAL_ERROR "The run with the external program failed (rc=${_rc}):\n${_out}")
ENDIF()
MESSAGE(STATUS "geneva-optimize optimized the external program ${EVALUATOR}")
