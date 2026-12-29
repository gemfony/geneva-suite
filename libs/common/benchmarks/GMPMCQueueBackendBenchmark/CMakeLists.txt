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

GEM_ADD_PROGRAM(GMPMCQueueBackendBenchmark LIBRARY common
	INSTALL benchmarks/common/GMPMCQueueBackendBenchmark)

# The measurement -- all three loads, about 5 minutes on the development host with -O2 and about 6 in
# Debug -- is started by hand:
#   ./GMPMCQueueBackendBenchmark
#   ./GMPMCQueueBackendBenchmark --items 20000000 --max 16
# The registered run is the short form (--quick: the same rows, less work per row), about 12 s in
# Debug. Every run checks that no item is lost; a lost one prints "*** FAIL ***", which fails the
# test.
GEM_REGISTER_TEST(GMPMCQueueBackendBenchmark LIBRARY common KIND benchmark SIZE M
	PROPERTIES PROCESSORS 32 FAIL_REGULAR_EXPRESSION "\\*\\*\\* FAIL \\*\\*\\*"
	COMMAND GMPMCQueueBackendBenchmark --quick)
