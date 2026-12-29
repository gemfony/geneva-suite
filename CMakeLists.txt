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

CMAKE_MINIMUM_REQUIRED(VERSION 4.0)

MESSAGE ("")

# C is enabled alongside CXX so the C compiler that the build scripts pass (CMAKE_C_COMPILER) is
# actually consumed by the project -- otherwise CMake warns that it was "not used". Geneva itself
# has no C sources, but several find-modules (Threads, ZLIB, MPI, ...) probe with the C toolchain.
PROJECT (Geneva_Library_Collection LANGUAGES C CXX)

# Emit compile_commands.json so clang-tidy / IWYU / clangd / IDE code-insight
# can pick up the exact per-TU flags without an extra cmake invocation. Free
# at build time (just writes one JSON next to the Makefiles).
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The minimum versions of Boost, the compilers and CUDA, each written once
include(${PROJECT_SOURCE_DIR}/CMakeModules/GemRequirements.cmake)

################################################################################
# The subjects of the build, one module each. The order matters: each module says at its top what must
# have run before it.
SET(CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/CMakeModules")

INCLUDE(GemOptions)
INCLUDE(GemInstrumentation)
INCLUDE(GemCuda)
INCLUDE(GemMpi)
INCLUDE(GemVersion)
INCLUDE(GemInstallLayout)
INCLUDE(CommonGemBuild)

################################################################################
# Test sizes.
#
# EVERY test is registered -- there is no flag that hides one (a disabled test is a
# red that was hidden rather than diagnosed). What decides whether a given run
# includes a test is its measured SIZE, carried as a CTest label: S (< 1 s),
# M (1-10 s), L (10-60 s), XL (> 60 s). Every registered test carries exactly one,
# assigned with GEM_TEST_SIZE (CMakeModules/GemTestSize.cmake).
#
# The other labels -- the owning library, `example`, `benchmark` -- are descriptive
# and never decide anything. A benchmark is a program whose purpose is a
# convergence- or throughput-scale measurement; that it is currently also XL is a
# fact about its configuration, not about its name.
#
# The size rule, how to measure one, and the commands that select by size are
# documented in one place, the "Running the test suite" section of INSTALL.
# Conditional registration remains reserved for a real, configure-time-detected
# dependency (an MPI launcher, a Python interpreter, a CUDA backend build), never
# for parking a failure.

################################################################################
# Custom target for building all the libraries but no examples nor tests
ADD_CUSTOM_TARGET( "core"               DEPENDS ${GEM_LIBNAMES}           COMMENT "Building all the Geneva libraries.")

################################################################################
# Add sub-directories

# Accessory files just get copied
ADD_SUBDIRECTORY (licenses)
ADD_SUBDIRECTORY (scripts)

# Enable CTest before any subdirectory's add_test() runs: common/ (and the
# upcoming per-library subtrees) own their own tests/ subdirectories, so
# enable_testing() must be in scope before those add_subdirectory calls or
# their add_test() invocations are silently dropped.
IF (GEM_BUILD_TESTS)
	INCLUDE(CTest)
ENDIF ()

# Doxygen, for the target doc-<library> of every library (GEM_ADD_LIBRARY)
FIND_PACKAGE (Doxygen)
IF (DOXYGEN_FOUND)
	MESSAGE (STATUS "Doxygen found (${DOXYGEN_VERSION}); per-library 'doc-<lib>' targets and the aggregated 'doc' target are available.")
ELSE ()
	MESSAGE (STATUS "Doxygen not found; the per-library doc targets and 'make doc' are disabled.")
ENDIF ()

# Every library with its programs, after the ones it builds on (the table in GemLibraries.cmake), so
# that their targets exist when it configures
FOREACH (_gem_lib IN LISTS GEM_LIBRARIES)
	ADD_SUBDIRECTORY (libs/${_gem_lib})
ENDFOREACH ()

# Once every target exists: a module whose target is gone leaves the build tree (a launcher would
# still offer it by its file name)
INCLUDE(GemRemoveStaleModules)
CMAKE_LANGUAGE(DEFER CALL GEM_REMOVE_STALE_MODULES)

################################################################################
# What concerns the tree as a whole, once every library is there
INCLUDE(GemPackage)
INCLUDE(GemConventionTests)

################################################################################
# Everything that can be compiled: <library>-all is a library with its programs and its documentation
LIST (TRANSFORM GEM_LIBRARIES APPEND "-all" OUTPUT_VARIABLE _gem_all)
ADD_CUSTOM_TARGET( "gemfony-build-all" DEPENDS core ${_gem_all}
	COMMENT "Build the entire Gemfony library collection"
)

################################################################################
# The reference documentation of all libraries
IF (DOXYGEN_FOUND)
	LIST (TRANSFORM GEM_LIBRARIES PREPEND "doc-" OUTPUT_VARIABLE _gem_docs)
	ADD_CUSTOM_TARGET (doc DEPENDS ${_gem_docs}
		COMMENT "Generating aggregated Doxygen documentation for all Geneva libraries."
	)
ENDIF ()
