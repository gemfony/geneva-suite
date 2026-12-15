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

# hap's test support: the statistics hap's tests compute over drawn numbers (GHapTestStatistics.hpp).
# Test code, header only: neither installed nor exported. It links hap's own closure only.
ADD_LIBRARY ( hap-test-support INTERFACE )
TARGET_INCLUDE_DIRECTORIES ( hap-test-support INTERFACE ${CMAKE_CURRENT_SOURCE_DIR} )
TARGET_LINK_LIBRARIES ( hap-test-support INTERFACE ${HAP_LIBNAME} ${COMMON_LIBNAME} )
