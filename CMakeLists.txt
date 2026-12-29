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

CMAKE_MINIMUM_REQUIRED(VERSION 4.0)

MESSAGE ("")

# C is enabled alongside CXX so the C compiler that the build scripts pass (CMAKE_C_COMPILER) is
# actually consumed by the project -- otherwise CMake warns that it was "not used". Geneva itself
# has no C sources, but several find-modules (Threads, ZLIB, MPI, ...) probe with the C toolchain.
PROJECT (Geneva_Library_Collection LANGUAGES C CXX)

# Emit compile_commands.json so clang-tidy / IWYU / clangd / IDE code-insight
# can pick up the exact per-TU flags without an extra cmake invocation. Free
# at build time (just writes one JSON next to the Makefiles).
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The minimum versions of Boost, the compilers and CUDA, each written once
include(${PROJECT_SOURCE_DIR}/CMakeModules/GemRequirements.cmake)

################################################################################
# The subjects of the build, one module each. The order matters: each module says at its top what must
# have run before it.
SET(CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/CMakeModules")

INCLUDE(GemOptions)
INCLUDE(GemInstrumentation)
INCLUDE(GemCuda)
INCLUDE(GemMpi)
INCLUDE(GemVersion)
INCLUDE(GemInstallLayout)
INCLUDE(CommonGemBuild)

################################################################################
# Test sizes.
#
# EVERY test is registered -- there is no flag that hides one (a disabled test is a
# red that was hidden rather than diagnosed). What decides whether a given run
# includes a test is its measured SIZE, carried as a CTest label: S (< 1 s),
# M (1-10 s), L (10-60 s), XL (> 60 s). Every registered test carries exactly one,
# assigned with GEM_TEST_SIZE (CMakeModules/GemTestSize.cmake).
#
# The other labels -- the owning library, `example`, `benchmark` -- are descriptive
# and never decide anything. A benchmark is a program whose purpose is a
# convergence- or throughput-scale measurement; that it is currently also XL is a
# fact about its configuration, not about its name.
#
# The size rule, how to measure one, and the commands that select by size are
# documented in one place, the "Running the test suite" section of INSTALL.
# Conditional registration remains reserved for a real, configure-time-detected
# dependency (an MPI launcher, a Python interpreter, a CUDA backend build), never
# for parking a failure.

################################################################################
# Custom target for building all the libraries but no examples nor tests
ADD_CUSTOM_TARGET( "core"               DEPENDS ${GEM_LIBNAMES}           COMMENT "Building all the Geneva libraries.")

################################################################################
# Add sub-directories

# Accessory files just get copied
ADD_SUBDIRECTORY (licenses)
ADD_SUBDIRECTORY (scripts)

# Enable CTest before any subdirectory's add_test() runs: common/ (and the
# upcoming per-library subtrees) own their own tests/ subdirectories, so
# enable_testing() must be in scope before those add_subdirectory calls or
# their add_test() invocations are silently dropped.
IF (GEM_BUILD_TESTS)
	INCLUDE(CTest)
ENDIF ()

# Doxygen, for the target doc-<library> of every library (GEM_ADD_LIBRARY)
FIND_PACKAGE (Doxygen)
IF (DOXYGEN_FOUND)
	MESSAGE (STATUS "Doxygen found (${DOXYGEN_VERSION}); per-library 'doc-<lib>' targets and the aggregated 'doc' target are available.")
ELSE ()
	MESSAGE (STATUS "Doxygen not found; the per-library doc targets and 'make doc' are disabled.")
ENDIF ()

# Every library with its programs, after the ones it builds on (the table in GemLibraries.cmake), so
# that their targets exist when it configures
FOREACH (_gem_lib IN LISTS GEM_LIBRARIES)
	ADD_SUBDIRECTORY (libs/${_gem_lib})
ENDFOREACH ()

# Once every target exists: a module whose target is gone leaves the build tree (a launcher would
# still offer it by its file name)
INCLUDE(GemRemoveStaleModules)
CMAKE_LANGUAGE(DEFER CALL GEM_REMOVE_STALE_MODULES)

################################################################################
# Installed CMake config-file package.
#
# This is the modern, preferred way for downstream projects to consume an
# installed Geneva: find_package(Geneva CONFIG REQUIRED) then link an imported
# target Geneva::<library>.
#
# The exported targets carry their include directories ($<INSTALL_INTERFACE>),
# the libraries they build on, the C++23 requirement and the Boost dependency transitively. The config file
# re-finds Boost so consumers do not have to.
#
# The cmake-config directory is placed next to the installed libraries
# (<libdir>/cmake/Geneva), honouring the INSTALL_PREFIX_LIBS indirection.

INCLUDE(CMakePackageConfigHelpers)

# Where the config package lands: alongside the installed libraries.
SET(GEM_INSTALL_CMAKEDIR "${INSTALL_PREFIX_LIBS}/cmake/Geneva")

# Export the imported targets accumulated via EXPORT GenevaTargets in the
# per-library install(TARGETS ...) calls, under the Geneva:: namespace.
INSTALL(
	EXPORT GenevaTargets
	NAMESPACE Geneva::
	DESTINATION ${GEM_INSTALL_CMAKEDIR}
	FILE GenevaTargets.cmake
)

# Record whether this install was built with the MPI consumer: Geneva::courtier-mpi (and the MPI
# module) then carry MPI::MPI_CXX in their interface, and the config package must find MPI for it.
IF (GEM_MPI_CONSUMER_ENABLED)
	SET(GEM_INSTALLED_WITH_MPI TRUE)
ELSE ()
	SET(GEM_INSTALLED_WITH_MPI FALSE)
ENDIF ()

# Record whether this install was built with the CUDA backend: it is then compiled into
# Geneva::courtier. Its header is installed in any case (Inv 19), so a program can tell only from
# this variable whether using it will link.
IF (GEM_CUDA_BACKEND_ENABLED)
	SET(GEM_INSTALLED_WITH_CUDA_BACKEND TRUE)
ELSE ()
	SET(GEM_INSTALLED_WITH_CUDA_BACKEND FALSE)
ENDIF ()

# The list GENEVA_LIBRARIES of the package, and what the head of its file says of each library
LIST(TRANSFORM GEM_LIBNAMES REPLACE "^gemfony-" "Geneva::" OUTPUT_VARIABLE GEM_EXPORTED_LIBRARIES)
SET(GEM_EXPORTED_DESCRIPTIONS "")
FOREACH (_gem_lib IN LISTS GEM_LIBRARIES)
	STRING(APPEND GEM_EXPORTED_DESCRIPTIONS "#   Geneva::${_gem_lib} - ${GEM_DESCRIPTION_${_gem_lib}}\n")
ENDFOREACH ()

# Generate GenevaConfig.cmake from the template. PATH_VARS / INSTALL_DESTINATION
# allow the file to be relocatable.
CONFIGURE_PACKAGE_CONFIG_FILE(
	${PROJECT_SOURCE_DIR}/CMakeModules/GenevaConfig.cmake.in
	${CMAKE_CURRENT_BINARY_DIR}/GenevaConfig.cmake
	INSTALL_DESTINATION ${GEM_INSTALL_CMAKEDIR}
)

# Version compatibility policy: SameMinorVersion. Geneva's minor version encodes
# release vs. development series (even = production, odd = development) and the
# ABI of the shared libraries may change between minor releases, so a consumer
# that requested e.g. 2.0 must not silently be satisfied by 2.2.
WRITE_BASIC_PACKAGE_VERSION_FILE(
	${CMAKE_CURRENT_BINARY_DIR}/GenevaConfigVersion.cmake
	VERSION ${GEM_VERSION}
	COMPATIBILITY SameMinorVersion
)

SET(GEM_INSTALLED_CMAKE_MODULES
	# The individual-packaging helpers, so an out-of-tree consumer's find_package(Geneva) exposes
	# GENEVA_ADD_INDIVIDUAL_MODULE / GENEVA_DECLARE_MODULE (GenevaConfig.cmake includes this file).
	${PROJECT_SOURCE_DIR}/CMakeModules/GenevaIndividualModule.cmake
	# The config-materialization helper (GEM_MATERIALIZE_CONFIGS) and the quiet-run script it drives,
	# so an out-of-tree consumer materializes its configs from code defaults the same way the in-tree
	# examples do (GenevaConfig.cmake includes the former; the latter must sit next to it).
	${PROJECT_SOURCE_DIR}/CMakeModules/GemConfigMaterialization.cmake
	${PROJECT_SOURCE_DIR}/CMakeModules/GemRunQuiet.cmake
	# The stamp of a program (GEM_STAMP_PROGRAM; GenevaConfig.cmake includes it) and the script
	# that takes the commit of a tree for it, which must sit next to it.
	${PROJECT_SOURCE_DIR}/CMakeModules/GemProgramStamp.cmake
	${PROJECT_SOURCE_DIR}/CMakeModules/GemCommit.cmake
)
INSTALL(
	FILES
	${CMAKE_CURRENT_BINARY_DIR}/GenevaConfig.cmake
	${CMAKE_CURRENT_BINARY_DIR}/GenevaConfigVersion.cmake
	${GEM_INSTALLED_CMAKE_MODULES}
	DESTINATION ${GEM_INSTALL_CMAKEDIR}
)

# The same for a program built without CMake: <libdir>/pkgconfig/gemfony-<library>.pc
GEM_INSTALL_PKGCONFIG_FILES()

################################################################################
# The installation serves programs outside the tree: the build is installed into a fresh
# directory, the installation is moved, and the project template, the MPI module probe, the delay probe and small
# projects that use find_package(Geneva) are built against the moved installation, at the same time, and
# run, without LD_LIBRARY_PATH (CMakeModules/CheckInstalledPackage.cmake says how). Not registered in a
# sanitizer build: a program built without -fsanitize cannot run against instrumented libraries.
IF (GEM_BUILD_TESTS)
	IF (GEM_SANITIZER STREQUAL "none")
		# git makes the project template's copy a work tree of its own, whose commit its programs carry
		FIND_PACKAGE(Git QUIET)
		FIND_PACKAGE(PkgConfig QUIET)
		IF(NOT PKG_CONFIG_EXECUTABLE)
			MESSAGE(STATUS "The installed-package tests leave out the pkg-config files: pkg-config not found")
			SET(PKG_CONFIG_EXECUTABLE "")
		ENDIF()
		SET(_gem_installed_probe_args
			-DBUILD_DIR=${CMAKE_BINARY_DIR}
			-DSOURCE_DIR=${PROJECT_SOURCE_DIR}
			-DCXX_COMPILER=${CMAKE_CXX_COMPILER}
			-DCXX_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER}
			-DBUILD_TYPE=${CMAKE_BUILD_TYPE}
			-DBOOST_DIR=${Boost_DIR}
			-DCATCH2_DIR=${Catch2_DIR}
			-DWITH_MPI=${GEM_MPI_CONSUMER_ENABLED}
			-DMPIEXEC_EXECUTABLE=${MPIEXEC_EXECUTABLE}
			-DMPIEXEC_NUMPROC_FLAG=${MPIEXEC_NUMPROC_FLAG}
			-DMPIEXEC_PREFLAGS=${MPIEXEC_PREFLAGS}
			-DWITH_CUDA_BACKEND=${GEM_INSTALLED_WITH_CUDA_BACKEND}
			-DHAP_DEFINE=${GEM_HAP_PUBLIC_DEFINE}
			-DGIT=${GIT_EXECUTABLE}
			-DPKG_CONFIG=${PKG_CONFIG_EXECUTABLE}
			-DJOBS=4
			-DBINDIR=${CMAKE_INSTALL_BINDIR}
			-DCMAKE_MIN=${CMAKE_MINIMUM_REQUIRED_VERSION})
		# (Registered as an MPI test: the delay probe runs an MPI job under the build's launcher.)
		# The timeout guards against a hang only; how long the test may take is said by its size
		# label. Most of its time is the compilation of the probes, in the build type of the tree:
		# about 20 s on an idle host in a clang Debug build, about 75 s in a gcc RelWithDebInfo
		# build, and up to 105 s under the load of a full "ctest -j10" in a Release build; on a host
		# of 20 cores that ran two such test suites at once it went past 180 s. 600 s leave room for
		# that load without letting a hang wait long.
		GEM_ADD_MPI_TEST(
			NAME GenevaInstalledPackageProbes LIBRARY install SIZE L
			TIMEOUT 600
			COMMAND ${CMAKE_COMMAND} ${_gem_installed_probe_args}
				-P ${PROJECT_SOURCE_DIR}/CMakeModules/CheckInstalledPackage.cmake
		)

		# The installation with the four INSTALL_PREFIX_* locations set: the sources are configured
		# once more with them, as a library-only build, which is built, installed and served to the
		# same probes (CheckInstalledPackage.cmake, LAYOUT=absolute). It takes about 130 s on an idle
		# host (clang Debug), most of it the second build; the timeout guards against a hang only.
		GEM_ADD_MPI_TEST(
			NAME GenevaInstalledAbsoluteLayout LIBRARY install SIZE XL
			TIMEOUT 1200
			COMMAND ${CMAKE_COMMAND} ${_gem_installed_probe_args} -DLAYOUT=absolute
				-P ${PROJECT_SOURCE_DIR}/CMakeModules/CheckInstalledPackage.cmake
		)
	ELSE ()
		MESSAGE(STATUS "GenevaInstalledPackageProbes and GenevaInstalledAbsoluteLayout not "
			"registered: a sanitizer build (GEM_SANITIZER=${GEM_SANITIZER}) cannot serve "
			"uninstrumented programs")
	ENDIF ()
