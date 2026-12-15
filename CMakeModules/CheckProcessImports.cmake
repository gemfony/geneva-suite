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
# Driver for the test CommonProcessImportsCarryNoPath.
#
# libgemfony-common compiles the Boost.Process headers with std::filesystem paths
# (BOOST_PROCESS_USE_STD_FS), while a Boost.Process library may have been built with either
# std::filesystem (boost.process.fs=std) or Boost.Filesystem, as distribution packages are. Both
# link and work as long as no Boost.Process function that common imports from the library has a
# filesystem type in its signature. This driver lists common's undefined dynamic symbols and fails
# when a Boost.Process symbol among them names a filesystem type, or when there is no Boost.Process
# symbol at all (then the list was not read).
#
# Input (passed via -D):
#   NM         the nm of the toolchain
#   LIBRARY    the path of libgemfony-common
#
################################################################################

IF(NOT NM OR NOT LIBRARY)
	MESSAGE(FATAL_ERROR "CheckProcessImports.cmake needs -DNM=<nm> and -DLIBRARY=<libgemfony-common>")
ENDIF()
EXECUTE_PROCESS(COMMAND "${NM}" -D -C --undefined-only "${LIBRARY}"
	RESULT_VARIABLE _status OUTPUT_VARIABLE _symbols ERROR_VARIABLE _error)
IF(NOT _status EQUAL 0)
	MESSAGE(FATAL_ERROR "${NM} -D -C --undefined-only ${LIBRARY}: status ${_status}\n${_error}")
ENDIF()
STRING(REPLACE "\n" ";" _symbols "${_symbols}")
SET(_process 0)
SET(_with_path "")
FOREACH(_symbol IN LISTS _symbols)
	IF(_symbol MATCHES "boost::process::")
		MATH(EXPR _process "${_process} + 1")
		IF(_symbol MATCHES "filesystem::")
			STRING(APPEND _with_path "\n  ${_symbol}")
		ENDIF()
	ENDIF()
ENDFOREACH()
IF(_process EQUAL 0)
	MESSAGE(FATAL_ERROR "${LIBRARY} imports no Boost.Process symbol; nm gave:\n${_symbols}")
ENDIF()
IF(NOT _with_path STREQUAL "")
	MESSAGE(FATAL_ERROR "Boost.Process symbols that common imports with a filesystem type, which then "
		"links only against a Boost.Process built with the same filesystem choice:${_with_path}")
ENDIF()
MESSAGE(STATUS "${_process} Boost.Process symbols imported, none with a filesystem type")
