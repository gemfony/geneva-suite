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
# Driver for the test HostListScriptsReportErrors.
#
# scripts/sshList.sh and scripts/rsyncList.sh stop at an error; a caller that decides by their exit
# status must see it. This driver calls each of them wrongly (too few arguments, no host file, a
# host file that does not exist) and fails if one of them reports success. No ssh or rsync is run.
#
# Input (passed via -D):
#   SCRIPT_DIR   the scripts/ directory of the sources
#   WORK_DIR     a directory in the build tree this driver may remove and create
#
################################################################################

IF(NOT SCRIPT_DIR OR NOT WORK_DIR)
	MESSAGE(FATAL_ERROR "CheckHostListStatus.cmake needs -DSCRIPT_DIR=<scripts/> and -DWORK_DIR=<directory>")
ENDIF()
FILE(REMOVE_RECURSE "${WORK_DIR}")
FILE(MAKE_DIRECTORY "${WORK_DIR}")

# _wrong <name> <script> <argument> ...
FUNCTION(_wrong _name _script)
	EXECUTE_PROCESS(COMMAND ${SCRIPT_DIR}/${_script} ${ARGN} WORKING_DIRECTORY ${WORK_DIR}
		RESULT_VARIABLE _status OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
	IF(_status EQUAL 0)
		MESSAGE(FATAL_ERROR "${_script}, ${_name}: reported success (status 0):\n${_out}")
	ENDIF()
	MESSAGE(STATUS "${_script}, ${_name}: status ${_status}")
ENDFUNCTION()

_wrong("too few arguments" sshList.sh only-one)
_wrong("no host file" sshList.sh -p 22 uptime)
_wrong("a missing host file" sshList.sh missing.hcfg uptime)
_wrong("too few arguments" rsyncList.sh only-one)
_wrong("no host file" rsyncList.sh -a ./ host:/tmp)
_wrong("a missing host file" rsyncList.sh -a ./ missing.hcfg:/tmp)
