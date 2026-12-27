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

# courtier's own closure only (CourtierProgramsLinkOnlyCourtier): the work items of the test support,
# courtier (and through it common and weft), Boost and Catch2
SET(LIBRARIES_TO_LINK
		courtier-test-support
		${COURTIER_LIBNAME}
		${Boost_LIBRARIES}
		Catch2::Catch2WithMain)


# Helper: declare a Courtier Catch2 test executable
#
#     gem_courtier_test(<exe-name> <size> <source-files...>)
#
# register it with CTest under the "courtier" label plus its size label, install it, and add
# it to the tests-courtier-unit aggregate.
#
# <size> is S, M, L or XL, measured -- see the "Running the test suite" section of INSTALL. It
# is a required argument on purpose: a new test cannot be added without saying what it costs,
# because the size is what decides whether a gate runs it.
#
# An optional "SPEC <test spec>" before the sources makes the entry run only the Catch2 test cases
# the spec selects (see gem_courtier_test_entry() for a second entry of the same executable).
# Every entry ends after this many seconds at most, as the tree's other tests do with their TIMEOUT
# (ctest's default is 1500 s): a test that hangs instead of failing is ended in reasonable time.
# Generous, for the sanitizer builds and a loaded host.
SET(GEM_COURTIER_TEST_TIMEOUT 600)

FUNCTION(gem_courtier_test name size)
	CMAKE_PARSE_ARGUMENTS(PARSE_ARGV 2 arg "" "SPEC" "")
	ADD_EXECUTABLE(${name} ${arg_UNPARSED_ARGUMENTS})
	TARGET_LINK_LIBRARIES(${name} ${LIBRARIES_TO_LINK})
	ADD_TEST(NAME ${name} COMMAND $<TARGET_FILE:${name}> ${arg_SPEC})
	SET_TESTS_PROPERTIES(${name} PROPERTIES LABELS "courtier" TIMEOUT ${GEM_COURTIER_TEST_TIMEOUT})
	GEM_TEST_SIZE(${name} ${size})
	INSTALL(TARGETS ${name} DESTINATION ${INSTALL_PREFIX_DATA}/tests/courtier/UnitTests)
ENDFUNCTION()

# Helper: a further CTest entry of an executable declared with gem_courtier_test(), running the
# test cases <spec> selects
#
#     gem_courtier_test_entry(<entry-name> <exe-name> <size> <spec>)
#
# The program is named by its target, so that an entry may run in a working directory of its own.
FUNCTION(gem_courtier_test_entry entry exe size spec)
	ADD_TEST(NAME ${entry} COMMAND $<TARGET_FILE:${exe}> ${spec})
	SET_TESTS_PROPERTIES(${entry} PROPERTIES LABELS "courtier" TIMEOUT ${GEM_COURTIER_TEST_TIMEOUT})
	GEM_TEST_SIZE(${entry} ${size})
ENDFUNCTION()

# Submission-path unit tests.
#
# None of these needs a RESOURCE_LOCK under `ctest -j`, including those that really put a server on
# the loopback interface: GCourtierWebsocketTests and its siblings construct their consumer with
# port 0 and ask the bound socket for the port it actually got (port()), so the kernel hands every
# concurrent instance a distinct ephemeral port. Keep it that way -- a test that hard-codes a port
# number is the thing that would need serializing.
gem_courtier_test(GWireBlobRegistryTests  S  GWireBlobRegistryTests.cpp)
gem_courtier_test(GProcessableIdentityTests S  GProcessableIdentityTests.cpp)
gem_courtier_test(GCommandContainerSerializationTests S  GCommandContainerSerializationTests.cpp)
gem_courtier_test(GProcessingStatusTests    S  GProcessingStatusTests.cpp)
gem_courtier_test(GCourtierPolicyTests      S  GCourtierPolicyTests.cpp)
gem_courtier_test(GCourtierRepairTests      S  GCourtierRepairTests.cpp GSimNetTestSupport.hpp)
gem_courtier_test(GCourtierConsumerConfigTests S  GCourtierConsumerConfigTests.cpp
	GLateCapacityTestSupport.hpp GLateReturnTestSupport.hpp)
gem_courtier_test(GCourtierTimeoutTests     L  SPEC "~[stoprequest]" GCourtierTimeoutTests.cpp GSimNetTestSupport.hpp)
# The case that ends in a stop request of its process
gem_courtier_test_entry(GCourtierNoClientLeftTests GCourtierTimeoutTests S "[stoprequest]")
gem_courtier_test(GCourtierConcurrencyTests S  GCourtierConcurrencyTests.cpp GSimNetTestSupport.hpp)
gem_courtier_test(GCourtierClientTests      M  GCourtierClientTests.cpp)
gem_courtier_test(GCourtierWebsocketTests   M  GCourtierWebsocketTests.cpp GTcpRelay.hpp)
# L: one case waits out the handshake limit of 30 s that bounds a close without keep-alive
gem_courtier_test(GCourtierWebsocketPeerTests L  GCourtierWebsocketPeerTests.cpp)
gem_courtier_test(GCourtierWebsocketTransportTests S  GCourtierWebsocketTransportTests.cpp)
# The end of a run on the websocket transport: every client is told, within a bound
gem_courtier_test(GCourtierWebsocketStopTests M  GCourtierWebsocketStopTests.cpp)
# The rules of GPeerI.hpp on the in-process pair of GInProcessPeer.hpp (a header of this
# directory, used by later tests of the roles as their transport), on the MPI transport's ends
# over the in-memory stand-in for MPI (GMPIFakeCalls.hpp) and, where courtier has it, on the MQTT
# transport's ends (see below): one set of rule tests for all. Its cases on the MQTT transport go
# through a broker (about 8 s, most of it in the 40 ms the broker waits before it sends a second
# small packet: its set_tcp_nodelay is off, see tests/mqttTestBroker.sh), which makes the entry M.
IF(GEM_MQTT_CONSUMER_ENABLED)
	FIND_PROGRAM(GEM_MOSQUITTO_EXECUTABLE mosquitto PATHS /usr/sbin /usr/local/sbin)
ENDIF()
IF(GEM_MQTT_CONSUMER_ENABLED AND GEM_MOSQUITTO_EXECUTABLE)
	SET(_gem_rules_size M)
ELSE()
	SET(_gem_rules_size S)
ENDIF()
gem_courtier_test(GCourtierPeerRulesTests ${_gem_rules_size} GCourtierPeerRulesTests.cpp GInProcessPeer.hpp
	GInProcessTestSupport.hpp GMPIFakeCalls.hpp GPeerTestRole.hpp GMqttTestSupport.hpp)
gem_courtier_test(GCourtierPeerSessionTests S  GCourtierPeerSessionTests.cpp GInProcessPeer.hpp
	GInProcessTestSupport.hpp)
gem_courtier_test(GCourtierPeerConsumerTests S  GCourtierPeerConsumerTests.cpp GInProcessPeer.hpp
	GInProcessTestSupport.hpp)
gem_courtier_test(GCourtierPeerClientTests  M  SPEC "~[programidentity]" GCourtierPeerClientTests.cpp
	GInProcessPeer.hpp GInProcessTestSupport.hpp)
