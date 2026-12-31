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
 * @brief The flat genome and what is built on it, in this order: the builder and the shared layout
 * (its content id, which the send-once wire trusts), the value readers and writers per channel and
 * activity mode, the serialization of layouts and individuals in both codecs, the in-place
 * reconciliation of networked returns, the wire send-once form (blobs, interning, eviction, over a
 * real websocket loopback), the runtime modules and the refusals of the loader, the factories with
 * their processors, the archive of the best individuals and the genome's settings. Each part opens
 * with a comment on what it guards; a red names the part whose contract broke.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <any>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <sstream>

#include "courtier/consumers/GMPIConsumerConfig.hpp"

#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GSerializableFunctionObjectT.hpp"
#include "common/GSettings.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/GWireSerializationContext.hpp" // layout send-once: wire context + registry
#include "courtier/consumers/GStdThreadConsumerT.hpp"
#include "courtier/consumers/GWebsocketConsumerT.hpp"
#include "courtier/transport/GWebsocketTransportT.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GMarshallerModule.hpp" // marshallerManifest / GMarshallerProviderPtr / the marshaller store
#include "geneva/GModuleLoader.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GConstraint.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeFixedSizePriorityQueue.hpp"
#include "geneva/genome/GGenomeLayout.hpp"
#include "geneva/genome/GGenomeLayoutSerialization.hpp" // ChannelLayout (de)serialisation (layout interning)
#include "geneva/genome/GGenomeMarshallerT.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"
#include "geneva/genome/GIndividualFile.hpp"
#include "geneva/genome/GIndividualModule.hpp" // individualManifest
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp" // oaFactoryStore / registerOptimizationAlgorithm -- the one OA seam
#include "geneva/oa/GOAModule.hpp" // oaManifest -- the module half of that seam
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"
#include "geneva/oa/GPostProcessorT.hpp"
#include "hap/GRandomFactory.hpp"
#include "hap/GRandomT.hpp"
#include "oa/GAdaptionConfigInternals.hpp" // library-private: what an algorithm does with its configuration
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (the test processors)
#include "weft/GBinaryArchive.hpp"      // the binary codec of the individual round trips
#include "weft/GJsonArchive.hpp"        // the JSON codec of the individual round trips
#include <atomic>
#include <chrono>
#include <thread>
#include <tuple>

// The consumer catalogue of GGenome and its modules
#include "courtier/GLauncherT.hpp"
#include "geneva/GOptimizationDescription.hpp"

#include "GOptimizationAlgorithmBaseTestAccess.hpp"

using Gem::Tests::populationOf;

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;
using Gem::Common::GContributionContext;
using Gem::Common::GContributionHandler;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace Gem::Tests {

/******************************************************************************/
// A compile-time guard: GGenomeT's generated empty localMembers_() is gated on the
// public `genome_only` marker. A tagged genome-only leaf resolves a viable localMembers_();
// an UNtagged leaf that also declares no own localMembers_() has NONE -- GGenomeT's default is
// constrained out and the GReflectiveInterfaceBaseT fallback is =deleted -- so GReflectiveInterfaceAccess::members()
// is ill-formed and the class cannot compile. This pins the guard so a stateful leaf can never silently
// drop its state. The unmarked probe is only ever named in an unevaluated context, so its
// virtuals / vtable are never instantiated and it never hard-errors here.
namespace {
struct FlatTaggedProbe : public GGenomeT<FlatTaggedProbe> {
    static constexpr bool genome_only = true; // opts into the generated empty member list
};
struct FlatTaggedOlderFormProbe : public GGenomeT<FlatTaggedOlderFormProbe> {
    using genome_only = void; // the older spelling of the marker, which GGenomeT still accepts
};
struct FlatUntaggedProbe
  : public GGenomeT<FlatUntaggedProbe> {}; // no marker AND no own localMembers_()
static_assert(
    Gem::Common::GReflectiveInterfaceAccess::HAS_MEMBERS<FlatTaggedProbe>,
    "a marked genome-only leaf must resolve GGenomeT's generated empty member list"
);
static_assert(
    Gem::Common::GReflectiveInterfaceAccess::HAS_MEMBERS<FlatTaggedOlderFormProbe>,
    "a leaf marked in the older form must resolve GGenomeT's generated empty member list"
);
static_assert(
    !Gem::Common::GReflectiveInterfaceAccess::HAS_MEMBERS<FlatUntaggedProbe>,
    "an unmarked leaf with no own localMembers_() must NOT resolve a member list (guard rotted)"
);
} // namespace

/******************************************************************************/
/**
 * A minimal flat individual: a sphere over n constrained doubles sharing one Gauss adaptor. It
 * demonstrates the intended authoring effort -- a constructor that builds the genome, a
 * evaluate(), and the serialize hook; clone/load/compare come from the CRTP base +
 * GGenome.
 */
class GSphere : public GGenomeT<GSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "Sphere";

    GSphere() {
        buildGenome(5);
    }
    explicit GSphere(std::size_t n) {
        buildGenome(n);
    }

    /** @brief The OA-owned Gauss adaption config for this genome's double group(s). */
    [[nodiscard]] OA::GAdaptionConfig getAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        for(std::size_t i = 0; i < cfg.doubleGroups().size(); i++) {
            cfg.groupDouble(i).gauss(
                {.sigma = 0.5,
                 .sigma_sigma = 0.8,
                 .min_sigma = 1e-3,
                 .max_sigma = 2.,
                 .adaption_probability = 1.}
            );
        }
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }

private:
    void buildGenome(std::size_t n) {
        GGenomeBuilder b;
        b.add<double>(n, Genome::Bounds{-10., 10.})
            .init(1.0); // structure only; the adaptor lives on the OA config
        this->setGenome(b.build());
    }
};

/******************************************************************************/
/**
 * A config-driven flat individual: the same sphere, but its genome is built by the generic
 * GIndividualFactoryT from a Config that the factory reads from a configuration file. The default
 * constructor leaves the genome empty -- the factory installs it via setGenome() in configureProduct_.
 */
class GFactorySphere : public GGenomeT<GFactorySphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GFactorySphere";

    GFactorySphere() = default; // the factory installs the genome

    /** @brief The configurable values read from the config file */
    struct Config {
        std::size_t par_dim = 5;
        double min = -10.;
        double max = 10.;

        /**
         * @brief The keys of the configuration file, each bound to its member (common/GSettings.hpp)
         * @return The description
         */
        static auto keys() {
            using Gem::Common::setting;
            return std::make_tuple(
                setting("par_dim", &Config::par_dim, "Number of parameters"),
                setting("min", &Config::min, "Lower bound"),
                setting("max", &Config::max, "Upper bound")
            );
        }
    };

    /** @brief Builds the value arrays + the shared, immutable layout from the parsed config */
    static Genome::GGenomeData buildGenome(const Config &c) {
        GGenomeBuilder b;
        b.add<double>(
            c.par_dim,
            Genome::Bounds{c.min, c.max}
        ); // structure only; the adaptor lives on the OA config
        return b.build();
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }
};

} // namespace Gem::Tests

using Gem::Tests::GFactorySphere;
using Gem::Tests::GSphere;

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent test inspecting a single built layout+adaptor from several angles (structure fields, adaptor config, per-element bounds)
TEST_CASE("GGenomeBuilder produces the expected shared layout", "[flat]") {
    GGenomeBuilder b;
    b.add<double>(5, Genome::Bounds{-10., 10.})
        .init(1.0); // structure only -- adaptors are authored on the OA config
    Genome::GGenomeData const g = b.build();

    REQUIRE(g.layout());
    const ChannelLayout<double> &ch = g.layout()->d;
    REQUIRE(ch.size() == 5);
    REQUIRE(ch.groups.size() == 1);

    // The layout's group is STRUCTURE only: start / len / active (no adaptor fields, no stored range --
    // the natural scale is computed on demand from the bounds via ngScale).
    const GroupStructure<double> &grp = ch.groups[0];
    CHECK(grp.start == 0u);
    CHECK(grp.len == 5u);
    CHECK(grp.active);
    CHECK(grp.label_id == -1);
    CHECK(ngScale(ch, 0) == 20.); // upper - lower, computed from the bounds

    // The adaptor itself is authored on the OA-owned config (built from the genome's structure).
    GSphere ind;
    ind.setGenome(g);
    auto cfg = OA::makeAdaptionConfig(ind);
    cfg.groupDouble(0).gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    const GroupSpec<double> &cgrp = cfg.doubleGroups()[0];
    CHECK(cgrp.has_gauss);
    CHECK(cgrp.start_sigma == 0.5);
    CHECK(cgrp.gauss.sigma_sigma == 0.8);
    CHECK(cgrp.gauss.min_sigma == 1e-3);
    CHECK(cgrp.gauss.max_sigma == 2.);

    for(std::size_t k = 0; k < 5; ++k) {
        CHECK(ch.lower[k] == -10.);
        CHECK(ch.upper[k] == 10.);
        CHECK(ch.fold[k]); // bounded
        CHECK(g.doubles()[k] == 1.0);
    }
}

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent property (layoutId is a stable, structure-sensitive content hash) checked from several angles against the SAME set of layouts; the checks are tightly coupled and would only be scattered by splitting
TEST_CASE("GGenomeLayout::layoutId is a stable content hash", "[flat][layoutid]") {
    auto const build_layout = [](std::size_t n, double lo, double hi) {
        GGenomeBuilder b;
        b.add<double>(n, Genome::Bounds{lo, hi});
        return b.build().layout();
    };

    // Identical structure -> identical id, and sameStructure() agrees.
    auto a = build_layout(5, -10., 10.);
    auto a2 = build_layout(5, -10., 10.);
    REQUIRE(a);
    REQUIRE(a2);
    CHECK(a->layoutId() == a2->layoutId());
    CHECK(a->sameStructure(*a2));

    // Calling layoutId() twice returns the same cached value (idempotent).
    CHECK(a->layoutId() == a->layoutId());

    // A different parameter count, different bounds, or different grouping each changes the id.
    CHECK(a->layoutId() != build_layout(6, -10., 10.)->layoutId()); // count
    CHECK(a->layoutId() != build_layout(5, -1., 1.)->layoutId());   // bounds
    CHECK_FALSE(a->sameStructure(*build_layout(6, -10., 10.)));

    {
        GGenomeBuilder b;
        b.add<double>(5, Genome::Bounds{-10., 10.})
            .separateGroups(); // 5 groups of 1 instead of one group of 5
        auto const grouped_differently = b.build().layout();
        CHECK(a->layoutId() != grouped_differently->layoutId());
        CHECK_FALSE(a->sameStructure(*grouped_differently));
    }

    // Interned labels are part of the structure -> they participate in the id.
    {
        GGenomeBuilder lb;
        lb.add<double>(5, Genome::Bounds{-10., 10.}).label("x");
        auto const labelled = lb.build().layout();
        CHECK(a->layoutId() != labelled->layoutId());
    }

    // A copy has a cold cache but must recompute the identical id (copy preserves structure).
    GGenomeLayout const copy(*a);
    CHECK(copy.layoutId() == a->layoutId());
    CHECK(copy.sameStructure(*a));

    // A different channel mix (an int group added) changes the id.
    {
        GGenomeBuilder mb;
        mb.add<double>(5, Genome::Bounds{-10., 10.});
        mb.add<std::int32_t>(2, Genome::Bounds{-5, 5});
        CHECK(a->layoutId() != mb.build().layout()->layoutId());
    }
}

/******************************************************************************/
/**
 * The content id of a fixed layout is pinned, so that a change of the hasher or of what the id covers
 * shows here; a deliberate change of either updates the two numbers.
 */
TEST_CASE("GGenomeLayout: the id of a fixed layout is pinned", "[flat][layoutid]") {
    GGenomeBuilder b;
    b.add<double>(5, Genome::Bounds{-10., 10.}).label("x");
    b.add<std::int32_t>(2, Genome::Bounds{-5, 5});
    b.add<bool>(3).separateGroups();
    const LayoutId id = b.build().layout()->layoutId();
    CHECK(id.hi == 0xaf806bf8470f94b4ULL);
    CHECK(id.lo == 0xd1a147df616505bcULL);
}

/******************************************************************************/
/**
 * The send-once wire trusts the content id: a peer that holds a layout of the same id is sent the id
 * alone, and nothing compares the two layouts. So every structural difference must change the id.
 */
TEST_CASE("GGenomeLayout: every structural difference changes the content id", "[flat][layoutid]") {
    GGenomeBuilder b;
    b.add<double>(2, Genome::Bounds{-1., 1.}).label("x");
    b.add<float>(Genome::Bounds{-1.f, 1.f});
    b.add<std::int32_t>(Genome::Bounds{0, 3});
    b.addContainer("c").add<bool>(2);
    const GGenomeLayout base = *b.buildLayout();

    const auto differs = [&base](const std::function<void(GGenomeLayout &)> &change) {
        GGenomeLayout other = base;
        change(other);
        other.invalidateId();
        return not(other.layoutId() == base.layoutId()) and not other.sameStructure(base);
    };
    CHECK(differs([](GGenomeLayout &l) { l.d.lower[0] = -2.; }));
    CHECK(differs([](GGenomeLayout &l) { l.d.upper[1] = 2.; }));
    CHECK(differs([](GGenomeLayout &l) { l.d.init_lower[0] = -0.5; }));
    CHECK(differs([](GGenomeLayout &l) { l.d.init_upper[0] = 0.5; }));
    CHECK(differs([](GGenomeLayout &l) { l.d.fold[0] = 0; }));
    CHECK(differs([](GGenomeLayout &l) { l.d.active[0] = 0; }));
    CHECK(differs([](GGenomeLayout &l) { l.d.groups[0].start = 1; }));
    CHECK(differs([](GGenomeLayout &l) { l.d.groups[0].len = 1; }));
    CHECK(differs([](GGenomeLayout &l) { l.d.groups.push_back(l.d.groups[0]); }));
    CHECK(differs([](GGenomeLayout &l) { l.d.groups[0].label_id = -1; }));
    CHECK(differs([](GGenomeLayout &l) { l.d.groups[0].active = false; }));
    CHECK(differs([](GGenomeLayout &l) { l.f.upper[0] = 2.f; }));
    CHECK(differs([](GGenomeLayout &l) { l.i.lower[0] = -1; }));
    CHECK(differs([](GGenomeLayout &l) { l.b.groups[0].container_id = 0; }));
    CHECK(differs([](GGenomeLayout &l) { l.labels[0] = "y"; }));
    CHECK(differs([](GGenomeLayout &l) { l.containers[1].name = "d"; }));
    CHECK(differs([](GGenomeLayout &l) { l.containers[1].parent = 1; }));
    CHECK(differs([](GGenomeLayout &l) { l.containers.push_back(ContainerStructure{}); }));
    CHECK(differs([](GGenomeLayout &l) { l.b.lower[0] = true; }));
    CHECK(differs([](GGenomeLayout &l) { l.b.groups[0].label_id = 0; }));
}

/******************************************************************************/
TEST_CASE(
    "GGenomeLayout: a channel that does not fit its groups is refused at load",
    "[flat][layoutid]"
) {
    using Catch::Matchers::ContainsSubstring;
    GGenomeBuilder b;
    b.add<double>(2, Genome::Bounds{-1., 1.});
    b.add<double>(3, Genome::Bounds{-2., 2.});
    const GGenomeLayout base = *b.buildLayout();

    // A group whose values differ is written in full, and read back the same
    GGenomeLayout varied = base;
    varied.d.lower[1] = -0.5;
    CHECK(layoutFromWireBlob(layoutToWireBlob(varied))->sameStructure(varied));

    // Groups that leave a gap between them
    GGenomeLayout gap = base;
    gap.d.groups[1].start = 3;
    CHECK_THROWS_WITH(layoutFromWireBlob(layoutToWireBlob(gap)), ContainsSubstring("do not tile"));

    // An array of the full form one value short
    GGenomeLayout short_array = varied;
    short_array.d.upper.pop_back();
    CHECK_THROWS_WITH(
        layoutFromWireBlob(layoutToWireBlob(short_array)),
        ContainsSubstring("The array \"upper\"")
    );
}

/******************************************************************************/
/**
 * A layout that has already answered layoutId() and is then REPLACED wholesale -- by assignment or
 * by a deserialize-into -- reports the id of its new structure: the id cache is reset by the
 * assignment operators and by the non-intrusive gem_archive_serialize load path, as by the
 * CONSTRUCTORS. The layout assignment operators and that serializer are public API, and the
 * transport's send-once machinery keys a cached layout blob on this id, so a stale id references
 * the wrong layout on the wire.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one property (a wholesale structural replacement invalidates the cached id) checked over the three replacement paths against the SAME pair of layouts; splitting would only duplicate the fixture
TEST_CASE(
    "GGenomeLayout: replacing the structure invalidates the cached id",
    "[flat][layoutid][regression]"
) {
    auto const build_layout = [](std::size_t n, double lo, double hi) {
        GGenomeBuilder b;
        b.add<double>(n, Genome::Bounds{lo, hi});
        return b.build().layout();
    };

    const auto structure_a = build_layout(5, -10., 10.);
    const auto structure_b = build_layout(7, -1., 1.);
    const LayoutId id_a = structure_a->layoutId();
    const LayoutId id_b = structure_b->layoutId();
    REQUIRE(id_a != id_b);

    SECTION("copy assignment") {
        GGenomeLayout target(*structure_a);
        REQUIRE(target.layoutId() == id_a); // warms the cache for structure A
        target = *structure_b;
        CHECK(target.sameStructure(*structure_b));
        CHECK(target.layoutId() == id_b);
    }

    SECTION("move assignment") {
        GGenomeLayout target(*structure_a);
        REQUIRE(target.layoutId() == id_a);
        GGenomeLayout donor(*structure_b);
        target = std::move(donor);
        CHECK(target.sameStructure(*structure_b));
        CHECK(target.layoutId() == id_b);
    }

    SECTION("deserialize into a layout whose id was already read") {
        GGenomeLayout target(*structure_a);
        REQUIRE(target.layoutId() == id_a);

        std::string const blob = Gem::Geneva::Genome::layoutToWireBlob(*structure_b);
        Gem::Weft::GBinaryIArchive ia(blob);
        ia &Gem::Weft::makeNvp("layout", target);

        CHECK(target.sameStructure(*structure_b));
        CHECK(target.layoutId() == id_b);
    }

    SECTION("invalidateId() covers a direct edit of the public structural members") {
        GGenomeLayout target(*structure_a);
        REQUIRE(target.layoutId() == id_a);
        target.labels.emplace_back("added-after-the-id-was-read");
        target.invalidateId();
        CHECK(target.layoutId() != id_a);
    }
}

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent wire-blob round-trip (encode -> decode -> re-hash) verified from several angles against the SAME layout; the steps are sequentially coupled and would only be scattered by splitting
TEST_CASE(
    "GGenomeLayout::layoutId survives the WIRE-BLOB round-trip",
    "[flat][layoutid][wireblob]"
) {
    using Gem::Geneva::Genome::layoutFromWireBlob;
    using Gem::Geneva::Genome::layoutToWireBlob;

    auto const roundtrip = [](const std::shared_ptr<const GGenomeLayout> &orig) {
        const LayoutId id1 = orig->layoutId();
        const std::string blob = layoutToWireBlob(*orig);
        const auto back = layoutFromWireBlob(blob);
        const LayoutId id2 = back->layoutId();
        const bool same = back->sameStructure(*orig);
        // id-stable AND structure-stable: this is what send-once relies on for a return-trip layout.
        CHECK(same);       // false -> reconstruction changed the structure (serialize bug)
        CHECK(id2 == id1); // false while same==true -> the HASH is unstable (hash bug)

        // The genome's inline layout-by-value path uses the OUTER archive, which for a non-binary
        // consumer mode is JSON: a JSON round trip keeps the id, which hashes the exact bit patterns
        // of the bounds.
        std::string layout_json;
        {
            Gem::Weft::GJsonOArchive oa;
            GGenomeLayout cp = *orig;
            oa &Gem::Weft::makeNvp("l", cp);
            layout_json = oa.str();
        }
        auto const back_json = std::make_unique<GGenomeLayout>();
        {
            Gem::Weft::GJsonIArchive ia(layout_json);
            ia &Gem::Weft::makeNvp("l", *back_json);
        }
        CHECK(back_json->sameStructure(*orig)); // structurally equal (same VALUES)?
        CHECK(back_json->layoutId() == id1); // but is the content id (bit-pattern hash) preserved?

        // Multi-hop: server->worker->server. Does re-serializing the RECONSTRUCTED layout keep the id?
        const auto back2 = layoutFromWireBlob(layoutToWireBlob(*back));
        CHECK(back2->layoutId() == id1);
        CHECK(back2->sameStructure(*orig));
    };

    SECTION("double array (n single-value groups)") {
        GGenomeBuilder b;
        b.add<double>(1000, Genome::Bounds{-10., 10.}).separateGroups();
        GSphere ind;
        ind.setGenome(b.build());
        roundtrip(ind.layout());
    }
    SECTION("double groups of 10 (the image case)") {
        GGenomeBuilder b;
        for(int t = 0; t < 100; ++t) {
            b.add<double>(10, Genome::Bounds{-1., 1.});
        }
        GSphere ind;
        ind.setGenome(b.build());
        roundtrip(ind.layout());
    }
    SECTION("the existing mixed layout") {
        GGenomeBuilder b;
        b.add<double>(4, Genome::Bounds{-10., 10.});
        b.add<double>(3, Genome::Bounds{-2., 2.}).separateGroups();
        b.add<std::int32_t>(2, Genome::Bounds{-5, 5});
        b.add<bool>(2);
        GSphere ind;
        ind.setGenome(b.build());
        roundtrip(ind.layout());
    }
}

/******************************************************************************/
TEST_CASE(
    "GGenome: the value readers map the internal values per channel and activity mode",
    "[flat]"
) {
    // parameterValues<T>(), copyParameterValuesTo() and fpParameterValues() read the EXTERNAL values: the
    // internal (normalized) values of the internal spans, mapped by the layout's affine image of each
    // parameter (int32 and bool are stored as they are). internalFpValues() reads the internal values
    // themselves. Each channel has an active and an inactive group, so every activity mode selects a
    // different subset; bounded and unbounded doubles are both present.
    GGenomeBuilder b;
    b.add<double>(3, Genome::Bounds{-10., 10.});
    b.add<double>(2, Genome::Unbounded{.init_range = {-1., 3.}});
    b.add<double>(2, Genome::Bounds{5., 7.}).fixed();
    b.add<float>(2, Genome::Bounds{-5.f, 5.f});
    b.add<float>(1, Genome::Bounds{0.f, 1.f}).fixed();
    b.add<std::int32_t>(3, Genome::Bounds{0, 9});
    b.add<std::int32_t>(2, Genome::Bounds{-4, 4}).fixed();
    b.add<bool>(2);
    b.add<bool>(1).fixed();
    GSphere ind;
    ind.setGenome(b.build());
    ind.randomInit(ActivityMode::ALL); // vary the stored values, so the map does work

    auto const &layout = *ind.layout();
    auto const matches = [](std::uint8_t active, ActivityMode am) {
        return am == ActivityMode::ALL || (am == ActivityMode::ADAPTED) == (active != 0);
    };
    // The external values, computed here from the internal spans and the layout
    auto const expected_fp =
        [&]<typename T>(ChannelLayout<T> const &ch, std::span<T const> internal, ActivityMode am) {
            std::vector<T> out;
            for(std::size_t k = 0; k < internal.size(); ++k) {
                if(matches(ch.active[k], am)) {
                    out.push_back(
                        ngInternalToExternal<T>(internal[k], ngScale<T>(ch, k), ngAnchor<T>(ch, k))
                    );
                }
            }
            return out;
        };
    auto const expected_raw = [&]<typename T, typename U>(
                                  ChannelLayout<T> const &ch,
                                  std::span<U const> internal,
                                  ActivityMode am
                              ) {
        std::vector<T> out;
        for(std::size_t k = 0; k < internal.size(); ++k) {
            if(matches(ch.active[k], am)) {
                out.push_back(static_cast<T>(internal[k]));
            }
        }
        return out;
    };
    // copyParameterValuesTo() writes exactly the values parameterValues() returns, and nothing past them
    auto const check_copy = [&]<typename T>(std::vector<T> const &values, ActivityMode am) {
        std::vector<T> buffer(values.size() + 1, T(-99)); // +1 sentinel to catch an overrun
        CHECK(ind.copyParameterValuesTo(std::span{buffer}, am) == values.size());
        CHECK(std::ranges::equal(buffer | std::views::take(values.size()), values));
        CHECK(buffer.back() == T(-99));
    };
    auto const close = [](auto const &got, auto const &want) {
        REQUIRE(got.size() == want.size());
        for(std::size_t i = 0; i < got.size(); ++i) {
            CHECK(got[i] == Catch::Approx(want[i]).margin(1e-6));
        }
    };

    for(ActivityMode const am : {ActivityMode::ALL, ActivityMode::ADAPTED, ActivityMode::FIXED}) {
        INFO("activity mode " << static_cast<int>(am));
        auto const d = ind.parameterValues<double>(am);
        auto const f = ind.parameterValues<float>(am);
        auto const i = ind.parameterValues<std::int32_t>(am);
        auto const bl = ind.parameterValues<bool>(am);

        close(d, expected_fp(layout.d, std::span<double const>{ind.internalDoubleValues()}, am));
        close(f, expected_fp(layout.f, std::span<float const>{ind.internalFloatValues()}, am));
        CHECK(
            i == expected_raw.template operator()<std::int32_t>(
                     layout.i,
                     std::span<std::int32_t const>{ind.internalInt32Values()},
                     am
                 )
        );
        CHECK(
            bl == expected_raw.template operator()<bool>(
                      layout.b,
                      std::span<std::uint8_t const>{ind.internalBoolValues()},
                      am
                  )
        );
        CHECK(d.size() == ind.countParameters<double>(am));
        CHECK(f.size() == ind.countParameters<float>(am));
        CHECK(i.size() == ind.countParameters<std::int32_t>(am));
        CHECK(bl.size() == ind.countParameters<bool>(am));
        CHECK_FALSE(d.empty());
        CHECK_FALSE(f.empty());

        check_copy(d, am);
        check_copy(f, am);
        check_copy(i, am);

        // The FP views: the double-typed values first, then the float-typed widened to double
        std::vector<double> fp = d;
        fp.append_range(f);
        CHECK(ind.fpParameterValues(am) == fp);
        std::vector<double> internal_fp = expected_raw.template operator()<double>(
            layout.d,
            std::span<double const>{ind.internalDoubleValues()},
            am
        );
        internal_fp.append_range(expected_raw.template operator()<float>(
            layout.f,
            std::span<float const>{ind.internalFloatValues()},
            am
        ));
        CHECK(ind.internalFpValues(am) == internal_fp);
        CHECK(fp.size() == ind.countFpParameters(am));
    }
}

