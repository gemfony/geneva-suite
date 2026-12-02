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
# the tree is built with. CMAKE_BUILD_TYPE in the cache equals GEM_BUILD_TYPE (the build driver's
# choice, genevaConfig.gcfg: BUILDMODE) and is not empty -- an IDE, "cmake -L" or a script reading
# the cache otherwise sees no build type while the tree is built as GEM_BUILD_TYPE says.
# Inputs (via -D): BUILD_DIR.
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
IF(NOT "${_c_CMAKE_BUILD_TYPE}" STREQUAL "${_c_GEM_BUILD_TYPE}")
	MESSAGE(FATAL_ERROR "The cache of ${BUILD_DIR} holds CMAKE_BUILD_TYPE '${_c_CMAKE_BUILD_TYPE}', "
		"the tree is built as GEM_BUILD_TYPE '${_c_GEM_BUILD_TYPE}'")
ENDIF()
MESSAGE(STATUS "Build type in the cache: ${_c_CMAKE_BUILD_TYPE}")
