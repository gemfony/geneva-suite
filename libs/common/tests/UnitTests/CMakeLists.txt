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

################################################################################
# The unit tests of common, one per production file

GEM_ADD_CATCH2_TEST(GAgingStoreTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GArchiveIntegrationTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GArchivePolymorphicTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GBackoffTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GBlockingMPMCQueueTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GCommonEnumsTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GCompletionLatchTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GContentAddressedStoreTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GContentIdTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GSPMCStagingRingTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GThreadSafeKeyedStoreTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GThreadSafeSetTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GChecksTests LIBRARY common SIZE S
	SOURCES GChecksTests.cpp GChecksDebugActiveTests.cpp GChecksDebugAbsentTests.cpp)
GEM_ADD_CATCH2_TEST(GClassicStreamTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GCommonHelperFunctionsTests LIBRARY common SIZE M)
GEM_ADD_CATCH2_TEST(GCommonHelperFunctionsTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GCommonInterfaceTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GConfigurableITests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GCommonMathHelperFunctionsTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GContainerTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GDefaultValueTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GEigenSystemTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GEnumerateTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GErrorReportTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GErrorStreamerTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GExceptionsTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GExpectationChecksTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GFactoryTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GFatalReportTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GFileExchangeRunTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GFixedSizePriorityQueueTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GGemCommitTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GGlobalDefinesTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GGlobalOptionsTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GJsonIOTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GLoadOnceCellTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GLoggerTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GMPMCQueueConformanceTests LIBRARY common SIZE M)
GEM_ADD_CATCH2_TEST(GMPMCQueueShutdownStressTests LIBRARY common SIZE L)
GEM_ADD_CATCH2_TEST(GModuleLoaderTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GMoveOnlyFunctionTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GMutableCellTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GParserBuilderTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GSettingsTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GSettingsListLinkTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GProviderStoreTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GRecorderTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GScopeExitTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GScratchDirectoryTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GSerializableFunctionObjectTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GSerializationHelperFunctionsTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GSingletonTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GStandardTestsTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GStopRequestTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GWaitEndTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GStopwatchTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GThreadGroupTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GThreadPoolTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GThreadPoolAsioTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GTypeToStringTTests LIBRARY common SIZE S)
GEM_ADD_CATCH2_TEST(GTypeTraitsTTests LIBRARY common SIZE S)

# getNHardwareThreads() counts the hardware threads assigned to the process: run its test once
# more on one processor. Registered only where taskset exists (a configure-time dependency).
FIND_PROGRAM(GEM_TASKSET_PROGRAM taskset)
IF(GEM_TASKSET_PROGRAM)
	GEM_REGISTER_TEST(GCommonHelperFunctionsTests_affinity LIBRARY common SIZE S
		COMMAND ${GEM_TASKSET_PROGRAM} -c 0 $<TARGET_FILE:GCommonHelperFunctionsTests> "[affinity]")
ENDIF()

# A real module for GModuleLoaderTests, built with the recipe of a genuine one (it links no
# library of the collection). Its path reaches the test as a compile definition.
# The modules of this directory see common's headers, not geneva's.
SET(_GENEVA_INDIVIDUAL_TARGET ${COMMON_LIBNAME})
_geneva_add_individual_module(GTwoContributionsModule modules/GTwoContributionsModule.cpp)
ADD_DEPENDENCIES(GModuleLoaderTests GTwoContributionsModule)
# Modules with one defect of the manifest each (modules/GBrokenManifestModule.cpp, built once per
# defect; the number is the one the source names)
SET(_manifest_defects COMPAT_LAYOUT 1 OTHER_COMPILER 2 NO_MANIFEST 3 NO_KIND 4)
WHILE(_manifest_defects)
	LIST(POP_FRONT _manifest_defects _defect _defect_number)
	SET(_module GBrokenManifest_${_defect}_Module)
	_geneva_add_individual_module(${_module} modules/GBrokenManifestModule.cpp)
	TARGET_COMPILE_DEFINITIONS(${_module} PRIVATE GEM_BROKEN_MANIFEST_DEFECT=${_defect_number})
	ADD_DEPENDENCIES(GModuleLoaderTests ${_module})
	TARGET_COMPILE_DEFINITIONS(GModuleLoaderTests PRIVATE
		"GEM_TEST_MODULE_${_defect}=\"$<TARGET_FILE:${_module}>\"")
ENDWHILE()
TARGET_COMPILE_DEFINITIONS(GModuleLoaderTests PRIVATE
	"GEM_TEST_MODULE_TWO_CONTRIBUTIONS=\"$<TARGET_FILE:GTwoContributionsModule>\""
	# A shared library that is no module: common's own.
	"GEM_TEST_NOT_A_MODULE=\"$<TARGET_FILE:${COMMON_LIBNAME}>\"")

################################################################################
# common runs against a Boost.Process library built with either filesystem choice (INSTALL,
# "Compiling Boost on Linux") only while it imports no Boost.Process function with a path in its
# signature.
IF (UNIX AND NOT APPLE AND CMAKE_NM)
	GEM_REGISTER_TEST(CommonProcessImportsCarryNoPath LIBRARY common SIZE S
		COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DLIBRARY=$<TARGET_FILE:${COMMON_LIBNAME}>
			-P ${PROJECT_SOURCE_DIR}/CMakeModules/CheckProcessImports.cmake)
ENDIF ()

GEM_AGGREGATE_TARGET( "tests-common-unit" )
