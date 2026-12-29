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
#
################################################################################
#
# Where the installation puts its files, and the run path of what is installed. Included after GemOptions
# (INSTALL_PREFIX_*) and before the summary of CommonGemBuild and every install rule.
#
################################################################################

GEM_NEEDS(GEM_HAP_PUBLIC_DEFINE GemOptions)

# Set the installation locations. Programs for users (libs/geneva/apps) go to
# CMAKE_INSTALL_BINDIR, <prefix>/bin by default, in either layout below.

INCLUDE(GNUInstallDirs)

IF (INSTALL_PREFIX_INCLUDES AND INSTALL_PREFIX_LIBS
		AND INSTALL_PREFIX_DOCS AND INSTALL_PREFIX_DATA)
	# All are set, we ignore CMAKE_INSTALL_PREFIX and install
	# each kind of files in its own location. These are absolute paths, and the exported targets
	# name them: such an installation is not relocatable (see the branch below for one that is).
	SET( INFO_INSTALL_PREFIX                       "\n\t\t(libs)\t\t${INSTALL_PREFIX_LIBS}" )
	SET( INFO_INSTALL_PREFIX "${INFO_INSTALL_PREFIX}\n\t\t(headers)\t${INSTALL_PREFIX_INCLUDES}" )
	SET( INFO_INSTALL_PREFIX "${INFO_INSTALL_PREFIX}\n\t\t(docs)\t\t${INSTALL_PREFIX_DOCS}" )
	SET( INFO_INSTALL_PREFIX "${INFO_INSTALL_PREFIX}\n\t\t(other files)\t${INSTALL_PREFIX_DATA}" )
ELSEIF (NOT INSTALL_PREFIX_INCLUDES AND NOT INSTALL_PREFIX_LIBS
		AND NOT INSTALL_PREFIX_DOCS AND NOT INSTALL_PREFIX_DATA)
	# All unset, Geneva is installed as a standalone tree in CMAKE_INSTALL_PREFIX. The
	# destinations are RELATIVE to it, so that the installation can be moved: CMake then
	# writes the exported targets (GenevaTargets*.cmake) and the config package relative to
	# their own location, and a tree installed elsewhere -- by "cmake --install --prefix",
	# or staged with DESTDIR -- is as usable as one at the configured prefix. (With absolute
	# destinations the exported targets name the configured prefix, and only an installation
	# at exactly that place can be built against.)
	SET( INSTALL_PREFIX_INCLUDES "include" )
	SET( INSTALL_PREFIX_LIBS     "lib" )
	SET( INSTALL_PREFIX_DOCS     "." )
	SET( INSTALL_PREFIX_DATA     "." )
	SET( INFO_INSTALL_PREFIX     "${CMAKE_INSTALL_PREFIX}" )
ELSE ()
	# Inconsistent settings
	MESSAGE (FATAL_ERROR "Please set either all four or none of the"
			" installation prefix values INSTALL_PREFIX_INCLUDES,"
			" INSTALL_PREFIX_LIBS, INSTALL_PREFIX_DOCS, and INSTALL_PREFIX_DATA .")
ENDIF ()

################################################################################
# Install RPATH so an INSTALLED host executable (and every runtime-loadable module) finds the Geneva
# shared libraries -- and the module directory -- without LD_LIBRARY_PATH. Nothing set an RPATH before,
# so an installed binary relied on the loader's default search path; once individuals / algorithms /
# consumers ship as modules alongside the libs this must be self-locating. The Geneva libraries always
# install into <prefix>/lib (INSTALL_PREFIX_LIBS); executables land at various depths under the prefix
# (<prefix>/..., <prefix>/examples/<name>/, down to <prefix>/benchmarks/<lib>/<group>/<name>/ and
# <prefix>/tests/<lib>/<group>/<name>/), so the RPATH lists $ORIGIN-relative entries covering those
# depths (relocatable) plus the absolute lib dir as a backstop. GenevaInstalledPackageProbes checks
# every installed file with ldd after the installation has been moved, so a program installed
# deeper fails it. USE_LINK_PATH also records the link-time dependency dirs (e.g. Boost). A
# user-supplied CMAKE_INSTALL_RPATH is respected.
IF (NOT CMAKE_INSTALL_RPATH)
	# The backstop names the library directory at the configured prefix; a relative destination
	# is made absolute against CMAKE_INSTALL_PREFIX. After a move the $ORIGIN entries, which
	# come first, find the libraries.
	IF (IS_ABSOLUTE "${INSTALL_PREFIX_LIBS}")
		SET (_gem_installed_libdir "${INSTALL_PREFIX_LIBS}")
	ELSE ()
		SET (_gem_installed_libdir "${CMAKE_INSTALL_PREFIX}/${INSTALL_PREFIX_LIBS}")
	ENDIF ()
	SET (CMAKE_INSTALL_RPATH
		"$ORIGIN/../lib;$ORIGIN/../../lib;$ORIGIN/../../../lib;$ORIGIN/../../../../lib;${_gem_installed_libdir}")
ENDIF ()
SET (CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
