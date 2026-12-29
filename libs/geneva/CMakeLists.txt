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
# Orchestrator for the self-contained Geneva library subtree (the largest
# of the libraries; it holds the reusable problem definitions as well).
#
# Layout:
#   geneva/include/geneva/             public headers (install layout 1:1)
#     *.hpp                              top-level orchestration / cross-layer
#                                        (GOptimizer.hpp, GOptimizationDescription.hpp,
#                                        GPersonalityTraits.hpp, ...)
#     genome/*.hpp                       genome / entity infrastructure (GGenome,
#                                        GGenome, factories, constraints
#                                        (GConstraint, GConstraintCombiner),
#                                        priority queue, parameter-property parser)
#     oa/*.hpp                           optimization algorithms (EA, GSA, Swarm, GD,
#                                        CGD, NelderMead, PS) + OA monitors
#                                        (GPluggableOptimizationMonitors) and the
#                                        nested-EA refiner (GPostProcessorT)
#     individuals/*.hpp                  reusable problem definitions
#     interface/*.hpp                    abstract interfaces
#   geneva/src/*.cpp                   implementation (flat, mirrors the
#                                        top-level header set); 73 sources
#   geneva/tests/                      UnitTests + ManualTests
#   geneva/examples/<topic>/<example>/ the examples, by topic
#   geneva/docprograms/                compiled listings and figure producers for
#                                        the manual, each registered as an S-size test
#   geneva/project-template/           the self-contained downstream template
#                                        (find_package(Geneva); NOT built in tree)
#   geneva/benchmarks/                 6 benchmark binaries
#
# Tests / examples / benchmarks gated on the top-level options. The
# "geneva-all" aggregate is picked up by gemfony-build-all at top level.
################################################################################

ADD_SUBDIRECTORY ( include/geneva )
ADD_SUBDIRECTORY ( src )

# The programs installed into bin/ (geneva-optimize)
ADD_SUBDIRECTORY ( apps )

# The adaption files of Geneva's individuals: the numbers an adapting algorithm was tuned with for
# each, given with it, e.g. -a "ea(adaption=<prefix>/adaption/GFunctionIndividual.json)"
INSTALL ( DIRECTORY adaption/ DESTINATION ${INSTALL_PREFIX_DATA}/adaption )

# GEM_COPY_ADAPTION_FILE(<individual> [<install-destination>]): places the adaption file shipped for
# <individual> (adaption/<individual>.json) beside the program of the calling directory, where the
# program names it, -a "ea(adaption=<individual>.json)" or GAdaptionRules("<individual>.json"), and
# installs it beside the installed program if a destination is given
FUNCTION ( GEM_COPY_ADAPTION_FILE _individual )
	SET ( _file ${PROJECT_SOURCE_DIR}/libs/geneva/adaption/${_individual}.json )
	CONFIGURE_FILE ( ${_file} ${CMAKE_CURRENT_BINARY_DIR}/${_individual}.json COPYONLY )
	IF ( ARGC GREATER 1 )
		INSTALL ( FILES ${_file} DESTINATION ${ARGV1} )
	ENDIF ()
ENDFUNCTION ()

# GEM_STAGE_KERNELS(<target> <directory>): copies the CUDA kernels in <directory> to kernels/ beside the
# program <target>, which reads and compiles them at run time. The program is linked again when one of
# them changes, as only that runs the copy: an edited kernel is in place after the next build, and so is
# a new or renamed one (CONFIGURE_DEPENDS looks at the directory again on every build). The copy of a
# removed one stays beside the program.
FUNCTION ( GEM_STAGE_KERNELS _target _directory )
	FILE ( GLOB _kernels CONFIGURE_DEPENDS ${_directory}/*.cu )
	SET_PROPERTY ( TARGET ${_target} APPEND PROPERTY LINK_DEPENDS ${_kernels} )
	ADD_CUSTOM_COMMAND ( TARGET ${_target} POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_directory ${_directory} ${CMAKE_CURRENT_BINARY_DIR}/kernels )
ENDFUNCTION ()

# The test individuals serve the unit tests and a benchmark, so they are declared for either.
IF ( GEM_BUILD_TESTS OR GEM_BUILD_BENCHMARKS )
	ADD_SUBDIRECTORY ( tests/individuals )
ENDIF ()

IF ( GEM_BUILD_TESTS )
	ADD_SUBDIRECTORY ( tests )
ENDIF ()

IF ( GEM_BUILD_EXAMPLES )
	ADD_SUBDIRECTORY ( examples )
ENDIF ()

IF ( GEM_BUILD_TESTS )
	ADD_SUBDIRECTORY ( docprograms )
ENDIF ()

IF ( GEM_BUILD_BENCHMARKS )
	ADD_SUBDIRECTORY ( benchmarks )
ENDIF ()

# The batch consumer and its evaluation backends live in the Courtier library
# (courtier/include/courtier/batch + courtier/src/batch). Its CUDA backend is an opt-in add-on
# folded INTO gemfony-courtier when GEM_BUILD_WITH_CUDA_BACKEND is ON; there is no separate GPU
# library. The CUDA backend is exercised by the GPU examples (05-gpu, with the Mona-Lisa problem)
# and the GPU optimisation benchmark, all built only when the CUDA backend is.

# Per-library Doxygen target (doc-geneva).
ADD_SUBDIRECTORY ( doc )

GEM_AGGREGATE_TARGET( "geneva-all" )
