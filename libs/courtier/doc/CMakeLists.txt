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
# Per-library Doxygen target for the Courtier library (the consumer /
# transport parallelisation framework).

IF (NOT DOXYGEN_FOUND)
	RETURN ()
ENDIF ()

SET (GEM_DOC_LIB_NAME "courtier")
STRING (CONCAT GEM_DOC_LIB_DESC "Consumer-based parallelisation framework: "
		"the process-global GConsumerRegistry, thread-pool / websocket / "
		"MQTT / MPI / batch consumers, the launcher, command-container protocol, "
		"processing-container CRTP")
# Upstream: weft and common. Single space-separated string (multi-arg SET would
# create a semicolon-separated CMake list, which Doxygen does NOT parse as a
# TAGFILES separator).
STRING (JOIN " " GEM_DOC_TAGFILES
		"${CMAKE_BINARY_DIR}/libs/weft/doc/weft.tag=../../../weft/doc/html"
		"${CMAKE_BINARY_DIR}/libs/common/doc/common.tag=../../../common/doc/html")

CONFIGURE_FILE (
	${PROJECT_SOURCE_DIR}/CMakeModules/Doxyfile.in
	${CMAKE_CURRENT_BINARY_DIR}/Doxyfile
	@ONLY
)

ADD_CUSTOM_TARGET (doc-courtier
	COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_CURRENT_BINARY_DIR}/Doxyfile
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMENT "Generating Doxygen documentation for the Courtier library"
	VERBATIM
)

ADD_DEPENDENCIES (doc-courtier doc-weft doc-common)
