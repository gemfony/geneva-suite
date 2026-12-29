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
# This module sets up the build of the Geneva collection itself. It is not
# installed: a project outside the tree uses find_package(Geneva). Included after GemOptions,
# GemInstrumentation, whose flags stand before those set here, and GemInstallLayout, which its summary
# names.
#

GEM_NEEDS(GEM_SANITIZER GemInstrumentation)
GEM_NEEDS(INFO_INSTALL_PREFIX GemInstallLayout)

###############################################################################
# Include host and compiler identification functions

INCLUDE(IdentifySystemParameters)

################################################################################
# Validate the build type chosen by the user. This macro also sets
# the variable CMAKE_BUILD_TYPE accordingly.

VALIDATE_BUILD_TYPE()

###############################################################################
# Identify unsupported setups as early as possible

FLAG_UNSUPPORTED_SETUPS()

################################################################################
# Set the C++ standard to be used

# Geneva requires at least the C++23 Standard. The user may force a NEWER value
# at his own risk by setting CMAKE_CXX_STANDARD; anything below 23 is rejected
# (98, C++98, is the one value that is below 23 and larger as a number).
IF( NOT DEFINED CMAKE_CXX_STANDARD )
	SET( CMAKE_CXX_STANDARD "23" )
ELSEIF( CMAKE_CXX_STANDARD EQUAL 98 OR CMAKE_CXX_STANDARD LESS 23 )
	MESSAGE(FATAL_ERROR
		"Geneva requires C++23 or newer, but CMAKE_CXX_STANDARD=${CMAKE_CXX_STANDARD} was requested.")
ENDIF()

