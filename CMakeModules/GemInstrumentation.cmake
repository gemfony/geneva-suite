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
#
################################################################################
#
# Coverage, the sanitizers and the fuzz tests: what instruments the code of the build. Included after
# GemOptions and before GemCuda, because coverage switches CUDA off.
#
################################################################################

# Coverage: ON instruments all libraries, tests and programs with clang's source-based coverage;
# the target "coverage" then runs the tests without the XL ones, reports the line coverage of each
# library and fails when it fell below docs/coverage-baseline.txt (CMakeModules/RunCoverage.cmake). Costs run time; leave OFF for normal builds. CUDA
# is switched off: its programs link through the CUDA host compiler, which lacks clang's profile
# runtime. Set here, before the CUDA detection below.
option(GEM_BUILD_WITH_COVERAGE "Instrument all libraries and tests for clang source-based coverage" OFF)
IF (GEM_BUILD_WITH_COVERAGE)
	IF (NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		MESSAGE(FATAL_ERROR "GEM_BUILD_WITH_COVERAGE needs clang (source-based coverage, llvm-cov); "
			"the C++ compiler is ${CMAKE_CXX_COMPILER_ID}. Choose COMPILER=\"clang\" in genevaConfig.gcfg.")
	ENDIF ()
	# The LLVM tools of the compiler's release: first from the directory clang really lives in.
	GET_FILENAME_COMPONENT(_gem_clang_dir "${CMAKE_CXX_COMPILER}" REALPATH)
	GET_FILENAME_COMPONENT(_gem_clang_dir "${_gem_clang_dir}" DIRECTORY)
	FIND_PROGRAM(GEM_LLVM_PROFDATA llvm-profdata HINTS "${_gem_clang_dir}")
	FIND_PROGRAM(GEM_LLVM_COV llvm-cov HINTS "${_gem_clang_dir}")
	IF (NOT GEM_LLVM_PROFDATA OR NOT GEM_LLVM_COV)
		MESSAGE(FATAL_ERROR "GEM_BUILD_WITH_COVERAGE needs llvm-profdata and llvm-cov of clang "
			"${CMAKE_CXX_COMPILER_VERSION} (Debian/Ubuntu: the package llvm-<major version>).")
	ENDIF ()
	SET(GEM_SKIP_CUDA ON)
	STRING(APPEND CMAKE_CXX_FLAGS " -fprofile-instr-generate -fcoverage-mapping")
	FOREACH (_gem_kind EXE SHARED MODULE)
		STRING(APPEND CMAKE_${_gem_kind}_LINKER_FLAGS " -fprofile-instr-generate")
	ENDFOREACH ()
	MESSAGE(STATUS "Coverage ENABLED: all C++ code instrumented, CUDA off, tools ${GEM_LLVM_COV}")

	# The programs and libraries of the build, whose coverage mappings llvm-cov reads: written when
	# every directory has been processed.
	FUNCTION(_gem_write_coverage_objects)
		SET(_dirs "${PROJECT_SOURCE_DIR}")
		SET(_files "")
		WHILE (_dirs)
			LIST(POP_FRONT _dirs _dir)
			GET_PROPERTY(_sub DIRECTORY "${_dir}" PROPERTY SUBDIRECTORIES)
			LIST(APPEND _dirs ${_sub})
			GET_PROPERTY(_targets DIRECTORY "${_dir}" PROPERTY BUILDSYSTEM_TARGETS)
			FOREACH (_t IN LISTS _targets)
				GET_TARGET_PROPERTY(_type ${_t} TYPE)
				IF (_type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY)$")
					LIST(APPEND _files "$<TARGET_FILE:${_t}>")
				ENDIF ()
			ENDFOREACH ()
		ENDWHILE ()
		LIST(JOIN _files "\n" _content)
		FILE(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/CMakeFiles/gem-coverage-objects.txt"
			CONTENT "${_content}\n")
	ENDFUNCTION()
	CMAKE_LANGUAGE(DEFER CALL _gem_write_coverage_objects)

	ADD_CUSTOM_TARGET(coverage
		COMMAND ${CMAKE_COMMAND}
			-DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DBINARY_DIR=${PROJECT_BINARY_DIR}
			-DOBJECTS_FILE=${PROJECT_BINARY_DIR}/CMakeFiles/gem-coverage-objects.txt
			-DCTEST=${CMAKE_CTEST_COMMAND}
			-DLLVM_PROFDATA=${GEM_LLVM_PROFDATA} -DLLVM_COV=${GEM_LLVM_COV}
			-P ${PROJECT_SOURCE_DIR}/CMakeModules/RunCoverage.cmake
		WORKING_DIRECTORY ${PROJECT_BINARY_DIR}
		COMMENT "Running the tests without XL and measuring the line coverage of each library"
		USES_TERMINAL
		VERBATIM
	)
ENDIF ()

# Sanitizer support (ThreadSanitizer / AddressSanitizer / UBSan).
#
# OFF by default (GEM_SANITIZER=none). When enabled it instruments the whole
# C++ build (compile + every link kind, including the shared libraries). CUDA
# and MPI are deliberately EXCLUDED: nvcc cannot compile device code with
# -fsanitize, and MPI internals flood ThreadSanitizer. The caller (build.sh)
# forces GEM_SKIP_CUDA=ON and GEM_BUILD_WITH_MPI_CONSUMER=off when a
# sanitizer is selected; we hard-fail here if CUDA is not skipped (the MPI
# consumer refuses a sanitizer build where it is resolved, above).
SET(GEM_SANITIZER "none" CACHE STRING
    "Build with a sanitizer: none | thread | address | undefined (default: none)")
SET_PROPERTY(CACHE GEM_SANITIZER PROPERTY STRINGS none thread address undefined)

IF(NOT GEM_SANITIZER STREQUAL "none")
    IF(NOT GEM_SANITIZER MATCHES "^(thread|address|undefined)$")
        MESSAGE(FATAL_ERROR "GEM_SANITIZER must be none|thread|address|undefined, got '${GEM_SANITIZER}'")
    ENDIF()
    IF(NOT GEM_SKIP_CUDA)
        MESSAGE(FATAL_ERROR
            "GEM_SANITIZER=${GEM_SANITIZER} requires GEM_SKIP_CUDA=ON "
            "(CUDA device code cannot be built with -fsanitize).")
    ENDIF()
    SET(_gem_san "-fsanitize=${GEM_SANITIZER} -g -fno-omit-frame-pointer")
    STRING(APPEND CMAKE_CXX_FLAGS           " ${_gem_san}")
    STRING(APPEND CMAKE_C_FLAGS             " ${_gem_san}")
    SET(_gem_san_link "-fsanitize=${GEM_SANITIZER}")
    # clang links its sanitizer runtime statically by default, and the static runtime defines the global
    # operator new/delete itself, so a program that replaces them (the tests that count allocations) fails
    # to link with "multiple definition". The shared runtime does not clash; its directory goes into the
    # run path, so that the programs start without LD_LIBRARY_PATH. gcc links its runtime shared already.
    IF(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        EXECUTE_PROCESS(COMMAND ${CMAKE_CXX_COMPILER} -print-runtime-dir
            OUTPUT_VARIABLE _gem_san_rt_dir OUTPUT_STRIP_TRAILING_WHITESPACE)
        STRING(APPEND _gem_san_link " -shared-libsan -Wl,-rpath,${_gem_san_rt_dir}")
    ENDIF()
    FOREACH(_gem_kind EXE SHARED MODULE)
        STRING(APPEND CMAKE_${_gem_kind}_LINKER_FLAGS " ${_gem_san_link}")
    ENDFOREACH()
    # UBSan has no predefined compiler macro, so the GemCompat build fingerprint
    # (common/GBuildFingerprint.hpp) cannot detect it on its own; feed it the bit here so a UBSan module
    # and an uninstrumented host are told apart. Conservative -- plain UBSan stays link-compatible.
    IF(GEM_SANITIZER STREQUAL "undefined")
        ADD_COMPILE_DEFINITIONS(GEM_ABI_UBSAN_ACTIVE=1)
    ENDIF()
    MESSAGE(STATUS "Sanitizer ENABLED: -fsanitize=${GEM_SANITIZER} (CUDA + MPI excluded)")
ELSE()
    MESSAGE(STATUS "Sanitizer: none (default)")
ENDIF()

# Fuzz tests: ON builds the libFuzzer programs of the tree (GEM_ADD_FUZZ_TEST,
# CMakeModules/GemFuzzTest.cmake) and registers a short run of each as a test with the label "fuzz".
# They use clang's libFuzzer and AddressSanitizer, which ThreadSanitizer does not combine with.
option(GEM_BUILD_FUZZ_TESTS "Build the libFuzzer programs and register a short run of each as a test" OFF)
IF(GEM_BUILD_FUZZ_TESTS)
    IF(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        MESSAGE(FATAL_ERROR "GEM_BUILD_FUZZ_TESTS needs clang (libFuzzer); the C++ compiler is "
            "${CMAKE_CXX_COMPILER_ID}. Choose COMPILER=\"clang\" in genevaConfig.gcfg.")
    ENDIF()
    IF(GEM_SANITIZER STREQUAL "thread")
        MESSAGE(FATAL_ERROR "GEM_BUILD_FUZZ_TESTS does not combine with GEM_SANITIZER=thread: the "
            "fuzz programs use AddressSanitizer.")
    ENDIF()
    MESSAGE(STATUS "Fuzz tests ENABLED (label fuzz)")
ENDIF()
