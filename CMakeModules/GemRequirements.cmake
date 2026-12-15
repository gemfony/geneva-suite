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
# The minimum versions of what Geneva is built with, each written here only; every other place of
# the build reads them from here: the Boost search and the installed config package, the compiler
# check (IdentifySystemParameters.cmake), the CUDA detection (top-level CMakeLists.txt) and the
# header common/GGlobalDefines.hpp, generated from GGlobalDefines.hpp.in with the Boost floor.
# CMake's own minimum is the top-level CMakeLists.txt's cmake_minimum_required; the test drivers
# take it from there as CMAKE_MINIMUM_REQUIRED_VERSION.
################################################################################

# Boost, as major.minor
SET(GEM_MIN_BOOST_VERSION 1.90)
# The compilers: the GCC and Clang that Ubuntu 26.10, the recommended platform, ships. Both cover
# the C++23 library surface Geneva relies on.
SET(GEM_MIN_GCC_VERSION 15)
SET(GEM_MIN_CLANG_VERSION 22)
# CUDA, toolkit and device driver alike: the first CUDA Geneva supports (C++23 host code; see
# INSTALL). A cache entry, so that a build farm may name another one.
SET(GEM_MIN_CUDA_VERSION 13.3 CACHE STRING "The minimum CUDA version of toolkit and driver")

# The Boost floor in the encoding of BOOST_VERSION (1.90 -> 109000), for GGlobalDefines.hpp
STRING(REPLACE "." ";" _gem_boost_parts "${GEM_MIN_BOOST_VERSION}")
LIST(GET _gem_boost_parts 0 _gem_boost_major)
LIST(GET _gem_boost_parts 1 _gem_boost_minor)
MATH(EXPR GEM_MIN_BOOST_VERSION_NUMBER "${_gem_boost_major} * 100000 + ${_gem_boost_minor} * 100")
