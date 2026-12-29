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
# The Geneva project template -- a self-contained downstream project.
#
# This directory is not part of the in-tree Geneva build and does not belong to
# the examples: it is the canonical template showing how an external
# project consumes an *installed* Geneva. Copy it out of the tree and it still
# builds. To build it you first need to install Geneva (see INSTALL), then point
# this project at that installation:
#
#   mkdir build && cd build
#   cmake -DCMAKE_PREFIX_PATH=<geneva-install-prefix> ..
#   make
#
# Geneva is located through the CMake config package of the installation
# (find_package(Geneva CONFIG)). The install prefix is supplied through
# CMAKE_PREFIX_PATH or, as for any package, the variable Geneva_ROOT (or
# GENEVA_ROOT), e.g.
#
#   cmake -DGENEVA_ROOT=<geneva-install-prefix> ..
#
################################################################################

CMAKE_MINIMUM_REQUIRED(VERSION 4.0)

PROJECT(GStarter CXX)

# The installed CMake config package (Geneva::* imported targets)
FIND_PACKAGE(Geneva CONFIG REQUIRED)

################################################################################
# The GStarter executable.
#
# Linking Geneva::geneva transitively pulls in courtier/hap/common, the Geneva
# include directories, Boost, the C++23 requirement and (when the install was
# built with it) the MPI consumer dependencies.

# Package the GStarter individual BOTH ways from one source, using the helper
# the installed Geneva CMake package exports -- find_package(Geneva) above brought GENEVA_DECLARE_MODULE
# into scope, so this standalone/out-of-tree example authors its loadable module with the exact same one-line
# declaration the in-tree examples use. It produces a compiled-in object library (GStarterIndividual-obj) and
# a runtime-loadable module (libGStarterIndividual.so). The individual's serialization export lives in
# GStarterIndividual.cpp (SOURCES, in both targets); the module's fixed entry point is
# GStarterIndividualModule.cpp (MODULE, module only).
#! [quickstart-cmake-declare]
GENEVA_DECLARE_MODULE(GStarterIndividual
	MODE    both
	SOURCES GStarterIndividual.cpp
	GLUE    GStarterIndividualModule.cpp)

# (1) The COMPILED-IN variant: the classic bespoke GStarter driver with the individual
# linked in. The object library is listed BEFORE Geneva::geneva, the in-tree convention
# for an object library carrying archive registrations (see the link-order note in
# GENEVA_DECLARE_MODULE).
ADD_EXECUTABLE(GStarter GStarter.cpp)
TARGET_LINK_LIBRARIES(GStarter PRIVATE GStarterIndividual-obj Geneva::geneva)
TARGET_COMPILE_FEATURES(GStarter PRIVATE cxx_std_23)
INSTALL(TARGETS GStarter DESTINATION bin)

# (2) The LOADABLE variant: the module libGStarterIndividual.so, run by the installed
# generic optimizer of Geneva, which has no problem compiled in (the test GStarterModule below):
#   <geneva-install-prefix>/bin/geneva-optimize --individual ./libGStarterIndividual.so
INSTALL(TARGETS GStarterIndividual DESTINATION lib)
#! [quickstart-cmake-declare]

################################################################################
# Stamp GStarter with the commit of this project's sources (when they are inside a git work
# tree, at its top or in a subdirectory; "-dirty" when a tracked file has changed). A server names it in the greeting it sends
# each client, and a client built from other sources ends instead of computing with them. Add
# IDENTITY <text> to give a text of your own instead.

GEM_STAMP_PROGRAM(GStarter)

################################################################################
# Materialize the configuration files from code defaults at build time, so the
# example can be run directly from the build tree (GStarter expects
# ./config/*.json). find_package(Geneva) above exported the same
# GEM_MATERIALIZE_CONFIGS mechanism the in-tree examples use: after GStarter
# is built it runs once with --update_configs, which (re)creates every config
# file the example reads under <build>/config from the code's registered
# defaults. No hand-maintained config files are shipped.

GEM_MATERIALIZE_CONFIGS(GStarter bin/config)

################################################################################
# The tests ("ctest" in the build directory).

ENABLE_TESTING()

# The module, run by the installed generic optimizer, which the Geneva package names
# Geneva::geneva-optimize, with the project's adaption file and the configuration files in ./config
ADD_TEST(NAME GStarterModule COMMAND Geneva::geneva-optimize
	--individual $<TARGET_FILE:GStarterIndividual>
	-a "ea(adaption=${CMAKE_CURRENT_SOURCE_DIR}/GStarterAdaption.json)")

# Optional unit test.
# The unit test runs the standard tests of the installed collection's harness
# (common/testing/GStandardTests.hpp, found through Geneva::geneva's include
# directories) on GStarterIndividual, plus the individual's own test cases. It
# needs Catch2 v3 and nothing else; without Catch2 it is skipped with a notice.

FIND_PACKAGE(Catch2 3 QUIET)

IF (Catch2_FOUND)
	SET(TESTNAME GStarterIndividualUnitTests)

	ADD_EXECUTABLE(${TESTNAME} Tests/UnitTests/GStarterIndividualUnitTests.cpp)

	# The object library before Geneva::geneva, as for GStarter above.
	TARGET_LINK_LIBRARIES(${TESTNAME} PRIVATE
		GStarterIndividual-obj
		Geneva::geneva
		Catch2::Catch2WithMain
	)

	TARGET_COMPILE_FEATURES(${TESTNAME} PRIVATE cxx_std_23)

	ADD_TEST(NAME ${TESTNAME} COMMAND ${TESTNAME})
ELSE ()
	MESSAGE(STATUS "Skipping GStarterIndividualUnitTests: Catch2 v3 was not found")
ENDIF ()
