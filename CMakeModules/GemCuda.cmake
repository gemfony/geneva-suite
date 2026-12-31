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
# CUDA: whether it is there and usable, and what of the build uses it. Included after GemOptions and
# GemInstrumentation, which may switch it off (GEM_SKIP_CUDA).
#
################################################################################

GEM_NEEDS(GEM_HAP_PUBLIC_DEFINE GemOptions)
GEM_NEEDS(GEM_SANITIZER GemInstrumentation)

# Probe for an optional CUDA toolchain.  If nvcc is found, CUDA examples and
# benchmarks are added to the build automatically; if not, the rest of the
# build proceeds as pure C++.  GEM_USE_CUDA_RNG remains a separate opt-in
# flag (see genevaConfig.gcfg) because enabling it makes the Hap library
# depend on the CUDA runtime, reducing portability of programs linked with it.

# Detect the maximum CUDA version supported by the build host's installed GPU DRIVER (NOT the toolkit).
# Sets <out_var> to "MAJOR.MINOR" (e.g. 13.3) in the parent scope, or "" if it cannot be determined
# (no driver / no GPU / query failed). Tries nvidia-smi first (fast, no compile); if that yields
# nothing, falls back to a cuDriverGetVersion() probe via try_run (authoritative, and the durable path
# once nvidia-smi's deprecated "CUDA Version" field is removed in CUDA 14). Must be called AFTER
# find_package(CUDAToolkit) so the CUDA::cuda_driver target exists for the fallback.
function(_gem_detect_driver_cuda_version out_var)
    set(_ver "")

    if(GEM_NVIDIA_SMI)
        execute_process(
            COMMAND "${GEM_NVIDIA_SMI}" -q
            OUTPUT_VARIABLE _smi_out
            ERROR_QUIET
            RESULT_VARIABLE _smi_res)
        if(_smi_res EQUAL 0)
            string(REGEX MATCH "CUDA Version[ \t]*:[ \t]*([0-9]+\\.[0-9]+)" _m "${_smi_out}")
            if(CMAKE_MATCH_1)
                set(_ver "${CMAKE_MATCH_1}")
            endif()
        endif()
    endif()

    if((NOT _ver) AND TARGET CUDA::cuda_driver)
        try_run(_run_res _comp_res
            SOURCE_FROM_CONTENT gem_cuda_driver_probe.cpp
            "#include <cuda.h>\n#include <cstdio>\n\
int main(){int v=0; if(cuInit(0)!=CUDA_SUCCESS) return 2;\
 if(cuDriverGetVersion(&v)!=CUDA_SUCCESS) return 3;\
 std::printf(\"%d.%d\\n\", v/1000, (v%1000)/10); return 0;}\n"
            LINK_LIBRARIES CUDA::cuda_driver
            RUN_OUTPUT_VARIABLE _run_out)
        if(_comp_res AND (_run_res EQUAL 0))
            string(STRIP "${_run_out}" _run_out)
            if(_run_out MATCHES "^[0-9]+\\.[0-9]+$")
                set(_ver "${_run_out}")
            endif()
        endif()
    endif()

    set(${out_var} "${_ver}" PARENT_SCOPE)
endfunction()

