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
# Build-time config materialization (GEM_MATERIALIZE_CONFIGS). The function
# body lives in this shared, installable module so the SAME mechanism is
# available to an out-of-tree project that consumes an installed Geneva via
# find_package(Geneva) -- GenevaConfig.cmake includes it, exactly like the
# individual-packaging helpers in GenevaIndividualModule.cmake. It expects
# GemRunQuiet.cmake to sit next to this file (both in-tree in CMakeModules/
# and in the installed package directory).
#
################################################################################

###############################################################################
# GEM_MATERIALIZE_CONFIGS(<target> <install-config-dest>)
#
# Wires a config-owning binary so its configuration directory is MATERIALIZED FROM CODE at build time
# rather than copied from a hand-maintained set of shipped files. After <target> is built it is run once
# with --update_configs, which (re)creates its configuration files from the code's registered defaults
# into <build-dir>/config; that directory's intentional overrides (config/config-overrides.json in the
# source tree, if present) are then overlaid onto them via the GConfigOverlay helper. The materialized
# directory is installed to <install-config-dest> (pass an empty string to skip installation).
#
# Any extra arguments after <install-dest> are passed to the binary before --update_configs (e.g. a
# module loader's "--individual <module.so>"); if such an argument references another target via a
# $<TARGET_FILE:...> genex, make <target> depend on it so it is built first.
#
# It MUST be called from the same CMakeLists.txt that defines <target>, because a POST_BUILD command may
# only be attached to a target in the current directory.
#
# The binaries run here emit their normal runtime output (GLogger notes about created config files
# etc.); to keep that from interleaving with the build output, each run is routed through the
# GemRunQuiet.cmake helper, which captures stdout+stderr to a log file in the target's build
# directory and replays it only if the run fails.
SET(GEM_RUN_QUIET_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/GemRunQuiet.cmake)
FUNCTION(GEM_MATERIALIZE_CONFIGS _target _install_dest)
	SET(_extra_args ${ARGN})
	SET(_cfg_dir ${CMAKE_CURRENT_BINARY_DIR}/config)
	SET(_overrides ${CMAKE_CURRENT_SOURCE_DIR}/config/config-overrides.json)

	# Ensure the directory exists at configure time so the INSTALL(DIRECTORY) rule below is valid; the
	# POST_BUILD step (re)populates it from code.
	FILE(MAKE_DIRECTORY ${_cfg_dir})
	# The build writes this directory: the tests' fixture keeps it (GemRemoveRunConfig.cmake).
	SET_PROPERTY(GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS ${_cfg_dir})

	# The overlay helper must exist before this target's POST_BUILD step runs it.
	IF(TARGET GConfigOverlay)
		ADD_DEPENDENCIES(${_target} GConfigOverlay)
	ENDIF()

	# POST_BUILD: (re)materialize the config directory from the code defaults. Running the freshly built
	# binary with --update_configs creates any missing config from defaults and rewrites it canonically.
	# The run's output goes to config-materialization.log (replayed only on failure).
	SET(_mat_cmd "$<TARGET_FILE:${_target}>")
	FOREACH(_mat_arg IN LISTS _extra_args)
		STRING(APPEND _mat_cmd "|${_mat_arg}")
	ENDFOREACH()
	STRING(APPEND _mat_cmd "|--update_configs")
	ADD_CUSTOM_COMMAND(TARGET ${_target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E rm -rf ${_cfg_dir}
			COMMAND ${CMAKE_COMMAND} -E make_directory ${_cfg_dir}
			COMMAND ${CMAKE_COMMAND}
				"-DRQ_CMD=${_mat_cmd}"
				"-DRQ_WD=${CMAKE_CURRENT_BINARY_DIR}"
				"-DRQ_LOG=${CMAKE_CURRENT_BINARY_DIR}/config-materialization.log"
				"-DRQ_DESC=Config materialization for ${_target}"
				-P ${GEM_RUN_QUIET_SCRIPT}
			WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
			COMMENT "Materializing ${_target} configuration from code defaults"
			VERBATIM)

	# Overlay this directory's intentional overrides, if it ships a fragment.
	IF(EXISTS ${_overrides})
		ADD_CUSTOM_COMMAND(TARGET ${_target} POST_BUILD
				COMMAND ${CMAKE_COMMAND}
					"-DRQ_CMD=$<TARGET_FILE:GConfigOverlay>|${_cfg_dir}|${_overrides}"
					"-DRQ_WD=${CMAKE_CURRENT_BINARY_DIR}"
					"-DRQ_LOG=${CMAKE_CURRENT_BINARY_DIR}/config-overlay.log"
					"-DRQ_DESC=Config-override overlay for ${_target}"
					-P ${GEM_RUN_QUIET_SCRIPT}
				COMMENT "Overlaying ${_target} configuration overrides"
				VERBATIM)
	ENDIF()

	# Install the materialized directory's contents into <install-config-dest>.
	IF(NOT "${_install_dest}" STREQUAL "")
		INSTALL(DIRECTORY ${_cfg_dir}/ DESTINATION ${_install_dest})
	ENDIF()
ENDFUNCTION()

###############################################################################
# GEM_MATERIALIZE_CONFIG_VARIANT(<target> <directory> <overrides> [INSTALL <install-dest>]
#                                [LINK <entry>...])
#
# A second configuration of a program whose configuration GEM_MATERIALIZE_CONFIGS materializes, for
# a run of the program with other settings in a directory of its own (e.g. the run an external
# post-optimizer starts: its template directory). After <target> is built, the materialized
# directory <build-dir>/config is copied to <directory>/config, and the overrides of <overrides> (a
# file in the form of config-overrides.json) are overlaid onto the copy. Each LINK entry becomes a
# symbolic link <directory>/<entry> to ../<entry>: an entry beside the program (a data directory, a
# module), reached from <directory>, which lies beside the program as well. With INSTALL,
# <directory> is installed to <install-dest>, its links as links.
#
# Call it after GEM_MATERIALIZE_CONFIGS and after every other POST_BUILD step that adds to the
# configuration, in the same CMakeLists.txt: POST_BUILD steps run in the order they are added.
FUNCTION(GEM_MATERIALIZE_CONFIG_VARIANT _target _dir _overrides)
	CMAKE_PARSE_ARGUMENTS(_v "" "INSTALL" "LINK" ${ARGN})
	SET(_cfg_dir ${_dir}/config)

	FILE(MAKE_DIRECTORY ${_cfg_dir})
	# The build writes this directory: the tests' fixture keeps it (GemRemoveRunConfig.cmake).
	SET_PROPERTY(GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS ${_cfg_dir})

	SET(_links "")
	FOREACH(_entry IN LISTS _v_LINK)
		LIST(APPEND _links
			COMMAND ${CMAKE_COMMAND} -E rm -f ${_dir}/${_entry}
			COMMAND ${CMAKE_COMMAND} -E create_symlink ../${_entry} ${_dir}/${_entry})
	ENDFOREACH()
	ADD_CUSTOM_COMMAND(TARGET ${_target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E rm -rf ${_cfg_dir}
			COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_BINARY_DIR}/config ${_cfg_dir}
			COMMAND ${CMAKE_COMMAND}
				"-DRQ_CMD=$<TARGET_FILE:GConfigOverlay>|${_cfg_dir}|${_overrides}"
				"-DRQ_WD=${CMAKE_CURRENT_BINARY_DIR}"
				"-DRQ_LOG=${CMAKE_CURRENT_BINARY_DIR}/config-variant-overlay.log"
				"-DRQ_DESC=Config-override overlay of ${_dir} for ${_target}"
				-P ${GEM_RUN_QUIET_SCRIPT}
			${_links}
			COMMENT "Materializing the configuration of ${_dir} for ${_target}"
			VERBATIM)

	IF(_v_INSTALL)
		INSTALL(DIRECTORY ${_dir}/ DESTINATION ${_v_INSTALL})
	ENDIF()
ENDFUNCTION()
