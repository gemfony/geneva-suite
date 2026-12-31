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
# A program of the tree and its test, each in one call. In-tree only: a program of a user links
# Geneva::geneva and needs none of this. The test ProgramsAndTestsDeclared checks that no CMakeLists.txt
# and no module of the build declares one another way without saying why.
#
# GEM_ADD_PROGRAM(<name> LIBRARY <library>
#     [SOURCES <file>...] [INDIVIDUALS <individual>...] [LIBRARIES <target>...]
#     [INSTALL <directory>] [CONFIGS] [EXPORTS])
#
#   Declares the executable <name>, from <name>.cpp or the SOURCES.
#   LIBRARY      the library it belongs to (the table in GemLibraries.cmake). It is linked
#                with that library, whose target brings what it builds on, and with nothing else of the
#                tree, so that the program also shows that the library needs no more.
#   INDIVIDUALS  problems compiled in through their object libraries (GFunctionIndividual, ...).
#   LIBRARIES    further targets to link.
#   INSTALL      the directory it is installed to, below the data directory of the installation.
#   CONFIGS      writes its configuration files at build time and installs them beside it, in config/
#                (GEM_MATERIALIZE_CONFIGS).
#   EXPORTS      links it with exported symbols, so that a module loaded at run time (a consumer, an
#                individual, an algorithm) shares its statics and registries with the program.
#
# GEM_REGISTER_TEST(<name> LIBRARY <library> SIZE <S|M|L|XL>
#     [KIND <kind>] [TIMEOUT <seconds>] [ATTEMPTS <n>] [PROPERTIES <property> <value>...]
#     [WORKING_DIRECTORY <directory>] [COMMAND <command>...])
#
#   Registers the test <name>, by default the program <name> without arguments, by default in the
#   build directory of the caller. LIBRARY (or "conventions", "install" or "harness" for a test of the
#   whole tree) and KIND (example, benchmark, docprogram, ...) become labels, SIZE the size label of GEM_TEST_SIZE.
#   TIMEOUT is by default several times what a test of the size takes on a loaded host, so that only
#   a hang reaches it. With ATTEMPTS a program (a target) whose check depends on the chance of a search is
#   run up to <n> times, all within TIMEOUT: it exits with 75 if the search did not reach the expected
#   result this time, and only that is tried again (GemRunBestOf.cmake). An argument of COMMAND may hold a ";", but no "[" without its "]": CMake would
#   join it with the arguments behind it. GEM_ADD_BEST_OF_TEST, GEM_ADD_MPI_TEST, GEM_ADD_FUZZ_TEST and
#   GEM_ADD_COMPILE_FAIL_TEST register their tests through it.
#
# GEM_ADD_CONVENTION_TEST(<name> SCRIPT <script> SIZE <S|M|L|XL> [ARGS <argument>...] ...)
#
#   Registers a test of the whole tree that runs "cmake <argument>... -P <script>", a script in
#   CMakeModules. LIBRARY is "conventions" unless given; it and further arguments go to
#   GEM_REGISTER_TEST.
#
# GEM_ADD_CATCH2_TEST(<name> LIBRARY <library> SIZE <S|M|L|XL>
#     [SOURCES <file>...] [LIBRARIES <target>...] [SPEC <test spec>])
#
#   A Catch2 program of a library's unit tests: both calls in one, linked with Catch2's main() and the
#   library's test support (the target <library>-test-support, where there is one) and installed to
#   tests/<library>/UnitTests. SPEC selects the test cases the test runs; further tests of the same
#   program are registered with GEM_REGISTER_TEST.
#
################################################################################

SET(GEM_TIMEOUT_S 120)
SET(GEM_TIMEOUT_M 300)
SET(GEM_TIMEOUT_L 600)
SET(GEM_TIMEOUT_XL 1800)

# Ends the configuration if a call left arguments over, lacks a required one or names an unknown library.
# PROPERTIES may be empty: a function that passes them on need not ask whether it was given any.
MACRO(_GEM_CHECK_CALL _function _name)
	LIST(REMOVE_ITEM arg_KEYWORDS_MISSING_VALUES PROPERTIES)
	IF(DEFINED arg_UNPARSED_ARGUMENTS OR NOT "${arg_KEYWORDS_MISSING_VALUES}" STREQUAL "")
		MESSAGE(FATAL_ERROR "${_function}(${_name}): cannot read "
			"\"${arg_UNPARSED_ARGUMENTS} ${arg_KEYWORDS_MISSING_VALUES}\"")
	ENDIF()
	FOREACH(_required ${ARGN})
		IF(NOT DEFINED arg_${_required})
			MESSAGE(FATAL_ERROR "${_function}(${_name}): ${_required} is missing")
		ENDIF()
	ENDFOREACH()
	IF(NOT arg_LIBRARY IN_LIST GEM_LIBRARIES
			AND NOT ("${_function}" STREQUAL "GEM_REGISTER_TEST" AND arg_LIBRARY MATCHES "^(conventions|install|harness)$"))
		MESSAGE(FATAL_ERROR "${_function}(${_name}): there is no library \"${arg_LIBRARY}\"")
	ENDIF()
ENDMACRO()

