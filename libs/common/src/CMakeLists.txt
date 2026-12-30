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

SET ( COMMONSOURCES
    GCommonHelperFunctions.cpp
    GConfigEmission.cpp
    GConfigurableI.cpp
    GEigenSystem.cpp
    GExceptions.cpp
	GExpectationChecksT.cpp
	GFatalReport.cpp
	GFileExchangeRun.cpp
	GJsonIO.cpp
	GLogger.cpp
	GModuleLoader.cpp
	GParserBuilder.cpp
	GProgramIdentity.cpp
	GRecordLogTarget.cpp
	GStopRequest.cpp
	GWaitEnd.cpp
	concurrency/GThreadGroup.cpp
	concurrency/GThreadPool.cpp
	record/GCsvSink.cpp
	record/GFileSink.cpp
	record/GJsonLinesSink.cpp
	record/GRecorder.cpp
	record/GStream.cpp
	record/GTextSink.cpp
	${GEM_COMMIT_SOURCE}
)

# The commit of the sources, taken again before every build of the library (GemVersion.cmake
# says why). The script rewrites GEM_COMMIT_SOURCE only when the id changes, so
# that otherwise nothing is compiled or linked again. A changed id (a commit, or the first change of
# a tracked file after one: "-dirty") costs one compile and the relink of the library and of every
# target that links it -- intended, not a defect.
ADD_CUSTOM_TARGET ( gem-commit
	COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DOUTPUT=${GEM_COMMIT_SOURCE}
		-P ${PROJECT_SOURCE_DIR}/CMakeModules/GemCommit.cmake
	BYPRODUCTS ${GEM_COMMIT_SOURCE}
	COMMENT "Taking the commit of the Geneva sources"
	VERBATIM
)


GEM_ADD_LIBRARY(common SOURCES ${COMMONSOURCES})
ADD_DEPENDENCIES ( ${COMMON_LIBNAME} gem-commit )

# In the build tree the generated headers lie in a directory of their own
TARGET_SOURCES(${COMMON_LIBNAME} PUBLIC FILE_SET HEADERS BASE_DIRS ${GEM_COMMON_GENERATED_INCLUDES}
	FILES ${GEM_COMMON_GENERATED_INCLUDES}/common/GGlobalDefines.hpp)

# Propagate the Boost dependencies that appear in the public headers
# (json/program_options; asio, header-only, in GThreadPoolAsio.hpp).
TARGET_LINK_LIBRARIES(${COMMON_LIBNAME} PUBLIC Boost::json Boost::program_options)

# runExternalCommand starts programs through Boost.Process v2. PRIVATE: no public header names it,
# so programs that link common do not get Boost.Process's own dependencies (container, context,
# date_time, exception) on their link line. common compiles the Boost.Process headers with
# std::filesystem paths, which Boost's CMake package does not pass on as BOOST_PROCESS_USE_STD_FS.
# The library may be built either way (boost.process.fs=std or Boost.Filesystem): none of the
# Boost.Process functions common imports has a path in its signature (test
# CommonProcessImportsCarryNoPath; INSTALL, "Compiling Boost on Linux").
TARGET_LINK_LIBRARIES(${COMMON_LIBNAME} PRIVATE Boost::process)
TARGET_COMPILE_DEFINITIONS(${COMMON_LIBNAME} PRIVATE BOOST_PROCESS_USE_STD_FS)
# Boost::process's CMake package names container, context, date_time and exception as link
# dependencies, which common does not use. --as-needed keeps them out of libgemfony-common's NEEDED
# entries; Ubuntu's gcc links so by default, its clang does not.
IF (UNIX AND NOT APPLE)
	# weft is excepted: it is mostly headers, so that common may use none of its compiled functions
	# itself. A module (GENEVA_DECLARE_MODULE, a consumer module) links no library of the collection
	# and resolves their functions in the program that loads it, which has them all through common.
	TARGET_LINK_OPTIONS(${COMMON_LIBNAME} PRIVATE
		"LINKER:--no-as-needed,$<TARGET_FILE:${WEFT_LIBNAME}>,--as-needed")
ENDIF ()

# The module loader (GModuleLoader) uses Boost.DLL, which is header-only here and needs only
# the dynamic loading library, on platforms that have one.
TARGET_LINK_LIBRARIES(${COMMON_LIBNAME} PRIVATE ${CMAKE_DL_LIBS})

# libc++ on ELF compares two std::type_info by address (Itanium's unique RTTI), and a type without a
# key function -- a consumer's configuration struct in a std::any -- has a copy of its type_info in
# every binary that uses it. A program's copy is not seen by a module it loads at run time unless the
# program exports its symbols: then the module uses the program's, and both agree on the type. So
# every program that links common, a program of a user against the installed package as well,
# exports its symbols in a build against libc++. libstdc++ compares the names and needs none of this.
IF(GEM_STDLIB_IS_LIBCXX AND CMAKE_EXE_EXPORTS_CXX_FLAG)
	TARGET_LINK_OPTIONS(${COMMON_LIBNAME} INTERFACE
		"$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:${CMAKE_EXE_EXPORTS_CXX_FLAG}>")
ENDIF()
