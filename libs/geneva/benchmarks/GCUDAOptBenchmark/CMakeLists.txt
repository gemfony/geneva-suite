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

SET ( EXECUTABLENAME GCUDAOptBenchmark )
# Only its source files are used, so the benchmark is built without the examples as well
SET ( FUNCTION_GPU_DIR ${PROJECT_SOURCE_DIR}/libs/geneva/examples/05-gpu/function-gpu )

ADD_EXECUTABLE ( ${EXECUTABLENAME}
	GCUDAOptBenchmarkMain.cpp
	GAlgorithmBenchmarkRunner.cpp
	GBenchmarkResultWriter.cpp
)

TARGET_INCLUDE_DIRECTORIES ( ${EXECUTABLENAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${FUNCTION_GPU_DIR} )

# The Geneva libraries (the CUDA backend of the batch consumer + the libstdc++ ABI fix are folded
# into gemfony-courtier when GEM_BUILD_WITH_CUDA_BACKEND is ON -- required for this benchmark to be
# built at all, see geneva/benchmarks/CMakeLists.txt) and Boost.
SET ( LIBRARIES_TO_LINK
	${GENEVA_LIBRARIES}
	${Boost_LIBRARIES}
	# GFunctionIndividual is not in the geneva library; compiled in via its object library.
	GFunctionIndividual-obj
)

TARGET_LINK_LIBRARIES ( ${EXECUTABLENAME} PRIVATE ${LIBRARIES_TO_LINK} )

# CLion workaround: expose headers as a custom target so the IDE indexes them.
SET ( GBENCHMARK_HEADERS
	GBenchmarkRunResult.hpp
	GAlgorithmBenchmarkRunner.hpp
	GBenchmarkResultWriter.hpp
)
ADD_CUSTOM_TARGET ( CLION_GBENCHMARKCUDA_HEADERS SOURCES ${GBENCHMARK_HEADERS} )

# Runtime asset: the kernel, source that the program compiles at run time
GEM_STAGE_KERNELS ( ${EXECUTABLENAME} ${FUNCTION_GPU_DIR}/kernels )

# Materialize the configuration from code defaults at build time and overlay this benchmark's overrides
# (config/config-overrides.json: the batch consumer's CUDA backend and kernel path), then install it.
GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/benchmarks/${EXECUTABLENAME}/config )

# The adaption file shipped for GFunctionIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual ${INSTALL_PREFIX_DATA}/benchmarks/${EXECUTABLENAME} )

# A throughput-scale run: it repeats the same optimization on each available backend and compares them,
# so it takes minutes, not seconds -- 1372 s measured on the development host. Registered like every
# other test (this whole directory already exists only in a CUDA-backend build, which is the real,
# configure-time-detected dependency); what keeps it out of the development loop is its measured size
# (XL), not a flag.
#
# The TIMEOUT is ~3x that measurement: a wall-clock comparison of BACKENDS needs that margin, or a
# slower or busier machine, or one whose GPU is shared, trips the clock and reports a defect that
# is not there.
ADD_TEST ( ${EXECUTABLENAME} ${EXECUTABLENAME} )
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME} PROPERTIES LABELS "geneva;benchmark" TIMEOUT 4500 )
GEM_TEST_SIZE(${EXECUTABLENAME} XL)

# The check of the runner's result: a short run on the default (CPU) consumer, no GPU needed.
IF (GEM_BUILD_TESTS)
	ADD_EXECUTABLE(GAlgorithmBenchmarkRunnerTests
		GAlgorithmBenchmarkRunnerTests.cpp
		GAlgorithmBenchmarkRunner.cpp
	)
	TARGET_INCLUDE_DIRECTORIES(GAlgorithmBenchmarkRunnerTests PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR} ${FUNCTION_GPU_DIR})
	TARGET_COMPILE_DEFINITIONS(GAlgorithmBenchmarkRunnerTests PRIVATE
		GEM_FUNCTION_KERNEL="${FUNCTION_GPU_DIR}/kernels/function_eval.cu")
	TARGET_LINK_LIBRARIES(GAlgorithmBenchmarkRunnerTests PRIVATE
		${LIBRARIES_TO_LINK} Catch2::Catch2WithMain)
	FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/check-runner)
	ADD_TEST(NAME GAlgorithmBenchmarkRunnerTests COMMAND GAlgorithmBenchmarkRunnerTests "~[gpu]"
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/check-runner)
	SET_TESTS_PROPERTIES(GAlgorithmBenchmarkRunnerTests PROPERTIES
		LABELS "geneva;benchmark" TIMEOUT 120)
	GEM_TEST_SIZE(GAlgorithmBenchmarkRunnerTests S)
	# The kernel against the function on the CPU: only where this host has a CUDA device
	IF (GEM_CUDA_DEVICE_FOUND)
		ADD_TEST(NAME GBenchmarkKernelTests COMMAND GAlgorithmBenchmarkRunnerTests "[gpu]"
			WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/check-runner)
		SET_TESTS_PROPERTIES(GBenchmarkKernelTests PROPERTIES LABELS "geneva;benchmark" TIMEOUT 120)
		GEM_TEST_SIZE(GBenchmarkKernelTests S)
	ENDIF ()
ENDIF ()

INSTALL ( TARGETS ${EXECUTABLENAME}
	DESTINATION ${INSTALL_PREFIX_DATA}/benchmarks/${EXECUTABLENAME} )
INSTALL ( DIRECTORY ${FUNCTION_GPU_DIR}/kernels
	DESTINATION ${INSTALL_PREFIX_DATA}/benchmarks/${EXECUTABLENAME} )
