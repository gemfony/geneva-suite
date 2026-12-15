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
# Driver of the fixture RunWrittenConfigRemoved, which every test requires (GemTestSize.cmake):
# before the tests run, it removes the configuration files that earlier test runs wrote into the
# build tree. A program writes the default configuration files it misses into ./config and refuses
# a file with a key it does not know; a file an older tree wrote would otherwise turn a test red
# after a key is renamed, until the build tree is made anew.
#
# Removed are the *.json files in every directory named config below BUILD_DIR, except the paths
# of KEEP: the configuration that configure or the build writes (a directory, kept whole, or a
# single file). Those register themselves in the global property GEM_GENERATED_CONFIG_PATHS
# where they are written. Symbolic links to directories are not followed, so nothing outside the
# build tree is touched; a build tree that holds the source tree is refused.
#
# Inputs (via -D): BUILD_DIR, SOURCE_DIR, KEEP (the kept paths, separated by "|").
#
################################################################################

FOREACH(_var BUILD_DIR SOURCE_DIR)
	IF(NOT IS_DIRECTORY "${${_var}}")
		MESSAGE(FATAL_ERROR "GemRemoveRunConfig.cmake needs -D${_var}=<a directory>")
	ENDIF()
ENDFOREACH()
CMAKE_PATH(IS_PREFIX BUILD_DIR "${SOURCE_DIR}" NORMALIZE _holds_source)
IF(_holds_source)
	MESSAGE(FATAL_ERROR "The build tree ${BUILD_DIR} holds the source tree ${SOURCE_DIR}: "
		"nothing is removed")
ENDIF()
STRING(REPLACE "|" ";" _keep "${KEEP}")

FILE(GLOB_RECURSE _dirs LIST_DIRECTORIES true "${BUILD_DIR}/config")
SET(_removed 0)
FOREACH(_dir IN LISTS _dirs)
	IF(NOT _dir MATCHES "/config$" OR NOT IS_DIRECTORY "${_dir}" OR _dir IN_LIST _keep)
		CONTINUE()
	ENDIF()
	FILE(GLOB _files "${_dir}/*.json")
	FOREACH(_file IN LISTS _files)
		IF(NOT _file IN_LIST _keep)
			FILE(REMOVE "${_file}")
			MATH(EXPR _removed "${_removed} + 1")
		ENDIF()
	ENDFOREACH()
ENDFOREACH()
MESSAGE(STATUS "Removed ${_removed} run-written configuration files below ${BUILD_DIR}")
