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

SET ( EXECUTABLENAME GenevaStandardTests )

SET ( ${EXECUTABLENAME}_SRCS
	GenevaStandardTests.cpp
	GAlgorithmContractTests.cpp
	GSearchDirectionTests.cpp
	GStartIndividualsTests.cpp
	GAlgorithmStressTests.cpp
	GMetaStressTests.cpp
	GAlgorithmSettingsTests.cpp
	GLineSearchTests.cpp
	GDescentBoundsTests.cpp
	GDescentTrialsTests.cpp
	GHesseErrorTests.cpp
	GErrorEstimationTests.cpp
	GAuxiliaryStoreTests.cpp
	GAdaptionKernelTests.cpp
	GGenomeTests.cpp
	GGenomeBuilderTests.cpp
	GParameterPropertyParserTests.cpp
	GDelayIndividualTests.cpp
	GOptimizerRefusalsTests.cpp
	GOptimizerChainTests.cpp
	GLayoutContainerTests.cpp
	GGenomeProcessingTests.cpp
	GNormalizedGenomeTests.cpp
	GGenomePropertyTests.cpp
	GOptimizationAlgorithmsTests.cpp
	GStandardPSO2011Tests.cpp
	GParameterScanGridTests.cpp
	GResumeRunStateTests.cpp
	GAntColonyOptimizationTests.cpp
	GGeneralizedSimulatedAnnealingTests.cpp
	GOABenchmark.cpp
	GEvolutionaryAlgorithmModesTests.cpp
	GAdaptionConfigTests.cpp
	GSharedConsumerTests.cpp
	GProgressPlotMonitorTests.cpp
	GConstraintTests.cpp
	GLateReturnIntegrationTests.cpp
	GLostReturnTests.cpp
	GContentDemandTests.cpp
	GFaultInjectorTests.cpp
	GNeuralNetworkDataTests.cpp
	GNeuralNetworkIndividualTests.cpp
	GPersonalityTraitsTests.cpp
	GSepCmaEvolutionStrategyTests.cpp
	GTestIndividualsTests.cpp
	GIndividualSettingsTests.cpp
	GBenchmarkFunctionsTests.cpp
	GSettingDescriptionsTests.cpp
	GExternalEvaluatorIndividualTests.cpp
	GExternalPostOptimizerTests.cpp
	GMetaOptimizerTests.cpp
	GSelfRegistrationTests.cpp
	GIndividualKitTests.cpp
	GParetoTests.cpp
	GPopulationToolsTests.cpp
	GGlobalNamesTests.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)
# Linked with exported symbols: the default consumer comes from Geneva's module "threads", and the tests
# count the consumers it builds through a static of the consumer's class, which the module shares
# with the program only then.
SET_TARGET_PROPERTIES(${EXECUTABLENAME} PROPERTIES ENABLE_EXPORTS ON)

SET(LIBRARIES_TO_LINK
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES}
		Catch2::Catch2WithMain
		# These individuals are not compiled into the geneva library; the tests construct and serialize
		# them directly, so they link the individuals' object libraries (which carry their registration).
		GLineFitIndividual-obj
		GNeuralNetworkIndividual-obj
		GExternalEvaluatorIndividual-obj
		GFunctionIndividual-obj
		GParetoBenchmarkIndividual-obj
		GMetaOptimizerProgramIndividual-obj
		# The test individuals (libs/geneva/tests/individuals)
		GTestIndividual1-obj
		GTestIndividual2-obj
		GTestIndividual3-obj)


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK})
# GLostReturnTests runs an algorithm over courtier's in-process transport (GInProcessPeer.hpp, a
# header of courtier's tests)
TARGET_INCLUDE_DIRECTORIES(${EXECUTABLENAME} PRIVATE ${PROJECT_SOURCE_DIR}/libs/courtier/tests/UnitTests)

# The batch path end to end: the evaluator program of courtier's tests evaluates the batches
ADD_DEPENDENCIES(${EXECUTABLENAME} GBatchTestEvaluator)
TARGET_COMPILE_DEFINITIONS(${EXECUTABLENAME} PRIVATE
	GEM_BATCH_TEST_EVALUATOR="$<TARGET_FILE:GBatchTestEvaluator>")

# The tests of the "mpi" options are compiled only when that consumer is built
IF (GEM_MPI_CONSUMER_ENABLED)
	TARGET_COMPILE_DEFINITIONS(${EXECUTABLENAME} PRIVATE GEM_BUILD_WITH_MPI_CONSUMER)
ENDIF ()


