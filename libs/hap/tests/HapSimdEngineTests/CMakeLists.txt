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

# The known-answer tests of the SIMD engine of hap's producers (../../src/GXoshiro256ppSIMD.hpp). The
# engine is private to the library: this program is compiled with the backend the library was built with
# (the probes and the selection in ../../src/CMakeLists.txt) and is not registered where the library
# has no SIMD backend -- there is then no SIMD engine to test (Invariant 9: detected at configure
# time).

IF ( HAP_HAS_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" )
	SET ( _hap_simd_definition HAP_AVX2_BACKEND=1 )
	SET ( _hap_simd_option -mavx2 )
ELSEIF ( HAP_HAS_NEON AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64" )
	SET ( _hap_simd_definition HAP_NEON_BACKEND=1 )
	SET ( _hap_simd_option "" )
ENDIF ()

IF ( _hap_simd_definition )
	GEM_ADD_PROGRAM(HapSimdEngineTests LIBRARY hap LIBRARIES Catch2::Catch2WithMain
		INSTALL tests/hap/HapSimdEngineTests)
	TARGET_COMPILE_DEFINITIONS(HapSimdEngineTests PRIVATE ${_hap_simd_definition})
	TARGET_COMPILE_OPTIONS(HapSimdEngineTests PRIVATE ${_hap_simd_option})
	TARGET_INCLUDE_DIRECTORIES(HapSimdEngineTests PRIVATE ${PROJECT_SOURCE_DIR}/libs/hap/src)
	GEM_REGISTER_TEST(HapSimdEngineTests LIBRARY hap SIZE S)

	GEM_AGGREGATE_TARGET( "tests-hap-simd" )
ELSE ()
	MESSAGE ( STATUS "Hap: SIMD engine tests not registered (this build has no SIMD backend)" )
ENDIF ()