/******************************************************************************/
namespace {
/** @brief The external value of stored value k of a channel, by the per-value map */
template <typename T>
T external(ChannelLayout<T> const &ch, T stored, std::size_t k) {
    if constexpr(std::is_floating_point_v<T>) {
        const T x = ngInternalToExternal<T>(stored, ngScale<T>(ch, k), ngAnchor<T>(ch, k));
        return ch.fold[k] ? ngClampHalfOpen<T>(x, ch.lower[k], ch.upper[k]) : x;
    }
    else {
        return ch.fold[k] ? foldConstrainedInt<T>(stored, ch.lower[k], ch.upper[k]) : stored;
    }
}

/** @brief Whether two value lists are equal bit for bit (a floating-point value by its representation) */
template <typename T>
bool identical(std::vector<T> const &got, std::vector<T> const &want) {
    return std::ranges::equal(got, want, [](T a, T b) {
        if constexpr(std::is_floating_point_v<T>) {
            using bits_type = std::
                conditional_t<sizeof(T) == sizeof(std::uint32_t), std::uint32_t, std::uint64_t>;
            return std::bit_cast<bits_type>(a) == std::bit_cast<bits_type>(b);
        }
        else {
            return a == b;
        }
    });
}
} // namespace

/******************************************************************************/
TEST_CASE(
    "GGenome: the bulk reads and writes of a channel give the per-value map bit for bit",
    "[flat]"
) {
    // parameterValues(), copyParameterValuesTo() and setParameterValues() convert a whole channel in one
    // loop. Their results must be those of the per-value map, bit for bit: computed here value by value
    // from the layout with the same helpers (affine image, half-open clamp of a bounded value, fold of a
    // constrained integer), for every channel kind, with inactive values and in every activity mode.
    GGenomeBuilder b;
    b.add<double>(4, Genome::Bounds{-10., 10.});
    b.add<double>(3, Genome::Unbounded{.init_range = {-1., 3.}});
    b.add<double>(2, Genome::Bounds{5., 7.}).fixed();
    b.add<float>(4, Genome::Bounds{-5.f, 5.f});
    b.add<float>(2, Genome::Unbounded{.init_range = {0.f, 2.f}});
    b.add<float>(2, Genome::Bounds{0.f, 1.f}).fixed();
    b.add<std::int32_t>(3, Genome::Bounds{0, 9});
    b.add<std::int32_t>(2, Genome::Bounds{-4, 4}).fixed();
    b.add<bool>(2);
    b.add<bool>(1).fixed();
    GSphere ind;
    ind.setGenome(b.build());
    ind.randomInit(ActivityMode::ALL);
    // Integers outside of their bounds (stored unfolded; folded on read), and stored values near the
    // upper end of the internal interval, where the half-open clamp of the external value can act
    writableInternalValues<std::int32_t>(ind)[0] = 23;
    writableInternalValues<std::int32_t>(ind)[4] = -11;
    writableInternalValues<double>(ind)[1] = std::nextafter(0.5, 0.);
    writableInternalValues<float>(ind)[1] = std::nextafter(0.5F, 0.F);

    auto const &layout = *ind.layout();
    auto const selected = [](std::uint8_t active, ActivityMode am) {
        return am == ActivityMode::ALL || (am == ActivityMode::ADAPTED) == (active != 0);
    };
    auto const per_value =
        [&]<typename T>(ChannelLayout<T> const &ch, std::span<T const> stored, ActivityMode am) {
            std::vector<T> out;
            for(std::size_t k = 0; k < stored.size(); ++k) {
                if(selected(ch.active[k], am)) {
                    out.push_back(external(ch, stored[k], k));
                }
            }
            return out;
        };
    auto const via_copy = [&]<typename T>(ActivityMode am) {
        std::vector<T> buffer(ind.countParameters<T>(am));
        CHECK(ind.copyParameterValuesTo(std::span{buffer}, am) == buffer.size());
        return buffer;
    };

    for(ActivityMode const am : {ActivityMode::ALL, ActivityMode::ADAPTED, ActivityMode::FIXED}) {
        INFO("activity mode " << static_cast<int>(am));
        auto const want_d =
            per_value(layout.d, std::span<double const>{ind.internalDoubleValues()}, am);
        auto const want_f =
            per_value(layout.f, std::span<float const>{ind.internalFloatValues()}, am);
        auto const want_i =
            per_value(layout.i, std::span<std::int32_t const>{ind.internalInt32Values()}, am);
        REQUIRE_FALSE(want_d.empty());
        REQUIRE_FALSE(want_f.empty());
        REQUIRE_FALSE(want_i.empty());

        CHECK(identical(ind.parameterValues<double>(am), want_d));
        CHECK(identical(ind.parameterValues<float>(am), want_f));
        CHECK(identical(ind.parameterValues<std::int32_t>(am), want_i));
        CHECK(identical(via_copy.template operator()<double>(am), want_d));
        CHECK(identical(via_copy.template operator()<float>(am), want_f));
        CHECK(identical(via_copy.template operator()<std::int32_t>(am), want_i));

        std::vector<bool> want_b;
        for(std::size_t k = 0; k < layout.b.size(); ++k) {
            if(selected(layout.b.active[k], am)) {
                want_b.push_back(ind.internalBoolValues()[k] != 0);
            }
        }
        CHECK(ind.parameterValues<bool>(am) == want_b);
    }

    // The bulk write: external values back into the selected slots, each mapped as the per-value map
    // does (externalToInternalChecked: the inverse affine image, clamped into the internal interval for
    // a bounded value); the slots not selected keep their values
    auto const internal = []<typename T>(ChannelLayout<T> const &ch, T x, std::size_t k) -> T {
        const T scale = ngScale<T>(ch, k);
        const T anchor = ngAnchor<T>(ch, k);
        if(ch.fold[k]) {
            return scale <= T(0) ? T(0)
                                 : ngClampHalfOpen<T>(
                                       ngExternalToInternal<T>(x, scale, anchor),
                                       T(-0.5),
                                       T(0.5)
                                   );
        }
        return ngExternalToInternal<T>(x, scale, anchor);
    };
    auto const check_write =
        [&]<typename T>(ChannelLayout<T> const &ch, auto stored_of, ActivityMode am) {
            INFO("write, activity mode " << static_cast<int>(am));
            // New external values: inside the bounds of a bounded slot, moved from the old value for one without
            std::vector<T> values = ind.parameterValues<T>(am);
            for(std::size_t k = 0, pos = 0; k < ch.size(); ++k) {
                if(selected(ch.active[k], am)) {
                    values[pos] = ch.fold[k] ? ch.lower[k] + (ch.upper[k] - ch.lower[k]) * T(0.3)
                                             : values[pos] + T(1.25);
                    ++pos;
                }
            }
            std::vector<T> const before(stored_of().begin(), stored_of().end());
            std::vector<T> want = before;
            std::size_t pos = 0;
            for(std::size_t k = 0; k < want.size(); ++k) {
                if(selected(ch.active[k], am)) {
                    want[k] = internal(ch, values[pos++], k);
                }
            }
            ind.setParameterValues<T>(values, am);
            CHECK(identical(std::vector<T>(stored_of().begin(), stored_of().end()), want));
        };
    for(ActivityMode const am : {ActivityMode::ALL, ActivityMode::ADAPTED, ActivityMode::FIXED}) {
        check_write
            .template operator()<double>(layout.d, [&] { return ind.internalDoubleValues(); }, am);
        check_write
            .template operator()<float>(layout.f, [&] { return ind.internalFloatValues(); }, am);
    }
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: groups vs arrays vs single parameters", "[flat]") {
    GGenomeBuilder b;
    b.add<double>(Genome::Bounds{-1., 1.}).init(0.);            // group of 1
    b.add<double>(4, Genome::Bounds{-2., 2.});                  // ONE group of 4 (shared sigma)
    b.add<double>(3, Genome::Bounds{-3., 3.}).separateGroups(); // 3 groups of 1
    Genome::GGenomeData const g = b.build();

    const ChannelLayout<double> &ch = g.layout()->d;
    CHECK(ch.size() == 1 + 4 + 3);
    CHECK(ch.groups.size() == 1 + 1 + 3); // single + grouped + array
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: interned group labels", "[flat]") {
    GGenomeBuilder b;
    //! [problem-handle-tuning#2]
    b.add<double>(3, Genome::Bounds{-1., 1.}).label("position"); // structural label
    //! [problem-handle-tuning#2]
    b.add<double>(2, Genome::Bounds{-1., 1.}).label("position");    // group 1
    b.add<double>(Genome::Bounds{-1., 1.}).init(0.).label("scale"); // group 2
    b.add<double>(Genome::Bounds{-1., 1.}).init(0.);                // group 3 (unlabeled)
    Genome::GGenomeData const g = b.build();

    std::shared_ptr<const GGenomeLayout> layout = g.layout();
    REQUIRE(layout);
    REQUIRE(layout->d.groups.size() == 4);

    // Interning: two distinct strings -> a two-entry table; "position" used twice reuses one id.
    REQUIRE(layout->labels.size() == 2);
    CHECK(layout->d.groups[0].label_id >= 0);
    CHECK(layout->d.groups[0].label_id == layout->d.groups[1].label_id); // same string -> same id
    CHECK(
        layout->d.groups[2].label_id != layout->d.groups[0].label_id
    );                                         // different string -> different id
    CHECK(layout->d.groups[3].label_id == -1); // unlabeled default

    // id <-> name resolution.
    CHECK(layout->labelName(layout->d.groups[0].label_id) == "position");
    CHECK(layout->labelName(layout->d.groups[2].label_id) == "scale");
    CHECK(layout->labelName(-1).empty());

    // One-to-many resolution: "position" tags two groups, "scale" one, an absent label none.
    std::vector<GroupRef> pos = layout->groupsForLabel("position");
    REQUIRE(pos.size() == 2);
    CHECK(pos[0].channel == ChannelTag::DOUBLE);
    CHECK(pos[0].index == 0);
    CHECK(pos[1].index == 1);
    CHECK(layout->groupsForLabel("scale").size() == 1);
    CHECK(layout->groupsForLabel("absent").empty());

    // Serialize round-trip (through a GGenome) preserves the labels + their resolution.
    GSphere ind;
    ind.setGenome(g);
    const std::string json = ind.toString(Gem::Common::SerializationMode::JSON);

    GSphere restored;
    restored.fromString(json, Gem::Common::SerializationMode::JSON);

    std::shared_ptr<const GGenomeLayout> restored_layout = restored.layout();
    REQUIRE(restored_layout);
    CHECK(restored_layout->labels == layout->labels);
    CHECK(restored_layout->groupsForLabel("position").size() == 2);
    CHECK(restored_layout->labelName(restored_layout->d.groups[2].label_id) == "scale");
    CHECK(restored_layout->d.groups[3].label_id == -1);
}

/******************************************************************************/
// The individual's GENOME payload is OA-agnostic: the OA scratch (the personality object +
// per-group adaption POD state) rides in the individual's own GAuxiliaryStore, excluded from the
// compared identity and omitted on the wire (see the [aux] tests), and post-processing eligibility
// is decided by the algorithm and vetoed on the work item's processing metadata, leaving no
// OA-identity mnemonic on the genome.

/******************************************************************************/
TEST_CASE("GGenome: layout interning round-trips losslessly (compact + escape route)", "[flat]") {
    // COMPACT PATH: a genome whose channels are all group-uniform (the normal case) must round-trip with
    // its per-value layout arrays reconstructed EXACTLY from the compact per-group wire form.
    GGenomeBuilder b;
    b.add<double>(4, Genome::Bounds{-10., 10.});                // one uniform double group of 4
    b.add<double>(3, Genome::Bounds{-2., 2.}).separateGroups(); // 3 single-value double groups
    b.add<std::int32_t>(2, Genome::Bounds{-5, 5});              // one int group
    b.add<bool>(2);                                             // one bool group
    GSphere ind;
    ind.setGenome(b.build());
    auto l = ind.layout();
    REQUIRE(l);

    GSphere restored;
    restored.fromString(
        ind.toString(Gem::Common::SerializationMode::BINARY),
        Gem::Common::SerializationMode::BINARY
    );
    auto rl = restored.layout();
    REQUIRE(rl);
    // The restored layout carries the id of the original -- what lets a receiver match a sent layout
    // to a cached one by its id -- and the same structure
    CHECK(rl->layoutId() == l->layoutId());
    CHECK(rl->sameStructure(*l));
    // The reconstructed per-value arrays must be identical to the original.
    CHECK(rl->d.lower == l->d.lower);
    CHECK(rl->d.upper == l->d.upper);
    CHECK(rl->d.init_lower == l->d.init_lower);
    CHECK(rl->d.init_upper == l->d.init_upper);
    CHECK(rl->d.fold == l->d.fold);
    CHECK(rl->d.active == l->d.active);
    CHECK(rl->i.lower == l->i.lower);
    CHECK(rl->i.upper == l->i.upper);
    CHECK(rl->i.fold == l->i.fold);
    CHECK(rl->b.active == l->b.active);

    // ESCAPE ROUTE: a channel with per-value variation WITHIN a group (not producible by the builder, but
    // representable by the data structure) must fall back to full per-value serialisation and round-trip
    // exactly. Build one by hand and round-trip the ChannelLayout directly.
    ChannelLayout<double> ch;
    ch.groups.push_back(
        GroupStructure<double>{0u, 3u, -1, true}
    ); // one group of 3, NON-uniform below
    ch.lower = {-1., -5., -9.};
    ch.upper = {1., 5., 9.};
    ch.init_lower = {-1., -5., -9.};
    ch.init_upper = {1., 5., 9.};
    ch.fold = {std::uint8_t{1}, std::uint8_t{1}, std::uint8_t{0}};
    ch.active = {1, 1, 1};

    std::string ch_blob;
    {
        Gem::Weft::GBinaryOArchive oa;
        oa &Gem::Weft::makeNvp("ch", ch);
        ch_blob = oa.str();
    }
    ChannelLayout<double> ch2;
    {
        Gem::Weft::GBinaryIArchive ia(ch_blob);
        ia &Gem::Weft::makeNvp("ch", ch2);
    }
    CHECK(ch2.lower == ch.lower);
    CHECK(ch2.upper == ch.upper);
    CHECK(ch2.init_lower == ch.init_lower);
    CHECK(ch2.init_upper == ch.init_upper);
    CHECK(ch2.fold == ch.fold); // including the per-value bounded/unbounded variation
    CHECK(ch2.active == ch.active);
}

/******************************************************************************/
TEST_CASE("GGenome: value round-trip (parameterValues / setParameterValues)", "[flat]") {
    GSphere ind(4);

    auto const v = ind.parameterValues<double>();
    REQUIRE(v.size() == 4);
    CHECK(ind.countParameters<double>() == 4);

    const std::vector<double> assigned{2., 3., -4., 5.};
    ind.setParameterValues<double>(assigned);
    CHECK(
        ind.parameterValues<double>() == assigned
    ); // in-range constrained values round-trip identically
}

/******************************************************************************/
// A channel the genome does not have is not read as an empty vector, which a user's evaluate()
// would index (a crash). It is refused with the counts of the channels the genome has.
TEST_CASE("GGenome: parameterValues refuses a channel the genome does not have", "[flat]") {
    GSphere ind(4);
    CHECK_THROWS_WITH(
        ind.parameterValues<float>(),
        Catch::Matchers::ContainsSubstring("no float parameters") &&
            Catch::Matchers::ContainsSubstring("4 double")
    );
    CHECK_THROWS_AS(ind.parameterValues<std::int32_t>(), Gem::Common::GException);
    CHECK_THROWS_AS(ind.parameterValues<bool>(), Gem::Common::GException);
    // The generic readers over all channels still work on a genome of doubles only
    CHECK(ind.fpParameterValues().size() == 4);
    CHECK(ind.parameterValues<double>(ActivityMode::FIXED).empty());
}

/******************************************************************************/
// The checked accessor of fixed size: the values when the count matches, a named count otherwise.
TEST_CASE("GGenome: parameterValues<T N>() reads a genome of fixed size", "[flat]") {
    GSphere ind(2);
    ind.setParameterValues<double>(std::vector<double>{1.5, -2.5});
    auto const [x, y] = ind.parameterValues<double, 2>();
    CHECK(x == 1.5);
    CHECK(y == -2.5);
    CHECK_THROWS_WITH(
        (ind.parameterValues<double, 3>()),
        Catch::Matchers::ContainsSubstring("the genome has 2 double parameter(s), 3 were asked for")
    );
    CHECK_THROWS_WITH(
        (ind.parameterValues<float, 2>()),
        Catch::Matchers::ContainsSubstring("no float")
    );
}

/******************************************************************************/
// An evaluation that assumes a size the genome does not have is refused in every build, with a
// GException that names both sizes, not read past the values.
TEST_CASE("GGenome: parameterValues<T N>() refuses a genome of another size", "[flat]") {
    GSphere ind(3);
    CHECK_THROWS_AS((ind.parameterValues<double, 2>()), Gem::Common::GException);
    CHECK_THROWS_WITH(
        (ind.parameterValues<double, 4>()),
        Catch::Matchers::ContainsSubstring("the genome has 3 double parameter(s), 4 were asked for")
    );
}

/******************************************************************************/
// The parameters of a label are read by it, in genome order, across the groups that carry it.
TEST_CASE("GGenome: parameterValues<T>(label) reads the parameters of a label", "[flat]") {
    GGenomeBuilder b;
    b.add<double>(2, Genome::Bounds{-10., 10.}).init(1.).label("position");
    b.add<double>(1, Genome::Bounds{-10., 10.}).init(2.).label("weights");
    b.add<double>(2, Genome::Bounds{-10., 10.}).init(3.).label("position").fixed();
    b.add<std::int32_t>(2, Genome::Bounds{0, 9}).init(7).label("weights");
    b.add<bool>(1).init(true).label("position");
    GSphere ind;
    ind.setGenome(b.build());

    CHECK(ind.parameterValues<double>("position") == std::vector<double>{1., 1., 3., 3.});
    CHECK(ind.parameterValues<double>("weights") == std::vector<double>{2.});
    CHECK(
        ind.parameterValues<double>("position", ActivityMode::FIXED) == std::vector<double>{3., 3.}
    );
    CHECK(ind.parameterValues<std::int32_t>("weights") == std::vector<std::int32_t>{7, 7});
    CHECK(ind.parameterValues<std::int32_t>("position").empty());
    CHECK(ind.parameterValues<bool>("position") == std::vector<bool>{true});
    CHECK_THROWS_WITH(
        ind.parameterValues<double>("velocity"),
        Catch::Matchers::ContainsSubstring("no parameters of this label")
    );
}

