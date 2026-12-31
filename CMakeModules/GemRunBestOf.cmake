# Copyright (c) Gemfony scientific UG (haftungsbeschraenkt)
#
# Runs a stochastic test program up to ATTEMPTS times and succeeds as soon as one run exits with 0 --
# and, with BEST_BELOW, reports a best result no larger than BEST_BELOW. A program that checks its own
# result exits with 75 if the search did not reach it this time: only that, and a run that exits with
# 0 but misses a check of this script, is tried again. Any other exit code and a crash end the test at
# once. Invoked with `cmake -P`:
#
#   cmake -DPROGRAM=<path> -DATTEMPTS=<n> [-DARGS=<a;b;...>] [-DBEST_BELOW=<value>] [-DIMPROVES=ON]
#         [-DEXPECT=<text;text;...>] [-DFILES=<path;path;...>] [-DHANDS_OVER=ON] -P GemRunBestOf.cmake
#
# Geneva's random numbers are seeded from system entropy, so a program that checks a stochastic search
# against a known optimum fails now and then although nothing is wrong. Repeating the run keeps the
# tolerance tight: a broken search misses in every attempt, a working one rarely misses twice in a row.
# Each attempt's output is passed through, so a failure stays readable.
#
# BEST_BELOW checks the result of a Geneva run that minimizes: every run reports each iteration as
# "<iteration>: <best of the iteration> // best past: <best so far>", or as "<iteration>: <best so far>"
# if no iteration of the algorithm can be worse; each of the two is a number or, in a run that
# transforms the fitness, "(<raw>, <transformed>)", of which the raw one counts. The best so far of the
# last such line is the run's result. Only lines between "Starting an optimization run with algorithm" and
# "End of optimization reached" count: a program may list parameters as "0: 1.5", too. An attempt without
# such a line fails. The value is chosen
# at the registration, from the known optimum or from what a working run reaches (the registration
# says which). IMPROVES checks a run too short to come near an optimum: the best so far of its last
# reported iteration must be smaller than that of its first. EXPECT lists texts the output of a
# passing attempt must contain, in the order given (that a run used the device it was meant for, say,
# or that a second algorithm started after the first ended). FILES lists files, relative to the
# working directory, that a passing attempt must leave with more than one line (a header alone is
# not enough); they are removed before each attempt, so that a file an earlier run left does not
# count. HANDS_OVER checks a chain of algorithms (each begins with "Starting an optimization run with
# algorithm"): the best so far of an algorithm's first reported iteration must not be worse than that
# of the last iteration of the algorithm before it, which an algorithm that started afresh instead of
# from the best individuals it was handed misses.

if(NOT DEFINED PROGRAM OR NOT DEFINED ATTEMPTS)
	message(FATAL_ERROR "GemRunBestOf.cmake: PROGRAM and ATTEMPTS must be set")
endif()

# The exit code by which a program says that its search did not reach the expected result this time
set(_missed_this_time 75)

set(_start_text "Starting an optimization run with algorithm")
set(_end_text "End of optimization reached")

# The raw best so far of the first and of the last iteration that TEXT reports; both empty if it reports none
function(gem_reported_bests TEXT FIRST LAST)
	# What the algorithms report, each from its start line to its end line
	set(_reports "")
	string(FIND "${TEXT}" "${_start_text}" _at)
	while(NOT _at EQUAL -1)
		string(SUBSTRING "${TEXT}" ${_at} -1 TEXT)
		string(FIND "${TEXT}" "${_end_text}" _end)
		string(SUBSTRING "${TEXT}" 0 ${_end} _report)
		string(APPEND _reports "${_report}\n")
		if(_end EQUAL -1)
			break()
		endif()
		string(SUBSTRING "${TEXT}" ${_end} -1 TEXT)
		string(FIND "${TEXT}" "${_start_text}" _at)
	endwhile()
	set(_number "[-+.0-9einf]+")
	set(_value "(${_number}|\\(${_number}, ${_number}\\))")
	# Each line gets line breaks of its own, so that a match takes none from the next line
	string(REPLACE "\n" "\n\n" _text "\n${_reports}")
	string(REGEX MATCHALL "\n[0-9]+: ${_value}( // best past: ${_value})?\n" _lines "${_text}")
	set(_first "")
	set(_last "")
	if(_lines)
		list(GET _lines 0 _first)
		list(GET _lines -1 _last)
		# The number behind the last ": " of the line
		string(REGEX REPLACE ".*: \\(?(${_number}).*" "\\1" _first "${_first}")
		string(REGEX REPLACE ".*: \\(?(${_number}).*" "\\1" _last "${_last}")
	endif()
	set(${FIRST} "${_first}" PARENT_SCOPE)
	set(${LAST} "${_last}" PARENT_SCOPE)
