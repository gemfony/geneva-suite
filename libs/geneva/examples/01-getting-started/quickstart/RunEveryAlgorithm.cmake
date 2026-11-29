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

include(${CMAKE_CURRENT_LIST_DIR}/../../../../../CMakeModules/GemAlgorithmMnemonics.cmake)
gem_algorithm_mnemonics(${PROGRAM} _mnemonics)
list(LENGTH _mnemonics _n)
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