#
# Deliberately broken modules, for the loader's negative paths. Each is a real shared object, built with
# exactly the recipe a genuine module uses (_geneva_add_individual_module: no Geneva libraries linked,
# pinned ABI flags), carrying one specific defect. The unit tests really dlopen them, so the
# rejection is proved through the whole loader path rather than against a hand-made in-process struct.
# Their paths are handed to the test executable as compile definitions -- nothing has to be installed; the
# tests name the definitions, so the executable does not compile without them. The three consumer modules among them are
# refused by courtier's consumer handler for GGenome (a launcher loads consumers, not Geneva's loader).
#
SET(GENEVA_BAD_MODULES
	GStaleAbiModule
	GManifestSizeModule
	GContributionSizeModule
	GUnknownKindModule
	GNoContributionsModule
	GNullFactoryModule
	GForeignSubjectModule
	GNullSubjectModule
	GMnemonicMismatchModule)

FOREACH(_bad_module ${GENEVA_BAD_MODULES})
	_geneva_add_individual_module(${_bad_module} badmodules/${_bad_module}.cpp)
	ADD_DEPENDENCIES(${EXECUTABLENAME} ${_bad_module})
ENDFOREACH()

TARGET_COMPILE_DEFINITIONS(${EXECUTABLENAME} PRIVATE
	# The adaption files of Geneva's individuals: the tests run with the numbers shipped for them
	"GENEVA_ADAPTION_DIR=\"${PROJECT_SOURCE_DIR}/libs/geneva/adaption\""
	# The configuration files the tree ships (the generated reference): a test runs every algorithm
	# with the file of its defaults
	"GENEVA_CONFIG_REFERENCE_DIR=\"${PROJECT_SOURCE_DIR}/docs/config-reference/config\""
	"GENEVA_TEST_MODULE_STALE_ABI=\"$<TARGET_FILE:GStaleAbiModule>\""
	"GENEVA_TEST_MODULE_UNKNOWN_KIND=\"$<TARGET_FILE:GUnknownKindModule>\""
	"GENEVA_TEST_MODULE_NO_CONTRIBUTIONS=\"$<TARGET_FILE:GNoContributionsModule>\""
	"GENEVA_TEST_MODULE_NULL_FACTORY=\"$<TARGET_FILE:GNullFactoryModule>\""
	"GENEVA_TEST_MODULE_MANIFEST_SIZE=\"$<TARGET_FILE:GManifestSizeModule>\""
	"GENEVA_TEST_MODULE_CONTRIBUTION_SIZE=\"$<TARGET_FILE:GContributionSizeModule>\""
	"GENEVA_TEST_MODULE_FOREIGN_SUBJECT=\"$<TARGET_FILE:GForeignSubjectModule>\""
	"GENEVA_TEST_MODULE_NULL_SUBJECT=\"$<TARGET_FILE:GNullSubjectModule>\""
	"GENEVA_TEST_MODULE_MNEMONIC_MISMATCH=\"$<TARGET_FILE:GMnemonicMismatchModule>\""
	# A perfectly good shared library that is not a Geneva module at all -- the "you pointed me at
	# something else" path. Geneva's own library is the one guaranteed to be there.
	"GENEVA_TEST_NOT_A_MODULE=\"$<TARGET_FILE:${GENEVA_LIBNAME}>\""
	# The compiler of this build: a test compiles the C++ header GNeuralNetworkIndividual writes for
	# the trained network, as a user's program would.
	"GENEVA_TEST_CXX_COMPILER=\"${CMAKE_CXX_COMPILER}\"")

#
# Every entry of this directory gets a TIMEOUT by its size, through GENEVA_UNIT_TEST_SIZE() below: a case
# that can turn red only by hanging (a deadlock in a consumer, a pool or a lock) is ended and red at
# that limit, not after CTest's default of 1500 s. Each limit lies several times above what an entry
# of the size takes on a loaded host, so that only a hang reaches it: S 120 s, M 300 s, L 600 s,
# XL 1800 s (a multiple of these in a ThreadSanitizer build, GemTestSize.cmake).
#
FUNCTION(GENEVA_UNIT_TEST_SIZE _test _size)
	SET(_limit_S 120)
	SET(_limit_M 300)
	SET(_limit_L 600)
	SET(_limit_XL 1800)
	GEM_TEST_SIZE(${_test} ${_size})
	SET_TESTS_PROPERTIES(${_test} PROPERTIES TIMEOUT ${_limit_${_size}})
ENDFUNCTION()

