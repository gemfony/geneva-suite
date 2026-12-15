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

# Mistakes in the use of weft that must not compile, each with the message that names it
# (CMakeModules/GemCompileFailTest.cmake). The first comment of a file says what it guards.

GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-ArchivableWithoutDefaultConstructor
	SOURCE ArchivableWithoutDefaultConstructor.cpp
	LIBRARIES ${WEFT_LIBNAME}
	EXPECT "static assertion failed[^\n]*a class registered for archives needs a default constructor")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-BaseObjectOfNonBase SOURCE BaseObjectOfNonBase.cpp
	LIBRARIES ${WEFT_LIBNAME}
	EXPECT "baseObject<base_type>\\(d\\): base_type must be a base of decltype\\(d\\)")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-PointerOutsideHierarchy SOURCE PointerOutsideHierarchy.cpp
	LIBRARIES ${WEFT_LIBNAME}
	EXPECT "GOArchiveT: a smart pointer to a polymorphic type that is not final is archived only inside a registered hierarchy")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-InputPointerOutsideHierarchy
	SOURCE InputPointerOutsideHierarchy.cpp
	LIBRARIES ${WEFT_LIBNAME}
	EXPECT "GIArchiveT: a smart pointer to a polymorphic type that is not final is archived only inside a registered hierarchy")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-OutputOfTypeWithoutSerialize
	SOURCE OutputOfTypeWithoutSerialize.cpp
	LIBRARIES ${WEFT_LIBNAME}
	EXPECT "GOArchiveT: type is neither[^\n]*reachable via Weft::GAccess")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-InputOfTypeWithoutSerialize
	SOURCE InputOfTypeWithoutSerialize.cpp
	LIBRARIES ${WEFT_LIBNAME}
	EXPECT "GIArchiveT: type is neither[^\n]*reachable via Weft::GAccess")
