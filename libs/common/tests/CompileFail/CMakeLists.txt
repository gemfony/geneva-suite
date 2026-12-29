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

# Mistakes in the use of common that must not compile, each with the message that names it
# (CMakeModules/GemCompileFailTest.cmake). The first comment of a file says what it guards.

GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-CheckWithoutMessage SOURCE CheckWithoutMessage.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "checkThat\\(\\): a check says what went wrong")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-CommandLineEnumWithoutNames SOURCE CommandLineEnumWithoutNames.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "on the command line is read by name: give it a name table")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-EnumNameTableNamesValueTwice SOURCE EnumNameTableNamesValueTwice.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "gem_enum_names\\(\\) names a value twice or uses a name twice")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-EnumNameTableUsesNameTwice SOURCE EnumNameTableUsesNameTwice.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "gem_enum_names\\(\\) names a value twice or uses a name twice")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-FileEnumWithoutNames SOURCE FileEnumWithoutNames.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "written by name: give it a name table.*read by name: give it a name table|read by name: give it a name table.*written by name: give it a name table")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-FileParameterOfChar SOURCE FileParameterOfChar.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "A char cannot be a parameter of a configuration file")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-PriorityQueueBestIsReadOnly SOURCE PriorityQueueBestIsReadOnly.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "setValue.* has type 'const GItem'|const GItem.* argument discards qualifiers")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-PriorityQueueIteratedItemIsReadOnly SOURCE PriorityQueueIteratedItemIsReadOnly.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "setValue.* has type 'const GItem'|const GItem.* argument discards qualifiers")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-RecordColumnOfUnknownType SOURCE RecordColumnOfUnknownType.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "This type cannot be a column of a stream")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-TemplateClassNameOfDouble SOURCE TemplateClassNameOfDouble.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "templateClassName: an argument is an integer or the address of a class_name")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-SharedSink SOURCE SharedSink.cpp
	LIBRARIES ${COMMON_LIBNAME}
	EXPECT "no viable conversion from '[^\n]*shared_ptr<|cannot convert '[^\n]*shared_ptr<")
