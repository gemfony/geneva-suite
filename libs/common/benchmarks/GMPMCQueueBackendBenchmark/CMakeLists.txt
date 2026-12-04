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

SET ( EXECUTABLENAME GMPMCQueueBackendBenchmark )

SET ( ${EXECUTABLENAME}_SRCS
	GMPMCQueueBackendBenchmark.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		${COMMON_LIBNAME}
		${Boost_LIBRARIES})


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK})

# The measurement -- the full sweep, 1 to 16 producers and as many consumers, about 3 minutes on the
# development host in Release and about 4 in Debug -- is started by hand:
#   ./GMPMCQueueBackendBenchmark
#   ./GMPMCQueueBackendBenchmark --items 20000000 --max 16
# The registered run is the short sweep (--quick: the same thread counts, less work per row), about 6 s
# in Debug. Every run checks that no item is lost; a lost one prints "*** FAIL ***", which fails the
# test.
ADD_TEST ( NAME ${EXECUTABLENAME} COMMAND ${EXECUTABLENAME} --quick )
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME} PROPERTIES LABELS "common;benchmark" TIMEOUT 120 PROCESSORS 32
	FAIL_REGULAR_EXPRESSION "\\*\\*\\* FAIL \\*\\*\\*" )
GEM_TEST_SIZE ( ${EXECUTABLENAME} M )

INSTALL ( TARGETS ${EXECUTABLENAME}
	DESTINATION ${INSTALL_PREFIX_DATA}/benchmarks/common/GMPMCQueueBackendBenchmark )
