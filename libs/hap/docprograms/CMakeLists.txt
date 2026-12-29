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

# Documentation programs (suite Invariant 27; D2 in the manual repository's
# DOCUMENTATION-INVARIANTS.md): small, self-contained programs written to back the manual --
# here, to PRODUCE ITS FIGURES. Each links only this library's own dependency closure and is
# registered as an S-size test, so a documentation program that stops compiling, or stops doing
# what the manual says, turns a gate red rather than rotting quietly. These are deliberately NOT
# in examples/: an example teaches a user, a docu-program backs a listing or a figure.

SET ( _HAP_DOCPROGRAMS
	plot_rng_distributions  # histograms of the distributions drawn through a proxy (8 figures)
)

FOREACH ( _dp ${_HAP_DOCPROGRAMS} )
	GEM_ADD_PROGRAM ( hap_${_dp} LIBRARY hap SOURCES ${_dp}.cpp INSTALL docprograms/hap )
	GEM_REGISTER_TEST ( hap_${_dp} LIBRARY hap KIND docprogram SIZE S )
ENDFOREACH ()

# The figures of an earlier run are removed before the programs run, and every figure the manual
# renders must then have been written by this run (the manual's renderer skips a missing one and
# keeps its old picture). The figure-titles check of geneva's docprograms does not apply: it reads
# the macros the plotting library writes -- pads, a canvas label, legend entries -- and these
# macros are written by hand and have none of them.
SET ( _HAP_DOCPROGRAM_FIGURES )
FOREACH ( _figure gauss dgauss even evenwb discrete discretewb bitsimple bitprob )
	LIST ( APPEND _HAP_DOCPROGRAM_FIGURES ${CMAKE_CURRENT_BINARY_DIR}/rng-${_figure}.C )
ENDFOREACH ()
GEM_REGISTER_TEST ( hap_docprogram_figures_removed LIBRARY hap KIND docprogram SIZE S
	COMMAND ${CMAKE_COMMAND} -E rm -f ${_HAP_DOCPROGRAM_FIGURES}
	PROPERTIES FIXTURES_SETUP hap_docprogram_fresh )
FOREACH ( _dp ${_HAP_DOCPROGRAMS} )
	SET_PROPERTY ( TEST hap_${_dp} APPEND PROPERTY FIXTURES_REQUIRED hap_docprogram_fresh )
	SET_PROPERTY ( TEST hap_${_dp} APPEND PROPERTY FIXTURES_SETUP hap_docprogram_figures )
ENDFOREACH ()
# sha256sum fails on a file that is not there.
GEM_REGISTER_TEST ( hap_docprogram_figures_written LIBRARY hap KIND docprogram SIZE S
	COMMAND ${CMAKE_COMMAND} -E sha256sum ${_HAP_DOCPROGRAM_FIGURES}
	PROPERTIES FIXTURES_REQUIRED hap_docprogram_figures )

GEM_AGGREGATE_TARGET( "docprograms-hap" )
