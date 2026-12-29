#!/bin/bash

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
# gate.sh <build-dir> [<ctest-argument> ...]
#
# The full check of one build directory, before a larger commit (DEVELOPMENT-INVARIANTS.md, Invariant 26):
# builds an existing build directory (configured by build.sh) of the tree this script belongs to incrementally, builds it a second time (which must find nothing to do) and
# runs the tests (default: ctest -LE XL), then clang-tidy on what the branch changed since develop
# (the driver of the test TidyClean, only where that test is registered). One line per step, then "gate: GREEN" (exit 0) or
# "gate: RED" (exit 1); 2 when the call is wrong, 3 when another gate runs in the build directory. A warning is red. The logs are in <build-dir>/gate/.
# GEM_JOBS sets the number of parallel jobs (default: all cores); GEM_GATE_TESTS_ONLY=1 skips the
# two builds (for verify.sh's repeated runs, right after a whole gate). scripts/README says more.
################################################################################

# Each step passes the status of its condition on to step() on purpose
# shellcheck disable=SC2319
set -u

if [ $# -lt 1 ] || [ ! -f "$1/CMakeCache.txt" ]; then
	echo "Usage: gate.sh <build-dir> [<ctest-argument> ...]  (a directory configured by build.sh)"
	exit 2
fi
B=$(cd "$1" && pwd -P)
shift
[ $# -eq 0 ] && set -- -LE XL
SRC=$(cd "$(dirname "$0")/.." && pwd -P)
JOBS=${GEM_JOBS:-$(nproc 2>/dev/null || echo 1)}
LOG=$B/gate
mkdir -p "$LOG" || exit 2
# One gate per build directory: two would build and test the same files at once, and each would see
# the other's half-written binaries as red. The lock is held on descriptor 9 by this script and every
# process it starts, so it stays taken while an orphaned build or test still runs. A process check
# cannot replace it: a sandboxed shell does not see the processes started outside its sandbox.
exec 9>"$LOG/lock"
if ! command -v flock > /dev/null 2>&1; then
	echo "lock: no flock on this system -- a second gate in $B would not be refused"
elif ! flock -n 9; then
	echo "lock: RED -- another gate is running in $B (lock $LOG/lock); wait for it to end"
	exit 3
fi
RED=0

cache() { sed -n "s/^$1:[A-Z]*=//p" "$B/CMakeCache.txt" | head -n 1; }
# step <name> <status: 0 is ok> <text>
step() {
	if [ "$2" = 0 ]; then echo "$1: ok -- $3"; else echo "$1: RED -- $3"; RED=1; fi
}

CMAKE=$(cache CMAKE_COMMAND)
CTEST=$(cache CMAKE_CTEST_COMMAND)
HOME_DIR=$(cache CMAKE_HOME_DIRECTORY)
[ "$(cd "$HOME_DIR" 2>/dev/null && pwd -P)" = "$SRC" ]
step source $? "configured from $HOME_DIR, the tree of this script is $SRC"
CUDA=$(cache CMAKE_CUDA_COMPILER)
case "$CUDA" in ""|*NOTFOUND) CUDA="not found, no CUDA code is built" ;; *) CUDA="found ($CUDA)" ;; esac
TYPE=$(cache CMAKE_BUILD_TYPE)
SAN=$(cache GEM_SANITIZER)
CXX=$(cache CMAKE_CXX_COMPILER)
echo "config: ${CXX:-no C++ compiler}, build type ${TYPE}, sanitizer ${SAN:-none}, CUDA $CUDA"

if [ "${GEM_GATE_TESTS_ONLY:-0}" = 1 ]; then
	echo "build: skipped -- GEM_GATE_TESTS_ONLY=1, a gate of this tree has just built it"
