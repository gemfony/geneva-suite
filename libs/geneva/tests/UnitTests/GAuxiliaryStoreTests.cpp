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

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include "GTestIndividual3.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "courtier/GWireSerializationContext.hpp" // the wire scope + layout registry (scratch omission)
#include "geneva/genome/GAuxiliaryStore.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GBaseParChildPersonalityTraits.hpp"
#include "geneva/oa/GSwarmAlgorithm_PersonalityTraits.hpp"

using namespace Gem::Geneva::Genome;

namespace {

/** @brief A representative per-group EA-Gauss metadata record (POD). */
struct AuxGaussRecord {
    float sigma = 0.f;
    float adProb = 0.f;
    std::uint32_t counter = 0;
};

constexpr AuxKey KEY = 0x1234u;

} // namespace

/******************************************************************************/
TEST_CASE(
    "GAuxiliaryStore POD blocks: install / typed access / copy-independence / clear",
    "[aux]"
) {
    GAuxiliaryStore s;

    CHECK_FALSE(s.hasAux(KEY));
    s.installAuxBlock<AuxGaussRecord>(KEY, 3);
    REQUIRE(s.hasAux(KEY));

    auto recs = s.metaRecords<AuxGaussRecord>(KEY);
    REQUIRE(recs.size() == 3);
    CHECK(recs[0].sigma == 0.f); // zero-initialised
    CHECK(recs[0].counter == 0u);

    recs[1].sigma = 0.7f;
    recs[1].counter = 5;
    CHECK(s.metaRecords<AuxGaussRecord>(KEY)[1].sigma == 0.7f);
    CHECK(s.metaRecords<AuxGaussRecord>(KEY)[1].counter == 5u);

    // A copy is independent (deep byte copy)
    GAuxiliaryStore t(s);
    REQUIRE(t.hasAux(KEY));
    CHECK(t.metaRecords<AuxGaussRecord>(KEY)[1].sigma == 0.7f);
    t.metaRecords<AuxGaussRecord>(KEY)[1].sigma = 0.1f;
    CHECK(s.metaRecords<AuxGaussRecord>(KEY)[1].sigma == 0.7f); // s unaffected

    // clearScratch drops the blocks
    s.clearScratch();
    CHECK_FALSE(s.hasAux(KEY));
}

/******************************************************************************/
// The lookup of a POD block is checked in every build, not only in Debug builds: a release build
// would dereference the end iterator for a missing key.
TEST_CASE("GAuxiliaryStore POD blocks: a missing key or another POD type throws", "[aux]") {
    GAuxiliaryStore s;
    CHECK_THROWS_AS(s.metaRecords<AuxGaussRecord>(KEY), Gem::Common::gem_exception);

    s.installAuxBlock<AuxGaussRecord>(KEY, 3);
    CHECK_NOTHROW(s.metaRecords<AuxGaussRecord>(KEY));
    CHECK_THROWS_AS(s.metaRecords<std::uint8_t>(KEY), Gem::Common::gem_exception);
}

/******************************************************************************/
TEST_CASE(
    "Individual scratch: clone copies it; compare ignores it; resetPersonality drops it",
    "[aux]"
) {
    using Gem::Geneva::Individuals::GTestIndividual3;

    // The per-group POD adaption scratch is OA-owned and rides on the individual itself (in its
    // GAuxiliaryStore). Its clone-copies / compare-ignores / boundary-clears contract is therefore a
    // property of the individual.
    auto ind = std::make_unique<GTestIndividual3>();

    // A clone taken BEFORE installing scratch -> an identical-genome twin with no scratch.
    auto bare = ind->clone();
    REQUIRE_FALSE(bare->scratch().hasAux(KEY));

    // Install per-group metadata on the individual's scratch only.
    ind->scratch().installAuxBlock<AuxGaussRecord>(KEY, 2);
    ind->scratch().metaRecords<AuxGaussRecord>(KEY)[0].sigma = 1.5f;
    REQUIRE(ind->scratch().hasAux(KEY));

    // A clone taken AFTER installing copies the scratch, independently.
    auto twin = ind->clone();
    REQUIRE(twin->scratch().hasAux(KEY));
    CHECK(twin->scratch().metaRecords<AuxGaussRecord>(KEY)[0].sigma == 1.5f);
    twin->scratch().metaRecords<AuxGaussRecord>(KEY)[0].sigma = 9.f;
    CHECK(ind->scratch().metaRecords<AuxGaussRecord>(KEY)[0].sigma == 1.5f); // independent

    // compare() ignores the scratch: ind (with scratch) equals bare (without).
    CHECK_NOTHROW(ind->compare(
        *bare,
        Gem::Common::expectation::EQUALITY,
        Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
    ));

    // resetPersonality() drops the whole OA-owned scratch (personality + POD blocks).
    ind->resetPersonality();
    CHECK_FALSE(ind->scratch().hasAux(KEY));
}

