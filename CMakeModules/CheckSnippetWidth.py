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
# Driver of the test SnippetLinesNotWide: no line inside a snippet-marked region is wider than the
# manual's listings allow (Invariant 27).
#
# usage: CheckSnippetWidth.py <directory> [<directory> ...]
# The manual extracts the lines between two equal marker lines, "//! [name]" in C++ and "#! [name]" in
# CMake and scripts, each alone on its line, and sets them in a listing 100 columns wide; clang-format
# cannot break every line (a region under "clang-format off" is left alone), so a wide line is shortened
# at the source. Every file under the directories that can carry markers is read; the exit status is 1
# when a line is too wide, and every offence is printed with its file, line, anchor and width. A
# directory that does not exist, holds no file with a marker or an unpaired marker ends the run with
# status 2: a search that finds nothing is broken, not clean.
#
################################################################################

import re
import sys
from pathlib import Path

MAX_WIDTH = 100
SUFFIXES = (".cpp", ".hpp", ".h", ".cu", ".cuh", ".txt", ".cmake", ".in", ".json", ".py", ".sh")
MARKER = re.compile(r"^[ \t]*(?://|#)! \[([^\];\[]+)\][ \t]*$")


def fail(message):
    """Ends the run with status 2: the check could not look, which is not the same as finding nothing."""
    print("error: " + message, file=sys.stderr)
    sys.exit(2)


def wide_lines(path):
    """(line number, anchor, width) of every line wider than MAX_WIDTH inside a marked region of the file
    (and the number of markers seen). A marker line opens the region of its anchor, the next one closes
    it; regions of different anchors may overlap."""
    open_at = {}
    wide, markers = [], 0
    for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        m = MARKER.match(line)
        if m:
            markers += 1
            anchor = m.group(1)
            if anchor in open_at:
                del open_at[anchor]
            else:
                open_at[anchor] = number
            continue
        width = len(line.expandtabs(4))
        if width > MAX_WIDTH:
            wide += [(number, anchor, width) for anchor in open_at]
    if open_at:
        fail("%s: the marker %s at line %d has no partner" % (path, next(iter(open_at)), next(iter(open_at.values()))))
    return wide, markers


def main():
    if len(sys.argv) < 2:
        print(__doc__ or "usage: CheckSnippetWidth.py <directory> [<directory> ...]")
        return 2
    offences, markers = [], 0
    for root in sys.argv[1:]:
        if not Path(root).is_dir():
            fail("no directory %s: the search is broken" % root)
        for path in sorted(Path(root).rglob("*")):
            if path.suffix in SUFFIXES and path.is_file():
                wide, n = wide_lines(path)
                markers += n
                offences += ["%s:%d: [%s] is %d columns wide, at most %d" % (path, number, anchor, width, MAX_WIDTH)
                             for number, anchor, width in wide]
    if not markers:
        fail("no snippet marker found under %s: the search is broken" % ", ".join(sys.argv[1:]))
    for o in offences:
        print(o)
    print("%d snippet marker(s), %d offence(s)" % (markers, len(offences)))
    return 1 if offences else 0


if __name__ == "__main__":
    sys.exit(main())