if(NOT GEM_SKIP_CUDA)
    # If only CMAKE_CUDA_COMPILER was supplied (e.g. by build.sh), derive CUDAToolkit_ROOT from it so that
    # find_package(CUDAToolkit) locates the matching headers and libraries. Assumes the standard NVIDIA
    # layout: <root>/bin/nvcc. A repeated configure, which finds in the cache the compiler that
    # check_language found, knows its toolkit already (CUDAToolkit_BIN_DIR); NOTFOUND, the entry of a host
    # without CUDA, names none.
    if(CMAKE_CUDA_COMPILER AND NOT DEFINED CUDAToolkit_ROOT AND NOT DEFINED CUDAToolkit_BIN_DIR)
        cmake_path(GET CMAKE_CUDA_COMPILER PARENT_PATH _gem_cuda_root)
        cmake_path(GET _gem_cuda_root PARENT_PATH _gem_cuda_root)
        set(CUDAToolkit_ROOT "${_gem_cuda_root}"
            CACHE PATH "CUDA toolkit root (derived from CMAKE_CUDA_COMPILER)")
    endif()

    include(CheckLanguage)
    check_language(CUDA)
    if(CMAKE_CUDA_COMPILER)
        # A CUDA toolkit is present. Before enabling the language, decide whether CUDA-dependent code is
        # actually BUILDABLE and RUNNABLE on this host: (1) the toolkit must be >= GEM_MIN_CUDA_VERSION,
        # and (2) unless GEM_FORCE_CUDA is set, the build host's GPU driver must support that CUDA
        # version too (a new toolkit on an older driver compiles fine but fails at runtime in the
        # NVRTC/PTX JIT with CUDA_ERROR_UNSUPPORTED_PTX_VERSION). If either check fails we AUTO-DISABLE
        # CUDA -- the rest of Geneva still builds -- and say so loudly, so the outcome is never silent.
        find_package(CUDAToolkit REQUIRED)
        find_program(GEM_NVIDIA_SMI nvidia-smi)

        set(_gem_cuda_ok TRUE)
        set(_gem_cuda_disable_reason "")

        # (1) Toolkit-version gate.
        if(CUDAToolkit_VERSION VERSION_LESS GEM_MIN_CUDA_VERSION)
            set(_gem_cuda_ok FALSE)
            set(_gem_cuda_disable_reason
                "the CUDA toolkit is ${CUDAToolkit_VERSION} (< required ${GEM_MIN_CUDA_VERSION})")
        endif()

        # (2) Device/driver-capability gate (bypassed by GEM_FORCE_CUDA).
        set(_gem_driver_cuda "")
        if(_gem_cuda_ok AND NOT GEM_FORCE_CUDA)
            _gem_detect_driver_cuda_version(_gem_driver_cuda)
            if(NOT _gem_driver_cuda)
                set(_gem_cuda_ok FALSE)
                set(_gem_cuda_disable_reason
                    "no CUDA-capable GPU/driver could be detected on the build host")
            elseif(_gem_driver_cuda VERSION_LESS GEM_MIN_CUDA_VERSION)
                set(_gem_cuda_ok FALSE)
                set(_gem_cuda_disable_reason
                    "the GPU driver supports only CUDA ${_gem_driver_cuda} (< required ${GEM_MIN_CUDA_VERSION})")
            endif()
        endif()

        if(_gem_cuda_ok)
            enable_language(CUDA)
            if(GEM_FORCE_CUDA)
                message(STATUS "CUDA ${CUDAToolkit_VERSION} enabled (GEM_FORCE_CUDA=ON — build-host driver check bypassed)")
            else()
                message(STATUS "CUDA ${CUDAToolkit_VERSION} enabled — toolkit and GPU driver (supports CUDA ${_gem_driver_cuda}) are both >= ${GEM_MIN_CUDA_VERSION}")
            endif()
            message(STATUS "  Toolkit root: ${CUDAToolkit_ROOT}")
        else()
            # AUTO-DISABLE: behave exactly as if no CUDA toolkit were present, so every downstream gate
            # (CUDA RNG, CUDA backend, CUDA examples/benchmark) uniformly turns off. We deliberately do
            # NOT enable_language(CUDA); clearing CMAKE_CUDA_COMPILER makes _gem_cuda_available FALSE.
            set(GEM_CUDA_AUTODISABLED TRUE)
            set(GEM_CUDA_DISABLE_REASON "${_gem_cuda_disable_reason}")
            unset(CMAKE_CUDA_COMPILER)
            unset(CMAKE_CUDA_COMPILER CACHE)
            message(WARNING
                "CUDA-dependent code DISABLED: ${_gem_cuda_disable_reason}.\n"
                "  All non-CUDA parts of Geneva still build; the CUDA examples/benchmark, the CUDA RNG "
                "backend and the batch consumer's CUDA backend ('cuda') are skipped.\n"
                "  To enable CUDA, install a toolkit AND GPU driver that both support CUDA "
                ">= ${GEM_MIN_CUDA_VERSION}. If the build host's driver differs from the deploy "
                "machine (build farm / CI), set -DGEM_FORCE_CUDA=ON (gcfg FORCECUDA=1) to build CUDA "
                "code anyway.")
        endif()
    else()
        message(STATUS "CUDA not found — building without CUDA examples and benchmarks")
    endif()
else()
    message(STATUS "CUDA disabled (GEM_SKIP_CUDA=ON) — skipping all CUDA compilation")
endif()

# The two tri-state CUDA opt-ins (GEM_USE_CUDA_RNG, GEM_BUILD_WITH_CUDA_BACKEND) resolved into the normal
# booleans the directories of hap, courtier and geneva read, GEM_USE_CUDA_RNG_ENABLED and
# GEM_CUDA_BACKEND_ENABLED (gem_resolve_tristate, GemOptions.cmake). Both are built where a usable toolkit
# was detected above and not skipped.
set(_gem_cuda_available FALSE)
if((NOT GEM_SKIP_CUDA) AND CMAKE_CUDA_COMPILER)
    set(_gem_cuda_available TRUE)
endif()