/******************************************************************************/
// A parameter without bounds has none: no limits of its type that a caller would compute with.
TEST_CASE("GGenome: bounds<T>() and fpBounds() say which parameters have bounds", "[flat]") {
    GGenomeBuilder b;
    b.add<double>(Genome::Bounds{-2., 3.});
    b.add<double>(Genome::Unbounded{.init_range = {-1., 1.}});
    b.add<float>(Genome::Bounds{0.f, 0.5f}).fixed();
    b.add<std::int32_t>(Genome::Bounds{1, 4});
    GSphere ind;
    ind.setGenome(b.build());

    using Genome::Bounds;
    CHECK(
        ind.bounds<double>() ==
        std::vector<std::optional<Bounds<double>>>{Bounds{-2., 3.}, std::nullopt}
    );
    // an int32 range includes its upper end
    CHECK(
        ind.bounds<std::int32_t>() == std::vector<std::optional<Bounds<std::int32_t>>>{Bounds{1, 4}}
    );
    // the doubles first, then the floats widened
    CHECK(
        ind.fpBounds() ==
        std::vector<std::optional<Bounds<double>>>{Bounds{-2., 3.}, std::nullopt, Bounds{0., 0.5}}
    );
    CHECK(ind.fpBounds(ActivityMode::ADAPTED).size() == 2);
    CHECK(ind.bounds<float>(ActivityMode::ADAPTED).empty());
}

/******************************************************************************/
// fitness() is the pair of rawFitness() and transformedFitness() of one criterion, and it reads into a
// structured binding.
TEST_CASE("GGenome: fitness() holds the raw and the transformed fitness of a criterion", "[flat]") {
    GSphere ind(2);
    ind.setParameterValues<double>(std::vector<double>{1., 2.});
    ind.process();
    auto const [raw, transformed] = ind.fitness();
    CHECK(raw == 5.);
    CHECK(raw == ind.rawFitness(0));
    CHECK(transformed == ind.transformedFitness(0));
    CHECK(ind.fitness(0) == Gem::Geneva::Fitness{.raw = 5., .transformed = transformed});
    CHECK(ind.rawFitnesses() == std::vector<double>{5.});
}

/******************************************************************************/
// A buffer too short for the values is refused before anything is written into it.
TEST_CASE("GGenome: copyParameterValuesTo() refuses a buffer that is too short", "[flat]") {
    GSphere ind(4);
    std::vector<double> buffer(3, -99.);
    CHECK_THROWS_WITH(
        ind.copyParameterValuesTo(std::span{buffer}),
        Catch::Matchers::ContainsSubstring("a buffer of 3 values for 4 double parameter(s)")
    );
    CHECK(buffer == std::vector<double>(3, -99.));
}

/******************************************************************************/
// The size check runs in every build, not only in Debug builds.
TEST_CASE("GGenome: setParameterValues with the wrong number of values throws", "[flat]") {
    GSphere ind(4);
    CHECK_THROWS_AS(
        ind.setParameterValues<double>(std::vector<double>{1., 2., 3.}),
        Gem::Common::GException
    );
    CHECK_THROWS_AS(
        ind.setParameterValues<double>(std::vector<double>(5, 1.)),
        Gem::Common::GException
    );
}

/******************************************************************************/
// A value outside the bounds of its parameter is refused for every parameter type, an integer's
// bounds included; guards against an out-of-range integer being stored without a word.
TEST_CASE("GGenome: setParameterValues refuses a value outside its bounds", "[flat]") {
    GGenomeBuilder b;
    b.add<double>(1, Genome::Bounds{-10., 10.});
    b.add<std::int32_t>(2, Genome::Bounds{-5, 5});
    b.add<std::int32_t>(1, Genome::Unbounded<std::int32_t>{.init_range = {0, 3}});
    GSphere ind;
    ind.setGenome(b.build());

    CHECK_THROWS_AS(
        ind.setParameterValues<double>(std::vector<double>{10.5}),
        Gem::Common::GException
    );

    // Both bounds of an integer are values it may take
    ind.setParameterValues<std::int32_t>(std::vector<std::int32_t>{-5, 5, 1000});
    CHECK(ind.parameterValues<std::int32_t>() == std::vector<std::int32_t>{-5, 5, 1000});
    CHECK_THROWS_AS(
        ind.setParameterValues<std::int32_t>(std::vector<std::int32_t>{6, 0, 0}),
        Gem::Common::GException
    );
    CHECK_THROWS_AS(
        ind.setParameterValues<std::int32_t>(std::vector<std::int32_t>{0, -6, 0}),
        Gem::Common::GException
    );
}

/******************************************************************************/
// The size check counts the parameters of the activity mode written: the values of the active
// parameters alone are accepted, not refused as the wrong number of values.
TEST_CASE("GGenome: setParameterValues writes the parameters of its activity mode", "[flat]") {
    GGenomeBuilder b;
    b.add<double>(2, Genome::Bounds{-10., 10.});
    b.add<double>(1, Genome::Bounds{5., 7.}).fixed();
    GSphere ind;
    ind.setGenome(b.build());
    auto const inactive = ind.parameterValues<double>(ActivityMode::FIXED);

    std::vector<double> const active{1., -2.};
    ind.setParameterValues<double>(active, ActivityMode::ADAPTED);
    CHECK(ind.parameterValues<double>(ActivityMode::ADAPTED) == active);
    CHECK(ind.parameterValues<double>(ActivityMode::FIXED) == inactive);
    CHECK_THROWS_AS(
        ind.setParameterValues<double>(std::vector<double>(3, 1.), ActivityMode::ADAPTED),
        Gem::Common::GException
    );
}

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent property (the constrained-fold helpers map values into their range) exercised across many boundary/interior inputs in a tight data-driven loop; the length is input breadth, not branching complexity
TEST_CASE("Constrained fold helpers map into range", "[flat]") {
    // FP: half-open [lo, hi)
    CHECK(foldConstrainedFP<double>(5., -10., 10.) == 5.);   // in range -> identity
    CHECK(foldConstrainedFP<double>(25., -10., 10.) == -5.); // reflected
    for(double const x : {-37.3, -11., 9.999, 100.25, 10.0}) {
        const auto f = foldConstrainedFP<double>(x, -10., 10.);
        CHECK(f >= -10.);
        CHECK(f < 10.);
    }

    // Int: closed [lo, hi]
    CHECK(foldConstrainedInt<std::int32_t>(7, -10, 10) == 7);
    for(std::int32_t const x : {-100, -11, 11, 250}) {
        const auto f = foldConstrainedInt<std::int32_t>(x, -10, 10);
        CHECK(f >= -10);
        CHECK(f <= 10);
    }

    // FROZEN parameter: lo == hi is a degenerate/empty range; any value folds to that single point
    // (no division by a zero range). Mirrors a user freezing a parameter by equal bounds.
    CHECK(foldConstrainedFP<double>(4., 4., 4.) == 4.);
    CHECK(foldConstrainedFP<double>(-7.3, 4., 4.) == 4.);
    CHECK(foldConstrainedFP<double>(100., 4., 4.) == 4.);
}

/******************************************************************************/
TEST_CASE("GGenome: clone is independent", "[flat]") {
    GSphere const ind(6);

    auto twin = ind.clone<GSphere>();

    // Equal right after cloning.
    CHECK_NOTHROW(twin->compare(
        ind,
        Gem::Common::Expectation::EQUALITY,
        Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
    ));

    // Mutating the clone leaves the original untouched.
    twin->randomInit(ActivityMode::ALL);

    auto const orig = ind.parameterValues<double>();
    auto const mutated = twin->parameterValues<double>();
    CHECK(orig != mutated);

    bool equal = true;
    try {
        twin->compare(
            ind,
            Gem::Common::Expectation::EQUALITY,
            Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
        );
    }
    catch(const Gem::Common::GExpectationViolation &) {
        equal = false;
    }
    CHECK_FALSE(equal);
}

/******************************************************************************/
// External-result acceptance: a precomputed evaluation injected via process(res_vec) is taken
// VERBATIM and marks the item PROCESSED, WITHOUT invoking the local evaluate(). This is the
// batch / external-marshaller path.
TEST_CASE(
    "GGenome: external evaluation result is accepted verbatim (no local evaluate())",
    "[flat][external]"
) {
    GSphere ind(5);
    // Place the genome where the true sphere fitness is a known NON-zero value (five 1.0s -> 5.0), so
    // an injected result that differs proves the external value was taken, not locally computed.
    ind.setParameterValues<double>(std::vector<double>{1., 1., 1., 1., 1.});

    const std::size_t n = ind.numberOfResults();
    REQUIRE(n >= 1);
    const double injected = 42.0; // deliberately != the true sphere fitness (5.0)
    std::vector<GIndividualProcessingResult> res;
    res.emplace_back(injected);
    for(std::size_t k = 1; k < n; ++k) {
        res.emplace_back(0.0); // res_vec size must match the stored-result count
    }

    ind.mark_as_due_for_processing();
    ind.process(res);

    CHECK(ind.is_processed());
    CHECK(ind.storedResult(0).rawFitness() == injected); // external value taken verbatim
}

// A derived individual round-trips its value identity through every serialization mode the string
// interface offers: the individual's archive-tag registration has to produce a readable archive in
// each codec alike.
TEST_CASE(
    "GGenome: a derived individual round-trips through toString/fromString in every codec",
    "[flat][serialize][formats]"
) {
    using mode = Gem::Common::SerializationMode;
    const std::vector<double> vals{1., -2., 3., -4., 5.};

    for(auto const m : {mode::BINARY, mode::JSON}) {
        GSphere ind(5);
        ind.setParameterValues<double>(vals);

        GSphere restored;
        REQUIRE_NOTHROW(restored.fromString(ind.toString(m), m));

        CHECK_NOTHROW(restored.compare(
            ind,
            Gem::Common::Expectation::EQUALITY,
            Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
        ));

        auto const v = restored.parameterValues<double>();
        CHECK(v == vals);
    }
}

/******************************************************************************/
// The ported GGenomeLayout serialization (non-intrusive gem_archive_serialize on the layout structs,
// dispatched through GArchive's class arm) round-trips a real built layout -- the compact per-group
// encoding, the four value channels including the vector<bool> proxy channel, and the interned labels --
// through BOTH GArchive codecs (flat binary + inspectable JSON), reproducing the same content-addressed
// layoutId. This is the self-contained layer of the send-once wire form and the leaf of the individual's
// serialization tree; the round trip of a whole derived individual follows.
TEST_CASE(
    "GGenomeLayout: round-trips through the GArchive codecs (binary + JSON)",
    "[flat][garchive][layoutid]"
) {
    using namespace Gem::Weft;

    // A layout with several groups across double / int32 / bool channels + labels, so the compact
    // per-group encoding, the escape route and the bool proxy channel are all exercised.
    GGenomeBuilder b;
    b.add<double>(4, Genome::Bounds{-10., 10.}).init(1.0);
    b.add<double>(3, Genome::Bounds{-1., 1.}).separateGroups();
    b.add<std::int32_t>(2, Genome::Bounds{-5, 5});
    b.add<bool>(3).separateGroups();
    GSphere host;
    host.setGenome(b.build());
    const GGenomeLayout original = *host.layout();
    const auto original_id = host.layout()->layoutId();

    // Binary codec.
    {
        GBinaryOArchive oa;
        oa &makeNvp("layout", original);
        GGenomeLayout restored;
        GBinaryIArchive ia(oa.str());
        ia &makeNvp("layout", restored);
        CHECK(restored.layoutId() == original_id);
    }

    // JSON codec (human-readable checkpoint form).
    {
        GJsonOArchive oa;
        oa &makeNvp("layout", original);
        GGenomeLayout restored;
        GJsonIArchive ia(oa.str());
        ia &makeNvp("layout", restored);
        CHECK(restored.layoutId() == original_id);
    }
}

/******************************************************************************/
// A whole derived individual round-trips its value identity + structural layout through BOTH GArchive
// codecs, with no wire scope active (the self-contained checkpoint form). This is the end-to-end proof
// that the whole object graph -- GGenome + its layout, the GProcessable lifecycle base, the result store,
// and the null-by-default polymorphic owned members (constraint / processors / OA scratch) -- survives a
// GArchive codec, reconstructing an equal (compare()) individual.
TEST_CASE(
    "GGenome: a derived individual round-trips through the GArchive codecs (binary + JSON)",
    "[flat][garchive][individual]"
) {
    using namespace Gem::Weft;
    const std::vector<double> vals{1., -2., 3., -4., 5.};

    // Binary codec.
    {
        GSphere ind(5);
        ind.setParameterValues<double>(vals);

        GBinaryOArchive oa;
        oa &makeNvp("ind", ind);
        GSphere restored(5);
        GBinaryIArchive ia(oa.str());
        ia &makeNvp("ind", restored);

        CHECK_NOTHROW(restored.compare(
            ind,
            Gem::Common::Expectation::EQUALITY,
            Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
        ));
        auto const v = restored.parameterValues<double>();
        CHECK(v == vals);
        CHECK(restored.layout()->layoutId() == ind.layout()->layoutId());
    }

    // JSON codec (human-readable checkpoint form).
    {
        GSphere ind(5);
        ind.setParameterValues<double>(vals);

        GJsonOArchive oa;
        oa &makeNvp("ind", ind);
        GSphere restored(5);
        GJsonIArchive ia(oa.str());
        ia &makeNvp("ind", restored);

        CHECK_NOTHROW(restored.compare(
            ind,
            Gem::Common::Expectation::EQUALITY,
            Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
        ));
        auto const v = restored.parameterValues<double>();
        CHECK(v == vals);
        CHECK(restored.layout()->layoutId() == ind.layout()->layoutId());
    }
}

/******************************************************************************/
// The GCommonInterfaceT toString/fromString choke point drives the GArchive codec through its full
// public path: it serializes the individual through a GGenome ROOT pointer (the polymorphic
// dispatch, not a by-value member), reconstructs the dynamic type from the registry on load, and yields
// a compare()-equal individual -- for both the flat binary and the human-readable JSON codec.
TEST_CASE(
    "GCommonInterfaceT: an individual round-trips through toString/fromString with the GArchive "
    "codecs",
    "[flat][garchive][individual][tostream]"
) {
    const std::vector<double> vals{1., -2., 3., -4., 5.};

    for(const auto mode :
        {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
        GSphere ind(5);
        ind.setParameterValues<double>(vals);

        const std::string serialized = ind.toString(mode);
        REQUIRE_FALSE(serialized.empty());

        GSphere restored(5);
        REQUIRE_NOTHROW(restored.fromString(serialized, mode));

        CHECK_NOTHROW(restored.compare(
            ind,
            Gem::Common::Expectation::EQUALITY,
            Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
        ));
        auto const v = restored.parameterValues<double>();
        CHECK(v == vals);
        CHECK(restored.layout()->layoutId() == ind.layout()->layoutId());
    }
}

/******************************************************************************/
// A POPULATED individual -- one carrying a non-null polymorphic owned member (a registered constraint) --
// round-trips through both GArchive codecs. This exercises the polymorphic-pointer path end to end: the
// constraint is written from GProblemPolicy::constraints_ through the registry of its hierarchy,
// its wire tag written on save and resolved to its type on load. An unregistered concrete type
// would throw "unknown tag" at the read, so a clean round-trip that reconstructs the constraint
// proves the GEM_REGISTER_ARCHIVABLE registration (GConstraintCombiner, registered in
// GConstraint.cpp).
TEST_CASE(
    "GGenome: a populated individual (registered polymorphic constraint) round-trips through "
    "GArchive",
    "[flat][garchive][individual][polymorphic]"
) {
    using namespace Gem::Weft;
    const std::vector<double> vals{1., -2., 3., -4., 5.};

    auto const make_populated = [&] {
        auto ind = std::make_unique<GSphere>(5);
        ind->setParameterValues<double>(vals);
        ind->addConstraint(GConstraintCombiner());
        REQUIRE(ind->policy()->hasConstraint());
        return ind;
    };

    // Binary codec.
    {
        auto ind = make_populated();
        GBinaryOArchive oa;
        oa &makeNvp("ind", *ind);
        GSphere restored(5);
        GBinaryIArchive ia(oa.str());
        REQUIRE_NOTHROW(ia & makeNvp("ind", restored)); // an unregistered tag would throw here
        CHECK(restored.policy()->hasConstraint()); // the polymorphic constraint was reconstructed
        auto const v = restored.parameterValues<double>();
        CHECK(v == vals);
    }

    // JSON codec.
    {
        auto ind = make_populated();
        GJsonOArchive oa;
        oa &makeNvp("ind", *ind);
        GSphere restored(5);
        GJsonIArchive ia(oa.str());
        REQUIRE_NOTHROW(ia & makeNvp("ind", restored));
        CHECK(restored.policy()->hasConstraint());
        auto const v = restored.parameterValues<double>();
        CHECK(v == vals);
    }
}

/******************************************************************************/
TEST_CASE("GGenome: adapt() mutates within bounds", "[flat]") {
    GSphere ind(8);

    OA::GStandaloneAdaptor adaptor(ind, ind.getAdaptionConfig());
    std::size_t total = 0;
    for(int round = 0; round < 20; ++round) {
        total += adaptor.adapt(ind);

        auto const v = ind.parameterValues<double>();
        REQUIRE(v.size() == 8);
        for(double const x : v) {
            CHECK(x >= -10.); // parameterValues always folds back into the external range
            CHECK(x < 10.);
        }
    }
    CHECK(total > 0); // ad_prob == 1 -> every value is adapted every round
}

/******************************************************************************/
TEST_CASE("GGenome: randomInit stays within bounds and changes values", "[flat]") {
    GSphere ind(10);

    auto const before = ind.parameterValues<double>();

    CHECK(ind.randomInit(ActivityMode::ALL));

    auto const after = ind.parameterValues<double>();
    CHECK(before != after);
    for(double const x : after) {
        CHECK(x >= -10.);
        CHECK(x < 10.);
    }
}

/******************************************************************************/
TEST_CASE(
    "GGenome: randomInit leaves fixed parameters alone unless it is told to draw all",
    "[flat]"
) {
    GGenomeBuilder b;
    b.add<double>(Genome::Bounds{5., 7.}).fixed().init(6.);
    b.add<std::int32_t>(1, Genome::Bounds{0, 1000000}).fixed().init(500000);
    b.add<double>(Genome::Bounds{-10., 10.});
    GSphere ind;
    ind.setGenome(b.build());

    CHECK(ind.randomInit()); // the adapted double is drawn
    CHECK(ind.parameterValues<double>().at(0) == 6.);
    CHECK(ind.parameterValues<std::int32_t>().at(0) == 500000);

    CHECK(ind.randomInit(ActivityMode::ALL));
    CHECK(ind.parameterValues<double>().at(0) != 6.);
    CHECK(ind.parameterValues<std::int32_t>().at(0) != 500000);
}

/******************************************************************************/
TEST_CASE("GGenome: OA stall-reset restores sigma to its seed", "[flat][oa]") {
    GSphere ind(3);

    // The OA-owned config drives both the sigma readout and the stall-reset. It is the
    // config the individual authors; the per-group adaption STATE is OA-owned scratch (held in the
    // individual's own GAuxiliaryStore in a live run) -- here a standalone GAuxiliaryStore, seeded from the config.
    auto cfg = ind.getAdaptionConfig();
    GAuxiliaryStore scratch;
    OA::seedAdaptionState(scratch, cfg);

    // Drive the sigma self-adaption (sigma_adaption_interval defaults to 1 -> sigma adapts every
    // step).
    for(int i = 0; i < 30; ++i) {
        OA::adaptIndividual(ind, scratch, cfg);
    }

    auto const sigma_now = [&] {
        std::vector<double> s =
            OA::readAdaptionSigmas(scratch, cfg, Gem::Geneva::Genome::ChannelTag::DOUBLE);
        REQUIRE(s.size() == 1);
        return s[0];
    };

    const double drifted = sigma_now();
    CHECK(drifted != 0.5); // sigma has evolved away from its seed

    OA::resetAdaptionState(scratch, cfg);
    CHECK(sigma_now() == 0.5); // reset to the configured seed
}

/******************************************************************************/
/**
 * A flat individual mixing a bi-gaussian FP group, an int32 flip group and a bool flip group, used to
 * exercise the flip / bi-gauss adaption paths and their serialisation.
 */
namespace Gem::Tests {

class GMixed : public GGenomeT<GMixed> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "Mixed";

    GMixed() {
        GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-5., 5.})
            .init(2.0); // structure only; the adaptors live on the OA config
        b.add<std::int32_t>(4, Genome::Bounds{-10, 10}).init(3);
        b.add<bool>(5).init(false);
        this->setGenome(b.build());
    }

    /** @brief The OA-owned config: a bi-Gauss adaptor on the FP group, flip adaptors on the int + bool groups. */
    [[nodiscard]] OA::GAdaptionConfig getAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg.groupDouble(0).biGauss(
            {.sigma1 = 0.5,
             .sigma_sigma1 = 0.8,
             .min_sigma1 = 1e-3,
             .max_sigma1 = 2.,
             .sigma2 = 0.5,
             .sigma_sigma2 = 0.8,
             .min_sigma2 = 1e-3,
             .max_sigma2 = 2.,
             .delta = 0.5,
             .sigma_delta = 0.8,
             .min_delta = 0.,
             .max_delta = 2.,
             .adaption_probability = 1.}
        );
        cfg.groupInt32(0).flip({.adaption_probability = 1.0});
        cfg.groupBool(0).flip({.adaption_probability = 1.0});
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/**
 * A flat individual of four int32 groups: three (groups 0–2) adapted by the integer Gauss kernel and
 * one (group 3) by the flip kernel, as GMetaOptimizerIndividualT adapts its integer knobs, so that
 * the test sees both kinds of integer adaption on one channel.
 */
