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
# Driver of the test TestTmpdirInBuildTree: ctest starts every test with TMPDIR set to the
# temporary directory of its build tree (GEM_TEST_TMPDIR, GemTestSize.cmake). Fails if TMPDIR is
# unset, not a directory, or outside BUILD_TREE -- then two test runs of different build trees at
# the same time would share the fixed names their tests write below the temporary directory.
#
################################################################################

IF(NOT DEFINED BUILD_TREE)
	MESSAGE(FATAL_ERROR "CheckTestTmpdir.cmake needs -DBUILD_TREE=<the build tree>")
ENDIF()
IF(NOT DEFINED ENV{TMPDIR})
	MESSAGE(FATAL_ERROR "TMPDIR is not set for this test: GEM_TEST_SIZE did not set it")
ENDIF()
SET(_tmpdir "$ENV{TMPDIR}")
IF(NOT IS_DIRECTORY "${_tmpdir}")
	MESSAGE(FATAL_ERROR "TMPDIR (${_tmpdir}) is not a directory")
ENDIF()
FILE(REAL_PATH "${_tmpdir}" _tmpdir_real)
FILE(REAL_PATH "${BUILD_TREE}" _tree_real)
CMAKE_PATH(IS_PREFIX _tree_real "${_tmpdir_real}" NORMALIZE _inside)
IF(NOT _inside)
	MESSAGE(FATAL_ERROR "TMPDIR (${_tmpdir}) lies outside the build tree (${BUILD_TREE})")
ENDIF()
MESSAGE(STATUS "TMPDIR of the tests: ${_tmpdir}")
