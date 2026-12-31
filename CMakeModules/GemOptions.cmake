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
# The switches of the build, each declared once, with its help and its default. The defaults are those
# of scripts/genevaConfig.gcfg, so that a direct cmake call builds what build.sh builds without a .gcfg
# (test DirectConfigureAsDefaultConfig compares them). Coverage, the sanitizers and the fuzz tests are
# declared in GemInstrumentation.cmake, next to what they do; the build type is CMAKE_BUILD_TYPE, Debug
# by default (IdentifySystemParameters.cmake).
#
# Included first, right after PROJECT(). GEM_STDLIB takes effect here: its flag stands on the command line
# of everything that follows.
#
################################################################################

GEM_NEEDS(PROJECT_NAME "PROJECT()")

option(GEM_BUILD_TESTS "Build the tests" ON)
option(GEM_BUILD_EXAMPLES "Build the examples" ON)
option(GEM_BUILD_BENCHMARKS "Build the benchmarks" ON)
# The MPI consumer: auto (the default; built when it can be, see GemMpi.cmake),
# on (required) or off
set(GEM_BUILD_WITH_MPI_CONSUMER "auto" CACHE STRING "Build the MPI consumer (the 'mpi' mnemonic): auto|on|off")
set_property(CACHE GEM_BUILD_WITH_MPI_CONSUMER PROPERTY STRINGS auto on off)
# The installation: below CMAKE_INSTALL_PREFIX, /opt/geneva unless one is given, with paths relative
# to it, so that it can be moved; or, when all four INSTALL_PREFIX_* are given, in these absolute
# directories (GemInstallLayout.cmake).
IF(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
	SET(CMAKE_INSTALL_PREFIX /opt/geneva CACHE PATH "Where Geneva is installed" FORCE)
ENDIF()
SET(INSTALL_PREFIX_INCLUDES "" CACHE PATH "With the other INSTALL_PREFIX_*: the directory of the headers")
SET(INSTALL_PREFIX_LIBS "" CACHE PATH "With the other INSTALL_PREFIX_*: the directory of the libraries")
SET(INSTALL_PREFIX_DOCS "" CACHE PATH "With the other INSTALL_PREFIX_*: the directory of the documentation")
SET(INSTALL_PREFIX_DATA "" CACHE PATH "With the other INSTALL_PREFIX_*: the directory of the other files")

# Set ON to skip all CUDA compilation regardless of whether nvcc is present.
# Overrides GEM_USE_CUDA_RNG, CUDA_NVCC, and CUDA_ROOT.  Useful when a
# system CUDA installation is broken or incompatible (e.g. CUDA 13.1 + glibc 2.39).
option(GEM_SKIP_CUDA "Disable all CUDA compilation" OFF)

# By default Geneva only enables CUDA-dependent code when the build host's GPU driver actually
# supports the required CUDA version (see GEM_MIN_CUDA_VERSION, GemRequirements.cmake) -- a 13.3 toolkit paired with
# an older driver compiles but fails at runtime in the NVRTC/PTX JIT, so that combination is
# auto-disabled. Set GEM_FORCE_CUDA=ON to bypass the DEVICE check and build CUDA code whenever a
# sufficiently new toolkit is present, regardless of the build host's driver -- intended for build
# farms / CI where the machine that builds Geneva is not the machine that runs it. The toolkit-version
# requirement is NOT bypassed. (gcfg: FORCECUDA.)
option(GEM_FORCE_CUDA "Enable CUDA code on a new-enough toolkit even if the build host's driver cannot be confirmed to support it" OFF)

# Tri-state opt-in for the Hap CUDA RNG backend: auto|on|off (0/1 are accepted as well).
#   auto -> use CUDA when a toolkit is present (and GEM_SKIP_CUDA is OFF), else the SIMD/CPU engine
#   on   -> require CUDA (FATAL_ERROR if no toolkit / SKIPALLCUDA)
#   off  -> never use CUDA for the RNG
# Resolved in GemCuda.cmake into the normal boolean GEM_USE_CUDA_RNG_ENABLED used downstream.
set(GEM_USE_CUDA_RNG "auto" CACHE STRING "Use CUDA for RNG in Hap: auto|on|off")
set_property(CACHE GEM_USE_CUDA_RNG PROPERTY STRINGS auto on off)

# Tri-state opt-in for the CUDA backend of the batch consumer, built INTO the courtier library:
# auto|on|off (0/1 are accepted as well). The batch consumer ("batch") and its other backends are
# always built; when this is enabled the courtier library also carries the CUDA (NVRTC + driver API)
# backend, registered as "cuda"; when disabled no CUDA code is compiled into courtier and "cuda" is
# not a registered backend (the GPU examples and the GPU benchmark are skipped too). Independent of
# GEM_USE_CUDA_RNG (a separate Hap feature); honours GEM_SKIP_CUDA, which forces the backend off.
#   auto -> build the backend when a CUDA toolkit is present (and GEM_SKIP_CUDA is OFF), else off
#   on   -> require CUDA (FATAL_ERROR if no toolkit / SKIPALLCUDA)
#   off  -> never build the CUDA backend
# Resolved in GemCuda.cmake into the normal boolean GEM_CUDA_BACKEND_ENABLED used downstream.
set(GEM_BUILD_WITH_CUDA_BACKEND "auto" CACHE STRING "Build the CUDA backend of the batch consumer into courtier (backend 'cuda'): auto|on|off")
set_property(CACHE GEM_BUILD_WITH_CUDA_BACKEND PROPERTY STRINGS auto on off)

# Whether to build the MQTT transport (GMqttConsumerT, the "mqtt" consumer mnemonic) into courtier: on
# (the default) or off. It needs Boost.MQTT5, part of Boost since 1.88 and so of every Boost Geneva
# accepts; a Boost without it, or another value than on/off, stops the configure (CommonGemBuild.cmake,
# once Boost is found, which also sets GEM_MQTT_CONSUMER_ENABLED).
option(GEM_BUILD_WITH_MQTT_CONSUMER "Build the MQTT transport into courtier and expose the 'mqtt' mnemonic" ON)

# The C++ standard library (genevaConfig.gcfg: STDLIB): empty for the compiler's own (libstdc++ on
# Linux), or libc++, LLVM's, with clang only. Every library, program and module of the build is compiled
# and linked against it, and a program of a user against an installed Geneva as well (weft's interface,
# libs/weft/src/CMakeLists.txt). Boost and, for the tests, Catch2 must be compiled against the same
# libc++ (INSTALL, "Building against libc++ on Linux").
set(GEM_STDLIB "" CACHE STRING "The C++ standard library: empty (the compiler's own) or libc++")
set_property(CACHE GEM_STDLIB PROPERTY STRINGS "" libc++)
IF(GEM_STDLIB STREQUAL "libc++")
	IF(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		MESSAGE(FATAL_ERROR "GEM_STDLIB=libc++ (genevaConfig.gcfg: STDLIB) needs clang; the C++ compiler "
			"is ${CMAKE_CXX_COMPILER_ID}. Choose COMPILER=\"clang\" in genevaConfig.gcfg.")
	ENDIF()
	MESSAGE(STATUS "Building against libc++: Boost and Catch2 must be compiled against the same libc++, "
		"or the programs do not link or fail at run time (INSTALL, \"Building against libc++ on Linux\")")
	# nvcc compiles host code with its host compiler and libstdc++, which cannot join a libc++ build
	IF(NOT GEM_SKIP_CUDA)
		MESSAGE(STATUS "Building against libc++: no CUDA code is built (as with GEM_SKIP_CUDA)")
		SET(GEM_SKIP_CUDA ON)
	ENDIF()
	# On the compile and on the link line of every C++ target and check; a link of C stays as it is
	STRING(APPEND CMAKE_CXX_FLAGS " -stdlib=libc++")
ELSEIF(NOT GEM_STDLIB STREQUAL "")
	MESSAGE(FATAL_ERROR "GEM_STDLIB (genevaConfig.gcfg: STDLIB) is empty or libc++, not '${GEM_STDLIB}'")
ENDIF()
# Whether the build uses libc++, chosen here or by flags of its own (CMAKE_CXX_FLAGS); see
# libs/common/src/CMakeLists.txt for what depends on it
INCLUDE(CheckCXXSourceCompiles)
CHECK_CXX_SOURCE_COMPILES("#include <version>\n#ifndef _LIBCPP_VERSION\n#error not libc++\n#endif\nint main() {}"
	GEM_STDLIB_IS_LIBCXX)

# Selects the source the default Gem::Hap::GRandom proxy draws from (compile-time only -- exactly
# one backend exists in a given build):
#   queue      -> the central factory package queue (the default; producers may bulk-fill via cuRAND/SIMD)
#   local      -> a per-proxy engine seeded by the factory (CPU-only, contention-free fallback)
#   staged     -> chunks from a shared, bulk-filled staging pool into a per-proxy double buffer
#   quarantine -> read in place from N rotating, bulk-filled pools (benign-race, aligned-64-bit)
# Every other source remains usable explicitly via GRandomT<RandomSource::...>; this only
# picks what the GRandom alias maps to.
set(HAP_RANDOM_SOURCE "queue" CACHE STRING "Source for the default Gem::Hap::GRandom proxy: queue|local|staged|quarantine")
set_property(CACHE HAP_RANDOM_SOURCE PROPERTY STRINGS queue local staged quarantine)
if(NOT HAP_RANDOM_SOURCE MATCHES "^(queue|local|staged|quarantine)$")
	message(FATAL_ERROR "HAP_RANDOM_SOURCE must be one of queue|local|staged|quarantine (got '${HAP_RANDOM_SOURCE}').")
endif()
# The compile definition that makes <hap/GRandomT.hpp> pick the source; none for queue, the header's
# default. Every consumer of hap must see the same one (else GRandom differs between the library
# and the program): hap's PUBLIC compile definition (libs/hap/src/CMakeLists.txt), which the
# exported Geneva::hap carries too.
set(GEM_HAP_PUBLIC_DEFINE "")
if(NOT HAP_RANDOM_SOURCE STREQUAL "queue")
	string(TOUPPER "HAP_DEFAULT_SOURCE_${HAP_RANDOM_SOURCE}=1" GEM_HAP_PUBLIC_DEFINE)
endif()

# gem_resolve_tristate(<in_var> <out_var> <available> <why_not>): resolves the auto|on|off
# cache STRING <in_var> (1/TRUE/YES/ON and 0/FALSE/NO/OFF/empty are taken as on and off as well)
# into the normal boolean <out_var>. <available> says whether the feature can be built; <why_not>
# says why not, for the messages: on without it stops the configure, auto without it says so in a
# STATUS line, any other value stops the configure.
function(gem_resolve_tristate in_var out_var available why_not)
    string(TOUPPER "${${in_var}}" _v)
    if(_v MATCHES "^(1|TRUE|YES|ON)$")
        set(_v "ON")
    elseif(_v STREQUAL "" OR _v MATCHES "^(0|FALSE|NO|OFF)$")
        set(_v "OFF")
    endif()
    if(_v STREQUAL "ON")
        if(NOT ${available})
            message(FATAL_ERROR "${in_var}=on, but ${why_not}; set ${in_var}=auto|off otherwise")
        endif()
        set(${out_var} TRUE PARENT_SCOPE)
    elseif(_v STREQUAL "AUTO")
        if(${available})
            set(${out_var} TRUE PARENT_SCOPE)
        else()
            message(STATUS "${in_var}=auto: not built, ${why_not}")
            set(${out_var} FALSE PARENT_SCOPE)
        endif()
    elseif(_v STREQUAL "OFF")
        set(${out_var} FALSE PARENT_SCOPE)
    else()
        message(FATAL_ERROR "${in_var} must be auto|on|off, got '${${in_var}}'")
    endif()
endfunction()
