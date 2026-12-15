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

# Driver of the ctest entries that start an MPI job and judge how it ends: the exit code, texts
# that its output must or must not contain, and that it ends within a bound at all. A job that
# hangs is red, not a ctest timeout; a job that must fail is checked for why it failed, which
# WILL_FAIL cannot do.
#
# Driven via `cmake -P` with
#   -DCOMMAND=<list>             the command (empty elements, e.g. an empty MPIEXEC_PREFLAGS, are
#                                dropped)
#   -DEXPECT_EXIT=zero|nonzero|<code>  the exit code the job must end with (a number: exactly it)
#   -DEXPECT=<list of texts>     texts the output must contain (optional)
#   -DREFUSE=<list of texts>     further texts the output must not contain (optional)
#   -DLIMIT=<seconds>            the bound
#   -DKILL_AFTER=<seconds>       how long a launcher may take to end after the bound before it is
#                                killed (optional, default 10)
#
# One rule for both kinds of job: a program under this driver prints "FAIL:" only for what is
# wrong, so the output of every job -- one that must end with 0 and one that must end otherwise --
# must not contain "FAIL:". What a job must say is in EXPECT.
#
# The command runs under coreutils' timeout where it exists: at the bound the launcher gets
# SIGTERM, so that it ends its ranks rather than leaving them behind, and SIGKILL KILL_AFTER seconds
# later if it is still there. Every line of the verdict starts with OK: or FAIL:.

foreach(_required COMMAND EXPECT_EXIT LIMIT)
    if(NOT DEFINED ${_required})
        message(FATAL_ERROR "FAIL: CheckJobEnds.cmake needs -D${_required}=...")
    endif()
endforeach()
if(NOT EXPECT_EXIT MATCHES "^(zero|nonzero|[1-9][0-9]*)$")
    message(FATAL_ERROR "FAIL: EXPECT_EXIT must be 'zero', 'nonzero' or a code above 0, not "
        "'${EXPECT_EXIT}'")
endif()
list(REMOVE_ITEM COMMAND "")

if(NOT DEFINED KILL_AFTER)
    set(KILL_AFTER 10)
endif()

# A launcher that stays after MPI_Abort with no rank of its job left is ended by
# endStrandedLauncher.sh (it says why: a deadlock in Open MPI's launcher); where bash is missing,
# such a launcher counts as a job that did not end
find_program(_timeout_program timeout)
if(_timeout_program)
    set(_run ${_timeout_program} --kill-after=${KILL_AFTER} ${LIMIT} ${COMMAND})
    math(EXPR _backstop "${LIMIT} + ${KILL_AFTER} + 10")
else()
    set(_run ${COMMAND})
    set(_backstop ${LIMIT})
endif()
find_program(_bash_program bash)
if(_bash_program)
    list(PREPEND _run ${_bash_program} ${CMAKE_CURRENT_LIST_DIR}/endStrandedLauncher.sh)
endif()

string(TIMESTAMP _started "%s" UTC)
execute_process(
    COMMAND ${_run}
    TIMEOUT ${_backstop}
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _out)
string(TIMESTAMP _ended "%s" UTC)
math(EXPR _elapsed "${_ended} - ${_started}")
message("${_out}")

# Did the job end within the bound? No, when timeout reports its own code 124 (the launcher ended
# on SIGTERM), when the job ended only after the bound -- a launcher that ignores SIGTERM is killed
# KILL_AFTER seconds later, and timeout then ends with 137, which would otherwise read as an
# ordinary non-zero end -- or when the backstop's text says so. Whole seconds: an end before the
# bound never counts as more than LIMIT, an end by SIGKILL always does.
if((_timeout_program AND (_rc STREQUAL "124" OR _elapsed GREATER LIMIT)) OR _rc MATCHES "timeout")
    # Processes of this test program that are still there (of this entry or of another one that
    # runs at the same time): a hint for whoever looks at the failure.
    execute_process(COMMAND pgrep -xc GCourtierMpiCas OUTPUT_VARIABLE _left ERROR_QUIET
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    message(FATAL_ERROR "FAIL: the job did not end within ${LIMIT} s (${_rc}); "
        "processes named GCourtierMpiCas still running: ${_left}")
endif()
# The job ended, but the launcher by a signal (a text instead of a number; through
# endStrandedLauncher.sh 128 plus the signal's number, an ordinary non-zero end), or it was ended
# after MPI_Abort with no rank left (endStrandedLauncher.sh): Open MPI 5.0.10's prterun was seen to
# crash in PMIx_server_finalize, and to deadlock, while it tore a job down after MPI_Abort. That is
# a non-zero end of the job -- all a job that must end otherwise asks for; one that must end with 0
# or with a given code fails.
string(FIND "${_out}" "the launcher stayed after MPI_Abort with no rank left" _at)
if(NOT _at EQUAL -1)
    set(_rc "SIGKILL: it stayed after MPI_Abort with no rank left")
endif()
if(NOT _rc MATCHES "^-?[0-9]+$")
    if(NOT EXPECT_EXIT STREQUAL "nonzero")
        message(FATAL_ERROR
            "FAIL: the launcher ended by a signal (${_rc}), not with ${EXPECT_EXIT}")
    endif()
    message(STATUS "the launcher ended by a signal (${_rc}): a non-zero end")
    set(_rc "a signal (${_rc})")
elseif(EXPECT_EXIT STREQUAL "zero")
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "FAIL: the job ended with the exit code ${_rc}, not 0")
    endif()
elseif(EXPECT_EXIT STREQUAL "nonzero")
    if(_rc EQUAL 0)
        message(FATAL_ERROR "FAIL: the job ended with the exit code 0")
    endif()
elseif(NOT _rc EQUAL EXPECT_EXIT)
    message(FATAL_ERROR "FAIL: the job ended with the exit code ${_rc}, not ${EXPECT_EXIT}")
endif()
list(APPEND REFUSE "FAIL:")
foreach(_text IN LISTS EXPECT)
    string(FIND "${_out}" "${_text}" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "FAIL: the output does not contain '${_text}'")
    endif()
endforeach()
foreach(_text IN LISTS REFUSE)
    string(FIND "${_out}" "${_text}" _at)
    if(NOT _at EQUAL -1)
        message(FATAL_ERROR "FAIL: the output contains '${_text}'")
    endif()
endforeach()
message(STATUS "OK: the job ended with ${_rc} and said what it had to say")
