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
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GSettings.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GConstraint.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "hap/GRandomT.hpp"
#include "oa/GAdaptionConfigInternals.hpp" // library-private: what an algorithm does with its configuration
#include "weft/GArchivePolymorphic.hpp"

#include "GAdaptionFiles.hpp"

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace Gem::Tests {

/******************************************************************************/
/**
 * A mixed flat individual used to exercise the OA-owned adaption config + free functions: two FP groups
 * sharing the interned label "position", one unlabelled FP group, an int32 group with an integer Gauss
 * adaptor labelled "count", and a bool group with a flip adaptor.
 */
class GAdaptCfgIndividual : public GGenomeT<GAdaptCfgIndividual> {
public:
    using genome_only =
        void; // b2: genome-only flat leaf -- opt into GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GAdaptCfgIndividual";

    GAdaptCfgIndividual() {
        buildGenome();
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
    void buildGenome() {
        // Structure + labels only; the adaptors are authored on the OA config (see authoredConfig()).
        GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-5., 5.}).label("position");    // d group 0
        b.add<double>(2, Genome::Bounds{-5., 5.}).label("position");    // d group 1
        b.add<double>(Genome::Bounds{-5., 5.}).init(0.);                // d group 2 (unlabelled)
        b.add<std::int32_t>(2, Genome::Bounds{-10, 10}).label("count"); // i group 0
        b.add<bool>(2);                                                 // b group 0
        this->setGenome(b.build());
    }
};

} // namespace Gem::Tests

using Gem::Tests::GAdaptCfgIndividual;

/******************************************************************************/
/**
 * Builds the OA config for GAdaptCfgIndividual: a Gauss adaptor (seed 0.5) on each of the three FP groups,
 * an integer Gauss adaptor on the int group and a flip adaptor on the bool group -- the settings the
 * adaption needs, authored on the (structure-derived) config.
 */
static OA::GAdaptionConfig authoredConfig(const GAdaptCfgIndividual &ind) {
    OA::GAdaptionConfig cfg(ind); // structure skeleton from the genome
    cfg.groupDouble(0).gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    cfg.groupDouble(1).gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    cfg.groupDouble(2).gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    cfg.groupInt32(0).int32Gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    cfg.groupBool(0).flip({.adaption_probability = 1.0});
    return cfg;
}

