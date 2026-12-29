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
#
################################################################################
#
# The version of the collection and the commit of its sources. Included before what uses them: the
# libraries, the installed package and the binary packages.
#
################################################################################

# The library/package version. Uneven minor numbers denote development versions
# while even minor numbers stand for production releases. The version is written
# only in libs/common/include/common/GGlobalDefines.hpp.in and is read from there.
#
# The pre-release tag (e.g. "beta1", the header's GEM_VERSION_PRERELEASE without
# its dash) rides only in the human-facing strings (full version, install prefix,
# Doxygen, CPack) -- GEM_VERSION stays pure x.y.z, as required by the library
# VERSION property and WRITE_BASIC_PACKAGE_VERSION_FILE.

SET(_GEM_VERSION_HEADER "${PROJECT_SOURCE_DIR}/libs/common/include/common/GGlobalDefines.hpp.in")
FILE(STRINGS "${_GEM_VERSION_HEADER}" _GEM_VERSION_LINES
	REGEX "^#define[ \t]+GEM_VERSION_(MAJOR|MINOR|PATCH|PRERELEASE)[ \t]")
FOREACH(_comp MAJOR MINOR PATCH)
	IF(NOT _GEM_VERSION_LINES MATCHES "#define[ \t]+GEM_VERSION_${_comp}[ \t]+([0-9]+)")
		MESSAGE(FATAL_ERROR "Cannot read GEM_VERSION_${_comp} (a plain decimal) from ${_GEM_VERSION_HEADER}")
	ENDIF()
	SET(VERSION_${_comp} "${CMAKE_MATCH_1}")
ENDFOREACH()
IF(NOT _GEM_VERSION_LINES MATCHES "#define[ \t]+GEM_VERSION_PRERELEASE[ \t]+\"(-[^\"]+)?\"")
	MESSAGE(FATAL_ERROR "Cannot read GEM_VERSION_PRERELEASE (\"\" or a tag with a leading dash, such as \"-beta1\") from ${_GEM_VERSION_HEADER}")
ENDIF()
STRING(REGEX REPLACE "^-" "" VERSION_SUFFIX "${CMAKE_MATCH_1}")

SET(GEM_VERSION ${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH})
IF(VERSION_SUFFIX STREQUAL "")
	SET(GEM_VERSION_FULL ${GEM_VERSION})
	SET(GEM_VERSION_PACKAGE ${GEM_VERSION})
ELSE()
	SET(GEM_VERSION_FULL ${GEM_VERSION}-${VERSION_SUFFIX})
	# The version of the binary packages and the pkg-config files: a pre-release tag follows a tilde,
	# which dpkg, rpm and pkg-config sort before the release itself; rpm accepts no dash in a version
	SET(GEM_VERSION_PACKAGE "${GEM_VERSION}~${VERSION_SUFFIX}")
ENDIF()

# The commit of the sources (CMakeModules/GemCommit.cmake): taken here once, so that a tree that
# does not say which commit it is does not configure, and again at every build, before the common
# library is compiled (libs/common/src/CMakeLists.txt), so that a commit made after the configure is
# seen. The one source it writes defines Gem::Common::gemCommit().
SET(GEM_COMMIT_SOURCE ${CMAKE_BINARY_DIR}/libs/common/src/GGemCommit.cpp)
EXECUTE_PROCESS(
	COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DOUTPUT=${GEM_COMMIT_SOURCE}
		-P ${PROJECT_SOURCE_DIR}/CMakeModules/GemCommit.cmake
	RESULT_VARIABLE _gem_commit_rc
	ERROR_VARIABLE _gem_commit_error
)
IF(NOT _gem_commit_rc EQUAL 0)
	MESSAGE(FATAL_ERROR "${_gem_commit_error}")
ENDIF()
