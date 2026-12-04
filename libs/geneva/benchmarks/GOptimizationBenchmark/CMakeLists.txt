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

SET ( EXECUTABLENAME GOptimizationBenchmark )

SET ( ${EXECUTABLENAME}_HEADERS
	GOptimizationBenchmarkConfig.hpp
)

# This is a workaround for a CLion-problem -- see CPP270 in the JetBrains issue tracker
ADD_CUSTOM_TARGET(CLION_ALL_GOPTIMIZATIONBENCHMARK_HEADERS SOURCES ${${EXECUTABLENAME}_HEADERS})

SET ( ${EXECUTABLENAME}_SRCS
	GOptimizationBenchmark.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		# GFunctionIndividual is not in the geneva library; compiled in via its object library (before the
		# Geneva/Boost libraries, the in-tree convention for an object library carrying archive registrations).
		GFunctionIndividual-obj
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES})


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK})

# config-overrides.json is what makes this a benchmark rather than a demo. The measurement it takes --
# quality reached, and time taken, as a function of problem dimension -- is only comparable across
# dimensions if every row gets the SAME budget, so the shipped configuration fixes the run at 1000
# iterations and turns the stall criterion OFF. With the library default (halt after 20 stalled
# generations) each dimension stopped whenever it happened to plateau, and the resulting curve measured
# the stall criterion as much as the problem: the whole sweep finished in five seconds.
#
# These are the benchmark's own values, overlaid onto its own materialized configuration. Nothing about
# the library defaults changes -- a fixed 1000-iteration budget with no stall halt is right here and
# wrong nearly everywhere else (Inv 22).
GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/benchmarks/geneva/PerformanceTests/${EXECUTABLENAME}/config )

# The measurement itself -- nine dimensions from 2 to 512, ten runs each, 1000 iterations per run, about
# 30 s on the development host in Release and over two minutes in Debug -- is started by hand:
#   ./GOptimizationBenchmark
# What is registered is a short run that checks the program starts, goes through its sweep and writes its
# result file: two dimensions, two runs each, five iterations per run, in a fresh directory of its own
# whose configuration holds only these values (the others keep their defaults).
SET ( SHORT_RUN_WORKDIR ${CMAKE_CURRENT_BINARY_DIR}/short-run )
FILE ( MAKE_DIRECTORY ${SHORT_RUN_WORKDIR} )
ADD_TEST ( NAME ${EXECUTABLENAME}ShortRun
	COMMAND sh -c "d=$(mktemp -d \"$PWD/run-XXXXXX\") && cd \"$d\" && mkdir config && printf '{ \"n_tests\": { \"value\": 2 }, \"dimension\": { \"value\": [2, 4] } }\\n' > config/GOptimizationBenchmark.json && printf '{ \"max_iterations\": { \"value\": 5 } }\\n' > config/GEvolutionaryAlgorithm.json && \"$1\" > run.log 2>&1 && test -s result.C && cd .. && rm -r \"$d\""
		sh $<TARGET_FILE:${EXECUTABLENAME}>
	WORKING_DIRECTORY ${SHORT_RUN_WORKDIR} )
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}ShortRun PROPERTIES LABELS "geneva;benchmark" TIMEOUT 60 )
GEM_TEST_SIZE ( ${EXECUTABLENAME}ShortRun S )

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/benchmarks/geneva/PerformanceTests/${EXECUTABLENAME} )
