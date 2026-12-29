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
# verify.sh [--repeat <n> <sanitizer-build-dir> [--tests <ctest-regex>]] [--coverage <coverage-build-dir>]
#           [<build-dir> ...]
#
# The check before a merge: gate.sh for each build directory (one per supported compiler), the XL
# test TidyClean once in the first of them that has it (red when none has), and with --repeat the selected tests (default: all but XL) <n> times in a sanitizer build, after gate.sh
# has built it and run them once. Before a release, --coverage builds a coverage build and runs its
# target "coverage", which is red when a library's line coverage fell (docs/coverage-baseline.txt). Tests that need the MQTT broker start a broker of their own
# through their CTest fixture, in each run. Ends with "verify: GREEN" (exit 0) or "verify: RED"
# (exit 1); 2 when the call is wrong. scripts/README says more.
################################################################################

set -u

usage() {
	echo "Usage: verify.sh [--repeat <n> <sanitizer-build-dir> [--tests <ctest-regex>]] [--coverage <coverage-build-dir>] [<build-dir> ...]"
	exit 2
}
GATE=$(dirname "$0")/gate.sh
N=0; SAN_DIR=""; TESTS=""; COV_DIR=""
while [ $# -gt 0 ]; do
	case "$1" in
		--repeat) [ $# -ge 3 ] && [ "$2" -gt 0 ] 2>/dev/null || usage; N=$2; SAN_DIR=$3; shift 3 ;;
		--tests) [ $# -ge 2 ] || usage; TESTS=$2; shift 2 ;;
		--coverage) [ $# -ge 2 ] || usage; COV_DIR=$2; shift 2 ;;
		-*) usage ;;
		*) break ;;
	esac
done
[ $# -ge 1 ] || [ -n "$SAN_DIR" ] || [ -n "$COV_DIR" ] || usage
if [ -n "$SAN_DIR" ]; then
	SAN=$(sed -n 's/^GEM_SANITIZER:[A-Z]*=//p' "$SAN_DIR/CMakeCache.txt" 2>/dev/null)
	case "$SAN" in ""|none) echo "verify: $SAN_DIR is not a sanitizer build (SANITIZER in its .gcfg)"; exit 2 ;; esac
fi
if [ -n "$TESTS" ]; then SELECT=(-R "$TESTS"); else SELECT=(-LE XL); fi

RED=0
for B in "$@"; do
	echo "== gate $B"
	"$GATE" "$B" || RED=1
done

# The XL test TidyClean (clang-tidy over every source), once, in the first build directory that has it
if [ $# -ge 1 ]; then
	TIDY_DIR=""
	for B in "$@"; do
		CTEST=$(sed -n 's/^CMAKE_CTEST_COMMAND:[A-Z]*=//p' "$B/CMakeCache.txt" 2>/dev/null)
		if [ -n "$CTEST" ] && "$CTEST" --test-dir "$B" -N -R '^TidyClean$' | grep -q 'TidyClean$'; then
			TIDY_DIR=$B
			break
		fi
	done
	if [ -z "$TIDY_DIR" ]; then
		echo "tidy: RED -- no build directory has the test TidyClean (configure says why)"
		RED=1
	else
		TIDY_LOG=$TIDY_DIR/gate/TidyClean.log
		if "$CTEST" --test-dir "$TIDY_DIR" -R '^TidyClean$' --output-on-failure > "$TIDY_LOG" 2>&1; then
			echo "tidy: ok -- TidyClean in $TIDY_DIR ($TIDY_LOG)"
		else
			echo "tidy: RED -- TidyClean in $TIDY_DIR ($TIDY_LOG)"
			grep -E '^  .*:[0-9]+:[0-9]+: ' "$TIDY_LOG" | head -n 20
			RED=1
		fi
	fi
fi

if [ -n "$SAN_DIR" ]; then
	echo "== $N runs of ctest ${SELECT[*]} in the $SAN build $SAN_DIR"
	if ! "$GATE" "$SAN_DIR" "${SELECT[@]}"; then
		echo "repeat: RED -- not repeated, the first gate of the sanitizer build is red"
		RED=1
	else
		FAILED=0
		for i in $(seq 2 "$N"); do
			if ! OUT=$(GEM_GATE_TESTS_ONLY=1 "$GATE" "$SAN_DIR" "${SELECT[@]}"); then
				FAILED=$((FAILED + 1))
				cp "$SAN_DIR/Testing/Temporary/LastTest.log" "$SAN_DIR/gate/repeat-$i-LastTest.log"
				echo "run $i: RED, its test log is $SAN_DIR/gate/repeat-$i-LastTest.log"
				echo "$OUT" | grep -v '^config:\|^source:\|^build:\|^gate:'
			fi
		done
		[ "$FAILED" = 0 ] || RED=1
		echo "repeat: $([ "$FAILED" = 0 ] && echo ok || echo RED) -- $N runs, $FAILED failed"
	fi
fi

# The coverage of the release: the target "coverage" runs the tests without XL in the instrumented
# build and compares the line coverage of each library with docs/coverage-baseline.txt
if [ -n "$COV_DIR" ]; then
	echo "== coverage in $COV_DIR"
	COV_CACHE=$COV_DIR/CMakeCache.txt
	COV_CMAKE=$(sed -n 's/^CMAKE_COMMAND:[A-Z]*=//p' "$COV_CACHE" 2>/dev/null)
	COV_JOBS=${GEM_JOBS:-$(nproc 2>/dev/null || echo 1)}
	COV_LOG=$COV_DIR/gate/coverage.log
	# A true CMake boolean in the cache: build.sh writes 1, a cmake call ON
	if ! sed -n 's/^GEM_BUILD_WITH_COVERAGE:[A-Z]*=//p' "$COV_CACHE" 2>/dev/null | grep -qiE '^(1|on|yes|true|y)$'; then
		echo "coverage: RED -- $COV_DIR is not a coverage build (WITHCOVERAGE in its .gcfg)"
		RED=1
	elif mkdir -p "$COV_DIR/gate" && "$COV_CMAKE" --build "$COV_DIR" -j "$COV_JOBS" > "$COV_LOG" 2>&1 &&
		CTEST_PARALLEL_LEVEL=$COV_JOBS "$COV_CMAKE" --build "$COV_DIR" --target coverage >> "$COV_LOG" 2>&1; then
		echo "coverage: ok -- no library's line coverage fell ($COV_LOG)"
	else
		echo "coverage: RED -- a build error, a failed test or a fall of the line coverage ($COV_LOG)"
		grep -E -- '-- RED|Risen|Some tests failed|error:' "$COV_LOG" | head -n 20
		RED=1
	fi
fi

if [ "$RED" = 0 ]; then echo "verify: GREEN"; else echo "verify: RED"; fi
exit "$RED"
