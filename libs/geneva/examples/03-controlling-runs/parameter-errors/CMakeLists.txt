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

GEM_ADD_PROGRAM(GParameterErrors LIBRARY geneva INSTALL examples/GParameterErrors CONFIGS)

# The program checks its own result (the estimate exists and covers the parameters the data were drawn
# with); the search before the estimate is stochastic, so the best of three runs counts. The fitted
# chi^2 lies near its 18 degrees of freedom (11.2 with the draws of libstdc++); 40 is above every
# likely draw of the noise and far below the start (chi^2 of about 1800).
GEM_ADD_BEST_OF_TEST(NAME GParameterErrors SIZE S ATTEMPTS 3 BEST_BELOW 40
	EXPECT "Starting an optimization run with algorithm \"Parameter Error Estimation\""
		"The parameter errors at the best individual" "The fit covers the true parameters"
	COMMAND GParameterErrors)
