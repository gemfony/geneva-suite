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

# Short programs that measure what the consumers and the serialization cost. Each is a test of its own
# that runs in a second or a few and fails when what it measures did not work (a run that did not
# search, an item that was lost, a round trip that changed the object); run by hand with other
# options, they measure (their READMEs say how).
ADD_SUBDIRECTORY ( GConsumerOverhead )
ADD_SUBDIRECTORY ( GConsumerSanityChecks )
ADD_SUBDIRECTORY ( GSerializationOverhead )

GEM_AGGREGATE_TARGET( "tests-geneva-performance" )
