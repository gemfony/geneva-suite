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
# Driver of the test ModulesSeeHapDefinition: every translation unit of the geneva library, its
# individual modules and object libraries (GENEVA_DECLARE_MODULE),
# examples, tests and benchmarks is compiled with hap's public definition of the default random
# source, so that Gem::Hap::GRandom is the same type in a module as in the library that loads it.
# The default source (queue) defines nothing, so the sources are configured once more, with
# HAP_RANDOM_SOURCE=local, and the compile commands of that tree are read; nothing is built.
# Programs below libs/geneva/ that include neither hap nor geneva are named in _without_hap.
# Inputs (via -D): SOURCE_DIR, WORK_DIR (removed and created anew), CXX_COMPILER, BOOST_DIR.
################################################################################

FOREACH(_var SOURCE_DIR WORK_DIR CXX_COMPILER BOOST_DIR)
	IF(NOT DEFINED ${_var})
		MESSAGE(FATAL_ERROR "CheckModuleHapDefinition.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()

# Targets below libs/geneva/ that link neither hap nor geneva (dietrich and common only)
SET(_without_hap GSpeedupFigure)

FILE(REMOVE_RECURSE "${WORK_DIR}")
FILE(MAKE_DIRECTORY "${WORK_DIR}")
EXECUTE_PROCESS(
	COMMAND ${CMAKE_COMMAND} -S "${SOURCE_DIR}" -B "${WORK_DIR}/tree"
		-DCMAKE_CXX_COMPILER=${CXX_COMPILER} -DBoost_DIR=${BOOST_DIR}
		-DHAP_RANDOM_SOURCE=local -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DGEM_SKIP_CUDA=ON
		-DGEM_BUILD_WITH_MPI_CONSUMER=OFF
		-DGEM_BUILD_TESTS=ON -DGEM_BUILD_EXAMPLES=ON -DGEM_BUILD_BENCHMARKS=ON
	OUTPUT_FILE "${WORK_DIR}/configure.log" ERROR_FILE "${WORK_DIR}/configure.log"
	RESULT_VARIABLE _rc)
IF(NOT _rc EQUAL 0)
	MESSAGE(FATAL_ERROR "The configure with HAP_RANDOM_SOURCE=local failed (${_rc}): ${WORK_DIR}/configure.log")
ENDIF()

# This configure switches the MPI consumer off: no MPI is looked for then
FILE(STRINGS "${WORK_DIR}/tree/CMakeCache.txt" _mpi REGEX "^MPI_")
IF(_mpi)
	MESSAGE(FATAL_ERROR "GEM_BUILD_WITH_MPI_CONSUMER=OFF, but the configure looked for MPI:\n${_mpi}")
ENDIF()

# The Makefile generator writes one "command" line per translation unit; it names the object file
# below CMakeFiles/<target>.dir/ and ends with "-c <source>".
FILE(STRINGS "${WORK_DIR}/tree/compile_commands.json" _commands REGEX "\"command\":")
SET(_checked 0)
SET(_missing "")
FOREACH(_command IN LISTS _commands)
	IF(NOT _command MATCHES " -c [^ ]*/libs/geneva/[^ ]*\"")
		CONTINUE()
	ENDIF()
	IF(NOT _command MATCHES "CMakeFiles/([^/]+)\\.dir/")
		MESSAGE(FATAL_ERROR "No target in the compile command: ${_command}")
	ENDIF()
	SET(_target "${CMAKE_MATCH_1}")
	IF(_target IN_LIST _without_hap)
		CONTINUE()
	ENDIF()
	MATH(EXPR _checked "${_checked} + 1")
	IF(NOT _command MATCHES "-DHAP_DEFAULT_SOURCE_LOCAL=1")
		LIST(APPEND _missing "${_target}")
	ENDIF()
ENDFOREACH()
IF(_checked EQUAL 0)
	MESSAGE(FATAL_ERROR "No compile command of a source below libs/geneva/ found: the search is broken")
ENDIF()
IF(_missing)
	LIST(REMOVE_DUPLICATES _missing)
	LIST(JOIN _missing ", " _missing)
	MESSAGE(FATAL_ERROR "Compiled without hap's definition HAP_DEFAULT_SOURCE_LOCAL: ${_missing}")
ENDIF()
# The pkg-config file hands it to a program built without CMake
FILE(READ "${WORK_DIR}/tree/pkgconfig/gemfony-hap.pc" _pc)
IF(NOT _pc MATCHES "\nCflags: [^\n]*-DHAP_DEFAULT_SOURCE_LOCAL=1")
	MESSAGE(FATAL_ERROR "gemfony-hap.pc lacks hap's definition HAP_DEFAULT_SOURCE_LOCAL:\n${_pc}")
ENDIF()
MESSAGE(STATUS "All ${_checked} translation units below libs/geneva/ carry hap's definition")