FUNCTION(GEM_ADD_PROGRAM _name)
	CMAKE_PARSE_ARGUMENTS(PARSE_ARGV 1 arg "CONFIGS;EXPORTS" "LIBRARY;INSTALL"
		"SOURCES;INDIVIDUALS;LIBRARIES")
	_GEM_CHECK_CALL(GEM_ADD_PROGRAM ${_name} LIBRARY)
	IF(NOT DEFINED arg_SOURCES)
		SET(arg_SOURCES ${_name}.cpp)
	ENDIF()
	LIST(TRANSFORM arg_INDIVIDUALS APPEND "-obj")

	# Plain CMake: this is the function that declares the programs
	ADD_EXECUTABLE(${_name} ${arg_SOURCES})
	# An object library that registers types stands before the libraries it registers them with
	TARGET_LINK_LIBRARIES(${_name} PRIVATE
		${arg_INDIVIDUALS} ${arg_LIBRARIES} gemfony-${arg_LIBRARY})
	IF(arg_EXPORTS)
		SET_TARGET_PROPERTIES(${_name} PROPERTIES ENABLE_EXPORTS ON)
	ENDIF()

	SET(_config_directory "")
	IF(DEFINED arg_INSTALL)
		INSTALL(TARGETS ${_name} DESTINATION ${INSTALL_PREFIX_DATA}/${arg_INSTALL})
		SET(_config_directory ${INSTALL_PREFIX_DATA}/${arg_INSTALL}/config)
	ENDIF()
	IF(arg_CONFIGS)
		GEM_MATERIALIZE_CONFIGS(${_name} "${_config_directory}")
	ENDIF()
ENDFUNCTION()

FUNCTION(GEM_REGISTER_TEST _name)
	CMAKE_PARSE_ARGUMENTS(PARSE_ARGV 1 arg "" "LIBRARY;SIZE;KIND;TIMEOUT;WORKING_DIRECTORY;ATTEMPTS"
		"PROPERTIES;COMMAND")
	_GEM_CHECK_CALL(GEM_REGISTER_TEST ${_name} LIBRARY SIZE)
	IF(NOT DEFINED arg_COMMAND)
		SET(arg_COMMAND ${_name})
	ENDIF()
	IF(NOT arg_WORKING_DIRECTORY)
		SET(arg_WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
	ENDIF()
	IF(NOT arg_TIMEOUT)
		SET(arg_TIMEOUT "${GEM_TIMEOUT_${arg_SIZE}}")
	ENDIF()
	IF(arg_ATTEMPTS)
		LIST(POP_FRONT arg_COMMAND _program)
		SET(arg_COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:${_program}> "-DARGS=${arg_COMMAND}"
			-DATTEMPTS=${arg_ATTEMPTS} -P ${PROJECT_SOURCE_DIR}/CMakeModules/GemRunBestOf.cmake)
	ENDIF()
	# Plain CMake: this is the function that registers the tests
	ADD_TEST(NAME ${_name} COMMAND ${arg_COMMAND} WORKING_DIRECTORY ${arg_WORKING_DIRECTORY})
	SET_TESTS_PROPERTIES(${_name} PROPERTIES
		LABELS "${arg_LIBRARY};${arg_KIND}" TIMEOUT "${arg_TIMEOUT}" ${arg_PROPERTIES})
	GEM_TEST_SIZE(${_name} "${arg_SIZE}")
ENDFUNCTION()

FUNCTION(GEM_ADD_CONVENTION_TEST _name)
	CMAKE_PARSE_ARGUMENTS(PARSE_ARGV 1 arg "" "SCRIPT;LIBRARY" "ARGS")
	IF(NOT arg_LIBRARY)
		SET(arg_LIBRARY conventions)
	ENDIF()
	IF(NOT EXISTS "${PROJECT_SOURCE_DIR}/CMakeModules/${arg_SCRIPT}" OR NOT arg_SCRIPT)
		MESSAGE(FATAL_ERROR "GEM_ADD_CONVENTION_TEST(${_name}): there is no CMakeModules/${arg_SCRIPT}")
	ENDIF()
	GEM_REGISTER_TEST(${_name} LIBRARY ${arg_LIBRARY} ${arg_UNPARSED_ARGUMENTS}
		COMMAND ${CMAKE_COMMAND} ${arg_ARGS} -P ${PROJECT_SOURCE_DIR}/CMakeModules/${arg_SCRIPT})
ENDFUNCTION()

FUNCTION(GEM_ADD_CATCH2_TEST _name)
	CMAKE_PARSE_ARGUMENTS(PARSE_ARGV 1 arg "" "LIBRARY;SIZE;SPEC" "SOURCES;LIBRARIES")
	_GEM_CHECK_CALL(GEM_ADD_CATCH2_TEST ${_name} LIBRARY SIZE)
	IF(NOT DEFINED arg_SOURCES)
		SET(arg_SOURCES ${_name}.cpp)
	ENDIF()
	IF(TARGET ${arg_LIBRARY}-test-support)
		LIST(PREPEND arg_LIBRARIES ${arg_LIBRARY}-test-support)
	ENDIF()
	GEM_ADD_PROGRAM(${_name} LIBRARY ${arg_LIBRARY} SOURCES ${arg_SOURCES}
		LIBRARIES ${arg_LIBRARIES} Catch2::Catch2WithMain
		INSTALL tests/${arg_LIBRARY}/UnitTests)
	GEM_REGISTER_TEST(${_name} LIBRARY ${arg_LIBRARY} SIZE ${arg_SIZE} COMMAND ${_name} ${arg_SPEC})
ENDFUNCTION()
