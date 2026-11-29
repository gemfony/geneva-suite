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

# geneva-optimize: Geneva's generic optimizer, installed as <prefix>/bin/geneva-optimize. No
# problem is compiled in; it loads one with --individual, either a module of the user's or, by
# its plain name, a module shipped with Geneva (GExternalEvaluatorIndividual: the problem is an
# external program). ENABLE_EXPORTS so that a module loaded RTLD_GLOBAL resolves against the
# program's own symbols (one archive registry, one set of Geneva's singletons).
ADD_EXECUTABLE ( geneva-optimize GenevaOptimize.cpp )
SET_TARGET_PROPERTIES ( geneva-optimize PROPERTIES ENABLE_EXPORTS TRUE )
TARGET_LINK_LIBRARIES ( geneva-optimize ${GENEVA_LIBNAME} ${Boost_LIBRARIES} )

INSTALL ( TARGETS geneva-optimize DESTINATION ${INSTALL_PREFIX_DATA}/bin )
