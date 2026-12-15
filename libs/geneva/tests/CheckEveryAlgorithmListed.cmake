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
# Fails if a Geneva program offers an algorithm (its --help, gem_algorithm_mnemonics()) that a list of
# tests leaves out, so that a newly registered algorithm cannot go untested by tests registered from a
# list in CMake. Driven via cmake -P with
#   -DPROGRAM=<path>          the program
#   -DLISTED=<mnemonics>      the mnemonics the list of tests holds
#   -DTESTS=<text>            what the list is, for the message
# Every line of the verdict starts with OK: or FAIL:.

foreach(_var PROGRAM LISTED TESTS)
	if(NOT DEFINED ${_var})
		message(FATAL_ERROR "FAIL: CheckEveryAlgorithmListed.cmake needs -D${_var}=...")
	endif()
endforeach()

include(${CMAKE_CURRENT_LIST_DIR}/../../../CMakeModules/GemAlgorithmMnemonics.cmake)
gem_algorithm_mnemonics(${PROGRAM} _offered)

set(_missing "")
foreach(_mnemonic IN LISTS _offered)
	if(NOT _mnemonic IN_LIST LISTED)
		list(APPEND _missing ${_mnemonic})
	endif()
endforeach()
if(_missing)
	message(FATAL_ERROR "FAIL: ${PROGRAM} offers the algorithm(s) ${_missing}, which the ${TESTS} "
		"leave out: add them to the list")
endif()
message(STATUS "OK: the ${TESTS} cover every algorithm of the program (${_offered})")
