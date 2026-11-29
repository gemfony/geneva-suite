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

SET ( EXECUTABLENAME GParameterObjectUsagePatterns )

SET ( ${EXECUTABLENAME}_SRCS
	GParameterObjectUsagePatterns.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		# GFunctionIndividual is no longer in the geneva library; compiled in via its object library (before the
		# Geneva/Boost libraries, the in-tree convention for an object library carrying archive registrations).
		GFunctionIndividual-obj
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES})


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK}
		)

GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME}/config )

# A parameter-object walkthrough rather than an optimization: it runs a fixed script of usage patterns
# and returns in well under a second, so it needs no budget of its own. Its result is what it prints:
# the start values and bounds the builder calls of the script declare.
ADD_TEST(NAME ${EXECUTABLENAME}
	COMMAND ${CMAKE_COMMAND}
		-DCOMMAND=$<TARGET_FILE:${EXECUTABLENAME}>
		-DEXPECT_EXIT=zero
		"-DEXPECT=double values (6): 1 -5 -5 -5 -1 -1 ;double values (5): 0.5 -10 -10 -10 -10 ;int32  values (4): 0 0 0 0 ;bool   values (5): 1 0 0 0 0 ;double values (6): 3 3 -10 -10 -10 -10 ;Double boundaries: [-10, 10] [-10, 10]"
		-DLIMIT=60
		-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "geneva;example" TIMEOUT 120)
GEM_TEST_SIZE(${EXECUTABLENAME} S)

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