/******************************************************************************/
TEST_CASE("GAdaptionConfig: built from a genome it addresses existing groups", "[flat][adaptcfg]") {
    GAdaptCfgIndividual const ind;
    auto cfg = authoredConfig(ind);

    // Mirrors the genome's group structure.
    CHECK(cfg.doubleGroups().size() == 3);
    CHECK(cfg.int32Groups().size() == 1);
    CHECK(cfg.boolGroups().size() == 1);

    // Authoring a group that exists is fine; an out-of-range index throws.
    CHECK_NOTHROW(cfg.groupDouble(0).gauss(
        {.sigma = 0.4,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    ));
    CHECK_THROWS_AS(cfg.groupDouble(3), Gem::Common::GException);
    CHECK_THROWS_AS(cfg.groupInt32(5), Gem::Common::GException);
}

/******************************************************************************/
TEST_CASE("GAdaptionConfig: label resolution is one-to-many", "[flat][adaptcfg]") {
    GAdaptCfgIndividual const ind;
    auto cfg = authoredConfig(ind);

    // "position" tags the two FP groups; "count" the one int group; an absent label resolves to none.
    CHECK(cfg.groupsForLabel("position").size() == 2);
    CHECK(cfg.groupsForLabel("count").size() == 1);
    CHECK(cfg.groupsForLabel("absent").empty());

    // Authoring by an absent label throws; by a present one spans every tagged group.
    CHECK_THROWS_AS(cfg.forLabel("absent"), Gem::Common::GException);
    CHECK_NOTHROW(cfg.forLabel("position")
                      .gauss(
                          {.sigma = 0.3,
                           .sigma_sigma = 0.8,
                           .min_sigma = 1e-3,
                           .max_sigma = 2.,
                           .adaption_probability = 1.}
                      ));

    // The setting reached BOTH "position" groups (group 0 and group 1), not just the first.
    CHECK(cfg.doubleGroups()[0].start_sigma == 0.3);
    CHECK(cfg.doubleGroups()[1].start_sigma == 0.3);
    CHECK(cfg.doubleGroups()[2].start_sigma == 0.5); // the unlabelled group is untouched
}

/******************************************************************************/
TEST_CASE(
    "GAdaptionConfig: a handle spans its groups and a label handle sets the mode of all its types "
    "and a configuration is assigned as a whole",
    "[flat][adaptcfg]"
) {
    GAdaptCfgIndividual const ind;
    auto cfg = authoredConfig(ind);

    CHECK(cfg.groupDouble(0).size() == 1);
    CHECK(cfg.groupInt32(0).size() == 1);
    CHECK(cfg.groupBool(0).size() == 1);

    CHECK(cfg.doubleGroups()[0].active);
    CHECK(cfg.doubleGroups()[1].active);
    cfg.forLabel("position").adaptionMode(AdaptionMode::NEVER);
    CHECK_FALSE(cfg.doubleGroups()[0].active);
    CHECK_FALSE(cfg.doubleGroups()[1].active);
    CHECK(cfg.doubleGroups()[2].active); // the unlabelled group is untouched

    // Assigned by copy and by move: the target is equal to the source
    OA::GAdaptionConfig copied(ind);
    copied = cfg;
    CHECK(copied == cfg);
    OA::GAdaptionConfig moved(ind);
    const OA::GAdaptionConfig before_move = cfg;
    moved = std::move(cfg);
    CHECK(moved == before_move);
}

/******************************************************************************/
TEST_CASE(
    "GAdaptionConfig: checkConsistency accepts the authoring genome and rejects a different one",
    "[flat][adaptcfg]"
) {
    GAdaptCfgIndividual const ind;
    auto const cfg = authoredConfig(ind);

    // Same structure -> ok.
    CHECK_NOTHROW(cfg.checkConsistency(ind));

    // A structurally different genome (1 double, no other channels) -> throws.
    GGenomeBuilder other;
    other.add<double>(Genome::Bounds{-1., 1.}).init(0.); // structure only
    std::shared_ptr<const GGenomeLayout> const other_layout = other.buildLayout();
    CHECK_THROWS_AS(cfg.checkConsistency(*other_layout), Gem::Common::GException);
}

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent stochastic robustness test: the fold/write-fold invariants over the SAME per-rep before/after state are tightly coupled and would only be scattered by splitting
TEST_CASE(
    "GAdaption: runAdaptionKernels mutates within bounds (config-driven)",
    "[flat][adaptcfg]"
) {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;

    // Robust over repeats -- stochastic adaption must keep producing in-bounds changes.
    for(int rep = 0; rep < 20; ++rep) {
        GAdaptCfgIndividual ind;
        auto const cfg = authoredConfig(ind);

        // The per-group adaption STATE is OA-owned scratch (on the slot in a live run); here a standalone
        // store, seeded from the config.
        GAuxiliaryStore scratch;
        OA::seedAdaptionState(scratch, cfg);

        auto const before = ind.parameterValues<double>();

        std::size_t total = 0;
        for(int it = 0; it < 5; ++it) {
            total += OA::runAdaptionKernels(ind, scratch, cfg, gr);
        }
        CHECK(total > 0); // ad_prob == 1 over several iterations -> something adapts

        // The folded (external) double values stay strictly within [-5, 5).
        auto const after = ind.parameterValues<double>();
        REQUIRE(after.size() == before.size());
        for(double const x : after) {
            CHECK(x >= -5.);
            CHECK(x < 5.);
        }
        // Integer values fold into the closed range [-10, 10].
        auto const iv = ind.parameterValues<std::int32_t>();
        for(std::int32_t const x : iv) {
            CHECK(x >= -10);
            CHECK(x <= 10);
        }
        CHECK(before != after); // values actually moved

        // WRITE-FOLD invariant (normalized-genome architecture §2.2): the kernels add their step to the
        // raw internal value, then foldConstrainedValuesInPlace() folds each bounded value back into the
        // canonical internal interval [-0.5, 0.5). The external value is its affine image (box [-5, 5):
        // scale = 10, anchor = 0, so external == internal * 10). Verify the raw store is in the canonical
        // interval and maps to the external value.
        std::span<const double> const store_d = ind.internalDoubleValues();
        REQUIRE(store_d.size() == after.size());
        for(std::size_t k = 0; k < after.size(); ++k) {
            CHECK(store_d[k] >= -0.5);
            CHECK(store_d[k] < 0.5);
            const double tol = 8. * std::numeric_limits<double>::epsilon() * 10.;
            CHECK(
                std::abs(after[k] - store_d[k] * 10.) <= tol
            ); // external == internal * scale (anchor 0)
        }
        std::span<const std::int32_t> const store_i = ind.internalInt32Values();
        REQUIRE(store_i.size() == iv.size());
        for(std::size_t k = 0; k < iv.size(); ++k) {
            CHECK(store_i[k] == iv[k]); // internal == external for ints too
        }
    }
}

/******************************************************************************/
TEST_CASE("GAdaption: readAdaptionSigmas + resetAdaptionState round-trip", "[flat][adaptcfg]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;

    GAdaptCfgIndividual ind;
    auto const cfg = authoredConfig(ind);

    // The per-group adaption STATE is OA-owned scratch (on the slot in a live run); here a standalone
    // store, seeded from the config.
    GAuxiliaryStore scratch;
    OA::seedAdaptionState(scratch, cfg);

    // One sigma per Gauss group (3 FP groups here); all start at the seed 0.5.
    std::vector<double> const sig0 =
        OA::readAdaptionSigmas(scratch, cfg, Gem::Geneva::Genome::ChannelTag::DOUBLE);
    REQUIRE(sig0.size() == 3);
    for(double const s : sig0) {
        CHECK(s == 0.5);
    }
    // The integer Gauss adaptor reports its single group's sigma too.
    CHECK(OA::readAdaptionSigmas(scratch, cfg, Gem::Geneva::Genome::ChannelTag::INT32).size() == 1);
    // The bool channel has no Gauss adaption, and so no sigma
    CHECK_THROWS(OA::readAdaptionSigmas(scratch, cfg, Gem::Geneva::Genome::ChannelTag::BOOL));

    // Drive sigma away from its seed, then reset it back.
    bool moved = false;
    for(int it = 0; it < 50 && not moved; ++it) {
        OA::runAdaptionKernels(ind, scratch, cfg, gr);
        std::vector<double> const s =
            OA::readAdaptionSigmas(scratch, cfg, Gem::Geneva::Genome::ChannelTag::DOUBLE);
        for(double const v : s) {
            if(v != 0.5) {
                moved = true;
            }
        }
    }
    CHECK(moved); // sigma self-adapted away from the seed

    OA::resetAdaptionState(scratch, cfg);
    std::vector<double> const sig_reset =
        OA::readAdaptionSigmas(scratch, cfg, Gem::Geneva::Genome::ChannelTag::DOUBLE);
    REQUIRE(sig_reset.size() == 3);
    for(double const s : sig_reset) {
        CHECK(s == 0.5); // back to the configured seed
    }
}

/******************************************************************************/
TEST_CASE("GAdaptionConfig: seedAdaptionState seeds the per-group state", "[flat][adaptcfg]") {
    GAdaptCfgIndividual const ind;
    auto cfg = authoredConfig(ind);

    // Author a distinct seed, install it into a scratch store, and read it back through the sigma reader.
    cfg.groupDouble(0).gauss(
        {.sigma = 1.25,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    GAuxiliaryStore scratch;
    OA::seedAdaptionState(scratch, cfg);

    std::vector<double> sig =
        OA::readAdaptionSigmas(scratch, cfg, Gem::Geneva::Genome::ChannelTag::DOUBLE);
    REQUIRE(sig.size() == 3);
    CHECK(sig[0] == 1.25); // the re-seeded group
    CHECK(sig[1] == 0.5);  // the others keep their original seed
    CHECK(sig[2] == 0.5);
}

/******************************************************************************/
// A labelled bi-Gauss group can be authored by name: the label handle forwards biGauss as it
// forwards gauss/int32Gauss/flip/adaptionMode. biGauss through forLabel() must author every FP
// group carrying the label.
TEST_CASE("GAdaptionConfig: biGauss is authorable by label", "[flat][adaptcfg]") {
    GAdaptCfgIndividual const ind;
    auto cfg = authoredConfig(ind);

    CHECK_NOTHROW(cfg.forLabel("position")
                      .biGauss(
                          {.sigma1 = 0.25,
                           .sigma_sigma1 = 0.8,
                           .min_sigma1 = 1e-3,
                           .max_sigma1 = 2.,
                           .sigma2 = 0.15,
                           .sigma_sigma2 = 0.8,
                           .min_sigma2 = 1e-3,
                           .max_sigma2 = 2.,
                           .delta = 0.05,
                           .sigma_delta = 0.8,
                           .min_delta = 0.,
                           .max_delta = 0.5,
                           .adaption_probability = 1.}
                      ));

    // Both "position" groups became bi-Gauss groups with the requested start sigmas ...
    CHECK(cfg.doubleGroups()[0].has_bigauss);
    CHECK(cfg.doubleGroups()[1].has_bigauss);
    CHECK(cfg.doubleGroups()[0].start_sigma1 == 0.25);
    CHECK(cfg.doubleGroups()[1].start_sigma2 == 0.15);

    // ... and the unlabelled group is untouched.
    CHECK_FALSE(cfg.doubleGroups()[2].has_bigauss);
}

/******************************************************************************/
// The adaption file (GAdaptionRules): rules for the groups of a genome it does not know, resolved
// at the start of a run into the configuration gauss() and flip() author in code.
namespace Gem::Tests {

/**
 * @brief A genome of double and bool groups only, the value types an adaption file configures: two
 * double groups labelled "position", an unlabelled double group, a bool group labelled "flags"
 * and an unlabelled bool group
 */
class GRuleIndividual : public GGenomeT<GRuleIndividual> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GRuleIndividual";

    GRuleIndividual() {
        GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-5., 5.}).label("position");
        b.add<double>(2, Genome::Bounds{-5., 5.}).label("position");
        b.add<double>(Genome::Bounds{-5., 5.});
        b.add<bool>(2).label("flags");
        b.add<bool>();
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/** @brief A genome of two float groups, the second labelled "fine" */
class GFloatRuleIndividual : public GGenomeT<GFloatRuleIndividual> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GFloatRuleIndividual";

    GFloatRuleIndividual() {
        GGenomeBuilder b;
        b.add<float>(2, Genome::Bounds<float>{-1.f, 1.f});
        b.add<float>(3, Genome::Bounds<float>{-1.f, 1.f}).label("fine");
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/** @brief A genome of one group of three values of one type, fixed if asked */
class GOneGroupIndividual : public GGenomeT<GOneGroupIndividual> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GOneGroupIndividual";

    enum class Kind : std::uint8_t {
        DOUBLE,
        INT32,
        BOOL
    };

    explicit GOneGroupIndividual(Kind kind = Kind::DOUBLE, bool fixed = false) {
        GGenomeBuilder b;
        if(kind == Kind::DOUBLE and fixed) {
            b.add<double>(3, Genome::Bounds{-5., 5.}).init(1.).fixed();
        }
        else if(kind == Kind::DOUBLE) {
            b.add<double>(3, Genome::Bounds{-5., 5.}).init(1.);
        }
        else if(kind == Kind::INT32) {
            b.add<std::int32_t>(3, Genome::Bounds{-10, 10}).init(1);
        }
        else {
            b.add<bool>(3);
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

} // namespace Gem::Tests

using Gem::Tests::adaptionFile;

TEST_CASE(
    "GAdaptionRules: an adaption file gives the configuration gauss() and flip() give in code",
    "[flat][adaptcfg][adaptionfile]"
) {
    using Gem::Tests::GRuleIndividual;
    const GRuleIndividual ind;
    const OA::GAdaptionRules rules(adaptionFile("full.json", R"({
      "defaults": {
        "double": { "adaptor": { "value": "gauss" }, "sigma": { "value": 0.2 },
                    "sigma_sigma": { "value": 0.3 }, "min_sigma": { "value": 0.01 },
                    "max_sigma": { "value": 0.9 }, "adaption_probability": { "value": 0.8 },
                    "sigma_adaption_interval": { "value": 2 } },
        "bool": { "adaptor": { "value": "flip" }, "adaption_probability": { "value": 0.07 },
                  "mode": { "value": "ALWAYS" } }
      },
      "labels": {
        "position": { "sigma": { "value": 0.11 }, "adaption_probability": { "value": 0.0041 },
                      "sigma_sigma": { "value": "auto" }, "mode": { "value": "NEVER" } },
        "flags": { "adaption_probability": { "value": 0.3 }, "adaption_probability_rate": { "value": 0.1 },
                   "min_adaption_probability": { "value": 0.05 }, "max_adaption_probability": { "value": 0.6 } }
      },
      "max_unsuccessful_adaptions": { "value": 7 },
      "max_retries_until_valid": { "value": 3 }
    })"));

    // The same numbers in code, through the named fields of the adaptors' settings
    OA::GAdaptionConfig in_code(ind);
    in_code.forLabel("position")
        .gauss(
            {.sigma = 0.11,
             .sigma_sigma = OA::AUTOMATIC,
             .min_sigma = 0.01,
             .max_sigma = 0.9,
             .adaption_probability = 0.0041,
             .sigma_adaption_interval = 2,
             .mode = AdaptionMode::NEVER}
        );
    const OA::GaussSettings unlabelled{
        .sigma = 0.2,
        .sigma_sigma = 0.3,
        .min_sigma = 0.01,
        .max_sigma = 0.9,
        .adaption_probability = 0.8,
        .sigma_adaption_interval = 2
    };
    in_code.groupDouble(2).gauss(unlabelled);
    in_code.forLabel("flags").flip(
        {.adaption_probability = 0.3,
         .adaption_probability_rate = 0.1,
         .min_adaption_probability = 0.05,
         .max_adaption_probability = 0.6,
         .mode = AdaptionMode::ALWAYS}
    );
    in_code.groupBool(1).flip({.adaption_probability = 0.07, .mode = AdaptionMode::ALWAYS});
    in_code.setMaxUnsuccessfulAdaptions(7);
    in_code.setMaxRetriesUntilValid(3);

    const auto from_file = rules.resolve(ind);
    CHECK(from_file == in_code);
    // The named form is the positional one
    OA::GAdaptionConfig named(ind);
    OA::GAdaptionConfig positional(ind);
    named.groupDouble(2).gauss(unlabelled);
    positional.groupDouble(2).gauss(
        {.sigma = 0.2,
         .sigma_sigma = 0.3,
         .min_sigma = 0.01,
         .max_sigma = 0.9,
         .adaption_probability = 0.8,
         .adaption_probability_rate = 0.,
         .sigma_adaption_interval = 2}
    );
    named.groupBool(1).flip({.adaption_probability = 0.07, .mode = AdaptionMode::ALWAYS});
    positional.groupBool(1).flip(
        {.adaption_probability = 0.07,
         .adaption_probability_rate = 0.,
         .min_adaption_probability = OA::AUTOMATIC,
         .max_adaption_probability = 1.,
         .mode = AdaptionMode::ALWAYS}
    );
    CHECK(named == positional);
    CHECK_FALSE(named == OA::GAdaptionConfig(ind));
    // Not equal by accident: one number apart, the two differ
    in_code.groupDouble(2).gauss({.sigma = 0.2, .sigma_sigma = 0.3, .adaption_probability = 0.81});
    CHECK_FALSE(from_file == in_code);

    // The empty file is the default an algorithm derives from the genome when it was given none
    CHECK(
        OA::GAdaptionRules(adaptionFile("empty.json", "{}")).resolve(ind) ==
        OA::defaultAdaptionConfig(ind)
    );
}

TEST_CASE(
    "GAdaptionRules: what does not fit is refused and named with the nearest key",
    "[flat][adaptcfg][adaptionfile]"
) {
    using Catch::Matchers::ContainsSubstring;
    using Gem::Tests::GRuleIndividual;
    const GRuleIndividual ind;

    SECTION("an unknown key, at the root and in an entry") {
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile("root.json", R"({ "default": {} })")),
            ContainsSubstring("has the unknown key \"default\". Did you mean \"defaults\"?")
        );
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile("type.json", R"({ "defaults": { "dobule": {} } })")),
            ContainsSubstring(
                "has the unknown key \"dobule\" under \"defaults\". Did you mean \"double\"?"
            )
        );
        // A label's entry is read when it meets its groups in a genome
        const OA::GAdaptionRules entry(adaptionFile(
            "entry.json",
            R"({ "labels": { "position": { "sigam": { "value": 0.1 } } } })"
        ));
        CHECK_THROWS_WITH(
            entry.resolve(ind),
            ContainsSubstring("is wrong under \"labels/position\"") and
                ContainsSubstring("the unknown key \"sigam\"") and
                ContainsSubstring("Did you mean \"sigma\"?")
        );
    }

    SECTION("a key of an earlier version, with its name now") {
        for(const auto &[former, key] : {
                std::pair<std::string, std::string>{
                    "adapt_adaption_probability",
                    "adaption_probability_rate"
                },
                std::pair<std::string, std::string>{"adaption_threshold", "sigma_adaption_interval"}
            }) {
            for(const std::string adaptor : {"gauss", "bigauss"}) {
                CAPTURE(former, adaptor);
                const auto file = adaptionFile(
                    "former.json",
                    std::format(
                        R"({{ "defaults": {{ "double": {{ "adaptor": {{ "value": "{}" }}, "{}": {{ "value": 1 }} }} }} }})",
                        adaptor,
                        former
                    )
                );
                CHECK_THROWS_WITH(
                    OA::GAdaptionRules(file),
                    ContainsSubstring("is called \"" + key + "\" now")
                );
            }
        }
    }

    SECTION("a value of the wrong type") {
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile(
                "value.json",
                R"({ "defaults": { "double": { "sigma": { "value": "wide" } } } })"
            )),
            ContainsSubstring("is wrong under \"defaults/double\"")
        );
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile(
                "mode.json",
                R"({ "defaults": { "bool": { "mode": { "value": "SOMETIMES" } } } })"
            )),
            ContainsSubstring("is wrong under \"defaults/bool\"")
        );
    }

    SECTION("a key the adaptor does not take, an adaptor the value type does not have") {
        // A flip adaptor has no sigma: the parser names the key and the nearest one it takes
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile(
                "bool.json",
                R"({ "defaults": { "bool": { "sigma": { "value": 0.1 } } } })"
            )),
            ContainsSubstring("is wrong under \"defaults/bool\"") and
                ContainsSubstring("the unknown key \"sigma\"")
        );
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile(
                "adaptor.json",
                R"({ "defaults": { "double": { "adaptor": { "value": "flip" } } } })"
            )),
            ContainsSubstring(
                "gives the adaptor \"flip\" under \"defaults/double\" to double groups, which "
                "take gauss or bigauss"
            )
        );
        // A Gauss key under a label that switches to the bi-Gauss adaptor
        const OA::GAdaptionRules switched(adaptionFile(
            "switched.json",
            R"({ "labels": { "position": { "adaptor": { "value": "bigauss" },
                                            "sigma": { "value": 0.1 } } } })"
        ));
        CHECK_THROWS_WITH(
            switched.resolve(ind),
            ContainsSubstring("is wrong under \"labels/position\"") and
                ContainsSubstring("the unknown key \"sigma\"")
        );
        // A label's entry meets the type of its groups only in the genome
        const OA::GAdaptionRules label_rules(adaptionFile(
            "label-bool.json",
            R"({ "labels": { "flags": { "max_sigma": { "value": 0.5 } } } })"
        ));
        CHECK_THROWS_WITH(
            label_rules.resolve(ind),
            ContainsSubstring("is wrong under \"labels/flags\"") and
                ContainsSubstring("the unknown key \"max_sigma\"")
        );
    }

    SECTION("a file that is no JSON is reported as an adaption file") {
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile("broken.json", "{ \"defaults\": ")),
            ContainsSubstring("The adaption file ") and ContainsSubstring("is not valid JSON: ")
        );
    }

    SECTION("a part that is no object") {
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile("defaults-array.json", R"({ "defaults": [] })")),
            ContainsSubstring("holds no JSON object under \"defaults\"")
        );
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile("labels-number.json", R"({ "labels": 1 })")),
            ContainsSubstring("holds no JSON object under \"labels\"")
        );
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(
                adaptionFile("label-entry.json", R"({ "labels": { "position": 1 } })")
            ),
            ContainsSubstring("holds no JSON object under \"labels/position\"")
        );
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(
                adaptionFile("type-entry.json", R"({ "defaults": { "double": "gauss" } })")
            ),
            ContainsSubstring("holds no JSON object under \"defaults/double\"")
        );
    }

    SECTION("an adaptor that is no name") {
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile(
                "adaptor-array.json",
                R"({ "defaults": { "double": { "adaptor": { "value": [1, 2] } } } })"
            )),
            ContainsSubstring("is wrong under \"defaults/double\"")
        );
    }

    SECTION("a limit of the wrong type") {
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile(
                "limit.json",
                R"({ "max_unsuccessful_adaptions": { "value": "many" } })"
            )),
            ContainsSubstring("The adaption file ") and ContainsSubstring(" is wrong: ")
        );
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(
                adaptionFile("retries.json", R"({ "max_retries_until_valid": { "value": -1 } })")
            ),
            ContainsSubstring(" is wrong: ")
        );
    }

    SECTION("a label the genome does not have") {
        const OA::GAdaptionRules rules(adaptionFile(
            "label.json",
            R"({ "labels": { "positon": { "sigma": { "value": 0.1 } } } })"
        ));
        CHECK_THROWS_WITH(
            rules.resolve(ind),
            ContainsSubstring(
                "names the label \"positon\", which the genome does not have (its "
                "labels: position, flags)"
            )
        );
    }

    SECTION("a file that does not exist, or holds no object") {
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile("x.json", "{}").parent_path() / "missing.json"),
            ContainsSubstring("does not exist or is not a file")
        );
        CHECK_THROWS_WITH(
            OA::GAdaptionRules(adaptionFile("array.json", "[]")),
            ContainsSubstring("holds no JSON object at its root")
        );
    }
}

