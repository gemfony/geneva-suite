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

SET ( OPTIMIZATIONSOURCES
	Interface/GRateableI.cpp
	GenevaHelperFunctions.cpp
	GFaultInjector.cpp
	GenevaInitializer.cpp
	GOptimizer.cpp
	GOptimizationDescription.cpp
    oa/GBasePluggableOM.cpp
    oa/GMonitorStream.cpp
    oa/GPluggableOptimizationMonitors.cpp
    oa/GPostProcessorT.cpp
    oa/GOptimizationAlgorithmBase.cpp
    oa/GBuiltinAlgorithms.cpp
    oa/GLineSearch.cpp
    oa/GHesseError.cpp
    oa/GEvolutionaryAlgorithm.cpp
    oa/GEvolutionaryAlgorithm_PersonalityTraits.cpp
    oa/GMetaEvolutionaryAlgorithm.cpp
    oa/GMetaOptimizationMonitor.cpp
    oa/GParChild.cpp
    oa/GBaseParChildPersonalityTraits.cpp
    oa/GPositionPersonalityTraits.cpp
    oa/GSepCmaEvolutionStrategy.cpp
    oa/GSepCmaEvolutionStrategy_PersonalityTraits.cpp
    oa/GStandardPSO2011.cpp
    oa/GAntColonyOptimization.cpp
    oa/GGeneralizedSimulatedAnnealing.cpp
    oa/GSimulatedAnnealing.cpp
    oa/GSwarmAlgorithm.cpp
    oa/GSwarmAlgorithm_PersonalityTraits.cpp
    oa/GConjugateGradientDescent.cpp
    oa/GNelderMead.cpp
    oa/GParameterScan.cpp
	GModuleLoader.cpp
	genome/GParameterPropertyParser.cpp
	genome/GIndividualProcessingResult.cpp
	genome/GProblemPolicy.cpp
	genome/GGenome.cpp
	genome/GGenomeFixedSizePriorityQueue.cpp
	genome/GGenomeMultiConstraint.cpp
	genome/GIndividualMultiConstraint.cpp
	GPersonalityTraits.cpp
)

# The reusable sample individuals are packaged, NOT compiled into the geneva library (DA1: libgemfony-geneva
# ships zero concrete GGenome subclasses). Each MODE-both declaration builds an OBJECT library
# <name>-obj (linked by the individual's compile-in consumers -- examples / tests / benchmarks) and a
# runtime-loadable module lib<name>.so (loaded by the generic optimizer via --individual). The
# individual's own registration for archives (GGenomeT, under its class_name) serves both; each
# module-only glue TU carries the extern "C" manifest entry point.
#! [modules-cmake-declare]
GENEVA_DECLARE_INDIVIDUAL(GLineFitIndividual
	MODE    both
	SOURCES individuals/GLineFitIndividual.cpp
	MODULE  individuals/GLineFitIndividualModule.cpp
	CONFIG  ./config/GLineFitIndividual.json)
#! [modules-cmake-declare]

GENEVA_DECLARE_INDIVIDUAL(GNeuralNetworkIndividual
	MODE    both
	SOURCES individuals/GNeuralNetworkIndividual.cpp
	MODULE  individuals/GNeuralNetworkIndividualModule.cpp
	CONFIG  ./config/GNeuralNetworkIndividual.json)

GENEVA_DECLARE_INDIVIDUAL(GExternalEvaluatorIndividual
	MODE    both
	SOURCES individuals/GExternalEvaluatorIndividual.cpp
	MODULE  individuals/GExternalEvaluatorIndividualModule.cpp
	CONFIG  ./config/GExternalEvaluatorIndividual.json)

# GDelayIndividual is a pure benchmarking / testing individual (it performs no real optimisation -- its
# fitness just sleeps, its genome is transport ballast) and deliberately owns its own config parsing and
# construction (readConfig / create) instead of going through GIndividualFactory. There is nothing to
# load into the generic optimizer, so it is MODE compile: an object library its benchmark / test consumers
# link, but no runtime-loadable module. (Maintainer-confirmed 2026-07-06: compile-in is fine here.)
GENEVA_DECLARE_INDIVIDUAL(GDelayIndividual
	MODE    compile
	SOURCES individuals/GDelayIndividual.cpp)

