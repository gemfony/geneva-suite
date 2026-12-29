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

################################################################################
# The build type, then the system and the compiler, as early as possible

INCLUDE(IdentifySystemParameters)
VALIDATE_BUILD_TYPE()
FLAG_UNSUPPORTED_SETUPS()

################################################################################
# The C++ standard: C++23, or a newer one given as CMAKE_CXX_STANDARD at the user's own risk (98, C++98, is
# the one value that is below 23 and larger as a number)
IF( NOT DEFINED CMAKE_CXX_STANDARD )
	SET( CMAKE_CXX_STANDARD "23" )
ELSEIF( CMAKE_CXX_STANDARD EQUAL 98 OR CMAKE_CXX_STANDARD LESS 23 )
	MESSAGE(FATAL_ERROR
		"Geneva requires C++23 or newer, but CMAKE_CXX_STANDARD=${CMAKE_CXX_STANDARD} was requested.")
ENDIF()

SET(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The standard of the device code (.cu), which trails that of the host code: nvcc (CUDA 13.3) has no C++23
# dialect for it. Set here, it keeps every CUDA target off the inherited C++23. Raise it once nvcc can.
IF( NOT DEFINED CMAKE_CUDA_STANDARD )
	SET( CMAKE_CUDA_STANDARD "20" )
ENDIF()
SET(CMAKE_CUDA_STANDARD_REQUIRED ON)

SET_COMPILER_FLAGS()

################################################################################
# Boost, at least GEM_MIN_BOOST_VERSION (GemRequirements.cmake), and Catch2 for the tests

SET (Boost_USE_STATIC_LIBS OFF)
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
# The six libraries of the collection, their layers and their link order: the table in GemLibraries.cmake.
# Beside them stand two that exist only with the MPI consumer, because MPI is a library not every machine has.
INCLUDE(GemLibraries)
# Courtier's MPI library: holds the process's one MPI environment (libs/courtier/src/mpi). Nothing that
# does not use MPI links it.
SET ( COURTIER_MPI_LIBNAME "gemfony-courtier-mpi" )
# Geneva's MPI module, loaded at run time (libs/geneva/src)
SET ( GENEVA_MPI_LIBNAME "gemfony-geneva-mpi" )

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
STRING (TOUPPER ${CMAKE_BUILD_TYPE} _gem_build_type)
STRING (STRIP "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${_gem_build_type}}" CMAKE_CXX_FLAGS_STRIPPED)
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
# GEM_AGGREGATE_TARGET(<name>): a target that builds every target of the calling directory and those
# below it. Called after the ADD_SUBDIRECTORY calls; what is added there is picked up by itself.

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
INCLUDE(GemPrograms)                # GEM_ADD_PROGRAM, GEM_REGISTER_TEST and what builds on them
INCLUDE(GemPkgConfig)               # GEM_INSTALL_PKGCONFIG_FILES
INCLUDE(GemMpiTest)                 # GEM_ADD_MPI_TEST
INCLUDE(GemCompileFailTest)         # GEM_ADD_COMPILE_FAIL_TEST
INCLUDE(GemFuzzTest)                # GEM_ADD_FUZZ_TEST
INCLUDE(GemLinkClosure)             # gem_check_link_closure

###############################################################################
# The packaging of modules (GENEVA_DECLARE_MODULE), shared with the installed package. Its targets compile
# with the requirements of the geneva library: here the one of the tree, in GenevaConfig.cmake
# Geneva::geneva.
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
