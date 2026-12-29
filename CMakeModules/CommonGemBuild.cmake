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
# installed: a project outside the tree uses find_package(Geneva).
#

################################################################################
# The switches of the build are declared, with their defaults, in the top-level CMakeLists.txt;
# the build type (CMAKE_BUILD_TYPE, else Debug) is decided by VALIDATE_BUILD_TYPE
# (IdentifySystemParameters.cmake)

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

# The MQTT transport (GEM_BUILD_WITH_MQTT_CONSUMER: on|off, declared in the top-level
# CMakeLists.txt) needs Boost.MQTT5, part of Boost since 1.88 and so of every Boost Geneva accepts. Resolved here into
# GEM_MQTT_CONSUMER_ENABLED.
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

# MPI for C++ (and, with tests, its launcher MPIEXEC_EXECUTABLE, on which every MPI test
# registration relies) was found where the top-level CMakeLists.txt resolves the MPI consumer
# into GEM_MPI_CONSUMER_ENABLED.

################################################################################
# The names of the Geneva libraries: the six of the collection, their layers and their link order
# come from the table in GemLibraries.cmake
INCLUDE(${CMAKE_CURRENT_LIST_DIR}/GemLibraries.cmake)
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

FUNCTION(_GEM_COLLECT_TARGETS_RECURSIVE _out_var _dir)
	GET_PROPERTY(_subdirs DIRECTORY "${_dir}" PROPERTY SUBDIRECTORIES)
	GET_PROPERTY(_targets DIRECTORY "${_dir}" PROPERTY BUILDSYSTEM_TARGETS)
	SET(_acc "")
	# Skip targets that opt out of the aggregate (GEM_EXCLUDE_FROM_AGGREGATE): opt-in maintenance
	# targets (e.g. config-reference, which regenerates a version-controlled tree) must not run as part
	# of a normal build.
	FOREACH(_t ${_targets})
		GET_TARGET_PROPERTY(_excl ${_t} GEM_EXCLUDE_FROM_AGGREGATE)
		IF(NOT _excl)
			LIST(APPEND _acc ${_t})
		ENDIF()
	ENDFOREACH()
	FOREACH(_sub ${_subdirs})
		_GEM_COLLECT_TARGETS_RECURSIVE(_child "${_sub}")
		LIST(APPEND _acc ${_child})
	ENDFOREACH()
	SET(${_out_var} "${_acc}" PARENT_SCOPE)
ENDFUNCTION()

FUNCTION(GEM_AGGREGATE_TARGET _name)
	_GEM_COLLECT_TARGETS_RECURSIVE(_collected "${CMAKE_CURRENT_SOURCE_DIR}")
	IF(_collected)
		LIST(REMOVE_DUPLICATES _collected)
	ENDIF()
	ADD_CUSTOM_TARGET("${_name}" DEPENDS ${_collected}
		COMMENT "Building all auto-collected targets for \"${_name}\".")
ENDFUNCTION()

###############################################################################
# Build-time config materialization (GEM_MATERIALIZE_CONFIGS). The function body lives in the
# shared, installable GemConfigMaterialization.cmake so the SAME mechanism is available to an
# out-of-tree project that consumes an installed Geneva via find_package(Geneva) (the installed
# GenevaConfig.cmake includes the same file).
INCLUDE(${CMAKE_CURRENT_LIST_DIR}/GemConfigMaterialization.cmake)

###############################################################################
# The stamp of a user's program (GEM_STAMP_PROGRAM), shared with the installed package like
# the materialization above. The in-tree examples and benchmarks are not stamped: they are
# Geneva's own tree, whose commit the HELLO names already.
INCLUDE(${CMAKE_CURRENT_LIST_DIR}/GemProgramStamp.cmake)

###############################################################################
# The test-size label helper (GEM_TEST_SIZE). In-tree only: it is about how THIS suite is
# scheduled, not about anything an installed Geneva exposes.
INCLUDE(${CMAKE_CURRENT_LIST_DIR}/GemTestSize.cmake)

###############################################################################
# A program of the tree and its test, each in one call (GEM_ADD_PROGRAM, GEM_REGISTER_TEST,
# GEM_ADD_CATCH2_TEST). In-tree only, like the size labels.
INCLUDE(${CMAKE_CURRENT_LIST_DIR}/GemPrograms.cmake)

###############################################################################
# The pkg-config files of the installation (GEM_INSTALL_PKGCONFIG_FILES)
INCLUDE(${CMAKE_CURRENT_LIST_DIR}/GemPkgConfig.cmake)

###############################################################################
# The registration of a test that starts MPI jobs (GEM_ADD_MPI_TEST): a directory of its own
# for Open MPI's shared-memory files. In-tree only, like the size labels.
INCLUDE(${CMAKE_CURRENT_LIST_DIR}/GemMpiTest.cmake)

###############################################################################
# The registration of a test that a mistake does not compile (GEM_ADD_COMPILE_FAIL_TEST). In-tree
# only, like the size labels.
INCLUDE(${CMAKE_CURRENT_LIST_DIR}/GemCompileFailTest.cmake)

###############################################################################
# The registration of a libFuzzer program and a short run of it (GEM_ADD_FUZZ_TEST). In-tree only,
# like the size labels.
INCLUDE(${CMAKE_CURRENT_LIST_DIR}/GemFuzzTest.cmake)

###############################################################################
# The check that a library's programs link only the library's own closure
# (gem_check_link_closure). In-tree only, like the size labels.
INCLUDE(${CMAKE_CURRENT_LIST_DIR}/GemLinkClosure.cmake)

###############################################################################
# Runtime-loadable / compiled-in individual packaging helpers
# (GENEVA_DECLARE_MODULE). The function bodies live in the shared,
# installable GenevaIndividualModule.cmake so the SAME helpers are available to an out-of-tree project
# that consumes an installed Geneva via find_package(Geneva). The targets they make compile with the
# compile requirements of the geneva library target: here the in-tree one, in the installed
# GenevaConfig.cmake Geneva::geneva.
SET(_GENEVA_INDIVIDUAL_TARGET ${GENEVA_LIBNAME})

# ABI-affecting compile options a loadable individual module MUST match: it links none of the Geneva
# libraries, so it inherits none of their build flags and would otherwise pick up the consumer's toolchain
# defaults. The axis that bites is _GLIBCXX_ASSERTIONS (part of the module-compat fingerprint's abi_flags):
# on this stdlib it is toggled by the OPTIMISATION / _FORTIFY_SOURCE level (on at -O0, off at -O2+), NOT by
# NDEBUG. So propagate Geneva's effective build-type compile flags (e.g. "-O3 -DNDEBUG" for Release) to the
# module, which makes its _GLIBCXX_ASSERTIONS state -- and hence abi_flags -- match this Geneva regardless
# of the consumer's own build type. (A sanitizer / _GLIBCXX_DEBUG build would be carried the same way, since
# those flags are in the build-type flags too.)
STRING(TOUPPER "${CMAKE_BUILD_TYPE}" _gi_bt_u)
SEPARATE_ARGUMENTS(_GENEVA_INDIVIDUAL_ABI_OPTIONS UNIX_COMMAND
	"${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${_gi_bt_u}}")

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
