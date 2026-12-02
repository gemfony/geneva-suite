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
# Driver for the test BuildScriptReadsDefaultConfig.
#
# scripts/build.sh reads scripts/genevaConfig.gcfg first and then the user's .gcfg, which overrides
# what it sets. This driver compares the cmake calls build.sh --dryrun prints: without a .gcfg the
# call is the one for genevaConfig.gcfg itself; a .gcfg that sets only the build mode changes only
# the build type; one that sets a Boost location variable replaces all three of them.
#
# Input (passed via -D):
#   SCRIPT     the path of scripts/build.sh
#   WORK_DIR   a directory in the build tree this driver may remove and create
#
################################################################################

IF(NOT SCRIPT OR NOT WORK_DIR)
	MESSAGE(FATAL_ERROR "CheckBuildScriptDefaults.cmake needs -DSCRIPT=<build.sh> and -DWORK_DIR=<directory>")
ENDIF()
FILE(REMOVE_RECURSE "${WORK_DIR}")
FILE(MAKE_DIRECTORY "${WORK_DIR}/boost/include/boost")
FILE(WRITE "${WORK_DIR}/boost/include/boost/version.hpp" "")

# _call <variable> [<.gcfg>]: the cmake call build.sh --dryrun prints in WORK_DIR
FUNCTION(_call _var)
	EXECUTE_PROCESS(COMMAND "${SCRIPT}" --dryrun ${ARGN} WORKING_DIRECTORY "${WORK_DIR}"
		RESULT_VARIABLE _status OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
	IF(NOT _status EQUAL 0 OR NOT _out MATCHES "Configuring with command: \"([^\n]*)\"")
		MESSAGE(FATAL_ERROR "build.sh --dryrun ${ARGN}: status ${_status}, no cmake call:\n${_out}")
	ENDIF()
	SET(${_var} "${CMAKE_MATCH_1}" PARENT_SCOPE)
ENDFUNCTION()

# _expect <what> <got> <expected>
FUNCTION(_expect _what _got _expected)
	IF(NOT _got STREQUAL _expected)
		MESSAGE(FATAL_ERROR "${_what}:\n  got      ${_got}\n  expected ${_expected}")
	ENDIF()
	MESSAGE(STATUS "${_what}: as expected")
ENDFUNCTION()

_call(_none)
GET_FILENAME_COMPONENT(_scripts "${SCRIPT}" DIRECTORY)
CONFIGURE_FILE("${_scripts}/genevaConfig.gcfg" "${WORK_DIR}/full.gcfg" COPYONLY)
_call(_full full.gcfg)
_expect("without a .gcfg, the settings of genevaConfig.gcfg" "${_none}" "${_full}")

FILE(WRITE "${WORK_DIR}/release.gcfg" "BUILDMODE=\"Release\"\n")
_call(_release release.gcfg)
STRING(REPLACE "-DCMAKE_BUILD_TYPE=Debug" "-DCMAKE_BUILD_TYPE=Release" _expected "${_none}")
_expect("a .gcfg with only BUILDMODE changes only the build type" "${_release}" "${_expected}")

FILE(WRITE "${WORK_DIR}/split.gcfg"
	"BOOSTLIBS=\"${WORK_DIR}/boost/lib\"\nBOOSTINCL=\"${WORK_DIR}/boost/include\"\n")
_call(_split split.gcfg)
STRING(REGEX REPLACE "-DBOOST_ROOT=[^ ]* " "-DBOOST_LIBRARYDIR=${WORK_DIR}/boost/lib -DBOOST_INCLUDEDIR=${WORK_DIR}/boost/include "
	_expected "${_none}")
_expect("a .gcfg with BOOSTLIBS and BOOSTINCL replaces BOOSTROOT" "${_split}" "${_expected}")