TEST_CASE(
    "GAdaptionRules: an adaption file configures every value type and adaptor",
    "[flat][adaptcfg][adaptionfile]"
) {
    // GAdaptCfgIndividual: double groups 0 and 1 labelled "position", an unlabelled double group 2,
    // an int32 group labelled "count", an unlabelled bool group
    const GAdaptCfgIndividual ind;
    const OA::GAdaptionRules rules(adaptionFile("all.json", R"({
      "defaults": {
        "double": { "sigma": { "value": 0.3 } },
        "int32": { "adaptor": { "value": "flip" }, "adaption_probability": { "value": 0.2 } },
        "bool": { "mode": { "value": "ALWAYS" } }
      },
      "labels": {
        "position": { "adaptor": { "value": "bigauss" }, "delta": { "value": 0.2 },
                      "use_symmetric_sigmas": { "value": true } },
        "count": { "adaptor": { "value": "gauss" }, "sigma": { "value": 0.4 } }
      }
    })"));

    OA::GAdaptionConfig in_code(ind);
    // The label switches the adaptor: its entry starts from the bi-Gauss defaults
    in_code.forLabel("position").biGauss({.delta = 0.2, .use_symmetric_sigmas = true});
    in_code.groupDouble(2).gauss({.sigma = 0.3});
    in_code.forLabel("count").int32Gauss({.sigma = 0.4});
    in_code.groupBool(0).flip({.mode = AdaptionMode::ALWAYS});
    CHECK(rules.resolve(ind) == in_code);

    // One group is resolved from its value type and label alone, as one met later in a run would be
    CHECK(std::get<OA::BiGaussSettings>(rules.settingsFor("double", "position", "")).delta == 0.2);
    CHECK(std::get<OA::GaussSettings>(rules.settingsFor("double", "", "")).sigma == 0.3);
    CHECK(
        std::get<OA::FlipSettings>(rules.settingsFor("int32", "", "")).adaption_probability == 0.2
    );
    CHECK(
        std::get<OA::GaussSettings>(rules.settingsFor("float", "unknown", "")).sigma ==
        OA::GaussSettings{}.sigma
    );

    // Without the label's entry the int32 group takes the flip adaptor of its defaults
    const OA::GAdaptionRules flipped(adaptionFile(
        "int-flip.json",
        R"({ "defaults": { "int32": { "adaptor": { "value": "flip" },
                                       "adaption_probability": { "value": 0.2 } } } })"
    ));
    OA::GAdaptionConfig expected(ind);
    expected.groupDouble(0).gauss({});
    expected.groupDouble(1).gauss({});
    expected.groupDouble(2).gauss({});
    expected.groupInt32(0).flip({.adaption_probability = 0.2});
    expected.groupBool(0).flip({});
    CHECK(flipped.resolve(ind) == expected);
}

