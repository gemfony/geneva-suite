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

GEM_ADD_PROGRAM(GConfigFileCreation LIBRARY common INSTALL examples/GConfigFileCreation CONFIGS)

# Writes and re-reads a configuration file through GParserBuilder; no optimization is run, so it
# returns in well under a second.
GEM_REGISTER_TEST(GConfigFileCreation LIBRARY common KIND example SIZE S)

# --update_configs: the file is written, finishConfigEmission() logs and main() returns 0
FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/update-configs)
GEM_REGISTER_TEST(GConfigFileCreationUpdateConfigs LIBRARY common KIND example SIZE S
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/update-configs
	COMMAND GConfigFileCreation --update_configs)

# A mode other than 0 (create) or 1 (parse) is refused with a message that names it
GEM_REGISTER_TEST(GConfigFileCreationUnknownMode LIBRARY common KIND example SIZE S
	PROPERTIES PASS_REGULAR_EXPRESSION "creation_switcher is 0 \\(create the file\\) or 1 \\(parse it\\), not 2"
	COMMAND GConfigFileCreation --creation_switcher 2)
