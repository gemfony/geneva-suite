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

GEM_ADD_PROGRAM(GBlockingMPMCQueueTBenchmark LIBRARY common
	INSTALL benchmarks/common/GBlockingMPMCQueueTBenchmark)

# The measurement -- the full sweep up to 8 producers and 8 consumers, about 45 s on the development
# host in Release and about 130 s in Debug -- is started by hand:
#   ./GBlockingMPMCQueueTBenchmark
#   ./GBlockingMPMCQueueTBenchmark --producers 8 --consumers 8 --items 50000000
# The registered run is the short sweep (--quick), about 2 s in Debug. Every run checks that no item is
# lost; a lost one prints "*** FAIL ***", which fails the test.
GEM_REGISTER_TEST(GBlockingMPMCQueueTBenchmark LIBRARY common KIND benchmark SIZE M
	PROPERTIES PROCESSORS 16 FAIL_REGULAR_EXPRESSION "\\*\\*\\* FAIL \\*\\*\\*"
	COMMAND GBlockingMPMCQueueTBenchmark --quick)
