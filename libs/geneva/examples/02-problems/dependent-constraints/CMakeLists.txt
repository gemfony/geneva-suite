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

GEM_ADD_PROGRAM(GDependentConstraints LIBRARY geneva INDIVIDUALS GFunctionIndividual
	INSTALL examples/GDependentConstraints CONFIGS)
# The adaption file shipped for GFunctionIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual )

# End-to-end test on the materialized configuration, whose evaluation policy (config/config-overrides.json)
# lets the constraints act: the stall criterion halts the run in well under a second. The result is
# checked: one of 3 runs ends with a valid best result (the program fails otherwise) of at most 0.5. The
# two-dimensional parabola has its minimum 0 outside the constraints; inside them (x + y in
# [0.95, 1)) its smallest value is 0.45125, at x = y = 0.475. Most runs end below 0.475, about one in
# eight above 0.5.
GEM_ADD_BEST_OF_TEST(NAME GDependentConstraints SIZE S ATTEMPTS 3 BEST_BELOW 0.5
	COMMAND GDependentConstraints -a "ea(adaption=GFunctionIndividual.json)")