class GInt32Gauss : public GGenomeT<GInt32Gauss> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "Int32Gauss";

    GInt32Gauss() {
        GGenomeBuilder b;
        // Gauss-adapted constrained ints in [-50, 50], own state each (groups 0..2).
        b.add<std::int32_t>(3, Genome::Bounds{-50, 50}).separateGroups().init(0);
        // Flip-adapted constrained ints in [-10, 10], shared state (group 3).
        b.add<std::int32_t>(2, Genome::Bounds{-10, 10}).init(5);
        this->setGenome(b.build());
    }

    /** @brief The OA-owned config: an integer Gauss adaptor on groups 0..2, a flip adaptor on group 3. */
    [[nodiscard]] OA::GAdaptionConfig getAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg.groupInt32(0).int32Gauss(
            {.sigma = 0.2,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
        cfg.groupInt32(1).int32Gauss(
            {.sigma = 0.2,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
        cfg.groupInt32(2).int32Gauss(
            {.sigma = 0.2,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
        cfg.groupInt32(3).flip({.adaption_probability = 1.0});
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/**
 * A flat individual with MANY single-value double groups (separateGroups()). Its layout is O(groups),
 * so it makes the transport layout send-once visible: the full layout is sizeable, but every item after
 * the first to a peer carries only a 16-byte layout id.
 */
class GManyGroups : public GGenomeT<GManyGroups> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ManyGroups";

    GManyGroups() {
        build(64);
    }
    explicit GManyGroups(std::size_t n) {
        build(n);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }

private:
    void build(std::size_t n) {
        GGenomeBuilder b;
        b.add<double>(n, Genome::Bounds{-10., 10.})
            .separateGroups(); // n single-value groups -> an O(n) layout
        this->setGenome(b.build());
    }
};

/**
 * @brief A GManyGroups whose LEAF carries an arbitrary amount of problem data of its own (the shape of
 * every real problem definition: GLineFitIndividual's data points, a neural network's training set).
 * That data is in the leaf's member list and therefore rides every full encoding of the
 * individual -- which is exactly what an `evaluation` return must not scale with.
 */
class GBulkyLeaf : public GGenomeT<GBulkyLeaf> {
public:
    static constexpr std::string_view class_name = "BulkyLeaf";
    GBulkyLeaf() = default;
    explicit GBulkyLeaf(std::size_t n_params, std::size_t n_data_points)
      : data_points_(n_data_points, 1.25) {
        GGenomeBuilder b;
        b.add<double>(n_params, Genome::Bounds{-10., 10.}).separateGroups();
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }

private:
    std::vector<double> data_points_; ///< the leaf's own problem data

    friend struct Gem::Common::GReflectiveInterfaceAccess;
    /** @brief The leaf's own member list: its problem data */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::makeMember("data_points_", self.data_points_));
    }
};

/**
 * @brief A GManyGroups with two criteria (the sum of squares and the plain sum), so that a lost or
 * truncated result store is visible in a round trip.
 */
class GTwoCriteria : public GGenomeT<GTwoCriteria> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "TwoCriteria";

    GTwoCriteria() {
        GGenomeBuilder b;
        b.add<double>(8, Genome::Bounds{-10., 10.}).separateGroups();
        this->setGenome(b.build());
        this->setNumberOfResults(2);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {
            std::ranges::fold_left(
                v | std::views::transform([](double x) { return x * x; }),
                0.,
                std::plus{}
            ),
            std::ranges::fold_left(v, 0., std::plus{})
        };
    }
};

} // namespace Gem::Tests

using Gem::Tests::GManyGroups;
using Gem::Tests::GMixed;

/******************************************************************************/
TEST_CASE("GGenome: flip adaptor mutates int32 and bool channels", "[flat][flip]") {
    GMixed ind;

    auto const i_before = ind.parameterValues<std::int32_t>();
    auto const b_before = ind.parameterValues<bool>();
    REQUIRE(i_before.size() == 4);
    REQUIRE(b_before.size() == 5);

    bool int_changed = false;
    bool bool_changed = false;
    OA::GStandaloneAdaptor adaptor(ind, ind.getAdaptionConfig());
    for(int round = 0; round < 20; ++round) {
        adaptor.adapt(ind);

        auto const i_now = ind.parameterValues<std::int32_t>();
        auto const b_now = ind.parameterValues<bool>();
        for(std::int32_t const x : i_now) {
            CHECK(x >= -10);
            CHECK(x <= 10);
        }
        if(i_now != i_before) {
            int_changed = true;
        }
        if(b_now != b_before) {
            bool_changed = true;
        }
    }
    CHECK(int_changed);
    CHECK(bool_changed);
}

/******************************************************************************/
TEST_CASE("GGenome: bi-gaussian adaptor mutates the FP channel within bounds", "[flat][bigauss]") {
    GMixed ind;

    auto const before = ind.parameterValues<double>();
    REQUIRE(before.size() == 3);

    std::size_t total = 0;
    OA::GStandaloneAdaptor adaptor(ind, ind.getAdaptionConfig());
    for(int round = 0; round < 20; ++round) {
        total += adaptor.adapt(ind);
        auto const v = ind.parameterValues<double>();
        for(double const x : v) {
            CHECK(x >= -5.);
            CHECK(x < 5.);
        }
    }
    CHECK(total > 0);
}

/******************************************************************************/
TEST_CASE(
    "GGenome: a genome adapted by the flip and bi-Gauss kernels round-trips",
    "[flat][flip][bigauss]"
) {
    GMixed ind;
    OA::GStandaloneAdaptor adaptor(ind, ind.getAdaptionConfig());
    for(int i = 0; i < 5; ++i) {
        adaptor.adapt(ind);
    }

    const std::string json = ind.toString(Gem::Common::SerializationMode::JSON);
    GMixed restored;
    restored.fromString(json, Gem::Common::SerializationMode::JSON);

    CHECK_NOTHROW(restored.compare(
        ind,
        Gem::Common::Expectation::EQUALITY,
        Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
    ));
}

using Gem::Tests::GInt32Gauss;

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent stochastic robustness test: the 30-round mutation loop checks Gauss- and flip-group bounds together against the SAME evolving state
TEST_CASE("GGenome: integer Gauss adaptor mutates int32 within bounds", "[flat][intgauss]") {
    GInt32Gauss ind;

    auto const before = ind.parameterValues<std::int32_t>();
    REQUIRE(before.size() == 5); // 3 Gauss + 2 flip

    bool changed = false;
    OA::GStandaloneAdaptor adaptor(ind, ind.getAdaptionConfig());
    for(int round = 0; round < 30; ++round) {
        adaptor.adapt(ind);
        auto const now = ind.parameterValues<std::int32_t>();
        REQUIRE(now.size() == 5);
        for(std::size_t k = 0; k < 3; ++k) { // Gauss group bounds
            CHECK(now[k] >= -50);
            CHECK(now[k] <= 50);
        }
        for(std::size_t k = 3; k < 5; ++k) { // flip group bounds
            CHECK(now[k] >= -10);
            CHECK(now[k] <= 10);
        }
        if(now != before) {
            changed = true;
        }
    }
    CHECK(changed);
}

/******************************************************************************/
TEST_CASE("GGenome: a genome adapted by the integer Gauss kernel round-trips", "[flat][intgauss]") {
    GInt32Gauss ind;
    OA::GStandaloneAdaptor adaptor(ind, ind.getAdaptionConfig());
    for(int i = 0; i < 5; ++i) {
        adaptor.adapt(ind);
    }

    const std::string json = ind.toString(Gem::Common::SerializationMode::JSON);
    GInt32Gauss restored;
    restored.fromString(json, Gem::Common::SerializationMode::JSON);

    CHECK_NOTHROW(restored.compare(
        ind,
        Gem::Common::Expectation::EQUALITY,
        Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
    ));
}

/******************************************************************************/
TEST_CASE(
    "GIndividualFactoryT: one shared layout across N produced individuals",
    "[flat][factory]"
) {
    // A temporary config file. writeConfigFile() generates it from the Config's settings()
    // defaults; get_as<>() then reads it back and produces individuals.
    namespace Fs = std::filesystem;
    const Fs::path base = Gem::Common::Testing::processScratchPath("geneva_flat_factory_tests");
    Fs::create_directories(base);
    const Fs::path cfg = base / "GFactorySphere.json";

    GIndividualFactoryT<GFactorySphere> f(cfg);
    f.writeConfigFile("GFactorySphere test configuration");

    constexpr std::size_t N = 4;
    std::vector<std::shared_ptr<GFactorySphere>> inds;
    for(std::size_t i = 0; i < N; ++i) {
        auto ind = f.get_as<GFactorySphere>();
        REQUIRE(ind);
        inds.push_back(std::move(ind));
    }

    // Every produced individual binds to the SAME shared layout instance (built once).
    std::shared_ptr<const GGenomeLayout> layout0 = inds[0]->layout();
    REQUIRE(layout0);
    for(const auto &ind : inds) {
        CHECK(ind->layout().get() == layout0.get()); // pointer identity: one shared layout
    }

    // The layout reflects the config defaults (par_dim == 5 constrained doubles).
    CHECK(layout0->d.size() == 5);
    CHECK(inds[0]->countParameters<double>() == 5);

    // The value arrays are per-individual (independent): mutating one leaves the others untouched.
    auto const v0_before = inds[0]->parameterValues<double>();
    auto const v1_before = inds[1]->parameterValues<double>();
    CHECK(v0_before == v1_before); // same start values out of the shared genome

    inds[0]->randomInit(ActivityMode::ALL);

    auto const v0_after = inds[0]->parameterValues<double>();
    auto const v1_after = inds[1]->parameterValues<double>();
    CHECK(v0_after != v0_before); // inds[0] changed
    CHECK(v1_after == v1_before); // inds[1] untouched -> independent value storage

    Fs::remove(cfg);
}

/******************************************************************************/
// Wire transport: the layout send-once wire form. These exercise GGenome::save()/load() under an
// active Gem::Courtier::GWireSerializationScope, simulating the server->worker wire path WITHOUT any real
// transport: a server-side registry interns each distinct layout, the first item to a peer carries the
// full layout and every later item only its 16-byte id, and a worker resolves an id-only item from its
// local cache; an id it does not hold makes the load throw.

namespace {
using Gem::Courtier::GWireBlobId;
using Gem::Courtier::GWireBlobRegistry;
using Gem::Courtier::GWireSerializationContext;
using Gem::Courtier::GWireSerializationScope;

GWireBlobId widOf(const GManyGroups &ind) {
    return ind.layout()->layoutId();
}
std::vector<double> valuesOf(GManyGroups &ind) {
    auto const v = ind.parameterValues<double>();
    return v;
}
} // namespace

/******************************************************************************/
TEST_CASE(
    "Wire send-once: first item carries the layout while later items carry only the id",
    "[flat][wire]"
) {
    using mode = Gem::Common::SerializationMode;

    GManyGroups a(64);
    GManyGroups c(64);
    a.randomInit(ActivityMode::ALL);
    c.randomInit(ActivityMode::ALL);
    // Two independently-built genomes of the same shape share one content id.
    REQUIRE(widOf(a) == widOf(c));
    const std::vector<double> a_vals = valuesOf(a);
    const std::vector<double> c_vals = valuesOf(c);

    GWireBlobRegistry server_reg;
    GWireSerializationContext server_ctx;
    server_ctx.enabled = true;
    server_ctx.peer = 1;
    server_ctx.registry = &server_reg;

    std::string s_first;
    std::string s_second;
    {
        GWireSerializationScope const scope(&server_ctx);
        s_first = a.toString(mode::BINARY);  // first to peer 1 -> full layout inline
        s_second = c.toString(mode::BINARY); // same layout id -> id-only
    }
    // The layout was interned once and peer 1 is recorded as holding it.
    CHECK(server_reg.size() == 1);
    CHECK(server_reg.peerHas(1, widOf(a)));
    // The id-only item is materially smaller (the whole O(groups) layout dropped to a 16-byte id).
    CHECK(s_second.size() < s_first.size());

    // Worker side: a fresh cache. The first item installs the layout; the id-only second resolves locally.
    GWireBlobRegistry worker_reg;
    GWireSerializationContext worker_ctx;
    worker_ctx.enabled = true;
    worker_ctx.peer = 0;
    worker_ctx.registry = &worker_reg;

    GManyGroups ra;
    GManyGroups rc;
    {
        GWireSerializationScope const scope(&worker_ctx);
        ra.fromString(s_first, mode::BINARY);
        CHECK(worker_reg.size() == 1); // the worker cached the layout it received
        rc.fromString(s_second, mode::BINARY);
    }
    REQUIRE(ra.layout());
    REQUIRE(rc.layout());
    CHECK(ra.layout()->sameStructure(*a.layout()));
    CHECK(rc.layout()->sameStructure(*c.layout()));
    CHECK(valuesOf(ra) == a_vals);
    CHECK(valuesOf(rc) == c_vals); // id-only item reconstructed its own values + the shared layout
}

/******************************************************************************/
TEST_CASE("Wire send-once: an unresolvable id-only reference throws", "[flat][wire]") {
    using mode = Gem::Common::SerializationMode;

    GManyGroups const a(16);
    GWireBlobRegistry server_reg;
    GWireSerializationContext server_ctx;
    server_ctx.enabled = true;
    server_ctx.peer = 1;
    server_ctx.registry = &server_reg;
    std::string s_idonly;
    {
        GWireSerializationScope const scope(&server_ctx);
        (void)a.toString(mode::BINARY);
        s_idonly = a.toString(mode::BINARY);
    }

    // Empty cache -> the miss cannot be resolved and load() must throw rather than silently produce a
    // wrong/empty layout (a client then returns the item as failed and gets every blob in full again).
    GWireBlobRegistry worker_reg;
    GWireSerializationContext worker_ctx;
    worker_ctx.enabled = true;
    worker_ctx.registry = &worker_reg;
    GManyGroups r;
    {
        GWireSerializationScope const scope(&worker_ctx);
        CHECK_THROWS(r.fromString(s_idonly, mode::BINARY));
    }
}

/******************************************************************************/
/**
 * Id-only items of one layout share one decoded layout instead of decoding the blob for every item,
 * and the decoded layout is used only while the loading endpoint's registry holds the id: an endpoint
 * without the blob still fails, although the process decoded that layout before.
 */
TEST_CASE(
    "Wire send-once: id-only loads share one decoded layout while the registry holds it",
    "[flat][wire]"
) {
    using mode = Gem::Common::SerializationMode;

    GManyGroups a(24);
    a.randomInit(ActivityMode::ALL);
    GWireBlobRegistry server_reg;
    GWireSerializationContext server_ctx;
    server_ctx.enabled = true;
    server_ctx.peer = 1;
    server_ctx.registry = &server_reg;
    std::string s_full;
    std::string s_idonly;
    {
        GWireSerializationScope const scope(&server_ctx);
        s_full = a.toString(mode::BINARY);
        s_idonly = a.toString(mode::BINARY);
    }

    GWireBlobRegistry worker_reg;
    GWireSerializationContext worker_ctx;
    worker_ctx.enabled = true;
    worker_ctx.registry = &worker_reg;
    GManyGroups r0;
    GManyGroups r1;
    GManyGroups r2;
    {
        GWireSerializationScope const scope(&worker_ctx);
        r0.fromString(s_full, mode::BINARY);
        r1.fromString(s_idonly, mode::BINARY);
        r2.fromString(s_idonly, mode::BINARY);
    }
    REQUIRE(r1.layout());
    CHECK(r1.layout().get() == r2.layout().get());
    CHECK(r1.layout()->sameStructure(*a.layout()));
    CHECK(valuesOf(r2) == valuesOf(a));

    GWireBlobRegistry other_reg;
    GWireSerializationContext other_ctx;
    other_ctx.enabled = true;
    other_ctx.registry = &other_reg;
    GManyGroups r3;
    {
        GWireSerializationScope const scope(&other_ctx);
        CHECK_THROWS(r3.fromString(s_idonly, mode::BINARY));
    }
}

/******************************************************************************/
TEST_CASE(
    "Wire send-once: default-off encoding is self-contained and interoperable",
    "[flat][wire]"
) {
    using mode = Gem::Common::SerializationMode;

    GManyGroups a(32);
    a.randomInit(ActivityMode::ALL);
    const std::vector<double> a_vals = valuesOf(a);

    // No active scope -> the self-contained full-layout form (the checkpoint / file path).
    const std::string s_full = a.toString(mode::BINARY);

    GManyGroups r;
    r.fromString(s_full, mode::BINARY); // loads with no scope
    REQUIRE(r.layout());
    CHECK(r.layout()->sameStructure(*a.layout()));
    CHECK(valuesOf(r) == a_vals);

    // A self-contained (interned=false) stream also loads fine UNDER a worker scope (the tag, not the
    // reader's scope, decides the form).
    GWireBlobRegistry worker_reg;
    GWireSerializationContext worker_ctx;
    worker_ctx.enabled = true;
    worker_ctx.registry = &worker_reg;
    GManyGroups r2;
    {
        GWireSerializationScope const scope(&worker_ctx);
        r2.fromString(s_full, mode::BINARY);
    }
    CHECK(r2.layout()->sameStructure(*a.layout()));
    CHECK(valuesOf(r2) == a_vals);
    CHECK(worker_reg.empty()); // a full-form stream does not populate the cache by id
}

/******************************************************************************/
TEST_CASE(
    "In-place return-reconciliation primitives keep genome / relocate nothing",
    "[flat][identity]"
) {
    // Direct guard for the two GProcessable primitives that make the networked reconciliation
    // pointer-stable (the demo-container policy tests exercise only the clone-and-replace FALLBACK, not
    // the geneva overrides):
    //   - absorbResultsFrom(): the server keeps THIS element's genome (+ scratch) and takes only results;
    //   - loadContentFrom():   a full in-place deep copy (genome + results) without relocation.
    GManyGroups server_item(24);
    server_item.randomInit(ActivityMode::ALL);
    const std::vector<double> server_vals = valuesOf(server_item);

    // A returned worker result with a DIFFERENT genome (independent RNG draw off the shared stream), so
    // "genome kept" vs "genome taken" is observable; processed, so it carries a result + status.
    auto returned = server_item.clone<GManyGroups>();
    returned->randomInit(ActivityMode::ALL);
    returned->process();
    REQUIRE(returned->is_processed());
    const std::vector<double> returned_vals = valuesOf(*returned);
    const double returned_fitness = returned->storedResult(0).rawFitness();
    REQUIRE(
        server_vals != returned_vals
    ); // the two genomes really differ (guards the checks below)

    // absorbResultsFrom(): results absorbed, genome KEPT.
    server_item.absorbResultsFrom(*returned);
    CHECK(server_item.is_processed());
    CHECK(server_item.storedResult(0).rawFitness() == returned_fitness);
    CHECK(valuesOf(server_item) == server_vals); // genome untouched (`evaluation` semantics)

    // loadContentFrom(): a full deep copy into the object itself, which returns true for a geneva
    // individual (that the networked refill keeps elements at their addresses is checked over a
    // real loopback in "Networked reconciliation keeps population elements at stable addresses").
    GManyGroups failed(24);
    failed.randomInit(ActivityMode::ALL);
    const bool did_load = failed.loadContentFrom(*returned);
    CHECK(did_load);                          // geneva supports loading in place
    CHECK(valuesOf(failed) == returned_vals); // now a full copy of the source's genome
    CHECK(failed.is_processed());
    CHECK(failed.storedResult(0).rawFitness() == returned_fitness);
}

/******************************************************************************/
TEST_CASE("An evaluation return is small and does not scale with the individual", "[flat][wire]") {
    // The point of the `evaluation` message: a worker that only evaluated has two outputs to report, and
    // the frame it sends back is the size of those two outputs -- NOT the size of the individual, and in
    // particular NOT growing with whatever problem data the leaf class carries (an individual with
    // its genome branch omitted would ship every derived leaf member and the pre-/post-processors
    // and shared policy the server already holds).
    namespace Courtier = Gem::Courtier;
    using mode = Gem::Common::SerializationMode;

    // Two individuals with the SAME parameter count but wildly different leaf data.
    auto lean = std::make_unique<Gem::Tests::GBulkyLeaf>(/*n_params=*/32, /*n_data_points=*/1);
    auto bulky = std::make_unique<Gem::Tests::GBulkyLeaf>(/*n_params=*/32, /*n_data_points=*/20000);
    lean->process();
    bulky->process();
    REQUIRE(lean->is_processed());
    REQUIRE(bulky->is_processed());

    const std::size_t lean_item_size = lean->toString(mode::BINARY).size();
    const std::size_t bulky_item_size = bulky->toString(mode::BINARY).size();
    REQUIRE(bulky_item_size > 10 * lean_item_size); // the leaf data really does dominate

    // Build the RESULT frame each of them produces, exactly as a worker client does.
    auto const frame_size = [](std::unique_ptr<GGenome> item) {
        Courtier::GCommandContainerT<GGenome> frame{Courtier::GFrameKind::WORK, std::move(item)};
        Courtier::makeReturnFrame(frame);
        CHECK(frame.kind() == Courtier::GFrameKind::RESULT);
        CHECK(
            frame.tag() ==
            static_cast<std::uint32_t>(Gem::Geneva::Genome::GenevaCommand::EVALUATION)
        );
        CHECK(frame.item() == nullptr); // no individual travels back
        REQUIRE(frame.libraryPayload() != nullptr);
        return Courtier::containerToString(frame, mode::BINARY).size();
    };
    const std::size_t lean_return = frame_size(std::move(lean));
    const std::size_t bulky_return = frame_size(std::move(bulky));

    WARN(
        "evaluation return: lean item=" << lean_item_size << " -> return=" << lean_return
                                        << " | bulky item=" << bulky_item_size
                                        << " -> return=" << bulky_return
    );

    // Smaller than the item it reports on ...
    CHECK(lean_return < lean_item_size);
    CHECK(bulky_return < bulky_item_size);
    // ... and INDEPENDENT of the leaf's data size: the two returns are byte-for-byte the same size.
    CHECK(lean_return == bulky_return);
}

/******************************************************************************/
TEST_CASE("An evaluation return carries the computed results to the live slot", "[flat][wire]") {
    // The round-trip contract of the `evaluation` message: the worker's results and invalidity
    // arrive, and NOTHING else about the server-side element is disturbed -- its parameters, its shared
    // layout and its lifecycle stay the server's own.
    namespace Courtier = Gem::Courtier;
    using mode = Gem::Common::SerializationMode;

    GManyGroups server_item(16);
    server_item.randomInit(ActivityMode::ALL);
    const std::vector<double> server_vals = valuesOf(server_item);
    server_item.setCorrelationId(4711);

    // The worker's copy is evaluated on a DIFFERENT genome, so "the server keeps its own" is observable.
    auto worker_copy = server_item.clone<GManyGroups>();
    worker_copy->randomInit(ActivityMode::ALL);
    worker_copy->process();
    const double worker_fitness = worker_copy->storedResult(0).rawFitness();

    Courtier::GCommandContainerT<GGenome> frame{Courtier::GFrameKind::WORK, std::move(worker_copy)};
    Courtier::makeReturnFrame(frame);
    CHECK(
        frame.outcome().correlation_id == 4711
    ); // the routing token rides the frame, not the item

    // Wire round-trip, then apply to the live element exactly as the consumer's checkin() does.
    Courtier::GCommandContainerT<GGenome> received{Courtier::GFrameKind::NONE};
    REQUIRE_NOTHROW(
        Courtier::containerFromString(
            Courtier::containerToString(frame, mode::BINARY),
            received,
            mode::BINARY
        )
    );
    REQUIRE(received.libraryPayload() != nullptr);

    server_item.applyProcessingOutcome(received.outcome());
    Courtier::GWireProtocolT<GGenome>::applyReturn(
        server_item,
        received.tag(),
        received.libraryPayload(),
        nullptr
    );

    CHECK(server_item.is_processed());
    CHECK(server_item.storedResult(0).rawFitness() == worker_fitness); // the results arrived ...
    CHECK(valuesOf(server_item) == server_vals);                       // ... and nothing else moved
}

/******************************************************************************/
namespace {
/** @brief Checks that @p restored carries the results, status and vetoes of @p original */
void checkTypedHalf(const GGenome &restored, const GGenome &original) {
    CHECK(restored.is_processed());
    REQUIRE(restored.numberOfResults() == 2);
    for(std::size_t i = 0; i < 2; ++i) {
        CHECK(restored.storedResult(i).rawFitness() == original.storedResult(i).rawFitness());
        CHECK(
            restored.storedResult(i).transformedFitness() ==
            original.storedResult(i).transformedFitness()
        );
    }
    CHECK(restored.mayBePreProcessed() == original.mayBePreProcessed());
    CHECK(restored.mayBePostProcessed() == original.mayBePostProcessed());
}
} // namespace

/******************************************************************************/
TEST_CASE(
    "GGenome: results and vetoes survive the checkpoint form in both codecs",
    "[flat][serialize][results]"
) {
    // compare() does not look at the results, so a round trip that compares equal says nothing
    // about them: they are checked one by one.
    using mode = Gem::Common::SerializationMode;
    Gem::Tests::GTwoCriteria ind;
    ind.randomInit(ActivityMode::ALL);
    ind.vetoPostProcessing(true);
    ind.process();
    REQUIRE(ind.is_processed());
    REQUIRE(ind.storedResult(1).rawFitness() != ind.storedResult(0).rawFitness());

    for(auto const m : {mode::BINARY, mode::JSON}) {
        Gem::Tests::GTwoCriteria restored;
        REQUIRE_NOTHROW(restored.fromString(ind.toString(m), m));
        checkTypedHalf(restored, ind);
        CHECK_NOTHROW(restored.compare(
            ind,
            Gem::Common::Expectation::EQUALITY,
            Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
        ));
    }
}

/******************************************************************************/
TEST_CASE("GGenome: the vetoes are part of the compared state", "[flat][compare]") {
    Gem::Tests::GTwoCriteria const a;
    auto b = a.clone<Gem::Tests::GTwoCriteria>();
    CHECK_NOTHROW(
        b->compare(a, Gem::Common::Expectation::EQUALITY, Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE)
    );
    b->vetoPreProcessing(true);
    CHECK_THROWS(
        b->compare(a, Gem::Common::Expectation::EQUALITY, Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE)
    );
    b->vetoPreProcessing(false);
    b->vetoPostProcessing(true);
    CHECK_THROWS(
        b->compare(a, Gem::Common::Expectation::EQUALITY, Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE)
    );
}

/******************************************************************************/
TEST_CASE(
    "GGenome: a WORK frame and a whole-individual return carry results and vetoes",
    "[flat][wire][results]"
) {
    // The wire form of the whole individual: a WORK frame to the worker, and the
    // `evaluated_and_modified` return that ships the individual back and is applied to the slot.
    namespace Courtier = Gem::Courtier;
    using mode = Gem::Common::SerializationMode;

    Gem::Tests::GTwoCriteria server_item;
    server_item.randomInit(ActivityMode::ALL);
    server_item.vetoPostProcessing(true);
    server_item.mark_as_due_for_processing();

    // Server -> worker
    Courtier::GCommandContainerT<GGenome> const work{
        Courtier::GFrameKind::WORK,
        server_item.clone<Gem::Tests::GTwoCriteria>()
    };
    Courtier::GCommandContainerT<GGenome> received_work{Courtier::GFrameKind::NONE};
    REQUIRE_NOTHROW(
        Courtier::containerFromString(
            Courtier::containerToString(work, mode::BINARY),
            received_work,
            mode::BINARY
        )
    );
    auto worker_item = received_work.releaseItem();
    REQUIRE(worker_item != nullptr);
    CHECK(worker_item->numberOfResults() == 2);
    CHECK_FALSE(worker_item->mayBePostProcessed());

    // The worker evaluates and ships the whole individual back
    worker_item->process();
    REQUIRE(worker_item->is_processed());
    const auto worker_copy = worker_item->clone<GGenome>();
    Courtier::GCommandContainerT<GGenome> result{Courtier::GFrameKind::NONE};
    result.reset(Courtier::GFrameKind::RESULT);
    result.setTag(static_cast<std::uint32_t>(GenevaCommand::EVALUATED_AND_MODIFIED));
    result.setOutcome(worker_item->processingOutcome());
    result.setItem(std::move(worker_item));
    Courtier::GCommandContainerT<GGenome> received{Courtier::GFrameKind::NONE};
    REQUIRE_NOTHROW(
        Courtier::containerFromString(
            Courtier::containerToString(result, mode::BINARY),
            received,
            mode::BINARY
        )
    );
    REQUIRE(received.item() != nullptr);

    // Server: applied to the live slot
    Courtier::GWireProtocolT<GGenome>::applyReturn(
        server_item,
        received.tag(),
        nullptr,
        received.item()
    );
    checkTypedHalf(server_item, *worker_copy);
}

/******************************************************************************/
namespace Gem::Tests {

/**
 * @brief A GNetworkedConsumerT with no real transport, exposing the endpoints and the late-return
 * knobs so a test can drive the dispatch machinery directly (mirrors the courtier suite's harness).
 */
class GLateReturnConsumer : public Gem::Courtier::GNetworkedConsumerT<GGenome> {
public:
    using Gem::Courtier::GNetworkedConsumerT<GGenome>::checkout;
    using Gem::Courtier::GNetworkedConsumerT<GGenome>::checkin;
    using Gem::Courtier::GNetworkedConsumerT<GGenome>::retainedOriginalCount;
};

} // namespace Gem::Tests

TEST_CASE(
    "A late evaluation return is applied to the retained original",
    "[flat][wire][latereturn]"
) {
    // A LATE `evaluation` -- one whose batch has already been
    // reconciled, so the live element is gone -- is applied to the clone the consumer retained for
    // exactly this case. The result is a complete individual (the retained genome plus the worker's
    // computed results) that the algorithm can reap, instead of a dropped evaluation.
    namespace Courtier = Gem::Courtier;
    using namespace std::chrono_literals;

    Gem::Tests::GLateReturnConsumer consumer;
    // The submitter's late returns are kept, so un-returned originals are retained
    consumer.applyNetworkedConfig(
        Courtier::GNetworkedConsumerConfig{.late_return_capacity_factor = 4.}
    );

    constexpr std::size_t N = 3;
    constexpr std::size_t VICTIM =
        1; // first dispatch round -> batch id 0 -> correlation id == slot index
    std::vector<std::unique_ptr<GGenome>> batch;
    for(std::size_t i = 0; i < N; ++i) {
        auto ind = std::make_unique<GManyGroups>(8);
        ind->randomInit(ActivityMode::ALL);
        batch.push_back(std::move(ind));
    }
    auto const victim_vals = batch[VICTIM]->parameterValues<double>();

    // Drive the batch, abandoning the victim slot forever: the other two return and give the
    // submitter its return times, the batch (which may close with half of it back) closes once its
    // limit has passed, and the victim's original is retained under its correlation id.
    std::atomic<bool> finished{false};
    std::jthread driver([&] {
        auto policy = Courtier::GSubmissionPolicy::population();
        policy.min_evaluated_share = 0.5;
        consumer.processBatch(
            std::span<std::unique_ptr<GGenome>>(batch.data(), batch.size()),
            policy
        );
        finished.store(true);
    });
    std::unique_ptr<GGenome> slow_worker_copy;
    while(not finished.load()) {
        auto p = consumer.checkout();
        if(not p) {
            std::this_thread::sleep_for(1ms);
            continue;
        }
        if(p->correlationId() == VICTIM) {
            // The slow worker keeps computing and never checks in, so the slot is still unreturned
            // when the batch retires.
            if(not slow_worker_copy) {
                slow_worker_copy = std::move(p);
            }
            continue;
        }
        p->process();
        consumer.checkin(std::move(p));
    }
    driver.join();
    REQUIRE(slow_worker_copy);
    REQUIRE(consumer.retainedOriginalCount() == 1);

    // The slow worker finally finishes and answers with an `evaluation` -- results only, no individual.
    slow_worker_copy->process();
    const double late_fitness = slow_worker_copy->storedResult(0).rawFitness();
    Courtier::GCommandContainerT<GGenome> frame{
        Courtier::GFrameKind::WORK,
        std::move(slow_worker_copy)
    };
    Courtier::makeReturnFrame(frame);
    REQUIRE(frame.item() == nullptr); // it really is the payload-only message
    consumer.checkin(std::move(frame));

    // It was applied to the retained clone and parked, not dropped.
    CHECK(consumer.lateReturnDroppedCount() == 0);
    auto reaped = consumer.getLateReturns({0, 0});
    REQUIRE(reaped.size() == 1);
    CHECK(reaped[0]->is_processed());
    auto *reaped_genome = dynamic_cast<GGenome *>(reaped[0].get());
    REQUIRE(reaped_genome != nullptr);
    CHECK(reaped_genome->storedResult(0).rawFitness() == late_fitness); // the worker's result ...
    auto const reaped_vals = reaped_genome->parameterValues<double>();
    CHECK(reaped_vals == victim_vals); // ... on the retained genome
}

/******************************************************************************/
TEST_CASE("Wire send-once: a worker never references a blob by id", "[flat][wire][regression]") {
    // A full return re-encodes the genome on the WORKER, so the send-once machinery runs in the return
    // direction too -- and there it MUST NOT intern. Interning is a source-side optimization: the
    // worker's ack bookkeeping is its own, so it cannot see the SERVER evict a blob from its bounded
    // registry, and an id-only return referencing an evicted blob is unresolvable (the server is the
    // source). This pins the rule that a returning endpoint always inlines.
    using mode = Gem::Common::SerializationMode;

    GManyGroups original(40);
    original.randomInit(ActivityMode::ALL);

    GWireBlobRegistry server_reg;
    GWireSerializationContext server_ctx;
    server_ctx.enabled = true;
    server_ctx.peer = 1;
    server_ctx.registry = &server_reg;

    // Server -> worker: the first dispatch carries the layout in full.
    std::string submitted;
    {
        GWireSerializationScope const scope(&server_ctx);
        submitted = original.toString(mode::BINARY);
    }

    GWireBlobRegistry worker_reg;
    GWireSerializationContext worker_ctx;
    worker_ctx.enabled = true;
    worker_ctx.peer = 0; // the single upstream server
    worker_ctx.registry = &worker_reg;
    worker_ctx.may_intern_blobs = false; // as every worker client configures itself

    GManyGroups on_worker;
    {
        GWireSerializationScope const scope(&worker_ctx);
        on_worker.fromString(submitted, mode::BINARY);
    }
    on_worker.process();

    // Worker -> server, twice: the first return may still carry the layout, the second must be id-only.
    std::string first_return;
    std::string second_return;
    {
        GWireSerializationScope const scope(&worker_ctx);
        first_return = on_worker.toString(mode::BINARY);
        second_return = on_worker.toString(mode::BINARY);
    }
    CHECK(second_return.size() == first_return.size()); // neither is an id-only reference
    CHECK(worker_reg.trackedPeers() == 0); // the worker recorded no acks toward the server

    // Both decode on a server whose registry has been CLEARED in the meantime -- the situation a bounded
    // registry produces when it evicts. An id-only return would be unresolvable here and throw.
    server_reg.clear();
    {
        GWireSerializationScope const scope(&server_ctx);
        GManyGroups back1;
        REQUIRE_NOTHROW(back1.fromString(first_return, mode::BINARY));
        GManyGroups back2;
        REQUIRE_NOTHROW(back2.fromString(second_return, mode::BINARY));
        CHECK(back2.layout()->sameStructure(*original.layout()));
    }
}

/******************************************************************************/
TEST_CASE("Wire send-once: large-genome wire-size before/after", "[flat][wire]") {
    // Quantifies the headline win on a large structured genome (2000 single-value groups -> an O(2000)
    // layout): the per-item wire size for the submit direction, full layout vs id-only.
    using mode = Gem::Common::SerializationMode;

    GManyGroups big(2000);
    big.randomInit(ActivityMode::ALL);

    // --- submit direction ---
    // Self-contained full encoding (no scope) -- the size before send-once.
    const std::size_t full_submit = big.toString(mode::BINARY).size();

    // Send-once: the first item to a peer carries the full layout, every later one only the 16-byte id.
    GWireBlobRegistry server_reg;
    GWireSerializationContext server_ctx;
    server_ctx.enabled = true;
    server_ctx.peer = 1;
    server_ctx.registry = &server_reg;
    std::size_t first_submit = 0;
    std::size_t idonly_submit = 0;
    {
        GWireSerializationScope const scope(&server_ctx);
        first_submit = big.toString(mode::BINARY).size();  // present=true (carries the layout)
        idonly_submit = big.toString(mode::BINARY).size(); // id-only
    }

    WARN(
        "Wire size (2000-group genome, binary bytes):"
        << "\n  submit  full=" << full_submit << "  first=" << first_submit << "  id-only="
        << idonly_submit << "  (id-only is " << (100 * idonly_submit / full_submit) << "% of full)"
    );

    // The id-only submit drops the whole O(2000) layout, keeping only the values + a 16-byte id.
    CHECK(idonly_submit < full_submit);
    // The first send still carries the whole O(2000) layout: it is essentially the size of the
    // self-contained full encoding and dwarfs the id-only form. It is in fact a handful of bytes SMALLER
    // than the self-contained encoding, because a wire submit additionally omits the OA scratch (the
    // GAuxiliaryStore) that the self-contained encoding serializes by value -- so the meaningful pin is
    // that the first send is NOT the compressed id-only form, differing from `full` only by that tiny
    // omitted-scratch delta.
    CHECK(first_submit > idonly_submit);
    CHECK(full_submit >= first_submit);
    CHECK(full_submit - first_submit < 256);
}

/******************************************************************************/
TEST_CASE(
    "Wire send-once over a real websocket loopback returns every item and interns one layout",
    "[flat][wire][net]"
) {
    // The layout send-once form on the live websocket path: a population of identically structured
    // flat individuals is evaluated over real sockets by several clients; every item comes back
    // processed with its whole genome, and the server's blob store holds one layout. That the layout
    // goes to each client only once is not visible here (the store keys by content id, so it would
    // hold one layout also if every item carried it); the registries' per-peer bookkeeping is checked
    // without sockets above.
    namespace Courtier = Gem::Courtier;
    namespace Consumers = Gem::Courtier::Consumers;
    constexpr auto BIN = Gem::Common::SerializationMode::BINARY;

    constexpr std::size_t N = 100;
    std::vector<std::unique_ptr<GGenome>> items;
    items.reserve(N);
    for(std::size_t i = 0; i < N; ++i) {
        auto ind = std::make_unique<GManyGroups>(40); // all share one layout structure -> one id
        ind->randomInit(ActivityMode::ALL);
        items.push_back(std::move(ind));
    }

    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_server_threads = 2,
    };
    config.client_prefetch_depth = 4;
    auto const consumer = std::make_shared<Courtier::GWebsocketConsumerT<GGenome>>(config);
    consumer->startServer();
    config.port = consumer->port(); // the server chose a free port; its clients are told

    constexpr std::size_t N_CLIENTS = 3;
    std::vector<std::shared_ptr<Consumers::GWebsocketClientT<GGenome>>> clients;
    std::vector<std::thread> client_threads;
    std::atomic<bool> any_threw{false};
    for(std::size_t c = 0; c < N_CLIENTS; ++c) {
        auto const client = std::make_shared<Consumers::GWebsocketClientT<GGenome>>(config);
        clients.push_back(client);
        client_threads.emplace_back([client, &any_threw] {
            try {
                client->run();
            }
            catch(...) {
                any_threw.store(true);
            }
        });
    }

    consumer->processBatch(
        std::span<std::unique_ptr<GGenome>>(items.data(), items.size()),
        Courtier::GSubmissionPolicy::allValues()
    );

    for(auto const &client : clients) {
        client->flagCloseRequested();
    }
    for(auto &t : client_threads) {
        if(t.joinable()) {
            t.join();
        }
    }

    std::size_t processed = 0;
    std::size_t with_genome = 0;
    for(const auto &it : items) {
        if(it && it->is_processed()) {
            ++processed;
        }
        if(it && it->countParameters<double>() == 40) {
            ++with_genome;
        }
    }
    CHECK(processed == N);   // correctness: every item came back evaluated
    CHECK(with_genome == N); // `evaluation` returns must still leave each item with its full genome

    // One layout, interned by its content id, served the whole population
    CHECK(consumer->internedBlobCount() == 1);

    consumer->stopServer();
    CHECK_FALSE(any_threw.load());
}