#
# CTest registration: the binary is registered as SHARDS, not as one entry.
#
# As a single entry this suite would be the serial long pole of the whole test run -- it takes as
# long on its own as every other test put together, so `ctest -j` could never finish faster than it.
# Nothing in it is genuinely sequential: the cost is concentrated in a handful of convergence
# measurements. Registering test-spec subsets of the SAME binary lets CTest overlap them. No test
# code moves; the executable is unchanged and still runs everything when invoked by hand.
#
# The specs are chosen by measured cost, heaviest first, so the shards are balanced rather than
# merely equal in case count, and each per-commit shard stays within its size M. A single TEST_CASE is
# atomic, so the two EA convergence cases set the floor for the whole suite and are shards of their own.
#
# The first three are convergence runs (Invariant 22): they carry the label XL and run before a release,
# not in the per-commit gate. The short GSA check ([gsa-short]) stays in the gate, in the [oa] shard.
#
# Measured serially (ctest -j1) in a Debug build on a loaded host; under ctest -j8 they take two to
# four times as long:
#
#   spec                    what it selects                                     measured  size
#   [highdim10k]            one EA convergence case, n = 10000                  ~9 s      XL
#   [highdim]               one EA convergence case, high-dim                   ~10 s     XL
#   [gsa]                   the annealing convergence cases                     ~14 s     XL
#   [net]                   the cases that really open a loopback socket (own   ~5 s      M
#                           shard so networked work overlaps CPU-bound work)
#   [contract]              the contract every registered algorithm meets       ~1 s      M
#   [hard-random-1] to -3   every algorithm on hard problems drawn at random    ~9 s each M
#   [hard-limits]           every algorithm with the limits of the types        ~5 s      M
#   [hard-meta]             the in-process meta-optimization on hard problems   ~1 s      M
#   [oa][ea]~<the above>    the algorithm-level cases of the evolutionary       ~5 s      M
#                           algorithm
#   [oa]~<the above>        the other algorithm-level cases                     ~6 s      M
#   [pareto]~<the above>    Pareto fronts, archives and hypervolumes            ~5 s      M
#   [individual-kit]~<...>  the kit of individual checks over every individual  ~4 s      M
#   [meta]~<the above>      the meta-optimizer                                  ~3 s      M
#   ~<all of the above>     everything else                                     ~6 s      M
#
# Each spec excludes the tags claimed before it, so the shards are disjoint. The last one is the
# CATCH-ALL: a newly added TEST_CASE lands in it automatically instead of falling out of the suite.
# That the specs really do partition the case list is not assumed --
# GenevaStandardTests-shard-completeness proves it on every run (see CheckShardCompleteness.cmake).
#
SET(_xl "~[highdim10k]~[highdim]~[gsa]")
SET(_hard "~[hard-random-1]~[hard-random-2]~[hard-random-3]~[hard-limits]~[hard-meta]")
SET(GENEVA_STANDARD_TEST_SHARDS
	"ea-highdim10k"  XL "[highdim10k]"
	"ea-highdim"     XL "[highdim]"
	"gsa"            XL "[gsa]"
	"net"            M  "[net]"
	"contract"       M  "[contract]"
	"hard-random-1"  M  "[hard-random-1]"
	"hard-random-2"  M  "[hard-random-2]"
	"hard-random-3"  M  "[hard-random-3]"
	"hard-limits"    M  "[hard-limits]"
	"hard-meta"      M  "[hard-meta]"
	"oa-ea"          M  "[oa][ea]${_xl}~[net]~[contract]${_hard}"
	"oa"             M  "[oa]~[ea]${_xl}~[net]~[contract]${_hard}"
	"pareto"         M  "[pareto]~[oa]${_xl}~[net]~[contract]${_hard}"
	"individual-kit" M  "[individual-kit]~[pareto]~[oa]${_xl}~[net]~[contract]${_hard}"
	"meta"           M  "[meta]~[individual-kit]~[pareto]~[oa]${_xl}~[net]~[contract]${_hard}"
	"core"           M  "~[meta]~[individual-kit]~[pareto]~[oa]${_xl}~[net]~[contract]${_hard}")

SET(GENEVA_STANDARD_TEST_SPECS "")
LIST(LENGTH GENEVA_STANDARD_TEST_SHARDS _n_shard_entries)
MATH(EXPR _last_shard_index "${_n_shard_entries} / 3 - 1")
FOREACH(_i RANGE ${_last_shard_index})
	MATH(EXPR _name_index "${_i} * 3")
	MATH(EXPR _size_index "${_i} * 3 + 1")
	MATH(EXPR _spec_index "${_i} * 3 + 2")
	LIST(GET GENEVA_STANDARD_TEST_SHARDS ${_name_index} _shard_name)
	LIST(GET GENEVA_STANDARD_TEST_SHARDS ${_size_index} _shard_size)
	LIST(GET GENEVA_STANDARD_TEST_SHARDS ${_spec_index} _shard_spec)
	ADD_TEST(NAME ${EXECUTABLENAME}-${_shard_name} COMMAND ${EXECUTABLENAME} "${_shard_spec}")
	SET_TESTS_PROPERTIES(${EXECUTABLENAME}-${_shard_name} PROPERTIES LABELS "geneva")
	GENEVA_UNIT_TEST_SIZE(${EXECUTABLENAME}-${_shard_name} ${_shard_size})
	LIST(APPEND GENEVA_STANDARD_TEST_SPECS "${_shard_spec}")
