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

# config-overrides.json makes the run times comparable: every run gets the same fixed budget of 10
# iterations, with the stall criterion off (the library default halts after 20 iterations without
# improvement, so each run would end by chance, after 20 to 80 iterations, and the line through the
# run times would measure the stall criterion). The measurement refuses a run of another number of
# iterations than the first (GSpeedupMeasurement.hpp). The file also holds the short evaluation
# times of the serial reference, whose line is extrapolated to the longer ones. GSubClientOverhead
# overlays the same file, so that a reference of either program serves the other.
GEM_ADD_PROGRAM(GParallelisationOverhead LIBRARY geneva
	INSTALL benchmarks/geneva/PerformanceTests/GParallelisationOverhead CONFIGS)

# A throughput-scale run that measures the overhead of parallel execution against a deliberately
# delayed evaluation, so it takes minutes, not seconds. A run is 10 iterations of the population of
# 42 (2 parents), 402 evaluations. The serial reference: 402 x (0.01 + 0.05 + 0.1) s x 3 measurements
# = 193 s. The measurement, on the hardware threads of the host (32 on the development host, so two
# rounds of evaluations per iteration; a host with fewer threads takes more rounds): 10 x 2 x
# (0.001 + 0.01 + 0.1 + 0.5 + 1) s x 5 measurements = 161 s, plus a warm-up run and the pauses.
# Measured on the development host: 197 s and 166 s. Registered like every other test; what keeps it
# out of the development loop is its measured size (XL), not a flag.
#
# The TIMEOUT is ~3x the longer of the two: a wall-clock measurement of PARALLEL throughput needs that
# margin, or a slower or busier machine trips the clock and reports a defect that is not there.
# Two runs: the serial reference first (it stores its line in the working directory), then the
# measurement, which reads it.
GEM_REGISTER_TEST(GParallelisationOverheadReference LIBRARY geneva KIND benchmark SIZE XL
	TIMEOUT 600
	PROPERTIES FIXTURES_SETUP GParallelisationOverheadReferenceLine
	COMMAND GParallelisationOverhead --reference)
GEM_REGISTER_TEST(GParallelisationOverhead LIBRARY geneva KIND benchmark SIZE XL TIMEOUT 600
	PROPERTIES FIXTURES_REQUIRED GParallelisationOverheadReferenceLine)

# Draws the speed-up tables of several runs (for example of two consumers) into one figure. It reads
# result tables only and needs nothing of Geneva but the plotting library.
GEM_ADD_PROGRAM(GSpeedupFigure LIBRARY dietrich
	INSTALL benchmarks/geneva/PerformanceTests/GParallelisationOverhead)

# The check of the serial reference (GSpeedupMeasurement.hpp): a reference on one worker is accepted,
# one whose evaluations ran on two workers is refused.
IF (GEM_BUILD_TESTS)
	GEM_ADD_PROGRAM(GSpeedupMeasurementTests LIBRARY geneva LIBRARIES Catch2::Catch2WithMain)
	FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/check-measurement)
	GEM_REGISTER_TEST(GSpeedupMeasurementTests LIBRARY geneva KIND benchmark SIZE S
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/check-measurement
		PROPERTIES PROCESSORS 2)
ENDIF ()

