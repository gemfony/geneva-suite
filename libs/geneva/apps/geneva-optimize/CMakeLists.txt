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

# geneva-optimize: Geneva's generic optimizer, installed as <prefix>/bin/geneva-optimize. No
# problem is compiled in; it loads one with --individual, either a module of the user's or, by
# its plain name, a module shipped with Geneva (GExternalEvaluatorIndividual: the problem is an
# external program). ENABLE_EXPORTS so that a module loaded RTLD_GLOBAL resolves against the
# program's own symbols (one archive registry, one set of Geneva's singletons).
ADD_EXECUTABLE ( geneva-optimize GenevaOptimize.cpp )
SET_TARGET_PROPERTIES ( geneva-optimize PROPERTIES ENABLE_EXPORTS TRUE )
TARGET_LINK_LIBRARIES ( geneva-optimize ${GENEVA_LIBNAME} ${Boost_LIBRARIES} )

# Into <prefix>/bin (CMAKE_INSTALL_BINDIR), also when the INSTALL_PREFIX_* locations are set
INSTALL ( TARGETS geneva-optimize DESTINATION ${CMAKE_INSTALL_BINDIR} )

# The program optimizes an external program through the shipped module, named by its plain name
# (minimal-evaluator.py, a Python script: the test is registered where configure finds a Python 3
# interpreter, as example external-evaluator's), and refuses a plain name that names no shipped
# module. Each run takes a second or two: it shows that the machinery runs, not that it converges.
IF ( GEM_BUILD_TESTS )
	FIND_PACKAGE ( Python3 COMPONENTS Interpreter QUIET )
	IF ( Python3_Interpreter_FOUND )
		ADD_TEST ( NAME GenevaOptimizeExternalProgram
			COMMAND ${CMAKE_COMMAND}
				-DPROGRAM=$<TARGET_FILE:geneva-optimize>
				-DEVALUATOR=${CMAKE_CURRENT_SOURCE_DIR}/minimal-evaluator.py
				-DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/external-program-run
				-P ${CMAKE_CURRENT_SOURCE_DIR}/RunWithExternalProgram.cmake )
		SET_TESTS_PROPERTIES ( GenevaOptimizeExternalProgram PROPERTIES
			LABELS "geneva;apps" TIMEOUT 120 )
		GEM_TEST_SIZE ( GenevaOptimizeExternalProgram S )
	ELSE ()
		MESSAGE ( STATUS "geneva-optimize: no Python 3 interpreter found -- "
			"GenevaOptimizeExternalProgram is not registered" )
	ENDIF ()

	ADD_TEST ( NAME GenevaOptimizeUnknownModule
		COMMAND geneva-optimize --individual NoSuchIndividual
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR} )
	SET_TESTS_PROPERTIES ( GenevaOptimizeUnknownModule PROPERTIES
		LABELS "geneva;apps" TIMEOUT 120
		PASS_REGULAR_EXPRESSION "Geneva ships no individual module of that name" )
	GEM_TEST_SIZE ( GenevaOptimizeUnknownModule S )

	# A problem without double parameters: the program prints the parameters it has and ends with 0
	GENEVA_DECLARE_MODULE(GInt32OnlyModule MODE load GLUE GInt32OnlyModule.cpp)
	ADD_TEST ( NAME GenevaOptimizeInt32OnlyProblem
		COMMAND ${CMAKE_COMMAND}
			-DPROGRAM=$<TARGET_FILE:geneva-optimize>
			-DMODULE=$<TARGET_FILE:GInt32OnlyModule>
			-DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/int32-only-run
			-P ${CMAKE_CURRENT_SOURCE_DIR}/RunInt32OnlyProblem.cmake )
	SET_TESTS_PROPERTIES ( GenevaOptimizeInt32OnlyProblem PROPERTIES
		LABELS "geneva;apps" TIMEOUT 120 )
	GEM_TEST_SIZE ( GenevaOptimizeInt32OnlyProblem S )

	# --update_configs without a problem writes the files of the program (those of the algorithms
	# among them) and ends with 0, without an error text: neither the fatal report ("Error: ") nor the
	# logger's error banner ("ERROR (") -- the name of a file, GErrorEstimation.json, holds "Error"
	ADD_TEST ( NAME GenevaOptimizeUpdateConfigsWithoutProblem
		COMMAND ${CMAKE_COMMAND}
			-DPROGRAM=$<TARGET_FILE:geneva-optimize>
			-DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/update-configs-run
			-DARGS=--update_configs
			"-DEXPECT_FILES=config/GOptimizer.json;config/GEvolutionaryAlgorithm.json;config/GGeneralizedSimulatedAnnealing.json;config/GErrorEstimation.json"
			"-DFORBIDDEN_TEXTS=No optimization problem;Error: ;ERROR ("
			-P ${CMAKE_CURRENT_SOURCE_DIR}/RunInEmptyDirectory.cmake )
	SET_TESTS_PROPERTIES ( GenevaOptimizeUpdateConfigsWithoutProblem PROPERTIES
		LABELS "geneva;apps" TIMEOUT 120 )
	GEM_TEST_SIZE ( GenevaOptimizeUpdateConfigsWithoutProblem S )

	# --help and --show_all print the help text and write nothing into the run directory
	FOREACH ( _help_option help show_all )
		ADD_TEST ( NAME GenevaOptimize-${_help_option}-WritesNothing
			COMMAND ${CMAKE_COMMAND}
				-DPROGRAM=$<TARGET_FILE:geneva-optimize>
				-DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/${_help_option}-run
				-DARGS=--${_help_option}
				-DABSENT_FILES=config
				-P ${CMAKE_CURRENT_SOURCE_DIR}/RunInEmptyDirectory.cmake )
		SET_TESTS_PROPERTIES ( GenevaOptimize-${_help_option}-WritesNothing PROPERTIES
			LABELS "geneva;apps" TIMEOUT 120 )
		GEM_TEST_SIZE ( GenevaOptimize-${_help_option}-WritesNothing S )
	ENDFOREACH ()
ENDIF ()
