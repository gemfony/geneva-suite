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

# Example cuda-worker -- the Mona-Lisa problem, evaluated through courtier's batch consumer and its
# CUDA backend (folded into gemfony-courtier when GEM_BUILD_WITH_CUDA_BACKEND is ON, which gates this whole
# example -- see geneva/examples/CMakeLists.txt). It does NOT enable the CUDA language: the kernel
# is runtime-compiled by NVRTC at run time, so the example builds with an ordinary C++ toolchain. It
# only needs libpng to load the target image and write result pictures; if libpng is missing the
# example is skipped.

FIND_PACKAGE ( PNG QUIET )
IF ( NOT PNG_FOUND )
	MESSAGE ( STATUS "Example cuda-worker (GCUDAWorker): libpng not found -- skipping" )
	RETURN ()
ENDIF ()

# Headers, listed for CLion indexing.
SET ( MONALISAINCLUDES
	GImageIndividual.hpp
	GImageHelperFunctions.hpp
	GImageMonitor.hpp
	GImageScalar.hpp
	GMonaLisaProblem.hpp
	GMonaLisaGPUMarshaller.hpp
)
ADD_CUSTOM_TARGET ( CLION_EXAMPLE15_HEADERS SOURCES ${MONALISAINCLUDES} )

# (1) The loadable GPU-problem module -> libGImageIndividual.so. It carries the Mona-Lisa individual, its evaluation
# marshaller, the individual's archive registration (GEM_REGISTER_ARCHIVABLE in the individual's
# own cpp, a module's explicit line) and a TWO-contribution manifest entry point
# (GImageIndividualModule.cpp) -- the same individual-plus-marshaller module shape as the GPU North
# Star (example loadable-gpu). It links none of the Geneva libraries (their symbols resolve from the
# host process at load via RTLD_GLOBAL) and needs no libpng: the individual's evaluate() scores
# against the process-wide target and never touches PNG I/O.
GENEVA_DECLARE_MODULE(GImageIndividual
	MODE    load
	SOURCES GImageIndividual.cpp
	GLUE    GImageIndividualModule.cpp)

# (2) The thin program -> loads the problem module at runtime. It names only the flat-genome base and the
# loaded factory; the image I/O (target load + PNG output via GImageHelperFunctions.cpp) and the host-side
# render math stay here (a generic optimizer cannot provide the image monitor / target). ENABLE_EXPORTS so a
# module loaded RTLD_GLOBAL resolves against one symbol namespace (single archive registry +
# single Geneva singletons, incl. the shared MonaLisa target store).
SET ( EXECUTABLENAME GCUDAWorker )
ADD_EXECUTABLE ( ${EXECUTABLENAME}
	GCUDAWorker.cpp
	GImageHelperFunctions.cpp
)
SET_TARGET_PROPERTIES ( ${EXECUTABLENAME} PROPERTIES ENABLE_EXPORTS TRUE )
TARGET_INCLUDE_DIRECTORIES ( ${EXECUTABLENAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} )
# The program's identity is the commit of its sources, so that a client of another build ends
# (GEM_STAMP_PROGRAM, CMakeModules/GemProgramStamp.cmake)
GEM_STAMP_PROGRAM ( ${EXECUTABLENAME} )

# The Geneva libraries (the CUDA backend of the batch consumer is folded into gemfony-courtier
# when GEM_BUILD_WITH_CUDA_BACKEND is ON -- which is required for this example to be built at all,
# see geneva/examples/CMakeLists.txt), Boost and libpng.
TARGET_LINK_LIBRARIES ( ${EXECUTABLENAME} PRIVATE
	${GENEVA_LIBRARIES}
	${Boost_LIBRARIES}
	PNG::PNG
)

# Runtime assets. The kernel is runtime-loaded source, so copy it at BUILD time (a POST_BUILD command)
# -- editing the kernel + rebuilding then re-stages it, instead of the stale copy a configure-time
# FILE(COPY) would leave. The target images and config rarely change, so a configure-time copy is fine.
ADD_CUSTOM_COMMAND ( TARGET ${EXECUTABLENAME} POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E copy_directory
		${CMAKE_CURRENT_SOURCE_DIR}/kernels ${CMAKE_CURRENT_BINARY_DIR}/kernels )
FILE ( COPY ${CMAKE_CURRENT_SOURCE_DIR}/pictures DESTINATION ${CMAKE_CURRENT_BINARY_DIR} )

