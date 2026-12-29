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
# Module-packaging CMake helper: GENEVA_DECLARE_MODULE builds an optimization individual as a
# compiled-in object library and/or a runtime-loadable shared MODULE (its internal helper is
# _geneva_add_individual_module); the same call packages a module of algorithms or of a GPU problem,
# which is loaded alike.
#
# This module is SHARED between the in-tree Geneva build (included from
# CommonGemBuild.cmake) and the INSTALLED CMake package (included from the
# generated GenevaConfig.cmake), so an out-of-tree project that consumes an
# installed Geneva via find_package(Geneva) gets the same packaging helpers.
#
# The targets compile with the compile requirements of the geneva library target (its include
# directories, its C++ standard, hap's public definition of the default random source, Boost's include
# directories) and link none of its libraries: $<COMPILE_ONLY:...>. The name of that target differs
# between the in-tree build and an installed prefix, so the includer sets the internal variable
#
#   _GENEVA_INDIVIDUAL_TARGET
#
# to it (gemfony-geneva in the tree, Geneva::geneva from the installed package) before including this
# file, and _GENEVA_INDIVIDUAL_ABI_OPTIONS to the compile options a module must share with Geneva. The target need not exist yet: the name is resolved when the build system is generated. The
# caller's own source directory (${CMAKE_CURRENT_SOURCE_DIR}) is added per invocation.
#
################################################################################

# Included by the in-tree build and by every find_package(Geneva); the helpers are defined once.
include_guard(GLOBAL)

IF(NOT _GENEVA_INDIVIDUAL_TARGET)
	MESSAGE(FATAL_ERROR
		"GenevaIndividualModule.cmake included without _GENEVA_INDIVIDUAL_TARGET set. "
		"Set it to the geneva library target (gemfony-geneva in the tree, Geneva::geneva installed).")
ENDIF()

