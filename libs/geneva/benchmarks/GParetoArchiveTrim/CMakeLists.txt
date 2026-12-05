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

SET ( EXECUTABLENAME GParetoArchiveTrim )

ADD_EXECUTABLE(${EXECUTABLENAME} GParetoArchiveTrim.cpp)

TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		# The benchmark problems live in their own object library, linked ahead of the Geneva
		# libraries (the in-tree convention for an object library carrying archive registrations).
		GParetoBenchmarkIndividual-obj
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES})

# A comparison of search behaviour with many runs (Invariant 22's exception): it runs before a
# release, not in the per-commit gate. In Release it takes about an hour, most of it on DTLZ2 with
# five criteria; the timeout leaves room for a slower host.
# The adaption file shipped for GParetoBenchmarkIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GParetoBenchmarkIndividual
	${INSTALL_PREFIX_DATA}/benchmarks/geneva/PerformanceTests/${EXECUTABLENAME} )
ADD_TEST(${EXECUTABLENAME} ${EXECUTABLENAME})
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "geneva;benchmark" TIMEOUT 10800)
GEM_TEST_SIZE(${EXECUTABLENAME} XL)

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/benchmarks/geneva/PerformanceTests/${EXECUTABLENAME} )