ENDFOREACH()

# The cases that request a stop, each in a process of its own: a stop request cannot be cleared, so a
# shard that ran one would stop every later case. Their tags begin with a dot, so no shard selects them.
# An interrupted candidate is reported once, by the meta-EA, not by the pool it ran on.
FOREACH(_stop_case IN ITEMS meta-stop-in-process meta-stop-meta-ea meta-stop-program
		meta-stop-first optimizer-stop-unevaluated post-optimizer-stop)
	ADD_TEST(NAME ${EXECUTABLENAME}-${_stop_case} COMMAND ${EXECUTABLENAME} "[.${_stop_case}]")
	SET_TESTS_PROPERTIES(${EXECUTABLENAME}-${_stop_case} PROPERTIES LABELS "geneva"
		FAIL_REGULAR_EXPRESSION "fire-and-forget task ended with an error")
	GENEVA_UNIT_TEST_SIZE(${EXECUTABLENAME}-${_stop_case} S)
ENDFOREACH()

# The hard problems of the shards hard-..., many times as many of them, for a time before a release
FOREACH(_hard_part IN ITEMS random-1 random-2 random-3 meta)
	ADD_TEST(NAME ${EXECUTABLENAME}-hard-${_hard_part}-long COMMAND ${EXECUTABLENAME} "[hard-${_hard_part}]")
	SET_TESTS_PROPERTIES(${EXECUTABLENAME}-hard-${_hard_part}-long PROPERTIES LABELS "geneva"
		ENVIRONMENT "G_STRESS_RUNS=3000")
	GENEVA_UNIT_TEST_SIZE(${EXECUTABLENAME}-hard-${_hard_part}-long XL)
ENDFOREACH()

# The case that needs a C locale with a decimal comma installed on the host: without one Catch2 skips
# it and ends with 4, which CTest shows as "Not Run" rather than as a pass
ADD_TEST(NAME ${EXECUTABLENAME}-meta-c-locale COMMAND ${EXECUTABLENAME} "[.meta-c-locale]")
SET_TESTS_PROPERTIES(${EXECUTABLENAME}-meta-c-locale PROPERTIES LABELS "geneva" SKIP_RETURN_CODE 4)
GENEVA_UNIT_TEST_SIZE(${EXECUTABLENAME}-meta-c-locale S)

# Two processes of the suite run the cases that write and read configuration files below the
# temporary directory at the same time, ten rounds in a row, and both pass: every file a test writes
# there lies in a path of its own process (processScratchPath()), so neither process removes,
# overwrites or refuses a file of the other. Guards against two test runs on one host -- two shards,
# two build trees, a run by hand beside ctest -- failing each other.
ADD_TEST(NAME ${EXECUTABLENAME}-two-processes
	COMMAND sh -c "for round in 1 2 3 4 5 6 7 8 9 10; do \"$0\" \"$1\" & first=$!; \"$0\" \"$1\"; second=$?; wait $first && [ $second -eq 0 ] || exit 1; done"
		$<TARGET_FILE:${EXECUTABLENAME}> "[settings]")
