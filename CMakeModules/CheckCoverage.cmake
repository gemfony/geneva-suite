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
#
# The check that the line coverage of a library does not fall: compares a measurement of the target
# "coverage" (<build>/coverage/summary.txt, RunCoverage.cmake) with the recorded one
# (docs/coverage-baseline.txt) and fails when a library's line coverage lies more than MARGIN
# percentage points below its recorded value, when a recorded library was not measured, or when a
# measured library has no recorded value. Prints one line per library either way.
#
# The margin: two measurements of the same tree differ a little, because tests take paths that
# depend on timing and on random numbers (0.1 percentage points between two measurements of
# 2026-12-07 for libraries whose code had not changed). Half a percentage point is five times that
# and still sees a loss of a few lines in the smallest library (hap: 4 of 846 lines).
#
# A library whose coverage rose by more than the margin is named, so that the recorded file can be
# raised with it: the recorded file is a copy of a summary.txt below its comment lines.
#
# Input (passed via -D):
#   SUMMARY   the new measurement (summary.txt)
#   BASELINE  the recorded measurement
#   MARGIN    the allowed fall in hundredths of a percentage point (default 50)
#
################################################################################

IF(NOT DEFINED MARGIN)
	SET(MARGIN 50)
ENDIF()

# Reads the table of a summary.txt from FILE into <prefix>_libraries and <prefix>_<library> (the line
# coverage in hundredths of a percent). The lines of a library: name, then regions, missed, cover,
# functions, missed, executed, lines, missed lines, line cover, branches, missed, branch cover.
FUNCTION(_read_summary FILE PREFIX)
	IF(NOT EXISTS "${FILE}")
		MESSAGE(FATAL_ERROR "There is no file ${FILE}")
	ENDIF()
	FILE(STRINGS "${FILE}" _lines)
	SET(_libraries "")
	FOREACH(_line IN LISTS _lines)
		IF(_line MATCHES "^#" OR _line MATCHES "^Library" OR _line STREQUAL "")
			CONTINUE()
		ENDIF()
		STRING(REGEX REPLACE "[ \t]+" ";" _fields "${_line}")
		LIST(LENGTH _fields _n)
		IF(NOT _n EQUAL 13)
			MESSAGE(FATAL_ERROR "${FILE}: a line of 13 columns expected: ${_line}")
		ENDIF()
		LIST(GET _fields 0 _library)
		LIST(GET _fields 9 _cover)
		IF(NOT _cover MATCHES "^([0-9]+)\\.([0-9][0-9])%$")
			MESSAGE(FATAL_ERROR "${FILE}: the line coverage of ${_library} is not a percentage: ${_cover}")
		ENDIF()
		MATH(EXPR _hundredths "${CMAKE_MATCH_1} * 100 + 1${CMAKE_MATCH_2} - 100")
		LIST(APPEND _libraries ${_library})
		SET(${PREFIX}_${_library} ${_hundredths} PARENT_SCOPE)
	ENDFOREACH()
	SET(${PREFIX}_libraries ${_libraries} PARENT_SCOPE)
ENDFUNCTION()

# A number of hundredths as a percentage: 9483 -> 94.83
FUNCTION(_percent HUNDREDTHS OUT)
	MATH(EXPR _whole "${HUNDREDTHS} / 100")
	MATH(EXPR _part "${HUNDREDTHS} % 100")
	IF(_part LESS 10)
		SET(_part "0${_part}")
	ENDIF()
	SET(${OUT} "${_whole}.${_part}" PARENT_SCOPE)
ENDFUNCTION()

_read_summary("${BASELINE}" recorded)
_read_summary("${SUMMARY}" measured)

SET(_report "")
SET(_red "")
SET(_risen "")
FOREACH(_library IN LISTS recorded_libraries)
	_percent(${recorded_${_library}} _was)
	IF(NOT DEFINED measured_${_library})
		STRING(APPEND _report "  ${_library}: recorded ${_was} %, not measured -- RED\n")
		LIST(APPEND _red ${_library})
		CONTINUE()
	ENDIF()
	_percent(${measured_${_library}} _now)
	MATH(EXPR _change "${measured_${_library}} - ${recorded_${_library}}")
	IF(_change LESS -${MARGIN})
		SET(_verdict "fell -- RED")
		LIST(APPEND _red ${_library})
	ELSEIF(_change GREATER ${MARGIN})
		SET(_verdict "rose")
		LIST(APPEND _risen ${_library})
	ELSE()
		SET(_verdict "ok")
	ENDIF()
	STRING(APPEND _report "  ${_library}: recorded ${_was} %, measured ${_now} % -- ${_verdict}\n")
ENDFOREACH()
FOREACH(_library IN LISTS measured_libraries)
	IF(NOT DEFINED recorded_${_library})
		STRING(APPEND _report "  ${_library}: measured, but not recorded -- RED\n")
		LIST(APPEND _red ${_library})
	ENDIF()
ENDFOREACH()

_percent(${MARGIN} _margin)
MESSAGE("Line coverage per library against ${BASELINE} (allowed fall ${_margin} points):\n${_report}")
IF(_risen)
	MESSAGE("Risen beyond the margin: ${_risen}. Copy ${SUMMARY} below the comment lines of "
		"${BASELINE} to record the new values.")
ENDIF()
IF(_red)
	MESSAGE(FATAL_ERROR "The line coverage fell, or a library is missing in one of the files: ${_red}")
ENDIF()
