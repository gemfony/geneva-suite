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
# GEM_ADD_COMPILE_FAIL_TEST(NAME <name> SOURCE <file> EXPECT <regex> LIBRARIES <target>...)
#
# Registers the check of a promise that a mistake in the use of a library does not compile, with a
# message that names it: the test <name> passes when <file> does NOT compile and the compiler's
# output matches <regex>; it fails when the file compiles (the guard is gone) and when it fails for
# another reason (its output does not match). Its twin <name>-control compiles the same file with
# GEM_COMPILE_FAIL_CONTROL defined, where the file writes the call the right way; it passes when
# that compiles without a warning, and so shows that the case fails for the mistake and not for a
# typo.
#
# The file is compiled through the build system, in a target of its own outside "all" that the test
# builds: the build's compiler, flags and standard, with the include paths and definitions of the
# LIBRARIES (their compile usage requirements only, so that nothing is linked and no library is
# rebuilt by the test). Where gcc and clang word a message differently, <regex> allows both. The
# name follows GEM_ADD_MPI_TEST: GEM_ADD_, then the kind of test it adds.
#
# Both tests carry the label compile-fail and the size M: the compile of one case took 0.3 to 9
# seconds alone, and more than a second for every case in a parallel run of the suite. The build
# compiles a twin again only when its file or a header it includes changed. The run is
# CMakeModules/GemRunCompileFail.cmake.
#
################################################################################

SET(GEM_COMPILE_FAIL_RUNNER ${CMAKE_CURRENT_LIST_DIR}/GemRunCompileFail.cmake)

FUNCTION(GEM_ADD_COMPILE_FAIL_TEST)
	CMAKE_PARSE_ARGUMENTS(PARSE_ARGV 0 arg "" "NAME;SOURCE;EXPECT" "LIBRARIES")
	IF(NOT arg_NAME OR NOT arg_SOURCE OR NOT arg_EXPECT OR NOT arg_LIBRARIES
			OR arg_UNPARSED_ARGUMENTS)
		MESSAGE(FATAL_ERROR "GEM_ADD_COMPILE_FAIL_TEST(NAME <name> SOURCE <file> EXPECT <regex> "
			"LIBRARIES <target>...): ${ARGV}")
	ENDIF()
	# The library the case belongs to, for its label: the directory libs/<library>/ it is declared in
	IF(NOT CMAKE_CURRENT_SOURCE_DIR MATCHES "/libs/([a-z]+)/")
		MESSAGE(FATAL_ERROR "GEM_ADD_COMPILE_FAIL_TEST(${arg_NAME}): declared outside libs/<library>/")
	ENDIF()
	SET(_library ${CMAKE_MATCH_1})
	FOREACH(_kind IN ITEMS fails control)
		IF(_kind STREQUAL "fails")
			SET(_test ${arg_NAME})
		ELSE()
			SET(_test ${arg_NAME}-control)
		ENDIF()
		ADD_LIBRARY(${_test} OBJECT EXCLUDE_FROM_ALL ${arg_SOURCE})
		FOREACH(_lib IN LISTS arg_LIBRARIES)
			TARGET_LINK_LIBRARIES(${_test} PRIVATE $<COMPILE_ONLY:${_lib}>)
		ENDFOREACH()
		IF(_kind STREQUAL "control")
			TARGET_COMPILE_DEFINITIONS(${_test} PRIVATE GEM_COMPILE_FAIL_CONTROL)
		ENDIF()
		# Not part of the tests-<library> targets either: the case is meant not to compile
		SET_TARGET_PROPERTIES(${_test} PROPERTIES GEM_EXCLUDE_FROM_AGGREGATE TRUE)
		ADD_TEST(NAME ${_test}
			COMMAND ${CMAKE_COMMAND} -DBUILD_DIR=${CMAKE_BINARY_DIR} -DBUILD_TARGET=${_test}
				-DKIND=${_kind} "-DEXPECT=${arg_EXPECT}" -P ${GEM_COMPILE_FAIL_RUNNER})
		SET_TESTS_PROPERTIES(${_test} PROPERTIES LABELS "${_library};compile-fail")
		GEM_TEST_SIZE(${_test} M)
	ENDFOREACH()
ENDFUNCTION()
