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

GEM_ADD_PROGRAM(GParameterObjectUsagePatterns LIBRARY geneva INDIVIDUALS GFunctionIndividual
	INSTALL examples/GParameterObjectUsagePatterns CONFIGS)

# A parameter-object walkthrough rather than an optimization: it runs a fixed script of usage patterns
# and returns in well under a second, so it needs no budget of its own. Its result is what it prints:
# the start values and bounds the builder calls of the script declare.
GEM_REGISTER_TEST(GParameterObjectUsagePatterns LIBRARY geneva KIND example SIZE S
	COMMAND ${CMAKE_COMMAND}
		-DCOMMAND=$<TARGET_FILE:GParameterObjectUsagePatterns>
		-DEXPECT_EXIT=zero
		"-DEXPECT=double values (6): 1 0 0 0 0 0 ;double values (5): 0.5 0 0 0 0 ;int32  values (4): 0 4 4 4 ;bool   values (5): 1 0 0 0 0 ;double values (6): 3 3 0 0 0 0 ;Double bounds: [-10, 10] [-10, 10]"
		-DLIMIT=60
		-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
