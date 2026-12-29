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

# Mistakes in the use of geneva that must not compile, each with the message that names it
# (CMakeModules/GemCompileFailTest.cmake). The first comment of a file says what it guards.

GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-AlgorithmSettingsCheckedThroughBase
	SOURCE AlgorithmSettingsCheckedThroughBase.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "'check' is a protected member|check\\(\\) const.* is protected within this context")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-ApplyConfigHookMisdeclared SOURCE ApplyConfigHookMisdeclared.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "static assertion failed[^\n]*hook applyConfig must be declared as[^\n]*static void applyConfig\\(<problem> &, const Config &\\)")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-BestIndividualOfAnotherType SOURCE BestIndividualOfAnotherType.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "derived_from<Result, Genome::GGenome>|GGenome[^ ]* is not a base of [^ ]*Result")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-BiGaussOnInt32Group SOURCE BiGaussOnInt32Group.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT ": biGauss\\(\\) is only available for floating point groups")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-AddBoolWithRange SOURCE AddBoolWithRange.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "'bool' does not satisfy 'RangedParameter'|satisfaction of [^\n]*RangedParameter<T>[^\n]*T = bool")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-AddOfUnsupportedType SOURCE AddOfUnsupportedType.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "'long' does not satisfy 'RangedParameter'|satisfaction of [^\n]*RangedParameter<T>[^\n]*T = long int")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-BoundsForBool SOURCE BoundsForBool.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "'bool' does not satisfy 'RangedParameter'|requires +RangedParameter<T> struct Gem::Geneva::Genome::Bounds")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-BoundsOfAnotherType SOURCE BoundsOfAnotherType.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "ParameterSpec<Gem::Geneva::Genome::Bounds<double>, float>' evaluated to false|satisfaction of [^\n]*ParameterSpec<S, T>[^\n]*S = Gem::Geneva::Genome::Bounds<double>; T = float")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-CountIsBool SOURCE CountIsBool.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "does not satisfy 'ParameterCount'|satisfaction of [^\n]*ParameterCount")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-CountIsFloatingPoint SOURCE CountIsFloatingPoint.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "does not satisfy 'integral'|is_integral_v<_Tp> \\[with _Tp = double\\]")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-ResultCountIsFloatingPoint SOURCE ResultCountIsFloatingPoint.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "call to deleted member function 'setNumberOfResults'|use of deleted function[^\n]*setNumberOfResults\\(auto:[0-9]+\\) \\[with auto:[0-9]+ = double[^\n]*\\]")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-EvaluateChangesParameter SOURCE EvaluateChangesParameter.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "non-virtual member function marked 'override' hides virtual member function[^\n]*\n[^\n]*evaluate\\(\\) override|GProblem::evaluate\\(\\)[^\n]* marked [^\n]*override[^\n]*, but does not override")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-FinalizeHookMisdeclared SOURCE FinalizeHookMisdeclared.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "static assertion failed[^\n]*hook finalize must be declared as[^\n]*static void finalize\\(const Config &\\)")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-FlipOnDoubleGroup SOURCE FlipOnDoubleGroup.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT ": flip\\(\\) is only available for integer / boolean groups")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-GaussOnInt32Group SOURCE GaussOnInt32Group.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT ": gauss\\(\\) is only available for floating point groups")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-Int32GaussOnDoubleGroup SOURCE Int32GaussOnDoubleGroup.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT ": int32Gauss\\(\\) is only available for int32 groups")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-OAManifestOfAlgorithm SOURCE OAManifestOfAlgorithm.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "oaManifest\\(\\): factory_type must derive from GOAFactoryT")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-ProblemMemberNotSerializable SOURCE ProblemMemberNotSerializable.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "static assertion failed[^\n]*GIArchiveT: type is neither a supported")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-ProblemWithoutClassName SOURCE ProblemWithoutClassName.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "static assertion failed[^\n]*declares a class_name of its own")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-ProblemWithoutDefaultConstructor
	SOURCE ProblemWithoutDefaultConstructor.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "static assertion failed[^\n]*a class registered for archives needs a default constructor")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-ProblemWithoutMemberList SOURCE ProblemWithoutMemberList.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "static assertion failed[^\n]*static constexpr bool genome_only = true; if the genome is all its state")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-SharedPersonality SOURCE SharedPersonality.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "no viable conversion from '[^\n]*shared_ptr<|cannot convert '[^\n]*shared_ptr<")
GEM_ADD_COMPILE_FAIL_TEST(NAME CompileFail-PolicyIsReadOnly SOURCE PolicyIsReadOnly.cpp
	LIBRARIES ${GENEVA_LIBNAME}
	EXPECT "'clearConstraints' has type '[^\n]*const [^\n]*GProblemPolicy'|const [^\n]*GProblemPolicy'[^\n]* as 'this' argument discards qualifiers")
