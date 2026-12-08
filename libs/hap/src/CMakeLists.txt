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
#
# Hap implementation + the gemfony-hap target. Uses the xoshiro256++ engine
# (scalar + SIMD bulk-refill) with an optional cuRAND GPU backend, and is
# exported into the GenevaTargets set so geneva (and any other user) can consume it.
#
################################################################################

SET ( HAPSOURCES
	GRandomFactory.cpp
	GStagedSource.cpp
	GQuarantineSource.cpp
)

# With CUDA random numbers, the file that calls the host API of the CUDA runtime and of cuRAND (it
# holds no device code, so the C++ compiler builds it)
IF(GEM_USE_CUDA_RNG_ENABLED)
	SET(HAPSOURCES
		${HAPSOURCES}
		GCUDARng.cpp
	)
ENDIF ()

ADD_LIBRARY ( ${HAP_LIBNAME} SHARED ${HAPSOURCES} )

SET_TARGET_PROPERTIES(
    ${HAP_LIBNAME}
    PROPERTIES
    VERSION ${GEM_VERSION}
	EXPORT_NAME hap
)

# Export the include directory. The C++ standard is selected centrally in
# CMakeModules/CommonGemBuild.cmake.
TARGET_INCLUDE_DIRECTORIES(
    ${HAP_LIBNAME}
    PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/libs/hap/include>
    $<INSTALL_INTERFACE:${INSTALL_PREFIX_INCLUDES}>
)

# Default-source selection for the Gem::Hap::GRandom alias (see HAP_RANDOM_SOURCE and
# GEM_HAP_PUBLIC_DEFINE in the top-level CMakeLists). The macro is PUBLIC so every consumer of
# <hap/GRandomT.hpp> sees the same GRandom; 'queue' defines nothing (the header defaults to QUEUE),
# keeping the common case macro-free.
IF(GEM_HAP_PUBLIC_DEFINE)
	TARGET_COMPILE_DEFINITIONS(${HAP_LIBNAME} PUBLIC ${GEM_HAP_PUBLIC_DEFINE})
ENDIF()
MESSAGE(STATUS "Hap: default GRandom source = ${HAP_RANDOM_SOURCE}")

# Inter-library dependency: hap builds on common (and through it on weft).
TARGET_LINK_LIBRARIES(${HAP_LIBNAME} PUBLIC ${COMMON_LIBNAME})

# When CUDA RNG is enabled at build time, the producer can refill containers on
# the GPU via the cuRAND host API at run time (only when a device is actually
# present; otherwise it falls back to the CPU engine). This needs the
# HAP_USE_CUDA compile definition and links the cuRAND + CUDA-runtime host
# libraries. cuRAND is part of the (optional) NVIDIA CUDA Toolkit the user
# provides; it is never vendored into the source tree.
IF(GEM_USE_CUDA_RNG_ENABLED)
	FIND_PACKAGE(CUDAToolkit REQUIRED)
	TARGET_COMPILE_DEFINITIONS(${HAP_LIBNAME} PRIVATE HAP_USE_CUDA=1)
	TARGET_LINK_LIBRARIES(${HAP_LIBNAME} PRIVATE CUDA::curand CUDA::cudart)
ENDIF()

################################################################################
# SIMD bulk-refill backend selection. Compile-time only (no runtime
# dispatch). The probes decide which vectorised xoshiro256++ variant (if any)
# the producer uses to refill containers. PRIVATE: the flag/definition apply
# only to the gemfony-hap TUs, never to consumers (the public header's engine
# type stays scalar). On unsupported ISAs only the scalar path is built --
# this is by design, not an error. The probes test what the COMPILER can
# generate, not the CPU of the build host: a hap built with -mavx2 needs a CPU
# with AVX2 at run time, and there is no run-time check that would fall back.

# Architecture policy: x86-64 and AArch64 are the accelerated, tested targets -- only they have a
# SIMD bulk-refill backend (AVX2 / NEON). Other 64-bit architectures build on the scalar engine (the
# warning below says so); the lock-free aligned 64-bit atomics that the STAGED / QUARANTINE sources
# need are checked by a static_assert in common's staging ring, a property test rather than a
# processor-name match.

