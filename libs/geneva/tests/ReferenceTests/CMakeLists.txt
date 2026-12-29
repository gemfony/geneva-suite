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

#
# Reference tests: results of Geneva compared with answers known from outside its code (closed forms,
# analytic derivatives). They belong to the tests of a release and run in every gate as well.
#
ADD_EXECUTABLE ( GErrorReferenceTests GErrorReferenceTests.cpp )
# Linked with exported symbols: the default consumer comes from Geneva's module "threads"
SET_TARGET_PROPERTIES ( GErrorReferenceTests PROPERTIES ENABLE_EXPORTS ON )
TARGET_LINK_LIBRARIES ( GErrorReferenceTests
	${GENEVA_LIBRARIES}
	${Boost_LIBRARIES}
	Catch2::Catch2WithMain )
SET ( ERROR_REFERENCE_WORKDIR ${CMAKE_CURRENT_BINARY_DIR}/error-reference )
FILE ( MAKE_DIRECTORY ${ERROR_REFERENCE_WORKDIR} )
ADD_TEST ( NAME GErrorReferenceTests
	COMMAND GErrorReferenceTests
	WORKING_DIRECTORY ${ERROR_REFERENCE_WORKDIR} )
SET_TESTS_PROPERTIES ( GErrorReferenceTests PROPERTIES LABELS "geneva;reference" TIMEOUT 300 )
GEM_TEST_SIZE ( GErrorReferenceTests M )

INSTALL ( TARGETS GErrorReferenceTests DESTINATION ${INSTALL_PREFIX_DATA}/tests/geneva/ReferenceTests )
