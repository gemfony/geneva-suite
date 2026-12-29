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
# Driver for the test PackageSettings.
#
# Reads the CPackConfig.cmake that the configure wrote and checks what "cpack -G DEB" and
# "cpack -G RPM" would make of it: a version that dpkg and rpm both accept, directories that only
# their owner may write to, whatever the umask of the build is, and dependencies on the
# distribution's Boost development packages of at least the Boost floor -- libboost-dev and one
# libboost-<component>-dev per compiled component for DEB, boost-devel for RPM -- and on the Open
# MPI development package exactly when the installation carries the MPI consumer.
#
# Input (passed via -D):
#   CONFIG       the path of CPackConfig.cmake
#   MIN_BOOST    the Boost floor, major.minor
#   COMPONENTS   the compiled Boost components, separated by commas
#   MPI          TRUE when the installation is built with the MPI consumer
#
################################################################################

IF(NOT CONFIG OR NOT MIN_BOOST OR NOT COMPONENTS OR NOT DEFINED MPI)
	MESSAGE(FATAL_ERROR "CheckPackageSettings.cmake needs -DCONFIG, -DMIN_BOOST, -DCOMPONENTS and -DMPI")
ENDIF()
INCLUDE("${CONFIG}")

SET(_errors "")
IF(NOT CPACK_PACKAGE_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+(~[A-Za-z0-9.]+)?$")
	STRING(APPEND _errors "\n  version '${CPACK_PACKAGE_VERSION}' is not <major>.<minor>.<patch>[~<tag>]")
ENDIF()
IF(NOT CPACK_INSTALL_DEFAULT_DIRECTORY_PERMISSIONS OR CPACK_INSTALL_DEFAULT_DIRECTORY_PERMISSIONS MATCHES "GROUP_WRITE|WORLD_WRITE")
	STRING(APPEND _errors "\n  the directories of a package follow the umask of the build or are writable to others")
ENDIF()
IF(NOT CPACK_DEBIAN_PACKAGE_SHLIBDEPS)
	STRING(APPEND _errors "\n  DEB: the run-time libraries are not taken from dpkg-shlibdeps")
ENDIF()

# _require <what> <list> <entry>: <entry> must be one of the comma-separated entries of <list>
FUNCTION(_require _what _list _entry)
	STRING(REPLACE ", " ";" _entries "${_list}")
	IF(NOT _entry IN_LIST _entries)
		SET(_errors "${_errors}\n  ${_what}: '${_entry}' missing from '${_list}'" PARENT_SCOPE)
	ENDIF()
ENDFUNCTION()

_require("DEB" "${CPACK_DEBIAN_PACKAGE_DEPENDS}" "libboost-dev (>= ${MIN_BOOST})")
STRING(REPLACE "," ";" COMPONENTS "${COMPONENTS}")
FOREACH(_component IN LISTS COMPONENTS)
	STRING(REPLACE "_" "-" _component "${_component}")
	_require("DEB" "${CPACK_DEBIAN_PACKAGE_DEPENDS}" "libboost-${_component}-dev (>= ${MIN_BOOST})")
ENDFOREACH()
_require("RPM" "${CPACK_RPM_PACKAGE_REQUIRES}" "boost-devel >= ${MIN_BOOST}")
IF(MPI)
	_require("DEB" "${CPACK_DEBIAN_PACKAGE_DEPENDS}" "libopenmpi-dev")
	_require("RPM" "${CPACK_RPM_PACKAGE_REQUIRES}" "openmpi-devel")
ELSEIF(CPACK_DEBIAN_PACKAGE_DEPENDS MATCHES "openmpi" OR CPACK_RPM_PACKAGE_REQUIRES MATCHES "openmpi")
	STRING(APPEND _errors "\n  an installation without the MPI consumer depends on Open MPI")
ENDIF()

IF(NOT _errors STREQUAL "")
	MESSAGE(FATAL_ERROR "The package settings in ${CONFIG}:${_errors}")
ENDIF()
MESSAGE(STATUS "version ${CPACK_PACKAGE_VERSION}; DEB depends: ${CPACK_DEBIAN_PACKAGE_DEPENDS}; RPM requires: ${CPACK_RPM_PACKAGE_REQUIRES}")
