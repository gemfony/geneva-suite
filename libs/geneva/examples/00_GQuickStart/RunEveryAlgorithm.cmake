# Copyright (c) Gemfony scientific UG (haftungsbeschraenkt)
#
# Runs the quick start once per optimization algorithm the program offers, as a reader of the
# Quick Start chapter tries it: PROGRAM -a <mnemonic>. The list of algorithms is taken from the
# program's --help at test time, so a newly registered algorithm is included without an edit.
# Each run counts as passed if one of ATTEMPTS runs ends with 0 (GemRunBestOf.cmake: the search is
# stochastic, Invariant 18). Then one chain, -a CHAIN, runs the same way.
#
# PROGRAM   the quick-start program
# ATTEMPTS  the runs allowed per algorithm
# EXCLUDE   mnemonics left out (the caller says why, at the registration)
# CHAIN     one chain of mnemonics, e.g. ea,nm
# BEST_OF   the path of GemRunBestOf.cmake

foreach(_var PROGRAM ATTEMPTS CHAIN BEST_OF)
	if(NOT DEFINED ${_var})
		message(FATAL_ERROR "RunEveryAlgorithm.cmake: ${_var} must be set")
	endif()
endforeach()

execute_process(COMMAND ${PROGRAM} --help OUTPUT_VARIABLE _help RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
	message(FATAL_ERROR "RunEveryAlgorithm.cmake: ${PROGRAM} --help ended with ${_rc}")
endif()

# The help of -a lists "<mnemonic>:  <name>" after "algorithms have been registered:", up to the
# next option
string(FIND "${_help}" "algorithms have been registered:" _start)
if(_start EQUAL -1)
	message(FATAL_ERROR "RunEveryAlgorithm.cmake: the help of ${PROGRAM} lists no algorithms")
endif()
string(SUBSTRING "${_help}" ${_start} -1 _list)
string(REGEX REPLACE "\n  -.*" "" _list "${_list}")
string(REGEX MATCHALL "[\n ]([a-z0-9]+):  " _entries "${_list}")
set(_mnemonics "")
foreach(_entry ${_entries})
	string(REGEX REPLACE "[\n ]([a-z0-9]+):  " "\\1" _mnemonic "${_entry}")
	list(APPEND _mnemonics ${_mnemonic})
endforeach()
list(LENGTH _mnemonics _n)
if(_n EQUAL 0)
	message(FATAL_ERROR "RunEveryAlgorithm.cmake: no mnemonic found in the help of ${PROGRAM}")
endif()
message(STATUS "RunEveryAlgorithm: ${_n} algorithms: ${_mnemonics}")

set(_failed "")
foreach(_run ${_mnemonics} ${CHAIN})
	if(_run IN_LIST EXCLUDE)
		message(STATUS "RunEveryAlgorithm: ${_run} left out")
		continue()
	endif()
	execute_process(
		COMMAND ${CMAKE_COMMAND} -DPROGRAM=${PROGRAM} -DATTEMPTS=${ATTEMPTS} "-DARGS=-a;${_run}"
			-P ${BEST_OF}
		RESULT_VARIABLE _rc)
	if(_rc EQUAL 0)
		message(STATUS "RunEveryAlgorithm: -a ${_run} passed")
	else()
		list(APPEND _failed ${_run})
	endif()
endforeach()

if(_failed)
	message(FATAL_ERROR "RunEveryAlgorithm: failed with -a ${_failed}")
endif()