TEST_CASE(
    "GAdaptionRules: float groups take the numbers narrowed",
    "[flat][adaptcfg][adaptionfile]"
) {
    const Gem::Tests::GFloatRuleIndividual ind;
    const OA::GAdaptionRules rules(adaptionFile("float.json", R"({
      "defaults": { "float": { "sigma": { "value": 0.2 }, "max_sigma": { "value": 0.7 } } },
      "labels": { "fine": { "sigma": { "value": 0.01 } } }
    })"));
    OA::GAdaptionConfig in_code(ind);
    in_code.groupFloat(0).gauss({.sigma = 0.2, .max_sigma = 0.7});
    in_code.forLabel("fine").gauss({.sigma = 0.01, .max_sigma = 0.7});
    CHECK(rules.resolve(ind) == in_code);
}

TEST_CASE(
    "Every adaption file Geneva ships for its individuals reads",
    "[adaptcfg][adaptionfile]"
) {
    // Guards against a shipped file that a renamed key or a typo breaks: it is read only by a user
    std::size_t n_files = 0;
    for(auto const &entry : std::filesystem::directory_iterator(GENEVA_ADAPTION_DIR)) {
        INFO(entry.path().string());
        CHECK_NOTHROW(OA::GAdaptionRules(entry.path()));
        ++n_files;
    }
    CHECK(n_files == 6);
}

TEST_CASE(
    "An adaptor's settings are refused where their numbers do not fit together",
    "[adaptcfg][adaptionfile]"
) {
    // Guards against numbers no adaptor can work with reaching the kernels, from code or a file
    using Catch::Matchers::ContainsSubstring;
    const GAdaptCfgIndividual ind; // double groups, an int32 group, a bool group
    OA::GAdaptionConfig cfg(ind);
    auto const refused = [](auto &&author, std::string const &message) {
        CHECK_THROWS_WITH(author(), ContainsSubstring(message));
    };

    refused([&] { cfg.groupDouble(0).gauss({.sigma = 0.}); }, "gauss(): sigma is 0");
    refused(
        [&] { cfg.groupDouble(0).gauss({.sigma = 2.}); },
        "gauss(): sigma is 2, but must lie in [1e-12, 1]"
    );
    refused(
        [&] { cfg.groupDouble(0).gauss({.min_sigma = 0.5, .max_sigma = 0.4}); },
        "gauss(): min_sigma is 0.5"
    );
    refused([&] { cfg.groupDouble(0).gauss({.min_sigma = -0.1}); }, "gauss(): min_sigma is -0.1");
    refused(
        [&] { cfg.groupDouble(0).gauss({.sigma_sigma = -0.1}); },
        "gauss(): sigma_sigma is -0.1"
    );
    refused(
        [&] { cfg.groupDouble(0).gauss({.max_adaption_probability = 1.5}); },
        "gauss(): max_adaption_probability is 1.5"
    );
    refused(
        [&] {
            cfg.groupDouble(0).gauss(
                {.adaption_probability = 0.5, .min_adaption_probability = 0.6}
            );
        },
        "gauss(): adaption_probability is 0.5"
    );
    refused(
        [&] {
            cfg.groupDouble(0).gauss(
                {.adaption_probability = 0.5, .max_adaption_probability = 0.4}
            );
        },
        "gauss(): adaption_probability is 0.5"
    );
    refused(
        [&] { cfg.groupDouble(0).gauss({.adaption_probability_rate = -0.1}); },
        "gauss(): adaption_probability_rate is -0.1"
    );
    refused([&] { cfg.groupDouble(0).biGauss({.sigma2 = 0.}); }, "biGauss(): sigma2 is 0");
    refused([&] { cfg.groupDouble(0).biGauss({.delta = 3.}); }, "biGauss(): delta is 3");
    refused(
        [&] { cfg.groupDouble(0).biGauss({.sigma_delta = -1.}); },
        "biGauss(): sigma_delta is -1"
    );
    refused([&] { cfg.groupInt32(0).int32Gauss({.sigma = 0.}); }, "int32Gauss(): sigma is 0");
    refused(
        [&] { cfg.groupBool(0).flip({.adaption_probability = 1.2}); },
        "flip(): adaption_probability is 1.2"
    );
    refused([&] { cfg.forLabel("position").gauss({.sigma = 0.}); }, "gauss(): sigma is 0");

    // A file is refused with the entry the numbers come from
    CHECK_THROWS_WITH(
        OA::GAdaptionRules(adaptionFile(
            "unfit.json",
            R"({ "defaults": { "double": { "sigma": { "value": 2.0 } } } })"
        )),
        ContainsSubstring("gives numbers that do not fit together under \"defaults/double\"") and
            ContainsSubstring("sigma is 2")
    );
    const OA::GAdaptionRules label(adaptionFile(
        "unfit-label.json",
        R"({ "labels": { "count": { "adaptor": { "value": "flip" }, "adaption_probability": { "value": -1 } } } })"
    ));
    CHECK_THROWS_WITH(
        label.resolve(ind),
        ContainsSubstring("under \"labels/count\"") and ContainsSubstring("flip(): ")
    );
}

