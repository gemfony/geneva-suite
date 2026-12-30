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

# One ctest entry per test case: a finalized or destroyed factory stays so for the life of the
# process, so every case needs a fresh one. The time limit turns a draw or a destructor that waits
# for ever into a failure.

GEM_ADD_PROGRAM(HapFactoryLifecycleTests LIBRARY hap LIBRARIES Catch2::Catch2WithMain
	INSTALL tests/hap/HapFactoryLifecycleTests)

FOREACH ( _case draw-after-finalize factory-destroyed-full-buffer empty-package-refused
		moved-package producers-replaced fork-draw fork-seeds )
	GEM_REGISTER_TEST(HapFactoryLifecycleTests_${_case} LIBRARY hap SIZE S
		COMMAND HapFactoryLifecycleTests "[${_case}]")
ENDFOREACH ()

GEM_AGGREGATE_TARGET( "tests-hap-lifecycle" )
