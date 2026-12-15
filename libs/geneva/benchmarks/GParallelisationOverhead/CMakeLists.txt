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

SET ( EXECUTABLENAME GParallelisationOverhead )

SET ( ${EXECUTABLENAME}_SRCS
	GParallelisationOverhead.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES})


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK})

# config-overrides.json makes the run times comparable: every run gets the same fixed budget of 10
# iterations, with the stall criterion off (the library default halts after 20 iterations without
# improvement, so each run would end by chance, after 20 to 80 iterations, and the line through the
# run times would measure the stall criterion). The measurement refuses a run of another number of
# iterations than the first (GSpeedupMeasurement.hpp). The file also holds the short evaluation
# times of the serial reference, whose line is extrapolated to the longer ones. GSubClientOverhead
# overlays the same file, so that a reference of either program serves the other.
GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/benchmarks/geneva/PerformanceTests/${EXECUTABLENAME}/config )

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
ADD_TEST(NAME ${EXECUTABLENAME}Reference COMMAND ${EXECUTABLENAME} --reference)
SET_TESTS_PROPERTIES(${EXECUTABLENAME}Reference PROPERTIES
		LABELS "geneva;benchmark" TIMEOUT 600 FIXTURES_SETUP ${EXECUTABLENAME}ReferenceLine)
GEM_TEST_SIZE(${EXECUTABLENAME}Reference XL)
ADD_TEST(${EXECUTABLENAME} ${EXECUTABLENAME})
SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES
		LABELS "geneva;benchmark" TIMEOUT 600 FIXTURES_REQUIRED ${EXECUTABLENAME}ReferenceLine)
GEM_TEST_SIZE(${EXECUTABLENAME} XL)

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/benchmarks/geneva/PerformanceTests/${EXECUTABLENAME} )

# Draws the speed-up tables of several runs (for example of two consumers) into one figure. It reads
# result tables only and needs nothing of Geneva but the plotting library.
ADD_EXECUTABLE(GSpeedupFigure GSpeedupFigure.cpp)
TARGET_LINK_LIBRARIES(GSpeedupFigure ${DIETRICH_LIBNAME} ${COMMON_LIBNAME} ${Boost_LIBRARIES})
INSTALL ( TARGETS GSpeedupFigure DESTINATION ${INSTALL_PREFIX_DATA}/benchmarks/geneva/PerformanceTests/${EXECUTABLENAME} )

