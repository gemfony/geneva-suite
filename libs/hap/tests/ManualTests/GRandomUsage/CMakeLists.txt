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

GEM_ADD_PROGRAM(GRandomUsage LIBRARY hap INSTALL tests/hap/ManualTests/GRandomUsage)

# The program writes its ROOT macro into the build tree, never into the source tree (Invariant 17).
# The macro of an earlier run is removed first; afterwards every histogram must hold exactly as
# many Fill() calls as numbers were drawn for it, so a macro written to another file, or replaced
# after it was written, turns the check red. The shapes of the histograms are for a look by eye and
# are not checked here: the ranges and bounds of the distributions are checked by the documentation
# program plot_rng_distributions, their parameters by HapQualityTests.
SET ( _macro ${CMAKE_CURRENT_BINARY_DIR}/grandomusage-check.C )
SET ( _n_entries 1000 )
GEM_REGISTER_TEST(GRandomUsage_macro_removed LIBRARY hap SIZE S
	PROPERTIES FIXTURES_SETUP GRandomUsage_fresh
	COMMAND ${CMAKE_COMMAND} -E rm -f ${_macro})

GEM_REGISTER_TEST(GRandomUsage LIBRARY hap SIZE S
	PROPERTIES FIXTURES_REQUIRED GRandomUsage_fresh FIXTURES_SETUP GRandomUsage_macro
	COMMAND GRandomUsage --n_entries ${_n_entries} --result_file ${_macro})

GEM_REGISTER_TEST(GRandomUsage_macro_filled LIBRARY hap SIZE S
	PROPERTIES FIXTURES_REQUIRED GRandomUsage_macro
	COMMAND ${CMAKE_COMMAND} -DMACRO=${_macro} -DN_ENTRIES=${_n_entries}
		"-DHISTOGRAMS=gauss,dgauss,expGauss01,expGauss02,expGauss04,expGauss08,expGauss16,even,evenwb,discrete,discretewb,bitprob,bitsimple"
		-P ${CMAKE_CURRENT_SOURCE_DIR}/CheckMacroFills.cmake)
