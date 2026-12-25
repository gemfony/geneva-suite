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

SET ( EXECUTABLENAME GSimpleOptimizer )

SET ( ${EXECUTABLENAME}_SRCS
	GSimpleOptimizer.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		# GFunctionIndividual is not in the geneva library; compiled in via its object library (before the
		# Geneva/Boost libraries, the in-tree convention for an object library carrying archive registrations).
		GFunctionIndividual-obj
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES})


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK}
		)

# Materialize this example's configuration from the code defaults at build time (and overlay any
# config/config-overrides.json), instead of copying a hand-maintained set of shipped config files.
GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME}/config )

# The adaption file of the example joins the materialized configuration (after it, as POST_BUILD
# steps run in order): -a "ea(adaption=config/GSimpleOptimizerAdaption.json)". The meta-optimizer's
# process mode (example meta-optimizer) searches its numbers there.
ADD_CUSTOM_COMMAND ( TARGET ${EXECUTABLENAME} POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/GSimpleOptimizerAdaption.json
		${CMAKE_CURRENT_BINARY_DIR}/config/GSimpleOptimizerAdaption.json )

# End-to-end test on the materialized default configuration: the stall criterion halts the run after a
# few dozen iterations, well inside a second. The result is checked: one of 3 runs ends with a best
# result of at most 1e-2 (a parabola with its minimum 0).
GEM_ADD_BEST_OF_TEST(NAME ${EXECUTABLENAME} ATTEMPTS 3 BEST_BELOW 1e-2
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMAND ${EXECUTABLENAME} -a "ea(adaption=config/GSimpleOptimizerAdaption.json)")
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "geneva;example" TIMEOUT 120)
GEM_TEST_SIZE(${EXECUTABLENAME} S)

# The key record_best_fitness of GOptimizer.json: off (the default) the run writes no
# records/run_best_fitness.csv; on it records the best fitness of every reported iteration and of
# the last one there. Each run takes place in a fresh directory of its own below the build directory.
SET ( BEST_FITNESS_WORKDIR ${CMAKE_CURRENT_BINARY_DIR}/best-fitness )
FILE ( MAKE_DIRECTORY ${BEST_FITNESS_WORKDIR} )
FOREACH ( _record IN ITEMS false true )
	IF ( _record )
		SET ( _check "grep -q '^Evolutionary Algorithm,2,2,0,' records/run_best_fitness.csv" )
	ELSE ()
		SET ( _check "test ! -e records/run_best_fitness.csv" )
	ENDIF ()
	ADD_TEST ( NAME ${EXECUTABLENAME}RecordBestFitness-${_record}
		COMMAND sh -c "d=$(mktemp -d \"$PWD/run-XXXXXX\") && cd \"$d\" && mkdir config && printf '{ \"record_best_fitness\": { \"value\": ${_record} } }\\n' > config/GOptimizer.json && printf '{ \"max_iterations\": { \"value\": 3 } }\\n' > config/GEvolutionaryAlgorithm.json && \"$1\" > run.log 2>&1 && ${_check} && cd .. && rm -r \"$d\""
			sh $<TARGET_FILE:${EXECUTABLENAME}>
		WORKING_DIRECTORY ${BEST_FITNESS_WORKDIR} )
	SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}RecordBestFitness-${_record} PROPERTIES
		LABELS "geneva;example" TIMEOUT 60 )
	GEM_TEST_SIZE ( ${EXECUTABLENAME}RecordBestFitness-${_record} S )
ENDFOREACH ()

# A configuration file that cannot be applied ends the program with a clear message and the exit
# code 1 (the fatal report GOptimizer installs, common/GFatalReport.hpp), not with an abort and a
# core dump: a GOptimizer.json with a flat entry, in a directory of its own (the program writes
# nothing there, as it stops at that file).
SET ( CONFIG_ERROR_WORKDIR ${CMAKE_CURRENT_BINARY_DIR}/config-error )
FILE ( WRITE ${CONFIG_ERROR_WORKDIR}/config/GOptimizer.json "{ \"n_random_number_threads\": 0 }\n" )
SET_PROPERTY ( GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS ${CONFIG_ERROR_WORKDIR}/config/GOptimizer.json )
ADD_TEST ( NAME ${EXECUTABLENAME}ConfigError
	COMMAND ${CMAKE_COMMAND}
		-DCOMMAND=$<TARGET_FILE:${EXECUTABLENAME}>
		-DEXPECT_EXIT=1
		"-DEXPECT=Error: ;has the wrong form: 0;The program ends with the exit code 1"
		"-DREFUSE=terminate called"
		-DLIMIT=60
		-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake
	WORKING_DIRECTORY ${CONFIG_ERROR_WORKDIR} )
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}ConfigError PROPERTIES LABELS "geneva;example" TIMEOUT 120 )
GEM_TEST_SIZE ( ${EXECUTABLENAME}ConfigError S )