# The check of the serial reference (GSpeedupMeasurement.hpp): a reference on one worker is accepted,
# one whose evaluations ran on two workers is refused.
IF (GEM_BUILD_TESTS)
	ADD_EXECUTABLE(GSpeedupMeasurementTests GSpeedupMeasurementTests.cpp)
	TARGET_LINK_LIBRARIES(GSpeedupMeasurementTests
		${GENEVA_LIBRARIES} ${Boost_LIBRARIES} Catch2::Catch2WithMain)
	FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/check-measurement)
	ADD_TEST(NAME GSpeedupMeasurementTests COMMAND GSpeedupMeasurementTests
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/check-measurement)
	SET_TESTS_PROPERTIES(GSpeedupMeasurementTests PROPERTIES
		LABELS "geneva;benchmark" TIMEOUT 120 PROCESSORS 2)
	GEM_TEST_SIZE(GSpeedupMeasurementTests S)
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

	ADD_TEST(NAME GSpeedupFigureMeans
		COMMAND ${SPEEDUP_TOOLS_CHECK} figure $<TARGET_FILE:GSpeedupFigure>
			${CMAKE_CURRENT_BINARY_DIR}/check-figure)
	SET_TESTS_PROPERTIES(GSpeedupFigureMeans PROPERTIES LABELS "geneva;benchmark" TIMEOUT 60)
	GEM_TEST_SIZE(GSpeedupFigureMeans S)

	ADD_TEST(NAME ${EXECUTABLENAME}RunWithClients
		COMMAND ${SPEEDUP_TOOLS_CHECK} run $<TARGET_FILE:${EXECUTABLENAME}>
			${CMAKE_CURRENT_BINARY_DIR}/check-run-websocket websocket)
	SET_TESTS_PROPERTIES(${EXECUTABLENAME}RunWithClients PROPERTIES
		LABELS "geneva;benchmark" TIMEOUT 300 PROCESSORS 3
		FIXTURES_SETUP ${EXECUTABLENAME}SharedReference)
	GEM_TEST_SIZE(${EXECUTABLENAME}RunWithClients L)

	# The server waits for its clients before its first run (--wait_for_clients): a client started
	# seconds after the other is waited for, one client too few ends the server at the limit.
	ADD_TEST(NAME ${EXECUTABLENAME}ClientGate
		COMMAND ${SPEEDUP_TOOLS_CHECK} gate $<TARGET_FILE:${EXECUTABLENAME}>
			${CMAKE_CURRENT_BINARY_DIR}/check-gate ${CMAKE_CURRENT_BINARY_DIR}/check-run-websocket)
	SET_TESTS_PROPERTIES(${EXECUTABLENAME}ClientGate PROPERTIES
		LABELS "geneva;benchmark" TIMEOUT 300 PROCESSORS 3
		FIXTURES_REQUIRED ${EXECUTABLENAME}SharedReference)
	GEM_TEST_SIZE(${EXECUTABLENAME}ClientGate L)

	# The placement of GSubClientOverheadSameJobId's second client job on a pid of the first job's
	# Open MPI job family, on a busy host: while two processes take pids as fast as they can (a
	# parallel ctest takes 20000 to 30000 a second), a program is started on a pid of a given family
	# three times, each within the 120 s that the launcher of GSubClientOverheadSameJobId allows each of
	# its jobs. It runs 2 competitors and up to 16 racers at a time. It measures how pids are taken,
	# so the processes that other tests start meanwhile are part of the measurement: the entry runs
	# alone (RUN_SERIAL; it takes 10 to 15 s). On a host whose pid_max is too small for the
	# placement it ends with 77 and is skipped; the two SmallPidMax entries check that, with a
	# stand-in pid_max of 32768 (the kernel's default). A placement check killed with SIGKILL leaves no competitor behind, also on
	# such a host (it is killed before it places anything, and gives its placement check a stand-in
	# pid_max large enough; PlacementKilledSmallPidMax checks that). Linux only: the pids are read
	# from /proc.
	# Each attempt gives up after its 120 s with a message of its own; the TIMEOUT lies above the three
	# attempts (each may overrun its limit by the five seconds of one race) and the start, so that the
	# check's message, not the end at the TIMEOUT, says why it is red.
	IF (EXISTS /proc/sys/kernel/ns_last_pid)
		ADD_TEST(NAME SpeedupToolsPidPlacementUnderLoad COMMAND ${SPEEDUP_TOOLS_CHECK} placement 2)
		SET_TESTS_PROPERTIES(SpeedupToolsPidPlacementUnderLoad PROPERTIES
			LABELS "geneva;benchmark" TIMEOUT 480 RUN_SERIAL TRUE SKIP_RETURN_CODE 77)
		GEM_TEST_SIZE(SpeedupToolsPidPlacementUnderLoad L)

		# The placement gives up at its time limit, as the check above relies on
		ADD_TEST(NAME SpeedupToolsPlacementLimit COMMAND ${SPEEDUP_TOOLS_CHECK} placement-limit)
		SET_TESTS_PROPERTIES(SpeedupToolsPlacementLimit PROPERTIES LABELS "geneva;benchmark"
			TIMEOUT 120)
		GEM_TEST_SIZE(SpeedupToolsPlacementLimit M)

		ADD_TEST(NAME SpeedupToolsPidPlacementSmallPidMax
			COMMAND ${CMAKE_COMMAND} -E env SPEEDUP_TOOLS_PID_MAX=32768
				${SPEEDUP_TOOLS_CHECK} placement 2)
		ADD_TEST(NAME SpeedupToolsSameJobIdSmallPidMax
			COMMAND ${CMAKE_COMMAND} -E env SPEEDUP_TOOLS_PID_MAX=32768
				${SPEEDUP_TOOLS_CHECK} samejobid ${CMAKE_CURRENT_BINARY_DIR}/no-program
				${CMAKE_CURRENT_BINARY_DIR}/check-small-pid-max)
		FOREACH (_entry SpeedupToolsPidPlacementSmallPidMax SpeedupToolsSameJobIdSmallPidMax)
			SET_TESTS_PROPERTIES(${_entry} PROPERTIES LABELS "geneva;benchmark" TIMEOUT 60
				PASS_REGULAR_EXPRESSION "SKIPPED: pid_max is 32768")
			GEM_TEST_SIZE(${_entry} S)
		ENDFOREACH ()

		ADD_TEST(NAME SpeedupToolsPlacementKilled COMMAND ${SPEEDUP_TOOLS_CHECK} placement-killed)
		ADD_TEST(NAME SpeedupToolsPlacementKilledSmallPidMax
			COMMAND ${CMAKE_COMMAND} -E env SPEEDUP_TOOLS_PID_MAX=32768
				${SPEEDUP_TOOLS_CHECK} placement-killed)
		FOREACH (_entry SpeedupToolsPlacementKilled SpeedupToolsPlacementKilledSmallPidMax)
			SET_TESTS_PROPERTIES(${_entry} PROPERTIES LABELS "geneva;benchmark" TIMEOUT 60 PROCESSORS 18
				PASS_REGULAR_EXPRESSION "the placement check, killed, left no process behind")
			GEM_TEST_SIZE(${_entry} S)
		ENDFOREACH ()
	ENDIF ()

	# A check that starts MPI jobs refuses to run without MPIRUN instead of taking a launcher from
	# PATH, which GemMpiTestsRegistered could not see.
	ADD_TEST(NAME SpeedupToolsLauncherRequired
		COMMAND ${CMAKE_COMMAND} -E env --unset=MPIRUN ${SPEEDUP_TOOLS_CHECK} groups
			${CMAKE_CURRENT_BINARY_DIR}/no-program
			${CMAKE_CURRENT_BINARY_DIR}/check-launcher-required)
	SET_TESTS_PROPERTIES(SpeedupToolsLauncherRequired PROPERTIES LABELS "geneva;benchmark" TIMEOUT 60
		PASS_REGULAR_EXPRESSION "FAILED: MPIRUN is not set")
	GEM_TEST_SIZE(SpeedupToolsLauncherRequired S)

	# A job that runs into its limit is ended, and the failure carries its output and what still
	# ran: a rare hang leaves its evidence
	ADD_TEST(NAME SpeedupToolsBoundedOutput COMMAND ${SPEEDUP_TOOLS_CHECK} bounded)
	SET_TESTS_PROPERTIES(SpeedupToolsBoundedOutput PROPERTIES LABELS "geneva;benchmark" TIMEOUT 60)
	GEM_TEST_SIZE(SpeedupToolsBoundedOutput S)

	ADD_TEST(NAME ${EXECUTABLENAME}ShortReferenceRefused
		COMMAND ${SPEEDUP_TOOLS_CHECK} refusal $<TARGET_FILE:${EXECUTABLENAME}>
			${CMAKE_CURRENT_BINARY_DIR}/check-refusal)
	SET_TESTS_PROPERTIES(${EXECUTABLENAME}ShortReferenceRefused PROPERTIES
		LABELS "geneva;benchmark" TIMEOUT 300 PROCESSORS 3)
	GEM_TEST_SIZE(${EXECUTABLENAME}ShortReferenceRefused S)

	# The same run with the MQTT consumer, against the broker of courtier's tests (its fixture,
	# libs/courtier/tests/UnitTests): a server and two clients, selected with --consumer mqtt
	IF (GEM_MQTT_CONSUMER_ENABLED AND GEM_MQTT_TEST_BROKER_DIR)
		ADD_TEST(NAME ${EXECUTABLENAME}RunWithMQTTClients
			COMMAND ${CMAKE_COMMAND} -E env GEM_MQTT_TEST_BROKER_DIR=${GEM_MQTT_TEST_BROKER_DIR}
				${SPEEDUP_TOOLS_CHECK} run $<TARGET_FILE:${EXECUTABLENAME}>
				${CMAKE_CURRENT_BINARY_DIR}/check-run-mqtt mqtt
				${CMAKE_CURRENT_BINARY_DIR}/check-run-websocket)
		SET_TESTS_PROPERTIES(${EXECUTABLENAME}RunWithMQTTClients PROPERTIES
			LABELS "geneva;benchmark" TIMEOUT 300 PROCESSORS 3
			FIXTURES_REQUIRED "${EXECUTABLENAME}SharedReference;courtier_mqtt_broker")
		GEM_TEST_SIZE(${EXECUTABLENAME}RunWithMQTTClients M)
	ELSE ()
		MESSAGE(STATUS "${EXECUTABLENAME}RunWithMQTTClients not registered: no MQTT consumer or test broker")
	ENDIF ()

	IF (GEM_MPI_CONSUMER_ENABLED)
		GEM_ADD_MPI_TEST(NAME ${EXECUTABLENAME}RunWithMPIClients TIMEOUT 300
			COMMAND ${CMAKE_COMMAND} -E env
				"MPIRUN=${MPIEXEC_EXECUTABLE} ${MPIEXEC_PREFLAGS} ${MPIEXEC_NUMPROC_FLAG}"
				${SPEEDUP_TOOLS_CHECK} run $<TARGET_FILE:${EXECUTABLENAME}>
				${CMAKE_CURRENT_BINARY_DIR}/check-run-mpi mpi
				${CMAKE_CURRENT_BINARY_DIR}/check-run-websocket)
		SET_TESTS_PROPERTIES(${EXECUTABLENAME}RunWithMPIClients PROPERTIES
			LABELS "geneva;benchmark" PROCESSORS 3
			FIXTURES_REQUIRED ${EXECUTABLENAME}SharedReference)
		GEM_TEST_SIZE(${EXECUTABLENAME}RunWithMPIClients M)
	ELSE ()
		MESSAGE(STATUS "${EXECUTABLENAME}RunWithMPIClients not registered: no MPI consumer or launcher")
	ENDIF ()
ELSE ()
	MESSAGE(STATUS "The checks of the speed-up tools are not registered: no Python 3 interpreter found")
ENDIF ()
