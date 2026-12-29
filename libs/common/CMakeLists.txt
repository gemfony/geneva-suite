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
# Orchestrator for the self-contained Common library subtree.
#
# Layout:
#   common/include/common/*.hpp   public headers (install layout 1:1)
#   common/src/*.cpp              implementation + the gemfony-common target
#   common/tests/                 unit + manual tests
#   common/examples/              standalone examples
#   common/docprograms/           compiled listings for the manual, each
#                                 registered as an S-size test
#   common/benchmarks/            performance benchmarks
#
# Tests / examples / benchmarks are gated on the top-level options so a
# minimal build still only descends into include and src.
################################################################################

# Where the headers generated from templates are written; a public include directory of the library in
# the build tree (src/CMakeLists.txt). GGlobalDefines.hpp is generated with the minimum Boost version of
# CMakeModules/GemRequirements.cmake; the Geneva version is written in the template (see the comments
# there for the encoding rules).
SET ( GEM_COMMON_GENERATED_INCLUDES ${CMAKE_CURRENT_BINARY_DIR}/generated )
CONFIGURE_FILE ( include/common/GGlobalDefines.hpp.in
	${GEM_COMMON_GENERATED_INCLUDES}/common/GGlobalDefines.hpp @ONLY )

# Whether the standard library's std::counting_semaphore can lose a wake-up, so that a thread blocked
# in the experimental preallocated queue backend (QueueBackend::PREALLOCATED) may sleep for good: the
# header that states it (common/concurrency/GQueueCommon.hpp, GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS)
# is compiled here once, so that the configure step says what the tests leave out.
INCLUDE ( CheckCXXSourceCompiles )
SET ( CMAKE_REQUIRED_INCLUDES ${PROJECT_SOURCE_DIR}/libs/weft/include ${PROJECT_SOURCE_DIR}/libs/common/include
	${GEM_COMMON_GENERATED_INCLUDES} ${Boost_INCLUDE_DIRS} )
CHECK_CXX_SOURCE_COMPILES ( "#include \"common/concurrency/GQueueCommon.hpp\"
#ifdef GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS
#error the semaphore can lose a wake-up
#endif
int main() {}" GEM_PREALLOCATED_QUEUE_RELIABLE )
UNSET ( CMAKE_REQUIRED_INCLUDES )
IF ( NOT GEM_PREALLOCATED_QUEUE_RELIABLE )
	MESSAGE ( STATUS "The standard library's std::counting_semaphore can lose a wake-up (libstdc++ before GCC 16, "
		"GCC PR libstdc++/104928): the experimental preallocated queue backend warns where it is selected, its "
		"tests in which threads block run on the deque backend only, and GMPMCQueueBackendBenchmark does not "
		"measure it" )
ENDIF ()
ADD_SUBDIRECTORY ( src )
# Core build-time tooling (the config-overlay helper), built unconditionally after the library it links.
ADD_SUBDIRECTORY ( tools )

IF ( GEM_BUILD_TESTS )
	ADD_SUBDIRECTORY ( tests )
ENDIF ()

IF ( GEM_BUILD_EXAMPLES )
	ADD_SUBDIRECTORY ( examples )
ENDIF ()

IF ( GEM_BUILD_TESTS )
	ADD_SUBDIRECTORY ( docprograms )
ENDIF ()

IF ( GEM_BUILD_BENCHMARKS )
	ADD_SUBDIRECTORY ( benchmarks )
ENDIF ()

# common, its programs and the libraries they are built with link of the collection only common and
# what it builds on.
IF ( GEM_BUILD_TESTS )
	gem_check_link_closure ( CommonProgramsLinkOnlyCommon LIBRARY common DIRECTORIES src tests examples docprograms benchmarks tools )
ENDIF ()

# Self-contained aggregate over EVERYTHING in this lib's subtree (lib +
# tests + examples + docprograms + benchmarks). The top-level `gemfony-build-all` depends
# on this so a plain `make gemfony-build-all` still builds all of common.
GEM_AGGREGATE_TARGET( "common-all" )
