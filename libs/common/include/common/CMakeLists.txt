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
# GGlobalDefines.hpp is generated from GGlobalDefines.hpp.in into the build tree, with the minimum
# Boost version of CMakeModules/GemRequirements.cmake; the Geneva version is written in the
# template (see the comments there for the encoding rules). It is installed with the other headers.
#
CONFIGURE_FILE(GGlobalDefines.hpp.in ${GEM_COMMON_GENERATED_INCLUDES}/common/GGlobalDefines.hpp @ONLY)
INSTALL(FILES ${GEM_COMMON_GENERATED_INCLUDES}/common/GGlobalDefines.hpp
	DESTINATION ${INSTALL_PREFIX_INCLUDES}/common)

# The IDE's header target (a workaround for a CLion problem, CPP270 in the JetBrains issue tracker):
# every header below this directory, found again whenever one is added or removed.
FILE(GLOB_RECURSE COMMONINCLUDES CONFIGURE_DEPENDS "*.hpp" "*.cuh")
ADD_CUSTOM_TARGET(CLION_ALL_COMMON_HEADERS SOURCES ${COMMONINCLUDES})

# Directory install: ship the whole header tree (Inv 19), so the installed interface is
# self-contained and cannot drift.
INSTALL ( DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/ DESTINATION ${INSTALL_PREFIX_INCLUDES}/common
	FILES_MATCHING PATTERN "*.hpp" )