SET(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The CUDA device dialect is set centrally here too, and DELIBERATELY trails the host C++ standard:
# nvcc (CUDA 13.3) does not implement a C++23 device dialect yet, and Geneva's device code (.cu) is
# intentionally kept at C++20. Setting it centrally keeps every CUDA target off the inherited C++23
# (which nvcc would reject) without any per-target restatement. Only relevant when CUDA is enabled;
# harmless as an unused variable otherwise. Raise this in lockstep once nvcc gains C++23 device support.
IF( NOT DEFINED CMAKE_CUDA_STANDARD )
	SET( CMAKE_CUDA_STANDARD "20" )
ENDIF()
SET(CMAKE_CUDA_STANDARD_REQUIRED ON)

################################################################################
# Set the compiler flags

SET_COMPILER_FLAGS()

################################################################################
# Geneva only supports shared libraries

################################################################################
# Define the required Boost environment

SET (Boost_USE_STATIC_LIBS OFF)

# The minimum Boost version is GEM_MIN_BOOST_VERSION (GemRequirements.cmake)

# These are the libraries required for any Geneva build
SET (
		GEM_BOOST_LIBS
		json
		program_options
)

# Search for the required libraries. Boost.Process is no part of GEM_BOOST_LIBS, which the installed
# package asks for: only common uses it, privately (runExternalCommand).
MESSAGE("Searching for Boost...\n")
FIND_PACKAGE(
		Boost
		${GEM_MIN_BOOST_VERSION} REQUIRED
		COMPONENTS ${GEM_BOOST_LIBS} process
)
MESSAGE("")

IF (GEM_BUILD_TESTS)
	MESSAGE("Searching for Catch2...\n")
	FIND_PACKAGE(Catch2 3 REQUIRED)
	MESSAGE("")
ENDIF()

# The MQTT transport (GEM_BUILD_WITH_MQTT_CONSUMER: on|off) needs Boost.MQTT5, part of Boost since 1.88
# and so of every Boost Geneva accepts. Resolved here into GEM_MQTT_CONSUMER_ENABLED.
IF(NOT GEM_BUILD_WITH_MQTT_CONSUMER MATCHES "^([Oo][Nn]|[Oo][Ff][Ff]|1|0|[Tt][Rr][Uu][Ee]|[Ff][Aa][Ll][Ss][Ee])$")
	MESSAGE(FATAL_ERROR "GEM_BUILD_WITH_MQTT_CONSUMER (genevaConfig.gcfg: BUILDMQTTCONSUMER) is on or "
		"off, not '${GEM_BUILD_WITH_MQTT_CONSUMER}'")
ENDIF()
SET(GEM_MQTT_CONSUMER_ENABLED ${GEM_BUILD_WITH_MQTT_CONSUMER})
IF(GEM_MQTT_CONSUMER_ENABLED)
	FIND_PATH(GEM_BOOST_MQTT5_DIR boost/mqtt5/mqtt_client.hpp PATHS ${Boost_INCLUDE_DIRS} NO_DEFAULT_PATH)
	IF(NOT GEM_BOOST_MQTT5_DIR)
		MESSAGE(FATAL_ERROR "The MQTT consumer needs Boost.MQTT5 (boost/mqtt5/mqtt_client.hpp), part of "
			"Boost since 1.88; the Boost in use (${Boost_INCLUDE_DIRS}) has none. Use a complete "
			"Boost (INSTALL) or build without the MQTT consumer (BUILDMQTTCONSUMER=0)")
	ENDIF()
	MESSAGE(STATUS "MQTT consumer: built")
ELSE()
	MESSAGE(STATUS "MQTT consumer: not built (GEM_BUILD_WITH_MQTT_CONSUMER=off)")
ENDIF()

################################################################################
# The names of the Geneva libraries: the six of the collection, their layers and their link order
# come from the table in GemLibraries.cmake
INCLUDE(GemLibraries)
# Courtier's MPI library: built only with the MPI consumer; holds the process's one MPI
# environment (libs/courtier/src/mpi). Nothing that does not use MPI links it.
SET ( COURTIER_MPI_LIBNAME      "gemfony-courtier-mpi" )
# The CUDA backend of the batch consumer is folded INTO gemfony-courtier as an opt-in add-on
# (GEM_BUILD_WITH_CUDA_BACKEND): when enabled, courtier carries it and loads the CUDA driver at run
# time; when disabled, no CUDA code is compiled into courtier. There is no separate CUDA library. The
# MPI consumer, by contrast, lives in a module of its own (GENEVA_MPI_LIBNAME below), because MPI is
# a library not every machine has.
# Geneva's MPI module: built only with the MPI consumer, and loaded at run time (libs/geneva/src)
SET ( GENEVA_MPI_LIBNAME        "gemfony-geneva-mpi" )
# The sample individuals live in Gem::Geneva::Individuals under geneva/{include,src}/individuals/ and are
# packaged next to it (object libraries and loadable modules, libs/geneva/src/CMakeLists.txt),
# not compiled into gemfony-geneva. There is no separate individuals library.

################################################################################
# Print a summary of the build settings before continuing with the main script

MESSAGE ("========================================")
MESSAGE ("")
MESSAGE ("Building:")
MESSAGE ("\tthe Geneva library collection")
MESSAGE ("\tdynamically linked")
IF (GEM_BUILD_TESTS)
	MESSAGE ("\tincluding testing code")
ELSE ()
	MESSAGE ("\twithout testing code")
ENDIF ()
MESSAGE ("\tin ${CMAKE_BUILD_TYPE} mode")

MESSAGE ("\twith Boost include location:\t ${Boost_INCLUDE_DIRS}")

MESSAGE ("\tusing compiler:\t\t\t ${CMAKE_CXX_COMPILER_ID} v${CMAKE_CXX_COMPILER_VERSION}")
STRING (TOUPPER ${CMAKE_BUILD_TYPE} B_MODE)
SET (CMAKE_CXX_FLAGS_ALL "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${B_MODE}}")
STRING (STRIP "${CMAKE_CXX_FLAGS_ALL}" CMAKE_CXX_FLAGS_STRIPPED)
STRING (REGEX REPLACE "[ \t]+" "\n\t\t\t\t\t " CMAKE_CXX_FLAGS_SEP ${CMAKE_CXX_FLAGS_STRIPPED})
MESSAGE ("\twith C++ compiler flags:\t ${CMAKE_CXX_FLAGS_SEP}")

MESSAGE("\tUsing C++ standard ${CMAKE_CXX_STANDARD}")

# Don't print linker options if empty
STRING (STRIP "${CMAKE_EXE_LINKER_FLAGS}" CMAKE_L_FLAGS_STRIPPED)
IF(NOT "${CMAKE_L_FLAGS_STRIPPED}" STREQUAL "")
	STRING (REGEX REPLACE "[ \t]+" "\n\t\t\t\t\t " CMAKE_L_FLAGS_SEP ${CMAKE_L_FLAGS_STRIPPED})
	MESSAGE ("\twith extra linker flags:\t ${CMAKE_L_FLAGS_SEP}")
ENDIF ()
MESSAGE ("\tfor operating system:\t\t ${CMAKE_SYSTEM_NAME}")
MESSAGE ("\tto install into prefix:\t\t ${INFO_INSTALL_PREFIX}")
MESSAGE ("")
MESSAGE ("========================================\n")

###############################################################################
# Drift-proof aggregate-target helper.
#
# GEM_AGGREGATE_TARGET(<name>) creates a custom target depending on EVERY
# buildsystem target defined in the current directory and all of its
# subdirectories (recursively). Call it AFTER the ADD_SUBDIRECTORY() calls of
# a CMakeLists. No DEPENDS list has to be kept by hand: anything added under
# the directory is picked up automatically.

INCLUDE(GemCollectTargets)
FUNCTION(GEM_AGGREGATE_TARGET _name)
	GEM_COLLECT_TARGETS(_targets "${CMAKE_CURRENT_SOURCE_DIR}")
	# Without the targets that opt out (GEM_EXCLUDE_FROM_AGGREGATE): opt-in maintenance targets (e.g.
	# config-reference, which regenerates a version-controlled tree) must not run as part of a normal build
	SET(_collected "")
	FOREACH(_t IN LISTS _targets)
		GET_TARGET_PROPERTY(_excluded ${_t} GEM_EXCLUDE_FROM_AGGREGATE)
		IF(NOT _excluded)
			LIST(APPEND _collected ${_t})
		ENDIF()
	ENDFOREACH()
	ADD_CUSTOM_TARGET("${_name}" DEPENDS ${_collected}
		COMMENT "Building all auto-collected targets for \"${_name}\".")
ENDFUNCTION()

###############################################################################
# The functions that declare what is built, tested and installed. Each file says at its top what it offers;
# GemConfigMaterialization and GemProgramStamp are installed with the CMake package as well, so that a
# project outside the tree has them too.
INCLUDE(GemConfigMaterialization)   # GEM_MATERIALIZE_CONFIGS
INCLUDE(GemProgramStamp)            # GEM_STAMP_PROGRAM
INCLUDE(GemTestSize)                # GEM_TEST_SIZE
INCLUDE(GemPrograms)                # GEM_ADD_PROGRAM, GEM_REGISTER_TEST, GEM_ADD_CONVENTION_TEST, GEM_ADD_CATCH2_TEST
INCLUDE(GemPkgConfig)               # GEM_INSTALL_PKGCONFIG_FILES
INCLUDE(GemMpiTest)                 # GEM_ADD_MPI_TEST
INCLUDE(GemCompileFailTest)         # GEM_ADD_COMPILE_FAIL_TEST
INCLUDE(GemFuzzTest)                # GEM_ADD_FUZZ_TEST
INCLUDE(GemLinkClosure)             # gem_check_link_closure

###############################################################################
# Runtime-loadable / compiled-in individual packaging helpers
# (GENEVA_DECLARE_MODULE). The function bodies live in the shared,
# installable GenevaIndividualModule.cmake so the SAME helpers are available to an out-of-tree project
# that consumes an installed Geneva via find_package(Geneva). The targets they make compile with the
# compile requirements of the geneva library target: here the in-tree one, in the installed
# GenevaConfig.cmake Geneva::geneva.
SET(_GENEVA_INDIVIDUAL_TARGET ${GENEVA_LIBNAME})

# The compile options a loadable module must share with this build. It links none of the Geneva libraries,
# so it inherits none of their flags, and the loader refuses it when its build-mode switches (abi_flags,
# common/GBuildFingerprint.hpp) differ from the library's:
#   optimisation level  libstdc++ switches _GLIBCXX_ASSERTIONS on without optimisation and off with it
#   NDEBUG              the checks in Geneva's headers (GEM_DEBUG_CHECK) are then those of the library
#   -fsanitize=...      an instrumented library and another module do not fit; UndefinedBehaviorSanitizer
#                       has no macro of its own, so its definition (GemInstrumentation.cmake) goes along
#   _GLIBCXX_...        definitions that change libstdc++, _GLIBCXX_DEBUG for one
# They are taken from the flags in effect, which are final here, with -O0 and no NDEBUG written out where
# the flags say nothing, so that a user's Release module fits a Debug Geneva. Warning flags and other flags
# of this build stay with it.
STRING(TOUPPER "${CMAKE_BUILD_TYPE}" _gem_build_type)
SEPARATE_ARGUMENTS(_GENEVA_INDIVIDUAL_ABI_OPTIONS UNIX_COMMAND
	"-O0 -UNDEBUG ${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${_gem_build_type}}")
LIST(FILTER _GENEVA_INDIVIDUAL_ABI_OPTIONS INCLUDE REGEX "^(-O.*|-[DU]NDEBUG|-fsanitize=.*|-[DU]_GLIBCXX_.*)$")
IF(GEM_SANITIZER STREQUAL "undefined")
	LIST(APPEND _GENEVA_INDIVIDUAL_ABI_OPTIONS -DGEM_ABI_UBSAN_ACTIVE=1)
ENDIF()
# Of several optimisation levels, or of -D and -U, the last one counts
FOREACH(_kind "-O" "-[DU]NDEBUG")
	SET(_of_kind ${_GENEVA_INDIVIDUAL_ABI_OPTIONS})
	LIST(FILTER _of_kind INCLUDE REGEX "^${_kind}")
	LIST(POP_BACK _of_kind _last)
	LIST(FILTER _GENEVA_INDIVIDUAL_ABI_OPTIONS EXCLUDE REGEX "^${_kind}")
	LIST(APPEND _GENEVA_INDIVIDUAL_ABI_OPTIONS ${_last})
ENDFOREACH()

INCLUDE(GenevaIndividualModule)

################################################################################
# Compile options of the test directories (each libs/<library>/tests/CMakeLists.txt applies them).
# Tests count or fail allocations by replacing the global operator new and delete
# (weft/testing/GAllocationHook.hpp). GCC from version 15 assumes by default that these operators
# have no side effects and may then leave out an allocation with its release (-O2 and above): the
# hook counts nothing, and a test that compares two counts compares 0 with 0. The test directories
# therefore tell GCC that the operators are replaced.
SET(GEM_TEST_COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU>:-fno-assume-sane-operators-new-delete>")

################################################################################
# Done
