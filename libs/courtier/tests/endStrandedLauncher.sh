#!/usr/bin/env bash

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
################################################################################
#
# Usage: endStrandedLauncher.sh <command> [<argument>...]
#
# Runs <command> for CheckJobEnds.cmake and passes on its output and its exit code. <command> is an
# MPI launcher and its arguments, or coreutils' timeout that runs one; the launcher is then the
# process timeout starts. Its pid is recorded when it starts, and the ranks of its job are its
# children (a rank that has ended but was not reaped, a zombie, is not alive). One case this script
# ends itself: the launcher has said that a rank called MPI_Abort ("MPI_ABORT was invoked"), no rank
# is alive, and the launcher is still there 5 s later. It is then ended with SIGKILL by its pid, a
# line says so, and the exit code is 137. A rank that still runs (a hang of the program) keeps
# this case away; then timeout's bound ends the job, as any hang. This script runs outside
# timeout's process group, so that the bound's signals reach the launcher and not this script.
#
# Why: Open MPI 5.0.10 with PRRTE 4.1.1~rc2 and PMIx 6.1.1~rc2 can deadlock in its launcher when one
# rank calls MPI_Abort while the others are in MPI_Finalize. prterun's main thread waits in
# prte_state_base_track_procs -> PMIx_server_deregister_client (pthread_cond_wait) for PMIx's
# progress thread, which blocks in _mdxcbfunc (the completion of the finalize fence) on a
# pthread_mutex_lock (pmix_object.h:757); the aborted rank stays a zombie and prterun ignores
# SIGTERM.
#
# The output goes to a file and is passed on at the end, not through tee: the tee of uutils coreutils
# 0.12 (Ubuntu 26.10) panics ("2nd pipe should have enough spare") and loses the output when the pipes
# of the user's processes together reach fs.pipe-user-pages-soft, as they can while many tests run at
# once (https://github.com/uutils/coreutils/issues/15709). No test provokes this: it would have to use up the pipes of everything else the user runs.
#
################################################################################

log=$(mktemp "${TMPDIR:-/tmp}/gem-launcher.XXXXXX") || exit 2
trap 'rm -f "$log"' EXIT
exec 3> >(cat > "$log") # the output of the launcher and its ranks, passed on below once it is complete
"$@" >&3 2>&3 3>&- &
started=$!
launcher=$started
if [ "$(basename "$1")" = timeout ]; then
    until launcher=$(pgrep -P "$started") || ! kill -0 "$started" 2> /dev/null; do sleep 0.05; done
fi

stranded=0 # fifths of a second in which the launcher was left alone after the abort; 25 end it
while [ -n "$launcher" ] && kill -0 "$launcher" 2> /dev/null && [ "$stranded" -lt 25 ]; do
    sleep 0.2
    if grep -q 'MPI_ABORT was invoked' "$log" &&
        ! ps -o stat= --ppid "$launcher" | grep -qv '^Z'; then
        stranded=$((stranded + 1))
    else
        stranded=0
    fi
done
[ "$stranded" -lt 25 ] || kill -KILL "$launcher" 2> /dev/null
wait "$started"
rc=$?
exec 3>&-
wait # until no process of the job holds the output any more
cat "$log"
[ "$stranded" -lt 25 ] || echo "the launcher stayed after MPI_Abort with no rank left; ended it" \
    "-- a known PRRTE/PMIx teardown race"
exit $rc