endfunction()

foreach(_attempt RANGE 1 ${ATTEMPTS})
	foreach(_file IN LISTS FILES)
		file(REMOVE "${_file}")
	endforeach()
	execute_process(COMMAND ${PROGRAM} ${ARGS} RESULT_VARIABLE _rc
		OUTPUT_VARIABLE _out ERROR_VARIABLE _out ECHO_OUTPUT_VARIABLE ECHO_ERROR_VARIABLE)
	set(_why "exit ${_rc}")
	if(NOT _rc STREQUAL "0" AND NOT _rc STREQUAL "${_missed_this_time}")
		message(FATAL_ERROR "GemRunBestOf: attempt ${_attempt} of ${ATTEMPTS} of ${PROGRAM} ended with "
			"\"${_rc}\"; only the exit code ${_missed_this_time} is tried again")
	endif()
	# Each text is looked for behind the one before it
	set(_rest "${_out}")
	foreach(_text IN LISTS EXPECT)
		string(FIND "${_rest}" "${_text}" _at)
		if(_rc EQUAL 0 AND _at EQUAL -1)
			set(_rc 1)
			set(_why "the output does not contain '${_text}' (behind the texts before it)")
		elseif(NOT _at EQUAL -1)
			string(LENGTH "${_text}" _length)
			math(EXPR _behind "${_at} + ${_length}")
			string(SUBSTRING "${_rest}" ${_behind} -1 _rest)
		endif()
	endforeach()
	foreach(_file IN LISTS FILES)
		set(_lines "")
		if(EXISTS "${_file}")
			file(STRINGS "${_file}" _lines LIMIT_COUNT 2)
		endif()
		list(LENGTH _lines _n_file_lines)
		if(_rc EQUAL 0 AND _n_file_lines LESS 2)
			set(_rc 1)
			set(_why "the run left no file ${_file} with more than one line")
		endif()
	endforeach()
	if(_rc EQUAL 0 AND HANDS_OVER)
		# The output of each algorithm of the chain, from its start line to the next one
		set(_rest "${_out}")
		set(_previous_last "")
		set(_n_algorithms 0)
		string(FIND "${_rest}" "${_start_text}" _at)
		while(NOT _at EQUAL -1)
			math(EXPR _n_algorithms "${_n_algorithms} + 1")
			string(LENGTH "${_start_text}" _length)
			math(EXPR _behind "${_at} + ${_length}")
			string(SUBSTRING "${_rest}" ${_behind} -1 _rest)
			string(FIND "${_rest}" "${_start_text}" _at)
			if(_at EQUAL -1)
				set(_segment "${_rest}")
			else()
				string(SUBSTRING "${_rest}" 0 ${_at} _segment)
			endif()
			gem_reported_bests("${_start_text}${_segment}" _seg_first _seg_last)
			if(_seg_first STREQUAL "")
				set(_rc 1)
				set(_why "algorithm ${_n_algorithms} of the chain reported no iteration")
				break()
			endif()
			if(NOT _previous_last STREQUAL "" AND _seg_first GREATER _previous_last)
				set(_rc 1)
				set(_why "algorithm ${_n_algorithms} of the chain began at ${_seg_first}, worse than the ${_previous_last} it was handed")
				break()
			endif()
			set(_previous_last "${_seg_last}")
		endwhile()
		if(_rc EQUAL 0 AND _n_algorithms LESS 2)
			set(_rc 1)
			set(_why "the output shows ${_n_algorithms} algorithm(s) of a chain, not two or more")
		endif()
	endif()
	if(_rc EQUAL 0 AND (DEFINED BEST_BELOW OR IMPROVES))
		gem_reported_bests("${_out}" _start _best)
		if(_start STREQUAL "")
			set(_rc 1)
			set(_why "no iteration was reported")
		else()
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
