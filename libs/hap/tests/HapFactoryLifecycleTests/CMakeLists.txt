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

# One ctest entry per test case: a finalized or destroyed factory stays so for the life of the
# process, so every case needs a fresh one. The time limit turns a draw or a destructor that waits
# for ever into a failure.

SET ( EXECUTABLENAME HapFactoryLifecycleTests )

ADD_EXECUTABLE ( ${EXECUTABLENAME} HapFactoryLifecycleTests.cpp )

TARGET_LINK_LIBRARIES ( ${EXECUTABLENAME}
		${HAP_LIBNAME}
		${COMMON_LIBNAME}
		${Boost_LIBRARIES}
		Catch2::Catch2WithMain )

FOREACH ( _case draw-after-finalize factory-destroyed-full-buffer empty-package-refused
		moved-package )
	ADD_TEST ( NAME ${EXECUTABLENAME}_${_case} COMMAND ${EXECUTABLENAME} "[${_case}]" )
	SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}_${_case} PROPERTIES LABELS "hap" TIMEOUT 60 )
	GEM_TEST_SIZE ( ${EXECUTABLENAME}_${_case} S )
ENDFOREACH ()

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/tests/hap/HapFactoryLifecycleTests )

GEM_AGGREGATE_TARGET( "tests-hap-lifecycle" )
