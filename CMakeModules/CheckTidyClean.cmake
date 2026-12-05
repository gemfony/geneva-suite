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
# Driver for the test TidyClean and for the tidy step of scripts/gate.sh: clang-tidy reports
# nothing for the translation units under libs/. It runs over the build's compile commands, one
# command per source file: a compile-fail case in its control form (the command that defines
# GEM_COMPILE_FAIL_CONTROL; the other one does not compile by design), CUDA sources left out
# (nvcc compiles them). The project template has compile commands through the target
# GenevaProjectTemplateTidy, which nothing builds. The checks and the headers they report on are those
# of the .clang-tidy files; every finding is an error.
#
# Input (passed via -D):
#   RUN_CLANG_TIDY  run-clang-tidy, which runs clang-tidy over the files in parallel
#   CLANG_TIDY      clang-tidy (its major version is checked at configure time)
#   SOURCE_DIR      the libs/ directory
#   BUILD_DIR       the build directory, which holds compile_commands.json
#   WORK_DIR        where the selected compile commands and the log are written
#   CHANGED         optional: the changed files (absolute paths). Then only the sources among them
#                   and the sources whose dependency file names one of them are checked; all are
#                   checked when a .clang-tidy changed.
# GEM_JOBS in the environment sets the number of parallel runs (default: all cores).
#
################################################################################

IF(NOT RUN_CLANG_TIDY OR NOT CLANG_TIDY OR NOT SOURCE_DIR OR NOT BUILD_DIR OR NOT WORK_DIR)
	MESSAGE(FATAL_ERROR "CheckTidyClean.cmake needs -DRUN_CLANG_TIDY=<run-clang-tidy> "
		"-DCLANG_TIDY=<clang-tidy> -DSOURCE_DIR=<the libs directory> -DBUILD_DIR=<build dir> "
		"-DWORK_DIR=<dir> [-DCHANGED=<files>]")
ENDIF()
IF(NOT EXISTS "${BUILD_DIR}/compile_commands.json")
	MESSAGE(FATAL_ERROR "No ${BUILD_DIR}/compile_commands.json: the build exports no compile commands.")
ENDIF()

# With CHANGED, only the changed files under libs/ count, and a changed .clang-tidy selects all
SET(_all TRUE)
IF(DEFINED CHANGED)
	SET(_all FALSE)
	SET(_changed "")
	FOREACH(_f IN LISTS CHANGED)
		STRING(FIND "${_f}" "${SOURCE_DIR}/" _at)
		IF(_f MATCHES "/\\.clang-tidy$")
			SET(_all TRUE)
		ELSEIF(_at EQUAL 0)
			LIST(APPEND _changed "${_f}")
		ENDIF()
	ENDFOREACH()
	SET(CHANGED "${_changed}")
ENDIF()

# One command per source under libs/, the control form of a compile-fail case preferred
FILE(READ "${BUILD_DIR}/compile_commands.json" _db)
STRING(JSON _n LENGTH "${_db}")
MATH(EXPR _last "${_n} - 1")
SET(_sources "")
FOREACH(_i RANGE ${_last})
	STRING(JSON _entry GET "${_db}" ${_i})
	STRING(JSON _file GET "${_entry}" file)
	STRING(JSON _command GET "${_entry}" command)
	STRING(FIND "${_file}" "${SOURCE_DIR}/" _at)
	IF(NOT _at EQUAL 0 OR _file MATCHES "\\.cu$")
		CONTINUE()
	ENDIF()
	IF(NOT DEFINED "_entry_${_file}" OR _command MATCHES "-DGEM_COMPILE_FAIL_CONTROL( |$)")
		IF(NOT DEFINED "_entry_${_file}")
			LIST(APPEND _sources "${_file}")
		ENDIF()
		SET("_entry_${_file}" "${_entry}")
	ENDIF()
ENDFOREACH()
LIST(LENGTH _sources _n_sources)
IF(_n_sources EQUAL 0)
	MESSAGE(FATAL_ERROR "No compile commands for sources under ${SOURCE_DIR}: the search is broken.")
ENDIF()

# With CHANGED: a source that changed, or one whose dependency file names a changed file. A source
# without a dependency file (never compiled) is checked whenever anything changed.
SET(_selected "")
FOREACH(_file IN LISTS _sources)
	SET(_take ${_all})
	IF(NOT _take AND _file IN_LIST CHANGED)
		SET(_take TRUE)
	ENDIF()
	IF(NOT _take AND CHANGED)
		STRING(JSON _output GET "${_entry_${_file}}" output)
		IF(NOT EXISTS "${BUILD_DIR}/${_output}.d")
			SET(_take TRUE)
		ELSE()
			FILE(READ "${BUILD_DIR}/${_output}.d" _deps)
			FOREACH(_f IN LISTS CHANGED)
				STRING(FIND "${_deps}" "${_f}" _at)
				IF(NOT _at EQUAL -1)
					SET(_take TRUE)
					BREAK()
				ENDIF()
			ENDFOREACH()
		ENDIF()
	ENDIF()
	IF(_take)
		LIST(APPEND _selected "${_entry_${_file}}")
	ENDIF()
ENDFOREACH()
LIST(LENGTH _selected _n_selected)
IF(_n_selected EQUAL 0)
	MESSAGE(STATUS "0 of ${_n_sources} translation units under libs/ depend on a changed file")
	RETURN()
ENDIF()

FILE(MAKE_DIRECTORY "${WORK_DIR}")
LIST(JOIN _selected ",\n" _json)
FILE(WRITE "${WORK_DIR}/compile_commands.json" "[\n${_json}\n]\n")

SET(_jobs "$ENV{GEM_JOBS}")
IF(NOT _jobs)
	CMAKE_HOST_SYSTEM_INFORMATION(RESULT _jobs QUERY NUMBER_OF_LOGICAL_CORES)
ENDIF()
EXECUTE_PROCESS(
	COMMAND "${RUN_CLANG_TIDY}" "-clang-tidy-binary=${CLANG_TIDY}" -p "${WORK_DIR}" -j ${_jobs}
		-quiet -use-color=false "-warnings-as-errors=*"
	# run-clang-tidy first asks clang-tidy which checks the configuration found here enables
	WORKING_DIRECTORY "${SOURCE_DIR}"
	RESULT_VARIABLE _status
	OUTPUT_FILE "${WORK_DIR}/tidy.log"
	ERROR_FILE "${WORK_DIR}/tidy.log"
)

# A finding in a header is reported from every translation unit that includes it: listed once
# (a ; in a message would split the list entry, so it is shown as a ,)
FILE(READ "${WORK_DIR}/tidy.log" _log)
STRING(REPLACE ";" "," _log "${_log}")
STRING(REGEX MATCHALL "[^\n]+:[0-9]+:[0-9]+: (error|warning): [^\n]*" _findings "${_log}")
LIST(REMOVE_DUPLICATES _findings)
LIST(LENGTH _findings _n_findings)
IF(NOT _status EQUAL 0 OR _n_findings GREATER 0)
	MESSAGE(STATUS "${_n_selected} of ${_n_sources} translation units under libs/: clang-tidy reports "
		"${_n_findings} findings, status ${_status} (all output: ${WORK_DIR}/tidy.log)")
	LIST(JOIN _findings "\n  " _list)
	MESSAGE(FATAL_ERROR "clang-tidy reports findings:\n  ${_list}")
ENDIF()
MESSAGE(STATUS "${_n_selected} of ${_n_sources} translation units under libs/: clang-tidy reports nothing")
