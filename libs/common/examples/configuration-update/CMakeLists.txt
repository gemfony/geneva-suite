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

SET ( EXECUTABLENAME GSettingsUpdate )

ADD_EXECUTABLE(${EXECUTABLENAME} GSettingsUpdate.cpp)
TARGET_LINK_LIBRARIES (${EXECUTABLENAME} ${COMMON_LIBNAME} ${Boost_LIBRARIES})

# The example runs from a working directory of its own (it writes ./config there)
FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/run)
ADD_TEST(NAME ${EXECUTABLENAME} COMMAND ${EXECUTABLENAME}
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/run)
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "common;example" TIMEOUT 60
	PASS_REGULAR_EXPRESSION "1024 x 600 pixels on \\(0.9, 0.9, 0.8\\); the file has the key height and no longer has the key font.*A colour of two values is refused")
GEM_TEST_SIZE(${EXECUTABLENAME} S)

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
