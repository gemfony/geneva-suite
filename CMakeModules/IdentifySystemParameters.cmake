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

# Include guard
IF(NOT IDENTIFY_SYSTEM_PARAMETERS_INCLUDED)
SET(IDENTIFY_SYSTEM_PARAMETERS_INCLUDED TRUE)

###############################################################################
# Includes

INCLUDE(CheckCXXCompilerFlag)

###############################################################################
# Global variables

# Clang settings
SET(CLANG_DEF_IDENTIFIER "Clang")
SET(CLANG_DEF_MIN_CXX14_VERSION "3.4")
SET(CLANG_DEF_MIN_CXX1Z_VERSION "3.9")
SET(CLANG_DEF_CXX14_STANDARD_FLAG "-std=c++14")
SET(CLANG_DEF_CXX1Z_STANDARD_FLAG "-std=c++1z")

# GCC settings
SET(GNU_DEF_IDENTIFIER "GNU")
SET(GNU_DEF_MIN_CXX14_VERSION "4.9")
SET(GNU_DEF_MIN_CXX1Z_VERSION "6.0")
SET(GNU_DEF_CXX14_STANDARD_FLAG "-std=c++14")
SET(GNU_DEF_CXX1Z_STANDARD_FLAG "-std=c++1z")

# Default compiler settings
SET(NONE_DEF_STANDARD_FLAG "")

###############################################################################
# The build type is CMAKE_BUILD_TYPE alone (build.sh passes BUILDMODE as it): one of
# GEM_BUILD_TYPES, Debug when none is given (the default of scripts/genevaConfig.gcfg). The cache holds the type in effect, so that whatever
# reads the cache (an IDE, cmake -L, a script) sees the type the tree is built with. The former
# second name GEM_BUILD_TYPE is refused with its replacement.
#
MACRO (
	VALIDATE_BUILD_TYPE
)
	SET(GEM_BUILD_TYPES Debug Release RelWithDebInfo MinSizeRel)
	IF(DEFINED GEM_BUILD_TYPE)
		MESSAGE(FATAL_ERROR "GEM_BUILD_TYPE is gone: give the build type as CMAKE_BUILD_TYPE "
			"(genevaConfig.gcfg: BUILDMODE). A build directory configured with it is configured "
			"again (build.sh <gcfg> --clean), or the entry is removed with cmake -U GEM_BUILD_TYPE")
	ENDIF()
	IF(NOT CMAKE_BUILD_TYPE)
		SET(CMAKE_BUILD_TYPE Debug)
	ENDIF()
	IF(NOT CMAKE_BUILD_TYPE IN_LIST GEM_BUILD_TYPES)
		MESSAGE(FATAL_ERROR "Unknown build type CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE} (one of ${GEM_BUILD_TYPES})")
	ENDIF()
	SET(CMAKE_BUILD_TYPE "${CMAKE_BUILD_TYPE}" CACHE STRING "The build type" FORCE)
	SET_PROPERTY(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS ${GEM_BUILD_TYPES})
	MESSAGE(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
ENDMACRO()

################################################################################
# Sets the compiler flags for this platform and compiler
#
FUNCTION (
    SET_COMPILER_FLAGS
)
    SET(FLAGS_LOCAL "${CMAKE_CXX_FLAGS}")

    IF(CMAKE_CXX_COMPILER_ID MATCHES ${CLANG_DEF_IDENTIFIER})
        SET(FLAGS_LOCAL "${FLAGS_LOCAL} -Wall -Wno-unused -Wno-attributes -Wno-parentheses-equality -Wno-deprecated-register")
        SET(FLAGS_LOCAL "${FLAGS_LOCAL} -ftemplate-depth=512 -pthread")
    ELSEIF(CMAKE_CXX_COMPILER_ID MATCHES ${GNU_DEF_IDENTIFIER})
        # As for clang: every warning of -Wall except those about unused code, which a library has by
        # nature (a function no example calls is not a defect)
        SET(FLAGS_LOCAL "${FLAGS_LOCAL} -Wall -Wno-unused")
        SET(FLAGS_LOCAL "${FLAGS_LOCAL} -fno-unsafe-math-optimizations -fno-finite-math-only")
        SET(FLAGS_LOCAL "${FLAGS_LOCAL} -fmessage-length=0 -ftemplate-depth=1024 -pthread")
    ELSE()
        MESSAGE(FATAL_ERROR "Unsupported compiler: ${CMAKE_CXX_COMPILER_ID}. Geneva requires GCC or Clang on Linux.")
    ENDIF()

    SET(CMAKE_CXX_FLAGS "${FLAGS_LOCAL}" PARENT_SCOPE)
ENDFUNCTION()

###############################################################################
# Identifies unsupported setups as early as possible
#
FUNCTION (
    FLAG_UNSUPPORTED_SETUPS
)
    # The system the build is made for (INSTALL): Linux; macOS has been built experimentally and is
    # not tested regularly; nothing else.
    IF(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        MESSAGE(WARNING "Geneva is built and tested on Linux; on macOS it has been built "
            "experimentally only and is not tested regularly (INSTALL)")
    ELSEIF(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        MESSAGE(FATAL_ERROR "Geneva builds on Linux (and experimentally on macOS), "
            "not on ${CMAKE_SYSTEM_NAME} (INSTALL)")
    ENDIF()

    # The compiler floor: GEM_MIN_GCC_VERSION and GEM_MIN_CLANG_VERSION (GemRequirements.cmake)
    IF(${CMAKE_CXX_COMPILER_ID} STREQUAL ${CLANG_DEF_IDENTIFIER})
        SET(COMPILER_MIN_VER ${GEM_MIN_CLANG_VERSION})
    ELSEIF(${CMAKE_CXX_COMPILER_ID} STREQUAL ${GNU_DEF_IDENTIFIER})
        SET(COMPILER_MIN_VER ${GEM_MIN_GCC_VERSION})
    ELSE()
        MESSAGE(FATAL_ERROR "Unsupported compiler: ${CMAKE_CXX_COMPILER_ID}. Geneva requires "
            "GCC >= ${GEM_MIN_GCC_VERSION} or Clang >= ${GEM_MIN_CLANG_VERSION}.")
    ENDIF()

    IF(${CMAKE_CXX_COMPILER_VERSION} VERSION_LESS ${COMPILER_MIN_VER})
        MESSAGE(FATAL_ERROR "Compiler version ${CMAKE_CXX_COMPILER_VERSION} is too old. Need >= ${COMPILER_MIN_VER}.")
    ENDIF()
ENDFUNCTION()

###############################################################################
# End of the include-guard

ENDIF(NOT IDENTIFY_SYSTEM_PARAMETERS_INCLUDED)

###############################################################################
# Done
