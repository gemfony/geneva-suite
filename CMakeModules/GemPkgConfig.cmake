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
#
# The pkg-config files of the installation, for a program built without CMake: one per library,
# <libdir>/pkgconfig/gemfony-<library>.pc. (CMake reads such files but writes none; its
# install(PACKAGE_INFO) writes another format, CPS.)
#
# GEM_INSTALL_PKGCONFIG_FILES()
#
#   Generates and installs them; called once every library is declared completely. Description and
#   Requires come from the table in GemLibraries.cmake, everything else from the targets: the
#   standard, the public definitions and options, and what a library links besides the collection
#   (Boost), whose own flags are named because Boost has no .pc files. Directories the compiler and the
#   linker search anyway are left out. An option that a target passes to programs only (the export of
#   their symbols in a build against libc++) is named; it changes nothing where a shared library is
#   linked. Like the CMake package the files name an installation relative to themselves, or the
#   absolute INSTALL_PREFIX_* directories. A blank in a directory is written "\ ", as pkg-config itself
#   writes it in ${pcfiledir}.
#
#   A file says what compiling and linking need. A run path is left to the program (INSTALL).
#
################################################################################

# The items of <list>, which may hold generator expressions, as flags, a blank before each
FUNCTION(_gem_pc_flags _out _flag _list)
	SET(${_out} "$<$<BOOL:${_list}>: ${_flag}$<JOIN:${_list}, ${_flag}>>" PARENT_SCOPE)
ENDFUNCTION()

FUNCTION(GEM_INSTALL_PKGCONFIG_FILES)
	SET(_destination "${INSTALL_PREFIX_LIBS}/pkgconfig")
	STRING(REPLACE " " "\\ " _libdir "${INSTALL_PREFIX_LIBS}")
	STRING(REPLACE " " "\\ " _includedir "${INSTALL_PREFIX_INCLUDES}")
	IF(IS_ABSOLUTE "${INSTALL_PREFIX_LIBS}")
		SET(_dirs "libdir=${_libdir}\nincludedir=${_includedir}\n")
	ELSE()
		FILE(RELATIVE_PATH _up "/${_destination}" "/")
		STRING(REGEX REPLACE "/$" "" _up "${_up}")
		STRING(CONCAT _dirs "prefix=\${pcfiledir}/${_up}\n"
			"libdir=\${prefix}/${_libdir}\nincludedir=\${prefix}/${_includedir}\n")
	ENDIF()
	LIST(JOIN CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES "," _system_includes)
	LIST(JOIN CMAKE_CXX_IMPLICIT_LINK_DIRECTORIES "," _system_libdirs)

	FOREACH(_lib IN LISTS GEM_LIBRARIES)
		SET(_target gemfony-${_lib})
		# The target's own requirements; those of the libraries beneath come through Requires
		FOREACH(_property COMPILE_DEFINITIONS COMPILE_OPTIONS LINK_OPTIONS LINK_LIBRARIES)
			GET_TARGET_PROPERTY(_own_${_property} ${_target} INTERFACE_${_property})
			IF(NOT _own_${_property})
				SET(_own_${_property} "")
			ENDIF()
		ENDFOREACH()
		STRING(REPLACE "$<TARGET_PROPERTY:TYPE>" "EXECUTABLE" _own_LINK_OPTIONS "${_own_LINK_OPTIONS}")
		SET(_includes "")
		SET(_libdirs "")
		SET(_names "")
		LIST(REMOVE_ITEM _own_LINK_LIBRARIES ${GEM_LIBNAMES})
		# (A link in the build tree only is no requirement of the installation.)
		LIST(FILTER _own_LINK_LIBRARIES EXCLUDE REGEX "^\\$<BUILD_INTERFACE:")
		FOREACH(_external IN LISTS _own_LINK_LIBRARIES)
			LIST(APPEND _includes "$<TARGET_PROPERTY:${_external},INTERFACE_INCLUDE_DIRECTORIES>")
			LIST(APPEND _libdirs "$<TARGET_LINKER_FILE_DIR:${_external}>")
			LIST(APPEND _names "$<PATH:GET_STEM,$<TARGET_LINKER_FILE:${_external}>>")
		ENDFOREACH()
		_gem_pc_flags(_includes "-I" "$<LIST:TRANSFORM,$<REMOVE_DUPLICATES:$<LIST:REMOVE_ITEM,${_includes},${_system_includes}>>,REPLACE, ,\\\\ >")
		_gem_pc_flags(_libdirs "-L" "$<LIST:TRANSFORM,$<REMOVE_DUPLICATES:$<LIST:REMOVE_ITEM,${_libdirs},${_system_libdirs}>>,REPLACE, ,\\\\ >")
		_gem_pc_flags(_names "-l" "$<LIST:TRANSFORM,${_names},REPLACE,^lib,>")
		_gem_pc_flags(_definitions "-D" "${_own_COMPILE_DEFINITIONS}")
		_gem_pc_flags(_options "" "${_own_COMPILE_OPTIONS}")
		_gem_pc_flags(_link_options "" "${_own_LINK_OPTIONS}")
		LIST(TRANSFORM GEM_BUILDS_ON_${_lib} PREPEND "gemfony-" OUTPUT_VARIABLE _requires)
		LIST(JOIN _requires ", " _requires)
		IF(_requires)
			SET(_requires "Requires: ${_requires}\n")
		ENDIF()

		STRING(CONCAT _content "${_dirs}\n"
			"Name: ${_target}\n"
			"Description: ${GEM_DESCRIPTION_${_lib}}\n"
			"URL: https://github.com/gemfony/geneva-suite\n"
			"Version: ${GEM_VERSION_PACKAGE}\n"
			"${_requires}"
			"Cflags: ${CMAKE_CXX${CMAKE_CXX_STANDARD}_STANDARD_COMPILE_OPTION}${_options}${_definitions}"
			" -I\${includedir}${_includes}\n"
			"Libs: -L\${libdir} -l${_target}${_link_options}${_libdirs}${_names}\n")
		FILE(GENERATE OUTPUT ${PROJECT_BINARY_DIR}/pkgconfig/${_target}.pc CONTENT "${_content}" TARGET ${_target})
		INSTALL(FILES ${PROJECT_BINARY_DIR}/pkgconfig/${_target}.pc DESTINATION ${_destination})
	ENDFOREACH()
ENDFUNCTION()
