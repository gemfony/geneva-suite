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

GEM_ADD_PROGRAM(GExternalPostOptimization LIBRARY geneva INDIVIDUALS GFunctionIndividual
	INSTALL examples/GExternalPostOptimization CONFIGS)

# The adaption file shipped for GFunctionIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual )

# The overrides the post-optimizer applies to the configuration of the process that evaluates for
# each external run (its setting config_overrides): a short evolutionary algorithm, beside the program
CONFIGURE_FILE ( ${CMAKE_CURRENT_SOURCE_DIR}/post-optimization.json
	${CMAKE_CURRENT_BINARY_DIR}/post-optimization.json COPYONLY )
INSTALL ( FILES ${CMAKE_CURRENT_SOURCE_DIR}/post-optimization.json
	DESTINATION ${INSTALL_PREFIX_DATA}/examples/GExternalPostOptimization )

# One iteration of a population of 8 for the tests: a first iteration of the parabola scores 2 to 81
# (example post-processing), and only individuals the external runs improved come below 1e-2
SET ( _test_settings ${CMAKE_CURRENT_BINARY_DIR}/test-settings/ea-1-iteration.json )
FILE ( WRITE ${_test_settings}
	"{ \"max_iterations\": { \"value\": 1 }, \"population\": { \"size\": { \"value\": 8 } } }\n" )
SET ( _test_algorithm "ea(settings=${_test_settings}, adaption=GFunctionIndividual.json)" )
SET ( _test_expect "Evaluated again here, the best individuals have the fitness they came back with" )

# On threads: every individual is improved by a run of this program, started from it (one of 3
# runs must end below 1e-2), and its best individuals have the fitness of their parameters
GEM_ADD_BEST_OF_TEST(NAME GExternalPostOptimization SIZE M ATTEMPTS 3 BEST_BELOW 1e-2
	EXPECT "${_test_expect}"
	COMMAND GExternalPostOptimization --external_post_optimization -a "${_test_algorithm}")

# Distributed: a websocket server and two clients, processes of their own
# (libs/courtier/docprograms/runServerAndClients.sh). The individuals are improved on the clients
# and come back changed: the server's best lie below 1e-2, which nothing it sent reaches, and have
# the fitness of their parameters when the server evaluates them again. TIMEOUT 600: up to three
# attempts, each within the limits of the script (150 s for a client).
GEM_ADD_BEST_OF_TEST(NAME GExternalPostOptimization_websocket SIZE M ATTEMPTS 3 BEST_BELOW 1e-2
	TIMEOUT 600 PROPERTIES PROCESSORS 3
	EXPECT "${_test_expect}"
	COMMAND ${PROJECT_SOURCE_DIR}/libs/courtier/docprograms/runServerAndClients.sh
		$<TARGET_FILE:GExternalPostOptimization> websocket 2 - --external_post_optimization
		-a "${_test_algorithm}")
