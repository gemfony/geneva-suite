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

GEM_ADD_PROGRAM(GAlgorithmChaining LIBRARY geneva INDIVIDUALS GFunctionIndividual
	INSTALL examples/GAlgorithmChaining CONFIGS)

# The adaption file shipped for GFunctionIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual )

# End-to-end test of the algorithm CHAIN: each algorithm halts on the stall criterion and hands its
# best individuals to the next, so the whole chain finishes in well under a second. The result is
# checked: one of 3 runs ends with a best result of at most 1e-2 (a parabola with its minimum 0;
# the run starts at random values, 0.03 to 64 in ten runs, and ended below 1e-9), and the gradient
# descent begins at the best the evolutionary algorithm reached (it did in all ten runs), which a
# chain that does not hand its best individuals over misses.
GEM_ADD_BEST_OF_TEST(NAME GAlgorithmChaining SIZE S ATTEMPTS 3 BEST_BELOW 1e-2 HANDS_OVER
	COMMAND GAlgorithmChaining)