# Materialize the configuration from code defaults at build time and overlay this example's overrides
# (config/config-overrides.json: consumer=batch and the CUDA backend's kernel path). The individual's
# config only exists once the module is loaded, so materialize with the just-built module (and depend on
# it so it exists first). This build-time run also loads the module under RTLD_NOW, so it doubles
# as the smoke check that both contributions (individual + marshaller) resolve.
ADD_DEPENDENCIES ( ${EXECUTABLENAME} GImageIndividual )
GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/GCUDAWorker/config
	--module $<TARGET_FILE:GImageIndividual> )
# The adaption file joins the materialized configuration (after it, as POST_BUILD steps run in
# order), so that the key optimization_algorithms of GOptimizer.json finds it as config/GImageAdaption.json and
# the meta-optimization's sub-runs get it with the other files
ADD_CUSTOM_COMMAND ( TARGET ${EXECUTABLENAME} POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/GImageAdaption.json
		${CMAKE_CURRENT_BINARY_DIR}/config/GImageAdaption.json )
# The overrides the external post-optimizer applies to the configuration of the process that
# evaluates for each of its runs (README, "External post-optimization"): a short evolutionary
# algorithm, no images
CONFIGURE_FILE ( ${CMAKE_CURRENT_SOURCE_DIR}/post-optimization.json
	${CMAKE_CURRENT_BINARY_DIR}/post-optimization.json COPYONLY )
INSTALL ( FILES ${CMAKE_CURRENT_SOURCE_DIR}/post-optimization.json
	DESTINATION ${INSTALL_PREFIX_DATA}/examples/GCUDAWorker )

# Device-free end-to-end test: the launcher loads the module and optimizes the loaded individual on the CPU
# (--consumer threads uses the individual's own evaluate()). This exercises the module load (individual +
# marshaller contributions, single shared Boost registry) without requiring a GPU; the on-device GPU run
# (--consumer batch) needs a CUDA device and is verified separately.
#
# A settings file of the test's own bounds the run to two generations (-a "ea(settings=<file>)"): the shipped
# configuration deliberately has no iteration cap (the point of the example is to keep refining the
# picture until it stalls), and a single Mona-Lisa evaluation is expensive enough that the default
# run takes minutes. Two generations still cover the whole path -- module load, adapt, evaluate,
# select -- which is what this test is for (Inv 22). The budget lives in a file of the test rather
# than in config-overrides.json so the SHIPPED example keeps producing a picture. The keys the file
# leaves out take the EA's code defaults, not config-overrides.json: a population of 42, not the
# shipped 768, which keeps the CPU run short. Two generations come
# nowhere near a known optimum, so the result is checked against the run's start: one of 3 runs
# must end with a best result below that of its first iteration (a working run improves it by some
# per cent in the second).
SET ( _test_settings ${CMAKE_CURRENT_BINARY_DIR}/test-settings )
FOREACH ( _n 1 2 )
	FILE ( WRITE ${_test_settings}/ea-${_n}-iterations.json "{ \"max_iterations\": { \"value\": ${_n} } }\n" )
ENDFOREACH ()
GEM_ADD_BEST_OF_TEST ( NAME GCUDAWorker_CPU ATTEMPTS 3 IMPROVES
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMAND ${EXECUTABLENAME} --module $<TARGET_FILE:GImageIndividual> --consumer threads
		-a "ea(settings=${_test_settings}/ea-2-iterations.json, adaption=config/GImageAdaption.json)" )
SET_TESTS_PROPERTIES ( GCUDAWorker_CPU PROPERTIES LABELS "geneva;example" TIMEOUT 300 )
GEM_TEST_SIZE(GCUDAWorker_CPU M)

# An invalid key in the program's own configuration file, which it reads before the launcher starts,
# ends it with the message and the exit code of the fatal report, not with an abort
SET ( _invalid_dir ${CMAKE_CURRENT_BINARY_DIR}/invalid-config )
FILE ( WRITE ${_invalid_dir}/config/GImageGeneral.json "{ \"no_such_key\": { \"value\": 1 } }\n" )
SET_PROPERTY ( GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS
	${_invalid_dir}/config/GImageGeneral.json )
ADD_TEST ( NAME GCUDAWorker_InvalidConfig COMMAND ${EXECUTABLENAME} WORKING_DIRECTORY ${_invalid_dir} )
SET_TESTS_PROPERTIES ( GCUDAWorker_InvalidConfig PROPERTIES LABELS "geneva;example" TIMEOUT 60
	PASS_REGULAR_EXPRESSION "no_such_key.*ends with the exit code 1" )
