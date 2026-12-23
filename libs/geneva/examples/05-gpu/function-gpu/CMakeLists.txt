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

# Headers, listed for CLion indexing.
SET ( GFUNCTIONGPUINCLUDES
	GFunctionGPUMarshaller.hpp
)
ADD_CUSTOM_TARGET ( CLION_EXAMPLE20_HEADERS SOURCES ${GFUNCTIONGPUINCLUDES} )

SET ( EXECUTABLENAME GFunctionGPU )

ADD_EXECUTABLE ( ${EXECUTABLENAME}
	GFunctionGPUMain.cpp
)

TARGET_INCLUDE_DIRECTORIES ( ${EXECUTABLENAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} )

# The Geneva libraries (the CUDA backend of the batch consumer is folded into gemfony-courtier when
# GEM_BUILD_WITH_CUDA_BACKEND is ON -- required for this example to be built at all) and Boost.
# GFunctionIndividual is not in the geneva library; it is compiled in via its object library (before
# the Geneva/Boost libraries, the in-tree convention for an object library carrying archive registrations).
TARGET_LINK_LIBRARIES ( ${EXECUTABLENAME} PRIVATE
	GFunctionIndividual-obj
	${GENEVA_LIBRARIES}
	${Boost_LIBRARIES}
)

# Runtime assets. The kernel is runtime-loaded source, so copy it at BUILD time (a POST_BUILD command) --
# editing the kernel + rebuilding then re-stages it, instead of the stale copy a configure-time FILE(COPY)
# would leave.
ADD_CUSTOM_COMMAND ( TARGET ${EXECUTABLENAME} POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E copy_directory
		${CMAKE_CURRENT_SOURCE_DIR}/kernels ${CMAKE_CURRENT_BINARY_DIR}/kernels )

# Materialize the configuration from code defaults at build time and overlay this example's overrides
# (config/config-overrides.json: consumer=batch and the CUDA backend's kernel path), then install it.
GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/GFunctionGPU/config )

# The adaption file shipped for GFunctionIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual )

# An invalid key in the program's own configuration file, which it reads before the launcher starts,
# ends it with the message and the exit code of the fatal report, not with an abort
SET ( _invalid_dir ${CMAKE_CURRENT_BINARY_DIR}/invalid-config )
FILE ( WRITE ${_invalid_dir}/config/GFunctionGPUGeneral.json "{ \"no_such_key\": { \"value\": 1 } }\n" )
SET_PROPERTY ( GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS
	${_invalid_dir}/config/GFunctionGPUGeneral.json )
ADD_TEST ( NAME GFunctionGPU_InvalidConfig COMMAND ${EXECUTABLENAME} WORKING_DIRECTORY ${_invalid_dir} )
SET_TESTS_PROPERTIES ( GFunctionGPU_InvalidConfig PROPERTIES LABELS "geneva;example" TIMEOUT 60
	PASS_REGULAR_EXPRESSION "no_such_key.*ends with the exit code 1" )
GEM_TEST_SIZE ( GFunctionGPU_InvalidConfig S )

# End-to-end test on the GPU: registered only where this host has a CUDA device at configure time
# (GEM_CUDA_DEVICE_FOUND), as the example evaluates on it. The result is checked: one of 3 runs ends
# with a best result of at most 1e-2 on a parabola with its minimum 0, on the cuda backend.
IF ( GEM_CUDA_DEVICE_FOUND )
	GEM_ADD_BEST_OF_TEST ( NAME ${EXECUTABLENAME} ATTEMPTS 3 BEST_BELOW 1e-2
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
		EXPECT "using the 'cuda' backend"
		COMMAND ${EXECUTABLENAME} -a "ea(adaption=GFunctionIndividual.json)" )
	SET_TESTS_PROPERTIES ( ${EXECUTABLENAME} PROPERTIES LABELS "geneva;example" TIMEOUT 120 )
	GEM_TEST_SIZE ( ${EXECUTABLENAME} S )
ELSE ()
	MESSAGE ( STATUS "Example function-gpu (GFunctionGPU): no CUDA device found on this host (nvidia-smi -L) -- its "
		"end-to-end test is not registered" )
ENDIF ()

INSTALL ( TARGETS ${EXECUTABLENAME}
	DESTINATION ${INSTALL_PREFIX_DATA}/examples/GFunctionGPU )
INSTALL ( DIRECTORY kernels
	DESTINATION ${INSTALL_PREFIX_DATA}/examples/GFunctionGPU )
