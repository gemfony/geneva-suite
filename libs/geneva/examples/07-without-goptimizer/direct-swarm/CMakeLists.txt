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

GEM_ADD_PROGRAM(GDirectSwarm LIBRARY geneva INDIVIDUALS GFunctionIndividual
	INSTALL examples/GDirectSwarm CONFIGS)

# The algorithm is driven directly (no GOptimizer), on its own code defaults; the stall criterion
# halts it in well under a second.
# The result is checked: one of 3 runs ends with a best result of at most 1e-2 (a parabola with its
# minimum 0).
GEM_ADD_BEST_OF_TEST(NAME GDirectSwarm SIZE S ATTEMPTS 3 BEST_BELOW 1e-2
	COMMAND GDirectSwarm)
