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

SET ( PROGFILES
	evaluator.py
)

# Copy the scripts to the build tree for easier testing
# CONFIGURE_FILE, not FILE(COPY): cmake then depends on the script, so an edited evaluator.py reaches
# the build tree at the next build instead of a stale copy from the last configure
FOREACH ( _file ${PROGFILES} )
	CONFIGURE_FILE ( ${_file} ${CMAKE_CURRENT_BINARY_DIR}/${_file} COPYONLY )
ENDFOREACH ()

INSTALL ( PROGRAMS ${PROGFILES} DESTINATION ${INSTALL_PREFIX_DATA}/examples/GExternalEvaluator/evaluator )
