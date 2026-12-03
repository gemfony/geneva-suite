# Copyright (c) Gemfony scientific UG (haftungsbeschraenkt)
#
# Runs a stochastic test program up to ATTEMPTS times and succeeds as soon as one run exits with 0 --
# and, with BEST_BELOW, reports a best result no larger than BEST_BELOW. Invoked with `cmake -P`:
#
#   cmake -DPROGRAM=<path> -DATTEMPTS=<n> [-DARGS=<a;b;...>] [-DBEST_BELOW=<value>] [-DIMPROVES=ON]
#         [-DEXPECT=<text;text;...>] -P GemRunBestOf.cmake
#
# Geneva's random numbers are seeded from system entropy, so a program that checks a stochastic search
# against a known optimum fails now and then although nothing is wrong. Repeating the run keeps the
# tolerance tight: a broken search misses in every attempt, a working one rarely misses twice in a row.
# Each attempt's output is passed through, so a failure stays readable.
#
# BEST_BELOW checks the result of a Geneva run that minimizes: every run reports each iteration as
# "<iteration>: (<best of the iteration>, ...) // best past: (<best so far>, ...)", and the best so far
# of the last such line is the run's result. An attempt without such a line fails. The value is chosen
# at the registration, from the known optimum or from what a working run reaches (the registration
# says which). IMPROVES checks a run too short to come near an optimum: the best so far of its last
# reported iteration must be smaller than that of its first. EXPECT lists texts the output of a
# passing attempt must contain (that a run used the device it was meant for, say).

if(NOT DEFINED PROGRAM OR NOT DEFINED ATTEMPTS)
	message(FATAL_ERROR "GemRunBestOf.cmake: PROGRAM and ATTEMPTS must be set")
endif()

foreach(_attempt RANGE 1 ${ATTEMPTS})
	execute_process(COMMAND ${PROGRAM} ${ARGS} RESULT_VARIABLE _rc
		OUTPUT_VARIABLE _out ERROR_VARIABLE _out ECHO_OUTPUT_VARIABLE ECHO_ERROR_VARIABLE)
	set(_why "exit ${_rc}")
	foreach(_text IN LISTS EXPECT)
		string(FIND "${_out}" "${_text}" _at)
		if(_rc EQUAL 0 AND _at EQUAL -1)
			set(_rc 1)
			set(_why "the output does not contain '${_text}'")
		endif()
	endforeach()
	if(_rc EQUAL 0 AND (DEFINED BEST_BELOW OR IMPROVES))
		string(REGEX MATCHALL "(^|\n)[0-9]+: \\([^\n]*// best past: \\([^,)]+" _lines "${_out}")
		list(LENGTH _lines _n_lines)
		if(_n_lines EQUAL 0)
			set(_rc 1)
			set(_why "no iteration was reported")
		else()
			list(GET _lines 0 _first)
			list(GET _lines -1 _last)
			string(REGEX REPLACE ".*// best past: \\(([^,)]+)$" "\\1" _start "${_first}")
			string(REGEX REPLACE ".*// best past: \\(([^,)]+)$" "\\1" _best "${_last}")
			string(STRIP "${_start}" _start)
			string(STRIP "${_best}" _best)
			if(DEFINED BEST_BELOW AND NOT _best LESS_EQUAL BEST_BELOW)
				set(_rc 1)
				set(_why "the best result ${_best} is above ${BEST_BELOW}")
			elseif(IMPROVES AND NOT _best LESS _start)
				set(_rc 1)
				set(_why "the best result ${_best} is not below ${_start} of the first iteration")
			else()
				message(STATUS "GemRunBestOf: the best result ${_best} (first iteration: ${_start})")
			endif()
		endif()
	endif()
	if(_rc EQUAL 0)
		if(_attempt GREATER 1)
			message(STATUS "GemRunBestOf: succeeded in attempt ${_attempt} of ${ATTEMPTS}")
		endif()
		return()
	endif()
	message(STATUS "GemRunBestOf: attempt ${_attempt} of ${ATTEMPTS} failed (${_why})")
endforeach()

message(FATAL_ERROR "GemRunBestOf: all ${ATTEMPTS} attempts of ${PROGRAM} failed")