# The CUDA features: GEM_SKIP_CUDA switches them off before anything else (with a warning for on)
function(_gem_resolve_cuda_tristate in_var out_var)
    if(GEM_SKIP_CUDA)
        string(TOUPPER "${${in_var}}" _v)
        if(_v MATCHES "^(1|TRUE|YES|ON)$")
            message(WARNING "${in_var}=on but GEM_SKIP_CUDA=ON overrides it — ${in_var} disabled")
        endif()
        set(${out_var} FALSE PARENT_SCOPE)
        return()
    endif()
    if(GEM_CUDA_AUTODISABLED)
        string(CONCAT _why "CUDA was auto-disabled: ${GEM_CUDA_DISABLE_REASON} (fix the toolkit/driver "
            "to CUDA >= ${GEM_MIN_CUDA_VERSION}, or set GEM_FORCE_CUDA=ON)")
    else()
        set(_why "no CUDA toolkit was found")
    endif()
    gem_resolve_tristate(${in_var} _resolved _gem_cuda_available "${_why}")
    set(${out_var} ${_resolved} PARENT_SCOPE)
endfunction()

_gem_resolve_cuda_tristate(GEM_USE_CUDA_RNG GEM_USE_CUDA_RNG_ENABLED)
_gem_resolve_cuda_tristate(GEM_BUILD_WITH_CUDA_BACKEND GEM_CUDA_BACKEND_ENABLED)

# Unified, no-surprise configure summary for the CUDA/GPU features.
if(_gem_cuda_available)
    set(_gem_cuda_summary "found ${CMAKE_CUDA_COMPILER_VERSION}")
elseif(GEM_SKIP_CUDA)
    set(_gem_cuda_summary "skipped (SKIPALLCUDA)")
elseif(GEM_CUDA_AUTODISABLED)
    set(_gem_cuda_summary "auto-disabled (${GEM_CUDA_DISABLE_REASON})")
else()
    set(_gem_cuda_summary "not found")
endif()
if(GEM_SKIP_CUDA)
    set(_gem_skip_summary "on")
else()
    set(_gem_skip_summary "off")
endif()
if(GEM_USE_CUDA_RNG_ENABLED)
    set(_gem_rng_summary "CUDA")
else()
    set(_gem_rng_summary "SIMD-or-CPU")
endif()
if(GEM_CUDA_BACKEND_ENABLED)
    set(_gem_cuda_backend_summary "on")
else()
    set(_gem_cuda_backend_summary "off")
endif()
message(STATUS "Geneva GPU/CUDA: SKIPALLCUDA=${_gem_skip_summary}  CUDA-toolkit=${_gem_cuda_summary}")
message(STATUS "  Hap-RNG(USECUDARNG=${GEM_USE_CUDA_RNG}) -> ${_gem_rng_summary}   CUDA-backend(BUILDCUDABACKEND=${GEM_BUILD_WITH_CUDA_BACKEND}) -> ${_gem_cuda_backend_summary}")

# Whether this host has a CUDA device at configure time: nvidia-smi lists one, or the driver counts one.
# The second question is asked when the first gives nothing, since nvidia-smi fails after an update of
# the driver until the next start of the host, while CUDA goes on working. Tests that need a device are
# registered only then (GEM_CUDA_DEVICE_FOUND); the condition is detected here, once.
set(GEM_CUDA_DEVICE_FOUND OFF)
if(_gem_cuda_available AND GEM_NVIDIA_SMI)
    execute_process(COMMAND ${GEM_NVIDIA_SMI} -L OUTPUT_VARIABLE _gem_devices
        RESULT_VARIABLE _gem_rc ERROR_QUIET)
    if(_gem_rc EQUAL 0 AND _gem_devices MATCHES "GPU [0-9]+:")
        set(GEM_CUDA_DEVICE_FOUND ON)
    endif()
endif()
if(_gem_cuda_available AND NOT GEM_CUDA_DEVICE_FOUND AND TARGET CUDA::cuda_driver)
    try_run(_gem_device_probe_rc _gem_device_probe_compiled
        SOURCE_FROM_CONTENT gem_cuda_device_probe.cpp
        "#include <cuda.h>\nint main(){int n=0;\
 return cuInit(0)==CUDA_SUCCESS && cuDeviceGetCount(&n)==CUDA_SUCCESS && n>0 ? 0 : 1;}\n"
        NO_CACHE # a later configure asks again
        LINK_LIBRARIES CUDA::cuda_driver)
    if(_gem_device_probe_compiled AND _gem_device_probe_rc EQUAL 0)
        set(GEM_CUDA_DEVICE_FOUND ON)
    endif()
endif()
message(STATUS "  CUDA device on this host: ${GEM_CUDA_DEVICE_FOUND}")
