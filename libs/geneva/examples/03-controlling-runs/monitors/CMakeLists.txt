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

SET ( EXECUTABLENAME GPluggableOptimizationMonitors )

SET ( ${EXECUTABLENAME}_SRCS
	GPluggableOptimizationMonitors.cpp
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
		${LIBRARIES_TO_LINK})

GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME}/config )

# End-to-end test on the materialized default configuration: the stall criterion halts the run in well
# under a second, and every pluggable monitor of the example is registered and exercised on the way,
# recording into its stream under the default names. The result is checked: one of 3 runs ends with a
# best result of at most 1e-2 (a parabola with its minimum 0; the run starts at random values, 1.9 to
# 71 in 15 runs, and ended below 3e-4 in all of them) and leaves a table of every monitor the
# options switch on, with at least one row (--log_all, --monitor_adaptions, --log_sigma,
# --monitor_timings, in this order).
# The adaption file shipped for GFunctionIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual )

GEM_ADD_BEST_OF_TEST(NAME ${EXECUTABLENAME} ATTEMPTS 3 BEST_BELOW 1e-2
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	FILES records/all_solutions.csv records/n_adaptions.csv records/adaptor_properties.csv
		records/processing_times.csv
	COMMAND ${EXECUTABLENAME} -a "ea(adaption=GFunctionIndividual.json)" --monitor_spec "d(0, -10, 10)" --log_all --monitor_adaptions --log_sigma --monitor_timings)
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "geneva;example" TIMEOUT 120)
GEM_TEST_SIZE(${EXECUTABLENAME} S)

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
