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

# Evaluation on the GPU through courtier's batch consumer and its CUDA backend. The topic is added only
# when that backend is built (GEM_CUDA_BACKEND_ENABLED, ../CMakeLists.txt). The kernels are compiled at run time (NVRTC), so
# the examples need no CUDA language at build time; cuda-worker also needs libpng and skips itself
# without it. The order of reading is in README.

ADD_SUBDIRECTORY( cuda-worker )
ADD_SUBDIRECTORY( function-gpu )
ADD_SUBDIRECTORY( loadable-gpu )
