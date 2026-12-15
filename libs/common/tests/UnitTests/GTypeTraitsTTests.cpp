/********************************************************************************
 *
 * This file is part of the Geneva library collection. The following license
 * applies to this file:
 *
 * ------------------------------------------------------------------------------
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 * ------------------------------------------------------------------------------
 *
 * Note that other files in the Geneva library collection may use a different
 * license. Please see the licensing information in each file.
 *
 ********************************************************************************
 *
 * See the NOTICE file in the top-level directory of the Geneva library
 * collection for a list of contributors and copyright information.
 *
 ********************************************************************************/

/**
 * @file
 * @brief The tests of the concepts of GTypeTraitsT. The static_asserts below are the test: if a
 * concept changes its answer, this file no longer compiles.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <memory>
#include <string>

#include "common/GCommonInterfaceT.hpp"
#include "common/GTypeTraitsT.hpp"

using namespace Gem::Common;

namespace {

// ---------------------------------------------------------------------------
// Helper test types. The concepts of GTypeTraitsT.hpp are compile-time predicates; the static_asserts
// below are the test: if a value regresses, the file no longer compiles.

struct HasNothing {};

struct HasCommonInterface : public CommonInterfaceTag {};

struct DerivedFromCommonInterface : public HasCommonInterface {};

// The indicator is inherited privately by GCommonInterfaceT; the concept still sees it.
struct PrivateIndicator : private CommonInterfaceTag {};

// A class of the collection's own common interface.
class GCommonObj : public GCommonInterfaceT<GCommonObj> {};

static_assert(not CommonInterface<HasNothing>);
static_assert(CommonInterface<HasCommonInterface>);
static_assert(CommonInterface<DerivedFromCommonInterface>);
static_assert(CommonInterface<PrivateIndicator>);
static_assert(CommonInterface<GCommonObj>);
static_assert(not CommonInterface<int>);
static_assert(not CommonInterface<std::string>);
static_assert(not CommonInterface<std::shared_ptr<GCommonObj>>);

static_assert(Arithmetic<int>);
static_assert(Arithmetic<std::uint8_t>);
static_assert(Arithmetic<bool>);
static_assert(Arithmetic<double>);
static_assert(Arithmetic<float>);
static_assert(not Arithmetic<std::string>);
static_assert(not Arithmetic<int *>);
static_assert(not Arithmetic<HasNothing>);

} // namespace

// A runtime TEST_CASE gives Catch a hook, so the executable reports a non-empty test session.
TEST_CASE("GTypeTraitsT runtime checks", "[common][trait]") {
    CHECK(CommonInterface<GCommonObj>);
    CHECK_FALSE(CommonInterface<HasNothing>);
    CHECK(Arithmetic<double>);
    CHECK_FALSE(Arithmetic<std::string>);
}
