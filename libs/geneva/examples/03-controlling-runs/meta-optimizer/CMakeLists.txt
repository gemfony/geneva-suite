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

SET ( EXECUTABLENAME GMetaOptimizer )

SET ( ${EXECUTABLENAME}_SRCS
	GMetaOptimizer.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES}
		# The program form's umbrella and the tuned individual are not in the geneva library; compiled
		# in via their object libraries (the in-process umbrella is a header-only template over the latter).
		GMetaOptimizerProgramIndividual-obj
		GFunctionIndividual-obj)


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK})


GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME}/config )

# A meta-optimization is an optimization whose every EVALUATION is itself a full optimization run, so
# its cost is the product of three budgets. The code defaults multiply out to a run of well over ten
# minutes, which is a convergence-scale run, not a development one (Inv 22). config-overrides.json
# therefore ships the demo with one sub-run per evaluation, a small child population and a short
# sub-EA -- the whole meta loop is still exercised, in seconds instead of minutes. Unlike example
# cuda-worker the budget belongs in the configuration rather than on the test's command line: none
# of these three knobs is reachable from the command line (they are keys of the meta individual's
# file and of the sub-EA's, which comes from its own factory; the --ea... options reach only the
# meta level, which is built from the configured EA), and a user who wants a convergence-scale
# meta-optimization raises them in the config, which is what it is for.
# The result is checked: one of 3 runs ends with a best result of at most 1e-2 (the best result of
# the inner runs on a parabola with its minimum 0). On an idle host about one run in eight ends
# above 1e-3, and under the load of a parallel ctest more; every run seen ended below 1e-2.
GEM_ADD_BEST_OF_TEST(NAME ${EXECUTABLENAME} ATTEMPTS 3 BEST_BELOW 1e-2
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMAND ${EXECUTABLENAME})
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "geneva;example" TIMEOUT 300
	FIXTURES_REQUIRED GMetaOptimizer_fresh FIXTURES_SETUP GMetaOptimizer_figure)
GEM_TEST_SIZE(${EXECUTABLENAME} M)

# The progress figure of the run titles the curve of the best result as such. The figure of an
# earlier run is removed first, so that only this run's counts.
ADD_TEST(NAME GMetaOptimizerFigureRemoved
	COMMAND ${CMAKE_COMMAND} -E rm -f ${CMAKE_CURRENT_BINARY_DIR}/records/meta_optimization.C)
SET_TESTS_PROPERTIES(GMetaOptimizerFigureRemoved PROPERTIES LABELS "geneva;example"
	FIXTURES_SETUP GMetaOptimizer_fresh)
GEM_TEST_SIZE(GMetaOptimizerFigureRemoved S)
ADD_TEST(NAME GMetaOptimizerBestTitle
	COMMAND ${CMAKE_COMMAND} -E cat ${CMAKE_CURRENT_BINARY_DIR}/records/meta_optimization.C)
SET_TESTS_PROPERTIES(GMetaOptimizerBestTitle PROPERTIES LABELS "geneva;example"
	FIXTURES_REQUIRED GMetaOptimizer_figure
	PASS_REGULAR_EXPRESSION "SetTitle[(]\"Best result as a function of the iteration\"[)]")
GEM_TEST_SIZE(GMetaOptimizerBestTitle S)

