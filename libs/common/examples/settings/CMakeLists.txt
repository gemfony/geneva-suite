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

GEM_ADD_PROGRAM(GSettingsExample LIBRARY common INSTALL examples/GSettingsExample)

# The example runs from a working directory of its own (it writes ./config there)
FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/run)
GEM_REGISTER_TEST(GSettingsExample LIBRARY common KIND example SIZE S
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/run
	PROPERTIES PASS_REGULAR_EXPRESSION "every 30 min, at most 02:00:00, keeping 3 to 10 backups, compressed at level 9"
	COMMAND GSettingsExample --interval_min 30 --level)

# A value its check() refuses ends the program with an error (it is not corrected)
GEM_REGISTER_TEST(GSettingsExampleRefuses LIBRARY common KIND example SIZE S
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/run
	PROPERTIES WILL_FAIL TRUE DEPENDS GSettingsExample
	COMMAND GSettingsExample --level 12)