/******************************************************************************/
// The scratch rides make_wire_omitted_ptr_member: serialized by value on a checkpoint/file, but omitted
// on the wire. Crucially, a wire load must leave the target's default (non-null) store in place rather
// than nulling scratch_ -- scratch() dereferences it unguarded, so nulling it would be a latent crash.
TEST_CASE(
    "Individual scratch: kept on a checkpoint and omitted on the wire (target keeps its default)",
    "[aux][wire]"
) {
    using Gem::Geneva::Individuals::GTestIndividual3;
    using mode = Gem::Common::serializationMode;
    namespace c2 = Gem::Courtier;

    auto withScratch = []() {
        auto ind = std::make_shared<GTestIndividual3>();
        ind->scratch().installAuxBlock<AuxGaussRecord>(KEY, 2);
        ind->scratch().metaRecords<AuxGaussRecord>(KEY)[0].sigma = 1.5f;
        REQUIRE(ind->scratch().hasAux(KEY));
        return ind;
    };

    // --- checkpoint / file (no wire scope): the scratch travels by value ---
    {
        auto original = withScratch();
        GTestIndividual3 restored;
        restored.fromString(original->toString(mode::GEM_BINARY), mode::GEM_BINARY);
        REQUIRE(restored.scratch().hasAux(KEY)); // scratch survived the checkpoint
        CHECK(restored.scratch().metaRecords<AuxGaussRecord>(KEY)[0].sigma == 1.5f);
    }

    // --- wire (an enabled scope on both ends): the scratch is omitted; the target keeps its own default
    //     (non-null, empty) store -- NOT null. scratch() below would crash if the omitted member had
    //     nulled scratch_, so this pins the non-null invariant the wire-omitted-ptr policy preserves. ---
    {
        auto original = withScratch();

        c2::GWireBlobRegistry send_reg;
        c2::GWireSerializationContext send_ctx;
        send_ctx.enabled = true;
        send_ctx.registry = &send_reg;
        std::string wire;
        {
            c2::GWireSerializationScope const scope(&send_ctx);
            wire = original->toString(
                mode::GEM_BINARY
            ); // first send: carries the layout, omits the scratch
        }

        c2::GWireBlobRegistry recv_reg;
        c2::GWireSerializationContext recv_ctx;
        recv_ctx.enabled = true;
        recv_ctx.registry = &recv_reg;
        GTestIndividual3 restored;
        {
            c2::GWireSerializationScope const scope(&recv_ctx);
            restored.fromString(wire, mode::GEM_BINARY);
        }
        CHECK_FALSE(
            restored.scratch().hasAux(KEY)
        ); // scratch omitted; restored keeps its empty default (no crash)
    }
}

/******************************************************************************/
// Loading an individual into a slot that already holds one (the children of an evolutionary algorithm are
// refilled from their parents every iteration) copies the OA scratch into the slot's existing store: the
// store, its POD blocks of equal keys and a personality of the same type keep their storage. Whatever the
// shapes, the loaded scratch equals the source's. The allocations are counted by replacing the global
// allocation functions in this executable.

