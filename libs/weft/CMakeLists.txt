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
# Orchestrator for Weft, the standalone serialization engine and foundation layer
# of the Geneva library collection. Weft depends on nothing from Geneva (common
# depends on Weft, not the other way round); externally it links only Boost.JSON
# (Boost.Core, Boost.Locale's utf.hpp and Boost.System it uses header-only), so it can be reused in other
# projects.
#
# Layout:
#   weft/include/weft/                 public headers (install layout 1:1)
#     GWeft.hpp                          umbrella header + library identity/version
#     GArchive.hpp                       CRTP codec dispatch bases + serialize contract
#     GBinaryArchive.hpp                 compact little-endian binary value codec
#     GByteOrder.hpp                     numbers in little-endian byte order
#     GJsonArchive.hpp                   human-readable JSON value codec (Boost.JSON)
#     GPolymorphicRegistryT.hpp          the registry of the polymorphic types of a hierarchy
#     GArchivePolymorphic.hpp            archiving pointers to a hierarchy, GEM_REGISTER_ARCHIVABLE
#     GTemplateInstance.hpp              whether a type is a specialization of a class template
#     GUtf8.hpp                          whether a text is valid UTF-8
#     GWeftError.hpp                     dependency-free error facility
#   weft/src/GWeft.cpp                 the library version
#   weft/src/GJsonArchive.cpp          a long double as hex text (no exact std::to_chars), a text
#                                      that is no UTF-8
#   weft/tests/                        UnitTests (Catch2) and CompileFail checks
#   weft/examples/                     standalone usage examples, each also a test
#
# Tests / examples gated on the top-level options. The "weft-all" aggregate is
# picked up by gemfony-build-all at top level.
################################################################################

ADD_SUBDIRECTORY ( include/weft )
ADD_SUBDIRECTORY ( src )

IF ( GEM_BUILD_TESTS )
	ADD_SUBDIRECTORY ( tests )
ENDIF ()

IF ( GEM_BUILD_EXAMPLES )
	ADD_SUBDIRECTORY ( examples )
ENDIF ()

# Per-library Doxygen target (doc-weft).
ADD_SUBDIRECTORY ( doc )

# weft, its programs and the libraries they are built with link of the collection only weft and what it
# builds on.
IF ( GEM_BUILD_TESTS )
	gem_check_link_closure ( WeftProgramsLinkOnlyWeft LIBRARY weft DIRECTORIES src tests examples )
ENDIF ()

GEM_AGGREGATE_TARGET( "weft-all" )
