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

# Example function-gpu -- a stock GFunctionIndividual (the standard benchmark-function individual)
# evaluated on the GPU purely by selecting "--consumer batch" (with the backend "cuda"). It
# demonstrates the store-based batch path for an ORDINARY library individual: the problem contributes
# only a marshaller (deriving Gem::Geneva::GGenomeMarshallerT) and GOptimizer builds the generic batch
# consumer around it. Like example cuda-worker it needs the CUDA backend, so it is built only when
# that backend is (GEM_BUILD_WITH_CUDA_BACKEND -- see geneva/examples/CMakeLists.txt). The kernel is
# runtime-compiled by NVRTC, so no CUDA language is enabled at build time -- it builds with an
# ordinary C++ toolchain.

# config/config-overrides.json: consumer=batch and the CUDA backend's kernel path
GEM_ADD_PROGRAM(GFunctionGPU LIBRARY geneva SOURCES GFunctionGPUMain.cpp GFunctionGPUMarshaller.hpp
	INDIVIDUALS GFunctionIndividual INSTALL examples/GFunctionGPU CONFIGS)
TARGET_INCLUDE_DIRECTORIES ( GFunctionGPU PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} )

# Runtime asset: the kernel, source that the program compiles at run time. The benchmark
# GCUDAOptBenchmark uses it and GFunctionGPUMarshaller.hpp from here as well.
GEM_STAGE_KERNELS ( GFunctionGPU ${CMAKE_CURRENT_SOURCE_DIR}/kernels )

# The adaption file shipped for GFunctionIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual )

# An invalid key in the program's own configuration file, which it reads before the launcher starts,
# ends it with the message and the exit code of the fatal report, not with an abort
SET ( _invalid_dir ${CMAKE_CURRENT_BINARY_DIR}/invalid-config )
FILE ( WRITE ${_invalid_dir}/config/GFunctionGPUGeneral.json "{ \"no_such_key\": { \"value\": 1 } }\n" )
SET_PROPERTY ( GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS
	${_invalid_dir}/config/GFunctionGPUGeneral.json )
GEM_REGISTER_TEST(GFunctionGPU_InvalidConfig LIBRARY geneva KIND example SIZE S
	WORKING_DIRECTORY ${_invalid_dir}
	PROPERTIES PASS_REGULAR_EXPRESSION "no_such_key.*ends with the exit code 1"
	COMMAND GFunctionGPU)

# End-to-end test on the GPU: registered only where this host has a CUDA device at configure time
# (GEM_CUDA_DEVICE_FOUND), as the example evaluates on it. The result is checked: one of 3 runs ends
# with a best result of at most 1e-2 on a parabola with its minimum 0, on the cuda backend.
IF ( GEM_CUDA_DEVICE_FOUND )
	GEM_ADD_BEST_OF_TEST(NAME GFunctionGPU SIZE S ATTEMPTS 3 BEST_BELOW 1e-2
		EXPECT "using the 'cuda' backend"
		COMMAND GFunctionGPU -a "ea(adaption=GFunctionIndividual.json)")
ELSE ()
	MESSAGE ( STATUS "Example function-gpu (GFunctionGPU): no CUDA device found on this host (nvidia-smi -L) -- its "
		"end-to-end test is not registered" )
ENDIF ()

INSTALL ( DIRECTORY kernels
	DESTINATION ${INSTALL_PREFIX_DATA}/examples/GFunctionGPU )
