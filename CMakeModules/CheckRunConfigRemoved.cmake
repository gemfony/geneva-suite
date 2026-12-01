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
# Driver of the test RunWrittenConfigRemovedChecked: a configuration file an earlier run of an
# older tree left in the build tree reaches no test (GemRemoveRunConfig.cmake).
#
#  1. Every CTest entry of the build tree requires the fixture FIXTURE, whose setup is the entry
#     of that name; every path that entry keeps exists ("ctest --show-only=json-v1").
#  2. In a tree of its own (WORK, never the build tree, whose tests run beside this one): a
#     GOptimizer.json with a key the program does not know makes PROGRAM --help fail; after the
#     remover ran, it succeeds. Run-written files are gone, also in a nested directory; a kept
#     file and a kept directory stay, a file beside the kept file goes.
#  3. A build tree that holds the source tree is refused, and nothing in it is removed.
#
# Inputs (via -D): CTEST, BUILD_DIR, WORK, SOURCE_DIR, PROGRAM (geneva-optimize), REMOVER
# (GemRemoveRunConfig.cmake), FIXTURE (GEM_RUN_CONFIG_FIXTURE).
#
################################################################################

FOREACH(_var CTEST BUILD_DIR WORK SOURCE_DIR PROGRAM REMOVER FIXTURE)
	IF(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
		MESSAGE(FATAL_ERROR "CheckRunConfigRemoved.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()

# 1. The entries
EXECUTE_PROCESS(COMMAND "${CTEST}" --show-only=json-v1 WORKING_DIRECTORY "${BUILD_DIR}"
	OUTPUT_VARIABLE _json ERROR_VARIABLE _err RESULT_VARIABLE _rc)
IF(NOT _rc EQUAL 0)
	MESSAGE(FATAL_ERROR "ctest --show-only=json-v1 failed (${_rc}): ${_err}")
ENDIF()
STRING(JSON _n LENGTH "${_json}" tests)
MATH(EXPR _last "${_n} - 1")
SET(_without "")
SET(_setup "")
FOREACH(_i RANGE ${_last})
	STRING(JSON _name GET "${_json}" tests ${_i} name)
	STRING(JSON _test GET "${_json}" tests ${_i})
	IF(_name STREQUAL FIXTURE)
		STRING(JSON _setup GET "${_test}" command)
	ELSEIF(NOT _test MATCHES "\"FIXTURES_REQUIRED\"[^]]*\"${FIXTURE}\"")
		LIST(APPEND _without "${_name}")
	ENDIF()
ENDFOREACH()
IF(_setup STREQUAL "" OR NOT _setup MATCHES "-DKEEP=([^\"]*)\"")
	MESSAGE(FATAL_ERROR "No entry ${FIXTURE} with a KEEP list: nothing removes the configuration "
		"files earlier runs wrote")
ENDIF()
STRING(REPLACE "|" ";" _kept "${CMAKE_MATCH_1}")
FOREACH(_path IN LISTS _kept)
	IF(NOT EXISTS "${_path}")
		MESSAGE(FATAL_ERROR "${FIXTURE} keeps ${_path}, which does not exist (a misspelt "
			"GEM_GENERATED_CONFIG_PATHS entry would let the fixture remove the file meant)")
	ENDIF()
ENDFOREACH()
IF(_without)
	LIST(JOIN _without "\n  " _names)
	MESSAGE(FATAL_ERROR "Entries that do not require the fixture ${FIXTURE}, so that they may "
		"read a configuration file an older tree wrote (register them with GEM_TEST_SIZE):\n  "
		"${_names}")
ENDIF()
MESSAGE(STATUS "All ${_n} entries require ${FIXTURE}")

# 2. A tree of its own
FILE(REMOVE_RECURSE "${WORK}")
SET(_stale "{ \"individual_plugin_path\": { \"value\": \"\" } }\n")
FILE(WRITE "${WORK}/run/config/GOptimizer.json" "${_stale}")
FILE(WRITE "${WORK}/run/rank-0/config/GOptimizer.json" "${_stale}")
FILE(WRITE "${WORK}/generated/config/GOptimizer.json" "${_stale}")
FILE(WRITE "${WORK}/generated/config/GEvolutionaryAlgorithm.json" "${_stale}")
FILE(WRITE "${WORK}/materialized/config/GOptimizer.json" "${_stale}")
FUNCTION(crcr_help _expect_rc _expect_out)
	EXECUTE_PROCESS(COMMAND "${PROGRAM}" --help WORKING_DIRECTORY "${WORK}/run"
		OUTPUT_VARIABLE _out ERROR_VARIABLE _out RESULT_VARIABLE _rc TIMEOUT 30)
	IF(NOT _rc STREQUAL _expect_rc OR NOT _out MATCHES "${_expect_out}")
		MESSAGE(FATAL_ERROR "${PROGRAM} --help ended with ${_rc}, not ${_expect_rc}, or did not say "
			"\"${_expect_out}\":\n${_out}")
	ENDIF()
ENDFUNCTION()
crcr_help(1 "unknown key \"individual_plugin_path\"")
EXECUTE_PROCESS(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK} -DSOURCE_DIR=${SOURCE_DIR}
	"-DKEEP=${WORK}/generated/config/GOptimizer.json|${WORK}/materialized/config"
	-P "${REMOVER}" RESULT_VARIABLE _rc)
IF(NOT _rc EQUAL 0)
	MESSAGE(FATAL_ERROR "The remover ended with ${_rc} on ${WORK}")
ENDIF()
FOREACH(_file run/config/GOptimizer.json run/rank-0/config/GOptimizer.json
		generated/config/GEvolutionaryAlgorithm.json)
	IF(EXISTS "${WORK}/${_file}")
		MESSAGE(FATAL_ERROR "The run-written ${_file} was not removed")
	ENDIF()
ENDFOREACH()
FOREACH(_file generated/config/GOptimizer.json materialized/config/GOptimizer.json)
	IF(NOT EXISTS "${WORK}/${_file}")
		MESSAGE(FATAL_ERROR "The generated ${_file} was removed")
	ENDIF()
ENDFOREACH()
crcr_help(0 "--individual")
MESSAGE(STATUS "A stale file is refused before the remover ran and gone after it; generated stay")

# 3. A build tree that holds the source tree
FILE(WRITE "${WORK}/source/config/GOptimizer.json" "${_stale}")
EXECUTE_PROCESS(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK} -DSOURCE_DIR=${WORK}/source
	-P "${REMOVER}" RESULT_VARIABLE _rc OUTPUT_QUIET ERROR_QUIET)
IF(_rc EQUAL 0 OR NOT EXISTS "${WORK}/source/config/GOptimizer.json")
	MESSAGE(FATAL_ERROR "The remover did not refuse a build tree that holds the source tree")
ENDIF()
MESSAGE(STATUS "A build tree that holds the source tree is refused")
FILE(REMOVE_RECURSE "${WORK}")
