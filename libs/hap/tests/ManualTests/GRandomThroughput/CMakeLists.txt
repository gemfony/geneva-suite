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

GEM_ADD_PROGRAM(GRandomThroughput LIBRARY hap INSTALL tests/hap/ManualTests/GRandomThroughput)

# A benchmark: it prints the throughput of one source and checks nothing. Registered once per
# source with a few cycles, it is a smoke run of each source's draw path in a process of its own (a
# crash, a hang or an exception turns it red); the numbers it prints are no measurement.
FOREACH ( _source queue local staged quarantine )
	GEM_REGISTER_TEST(GRandomThroughput_${_source} LIBRARY hap SIZE S
		COMMAND GRandomThroughput --source ${_source} --cycles 20 --threads 2)
ENDFOREACH ()
