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

# Documentation programs (D2 in the manual repository's DOCUMENTATION-INVARIANTS.md):
# small, self-contained programs written to be QUOTED BY THE MANUAL where the real
# library code is too heavyweight to excerpt. Each links only this library's own
# dependency closure and is registered as a test of its measured size, so a documentation program
# that stops compiling, or stops doing what the manual says, turns a gate red rather
# than rotting quietly. The manual's snippet markers point in here (see
# source/snippets.map in the manual repository). These are deliberately NOT in
# examples/: an example teaches a user, a docu-program backs a listing.

SET ( _COURTIER_DOCPROGRAMS
	minimal_consumer  # the consumer contract: implement dispatch_(), submit through processBatch()
)

FOREACH ( _dp ${_COURTIER_DOCPROGRAMS} )
	# Its work item comes from courtier's test support (../tests/support), which links courtier only
	GEM_ADD_PROGRAM(courtier_${_dp} LIBRARY courtier SOURCES ${_dp}.cpp
		LIBRARIES courtier-test-support INSTALL docprograms/courtier)
	GEM_REGISTER_TEST(courtier_${_dp} LIBRARY courtier KIND docprogram SIZE S)
ENDFOREACH ()

# grid_minimum: a program without Geneva on courtier's launcher, with a consumer module of its own
# per consumer (grid_minimum_<consumer>.cpp), built for its item type and lying next to it as
# libcourtier_grid_minimum_<consumer>.so. A module links nothing it can resolve in the program
# (linked with exported symbols); the MPI module links courtier's MPI library, which holds the
# process's MPI environment. Run on every consumer: threads alone; websocket and mqtt as a server
# and two clients, processes of their own (runServerAndClients.sh; mqtt on the tests' broker), the
# server waiting for both (--wait_for_clients); mpi under mpirun with three ranks.
# websocket_late_client starts the second client 3 s after the first: a server that did not wait
# for it would finish with the first and leave it waiting for a server that is gone.
GEM_ADD_PROGRAM(courtier_grid_minimum LIBRARY courtier SOURCES grid_minimum.cpp
	INSTALL docprograms/courtier EXPORTS)
SET ( _GRID_MINIMUM_CONSUMERS threads websocket )
IF ( GEM_MQTT_CONSUMER_ENABLED )
	LIST ( APPEND _GRID_MINIMUM_CONSUMERS mqtt )
ENDIF ()
IF ( GEM_MPI_CONSUMER_ENABLED )
	LIST ( APPEND _GRID_MINIMUM_CONSUMERS mpi )
ENDIF ()
FOREACH ( _consumer ${_GRID_MINIMUM_CONSUMERS} )
	SET ( _module courtier_grid_minimum_${_consumer} )
	ADD_LIBRARY ( ${_module} MODULE grid_minimum_${_consumer}.cpp )
	SET_TARGET_PROPERTIES ( ${_module} PROPERTIES PREFIX "lib" )
	TARGET_INCLUDE_DIRECTORIES ( ${_module} PRIVATE
		$<TARGET_PROPERTY:${COURTIER_LIBNAME},INTERFACE_INCLUDE_DIRECTORIES> )
	ADD_DEPENDENCIES ( courtier_grid_minimum ${_module} )
	INSTALL ( TARGETS ${_module} DESTINATION ${INSTALL_PREFIX_DATA}/docprograms/courtier )
ENDFOREACH ()
IF ( GEM_MPI_CONSUMER_ENABLED )
	TARGET_LINK_LIBRARIES ( courtier_grid_minimum_mpi PRIVATE ${COURTIER_MPI_LIBNAME} )
ENDIF ()
GEM_REGISTER_TEST(courtier_grid_minimum LIBRARY courtier KIND docprogram SIZE S)
# A server and two clients, in a directory of their own: the logs and config/ of one run are not
# another's. TIMEOUT 300 here and below: above the limits of runServerAndClients.sh (120 s for the
# server, 150 s for a client), which shows the logs of a run it ends.
FOREACH ( _test courtier_grid_minimum_websocket courtier_grid_minimum_websocket_late_client )
	FILE ( MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_test} )
	GEM_REGISTER_TEST(${_test} LIBRARY courtier KIND docprogram SIZE S TIMEOUT 300
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_test}
		PROPERTIES PROCESSORS 3
		COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/runServerAndClients.sh
			$<TARGET_FILE:courtier_grid_minimum> websocket 2 -)
ENDFOREACH ()
SET_TESTS_PROPERTIES ( courtier_grid_minimum_websocket_late_client PROPERTIES
	ENVIRONMENT LAST_CLIENT_DELAY=3 )
IF ( GEM_MQTT_CONSUMER_ENABLED AND GEM_MOSQUITTO_EXECUTABLE )
	SET ( _test courtier_grid_minimum_mqtt )
	FILE ( MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_test} )
	GEM_REGISTER_TEST(${_test} LIBRARY courtier KIND docprogram SIZE S TIMEOUT 300
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_test}
		PROPERTIES PROCESSORS 3 FIXTURES_REQUIRED courtier_mqtt_broker
		COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/runServerAndClients.sh
			$<TARGET_FILE:courtier_grid_minimum> mqtt 2 ${GEM_MQTT_TEST_BROKER_DIR})
