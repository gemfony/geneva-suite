"""Tests of the release harness's build settings (releaseharness.model).

The Sanitize cell of the matrix is not a CMake build type: build.sh builds it as
Debug with ThreadSanitizer (BUILDMODE="Debug", SANITIZER="thread"); every other
cell names its build type and no sanitizer. Run with
``python3 -B -m unittest discover -s ReleaseTests/tests``.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from releaseharness.model import BuildSpec, BuildType, Compiler  # noqa: E402


def _settings(spec: BuildSpec) -> dict[str, str]:
    lines = [line.split("=", 1) for line in spec.gcfg_text().splitlines() if "=" in line]
    return {key: value.strip('"') for key, value in lines}


class SanitizeCell(unittest.TestCase):
    def test_sanitize_cell_is_a_debug_build_with_thread_sanitizer(self) -> None:
        settings = _settings(BuildSpec(build_type=BuildType.SANITIZE, compiler=Compiler.CLANG))
        self.assertEqual(settings["BUILDMODE"], "Debug")
        self.assertEqual(settings["SANITIZER"], "thread")

    def test_other_cells_name_their_build_type_without_sanitizer(self) -> None:
        for build_type in (BuildType.DEBUG, BuildType.RELEASE, BuildType.REL_WITH_DEB_INFO,
                           BuildType.MIN_SIZE_REL):
            settings = _settings(BuildSpec(build_type=build_type, compiler=Compiler.GCC))
            self.assertEqual(settings["BUILDMODE"], build_type.value)
            self.assertEqual(settings["SANITIZER"], "none")


if __name__ == "__main__":
    unittest.main()