/******************************************************************************/
TEST_CASE(
    "Networked reconciliation keeps population elements at stable addresses",
    "[flat][wire][net][identity]"
) {
    // The in-place return reconciliation: a networked return must be
    // absorbed INTO the originally-submitted population element, keeping its heap address, rather than
    // swapping the deserialized return in (which would free the original and relocate it). Address
    // stability is what lets a per-individual prefetch hold a snapshot of population addresses across a
    // submission -- if checkin() ever reverts to `slot = std::move(returned)`, the recorded addresses
    // change and this fails.
    namespace Courtier = Gem::Courtier;
    namespace Consumers = Gem::Courtier::Consumers;
    constexpr auto BIN = Gem::Common::SerializationMode::BINARY;

    constexpr std::size_t N = 60;
    std::vector<std::unique_ptr<GGenome>> items;
    items.reserve(N);
    for(std::size_t i = 0; i < N; ++i) {
        auto ind = std::make_unique<GManyGroups>(16);
        ind->randomInit(ActivityMode::ALL);
        items.push_back(std::move(ind));
    }

    // Snapshot the object addresses BEFORE submission -- the fix must leave every one of them unchanged.
    const auto addrs_before =
        items | std::views::transform([](const auto &it) -> const GGenome * { return it.get(); }) |
        std::ranges::to<std::vector<const GGenome *>>();

    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_server_threads = 2,
    };
    config.client_prefetch_depth = 4;
    auto const consumer = std::make_shared<Courtier::GWebsocketConsumerT<GGenome>>(config);
    consumer->startServer();
    config.port = consumer->port(); // the server chose a free port; its clients are told

    constexpr std::size_t N_CLIENTS = 3;
    std::vector<std::shared_ptr<Consumers::GWebsocketClientT<GGenome>>> clients;
    std::vector<std::thread> client_threads;
    std::atomic<bool> any_threw{false};
    for(std::size_t c = 0; c < N_CLIENTS; ++c) {
        auto const client = std::make_shared<Consumers::GWebsocketClientT<GGenome>>(config);
        clients.push_back(client);
        client_threads.emplace_back([client, &any_threw] {
            try {
                client->run();
            }
            catch(...) {
                any_threw.store(true);
            }
        });
    }

    consumer->processBatch(
        std::span<std::unique_ptr<GGenome>>(items.data(), items.size()),
        Courtier::GSubmissionPolicy::allValues()
    );

    for(auto const &client : clients) {
        client->flagCloseRequested();
    }
    for(auto &t : client_threads) {
        if(t.joinable()) {
            t.join();
        }
    }

    std::size_t processed = 0;
    std::size_t stable_address = 0;
    std::size_t with_genome = 0;
    for(std::size_t i = 0; i < items.size(); ++i) {
        if(items[i] && items[i]->is_processed()) {
            ++processed;
        }
        if(items[i].get() == addrs_before[i]) {
            ++stable_address; // the original object was reconciled in place, not swapped out
        }
        if(items[i] && items[i]->countParameters<double>() == 16) {
            ++with_genome;
        }
    }
    CHECK(processed == N);      // every item came back evaluated
    CHECK(stable_address == N); // and at its ORIGINAL heap address (in-place reconciliation)
    CHECK(with_genome == N);    // an `evaluation` return still leaves each item its full genome

    consumer->stopServer();
    Courtier::GConsumerRegistryT<GGenome>::instance().clear();
    CHECK_FALSE(any_threw.load());
}

/******************************************************************************/
TEST_CASE(
    "Wire send-once: many distinct layouts under a bounded registry stay correct",
    "[flat][wire][net]"
) {
    // Dynamic-structure stress: a population mixing SEVERAL distinct genome structures (so the server
    // interns several layouts -- the same thing a NEAT-style run does as architectures evolve), evaluated
    // over real sockets with the server's layout cache bounded BELOW the number of distinct structures.
    // That forces least-recently-used eviction mid-run; the eviction-clears-acks rule then makes the
    // server re-inline an evicted layout on its next use. Every item must still come back processed.
    namespace Courtier = Gem::Courtier;
    namespace Consumers = Gem::Courtier::Consumers;
    constexpr auto BIN = Gem::Common::SerializationMode::BINARY;

    const std::vector<std::size_t> sizes{8, 16, 24, 32}; // four distinct layout structures
    constexpr std::size_t N = 80;
    std::vector<std::unique_ptr<GGenome>> items;
    items.reserve(N);
    for(std::size_t i = 0; i < N; ++i) {
        auto ind = std::make_unique<GManyGroups>(sizes[i % sizes.size()]);
        ind->randomInit(ActivityMode::ALL);
        items.push_back(std::move(ind));
    }

    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_server_threads = 2,
    };
    config.client_prefetch_depth = 4;
    auto const consumer = std::make_shared<Courtier::GWebsocketConsumerT<GGenome>>(config);
    consumer->setInternedBlobCapacity(2); // below the 4 distinct layouts -> eviction is forced
    consumer->startServer();
    config.port = consumer->port(); // the server chose a free port; its clients are told

    constexpr std::size_t N_CLIENTS = 3;
    std::vector<std::shared_ptr<Consumers::GWebsocketClientT<GGenome>>> clients;
    std::vector<std::thread> client_threads;
    std::atomic<bool> any_threw{false};
    for(std::size_t c = 0; c < N_CLIENTS; ++c) {
        auto const client = std::make_shared<Consumers::GWebsocketClientT<GGenome>>(config);
        clients.push_back(client);
        client_threads.emplace_back([client, &any_threw] {
            try {
                client->run();
            }
            catch(...) {
                any_threw.store(true);
            }
        });
    }

    consumer->processBatch(
        std::span<std::unique_ptr<GGenome>>(items.data(), items.size()),
        Courtier::GSubmissionPolicy::allValues()
    );

    for(auto const &client : clients) {
        client->flagCloseRequested();
    }
    for(auto &t : client_threads) {
        if(t.joinable()) {
            t.join();
        }
    }

    std::size_t processed = 0;
    std::size_t with_genome = 0;
    for(std::size_t i = 0; i < items.size(); ++i) {
        if(items[i] && items[i]->is_processed()) {
            ++processed;
        }
        // Each item must come back with ITS OWN (correctly-sized) genome, even across eviction + the
        // varying layouts -- not an empty or a wrong-layout genome.
        if(items[i] && items[i]->countParameters<double>() == sizes[i % sizes.size()]) {
            ++with_genome;
        }
    }
    CHECK(processed == N);                     // correct despite eviction + re-inline mid-run
    CHECK(with_genome == N);                   // each item kept its own full genome
    CHECK(consumer->internedBlobCount() <= 2); // the capacity bound was honoured

    consumer->stopServer();
    CHECK_FALSE(any_threw.load());
}

