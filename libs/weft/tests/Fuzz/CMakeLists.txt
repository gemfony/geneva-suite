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

# The libFuzzer program of the readers of weft's archives (CMakeModules/GemFuzzTest.cmake; a build
# with GEM_BUILD_FUZZ_TESTS only). corpus/ holds archives of the record it reads, in both formats.
GEM_ADD_FUZZ_TEST(NAME GWeftDecoderFuzz SOURCE GWeftDecoderFuzz.cpp CORPUS corpus SECONDS 5 SIZE M
	LIBRARIES ${WEFT_LIBNAME} Boost::json)
IF(TARGET GWeftDecoderFuzz)
	# The program checks at its start that the seeds are the archives of the record it reads
	TARGET_COMPILE_DEFINITIONS(GWeftDecoderFuzz PRIVATE
		GEM_WEFT_SEED_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}/corpus")
ENDIF()
