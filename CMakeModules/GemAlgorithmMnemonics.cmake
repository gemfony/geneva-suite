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
# gem_algorithm_mnemonics(<program> <variable>): the mnemonics of the optimization algorithms a Geneva
# program offers, read from its --help ("<n> algorithms have been registered:", then one
# "<mnemonic>:  <name>" per algorithm, up to the next option), in <variable>. For scripts run with
# cmake -P at test time, so that a newly registered algorithm is found without an edit. Ends the
# script with a message if the program fails or lists no algorithm.

function(gem_algorithm_mnemonics _program _variable)
	execute_process(COMMAND ${_program} --help OUTPUT_VARIABLE _help RESULT_VARIABLE _rc)
	if(NOT _rc EQUAL 0)
		message(FATAL_ERROR "gem_algorithm_mnemonics: ${_program} --help ended with ${_rc}")
	endif()

	string(FIND "${_help}" "algorithms have been registered:" _start)
	if(_start EQUAL -1)
		message(FATAL_ERROR "gem_algorithm_mnemonics: the help of ${_program} lists no algorithms")
	endif()
	string(SUBSTRING "${_help}" ${_start} -1 _list)
	string(REGEX REPLACE "\n  -.*" "" _list "${_list}")
	string(REGEX MATCHALL "[\n ]([a-z0-9]+):  " _entries "${_list}")
	set(_mnemonics "")
	foreach(_entry ${_entries})
		string(REGEX REPLACE "[\n ]([a-z0-9]+):  " "\\1" _mnemonic "${_entry}")
		list(APPEND _mnemonics ${_mnemonic})
	endforeach()
	if(NOT _mnemonics)
		message(FATAL_ERROR "gem_algorithm_mnemonics: no mnemonic found in the help of ${_program}")
	endif()
	set(${_variable} ${_mnemonics} PARENT_SCOPE)
endfunction()