GENEVA_DECLARE_INDIVIDUAL(GFunctionIndividual
	MODE    both
	SOURCES individuals/GFunctionIndividual.cpp
	MODULE  individuals/GFunctionIndividualModule.cpp
	CONFIG  ./config/GFunctionIndividual.json)

# The modules of the loadable individuals are installed beside libgemfony-geneva, where
# --individual finds them by their plain name (GOptimizationDescription.cpp), e.g.
# "geneva-optimize --individual GExternalEvaluatorIndividual" (libs/geneva/apps): a problem whose
# evaluation is an external program, without a compiler.
INSTALL ( TARGETS GLineFitIndividual GNeuralNetworkIndividual GExternalEvaluatorIndividual
	GFunctionIndividual DESTINATION ${INSTALL_PREFIX_LIBS} )

# GParetoBenchmarkIndividual evaluates the multi-criterion benchmark problems with a known Pareto
# front (ZDT1, ZDT2, DTLZ2); it is built in code by the programs that measure multi-criterion
# algorithms, so MODE compile: an object library, no module.
GENEVA_DECLARE_INDIVIDUAL(GParetoBenchmarkIndividual
	MODE    compile
	SOURCES individuals/GParetoBenchmarkIndividual.cpp)

# GMetaOptimizerIndividualT is the meta-optimization umbrella individual (example meta-optimizer).
# It is a class template whose default and only exported instantiation is
# GMetaOptimizerIndividualT<GFunctionIndividual>, so it needs GFunctionIndividual at compile and
# link time and must never be loaded (loading a meta-umbrella individual is meaningless). Hence MODE
# compile: an object library its consumers link, no module. A consumer that links this object
# library must ALSO link GFunctionIndividual-obj (its instantiation's symbols); the two meta
# consumers (example meta-optimizer and the unit tests) do so explicitly.
GENEVA_DECLARE_INDIVIDUAL(GMetaOptimizerIndividualT
	MODE    compile
	SOURCES individuals/GMetaOptimizerIndividualT.cpp)

# GMetaOptimizerProgramIndividual is the umbrella of the meta-optimizer's process mode: every
# sub-optimization is a run of a finished program. Like the in-process umbrella it is evaluated by
# GMetaEvolutionaryAlgorithm only, so MODE compile: an object library, no module (yet).
GENEVA_DECLARE_INDIVIDUAL(GMetaOptimizerProgramIndividual
	MODE    compile
	SOURCES individuals/GMetaOptimizerProgramIndividual.cpp)

ADD_LIBRARY ( ${GENEVA_LIBNAME} SHARED ${OPTIMIZATIONSOURCES} )

SET_TARGET_PROPERTIES(
    ${GENEVA_LIBNAME}
    PROPERTIES
    VERSION ${GEM_VERSION}
	EXPORT_NAME geneva
)



# Export the include directory. The C++ standard is selected centrally in
# CMakeModules/CommonGemBuild.cmake.
TARGET_INCLUDE_DIRECTORIES(
	${GENEVA_LIBNAME}
	PUBLIC
	$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/libs/geneva/include>
	$<INSTALL_INTERFACE:${INSTALL_PREFIX_INCLUDES}>
)

# Inter-library dependency: geneva builds on courtier, hap, dietrich (below) and common (through
# each of them). hap is linked here, not through courtier, which does not depend on it. PUBLIC so
# the full include/Boost interface propagates to downstream consumers that link Geneva::geneva.
TARGET_LINK_LIBRARIES(${GENEVA_LIBNAME} PUBLIC ${COURTIER_LIBNAME} ${HAP_LIBNAME})

# geneva's pluggable monitors render through the dietrich plotting library.
TARGET_LINK_LIBRARIES(${GENEVA_LIBNAME} PUBLIC ${DIETRICH_LIBNAME})

# consumerModules() finds this library's own path with Boost.DLL (boost::dll::this_line_location()):
# Geneva's consumer modules lie next to it. Boost.DLL needs the dynamic loading
# library (libdl) on platforms that provide it; it is otherwise header-only, so libdl is its only
# link-time requirement here. (The module loader itself is common's.)
TARGET_LINK_LIBRARIES(${GENEVA_LIBNAME} PRIVATE ${CMAKE_DL_LIBS})

