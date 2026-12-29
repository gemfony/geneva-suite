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
# GEM_COLLECT_TARGETS(<variable> <directory>): sets <variable> to every target defined in <directory>, a
# source directory of the build, and in the directories added below it.
#
################################################################################

FUNCTION(GEM_COLLECT_TARGETS _out _dir)
	GET_PROPERTY(_found DIRECTORY "${_dir}" PROPERTY BUILDSYSTEM_TARGETS)
	GET_PROPERTY(_subdirs DIRECTORY "${_dir}" PROPERTY SUBDIRECTORIES)
	FOREACH(_sub IN LISTS _subdirs)
		GEM_COLLECT_TARGETS(_below "${_sub}")
		LIST(APPEND _found ${_below})
	ENDFOREACH()
	SET(${_out} ${_found} PARENT_SCOPE)
ENDFUNCTION()
