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

SET ( EXECUTABLENAME GQuickStart )

SET ( ${EXECUTABLENAME}_SRCS
	GQuickStart.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES})


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK}
		)

# Materialize this example's configuration from the code defaults at build time, instead of copying a
# hand-maintained set of shipped config files.
GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME}/config )

# The progress figure of an earlier run is removed before the run, so that GQuickStartTitles reads
# only what this run wrote.
ADD_TEST(NAME GQuickStartFigureRemoved
	COMMAND ${CMAKE_COMMAND} -E rm -f ${CMAKE_CURRENT_BINARY_DIR}/records/progress.C)
SET_TESTS_PROPERTIES(GQuickStartFigureRemoved PROPERTIES LABELS "geneva;example"
	RESOURCE_LOCK GQuickStart_workdir FIXTURES_SETUP GQuickStart_fresh)
GEM_TEST_SIZE(GQuickStartFigureRemoved S)

# End-to-end test on the materialized default configuration: the stall criterion halts the run after a
# few dozen iterations, and the program fails unless it got close to the known minimum. A run that
# stalls early in a shallow region is possible but rare (none in 1260 runs measured), so the test
# passes if one of three runs gets close; the program's own tolerance stays as it is. GQuickStart and GenevaMpiModuleUnavailable share this
# working directory and its config/ tree, hence the resource lock.
ADD_TEST(NAME ${EXECUTABLENAME}
	COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:${EXECUTABLENAME}> -DATTEMPTS=3
		-P ${PROJECT_SOURCE_DIR}/CMakeModules/GemRunBestOf.cmake
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "geneva;example" TIMEOUT 120
	RESOURCE_LOCK GQuickStart_workdir FIXTURES_SETUP GQuickStart_progress
	FIXTURES_REQUIRED GQuickStart_fresh)
GEM_TEST_SIZE(${EXECUTABLENAME} S)

# The same solve() with every algorithm the program offers (-a <mnemonic>, the list taken from --help at
# test time) and with one chain, as the Quick Start chapter invites; the error estimation (errors), which
# searches nothing, runs at the end of that chain (-a ea,nm,errors). None of them needs an adaption
# configuration in solve(), and each runs with its default settings unchanged. Each run must meet the
# program's own tolerance on the known minimum (|x - 1| and |y + 2| below 0.1). The runs have a
# working directory of their own, so they do not touch the figure GQuickStartTitles reads.
# Measured in 30 runs each, the algorithms and the chain met the tolerance with their defaults in 30
# of 30, the ant colony (acor, 10 ants) with a best result between 2e-10 and 5e-8; the parameter scan
# (ps), 10000 random points within the bounds, in 29 of 30, its best result between 2e-4 and 0.011
# (about 4 of its points are expected in the tolerance box, so about one run in 50 has none). 30 of 30
# does not show that a run never fails: it bounds the failure rate only to about 10 % (95 %
# confidence), at which three attempts would give a false red about once in 1000 per algorithm, about
# once in 100 per gate run over the eleven runs. Up to 15 attempts make that negligible (Invariant 18)
# and cost nothing while the algorithms are fine, as the first success ends the attempts; an algorithm
# that is broken fails all of them.
SET(_every_algorithm_dir ${CMAKE_CURRENT_BINARY_DIR}/every-algorithm)
FILE(MAKE_DIRECTORY ${_every_algorithm_dir})
ADD_TEST(NAME GQuickStartEveryAlgorithm
	COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:${EXECUTABLENAME}> -DATTEMPTS=15
		-DCHAIN=ea,nm -DAFTER_SEARCH=errors -DBEST_OF=${PROJECT_SOURCE_DIR}/CMakeModules/GemRunBestOf.cmake
		-P ${CMAKE_CURRENT_SOURCE_DIR}/RunEveryAlgorithm.cmake
	WORKING_DIRECTORY ${_every_algorithm_dir})
SET_TESTS_PROPERTIES(GQuickStartEveryAlgorithm PROPERTIES LABELS "geneva;example" TIMEOUT 240)
GEM_TEST_SIZE(GQuickStartEveryAlgorithm M)

# The progress figure the run writes shows each text once, and its one pad has one title
# (CheckFigureTitles.cmake): read after the run, in its working directory.
ADD_TEST(NAME GQuickStartTitles
	COMMAND ${CMAKE_COMMAND} -DFIGURES=${CMAKE_CURRENT_BINARY_DIR}/records/progress.C
		-P ${PROJECT_SOURCE_DIR}/CMakeModules/CheckFigureTitles.cmake
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
SET_TESTS_PROPERTIES(GQuickStartTitles PROPERTIES LABELS "geneva;example"
	RESOURCE_LOCK GQuickStart_workdir FIXTURES_REQUIRED GQuickStart_progress)
GEM_TEST_SIZE(GQuickStartTitles S)

# On a machine without the MPI library, the MPI module cannot be loaded and "mpi" is no consumer. Asked
# for it, a Geneva program must say why -- the module is installed, but a library it needs is missing --
# not merely that the mnemonic is unknown. An empty libmpi.so.40 first on the library path stands in
# for the missing library. (The launcher's refusal names the module and the loader's reason; the
# expression follows its wording since Geneva's consumers became modules loaded by the launcher.)
IF(GEM_MPI_CONSUMER_ENABLED)
	SET(_no_mpi_dir ${CMAKE_CURRENT_BINARY_DIR}/no-mpi)
	FILE(MAKE_DIRECTORY ${_no_mpi_dir})
	FILE(WRITE ${_no_mpi_dir}/libmpi.so.40 "")
	ADD_TEST(NAME GenevaMpiModuleUnavailable
		COMMAND ${CMAKE_COMMAND} -E env LD_LIBRARY_PATH=${_no_mpi_dir} $<TARGET_FILE:${EXECUTABLENAME}> --consumer mpi
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
	SET_TESTS_PROPERTIES(GenevaMpiModuleUnavailable PROPERTIES LABELS "geneva"
		PASS_REGULAR_EXPRESSION "libgemfony-geneva-mpi[.]so of the consumer .mpi. could not be loaded"
		RESOURCE_LOCK GQuickStart_workdir TIMEOUT 120)
	GEM_TEST_SIZE(GenevaMpiModuleUnavailable S)
ENDIF()

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