GEM_TEST_SIZE ( GCUDAWorker_InvalidConfig S )

# The Mona Lisa meta-optimization (README, "Meta-optimization"): the configuration directory of the
# meta program (GMetaOptimizer --tune_program, example meta-optimizer), meta-optimization/config. Its
# tuning description names this program, its module, its materialized configuration, the kernel and
# the target image by absolute path, so it is written from its template twice: here for the build
# tree, and at installation for the installed example (the prefix of "cmake --install --prefix" and
# DESTDIR included).
SET ( GIMAGE_MODULE_FILE libGImageIndividual${CMAKE_SHARED_MODULE_SUFFIX} )
SET ( META_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/meta-optimization )
SET ( META_CONFIG ${CMAKE_CURRENT_BINARY_DIR}/meta-optimization/config )
SET ( GCUDAWORKER_DIR ${CMAKE_CURRENT_BINARY_DIR} )
CONFIGURE_FILE ( ${META_SOURCE}/GMetaOptimizerTuning.json.in ${META_CONFIG}/GMetaOptimizerTuning.json
	@ONLY )
FOREACH ( _meta_file IN ITEMS GEvolutionaryAlgorithm.json GMetaOptimizerProgramIndividual.json )
	CONFIGURE_FILE ( ${META_SOURCE}/${_meta_file} ${META_CONFIG}/${_meta_file} COPYONLY )
ENDFOREACH ()
SET_PROPERTY ( GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS ${META_CONFIG} )

SET ( META_INSTALL_DIR ${INSTALL_PREFIX_DATA}/examples/GCUDAWorker )
INSTALL ( FILES ${META_SOURCE}/GEvolutionaryAlgorithm.json ${META_SOURCE}/GMetaOptimizerProgramIndividual.json
	DESTINATION ${META_INSTALL_DIR}/meta-optimization/config )
