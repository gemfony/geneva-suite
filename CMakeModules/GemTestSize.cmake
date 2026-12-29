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
# GEM_TEST_SIZE(<test-name> <S|M|L|XL>)
#
# Gives a registered CTest test its SIZE label -- the one label the gates select on.
# Every registered test carries exactly one; the semantic labels it also carries
# (the owning library, `example`, `benchmark`) stay purely informational.
#
# The rule for choosing the letter, the boundaries, and what the gates do with it
# are documented in ONE place: the "Running the test suite" section of INSTALL.
# This file deliberately does not restate them.
#
# It also gives every such test the temporary directory of its build tree: TMPDIR is set to
# <build tree>/Testing/tmp (GEM_TEST_TMPDIR), which std::filesystem::temp_directory_path() and
# mktemp read and mpiexec passes on to the ranks it starts on this host. A test that writes a fixed
# name below the temporary directory then shares it only with the tests of its own build tree, not
# with a second test run of another build tree (another compiler, another worktree) at the same
# time. It is set as an ENVIRONMENT_MODIFICATION, appended, so the ENVIRONMENT a test sets for
# itself stays as it is. The test TestTmpdirInBuildTree (GemConventionTests.cmake) checks it.
#
# In a ThreadSanitizer build (GEM_SANITIZER=thread) every such test reads the suppressions of
# CMakeModules/TsanSuppressions.txt, which says what it suppresses and why: its path is appended to
# TSAN_OPTIONS. It also gets GEM_TSAN_TIMEOUT_FACTOR times its TIMEOUT: a limit is there to end a hang,
# and an instrumented test takes many times as long without one. The limit a test sets for itself may
# follow the call of GEM_TEST_SIZE, so it is multiplied when its directory has been read.
#
# And every such test requires the fixture GEM_RUN_CONFIG_FIXTURE, whose setup test
# (GemConventionTests.cmake, GemRemoveRunConfig.cmake) removes the configuration files earlier test runs
# wrote into the build tree, so that no test reads one an older tree left. The test
# RunWrittenConfigRemovedChecked checks it.
#
################################################################################

SET(GEM_TEST_TMPDIR ${CMAKE_BINARY_DIR}/Testing/tmp)
SET(GEM_RUN_CONFIG_FIXTURE RunWrittenConfigRemoved)
SET(GEM_TSAN_SUPPRESSIONS ${CMAKE_CURRENT_LIST_DIR}/TsanSuppressions.txt)
SET(GEM_TSAN_TIMEOUT_FACTOR 4)
FILE(MAKE_DIRECTORY ${GEM_TEST_TMPDIR})

# Multiplies the TIMEOUT of a test, if it has one, by GEM_TSAN_TIMEOUT_FACTOR
FUNCTION(GEM_EXTEND_TSAN_TIMEOUT _test)
	GET_PROPERTY(_limit TEST ${_test} PROPERTY TIMEOUT)
	IF(_limit)
		MATH(EXPR _limit "${_limit} * ${GEM_TSAN_TIMEOUT_FACTOR}")
		SET_PROPERTY(TEST ${_test} PROPERTY TIMEOUT ${_limit})
	ENDIF()
ENDFUNCTION()

FUNCTION(GEM_TEST_SIZE _test _size)
	IF(NOT "${_size}" MATCHES "^(S|M|L|XL)$")
		MESSAGE(FATAL_ERROR
			"GEM_TEST_SIZE(${_test} ${_size}): the size must be exactly one of S, M, L, XL. "
			"See the \"Running the test suite\" section of INSTALL for what each means and how to "
			"measure one.")
	ENDIF()
	IF(NOT TEST ${_test})
		MESSAGE(FATAL_ERROR
			"GEM_TEST_SIZE(${_test} ${_size}): no test named \"${_test}\" is registered in this "
			"directory. Call this AFTER the ADD_TEST that registers it.")
	ENDIF()
	SET_PROPERTY(TEST ${_test} APPEND PROPERTY LABELS ${_size})
	SET_PROPERTY(TEST ${_test} APPEND PROPERTY ENVIRONMENT_MODIFICATION "TMPDIR=set:${GEM_TEST_TMPDIR}")
	IF(GEM_SANITIZER STREQUAL "thread")
		SET_PROPERTY(TEST ${_test} APPEND PROPERTY ENVIRONMENT_MODIFICATION
			"TSAN_OPTIONS=string_append: suppressions=${GEM_TSAN_SUPPRESSIONS}")
		# A deferred call reads its variables when it runs, hence the name written out
		CMAKE_LANGUAGE(EVAL CODE "CMAKE_LANGUAGE(DEFER CALL GEM_EXTEND_TSAN_TIMEOUT [[${_test}]])")
	ENDIF()
	IF(NOT _test STREQUAL GEM_RUN_CONFIG_FIXTURE)
		SET_PROPERTY(TEST ${_test} APPEND PROPERTY FIXTURES_REQUIRED ${GEM_RUN_CONFIG_FIXTURE})
	ENDIF()
ENDFUNCTION()
