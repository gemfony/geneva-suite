"""Tests of the release-test images (releaseharness.backends.containerfile).

The images follow INSTALL: every package its Debian/Ubuntu line names for building Geneva is
installed, nothing is downloaded and built from source, and the Boost floor the image checks is
the one the build states. Run with ``python3 -B -m unittest discover -s ReleaseTests/tests``.
"""

from __future__ import annotations

import re
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from releaseharness.backends.containerfile import boost_minimum, containerfile  # noqa: E402
from releaseharness.model import GuestOS  # noqa: E402

_SOURCE = Path(__file__).resolve().parents[2]


def install_packages() -> set[str]:
    """The packages of INSTALL's first apt-get line (the compiler, the tools and Boost)."""
    text = (_SOURCE / "INSTALL").read_text()
    found = re.search(r"sudo apt-get install --no-install-recommends ((?:[^\n]*\\\n)*[^\n]*)", text)
    assert found is not None, "INSTALL has no apt-get line"
    return set(found.group(1).replace("\\", " ").split())


class ImagesFollowInstall(unittest.TestCase):
    def setUp(self) -> None:
        self.image = containerfile(GuestOS("guest", "docker.io/library/ubuntu:26.10"))

    def test_every_package_install_names_is_installed(self) -> None:
        packages = install_packages()
        self.assertIn("libboost-json-dev", packages)
        for package in packages:
            self.assertRegex(self.image, rf"[ ]{re.escape(package)}[ \\]", package)

    def test_nothing_is_built_from_source(self) -> None:
        for word in ("curl", "wget", "b2 ", "bootstrap.sh", "archives.boost.io"):
            self.assertNotIn(word, self.image)

    def test_the_image_checks_the_boost_floor_of_the_build(self) -> None:
        requirements = (_SOURCE / "CMakeModules" / "GemRequirements.cmake").read_text()
        written, code = boost_minimum()
        self.assertIn(f"SET(GEM_MIN_BOOST_VERSION {written})", requirements)
        self.assertIn(f'-lt {code} ]', self.image)

    def test_sanitizer_reports_are_symbolized(self) -> None:
        """A sanitizer report names functions and lines only with llvm-symbolizer on the PATH."""
        self.assertIn("/usr/local/bin/llvm-symbolizer", self.image)
        self.assertIn("llvm-symbolizer --version", self.image)

    def test_a_locale_with_a_decimal_comma_is_installed(self) -> None:
        """Without one the tests of locale-independent number formats skip themselves."""
        self.assertIn(" locales ", self.image)
        self.assertIn("localedef -i de_DE -f UTF-8 de_DE.UTF-8", self.image)

    def test_mpi_only_in_the_mpi_variant(self) -> None:
        self.assertNotIn("openmpi", self.image)
        self.assertIn("libopenmpi-dev", containerfile(GuestOS("g", "i"), with_mpi=True))


if __name__ == "__main__":
    unittest.main()
