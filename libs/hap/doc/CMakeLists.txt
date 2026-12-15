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
# Per-library Doxygen target for the Hap library.

IF (NOT DOXYGEN_FOUND)
	RETURN ()
ENDIF ()

SET (GEM_DOC_LIB_NAME "hap")
STRING (CONCAT GEM_DOC_LIB_DESC "Random-number library: GRandomT, GRandomFactory, "
		"distribution wrappers, xoshiro256++ "
		"engine with optional SIMD bulk-refill")
# Upstream: weft and common -- the tag files where their docs are built (libs/<lib>/doc in the build
# tree), and the relative html paths from libs/hap/doc/html. Joined into one space-separated string
# (see the courtier counterpart for why it is not a CMake list).
STRING (JOIN " " GEM_DOC_TAGFILES
		"${CMAKE_BINARY_DIR}/libs/weft/doc/weft.tag=../../../weft/doc/html"
		"${CMAKE_BINARY_DIR}/libs/common/doc/common.tag=../../../common/doc/html")

CONFIGURE_FILE (
	${PROJECT_SOURCE_DIR}/CMakeModules/Doxyfile.in
	${CMAKE_CURRENT_BINARY_DIR}/Doxyfile
	@ONLY
)

ADD_CUSTOM_TARGET (doc-hap
	COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_CURRENT_BINARY_DIR}/Doxyfile
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMENT "Generating Doxygen documentation for the Hap library"
	VERBATIM
)

# Tag-file ordering: weft's and common's docs must exist when hap's runs so the upstream
# tag files are available for cross-references.
ADD_DEPENDENCIES (doc-hap doc-weft doc-common)