INSTALL ( CODE "
	SET ( GCUDAWORKER_DIR \"${META_INSTALL_DIR}\" )
	IF ( NOT IS_ABSOLUTE \"\${GCUDAWORKER_DIR}\" )
		SET ( GCUDAWORKER_DIR \"\${CMAKE_INSTALL_PREFIX}/\${GCUDAWORKER_DIR}\" )
	ENDIF ()
	CMAKE_PATH ( NORMAL_PATH GCUDAWORKER_DIR )
	SET ( GIMAGE_MODULE_FILE \"${GIMAGE_MODULE_FILE}\" )
	SET ( _tuning \"\$ENV{DESTDIR}\${GCUDAWORKER_DIR}/meta-optimization/config/GMetaOptimizerTuning.json\" )
	MESSAGE ( STATUS \"Installing: \${_tuning}\" )
	CONFIGURE_FILE ( \"${META_SOURCE}/GMetaOptimizerTuning.json.in\" \"\${_tuning}\" @ONLY )
" )

# The individual on its own, without a device: what its configuration makes of a produced genome
# (start_size), and the problem-class tests against the example's small target image. The
# configuration the meta-optimization generates for its sub-runs is checked here too, from the
# build tree's tuning description and the materialized configuration (hence the dependency on
# GCUDAWorker), without running the program.
IF ( GEM_BUILD_TESTS )
	ADD_EXECUTABLE ( GImageIndividualTests GImageIndividualTests.cpp GImageIndividual.cpp
		GImageHelperFunctions.cpp )
	TARGET_INCLUDE_DIRECTORIES ( GImageIndividualTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} )
	# The target image the problem-class tests evaluate against, the tuning description and the kernel
	TARGET_COMPILE_DEFINITIONS ( GImageIndividualTests PRIVATE
		"GIMAGE_TEST_TARGET=\"${CMAKE_CURRENT_SOURCE_DIR}/pictures/ml-small.png\""
		"GIMAGE_TEST_TUNING=\"${META_CONFIG}/GMetaOptimizerTuning.json\""
		"GIMAGE_TEST_KERNEL=\"${CMAKE_CURRENT_SOURCE_DIR}/kernels/monalisa_eval.cu\"" )
	ADD_DEPENDENCIES ( GImageIndividualTests GCUDAWorker )
	TARGET_LINK_LIBRARIES ( GImageIndividualTests PRIVATE
		${GENEVA_LIBRARIES} ${Boost_LIBRARIES} PNG::PNG Catch2::Catch2WithMain
		GMetaOptimizerProgramIndividual-obj )
	ADD_TEST ( NAME GImageIndividualTests COMMAND GImageIndividualTests "~[gpu]"
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR} )
	SET_TESTS_PROPERTIES ( GImageIndividualTests PROPERTIES LABELS "geneva;example" TIMEOUT 300 )
	GEM_TEST_SIZE ( GImageIndividualTests M )
	# The kernel against the CPU score: registered only where this host has a CUDA device
	IF ( GEM_CUDA_DEVICE_FOUND )
		ADD_TEST ( NAME GImageIndividualGpuTests COMMAND GImageIndividualTests "[gpu]"
			WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR} )
		# 50-80 s alone on an RTX 4090, past 120 s when a parallel build shares the host
		SET_TESTS_PROPERTIES ( GImageIndividualGpuTests PROPERTIES LABELS "geneva;example" TIMEOUT 600 )
		GEM_TEST_SIZE ( GImageIndividualGpuTests L )
	ENDIF ()
ENDIF ()

# A networked run: a server and three clients, all of them ranks of the MPI consumer (the launcher
# that starts the processes is the only infrastructure this needs, so the test exists only where the
# MPI consumer is built). Each client evaluates against the target image it loaded itself; an
# evaluation without a target throws, and a best fitness of exactly 0 -- what an empty target
# scores -- fails the test as well. One generation covers the path (Inv 22); three clients rather
# than one keep a Debug run of it below a minute.
IF ( GEM_MPI_CONSUMER_ENABLED )
	GEM_ADD_MPI_TEST (
		NAME GCUDAWorker_NetworkedClient
		TIMEOUT 300
		COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 4
			${MPIEXEC_PREFLAGS} $<TARGET_FILE:${EXECUTABLENAME}> ${MPIEXEC_POSTFLAGS}
			--module $<TARGET_FILE:GImageIndividual> --consumer mpi
			-a "ea(settings=${_test_settings}/ea-1-iterations.json, adaption=config/GImageAdaption.json)"
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	)
	SET_TESTS_PROPERTIES ( GCUDAWorker_NetworkedClient PROPERTIES
		LABELS "geneva;example" PROCESSORS 4
		FAIL_REGULAR_EXPRESSION "no target image is loaded;Best fitness: 0[\r\n]" )
	GEM_TEST_SIZE(GCUDAWorker_NetworkedClient M)
ENDIF ()

# A networked run with the external post-optimization on the device: a websocket server and one
# client, processes of their own (libs/courtier/docprograms/runServerAndClients.sh). The client
# evaluates each candidate on the CPU and improves it by a run of this program with --consumer batch
# on the device, which hands its best back; the server's run ends with a result, and the client's
# output shows that it took a changed best (CLIENT_LOGS shows it). Two candidates in one
# iteration; registered where this host has a CUDA device.
IF ( GEM_CUDA_DEVICE_FOUND )
	FILE ( WRITE ${_test_settings}/ea-post-optimization.json
		"{ \"max_iterations\": { \"value\": 1 }, \"population\": { \"size\": { \"value\": 2 }, \"n_parents\": { \"value\": 1 } } }\n" )
	ADD_TEST ( NAME GCUDAWorker_ExternalPostOptimization
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=${PROJECT_SOURCE_DIR}/libs/courtier/docprograms/runServerAndClients.sh;$<TARGET_FILE:${EXECUTABLENAME}>;websocket;1;-;--module;$<TARGET_FILE:GImageIndividual>;--external_post_optimization;-a;ea(settings=${_test_settings}/ea-post-optimization.json, adaption=config/GImageAdaption.json)"
			-DEXPECT_EXIT=zero
			"-DEXPECT=cuda-worker finished. Best fitness;the individual takes the program's best"
			"-DREFUSE=failed with;ends early;without a result"
			-DLIMIT=500
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR} )
	SET_TESTS_PROPERTIES ( GCUDAWorker_ExternalPostOptimization PROPERTIES
		LABELS "geneva;example" PROCESSORS 2 TIMEOUT 600 ENVIRONMENT CLIENT_LOGS=1 )
	GEM_TEST_SIZE ( GCUDAWorker_ExternalPostOptimization L )
ENDIF ()

INSTALL ( TARGETS ${EXECUTABLENAME} GImageIndividual
	DESTINATION ${INSTALL_PREFIX_DATA}/examples/GCUDAWorker )
INSTALL ( DIRECTORY kernels pictures
	DESTINATION ${INSTALL_PREFIX_DATA}/examples/GCUDAWorker )
