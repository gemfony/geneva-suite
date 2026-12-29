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
# Driver of the test ModuleAbiOptions: GenevaConfig.cmake, which GENEVA_DECLARE_MODULE of an installed
# Geneva reads, names the compile options a module must share with the library -- the optimisation level,
# NDEBUG, the sanitizer and libstdc++'s own switches -- and no warning flag or other flag of the build. The
# sources are configured once per case, as a library-only build; nothing is built.
# Inputs (via -D): SOURCE_DIR, WORK_DIR (removed and created anew), CXX_COMPILER, BOOST_DIR.
################################################################################

FOREACH(_var SOURCE_DIR WORK_DIR CXX_COMPILER BOOST_DIR)
	IF(NOT DEFINED ${_var})
		MESSAGE(FATAL_ERROR "CheckModuleAbiOptions.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()
FILE(REMOVE_RECURSE "${WORK_DIR}")
FILE(MAKE_DIRECTORY "${WORK_DIR}")

# _case(<name> <expected options, separated by blanks> <argument of the configure>...)
FUNCTION(_case _name _expected)
	EXECUTE_PROCESS(
		COMMAND ${CMAKE_COMMAND} -S "${SOURCE_DIR}" -B "${WORK_DIR}/${_name}"
			-DCMAKE_CXX_COMPILER=${CXX_COMPILER} -DBoost_DIR=${BOOST_DIR} -DGEM_SKIP_CUDA=ON
			-DGEM_BUILD_WITH_MPI_CONSUMER=OFF -DGEM_BUILD_TESTS=OFF -DGEM_BUILD_EXAMPLES=OFF
			-DGEM_BUILD_BENCHMARKS=OFF ${ARGN}
		OUTPUT_FILE "${WORK_DIR}/${_name}.log" ERROR_FILE "${WORK_DIR}/${_name}.log" RESULT_VARIABLE _rc)
	IF(NOT _rc EQUAL 0)
		MESSAGE(FATAL_ERROR "The configure ${_name} failed (${_rc}): ${WORK_DIR}/${_name}.log")
	ENDIF()
	FILE(READ "${WORK_DIR}/${_name}/GenevaConfig.cmake" _config)
	IF(NOT _config MATCHES "\nset\\(_GENEVA_INDIVIDUAL_ABI_OPTIONS ([^)]*)\\)")
		MESSAGE(FATAL_ERROR "${_name}: GenevaConfig.cmake sets no _GENEVA_INDIVIDUAL_ABI_OPTIONS")
	ENDIF()
	STRING(REPLACE ";" " " _found "${CMAKE_MATCH_1}")
	IF(NOT _found STREQUAL _expected)
		MESSAGE(FATAL_ERROR "${_name}: a module of an installed Geneva is compiled with '${_found}', "
			"not with '${_expected}'")
	ENDIF()
	MESSAGE(STATUS "${_name}: ${_found}")
ENDFUNCTION()

_case(debug "-O0 -UNDEBUG" -DCMAKE_BUILD_TYPE=Debug "-DCMAKE_CXX_FLAGS=-Wextra -march=native")
_case(release "-O3 -DNDEBUG" -DCMAKE_BUILD_TYPE=Release)
_case(debug-optimised "-D_GLIBCXX_DEBUG -Og -UNDEBUG" -DCMAKE_BUILD_TYPE=Debug
	"-DCMAKE_CXX_FLAGS=-O1 -D_GLIBCXX_DEBUG -Og")
_case(thread "-fsanitize=thread -O2 -DNDEBUG" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DGEM_SANITIZER=thread)
_case(undefined "-fsanitize=undefined -DGEM_ABI_UBSAN_ACTIVE=1 -O0 -UNDEBUG" -DCMAKE_BUILD_TYPE=Debug
	-DGEM_SANITIZER=undefined)
