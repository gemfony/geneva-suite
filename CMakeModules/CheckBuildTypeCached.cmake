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
# Driver of the test BuildTypeCached: the cache of a single-config build tree holds the build type
# the tree is built with. CMAKE_BUILD_TYPE in the cache is not empty and, when GEM_BUILD_TYPE (the
# build driver's choice, genevaConfig.gcfg: BUILDMODE) was given, equals it -- an IDE, "cmake -L" or
# a script reading the cache otherwise sees no build type, or another one than the tree is built as.
# With SOURCE_DIR it also checks the choice itself (VALIDATE_BUILD_TYPE, IdentifySystemParameters.cmake):
# GEM_BUILD_TYPE first, else a given CMAKE_BUILD_TYPE, else Release.
# Inputs (via -D): BUILD_DIR, SOURCE_DIR.
################################################################################

IF(NOT DEFINED BUILD_DIR)
	MESSAGE(FATAL_ERROR "CheckBuildTypeCached.cmake needs -DBUILD_DIR=...")
ENDIF()

LOAD_CACHE(${BUILD_DIR} READ_WITH_PREFIX _c_ CMAKE_BUILD_TYPE GEM_BUILD_TYPE CMAKE_CONFIGURATION_TYPES)
IF(_c_CMAKE_CONFIGURATION_TYPES)
	MESSAGE(STATUS "A multi-config build tree: the build type is chosen at build time")
	RETURN()
ENDIF()
IF("${_c_CMAKE_BUILD_TYPE}" STREQUAL "")
	MESSAGE(FATAL_ERROR "The cache of ${BUILD_DIR} holds no CMAKE_BUILD_TYPE (GEM_BUILD_TYPE is '${_c_GEM_BUILD_TYPE}')")
ENDIF()
# GEM_BUILD_TYPE is in the cache only when it was given (the build driver gives it)
IF(DEFINED _c_GEM_BUILD_TYPE AND NOT "${_c_CMAKE_BUILD_TYPE}" STREQUAL "${_c_GEM_BUILD_TYPE}")
	MESSAGE(FATAL_ERROR "The cache of ${BUILD_DIR} holds CMAKE_BUILD_TYPE '${_c_CMAKE_BUILD_TYPE}', "
		"the tree is built as GEM_BUILD_TYPE '${_c_GEM_BUILD_TYPE}'")
ENDIF()
MESSAGE(STATUS "Build type in the cache: ${_c_CMAKE_BUILD_TYPE}")

# The choice of the build type, case by case, in a scope of its own per case
IF(DEFINED SOURCE_DIR)
	INCLUDE(${SOURCE_DIR}/CMakeModules/IdentifySystemParameters.cmake)
	FUNCTION(_check_choice _gem _cmake _expected)
		# VALIDATE_BUILD_TYPE writes the cache: each case starts without the previous case's entry
		UNSET(GEM_BUILD_TYPE)
		UNSET(CMAKE_BUILD_TYPE)
		UNSET(CMAKE_BUILD_TYPE CACHE)
		IF(NOT "${_gem}" STREQUAL "-")
			SET(GEM_BUILD_TYPE "${_gem}")
		ENDIF()
		IF(NOT "${_cmake}" STREQUAL "-")
			SET(CMAKE_BUILD_TYPE "${_cmake}")
		ENDIF()
		VALIDATE_BUILD_TYPE()
		IF(NOT "${CMAKE_BUILD_TYPE}" STREQUAL "${_expected}" OR NOT "${GEM_BUILD_TYPE}" STREQUAL "${_expected}")
			MESSAGE(FATAL_ERROR "GEM_BUILD_TYPE '${_gem}', CMAKE_BUILD_TYPE '${_cmake}' gave "
				"CMAKE_BUILD_TYPE '${CMAKE_BUILD_TYPE}', GEM_BUILD_TYPE '${GEM_BUILD_TYPE}'; expected ${_expected}")
		ENDIF()
	ENDFUNCTION()
	_check_choice(Debug - Debug)
	_check_choice(- Debug Debug)
	_check_choice(Release Debug Release)
	_check_choice(- - Release)
	MESSAGE(STATUS "The build type is chosen as documented")
ENDIF()