# A meta-run is a batch job like any other: job 1 ends by its iteration limit (limit) or on the batch
# warning SIGUSR1 (an interrupted meta-iteration is dropped, the final checkpoint holds the state
# before it), job 2 goes on from the final checkpoint with --checkpoint (checkpointRestart.sh says what it
# requires). The meta level is the program's default algorithm, built from the configured EA, so the
# script passes no -a ("+ea"); the example's configuration keeps every sub-run short.
# The in-process tuning description of the tests: a small population, so that a sub-run is cheap
FILE ( GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/config/GMetaOptimizerInProcessTuning.json CONTENT "{
  \"knobs\": [
    { \"file\": \"GSubEvolutionaryAlgorithm.json\", \"key\": \"population/n_parents\", \"type\": \"int\",
      \"lower\": 1, \"upper\": 3, \"init\": 1 },
    { \"file\": \"GSubEvolutionaryAlgorithm.json\", \"key\": \"population/size\", \"type\": \"int\",
      \"lower\": 6, \"upper\": 25, \"init\": 6 },
    { \"file\": \"GSubEvolutionaryAlgorithm.json\", \"key\": \"amalgamation_probability\",
      \"type\": \"double\", \"lower\": 0, \"upper\": 1, \"init\": 0 } ]
}
" )
SET_PROPERTY ( GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS
	${CMAKE_CURRENT_BINARY_DIR}/config/GMetaOptimizerInProcessTuning.json )

SET ( META_RESTART_WORKDIR ${CMAKE_CURRENT_BINARY_DIR}/checkpoint-restart )
FILE ( MAKE_DIRECTORY ${META_RESTART_WORKDIR} )
FOREACH ( _mode IN ITEMS limit USR1 )
	ADD_TEST ( NAME ${EXECUTABLENAME}Restart-${_mode}
		COMMAND ${PROJECT_SOURCE_DIR}/libs/geneva/tests/checkpointRestart.sh ${_mode} 3 +ea json
			config/GEvolutionaryAlgorithm.json checkpoints ${CMAKE_CURRENT_BINARY_DIR}/config
			-- $<TARGET_FILE:${EXECUTABLENAME}>
		WORKING_DIRECTORY ${META_RESTART_WORKDIR} )
	SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}Restart-${_mode} PROPERTIES LABELS "geneva;example"
		TIMEOUT 150 )
	GEM_TEST_SIZE ( ${EXECUTABLENAME}Restart-${_mode} S )
ENDFOREACH ()

# The same in the process mode (--tune_program): every sub-optimization is a run of example
# simple-optimizer with generated configuration files, a few iterations each (the budget grows
# from 2 to at most 10), one run at a time. The tuning description names the program and its
# materialized configuration in the build tree, so it is generated here.
SET ( PROGRAM_MODE_CONFIG ${CMAKE_CURRENT_BINARY_DIR}/program-mode/config )
FILE ( GENERATE OUTPUT ${PROGRAM_MODE_CONFIG}/GMetaOptimizerTuning.json CONTENT "{
  \"program\": \"$<TARGET_FILE:GSimpleOptimizer>\",
  \"arguments\": [ \"-a\", \"ea(adaption=config/GSimpleOptimizerAdaption.json)\" ],
  \"base_config_directory\": \"$<TARGET_FILE_DIR:GSimpleOptimizer>/config\",
  \"fixed\": { \"GEvolutionaryAlgorithm.json\":
    { \"max_stall_iterations\": 0, \"checkpoint\": { \"interval\": 0 }, \"report_interval\": 1 } },
  \"knobs\": [
    { \"file\": \"GEvolutionaryAlgorithm.json\", \"key\": \"population/size\", \"type\": \"int\",
      \"lower\": 6, \"upper\": 30, \"init\": 12 },
    { \"file\": \"GSimpleOptimizerAdaption.json\", \"key\": \"defaults/double/sigma\", \"type\": \"double\",
      \"lower\": 0.001, \"upper\": 0.5, \"init\": 0.025 } ],
  \"budget\": { \"file\": \"GEvolutionaryAlgorithm.json\", \"key\": \"max_iterations\",
    \"start\": 2, \"factor\": 1.5, \"cap\": 10 }
}
" )
SET_PROPERTY ( GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS
	${PROGRAM_MODE_CONFIG}/GMetaOptimizerTuning.json )
FOREACH ( _mode IN ITEMS limit USR1 )
	ADD_TEST ( NAME ${EXECUTABLENAME}ProgramRestart-${_mode}
		COMMAND ${PROJECT_SOURCE_DIR}/libs/geneva/tests/checkpointRestart.sh ${_mode} 3 +ea json
			config/GEvolutionaryAlgorithm.json checkpoints ${PROGRAM_MODE_CONFIG}
			-- $<TARGET_FILE:${EXECUTABLENAME}> --tune_program
		WORKING_DIRECTORY ${META_RESTART_WORKDIR} )
	SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}ProgramRestart-${_mode} PROPERTIES
		LABELS "geneva;example" TIMEOUT 150 )
	GEM_TEST_SIZE ( ${EXECUTABLENAME}ProgramRestart-${_mode} M )
ENDFOREACH ()

# A stop request during the first meta-iteration: the program it tunes asks for the stop itself,
# so every candidate of the first meta-iteration is interrupted. Nothing was evaluated, so the run
# ends regularly without a result: exit 0, one message, no checkpoint.
SET ( FIRST_STOP_DIR ${CMAKE_CURRENT_BINARY_DIR}/program-mode-first-stop )
FILE ( GENERATE OUTPUT ${FIRST_STOP_DIR}/config/GMetaOptimizerTuning.json CONTENT "{
  \"program\": \"/bin/sh\", \"arguments\": [ \"-c\", \"kill -USR1 $PPID; exec sleep 30\" ],
  \"base_config_directory\": \"$<TARGET_FILE_DIR:GSimpleOptimizer>/config\",
  \"knobs\": [ { \"file\": \"GSimpleOptimizerAdaption.json\", \"key\": \"defaults/double/sigma\", \"type\": \"double\",
      \"lower\": 0.001, \"upper\": 0.5, \"init\": 0.025 } ],
  \"budget\": { \"file\": \"GEvolutionaryAlgorithm.json\", \"key\": \"max_iterations\",
    \"start\": 2, \"factor\": 1, \"cap\": 2 }
}
" )
FILE ( WRITE ${FIRST_STOP_DIR}/config/GEvolutionaryAlgorithm.json "{ \"population\": { \"size\": { \"value\": 8 }, \"n_parents\": { \"value\": 2 } }, \"checkpoint\": { \"interval\": { \"value\": 1 } } }\n" )
SET_PROPERTY ( GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS
	${FIRST_STOP_DIR}/config/GMetaOptimizerTuning.json ${FIRST_STOP_DIR}/config/GEvolutionaryAlgorithm.json )
ADD_TEST ( NAME ${EXECUTABLENAME}ProgramStopInFirstIteration
	COMMAND sh -c "d=$(mktemp -d \"$PWD/run-XXXXXX\") && cp -r config \"$d\"/ && cd \"$d\" && timeout -k 10 60 \"$1\" --tune_program > run.log 2>&1 && grep -q 'stopped before anything was evaluated' run.log && test ! -e checkpoints && cd .. && rm -r \"$d\""
		sh $<TARGET_FILE:${EXECUTABLENAME}>
	WORKING_DIRECTORY ${FIRST_STOP_DIR} )
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}ProgramStopInFirstIteration PROPERTIES
	LABELS "geneva;example" TIMEOUT 90 )
GEM_TEST_SIZE ( ${EXECUTABLENAME}ProgramStopInFirstIteration S )

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
