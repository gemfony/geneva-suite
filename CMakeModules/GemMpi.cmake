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
# MPI: whether the MPI consumer is built. Included after GemOptions and GemInstrumentation (a sanitizer
# build excludes MPI).
#
################################################################################

GEM_NEEDS(GEM_HAP_PUBLIC_DEFINE GemOptions)
GEM_NEEDS(GEM_SANITIZER GemInstrumentation)

# The MPI consumer (GEM_BUILD_WITH_MPI_CONSUMER) resolved into GEM_MPI_CONSUMER_ENABLED, which every
# part of the build reads. It can be built when MPI for C++ is found and, with tests, its launcher
# (MPIEXEC_EXECUTABLE, which FindMPI does not require but which runs the MPI tests and examples: a
# test registered without it would run MPIEXEC_EXECUTABLE-NOTFOUND), and not in a sanitizer build
# (MPI internals flood ThreadSanitizer). So "auto" without a launcher builds no MPI consumer at all
# rather than one whose tests cannot run, and says why.
set(_gem_mpi_available FALSE)
set(_gem_mpi_why "")
string(TOUPPER "${GEM_BUILD_WITH_MPI_CONSUMER}" _gem_mpi_choice)
if(NOT GEM_SANITIZER STREQUAL "none")
    set(_gem_mpi_why "a sanitizer build (GEM_SANITIZER=${GEM_SANITIZER}) excludes MPI")
elseif(NOT _gem_mpi_choice MATCHES "^(0|FALSE|NO|OFF)$")
    find_package(MPI QUIET COMPONENTS CXX)
    if(NOT MPI_CXX_FOUND)
        set(_gem_mpi_why "no MPI for C++ was found (Debian/Ubuntu: libopenmpi-dev openmpi-bin; MPI_HOME names another)")
    elseif(GEM_BUILD_TESTS AND NOT MPIEXEC_EXECUTABLE)
        set(_gem_mpi_why "its tests need an MPI launcher (mpiexec), which was not found (Debian/Ubuntu: openmpi-bin; -DMPIEXEC_EXECUTABLE=<path> names one)")
    else()
        set(_gem_mpi_available TRUE)
    endif()
endif()
gem_resolve_tristate(GEM_BUILD_WITH_MPI_CONSUMER GEM_MPI_CONSUMER_ENABLED
    _gem_mpi_available "${_gem_mpi_why}")