/******************************************************************************/
// A pre- or a post-processor that runs on a client changes the individual there. The networked
// return must carry the changed parameters back to the server's element, with the fitness computed
// for them.
namespace Gem::Tests {

/** @brief A pre-processor that moves every double parameter to 1.5 before the evaluation. */
class GMovingPreProcessor final
  : public Gem::Common::GReflectiveInterfaceT<
        GMovingPreProcessor,
        Gem::Common::GSerializableFunctionObjectT<GGenome>> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GenomeTestsMovingPreProcessor";

protected:
    bool process_(GGenome &p) override {
        p.setParameterValues<double>(std::vector<double>(p.countParameters<double>(), 1.5));
        return true;
    }
};

/**
 * @brief A post-processor that refines an evaluated individual the way the shipped post-optimizer
 * does: it evaluates a copy with every double parameter at 0.5 and loads that copy's parameters
 * and fitness into the individual.
 */
class GMovingPostProcessor final
  : public Gem::Common::GReflectiveInterfaceT<
        GMovingPostProcessor,
        Gem::Common::GSerializableFunctionObjectT<GGenome>> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GenomeTestsMovingPostProcessor";

protected:
    bool process_(GGenome &p) override {
        auto moved = p.clone<GGenome>();
        moved->clearPostProcessor();
        moved->setParameterValues<double>(
            std::vector<double>(moved->countParameters<double>(), 0.5)
        );
        moved->mark_as_due_for_processing();
        moved->process();
        p.cannibalize(*moved);
        return true;
    }
};

/**
 * @brief A post-processor that runs a small local search on the client: it halves one parameter
 * at a time and keeps the step when the evaluated copy is better (a sum of squares is, for every
 * value that is not 0).
 */
class GLocalSearchPostProcessor final
  : public Gem::Common::GReflectiveInterfaceT<
        GLocalSearchPostProcessor,
        Gem::Common::GSerializableFunctionObjectT<GGenome>> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GenomeTestsLocalSearchPostProcessor";

protected:
    bool process_(GGenome &p) override {
        for(std::size_t k = 0; k < p.countParameters<double>(); ++k) {
            auto step = p.clone<GGenome>();
            step->clearPostProcessor();
            auto values = step->parameterValues<double>();
            values[k] /= 2.;
            step->setParameterValues<double>(values);
            step->mark_as_due_for_processing();
            step->process();
            if(step->rawFitness(0) < p.rawFitness(0)) {
                p.cannibalize(*step);
            }
        }
        return true;
    }
};

/** @brief A post-processor that leaves the individual as it is. */
class GKeepingPostProcessor final
  : public Gem::Common::GReflectiveInterfaceT<
        GKeepingPostProcessor,
        Gem::Common::GSerializableFunctionObjectT<GGenome>> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GenomeTestsKeepingPostProcessor";

protected:
    bool process_(GGenome &) override {
        return true;
    }
};

/**
 * @brief A post-processor that gives the individual another layout (wider bounds) and keeps its
 * internal values: only the layout changes.
 */
class GRelayoutPostProcessor final
  : public Gem::Common::GReflectiveInterfaceT<
        GRelayoutPostProcessor,
        Gem::Common::GSerializableFunctionObjectT<GGenome>> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GenomeTestsRelayoutPostProcessor";

protected:
    bool process_(GGenome &p) override {
        auto const internal = p.internalFpValues();
        GGenomeBuilder b;
        b.add<double>(p.countParameters<double>(), Genome::Bounds{-20., 20.}).separateGroups();
        p.setGenome(b.build());
        p.setInternalFpValues(internal);
        return true;
    }
};

} // namespace Gem::Tests

GEM_REGISTER_ARCHIVABLE(Gem::Tests::GMovingPreProcessor)       // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Tests::GMovingPostProcessor)      // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Tests::GLocalSearchPostProcessor) // NOLINT

TEST_CASE(
    "A networked return carries the parameters a pre- or post-processor changed on the client",
    "[flat][wire][net][processing]"
) {
    // Guards against a client sending back only the fitness of an individual its processors moved:
    // the server would then pair the new fitness with the old parameters.
    namespace Courtier = Gem::Courtier;
    namespace Consumers = Gem::Courtier::Consumers;
    constexpr auto BIN = Gem::Common::SerializationMode::BINARY;

    constexpr std::size_t N = 24;
    constexpr std::size_t N_PARS = 4;
    std::vector<std::unique_ptr<GGenome>> items;
    std::vector<std::vector<double>> before;
    for(std::size_t i = 0; i < N; ++i) {
        auto ind = std::make_unique<GManyGroups>(N_PARS);
        ind->randomInit(ActivityMode::ALL);
        if(i % 3 == 0) {
            ind->registerPreProcessor(std::make_unique<Gem::Tests::GMovingPreProcessor>());
        }
        else if(i % 3 == 1) {
            ind->registerPostProcessor(std::make_unique<Gem::Tests::GMovingPostProcessor>());
        }
        before.push_back(ind->parameterValues<double>());
        items.push_back(std::move(ind));
    }

    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_server_threads = 2,
    };
    config.client_prefetch_depth = 2;
    auto const consumer = std::make_shared<Courtier::GWebsocketConsumerT<GGenome>>(config);
    consumer->startServer();
    config.port = consumer->port(); // the server chose a free port; its clients are told

    constexpr std::size_t N_CLIENTS = 2;
    std::vector<std::shared_ptr<Consumers::GWebsocketClientT<GGenome>>> clients;
    std::vector<std::thread> client_threads;
    std::atomic<bool> any_threw{false};
    for(std::size_t c = 0; c < N_CLIENTS; ++c) {
        auto const client = std::make_shared<Consumers::GWebsocketClientT<GGenome>>(config);
        clients.push_back(client);
        client_threads.emplace_back([client, &any_threw] {
            try {
                client->run();
            }
            catch(...) {
                any_threw.store(true);
            }
        });
    }

    consumer->processBatch(
        std::span<std::unique_ptr<GGenome>>(items.data(), items.size()),
        Courtier::GSubmissionPolicy::allValues()
    );

    for(auto const &client : clients) {
        client->flagCloseRequested();
    }
    for(auto &t : client_threads) {
        if(t.joinable()) {
            t.join();
        }
    }
    consumer->stopServer();
    CHECK_FALSE(any_threw.load());

    for(std::size_t i = 0; i < N; ++i) {
        INFO("item " << i);
        REQUIRE(items[i]);
        REQUIRE(items[i]->is_processed());
        auto const values = items[i]->parameterValues<double>();
        REQUIRE(values.size() == N_PARS);
        std::vector<double> expected = before[i];
        if(i % 3 == 0) {
            expected.assign(N_PARS, 1.5);
        }
        else if(i % 3 == 1) {
            expected.assign(N_PARS, 0.5);
        }
        double sum_of_squares = 0.;
        for(std::size_t k = 0; k < N_PARS; ++k) {
            CHECK(values[k] == Catch::Approx(expected[k]));
            sum_of_squares += values[k] * values[k];
        }
        // The fitness belongs to the parameters the server holds
        CHECK(items[i]->rawFitness(0) == Catch::Approx(sum_of_squares));
    }
}

/******************************************************************************/
TEST_CASE(
    "A client that improves an individual by a local search returns the improved individual",
    "[flat][wire][net][processing]"
) {
    // A client may run an optimization of its own on an individual: the server must end up with the
    // point the client found and the fitness of that point, not with its own point.
    namespace Courtier = Gem::Courtier;
    namespace Consumers = Gem::Courtier::Consumers;
    constexpr auto BIN = Gem::Common::SerializationMode::BINARY;

    constexpr std::size_t N = 8;
    constexpr std::size_t N_PARS = 3;
    std::vector<std::unique_ptr<GGenome>> items;
    std::vector<std::vector<double>> before;
    for(std::size_t i = 0; i < N; ++i) {
        auto ind = std::make_unique<GManyGroups>(N_PARS);
        ind->randomInit(ActivityMode::ALL);
        ind->registerPostProcessor(std::make_unique<Gem::Tests::GLocalSearchPostProcessor>());
        before.push_back(ind->parameterValues<double>());
        items.push_back(std::move(ind));
    }

    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_server_threads = 2,
    };
    config.client_prefetch_depth = 2;
    auto const consumer = std::make_shared<Courtier::GWebsocketConsumerT<GGenome>>(config);
    consumer->startServer();
    config.port = consumer->port(); // the server chose a free port; its client is told

    auto const client = std::make_shared<Consumers::GWebsocketClientT<GGenome>>(config);
    std::atomic<bool> client_threw{false};
    std::thread client_thread([client, &client_threw] {
        try {
            client->run();
        }
        catch(...) {
            client_threw.store(true);
        }
    });

    consumer->processBatch(
        std::span<std::unique_ptr<GGenome>>(items.data(), items.size()),
        Courtier::GSubmissionPolicy::allValues()
    );

    client->flagCloseRequested();
    client_thread.join();
    consumer->stopServer();
    CHECK_FALSE(client_threw.load());

    for(std::size_t i = 0; i < N; ++i) {
        INFO("item " << i);
        REQUIRE(items[i]);
        REQUIRE(items[i]->is_processed());
        auto const values = items[i]->parameterValues<double>();
        REQUIRE(values.size() == N_PARS);
        double sum_before = 0.;
        double sum_after = 0.;
        for(std::size_t k = 0; k < N_PARS; ++k) {
            // Each halving of a value that is not 0 improves the sum of squares, so all were kept
            CHECK(values[k] == Catch::Approx(before[i][k] / 2.));
            sum_before += before[i][k] * before[i][k];
            sum_after += values[k] * values[k];
        }
        CHECK(items[i]->rawFitness(0) == Catch::Approx(sum_after));
        CHECK(items[i]->rawFitness(0) < sum_before);
    }
}

/******************************************************************************/
TEST_CASE(
    "A worker returns the whole individual exactly when its processing changed it",
    "[flat][wire][processing]"
) {
    // Guards against two failures: a return of the results only for an individual whose layout a
    // processor changed, and a return of the whole individual although nothing changed.
    using Gem::Courtier::GWireProtocolT;
    using WireCommand = Gem::Geneva::Genome::GenevaCommand;
    static constexpr std::size_t N_PARS = 3;

    const auto processed_with =
        [](std::unique_ptr<Gem::Common::GSerializableFunctionObjectT<GGenome>> post) {
            auto ind = std::make_unique<GManyGroups>(N_PARS);
            ind->randomInit(ActivityMode::ALL);
            if(post) {
                ind->registerPostProcessor(std::move(post));
            }
            auto server = ind->clone<GGenome>();
            ind->mark_as_due_for_processing();
            ind->process();
            return std::pair{std::move(ind), std::move(server)};
        };

    std::uint32_t tag = 0;
    GWireProtocolT<GGenome>::payload_type payload;

    SECTION("no processor: the results only") {
        auto const [worker, server] = processed_with(nullptr);
        CHECK_FALSE(GWireProtocolT<GGenome>::buildReturn(*worker, tag, payload));
        CHECK(tag == static_cast<std::uint32_t>(WireCommand::EVALUATION));
    }

    SECTION("a processor that changes nothing: the results only") {
        auto const [worker, server] =
            processed_with(std::make_unique<Gem::Tests::GKeepingPostProcessor>());
        CHECK_FALSE(GWireProtocolT<GGenome>::buildReturn(*worker, tag, payload));
        CHECK(tag == static_cast<std::uint32_t>(WireCommand::EVALUATION));
    }

    SECTION("a processor that changes the layout only: the whole individual, and its layout") {
        auto const [worker, server] =
            processed_with(std::make_unique<Gem::Tests::GRelayoutPostProcessor>());
        REQUIRE(worker->layout()->layoutId() != server->layout()->layoutId());
        CHECK(GWireProtocolT<GGenome>::buildReturn(*worker, tag, payload));
        CHECK(tag == static_cast<std::uint32_t>(WireCommand::EVALUATED_AND_MODIFIED));

        GWireProtocolT<GGenome>::applyReturn(*server, tag, nullptr, worker.get());
        CHECK(server->layout()->layoutId() == worker->layout()->layoutId());
        CHECK(server->parameterValues<double>() == worker->parameterValues<double>());
    }
}

/******************************************************************************/
TEST_CASE(
    "EA over a websocket consumer with evaluation returns keeps full genomes",
    "[wire][net][ea]"
) {
    // The `evaluation`-return path under a real optimization (several generations of selection and
    // adaption), as opposed to the single-batch loopbacks above: an EA over the websocket consumer, after
    // which the best individual still has its full genome (not an empty one, which would evaluate a
    // sphere to a spurious 0).
    namespace Courtier = Gem::Courtier;
    namespace Consumers = Gem::Courtier::Consumers;
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    constexpr auto BIN = Gem::Common::SerializationMode::BINARY;

    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_server_threads = 4,
    };
    config.client_prefetch_depth = 4;
    auto const consumer = std::make_shared<Courtier::GWebsocketConsumerT<GGenome>>(config);
    consumer->startServer();
    config.port = consumer->port(); // the server chose a free port; its clients are told

    std::vector<std::shared_ptr<Consumers::GWebsocketClientT<GGenome>>> clients;
    std::vector<std::thread> client_threads;
    std::atomic<bool> any_threw{false};
    for(std::size_t c = 0; c < 4; ++c) {
        auto const client = std::make_shared<Consumers::GWebsocketClientT<GGenome>>(config);
        clients.push_back(client);
        client_threads.emplace_back([client, &any_threw] {
            try {
                client->run();
            }
            catch(...) {
                any_threw.store(true);
            }
        });
    }

    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 40;
    pop->settings().n_parents = 6;
    pop->settings().max_iterations = 15;
    GSphere const proto(8);
    for(std::size_t i = 0; i < 40; ++i) {
        pop->push_back(proto.clone());
    }
    pop->setAdaptionConfig(proto.getAdaptionConfig());
    Courtier::GConsumerRegistryT<GGenome>::instance().setConsumer(consumer);

    pop->optimize();
    auto best = pop->getBestGlobalIndividual<GSphere>();

    for(auto const &client : clients) {
        client->flagCloseRequested();
    }
    for(auto &t : client_threads) {
        if(t.joinable()) {
            t.join();
        }
    }
    consumer->stopServer();
    Courtier::GConsumerRegistryT<GGenome>::instance().clear(); // don't leak into other test cases

    REQUIRE(best);
    auto const v = best->parameterValues<double>();
    CHECK(v.size() == 8); // the best individual must keep its full genome
    CHECK_FALSE(any_threw.load());
}

/******************************************************************************/
// Runtime module mechanism: the loader's failure handling and the one-individual-per-process rule. The
// successful load-and-optimize path is exercised end-to-end by the three example integration tests
// (GLoadableIndividual / GLoadableOA / GLoadableGPU_CPU).
// The loader's negative paths, each against a REAL shared object built with the genuine module recipe and
// really dlopened. A failed load must never be silent and never cryptic: every case below asserts that the
// defect is DETECTED and that the diagnostic says which module and what is wrong with it. The
// broken modules live in badmodules/ and are wired in by this directory's CMakeLists.
namespace {

/**
 * @brief Loads @p path, requires that it throws, and returns the diagnostic text.
 * @param path The module to load
 * @return The exception's message (empty if -- contrary to the requirement -- nothing was thrown)
 */
std::string rejectionMessage(const std::filesystem::path &path) {
    try {
        (void)Gem::Geneva::loadModule(path);
    }
    catch(const std::exception &e) {
        return e.what();
    }
    return {};
}

/**
 * @brief Loads the consumer module @p path as a launcher of GGenome does, requires that it
 * throws, and returns the diagnostic text.
 * @param path The module
 * @return The exception's message (empty if nothing was thrown)
 */
std::string consumerRejectionMessage(const std::filesystem::path &path) {
    try {
        Gem::Common::loadModule(
            path,
            std::array{Gem::Courtier::consumerContributionHandler<GGenome>()}
        );
    }
    catch(const std::exception &e) {
        return e.what();
    }
    return {};
}

/**
 * @brief Whether the consumer catalogue of GGenome holds @p mnemonic @param mnemonic The consumer
 * @return true if a module provided it
 */
bool knownConsumer(const std::string &mnemonic) {
    return Gem::Courtier::consumerCatalog<GGenome>()->contains(mnemonic);
}

} // anonymous namespace

TEST_CASE(
    "The handler of the individual kind allows one individual in a program",
    "[genome][module][reject]"
) {
    Gem::Geneva::LoadedModule taken;
    const auto handlers = Gem::Geneva::genevaContributionHandlers(taken);
    const auto individual = std::ranges::find(
        handlers,
        std::string(Gem::Geneva::INDIVIDUAL_CONTRIBUTION_KIND),
        &Gem::Common::GContributionHandler::kind
    );
    REQUIRE(individual != handlers.end());
    const GemContribution contribution{.kind = Gem::Geneva::INDIVIDUAL_CONTRIBUTION_KIND};

    // The first individual is no refusal; the same module twice, or another module after one that
    // contributed an individual, is
    const Gem::Common::GContributionContext first{
        .path = "libFirst.so",
        .description = "'libFirst.so'",
        .index = 0
    };
    CHECK_NOTHROW(individual->check(contribution, first));
    CHECK_THROWS_WITH(
        individual->check(contribution, first),
        Catch::Matchers::ContainsSubstring(
            "The module 'libFirst.so' contributes a second individual;"
        ) && Catch::Matchers::ContainsSubstring("a program has one optimization problem.")
    );
    taken.individual = std::make_shared<
        Gem::Geneva::Genome::GIndividualFactoryT<Gem::Geneva::Individuals::GFunctionIndividual>>(
        Gem::Common::Testing::scratchPath("second-individual-factory.json")
    );
    const Gem::Common::GContributionContext other{
        .path = "libOther.so",
        .description = "'libOther.so'",
        .index = 0
    };
    CHECK_THROWS_WITH(
        individual->check(contribution, other),
        Catch::Matchers::ContainsSubstring(
            "The module 'libOther.so' contributes a second individual;"
        )
    );
}

TEST_CASE("Module loader refuses a broken module and says why", "[genome][module][reject]") {
    SECTION("a shared library that is not a Geneva module") {
        // Geneva's own library: perfectly loadable, but it exports no manifest entry point.
        const std::string msg = rejectionMessage(GENEVA_TEST_NOT_A_MODULE);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("is not a Geneva module"));
        CHECK(msg.contains("gem_module_manifest"));
        CHECK(msg.contains(GENEVA_TEST_NOT_A_MODULE)); // names the file the user actually passed
    }

    SECTION("a module built against a different module ABI") {
        // Gate 2. The module's toolchain fingerprint is this build's, so only the ABI stamp can catch it --
        // which is the whole reason the stamp exists (GEM_VERSION alone cannot see this).
        const std::string msg = rejectionMessage(GENEVA_TEST_MODULE_STALE_ABI);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("different Geneva module ABI"));
        // Kinds are names since module ABI 6
        CHECK(msg.contains("the names of the contribution kinds"));
        CHECK(msg.contains("Rebuild the module"));
        CHECK(msg.contains(GENEVA_TEST_MODULE_STALE_ABI));
    }

    SECTION("a module whose manifest has another size than this program's") {
        // Gate 2 as well: ABI version and contribution size are this build's, the stamped size of
        // the manifest is not. The module's factory ends the process, so passing the gate would
        // fail loudly.
        const std::string msg = rejectionMessage(GENEVA_TEST_MODULE_MANIFEST_SIZE);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("carries a manifest of"));
        CHECK(msg.contains(GENEVA_TEST_MODULE_MANIFEST_SIZE));
    }

    SECTION("a module whose contributions have another size than this program's") {
        // Gate 2 as well: the ABI version is this build's, the stamped size of a contribution is
        // not. The module's factory ends the process, so passing the gate would fail loudly.
        const std::string msg = rejectionMessage(GENEVA_TEST_MODULE_CONTRIBUTION_SIZE);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("carries contributions of"));
        CHECK(msg.contains(GENEVA_TEST_MODULE_CONTRIBUTION_SIZE));
    }

    SECTION("a contribution of a kind this program does not accept") {
        const std::string msg = rejectionMessage(GENEVA_TEST_MODULE_UNKNOWN_KIND);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("\"nowhere.something\"")); // names the offending kind
        CHECK(msg.contains("GUnknownKindModule"));    // ... and the module, by its own name
        CHECK(msg.contains("SomethingElse"));         // ... and the contribution
        CHECK(msg.contains("Supported kinds"));       // ... and what this program does accept
        // ... namely Geneva's three kinds, each with its noun (consumers are the launcher's)
        CHECK(msg.contains("\"geneva.individual\" (individual)"));
        CHECK(msg.contains("\"geneva.oa\" (optimization algorithm)"));
        CHECK(msg.contains("\"geneva.marshaller\" (marshaller)"));
        CHECK_FALSE(msg.contains("\"courtier.consumer\""));
    }

    SECTION("a manifest that advertises nothing") {
        const std::string msg = rejectionMessage(GENEVA_TEST_MODULE_NO_CONTRIBUTIONS);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("contributes nothing"));
        CHECK(msg.contains("GNoContributionsModule"));
    }

    SECTION("a contribution without its factory entry point") {
        const std::string msg = rejectionMessage(GENEVA_TEST_MODULE_NULL_FACTORY);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("no factory entry point"));
        CHECK(msg.contains("nofactory"));
        CHECK(msg.contains("GNullFactoryModule"));
    }

    // A consumer contribution names the item type its provider distributes. One for another item
    // type, or one that names none, is refused by courtier's consumer handler (the one a launcher
    // of GGenome uses) before its factory is called -- the factories of both modules end the
    // process.
    SECTION("a consumer contribution for another item type") {
        const std::string msg = consumerRejectionMessage(GENEVA_TEST_MODULE_FOREIGN_SUBJECT);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("GForeignSubjectModule"));
        CHECK(msg.contains("Gem::Tests::GForeignItem"));     // the item type found, demangled
        CHECK(msg.contains("Gem::Geneva::Genome::GGenome")); // ... and the one expected
        CHECK_FALSE(knownConsumer("foreign"));
    }

    SECTION("a consumer contribution that names no item type") {
        const std::string msg = consumerRejectionMessage(GENEVA_TEST_MODULE_NULL_SUBJECT);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("GNullSubjectModule"));
        CHECK(msg.contains("no item type"));
        CHECK(msg.contains("Gem::Geneva::Genome::GGenome"));
        CHECK_FALSE(knownConsumer("nosubject"));
    }

    SECTION("a consumer whose provider has another mnemonic than its manifest entry") {
        const std::string msg = consumerRejectionMessage(GENEVA_TEST_MODULE_MNEMONIC_MISMATCH);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("GMnemonicMismatchModule"));
        CHECK(msg.contains("'manifest-says'"));
        CHECK(msg.contains("'provider-says'"));
        CHECK_FALSE(knownConsumer("manifest-says"));
        CHECK_FALSE(knownConsumer("provider-says"));
    }

    SECTION("a consumer module given to Geneva's own loader") {
        const std::string msg = rejectionMessage(GENEVA_TEST_MODULE_MNEMONIC_MISMATCH);
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("\"courtier.consumer\""));
    }

    SECTION("a path that does not exist") {
        const std::string msg = rejectionMessage(
            std::filesystem::temp_directory_path() / "geneva_no_such_module_xyz.so"
        );
        REQUIRE_FALSE(msg.empty());
        CHECK(msg.contains("Could not load the module"));
        CHECK(msg.contains("geneva_no_such_module_xyz.so"));
    }
}

