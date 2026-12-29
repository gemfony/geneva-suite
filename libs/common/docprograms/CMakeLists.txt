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

# Documentation programs (suite Invariant 27; D2 in the manual repository's
# DOCUMENTATION-INVARIANTS.md): small, self-contained programs written to be QUOTED BY THE MANUAL.
# Each links only this library's own dependency closure and is registered as an S-size test, so a
# documentation program that stops compiling, or stops doing what the manual says, turns a gate red
# rather than rotting quietly. These are deliberately NOT in examples/: an example teaches a user,
# a docu-program backs a listing.

SET ( _COMMON_DOCPROGRAMS
	record_share_prices  # a typed stream with a time column, a few rows, the close
)

FOREACH ( _dp ${_COMMON_DOCPROGRAMS} )
	GEM_ADD_PROGRAM(common_${_dp} LIBRARY common SOURCES ${_dp}.cpp INSTALL docprograms/common)
	# The program writes records/ into the working directory, so it runs in the build tree and
	# never in the source tree (Invariant 17).
	GEM_REGISTER_TEST(common_${_dp} LIBRARY common KIND docprogram SIZE S)
ENDFOREACH ()

# The file of an earlier run is removed first, so a run neither backs it up nor leaves backups
# behind in the build tree.
GEM_REGISTER_TEST(common_docprogram_records_removed LIBRARY common KIND docprogram SIZE S
	PROPERTIES FIXTURES_SETUP common_docprogram_fresh
	COMMAND ${CMAKE_COMMAND} -E rm -f ${CMAKE_CURRENT_BINARY_DIR}/records/quotes.csv)
SET_PROPERTY ( TEST common_record_share_prices APPEND PROPERTY FIXTURES_REQUIRED
	common_docprogram_fresh )

GEM_AGGREGATE_TARGET( "docprograms-common" )
