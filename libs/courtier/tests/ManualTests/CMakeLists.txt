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

# A standalone multi-process exerciser of the websocket consumer (its own main(), no Catch2): one
# server and its clients as separate processes on the local host, started with
# scripts/startLocalJobs.sh, e.g.
#   startLocalJobs.sh ./GCourtierNetworkedExerciser 2 10000 websocket -- --fault_every 3
# It is not registered: the registered tests cover the same ground (courtier_grid_minimum_websocket and
# its variants run a server and clients as processes; the unit tests run the faulty items under
# clone_on_partial_return over the websocket consumer).
SET(LIBRARIES_TO_LINK courtier-test-support ${COURTIER_LIBNAME} ${Boost_LIBRARIES})

ADD_EXECUTABLE(GCourtierNetworkedExerciser GCourtierNetworkedExerciser.cpp)
TARGET_LINK_LIBRARIES(GCourtierNetworkedExerciser ${LIBRARIES_TO_LINK})
INSTALL(TARGETS GCourtierNetworkedExerciser
		DESTINATION ${INSTALL_PREFIX_DATA}/tests/courtier/ManualTests)

GEM_AGGREGATE_TARGET( "tests-courtier-manual" )
