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

# What happens around a run: post-processing, monitors, chained algorithms and an optimization of an
# algorithm's settings. The order of reading is in README.

ADD_SUBDIRECTORY( post-processing )
ADD_SUBDIRECTORY( external-post-optimization )
ADD_SUBDIRECTORY( monitors )
ADD_SUBDIRECTORY( algorithm-chaining )
ADD_SUBDIRECTORY( parameter-errors )
ADD_SUBDIRECTORY( meta-optimizer )
ADD_SUBDIRECTORY( parent-child-algorithm )
