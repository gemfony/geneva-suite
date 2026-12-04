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

SET ( EXECUTABLENAME GConfigFileCreation )

SET ( ${EXECUTABLENAME}_SRCS
	GConfigFileCreation.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		${COMMON_LIBNAME}
		${Boost_LIBRARIES})


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK})

GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME}/config )

# Writes and re-reads a configuration file through GParserBuilder; no optimization is run, so it
# returns in well under a second.
ADD_TEST(NAME ${EXECUTABLENAME} COMMAND ${EXECUTABLENAME}
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "common;example" TIMEOUT 120)
GEM_TEST_SIZE(${EXECUTABLENAME} S)

# --update_configs: the file is written, finishConfigEmission() logs and main() returns 0
FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/update-configs)
ADD_TEST(NAME ${EXECUTABLENAME}UpdateConfigs COMMAND ${EXECUTABLENAME} --update_configs
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/update-configs)
SET_TESTS_PROPERTIES(${EXECUTABLENAME}UpdateConfigs PROPERTIES LABELS "common;example" TIMEOUT 120)
GEM_TEST_SIZE(${EXECUTABLENAME}UpdateConfigs S)

# A mode other than 0 (create) or 1 (parse) is refused with a message that names it
ADD_TEST(NAME ${EXECUTABLENAME}UnknownMode COMMAND ${EXECUTABLENAME} --creation_switcher 2
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
SET_TESTS_PROPERTIES(${EXECUTABLENAME}UnknownMode PROPERTIES LABELS "common;example" TIMEOUT 120
	PASS_REGULAR_EXPRESSION "creation_switcher is 0 \\(create the file\\) or 1 \\(parse it\\), not 2")
GEM_TEST_SIZE(${EXECUTABLENAME}UnknownMode S)

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