INCLUDE ( CheckCXXSourceCompiles )

SET ( CMAKE_REQUIRED_FLAGS "-mavx2" )
CHECK_CXX_SOURCE_COMPILES (
	"#include <immintrin.h>
	 int main() { __m256i x = _mm256_set1_epi64x(1); return (int)_mm256_extract_epi64(x, 0); }"
	HAP_HAS_AVX2 )
UNSET ( CMAKE_REQUIRED_FLAGS )

CHECK_CXX_SOURCE_COMPILES (
	"#include <arm_neon.h>
	 int main() { uint64x2_t x = vdupq_n_u64(1); return (int)vgetq_lane_u64(x, 0); }"
	HAP_HAS_NEON )

# The bulk engine the producers fill with: native (the SIMD engine the probes allow, else the scalar
# engine), portable (the engine of standard C++, GXoshiro256ppLanes.hpp, compiled with -mavx2 where
# the probe allows it, so that the compiler may vectorize it as the SIMD engine is) or scalar. The
# choice exists so that the engines can be measured against each other (GHapBenchmark).
SET ( HAP_BULK_ENGINE "native" CACHE STRING "The bulk engine of hap's producers: native, portable or scalar" )
SET_PROPERTY ( CACHE HAP_BULK_ENGINE PROPERTY STRINGS native portable scalar )
IF ( NOT HAP_BULK_ENGINE MATCHES "^(native|portable|scalar)$" )
	MESSAGE ( FATAL_ERROR "HAP_BULK_ENGINE is '${HAP_BULK_ENGINE}'; it must be native, portable or scalar" )
ENDIF ()

IF ( HAP_BULK_ENGINE STREQUAL "portable" )
	IF ( HAP_HAS_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" )
		TARGET_COMPILE_OPTIONS ( ${HAP_LIBNAME} PRIVATE -mavx2 )
	ENDIF ()
	TARGET_COMPILE_DEFINITIONS ( ${HAP_LIBNAME} PRIVATE HAP_PORTABLE_BACKEND=1 )
	MESSAGE ( STATUS "Hap: bulk-refill engine of standard C++ (HAP_BULK_ENGINE portable)" )
ELSEIF ( HAP_BULK_ENGINE STREQUAL "scalar" )
	MESSAGE ( STATUS "Hap: scalar xoshiro256++ refill (HAP_BULK_ENGINE scalar)" )
ELSEIF ( HAP_HAS_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" )
	TARGET_COMPILE_OPTIONS     ( ${HAP_LIBNAME} PRIVATE -mavx2 )
	TARGET_COMPILE_DEFINITIONS ( ${HAP_LIBNAME} PRIVATE HAP_AVX2_BACKEND=1 )
	MESSAGE ( STATUS "Hap: AVX2 SIMD bulk-refill backend enabled (x86_64)" )
ELSEIF ( HAP_HAS_NEON AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64" )
	TARGET_COMPILE_DEFINITIONS ( ${HAP_LIBNAME} PRIVATE HAP_NEON_BACKEND=1 )
	MESSAGE ( STATUS "Hap: NEON SIMD bulk-refill backend enabled (AArch64)" )
ELSE ()
	# No SIMD backend for this build: either an x86-64 compiler that cannot generate AVX2 code
	# (NEON is baseline-mandatory on AArch64, so it is not that), or an architecture other than
	# x86-64 / AArch64 (only those two have a SIMD backend). Warn and fall back to the scalar engine
	# (not an error: it is a full replacement, only slower), so a non-SIMD build is never silent.
	MESSAGE ( WARNING
		"Hap: no SIMD bulk-refill backend for this build -- falling back to the slower scalar "
		"xoshiro256++ refill. On x86-64 this means the compiler cannot generate AVX2 code; on "
		"other architectures it is expected." )
ENDIF ()

################################################################################
# Install the library and register it in the GenevaTargets export set, so that
# the exported package config resolves gemfony-hap for whatever links it.
INSTALL ( TARGETS ${HAP_LIBNAME} EXPORT GenevaTargets DESTINATION ${INSTALL_PREFIX_LIBS} )