else
	"$CMAKE" --build "$B" -j "$JOBS" > "$LOG/build.log" 2>&1
	S=$?
	W=$(grep -cE 'warning:|CMake Warning' "$LOG/build.log")
	E=$(grep -cE 'error:|CMake Error' "$LOG/build.log")
	[ "$S" = 0 ] && [ "$W" = 0 ] && [ "$E" = 0 ]
	step build $? "exit $S, $W warnings, $E errors ($LOG/build.log)"

	"$CMAKE" --build "$B" -j "$JOBS" > "$LOG/build2.log" 2>&1
	S=$?
	N=$(grep -cE '(Building|Linking) ' "$LOG/build2.log")
	[ "$S" = 0 ] && [ "$N" = 0 ]
	step rebuild $? "exit $S, $N steps that a second build must not need ($LOG/build2.log)"
fi

BUILD_RED=$RED
if [ "$RED" != 0 ]; then
	step ctest 1 "not run: tests of a tree that is red or did not build prove nothing"
else
	"$CTEST" --test-dir "$B" -j "$JOBS" "$@" > "$LOG/ctest.log" 2>&1
	S=$?
	R=$(grep -cE 'ERROR: (Address|Leak)Sanitizer|WARNING: ThreadSanitizer|runtime error:' \
		"$B/Testing/Temporary/LastTest.log" 2>/dev/null)
	SUMMARY=$(grep -E 'tests passed' "$LOG/ctest.log" | tail -n 1)
	[ "$S" = 0 ] && [ "${R:-0}" = 0 ]
	OK=$?
	step ctest $OK "ctest $*: exit $S, ${R:-0} sanitizer reports, $SUMMARY ($LOG/ctest.log)"
	grep -E '\((Failed|Timeout|Not Run|SEGFAULT|Subprocess aborted)\)' "$LOG/ctest.log" | head -n 20
	# The output of every test of a red run is kept under a name of its own, so that a red seen once
	# can still be read when later runs have overwritten ctest's own log
	if [ "$OK" != 0 ]; then
		KEPT="$LOG/red-$(date +%Y%m%d-%H%M%S)-$$.log"
		cp "$B/Testing/Temporary/LastTest.log" "$KEPT" 2>/dev/null &&
			echo "ctest: the output of the tests is kept in $KEPT"
	fi
fi

# clang-tidy on the sources changed since develop and on those that include a changed file, with
# the driver and the clang-tidy of the test TidyClean
if [ "${GEM_GATE_TESTS_ONLY:-0}" = 1 ]; then
	echo "tidy: skipped -- GEM_GATE_TESTS_ONLY=1, a gate of this tree has just checked it"
elif [ "$BUILD_RED" != 0 ]; then
	step tidy 1 "not run: the tree is red or did not build"
elif ! "$CTEST" --test-dir "$B" -N -R '^TidyClean$' | grep -q 'TidyClean$'; then
	echo "tidy: skipped -- the test TidyClean is not registered (configure says why)"
elif ! BASE=$(git -C "$HOME_DIR" merge-base HEAD develop 2>/dev/null \
		|| git -C "$HOME_DIR" merge-base HEAD origin/develop 2>/dev/null); then
	step tidy 1 "no merge base with develop or origin/develop"
else
	CHANGED=$( (git -C "$HOME_DIR" diff --name-only --diff-filter=d "$BASE" --
		git -C "$HOME_DIR" ls-files --others --exclude-standard) | sed "s|^|$HOME_DIR/|" | paste -sd ';')
	GEM_JOBS=$JOBS "$CMAKE" "-DRUN_CLANG_TIDY=$(cache GEM_RUN_CLANG_TIDY)" \
		"-DCLANG_TIDY=$(cache GEM_CLANG_TIDY)" "-DSOURCE_DIR=$HOME_DIR/libs" "-DBUILD_DIR=$B" \
		"-DWORK_DIR=$LOG/tidy" "-DCHANGED=$CHANGED" -P "$HOME_DIR/CMakeModules/CheckTidyClean.cmake" \
		> "$LOG/tidy.log" 2>&1
	S=$?
	step tidy "$S" "$(sed -n 's/^-- \(.*translation units.*\)$/\1/p' "$LOG/tidy.log" | head -n 1) ($LOG/tidy.log)"
	[ "$S" = 0 ] || grep -E '^  .*:[0-9]+:[0-9]+: ' "$LOG/tidy.log" | head -n 20
fi

if [ "$RED" = 0 ]; then echo "gate: GREEN"; else echo "gate: RED"; fi
exit "$RED"
