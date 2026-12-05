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

# Load-from-disk model: the multi-criterion problem is a runtime-loadable module optimized by the generic
# optimizer geneva-optimize (libs/geneva/apps) via --individual, not by a bespoke main.
GENEVA_DECLARE_MODULE(GMultiCriterionParabolaIndividual
	MODE    load
	SOURCES GMultiCriterionParabolaIndividual.cpp
	GLUE    GMultiCriterionParabolaIndividualModule.cpp)

# This problem exposes several conflicting evaluation criteria, so it must be optimized with a Pareto
# sorting scheme -- the generic optimizer's default EA config uses single-objective selection, which would
# drive only the first criterion. Because this example ships only a loadable module (it has no bespoke
# executable), the standard GEM_MATERIALIZE_CONFIGS -- which runs a LOCAL executable -- does not fit;
# instead the generic optimizer itself materializes the run-directory configs from its code defaults, and
# the shipped config-overrides.json overlays the Pareto sorting_mode onto GEvolutionaryAlgorithm.json.
# (Kept inline rather than generalized into the shared macro until a second collapsed example needs it.)
SET(_mc_cfg_dir ${CMAKE_CURRENT_BINARY_DIR}/config)
SET(_mc_overrides ${CMAKE_CURRENT_SOURCE_DIR}/config/config-overrides.json)
FILE(MAKE_DIRECTORY ${_mc_cfg_dir})
SET_PROPERTY(GLOBAL APPEND PROPERTY GEM_GENERATED_CONFIG_PATHS ${_mc_cfg_dir})
# The materialization runs the freshly built generic optimizer against the freshly built module, and runs
# again whenever either changes: the module links none of the Geneva libraries, so a change of the keys
# the optimizer writes does not rebuild it, and a materialization tied to the module's build alone would
# leave a configuration with keys the optimizer no longer reads.
SET(_mc_stamp ${CMAKE_CURRENT_BINARY_DIR}/config-materialized.stamp)
SET(_mc_depends geneva-optimize GMultiCriterionParabolaIndividual ${_mc_overrides})
IF(TARGET GConfigOverlay)
	LIST(APPEND _mc_depends GConfigOverlay)
ENDIF()
# Both runs are routed through GemRunQuiet.cmake, like the shared macro's: their runtime output is
# captured to log files in this build directory and replayed only on failure.
ADD_CUSTOM_COMMAND(OUTPUT ${_mc_stamp}
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${_mc_cfg_dir}
	COMMAND ${CMAKE_COMMAND} -E make_directory ${_mc_cfg_dir}
	COMMAND ${CMAKE_COMMAND}
		"-DRQ_CMD=$<TARGET_FILE:geneva-optimize>|--individual|$<TARGET_FILE:GMultiCriterionParabolaIndividual>|--update_configs"
		"-DRQ_WD=${CMAKE_CURRENT_BINARY_DIR}"
		"-DRQ_LOG=${CMAKE_CURRENT_BINARY_DIR}/config-materialization.log"
		"-DRQ_DESC=Config materialization for GMultiCriterionParabolaIndividual"
		-P ${GEM_RUN_QUIET_SCRIPT}
	COMMAND ${CMAKE_COMMAND}
		"-DRQ_CMD=$<TARGET_FILE:GConfigOverlay>|${_mc_cfg_dir}|${_mc_overrides}"
		"-DRQ_WD=${CMAKE_CURRENT_BINARY_DIR}"
		"-DRQ_LOG=${CMAKE_CURRENT_BINARY_DIR}/config-overlay.log"
		"-DRQ_DESC=Config-override overlay for GMultiCriterionParabolaIndividual"
		-P ${GEM_RUN_QUIET_SCRIPT}
	COMMAND ${CMAKE_COMMAND} -E touch ${_mc_stamp}
	DEPENDS ${_mc_depends}
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMENT "Materializing GMultiCriterionParabola configs (Pareto sorting_mode)"
	VERBATIM)
ADD_CUSTOM_TARGET(GMultiCriterionParabolaConfigs ALL DEPENDS ${_mc_stamp})

# End-to-end test on the materialized configuration (whose overlay selects the Pareto sorting scheme
# this problem needs): the stall criterion halts the run in well under a second.
# The result is checked: one of 3 runs ends with a best result of at most 1e-2 (its first criterion,
# a parabola with its minimum 0).
GEM_ADD_BEST_OF_TEST(NAME GMultiCriterionParabola ATTEMPTS 3 BEST_BELOW 1e-2
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMAND $<TARGET_FILE:geneva-optimize> --individual $<TARGET_FILE:GMultiCriterionParabolaIndividual>)
SET_TESTS_PROPERTIES(GMultiCriterionParabola PROPERTIES LABELS "geneva;example" TIMEOUT 120)
GEM_TEST_SIZE(GMultiCriterionParabola S)

INSTALL ( TARGETS GMultiCriterionParabolaIndividual DESTINATION ${INSTALL_PREFIX_DATA}/examples/GMultiCriterionParabola )
INSTALL ( DIRECTORY ${_mc_cfg_dir}/ DESTINATION ${INSTALL_PREFIX_DATA}/examples/GMultiCriterionParabola/config )
