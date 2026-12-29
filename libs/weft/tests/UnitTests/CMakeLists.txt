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

################################################################################
# Helper: declare a Weft-library Catch2 test executable. Each call
#
#     gem_weft_test(<exe-name> <size> <source-files...>)
#
# creates an executable, links it against ONLY gemfony-weft + Boost.JSON +
# Catch2::Catch2WithMain (deliberately NOT the rest of the Geneva libraries), so
# these tests double as a standing proof that Weft is self-contained: if a test
# accidentally reached into common it would fail to link. Each is registered with
# CTest under the "weft" label plus its size label, installed, and appended to the
# `tests-weft-unit` aggregate target.
#
# <size> is S, M, L or XL, measured -- see the "Running the test suite" section of
# INSTALL. It is a required argument on purpose: a new test cannot be added without
# saying what it costs, because the size is what decides whether a gate runs it.

SET(_GEM_WEFT_TEST_TARGETS "")

FUNCTION(gem_weft_test name size)
	ADD_EXECUTABLE(${name} ${ARGN})

	TARGET_LINK_LIBRARIES(${name}
		${WEFT_LIBNAME}
		Boost::json
		Catch2::Catch2WithMain
	)

	ADD_TEST(${name} ${name})
	SET_TESTS_PROPERTIES(${name} PROPERTIES LABELS "weft")
	GEM_TEST_SIZE(${name} ${size})
	INSTALL(TARGETS ${name}
		DESTINATION ${INSTALL_PREFIX_DATA}/tests/weft/UnitTests)

	# Append to the parent-scope aggregate list.
	SET(_GEM_WEFT_TEST_TARGETS "${_GEM_WEFT_TEST_TARGETS};${name}"
		PARENT_SCOPE)
ENDFUNCTION()

################################################################################
# Test executables — one per production feature, alphabetical.

gem_weft_test(GAllocationHookTests         S  GAllocationHookTests.cpp)
gem_weft_test(GBinaryArchiveTests          S  GBinaryArchiveTests.cpp)
gem_weft_test(GByteOrderTests              S  GByteOrderTests.cpp)
gem_weft_test(GArchiveMalformedInputTests  S  GArchiveMalformedInputTests.cpp)
gem_weft_test(GArchiveTypeCatalogueTests   S  GArchiveTypeCatalogueTests.cpp)
gem_weft_test(GJsonArchiveTests            S  GJsonArchiveTests.cpp)
# The case that needs a C locale with a decimal comma installed on the host is hidden in the
# executable and runs as an entry of its own: without such a locale Catch2 skips it and ends with 4,
# which CTest shows as "Not Run" rather than as a pass
ADD_TEST(NAME GJsonArchiveTests_c-locale COMMAND GJsonArchiveTests "[c-locale]")
SET_TESTS_PROPERTIES(GJsonArchiveTests_c-locale PROPERTIES LABELS "weft" SKIP_RETURN_CODE 4)
GEM_TEST_SIZE(GJsonArchiveTests_c-locale S)
gem_weft_test(GPolymorphicRegistryTests    S  GPolymorphicRegistryTests.cpp)
gem_weft_test(GUtf8Tests                  S  GUtf8Tests.cpp)
gem_weft_test(GWeftErrorTests              S  GWeftErrorTests.cpp)

# One case of the registry tests registers and reads types on several threads
FIND_PACKAGE ( Threads REQUIRED )
TARGET_LINK_LIBRARIES ( GPolymorphicRegistryTests Threads::Threads )

################################################################################
# Aggregate `tests-weft-unit` target builds every Weft test exe at once.

ADD_CUSTOM_TARGET( "tests-weft-unit"
	DEPENDS ${_GEM_WEFT_TEST_TARGETS}
	COMMENT "Building the unit tests for the \"weft\" library."
)