###############################################################################
# _geneva_add_individual_module(<target> <source> [<source> ...]) -- internal
#
# Builds a runtime-loadable module as a shared MODULE (GENEVA_DECLARE_MODULE with MODE load uses it;
# the tests of the module loader build their probe modules with it). The .so carries the problem code + its
# archive registration + the gem_module_manifest() entry point, and links NONE of the Geneva
# libraries -- it needs only their HEADERS at compile time and resolves their symbols from the host
# process at load (the loader uses RTLD_GLOBAL).
#
# The module keeps the "lib" prefix (CMake MODULE libraries drop it by default) so the artifact is named
# lib<target>.so, matching the individual-module convention. The caller's own source directory is on the
# include path so the glue translation unit finds its problem header.
FUNCTION(_geneva_add_individual_module _target)
	IF(${ARGC} LESS 2)
		MESSAGE(FATAL_ERROR
			"_geneva_add_individual_module(${_target}): at least one source file is required")
	ENDIF()
	ADD_LIBRARY(${_target} MODULE ${ARGN})
	# MODULE libraries drop the "lib" prefix by default; keep it so the .so is named lib<target>.so.
	SET_TARGET_PROPERTIES(${_target} PROPERTIES PREFIX "lib")
	TARGET_COMPILE_OPTIONS(${_target} PRIVATE ${_GENEVA_INDIVIDUAL_ABI_OPTIONS})
	TARGET_LINK_LIBRARIES(${_target} PRIVATE $<COMPILE_ONLY:${_GENEVA_INDIVIDUAL_TARGET}>)
	TARGET_INCLUDE_DIRECTORIES(${_target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
ENDFUNCTION()

###############################################################################
# GENEVA_DECLARE_MODULE(<name>
#     MODE    <load|compile|both>
#     [SOURCES <individual.cpp> [<more.cpp> ...]]
#     [GLUE <glue.cpp>]
#     [CONFIG <path>])          (default ./config/<name>.json)
#
# The packaging declaration for a Geneva module, an optimization individual or algorithms. The SAME individual source can be packaged two ways at once, and the author states the intent at the
# definition site. It ONLY packages -- it never modifies or generates any C++ (an individual derived from
# GGenomeT registers itself for archives under its class_name).
#
#   MODE compile  -> an OBJECT library <name>-obj built from SOURCES. A binary that COMPILES the individual
#                    in links this target, so the individual's static initializers (its archive-tag
#                    registration) are pulled in and never stripped.
#   MODE load     -> a shared MODULE lib<name>.so built from SOURCES (if any) + the GLUE TU. It links NONE of
#                    the Geneva libraries (their symbols resolve from the host process at load via
#                    RTLD_GLOBAL; only their headers are needed) and is loaded at run time: an individual
#                    module with --individual, any module with --module or the configuration key modules.
#   MODE both     -> both of the above; the module reuses the object library's compiled objects
#                    ($<TARGET_OBJECTS:...>) rather than recompiling SOURCES.
#
# The GLUE TU (the fixed extern "C" gem_module_manifest() entry point) is compiled into the
# module .so ONLY, never the object library: the manifest symbol name is fixed, so a compile-in binary that
# links two individuals must not contain two definitions of it. Hence SOURCES = the individual (class +
# export, in both targets) and GLUE = the glue (module only); a module whose problem lives in headers
# alone needs only the GLUE. The ONE hard rule the author must honour
# (not enforceable in CMake): a single PROCESS must never both compile-in and load the same individual --
# Geneva allows exactly one optimization problem per process and refuses the second claim, naming both.
#
# CONFIG is recorded on the module target (property GENEVA_INDIVIDUAL_CONFIG) for downstream config
# materialization; it is the path the factory of the glue TU reads, ./config/<name>.json unless given
# (the default of individualManifest<> and of GIndividualFactoryT, for a <name> that is the class_name).
FUNCTION(GENEVA_DECLARE_MODULE _name)
	CMAKE_PARSE_ARGUMENTS(GDI "" "MODE;GLUE;CONFIG" "SOURCES" ${ARGN})
	IF(NOT GDI_CONFIG)
		SET(GDI_CONFIG "./config/${_name}.json")
	ENDIF()

	IF(NOT GDI_MODE)
		MESSAGE(FATAL_ERROR "GENEVA_DECLARE_MODULE(${_name}): MODE <load|compile|both> is required")
	ENDIF()
	IF(NOT GDI_MODE MATCHES "^(load|compile|both)$")
		MESSAGE(FATAL_ERROR
			"GENEVA_DECLARE_MODULE(${_name}): MODE must be load, compile or both (got '${GDI_MODE}')")
	ENDIF()
	IF(NOT GDI_SOURCES AND NOT GDI_MODE STREQUAL "load")
		MESSAGE(FATAL_ERROR "GENEVA_DECLARE_MODULE(${_name}): MODE ${GDI_MODE} needs SOURCES <individual.cpp>")
	ENDIF()

	SET(_want_compile FALSE)
	SET(_want_load FALSE)
	IF(GDI_MODE STREQUAL "compile" OR GDI_MODE STREQUAL "both")
		SET(_want_compile TRUE)
	ENDIF()
	IF(GDI_MODE STREQUAL "load" OR GDI_MODE STREQUAL "both")
		SET(_want_load TRUE)
	ENDIF()

	# The GLUE TU is the module's manifest entry point: required for a loadable module, and
	# meaningless (and unsafe -- fixed symbol name) outside one.
	IF(_want_load AND NOT GDI_GLUE)
		MESSAGE(FATAL_ERROR
			"GENEVA_DECLARE_MODULE(${_name}): MODE ${GDI_MODE} needs GLUE <glue.cpp> (the module entry point)")
	ENDIF()
	IF(GDI_GLUE AND NOT _want_load)
		MESSAGE(FATAL_ERROR
			"GENEVA_DECLARE_MODULE(${_name}): GLUE is only valid for MODE load or both")
	ENDIF()

	# (A) compile/both: the OBJECT library of the individual's own sources (class + archive registration).
	# PIC so its objects are equally usable in the shared module (both) and in any consumer.
	IF(_want_compile)
		ADD_LIBRARY(${_name}-obj OBJECT ${GDI_SOURCES})
		SET_TARGET_PROPERTIES(${_name}-obj PROPERTIES POSITION_INDEPENDENT_CODE ON)
		TARGET_COMPILE_OPTIONS(${_name}-obj PRIVATE ${_GENEVA_INDIVIDUAL_ABI_OPTIONS})
		TARGET_LINK_LIBRARIES(${_name}-obj PUBLIC $<COMPILE_ONLY:${_GENEVA_INDIVIDUAL_TARGET}>)
		TARGET_INCLUDE_DIRECTORIES(${_name}-obj PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
		# NOTE on link order: every in-tree consumer lists <name>-obj BEFORE the Geneva and Boost libraries,
		# by convention. A usage requirement declared here could not enforce it: CMake deduplicates a shared
		# library to its FIRST position.
	ENDIF()

	# (B) load/both: the shared MODULE lib<name>.so. It reuses the object library's objects where they
	# exist (both) or compiles SOURCES itself (load-only), plus the GLUE (module ONLY). It links no
	# Geneva libraries (_geneva_add_individual_module).
	IF(_want_load)
		IF(_want_compile)
			_geneva_add_individual_module(${_name} $<TARGET_OBJECTS:${_name}-obj> ${GDI_GLUE})
		ELSE()
			_geneva_add_individual_module(${_name} ${GDI_SOURCES} ${GDI_GLUE})
		ENDIF()
		SET_TARGET_PROPERTIES(${_name} PROPERTIES GENEVA_INDIVIDUAL_CONFIG "${GDI_CONFIG}")
	ENDIF()
ENDFUNCTION()