#ifdef GEM_BUILD_WITH_MPI_CONSUMER
// The command-line options of the "mpi" consumer are registered by its provider in Geneva's MPI
// module. Their defaults must be those of MPIConsumerConfig: an option left unset must leave the
// consumer as a default-constructed configuration describes it, and a default changed in the
// struct must change what the command line gives, without a second place to edit.
TEST_CASE("The mpi consumer's options default to MPIConsumerConfig", "[genome][module][mpi]") {
    const auto provider = Gem::Courtier::consumerProvider<GGenome>(
        "mpi",
        Gem::Geneva::consumerModules()
    ); // loads Geneva's MPI module
    REQUIRE(provider);

    Gem::Common::GParserBuilder gpb;
    provider->registerOptions(gpb);
    Gem::Common::Testing::GCommandLine command_line({});
    (void)gpb.parseCommandLine(command_line.argc(), command_line.argv());

    const auto config = std::any_cast<Gem::Courtier::Consumers::MPIConsumerConfig>(
        provider->configuration(gpb, std::any{})
    );
    const Gem::Courtier::Consumers::MPIConsumerConfig defaults;
    CHECK(config.serialization_mode == defaults.serialization_mode);
    CHECK(config.n_server_threads == defaults.n_server_threads);
    CHECK(config.client_prefetch_depth == defaults.client_prefetch_depth);
    CHECK(config.client_parallel_evaluations == defaults.client_parallel_evaluations);
    CHECK(config.client_first_contact_limit == defaults.client_first_contact_limit);
}
#endif

namespace {
/**
 * @brief A trivial marshaller: the flat-genome pack/unpack scaffolding is complete in the base, so a
 * concrete marshaller is pure host code -- the evaluation is the backend's, configured in the
 * backend's own file, not part of the marshaller. Used only to witness that a marshaller module
 * contribution registers correctly.
 */
class GProbeMarshaller final : public GGenomeMarshallerT<double> {};
} // anonymous namespace

// A runtime module may contribute a marshaller (manifest kind "geneva.marshaller"): the adaptor
// that makes --consumer batch work for a loaded problem. This pins the author helper
// (marshallerManifest) and the registration mechanics the loader uses -- the marshaller's item type
// and scalar travel inside the provider with no manifest ABI change.
TEST_CASE(
    "Marshaller module manifest contributes a registrable marshaller",
    "[flat][module][marshaller]"
) {
    const std::string key = Gem::Courtier::Batch::marshallerKey<GGenome>();
    // The author helper builds a one-contribution manifest tagged as the marshaller kind, carrying
    // this host's own toolchain fingerprint (so it would pass the loader's compat gate), named by
    // the key of the marshaller store.
    const GemModuleManifest *manifest = marshallerManifest<GProbeMarshaller>();
    REQUIRE(manifest != nullptr);
    CHECK(Gem::Common::moduleCompatMismatch(manifest->compat).empty());
    REQUIRE(manifest->contributions_count == 1);
    const GemContribution &contribution = manifest->contributions[0];
    CHECK(std::string_view(contribution.kind) == MARSHALLER_CONTRIBUTION_KIND);
    CHECK(std::string(contribution.name_or_mnemonic) == key);
    CHECK(std::string_view(manifest->module_name) == key);
    CHECK(contribution.subject == nullptr);

    // The contribution thunk yields the marshaller provider across the plain-C void* boundary (the
    // same move-out the loader does).
    REQUIRE(contribution.make_factory != nullptr);
    void *raw = contribution.make_factory();
    REQUIRE(raw != nullptr);
    const std::unique_ptr<GMarshallerProviderPtr> holder(
        static_cast<GMarshallerProviderPtr *>(raw)
    );
    GMarshallerProviderPtr provider = std::move(*holder);
    REQUIRE(provider);
    CHECK(provider->mnemonic() == key);
    CHECK(provider->name().contains("GProbeMarshaller"));

    // It registers into the marshaller store exactly like a compiled-in registerMarshaller(), and
    // the one-per-item-type rule (setOnce) rejects a second marshaller -- one problem per process,
    // so a module cannot shadow an existing marshaller.
    auto const store = Gem::Courtier::Batch::marshallerProviderStore<GGenome>();
    store->remove(key); // start from a clean slot (independent of any other test / registration)
    CHECK(store->setOnce(key, provider));
    CHECK_THROWS_AS(
        Gem::Courtier::Batch::registerMarshaller<GProbeMarshaller>(),
        Gem::Common::GException
    );
    store->remove(key); // leave the process-global store as we found it
}

/******************************************************************************/
// ONE registration seam for optimization algorithms, whatever their origin. A built-in registers at static
// init through GInitializerT; a runtime-loaded algorithm registers at dlopen through the module loader.
// Both put the same thing into the store under its mnemonic -- the algorithm's FACTORY, which is itself
// the provider the store holds (GOAFactoryT implements Gem::Common::GProviderT). This pins that: a wrapper
// re-appearing between factory and store breaks it.
TEST_CASE("A built-in and a module register an algorithm through the same seam", "[oa][module]") {
    using oa_provider_t = Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>;
    using oa_factory_t = OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>;
    using ea_factory_t = OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm>;

    // (a) What the built-in path put into the store is the factory itself, not an adaptor around it.
    std::shared_ptr<oa_provider_t> stored;
    REQUIRE(oaFactoryStore()->get("ea", stored));
    REQUIRE(stored);
    auto stored_factory = std::dynamic_pointer_cast<oa_factory_t>(stored);
    REQUIRE(stored_factory); // would be null if a provider wrapper sat in between
    CHECK(stored_factory->mnemonic() == "ea");
    CHECK(stored_factory->name() == stored_factory->algorithmName()); // one name, two spellings

    // (b) The module path (the author helper an OA module's manifest entry point calls) produces the very
    // same handle: one contribution, tagged as the OA kind, whose thunk hands back the factory across the
    // plain-C void* boundary. Exercised here without a .so; example loadable-oa covers the dlopen
    // half.
    const GemModuleManifest *manifest = Gem::Geneva::oaManifest<ea_factory_t, "ea">();
    REQUIRE(manifest != nullptr);
    CHECK(Gem::Common::moduleCompatMismatch(manifest->compat).empty());
    REQUIRE(manifest->contributions_count == 1);
    CHECK(std::string_view(manifest->contributions[0].kind) == Gem::Geneva::OA_CONTRIBUTION_KIND);
    CHECK(std::string_view(manifest->contributions[0].name_or_mnemonic) == "ea");
    CHECK(std::string_view(manifest->module_name) == "ea");
    CHECK(manifest->contributions[0].subject == nullptr);
    REQUIRE(manifest->contributions[0].make_factory != nullptr);

    void *raw = manifest->contributions[0].make_factory();
    REQUIRE(raw != nullptr);
    const std::unique_ptr<Gem::Geneva::GOAProviderPtr> holder(
        static_cast<Gem::Geneva::GOAProviderPtr *>(raw)
    );
    Gem::Geneva::GOAProviderPtr const from_module = std::move(*holder);
    REQUIRE(from_module);
    CHECK(std::dynamic_pointer_cast<oa_factory_t>(from_module)); // a factory, exactly as in (a)

    // (c) And it goes through the same registration function -- which refuses the clash, so a module can
    // never shadow a built-in mnemonic. The store is left exactly as found.
    CHECK_FALSE(Gem::Geneva::registerOptimizationAlgorithm(from_module));
    std::shared_ptr<oa_provider_t> still_there;
    REQUIRE(oaFactoryStore()->get("ea", still_there));
    CHECK(still_there == stored);
}

/******************************************************************************/
// The handlers of the two store kinds of Geneva (algorithms, marshallers) make the checks of every
// store kind (common's storeContributionHandler()): the name the manifest states is the name the
// provider gives itself, a name the store holds already is refused before the module is called,
// and the module shares the program's store. Called as the loader calls them, without a .so.
namespace {

/** @brief An algorithm provider that produces nothing; only its names matter. */
class GProbeOAProvider final : public Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase> {
public:
    /** @brief Hands out nothing @return nullptr */
    std::unique_ptr<OA::GOptimizationAlgorithmBase> provide() override {
        return nullptr;
    }
    /** @brief The name it gives itself @return "probe-provider" */
    [[nodiscard]] std::string mnemonic() const override {
        return "probe-provider";
    }
    /** @brief A name for listings @return "GProbeOAProvider" */
    [[nodiscard]] std::string name() const override {
        return "GProbeOAProvider";
    }
};

/** @brief A store other than the program's, as a module without the program's symbols sees it */
const int g_other_store = 0;

/** @brief An algorithm provider whose code sees another store than the program */
class GUnsharedOAProvider final : public Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase> {
public:
    /** @brief Hands out nothing @return nullptr */
    std::unique_ptr<OA::GOptimizationAlgorithmBase> provide() override {
        return nullptr;
    }
    /** @brief The name it gives itself @return "probe-unshared" */
    [[nodiscard]] std::string mnemonic() const override {
        return "probe-unshared";
    }
    /** @brief A name for listings @return "GUnsharedOAProvider" */
    [[nodiscard]] std::string name() const override {
        return "GUnsharedOAProvider";
    }
    /** @brief Another store than the program's @return Its address */
    [[nodiscard]] const void *storeWitness() const override {
        return &g_other_store;
    }
};

/** @brief A marshaller provider whose code sees another store than the program */
class GUnsharedMarshallerProvider final
  : public Gem::Courtier::Batch::GMarshallerProviderIT<GGenome> {
public:
    /** @brief The key @return "probe-unshared" */
    [[nodiscard]] std::string mnemonic() const override {
        return "probe-unshared";
    }
    /** @brief A name for listings @return "GUnsharedMarshallerProvider" */
    [[nodiscard]] std::string name() const override {
        return "GUnsharedMarshallerProvider";
    }
    /** @brief Builds nothing @return nullptr */
    [[nodiscard]] consumer_ptr makeConsumer() const override {
        return nullptr;
    }
    /** @brief Another store than the program's @return Its address */
    [[nodiscard]] const void *storeWitness() const override {
        return &g_other_store;
    }
};

/**
 * @brief The handler of @p kind among Geneva's @param taken What the handlers record
 * @param kind The kind @return A copy of the handler
 */
GContributionHandler genevaHandler(Gem::Geneva::LoadedModule &taken, std::string_view kind) {
    for(auto const &handler : Gem::Geneva::genevaContributionHandlers(taken)) {
        if(handler.kind == kind) {
            return handler;
        }
    }
    FAIL("no handler for the kind " << kind);
    return {};
}

/**
 * @brief Runs the check of @p handler on @p contribution, as the loader's first pass does
 * @param handler The handler @param contribution The contribution
 * @return The refusal, or empty
 */
std::string checkRefusal(const GContributionHandler &handler, const GemContribution &contribution) {
    try {
        if(handler.check) {
            handler.check(
                contribution,
                GContributionContext{.path = {}, .description = "'probe'", .index = 0}
            );
        }
    }
    catch(const std::exception &e) {
        return e.what();
    }
    return {};
}

/**
 * @brief Runs the take of @p handler on @p contribution, as the loader's second pass does
 * @param handler The handler @param contribution The contribution
 * @return The refusal, or empty
 */
std::string takeRefusal(const GContributionHandler &handler, const GemContribution &contribution) {
    try {
        handler.take(
            contribution,
            GContributionContext{.path = {}, .description = "'probe'", .index = 0}
        );
    }
    catch(const std::exception &e) {
        return e.what();
    }
    return {};
}

/**
 * @brief How often the factory of a probe contribution was called: a refusal "before the module is
 * called" leaves it at 0
 * @return The counter
 */
int &probeFactoryCalls() {
    static int calls = 0;
    return calls;
}

} // anonymous namespace

TEST_CASE("The algorithm handler makes the checks of a store kind", "[oa][module][reject]") {
    Gem::Geneva::LoadedModule taken;
    const GContributionHandler handler = genevaHandler(taken, Gem::Geneva::OA_CONTRIBUTION_KIND);

    SECTION("a provider that calls itself otherwise than its manifest entry") {
        const GemModuleManifest *manifest =
            Gem::Common::singleContributionManifest<Gem::Geneva::GOAProviderPtr>(
                Gem::Geneva::OA_CONTRIBUTION_KIND,
                "probe-stated",
                [] { return std::make_shared<GProbeOAProvider>(); }
            );
        CHECK(checkRefusal(handler, manifest->contributions[0]).empty());
        const std::string msg = takeRefusal(handler, manifest->contributions[0]);
        CHECK(msg.contains("'probe-stated'"));
        CHECK(msg.contains("'probe-provider'"));
        CHECK_FALSE(oaFactoryStore()->contains("probe-stated"));
        CHECK_FALSE(oaFactoryStore()->contains("probe-provider"));
        (void)oaFactoryStore()->remove("probe-provider"); // as found, if the refusal failed
    }

    SECTION("a name a built-in holds is refused before the module is called") {
        probeFactoryCalls() = 0;
        const GemModuleManifest *manifest =
            Gem::Common::singleContributionManifest<Gem::Geneva::GOAProviderPtr>(
                Gem::Geneva::OA_CONTRIBUTION_KIND,
                "ea",
                [] {
                    ++probeFactoryCalls();
                    return std::make_shared<GProbeOAProvider>();
                }
            );
        const std::string msg = checkRefusal(handler, manifest->contributions[0]);
        CHECK(msg.contains("'ea'"));
        CHECK(msg.contains("already registered"));
        CHECK(probeFactoryCalls() == 0);
    }

    SECTION("a module that does not share the program's store") {
        const GemModuleManifest *manifest =
            Gem::Common::singleContributionManifest<Gem::Geneva::GOAProviderPtr>(
                Gem::Geneva::OA_CONTRIBUTION_KIND,
                "probe-unshared",
                [] { return std::make_shared<GUnsharedOAProvider>(); }
            );
        CHECK(checkRefusal(handler, manifest->contributions[0]).empty());
        CHECK(takeRefusal(handler, manifest->contributions[0]).contains("exported symbols"));
        CHECK_FALSE(oaFactoryStore()->contains("probe-unshared"));
    }
    CHECK(taken.oa_count == 0);
}

TEST_CASE(
    "The marshaller handler makes the checks of a store kind",
    "[flat][module][marshaller][reject]"
) {
    Gem::Geneva::LoadedModule taken;
    const GContributionHandler handler =
        genevaHandler(taken, Gem::Geneva::MARSHALLER_CONTRIBUTION_KIND);
    auto const store = Gem::Courtier::Batch::marshallerProviderStore<GGenome>();
    const std::string key = Gem::Courtier::Batch::marshallerKey<GGenome>();
    using Gem::Courtier::Batch::GMarshallerProviderT;

    SECTION("a provider that calls itself otherwise than its manifest entry") {
        const GemModuleManifest *manifest =
            Gem::Common::singleContributionManifest<GMarshallerProviderPtr>(
                MARSHALLER_CONTRIBUTION_KIND,
                "probe-stated",
                [] { return std::make_shared<GMarshallerProviderT<GProbeMarshaller>>(); }
            );
        CHECK(checkRefusal(handler, manifest->contributions[0]).empty());
        const std::string msg = takeRefusal(handler, manifest->contributions[0]);
        CHECK(msg.contains("'probe-stated'"));
        CHECK(msg.contains("'" + key + "'"));
        CHECK_FALSE(store->contains("probe-stated"));
        CHECK_FALSE(store->contains(key));
        (void)store->remove(key); // as found, if the refusal failed
    }

    SECTION(
        "a marshaller for an item type the store holds is refused before the module is called"
    ) {
        Gem::Courtier::Batch::registerMarshaller<GProbeMarshaller>();
        probeFactoryCalls() = 0;
        const GemModuleManifest *manifest =
            Gem::Common::singleContributionManifest<GMarshallerProviderPtr>(
                MARSHALLER_CONTRIBUTION_KIND,
                key,
                [] {
                    ++probeFactoryCalls();
                    return std::make_shared<GMarshallerProviderT<GProbeMarshaller>>();
                }
            );
        const std::string msg = checkRefusal(handler, manifest->contributions[0]);
        CHECK(msg.contains("'" + key + "'"));
        CHECK(msg.contains("already registered"));
        CHECK(probeFactoryCalls() == 0);
        CHECK(store->remove(key));
    }

    SECTION("a module that does not share the program's store") {
        const GemModuleManifest *manifest =
            Gem::Common::singleContributionManifest<GMarshallerProviderPtr>(
                MARSHALLER_CONTRIBUTION_KIND,
                "probe-unshared",
                [] { return std::make_shared<GUnsharedMarshallerProvider>(); }
            );
        CHECK(checkRefusal(handler, manifest->contributions[0]).empty());
        CHECK(takeRefusal(handler, manifest->contributions[0]).contains("exported symbols"));
        CHECK_FALSE(store->contains("probe-unshared"));
    }
    CHECK(taken.marshaller_count == 0);
}

/******************************************************************************/

TEST_CASE("The individual's author helper writes its manifest", "[flat][module]") {
    const GemModuleManifest *manifest = Gem::Geneva::individualManifest<
        GIndividualFactoryT<GFactorySphere>,
        "./config/ManifestProbe.json",
        "ManifestProbe">();
    REQUIRE(manifest != nullptr);
    CHECK(Gem::Common::moduleCompatMismatch(manifest->compat).empty());
    CHECK(std::string_view(manifest->module_name) == "ManifestProbe");
    CHECK(std::string_view(manifest->module_version) == GEM_VERSION_STRING);
    REQUIRE(manifest->contributions_count == 1);
    const GemContribution &contribution = manifest->contributions[0];
    CHECK(std::string_view(contribution.kind) == Gem::Geneva::INDIVIDUAL_CONTRIBUTION_KIND);
    CHECK(std::string_view(contribution.name_or_mnemonic) == "ManifestProbe");
    CHECK(contribution.subject == nullptr);
    REQUIRE(contribution.make_factory != nullptr);
    // The factory is not called: it would write its configuration file
}

TEST_CASE("A problem's factory and manifest default to its class_name", "[flat][module]") {
    // Guards against the name of a problem having to be written again for its file and its module
    CHECK(
        GIndividualFactoryT<GFactorySphere>().configFile() ==
        std::filesystem::path("./config") / (std::string(GFactorySphere::class_name) + ".json")
    );
    CHECK(
        GIndividualFactoryT<GFactorySphere>("./other.json").configFile() ==
        std::filesystem::path("./other.json")
    );
    const GemModuleManifest *manifest =
        Gem::Geneva::individualManifest<GIndividualFactoryT<GFactorySphere>>();
    REQUIRE(manifest != nullptr);
    CHECK(std::string_view(manifest->module_name) == GFactorySphere::class_name);
    CHECK(
        std::string_view(manifest->contributions[0].name_or_mnemonic) == GFactorySphere::class_name
    );
    // The factory the module makes reads the default file
    std::unique_ptr<Gem::Geneva::GIndividualFactoryPtr> const made(
        static_cast<Gem::Geneva::GIndividualFactoryPtr *>(manifest->contributions[0].make_factory())
    );
    CHECK((*made)->configFile() == GIndividualFactoryT<GFactorySphere>().configFile());
}

/******************************************************************************/

TEST_CASE(
    "GOptimizer enforces exactly one individual (optimization problem) per process",
    "[flat][module][goptimizer]"
) {
    namespace Fs = std::filesystem;
    const Fs::path base = Gem::Common::Testing::processScratchPath("geneva_claimonce_tests");
    Fs::create_directories(base);

    GOptimizer go;

    auto const f1 = std::make_shared<GIndividualFactoryT<GFactorySphere>>(base / "claimonce1.json");
    auto const f2 = std::make_shared<GIndividualFactoryT<GFactorySphere>>(base / "claimonce2.json");

    go.registerContentCreator(f1); // first claim succeeds
    REQUIRE(go.contentCreator());
    // A second registration (here a second compiled-in creator; the same guard fires for an
    // individual a module contributed) is refused: one individual type per process.
    CHECK_THROWS(go.registerContentCreator(f2));
}

/******************************************************************************/

TEST_CASE(
    "destroying a GGenevaInitializer keeps the process RNG alive",
    "[goptimizer][rng][regression]"
) {
    // GGenevaInitializer -- embedded in every GOptimizer as
    // GOptimizer::gi_ -- must NOT finalize the process-global Hap random-number factory on
    // destruction. If it does, the factory's producer threads are joined and its buffers are
    // terminally closed, and the very next random-number consumer spins forever in
    // GRandomT::getNewRandomContainer() (a 100%-CPU livelock that hangs the test binary). We
    // destroy a GGenevaInitializer in a nested scope and then exercise
    // the RNG: constructing a GRandom already pulls a fresh container from the factory, and a run
    // of draws forces at least one buffer refill. This must COMPLETE -- not hang, not throw (a
    // finalized factory makes the draw throw). hap's lifecycle guard finalizes the factory at the
    // end of the process; GGenevaInitializer's class comment states the order.
    {
        Gem::Geneva::GGenevaInitializer const gi;
    } // came online here; must NOT tear the factory down at scope exit

    REQUIRE_FALSE(Gem::Hap::randomFactory()->finalized()); // the shared factory must still be live

    Gem::Hap::GRandom
        gr; // ctor pulls a fresh container -- would spin (unfixed) or throw (guarded) if dead
    std::uniform_real_distribution<double> u(0., 1.);
    double x = 0.;
    for(int i = 0; i < 4096; ++i) { // enough draws to exhaust a container and force a refill
        x = u(gr);
        CHECK(x >= 0.);
        CHECK(x < 1.);
    }
    CHECK(std::isfinite(x));
}