/******************************************************************************/
namespace {
using Gem::Tests::GOneGroupIndividual;

/**
 * @brief Adapts an individual once; an adaption that does not return within 20 s ends the program, as
 * nothing else can end it
 * @param ind The individual @param scratch Its adaption state @param cfg Its configuration
 * @return The number of adaptions
 */
std::size_t
adaptInTime(GOneGroupIndividual &ind, GAuxiliaryStore &scratch, OA::GAdaptionConfig const &cfg) {
    auto const ended = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    const std::jthread watchdog([ended] {
        if(not ended->wait_for(std::chrono::seconds(20))) {
            std::cerr << "An adaption does not return\n" << std::flush;
            std::abort();
        }
    });
    std::size_t const n = OA::adaptIndividual(ind, scratch, cfg);
    ended->count_down();
    return n;
}

/** @brief The adaption state a configuration starts with @param cfg It @return The state */
GAuxiliaryStore startState(OA::GAdaptionConfig const &cfg) {
    GAuxiliaryStore scratch;
    OA::seedAdaptionState(scratch, cfg);
    return scratch;
}
} // namespace

namespace {
/** Refuses every value of the first double parameter but 1 */
class GOnlyOne final : public Gem::Common::GReflectiveInterfaceT<GOnlyOne, Genome::GConstraint> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "AdaptionTestsOnlyOne";

protected:
    double check_(Genome::GGenome const *individual) const override {
        return std::abs(individual->parameterValues<double>().at(0) - 1.) > 1e-9 ? 2. : 0.;
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GOnlyOne) // NOLINT

TEST_CASE("an individual that an adaption changed is due for evaluation", "[flat][adaptcfg]") {
    // A sweep changes the value, the constraint refuses it, and the sweeps after it change nothing up to
    // the limit. Guards against a count of the last sweep alone, with which the individual kept the fitness
    // of its former value.
    using Kind = GOneGroupIndividual::Kind;
    GOneGroupIndividual ind(Kind::DOUBLE);
    ind.addConstraint(GOnlyOne());
    OA::GAdaptionConfig cfg(ind);
    cfg.groupDouble(0).gauss({.adaption_probability = 0.1});
    cfg.setMaxUnsuccessfulAdaptions(1);
    std::size_t n_changed = 0;
    std::size_t n_wrong = 0;
    for(std::size_t run = 0; run < 500; ++run) {
        GOneGroupIndividual child = ind;
        child.process();
        REQUIRE_FALSE(child.is_due_for_processing());
        auto scratch = startState(cfg);
        std::size_t const n = OA::adaptIndividual(child, scratch, cfg);
        bool const changed = child.parameterValues<double>() != ind.parameterValues<double>();
        n_changed += changed ? 1 : 0;
        n_wrong += changed != (n > 0) or changed != child.is_due_for_processing() ? 1 : 0;
        CHECK(scratch.nAdaptions() == n);
    }
    CHECK(n_changed > 0);
    CHECK(n_wrong == 0);
}

/******************************************************************************/
namespace {
/** Refuses every candidate */
class GNever final : public Gem::Common::GReflectiveInterfaceT<GNever, Genome::GConstraint> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "AdaptionTestsNever";

protected:
    double check_(Genome::GGenome const *) const override {
        return 2.;
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GNever) // NOLINT

TEST_CASE("each retry after an invalid adaption starts from the parent", "[flat][adaptcfg]") {
    // Guards against retries that go on from the refused values: their steps add up, and after ten
    // retries a child lay 3.3 step widths away on average instead of one, with a state adapted eleven times
    using Kind = GOneGroupIndividual::Kind;
    GOneGroupIndividual ind(Kind::DOUBLE);
    ind.addConstraint(GNever());
    constexpr double SIGMA = 0.01; // no step reaches a bound
    OA::GAdaptionConfig cfg(ind);
    cfg.groupDouble(0).gauss({.sigma = SIGMA, .sigma_sigma = 0., .adaption_probability = 1.});
    cfg.setMaxRetriesUntilValid(10);
    auto const start = ind.internalFpValues(Gem::Geneva::ActivityMode::ADAPTED);
    double sq_sum = 0.;
    constexpr std::size_t N_RUNS = 4000;
    for(std::size_t run = 0; run < N_RUNS; ++run) {
        GOneGroupIndividual child = ind;
        auto scratch = startState(cfg);
        std::size_t const n = OA::adaptIndividual(child, scratch, cfg);
        CHECK(n == start.size()); // the adaptions of the last retry alone
        double const step =
            (child.internalFpValues(Gem::Geneva::ActivityMode::ADAPTED).at(0) - start.at(0)) /
            SIGMA;
        sq_sum += step * step;
    }
    // The mean square of a standard normal step is 1, with a standard deviation of 0.022 here
    CHECK_THAT(sq_sum / N_RUNS, Catch::Matchers::WithinAbs(1., 0.2));
}

/******************************************************************************/
TEST_CASE("an integer folded back onto its old value is not adapted", "[flat][adaptcfg]") {
    // Guards against a step beyond a bound that the fold takes back and that counts as a change: the
    // child was then evaluated although it equals its parent, every second one with the range [0, 1]
    using Kind = GOneGroupIndividual::Kind;
    GOneGroupIndividual ind(Kind::INT32);
    OA::GAdaptionConfig cfg(ind);
    cfg.groupInt32(0).flip({.adaption_probability = 1.});
    ind.setParameterValues<std::int32_t>(std::vector<std::int32_t>(3, 10)); // the upper bound
    for(std::size_t run = 0; run < 200; ++run) {
        GOneGroupIndividual child = ind;
        auto scratch = startState(cfg);
        CHECK(OA::adaptIndividual(child, scratch, cfg) > 0);
        CHECK(child.parameterValues<std::int32_t>() != ind.parameterValues<std::int32_t>());
    }
}

/******************************************************************************/
TEST_CASE("an adaption with the probability 0 and without a limit returns", "[flat][adaptcfg]") {
    // Guards against the adaption repeating without end sweeps none of which can change a value
    using Kind = GOneGroupIndividual::Kind;
    auto const adapts = [](Kind kind, auto const &configure) {
        GOneGroupIndividual ind(kind);
        OA::GAdaptionConfig cfg(ind);
        configure(cfg);
        cfg.setMaxUnsuccessfulAdaptions(0); // no limit
        auto scratch = startState(cfg);
        return adaptInTime(ind, scratch, cfg) > 0;
    };

    SECTION("the probability of every adaptor") {
        for(double const p : {0., 0.05}) {
            CAPTURE(p);
            bool const changes = p > 0.;
            CHECK(adapts(Kind::DOUBLE, [p](auto &c) {
                      c.groupDouble(0).gauss({.adaption_probability = p});
                  }) == changes);
            CHECK(adapts(Kind::DOUBLE, [p](auto &c) {
                      c.groupDouble(0).biGauss({.adaption_probability = p});
                  }) == changes);
            CHECK(adapts(Kind::INT32, [p](auto &c) {
                      c.groupInt32(0).int32Gauss({.adaption_probability = p});
                  }) == changes);
            CHECK(adapts(Kind::INT32, [p](auto &c) {
                      c.groupInt32(0).flip({.adaption_probability = p});
                  }) == changes);
            CHECK(adapts(Kind::BOOL, [p](auto &c) {
                      c.groupBool(0).flip({.adaption_probability = p});
                  }) == changes);
        }
    }
    SECTION("the self-adaption multiplies, so 0 stays 0") {
        CHECK_FALSE(adapts(Kind::DOUBLE, [](auto &c) {
            c.groupDouble(0).gauss({.adaption_probability = 0., .adaption_probability_rate = 0.5});
        }));
    }
    SECTION("the mode ALWAYS does not ask the probability") {
        CHECK(adapts(Kind::DOUBLE, [](auto &c) {
            c.groupDouble(0).gauss({.adaption_probability = 0., .mode = AdaptionMode::ALWAYS});
        }));
    }
    SECTION("the probability of the individual's state decides") {
        GOneGroupIndividual ind;
        auto const with = [&ind](OA::GaussSettings const &settings) {
            OA::GAdaptionConfig cfg(ind);
            cfg.groupDouble(0).gauss(settings);
            cfg.setMaxUnsuccessfulAdaptions(0);
            return cfg;
        };
        auto const zero = with({.adaption_probability = 0.});
        auto const half = with({.adaption_probability = 0.5});
        auto const lifted = with(
            {.adaption_probability = 0.5,
             .adaption_probability_rate = 0.1,
             .min_adaption_probability = 0.2}
        );
        auto state_of_zero = startState(zero);
        auto state_of_half = startState(half);
        CHECK(adaptInTime(ind, state_of_half, zero) > 0);
        CHECK(adaptInTime(ind, state_of_zero, half) == 0);
        CHECK(adaptInTime(ind, state_of_zero, lifted) > 0); // the lower bound lifts it above 0
    }
    SECTION("a probability that falls to 0 during the adaption") {
        // Its self-adaption with a huge rate takes it below the smallest number or, as often, to 1
        for(std::size_t run = 0; run < 50; ++run) {
            static_cast<void>(adapts(Kind::DOUBLE, [](auto &c) {
                c.groupDouble(0).gauss(
                    {.adaption_probability = 1e-300, .adaption_probability_rate = 100.}
                );
            }));
        }
    }
    SECTION("an adaption file") {
        GOneGroupIndividual ind;
        auto const cfg = OA::GAdaptionRules(adaptionFile("zero-probability.json", R"({
            "defaults": { "double": { "adaption_probability": { "value": 0 } } },
            "max_unsuccessful_adaptions": { "value": 0 } })"))
                             .resolve(ind);
        REQUIRE(cfg.maxUnsuccessfulAdaptions() == 0);
        auto scratch = startState(cfg);
        CHECK(adaptInTime(ind, scratch, cfg) == 0);
    }
}

/******************************************************************************/
TEST_CASE("GAdaptionConfig: only the configuration makes a handle", "[flat][adaptcfg]") {
    // A handle points into the groups of a configuration; only groupDouble() etc. and forLabel()
    // hand one out
    STATIC_REQUIRE_FALSE(
        std::is_constructible_v<OA::GGroupConfigHandleT<double>, std::vector<GroupSpec<double> *>>
    );
    STATIC_REQUIRE_FALSE(
        std::is_constructible_v<
            OA::GGroupSelectionHandle,
            OA::GGroupConfigHandleT<double>,
            OA::GGroupConfigHandleT<float>,
            OA::GGroupConfigHandleT<std::int32_t>,
            OA::GGroupConfigHandleT<bool>>
    );
    STATIC_REQUIRE(std::is_copy_constructible_v<OA::GGroupConfigHandleT<double>>);
    STATIC_REQUIRE(std::is_copy_constructible_v<OA::GGroupSelectionHandle>);
}

/******************************************************************************/
namespace {
/**
 * @brief Adapts an individual once with no limit on unsuccessful adaptions and checks that nothing
 * changed and that the adaption returned
 * @param ind The individual @param cfg Its configuration
 */
void checkNotAdapted(GOneGroupIndividual &ind, OA::GAdaptionConfig cfg) {
    cfg.setMaxUnsuccessfulAdaptions(0); // no limit
    const auto values = [&] {
        if(ind.layout()->d.size() > 0) {
            return ind.parameterValues<double>();
        }
        if(ind.layout()->i.size() > 0) {
            return std::ranges::to<std::vector<double>>(ind.parameterValues<std::int32_t>());
        }
        return std::ranges::to<std::vector<double>>(ind.parameterValues<bool>());
    };
    const auto before = values();
    CHECK(OA::adaptedDimension(cfg) == 0);
    OA::GStandaloneAdaptor adaptor(ind, cfg);
    CHECK(adaptor.adapt(ind) == 0);
    CHECK(values() == before);
}
} // namespace

TEST_CASE(
    "GAdaptionConfig: a group whose adaptor mode is NEVER is not adapted however NEVER is said",
    "[flat][adaptcfg]"
) {
    // Pins that the mode NEVER in an adaptor's settings or in an adaption file leaves a group
    // unadapted, as adaptionMode(NEVER) and fixed() do, and that an adaption which can change
    // nothing returns at once; guards against the adaption repeating empty sweeps without end.
    using Kind = GOneGroupIndividual::Kind;
    const auto never = AdaptionMode::NEVER;

    SECTION("double") {
        GOneGroupIndividual ind;
        OA::GAdaptionConfig settings(ind);
        settings.groupDouble(0).gauss({.mode = never});
        checkNotAdapted(ind, settings);

        OA::GAdaptionConfig bi_settings(ind);
        bi_settings.groupDouble(0).biGauss({.mode = never});
        checkNotAdapted(ind, bi_settings);

        OA::GAdaptionConfig by_mode(ind);
        by_mode.groupDouble(0).gauss({}).adaptionMode(never);
        checkNotAdapted(ind, by_mode);

        checkNotAdapted(
            ind,
            OA::GAdaptionRules(
                adaptionFile(
                    "never-double.json",
                    R"({ "defaults": { "double": { "mode": { "value": "NEVER" } } } })"
                )
            )
                .resolve(ind)
        );

        GOneGroupIndividual fixed(Kind::DOUBLE, true);
        OA::GAdaptionConfig fixed_cfg(fixed);
        fixed_cfg.groupDouble(0).gauss({});
        checkNotAdapted(fixed, fixed_cfg);
    }

    SECTION("int32") {
        GOneGroupIndividual ind(Kind::INT32);
        OA::GAdaptionConfig gauss(ind);
        gauss.groupInt32(0).int32Gauss({.mode = never});
        checkNotAdapted(ind, gauss);

        OA::GAdaptionConfig flip(ind);
        flip.groupInt32(0).flip({.mode = never});
        checkNotAdapted(ind, flip);
    }

    SECTION("bool") {
        GOneGroupIndividual ind(Kind::BOOL);
        OA::GAdaptionConfig flip(ind);
        flip.groupBool(0).flip({.mode = never});
        checkNotAdapted(ind, flip);

        checkNotAdapted(
            ind,
            OA::GAdaptionRules(adaptionFile(
                                   "never-bool.json",
                                   R"({ "defaults": { "bool": { "mode": { "value": "NEVER" } } } })"
                               ))
                .resolve(ind)
        );
    }
}

/******************************************************************************/
TEST_CASE(
    "the adaption files Geneva ships leave the default of min_sigma to the step control",
    "[adaptcfg]"
) {
    // Guards against the number of the default written out: it would hold the step width under ONE_FIFTH and
    // CSA at 0.001 for everybody who starts from the file. A number of its own is a decision and stays.
    namespace Fs = std::filesystem;
    Fs::path const adaption = GENEVA_ADAPTION_DIR;
    std::vector<Fs::path> files{adaption.parent_path() / "project-template/GStarterAdaption.json"};
    for(auto const &directory : {adaption, adaption.parent_path() / "examples"}) {
        for(auto const &entry : Fs::recursive_directory_iterator(directory)) {
            std::string const name = entry.path().filename().string();
            if(entry.path().extension() == ".json" and
               (directory == adaption or name.ends_with("Adaption.json"))) {
                files.push_back(entry.path());
            }
        }
    }
    CHECK(files.size() >= 9);
    std::size_t n_automatic = 0;
    for(auto const &file : files) {
        CAPTURE(file);
        OA::GAdaptionRules const rules(file);
        for(std::string const type : {"double", "float", "int32"}) {
            auto const settings = rules.settingsFor(type, "", "");
            if(auto const *const gauss = std::get_if<OA::GaussSettings>(&settings)) {
                CHECK(gauss->min_sigma != OA::DEFAULT_MIN_SIGMA);
                n_automatic += type == "double" and gauss->min_sigma.isAutomatic() ? 1 : 0;
            }
        }
    }
    CHECK(n_automatic >= 7);
}

/******************************************************************************/
TEST_CASE("a start sigma is held against the min_sigma that applies", "[adaptcfg]") {
    // An automatic min_sigma is 1e-12 under ONE_FIFTH and CSA and 1e-6 otherwise. Guards against a
    // refusal with the limit of another step control, and against a sigma that is lifted without a
    // word.
    using Catch::Matchers::ContainsSubstring;
    using enum OA::StepControl;
    GOneGroupIndividual const ind;
    auto const with = [&ind](OA::GaussSettings const &settings) {
        OA::GAdaptionConfig cfg(ind);
        cfg.groupDouble(0).gauss(settings);
        return cfg;
    };
    auto const run = [&ind](OA::GAdaptionConfig const &cfg, OA::StepControl control) {
        OA::GEvolutionaryAlgorithm ea;
        ea.settings().step_control = control;
        ea.settings().population_size = 4;
        ea.settings().n_parents = 1;
        ea.settings().max_iterations = 2;
        ea.settings().report_interval = 0;
        ea.setAdaptionConfig(cfg);
        ea.push_back(ind.clone());
        ea.optimize();
    };
    auto const automatic = with({.sigma = 1e-7});
    auto const given = with({.sigma = 1e-7, .min_sigma = 1e-8});
    auto const refused = ContainsSubstring(
        "sigma is 1e-07 and max_sigma 1, but min_sigma, which is automatic, is 1e-06 here"
    );
    for(auto const control : {ONE_FIFTH, CSA}) {
        CHECK_NOTHROW(run(automatic, control));
        CHECK_NOTHROW(run(given, control));
    }
    for(auto const control : {SELF_ADAPT, SELF_ADAPT_SCALED}) {
        CHECK_THROWS_WITH(run(automatic, control), refused);
        CHECK_NOTHROW(run(given, control));
        CHECK_THROWS_WITH(
            run(with({.sigma = 1e-8, .max_sigma = 1e-7}), control),
            ContainsSubstring("automatic")
        );
    }
    CHECK_THROWS_WITH(OA::GStandaloneAdaptor(ind, automatic), refused);
    CHECK_NOTHROW(OA::GStandaloneAdaptor(ind, given));
    // A given limit, and that of an integer group, are known at once
    CHECK_THROWS_WITH(
        with({.sigma = 1e-4, .min_sigma = 0.001}),
        ContainsSubstring("sigma is 0.0001, but must lie in [0.001, 1]")
    );
    GOneGroupIndividual const integers(GOneGroupIndividual::Kind::INT32);
    OA::GAdaptionConfig of_integers(integers);
    CHECK_THROWS_WITH(
        of_integers.groupInt32(0).int32Gauss({.sigma = 1e-7}),
        ContainsSubstring("int32Gauss(): sigma is 1e-07, but must lie in [1e-06, 1]")
    );
    // The same through an adaption file
    OA::GAdaptionRules const rules(adaptionFile(
        "small-sigma.json",
        R"({ "defaults": { "double": { "sigma": { "value": 1e-7 } } } })"
    ));
    CHECK_NOTHROW(run(rules.resolve(ind), CSA));
    CHECK_THROWS_WITH(run(rules.resolve(ind), SELF_ADAPT), refused);
}

/******************************************************************************/
TEST_CASE(
    "the limit on unsuccessful adaptions is the one that ends an adaption",
    "[flat][adaptcfg]"
) {
    // Every value of a sweep changes with the probability p, so a sweep of three changes nothing with
    // q = (1 - p)^3, and an adaption that may be unsuccessful n times ends without a change after the
    // next one: with q^(n + 1). For p = 0.2 that is 0.512^(n + 1): one limit apart is a factor of 2.
    // Of 20000 runs the share lies within 0.02 of it; the standard deviation is at most 0.0036.
    using Kind = GOneGroupIndividual::Kind;
    GOneGroupIndividual const ind(Kind::DOUBLE);
    OA::GAdaptionConfig cfg(ind);
    cfg.groupDouble(0).gauss({.adaption_probability = 0.2});
    constexpr std::size_t N_RUNS = 20000;
    for(std::size_t const limit : {1UZ, 2UZ, 3UZ}) {
        CAPTURE(limit);
        cfg.setMaxUnsuccessfulAdaptions(limit);
        CHECK(cfg.maxUnsuccessfulAdaptions() == limit);
        std::size_t n_unchanged = 0;
        for(std::size_t run = 0; run < N_RUNS; ++run) {
            GOneGroupIndividual child = ind;
            auto scratch = startState(cfg);
            n_unchanged += OA::adaptIndividual(child, scratch, cfg) == 0 ? 1 : 0;
        }
        double const share = static_cast<double>(n_unchanged) / static_cast<double>(N_RUNS);
        CHECK(std::abs(share - std::pow(0.512, static_cast<double>(limit) + 1.)) < 0.02);
    }
    // 0: no limit, so every adaption changes something
    cfg.setMaxUnsuccessfulAdaptions(0);
    for(std::size_t run = 0; run < 1000; ++run) {
        GOneGroupIndividual child = ind;
        auto scratch = startState(cfg);
        REQUIRE(OA::adaptIndividual(child, scratch, cfg) > 0);
    }
}

/******************************************************************************/
namespace {
/** Doubles and floats, for a configuration that adapts only one of them with a Gauss adaptor */
class GTwoChannels : public GGenomeT<GTwoChannels> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "AdaptionTestsTwoChannels";

