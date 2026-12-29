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
# the build type; one that empties BOOSTROOT drops the Boost prefix and leaves the search to CMake.
# The preset that build.sh --generate-preset writes holds the settings of that call, a value with quotes
# and backslashes included. In a configured directory, too, --dryrun with --build builds nothing.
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
FILE(MAKE_DIRECTORY "${WORK_DIR}")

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

FILE(WRITE "${WORK_DIR}/system-boost.gcfg" "BOOSTROOT=\"\"\n")
_call(_system system-boost.gcfg)
STRING(REGEX REPLACE "-DBOOST_ROOT=[^ ]* " "" _expected "${_none}")
IF(_expected STREQUAL _none)
	MESSAGE(FATAL_ERROR "the call without a .gcfg names no Boost prefix to drop:\n  ${_none}")
ENDIF()
_expect("a .gcfg with an empty BOOSTROOT leaves the Boost search to CMake" "${_system}" "${_expected}")

# The same settings in the preset as in the call; the compilers stand there by their names, in the call by
# their paths
FILE(WRITE "${WORK_DIR}/preset.gcfg"
	"CXXEXTRAFLAGS='-DNAME=\\\"a|b\\\" -Wextra'\nLINKEREXTRAFLAGS=\"-Wl,-O1\"\nCUDA_ROOT=\"/opt/no-cuda\"\nMPIROOT=\"/opt/mpi\"\n")
_call(_with_flags preset.gcfg)
EXECUTE_PROCESS(COMMAND "${SCRIPT}" --generate-preset preset.gcfg WORKING_DIRECTORY "${WORK_DIR}"
	RESULT_VARIABLE _status OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
IF(NOT _status EQUAL 0)
	MESSAGE(FATAL_ERROR "build.sh --generate-preset: status ${_status}:\n${_out}")
ENDIF()
FILE(READ "${WORK_DIR}/CMakeUserPresets.json" _json)
STRING(JSON _variables GET "${_json}" configurePresets 0 cacheVariables)
STRING(JSON _n LENGTH "${_variables}")
MATH(EXPR _last "${_n} - 1")
FOREACH(_i RANGE ${_last})
	STRING(JSON _name MEMBER "${_variables}" ${_i})
	STRING(JSON _value GET "${_variables}" ${_name} value)
	STRING(FIND "${_with_flags} " " -D${_name}=${_value} " _at)
	IF(_at EQUAL -1 AND NOT _name MATCHES "^CMAKE_C(XX)?_COMPILER$")
		MESSAGE(FATAL_ERROR "The preset sets ${_name} to '${_value}', the cmake call does not:\n  ${_with_flags}")
	ENDIF()
ENDFOREACH()
STRING(REGEX MATCHALL " -D[A-Za-z_]+=" _in_call "${_with_flags}")
LIST(LENGTH _in_call _n_call)
_expect("the preset holds as many settings as the cmake call" "${_n}" "${_n_call}")

# A configured directory whose cmake fails when it is called
FILE(MAKE_DIRECTORY "${WORK_DIR}/configured")
FILE(WRITE "${WORK_DIR}/configured/CMakeCache.txt" "CMAKE_COMMAND:INTERNAL=false\n")
EXECUTE_PROCESS(COMMAND "${SCRIPT}" --build --dryrun WORKING_DIRECTORY "${WORK_DIR}/configured"
	RESULT_VARIABLE _status OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
_expect("--build --dryrun in a configured directory calls no cmake" "${_status}" "0")
EXECUTE_PROCESS(COMMAND "${SCRIPT}" --build WORKING_DIRECTORY "${WORK_DIR}/configured"
	RESULT_VARIABLE _status OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
_expect("--build in a configured directory ends with the status of the build" "${_status}" "1")
