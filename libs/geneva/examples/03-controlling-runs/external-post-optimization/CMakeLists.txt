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

SET ( EXECUTABLENAME GExternalPostOptimization )

ADD_EXECUTABLE(${EXECUTABLENAME}
	GExternalPostOptimization.cpp
)

TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		# GFunctionIndividual is not in the geneva library; compiled in via its object library (before the
		# Geneva/Boost libraries, the in-tree convention for an object library carrying archive registrations).
		GFunctionIndividual-obj
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES})

GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME}/config )

# The adaption file shipped for GFunctionIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual )

# The overrides the post-optimizer applies to the configuration of the process that evaluates for
# each external run (its setting config_overrides): a short evolutionary algorithm, beside the program
CONFIGURE_FILE ( ${CMAKE_CURRENT_SOURCE_DIR}/post-optimization.json
	${CMAKE_CURRENT_BINARY_DIR}/post-optimization.json COPYONLY )
INSTALL ( FILES ${CMAKE_CURRENT_SOURCE_DIR}/post-optimization.json
	DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )

# One iteration of a population of 8 for the tests: a first iteration of the parabola scores 2 to 81
# (example post-processing), and only individuals the external runs improved come below 1e-2
SET ( _test_settings ${CMAKE_CURRENT_BINARY_DIR}/test-settings/ea-1-iteration.json )
FILE ( WRITE ${_test_settings}
	"{ \"max_iterations\": { \"value\": 1 }, \"population\": { \"size\": { \"value\": 8 } } }\n" )
SET ( _test_algorithm "ea(settings=${_test_settings}, adaption=GFunctionIndividual.json)" )
SET ( _test_expect "Evaluated again here, the best individuals have the fitness they came back with" )

# On threads: every individual is improved by a run of this program, started from it (one of 3
# runs must end below 1e-2), and its best individuals have the fitness of their parameters
GEM_ADD_BEST_OF_TEST(NAME ${EXECUTABLENAME} ATTEMPTS 3 BEST_BELOW 1e-2
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	EXPECT "${_test_expect}"
	COMMAND ${EXECUTABLENAME} --external_post_optimization -a "${_test_algorithm}")
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "geneva;example" TIMEOUT 300)
GEM_TEST_SIZE(${EXECUTABLENAME} M)

# Distributed: a websocket server and two clients, processes of their own
# (libs/courtier/docprograms/runServerAndClients.sh). The individuals are improved on the clients
# and come back changed: the server's best lie below 1e-2, which nothing it sent reaches, and have
# the fitness of their parameters when the server evaluates them again.
GEM_ADD_BEST_OF_TEST(NAME ${EXECUTABLENAME}_websocket ATTEMPTS 3 BEST_BELOW 1e-2
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	EXPECT "${_test_expect}"
	COMMAND ${PROJECT_SOURCE_DIR}/libs/courtier/docprograms/runServerAndClients.sh
		$<TARGET_FILE:${EXECUTABLENAME}> websocket 2 - --external_post_optimization
		-a "${_test_algorithm}")
SET_TESTS_PROPERTIES(${EXECUTABLENAME}_websocket PROPERTIES LABELS "geneva;example" TIMEOUT 600
	PROCESSORS 3)
GEM_TEST_SIZE(${EXECUTABLENAME}_websocket M)

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
