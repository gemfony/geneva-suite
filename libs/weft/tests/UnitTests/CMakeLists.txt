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

################################################################################
# The unit tests of weft, one per production feature. They link only weft, Boost.JSON and Catch2, not
# the rest of the libraries, so they also show that weft needs none of them.

GEM_ADD_CATCH2_TEST(GAllocationHookTests LIBRARY weft SIZE S)
GEM_ADD_CATCH2_TEST(GArchiveMalformedInputTests LIBRARY weft SIZE S)
GEM_ADD_CATCH2_TEST(GArchiveTypeCatalogueTests LIBRARY weft SIZE S)
GEM_ADD_CATCH2_TEST(GBinaryArchiveTests LIBRARY weft SIZE S)
GEM_ADD_CATCH2_TEST(GByteOrderTests LIBRARY weft SIZE S)
GEM_ADD_CATCH2_TEST(GJsonArchiveTests LIBRARY weft SIZE S)
# The case that needs a C locale with a decimal comma installed on the host is hidden in the
# executable and runs as an entry of its own: without such a locale Catch2 skips it and ends with 4,
# which CTest shows as "Not Run" rather than as a pass
GEM_REGISTER_TEST(GJsonArchiveTests_c-locale LIBRARY weft SIZE S
	COMMAND GJsonArchiveTests "[c-locale]"
	PROPERTIES SKIP_RETURN_CODE 4)
# One case of the registry tests registers and reads types on several threads
FIND_PACKAGE(Threads REQUIRED)
GEM_ADD_CATCH2_TEST(GPolymorphicRegistryTests LIBRARY weft SIZE S LIBRARIES Threads::Threads)
GEM_ADD_CATCH2_TEST(GUtf8Tests LIBRARY weft SIZE S)
GEM_ADD_CATCH2_TEST(GWeftErrorTests LIBRARY weft SIZE S)

GEM_AGGREGATE_TARGET( "tests-weft-unit" )
