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
# Driver for the test PresetsFromDefaultConfig.
#
# The default settings of a build have one home, scripts/genevaConfig.gcfg. The tracked
# CMakePresets.json is generated from it by scripts/build.sh --print-default-preset; this driver
# fails when the tracked file differs from what the script makes of the configuration file, and
# says how to generate it again.
#
# Input (passed via -D):
#   SOURCE_DIR   the top of the source tree
#
################################################################################

IF(NOT SOURCE_DIR)
	MESSAGE(FATAL_ERROR "CheckPresetsGenerated.cmake needs -DSOURCE_DIR=<the top of the sources>")
ENDIF()

EXECUTE_PROCESS(
	COMMAND "${SOURCE_DIR}/scripts/build.sh" --print-default-preset
	RESULT_VARIABLE _status
	OUTPUT_VARIABLE _generated
	ERROR_VARIABLE _error
)
IF(NOT _status EQUAL 0)
	MESSAGE(FATAL_ERROR "build.sh --print-default-preset failed (status ${_status}):\n${_error}")
ENDIF()
FILE(READ "${SOURCE_DIR}/CMakePresets.json" _tracked)
IF(NOT _generated STREQUAL _tracked)
	MESSAGE(FATAL_ERROR "CMakePresets.json differs from what scripts/build.sh generates from "
		"scripts/genevaConfig.gcfg. Change the settings in genevaConfig.gcfg and generate the file "
		"again, at the top of the sources:\n"
		"  scripts/build.sh --print-default-preset > CMakePresets.json\n"
		"Generated:\n${_generated}")
ENDIF()
MESSAGE(STATUS "CMakePresets.json is what build.sh generates from scripts/genevaConfig.gcfg")
