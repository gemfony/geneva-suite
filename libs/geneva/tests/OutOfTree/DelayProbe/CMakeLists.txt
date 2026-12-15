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

# An out-of-tree program against an INSTALLED Geneva: a user's overhead measurement with the
# GDelayIndividual that libgemfony-geneva carries, its mutation configured in code. The installed
# package check (CMakeModules/CheckInstalledPackage.cmake) configures it standalone, with
# CMAKE_PREFIX_PATH naming the installation, builds it and runs it for two iterations with the
# local consumer and, when Geneva has the MPI consumer, with mpirun.

cmake_minimum_required(VERSION 4.0)
project(GenevaDelayProbe CXX)

find_package(Geneva CONFIG REQUIRED)

add_executable(GenevaDelayProbe GenevaDelayProbe.cpp)
target_link_libraries(GenevaDelayProbe PRIVATE Geneva::geneva)