SET_TESTS_PROPERTIES(${EXECUTABLENAME}-two-processes PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(${EXECUTABLENAME}-two-processes S)

# The guard that keeps the sharding honest: it fails if any case is selected by no shard or by more
# than one. Cheap -- it only lists test cases, it does not run them.
ADD_TEST(
	NAME ${EXECUTABLENAME}-shard-completeness
	COMMAND ${CMAKE_COMMAND}
		-DTEST_EXE=$<TARGET_FILE:${EXECUTABLENAME}>
		"-DSPECS=${GENEVA_STANDARD_TEST_SPECS}"
		-P ${CMAKE_CURRENT_SOURCE_DIR}/CheckShardCompleteness.cmake
)
SET_TESTS_PROPERTIES(${EXECUTABLENAME}-shard-completeness PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(${EXECUTABLENAME}-shard-completeness M)

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/tests/geneva/UnitTests )


#
# Failed evaluations under the algorithms that need every value (max_failed_retries) and for the
# EA's parents. An algorithm that cannot go on -- also one of which nothing could be evaluated --
# ends early and hands its best on, never the process; each scenario runs as a subprocess, so that a
# process that ended all the same is seen, and is decided by its output and its exit status.
#
ADD_EXECUTABLE(GFailedEvaluationExerciser GFailedEvaluationExerciser.cpp)
# The default consumer comes from Geneva's module "threads" (see above)
SET_TARGET_PROPERTIES(GFailedEvaluationExerciser PROPERTIES ENABLE_EXPORTS ON)
TARGET_LINK_LIBRARIES(GFailedEvaluationExerciser ${GENEVA_LIBRARIES} ${Boost_LIBRARIES})
INSTALL(TARGETS GFailedEvaluationExerciser DESTINATION ${INSTALL_PREFIX_DATA}/tests/geneva/UnitTests)

FOREACH(_algorithm nm cgd ps errors)
	# A retried evaluation lets the run end normally: the exit code is checked as well as the text
	ADD_TEST(NAME GFailedEvaluation_${_algorithm}_retried
			COMMAND ${CMAKE_COMMAND}
				"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=${_algorithm};--retries=1"
				-DEXPECT_EXIT=zero "-DEXPECT=The run completed after one failed evaluation" -DLIMIT=60
				-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
	SET_TESTS_PROPERTIES(GFailedEvaluation_${_algorithm}_retried PROPERTIES LABELS "geneva")
	GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_${_algorithm}_retried S)
ENDFOREACH()
FOREACH(_algorithm nm cgd errors)
	ADD_TEST(NAME GFailedEvaluation_${_algorithm}_ends
			COMMAND ${CMAKE_COMMAND}
				"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=${_algorithm};--retries=0"
				-DEXPECT_EXIT=zero "-DEXPECT=ends early in iteration 0;The run completed after one failed evaluation"
				-DLIMIT=60
				-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
	SET_TESTS_PROPERTIES(GFailedEvaluation_${_algorithm}_ends PROPERTIES LABELS "geneva")
	GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_${_algorithm}_ends S)
ENDFOREACH()
# A point of a scan whose evaluation failed is a logged gap of the scan: the scan goes on
ADD_TEST(NAME GFailedEvaluation_ps_gap
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=ps;--retries=0"
			-DEXPECT_EXIT=zero "-DEXPECT=gap(s) in iteration;The run completed after one failed evaluation"
			"-DREFUSE=ends early;have no result"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_ps_gap PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_ps_gap S)

ADD_TEST(NAME GFailedEvaluation_ea-parent_ends
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=ea-parent"
			-DEXPECT_EXIT=zero "-DEXPECT=may not be replaced by a copy;The run completed after one failed evaluation"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_ea-parent_ends PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_ea-parent_ends S)

# Every evaluation fails the same way: the message is reported once with the number of items (not
# once per item, each in a block of its own), and the algorithm
# ends early -- never the process
ADD_TEST(NAME GFailedEvaluation_ea-all_reported-once
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=ea-all"
			-DEXPECT_EXIT=zero
			"-DEXPECT=work item(s) of a batch failed with:;No individual of the submission could be evaluated at all;ends early in iteration 0;The run returned without a result"
			"-DREFUSE=A task of a bulk fork/join ended with an error"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_ea-all_reported-once PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_ea-all_reported-once S)

# An evaluation an algorithm submits in its finalize() that cannot be evaluated in full ends that work,
# and the run completes
ADD_TEST(NAME GFailedEvaluation_final-work-fails
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=final-work-fails"
			-DEXPECT_EXIT=zero
			"-DEXPECT=The final work of the algorithm;The run completed after one failed evaluation"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_final-work-fails PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_final-work-fails S)
# A stop request that ends evaluations of an iteration is a halt: the iteration is dropped, the
# final checkpoint holds the state before it, and a run resumed from it goes on
ADD_TEST(NAME GFailedEvaluation_cgd-stop
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=cgd-stop"
			-DEXPECT_EXIT=zero
			"-DEXPECT=the iteration is dropped;the final checkpoint was written;the resumed run continued"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_cgd-stop PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_cgd-stop S)
# A population algorithm whose evaluations a stop request ends fills the open slots, completes the
# iteration and writes its final checkpoint; a run resumed from it goes on. Writing checkpoints does
# not copy the algorithm before every iteration.
ADD_TEST(NAME GFailedEvaluation_ea-stop
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=ea-stop"
			-DEXPECT_EXIT=zero
			"-DEXPECT=ended at a halt criterion;the final checkpoint was written;the resumed run continued"
			"-DREFUSE=the iteration is dropped"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_ea-stop PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_ea-stop S)
# A scan whose batch a stop request ends drops the batch (a halt makes no gaps); a run resumed from
# its final checkpoint evaluates every point that remains
ADD_TEST(NAME GFailedEvaluation_ps-stop
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=ps-stop"
			-DEXPECT_EXIT=zero
			"-DEXPECT=the iteration is dropped;the resumed scan evaluated 6 points"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_ps-stop PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_ps-stop S)
# A stop request that ends the evaluation of a parent is a halt: no early end, and on_unresolved
# END_RUN does not end the run
ADD_TEST(NAME GFailedEvaluation_ea-stop-parent
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=ea-stop-parent"
			-DEXPECT_EXIT=zero
			"-DEXPECT=the run halted without an early end"
			"-DREFUSE=on_unresolved END_RUN;ends early"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_ea-stop-parent PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_ea-stop-parent S)
# A stop request that ends an evaluation of a Nelder-Mead without checkpoints is a halt: the run ends
# with what was evaluated, without an early end
ADD_TEST(NAME GFailedEvaluation_nm-stop
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=nm-stop"
			-DEXPECT_EXIT=zero
			"-DEXPECT=it ends with what was evaluated;the run halted without an early end"
			"-DREFUSE=ends early"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_nm-stop PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_nm-stop S)
# A stop request that ends the one child of an EA's iteration leaves nothing of the submission: the
# parent's copy fills the slot, and the run halts after the iteration, without an early end
ADD_TEST(NAME GFailedEvaluation_ea-stop-child
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=ea-stop-child"
			-DEXPECT_EXIT=zero
			"-DEXPECT=ended at a halt criterion;1 of 1 individuals have no result;the run halted without an early end"
			"-DREFUSE=ends early;No individual of the submission"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_ea-stop-child PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_ea-stop-child S)
# An algorithm of a chain that ends early is recorded in GOptimizer's result and final report
ADD_TEST(NAME GFailedEvaluation_chain
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=chain"
			-DEXPECT_EXIT=zero
			"-DEXPECT=algorithm(s) of its chain ended early;the result records the early end of cgd"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_chain PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_chain S)
# A probe of the error estimation without a result ends it early, without an estimate
ADD_TEST(NAME GFailedEvaluation_errors-probe-fails
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GFailedEvaluationExerciser>;--algorithm=errors-probe-fails"
			-DEXPECT_EXIT=zero
			"-DEXPECT=ends early in iteration 0;the estimate is not made;The run completed after one failed evaluation"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GFailedEvaluation_errors-probe-fails PROPERTIES LABELS "geneva")
GENEVA_UNIT_TEST_SIZE(GFailedEvaluation_errors-probe-fails S)

#
# Where the random numbers come from (the key gpu_random_numbers and --gpu_random_numbers), by the role
# of the process. Hap's GPU switch is process-wide, so every case runs in a process of its own. The
# case that needs a GPU source is registered only where hap has the CUDA backend and this host has a
# CUDA device.
#
ADD_EXECUTABLE(GGpuRandomNumbersTests GGpuRandomNumbersTests.cpp)
TARGET_LINK_LIBRARIES(GGpuRandomNumbersTests ${GENEVA_LIBRARIES} ${Boost_LIBRARIES} Catch2::Catch2WithMain)
SET(_gpu_random_cases option-parsed submitter-default client-stays-on-cpu)
IF(GEM_USE_CUDA_RNG_ENABLED AND GEM_CUDA_DEVICE_FOUND)
	LIST(APPEND _gpu_random_cases submitter-chooses-gpu)
ENDIF()
FOREACH(_case ${_gpu_random_cases})
	ADD_TEST(NAME GGpuRandomNumbers_${_case} COMMAND GGpuRandomNumbersTests "[${_case}]")
	SET_TESTS_PROPERTIES(GGpuRandomNumbers_${_case} PROPERTIES LABELS "geneva")
	GENEVA_UNIT_TEST_SIZE(GGpuRandomNumbers_${_case} S)
ENDFOREACH()

#
# Two problem classes with one class_name: the program ends during its static initialization with a
# message naming both classes. The program ends through std::terminate, which ctest would count as a
# failure of its own, so it runs under a shell that keeps its output and drops the signal; the
# expression alone decides.
#
ADD_EXECUTABLE(GDuplicateClassNameExerciser GDuplicateClassNameExerciser.cpp)
TARGET_LINK_LIBRARIES(GDuplicateClassNameExerciser ${GENEVA_LIBRARIES} ${Boost_LIBRARIES})
ADD_TEST(NAME GDuplicateClassNameRefused
		COMMAND sh -c "\"$0\" 2>&1 || true" $<TARGET_FILE:GDuplicateClassNameExerciser>)
SET_TESTS_PROPERTIES(GDuplicateClassNameRefused PROPERTIES LABELS "geneva"
		PASS_REGULAR_EXPRESSION "First::GTwinProblem and [^ ]*Second::GTwinProblem are both registered under the tag \"GTwinProblem\".*give one of the two classes another class_name")
GENEVA_UNIT_TEST_SIZE(GDuplicateClassNameRefused S)

#
# The first error message a user sees, for typical mistakes in a problem class, in main(), on the
# command line and in a configuration file: each entry runs the quick start with one mistake
# (GUserMistakeExerciser <mistake> [options]) and passes when the output names the cause and the fix.
#
ADD_EXECUTABLE(GUserMistakeExerciser GUserMistakeExerciser.cpp)
# The default consumer comes from Geneva's module "threads" (see above)
SET_TARGET_PROPERTIES(GUserMistakeExerciser PROPERTIES ENABLE_EXPORTS ON)
TARGET_LINK_LIBRARIES(GUserMistakeExerciser ${GENEVA_LIBRARIES} ${Boost_LIBRARIES})

# GEM_USER_MISTAKE(<name> <mistake> <expected texts> [options...]): the exerciser with the mistake and
# the options, in a working directory of its own (its configuration files), must end with the exit
# code 1 within 60 s, and its output must contain every expected text (a list) and no abort.
FUNCTION(GEM_USER_MISTAKE _name _mistake _expect)
	SET(_workdir ${CMAKE_CURRENT_BINARY_DIR}/user-mistakes/${_name})
	FILE(MAKE_DIRECTORY ${_workdir})
	ADD_TEST(NAME GUserMistake_${_name}
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GUserMistakeExerciser>;${_mistake};${ARGN}"
			-DEXPECT_EXIT=1 "-DEXPECT=${_expect}" "-DREFUSE=terminate called" -DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake
		WORKING_DIRECTORY ${_workdir})
	SET_TESTS_PROPERTIES(GUserMistake_${_name} PROPERTIES LABELS "geneva")
	GENEVA_UNIT_TEST_SIZE(GUserMistake_${_name} S)
ENDFUNCTION()

# Mistakes in the problem class and in main()
GEM_USER_MISTAKE(NoResult no_result
	"evaluate() returned 0 result(s), but 1 were expected;setNumberOfResults(")
GEM_USER_MISTAKE(TwoResults two_results
	"evaluate() returned 2 result(s), but 1 were expected;setNumberOfResults(")
GEM_USER_MISTAKE(EvaluationThrows evaluation_throws
	"Processing has thrown an exception: my simulation failed")
GEM_USER_MISTAKE(NoIndividual no_individual
	"No optimization problem (individual) is available;push_back()")
GEM_USER_MISTAKE(InvertedBounds inverted_bounds
	"the range [5, -5] of an add call is inverted (the lower end comes first)")
GEM_USER_MISTAKE(StartOutsideBounds start_outside_bounds
	"External value 40 is outside the range [-5, 5] of bounded parameter 0")
GEM_USER_MISTAKE(WrongParameterType wrong_parameter_type
	"the genome has no float parameters; it has 2 double")
GEM_USER_MISTAKE(WrongParameterCount wrong_parameter_count
	"the genome has 1 double parameter(s), 2 were asked for")
GEM_USER_MISTAKE(WrongAdaptionGroup wrong_group
	"Group index 1 is out of range (1 groups)")
# Mistakes on the command line and in a configuration file. Not here, as other tests have them: an
# unknown key in a configuration file (GParserBuilder's tests), an unregistered class and two classes
# of one class_name (GSelfRegistrationTests, GDuplicateClassNameRefused), a bare adaption group
# (GOptimizationAlgorithmsTests); a missing adaption configuration and a missing class_name are no runtime
# mistakes (a default is derived; the class does not compile).
GEM_USER_MISTAKE(UnknownAlgorithm none
	"the entry \"foo\" names no available algorithm;The available algorithms are: acor, cgd," -a foo)
GEM_USER_MISTAKE(MalformedAlgorithmList none
	"-a \"ea,nm(x.json\": the entry \"nm(x.json\" is not a mnemonic;A path that contains a comma" -a "ea,nm(x.json")
GEM_USER_MISTAKE(MissingAlgorithmSettingsFile none
	"the entry \"ea(settings=no-such-file.json)\" names the file no-such-file.json (settings), which does not exist" -a "ea(settings=no-such-file.json)")
GEM_USER_MISTAKE(PositionalAlgorithmFile none
	"the entry \"ea(x.json)\" gives the file x.json without its name. Name it, e.g. ea(settings=x.json)" -a "ea(x.json)")
GEM_USER_MISTAKE(UnknownConsumer none
	"The consumer \"foo\" is not available;(available: " --consumer foo)
GEM_USER_MISTAKE(BadOptionValue none
	"the argument ('x') for option '--wait_for_clients' is not a whole number" --wait_for_clients x)
GEM_USER_MISTAKE(StartIndividualAndCheckpoint none
	"A run starts either from a checkpoint or from an individual (--start_individual), not from both"
	--start_individual start.json --checkpoint checkpoint.json)
GEM_USER_MISTAKE(MissingStartIndividual none
	"The file no-such-individual.json does not exist" --start_individual no-such-individual.json)
GEM_USER_MISTAKE(RemovedLimitOption none
	"unrecognised option '--eaMaxIterations'" --eaMaxIterations 2)
SET(_malformed_dir ${CMAKE_CURRENT_BINARY_DIR}/user-mistakes/MalformedConfigFile)
FILE(WRITE ${_malformed_dir}/config/GOptimizer.json "{ \"consumer\": { \"value\": \"threads\" ")
SET_PROPERTY(GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS ${_malformed_dir}/config/GOptimizer.json)
GEM_USER_MISTAKE(MalformedConfigFile none
	"./config/GOptimizer.json could not be read or applied;incomplete JSON;remove it to have it written anew")

#
# Take care of other particularities of this test
#

#
# The options --start_individual and --best_individual of a run (GStartIndividualExerciser
# <scenario>): a start individual is evaluated anew, a run without a result leaves no best file of
# an earlier run, a start individual of another class is refused, one not used gets a warning; both
# options may name one file, a run in which every evaluation fails ends regularly, and a best file
# that cannot be written is refused before the first evaluation
#
ADD_EXECUTABLE(GStartIndividualExerciser GStartIndividualExerciser.cpp)
# The default consumer comes from Geneva's module "threads" (see above)
SET_TARGET_PROPERTIES(GStartIndividualExerciser PROPERTIES ENABLE_EXPORTS ON)
TARGET_LINK_LIBRARIES(GStartIndividualExerciser ${GENEVA_LIBRARIES} ${Boost_LIBRARIES})
FOREACH(_case
		"stored-fitness|zero|the best individual has the fitness of its parameters"
		"stale-best|zero|the run without a result left no best individual"
		"same-file|zero|the best individual has the fitness of its parameters"
		"same-file-stop|zero|the start individual is still there"
		"all-fail|zero|the run without a result returned and says why"
		"unwritable|zero|refused after 0 evaluations"
		"foreign-start|1|is of the class FlatSphere<2>, not of the class FlatSphere<3>"
		"unused-seed|zero|The run has 2 start individuals, but the algorithm cgd uses 1 of them")
	STRING(REPLACE "|" ";" _case "${_case}")
	LIST(GET _case 0 _scenario)
	LIST(GET _case 1 _exit)
	LIST(GET _case 2 _expect)
	SET(_workdir ${CMAKE_CURRENT_BINARY_DIR}/start-individual/${_scenario})
	FILE(MAKE_DIRECTORY ${_workdir})
	ADD_TEST(NAME GStartIndividual_${_scenario}
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GStartIndividualExerciser>;${_scenario}"
			-DEXPECT_EXIT=${_exit} "-DEXPECT=${_expect}" -DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake
		WORKING_DIRECTORY ${_workdir})
	SET_TESTS_PROPERTIES(GStartIndividual_${_scenario} PROPERTIES LABELS "geneva")
	GENEVA_UNIT_TEST_SIZE(GStartIndividual_${_scenario} S)
ENDFOREACH()

#
# A networked run with the external post-optimizer and a deterministic external program
# (GExternalPostOptimizerNetworkExerciser): a websocket server and two clients, processes of their
# own (libs/courtier/docprograms/runServerAndClients.sh); every individual is shifted by the
# program, and the server holds the shifted individuals with the fitness of their parameters
#
ADD_EXECUTABLE(GExternalPostOptimizerNetworkExerciser GExternalPostOptimizerNetworkExerciser.cpp)
# The consumers come from Geneva's modules (see above)
SET_TARGET_PROPERTIES(GExternalPostOptimizerNetworkExerciser PROPERTIES ENABLE_EXPORTS ON)
TARGET_LINK_LIBRARIES(GExternalPostOptimizerNetworkExerciser ${GENEVA_LIBRARIES} ${Boost_LIBRARIES})
SET(_workdir ${CMAKE_CURRENT_BINARY_DIR}/external-post-optimizer-network)
FILE(WRITE ${_workdir}/ea-one-iteration.json
	"{ \"max_iterations\": { \"value\": 1 }, \"population\": { \"size\": { \"value\": 4 } } }\n")
ADD_TEST(NAME GExternalPostOptimizer_websocket
	COMMAND ${CMAKE_COMMAND}
		"-DCOMMAND=${PROJECT_SOURCE_DIR}/libs/courtier/docprograms/runServerAndClients.sh;$<TARGET_FILE:GExternalPostOptimizerNetworkExerciser>;websocket;2;-;-a;ea(settings=${_workdir}/ea-one-iteration.json)"
		-DEXPECT_EXIT=zero
		"-DEXPECT=every best individual the server holds carries the change of the external program"
		-DLIMIT=200
		-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake
	WORKING_DIRECTORY ${_workdir})
SET_TESTS_PROPERTIES(GExternalPostOptimizer_websocket PROPERTIES LABELS "geneva" PROCESSORS 3)
GENEVA_UNIT_TEST_SIZE(GExternalPostOptimizer_websocket M)

GEM_AGGREGATE_TARGET( "tests-geneva-unit" )
