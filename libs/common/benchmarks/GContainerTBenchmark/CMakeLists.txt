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

SET ( EXECUTABLENAME GContainerTBenchmark )

SET ( ${EXECUTABLENAME}_SRCS
	GContainerTBenchmark.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		${COMMON_LIBNAME}
		${Boost_LIBRARIES})


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK})

# The measurement -- the run with its defaults, about 60 s on the development host in Release and in
# Debug alike (its phases run for a fixed time) -- is started by hand:
#   ./GContainerTBenchmark
# The registered run is the short one (--quick: every mode and container, 1000 elements, 5 s of
# fuzzing), about 5 s.
ADD_TEST ( NAME ${EXECUTABLENAME} COMMAND ${EXECUTABLENAME} --quick )
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME} PROPERTIES LABELS "common;benchmark" TIMEOUT 120 )
GEM_TEST_SIZE ( ${EXECUTABLENAME} M )

INSTALL ( TARGETS ${EXECUTABLENAME}
	DESTINATION ${INSTALL_PREFIX_DATA}/benchmarks/common/GContainerTBenchmark )
