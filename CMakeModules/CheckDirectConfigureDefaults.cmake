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
# Driver of the test DirectConfigureAsDefaultConfig: a direct cmake call without settings builds what
# build.sh builds without a .gcfg, i.e. what scripts/genevaConfig.gcfg says. Every switch of the
# cmake call build.sh --dryrun prints (the build type, the installation prefix, GEM_*, HAP_*)
# must have the same value in the cache of a direct configure of the sources, which is
# given only the compiler and Boost's package directory. Two values are the same when they are
# the same text or the same truth value (1/ON/TRUE/YES and 0/OFF/FALSE/NO). Neither builds against
# libc++ (STDLIB / GEM_STDLIB): on Linux the default is the compiler's own library, libstdc++, also
# with clang; libc++ is used only when a .gcfg asks for it.
# Configured once more, the tree must keep its cache as it is.
# Inputs (via -D): SCRIPT (scripts/build.sh), SOURCE_DIR, WORK_DIR (removed and created anew),
# CXX_COMPILER, BOOST_DIR.
################################################################################

FOREACH(_var SCRIPT SOURCE_DIR WORK_DIR CXX_COMPILER BOOST_DIR)
	IF(NOT DEFINED ${_var})
		MESSAGE(FATAL_ERROR "CheckDirectConfigureDefaults.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()
FILE(REMOVE_RECURSE "${WORK_DIR}")
FILE(MAKE_DIRECTORY "${WORK_DIR}/dryrun")

EXECUTE_PROCESS(COMMAND "${SCRIPT}" --dryrun WORKING_DIRECTORY "${WORK_DIR}/dryrun"
	RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
IF(NOT _rc EQUAL 0 OR NOT _out MATCHES "Configuring with command: \"([^\n]*)\"")
	MESSAGE(FATAL_ERROR "build.sh --dryrun: status ${_rc}, no cmake call:\n${_out}")
ENDIF()
SEPARATE_ARGUMENTS(_call UNIX_COMMAND "${CMAKE_MATCH_1}")
SET(_switches "")
FOREACH(_arg IN LISTS _call)
	IF(_arg MATCHES "^-D((GEM_|HAP_)[A-Z0-9_]+|CMAKE_BUILD_TYPE|CMAKE_INSTALL_PREFIX|CMAKE_VERBOSE_MAKEFILE)=(.*)$"
			AND NOT CMAKE_MATCH_1 STREQUAL "GEM_CLANG_FORMAT")
		LIST(APPEND _switches "${CMAKE_MATCH_1}")
		SET(_gcfg_${CMAKE_MATCH_1} "${CMAKE_MATCH_3}")
	ENDIF()
ENDFOREACH()
LIST(LENGTH _switches _n)
IF(_n LESS 10)
	MESSAGE(FATAL_ERROR "Only ${_n} switches in the call of build.sh --dryrun: the search is broken\n${_out}")
ENDIF()

EXECUTE_PROCESS(
	COMMAND ${CMAKE_COMMAND} -S "${SOURCE_DIR}" -B "${WORK_DIR}/tree"
		-DCMAKE_CXX_COMPILER=${CXX_COMPILER} -DBoost_DIR=${BOOST_DIR}
	OUTPUT_FILE "${WORK_DIR}/configure.log" ERROR_FILE "${WORK_DIR}/configure.log"
	RESULT_VARIABLE _rc)
IF(NOT _rc EQUAL 0)
	MESSAGE(FATAL_ERROR "The direct configure failed (${_rc}): ${WORK_DIR}/configure.log")
ENDIF()
LOAD_CACHE("${WORK_DIR}/tree" READ_WITH_PREFIX _cache_ ${_switches} GEM_STDLIB_IS_LIBCXX)
IF(_out MATCHES "-stdlib=libc[+][+]" OR (CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND _cache_GEM_STDLIB_IS_LIBCXX))
	MESSAGE(FATAL_ERROR "A configure without settings builds against libc++; the default on Linux is "
		"the compiler's own library, libstdc++ (${WORK_DIR}/configure.log)")
ENDIF()

SET(_truth_on "^(1|[Oo][Nn]|[Tt][Rr][Uu][Ee]|[Yy][Ee][Ss])$")
SET(_truth_off "^(0|[Oo][Ff][Ff]|[Ff][Aa][Ll][Ss][Ee]|[Nn][Oo])$")
SET(_differ "")
FOREACH(_switch IN LISTS _switches)
	SET(_want "${_gcfg_${_switch}}")
	SET(_got "${_cache_${_switch}}")
	IF(_want STREQUAL _got)
		CONTINUE()
	ENDIF()
	IF((_want MATCHES "${_truth_on}" AND _got MATCHES "${_truth_on}")
			OR (_want MATCHES "${_truth_off}" AND _got MATCHES "${_truth_off}"))
		CONTINUE()
	ENDIF()
	LIST(APPEND _differ "${_switch}: genevaConfig.gcfg '${_want}', a direct cmake call '${_got}'")
ENDFOREACH()
IF(_differ)
	LIST(JOIN _differ "\n  " _differ)
	MESSAGE(FATAL_ERROR "A direct cmake call differs from scripts/genevaConfig.gcfg:\n  ${_differ}")
ENDIF()
MESSAGE(STATUS "All ${_n} switches of a direct cmake call have the defaults of scripts/genevaConfig.gcfg")

# Configured once more, the tree keeps its cache
FILE(READ "${WORK_DIR}/tree/CMakeCache.txt" _first)
EXECUTE_PROCESS(COMMAND ${CMAKE_COMMAND} "${WORK_DIR}/tree"
	OUTPUT_FILE "${WORK_DIR}/configure-again.log" ERROR_FILE "${WORK_DIR}/configure-again.log"
	RESULT_VARIABLE _rc)
FILE(READ "${WORK_DIR}/tree/CMakeCache.txt" _second)
IF(NOT _rc EQUAL 0 OR NOT _first STREQUAL _second)
	FILE(WRITE "${WORK_DIR}/first-cache.txt" "${_first}")
	MESSAGE(FATAL_ERROR "A repeated configure (status ${_rc}) changes the cache: compare "
		"${WORK_DIR}/first-cache.txt with ${WORK_DIR}/tree/CMakeCache.txt")
ENDIF()
MESSAGE(STATUS "A repeated configure keeps the cache")
