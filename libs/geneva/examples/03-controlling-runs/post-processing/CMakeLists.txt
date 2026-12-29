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

GEM_ADD_PROGRAM(GPostProcessing LIBRARY geneva INDIVIDUALS GFunctionIndividual
	INSTALL examples/GPostProcessing CONFIGS)

# The adaption file shipped for GFunctionIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GFunctionIndividual )

# Without --use_post_processor; the shipped config-overrides.json caps the post-optimization EA (the
# test below) at 10 iterations.
# The result is checked: one of 3 runs ends with a best result of at most 1e-2 (a parabola with its
# minimum 0; the run starts at random values, 2.2 to 81 in 15 runs, and ended below 2e-4 in all).
GEM_ADD_BEST_OF_TEST(NAME GPostProcessing SIZE S ATTEMPTS 3 BEST_BELOW 1e-2
	COMMAND GPostProcessing -a "ea(adaption=GFunctionIndividual.json)")

# The same run with the post-processor: every evaluated individual is refined by the 10-iteration
# evolutionary algorithm of config/GPostEvolutionaryAlgorithm.json (about 2 s in Debug). That the
# post-processor ran shows in the output: the inner algorithm states its rate of sigma adaption when it
# starts, after the run has started (the run without the post-processor states it once, before). The
# refined individuals reach 2e-4 to 7e-3 already in the first iteration and ended below 5e-5 in ten
# runs.
GEM_ADD_BEST_OF_TEST(NAME GPostProcessing-post SIZE M ATTEMPTS 3 BEST_BELOW 1e-2
	EXPECT "Starting an optimization run with algorithm \"Evolutionary Algorithm\""
		"Algorithm \"ea\": the automatic sigma_sigma is"
	COMMAND GPostProcessing --use_post_processor -a "ea(adaption=GFunctionIndividual.json)")
