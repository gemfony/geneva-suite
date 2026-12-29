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
#
# Driver for the test GenevaInstalledPackageProbes: the build is installed, the
# installation is moved, and programs outside the tree are built against the
# moved installation and run, as a user's own project would.
#
#  1. "cmake --install" of the build into a fresh directory (mktemp -d) as prefix;
#  2. that installation is renamed: nothing in it may still name the prefix it
#     was installed to (the exported targets, the config package, the run paths);
#     a staged install (DESTDIR) is usable in the same way; it carries none of the
#     collection's CMake modules outside the config package (not CommonGemBuild.cmake,
#     which builds the collection itself);
#     every installed library, module and program must then resolve all its
#     dependencies through its own run path (ldd, without LD_LIBRARY_PATH), and
#     every installed configuration directory must lie beside the program or module
#     that reads it, which finds it as ./config when started in its directory;
#  3. the project template (libs/geneva/project-template), copied into a git work tree of its
#     own, is configured standalone, in another build type than Geneva's, with
#     find_package(Geneva CONFIG) against the moved installation and GStarter is built, which also runs it once in the build
#     tree (its configuration files are written by the program itself at build
#     time); its unit test, which uses the installed standard-test harness, is built
#     and run; GStarter carries the commit of that tree, the identity
#     GEM_STAMP_PROGRAM stamps it with (the stamp's source names it and its
#     object is part of the program's link); the project template is then
#     installed, configured with CMAKE_INSTALL_RPATH_USE_LINK_PATH, and the
#     installed GStarter is run, and the project template's module is run by the installed
#     geneva-optimize. A program linked by hand with -L, -l and
#     -Wl,-rpath is run as well. INSTALL ("Finding the libraries at run time on
#     Linux") states what these runs show; all of them run without LD_LIBRARY_PATH;
#  3d. the pkg-config files name this installation, its layers and a version that orders a beta
#     before its release; the Makefile that INSTALL shows ("Consuming Geneva from your own project")
#     builds the example GQuickStart with nothing but them, and weft's example quickstart with
#     gemfony-weft in place of gemfony-geneva, and both run. Without pkg-config or make this lane is
#     left out, and a line "SKIPPED lane pkg-config: ..." of the output says so;
#  3c. geneva-optimize lies in <prefix>/<CMAKE_INSTALL_BINDIR>, the individual modules shipped
#     with Geneva in lib/, and the program runs the shipped GFunctionIndividual, named by its plain
#     name, for two iterations;
#  4. with the MPI consumer: the MPI module probe
#     (libs/geneva/tests/OutOfTree/MpiModuleProbe) is configured, built and run,
#     without LD_LIBRARY_PATH, so the run paths of the installed libraries and of
#     the module have to suffice;
#  4b. the delay probe (libs/geneva/tests/OutOfTree/DelayProbe), a user's program with the
#     GDelayIndividual that libgemfony-geneva carries and an evolutionary algorithm built in code, is
#     configured, built and run for two iterations with the local consumer and, when Geneva has the
#     MPI consumer, in an MPI job of three processes (-c mpi), without LD_LIBRARY_PATH;
#  5. the config package says whether the installation has the MPI consumer
#     (GENEVA_MPI) and the CUDA backend (GENEVA_CUDA_BACKEND), as the build was configured,
#     gives Geneva::hap the compile definition the libraries were compiled with (the
#     source of Gem::Hap::GRandom), and keeps the layers: Geneva::courtier does not link Geneva::hap, Geneva::geneva does.
# Configuring a project against the installation (steps 3 and 5) prints no CMake
# warning.
#
# With -DLAYOUT=absolute (the test GenevaInstalledAbsoluteLayout) the four INSTALL_PREFIX_*
# locations are tested instead: the install rules are fixed when a build is configured, so the
# sources are configured once more, as a library-only build (no tests, examples, benchmarks, MPI or
# CUDA), with headers, libraries, documentation and data in four directories of their own beside
# CMAKE_INSTALL_PREFIX (which then holds bin/ only). That build is built and installed, not moved
# (such an installation names its absolute directories, INSTALL says so), and the lanes ldd,
# project template, programs, handlinked and pkg-config run against it; the config package is found through
# Geneva_DIR.
#
# The ldd check and steps 3 to 5 do not depend on each other. Each runs as a "lane": this script
# started once more with -DLANE=<name>, all lanes at the same time, each writing
# its own logs. The test then takes as long as its longest lane (the project template),
# not as the sum of them. The probes are built with Ninja where it is found
# (an object library and the program that uses it are compiled at the same time;
# make compiles them one after the other) and with the build's compiler launcher
# (e.g. ccache), if it has one.
#
# On success the directory is removed; on failure it is kept and named, with the
# output of every lane that failed.
#
# Inputs (passed via -D):
#   BUILD_DIR        the Geneva build tree to install
#   SOURCE_DIR       the Geneva source tree (for the project template and the probe)
#   CXX_COMPILER     the C++ compiler of the build
#   CXX_LAUNCHER     the compiler launcher of the build (may be empty)
#   BUILD_TYPE       the build type of the build
#   BOOST_DIR        Boost's CMake package directory, as the build found it
#   CATCH2_DIR       Catch2's CMake package directory (the project template's unit test needs it)
#   WITH_MPI         ON if the build has the MPI consumer
#   MPIEXEC_EXECUTABLE, MPIEXEC_NUMPROC_FLAG, MPIEXEC_PREFLAGS   the MPI launcher of the build (empty without MPI)
#   WITH_CUDA_BACKEND TRUE if the build has the CUDA backend
#   HAP_DEFINE       hap's public compile definition (empty for the default source)
#   GIT              the git executable (may be empty: the project template is then not stamped)
#   PKG_CONFIG       the pkg-config executable (may be empty: the lane pkg-config is then left out)
#   JOBS             parallel build jobs for each probe
#   BINDIR           CMAKE_INSTALL_BINDIR of the build: where the programs are installed
#   LAYOUT           "relative" (the default) or "absolute", see above
#   CMAKE_MIN        the minimum CMake version of the build (CMAKE_MINIMUM_REQUIRED_VERSION)
# and, set by this script for a lane only: LANE, ROOT, GENERATOR.
#
################################################################################

