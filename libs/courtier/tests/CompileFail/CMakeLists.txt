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

# Mistakes in the use of courtier that must not compile, each with the message that names it
# (CMakeModules/GemCompileFailTest.cmake). The first comment of a file says what it guards.

GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-LauncherOfNonProcessableItem SOURCE LauncherOfNonProcessableItem.cpp
	LIBRARIES ${COURTIER_LIBNAME}
	EXPECT "derived_from<Slice, GProcessable>|derived_from<processable_type, Gem::Courtier::GProcessable>[^\n]*processable_type = Slice")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-SharedPostProcessor SOURCE SharedPostProcessor.cpp
	LIBRARIES ${COURTIER_LIBNAME}
	EXPECT "no viable conversion from '[^\n]*shared_ptr<|cannot convert '[^\n]*shared_ptr<")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-SharedMarshaller SOURCE SharedMarshaller.cpp
	LIBRARIES ${COURTIER_LIBNAME}
	EXPECT "no matching (constructor|function)[^\n]*GBatchConsumerT")