    GTwoChannels() {
        GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.});
        b.add<double>(2, Genome::Bounds{-5., 5.});
        b.add<float>(2, Genome::Bounds{-5.F, 5.F});
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};
} // namespace

TEST_CASE(
    "the ceiling of a common step width is the first authored max_sigma",
    "[flat][adaptcfg]"
) {
    // A ceiling taken from elsewhere lets the controller step farther than the user allowed
    GTwoChannels const ind;
    OA::GAdaptionConfig const none(ind);
    CHECK(OA::readRepresentativeMaxSigma(none, 0.625) == 0.625); // no Gauss group: the fallback

    OA::GAdaptionConfig floats(ind);
    floats.groupFloat(0).gauss({.sigma = 0.1, .max_sigma = 0.25});
    CHECK(OA::readRepresentativeMaxSigma(floats, 0.625) == 0.25);

    OA::GAdaptionConfig both = floats;
    both.groupDouble(1).gauss({.sigma = 0.1, .max_sigma = 0.375});
    CHECK(OA::readRepresentativeMaxSigma(both, 0.625) == 0.375); // doubles come first
}

/******************************************************************************/
// The automatic adaption probability

namespace {
/** Three doubles, int32 groups of 4, 2 (labelled "own"), 5 (fixed) and 1 values, and three bools */
class GIntegerGroups : public GGenomeT<GIntegerGroups> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GIntegerGroups";

