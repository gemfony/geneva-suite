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

# The tests of the bulk engines of hap's producers: the SIMD engine (GXoshiro256ppSIMD.hpp), compiled
# with the backend the library was built with (the probes and the selection in ../../src/CMakeLists.txt)
# where it has one, and the engine of standard C++ (../../src/GXoshiro256ppLanes.hpp), which every
# build has.

IF ( HAP_HAS_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" )
	SET ( _hap_simd_definition HAP_AVX2_BACKEND=1 )
	SET ( _hap_simd_option -mavx2 )
ELSEIF ( HAP_HAS_NEON AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64" )
	SET ( _hap_simd_definition HAP_NEON_BACKEND=1 )
	SET ( _hap_simd_option "" )
ENDIF ()

SET ( EXECUTABLENAME HapSimdEngineTests )

ADD_EXECUTABLE ( ${EXECUTABLENAME} HapSimdEngineTests.cpp )
TARGET_INCLUDE_DIRECTORIES ( ${EXECUTABLENAME} PRIVATE ${PROJECT_SOURCE_DIR}/libs/hap/src )
IF ( _hap_simd_definition )
	TARGET_COMPILE_DEFINITIONS ( ${EXECUTABLENAME} PRIVATE ${_hap_simd_definition} )
	TARGET_COMPILE_OPTIONS ( ${EXECUTABLENAME} PRIVATE ${_hap_simd_option} )
ELSE ()
	MESSAGE ( STATUS "Hap: SIMD engine tests not built (this build has no SIMD backend)" )
ENDIF ()
TARGET_LINK_LIBRARIES ( ${EXECUTABLENAME}
	hap-test-support
	${HAP_LIBNAME}
	${COMMON_LIBNAME}
	${Boost_LIBRARIES}
	Catch2::Catch2WithMain )

ADD_TEST ( ${EXECUTABLENAME} ${EXECUTABLENAME} )
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME} PROPERTIES LABELS "hap" )
GEM_TEST_SIZE ( ${EXECUTABLENAME} S )

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/tests/hap/HapSimdEngineTests )

GEM_AGGREGATE_TARGET( "tests-hap-simd" )
