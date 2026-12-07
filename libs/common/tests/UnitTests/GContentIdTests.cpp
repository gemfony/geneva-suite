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
 * @brief The tests of the content ids and their hasher. The ids name genomes in checkpoints and on
 * the wire, so the values of fixed inputs are pinned: a red means the hash changed, and checkpoints
 * or peers of another build no longer match.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_set>

#include "common/concurrency/GContentId.hpp"

using Gem::Common::Concurrency::GContentHasher128;
using Gem::Common::Concurrency::GContentId128;

/******************************************************************************/
TEST_CASE("GContentHasher128: the id of a fixed byte sequence is pinned", "[common][contentid]") {
    const GContentId128 empty = GContentHasher128{}.id();
    CHECK(empty.hi == 0xcbf29ce484222325ULL); // the FNV-1a offset basis
    CHECK(empty.lo == 0x55c5e55dfb685f30ULL);

    GContentHasher128 h;
    h.absorb(0x2a);
    h.value<std::uint32_t>(7);
    h.string("Geneva");
    CHECK(h.id().hi == 0xd678efaeedb26f54ULL);
    CHECK(h.id().lo == 0x567a74e7a8929183ULL);
}

/******************************************************************************/
TEST_CASE("GContentHasher128: a string is absorbed with its length", "[common][contentid]") {
    GContentHasher128 ab_c;
    ab_c.string("ab");
    ab_c.string("c");
    GContentHasher128 a_bc;
    a_bc.string("a");
    a_bc.string("bc");
    CHECK(ab_c.id() != a_bc.id());
}

/******************************************************************************/
TEST_CASE("GContentId128: ids that differ in one word hash differently", "[common][contentid]") {
    const std::hash<GContentId128> hash;
    const GContentId128 base{.hi = 17, .lo = 4};
    CHECK(hash(base) == hash(GContentId128{.hi = 17, .lo = 4}));
    CHECK(hash(base) != hash(GContentId128{.hi = 18, .lo = 4}));
    CHECK(hash(base) != hash(GContentId128{.hi = 17, .lo = 5}));
    CHECK(hash(base) != hash(GContentId128{.hi = 4, .lo = 17})); // the words are not symmetric

    std::unordered_set<GContentId128> const ids{base, GContentId128{.hi = 4, .lo = 17}};
    CHECK(ids.size() == 2);
    CHECK(ids.contains(GContentId128{.hi = 17, .lo = 4}));
}

/******************************************************************************/
TEST_CASE("GContentId128: ids are ordered by hi and then by lo", "[common][contentid]") {
    CHECK(GContentId128{.hi = 1, .lo = 9} < GContentId128{.hi = 2, .lo = 0});
    CHECK(GContentId128{.hi = 2, .lo = 0} < GContentId128{.hi = 2, .lo = 1});
    CHECK_FALSE(GContentId128{.hi = 2, .lo = 1} < GContentId128{.hi = 2, .lo = 1});

    std::map<GContentId128, int> ordered{
        {GContentId128{.hi = 2, .lo = 0}, 2},
        {GContentId128{.hi = 1, .lo = 9}, 1}
    };
    CHECK(ordered.begin()->second == 1);
}

/******************************************************************************/