# A batch system warns a job before it ends it (Slurm: --signal=USR1@<s>). On SIGUSR1 or SIGHUP the
# run must end after its current iteration with 0, report the stop request and leave a final
# checkpoint that a second job continues from (checkpointRestart.sh says what it requires).
SET ( STOP_REQUEST_WORKDIR ${CMAKE_CURRENT_BINARY_DIR}/stop-request )
FILE ( MAKE_DIRECTORY ${STOP_REQUEST_WORKDIR} )
FOREACH ( _signal IN ITEMS USR1 HUP )
	ADD_TEST ( NAME ${EXECUTABLENAME}StopOn${_signal}
		COMMAND ${PROJECT_SOURCE_DIR}/libs/geneva/tests/checkpointRestart.sh ${_signal} 3 ea json
			config/GEvolutionaryAlgorithm.json checkpoints -- $<TARGET_FILE:${EXECUTABLENAME}>
		WORKING_DIRECTORY ${STOP_REQUEST_WORKDIR} )
	SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}StopOn${_signal} PROPERTIES LABELS "geneva;example"
		TIMEOUT 120 )
	GEM_TEST_SIZE ( ${EXECUTABLENAME}StopOn${_signal} S )
ENDFOREACH ()

# A run of every algorithm is resumed from its checkpoint, as a batch job is started again: job 1
# ends by its iteration limit, job 2 starts with --checkpoint from job 1's final checkpoint and goes on
# (checkpointRestart.sh says what it requires), once with checkpoints in the format json and once in
# binary; about 0.3 s per algorithm in a Debug build, so size S. Each entry of the list is
# <mnemonic>:<class_name> -- the algorithm's configuration file is config/<class_name>.json;
# GSimpleOptimizerCheckpointResumeCoversAll fails if the program offers an algorithm the list
# leaves out.
SET ( CHECKPOINT_RESUME_ALGORITHMS
	acor:GAntColonyOptimization
	cgd:GConjugateGradientDescent
	ea:GEvolutionaryAlgorithm
	gsa:GGeneralizedSimulatedAnnealing
	nm:GNelderMead
	ps:GParameterScan
	sepcma:GSepCmaEvolutionStrategy
	spso2011:GStandardPSO2011
	swarm:GSwarmAlgorithm )
SET ( CHECKPOINT_RESUME_WORKDIR ${CMAKE_CURRENT_BINARY_DIR}/checkpoint-resume )
FILE ( MAKE_DIRECTORY ${CHECKPOINT_RESUME_WORKDIR} )
SET ( _resumed_mnemonics "" )
FOREACH ( _entry IN LISTS CHECKPOINT_RESUME_ALGORITHMS )
	STRING ( REPLACE ":" ";" _pair ${_entry} )
	LIST ( GET _pair 0 _mnemonic )
	LIST ( GET _pair 1 _class_name )
	LIST ( APPEND _resumed_mnemonics ${_mnemonic} )
	ADD_TEST ( NAME ${EXECUTABLENAME}CheckpointResume-${_mnemonic}
		COMMAND ${PROJECT_SOURCE_DIR}/libs/geneva/tests/checkpointRestart.sh limit 3 ${_mnemonic}
			json,binary config/${_class_name}.json checkpoints -- $<TARGET_FILE:${EXECUTABLENAME}>
		WORKING_DIRECTORY ${CHECKPOINT_RESUME_WORKDIR} )
	SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}CheckpointResume-${_mnemonic} PROPERTIES
		LABELS "geneva;example" TIMEOUT 120 )
	GEM_TEST_SIZE ( ${EXECUTABLENAME}CheckpointResume-${_mnemonic} S )
ENDFOREACH ()
# The error estimation (errors) is one iteration that searches nothing: a run resumed from its final
# checkpoint has no iteration left, so this test has nothing to compare for it. That its checkpoint holds
# the estimate is checked by GenevaStandardTests ("The error estimation ... checkpoint").
LIST ( APPEND _resumed_mnemonics errors )
ADD_TEST ( NAME ${EXECUTABLENAME}CheckpointResumeCoversAll
	COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:${EXECUTABLENAME}>
		"-DLISTED=${_resumed_mnemonics}" "-DTESTS=checkpoint-resume tests"
		-P ${PROJECT_SOURCE_DIR}/libs/geneva/tests/CheckEveryAlgorithmListed.cmake
	WORKING_DIRECTORY ${CHECKPOINT_RESUME_WORKDIR} )
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}CheckpointResumeCoversAll PROPERTIES LABELS "geneva;example"
	TIMEOUT 120 )
GEM_TEST_SIZE ( ${EXECUTABLENAME}CheckpointResumeCoversAll S )

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
