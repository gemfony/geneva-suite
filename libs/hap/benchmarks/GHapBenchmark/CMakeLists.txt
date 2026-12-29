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

GEM_ADD_PROGRAM(GHapBenchmark LIBRARY hap INSTALL benchmarks/hap/GHapBenchmark)

# The measurement -- the full run with 1, 4 and 16 proxies, about 8 s on the development host in
# Release and about 65 s in Debug -- is started by hand:
#   ./GHapBenchmark
#   ./GHapBenchmark --proxies 32 --producers 8 --total 2000000000
# The registered run is the short one (--quick: 1 and 4 proxies, less work), about 8 s in Debug.
GEM_REGISTER_TEST(GHapBenchmark LIBRARY hap KIND benchmark SIZE M
	COMMAND GHapBenchmark --quick
	PROPERTIES PROCESSORS 16)
