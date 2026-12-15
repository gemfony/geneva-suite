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

# This example builds a runtime-loadable individual (the problem, as a shared object), which Geneva's
# installed generic optimizer, geneva-optimize (libs/geneva/apps), loads via --individual.

# The loadable individual module -> libGLoadableParaboloid.so. It carries the problem code + its
# archive-tag registration + the module entry points. GENEVA_DECLARE_MODULE with MODE load builds it as a
# shared MODULE that links none of the Geneva libraries (it resolves their symbols from the HOST PROCESS at load time via
# RTLD_GLOBAL, needing only their headers) -- the recipe of every individual module.
GENEVA_DECLARE_MODULE(GLoadableParaboloid
	MODE    load
	GLUE    GLoadableParaboloidModule.cpp)

# Module-ABI smoke test: geneva-optimize dlopen()s the just-built individual module through the real
# loader path and optimizes it. This is also the empirical check that the module and process share ONE set of
# singletons / one serialization registry.
#
# This trio (the examples loadable-individual, loadable-oa and loadable-gpu) is the ONLY automated
# coverage of the loadable-module ABI, and every change to that ABI must be gated on it. The
# configuration files are written with their defaults on the first run, and the stall criterion
# halts it after a few dozen iterations in well under a second, so it costs the suite nothing (Inv
# 22). The result is checked: one of 3 runs ends with a best result of at most 1e-2 (a parabola with
# its minimum 0).
# The adaption file of the example, beside the programs: a Gauss adaptor with a start sigma of half
# the range, given with the algorithm, -a "ea(adaption=GLoadableParaboloidAdaption.json)"
CONFIGURE_FILE ( GLoadableParaboloidAdaption.json ${CMAKE_CURRENT_BINARY_DIR}/GLoadableParaboloidAdaption.json COPYONLY )

GEM_ADD_BEST_OF_TEST(NAME GLoadableIndividual ATTEMPTS 3 BEST_BELOW 1e-2
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMAND $<TARGET_FILE:geneva-optimize> --individual $<TARGET_FILE:GLoadableParaboloid>
		-a "ea(adaption=GLoadableParaboloidAdaption.json)")
# A dlopen smoke test that hangs (rather than fails) would otherwise stall the gate for CTest's 25-minute
# default; a sub-second run gets a generous but finite bound.
SET_TESTS_PROPERTIES(GLoadableIndividual PROPERTIES LABELS "geneva;example" TIMEOUT 120)
GEM_TEST_SIZE(GLoadableIndividual S)

# No cuRAND error text on stderr at exit (the GCudaRNG teardown in hap/src/GCUDARng.cpp). At process
# exit the CUDA runtime unloads while the GRandomFactory's producer threads may still be refilling
# on the GPU; cuRAND reports that as CURAND_STATUS_LAUNCH_FAILURE, and the cuRAND error path must
# recognise that as shutdown instead of printing "cuRAND call failed" to stderr. This module
# optimizer keeps those producer threads saturated on the GPU (--gpu_random_numbers) until it exits
# -- the reproducer that reliably provokes the race -- so we run it many times and fail if the noise
# reappears in ANY run. Registered only when the CUDA RNG backend is built -- the defect cannot
# occur otherwise -- which is a real, configure-time-detected condition.
IF(GEM_USE_CUDA_RNG_ENABLED)
	ADD_TEST(
		NAME GCudaRngShutdownNoise
		COMMAND ${CMAKE_COMMAND}
			-DBIN=$<TARGET_FILE:geneva-optimize>
			-DMODULE=$<TARGET_FILE:GLoadableParaboloid>
			-DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}
			-DRUNS=20
			-P ${CMAKE_CURRENT_SOURCE_DIR}/CheckNoCudaShutdownNoise.cmake
	)
	SET_TESTS_PROPERTIES(GCudaRngShutdownNoise PROPERTIES LABELS "geneva;example" TIMEOUT 600)
	GEM_TEST_SIZE(GCudaRngShutdownNoise M)
ENDIF()

INSTALL(TARGETS GLoadableParaboloid
	DESTINATION ${INSTALL_PREFIX_DATA}/examples/GLoadableIndividual)
