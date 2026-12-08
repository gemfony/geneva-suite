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
"""Unit tests of the convention checks CheckNamingConventions.py, CheckSnippetWidth.py and
CheckListCeiling.cmake: each form of declaration the naming check has to read has an offence and a clean
counterpart in fixtures/naming, the width check has both in fixtures/snippets, and a check that finds
nothing to search ends in an error instead of passing."""

import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
NAMING = HERE.parent / "CheckNamingConventions.py"
CEILING = HERE.parent / "CheckListCeiling.cmake"
SNIPPET_WIDTH = HERE.parent / "CheckSnippetWidth.py"
FIXTURES = HERE / "fixtures"


def run_naming(rule: str, *directories: pathlib.Path) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, "-B", "-I", str(NAMING), rule, *map(str, directories)],
                          capture_output=True, text=True, check=False)


def reported_names(result: subprocess.CompletedProcess, pattern: str) -> list:
    return sorted(re.findall(pattern, result.stdout))


class ClassTemplates(unittest.TestCase):
    """The names reported are exactly those of the offences; the clean counterparts are not."""

    def test_every_form_of_declaration_is_read(self) -> None:
        result = run_naming("class-templates", FIXTURES / "naming")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertEqual(reported_names(result, r"class template (\w+) does not end with T"),
                         ["AlignOffence", "AttributeOffence", "ExportOffence", "GreaterInParenOffence",
                          "PlainOffence", "RequiresOffence", "RequiresParenOffence"])
        self.assertIn("7 offence(s)", result.stdout)


class Enumerators(unittest.TestCase):
    """An enumerator that repeats its type's name is reported, also behind an attribute and a base type."""

    def test_every_form_of_declaration_is_read(self) -> None:
        result = run_naming("enumerators", FIXTURES / "naming")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertEqual(reported_names(result, r"enumerator (\w+) repeats"),
                         ["FLAG_SET", "MODE_ON", "TINT_RED"])


class NothingToSearch(unittest.TestCase):
    """A directory that does not exist or holds no source file is an error with a message."""

    def test_a_missing_directory_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            for rule in ("class-templates", "enumerators"):
                result = run_naming(rule, pathlib.Path(directory) / "missing")
                self.assertNotIn(result.returncode, (0, 1))
                self.assertIn("no directory", result.stderr)

    def test_a_directory_without_source_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            (pathlib.Path(directory) / "notes.txt").write_text("template <typename X> class Plain {};\n")
            result = run_naming("class-templates", pathlib.Path(directory))
            self.assertNotIn(result.returncode, (0, 1))
            self.assertIn("no source file", result.stderr)


def run_snippet_width(*directories: pathlib.Path) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, "-B", "-I", str(SNIPPET_WIDTH), *map(str, directories)],
                          capture_output=True, text=True, check=False)


class SnippetWidth(unittest.TestCase):
    """A line wider than 100 columns inside a marked region is reported with its file, line and anchor."""

    def test_only_the_wide_lines_inside_regions_are_reported(self) -> None:
        result = run_snippet_width(FIXTURES / "snippets" / "wide")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertEqual(reported_names(result, r"regions\.(\w+):(\d+): \[([\w-]+)\] is (\d+) columns"),
                         [("cmake", "2", "cmake-region", "104"), ("cpp", "11", "first", "108"),
                          ("cpp", "11", "second", "108"), ("cpp", "13", "second", "108"),
                          ("cpp", "5", "wide-region", "101")])
        self.assertIn("8 snippet marker(s)", result.stdout)
        self.assertIn("5 offence(s)", result.stdout)

    def test_a_line_of_exactly_100_columns_is_clean(self) -> None:
        result = run_snippet_width(FIXTURES / "snippets" / "clean")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_a_search_that_finds_nothing_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = run_snippet_width(pathlib.Path(directory) / "missing")
            self.assertNotIn(result.returncode, (0, 1))
            self.assertIn("no directory", result.stderr)
            (pathlib.Path(directory) / "plain.cpp").write_text("int x;\n")
            result = run_snippet_width(pathlib.Path(directory))
            self.assertNotIn(result.returncode, (0, 1))
            self.assertIn("no snippet marker", result.stderr)

    def test_a_marker_without_partner_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            (pathlib.Path(directory) / "lone.cpp").write_text("//! [lone]\nint x;\n")
            result = run_snippet_width(pathlib.Path(directory))
            self.assertNotIn(result.returncode, (0, 1))
            self.assertIn("has no partner", result.stderr)


def run_ceiling(ceiling: int, **variables: pathlib.Path) -> subprocess.CompletedProcess:
    cmake = os.environ.get("CMAKE_COMMAND") or shutil.which("cmake")
    if not cmake:
        raise AssertionError("CheckListCeiling.cmake needs cmake: set CMAKE_COMMAND or put it on the PATH")
    definitions = ["-D%s=%s" % (key, value) for key, value in variables.items()]
    return subprocess.run([cmake, "-DTEST_NAME=Fixture", "-DHINT=hint", "-DCEILING=%d" % ceiling,
                           *definitions, "-P", str(CEILING)], capture_output=True, text=True, check=False)


def unwrapped(text: str) -> str:
    """CMake wraps a MESSAGE at a width, so where a line breaks depends on the length of the paths in it."""
    return " ".join(text.split())


class ListCeiling(unittest.TestCase):
    """The count is the number of lines, whatever semicolons they hold; a missing input is an error."""

    def test_a_list_file_counts_its_lines_not_its_semicolons(self) -> None:
        lines = FIXTURES / "ceiling" / "lines.txt"
        self.assertEqual(run_ceiling(3, LIST_FILE=lines).returncode, 0)
        result = run_ceiling(2, LIST_FILE=lines)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("has 3 lines counted", unwrapped(result.stderr))
        self.assertIn("four; five; six", result.stderr)

    def test_a_source_directory_counts_the_matching_lines_not_their_semicolons(self) -> None:
        source = FIXTURES / "ceiling" / "src"
        self.assertEqual(run_ceiling(3, SOURCE_DIR=source, PATTERN="counted").returncode, 0)
        result = run_ceiling(2, SOURCE_DIR=source, PATTERN="counted")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("has 3 lines counted", unwrapped(result.stderr))

    def test_a_missing_list_file_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = run_ceiling(100, LIST_FILE=pathlib.Path(directory) / "missing.txt")
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("no file", result.stderr)

    def test_a_missing_source_directory_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = run_ceiling(100, SOURCE_DIR=pathlib.Path(directory) / "missing", PATTERN="x")
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("no directory", result.stderr)


if __name__ == "__main__":
    unittest.main()