/******************************************************************************/
// The GGenomeFactory copy constructor copies the PRE-processor and the POST-processor, each once
// (deep-cloned), so no factory copy (GIndividualFactoryT::clone(), the GOAFactoryT content-creator
// copy, the meta-optimizer's factory->clone()) silently drops a registered pre-processor. This
// exercises the copy ctor directly and asserts both processors survive as independent deep clones.
namespace Gem::Tests {

/** @brief A trivial, cloneable pre/post-processor used only to witness factory-copy behaviour. */
class GProbeProcessor : public Gem::Common::GSerializableFunctionObjectT<GGenome> {
public:
    GProbeProcessor() = default;

protected:
    /** @brief No-op: the test never runs the processor, it only checks it is carried across a copy. */
    bool process_([[maybe_unused]] GGenome &p) override {
        return true;
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GGenome> *clone_() const override {
        return new GProbeProcessor(*this);
    }
};

/** @brief The factory whose copy is checked */
using ProbeFactory = GIndividualFactoryT<GFactorySphere>;

} // namespace Gem::Tests

TEST_CASE(
    "GGenomeFactory copy retains BOTH pre- and post-processors",
    "[flat][factory][regression]"
) {
    // No config file is read (we never call get_()), so a placeholder path is fine.
    Gem::Tests::ProbeFactory orig(
        std::filesystem::temp_directory_path() / "geneva_factory_proc_probe.json"
    );
    orig.registerPreProcessor(Gem::Tests::GProbeProcessor());
    orig.registerPostProcessor(Gem::Tests::GProbeProcessor());
    REQUIRE(orig.preProcessor());
    REQUIRE(orig.postProcessor());

    // GGenomeFactory's copy constructor, reached through the derived one
    Gem::Tests::ProbeFactory const copy(orig);

    CHECK(copy.preProcessor()); // the pre-processor is copied, not left empty
    CHECK(copy.postProcessor());
    // Deep-cloned, not aliased to the source's processors...
    CHECK(copy.preProcessor() != orig.preProcessor());
    CHECK(copy.postProcessor() != orig.postProcessor());
    // ...and the pre slot must not have been aliased to the (double-copied) post processor.
    CHECK(copy.preProcessor() != copy.postProcessor());
}

/******************************************************************************/
TEST_CASE(
    "GEvolutionaryAlgorithmPostOptimizer refines an individual that carries its algorithm's "
    "scratch",
    "[flat][postprocessing][regression]"
) {
    // An algorithm post-processes the individuals it has evaluated, and they carry its scratch. The
    // case pins that the post-optimizer's inner evolutionary algorithm takes such an individual, that
    // the outer scratch survives it and that the inner run refines it: from a random start of a
    // three-dimensional sphere, three iterations of an EA find a better point (best of 3 starts, so
    // that one start whose inner run does not improve stays green; a post-optimizer that refines
    // nothing misses all three).
    auto const config = Gem::Common::Testing::scratchPath("GPostEvolutionaryAlgorithm.json");
    std::ofstream(config) << R"({ "max_iterations": { "value": 3 } })" << '\n';
    GEvolutionaryAlgorithmPostOptimizer post(config.string());

    bool refined = false;
    for(int attempt = 0; attempt < 3 && not refined; ++attempt) {
        GSphere ind(3);
        ind.randomInit(ActivityMode::ALL);
        ind.process();
        REQUIRE(ind.is_processed());
        double const before = ind.rawFitness(0);
        constexpr AuxKey OUTER_SCRATCH = 0x5eedu;
        ind.scratch().installAuxBlock<double>(OUTER_SCRATCH, 1, AuxScope::PER_INDIVIDUAL);
        REQUIRE_FALSE(ind.scratch().empty());

        CHECK_NOTHROW(post(ind));
        CHECK(ind.is_processed());
        CHECK(ind.scratch().hasAux(OUTER_SCRATCH));
        CHECK(ind.rawFitness(0) <= before); // never worse than the individual it was given
        refined = ind.rawFitness(0) < before;
    }
    CHECK(refined);

    std::filesystem::remove(config);
}

/******************************************************************************/
namespace Gem::Tests {
/** @brief Thirty bools; the fitness is the number of those that differ from true */
class GThirtyBools : public GGenomeT<GThirtyBools> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GThirtyBoolsPostOptimizer";

    GThirtyBools() {
        GGenomeBuilder b;
        b.add<bool>(30);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {static_cast<double>(std::ranges::count(this->parameterValues<bool>(), false))};
    }
};
} // namespace Gem::Tests

TEST_CASE(
    "GEvolutionaryAlgorithmPostOptimizer finds the values of several bools",
    "[flat][postprocessing][regression]"
) {
    // Guards against children that flip every bool of their parent: from any start they reach only
    // that start and its complement. Best of 3 runs
    auto const config = Gem::Common::Testing::scratchPath("GPostOptimizeBools.json");
    std::ofstream(config) << R"({ "max_iterations": { "value": 60 } })" << '\n';
    GEvolutionaryAlgorithmPostOptimizer post(config.string());
    std::vector<bool> half(30, false);
    std::fill_n(half.begin(), 15, true);
    double best = 30.;
    for(int attempt = 0; attempt < 3 && best > 0.; ++attempt) {
        Gem::Tests::GThirtyBools ind;
        ind.setParameterValues<bool>(half);
        ind.process();
        REQUIRE(ind.rawFitness(0) == 15.);
        post(ind);
        best = std::min(best, ind.rawFitness(0));
    }
    CHECK(best == 0.);
    std::filesystem::remove(config);
}

/******************************************************************************/
TEST_CASE(
    "GGenomeFixedSizePriorityQueue: the archive owns its individuals outright",
    "[flat][pq][regression]"
) {
    // The archive is a GUniquePtrFixedSizePriorityQueueT<GGenome>, so no handle crosses an
    // ownership boundary. The case pins that addClone() copies, add() takes over, and the archive
    // admits only processed individuals.
    auto const make_processed = [] {
        std::unique_ptr<GGenome> ind = std::make_unique<Gem::Tests::GSphere>(3);
        ind->randomInit(ActivityMode::ALL);
        ind->process();
        REQUIRE(ind->is_processed());
        return ind;
    };

    SECTION("addClone leaves the population owning its individual") {
        GGenomeFixedSizePriorityQueue q(5);
        auto const ind = make_processed();
        q.addClone(ind);
        REQUIRE(q.size() == 1);
        REQUIRE(ind != nullptr);
        // A copy was taken -- the archive must not alias the population's individual.
        CHECK(&q.best() != ind.get());
    }

    SECTION("add takes the individual over") {
        GGenomeFixedSizePriorityQueue q(5);
        auto ind = make_processed();
        auto const *raw = ind.get();
        q.add(std::move(ind));
        REQUIRE(q.size() == 1);
        CHECK(ind == nullptr); // NOLINT(bugprone-use-after-move)
        CHECK(&q.best() == raw);
    }

    SECTION("whole population and sub-range") {
        std::vector<std::unique_ptr<GGenome>> pop;
        pop.reserve(4);
        for(std::size_t i = 0; i < 4; i++) {
            pop.push_back(make_processed());
        }

        GGenomeFixedSizePriorityQueue q_all(10);
        q_all.addClone(pop, false);
        CHECK(q_all.size() == 4);

        GGenomeFixedSizePriorityQueue q_range(10);
        q_range.addClone(pop.begin(), pop.begin() + 2, false);
        CHECK(q_range.size() == 2);

        // The population is untouched by either call.
        for(auto const &ind : pop) {
            CHECK(ind != nullptr);
        }
    }

    SECTION("the first dirty position names an item that was changed after it was admitted") {
        // The archive hands its items out read-only; a caller that kept a pointer to an item it
        // handed over can still change it
        GGenomeFixedSizePriorityQueue q(5);
        auto changed = make_processed();
        GGenome *const raw = changed.get();
        q.add(std::move(changed));
        q.add(make_processed());
        REQUIRE(q.size() == 2);
        CHECK_FALSE(q.firstDirtyPosition().has_value());
        raw->randomInit(ActivityMode::ALL);
        REQUIRE_FALSE(raw->is_processed());
        std::size_t const position = &q.at(0) == raw ? 0 : 1;
        REQUIRE(&q.at(position) == raw);
        CHECK(q.firstDirtyPosition() == std::optional<std::size_t>(position));
    }

    SECTION("an unprocessed individual is never admitted") {
        GGenomeFixedSizePriorityQueue q(5);
        std::unique_ptr<GGenome> dirty = std::make_unique<Gem::Tests::GSphere>(3);
        dirty->randomInit(ActivityMode::ALL);
        REQUIRE_FALSE(dirty->is_processed());
        q.addClone(dirty);
        CHECK(q.empty());
    }
}

/******************************************************************************/

// Individuals share their rules as clones do, or because one was told to follow another; a change made
// through one of them reaches the others. policy() shows the rules and gives no way to change them.
TEST_CASE("GGenome: individuals that share a problem policy follow one set of rules", "[flat]") {
    STATIC_CHECK(
        std::same_as<
            decltype(std::declval<const GGenome &>().policy()),
            std::shared_ptr<const Gem::Geneva::Genome::GProblemPolicy>>
    );

    GSphere a(3);
    GSphere b(3);
    CHECK(a.policy() != b.policy()); // made one by one: rules of their own
    b.settings().sigmoid_scale = 7.;
    CHECK(a.settings().sigmoid_scale != 7.);

    b.sharePolicyOf(a);
    CHECK(b.policy() == a.policy());
    CHECK(b.settings().sigmoid_scale == a.settings().sigmoid_scale); // a's rules, not b's
    CHECK(a.clone<GGenome>()->policy() == a.policy());

    b.settings().sigmoid_scale = 9.;
    CHECK(a.settings().sigmoid_scale == 9.);
    a.settings().max_mode = Gem::Geneva::MaxMode::MAXIMIZE;
    CHECK(b.settings().max_mode == Gem::Geneva::MaxMode::MAXIMIZE);

    b.sharePolicyOf(b); // follows itself: nothing changes
    CHECK(b.policy() == a.policy());
}

/******************************************************************************/

// A problem policy is what the individual ranks and checks its feasibility by: an empty one is
// refused where it is installed, with a message that says so, instead of failing at the first
// evaluation
TEST_CASE("GGenome: an empty problem policy is refused", "[flat]") {
    GSphere ind(3);
    CHECK_THROWS_WITH(
        ind.setPolicy(nullptr),
        Catch::Matchers::ContainsSubstring("Tried to install an empty problem policy")
    );
    CHECK(ind.process().rawFitness() == 3.); // the individual keeps its policy and evaluates
}

TEST_CASE("GGenome: the assigned iteration can be set and read", "[flat]") {
    GSphere p_test(3);

    for(std::uint32_t i = 1; i < 10; i++) {
        CHECK_NOTHROW(p_test.setAssignedIteration(i));
        CHECK(p_test.assignedIteration() == i);
    }
}

TEST_CASE(
    "GGenome: the settings round-trip through their file and the individual's serialization",
    "[flat][settings]"
) {
    GGenomeSettings values;
    values.eval_policy = EvaluationPolicy::SIGMOID;
    values.sigmoid_scale = 2.5;
    values.barrier = 123.;
    values.max_mode = MaxMode::MAXIMIZE;
    REQUIRE(not(values == GGenomeSettings{}));

    SECTION("through the configuration file") {
        namespace Fs = std::filesystem;
        const Fs::path base =
            Gem::Common::Testing::processScratchPath("geneva_flat_settings_tests");
        Fs::create_directories(base);
        const Fs::path path = base / "GGenomeSettings.json";
        Fs::remove(path);
        Gem::Common::writeSettings(path, values);
        CHECK(Gem::Common::readSettings<GGenomeSettings>(path) == values);

        // The individual's own options are the same keys
        GSphere ind(3);
        ind.readConfigFile(path);
        CHECK(ind.settings() == values);
        Fs::remove(path);
    }

    SECTION("through the serialization of the individual") {
        GSphere ind(3);
        ind.settings() = values;
        for(const auto mode :
            {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
            GSphere restored;
            restored.fromString(ind.toString(mode), mode);
            CHECK(restored.settings() == values);
        }
    }
}

// A problem object is copied and moved on construction; it is not assigned (a genome is loaded from
// another with load(), and an individual is cloned)
static_assert(std::is_copy_constructible_v<GSphere>);
static_assert(std::is_move_constructible_v<GSphere>);
static_assert(not std::is_copy_assignable_v<GSphere>);
static_assert(not std::is_move_assignable_v<GSphere>);

TEST_CASE("GGenomeT: a problem object is copied and moved on construction", "[flat]") {
    GSphere original(3);
    original.randomInit(ActivityMode::ALL);
    const auto values = original.parameterValues<double>();
    REQUIRE(values.size() == 3);

    GSphere copied(original);
    CHECK(copied.parameterValues<double>() == values);
    GSphere moved(std::move(copied));
    CHECK(moved.parameterValues<double>() == values);
}

TEST_CASE(
    "GGenome: check() and checkSettings() and the start of a run refuse unfit settings",
    "[flat][settings]"
) {
    using Catch::Matchers::ContainsSubstring;
    GSphere ind(3);
    const auto refused = [&ind](auto change, const char *what) {
        GGenomeSettings s = ind.settings();
        change(s);
        CHECK_THROWS_WITH(s.check(), ContainsSubstring(what));
        const GGenomeSettings before = ind.settings();
        ind.settings() = s;
        CHECK_THROWS_WITH(ind.checkSettings(), ContainsSubstring(what));
        CHECK(ind.settings() == s); // refused, not corrected
        ind.settings() = before;
        CHECK_NOTHROW(ind.checkSettings());
    };
    refused([](auto &s) { s.sigmoid_scale = 0.; }, "sigmoid_scale is 0; it must be > 0");
    refused([](auto &s) { s.sigmoid_scale = -1.; }, "sigmoid_scale is -1; it must be > 0");
    refused([](auto &s) { s.barrier = 0.; }, "barrier is 0; it must be > 0");
    refused([](auto &s) { s.barrier = -5.; }, "barrier is -5; it must be > 0");

    // A change through one individual reaches its clones, which share the settings
    const auto clone = ind.clone();
    ind.settings().sigmoid_scale = 7.;
    CHECK(clone->settings().sigmoid_scale == 7.);
    ind.settings() = GGenomeSettings{};

    // A value written into settings() directly is refused when a run starts
    auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->settings().max_iterations = 1;
    for(int i = 0; i < 4; ++i) {
        ea->push_back(ind.clone());
    }
    populationOf(*ea).at(0)->settings().barrier =
        -1.; // the policy is shared: every individual has it
    CHECK(populationOf(*ea).at(3)->settings().barrier == -1.);
    CHECK_THROWS_WITH(ea->optimize(), ContainsSubstring("barrier"));
}

TEST_CASE("GIndividualFactoryT: a genome setting that does not fit is refused", "[flat][factory]") {
    namespace Fs = std::filesystem;
    const Fs::path base = Gem::Common::Testing::processScratchPath("geneva_flat_factory_tests");
    Fs::create_directories(base);
    const Fs::path cfg = base / "FactorySphereBadSigmoidScale.json";
    {
        std::ofstream out(cfg);
        out << R"({ "sigmoid_scale": { "value": -2.0 } })";
    }
    GIndividualFactoryT<GFactorySphere> f(cfg);
    CHECK_THROWS_WITH(
        f.get_as<GFactorySphere>(),
        Catch::Matchers::ContainsSubstring("sigmoid_scale")
    );
    // The key of an earlier version is refused with its name now
    std::ofstream(cfg) << R"({ "steepness": { "value": 2.0 } })";
    CHECK_THROWS_WITH(
        GIndividualFactoryT<GFactorySphere>(cfg).get_as<GFactorySphere>(),
        Catch::Matchers::ContainsSubstring("is called \"sigmoid_scale\" now")
    );
    Fs::remove(cfg);
}

TEST_CASE("GGenome::modifyForTest changes the genome", "[flat]") {
    GSphere original(3);
    GSphere changed(original);
    CHECK(changed.modifyForTest());
    CHECK(changed.assignedIteration() == original.assignedIteration() + 1);
    CHECK_THROWS_AS(
        changed.compare(
            original,
            Gem::Common::Expectation::EQUALITY,
            Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
        ),
        Gem::Common::GExpectationViolation
    );
}

/******************************************************************************/

namespace {
/** Whether GArmedConstraint throws; set only by the test below, on its own thread */
bool g_constraint_armed = false; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/** A constraint that holds, or throws once it is armed */
class GArmedConstraint final
  : public Gem::Common::GReflectiveInterfaceT<GArmedConstraint, Genome::GConstraint> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GenomeTestsArmedConstraint";

protected:
    double check_(const Genome::GGenome *) const override {
        if(g_constraint_armed) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "the armed constraint throws" << '\n'
            );
        }
        return 0.;
    }
};
} // namespace

/******************************************************************************/
TEST_CASE(
    "cannibalize changes neither genome when a constraint throws on the new values",
    "[flat][regression]"
) {
    using Catch::Matchers::ContainsSubstring;
    // The take-over is all or nothing: guards against a genome left with the new parameters and
    // its old fitness (or none) when a step after the first throws
    GSphere p(3);
    p.setParameterValues<double>(std::vector<double>{3., 3., 3.});
    p.addConstraint(GArmedConstraint{});
    p.process();
    GSphere cp(3);
    cp.setParameterValues<double>(std::vector<double>{0.1, 0.2, 0.3});
    cp.process();
    auto const p_layout = p.layout();
    auto const cp_layout = cp.layout();
    double const cp_fitness = cp.rawFitness(0);

    g_constraint_armed = true;
    CHECK_THROWS_WITH(p.cannibalize(cp), ContainsSubstring("the armed constraint throws"));
    g_constraint_armed = false;

    CHECK(p.parameterValues<double>() == std::vector<double>{3., 3., 3.});
    CHECK(p.is_processed());
    CHECK(p.rawFitness(0) == 27.);
    CHECK(p.layout() == p_layout);
    CHECK(cp.parameterValues<double>() == std::vector<double>{0.1, 0.2, 0.3});
    CHECK(cp.rawFitness(0) == cp_fitness);
    CHECK(cp.layout() == cp_layout);

    // Without the throw it takes the values and the fitness over
    p.cannibalize(cp);
    CHECK(p.parameterValues<double>() == std::vector<double>{0.1, 0.2, 0.3});
    CHECK(p.rawFitness(0) == cp_fitness);
}

/******************************************************************************/
TEST_CASE(
    "checkIndividualFits refuses an individual of another class or layout",
    "[flat][regression]"
) {
    using Catch::Matchers::ContainsSubstring;
    GSphere three(3);
    GSphere other_three(3);
    other_three.setParameterValues<double>(std::vector<double>{1., 2., 3.});
    CHECK_NOTHROW(Genome::checkIndividualFits(other_three, three, "the individual"));
    CHECK_THROWS_WITH(
        Genome::checkIndividualFits(GSphere(2), three, "the individual"),
        ContainsSubstring("the individual has another layout") &&
            ContainsSubstring("2 double, 0 float, 0 int32 and 0 bool parameter(s) against 3 double")
    );
    CHECK_THROWS_WITH(
        Genome::checkIndividualFits(Gem::Tests::GFactorySphere(), three, "the individual"),
        ContainsSubstring("the individual is of the class")
    );

    // With the same number of parameters the message names the first one that differs
    auto const with = [](auto const &group) {
        GSphere sphere(3);
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-1., 1.});
        group(b);
        sphere.setGenome(b.build());
        return sphere;
    };
    GSphere const reference =
        with([](auto &b) { b.template add<double>(2, Genome::Bounds{-5., 5.}); });
    CHECK_THROWS_WITH(
        Genome::checkIndividualFits(
            with([](auto &b) { b.template add<double>(2, Genome::Bounds{-5., 9.5}); }),
            reference,
            "the individual"
        ),
        ContainsSubstring("double parameter 1 has the bounds -5 to 9.5, not the bounds -5 to 5")
    );
    CHECK_THROWS_WITH(
        Genome::checkIndividualFits(
            with([](auto &b) {
                b.template add<double>(2, Genome::Unbounded<double>{.init_range = {-5., 5.}});
            }),
            reference,
            "the individual"
        ),
        ContainsSubstring("double parameter 1 has no bounds, not the bounds -5 to 5")
    );
    CHECK_THROWS_WITH(
        Genome::checkIndividualFits(
            with([](auto &b) {
                b.template add<double>(2, Genome::Bounds{-5., 5.}).separateGroups();
            }),
            reference,
            "the individual"
        ),
        ContainsSubstring("the same parameters and bounds, but other groups")
    );
}

/******************************************************************************/
namespace {
/** Two doubles, two floats and two integers in [-5, 5], 1 at the start; the sum of their values */
class GThreeTypes : public Genome::GGenomeT<GThreeTypes> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GenomeTestsThreeTypes";

    GThreeTypes() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds<double>{.lower = -5., .upper = 5.}).init(1.);
        b.add<float>(2, Genome::Bounds<float>{.lower = -5.F, .upper = 5.F}).init(1.F);
        b.add<std::int32_t>(2, Genome::Bounds<std::int32_t>{.lower = -5, .upper = 5}).init(1);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        for(double const x : this->fpParameterValues()) {
            sum += x;
        }
        for(std::int32_t const x : this->parameterValues<std::int32_t>()) {
            sum += x;
        }
        return {sum};
    }
};
} // namespace

TEST_CASE("a refused write of parameter values changes nothing", "[flat][regression]") {
    // Guards against an individual that holds the values before the refused one beside its old fitness
    GThreeTypes p;
    p.process();
    double const fitness = p.rawFitness(0);
    auto const fp_values = p.fpParameterValues();
    auto const integers = p.parameterValues<std::int32_t>();
    double const nan = std::numeric_limits<double>::quiet_NaN();
    auto const check_unchanged = [&] {
        CHECK(p.fpParameterValues() == fp_values);
        CHECK(p.parameterValues<std::int32_t>() == integers);
        CHECK(p.is_processed());
        CHECK(p.rawFitness(0) == fitness);
    };
    CHECK_THROWS(p.setParameterValues<double>(std::vector<double>{3., 7.}));
    check_unchanged();
    CHECK_THROWS(p.setParameterValues<double>(std::vector<double>{3., nan}));
    check_unchanged();
    CHECK_THROWS(p.setParameterValues<float>(std::vector<float>{3.F, 7.F}));
    check_unchanged();
    CHECK_THROWS(p.setParameterValues<std::int32_t>(std::vector<std::int32_t>{3, 6}));
    check_unchanged();
    CHECK_THROWS(p.setFpParameterValues(std::vector<double>{3., 7., 2., 2.}));
    check_unchanged();
    CHECK_THROWS(p.setFpParameterValues(std::vector<double>{3., 3., 2., 7.})); // a float refused
    check_unchanged();

    // A write that is taken makes the individual due
    p.setFpParameterValues(std::vector<double>{3., 3., 2., 2.});
    CHECK(p.is_due_for_processing());
    CHECK(p.fpParameterValues() == std::vector<double>{3., 3., 2., 2.});
}

TEST_CASE("a refused write of internal values leaves the individual due", "[flat][regression]") {
    // The algorithms' write folds value by value; the fold refuses NaN
    GThreeTypes p;
    p.process();
    double const nan = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS(p.setInternalFpValues(std::vector<double>{0.25, nan, 0., 0.}));
    CHECK(p.is_due_for_processing());
}

/******************************************************************************/
