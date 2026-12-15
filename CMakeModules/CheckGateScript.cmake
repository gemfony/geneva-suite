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
# Driver for the tests GateScriptVerdicts (-DPART=gate) and VerifyScriptVerdicts (-DPART=verify).
#
# scripts/gate.sh decides whether a commit may be made. This driver runs it against tiny build
# directories of a project without a compiler (LANGUAGES NONE: a build step that prints a warning
# or a step that is run again, a test that passes or fails), so that it takes well under a second,
# and checks the exit status and the line of each case: a clean tree is green; a warning, a second
# build with work left, a failing test and a build directory of another source tree are red; the
# tidy step is skipped where the test TidyClean is not registered, and not run after a red build. It
# also runs scripts/verify.sh over them (PART verify): red when a build directory is red or none has
# TidyClean, green with the repeated runs of a (pretended) sanitizer build, and a wrong call when
# that build has none.
# The two parts are two tests, so that each stays well under a second.
#
# Input (passed via -D):
#   SCRIPT          the path of scripts/gate.sh
#   VERIFY_SCRIPT   the path of scripts/verify.sh
#   WORK_DIR        a directory in the build tree this driver may remove and create
#   PART            gate or verify
#   CMAKE_MIN       the minimum CMake version of the build (CMAKE_MINIMUM_REQUIRED_VERSION)
#
################################################################################

IF(NOT SCRIPT OR NOT VERIFY_SCRIPT OR NOT WORK_DIR OR NOT CMAKE_MIN)
	MESSAGE(FATAL_ERROR "CheckGateScript.cmake needs -DSCRIPT=<gate.sh> -DVERIFY_SCRIPT=<verify.sh>, "
		"-DWORK_DIR=<directory> and -DCMAKE_MIN=<version>")
ENDIF()

FILE(REMOVE_RECURSE "${WORK_DIR}")
# The tree under test is the one gate.sh lives in, so it gets a copy of the script
FILE(COPY "${SCRIPT}" "${VERIFY_SCRIPT}" DESTINATION "${WORK_DIR}/src/scripts")
FILE(WRITE "${WORK_DIR}/src/CMakeLists.txt" "CMAKE_MINIMUM_REQUIRED(VERSION ${CMAKE_MIN})\n")
FILE(APPEND "${WORK_DIR}/src/CMakeLists.txt" [=[
PROJECT(GateProbe LANGUAGES NONE)
ENABLE_TESTING()
IF(CASE STREQUAL "warning")
	ADD_CUSTOM_TARGET(probe ALL COMMAND ${CMAKE_COMMAND} -E echo "probe.cpp:1:1: warning: a probe")
ELSEIF(CASE STREQUAL "rebuild")
	ADD_CUSTOM_TARGET(probe ALL COMMAND ${CMAKE_COMMAND} -E echo "Building the probe again")
ENDIF()
IF(CASE STREQUAL "failing")
	ADD_TEST(NAME probe COMMAND ${CMAKE_COMMAND} -E cat the-failing-probe-says-this)
ELSE()
	ADD_TEST(NAME probe COMMAND ${CMAKE_COMMAND} -E true)
ENDIF()
]=])
FILE(COPY "${WORK_DIR}/src/CMakeLists.txt" DESTINATION "${WORK_DIR}/other")

# _run <name> <expected status> <expected line> <script> <argument> ...
FUNCTION(_run _name _status _line _script)
	# The variables of the calling gate or verify run are not handed on: GEM_GATE_TESTS_ONLY=1 (set by
	# verify.sh for its repeated runs) would skip the builds the cases are about.
	EXECUTE_PROCESS(COMMAND ${CMAKE_COMMAND} -E env --unset=GEM_GATE_TESTS_ONLY GEM_JOBS=1 ${WORK_DIR}/src/scripts/${_script} ${ARGN}
		RESULT_VARIABLE _got OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
	IF(NOT _got EQUAL _status OR NOT _out MATCHES "${_line}")
		MESSAGE(FATAL_ERROR "${_script}, case ${_name}: expected status ${_status} and a line "
			"matching '${_line}', got status ${_got}:\n${_out}")
	ENDIF()
	MESSAGE(STATUS "${_script}, case ${_name}: status ${_got} as expected")
ENDFUNCTION()

# _configure <name> <source dir> [<cmake argument> ...]: a probe build directory <name>
FUNCTION(_configure _name _src)
	EXECUTE_PROCESS(COMMAND ${CMAKE_COMMAND} -S ${_src} -B ${WORK_DIR}/${_name} -DCASE=${_name} ${ARGN}
		RESULT_VARIABLE _cfg OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
	IF(NOT _cfg EQUAL 0)
		MESSAGE(FATAL_ERROR "the probe of case ${_name} does not configure:\n${_out}")
	ENDIF()
ENDFUNCTION()

IF(PART STREQUAL "gate")
	FOREACH(_name clean warning rebuild failing)
		_configure(${_name} ${WORK_DIR}/src)
	ENDFOREACH()
	_configure(other ${WORK_DIR}/other)
	_run(clean 0 "ctest: ok[^\n]*\ntidy: skipped -- the test TidyClean is not registered[^\n]*\ngate: GREEN"
		gate.sh ${WORK_DIR}/clean)
	_run(warning 1 "build: RED -- exit 0, 1 warnings[^\n]*\n.*ctest: RED -- not run[^\n]*\ntidy: RED -- not run"
		gate.sh ${WORK_DIR}/warning)
	_run(rebuild 1 "build: ok.*rebuild: RED" gate.sh ${WORK_DIR}/rebuild)
	_run(failing 1 "ctest: RED -- ctest -LE XL: exit 8.*ctest: the output of the tests is kept in [^\n]*/gate/red-"
		gate.sh ${WORK_DIR}/failing)
	# The kept file holds the failing test's own output
	FILE(GLOB _kept "${WORK_DIR}/failing/gate/red-*.log")
	LIST(LENGTH _kept _n_kept)
	IF(NOT _n_kept EQUAL 1)
		MESSAGE(FATAL_ERROR "gate.sh, case failing: expected one kept red log, found ${_n_kept}")
	ENDIF()
	FILE(READ "${_kept}" _kept_text)
	IF(NOT _kept_text MATCHES "the-failing-probe-says-this")
		MESSAGE(FATAL_ERROR "gate.sh, case failing: the kept log ${_kept} lacks the test's output")
	ENDIF()
	_run(other 1 "source: RED" gate.sh ${WORK_DIR}/other)
ELSEIF(PART STREQUAL "verify")
	_configure(clean ${WORK_DIR}/src)
	_configure(failing ${WORK_DIR}/src)
	_configure(sanitizer ${WORK_DIR}/src -DGEM_SANITIZER=address)
	_run("one red" 1 "== gate [^\n]*/failing\n.*verify: RED" verify.sh ${WORK_DIR}/failing)
	_run(repeated 0 "sanitizer address.*repeat: ok -- 2 runs, 0 failed\nverify: GREEN"
		verify.sh --repeat 2 ${WORK_DIR}/sanitizer)
	_run("no tidy" 1 "gate: GREEN\ntidy: RED -- no build directory has the test TidyClean[^\n]*\nverify: RED"
		verify.sh ${WORK_DIR}/clean)
	_run("no sanitizer" 2 "is not a sanitizer build" verify.sh --repeat 2 ${WORK_DIR}/clean)
ELSE()
	MESSAGE(FATAL_ERROR "CheckGateScript.cmake needs -DPART=gate or -DPART=verify")
ENDIF()
