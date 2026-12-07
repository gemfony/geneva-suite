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


# Driver for the test GRandomUsage_macro_filled: the ROOT macro that GRandomUsage wrote holds, for
# every histogram named, exactly as many Fill() calls as the program drew numbers for it. A macro
# that went to another file, or was replaced after it was written, has none.
#
# Input (passed via -D):
#   MACRO        the macro file the program wrote
#   N_ENTRIES    the number of draws per histogram (the program's --n_entries)
#   HISTOGRAMS   the histograms to count, separated by ","

IF(NOT MACRO OR NOT N_ENTRIES OR NOT HISTOGRAMS)
	MESSAGE(FATAL_ERROR "CheckMacroFills.cmake needs -DMACRO, -DN_ENTRIES and -DHISTOGRAMS")
ENDIF()
IF(NOT EXISTS "${MACRO}")
	MESSAGE(FATAL_ERROR "The macro ${MACRO} was not written")
ENDIF()

STRING(REPLACE "," ";" _histograms "${HISTOGRAMS}")
SET(_wrong "")
FOREACH(_h IN LISTS _histograms)
	FILE(STRINGS "${MACRO}" _fills REGEX "^  ${_h}->Fill\\(")
	LIST(LENGTH _fills _n)
	IF(NOT _n EQUAL N_ENTRIES)
		STRING(APPEND _wrong "  ${_h}: ${_n} Fill() calls, expected ${N_ENTRIES}\n")
	ENDIF()
ENDFOREACH()
IF(NOT _wrong STREQUAL "")
	MESSAGE(FATAL_ERROR "The macro ${MACRO} does not hold the drawn numbers:\n${_wrong}")
ENDIF()
MESSAGE(STATUS "The macro ${MACRO} holds ${N_ENTRIES} Fill() calls for each histogram")