    GIntegerGroups() {
        GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-5., 5.});
        b.add<std::int32_t>(4, Genome::Bounds{0, 9});
        b.add<std::int32_t>(2, Genome::Bounds{0, 9}).label("own");
        b.add<std::int32_t>(5, Genome::Bounds{0, 9}).fixed();
        b.add<std::int32_t>(1, Genome::Bounds{0, 9});
        b.add<bool>(3);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/**
 * The start probabilities of the int32 groups 0, 1 and 3 and the bool group of a run with @p cfg
 */
std::tuple<double, double, double, double> probabilities(OA::GAdaptionConfig cfg) {
    OA::resolveAutomaticRates(cfg);
    auto const &ints = cfg.int32Groups();
    return {
        ints.at(0).start_ad_prob,
        ints.at(1).start_ad_prob,
        ints.at(3).start_ad_prob,
        cfg.boolGroups().at(0).start_ad_prob
    };
}

/** @p value four times */
std::tuple<double, double, double, double> all(double value) {
    return {value, value, value, value};
}
} // namespace

TEST_CASE("the automatic adaption probability of integers and bools is 1/n", "[flat][adaptcfg]") {
    // With a probability of 1 every child changes every integer, by 1 at least, and every bool, and
    // the search never keeps those its parent already has right; a fixed small one does so with
    // many values
    GIntegerGroups const ind; // adapted: 3 doubles, 4 + 2 + 1 integers, 3 bools
    double const one_of_all = 1. / 13.;
    OA::GAdaptionConfig const automatic = OA::defaultAdaptionConfig(ind);

    SECTION("all adapted values count together, of every type") {
        CHECK(probabilities(automatic) == all(one_of_all));
        OA::GAdaptionConfig cfg = automatic;
        auto const counts = OA::resolveAutomaticRates(cfg);
        CHECK(counts.adapted_values == 13);
        CHECK(counts.automatic_probability_groups == 4);
        CHECK(counts.bounded_probability_groups == 0);
        CHECK(cfg.doubleGroups().at(0).start_ad_prob == 1.);
        OA::GAdaptionConfig again = cfg; // the mark stays: a second run finds the same number
        OA::resolveAutomaticRates(again);
        CHECK(again == cfg);
    }
    SECTION("a group with a number of its own keeps it") {
        OA::GAdaptionConfig cfg = automatic;
        cfg.forLabel("own").int32Gauss({.adaption_probability = 0.3});
        CHECK(probabilities(cfg) == std::tuple(one_of_all, 0.3, one_of_all, one_of_all));
        cfg.groupBool(0).flip({.adaption_probability = 0.05});
        CHECK(probabilities(cfg) == std::tuple(one_of_all, 0.3, one_of_all, 0.05));
    }
    SECTION("one that is never changed does not count, one that always changes does") {
        OA::GAdaptionConfig cfg = automatic;
        cfg.forLabel("own").adaptionMode(AdaptionMode::NEVER);
        cfg.groupInt32(3).adaptionMode(AdaptionMode::ALWAYS);
        CHECK(std::get<0>(probabilities(cfg)) == 1. / 11.);
    }
    SECTION("a single integer beside real values can stay as it is") {
        // With a probability of 1 every child would lose a right value
        OA::GAdaptionConfig cfg = automatic;
        cfg.groupInt32(0).adaptionMode(AdaptionMode::NEVER);
        cfg.forLabel("own").adaptionMode(AdaptionMode::NEVER);
        cfg.groupBool(0).adaptionMode(AdaptionMode::NEVER);
        CHECK(std::get<2>(probabilities(cfg)) == 0.25);
        cfg.groupDouble(0).adaptionMode(AdaptionMode::NEVER); // now it is the only value
        CHECK(std::get<2>(probabilities(cfg)) == 1.);
    }
    SECTION("flip() has it as int32Gauss() does") {
        OA::GAdaptionConfig cfg = OA::makeAdaptionConfig(ind);
        cfg.groupInt32(0).int32Gauss({});
        cfg.groupInt32(1).flip({});
        cfg.groupInt32(3).flip({.adaption_probability = 0.05});
        cfg.groupBool(0).flip({});
        cfg.groupDouble(0).gauss({});
        CHECK(probabilities(cfg) == std::tuple(one_of_all, one_of_all, 0.05, one_of_all));
    }
    SECTION("where the bounds of a group do not allow 1/n, the nearer bound is used") {
        OA::GAdaptionConfig cfg = automatic;
        cfg.groupInt32(0).int32Gauss({.min_adaption_probability = 0.5});
        cfg.groupInt32(3).int32Gauss({.max_adaption_probability = 0.01});
        CHECK(probabilities(cfg) == std::tuple(0.5, one_of_all, 0.01, one_of_all));
        CHECK(OA::resolveAutomaticRates(cfg).bounded_probability_groups == 2);
        cfg.groupDouble(0).gauss({.max_adaption_probability = 0.5});
        CHECK(cfg.doubleGroups().at(0).start_ad_prob == 0.5);
    }
}

