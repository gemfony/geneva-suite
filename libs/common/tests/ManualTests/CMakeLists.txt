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

# Programs to run by hand: a usage demo of the logger and a load test of the thread pool. They are
# built, but not registered as tests: what they exercise is asserted by the unit tests (GLoggerTests,
# GThreadPoolTests), and a second, slower copy of those checks in the gate would add nothing.
ADD_SUBDIRECTORY ( GLoggerTest )
ADD_SUBDIRECTORY ( GThreadPoolTest )

GEM_AGGREGATE_TARGET( "tests-common-manual" )