namespace {
/// The allocations of this thread so far (counted while countingAllocations() is true)
std::size_t &allocationsCounted() {
    thread_local std::size_t n = 0;
    return n;
}
/// Whether this thread counts its allocations
bool &countingAllocations() {
    thread_local bool on = false;
    return on;
}

/** @brief A second POD record type, of another stride than AuxGaussRecord. */
struct AuxWideRecord {
    double a = 0.;
    double b = 0.;
    double c = 0.;
};

/**
 * @brief Installs @p n_blocks per-group blocks of AuxGaussRecord (keys KEY, KEY+1, ...) with values
 * derived from @p seed, and optionally a parent-child personality with @p seed as its parent id.
 */
void shapeStore(GAuxiliaryStore &s, std::size_t n_blocks, float seed, bool with_personality) {
    s.clearScratch();
    for(std::size_t k = 0; k < n_blocks; ++k) {
        const auto key = static_cast<AuxKey>(KEY + k);
        s.installAuxBlock<AuxGaussRecord>(key, 3);
        auto recs = s.metaRecords<AuxGaussRecord>(key);
        for(std::size_t r = 0; r < recs.size(); ++r) {
            recs[r].sigma = seed + static_cast<float>(k) + (0.1F * static_cast<float>(r));
            recs[r].counter = static_cast<std::uint32_t>(k + r);
        }
    }
    if(with_personality) {
        auto p =
            std::make_shared<Gem::Geneva::OptimizationAlgorithms::GBaseParChildPersonalityTraits>();
        p->setParentId(static_cast<std::size_t>(seed));
        s.personalityRef() = std::move(p);
    }
}

/** @brief Checks that two stores hold the same POD blocks (under @p keys) and equal personalities. */
void checkSameScratch(
    const GAuxiliaryStore &a,
    const GAuxiliaryStore &b,
    std::span<const AuxKey> keys
) {
    for(const AuxKey key : keys) {
        REQUIRE(a.hasAux(key) == b.hasAux(key));
        if(not a.hasAux(key)) {
            continue;
        }
        if(key == KEY + 100) {
            auto const ra = a.metaRecords<AuxWideRecord>(key);
            auto const rb = b.metaRecords<AuxWideRecord>(key);
            REQUIRE(ra.size() == rb.size());
            for(std::size_t r = 0; r < ra.size(); ++r) {
                CHECK(ra[r].a == rb[r].a);
                CHECK(ra[r].c == rb[r].c);
            }
            continue;
        }
        auto const ra = a.metaRecords<AuxGaussRecord>(key);
        auto const rb = b.metaRecords<AuxGaussRecord>(key);
        REQUIRE(ra.size() == rb.size());
        for(std::size_t r = 0; r < ra.size(); ++r) {
            CHECK(ra[r].sigma == rb[r].sigma);
            CHECK(ra[r].counter == rb[r].counter);
        }
    }
    CHECK(a.getNAdaptions() == b.getNAdaptions());
    REQUIRE((a.personalityRef() == nullptr) == (b.personalityRef() == nullptr));
    if(a.personalityRef()) {
        CHECK(a.personalityRef() != b.personalityRef()); // a copy, not shared
        CHECK_NOTHROW(a.personalityRef()->compare(
            *b.personalityRef(),
            Gem::Common::expectation::EQUALITY,
            Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
        ));
    }
}
} // namespace

// Kept out of line (gnu::noinline), as in the thread-pool tests: inlined, gcc pairs the malloc of
// operator new with operator delete and warns of a mismatched pair.
[[gnu::noinline]] void *operator new(std::size_t size) {
    if(countingAllocations()) {
        ++allocationsCounted();
    }
    // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
    if(void *p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc();
}
[[gnu::noinline]] void operator delete(void *p) noexcept {
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc)
}
[[gnu::noinline]] void operator delete(void *p, [[maybe_unused]] std::size_t size) noexcept {
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc)
}
// The nothrow forms belong to the same set: their memory is released by the operator delete above.
// The standard library allocates through them (std::stable_partition's temporary buffer), and a
// sanitizer's own nothrow operator new paired with the free() above is an alloc-dealloc mismatch.
[[gnu::noinline]] void *
operator new(std::size_t size, [[maybe_unused]] const std::nothrow_t &tag) noexcept {
    if(countingAllocations()) {
        ++allocationsCounted();
    }
    return std::malloc(size == 0 ? 1 : size); // NOLINT(cppcoreguidelines-no-malloc)
}
[[gnu::noinline]] void
operator delete(void *p, [[maybe_unused]] const std::nothrow_t &tag) noexcept {
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc)
}

TEST_CASE(
    "Individual scratch: a load into an existing store equals the source for any shapes",
    "[aux]"
) {
    using Gem::Geneva::Individuals::GTestIndividual3;
    using ParChild = Gem::Geneva::OptimizationAlgorithms::GBaseParChildPersonalityTraits;
    using Swarm = Gem::Geneva::OptimizationAlgorithms::GSwarmAlgorithm_PersonalityTraits;
    const std::vector<AuxKey> keys{KEY, KEY + 1, KEY + 2, KEY + 3, KEY + 100};

    // Each case: the source's shape, then the target's (number of blocks, personality)
    struct Shape {
        std::size_t n_blocks;
        bool personality;
    };
    const std::vector<std::pair<Shape, Shape>> cases{
        {{2, true}, {2, true}},   // equal keys, same personality type
        {{3, true}, {2, true}},   // more keys in the source
        {{1, false}, {3, true}},  // fewer keys, no personality in the source
        {{0, true}, {2, false}},  // empty source blocks, no personality in the target
        {{2, false}, {0, false}}, // empty target
    };
    for(auto const &[src_shape, dst_shape] : cases) {
        GTestIndividual3 src;
        GTestIndividual3 dst;
        shapeStore(src.scratch(), src_shape.n_blocks, 3.F, src_shape.personality);
        shapeStore(dst.scratch(), dst_shape.n_blocks, 7.F, dst_shape.personality);
        src.scratch().setNAdaptions(5);
        dst.load(src);
        checkSameScratch(src.scratch(), dst.scratch(), keys);
        // The target is a copy: changing it leaves the source alone
        if(src_shape.n_blocks > 0) {
            dst.scratch().metaRecords<AuxGaussRecord>(KEY)[0].sigma = -1.F;
            CHECK(src.scratch().metaRecords<AuxGaussRecord>(KEY)[0].sigma == 3.F);
        }
    }

    // Equal keys holding blocks of another stride, and a personality of another type
    {
        GTestIndividual3 src;
        GTestIndividual3 dst;
        src.scratch().installAuxBlock<AuxWideRecord>(KEY + 100, 2);
        src.scratch().metaRecords<AuxWideRecord>(KEY + 100)[1].c = 2.5;
        src.scratch().personalityRef() = std::make_shared<Swarm>();
        dst.scratch().installAuxBlock<AuxGaussRecord>(KEY + 100, 5);
        dst.scratch().personalityRef() = std::make_shared<ParChild>();
        dst.load(src);
        checkSameScratch(src.scratch(), dst.scratch(), keys);
        CHECK(dynamic_cast<Swarm *>(dst.scratch().personalityRef().get()) != nullptr);
    }
}

