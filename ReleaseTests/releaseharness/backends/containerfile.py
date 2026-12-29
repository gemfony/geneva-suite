"""Containerfile generation for the release-test images.

A single image is produced per guest OS (and MPI variant). It carries BOTH
toolchains (GCC and Clang), CMake, Catch2, Doxygen and Boost from the
distribution's packages, as INSTALL names them for Debian/Ubuntu, and OpenMPI
in the MPI variant. Nothing is built from source: an image takes a few minutes,
most of it the download of the packages.

Boost must be 1.90 or newer (INSTALL); the image build checks the version of the
installed headers and stops with a message on an older one, so that a guest
whose distribution ships an older Boost is refused when it is provisioned, not
as a configure error in every cell.
"""

from __future__ import annotations

import re
from pathlib import Path

from ..model import GuestOS

# Where the build states the oldest Boost it accepts (GEM_MIN_BOOST_VERSION, major.minor).
_REQUIREMENTS = Path(__file__).resolve().parents[3] / "CMakeModules" / "GemRequirements.cmake"


def boost_minimum() -> tuple[str, int]:
    """The Boost floor of the build, as written ("1.90") and as BOOST_VERSION in
    boost/version.hpp encodes it (major * 100000 + minor * 100: 109000)."""
    found = re.search(r"SET\(GEM_MIN_BOOST_VERSION\s+(\d+)\.(\d+)\)", _REQUIREMENTS.read_text())
    if found is None:
        raise RuntimeError(f"no GEM_MIN_BOOST_VERSION in {_REQUIREMENTS}")
    major, minor = int(found.group(1)), int(found.group(2))
    return f"{major}.{minor}", major * 100000 + minor * 100


# The CUDA toolkit from the Ubuntu archive that INSTALL names ("GPU support on Ubuntu 26.10")
CUDA_PACKAGE = "cuda-toolkit-13-3"


def _packages(with_mpi: bool, with_cuda: bool) -> str:
    """The packages of the image: those INSTALL names for building Geneva on Debian/Ubuntu,
    and what the checks run besides (make, Doxygen and Graphviz for the documentation, the
    mosquitto broker the MQTT tests and the MQTT check start, pkgconf for the test of the installed
    pkg-config files, the locale definitions). The CUDA variant adds the toolkit and libpng, which
    the CUDA example needs to read its image."""
    pkgs = [
        "ca-certificates",
        "git",
        "make",
        "cmake",
        "g++",
        "clang",
        "catch2",
        "libboost-dev",
        "libboost-json-dev",
        "libboost-program-options-dev",
        "libboost-process-dev",
        "doxygen",
        "graphviz",
        "python3",
        "pkgconf",
        "mosquitto",
        "locales",
    ]
    if with_mpi:
        pkgs += ["openmpi-bin", "libopenmpi-dev"]
    if with_cuda:
        pkgs += [CUDA_PACKAGE, "libpng-dev"]
    return " ".join(pkgs)


def containerfile(guest: GuestOS, *, with_mpi: bool = False, with_cuda: bool = False) -> str:
    """Render the Containerfile for one guest OS.

    Build jobs later mount the read-only Geneva source and a writable build dir
    and run ``build.sh``, which finds the distribution's Boost without a
    BOOSTROOT.
    """
    boost_floor, boost_floor_code = boost_minimum()
    return f"""\
FROM {guest.image}

ENV DEBIAN_FRONTEND=noninteractive
ENV TZ=Etc/UTC

# --- Toolchains, tools and Boost from the distribution (INSTALL) ------------
RUN apt-get update \\
 && apt-get install -y --no-install-recommends {_packages(with_mpi, with_cuda)} \\
 && rm -rf /var/lib/apt/lists/*

# --- The distribution's Boost must be new enough ------------------------------
RUN boost=$(sed -n 's/^#define BOOST_VERSION \\([0-9]*\\).*/\\1/p' /usr/include/boost/version.hpp) \\
 && if [ "${{boost:-0}}" -lt {boost_floor_code} ]; then \\
        echo "Geneva needs Boost {boost_floor} or newer; this distribution ships BOOST_VERSION ${{boost:-none}}" >&2; \\
        exit 1; \\
    fi

# --- Clang compiler-rt sanitizer runtimes (for the Sanitize build type) -----
# The distro `clang` package does not pull in libclang_rt.tsan/asan/etc., so a
# Clang Sanitize build fails at link ("cannot find libclang_rt.tsan-*.a").
# Install the runtime package matching the installed Clang major version, and
# the llvm-symbolizer of that version, which a sanitizer report needs to name
# the functions and lines of its stacks: the runtime looks for it on the PATH,
# where the package does not put it.
RUN CLANG_MAJOR="$(clang --version | sed -nE 's/.*version ([0-9]+).*/\\1/p' | head -1)" \\
 && apt-get update \\
 && apt-get install -y --no-install-recommends "libclang-rt-${{CLANG_MAJOR}}-dev" "llvm-${{CLANG_MAJOR}}" \\
 && ln -s "/usr/lib/llvm-${{CLANG_MAJOR}}/bin/llvm-symbolizer" /usr/local/bin/llvm-symbolizer \\
 && llvm-symbolizer --version \\
 && rm -rf /var/lib/apt/lists/*

# --- A locale with a decimal comma ---------------------------------------------
# The tests that numbers are written and read independently of the user's locale
# need one and are not run without it.
RUN localedef -i de_DE -f UTF-8 de_DE.UTF-8

# The jobs run as root inside the container, which Open MPI refuses unless told
# otherwise; without this every mpirun-launched test fails before it starts.
ENV OMPI_ALLOW_RUN_AS_ROOT=1
ENV OMPI_ALLOW_RUN_AS_ROOT_CONFIRM=1

WORKDIR /work
"""
