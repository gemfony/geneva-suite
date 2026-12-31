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
# DOCUMENTATION-INVARIANTS.md): small, self-contained programs written to be QUOTED BY
# THE MANUAL -- and, here, to PRODUCE ITS FIGURES -- where the real library code is too
# heavyweight to excerpt. Each is registered as an S-size test, so a documentation
# program that stops compiling, or stops doing what the manual says, turns a gate red
# rather than rotting quietly. The manual's snippet markers point in here (see
# source/snippets.map in the manual repository), and its `make figures` target runs the
# binaries built here. These are deliberately NOT in examples/: an example teaches a
# user, a docu-program backs a listing.

SET ( _GENEVA_DOCPROGRAMS
	noisy_parabola_scan  # the scanned landscape + the search drawn on top of it (2 figures)
	algorithm_search_paths  # each algorithm on a function that suits it, its search drawn (10 figures)
	local_search_steps  # the steps of cgd and nm: paths, a line search, the worked examples (3 figures)
	parameter_errors_2d  # a fit's errors around its best point: HESSE ellipse, contour, MINOS (1 figure)
	benchmark_function_plots  # the benchmark functions of the manual's appendix (16 figures)
	effort_quality_front  # meta-optimization with two criteria; "full" for the figure's run (1 figure)
)

# The adaption file shipped for GFunctionIndividual, which two of the programs read beside them
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual ${INSTALL_PREFIX_DATA}/docprograms/geneva )
FOREACH ( _dp ${_GENEVA_DOCPROGRAMS} )
	GEM_ADD_PROGRAM(geneva_${_dp} LIBRARY geneva SOURCES ${_dp}.cpp
		INDIVIDUALS GFunctionIndividual INSTALL docprograms/geneva)
	# The program writes its plot files to the working directory, so it runs in the build
	# tree and never in the source tree (Invariant 17). How far a search gets is chance: a program that
	# says so with the exit code 75 is run again.
	GEM_REGISTER_TEST(geneva_${_dp} LIBRARY geneva KIND docprogram SIZE S ATTEMPTS 3
		PROPERTIES FIXTURES_SETUP geneva_docprogram_figures)
ENDFOREACH ()

# Every figure the programs write shows each text once, and a figure of one pad has one title
# (CheckFigureTitles.cmake): read after the programs have written them.
SET ( _GENEVA_DOCPROGRAM_FIGURES noisy-parabola-scan noisy-parabola-progress parameter-errors-2d
	cgd-valley line-search nm-valley effort-quality-front )
FOREACH ( _algorithm ea sepcma cmaes gsa swarm spso2011 acor cgd nm ps )
	LIST ( APPEND _GENEVA_DOCPROGRAM_FIGURES search-${_algorithm} )
ENDFOREACH ()
FOREACH ( _function parabola noisy-parabola salomon parabola-2d rosenbrock ackley rastrigin schwefel
		negative-parabola ackley-canonical griewank levy styblinski-tang ellipsoid michalewicz
		zakharov )
	LIST ( APPEND _GENEVA_DOCPROGRAM_FIGURES benchmark-${_function} )
ENDFOREACH ()
LIST ( TRANSFORM _GENEVA_DOCPROGRAM_FIGURES PREPEND ${CMAKE_CURRENT_BINARY_DIR}/ )
LIST ( TRANSFORM _GENEVA_DOCPROGRAM_FIGURES APPEND .C )
# The figures of an earlier run are removed before the programs run, so that the check reads only
# what this run wrote.
GEM_REGISTER_TEST(geneva_docprogram_figures_removed LIBRARY geneva KIND docprogram SIZE S
	PROPERTIES FIXTURES_SETUP geneva_docprogram_fresh
	COMMAND ${CMAKE_COMMAND} -E rm -f ${_GENEVA_DOCPROGRAM_FIGURES})
FOREACH ( _dp ${_GENEVA_DOCPROGRAMS} )
	SET_PROPERTY ( TEST geneva_${_dp} APPEND PROPERTY FIXTURES_REQUIRED geneva_docprogram_fresh )
ENDFOREACH ()
GEM_REGISTER_TEST(geneva_docprogram_titles LIBRARY geneva KIND docprogram SIZE S
	PROPERTIES FIXTURES_REQUIRED geneva_docprogram_figures
	COMMAND ${CMAKE_COMMAND} "-DFIGURES=${_GENEVA_DOCPROGRAM_FIGURES}"
		-P ${PROJECT_SOURCE_DIR}/CMakeModules/CheckFigureTitles.cmake)

# The network of the manual's section on containers: it writes no figure, so it stands outside the
# loop above. Its adaption file lies beside it.
GEM_ADD_PROGRAM(geneva_three_layer_network LIBRARY geneva SOURCES three_layer_network.cpp INSTALL docprograms/geneva)
CONFIGURE_FILE ( three_layer_network_adaption.json
	${CMAKE_CURRENT_BINARY_DIR}/three_layer_network_adaption.json COPYONLY )
GEM_REGISTER_TEST(geneva_three_layer_network LIBRARY geneva KIND docprogram SIZE S)
INSTALL ( FILES three_layer_network_adaption.json DESTINATION ${INSTALL_PREFIX_DATA}/docprograms/geneva )

# An evaluation backend of one's own, for the manual's chapter on the batch consumer: it writes the
# batch consumer's configuration file, so it runs in a directory of its own. Its adaption file lies
# beside it.
GEM_ADD_PROGRAM(geneva_own_backend LIBRARY geneva SOURCES own_backend.cpp INSTALL docprograms/geneva)
FILE ( MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/own_backend )
CONFIGURE_FILE ( own_backend_adaption.json
	${CMAKE_CURRENT_BINARY_DIR}/own_backend/own_backend_adaption.json COPYONLY )
GEM_REGISTER_TEST(geneva_own_backend LIBRARY geneva KIND docprogram SIZE S
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/own_backend)
INSTALL ( FILES own_backend_adaption.json DESTINATION ${INSTALL_PREFIX_DATA}/docprograms/geneva )

# Halt criteria of a program's own, for the manual's section on them: no figure, no file.
GEM_ADD_PROGRAM(geneva_own_halt_criteria LIBRARY geneva SOURCES own_halt_criteria.cpp INSTALL docprograms/geneva)
GEM_REGISTER_TEST(geneva_own_halt_criteria LIBRARY geneva KIND docprogram SIZE S ATTEMPTS 3)

# An algorithm's own halt criterion in a combination, and the limits of the whole run: no figure, no file.
GEM_ADD_PROGRAM(geneva_combined_halt_criteria LIBRARY geneva SOURCES combined_halt_criteria.cpp INSTALL docprograms/geneva)
GEM_REGISTER_TEST(geneva_combined_halt_criteria LIBRARY geneva KIND docprogram SIZE S)

# The code blocks of docs/writing-optimization-problems.md, built and run
ADD_SUBDIRECTORY ( guide )

GEM_AGGREGATE_TARGET( "docprograms-geneva" )
