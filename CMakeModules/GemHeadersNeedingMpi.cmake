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
# gem_headers_needing_mpi(<include-dir> <variable>): the headers below <include-dir> (relative to it)
# that need the MPI library's header mpi.h, directly or through another header below <include-dir>
# that needs it. A build without MPI cannot compile them, so HeadersCompileAlone leaves them out there.
#
# As a script (cmake -DINCLUDE_DIR=<dir> -DEXPECT=<header>[;...] -P GemHeadersNeedingMpi.cmake) it
# checks that every header of EXPECT is among those found, and prints them.

function(gem_headers_needing_mpi _include_dir _variable)
	file(GLOB_RECURSE _headers RELATIVE ${_include_dir} ${_include_dir}/*.hpp)
	# The headers each header includes, read once: the include lines of header number i in _includes_i
	set(_index 0)
	foreach(_header IN LISTS _headers)
		file(STRINGS ${_include_dir}/${_header} _lines REGEX "^[ \t]*#[ \t]*include[ \t]*[<\"]")
		string(REGEX REPLACE "[ \t]*#[ \t]*include[ \t]*[<\"]([^>\"]+)[>\"][^;]*" "\\1" _includes_${_index}
			"${_lines}")
		math(EXPR _index "${_index} + 1")
	endforeach()

	# Grown until no header is added: a header needs MPI if it includes mpi.h or a header that needs it
	set(_needing mpi.h)
	set(_grown TRUE)
	while(_grown)
		set(_grown FALSE)
		set(_index 0)
		foreach(_header IN LISTS _headers)
			if(NOT _header IN_LIST _needing)
				foreach(_included IN LISTS _includes_${_index})
					if(_included IN_LIST _needing)
						list(APPEND _needing ${_header})
						set(_grown TRUE)
						break()
					endif()
				endforeach()
			endif()
			math(EXPR _index "${_index} + 1")
		endforeach()
	endwhile()
	list(REMOVE_ITEM _needing mpi.h)
	set(${_variable} ${_needing} PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
	gem_headers_needing_mpi(${INCLUDE_DIR} _found)
	foreach(_expected IN LISTS EXPECT)
		if(NOT _expected IN_LIST _found)
			message(FATAL_ERROR "FAIL: ${_expected} needs mpi.h but is not among the headers found: ${_found}")
		endif()
	endforeach()
	message(STATUS "OK: the headers below ${INCLUDE_DIR} that need mpi.h: ${_found}")
endif()