TEST_CASE("Individual scratch: a load into a same-shaped store keeps its storage", "[aux]") {
    using Gem::Geneva::Individuals::GTestIndividual3;

    // The number of allocations of a reload, for scratch of n_blocks POD blocks and a personality
    const auto reloadAllocations = [](std::size_t n_blocks) {
        GTestIndividual3 src;
        GTestIndividual3 dst;
        shapeStore(src.scratch(), n_blocks, 3.F, true);
        shapeStore(dst.scratch(), n_blocks, 7.F, true);
        dst.load(src); // shapes the target as a refilled child slot would be
        shapeStore(src.scratch(), n_blocks, 4.F, true);
        const auto *const store_before = &dst.scratch();
        const auto *const personality_before = dst.scratch().personalityRef().get();

        allocationsCounted() = 0;
        countingAllocations() = true;
        dst.load(src);
        countingAllocations() = false;

        CHECK(&dst.scratch() == store_before);                             // the store stays
        CHECK(dst.scratch().personalityRef().get() == personality_before); // the personality stays
        checkSameScratch(
            src.scratch(),
            dst.scratch(),
            std::vector<AuxKey>{KEY, KEY + 1, KEY + 2, KEY + 3}
        );
        return allocationsCounted();
    };

    // The reload allocates nothing for the scratch (not the store, a POD block or the personality
    // anew), so its count does not depend on its size
    CHECK(reloadAllocations(4) == reloadAllocations(1));
}

TEST_CASE("Swarm: a personal best is registered for less than a clone of the particle", "[aux]") {
    // The best is loaded from the particle in place, without the previous best: no clone of the
    // particle is made to register it, and no copy with the particle's personality, which would
    // deep-clone the previous personal best.
    using Gem::Geneva::Individuals::GTestIndividual3;
    using Swarm = Gem::Geneva::OptimizationAlgorithms::GSwarmAlgorithm_PersonalityTraits;

    GTestIndividual3 particle;
    shapeStore(particle.scratch(), 2, 3.F, false);
    particle.setPersonality(std::make_shared<Swarm>());
    particle.process();
    auto traits = particle.getPersonalityTraits<Swarm>();
    traits->registerPersonalBest(particle); // the first: a clone, there is no best yet
    REQUIRE(traits->getPersonalBest());
    const auto *const stored = traits->getPersonalBest().get();

    const auto allocationsOf = [](auto &&f) {
        allocationsCounted() = 0;
        countingAllocations() = true;
        f();
        countingAllocations() = false;
        return allocationsCounted();
    };
    const std::size_t clone = allocationsOf([&particle] {
        std::ignore = particle.clone<Gem::Geneva::Genome::GGenome>();
    });
    const std::size_t registration =
        allocationsOf([&traits, &particle] { traits->registerPersonalBest(particle); });
    CHECK(registration < clone);

    // The same result as before: the stored best equals the particle, without a personality
    const auto best = traits->getPersonalBest();
    CHECK(best.get() == stored); // loaded in place
    CHECK(best->getPersonality() == "PERSONALITY_NONE");
    CHECK(std::ranges::equal(best->internalDoubleValues(), particle.internalDoubleValues()));
    CHECK(std::ranges::equal(best->internalFloatValues(), particle.internalFloatValues()));
    CHECK(std::ranges::equal(best->internalInt32Values(), particle.internalInt32Values()));
    CHECK(std::ranges::equal(best->internalBoolValues(), particle.internalBoolValues()));
    CHECK(traits->getPersonalBestQuality() == particle.getFitnessTuple());
    CHECK(particle.getPersonalityTraits<Swarm>() == traits); // the particle keeps its personality
}