ENDIF ()

################################################################################
# Conventions of the tree that a test can check, without building anything.
IF (GEM_BUILD_TESTS)
	# Every library and program includes only the libraries of its layer (courtier nothing of hap).
	GEM_ADD_CONVENTION_TEST(LibraryLayersRespected SCRIPT CheckLibraryLayers.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/libs)

	# The global operator new/delete are defined only by the allocation hook of weft's test support.
	GEM_ADD_CONVENTION_TEST(GlobalAllocationFunctionsInHookOnly SCRIPT CheckGlobalAllocationFunctions.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/libs)

	# A standard facility that one supported standard library lacks is used only through its portable
	# name in common, so that a gate on one compiler cannot let a use pass that breaks the other.
	GEM_ADD_CONVENTION_TEST(PortableWrappersUsed SCRIPT CheckPortableWrappers.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/libs)

	# Every test runs with the temporary directory of its build tree (GemTestSize.cmake), so that two
	# test runs of different build trees at the same time do not share fixed names below /tmp.
	GEM_ADD_CONVENTION_TEST(TestTmpdirInBuildTree SCRIPT CheckTestTmpdir.cmake SIZE S
		ARGS -DBUILD_TREE=${CMAKE_BINARY_DIR})

	# Every test requires this fixture (GemTestSize.cmake): before the tests run, the configuration
	# files earlier runs wrote into the build tree are removed, those configure and the build write
	# (GEM_GENERATED_CONFIG_PATHS, complete here, after every library's directory) are kept.
	GET_PROPERTY(_generated_configs GLOBAL PROPERTY GEM_GENERATED_CONFIG_PATHS)
	STRING(REPLACE ";" "|" _generated_configs "${_generated_configs}")
	GEM_ADD_CONVENTION_TEST(${GEM_RUN_CONFIG_FIXTURE} SCRIPT GemRemoveRunConfig.cmake SIZE S
		PROPERTIES FIXTURES_SETUP ${GEM_RUN_CONFIG_FIXTURE}
		ARGS -DBUILD_DIR=${CMAKE_BINARY_DIR}
		-DSOURCE_DIR=${PROJECT_SOURCE_DIR} "-DKEEP=${_generated_configs}")
	# The check of the fixture: a file an older tree left reaches no test, a generated one stays.
	GEM_ADD_CONVENTION_TEST(RunWrittenConfigRemovedChecked SCRIPT CheckRunConfigRemoved.cmake SIZE S
		ARGS -DCTEST=${CMAKE_CTEST_COMMAND} -DBUILD_DIR=${CMAKE_BINARY_DIR}
		-DWORK=${CMAKE_BINARY_DIR}/RunWrittenConfigRemovedChecked -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
		-DPROGRAM=$<TARGET_FILE:geneva-optimize> -DREMOVER=${PROJECT_SOURCE_DIR}/CMakeModules/GemRemoveRunConfig.cmake -DFIXTURE=${GEM_RUN_CONFIG_FIXTURE})

	# The cache holds the build type the tree is built with (CMakeModules/CheckBuildTypeCached.cmake)
	GEM_ADD_CONVENTION_TEST(BuildTypeCached SCRIPT CheckBuildTypeCached.cmake SIZE S
		ARGS -DBUILD_DIR=${CMAKE_BINARY_DIR} -DSOURCE_DIR=${PROJECT_SOURCE_DIR})

	# Configure removes from the build tree the modules no target builds (GemRemoveStaleModules.cmake)
	GEM_ADD_CONVENTION_TEST(StaleModulesRemoved SCRIPT CheckStaleModulesRemoved.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DWORK_DIR=${CMAKE_BINARY_DIR}/StaleModulesRemoved
		-DCXX_COMPILER=${CMAKE_CXX_COMPILER} -DGENERATOR=${CMAKE_GENERATOR}
		-DCMAKE_MIN=${CMAKE_MINIMUM_REQUIRED_VERSION})

	# Every translation unit below libs/geneva/, the individual modules and object libraries
	# included, is compiled with hap's definition of the default random source
	# (CMakeModules/CheckModuleHapDefinition.cmake configures the sources once more to see it).
	GEM_ADD_CONVENTION_TEST(ModulesSeeHapDefinition SCRIPT CheckModuleHapDefinition.cmake SIZE M
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DWORK_DIR=${CMAKE_BINARY_DIR}/ModulesSeeHapDefinition
		-DCXX_COMPILER=${CMAKE_CXX_COMPILER} -DBOOST_DIR=${Boost_DIR})

	# Settings the build cannot honour stop the configure with a message that says what to do
	# (CMakeModules/CheckConfigureRefuses.cmake configures the sources once more per case):
	#   MpiWithoutLauncher  the MPI consumer required (on) with tests, but no MPI launcher
	#   OtherSystem         a system other than Linux (or, with a warning, macOS)
	#   MqttNotOnOrOff      GEM_BUILD_WITH_MQTT_CONSUMER other than on or off
	#   GemBuildType        GEM_BUILD_TYPE given instead of CMAKE_BUILD_TYPE
	#   MpiOnWithoutMpi     the MPI consumer required (on), but no MPI found
	#   MpiNotAutoOnOff     GEM_BUILD_WITH_MPI_CONSUMER other than auto, on or off
	#   CxxStandard98       a C++ standard below 23 whose number is larger (98)
	#   StdlibUnknown       GEM_STDLIB other than empty or libc++
	SET(_refuse_MpiWithoutLauncher
		"-DGEM_BUILD_WITH_MPI_CONSUMER=ON|-DGEM_BUILD_TESTS=ON|-DMPIEXEC_EXECUTABLE=" "openmpi-bin")
	SET(_refuse_OtherSystem "-DCMAKE_SYSTEM_NAME=FreeBSD" "not on FreeBSD")
	SET(_refuse_MqttNotOnOrOff "-DGEM_BUILD_WITH_MQTT_CONSUMER=auto" "is on or off, not 'auto'")
	SET(_refuse_GemBuildType "-DGEM_BUILD_TYPE=Debug" "GEM_BUILD_TYPE is gone: give the build type as CMAKE_BUILD_TYPE")
	SET(_refuse_MpiOnWithoutMpi "-DGEM_BUILD_WITH_MPI_CONSUMER=on|-DCMAKE_DISABLE_FIND_PACKAGE_MPI=ON"
		"GEM_BUILD_WITH_MPI_CONSUMER=on, but no MPI for C.. was found .Debian/Ubuntu: libopenmpi-dev")
	SET(_refuse_MpiNotAutoOnOff "-DGEM_BUILD_WITH_MPI_CONSUMER=maybe" "GEM_BUILD_WITH_MPI_CONSUMER must be auto.on.off, got 'maybe'")
	SET(_refuse_CxxStandard98 "-DCMAKE_CXX_STANDARD=98" "Geneva requires C..23 or newer, but CMAKE_CXX_STANDARD=98 was requested")
	SET(_refuse_StdlibUnknown "-DGEM_STDLIB=libstdc" "GEM_STDLIB .genevaConfig.gcfg: STDLIB. is empty or libc.., not 'libstdc'")
	FOREACH(_case MpiWithoutLauncher OtherSystem MqttNotOnOrOff GemBuildType MpiOnWithoutMpi MpiNotAutoOnOff
			CxxStandard98 StdlibUnknown)
		LIST(GET _refuse_${_case} 0 _args)
		LIST(GET _refuse_${_case} 1 _expect)
		GEM_ADD_CONVENTION_TEST(ConfigureRefuses_${_case} SCRIPT CheckConfigureRefuses.cmake SIZE M
			ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DWORK_DIR=${CMAKE_BINARY_DIR}/ConfigureRefuses_${_case}
			-DCXX_COMPILER=${CMAKE_CXX_COMPILER} -DBOOST_DIR=${Boost_DIR} "-DARGS=${_args}"
			"-DEXPECT=${_expect}")
	ENDFOREACH()

	# Every source under libs/ is laid out as .clang-format says. Formatters of different major
	# versions lay out the same code differently, so the test needs the major version the tree is
	# formatted with; GEM_CLANG_FORMAT (genevaConfig.gcfg: CLANG_FORMAT) names the binary.
	SET(_format_major 23)
	FIND_PROGRAM(GEM_CLANG_FORMAT NAMES clang-format DOC "clang-format for the test FormatClean")
	SET(_format_version "")
	IF(GEM_CLANG_FORMAT)
		EXECUTE_PROCESS(COMMAND ${GEM_CLANG_FORMAT} --version OUTPUT_VARIABLE _format_version
			ERROR_QUIET)
		STRING(REGEX MATCH "version ([0-9]+)\\." _format_version "${_format_version}")
		SET(_format_version "${CMAKE_MATCH_1}")
	ENDIF()
	IF(_format_version STREQUAL _format_major)
		GEM_ADD_CONVENTION_TEST(FormatClean SCRIPT CheckFormatClean.cmake SIZE S
			ARGS -DCLANG_FORMAT=${GEM_CLANG_FORMAT} -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/libs
			-DROOT_DIR=${PROJECT_SOURCE_DIR} -DSTYLE=${PROJECT_SOURCE_DIR}/.clang-format)
	ELSE ()
		MESSAGE(STATUS "FormatClean not registered: needs clang-format ${_format_major}, "
			"GEM_CLANG_FORMAT='${GEM_CLANG_FORMAT}' is version '${_format_version}'")
	ENDIF ()

	# clang-tidy reports nothing for the sources under libs/ (CheckTidyClean.cmake). Its checks
	# change between major versions, so the test needs the one the tree is clean with;
	# GEM_CLANG_TIDY (genevaConfig.gcfg: CLANG_TIDY) names the binary, run-clang-tidy beside it
	# runs it in parallel, and the compile commands must be clang's. scripts/gate.sh runs the same
	# check on the files a branch changes.
	SET(_tidy_major 23)
	FIND_PROGRAM(GEM_CLANG_TIDY NAMES clang-tidy DOC "clang-tidy for the test TidyClean")
	SET(_tidy_version "")
	SET(_tidy_runner "")
	IF(GEM_CLANG_TIDY)
		EXECUTE_PROCESS(COMMAND ${GEM_CLANG_TIDY} --version OUTPUT_VARIABLE _tidy_version ERROR_QUIET)
		STRING(REGEX MATCH "version ([0-9]+)\\." _tidy_version "${_tidy_version}")
		SET(_tidy_version "${CMAKE_MATCH_1}")
		GET_FILENAME_COMPONENT(_tidy_dir ${GEM_CLANG_TIDY} DIRECTORY)
		EXECUTE_PROCESS(COMMAND ${_tidy_dir}/run-clang-tidy -h RESULT_VARIABLE _tidy_status
			OUTPUT_QUIET ERROR_QUIET)
		IF(_tidy_status EQUAL 0)
			SET(_tidy_runner ${_tidy_dir}/run-clang-tidy)
		ENDIF()
	ENDIF()
	SET(GEM_RUN_CLANG_TIDY "${_tidy_runner}" CACHE INTERNAL "run-clang-tidy beside GEM_CLANG_TIDY")
	IF(GEM_STDLIB STREQUAL "libc++")
		# The maintainer's choice of the tests of this build: clang-tidy's findings depend on the
		# standard library (which of its functions are noexcept, what its headers declare), and the
		# tree is kept clean against the compiler's own one. The fallbacks that only a libc++ build
		# uses are linted there through the unit tests that call them directly.
		MESSAGE(STATUS "TidyClean not registered: a build against libc++ (GEM_STDLIB) is not linted; "
			"clang-tidy runs in a build against the compiler's own standard library")
	ELSEIF(_tidy_version STREQUAL _tidy_major AND _tidy_runner AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		# Compile commands for the project template, which is a project of its own; nothing builds this target
		FILE(GLOB _template_sources ${PROJECT_SOURCE_DIR}/libs/geneva/project-template/*.cpp
			${PROJECT_SOURCE_DIR}/libs/geneva/project-template/Tests/UnitTests/*.cpp)
		ADD_LIBRARY(GenevaProjectTemplateTidy OBJECT EXCLUDE_FROM_ALL ${_template_sources})
		TARGET_LINK_LIBRARIES(GenevaProjectTemplateTidy PRIVATE $<COMPILE_ONLY:${GENEVA_LIBNAME}>
			$<COMPILE_ONLY:Catch2::Catch2>)
		TARGET_INCLUDE_DIRECTORIES(GenevaProjectTemplateTidy PRIVATE ${PROJECT_SOURCE_DIR}/libs/geneva/project-template)
		SET_TARGET_PROPERTIES(GenevaProjectTemplateTidy PROPERTIES GEM_EXCLUDE_FROM_AGGREGATE TRUE)
		# It runs clang-tidy on every core, beside no other test
		GEM_ADD_CONVENTION_TEST(TidyClean SCRIPT CheckTidyClean.cmake SIZE XL TIMEOUT 3600
			PROPERTIES RUN_SERIAL TRUE
			ARGS -DRUN_CLANG_TIDY=${_tidy_runner} -DCLANG_TIDY=${GEM_CLANG_TIDY}
			-DSOURCE_DIR=${PROJECT_SOURCE_DIR}/libs -DBUILD_DIR=${CMAKE_BINARY_DIR}
			-DWORK_DIR=${CMAKE_BINARY_DIR}/TidyClean)
	ELSE ()
		MESSAGE(STATUS "TidyClean not registered: needs clang-tidy ${_tidy_major} with run-clang-tidy "
			"beside it and a clang build, GEM_CLANG_TIDY='${GEM_CLANG_TIDY}' is version "
			"'${_tidy_version}', run-clang-tidy '${_tidy_runner}', compiler ${CMAKE_CXX_COMPILER_ID}")
	ENDIF ()

	# The build driver reports a failed configuration by its exit status.
	GEM_ADD_CONVENTION_TEST(BuildScriptFailsWhenCMakeFails SCRIPT CheckBuildScriptStatus.cmake SIZE S
		ARGS -DSCRIPT=${PROJECT_SOURCE_DIR}/scripts/build.sh -DWORK_DIR=${PROJECT_BINARY_DIR}/buildScriptStatus)

	# The build driver reads scripts/genevaConfig.gcfg first; the user's .gcfg overrides it.
	GEM_ADD_CONVENTION_TEST(BuildScriptReadsDefaultConfig SCRIPT CheckBuildScriptDefaults.cmake SIZE S
		ARGS -DSCRIPT=${PROJECT_SOURCE_DIR}/scripts/build.sh
		-DWORK_DIR=${PROJECT_BINARY_DIR}/buildScriptDefaults)

	# The gate refuses a second gate in the same build directory (a lock, not a process check).
	GEM_ADD_CONVENTION_TEST(GateRefusesSecondGate SCRIPT CheckGateLock.cmake SIZE S
		ARGS -DSCRIPT=${PROJECT_SOURCE_DIR}/scripts/gate.sh -DWORK_DIR=${PROJECT_BINARY_DIR}/gateLock)

	# A direct cmake call has the defaults of scripts/genevaConfig.gcfg (configures the sources once
	# more, without settings).
	GEM_ADD_CONVENTION_TEST(DirectConfigureAsDefaultConfig SCRIPT CheckDirectConfigureDefaults.cmake SIZE M
		ARGS -DSCRIPT=${PROJECT_SOURCE_DIR}/scripts/build.sh -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
		-DWORK_DIR=${PROJECT_BINARY_DIR}/DirectConfigureAsDefaultConfig -DCXX_COMPILER=${CMAKE_CXX_COMPILER}
		-DBOOST_DIR=${Boost_DIR})

	# The sources also configure and generate with a second cmake, GEM_SECOND_CMAKE (genevaConfig.gcfg:
	# SECOND_CMAKE), for example the newest release: a newer CMake may judge the target graph more
	# strictly than the one of this build. Registered only where one is named.
	SET(GEM_SECOND_CMAKE "" CACHE FILEPATH "A second cmake for the test ConfigureWithSecondCMake")
	IF(GEM_SECOND_CMAKE)
		GEM_REGISTER_TEST(ConfigureWithSecondCMake LIBRARY conventions SIZE M
			COMMAND ${GEM_SECOND_CMAKE} --fresh -S ${PROJECT_SOURCE_DIR}
			-B ${PROJECT_BINARY_DIR}/ConfigureWithSecondCMake -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
			-DBoost_DIR=${Boost_DIR})
	ENDIF()

	# The tracked CMakePresets.json is what build.sh generates from scripts/genevaConfig.gcfg, the one
	# home of the default settings.
	GEM_ADD_CONVENTION_TEST(PresetsFromDefaultConfig SCRIPT CheckPresetsGenerated.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR})

	# The container build (containers/geneva/Containerfile) copies what .dockerignore lets in: every
	# top-level entry that the build and its tests read must be among it.
	GEM_ADD_CONVENTION_TEST(ContainerContextComplete SCRIPT CheckContainerContext.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR})

	# The binary packages (cpack -G DEB / RPM) depend on the distribution's Boost and, with the MPI
	# consumer, Open MPI development packages, and carry a version dpkg and rpm accept.
	STRING(REPLACE ";" "," _gem_boost_components "${GEM_BOOST_LIBS}")
	GEM_ADD_CONVENTION_TEST(PackageSettings LIBRARY install SCRIPT CheckPackageSettings.cmake SIZE S
		ARGS -DCONFIG=${PROJECT_BINARY_DIR}/CPackConfig.cmake -DMIN_BOOST=${GEM_MIN_BOOST_VERSION}
		-DCOMPONENTS=${_gem_boost_components} -DMPI=${GEM_INSTALLED_WITH_MPI})

	# The host-list helpers end with a status other than 0 when they stop at an error.
	GEM_ADD_CONVENTION_TEST(HostListScriptsReportErrors SCRIPT CheckHostListStatus.cmake SIZE S
		ARGS -DSCRIPT_DIR=${PROJECT_SOURCE_DIR}/scripts -DWORK_DIR=${PROJECT_BINARY_DIR}/hostListStatus)

	# scripts/gate.sh and scripts/verify.sh are green exactly when a build directory is clean.
	SET(_test_gate GateScriptVerdicts)
	SET(_test_verify VerifyScriptVerdicts)
	FOREACH(_part gate verify)
		# Run as verify.sh runs the tests of a sanitizer build: with GEM_GATE_TESTS_ONLY=1, which the
		# gate.sh and verify.sh of the probes must not inherit
		GEM_ADD_CONVENTION_TEST(${_test_${_part}} SCRIPT CheckGateScript.cmake SIZE S
			PROPERTIES ENVIRONMENT "GEM_GATE_TESTS_ONLY=1"
			ARGS -DPART=${_part}
			-DSCRIPT=${PROJECT_SOURCE_DIR}/scripts/gate.sh
			-DVERIFY_SCRIPT=${PROJECT_SOURCE_DIR}/scripts/verify.sh
			-DWORK_DIR=${PROJECT_BINARY_DIR}/${_part}ScriptVerdicts
			-DCMAKE_MIN=${CMAKE_MINIMUM_REQUIRED_VERSION})
	ENDFOREACH()

	# Every test carries the label of its owner: its library, or conventions, install or harness.
	GEM_ADD_CONVENTION_TEST(TestsCarryOwner SCRIPT CheckTestLabels.cmake SIZE M
		ARGS -DCTEST=${CMAKE_CTEST_COMMAND} -DBUILD_DIR=${CMAKE_BINARY_DIR})

	# Every Catch2 test case can be selected by its full name (no , [ ] " or \ in a name).
	GEM_ADD_CONVENTION_TEST(TestCaseNamesSelectable SCRIPT CheckTestCaseNames.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/libs)

	# Every snippet marker the manual extracts by (//! [name], #! [name]) has its partner in its
	# file (Invariant 27).
	GEM_ADD_CONVENTION_TEST(SnippetMarkersPaired SCRIPT CheckSnippetMarkers.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/libs)

	# Every program and test of the tree is declared through the functions of GemPrograms.cmake.
	GEM_ADD_CONVENTION_TEST(ProgramsAndTestsDeclared SCRIPT CheckProgramsDeclared.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR})

	# A NOLINT of cppcoreguidelines-special-member-functions sits on the class's name line, where
	# clang-tidy reports the check (elsewhere it suppresses nothing).
	GEM_ADD_CONVENTION_TEST(SpecialMemberNolintEffective SCRIPT CheckSpecialMemberNolint.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/libs)

	# A Doxygen comment of more than one line is a /** ... */ block, not a run of /// lines
	# (CODING-STYLE.md, section 3).
	GEM_ADD_CONVENTION_TEST(MultiLineDocCommentsAreBlocks SCRIPT CheckDocCommentBlocks.cmake SIZE S
		ARGS -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/libs)

	# No name under libs/ carries a "frozen public name" NOLINT marker any more (section 4.4 of the
	# coding style): the names follow the rules, and a name that cannot is suppressed with its reason.
	GEM_ADD_CONVENTION_TEST(FrozenNameMarkersCapped SCRIPT CheckListCeiling.cmake SIZE S
		ARGS -DTEST_NAME=FrozenNameMarkersCapped -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/libs
		"-DPATTERN=NOLINT(NEXTLINE|BEGIN)?\\(.*\\).*frozen public name" -DCEILING=0
		"-DHINT=A new name follows section 4 of the coding style instead of carrying a marker:")

	# What a class derived from GGenomeT sees on this-> (docs/api-surface/genome-this.txt, one member
	# per line): the number of members is at most this ceiling. A change that takes members away
	# lowers the ceiling to the new count.
	GEM_ADD_CONVENTION_TEST(GenomeThisMembersCapped SCRIPT CheckListCeiling.cmake SIZE S
		ARGS -DTEST_NAME=GenomeThisMembersCapped
		-DLIST_FILE=${PROJECT_SOURCE_DIR}/docs/api-surface/genome-this.txt -DCEILING=210
		"-DHINT=A public or protected member added to a class that problem classes inherit from is offered on this-> in every problem: keep it out of that part of the class")

	# A class template ends with T, and an enumerator of a scoped enum does not repeat the name of its
	# type (sections 4.3 and 4.7 of the coding style).
	FIND_PACKAGE(Python3 COMPONENTS Interpreter QUIET)
	IF(Python3_Interpreter_FOUND)
		GEM_REGISTER_TEST(ClassTemplatesEndInT LIBRARY conventions SIZE S
			COMMAND ${Python3_EXECUTABLE} -B -I ${PROJECT_SOURCE_DIR}/CMakeModules/CheckNamingConventions.py
			class-templates ${PROJECT_SOURCE_DIR}/libs)
		GEM_REGISTER_TEST(EnumeratorsNotRepeatingType LIBRARY conventions SIZE S
			COMMAND ${Python3_EXECUTABLE} -B -I ${PROJECT_SOURCE_DIR}/CMakeModules/CheckNamingConventions.py
			enumerators ${PROJECT_SOURCE_DIR}/libs)
		# No line inside a snippet-marked region is wider than 100 columns (Invariant 27)
		GEM_REGISTER_TEST(SnippetLinesNotWide LIBRARY conventions SIZE S
			COMMAND ${Python3_EXECUTABLE} -B -I ${PROJECT_SOURCE_DIR}/CMakeModules/CheckSnippetWidth.py
			${PROJECT_SOURCE_DIR}/libs)
		# The checks themselves: a fixture of each form of declaration they read (CMakeModules/tests/fixtures)
		GEM_REGISTER_TEST(ConventionChecksUnitTests LIBRARY conventions SIZE S
			COMMAND ${CMAKE_COMMAND} -E env PYTHONDONTWRITEBYTECODE=1 CMAKE_COMMAND=${CMAKE_COMMAND}
			${Python3_EXECUTABLE} -B -m unittest discover -s ${PROJECT_SOURCE_DIR}/CMakeModules/tests
				-p test_convention_checks.py)
	ELSE()
		MESSAGE(STATUS "ClassTemplatesEndInT, EnumeratorsNotRepeatingType, SnippetLinesNotWide and ConventionChecksUnitTests "
			"not registered: no Python 3 interpreter found")
	ENDIF()

	# Doxygen reports no warning about the libraries' documentation beyond the few that
	# CMakeModules/DoxygenWarningsAllowed.txt lists with their reason. Needs Doxygen, like the doc
	# targets.
	IF (DOXYGEN_FOUND)
		GEM_ADD_CONVENTION_TEST(DoxygenWarningsOnlyAllowed SCRIPT CheckDoxygenWarnings.cmake SIZE M
			ARGS -DDOXYGEN=${DOXYGEN_EXECUTABLE} -DBUILD_DIR=${CMAKE_BINARY_DIR}
			-DSOURCE_DIR=${PROJECT_SOURCE_DIR}
			-DALLOWED=${PROJECT_SOURCE_DIR}/CMakeModules/DoxygenWarningsAllowed.txt)
	ELSE ()
		MESSAGE(STATUS "DoxygenWarningsOnlyAllowed not registered: Doxygen not found")
	ENDIF ()

	# The public surface a user's program and files name (docs/api-surface/, CMakeModules/ApiSurface.py
	# says what each list holds) is read from this build and compared with the tracked lists, so that
	# no renamed, removed or added name reaches a user unseen. "make api-surface" rewrites the lists
	# (into the source tree, like config-reference: an opt-in target). A Python 3 interpreter is an
	# external dependency of the test, as for ReleaseHarnessUnitTests.
	FIND_PACKAGE(Python3 COMPONENTS Interpreter QUIET)
	IF (Python3_Interpreter_FOUND AND TARGET GSimpleOptimizer)
		SET(_api_accept "cmake --build ${CMAKE_BINARY_DIR} --target api-surface")
		SET(_api_surface ${Python3_EXECUTABLE} -B -I ${PROJECT_SOURCE_DIR}/CMakeModules/ApiSurface.py
			--dest ${PROJECT_SOURCE_DIR}/docs/api-surface --accept ${_api_accept})
		STRING(REPLACE ";" "," _api_modules "${GEM_INSTALLED_CMAKE_MODULES}")
		SET(_api_programs --optimizer $<TARGET_FILE:geneva-optimize>
			--config-generator $<TARGET_FILE:GSimpleOptimizer> --cmake-modules ${_api_modules}
			--package-config ${CMAKE_BINARY_DIR}/GenevaConfig.cmake
			--exported-targets ${CMAKE_BINARY_DIR}/CMakeFiles/Export
			--pkg-config ${CMAKE_BINARY_DIR}/pkgconfig
			--build-config ${PROJECT_SOURCE_DIR}/scripts/genevaConfig.gcfg)
		# The guide's code blocks and the @code blocks of three class comments are compared with the programs
		# of libs/geneva/docprograms/guide/
		GEM_REGISTER_TEST(ApiSurfaceUnchanged LIBRARY conventions SIZE S
			COMMAND ${_api_surface} ${_api_programs}
			--guide ${PROJECT_SOURCE_DIR}/docs/writing-optimization-problems.md
			${PROJECT_SOURCE_DIR}/libs/geneva/include/geneva/genome/GGenomeT.hpp
			${PROJECT_SOURCE_DIR}/libs/geneva/include/geneva/genome/GIndividualFactoryT.hpp
			${PROJECT_SOURCE_DIR}/libs/common/include/common/GSettings.hpp
			--mode check --work ${CMAKE_BINARY_DIR}/ApiSurfaceUnchanged)
		# The driver's own unit tests (CMakeModules/tests): how it reads the help texts
		GEM_REGISTER_TEST(ApiSurfaceDriverTests LIBRARY conventions SIZE S
			COMMAND ${CMAKE_COMMAND} -E env PYTHONDONTWRITEBYTECODE=1 ${Python3_EXECUTABLE} -B -m unittest discover
				-s ${PROJECT_SOURCE_DIR}/CMakeModules/tests -p test_api_surface.py)
		# The public members of the classes a program names are read from Doxygen's XML of the headers
		# (courtier's for the members a problem inherits from it, weft's for the hooks a codec of a
		# user may offer), with the configuration of doc-geneva. Without Doxygen this part is neither
		# compared nor rewritten.
		SET(_api_members "")
		IF (DOXYGEN_FOUND)
			SET(_api_members --doxygen ${DOXYGEN_EXECUTABLE}
				--doxyfile ${CMAKE_BINARY_DIR}/libs/geneva/doc/Doxyfile
				--doxygen-input
				${PROJECT_SOURCE_DIR}/libs/weft/include ${PROJECT_SOURCE_DIR}/libs/common/include
				${PROJECT_SOURCE_DIR}/libs/courtier/include ${PROJECT_SOURCE_DIR}/libs/geneva/include)
			GEM_REGISTER_TEST(ApiSurfaceMembersUnchanged LIBRARY conventions SIZE S
				COMMAND ${_api_surface} ${_api_members}
				--mode check --work ${CMAKE_BINARY_DIR}/ApiSurfaceMembersUnchanged)
		ELSE ()
			MESSAGE(STATUS "ApiSurfaceMembersUnchanged not registered, and api-surface does not "
				"rewrite docs/api-surface/members.txt: Doxygen not found")
		ENDIF ()
		ADD_CUSTOM_TARGET(api-surface
			COMMAND ${_api_surface} ${_api_programs} ${_api_members}
				--mode generate --work ${CMAKE_BINARY_DIR}/api-surface-gen
			COMMENT "Regenerating the lists of the public surface in docs/api-surface/"
			VERBATIM)
		ADD_DEPENDENCIES(api-surface geneva-optimize GSimpleOptimizer)
		SET_TARGET_PROPERTIES(api-surface PROPERTIES GEM_EXCLUDE_FROM_AGGREGATE TRUE)
	ELSE ()
		MESSAGE(STATUS "ApiSurfaceUnchanged and ApiSurfaceMembersUnchanged not registered: need "
			"Python 3 and the examples (GSimpleOptimizer writes the configuration files listed)")
	ENDIF ()

	# Every installed header compiles on its own (Inv 19: the installed header set is
	# self-contained), so a user may include any one of them first: CMake compiles a source per header,
	# which includes only that header, in a target outside "all" that the test builds in parallel. One
	# target stands for all libraries, because the headers below testing/ need Catch2's, too, and those
	# that need mpi.h, directly or through another header, the MPI library, which only an MPI build has.
	INCLUDE(GemHeadersNeedingMpi)
	ADD_LIBRARY(HeadersCompileAlone INTERFACE)
	TARGET_LINK_LIBRARIES(HeadersCompileAlone INTERFACE $<COMPILE_ONLY:${GENEVA_LIBNAME}>
		$<COMPILE_ONLY:Catch2::Catch2>)
	IF(TARGET ${COURTIER_MPI_LIBNAME})
		TARGET_LINK_LIBRARIES(HeadersCompileAlone INTERFACE $<COMPILE_ONLY:${COURTIER_MPI_LIBNAME}>)
	ELSE()
		MESSAGE(STATUS "HeadersCompileAlone leaves out the headers that need mpi.h: no MPI in this build")
	ENDIF()
	FOREACH(_lib IN LISTS GEM_LIBRARIES)
		GET_TARGET_PROPERTY(_headers gemfony-${_lib} HEADER_SET)
		GET_TARGET_PROPERTY(_dirs gemfony-${_lib} HEADER_DIRS)
		IF(NOT TARGET ${COURTIER_MPI_LIBNAME})
			SET(_include_dir ${PROJECT_SOURCE_DIR}/libs/${_lib}/include)
			gem_headers_needing_mpi(${_include_dir} _needing_mpi)
			LIST(TRANSFORM _needing_mpi PREPEND ${_include_dir}/)
			LIST(REMOVE_ITEM _headers ${_needing_mpi})
		ENDIF()
		TARGET_SOURCES(HeadersCompileAlone INTERFACE FILE_SET HEADERS BASE_DIRS ${_dirs} FILES ${_headers})
	ENDFOREACH()
	SET_TARGET_PROPERTIES(HeadersCompileAlone PROPERTIES VERIFY_INTERFACE_HEADER_SETS TRUE)
	GEM_REGISTER_TEST(HeadersCompileAlone LIBRARY conventions SIZE L
		COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR}
			--target HeadersCompileAlone_verify_interface_header_sets --parallel 8)
	# The headers a build without MPI leaves out include those that need mpi.h only through another
	# header (the MPI consumer's), not only those of courtier/mpi/.
	GEM_ADD_CONVENTION_TEST(HeadersNeedingMpiFound SCRIPT GemHeadersNeedingMpi.cmake SIZE S
		ARGS -DINCLUDE_DIR=${PROJECT_SOURCE_DIR}/libs/courtier/include
		"-DEXPECT=courtier/mpi/GMPICalls.hpp;courtier/consumers/GMPIConsumerT.hpp;courtier/consumers/GMPIConsumerProviderT.hpp")

	# The rule of CheckFigureTitles.cmake on two figures of one pad with a canvas label: a series
	# with a blank title (the plotting library's " " for an unlabelled series) shows no second
	# title, a labelled one does.
	SET(_titles_dir ${CMAKE_BINARY_DIR}/CheckFigureTitles)
	FOREACH(_case blank labelled)
		IF(_case STREQUAL "blank")
			SET(_series_title " ")
		ELSE()
			SET(_series_title "a series")
		ENDIF()
		FILE(WRITE ${_titles_dir}/${_case}.C
			"TPaveLabel* canvasTitle = new TPaveLabel(0.2,0.95,0.8,0.99, \"A figure\");\n"
			"graphPad->cd(1);\n"
			"graph_0->SetTitle(\"${_series_title}\");\n")
		GEM_ADD_CONVENTION_TEST(CheckFigureTitlesRule_${_case} SCRIPT CheckFigureTitles.cmake SIZE S
			ARGS -DFIGURES=${_titles_dir}/${_case}.C)
	ENDFOREACH()
	SET_TESTS_PROPERTIES(CheckFigureTitlesRule_labelled PROPERTIES
		PASS_REGULAR_EXPRESSION "one pad, two titles: the canvas label \"A figure\"")

	# Where a build takes the commit of the sources from (GemCommit.cmake), on made-up source
	# trees, and how a program is stamped with it. Need git, to make the work trees among them.
	FIND_PACKAGE(Git QUIET)
	IF (GIT_FOUND)
		GEM_ADD_CONVENTION_TEST(GemCommitSources SCRIPT CheckGemCommit.cmake SIZE S
			ARGS -DSCRIPT=${PROJECT_SOURCE_DIR}/CMakeModules/GemCommit.cmake -DGIT=${GIT_EXECUTABLE}
			-DWORK=${CMAKE_BINARY_DIR}/GemCommitSources)
		# How GEM_STAMP_PROGRAM (GemProgramStamp.cmake) stamps a user's program, in made-up
		# projects (configured, not compiled).
		GEM_ADD_CONVENTION_TEST(GemProgramStamp SCRIPT CheckGemProgramStamp.cmake SIZE M
			ARGS -DMODULE=${PROJECT_SOURCE_DIR}/CMakeModules/GemProgramStamp.cmake -DGIT=${GIT_EXECUTABLE}
			-DCXX_COMPILER=${CMAKE_CXX_COMPILER} -DWORK=${CMAKE_BINARY_DIR}/GemProgramStamp
			-DCMAKE_MIN=${CMAKE_MINIMUM_REQUIRED_VERSION})
	ELSE ()
		MESSAGE(STATUS "GemCommitSources and GemProgramStamp not registered: git not found")
	ENDIF ()

	# The runner of the tests that start MPI jobs (GemMpiTest.cmake) gives two runs at the same
	# time two directories for Open MPI's files and removes each, also after a failure and at its
	# bound; a job whose pid a killed job had starts all the same; and every entry that names the
	# MPI launcher runs under it.
	IF (MPIEXEC_EXECUTABLE)
		SET(_launcher -DMPIEXEC=${MPIEXEC_EXECUTABLE})
	ELSE ()
		SET(_launcher "")
	ENDIF ()
	GEM_ADD_CONVENTION_TEST(GemMpiTestDirectories SCRIPT CheckMpiTestDirectories.cmake SIZE S
		ARGS -DRUNNER=${GEM_MPI_TEST_RUNNER} -DWORK=${CMAKE_BINARY_DIR}/GemMpiTestDirectories ${_launcher})
	IF (MPIEXEC_EXECUTABLE)
		GEM_ADD_CONVENTION_TEST(GemMpiTestsRegistered SCRIPT CheckMpiTestRegistrations.cmake SIZE S
			ARGS -DCTEST=${CMAKE_CTEST_COMMAND} -DBUILD_DIR=${CMAKE_BINARY_DIR} -DMPIEXEC=${MPIEXEC_EXECUTABLE}
			-DRUNNER=${GEM_MPI_TEST_RUNNER} -DMARGIN=${GEM_MPI_TEST_MARGIN})
	ENDIF ()

	# The release harness's own unit tests (ReleaseTests/tests). A Python 3 interpreter is an
	# external dependency of the test, not of the build, so it is registered only where configure
	# finds one. -B and PYTHONDONTWRITEBYTECODE: no __pycache__ is written into the source tree.
	FIND_PACKAGE(Python3 COMPONENTS Interpreter QUIET)
	IF (Python3_Interpreter_FOUND)
		GEM_REGISTER_TEST(ReleaseHarnessUnitTests LIBRARY harness SIZE S
			COMMAND ${CMAKE_COMMAND} -E env PYTHONDONTWRITEBYTECODE=1 ${Python3_EXECUTABLE} -B -m unittest discover
				-s ${PROJECT_SOURCE_DIR}/ReleaseTests/tests)
	ELSE ()
		MESSAGE(STATUS "ReleaseHarnessUnitTests not registered: no Python 3 interpreter found")
	ENDIF ()
ENDIF ()

################################################################################
# Everything that can be compiled: <library>-all is a library with its programs and its documentation
LIST (TRANSFORM GEM_LIBRARIES APPEND "-all" OUTPUT_VARIABLE _gem_all)
ADD_CUSTOM_TARGET( "gemfony-build-all" DEPENDS core ${_gem_all}
	COMMENT "Build the entire Gemfony library collection"
)

################################################################################
# Additional information files to be copied

SET ( INFORMATIONFILES
	docs/CHANGES-2.0.md
	CHANGES
	CREDITS
	INSTALL
	LICENSE
	NOTICE
	README
)

INSTALL ( FILES ${INFORMATIONFILES} DESTINATION ${INSTALL_PREFIX_DOCS} )

################################################################################
# The reference documentation of all libraries
IF (DOXYGEN_FOUND)
	LIST (TRANSFORM GEM_LIBRARIES PREPEND "doc-" OUTPUT_VARIABLE _gem_docs)
	ADD_CUSTOM_TARGET (doc DEPENDS ${_gem_docs}
		COMMENT "Generating aggregated Doxygen documentation for all Geneva libraries."
	)
ENDIF ()

################################################################################
# Binary packages: after a build, "cpack -G DEB" (needs dpkg-dev) or "cpack -G RPM" (needs rpm-build)
# in the build directory packs what "make install" installs, below CMAKE_INSTALL_PREFIX. The package
# depends on the distribution's Boost development packages, which find_package(Geneva) needs, and,
# with the MPI consumer, on its Open MPI development package; dpkg-shlibdeps and rpmbuild add the
# run-time libraries that the packed libraries and programs link. The test PackageSettings checks
# the generated CPackConfig.cmake.

SET(CPACK_PACKAGE_NAME "geneva-opt")
SET(CPACK_PACKAGE_DESCRIPTION_SUMMARY "The Geneva optimization library")

# The long description; each generator puts the summary above it and formats it itself.
SET(CPACK_PACKAGE_DESCRIPTION
"This is the Geneva optimization library. As the name suggests --it stands for
'Grid-enabled evolutionary algorithms'--, Geneva aims to provide the necessary
tools to perform parametric optimization in parallel on devices ranging from
multi-processor machines over clusters all the way to Grids and Cloud installations.
Geneva does not want to be the fastest library of evolutionary algorithms on
single-processor machines, but is instead targeted at large scale problems,
where the evaluation of a single candidate solution will typically take longer
than a few seconds."
)

SET(CPACK_PACKAGE_VENDOR "The Geneva project")
SET(CPACK_PACKAGE_CONTACT "The Geneva project <geneva@gemfony.eu>")
SET(CPACK_PACKAGE_VERSION_MAJOR ${VERSION_MAJOR})
SET(CPACK_PACKAGE_VERSION_MINOR ${VERSION_MINOR})
SET(CPACK_PACKAGE_VERSION_PATCH ${VERSION_PATCH})
SET(CPACK_PACKAGE_VERSION ${GEM_VERSION_PACKAGE})
SET(CPACK_PACKAGING_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")
# The directories of a package do not follow the umask of whoever builds it
SET(CPACK_INSTALL_DEFAULT_DIRECTORY_PERMISSIONS
	OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

# DEB specific variables. The Boost packages follow GEM_BOOST_LIBS (libboost-<component>-dev, "_"
# written as "-"), beside libboost-dev for the headers.
SET(CPACK_DEBIAN_PACKAGE_SECTION "science")
SET(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
SET(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
SET(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
SET(_gem_deb_depends "libboost-dev (>= ${GEM_MIN_BOOST_VERSION})")
SET(_gem_rpm_requires "boost-devel >= ${GEM_MIN_BOOST_VERSION}")
FOREACH(_gem_component IN LISTS GEM_BOOST_LIBS)
	STRING(REPLACE "_" "-" _gem_component "${_gem_component}")
	STRING(APPEND _gem_deb_depends ", libboost-${_gem_component}-dev (>= ${GEM_MIN_BOOST_VERSION})")
ENDFOREACH()
IF(GEM_INSTALLED_WITH_MPI)
	STRING(APPEND _gem_deb_depends ", libopenmpi-dev")
	STRING(APPEND _gem_rpm_requires ", openmpi-devel")
ENDIF()
SET(CPACK_DEBIAN_PACKAGE_DEPENDS "${_gem_deb_depends}")

# RPM specific variables. boost-devel carries every Boost component's development files.
SET(CPACK_RPM_PACKAGE_DESCRIPTION "${CPACK_PACKAGE_DESCRIPTION}")
SET(CPACK_RPM_PACKAGE_LICENSE "Apache-2.0")
SET(CPACK_RPM_PACKAGE_GROUP "Sciences/Libraries")
SET(CPACK_RPM_PACKAGE_REQUIRES "${_gem_rpm_requires}")
SET(CPACK_RPM_FILE_NAME RPM-DEFAULT)
# The installed run paths end with the absolute library directory (CommonGemBuild.cmake), which
# rpmbuild's check-rpaths rejects outside the system's library directories unless QA_RPATHS
# allows it (0x0002).
SET(CPACK_RPM_SPEC_MORE_DEFINE "%global __brp_check_rpaths QA_RPATHS=0x0002 %{?__brp_check_rpaths}")

INCLUDE(CPack)

################################################################################
# Done