# The identity of the program is one per process and is set by the case this entry runs
gem_courtier_test_entry(GCourtierPeerClientProgramTests GCourtierPeerClientTests S "[programidentity]")
gem_courtier_test(GCourtierLifecycleTests   M  GCourtierLifecycleTests.cpp)
# The launcher (courtier/GLauncherT.hpp) with consumer modules of its own (launcher/): the default
# consumer, help, a malformed command line, the refusals, a choice in main() against the command
# line. The program is linked with exported symbols, so that a module shares its catalogue. Under
# --update_configs the parser rewrites configuration files for the rest of the process: that case
# runs in an entry of its own.
gem_courtier_test(GCourtierLauncherTests S SPEC "~[refresh]" GCourtierLauncherTests.cpp
	launcher/GLauncherTestSupport.hpp)
gem_courtier_test_entry(GCourtierLauncherRefreshTests GCourtierLauncherTests S "[refresh]")
# It writes and checks the configuration files below its working directory (./config): a directory
# of its own, so that it sees only the files it wrote and no other entry removes them meanwhile
FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/launcher-refresh)
SET_TESTS_PROPERTIES(GCourtierLauncherRefreshTests PROPERTIES
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/launcher-refresh)
SET_TARGET_PROPERTIES(GCourtierLauncherTests PROPERTIES ENABLE_EXPORTS ON)
FOREACH(_module threads needy foreign)
	STRING(SUBSTRING ${_module} 0 1 _first)
	STRING(TOUPPER ${_first} _first)
	STRING(SUBSTRING ${_module} 1 -1 _rest)
	SET(_target gem_launcher_test_${_module})
	ADD_LIBRARY(${_target} MODULE launcher/GLauncher${_first}${_rest}Module.cpp)
	SET_TARGET_PROPERTIES(${_target} PROPERTIES PREFIX "lib")
	# A module links nothing: it resolves the libraries in the program (ENABLE_EXPORTS)
	TARGET_INCLUDE_DIRECTORIES(${_target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
		$<TARGET_PROPERTY:courtier-test-support,INTERFACE_INCLUDE_DIRECTORIES>)
	ADD_DEPENDENCIES(GCourtierLauncherTests ${_target})
ENDFOREACH()
# The foreign module lies under another name, so that it is no consumer module of the tests
SET_TARGET_PROPERTIES(gem_launcher_test_foreign PROPERTIES OUTPUT_NAME gem_launcher_foreign)
TARGET_COMPILE_DEFINITIONS(GCourtierLauncherTests PRIVATE
	GEM_LAUNCHER_TEST_MODULE_DIR="$<TARGET_FILE_DIR:gem_launcher_test_threads>"
	GEM_LAUNCHER_TEST_FOREIGN_MODULE="$<TARGET_FILE:gem_launcher_test_foreign>")
# The batch consumer on the launcher: its need of a marshaller for the item type (no backend is used)
gem_courtier_test(GCourtierLauncherBatchTests S GCourtierLauncherBatchTests.cpp)
SET_TARGET_PROPERTIES(GCourtierLauncherBatchTests PROPERTIES ENABLE_EXPORTS ON)
ADD_LIBRARY(gem_launcher_batch MODULE launcher/GLauncherBatchModule.cpp)
SET_TARGET_PROPERTIES(gem_launcher_batch PROPERTIES PREFIX "lib" OUTPUT_NAME gem_launcher_batch_batch)
TARGET_INCLUDE_DIRECTORIES(gem_launcher_batch PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
	$<TARGET_PROPERTY:courtier-test-support,INTERFACE_INCLUDE_DIRECTORIES>)
ADD_DEPENDENCIES(GCourtierLauncherBatchTests gem_launcher_batch)
# A module that contributes an evaluation backend, loaded with --module
ADD_LIBRARY(gem_launcher_backend MODULE launcher/GLauncherBackendModule.cpp)
SET_TARGET_PROPERTIES(gem_launcher_backend PROPERTIES PREFIX "lib")
TARGET_INCLUDE_DIRECTORIES(gem_launcher_backend PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
	$<TARGET_PROPERTY:courtier-test-support,INTERFACE_INCLUDE_DIRECTORIES>)
ADD_DEPENDENCIES(GCourtierLauncherBatchTests gem_launcher_backend)
TARGET_COMPILE_DEFINITIONS(GCourtierLauncherBatchTests PRIVATE
	GEM_LAUNCHER_TEST_MODULE_DIR="$<TARGET_FILE_DIR:gem_launcher_batch>"
	GEM_LAUNCHER_TEST_BACKEND_MODULE="$<TARGET_FILE:gem_launcher_backend>")
# run() returns only once no evaluation of the client runs any more, also when it is asked to close
# while one runs
gem_courtier_test(GCourtierClientRunEndTests M  GCourtierClientRunEndTests.cpp)
# The TCP relay that stands between a client and its server in the tests of a lost connection
gem_courtier_test(GTcpRelayTests            S  GTcpRelayTests.cpp GTcpRelay.hpp)
# A result that a client carries from one server process to another is dropped there; the first
# server runs in a process of its own (the helper below), because a server tells the items of
# another process from its own by a salt drawn once per process
ADD_EXECUTABLE(GCourtierHelperServer GCourtierHelperServer.cpp)
TARGET_LINK_LIBRARIES(GCourtierHelperServer courtier-test-support ${COURTIER_LIBNAME} ${Boost_LIBRARIES})
gem_courtier_test(GCourtierForeignResultTests M GCourtierForeignResultTests.cpp GTcpRelay.hpp)
TARGET_COMPILE_DEFINITIONS(GCourtierForeignResultTests
	PRIVATE GCOURTIER_HELPER_SERVER="$<TARGET_FILE:GCourtierHelperServer>")
ADD_DEPENDENCIES(GCourtierForeignResultTests GCourtierHelperServer)
# The MPI poll on an in-memory stand-in for MPI (GMPIFakeCalls.hpp): no mpirun, and so also in the
# build with ThreadSanitizer, which has no MPI
gem_courtier_test(GCourtierMpiPollCoreTests M  GCourtierMpiPollCoreTests.cpp GMPIFakeCalls.hpp
	GInProcessTestSupport.hpp)
# The MPI transport's ends, listener and connector on the same stand-in
gem_courtier_test(GCourtierMpiPeerTests     M  GCourtierMpiPeerTests.cpp GMPIFakeCalls.hpp
	GInProcessTestSupport.hpp GPeerTestRole.hpp)
gem_courtier_test(GCourtierWebsocketLivenessTests L  SPEC "~[slowcodec]" GCourtierWebsocketLivenessTests.cpp
	GTcpRelay.hpp)
# A connection survives a message that takes one end three ping intervals to encode or decode: six
# cases of 4 to 7 s, in an entry of their own so that neither entry grows beyond L
gem_courtier_test_entry(GCourtierWebsocketCodecLivenessTests GCourtierWebsocketLivenessTests L "[slowcodec]")

# The MQTT transport, against a broker of the tests' own: tests/mqttTestBroker.sh starts a mosquitto
# on a free port of the loopback interface and ends it by its pid (a CTest fixture; never the host's
# broker). Its directory, with the port, is GEM_MQTT_TEST_BROKER_DIR; the tests that need it require
# the fixture courtier_mqtt_broker and use a topic prefix of their own each. Registered where
# courtier has the transport and configure finds mosquitto (GEM_MOSQUITTO_EXECUTABLE, looked for
# above, at the rule tests).
IF(GEM_MQTT_CONSUMER_ENABLED)
	IF(GEM_MOSQUITTO_EXECUTABLE)
		SET(GEM_MQTT_TEST_BROKER_DIR ${CMAKE_BINARY_DIR}/mqtt-test-broker
			CACHE INTERNAL "Where the tests' MQTT broker writes its port")
		FOREACH(_action start stop)
			STRING(SUBSTRING ${_action} 0 1 _first)
			STRING(TOUPPER ${_first} _first)
			STRING(SUBSTRING ${_action} 1 -1 _rest)
			SET(_entry GCourtierMqttBroker${_first}${_rest})
			ADD_TEST(NAME ${_entry} COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/../mqttTestBroker.sh ${_action}
				${GEM_MOSQUITTO_EXECUTABLE} ${GEM_MQTT_TEST_BROKER_DIR})
			SET_TESTS_PROPERTIES(${_entry} PROPERTIES LABELS "courtier" TIMEOUT 60)
			GEM_TEST_SIZE(${_entry} S)
		ENDFOREACH()
		SET_TESTS_PROPERTIES(GCourtierMqttBrokerStart PROPERTIES FIXTURES_SETUP courtier_mqtt_broker)
		SET_TESTS_PROPERTIES(GCourtierMqttBrokerStop PROPERTIES FIXTURES_CLEANUP courtier_mqtt_broker)

		# What the tests that include GMqttTestSupport.hpp are told: the fixture's broker directory,
		# and for a broker of a case's own (GOwnBroker) the script, mosquitto and a directory below
		# which every instance makes one of its own (a case may run in several processes)
		SET(_mqtt_test_definitions
			GCOURTIER_MQTT_BROKER_DIR="${GEM_MQTT_TEST_BROKER_DIR}"
			GCOURTIER_MQTT_OWN_BROKER_DIR="${GEM_MQTT_TEST_BROKER_DIR}-own"
			GCOURTIER_MQTT_BROKER_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/../mqttTestBroker.sh"
			GCOURTIER_MOSQUITTO="${GEM_MOSQUITTO_EXECUTABLE}")
		# L: about 11 s, of which 6 s wait out the limit of a broker that does not answer
		gem_courtier_test(GCourtierMqttTransportTests L GCourtierMqttTransportTests.cpp GMqttTestSupport.hpp
			GTcpRelay.hpp)
		TARGET_COMPILE_DEFINITIONS(GCourtierMqttTransportTests PRIVATE ${_mqtt_test_definitions})
		SET_PROPERTY(TEST GCourtierMqttTransportTests APPEND PROPERTY FIXTURES_REQUIRED courtier_mqtt_broker)
		# The MQTT consumer and its client when a process comes late or goes (a client before its
		# server, a client that dies, a server that dies, the broker that restarts): about 20 s of
		# waiting for limits
		gem_courtier_test(GCourtierMqttConsumerTests L GCourtierMqttConsumerTests.cpp GMqttTestSupport.hpp
			GTcpRelay.hpp)
		TARGET_COMPILE_DEFINITIONS(GCourtierMqttConsumerTests PRIVATE ${_mqtt_test_definitions})
		SET_PROPERTY(TEST GCourtierMqttConsumerTests APPEND PROPERTY FIXTURES_REQUIRED courtier_mqtt_broker)
		# The rules of GPeerI.hpp on the MQTT transport too
		TARGET_COMPILE_DEFINITIONS(GCourtierPeerRulesTests PRIVATE ${_mqtt_test_definitions})
		SET_PROPERTY(TEST GCourtierPeerRulesTests APPEND PROPERTY FIXTURES_REQUIRED courtier_mqtt_broker)
		# The cases with a broker of their own, run as in a container that runc started: under
		# AppArmor's label runc, from which a profile of mosquitto takes no signal
		# (tests/mqttTestBroker.sh). Registered where aa-exec can give a process that label.
		FIND_PROGRAM(GEM_AA_EXEC aa-exec DOC "aa-exec, for the MQTT tests under the label runc")
		SET(_aa_runc_rc 1)
		IF(GEM_AA_EXEC)
			EXECUTE_PROCESS(COMMAND ${GEM_AA_EXEC} -p runc -- true RESULT_VARIABLE _aa_runc_rc
				OUTPUT_QUIET ERROR_QUIET)
		ENDIF()
		IF(_aa_runc_rc EQUAL 0)
			SET(_case_GCourtierMqttTransportTests
				"MQTT transport: a close loses nothing while the broker lags behind")
			SET(_case_GCourtierMqttConsumerTests "MQTT consumer: a run goes on when its broker restarts")
			FOREACH(_exe GCourtierMqttTransportTests GCourtierMqttConsumerTests)
				ADD_TEST(NAME ${_exe}UnderRunc
					COMMAND ${GEM_AA_EXEC} -p runc -- $<TARGET_FILE:${_exe}> "${_case_${_exe}}")
				SET_TESTS_PROPERTIES(${_exe}UnderRunc PROPERTIES LABELS "courtier"
					TIMEOUT ${GEM_COURTIER_TEST_TIMEOUT} FIXTURES_REQUIRED courtier_mqtt_broker)
				GEM_TEST_SIZE(${_exe}UnderRunc M)
			ENDFOREACH()
		ELSE()
			MESSAGE(STATUS "The MQTT tests under AppArmor's label runc are not registered: "
				"no aa-exec, or no profile runc")
		ENDIF()
	ELSE()
		MESSAGE(STATUS "The tests of the MQTT transport are not registered: no mosquitto found")
	ENDIF()
ENDIF()

# The batch consumer's own logic, exercised against stand-in backends: it needs no device and no
# program, and is built in every build.
gem_courtier_test(GCourtierBatchConsumerTests S SPEC "~[configfiles]" GCourtierBatchConsumerTests.cpp GSimNetTestSupport.hpp)
# The configuration files the batch consumer's provider writes (./config): in a directory of its own
gem_courtier_test_entry(GCourtierBatchConfigFileTests GCourtierBatchConsumerTests S "[configfiles]")
FILE(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/batch-config-files)
SET_TESTS_PROPERTIES(GCourtierBatchConfigFileTests PROPERTIES
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/batch-config-files)
# The program backend, with a tiny evaluator program the build makes: no interpreter is needed
ADD_EXECUTABLE(GBatchTestEvaluator programs/GBatchTestEvaluator.cpp)
TARGET_LINK_LIBRARIES(GBatchTestEvaluator ${COMMON_LIBNAME} ${Boost_LIBRARIES})
gem_courtier_test(GCourtierProgramBackendTests S GCourtierProgramBackendTests.cpp)
ADD_DEPENDENCIES(GCourtierProgramBackendTests GBatchTestEvaluator)
TARGET_COMPILE_DEFINITIONS(GCourtierProgramBackendTests PRIVATE
	GEM_BATCH_TEST_EVALUATOR="$<TARGET_FILE:GBatchTestEvaluator>")
# The CUDA backend, built only with it. The cases tagged [device] run kernels on a device:
# registered only where this host has one.
IF(GEM_CUDA_BACKEND_ENABLED)
	gem_courtier_test(GCourtierCudaBackendTests S GCourtierCudaBackendTests.cpp SPEC "~[device]")
	IF(GEM_CUDA_DEVICE_FOUND)
		gem_courtier_test_entry(GCourtierCudaDeviceTests GCourtierCudaBackendTests S "[device]")
	ENDIF()
ENDIF()

# A consumer that cannot route a batch ends the process with the fatal report (the message and the
# exit code 1, no core dump), so it is exercised as a subprocess: the "ok" control must succeed (exit
# 0); the fatal scenario must end with 1 and say why it ended (../CheckJobEnds.cmake), so that an
# unrelated failure -- an unknown scenario, a malformed command line, another exception -- is red,
# and so is a regression that prints the message but returns ("returned without terminating").
ADD_EXECUTABLE(GCourtierFatalExerciser GCourtierFatalExerciser.cpp)
TARGET_LINK_LIBRARIES(GCourtierFatalExerciser ${LIBRARIES_TO_LINK})
INSTALL(TARGETS GCourtierFatalExerciser
		DESTINATION ${INSTALL_PREFIX_DATA}/tests/courtier/UnitTests)

ADD_TEST(NAME GCourtierFatal_ok COMMAND GCourtierFatalExerciser --scenario=ok)
SET_TESTS_PROPERTIES(GCourtierFatal_ok PROPERTIES LABELS "courtier")
GEM_TEST_SIZE(GCourtierFatal_ok S)

SET(_fatal_message_fatal-oversized-batch
	"FATAL: GNetworkedConsumerT::dispatch_(): a batch of 16777217 items exceeds the maximum")
FOREACH(scenario fatal-oversized-batch)
	ADD_TEST(NAME GCourtierFatal_${scenario}
			COMMAND ${CMAKE_COMMAND}
				"-DCOMMAND=$<TARGET_FILE:GCourtierFatalExerciser>;--scenario=${scenario}"
				-DEXPECT_EXIT=1
				"-DEXPECT=${_fatal_message_${scenario}}"
				"-DREFUSE=returned without terminating"
				-DLIMIT=60
				-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
	SET_TESTS_PROPERTIES(GCourtierFatal_${scenario} PROPERTIES LABELS "courtier")
	GEM_TEST_SIZE(GCourtierFatal_${scenario} S)
ENDFOREACH()

# The end grace of a networked client: once the run is over, a client waits a second for its
# running evaluation, then asks its external programs to stop -- the program ends and run() returns
# -- and ends its process if a function in it still runs, after the grace and the time an external
# program is given to end: with exit code 0 after the announced end of the run, 1 after its server
# was lost.
ADD_EXECUTABLE(GCourtierClientEndGraceExerciser GCourtierClientEndGraceExerciser.cpp)
TARGET_LINK_LIBRARIES(GCourtierClientEndGraceExerciser ${LIBRARIES_TO_LINK})
INSTALL(TARGETS GCourtierClientEndGraceExerciser
		DESTINATION ${INSTALL_PREFIX_DATA}/tests/courtier/UnitTests)
ADD_TEST(NAME GCourtierClientEndGrace_program
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GCourtierClientEndGraceExerciser>;--scenario=program"
			-DEXPECT_EXIT=zero
			"-DEXPECT=their external programs are asked to stop;was ended by a stop request;the client returned"
			-DLIMIT=50
			-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GCourtierClientEndGrace_program PROPERTIES LABELS "courtier")
GEM_TEST_SIZE(GCourtierClientEndGrace_program S)
ADD_TEST(NAME GCourtierClientEndGrace_halt-then-lost
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GCourtierClientEndGraceExerciser>;--scenario=halt-then-lost"
			-DEXPECT_EXIT=zero
			"-DEXPECT=the run is taken for over;their external programs are asked to stop;was ended by a stop request;the client returned"
			-DLIMIT=50
			-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GCourtierClientEndGrace_halt-then-lost PROPERTIES LABELS "courtier")
GEM_TEST_SIZE(GCourtierClientEndGrace_halt-then-lost M)
# The program backend's evaluation program and a stop request: ended by default, run to its end
# when end_on_stop_request is off
FOREACH(_stop IN ITEMS stop-default stop-off)
	ADD_TEST(NAME GCourtierProgramStop_${_stop}
			COMMAND ${CMAKE_COMMAND}
				"-DCOMMAND=$<TARGET_FILE:GCourtierClientEndGraceExerciser>;--scenario=${_stop}"
				-DEXPECT_EXIT=zero "-DEXPECT=the evaluation took" -DLIMIT=30
				-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
	SET_TESTS_PROPERTIES(GCourtierProgramStop_${_stop} PROPERTIES LABELS "courtier")
	GEM_TEST_SIZE(GCourtierProgramStop_${_stop} S)
ENDFOREACH()
# A stop request on a client is its own halt: an evaluation whose program it ended returns no error,
# the client ends, and another client evaluates the item
ADD_TEST(NAME GCourtierClientStop
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GCourtierClientEndGraceExerciser>;--scenario=client-stop"
			-DEXPECT_EXIT=zero
			"-DEXPECT=the stopped client returned;the stopped client ended;no error reached the server"
			-DLIMIT=60
			-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GCourtierClientStop PROPERTIES LABELS "courtier")
GEM_TEST_SIZE(GCourtierClientStop M)
ADD_TEST(NAME GCourtierClientEndGrace_function
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GCourtierClientEndGraceExerciser>;--scenario=function"
			-DEXPECT_EXIT=zero
			"-DEXPECT=their external programs are asked to stop;whose results are not needed any more still run"
			"-DREFUSE=the client returned"
			-DLIMIT=60
			-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GCourtierClientEndGrace_function PROPERTIES LABELS "courtier")
GEM_TEST_SIZE(GCourtierClientEndGrace_function M)
# A client that leaves its process after the end of the run first writes its last lines and removes
# the run directories of its evaluations
ADD_TEST(NAME GCourtierClientEndGrace_function-child
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GCourtierClientEndGraceExerciser>;--scenario=function-child"
			-DEXPECT_EXIT=zero
			"-DEXPECT=the evaluation's run directory;the child left no run directory"
			-DLIMIT=60
			-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GCourtierClientEndGrace_function-child PROPERTIES LABELS "courtier")
GEM_TEST_SIZE(GCourtierClientEndGrace_function-child M)
# A client that leaves its process after the end of the run ends the external programs of its
# evaluations first, also one that a stop request does not end: none outlives it
ADD_TEST(NAME GCourtierClientEndGrace_program-off-child
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GCourtierClientEndGraceExerciser>;--scenario=program-off-child"
			-DEXPECT_EXIT=zero
			"-DEXPECT=whose results are not needed any more still run;the external program ended with the client"
			-DLIMIT=90
			-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GCourtierClientEndGrace_program-off-child PROPERTIES LABELS "courtier")
GEM_TEST_SIZE(GCourtierClientEndGrace_program-off-child M)
# So does one that ignores SIGTERM: it is killed when its grace is over
ADD_TEST(NAME GCourtierClientEndGrace_program-stubborn-child
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GCourtierClientEndGraceExerciser>;--scenario=program-stubborn-child"
			-DEXPECT_EXIT=zero
			"-DEXPECT=whose results are not needed any more still run;the external program ended with the client"
			-DLIMIT=90
			-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GCourtierClientEndGrace_program-stubborn-child PROPERTIES LABELS "courtier")
GEM_TEST_SIZE(GCourtierClientEndGrace_program-stubborn-child M)
# A program that has ended is not waited for when the process leaves, and no further one starts
ADD_TEST(NAME GCourtierProgramFinished
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GCourtierClientEndGraceExerciser>;--scenario=program-finished"
			-DEXPECT_EXIT=zero "-DEXPECT=nothing was waited for;no further program started" -DLIMIT=30
			-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GCourtierProgramFinished PROPERTIES LABELS "courtier")
GEM_TEST_SIZE(GCourtierProgramFinished S)
ADD_TEST(NAME GCourtierClientEndGrace_function-lost
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=$<TARGET_FILE:GCourtierClientEndGraceExerciser>;--scenario=function-lost"
			-DEXPECT_EXIT=1
			"-DEXPECT=the run is taken for over;the server was lost and;the client has ended. Processed"
			"-DREFUSE=the client returned"
			-DLIMIT=60
			-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
SET_TESTS_PROPERTIES(GCourtierClientEndGrace_function-lost PROPERTIES LABELS "courtier")
GEM_TEST_SIZE(GCourtierClientEndGrace_function-lost M)

# The MPI consumer fixes its rank layout at launch, so it is exercised as a multi-process program
# under mpirun (1 master + 2 workers, unless an entry says otherwise) rather than as an in-process
# Catch2 test. Every entry runs the items without a time limit (the default): an item that is lost
# makes the entry hang until ctest ends it.
IF(GEM_MPI_CONSUMER_ENABLED)
	ADD_EXECUTABLE(GCourtierMpiExerciser GCourtierMpiExerciser.cpp)
	# The exercisers build the MPI consumer and its client directly, so they -- and only they -- link
	# courtier's MPI library and MPI.
	TARGET_LINK_LIBRARIES(GCourtierMpiExerciser ${LIBRARIES_TO_LINK} ${COURTIER_MPI_LIBNAME} MPI::MPI_CXX)
	INSTALL(TARGETS GCourtierMpiExerciser
			DESTINATION ${INSTALL_PREFIX_DATA}/tests/courtier/UnitTests)

	# Helper: one entry of the exerciser
	#
	#     gem_courtier_mpi_scenario(<entry-name> <ranks> <scenario> [TIMEOUT <seconds>]
	#                                  [<further arguments>...])
	#
	# The entry runs under GEM_ADD_MPI_TEST, bounded at 120 s unless a TIMEOUT is given.
	#
	# PROCESSORS tells the `ctest -j` scheduler what the entry really costs: one CTest slot but
	# <ranks> live processes. Without it the scheduler counts it as one and oversubscribes the
	# machine.
	FUNCTION(gem_courtier_mpi_scenario entry ranks scenario)
		CMAKE_PARSE_ARGUMENTS(PARSE_ARGV 3 arg "" "TIMEOUT" "")
		IF(NOT arg_TIMEOUT)
			SET(arg_TIMEOUT 120)
		ENDIF()
		GEM_ADD_MPI_TEST(NAME ${entry} TIMEOUT ${arg_TIMEOUT}
				COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} ${ranks}
						${MPIEXEC_PREFLAGS} $<TARGET_FILE:GCourtierMpiExerciser> --scenario=${scenario}
						${arg_UNPARSED_ARGUMENTS} ${MPIEXEC_POSTFLAGS})
		SET_TESTS_PROPERTIES(${entry} PROPERTIES LABELS "courtier" PROCESSORS ${ranks})
		GEM_TEST_SIZE(${entry} M)
	ENDFUNCTION()

	# Every item makes the full master->client->master round trip.
	gem_courtier_mpi_scenario(GCourtierMpiTest 3 clean)
	# An evaluation that throws must not end the worker rank: the item comes back flagged and the
	# submission policy deals with it.
	gem_courtier_mpi_scenario(GCourtierMpiThrowingItemTest 3 throwing)
	# A master consumer that is destroyed without ever starting its server tells its clients, which
	# wait for its greeting without a limit: everyone ends at once.
	gem_courtier_mpi_scenario(GCourtierMpiNeverStartedTest 3 never-started TIMEOUT 30)
	# A program that initialized MPI itself, below MPI_THREAD_MULTIPLE, is refused. An MPI library
	# that grants the full level whatever is asked for cannot be checked; the entry is then skipped.
	gem_courtier_mpi_scenario(GCourtierMpiThreadLevelTest 1 low-thread-level)
	SET_TESTS_PROPERTIES(GCourtierMpiThreadLevelTest PROPERTIES SKIP_RETURN_CODE 77)
	# A message a worker cannot decode must not end the worker rank: it says so, and the master puts
	# back what it held.
	gem_courtier_mpi_scenario(GCourtierMpiUndecodableTest 3 undecodable)
	# A client must be refused the consumer, and the submitter the client.
	gem_courtier_mpi_scenario(GCourtierMpiRefusalTest 2 refusal)
	# A client with an item limit processes exactly that many items, sends its last result and
	# leaves; the master goes on with the other client and puts nothing back.
	gem_courtier_mpi_scenario(GCourtierMpiClientLimitsTest 3 client-limits)
	# A client with a time limit ends by itself while the master goes on with the other client;
	# what it held is handed out again.
	gem_courtier_mpi_scenario(GCourtierMpiClientTimeLimitTest 3 client-time-limit)
	# A client given an item processor processes every item through it: no item comes back with
	# the result of its own process().
	gem_courtier_mpi_scenario(GCourtierMpiItemProcessorTest 3 item-processor)
	# Many batches of changing size from three submitters, with idle phases: nothing is put back,
	# dropped or late, every client waits at the master at the end, and the stop is quick.
	gem_courtier_mpi_scenario(GCourtierMpiSoakTest 5 soak)
	# The end of a run: the master stops while every client waits at it, while every client
	# evaluates, before the last client has started, and after a client has left. Each time every
	# client still there is told and ends, within a bound.
	gem_courtier_mpi_scenario(GCourtierMpiStopParkedTest 3 stop-parked)
	gem_courtier_mpi_scenario(GCourtierMpiStopEvaluatingTest 3 stop-evaluating)
	gem_courtier_mpi_scenario(GCourtierMpiStopLateRankTest 3 stop-late-rank --late_ms=3000)
	gem_courtier_mpi_scenario(GCourtierMpiStopClientLeftTest 3 stop-client-left --leave_after=20)
	# A client whose evaluation never ends leaves its process after its end grace. It finalizes MPI
	# first: the job ends with the exit code 0, instead of being ended by the launcher as failed.
	GEM_ADD_MPI_TEST(NAME GCourtierMpiStopHangingTest TIMEOUT 60
			COMMAND ${CMAKE_COMMAND}
				"-DCOMMAND=${MPIEXEC_EXECUTABLE};${MPIEXEC_NUMPROC_FLAG};2;${MPIEXEC_PREFLAGS};$<TARGET_FILE:GCourtierMpiExerciser>;--scenario=stop-hanging;${MPIEXEC_POSTFLAGS}"
				-DEXPECT_EXIT=zero
				"-DEXPECT=OK: stop-hanging;whose results are not needed any more still run"
				-DLIMIT=40
				-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake)
	SET_TESTS_PROPERTIES(GCourtierMpiStopHangingTest PROPERTIES LABELS "courtier" PROCESSORS 2)
	GEM_TEST_SIZE(GCourtierMpiStopHangingTest M)

	# The binding of the MPI transport's calls to MPI (GMPICalls, courtier's MPI library) on two ranks:
	# messages of three tags and lengths arrive in order, every send completes, a send is given up.
	ADD_EXECUTABLE(GCourtierMpiCallsExerciser GCourtierMpiCallsExerciser.cpp)
	TARGET_LINK_LIBRARIES(GCourtierMpiCallsExerciser ${LIBRARIES_TO_LINK} ${COURTIER_MPI_LIBNAME} MPI::MPI_CXX)
	INSTALL(TARGETS GCourtierMpiCallsExerciser
			DESTINATION ${INSTALL_PREFIX_DATA}/tests/courtier/UnitTests)
	GEM_ADD_MPI_TEST(NAME GCourtierMpiCallsTest TIMEOUT 60
			COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2
					${MPIEXEC_PREFLAGS} $<TARGET_FILE:GCourtierMpiCallsExerciser> ${MPIEXEC_POSTFLAGS})
	SET_TESTS_PROPERTIES(GCourtierMpiCallsTest PROPERTIES LABELS "courtier" PROCESSORS 2)
	GEM_TEST_SIZE(GCourtierMpiCallsTest M)
	# Sends that are given up and never received do not keep MPI from finalizing: both ranks end.
	GEM_ADD_MPI_TEST(NAME GCourtierMpiGivenUpSendsTest TIMEOUT 20
			COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2
					${MPIEXEC_PREFLAGS} $<TARGET_FILE:GCourtierMpiCallsExerciser> ${MPIEXEC_POSTFLAGS}
					--never-received)
	SET_TESTS_PROPERTIES(GCourtierMpiGivenUpSendsTest PROPERTIES LABELS "courtier" PROCESSORS 2)
	GEM_TEST_SIZE(GCourtierMpiGivenUpSendsTest M)

	# A process that ends on an error nobody handles ends the whole MPI job, at once and with the
	# exit code 1, while the other ranks wait for it (the fatal report, common/GFatalReport.hpp;
	# ../CheckJobEnds.cmake: exit code, message, a bound of 30 s): an error in a configuration, the
	# same while main() holds the MPI environment (an unwinding would finalize MPI and wait for the
	# other ranks), and an exception out of a thread other than main's. A std::terminate() with no
	# exception in flight, an internal fault, ends the job with the line and an abort instead.
	ADD_EXECUTABLE(GCourtierMpiFatalEndExerciser GCourtierMpiFatalEndExerciser.cpp)
	TARGET_LINK_LIBRARIES(GCourtierMpiFatalEndExerciser ${LIBRARIES_TO_LINK} ${COURTIER_MPI_LIBNAME}
		${Boost_LIBRARIES} MPI::MPI_CXX)
	INSTALL(TARGETS GCourtierMpiFatalEndExerciser
			DESTINATION ${INSTALL_PREFIX_DATA}/tests/courtier/UnitTests)
	SET(_dir ${CMAKE_CURRENT_BINARY_DIR}/fatal-end)
	FILE(MAKE_DIRECTORY ${_dir})
	FOREACH(_scenario config holder thread fault)
		SET(_exit 1)
		SET(_end "The program ends with the exit code 1")
		IF(_scenario STREQUAL "thread")
			SET(_expect "Error: ;a thread of rank 1 failed (a standard exception)")
		ELSEIF(_scenario STREQUAL "fault") # no exception in flight: an internal fault aborts
			SET(_expect "Error: ;std::terminate() was called without an exception")
			SET(_exit nonzero)
			SET(_end "The program aborts")
		ELSE()
			SET(_expect "Error: ;has the wrong form: false")
		ENDIF()
		SET(_name GCourtierMpiFatalEndTest)
		IF(NOT _scenario STREQUAL "config")
			STRING(APPEND _name "_${_scenario}")
		ENDIF()
		GEM_ADD_MPI_TEST(NAME ${_name} TIMEOUT 60
				COMMAND ${CMAKE_COMMAND}
					"-DCOMMAND=${MPIEXEC_EXECUTABLE};${MPIEXEC_NUMPROC_FLAG};3;${MPIEXEC_PREFLAGS};$<TARGET_FILE:GCourtierMpiFatalEndExerciser>;${MPIEXEC_POSTFLAGS};${_scenario}"
					-DEXPECT_EXIT=${_exit}
					"-DEXPECT=${_expect};${_end}"
					"-DREFUSE=terminate called;FAIL"
					-DLIMIT=30
					-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake
				WORKING_DIRECTORY ${_dir})
		SET_TESTS_PROPERTIES(${_name} PROPERTIES LABELS "courtier" PROCESSORS 3)
		GEM_TEST_SIZE(${_name} M)
	ENDFOREACH()

	# Signs of life over real MPI (a keep-alive of 1 s; ../CheckJobEnds.cmake: a non-zero end, what
	# the job must say, a bound of 30 s): a client rank that stops itself (SIGSTOP) in the middle of
	# a run is found silent, the submitter finishes the run with the other client, and the job is
	# ended where MPI would be finalized (MPI_Finalize would wait for the stopped rank); a submitter
	# that stops itself is found silent by its client, which ends the job the same way. That job has
	# one client, so that one rank calls MPI_Abort: Open MPI's launcher (PRRTE 4.1.1rc2, PMIx
	# 6.1.1rc2) can deadlock in its teardown when two ranks abort at once.
	SET(_dir ${CMAKE_CURRENT_BINARY_DIR}/silent-end)
	FILE(MAKE_DIRECTORY ${_dir})
	FOREACH(_scenario client-stops submitter-stops)
		IF(_scenario STREQUAL "client-stops")
			SET(_expect "OK: 120/120 items processed")
			SET(_ranks 3)
		ELSE()
			SET(_expect "found its submitter silent")
			SET(_ranks 2)
		ENDIF()
		GEM_ADD_MPI_TEST(NAME GCourtierMpiSilent_${_scenario} TIMEOUT 60
				COMMAND ${CMAKE_COMMAND}
					"-DCOMMAND=${MPIEXEC_EXECUTABLE};${MPIEXEC_NUMPROC_FLAG};${_ranks};${MPIEXEC_PREFLAGS};$<TARGET_FILE:GCourtierMpiExerciser>;--scenario=${_scenario};${MPIEXEC_POSTFLAGS}"
					-DEXPECT_EXIT=nonzero
					"-DEXPECT=${_expect};MPI_Finalize would wait for them: the job is ended"
					-DLIMIT=30
					-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake
				WORKING_DIRECTORY ${_dir})
		SET_TESTS_PROPERTIES(GCourtierMpiSilent_${_scenario} PROPERTIES LABELS "courtier" PROCESSORS ${_ranks})
		GEM_TEST_SIZE(GCourtierMpiSilent_${_scenario} M)
	ENDFOREACH()

	# The MPI transport's ends over real MPI: a client rank is told when the submitter's end for it
	# ends without a close of its role (the end of the listener's work, a session that cannot be
	# made). A client that is not told waits for ever: the time limit ends the entry then.
	ADD_EXECUTABLE(GCourtierMpiPeerExerciser GCourtierMpiPeerExerciser.cpp GPeerTestRole.hpp
		GInProcessTestSupport.hpp)
	TARGET_LINK_LIBRARIES(GCourtierMpiPeerExerciser ${LIBRARIES_TO_LINK} ${COURTIER_MPI_LIBNAME} MPI::MPI_CXX)
	INSTALL(TARGETS GCourtierMpiPeerExerciser
			DESTINATION ${INSTALL_PREFIX_DATA}/tests/courtier/UnitTests)
	FOREACH(scenario end-of-work session-fails)
		GEM_ADD_MPI_TEST(NAME GCourtierMpiPeer_${scenario} TIMEOUT 60
				COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 3
						${MPIEXEC_PREFLAGS} $<TARGET_FILE:GCourtierMpiPeerExerciser> --scenario=${scenario}
						${MPIEXEC_POSTFLAGS})
		SET_TESTS_PROPERTIES(GCourtierMpiPeer_${scenario} PROPERTIES LABELS "courtier" PROCESSORS 3)
		GEM_TEST_SIZE(GCourtierMpiPeer_${scenario} M)
	ENDFOREACH()

	# Large-payload variant: each work item far exceeds 20 KB, so this covers the
	# dynamically-sized (MPI_Iprobe + MPI_Get_count) receive path.
	ADD_EXECUTABLE(GCourtierMpiLargePayloadExerciser GCourtierMpiLargePayloadExerciser.cpp)
	TARGET_LINK_LIBRARIES(GCourtierMpiLargePayloadExerciser ${LIBRARIES_TO_LINK} ${COURTIER_MPI_LIBNAME}
			MPI::MPI_CXX)
	INSTALL(TARGETS GCourtierMpiLargePayloadExerciser
			DESTINATION ${INSTALL_PREFIX_DATA}/tests/courtier/UnitTests)
	GEM_ADD_MPI_TEST(NAME GCourtierMpiLargePayloadTest TIMEOUT 120
			COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 3
					${MPIEXEC_PREFLAGS} $<TARGET_FILE:GCourtierMpiLargePayloadExerciser> ${MPIEXEC_POSTFLAGS})
	SET_TESTS_PROPERTIES(GCourtierMpiLargePayloadTest PROPERTIES LABELS "courtier" PROCESSORS 3)
	GEM_TEST_SIZE(GCourtierMpiLargePayloadTest M)

	# The MPI cascade (courtier/mpi/GMPICascade.hpp) under mpirun, with real MPI. The program links
	# courtier's MPI library and MPI only -- nothing of Geneva (GCourtierMpiCascadeTestNoGeneva, in
	# ../CMakeLists.txt) -- and exports its symbols, so that its watch of MPI calls
	# (GMPICallWatch.cpp) also sees the calls made inside courtier's MPI library.
	ADD_EXECUTABLE(GCourtierMpiCascadeTest GCourtierMpiCascadeTest.cpp GMPICallWatch.cpp GMPICallWatch.hpp)
	TARGET_LINK_LIBRARIES(GCourtierMpiCascadeTest courtier-test-support ${COURTIER_MPI_LIBNAME} ${Boost_LIBRARIES}
		MPI::MPI_CXX)
	SET_TARGET_PROPERTIES(GCourtierMpiCascadeTest PROPERTIES ENABLE_EXPORTS TRUE)
	INSTALL(TARGETS GCourtierMpiCascadeTest
			DESTINATION ${INSTALL_PREFIX_DATA}/tests/courtier/UnitTests)

	# Helper: an entry that runs one scenario of GCourtierMpiCascadeTest and judges how the job ends
	# (../CheckJobEnds.cmake: exit code, texts, a bound of 60 s)
	#
	#     gem_courtier_mpi_cascade_test(<entry> <ranks> <size> <zero|nonzero|code> <scenario>
	#                                      [NO_LAUNCHER] [ARGS <arguments>] [EXPECT <texts>]
	#                                      [REFUSE <texts>])
	#
	# Each entry runs in a directory of its own below the build directory. Every entry refuses
	# "FAIL:" (the driver's rule) and the texts of REFUSE, and expects those of EXPECT; one that must
	# end with 0 under mpirun also expects the watch's verdict "OK: rank <r>:" of every rank. NO_LAUNCHER
	# starts the program directly, as one process. A job that is ended has one rank that calls
	# MPI_Abort: Open MPI's launcher (PRRTE 4.1.1rc2, PMIx 6.1.1rc2) can deadlock in its teardown when
	# two ranks abort at once. Where every member would end the job, the group has one member.
	FUNCTION(gem_courtier_mpi_cascade_test entry ranks size expect_exit scenario)
		CMAKE_PARSE_ARGUMENTS(PARSE_ARGV 5 arg "NO_LAUNCHER" "" "ARGS;EXPECT;REFUSE")
		SET(_dir ${CMAKE_CURRENT_BINARY_DIR}/cascade/${entry})
		FILE(MAKE_DIRECTORY ${_dir})
		SET(_program $<TARGET_FILE:GCourtierMpiCascadeTest> --scenario=${scenario} ${arg_ARGS})
		SET(_expect ${arg_EXPECT})
		IF(arg_NO_LAUNCHER)
			SET(_command ${_program})
		ELSE()
			SET(_command ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} ${ranks} ${MPIEXEC_PREFLAGS}
				${_program} ${MPIEXEC_POSTFLAGS})
			IF(expect_exit STREQUAL "zero")
				MATH(EXPR _last "${ranks} - 1")
				FOREACH(_rank RANGE ${_last})
					LIST(APPEND _expect "OK: rank ${_rank}:")
				ENDFOREACH()
			ENDIF()
		ENDIF()
		# Also the entry without the launcher (it makes no MPI call): one way to register them all
		GEM_ADD_MPI_TEST(NAME ${entry} TIMEOUT 90
				COMMAND ${CMAKE_COMMAND}
					"-DCOMMAND=${_command}"
					-DEXPECT_EXIT=${expect_exit}
					"-DEXPECT=${_expect}"
					"-DREFUSE=${arg_REFUSE}"
					-DLIMIT=60
					-P ${CMAKE_CURRENT_SOURCE_DIR}/../CheckJobEnds.cmake
				WORKING_DIRECTORY ${_dir})
		SET_TESTS_PROPERTIES(${entry} PROPERTIES LABELS "courtier" PROCESSORS ${ranks})
		GEM_TEST_SIZE(${entry} ${size})
	ENDFUNCTION()

	# The roles, groups and rounds of the two layouts; a member's second serve() returns at once
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeLayoutA 7 M zero layout-a)
	# A last group with fewer processes than the group size (1 + 3 + 2)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeLayoutAShortGroup 6 M zero layout-a)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeLayoutB 3 M zero layout-b)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeLayoutBTwoGroups 6 M zero layout-b)
	# A group of one is a group: its lead announces every round
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeOneA 2 M zero one-a)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeOneB 1 M zero one-b)
	# Only rank 0 provides the configuration
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeRankZeroSize 7 M zero rank-zero-size)
	# setUp() and tearDown() of lead and members run once, collectively, around the rounds
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeLifecycle 4 M zero lifecycle)
	# A member that leaves without serve() ends the job
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeMemberNeverServes 4 M nonzero member-never-serves
		EXPECT "without serve()" "The job is ended (MPI_Abort)")
	# A base communicator whose rank 0 is not rank 0 of MPI_COMM_WORLD, on MPI the program initialized
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeBaseComm 5 M zero base-comm)
	# Rounds from two threads run one after the other
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeTwoThreads 3 M zero two-threads)
	# release() waits for a running round; a round() after it throws
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeReleaseDuringRound 3 M zero release-during-round)
	# --update_configs: no MPI call, the file is written
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeRefresh 1 M zero refresh NO_LAUNCHER
		ARGS --update_configs)
	# A wrong role is refused with the layout and the remedy
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeRequireRoleA 4 M zero require-role-a)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeRequireRoleB 3 M zero require-role-b)
	# An idle member does not wait busily
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeIdleMember 3 M zero idle-member)
	# A configuration that is refused, or that rank 0 cannot provide: every rank throws, none hangs
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeGroupSizeZero 3 M zero group-size-zero)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadePausesRefused 3 M zero pauses-refused)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeConfigThrows 3 M zero config-throws)
	# The group size and the poll pauses from the cascade's configuration file reach every rank
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeConfigFile 3 M zero config-file)
	# A lead whose role was not confirmed ends the job at its first round() or lead(), also when the
	# round runs in a client's item processor, after it has released its members
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeRoleNotConfirmed 3 M nonzero role-not-confirmed
		EXPECT "member 1 left its rounds" "member 2 left its rounds" "round(): the role of a lead was not confirmed with requireRole()" "The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeRoleNotConfirmedLead 3 M nonzero role-not-confirmed-lead
		EXPECT "member 1 left its rounds" "member 2 left its rounds" "lead(): the role of a lead was not confirmed with requireRole()" "The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeWebsocketNotConfirmed 3 M nonzero websocket-not-confirmed
		EXPECT "member 1 left its rounds" "member 2 left its rounds" "round(): the role of a lead was not confirmed with requireRole()" "The job is ended (MPI_Abort)")
	# A lead that never confirms its role and never uses the cascade ends the job in the destructor
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeNeverUsed 3 M nonzero never-used
		EXPECT "requireRole()" "The job is ended (MPI_Abort)")
	# An exception out of a member's half, the lead's half or a lifecycle function ends the job (one
	# member where the member throws: one rank aborts, see the helper)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeServeRoundThrows 2 M nonzero serve-round-throws
		EXPECT "an exception left serveRound(): injected exception in serveRound()" "The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeLeadHalfThrows 3 M nonzero lead-half-throws
		EXPECT "an exception left the lead's half of a round: injected exception in the lead's half"
		"The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeSetUpThrows 2 M nonzero set-up-throws
		EXPECT "an exception left setUp(): injected exception in setUp()" "The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeTearDownThrows 3 M nonzero tear-down-throws
		EXPECT "an exception left tearDown(): injected exception in tearDown()" "The job is ended (MPI_Abort)")
	# An MPI error of a started collective cannot be survived: it ends the job
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeIbcastStartFails 3 M nonzero ibcast-start-fails
		EXPECT "the broadcast of the configuration failed with the MPI error code" "The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeTestallFails 3 M nonzero testall-fails
		EXPECT "the broadcast of the configuration failed with the MPI error code" "The job is ended (MPI_Abort)")
	# lead() after a round, after release() or a second time is refused
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeLeadAfterRound 3 M zero lead-after-round)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeLeadTwice 3 M zero lead-twice)
	# release() or round() from inside a lead's half ends the job with a message, not a deadlock
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeReleaseInsideRound 3 M nonzero release-inside-round
		EXPECT "release() was called from inside the lead's half of a round" "The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeRoundInsideRound 3 M nonzero round-inside-round
		EXPECT "round() was called from inside the lead's half of a round" "The job is ended (MPI_Abort)")
	# A rank with an MPI environment of its own refuses; the other ends the job instead of waiting
	# (two ranks: one rank aborts, see the helper)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeEnvironmentExists 2 M nonzero environment-exists
		EXPECT "could not take part in the cascade" "The job is ended (MPI_Abort)")
	# A submitter that never confirms its role ends the job in its destructor
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeSubmitterNeverConfirms 4 M nonzero submitter-never-confirms
		EXPECT "the role of the submitter was never confirmed" "The job is ended (MPI_Abort)")
	# A submitter that throws before its MPI consumer exists, while its leads wait for the greeting,
	# ends the job in its destructor; one that throws while its consumer exists does not: the
	# consumer's end tells the leads, and the job ends by itself
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeSubmitterThrows 4 M nonzero submitter-throws
		EXPECT "an exception leaves the submitter before an MPI consumer was built"
		"The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeSubmitterThrowsAfterConsumer 4 M zero
		submitter-throws-after-consumer EXPECT "the submitter's exception reached the program"
		REFUSE "MPI_Abort")
	# A submitter that catches its failure and ends the job with abortJob() and a code: the job
	# ends with that code (a catch that returned instead would leave the leads waiting); a second
	# call, with code 43, made while the first is held before its MPI_Abort, waits for the first:
	# its reason is never logged and the job ends with 42; abortJob() is refused on leads and
	# members; without MPI it ends the process with the code
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeSubmitterAborts 4 M 42 submitter-aborts
		EXPECT "abortJob(): the submitter failed: injected failure of the submitter"
			"The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeSubmitterAbortsTwice 4 M 42
		submitter-aborts-twice
		EXPECT "abortJob(): the submitter failed: injected failure of the submitter"
			"The job is ended (MPI_Abort)"
		REFUSE "a second call of abortJob()")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeAbortWithoutMpi 1 M 42 abort-without-mpi
		NO_LAUNCHER ARGS --update_configs
		EXPECT "GMPICascade::abortJob" "the submitter failed without MPI"
			"the process is ended with the exit code 42")
	# ... and from inside setUp(), tearDown() or a member's serveRound() (one member there: one rank
	# aborts, see the helper)
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeRoundInsideSetUp 3 M nonzero round-inside-set-up
		EXPECT "round() was called from inside setUp()" "The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeReleaseInsideTearDown 3 M nonzero release-inside-tear-down
		EXPECT "release() was called from inside tearDown()" "The job is ended (MPI_Abort)")
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeServeInsideServeRound 2 M nonzero serve-inside-serve-round
		EXPECT "serve() was called from inside serveRound()" "The job is ended (MPI_Abort)")
	# A configuration callable that asks for the MPI role is refused on every rank, not a deadlock
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeCallableAsksRole 3 M zero callable-asks-role)
	# The cascade behind a websocket client with two evaluations at a time
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeWebsocket 3 M zero websocket)
	# The cascade behind courtier's MPI consumer (SUBMITTER_AND_GROUPS end to end): the leads are MPI
	# clients of base rank 0 with the consumer's defaults, two groups of three
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeMpiConsumer 7 M zero mpi-consumer)
	# ... and a lead that never confirms its role ends the whole job at its first round
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeMpiConsumerNotConfirmed 4 M nonzero mpi-consumer-not-confirmed
		EXPECT "member 2 left its rounds" "member 3 left its rounds" "round(): the role of a lead was not confirmed with requireRole()" "The job is ended (MPI_Abort)")
	# The time of an empty round: printed for a caption, not judged
	gem_courtier_mpi_cascade_test(GCourtierMpiCascadeEmptyRound 3 M zero empty-round
		EXPECT "empty round: median")
ENDIF()

GEM_AGGREGATE_TARGET( "tests-courtier-unit" )
