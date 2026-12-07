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

# The libFuzzer program of the reader of a parameter-scan specification
# (CMakeModules/GemFuzzTest.cmake; a build with GEM_BUILD_FUZZ_TESTS only). It compiles the reader's
# source itself, so that libFuzzer sees its branches, and links what the reader needs, not geneva.
# corpus/ holds a specification of every kind.
GEM_ADD_FUZZ_TEST(NAME GParameterSpecFuzz SOURCE GParameterSpecFuzz.cpp CORPUS corpus SECONDS 5
	SIZE M LIBRARIES ${COMMON_LIBNAME})
IF(TARGET GParameterSpecFuzz)
	TARGET_SOURCES(GParameterSpecFuzz PRIVATE
		${PROJECT_SOURCE_DIR}/libs/geneva/src/genome/GParameterPropertyParser.cpp)
	TARGET_INCLUDE_DIRECTORIES(GParameterSpecFuzz PRIVATE ${PROJECT_SOURCE_DIR}/libs/geneva/include)
ENDIF()
