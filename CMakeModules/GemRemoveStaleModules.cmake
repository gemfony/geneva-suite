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
# GEM_REMOVE_STALE_MODULES(): a directory of the build tree into which the build places a module holds
# only the shared libraries and modules that the current configuration builds. Programs find
# modules by their file names in such a directory (a launcher offers every consumer whose module
# lies there), so a module whose target was renamed or removed would still be offered and loaded
# until the build tree is made anew. Called at the end of the top-level directory
# (CMAKE_LANGUAGE(DEFER CALL ...)), when every target exists, it removes from each such directory
# the files ending in the module suffix that no shared or module library of the configuration
# produces. It runs at configure, which a change of the targets always brings, so a build after it
# needs no step of its own. Installations and directories outside the build tree are not touched.
#
################################################################################

FUNCTION(GEM_REMOVE_STALE_MODULES)
	SET(_dirs ${CMAKE_CURRENT_SOURCE_DIR})
	SET(_module_dirs "")
	SET(_produced "")
	WHILE(_dirs)
		LIST(POP_FRONT _dirs _dir)
		GET_PROPERTY(_subdirs DIRECTORY ${_dir} PROPERTY SUBDIRECTORIES)
		GET_PROPERTY(_targets DIRECTORY ${_dir} PROPERTY BUILDSYSTEM_TARGETS)
		LIST(APPEND _dirs ${_subdirs})
		FOREACH(_target IN LISTS _targets)
			GET_TARGET_PROPERTY(_type ${_target} TYPE)
			IF(_type STREQUAL "MODULE_LIBRARY")
				SET(_kind MODULE)
			ELSEIF(_type STREQUAL "SHARED_LIBRARY")
				SET(_kind LIBRARY)
			ELSE()
				CONTINUE()
			ENDIF()
			# The file name and place CMake gives the library, from the properties that decide them
			SET(_defaults_PREFIX "${CMAKE_SHARED_${_kind}_PREFIX}")
			SET(_defaults_OUTPUT_NAME ${_target})
			SET(_defaults_SUFFIX "${CMAKE_SHARED_${_kind}_SUFFIX}")
			GET_TARGET_PROPERTY(_defaults_LIBRARY_OUTPUT_DIRECTORY ${_target} BINARY_DIR)
			FOREACH(_part PREFIX OUTPUT_NAME SUFFIX LIBRARY_OUTPUT_DIRECTORY)
				GET_TARGET_PROPERTY(_${_part} ${_target} ${_part})
				IF(_${_part} MATCHES "-NOTFOUND$")
					SET(_${_part} "${_defaults_${_part}}")
				ENDIF()
			ENDFOREACH()
			LIST(APPEND _produced "${_LIBRARY_OUTPUT_DIRECTORY}/${_PREFIX}${_OUTPUT_NAME}${_SUFFIX}")
			CMAKE_PATH(IS_PREFIX CMAKE_BINARY_DIR "${_LIBRARY_OUTPUT_DIRECTORY}" NORMALIZE _inside)
			IF(_kind STREQUAL "MODULE" AND _inside)
				LIST(APPEND _module_dirs "${_LIBRARY_OUTPUT_DIRECTORY}")
			ENDIF()
		ENDFOREACH()
	ENDWHILE()
	LIST(REMOVE_DUPLICATES _module_dirs)
	FOREACH(_dir IN LISTS _module_dirs)
		FILE(GLOB _files LIST_DIRECTORIES false "${_dir}/*${CMAKE_SHARED_MODULE_SUFFIX}")
		FOREACH(_file IN LISTS _files)
			IF(NOT _file IN_LIST _produced)
				FILE(REMOVE "${_file}")
				MESSAGE(STATUS "Removed ${_file}: no target of this configuration builds it")
			ENDIF()
		ENDFOREACH()
	ENDFOREACH()
ENDFUNCTION()
