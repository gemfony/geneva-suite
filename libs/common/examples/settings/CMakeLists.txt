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

SET ( EXECUTABLENAME GSettingsExample )

ADD_EXECUTABLE(${EXECUTABLENAME} GSettingsExample.cpp)
TARGET_LINK_LIBRARIES (${EXECUTABLENAME} ${COMMON_LIBNAME} ${Boost_LIBRARIES})

# The example runs from a working directory of its own (it writes ./config there)
FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/run)
ADD_TEST(NAME ${EXECUTABLENAME} COMMAND ${EXECUTABLENAME} --interval_min 30 --level
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/run)
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "common;example" TIMEOUT 60
	PASS_REGULAR_EXPRESSION "every 30 min, at most 02:00:00, keeping 3 to 10 backups, compressed at level 9")
GEM_TEST_SIZE(${EXECUTABLENAME} S)

# A value its check() refuses ends the program with an error (it is not corrected)
ADD_TEST(NAME ${EXECUTABLENAME}Refuses COMMAND ${EXECUTABLENAME} --level 12
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/run)
SET_TESTS_PROPERTIES(${EXECUTABLENAME}Refuses PROPERTIES LABELS "common;example" TIMEOUT 60
	WILL_FAIL TRUE DEPENDS ${EXECUTABLENAME})
GEM_TEST_SIZE(${EXECUTABLENAME}Refuses S)

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
