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

SET(DEPENDENCIES
		GQuickStart
		GSimpleOptimizer
		GParaboloid2D
		GParameterObjectUsagePatterns
		GMultiCriterionParabola
		GDirectEA
		GDirectGSA
		GDirectSwarm
		GFunctionMinimizer
		GPostProcessing
		GExternalPostOptimization
		GNeuralNetwork
		GMetaOptimizer
		GTournamentAlgorithm
		GExternalEvaluator
		GPluggableOptimizationMonitors
		GDependentConstraints
		GAlgorithmChaining
		GLoadableParaboloid)

IF(GEM_MPI_CONSUMER_ENABLED)
	SET(DEPENDENCIES
			${DEPENDENCIES}
			GMPIConsumer
			GMPISubClients)
ENDIF()

IF(GEM_CUDA_BACKEND_ENABLED)
	SET(DEPENDENCIES
		${DEPENDENCIES}
		GCUDAWorker)
ENDIF()

# GEM_ADD_BEST_OF_TEST(NAME <name> SIZE <S|M|L|XL> ATTEMPTS <n> BEST_BELOW <value>|IMPROVES [HANDS_OVER]
#                      [TIMEOUT <seconds>] [PROPERTIES <property> <value>...]
#                      [EXPECT <text>...] [FILES <file>...]
#                      COMMAND <program> [<argument>...]): a ctest entry of an example, run in the build
# directory of the caller, that checks the example's result, not only its exit code: one of <n> runs must end with 0 and
# report a best result of at most <value> -- or, for a run too short to come near an optimum, a best
# result below that of its first iteration --, contain every EXPECT text in the order given and leave
# every one of FILES (relative to that directory) with more than one line, and with HANDS_OVER let each
# algorithm of a chain begin no worse than the best the one before it reached;
# CMakeModules/GemRunBestOf.cmake says how the result is read. The search is stochastic, hence
# several runs (Invariant 18). A program given as a target name is run from its target file.
FUNCTION(GEM_ADD_BEST_OF_TEST)
	CMAKE_PARSE_ARGUMENTS(_t "IMPROVES;HANDS_OVER" "NAME;SIZE;ATTEMPTS;BEST_BELOW;TIMEOUT"
		"PROPERTIES;COMMAND;EXPECT;FILES" ${ARGN})
	IF(NOT DEFINED _t_BEST_BELOW AND NOT _t_IMPROVES)
		MESSAGE(FATAL_ERROR "GEM_ADD_BEST_OF_TEST(${_t_NAME}): BEST_BELOW or IMPROVES says what is checked")
	ENDIF()
	SET(_check -DIMPROVES=${_t_IMPROVES} -DHANDS_OVER=${_t_HANDS_OVER})
	IF(DEFINED _t_BEST_BELOW)
		LIST(APPEND _check -DBEST_BELOW=${_t_BEST_BELOW})
	ENDIF()
	LIST(POP_FRONT _t_COMMAND _program)
	IF(TARGET ${_program})
		SET(_program $<TARGET_FILE:${_program}>)
	ENDIF()
	GEM_REGISTER_TEST(${_t_NAME} LIBRARY geneva KIND example SIZE "${_t_SIZE}" TIMEOUT "${_t_TIMEOUT}"
		PROPERTIES ${_t_PROPERTIES}
		COMMAND ${CMAKE_COMMAND} -DPROGRAM=${_program} "-DARGS=${_t_COMMAND}"
			-DATTEMPTS=${_t_ATTEMPTS} ${_check} "-DEXPECT=${_t_EXPECT}" "-DFILES=${_t_FILES}"
			-P ${PROJECT_SOURCE_DIR}/CMakeModules/GemRunBestOf.cmake)
ENDFUNCTION()

# The examples are grouped by topic; each topic directory adds its examples and its README gives the
# order of reading. The module examples (paraboloid-2d, multi-criterion, function-minimizer,
# neural-network and loadable-individual) are run by geneva-optimize (libs/geneva/apps), which is
# configured before the examples.
ADD_SUBDIRECTORY( 01-getting-started )
ADD_SUBDIRECTORY( 02-problems )
ADD_SUBDIRECTORY( 03-controlling-runs )