FOREACH(_var BUILD_DIR SOURCE_DIR CXX_COMPILER BUILD_TYPE BOOST_DIR JOBS BINDIR CMAKE_MIN)
	IF(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
		MESSAGE(FATAL_ERROR "CheckInstalledPackage.cmake needs -D${_var}=...")
	ENDIF()
ENDFOREACH()
IF("${LAYOUT}" STREQUAL "")
	SET(LAYOUT relative)
ELSEIF(NOT LAYOUT MATCHES "^(relative|absolute)$")
	MESSAGE(FATAL_ERROR "LAYOUT must be relative or absolute, not \"${LAYOUT}\"")
ENDIF()

# Where the lanes find the installation under ROOT: the prefix (bin/), the headers, the libraries
# (with the config package) and the data. The names hold a blank, as a user's directory may.
MACRO(gip_layout_dirs)
	IF(LAYOUT STREQUAL "absolute")
		SET(GIP_PREFIX "${ROOT}/the prefix")
		SET(GIP_INCDIR "${ROOT}/the headers")
		SET(GIP_LIBDIR "${ROOT}/the libraries")
		SET(GIP_DOCDIR "${ROOT}/the documentation")
		SET(GIP_DATADIR "${ROOT}/the data")
	ELSE()
		SET(GIP_PREFIX "${ROOT}/moved here")
		SET(GIP_INCDIR "${GIP_PREFIX}/include")
		SET(GIP_LIBDIR "${GIP_PREFIX}/lib")
		SET(GIP_DOCDIR "${GIP_PREFIX}")
		SET(GIP_DATADIR "${GIP_PREFIX}")
	ENDIF()
ENDMACRO()

# Runs a command, writes its output to <log>, and fails with the log if it fails.
FUNCTION(gip_run _what _log)
	EXECUTE_PROCESS(
		COMMAND ${ARGN}
		OUTPUT_FILE "${_log}"
		ERROR_FILE "${_log}.err"
		RESULT_VARIABLE _rc
	)
	IF(NOT _rc EQUAL 0)
		FILE(READ "${_log}" _out)
		FILE(READ "${_log}.err" _err)
		MESSAGE(FATAL_ERROR
			"${_what} failed (rc=${_rc}).\n"
			"--- output ---\n${_out}\n--- errors ---\n${_err}")
	ENDIF()
	MESSAGE(STATUS "${_what}: done")
ENDFUNCTION()

# Fails if configuring a probe printed a CMake warning (written to <log>.err by gip_run()):
# finding an installed Geneva must not warn in the project that finds it.
FUNCTION(gip_no_warnings _what _log)
	FILE(READ "${_log}.err" _err)
	IF(_err MATCHES "CMake Warning")
		MESSAGE(FATAL_ERROR "${_what} printed a CMake warning:\n${_err}")
	ENDIF()
ENDFUNCTION()

################################################################################
# The lanes (steps 3 to 5). Each is run by a process of its own; see the end of the file.

# What every probe project is configured with.
FUNCTION(gip_common_args _out)
	# No probe uses C++ modules: without scanning, CMake builds no module of the standard library
	# either, which it cannot from a libc++ whose libc++.modules.json names sources that do not exist
	# (Ubuntu's)
	SET(_args
		"-DCMAKE_PREFIX_PATH=${GIP_PREFIX}"
		"-DBoost_DIR=${BOOST_DIR}"
		"-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
		"-DCMAKE_CXX_SCAN_FOR_MODULES=OFF"
		"-DCMAKE_BUILD_TYPE=${BUILD_TYPE}")
	IF(NOT "${CXX_LAUNCHER}" STREQUAL "")
		LIST(APPEND _args "-DCMAKE_CXX_COMPILER_LAUNCHER=${CXX_LAUNCHER}")
	ENDIF()
	IF(NOT "${GENERATOR}" STREQUAL "")
		LIST(APPEND _args -G "${GENERATOR}")
	ENDIF()
	SET(${_out} "${_args}" PARENT_SCOPE)
ENDFUNCTION()

# 2. Every installed configuration directory ("config") lies beside the program or module that reads
#    it: its directory holds an ELF file. A meta-optimization/ directory inside a program's directory
#    holds the configuration of a meta-run over that program (example cuda-worker) and is the one
#    other place.
FUNCTION(gip_check_configs_beside_programs)
	FILE(GLOB_RECURSE _dirs LIST_DIRECTORIES TRUE "${GIP_DATADIR}/*")
	SET(_n 0)
	SET(_stray "")
	FOREACH(_dir IN LISTS _dirs)
		GET_FILENAME_COMPONENT(_name "${_dir}" NAME)
		IF(NOT IS_DIRECTORY "${_dir}" OR NOT _name STREQUAL "config")
			CONTINUE()
		ENDIF()
		MATH(EXPR _n "${_n} + 1")
		GET_FILENAME_COMPONENT(_owner "${_dir}" DIRECTORY)
		GET_FILENAME_COMPONENT(_owner_name "${_owner}" NAME)
		IF(_owner_name STREQUAL "meta-optimization")
			GET_FILENAME_COMPONENT(_owner "${_owner}" DIRECTORY)
		ENDIF()
		FILE(GLOB _beside LIST_DIRECTORIES FALSE "${_owner}/*")
		SET(_has_elf FALSE)
		FOREACH(_file IN LISTS _beside)
			FILE(READ "${_file}" _magic LIMIT 4 HEX)
			IF(_magic STREQUAL "7f454c46")
				SET(_has_elf TRUE)
				BREAK()
			ENDIF()
		ENDFOREACH()
		IF(NOT _has_elf)
			STRING(REPLACE "${ROOT}/" "" _rel "${_dir}")
			STRING(APPEND _stray "${_rel}\n")
		ENDIF()
	ENDFOREACH()
	IF(NOT _stray STREQUAL "")
		MESSAGE(FATAL_ERROR
			"Installed configuration directories with no program or module beside them (a program "
			"started in its own directory would not find them):\n${_stray}")
	ENDIF()
	MESSAGE(STATUS "configs: ${_n} installed configuration directories lie beside their programs")
ENDFUNCTION()

# 2. Every library, module and program of the moved installation finds what it needs on its own.
FUNCTION(gip_lane_ldd)
	gip_check_configs_beside_programs()
	FIND_PROGRAM(_ldd ldd)
	IF(NOT _ldd)
		MESSAGE(STATUS "ldd: not found, the run paths are checked by the probes' runs only")
		RETURN()
	ENDIF()
	SET(_files "")
	FOREACH(_dir IN ITEMS "${GIP_PREFIX}" "${GIP_LIBDIR}" "${GIP_DATADIR}")
		FILE(GLOB_RECURSE _dir_files LIST_DIRECTORIES FALSE "${_dir}/*")
		LIST(APPEND _files ${_dir_files})
	ENDFOREACH()
	LIST(REMOVE_DUPLICATES _files)
	SET(_n_elf 0)
	SET(_n_libs 0)
	SET(_unresolved "")
	FOREACH(_file IN LISTS _files)
		IF(IS_SYMLINK "${_file}")
			CONTINUE()
		ENDIF()
		FILE(READ "${_file}" _magic LIMIT 4 HEX)
		IF(NOT _magic STREQUAL "7f454c46")
			CONTINUE()
		ENDIF()
		MATH(EXPR _n_elf "${_n_elf} + 1")
		GET_FILENAME_COMPONENT(_file_dir "${_file}" DIRECTORY)
		GET_FILENAME_COMPONENT(_file_name "${_file}" NAME)
		IF(_file_dir STREQUAL GIP_LIBDIR AND _file_name MATCHES "^libgemfony-.*\\.so")
			MATH(EXPR _n_libs "${_n_libs} + 1")
		ENDIF()
		EXECUTE_PROCESS(
			COMMAND "${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH "${_ldd}" "${_file}"
			OUTPUT_VARIABLE _ldd_out
			ERROR_VARIABLE _ldd_out
		)
		IF(_ldd_out MATCHES "not found")
			STRING(REGEX MATCHALL "[^\n]*not found" _missing "${_ldd_out}")
			STRING(REPLACE "${ROOT}/" "" _rel "${_file}")
			STRING(APPEND _unresolved "${_rel}: ${_missing}\n")
		ENDIF()
	ENDFOREACH()
	IF(_n_libs EQUAL 0)
		MESSAGE(FATAL_ERROR "No libgemfony-* library in ${GIP_LIBDIR}")
	ENDIF()
	IF(NOT _unresolved STREQUAL "")
		MESSAGE(FATAL_ERROR
			"Installed files that do not find all their dependencies through their run paths:\n"
			"${_unresolved}")
	ENDIF()
	MESSAGE(STATUS
		"ldd: ${_n_elf} installed libraries, modules and programs resolve on their own")
ENDFUNCTION()

# 3. The project template: the config package must be the one of the moved installation. It is built as a
#    user has it, copied out of the tree into a git work tree of its own, and its programs carry
#    the commit of that tree (GEM_STAMP_PROGRAM); without git, CMake says they are not stamped.
FUNCTION(gip_lane_project_template)
	gip_common_args(_args)
	IF(LAYOUT STREQUAL "absolute")
		# The config package lies in no directory a prefix search reaches.
		LIST(APPEND _args "-DGeneva_DIR=${GIP_LIBDIR}/cmake/Geneva")
	ENDIF()
	# In another build type than Geneva's: its module is loaded all the same (the later option counts)
	IF(BUILD_TYPE STREQUAL "Debug")
		LIST(APPEND _args -DCMAKE_BUILD_TYPE=Release)
	ELSE()
		LIST(APPEND _args -DCMAKE_BUILD_TYPE=Debug)
	ENDIF()
	SET(_qs_src "${ROOT}/project-template-src")
	FILE(COPY "${SOURCE_DIR}/libs/geneva/project-template/" DESTINATION "${_qs_src}")
	SET(_qs_commit "")
	IF(GIT)
		SET(_git "${GIT}" -C "${_qs_src}" -c user.name=check -c user.email=check@localhost
			-c commit.gpgsign=false)
		gip_run("make the project template a git work tree" "${ROOT}/project-template-git-init.log" ${_git} init -q)
		gip_run("add the project template" "${ROOT}/project-template-git-add.log" ${_git} add -A)
		gip_run("commit the project template" "${ROOT}/project-template-git-commit.log" ${_git} commit -q -m project-template)
		EXECUTE_PROCESS(COMMAND ${_git} rev-parse HEAD
			OUTPUT_VARIABLE _qs_commit OUTPUT_STRIP_TRAILING_WHITESPACE)
		IF(NOT _qs_commit MATCHES "^[0-9a-f]+$")
			MESSAGE(FATAL_ERROR "git names no commit of the project template's copy: \"${_qs_commit}\"")
		ENDIF()
	ENDIF()
	gip_run("configure the project template" "${ROOT}/project-template-cmake.log"
		"${CMAKE_COMMAND}" -S "${_qs_src}" -B "${ROOT}/project-template"
		${_args} "-DCMAKE_INSTALL_PREFIX=${ROOT}/project-template-installed"
		"-DCatch2_DIR=${CATCH2_DIR}"
		-DCMAKE_INSTALL_RPATH_USE_LINK_PATH=ON)
	gip_no_warnings("configure the project template" "${ROOT}/project-template-cmake.log")
	IF(NOT GIT)
		FILE(READ "${ROOT}/project-template-cmake.log" _log)
		IF(NOT _log MATCHES "GStarter is not stamped")
			MESSAGE(FATAL_ERROR "Without git, configuring the project template did not say that GStarter "
				"is not stamped:\n${_log}")
		ENDIF()
	ENDIF()
	FILE(STRINGS "${ROOT}/project-template/CMakeCache.txt" _geneva_dir REGEX "^Geneva_DIR:")
	# (Of type UNINITIALIZED when given on the command line, as in the absolute layout.)
	STRING(REGEX REPLACE "^Geneva_DIR:[A-Z]+=" "" _geneva_dir "${_geneva_dir}")
	IF(NOT _geneva_dir STREQUAL "${GIP_LIBDIR}/cmake/Geneva")
		MESSAGE(FATAL_ERROR
			"The project template did not find the installation's config package (${_geneva_dir})")
	ENDIF()
	# What "make install" installs is built; running GStarter in the build tree is part of it.
	gip_run("build the project template and run GStarter in its build tree" "${ROOT}/project-template-build.log"
		"${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH
		"${CMAKE_COMMAND}" --build "${ROOT}/project-template" -j ${JOBS}
		--target GStarter GStarterIndividual)
	# The project template's unit test runs the standard tests of the installed harness
	# (common/testing/GStandardTests.hpp): it shows that the harness serves a project outside the tree.
	gip_run("build the project template's unit test" "${ROOT}/project-template-test-build.log"
		"${CMAKE_COMMAND}" --build "${ROOT}/project-template" -j ${JOBS} --target GStarterIndividualUnitTests)
	# Its ctest runs that program and, through the imported target Geneva::geneva-optimize, its module
	# (two iterations, by the configuration file the build wrote)
	FILE(WRITE "${ROOT}/project-template/config/GEvolutionaryAlgorithm.json"
		"{ \"max_iterations\": { \"value\": 2 } }\n")
	GET_FILENAME_COMPONENT(_ctest "${CMAKE_COMMAND}" DIRECTORY)
	gip_run("run the project template's tests without LD_LIBRARY_PATH" "${ROOT}/project-template-test-run.log"
		"${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH "${_ctest}/ctest" --verbose
		--test-dir "${ROOT}/project-template" --no-tests=error)
	FILE(READ "${ROOT}/project-template-test-run.log" _out)
	IF(NOT _out MATCHES "Test command: [^\n]*/${BINDIR}/geneva-optimize"
			OR NOT _out MATCHES "tests passed.* out of 2")
		MESSAGE(FATAL_ERROR "The project template's ctest did not run its unit test and its module with the "
			"installed geneva-optimize:\n${_out}")
	ENDIF()
	# GStarter carries the commit of the project template's tree: its stamp sets it, and the stamp's
	# object is linked into it. (The id is not looked for in the programs themselves: an
	# optimizing compiler may build the string from immediate values instead of keeping it whole.)
	IF(GIT)
		FOREACH(_program GStarter)
			SET(_stamp "${ROOT}/project-template/${_program}-GemProgramStamp.cpp")
			FILE(READ "${_stamp}" _stamp_source)
			FILE(GLOB_RECURSE _stamp_object
				"${ROOT}/project-template/CMakeFiles/${_program}.dir/*${_program}-GemProgramStamp.cpp.o")
			IF(NOT _stamp_source MATCHES "setProgramIdentity\\(\"${_qs_commit}\"\\)" OR NOT _stamp_object)
				MESSAGE(FATAL_ERROR "${_program} does not carry the commit ${_qs_commit} of the "
					"project template's tree (GEM_STAMP_PROGRAM): its stamp\n${_stamp_source}\n"
					"its object: \"${_stamp_object}\"")
			ENDIF()
		ENDFOREACH()
	ENDIF()
	# The user's own install keeps the run path with CMAKE_INSTALL_RPATH_USE_LINK_PATH (INSTALL).
	gip_run("install the project template" "${ROOT}/project-template-install.log"
		"${CMAKE_COMMAND}" --install "${ROOT}/project-template")
	# From a directory of its own: started in the build tree, it would read the ./config found there.
	FILE(MAKE_DIRECTORY "${ROOT}/project-template-help-run")
	gip_run("run the installed GStarter without LD_LIBRARY_PATH" "${ROOT}/project-template-run.log"
		"${CMAKE_COMMAND}" -E chdir "${ROOT}/project-template-help-run"
		"${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH
		"${ROOT}/project-template-installed/bin/GStarter" --help)
	# The project template's module, run by the installed generic optimizer from a directory of its own
	# (it writes ./config there), for two iterations, with the adaption file the project template ships.
	SET(_qs_run "${ROOT}/project-template-module-run")
	FILE(WRITE "${_qs_run}/config/GEvolutionaryAlgorithm.json" "{ \"max_iterations\": { \"value\": 2 } }\n")
	gip_run("run the project template's module with the installed geneva-optimize" "${ROOT}/project-template-module.log"
		"${CMAKE_COMMAND}" -E chdir "${_qs_run}"
		"${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH
		"${GIP_PREFIX}/${BINDIR}/geneva-optimize"
		--individual "${ROOT}/project-template-installed/lib/libGStarterIndividual.so"
		-a "ea(adaption=${_qs_src}/GStarterAdaption.json)")
	FILE(READ "${ROOT}/project-template-module.log" _out)
	FILE(READ "${ROOT}/project-template-module.log.err" _err)
	STRING(APPEND _out "${_err}")
	IF(NOT _out MATCHES "the adaption configuration comes from the adaption file")
		MESSAGE(FATAL_ERROR "The project template's run did not take its adaption file:\n${_out}")
	ENDIF()
ENDFUNCTION()

# 3c. The installed programs and the modules shipped with Geneva: geneva-optimize lies in
#     <prefix>/<CMAKE_INSTALL_BINDIR>, the individual modules beside the libraries, where
#     --individual finds them by their plain name; the program runs one of them.
FUNCTION(gip_lane_programs)
	SET(_program "${GIP_PREFIX}/${BINDIR}/geneva-optimize")
	IF(NOT EXISTS "${_program}")
		MESSAGE(FATAL_ERROR "The installation has no ${BINDIR}/geneva-optimize")
	ENDIF()
	FOREACH(_module GExternalEvaluatorIndividual GFunctionIndividual GLineFitIndividual
			GNeuralNetworkIndividual)
		IF(NOT EXISTS "${GIP_LIBDIR}/lib${_module}.so")
			MESSAGE(FATAL_ERROR "The installation has no lib/lib${_module}.so")
		ENDIF()
	ENDFOREACH()
	SET(_run "${ROOT}/programs-run")
	FILE(WRITE "${_run}/config/GEvolutionaryAlgorithm.json" "{ \"max_iterations\": { \"value\": 2 } }\n")
	gip_run("run geneva-optimize with the shipped GFunctionIndividual" "${ROOT}/programs-run.log"
		"${CMAKE_COMMAND}" -E chdir "${_run}"
		"${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH
		"${_program}" --individual GFunctionIndividual -a ea)
	FILE(READ "${ROOT}/programs-run.log" _out)
	IF(NOT _out MATCHES "Best result found")
		MESSAGE(FATAL_ERROR "geneva-optimize reported no result:\n${_out}")
	ENDIF()
ENDFUNCTION()

# 3b. A program linked by hand with -L and -l finds Geneva's libraries through the run path it is
#     given, and they find what they need themselves (INSTALL).
FUNCTION(gip_lane_handlinked)
	FILE(MAKE_DIRECTORY "${ROOT}/handlinked")
	FILE(WRITE "${ROOT}/handlinked/main.cpp"
		"namespace Gem::Common { unsigned int getNHardwareThreads(); }\n"
		"int main() { return Gem::Common::getNHardwareThreads() > 0 ? 0 : 1; }\n")
	gip_run("link a program by hand with a run path" "${ROOT}/handlinked-build.log"
		"${CXX_COMPILER}" "${ROOT}/handlinked/main.cpp" -o "${ROOT}/handlinked/main"
		"-L${GIP_LIBDIR}" -lgemfony-common "-Wl,-rpath,${GIP_LIBDIR}")
	gip_run("run it without LD_LIBRARY_PATH" "${ROOT}/handlinked-run.log"
		"${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH "${ROOT}/handlinked/main")
ENDFUNCTION()

# 3d. The pkg-config files, and programs built by a Makefile with nothing but them.
FUNCTION(gip_lane_pkg_config)
	INCLUDE("${SOURCE_DIR}/CMakeModules/GemLibraries.cmake")
	SET(ENV{PKG_CONFIG_PATH} "${GIP_LIBDIR}/pkgconfig")
	SET(_log "${ROOT}/pkg-config.log")
	# Sets <out> to what pkg-config answers
	FUNCTION(gip_ask _out)
		LIST(JOIN ARGN " " _question)
		gip_run("pkg-config ${_question}" "${_log}" "${PKG_CONFIG}" --print-errors ${ARGN})
		FILE(READ "${_log}" _answer)
		STRING(STRIP "${_answer}" _answer)
		SET(${_out} "${_answer}" PARENT_SCOPE)
	ENDFUNCTION()
	FOREACH(_lib IN LISTS GEM_LIBRARIES)
		gip_ask(_ --validate gemfony-${_lib})
		FOREACH(_dir libdir includedir)
			gip_ask(_${_dir} --variable=${_dir} gemfony-${_lib})
			STRING(REPLACE "\\ " " " _${_dir} "${_${_dir}}")
			FILE(REAL_PATH "${_${_dir}}" _${_dir})
		ENDFOREACH()
		FILE(REAL_PATH "${GIP_LIBDIR}" _want_libdir)
		FILE(REAL_PATH "${GIP_INCDIR}" _want_includedir)
		IF(NOT _libdir STREQUAL _want_libdir OR NOT _includedir STREQUAL _want_includedir)
			MESSAGE(FATAL_ERROR "gemfony-${_lib}.pc names the directories ${_libdir} and ${_includedir}, "
				"the installation has ${_want_libdir} and ${_want_includedir}")
		ENDIF()
		# The library and what it builds on, no more and no less
		gip_ask(_links --libs-only-l gemfony-${_lib})
		STRING(REGEX MATCHALL "gemfony-[a-z-]+" _links "${_links}")
		LIST(TRANSFORM GEM_CLOSURE_${_lib} PREPEND "gemfony-" OUTPUT_VARIABLE _want)
		LIST(SORT _links)
		LIST(SORT _want)
		IF(NOT _links STREQUAL _want)
			MESSAGE(FATAL_ERROR "gemfony-${_lib}.pc links \"${_links}\" of the collection, not \"${_want}\"")
		ENDIF()
	ENDFOREACH()
	# What Geneva::common gives programs only, in a build against libc++, is on the link line
	FILE(READ "${GIP_LIBDIR}/cmake/Geneva/GenevaTargets.cmake" _targets)
	IF(_targets MATCHES "TARGET_PROPERTY:TYPE>,EXECUTABLE>:([^>]+)>")
		SET(_flag "${CMAKE_MATCH_1}")
		gip_ask(_libs --libs gemfony-common)
		STRING(FIND "${_libs}" "${_flag}" _at)
		IF(_at EQUAL -1)
			MESSAGE(FATAL_ERROR "gemfony-common.pc does not name ${_flag}, which Geneva::common gives a program")
		ENDIF()
	ENDIF()
	# A beta (2.0.0~beta3) comes before its release, a release satisfies its own number
	gip_ask(_version --modversion gemfony-geneva)
	STRING(REGEX MATCH "^[0-9.]+" _release "${_version}")
	EXECUTE_PROCESS(COMMAND "${PKG_CONFIG}" --atleast-version=${_release} gemfony-geneva RESULT_VARIABLE _older)
	IF(_version STREQUAL _release AND _older OR NOT _version STREQUAL _release AND NOT _older)
		MESSAGE(FATAL_ERROR "pkg-config orders version ${_version} wrongly against ${_release}")
	ENDIF()

	# The Makefile of INSTALL: the indented block that begins with the variable comma
	FILE(READ "${SOURCE_DIR}/INSTALL" _install)
	STRING(REGEX MATCH "\n  comma := ,\n((  [^\n]*)?\n)+" _makefile "${_install}")
	STRING(REPLACE "\n  " "\n" _makefile "${_makefile}")
	IF(NOT _makefile MATCHES "GQuickStart: GQuickStart.cpp")
		MESSAGE(FATAL_ERROR "INSTALL shows no Makefile that builds GQuickStart:\n${_makefile}")
	ENDIF()
	SET(_dir "${ROOT}/pkg-config")
	FILE(COPY "${SOURCE_DIR}/libs/geneva/examples/01-getting-started/quickstart/GQuickStart.cpp"
		DESTINATION "${_dir}/geneva")
	FILE(COPY "${SOURCE_DIR}/libs/weft/examples/quickstart.cpp" DESTINATION "${_dir}/weft")
	FILE(WRITE "${_dir}/geneva/Makefile" "${_makefile}")
	STRING(REPLACE "gemfony-geneva" "gemfony-weft" _makefile "${_makefile}")
	STRING(REPLACE "GQuickStart" "quickstart" _makefile "${_makefile}")
	FILE(WRITE "${_dir}/weft/Makefile" "${_makefile}")
	FOREACH(_program geneva/GQuickStart weft/quickstart)
		GET_FILENAME_COMPONENT(_lib "${_program}" DIRECTORY)
		gip_run("build ${_program} with INSTALL's Makefile" "${ROOT}/pkg-config-${_lib}-build.log"
			"${MAKE}" -C "${_dir}/${_lib}" "CXX=${CXX_LAUNCHER} ${CXX_COMPILER}")
		# (Up to three attempts: the search of GQuickStart is stochastic.)
		gip_run("run ${_program} without LD_LIBRARY_PATH" "${ROOT}/pkg-config-${_lib}-run.log"
			"${CMAKE_COMMAND}" -E chdir "${_dir}/${_lib}"
			"${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH
			"${CMAKE_COMMAND}" "-DPROGRAM=${_dir}/${_program}" -DATTEMPTS=3
			-P "${SOURCE_DIR}/CMakeModules/GemRunBestOf.cmake")
	ENDFOREACH()
ENDFUNCTION()

# 4. The MPI module probe.
FUNCTION(gip_lane_mpi_probe)
	gip_common_args(_args)
	gip_run("configure the MPI module probe" "${ROOT}/mpi-probe-cmake.log"
		"${CMAKE_COMMAND}" -S "${SOURCE_DIR}/libs/geneva/tests/OutOfTree/MpiModuleProbe"
		-B "${ROOT}/mpi-probe" ${_args})
	gip_run("build the MPI module probe" "${ROOT}/mpi-probe-build.log"
		"${CMAKE_COMMAND}" --build "${ROOT}/mpi-probe" -j ${JOBS})
	gip_run("run the MPI module probe without LD_LIBRARY_PATH" "${ROOT}/mpi-probe-run.log"
		"${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH "${ROOT}/mpi-probe/GenevaMpiModuleProbe")
ENDFUNCTION()

# 4b. The delay probe: GDelayIndividual from the installation, two iterations with the local
#     consumer and, with the MPI consumer, in an MPI job of three processes.
FUNCTION(gip_lane_delay_probe)
	gip_common_args(_args)
	gip_run("configure the delay probe" "${ROOT}/delay-probe-cmake.log"
		"${CMAKE_COMMAND}" -S "${SOURCE_DIR}/libs/geneva/tests/OutOfTree/DelayProbe"
		-B "${ROOT}/delay-probe" ${_args})
	gip_no_warnings("configure the delay probe" "${ROOT}/delay-probe-cmake.log")
	gip_run("build the delay probe" "${ROOT}/delay-probe-build.log"
		"${CMAKE_COMMAND}" --build "${ROOT}/delay-probe" -j ${JOBS})
	# From a directory of its own: a run writes ./config where it starts.
	FILE(MAKE_DIRECTORY "${ROOT}/delay-probe-run")
	SET(_probe "${ROOT}/delay-probe/GenevaDelayProbe")
	gip_run("run the delay probe with the local consumer" "${ROOT}/delay-probe-run.log"
		"${CMAKE_COMMAND}" -E chdir "${ROOT}/delay-probe-run"
		"${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH "${_probe}")
	FILE(READ "${ROOT}/delay-probe-run.log" _out)
	IF(NOT _out MATCHES "GenevaDelayProbe: 2 iterations")
		MESSAGE(FATAL_ERROR "The delay probe did not run two iterations:\n${_out}")
	ENDIF()
	IF(WITH_MPI)
		gip_run("run the delay probe in an MPI job" "${ROOT}/delay-probe-mpi.log"
			"${CMAKE_COMMAND}" -E chdir "${ROOT}/delay-probe-run"
			"${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH
			"${MPIEXEC_EXECUTABLE}" ${MPIEXEC_NUMPROC_FLAG} 3 ${MPIEXEC_PREFLAGS} "${_probe}" -c mpi)
		FILE(READ "${ROOT}/delay-probe-mpi.log" _out)
		IF(NOT _out MATCHES "GenevaDelayProbe: 2 iterations")
			MESSAGE(FATAL_ERROR "The delay probe did not run two iterations in the MPI job:\n${_out}")
		ENDIF()
	ENDIF()
ENDFUNCTION()

# 5. What the installation has: GENEVA_MPI and GENEVA_CUDA_BACKEND, from the config package, must say
#    what the build was configured with; and
#    Geneva::courtier must not link Geneva::hap, while Geneva::geneva must (a substring check: the
#    exported list may hold generator expressions).
FUNCTION(gip_lane_flags)
	gip_common_args(_args)
	IF(WITH_MPI)
		SET(_want_mpi TRUE)
	ELSE()
		SET(_want_mpi FALSE)
	ENDIF()
	IF(WITH_CUDA_BACKEND)
		SET(_want_cuda TRUE)
	ELSE()
		SET(_want_cuda FALSE)
	ENDIF()
	SET(_flags_src "${ROOT}/flags-src")
	FILE(MAKE_DIRECTORY "${_flags_src}")
	STRING(CONCAT _flags_lists
		"cmake_minimum_required(VERSION ${CMAKE_MIN})\n"
		"project(GenevaFlagsProbe CXX)\n"
		"find_package(Geneva CONFIG REQUIRED)\n"
		"foreach(_f MPI CUDA_BACKEND)\n"
		"  if(GENEVA_\${_f})\n"
		"    set(_have TRUE)\n"
		"  else()\n"
		"    set(_have FALSE)\n"
		"  endif()\n"
		"  message(STATUS \"GENEVA_\${_f}=\${_have}\")\n"
		"endforeach()\n"
		"if(GENEVA_MPI)\n  set(_mpi TRUE)\nelse()\n  set(_mpi FALSE)\nendif()\n"
		"if(GENEVA_CUDA_BACKEND)\n  set(_cuda TRUE)\nelse()\n  set(_cuda FALSE)\nendif()\n"
		"if(NOT _mpi STREQUAL \"${_want_mpi}\" OR NOT _cuda STREQUAL \"${_want_cuda}\")\n"
		"  message(FATAL_ERROR \"GENEVA_MPI=\${_mpi} GENEVA_CUDA_BACKEND=\${_cuda}, the build has "
		"MPI=${_want_mpi} CUDA backend=${_want_cuda}\")\n"
		"endif()\n"
		"get_target_property(_hap_defines Geneva::hap INTERFACE_COMPILE_DEFINITIONS)\n"
		"if(NOT _hap_defines)\n  set(_hap_defines \"\")\nendif()\n"
		"if(NOT \"\${_hap_defines}\" STREQUAL \"${HAP_DEFINE}\")\n"
		"  message(SEND_ERROR \"Geneva::hap has the compile definitions "
		"'\${_hap_defines}', the libraries were compiled with '${HAP_DEFINE}'\")\n"
		"endif()\n"
		"get_target_property(_courtier_links Geneva::courtier INTERFACE_LINK_LIBRARIES)\n"
		"get_target_property(_geneva_links Geneva::geneva INTERFACE_LINK_LIBRARIES)\n"
		"if(\"\${_courtier_links}\" MATCHES \"Geneva::hap\")\n"
		"  message(SEND_ERROR \"Geneva::courtier links Geneva::hap "
		"(\${_courtier_links}); courtier builds on common and weft, not on hap\")\n"
		"endif()\n"
		"if(NOT \"\${_geneva_links}\" MATCHES \"Geneva::hap\")\n"
		"  message(SEND_ERROR \"Geneva::geneva does not link Geneva::hap "
		"(\${_geneva_links})\")\n"
		"endif()\n")
	FILE(WRITE "${_flags_src}/CMakeLists.txt" "${_flags_lists}")
	gip_run("say MPI and GPU through find_package(Geneva)" "${ROOT}/flags.log"
		"${CMAKE_COMMAND}" -S "${_flags_src}" -B "${ROOT}/flags" ${_args})
	gip_no_warnings("find_package(Geneva)" "${ROOT}/flags.log")
ENDFUNCTION()

IF(DEFINED LANE)
	gip_layout_dirs()
	IF(LANE STREQUAL "ldd")
		gip_lane_ldd()
	ELSEIF(LANE STREQUAL "project-template")
		gip_lane_project_template()
	ELSEIF(LANE STREQUAL "programs")
		gip_lane_programs()
	ELSEIF(LANE STREQUAL "handlinked")
		gip_lane_handlinked()
	ELSEIF(LANE STREQUAL "pkg-config")
		gip_lane_pkg_config()
	ELSEIF(LANE STREQUAL "mpi-probe")
		gip_lane_mpi_probe()
	ELSEIF(LANE STREQUAL "delay-probe")
		gip_lane_delay_probe()
	ELSEIF(LANE STREQUAL "flags")
		gip_lane_flags()
	ELSE()
		MESSAGE(FATAL_ERROR "Unknown lane ${LANE}")
	ENDIF()
	RETURN()
ENDIF()

################################################################################
# Steps 1 and 2, then the lanes.

EXECUTE_PROCESS(
	COMMAND mktemp -d "${BUILD_DIR}/installed-package-XXXXXX"
	OUTPUT_VARIABLE ROOT
	OUTPUT_STRIP_TRAILING_WHITESPACE
	RESULT_VARIABLE _rc
)
IF(NOT _rc EQUAL 0 OR NOT IS_DIRECTORY "${ROOT}")
	MESSAGE(FATAL_ERROR "mktemp -d failed in ${BUILD_DIR}")
ENDIF()

gip_layout_dirs()

# Fails, keeping the directory, with the given text.
FUNCTION(gip_fail _text)
	MESSAGE(FATAL_ERROR "${_text}\nThe directory ${ROOT} is kept.")
ENDFUNCTION()

FIND_PROGRAM(_ninja ninja)
IF(_ninja)
	SET(_generator "Ninja")
ELSE()
	SET(_generator "")
ENDIF()
SET(GENERATOR "${_generator}")

IF(LAYOUT STREQUAL "absolute")
	# 1. A library-only build of the same sources with the four locations, built and installed.
	gip_common_args(_args)
	LIST(FILTER _args EXCLUDE REGEX "^-D(CMAKE_PREFIX_PATH|CMAKE_BUILD_TYPE)=")
	gip_run("configure a build with absolute INSTALL_PREFIX_* locations" "${ROOT}/build-cmake.log"
		"${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${ROOT}/build" ${_args}
		"-DCMAKE_BUILD_TYPE=${BUILD_TYPE}" -DGEM_BUILD_TESTS=OFF -DGEM_BUILD_EXAMPLES=OFF
		-DGEM_BUILD_BENCHMARKS=OFF -DGEM_BUILD_WITH_MPI_CONSUMER=OFF -DGEM_SKIP_CUDA=ON
		"-DCMAKE_INSTALL_PREFIX=${GIP_PREFIX}" "-DINSTALL_PREFIX_INCLUDES=${GIP_INCDIR}"
		"-DINSTALL_PREFIX_LIBS=${GIP_LIBDIR}" "-DINSTALL_PREFIX_DOCS=${GIP_DOCDIR}"
		"-DINSTALL_PREFIX_DATA=${GIP_DATADIR}")
	gip_run("build it" "${ROOT}/build-build.log" "${CMAKE_COMMAND}" --build "${ROOT}/build" -j ${JOBS})
	gip_run("install it" "${ROOT}/build-install.log" "${CMAKE_COMMAND}" --install "${ROOT}/build")
	# What the lanes check is this build's, without MPI or the CUDA backend.
	SET(WITH_MPI OFF)
	SET(WITH_CUDA_BACKEND FALSE)
	SET(_lanes ldd project-template programs handlinked)
ELSE()
	# 1. Install.
	EXECUTE_PROCESS(
		COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${ROOT}/installed"
		OUTPUT_FILE "${ROOT}/install.log"
		ERROR_FILE "${ROOT}/install.log.err"
		RESULT_VARIABLE _rc
	)
	IF(NOT _rc EQUAL 0)
		FILE(READ "${ROOT}/install.log.err" _err)
		gip_fail("The install into ${ROOT}/installed failed (rc=${_rc}):\n${_err}")
	ENDIF()

	# 2. Move.
	FILE(RENAME "${ROOT}/installed" "${GIP_PREFIX}")
	SET(_lanes ldd project-template programs handlinked flags delay-probe)
	IF(WITH_MPI)
		LIST(APPEND _lanes mpi-probe)
	ENDIF()
ENDIF()

FIND_PROGRAM(MAKE NAMES make gmake)
IF(PKG_CONFIG AND MAKE)
	LIST(APPEND _lanes pkg-config)
ELSE()
	MESSAGE(STATUS "SKIPPED lane pkg-config: it needs pkg-config ('${PKG_CONFIG}') and make ('${MAKE}')")
ENDIF()

# The installation carries none of the collection's CMake modules outside the config package. The
# modules that build the collection itself (CommonGemBuild.cmake and what it includes) are not
# installed: a project outside the tree finds Geneva with find_package(Geneva), as the lanes below do.
FILE(GLOB_RECURSE _build_modules "${GIP_DATADIR}/*CommonGemBuild.cmake")
IF(_build_modules OR EXISTS "${GIP_DATADIR}/CMakeModules")
	gip_fail("The installation carries CMake modules outside its config package: ${_build_modules} "
		"${GIP_DATADIR}/CMakeModules")
ENDIF()

# The ldd check of step 2 and steps 3 to 5: the lanes, all at the same time.
SET(_lane_args "")
FOREACH(_var BUILD_DIR SOURCE_DIR CXX_COMPILER CXX_LAUNCHER BUILD_TYPE BOOST_DIR CATCH2_DIR
		WITH_MPI MPIEXEC_EXECUTABLE MPIEXEC_NUMPROC_FLAG MPIEXEC_PREFLAGS WITH_CUDA_BACKEND HAP_DEFINE GIT PKG_CONFIG MAKE JOBS BINDIR ROOT LAYOUT CMAKE_MIN)
	STRING(APPEND _lane_args " '-D${_var}=${${_var}}'")
ENDFOREACH()
STRING(APPEND _lane_args " '-DGENERATOR=${_generator}' -P '${CMAKE_CURRENT_LIST_FILE}'")
SET(_sh "#!/bin/sh\n")
FOREACH(_lane IN LISTS _lanes)
	STRING(APPEND _sh
		"('${CMAKE_COMMAND}' '-DLANE=${_lane}'${_lane_args} > '${ROOT}/lane-${_lane}.out' 2>&1;"
		" echo $? > '${ROOT}/lane-${_lane}.rc') &\n")
ENDFOREACH()
STRING(APPEND _sh "wait\n")
FILE(WRITE "${ROOT}/lanes.sh" "${_sh}")
EXECUTE_PROCESS(COMMAND sh "${ROOT}/lanes.sh" RESULT_VARIABLE _rc)
IF(NOT _rc EQUAL 0)
	gip_fail("The lanes could not be run (rc=${_rc}).")
ENDIF()

SET(_failed "")
FOREACH(_lane IN LISTS _lanes)
	SET(_lane_rc "missing")
	IF(EXISTS "${ROOT}/lane-${_lane}.rc")
		FILE(STRINGS "${ROOT}/lane-${_lane}.rc" _lane_rc LIMIT_COUNT 1)
	ENDIF()
	FILE(READ "${ROOT}/lane-${_lane}.out" _lane_out)
	IF(_lane_rc STREQUAL "0")
		MESSAGE(STATUS "lane ${_lane}:\n${_lane_out}")
	ELSE()
		STRING(APPEND _failed "\n=== lane ${_lane} (rc=${_lane_rc}) ===\n${_lane_out}")
	ENDIF()
ENDFOREACH()
IF(NOT _failed STREQUAL "")
	gip_fail("A probe against the ${LAYOUT} installation failed:${_failed}")
ENDIF()

FILE(REMOVE_RECURSE "${ROOT}")
MESSAGE(STATUS "The ${LAYOUT} installation serves programs outside the tree")
