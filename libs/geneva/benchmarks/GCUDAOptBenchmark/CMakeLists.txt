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

# Multi-algorithm GPU optimisation benchmark. It is evaluated through the SAME batch consumer and CUDA
# backend (folded into gemfony-courtier when GEM_BUILD_WITH_CUDA_BACKEND is ON) that example
# cuda-worker uses -- a whole population scored in one bulk,
# runtime-compiled kernel launch. The kernel (kernels/function_eval.cu via NVRTC) and the marshaller are
# those of the example function-gpu, which evaluates the same individual, GFunctionIndividual. The kernel
# is loaded at run time, so this target does not enable the CUDA language at build time: it builds
# with an ordinary C++ toolchain.

# Only its source files are used, so the benchmark is built without the examples as well
SET ( FUNCTION_GPU_DIR ${PROJECT_SOURCE_DIR}/libs/geneva/examples/05-gpu/function-gpu )

# config/config-overrides.json: the batch consumer's CUDA backend and kernel path
GEM_ADD_PROGRAM(GCUDAOptBenchmark LIBRARY geneva
	SOURCES GCUDAOptBenchmarkMain.cpp GAlgorithmBenchmarkRunner.cpp GAlgorithmBenchmarkRunner.hpp
		GBenchmarkResultWriter.cpp GBenchmarkResultWriter.hpp GBenchmarkRunResult.hpp
	INDIVIDUALS GFunctionIndividual INSTALL benchmarks/GCUDAOptBenchmark CONFIGS)

TARGET_INCLUDE_DIRECTORIES ( GCUDAOptBenchmark PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${FUNCTION_GPU_DIR} )

# Runtime asset: the kernel, source that the program compiles at run time
GEM_STAGE_KERNELS ( GCUDAOptBenchmark ${FUNCTION_GPU_DIR}/kernels )

# The adaption file shipped for GFunctionIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual ${INSTALL_PREFIX_DATA}/benchmarks/GCUDAOptBenchmark )

# The benchmark with its shipped configuration: 30 runs of each of three algorithms on the GPU, 3 s in
# Release and 29 s in Debug on the development host. This directory exists only in a build with the CUDA
# backend.
GEM_REGISTER_TEST(GCUDAOptBenchmark LIBRARY geneva KIND benchmark SIZE L)

# The check of the runner's result: a short run on the default (CPU) consumer, no GPU needed.
IF (GEM_BUILD_TESTS)
	GEM_ADD_PROGRAM(GAlgorithmBenchmarkRunnerTests LIBRARY geneva
		SOURCES GAlgorithmBenchmarkRunnerTests.cpp GAlgorithmBenchmarkRunner.cpp
		INDIVIDUALS GFunctionIndividual LIBRARIES Catch2::Catch2WithMain)
	TARGET_INCLUDE_DIRECTORIES(GAlgorithmBenchmarkRunnerTests PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR} ${FUNCTION_GPU_DIR})
	TARGET_COMPILE_DEFINITIONS(GAlgorithmBenchmarkRunnerTests PRIVATE
		GEM_FUNCTION_KERNEL="${FUNCTION_GPU_DIR}/kernels/function_eval.cu")
	FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/check-runner)
	GEM_REGISTER_TEST(GAlgorithmBenchmarkRunnerTests LIBRARY geneva KIND benchmark SIZE S
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/check-runner
		COMMAND GAlgorithmBenchmarkRunnerTests "~[gpu]")
	# The kernel against the function on the CPU: only where this host has a CUDA device
	IF (GEM_CUDA_DEVICE_FOUND)
		GEM_REGISTER_TEST(GBenchmarkKernelTests LIBRARY geneva KIND benchmark SIZE S
			WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/check-runner
			COMMAND GAlgorithmBenchmarkRunnerTests "[gpu]")
	ENDIF ()
ENDIF ()

INSTALL ( DIRECTORY ${FUNCTION_GPU_DIR}/kernels
	DESTINATION ${INSTALL_PREFIX_DATA}/benchmarks/GCUDAOptBenchmark )