IF(GEM_MPI_CONSUMER_ENABLED)
	ADD_SUBDIRECTORY( 04-mpi )
ENDIF()

# The GPU examples drive the CUDA backend of courtier's batch consumer, so they are built only when
# that backend is (GEM_BUILD_WITH_CUDA_BACKEND -- the opt-in add-on folded into gemfony-courtier).
IF(GEM_CUDA_BACKEND_ENABLED)
	ADD_SUBDIRECTORY( 05-gpu )
ENDIF()

ADD_SUBDIRECTORY( 06-modules )
ADD_SUBDIRECTORY( 07-without-goptimizer )

# ---------------------------------------------------------------------------------------------------
# config-reference: (re)generate the single, version-controlled configuration REFERENCE tree in
# docs/config-reference/ from the code's registered parameters + comments. This is the one place a
# source-browser sees every standard configuration and what each parameter means, without building.
#
# The reference is generated (never hand-edited) by running a representative GOptimizer example with
# --update_configs, which materializes GOptimizer.json, every registered optimization-algorithm
# config, the config of each consumer and the standard individual config. The GEM_CONFIG_REFERENCE environment variable
# suppresses the header's creation timestamp, so the output is byte-stable and regenerating it
# produces no spurious diff.
#
# Regenerating writes into the source tree -- the ONE deliberate exception to "a build never writes into
# the checkout" (Development Invariant 17), because a *documentation* artifact is meant to be versioned.
# It is therefore an explicit, opt-in target, NOT part of the normal build:
#   make config-reference         (re)generates docs/config-reference/ in place
# The test ConfigReferenceUnchanged regenerates into the build tree and is red when the tracked
# reference differs from what the code generates; it never writes into the source tree.
IF(TARGET GSimpleOptimizer)
	# The generated configs live in docs/config-reference/config/; the explanatory README.md sits beside it.
	# A cmake -P helper does the filesystem sequencing (create scratch dir, run the generator in it, then
	# copy-or-compare), which keeps the working-directory handling and the directory comparison portable.
	SET(_config_reference_dir ${CMAKE_SOURCE_DIR}/docs/config-reference/config)
	SET(_config_reference_drv ${CMAKE_CURRENT_SOURCE_DIR}/config_reference.cmake)

	ADD_CUSTOM_TARGET(config-reference
			COMMAND ${CMAKE_COMMAND}
					-DBIN=$<TARGET_FILE:GSimpleOptimizer> -DGEN=${CMAKE_CURRENT_BINARY_DIR}/config-reference-gen
					-DDEST=${_config_reference_dir} -DMODE=generate -P ${_config_reference_drv}
			COMMENT "Regenerating the configuration reference tree in docs/config-reference/config/"
			VERBATIM)
	ADD_DEPENDENCIES(config-reference GSimpleOptimizer)
	# An opt-in maintenance target (it regenerates a version-controlled tree); kept out of the
	# aggregate build target so a normal build never runs it.
	SET_TARGET_PROPERTIES(config-reference PROPERTIES GEM_EXCLUDE_FROM_AGGREGATE TRUE)

	ADD_TEST(NAME ConfigReferenceUnchanged
			COMMAND ${CMAKE_COMMAND}
					-DBIN=$<TARGET_FILE:GSimpleOptimizer> -DGEN=${CMAKE_BINARY_DIR}/ConfigReferenceUnchanged
					-DDEST=${_config_reference_dir} -DMODE=check
					"-DACCEPT=cmake --build ${CMAKE_BINARY_DIR} --target config-reference"
					-P ${_config_reference_drv})
	SET_TESTS_PROPERTIES(ConfigReferenceUnchanged PROPERTIES LABELS "conventions" TIMEOUT 120)
	GEM_TEST_SIZE(ConfigReferenceUnchanged S)
ENDIF()

GEM_AGGREGATE_TARGET( "examples-geneva" )