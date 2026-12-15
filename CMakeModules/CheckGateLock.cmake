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
#
# Driver for the test GateRefusesSecondGate.
#
# scripts/gate.sh holds a lock on <build-dir>/gate/lock while it runs, so that a second gate in the
# same build directory is refused instead of building the same files at the same time. This driver
# takes that lock itself (flock, as a first gate would), runs gate.sh on a directory that only looks
# configured, and fails unless gate.sh ends with status 3 and "lock: RED" before it builds anything.
#
# Input (passed via -D):
#   SCRIPT     the path of scripts/gate.sh
#   WORK_DIR   a directory in the build tree this driver may remove and create
#
################################################################################

IF(NOT SCRIPT OR NOT WORK_DIR)
	MESSAGE(FATAL_ERROR "CheckGateLock.cmake needs -DSCRIPT=<gate.sh> and -DWORK_DIR=<directory>")
ENDIF()
FIND_PROGRAM(_flock flock)
IF(NOT _flock)
	MESSAGE(FATAL_ERROR "No flock on this system: the check cannot be made.")
ENDIF()

FILE(REMOVE_RECURSE "${WORK_DIR}")
FILE(MAKE_DIRECTORY "${WORK_DIR}/gate")
FILE(WRITE "${WORK_DIR}/CMakeCache.txt" "CMAKE_HOME_DIRECTORY:INTERNAL=${WORK_DIR}\n")

# flock <file> <command>: the lock is held while gate.sh runs, as by a first gate
EXECUTE_PROCESS(
	COMMAND "${_flock}" "${WORK_DIR}/gate/lock" "${SCRIPT}" "${WORK_DIR}"
	RESULT_VARIABLE _status
	OUTPUT_VARIABLE _output
	ERROR_VARIABLE _output
)
IF(NOT _status EQUAL 3 OR NOT _output MATCHES "lock: RED")
	MESSAGE(FATAL_ERROR "gate.sh was not refused while another gate held the lock (status ${_status}):\n${_output}")
ENDIF()
IF(_output MATCHES "build: ")
	MESSAGE(FATAL_ERROR "gate.sh started to build although the lock was taken:\n${_output}")
ENDIF()

# Without the lock taken, the same call gets past the lock (and stops later: nothing is configured)
EXECUTE_PROCESS(
	COMMAND "${SCRIPT}" "${WORK_DIR}"
	RESULT_VARIABLE _status
	OUTPUT_VARIABLE _output
	ERROR_VARIABLE _output
)
IF(_status EQUAL 3 OR _output MATCHES "lock: RED")
	MESSAGE(FATAL_ERROR "gate.sh was refused although no other gate held the lock:\n${_output}")
ENDIF()
MESSAGE(STATUS "gate.sh refuses a second gate in one build directory and runs when the lock is free")
