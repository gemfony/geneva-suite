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
# Driver for the test GenomeThisMembersCapped: the number of members a class derived from
# GGenomeT sees on this-> (docs/api-surface/genome-this.txt, one member per line) may only fall.
# It fails when the file has more lines than CEILING; a count below the ceiling passes, with a
# reminder to lower the ceiling to it.
#
# Input (passed via -D):
#   LIST_FILE    the list to count
#   CEILING      the largest number of lines allowed
#
################################################################################

IF(NOT LIST_FILE OR NOT DEFINED CEILING)
	MESSAGE(FATAL_ERROR "CheckListCeiling.cmake needs -DLIST_FILE=<file> -DCEILING=<number>")
ENDIF()

FILE(STRINGS "${LIST_FILE}" _lines)
LIST(LENGTH _lines _n_found)

IF(_n_found GREATER CEILING)
	MESSAGE(FATAL_ERROR "CheckListCeiling: ${LIST_FILE} has ${_n_found} lines, more than the ceiling of "
		"${CEILING}. A public or protected member added to a class that problem classes inherit from is "
		"offered on this-> in every problem: keep it out of that part of the class")
ENDIF()
IF(_n_found LESS CEILING)
	MESSAGE(STATUS "CheckListCeiling: ${_n_found} line(s), below the ceiling of ${CEILING}: lower "
		"the ceiling (CMakeLists.txt, test GenomeThisMembersCapped) to ${_n_found}")
ELSE()
	MESSAGE(STATUS "CheckListCeiling: ${_n_found} line(s), at the ceiling")
ENDIF()
