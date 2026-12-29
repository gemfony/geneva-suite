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
# GEM_ADD_FUZZ_TEST(NAME <name> SOURCE <file> CORPUS <dir> SECONDS <n> SIZE <S|M|L|XL>
#                   LIBRARIES <target>...)
#
# Registers a libFuzzer target and a short run of it as a test -- in a build with
# GEM_BUILD_FUZZ_TESTS (top-level CMakeLists.txt, clang only); in any other build it does nothing.
# The program <name> is <file> compiled and linked with -fsanitize=fuzzer,address,undefined (any
# undefined behaviour ends the run), linked to the LIBRARIES. The libraries are built as the build
# says; the fuzzer is guided by the code <file> compiles itself, which for header templates (the
# readers of weft, the frame of courtier) is the code under test.
#
# The test <name> reads the seed corpus <dir> and then tries further inputs of at most 4096 bytes
# for <n> seconds, each input within 10 seconds (a time, not a number of inputs, so that the size
# of the test holds on a loaded host). New inputs go to <build>/fuzz/<name>/corpus, and an input
# that ends the run to <build>/fuzz/<name>/: never into the source tree. libFuzzer prints the seed of
# its random generator ("INFO: Seed: <seed>"); -seed=<seed> repeats a run. The test carries the
# label of its library, "fuzz" and <SIZE>.
#
################################################################################

FUNCTION(GEM_ADD_FUZZ_TEST)
	IF(NOT GEM_BUILD_FUZZ_TESTS)
		RETURN()
	ENDIF()
	CMAKE_PARSE_ARGUMENTS(PARSE_ARGV 0 arg "" "NAME;SOURCE;CORPUS;SECONDS;SIZE" "LIBRARIES")
	IF(NOT arg_NAME OR NOT arg_SOURCE OR NOT arg_CORPUS OR NOT arg_SECONDS OR NOT arg_SIZE
			OR NOT arg_LIBRARIES OR arg_UNPARSED_ARGUMENTS)
		MESSAGE(FATAL_ERROR "GEM_ADD_FUZZ_TEST(NAME <name> SOURCE <file> CORPUS <dir> SECONDS <n> "
			"SIZE <size> LIBRARIES <target>...): ${ARGV}")
	ENDIF()
	IF(NOT CMAKE_CURRENT_SOURCE_DIR MATCHES "/libs/([a-z]+)/")
		MESSAGE(FATAL_ERROR "GEM_ADD_FUZZ_TEST(${arg_NAME}): declared outside libs/<library>/")
	ENDIF()
	SET(_library ${CMAKE_MATCH_1})
	SET(_sanitizers -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined)

	# Plain CMake: compiled and linked with the fuzzer and its sanitizers, never installed
	ADD_EXECUTABLE(${arg_NAME} ${arg_SOURCE})
	TARGET_COMPILE_OPTIONS(${arg_NAME} PRIVATE ${_sanitizers})
	TARGET_LINK_OPTIONS(${arg_NAME} PRIVATE ${_sanitizers})
	TARGET_LINK_LIBRARIES(${arg_NAME} PRIVATE ${arg_LIBRARIES})

	SET(_work ${CMAKE_BINARY_DIR}/fuzz/${arg_NAME})
	FILE(MAKE_DIRECTORY ${_work}/corpus)
	GEM_REGISTER_TEST(${arg_NAME} LIBRARY ${_library} KIND fuzz SIZE ${arg_SIZE}
		WORKING_DIRECTORY ${_work}
		COMMAND ${arg_NAME} -max_total_time=${arg_SECONDS} -max_len=4096 -timeout=10 -print_funcs=0
			-artifact_prefix=${_work}/ ${_work}/corpus ${CMAKE_CURRENT_SOURCE_DIR}/${arg_CORPUS})
ENDFUNCTION()
