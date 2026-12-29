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
#
# The libraries of the collection and their layers: the one place that names them. A library may include
# and link what it builds on, also transitively, and nothing else of the collection. Also read by
# scripts (CheckLibraryLayers.cmake, CheckInstalledPackage.cmake).
#
# From the table follow, for each <library>:
#   GEM_CLOSURE_<library>   the library and all it builds on, each before the ones it builds on itself
#   <LIBRARY>_LIBNAME       its target, gemfony-<library>
# and GEM_LIBNAMES, the targets of all libraries in link order.
#
# GEM_ADD_LIBRARY(<library> SOURCES <file>...)
#
#   Declares the shared library gemfony-<library> with its version, its headers (the file set HEADERS:
#   every .hpp below libs/<library>/include, which is its include directory), the C++ standard, the
#   libraries it builds on, its installation and its exported target Geneva::<library>. What only one
#   library needs (Boost, CUDA, ...) its own CMakeLists.txt adds. Where Doxygen was found,
#   doc-<library> builds its reference documentation from Doxyfile.in in libs/<library>/doc of the
#   build tree, with links into the documentation of the libraries it builds on, which is built first.
#
################################################################################

# Every library stands after the ones it builds on
SET(GEM_LIBRARIES weft common dietrich hap courtier geneva)

SET(GEM_BUILDS_ON_weft)
SET(GEM_BUILDS_ON_common weft)
SET(GEM_BUILDS_ON_dietrich common)
SET(GEM_BUILDS_ON_hap common)
SET(GEM_BUILDS_ON_courtier common)
SET(GEM_BUILDS_ON_geneva courtier hap dietrich)

SET(GEM_DESCRIPTION_weft "Serialization of C++ objects to binary and JSON archives")
SET(GEM_DESCRIPTION_common "Logging, recording, concurrency, configuration files and helper functions")
SET(GEM_DESCRIPTION_dietrich "Plots for ROOT, gnuplot, matplotlib and octave, and data exports")
SET(GEM_DESCRIPTION_hap "Random numbers in quantity, from concurrent producers")
SET(GEM_DESCRIPTION_courtier "Distribution of work items to threads, processes, networks and GPUs")
SET(GEM_DESCRIPTION_geneva "Parametric optimization, in parallel and distributed")

SET(GEM_LIBNAMES)
FOREACH(_lib IN LISTS GEM_LIBRARIES)
	SET(GEM_CLOSURE_${_lib} ${_lib})
	FOREACH(_below IN LISTS GEM_BUILDS_ON_${_lib})
		IF(NOT DEFINED GEM_CLOSURE_${_below})
			MESSAGE(FATAL_ERROR "GemLibraries.cmake: ${_lib} builds on ${_below}, which must stand before it")
		ENDIF()
		LIST(APPEND GEM_CLOSURE_${_lib} ${GEM_CLOSURE_${_below}})
	ENDFOREACH()
	# Of a library reached on several ways the last mention stays, behind all that build on it
	LIST(REVERSE GEM_CLOSURE_${_lib})
	LIST(REMOVE_DUPLICATES GEM_CLOSURE_${_lib})
	LIST(REVERSE GEM_CLOSURE_${_lib})
	STRING(TOUPPER ${_lib} _upper)
	SET(${_upper}_LIBNAME "gemfony-${_lib}")
	LIST(PREPEND GEM_LIBNAMES "gemfony-${_lib}")
ENDFOREACH()

FUNCTION(GEM_ADD_LIBRARY _lib)
	CMAKE_PARSE_ARGUMENTS(PARSE_ARGV 1 arg "" "" "SOURCES")
	IF(NOT _lib IN_LIST GEM_LIBRARIES OR NOT DEFINED arg_SOURCES OR DEFINED arg_UNPARSED_ARGUMENTS)
		MESSAGE(FATAL_ERROR "GEM_ADD_LIBRARY(<library> SOURCES <file>...), with a library of the table in "
			"GemLibraries.cmake; called with \"${ARGV}\"")
	ENDIF()
	SET(_target gemfony-${_lib})
	ADD_LIBRARY(${_target} SHARED ${arg_SOURCES})
	SET_TARGET_PROPERTIES(${_target} PROPERTIES VERSION ${GEM_VERSION} EXPORT_NAME ${_lib})
	# The headers need the standard, so it travels with the target into a user's project, which
	# CMAKE_CXX_STANDARD of this build does not reach
	TARGET_COMPILE_FEATURES(${_target} PUBLIC cxx_std_${CMAKE_CXX_STANDARD})
	# The whole header tree, so that what is installed can include whatever it names; a build looks for
	# new headers
	SET(_include_dir ${PROJECT_SOURCE_DIR}/libs/${_lib}/include)
	FILE(GLOB_RECURSE _headers CONFIGURE_DEPENDS ${_include_dir}/*.hpp)
	TARGET_SOURCES(${_target} PUBLIC FILE_SET HEADERS BASE_DIRS ${_include_dir} FILES ${_headers})
	LIST(TRANSFORM GEM_BUILDS_ON_${_lib} PREPEND "gemfony-" OUTPUT_VARIABLE _below)
	TARGET_LINK_LIBRARIES(${_target} PUBLIC ${_below})
	INSTALL(TARGETS ${_target} EXPORT GenevaTargets DESTINATION ${INSTALL_PREFIX_LIBS}
		FILE_SET HEADERS DESTINATION ${INSTALL_PREFIX_INCLUDES})

	IF(DOXYGEN_FOUND)
		SET(GEM_DESCRIPTION "${GEM_DESCRIPTION_${_lib}}")
		SET(GEM_DOC_DIR ${PROJECT_BINARY_DIR}/libs/${_lib}/doc)
		SET(_beneath ${GEM_CLOSURE_${_lib}})
		LIST(REMOVE_ITEM _beneath ${_lib})
		# One text with blanks: Doxygen does not take a CMake list's semicolons
		LIST(TRANSFORM _beneath REPLACE "(.+)"
			"${PROJECT_BINARY_DIR}/libs/\\1/doc/\\1.tag=../../../\\1/doc/html" OUTPUT_VARIABLE GEM_DOC_TAGFILES)
		LIST(JOIN GEM_DOC_TAGFILES " " GEM_DOC_TAGFILES)
		CONFIGURE_FILE(${PROJECT_SOURCE_DIR}/CMakeModules/Doxyfile.in ${GEM_DOC_DIR}/Doxyfile @ONLY)
		LIST(TRANSFORM _beneath PREPEND "doc-")
		ADD_CUSTOM_TARGET(doc-${_lib}
			COMMAND ${DOXYGEN_EXECUTABLE} ${GEM_DOC_DIR}/Doxyfile
			WORKING_DIRECTORY ${GEM_DOC_DIR}
			COMMENT "Generating the Doxygen documentation of ${_lib}"
			VERBATIM)
		IF(_beneath)
			ADD_DEPENDENCIES(doc-${_lib} ${_beneath})
		ENDIF()
	ENDIF()
ENDFUNCTION()