INSTALL ( TARGETS ${GENEVA_LIBNAME} EXPORT GenevaTargets DESTINATION ${INSTALL_PREFIX_LIBS} )

################################################################################
# Geneva's consumers: one module per consumer, built for Geneva's item type GGenome exactly like a
# module a third party would write (one line on courtier's provider each), and named
# libgemfony-geneva-<consumer>.so. They lie in the same directory as libgemfony-geneva, in the build
# tree as in the installation, which is where the launcher looks (consumerModules()); a consumer
# exists exactly when its module does, and only the chosen one is loaded. stc is the default. The MPI
# module needs MPI, a library not every machine has: where it is missing, the module cannot be
# loaded and a run that asks for "mpi" is refused with the reason; every other run starts.
SET ( _GENEVA_CONSUMERS stc beast )
SET ( _GENEVA_CONSUMER_SOURCE_stc GStcConsumerModule.cpp )
SET ( _GENEVA_CONSUMER_SOURCE_beast GBeastConsumerModule.cpp )
IF ( GEM_MQTT_CONSUMER_ENABLED )
	LIST ( APPEND _GENEVA_CONSUMERS mqtt )
	SET ( _GENEVA_CONSUMER_SOURCE_mqtt GMqttConsumerModule.cpp )
ENDIF ()
IF ( GEM_MPI_CONSUMER_ENABLED )
	LIST ( APPEND _GENEVA_CONSUMERS mpi )
	SET ( _GENEVA_CONSUMER_SOURCE_mpi GMPIConsumerModule.cpp )
ENDIF ()
IF ( GEM_GPU_CONSUMER_ENABLED )
	LIST ( APPEND _GENEVA_CONSUMERS gpu )
	SET ( _GENEVA_CONSUMER_SOURCE_gpu GGPUConsumerModule.cpp )
ENDIF ()
# Every program that links Geneva is built after the modules (an interface library's dependencies
# are followed by whatever links it); in-tree only, an installation carries the modules.
ADD_LIBRARY ( ${GENEVA_LIBNAME}-consumer-modules INTERFACE )
TARGET_LINK_LIBRARIES ( ${GENEVA_LIBNAME} INTERFACE
	$<BUILD_INTERFACE:${GENEVA_LIBNAME}-consumer-modules> )
FOREACH ( _consumer ${_GENEVA_CONSUMERS} )
	SET ( _module ${GENEVA_LIBNAME}-${_consumer} )
	# A MODULE: loaded, never linked, so it is not part of the exported package. It keeps the "lib"
	# prefix, which MODULE libraries drop by default.
	ADD_LIBRARY ( ${_module} MODULE ${_GENEVA_CONSUMER_SOURCE_${_consumer}} )
	SET_TARGET_PROPERTIES ( ${_module} PROPERTIES PREFIX "lib" )
	# Like a loadable individual module, it links no Geneva library -- the process that loads it
	# already carries libgemfony-geneva, and a testing build's Geneva would hand the static Catch2 on
	# to a shared library that cannot take it. COMPILE_ONLY takes Geneva's include paths and compile
	# settings without linking.
	TARGET_LINK_LIBRARIES ( ${_module} PRIVATE $<COMPILE_ONLY:${GENEVA_LIBNAME}> )
	ADD_DEPENDENCIES ( ${_module} ${GENEVA_LIBNAME} )
	ADD_DEPENDENCIES ( ${GENEVA_LIBNAME}-consumer-modules ${_module} )
	INSTALL ( TARGETS ${_module} DESTINATION ${INSTALL_PREFIX_LIBS} )
ENDFOREACH ()
# The one library a module links: courtier's MPI library, where the process's MPI environment is
# defined, once; the MPI module needs it at load time (also when a program that does not link that
# library loads the module).
IF ( GEM_MPI_CONSUMER_ENABLED )
	TARGET_LINK_LIBRARIES ( ${GENEVA_MPI_LIBNAME} PRIVATE ${COURTIER_MPI_LIBNAME} )
ENDIF ()
# The modules' file names before the mnemonic
SET_PROPERTY ( SOURCE GOptimizationDescription.cpp APPEND PROPERTY COMPILE_DEFINITIONS
	"GENEVA_CONSUMER_MODULE_PREFIX=\"lib${GENEVA_LIBNAME}-\"" )