TEST_CASE(
    "an adaption file writes and reads an automatic probability",
    "[adaptcfg][adaptionfile]"
) {
    GIntegerGroups const ind;
    auto const text_of = [](auto const &settings) {
        auto const path = Gem::Common::Testing::scratchPath("probability.json");
        Gem::Common::writeSettings(path, settings);
        std::ifstream in(path);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    auto const integers = [&ind](std::string const &entry) {
        return OA::GAdaptionRules(
                   adaptionFile("integers.json", R"({ "defaults": { "int32": )" + entry + " } }")
        )
            .resolve(ind);
    };
    std::string const written = text_of(OA::Int32GaussSettings{});
    CHECK_THAT(written, Catch::Matchers::ContainsSubstring("\"auto\""));
    CHECK(integers(written) == OA::defaultAdaptionConfig(ind));
    CHECK(
        integers(R"({ "adaption_probability": { "value": "auto" } })") ==
        OA::defaultAdaptionConfig(ind)
    );
    auto const given = integers(text_of(OA::Int32GaussSettings{.adaption_probability = 0.3}));
    CHECK(probabilities(given) == std::tuple(0.3, 0.3, 0.3, 1. / 13.));
    auto const flip = integers(R"({ "adaptor": { "value": "flip" } })");
    CHECK(probabilities(flip) == all(1. / 13.));
}

/******************************************************************************/
TEST_CASE("a probability that adapts itself has an automatic lower bound", "[flat][adaptcfg]") {
    // Without one it falls to nothing while nothing improves: a child then takes a thousand passes
    // and comes out as a copy of its parent
    GIntegerGroups const ind; // 3 doubles, 7 adapted integers, 3 bools
    double const least = 0.1 * (1. / 13.);
    auto const resolved = [&ind](OA::GaussSettings const &gauss, OA::FlipSettings const &flip) {
        auto cfg = OA::defaultAdaptionConfig(ind, gauss, flip);
        OA::resolveAutomaticRates(cfg);
        OA::resolveAutomaticRates(cfg); // a second run finds the same numbers
        return cfg;
    };

    SECTION("0.1/n, n the number of all adapted values, for every type") {
        auto const cfg =
            resolved({.adaption_probability_rate = 0.1}, {.adaption_probability_rate = 0.1});
        CHECK(cfg.int32Groups().at(0).gauss.min_ad_prob == least);
        CHECK(cfg.boolGroups().at(0).flip.min_ad_prob == least);
        CHECK(cfg.doubleGroups().at(0).gauss.min_ad_prob == least);
        CHECK(cfg.int32Groups().at(0).start_ad_prob == 1. / 13.);
        CHECK(cfg.doubleGroups().at(0).start_ad_prob == 1.);
    }
    SECTION("a probability that stays fixed has none") {
        auto const cfg = resolved({}, {});
        CHECK(cfg.int32Groups().at(0).gauss.min_ad_prob == 0.);
        CHECK(cfg.doubleGroups().at(0).gauss.min_ad_prob == 0.);
    }
    SECTION("it is not above a smaller start value or upper bound") {
        auto const cfg = resolved(
            {.adaption_probability = 0.001, .adaption_probability_rate = 0.1},
            {.adaption_probability_rate = 0.1, .max_adaption_probability = 0.002}
        );
        CHECK(cfg.int32Groups().at(0).gauss.min_ad_prob == 0.001);
        CHECK(cfg.boolGroups().at(0).flip.min_ad_prob == 0.002);
        CHECK(cfg.doubleGroups().at(0).gauss.min_ad_prob == 0.001);
    }
    SECTION("a given bound is used as written, also 0") {
        auto cfg = OA::defaultAdaptionConfig(
            ind,
            {.adaption_probability_rate = 0.1, .min_adaption_probability = 0.},
            {.adaption_probability_rate = 0.1, .min_adaption_probability = 0.05}
        );
        auto const counts = OA::resolveAutomaticRates(cfg);
        CHECK(cfg.int32Groups().at(0).gauss.min_ad_prob == 0.);
        CHECK(cfg.boolGroups().at(0).flip.min_ad_prob == 0.05);
        CHECK(counts.zero_bound_groups == 4); // the double group and the adapted int32 groups
        CHECK(counts.automatic_bound_groups == 0);
    }
    SECTION("through an adaption file") {
        auto cfg = OA::GAdaptionRules(adaptionFile("rate.json", R"({ "defaults": { "bool": {
            "adaption_probability_rate": { "value": 0.2 },
            "min_adaption_probability": { "value": "auto" } } } })"))
                       .resolve(ind);
        OA::resolveAutomaticRates(cfg);
        CHECK(cfg.boolGroups().at(0).flip.min_ad_prob == least);
    }
}