# The tools around this benchmark are checked with short runs (they are not measurements): the
# figure of prepared tables, whose means must be those of compareSpeedups.py; a run of
# runWithClients.sh with two websocket clients, and one with the MPI consumer that shares its serial
# reference; and the refusal of a reference too short to give its line an error. A Python 3
# interpreter and an MPI launcher are dependencies of these tests only, so a test is registered
# where configure finds what it needs.
FIND_PACKAGE(Python3 COMPONENTS Interpreter QUIET)
IF (Python3_Interpreter_FOUND)
	SET(SPEEDUP_TOOLS_CHECK ${CMAKE_COMMAND} -E env PYTHONDONTWRITEBYTECODE=1
		${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/testSpeedupTools.py)

	GEM_REGISTER_TEST(GSpeedupFigureMeans LIBRARY geneva KIND benchmark SIZE S
		COMMAND ${SPEEDUP_TOOLS_CHECK} figure $<TARGET_FILE:GSpeedupFigure>
			${CMAKE_CURRENT_BINARY_DIR}/check-figure)

	GEM_REGISTER_TEST(GParallelisationOverheadRunWithClients LIBRARY geneva KIND benchmark SIZE L
		PROPERTIES PROCESSORS 3 FIXTURES_SETUP GParallelisationOverheadSharedReference
		COMMAND ${SPEEDUP_TOOLS_CHECK} run $<TARGET_FILE:GParallelisationOverhead>
			${CMAKE_CURRENT_BINARY_DIR}/check-run-websocket websocket)

	# The server waits for its clients before its first run (--wait_for_clients): a client started
	# seconds after the other is waited for, one client too few ends the server at the limit.
	GEM_REGISTER_TEST(GParallelisationOverheadClientGate LIBRARY geneva KIND benchmark SIZE L
		PROPERTIES PROCESSORS 3 FIXTURES_REQUIRED GParallelisationOverheadSharedReference
		COMMAND ${SPEEDUP_TOOLS_CHECK} gate $<TARGET_FILE:GParallelisationOverhead>
			${CMAKE_CURRENT_BINARY_DIR}/check-gate ${CMAKE_CURRENT_BINARY_DIR}/check-run-websocket)

	# A check that starts MPI jobs refuses to run without MPIRUN instead of taking a launcher from
	# PATH, which GemMpiTestsRegistered could not see.
	GEM_REGISTER_TEST(SpeedupToolsLauncherRequired LIBRARY geneva KIND benchmark SIZE S
		PROPERTIES PASS_REGULAR_EXPRESSION "FAILED: MPIRUN is not set"
		COMMAND ${CMAKE_COMMAND} -E env --unset=MPIRUN ${SPEEDUP_TOOLS_CHECK} groups
			${CMAKE_CURRENT_BINARY_DIR}/no-program
			${CMAKE_CURRENT_BINARY_DIR}/check-launcher-required)

	# A job that runs into its limit is ended, and the failure carries its output and what still
	# ran: a rare hang leaves its evidence
	GEM_REGISTER_TEST(SpeedupToolsBoundedOutput LIBRARY geneva KIND benchmark SIZE S
		COMMAND ${SPEEDUP_TOOLS_CHECK} bounded)

	GEM_REGISTER_TEST(GParallelisationOverheadShortReferenceRefused LIBRARY geneva KIND benchmark
		SIZE S
		PROPERTIES PROCESSORS 3
		COMMAND ${SPEEDUP_TOOLS_CHECK} refusal $<TARGET_FILE:GParallelisationOverhead>
			${CMAKE_CURRENT_BINARY_DIR}/check-refusal)

	# The same run with the MQTT consumer, against the broker of courtier's tests (its fixture,
	# libs/courtier/tests/UnitTests): a server and two clients, selected with --consumer mqtt
	IF (GEM_MQTT_CONSUMER_ENABLED AND GEM_MQTT_TEST_BROKER_DIR)
		GEM_REGISTER_TEST(GParallelisationOverheadRunWithMQTTClients LIBRARY geneva KIND benchmark
			SIZE M
			PROPERTIES PROCESSORS 3 FIXTURES_REQUIRED "GParallelisationOverheadSharedReference;courtier_mqtt_broker"
			COMMAND ${CMAKE_COMMAND} -E env GEM_MQTT_TEST_BROKER_DIR=${GEM_MQTT_TEST_BROKER_DIR}
				${SPEEDUP_TOOLS_CHECK} run $<TARGET_FILE:GParallelisationOverhead>
				${CMAKE_CURRENT_BINARY_DIR}/check-run-mqtt mqtt
				${CMAKE_CURRENT_BINARY_DIR}/check-run-websocket)
	ELSE ()
		MESSAGE(STATUS "GParallelisationOverheadRunWithMQTTClients not registered: no MQTT consumer or test broker")
	ENDIF ()

	IF (GEM_MPI_CONSUMER_ENABLED)
		GEM_ADD_MPI_TEST(NAME GParallelisationOverheadRunWithMPIClients LIBRARY geneva KIND benchmark
			SIZE M TIMEOUT 300
			PROPERTIES PROCESSORS 3 FIXTURES_REQUIRED GParallelisationOverheadSharedReference
			COMMAND ${CMAKE_COMMAND} -E env
				"MPIRUN=${MPIEXEC_EXECUTABLE} ${MPIEXEC_PREFLAGS} ${MPIEXEC_NUMPROC_FLAG}"
				${SPEEDUP_TOOLS_CHECK} run $<TARGET_FILE:GParallelisationOverhead>
				${CMAKE_CURRENT_BINARY_DIR}/check-run-mpi mpi
				${CMAKE_CURRENT_BINARY_DIR}/check-run-websocket)
	ELSE ()
		MESSAGE(STATUS "GParallelisationOverheadRunWithMPIClients not registered: no MPI consumer or launcher")
	ENDIF ()
ELSE ()
	MESSAGE(STATUS "The checks of the speed-up tools are not registered: no Python 3 interpreter found")
ENDIF ()
