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

GEM_ADD_PROGRAM(GConsumerOverhead LIBRARY geneva INDIVIDUALS GFunctionIndividual
	INSTALL tests/geneva/PerformanceTests/GConsumerOverhead CONFIGS)

# The registered run is the benchmark with its defaults: 100 individuals of a 100-dimensional
# parabola, started at random values, until the stall criterion ends the run (2 to 3 s in Debug).
# It fails when the run does not improve on the best of its random start, the one result without
# which the measured overhead means nothing.
GEM_REGISTER_TEST(GConsumerOverhead LIBRARY geneva SIZE M)