ENDIF ()
IF ( GEM_MPI_CONSUMER_ENABLED )
	GEM_ADD_MPI_TEST(NAME courtier_grid_minimum_mpi LIBRARY courtier KIND docprogram SIZE S
		TIMEOUT 120 PROPERTIES PROCESSORS 3
		COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 3 ${MPIEXEC_PREFLAGS}
			$<TARGET_FILE:courtier_grid_minimum> --consumer mpi ${MPIEXEC_POSTFLAGS})
	# An MPI job whose clients leave by a limit of their own long before the work is done: no rank can
	# join it, so it must say why and end by itself -- with a failure here, as slices are missing
	GEM_ADD_MPI_TEST(NAME courtier_grid_minimum_mpi_clients_leave LIBRARY courtier KIND docprogram SIZE S
		TIMEOUT 120 PROPERTIES PROCESSORS 3
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=${MPIEXEC_EXECUTABLE};${MPIEXEC_NUMPROC_FLAG};3;${MPIEXEC_PREFLAGS};$<TARGET_FILE:courtier_grid_minimum>;${MPIEXEC_POSTFLAGS};--consumer;mpi;--slices;4000;--points;20000000;--max_client_duration;1"
			-DEXPECT_EXIT=nonzero
			"-DEXPECT=The last client of this job has ended;not every slice could be evaluated"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
	# More clients than the job has client ranks are refused at once, not after --client_wait_limit
	# (600 s)
	GEM_ADD_MPI_TEST(NAME courtier_grid_minimum_mpi_too_few_ranks LIBRARY courtier KIND docprogram SIZE S
		TIMEOUT 120 PROPERTIES PROCESSORS 3
		COMMAND ${CMAKE_COMMAND}
			"-DCOMMAND=${MPIEXEC_EXECUTABLE};${MPIEXEC_NUMPROC_FLAG};3;${MPIEXEC_PREFLAGS};$<TARGET_FILE:courtier_grid_minimum>;${MPIEXEC_POSTFLAGS};--consumer;mpi;--wait_for_clients;5"
			-DEXPECT_EXIT=nonzero
			"-DEXPECT=--wait_for_clients asks for 5 clients;can have 2 at most"
			-DLIMIT=60
			-P ${PROJECT_SOURCE_DIR}/libs/courtier/tests/CheckJobEnds.cmake)
ENDIF ()

# A client that gets SIGUSR1 during the run, the warning of a batch system, halts: it takes no new
# work and ends, and the other client finishes the run, which ends as without the signal. Enough
# work that the signal arrives during the run.
SET ( _test courtier_grid_minimum_websocket_client_signal )
GEM_REGISTER_TEST(${_test} LIBRARY courtier KIND docprogram SIZE M
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_test}
	PROPERTIES ENVIRONMENT CLIENT_SIGNAL=USR1 PROCESSORS 2
	COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/runServerAndClients.sh $<TARGET_FILE:courtier_grid_minimum>
		websocket 2 - --slices 400 --points 2000000)
FILE ( MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_test} )

# A websocket server whose port another program holds is started on another one, and the run ends
# as without it
FIND_PACKAGE ( Python3 COMPONENTS Interpreter QUIET )
IF ( Python3_Interpreter_FOUND )
	SET ( _test courtier_grid_minimum_websocket_port_taken )
	GEM_REGISTER_TEST(${_test} LIBRARY courtier KIND docprogram SIZE S TIMEOUT 300
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_test}
		PROPERTIES PROCESSORS 2
		COMMAND ${Python3_EXECUTABLE} -B
			${CMAKE_CURRENT_SOURCE_DIR}/holdPortAndRun.py ${CMAKE_CURRENT_SOURCE_DIR}/runServerAndClients.sh
			$<TARGET_FILE:courtier_grid_minimum> websocket 1 -)
	FILE ( MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_test} )
ENDIF ()

# A server that gets SIGUSR1 while it waits for clients that never come ends at once, with 0, and
# not at --client_wait_limit (60 s here) with an error; its consumer's end-of-run report is recorded
# into the directory of --record_dir
SET ( _test courtier_grid_minimum_websocket_stop_at_gate )
GEM_REGISTER_TEST(${_test} LIBRARY courtier KIND docprogram SIZE S
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_test}
	PROPERTIES ENVIRONMENT "SERVER_SIGNAL=USR1;SERVER_REPORT=stop_records/courtier.csv"
	COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/runServerAndClients.sh
		$<TARGET_FILE:courtier_grid_minimum> websocket 2 - --record_dir stop_records)
FILE ( MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_test} )

GEM_AGGREGATE_TARGET( "docprograms-courtier" )
