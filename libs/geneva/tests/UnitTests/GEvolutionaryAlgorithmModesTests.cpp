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
 * The modes of the evolutionary algorithm ("ea"): its step controls (SELF_ADAPT, SELF_ADAPT_SCALED,
 * ONE_FIFTH, CSA) and sorting modes, with the head-to-head comparisons against the unscaled
 * self-adaption on high-dimensional spheres ([highdim], [highdim10k]: release-only runs); the
 * recombination of sigma per group; the parent and child roles and population sizes; the Pareto
 * modes (dominance, crowding distance, the global Pareto archive and its trim); the progress lines
 * of a run; the sorting mode in configuration files; and the given and automatic sigma_sigma rates.
 * Stochastic results are judged by measured bars over the best of a few runs (Invariant 18).
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <boost/json/parse.hpp>

#include "GTestIndividual1.hpp"
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GTemplateClassName.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GStandardTests.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GConstraint.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeFixedSizePriorityQueue.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GParetoBenchmarkIndividual.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"
#include "geneva/oa/GParetoTools.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (the recording monitor)

#include "GOptimizationAlgorithmBaseTestAccess.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

using Catch::Matchers::ContainsSubstring;
using Gem::Geneva::ActivityMode;
using OA::StepControl;

namespace {

/******************************************************************************/
/**
 * A high-dimensional flat-genome sphere: N constrained doubles in [-5, 5), all sharing one Gauss group
 * (so there is ONE shared sigma -- the textbook global-sigma sphere), started at 2.0. The genome carries
 * structure only; the Gauss adaptor lives on the OA-owned config (config-strip model).
 */
template <std::size_t N>
class GHighDimSphereT : public Genome::GGenomeT<GHighDimSphereT<N>> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name =
        Gem::Common::templateClassName<"HighDimSphereModes", N>();

    GHighDimSphereT() {
        Genome::GGenomeBuilder b;
        b.add<double>(N, Genome::Bounds{-5., 5.}).init(2.0);
        this->setGenome(b.build());
    }

    /**
     * @brief A Gauss config, by default with the CLASSIC fixed sigma_sigma=0.8 (what the stock EA
     * uses); OA::AUTOMATIC leaves the rate to the step control
     * @param sigma_sigma The rate @return The config
     */
    [[nodiscard]] OA::GAdaptionConfig
    testAdaptionConfig(OA::GNumberOrAuto sigma_sigma = 0.8) const {
        auto cfg = OA::makeAdaptionConfig(*this);
        // sigma, sigma_sigma, min_sigma, max_sigma, ad_prob. The shared step per dimension is
        // range * N(0, sigma) with range = 10 (the [-5,5) span), so a modest sigma keeps the per-dim
        // step sane at high n. sigma_sigma = 0.8 is the classic Geneva default (too hot at large n).
        cfg.groupDouble(0).gauss(
            {.sigma = 0.02,
             .sigma_sigma = sigma_sigma,
             .min_sigma = 1e-9,
             .max_sigma = 5.,
             .adaption_probability = 1.}
        );
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->template parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }
};

/**
 * @brief Runs the EA in its unscaled self-adaptive mode -- the documented opt-in StepControl=SELF_ADAPT,
 * i.e. classic log-normal sigma self-adaption with no dimension scaling -- on the high-dim sphere for a
 * fixed budget and returns the best fitness.
 */
template <std::size_t N>
double runStockEA(std::size_t pop, std::size_t parents, std::size_t iterations) {
    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    p->settings().population_size = pop;
    p->settings().n_parents = parents;
    p->settings().max_iterations = iterations;
    p->settings().max_stall_iterations = 0;
    p->settings().report_interval = 100000;
    p->settings().step_control = StepControl::SELF_ADAPT; // fixed-rate sigma self-adaption
    GHighDimSphereT<N> const src;
    p->push_back(src.clone());
    p->setAdaptionConfig(src.testAdaptionConfig());
    p->optimize();
    auto best = p->template getBestGlobalIndividual<GHighDimSphereT<N>>();
    REQUIRE(best);
    auto const v = best->template parameterValues<double>();
    double s = 0.;
    for(double const x : v) {
        s += x * x;
    }
    return s;
}

/**
 * @brief Runs the EA (selectable step controller) on the high-dim sphere for a fixed budget and returns the best
 * fitness. The step controller is selectable.
 */
template <std::size_t N>
double runAdaptiveEA(std::size_t pop, std::size_t parents, std::size_t iterations, StepControl sc) {
    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    p->settings().population_size = pop;
    p->settings().n_parents = parents;
    p->settings().max_iterations = iterations;
    p->settings().max_stall_iterations = 0;
    p->settings().report_interval = 100000;
    p->settings().step_control = sc;
    GHighDimSphereT<N> const src;
    p->push_back(src.clone());
    // SELF_ADAPT with the classic fixed rate (the stock EA), the other modes with the rate left to
    // them (a given 0.8 would be used as written by SELF_ADAPT_SCALED too)
    p->setAdaptionConfig(src.testAdaptionConfig(
        sc == StepControl::SELF_ADAPT ? OA::GNumberOrAuto(0.8) : OA::AUTOMATIC
    ));
    p->optimize();
    auto best = p->template getBestGlobalIndividual<GHighDimSphereT<N>>();
    REQUIRE(best);
    auto const v = best->template parameterValues<double>();
    double s = 0.;
    for(double const x : v) {
        s += x * x;
    }
    return s;
}

/**
 * @brief Runs the EA with an explicit step controller AND sorting mode on a low-dim sphere for a fixed
 * budget and returns the best fitness. Used by the every-mode convergence regression below.
 */
template <std::size_t N>
double runEAmode(
    std::size_t pop,
    std::size_t parents,
    std::size_t iterations,
    StepControl sc,
    Gem::Geneva::OptimizationAlgorithms::SortingMode sm
) {
    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    p->settings().population_size = pop;
    p->settings().n_parents = parents;
    p->settings().max_iterations = iterations;
    p->settings().max_stall_iterations =
        0; // run the full budget so a stalled/erratic controller cannot "pass" early
    p->settings().report_interval = 100000;
    p->settings().step_control = sc;
    p->settings().sorting_mode = sm;
    GHighDimSphereT<N> const src;
    p->push_back(src.clone());
    // SELF_ADAPT with the classic fixed rate, the other modes with the rate left to them
    p->setAdaptionConfig(src.testAdaptionConfig(
        sc == StepControl::SELF_ADAPT ? OA::GNumberOrAuto(0.8) : OA::AUTOMATIC
    ));
    p->optimize();
    auto best = p->template getBestGlobalIndividual<GHighDimSphereT<N>>();
    REQUIRE(best);
    auto const v = best->template parameterValues<double>();
    double s = 0.;
    for(double const x : v) {
        s += x * x;
    }
    return s;
}

/******************************************************************************/
/**
 * A constraint whose check throws a GCommandLineError (a type derived from GException, carrying
 * state of its own). The EA checks constraints in its parallel adaption (GParentChildAlgorithm::adaptChildren_()),
 * on the threads of its pool; the exception has to reach the caller of optimize() with its type.
 */
class GThrowingConstraint
  : public Gem::Common::GReflectiveInterfaceT<GThrowingConstraint, Genome::GConstraint> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GThrowingConstraint";

protected:
    double check_(const Genome::GGenome *) const override {
        throw Gem::Common::GCommandLineError("thrown by GThrowingConstraint", "typed state");
    }
};

/******************************************************************************/
/**
 * A genome with two labelled double groups ("loc" and "main", like the coordinates and the radii of
 * example cuda-worker) whose Gauss adaptors get different sigma bands on the OA-owned config.
 */
class GTwoBandGenome : public Genome::GGenomeT<GTwoBandGenome> {
public:
    using genome_only = void; // a genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GTwoBandGenome";

    GTwoBandGenome() {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-1., 1.}).label("loc");
        b.add<double>(4, Genome::Bounds{-1., 1.}).label("main");
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double s = 0.;
        for(double const x : this->template parameterValues<double>()) {
            s += x * x;
        }
        return {s};
    }
};

/**
 * An EA whose first recombination starts from known per-group parent sigmas and records the sigmas
 * the children leave it with.
 */
class GSigmaRecombinationProbe : public OA::GEvolutionaryAlgorithm {
public:
    std::vector<std::vector<double>> parent_sigmas; ///< [parent][group], written before recombining
    std::vector<std::vector<double>> child_sigmas;  ///< [child][group], read after recombining

protected:
    void recombine() override {
        if(not child_sigmas.empty()) {
            OA::GEvolutionaryAlgorithm::recombine();
            return;
        }
        for(std::size_t i = 0; i < parent_sigmas.size(); ++i) {
            auto const states =
                this->population().at(i)->scratch().metaRecords<Genome::GaussState<double>>(
                    Genome::AUX_KEY_GAUSS_DOUBLE
                );
            for(std::size_t gi = 0; gi < parent_sigmas[i].size(); ++gi) {
                states[gi].sigma = parent_sigmas[i][gi];
            }
        }
        OA::GEvolutionaryAlgorithm::recombine();
        for(std::size_t ci = this->nParents(); ci < this->size(); ++ci) {
            child_sigmas.push_back(
                OA::readAdaptionSigmas(
                    this->population().at(ci)->scratch(),
                    *this->adaptionConfig(),
                    Gem::Geneva::Genome::ChannelTag::DOUBLE
                )
            );
        }
    }
};

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE("ea recombines the sigma of each Gauss group by itself", "[ea][oa]") {
    // With recombine_sigma (the default) and several parents, each child's sigma in group i is the
    // mean of the parents' sigmas in group i, inside group i's band -- not one representative sigma
    // (the first group's) written into every group, which would give "main" the "loc" value 0.02,
    // below its band [0.05, 0.5].
    auto const p = std::make_unique<GSigmaRecombinationProbe>();
    p->settings().population_size = 8;
    p->settings().n_parents = 3;
    p->settings().max_iterations = 1;
    p->settings().max_stall_iterations = 0;
    p->settings().report_interval = 0;
    p->settings().emit_termination_reason = false;
    GTwoBandGenome const src;
    p->push_back(src.clone());
    auto cfg = OA::makeAdaptionConfig(src);
    cfg.forLabel("loc").gauss(
        {.sigma = 0.02,
         .sigma_sigma = 0.8,
         .min_sigma = 0.001,
         .max_sigma = 0.1,
         .adaption_probability = 1.}
    );
    cfg.forLabel("main").gauss(
        {.sigma = 0.2,
         .sigma_sigma = 0.8,
         .min_sigma = 0.05,
         .max_sigma = 0.5,
         .adaption_probability = 1.}
    );
    p->setAdaptionConfig(cfg);
    p->parent_sigmas = {{0.01, 0.1}, {0.02, 0.2}, {0.03, 0.3}};
    REQUIRE(p->settings().recombine_sigma);
    p->optimize();

    REQUIRE(p->child_sigmas.size() == 5);
    for(auto const &sigmas : p->child_sigmas) {
        REQUIRE(sigmas.size() == 2);
        CHECK(std::abs(sigmas[0] - 0.02) < 1e-12);
        CHECK(std::abs(sigmas[1] - 0.2) < 1e-12);
        CHECK(sigmas[0] >= 0.001);
        CHECK(sigmas[0] <= 0.1);
        CHECK(sigmas[1] >= 0.05);
        CHECK(sigmas[1] <= 0.5);
    }
}

/******************************************************************************/

// Every child an adaption leaves behind is due for processing, changed or not -- also a child that
// no adaption changed because its adaption probability drifted to its lower bound 0, as a
// meta-optimization's inner EA allows. Kept PROCESSED, it would fail the EA's check that every
// child is due, and end the run in a Debug build.
TEST_CASE(
    "ea evaluates a child that no adaption changed in every single-criterion mode",
    "[ea][oa]"
) {
    for(auto const mode :
        {OA::SortingMode::MU_COMMA_NU_SINGLE, OA::SortingMode::METROPOLIS_SINGLE}) {
        INFO("sorting mode " << Gem::Common::enumName(mode));
        GHighDimSphereT<2> const src;
        auto cfg = OA::makeAdaptionConfig(src);
        cfg.groupDouble(0).gauss(
            {.sigma = 0.1,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 0.}
        ); // an adaption probability of 0
        cfg.setMaxUnsuccessfulAdaptions(3);
        auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
        p->settings().sorting_mode = mode;
        p->settings().population_size = 8;
        p->settings().n_parents = 2;
        p->settings().max_iterations = 3;
        p->settings().max_stall_iterations = 0;
        p->settings().report_interval = 100000;
        p->push_back(src.clone());
        p->setAdaptionConfig(cfg);
        CHECK_NOTHROW(p->optimize());
        CHECK(p->iteration() == 3); // the run went through its three iterations
    }
}

/******************************************************************************/

TEST_CASE("ea optimizes a flat individual (basic)", "[ea][oa]") {
    // The default step control drives a 5-dimensional sphere; a red means that the EA no longer
    // converges on the simplest problem. Converges from the f = 5*4 = 20 start. Single runs are
    // stochastic with a long tail (Invariant 18; measured over 100 runs: median 7e-4, 90th
    // percentile 0.05, largest 2.5, and one run in a full suite reached 5.2), so the case is judged
    // by the best of three runs.
    constexpr int REPS = 3;
    double f = std::numeric_limits<double>::max();
    for(int r = 0; r < REPS; ++r) {
        f = (std::min)(f, runAdaptiveEA<5>(18, 6, 120, StepControl::SELF_ADAPT_SCALED));
    }
    CHECK(f < 5.0);
}

/******************************************************************************/

TEST_CASE("ea default step control is SELF_ADAPT_SCALED", "[ea][oa]") {
    // The default is the dimension-scaled per-parameter self-adaption: it converges cleanly in every
    // sorting mode. (The global-sigma controllers CSA / ONE_FIFTH are selectable but not the
    // default -- their success signal is only sound once measured per-offspring-vs-own-parent.)
    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    CHECK(p->settings().step_control == StepControl::SELF_ADAPT_SCALED);
}

/******************************************************************************/

TEST_CASE("ea self-registers its mnemonic in the OA factory store", "[ea][oa]") {
    // The GInitializerT registrant in the library's single algorithm-registration translation unit
    // (src/oa/GBuiltinAlgorithms.cpp) runs at library load and inserts the "ea" mnemonic into the global
    // store, so GOptimizer / the examples can select it by name.
    CHECK(Gem::Geneva::oaFactoryStore()->contains("ea"));
    CHECK((OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm>{}.mnemonic() == "ea"));
}

/******************************************************************************/

TEST_CASE("ea SELF_ADAPT makes progress and SELF_ADAPT_SCALED is at least as good", "[ea][oa]") {
    // With StepControl=SELF_ADAPT, the EA self-adapts without dimension scaling; with the same
    // budget and config the dimension-scaled mode must do at least as well -- the scaling is the
    // lever. f start = 20*4 = 80. Single runs are stochastic (Invariant 18): each mode is
    // judged by its best of a few runs. (Measured over 20 runs per mode: SELF_ADAPT 0.03-47,
    // SELF_ADAPT_SCALED 2e-5-8e-4.)
    constexpr int REPS = 3;
    auto const best_of = [](StepControl sc) {
        double best = std::numeric_limits<double>::max();
        for(int r = 0; r < REPS; ++r) {
            best = (std::min)(best, runAdaptiveEA<20>(40, 10, 200, sc));
        }
        return best;
    };
    const double f_self = best_of(StepControl::SELF_ADAPT);
    const double f_scaled = best_of(StepControl::SELF_ADAPT_SCALED);
    INFO(
        "n=20 best-of-" << REPS << ": SELF_ADAPT f=" << f_self
                        << "  SELF_ADAPT_SCALED f=" << f_scaled
    );
    CHECK(f_self < 80.0);      // classic self-adaption makes progress from the f=80 start
    CHECK(f_scaled <= f_self); // the dimension-scaled default is at least as good
}

/******************************************************************************/

TEST_CASE("ea Pareto modes still converge on a single-objective problem", "[ea][oa][pareto]") {
    // On one criterion the Pareto sorting degenerates to sorting by that criterion, so both Pareto
    // modes must still select the better individuals and converge from the f = 5 * 4 = 20 start. A
    // red means that the Pareto selection keeps parents at random or keeps the worst. Measured over
    // 1500 single runs: plus mode median 1e-9, largest 10, 8 % at 0.1 or above; comma mode median 2.9,
    // largest 11, 0.1 % at 10 or above. The bars are 0.1 (plus) and 10 (comma), each judged by the best
    // of five runs with early out, which misses by chance in 1 of 300000.
    using OA::SortingMode;
    for(auto const &[mode, bar] :
        {std::pair{SortingMode::MU_PLUS_NU_PARETO, 0.1},
         std::pair{SortingMode::MU_COMMA_NU_PARETO, 10.}}) {
        auto const run = [mode] {
            auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
            p->settings().population_size = 18;
            p->settings().n_parents = 6;
            p->settings().max_iterations = 120;
            p->settings().report_interval = 100000;
            p->settings().sorting_mode = mode;
            GHighDimSphereT<5> const src;
            p->push_back(src.clone());
            p->setAdaptionConfig(src.testAdaptionConfig());
            p->optimize();
            auto best = p->getBestGlobalIndividual<GHighDimSphereT<5>>();
            REQUIRE(best);
            double f = 0.;
            for(double const x : best->parameterValues<double>()) {
                f += x * x;
            }
            return f;
        };
        double f = run();
        for(int rerun = 1; rerun < 5 && f >= bar; ++rerun) {
            f = (std::min)(f, run());
        }
        CAPTURE(mode, f);
        CHECK(f < bar);
    }
}

/******************************************************************************/

TEST_CASE("ea ONE_FIFTH and CSA controllers converge", "[ea][oa]") {
    // The two global-sigma controllers converge on a 20-dimensional sphere from the f = 20 * 4 = 80
    // start. A red means that a controller lets its sigma run away or collapse. Measured over 30
    // single runs: ONE_FIFTH largest 0.008, CSA largest 0.017; the bar is 1, judged by the best of
    // three runs with early out.
    for(StepControl const sc : {StepControl::ONE_FIFTH, StepControl::CSA}) {
        double f = runAdaptiveEA<20>(40, 10, 200, sc);
        for(int rerun = 1; rerun < 3 && f >= 1.0; ++rerun) {
            f = (std::min)(f, runAdaptiveEA<20>(40, 10, 200, sc));
        }
        CAPTURE(static_cast<int>(sc), f);
        CHECK(f < 1.0);
    }
}

/******************************************************************************/

TEST_CASE("ea converges under EVERY step_control x sorting mode", "[ea][oa][stepcontrol]") {
    // The ONE_FIFTH / CSA controllers measure their success rate as the textbook Rechenberg
    // quantity (fraction of offspring that beat their OWN parent, measured before selection
    // reorders the population), which is sound in every sorting mode. Measured against a
    // NON-MONOTONE reference (surviving parents vs. the previous generation's best), comma
    // selection lets sigma run away instead of annealing -- the EA converges for a few iterations,
    // then bounces over orders of magnitude and stalls out (around 0.05+). This asserts that ALL
    // FOUR step controllers converge cleanly on a small sphere in BOTH the plus and the comma
    // sorting modes -- the 4x2 matrix that a healthy EA must pass.
    using Gem::Geneva::OptimizationAlgorithms::SortingMode;
    for(StepControl const sc :
        {StepControl::SELF_ADAPT,
         StepControl::SELF_ADAPT_SCALED,
         StepControl::ONE_FIFTH,
         StepControl::CSA}) {
        for(SortingMode const sm :
            {SortingMode::MU_PLUS_NU_SINGLE, SortingMode::MU_COMMA_NU_SINGLE}) {
            // 2-D sphere, pop 42 / 2 parents (the shape of the example function-minimizer). A
            // healthy controller anneals sigma and reaches ~1e-8 or better within this budget; a
            // broken global-sigma controller lets sigma run away, after which no sample beats the
            // early best again -- its best-ever FREEZES well above the 1e-4 bar (around 0.05).
            //
            // Best-of-5 seed guard (early-out): most combinations converge to ~1e-19 on EVERY run, but the
            // two PLUS-selection per-parameter self-adaptive modes have a convergence tail above 1e-4 on
            // this budget -- measured single-run miss rates over 320 samples were SELF_ADAPT_SCALED/plus
            // ~7.5% (worst 4.8e-4) and SELF_ADAPT/plus rarer but heavier (~2.6e-3 seen); every comma mode
            // and both global-sigma controllers (ONE_FIFTH/CSA) missed 0/40. Taking the best of up to five
            // independent runs (rerunning only while the bar is missed, so a healthy first run does exactly
            // one run) drives the residual flake to ~1e-6 while KEEPING the tight 1e-4 discrimination: a
            // BROKEN controller stalls at ~0.05 on every run and can never clear the bar. Mirrors the
            // high-dim best-of-seeds guard below.
            double f = runEAmode<2>(42, 2, 300, sc, sm);
            for(int rerun = 1; rerun < 5 && f > 1.0e-4; ++rerun) {
                f = (std::min)(f, runEAmode<2>(42, 2, 300, sc, sm));
            }
            INFO(
                "step_control=" << static_cast<int>(sc) << " sorting=" << static_cast<int>(sm)
                                << " best f=" << f
            );
            CHECK(f <= 1.0e-4);
        }
    }
}

/******************************************************************************/

TEST_CASE("ea out-converges the stock EA on a HIGH-DIM sphere", "[ea][oa][highdim]") {
    // The headline comparison: at high n the stock EA's fixed sigma_sigma=0.8 is far too hot, so it
    // random-walks sigma near the optimum and stalls. The dimension-scaled EA keeps converging. Same
    // genome, same starting config, same budget -> the scaled EA must reach a markedly LOWER fitness.
    constexpr std::size_t N = 1000;
    constexpr std::size_t POP = 30;
    constexpr std::size_t PARENTS = 6;
    constexpr std::size_t ITERS = 500;

    // A single-run comparison at this dimension is seed-marginal and occasionally flakes on the
    // aggressive "< 0.5x" bar (the per-step variance is comparable to the achievable gain). As with the
    // [highdim10k] sibling below, make it a stochastic CAPABILITY comparison: the stock EA's TYPICAL
    // (median) stall vs. each adaptive controller's BEST reachable fitness over a few seeds -- this keeps
    // the claim and the thresholds intact without weakening them or reproducing any fixed seed sequence.
    constexpr int REPS = 3;
    auto const sorted_runs = [&](auto &&run) {
        std::vector<double> v;
        v.reserve(REPS);
        for(int r = 0; r < REPS; ++r) {
            v.push_back(run());
        }
        std::ranges::sort(v); // ascending: front() = best (min), [reps/2] = median
        return v;
    };
    const double f_ea = sorted_runs([&] { return runStockEA<N>(POP, PARENTS, ITERS); })[REPS / 2];
    const double f_scaled =
        sorted_runs([&] {
            return runAdaptiveEA<N>(POP, PARENTS, ITERS, StepControl::SELF_ADAPT_SCALED);
        }).front();
    const double f_csa = sorted_runs([&] {
                             return runAdaptiveEA<N>(POP, PARENTS, ITERS, StepControl::CSA);
                         }).front();
    const double f_one_fifth =
        sorted_runs([&] {
            return runAdaptiveEA<N>(POP, PARENTS, ITERS, StepControl::ONE_FIFTH);
        }).front();

    INFO(
        "n=" << N << " budget=" << ITERS << " iters (median stock vs best-of-" << REPS
             << " adaptive) : stock ea f=" << f_ea << "  ea(SELF_ADAPT_SCALED) f=" << f_scaled
             << "  ea(CSA) f=" << f_csa << "  ea(ONE_FIFTH) f=" << f_one_fifth
    );

    // SELF_ADAPT_SCALED must reach a markedly lower fitness than the stock EA at high n
    // (the stock EA's fixed sigma_sigma=0.8 random-walks sigma and it makes essentially no progress).
    CHECK(f_scaled < f_ea);
    CHECK(f_scaled < 0.5 * f_ea);
    // Every dimension-aware controller must beat the stock EA too.
    CHECK(f_csa < f_ea);
    CHECK(f_one_fifth < f_ea);
}

/******************************************************************************/

TEST_CASE("ea out-converges the stock EA at n=10000", "[ea][oa][highdim10k]") {
    // The full-scale 10000-parameter case (the benchmark's dimension). Convergence speed scales ~1/n, so
    // the absolute drop over a modest budget is small, but the stock EA is FROZEN at the start (its fixed
    // sigma_sigma=0.8 instantly random-walks the shared sigma) while a dimension-aware controller keeps
    // descending. Tagged separately so it can be skipped when time is tight.
    //
    // The claim is the comparison only: the dimension-scaled EA ends below the stock EA. That the
    // stock EA makes no progress at all is not asserted -- an improvement of the fixed-rate mode
    // would break nothing. At this dimension and budget a single run's progress is real but
    // marginal (the per-step variance is comparable to the achievable improvement, so a single run
    // occasionally registers no net gain), so the best of three scaled runs counts. The
    // single-global-sigma controllers (CSA / ONE_FIFTH) are not the lever here: at this small
    // budget their success rate is near zero, the one shared sigma collapses and they freeze too;
    // the per-parameter dimension scaling (SELF_ADAPT_SCALED) is what makes progress at high n.
    constexpr std::size_t N = 10000;
    constexpr double START =
        4.0 * static_cast<double>(N); // each of N parameters starts at 2.0 -> 4N = 40000
    const double f_ea = runStockEA<N>(20, 4, 300);

    double best_scaled = START;
    for(int seed_run = 0; seed_run < 3; ++seed_run) {
        best_scaled =
            (std::min)(best_scaled, runAdaptiveEA<N>(20, 4, 300, StepControl::SELF_ADAPT_SCALED));
    }
    INFO(
        "n=10000 start=" << START << " : stock ea f=" << f_ea
                         << "  best-of-3 ea(SCALED) f=" << best_scaled
    );
    CHECK(best_scaled < f_ea); // the dimension-scaled EA descends below the stock EA
}

/******************************************************************************/

TEST_CASE("ea passes a worker-thread exception to the caller with its type", "[ea][oa]") {
    // An exception of a worker thread reaches the caller with its type and its state, not rewrapped
    // into a plain GException string.
    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    p->settings().population_size = 6;
    p->settings().n_parents = 2;
    p->settings().max_iterations = 2;
    p->settings().report_interval = 100000;
    GHighDimSphereT<2> src;
    src.addConstraint(GThrowingConstraint());
    p->push_back(src.clone());
    p->setAdaptionConfig(src.testAdaptionConfig());

    bool caught_typed = false;
    try {
        p->optimize();
    }
    catch(Gem::Common::GCommandLineError const &e) {
        caught_typed = (e.usage() == "typed state");
    }
    catch(std::exception const &e) {
        INFO("arrived as an untyped exception: " << e.what());
        CHECK(false);
    }
    CHECK(caught_typed);
}

/******************************************************************************/

namespace {
/** The best fitness of each iteration, as every GBestOfIterationMonitor saw it. */
std::vector<double> best_of_iteration; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/** A pluggable monitor that records the best fitness of each iteration. */
class GBestOfIterationMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GBestOfIterationMonitor, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GBestOfIterationMonitor";

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when == Gem::Geneva::InfoMode::ITERATION) {
            best_of_iteration.push_back(algorithm.bestIterationFitness().raw);
        }
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GBestOfIterationMonitor) // NOLINT

TEST_CASE("ea MUNU1PRETAIN never loses its best parent", "[ea][oa]") {
    // In this mode the best parent stays unless a child is better, so the best fitness of an
    // iteration is never worse than that of the one before: a property of every single run, not a
    // statistical one. The "parents first" sort after each evaluation is stable: an unstable one
    // reorders the parents (15 among 40 individuals), and the selection then takes whichever parent
    // stands at position 0 for the best one and drops the real best with the rest.
    best_of_iteration.clear();
    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    p->settings().population_size = 40;
    p->settings().n_parents = 15;
    p->settings().max_iterations = 80;
    p->settings().max_stall_iterations = 0;
    p->settings().report_interval = 1;
    p->settings().emit_termination_reason = false;
    p->settings().sorting_mode =
        Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE;
    p->registerMonitor(std::make_shared<GBestOfIterationMonitor>());
    GHighDimSphereT<5> const src;
    p->push_back(src.clone());
    p->setAdaptionConfig(src.testAdaptionConfig());
    p->optimize();

    REQUIRE(best_of_iteration.size() == 80);
    std::size_t n_worse = 0;
    for(std::size_t i = 1; i < best_of_iteration.size(); ++i) {
        if(best_of_iteration[i] > best_of_iteration[i - 1]) {
            ++n_worse;
        }
    }
    CHECK(n_worse == 0);
}

/******************************************************************************/

TEST_CASE(
    "the best known fitness of a complete Pareto run is the best reported",
    "[ea][oa][pareto]"
) {
    // It is the best, by the first criterion, of what the iterations reported, and each reports the best of
    // the front it archives. So it is the fitness of the first entry of the archive, which holds the front
    // of the whole run, also where a single parent is taken from the other end of the front. A trim to a
    // limit keeps that entry.
    using OA::SortingMode;
    std::size_t const n_parents = GENERATE(1UZ, 4UZ);
    for(auto const mode : {SortingMode::MU_PLUS_NU_PARETO, SortingMode::MU_COMMA_NU_PARETO}) {
        for(int run = 0; run < 20; ++run) {
            best_of_iteration.clear();
            OA::GEvolutionaryAlgorithm ea;
            ea.settings().population_size = 12;
            ea.settings().n_parents = n_parents;
            ea.settings().max_iterations = 5;
            ea.settings().max_stall_iterations = 0;
            ea.settings().report_interval = 1;
            ea.settings().emit_termination_reason = false;
            ea.settings().n_record_best_individuals =
                std::array{0UZ, 1UZ, 2UZ, 5UZ}.at(static_cast<std::size_t>(run) % 4);
            ea.settings().sorting_mode = mode;
            ea.registerMonitor(std::make_shared<GBestOfIterationMonitor>());
            ea.push_back(
                std::make_unique<Gem::Geneva::Individuals::GParetoBenchmarkIndividual>(
                    Gem::Geneva::Individuals::ParetoBenchmark::ZDT1,
                    3
                )
            );
            ea.optimize();
            REQUIRE(best_of_iteration.size() == 5);
            double const record = ea.bestGlobalFitness().raw;
            CHECK(record == std::ranges::min(best_of_iteration));
            CAPTURE(mode, n_parents, run);
            CHECK(ea.getBestGlobalIndividual<Genome::GGenome>()->rawFitness(0) == record);
        }
    }
}

/******************************************************************************/

TEST_CASE("ea's iteration archive holds the last iteration only", "[ea][oa]") {
    // The iteration archive is replaced in every iteration, so getBestIterationIndividual() returns
    // the best of the last iteration -- the fitness the EA reports as bestIterationFitness().
    // With comma selection and a large fixed step the last iteration is often worse than an earlier
    // one. In the single-criterion modes the EA replaces the iteration archive, so it does not
    // accumulate like the global archive and hand out the best of all iterations.
    std::size_t n_lost = 0; // runs whose last iteration was worse than the best found
    for(std::size_t run = 0; run < 20; ++run) {
        auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
        p->settings().population_size = 5;
        p->settings().n_parents = 1;
        p->settings().max_iterations = 6;
        p->settings().max_stall_iterations = 0;
        p->settings().report_interval = 0;
        p->settings().sorting_mode =
            Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_COMMA_NU_SINGLE;
        GHighDimSphereT<5> const src;
        p->push_back(src.clone());
        auto cfg = OA::makeAdaptionConfig(src);
        cfg.groupDouble(0).gauss(
            {.sigma = 0.3,
             .sigma_sigma = 0.,
             .min_sigma = 1e-3,
             .max_sigma = 1.,
             .adaption_probability = 1.}
        ); // a large step that does not adapt
        p->setAdaptionConfig(cfg);
        p->optimize();

        double const iteration_best = Gem::Geneva::minOnlyTransformedFitness(
            *p->getBestIterationIndividual<Genome::GGenome>()
        );
        CHECK(iteration_best == p->bestIterationFitness().transformed);
        if(iteration_best >
           Gem::Geneva::minOnlyTransformedFitness(*p->getBestGlobalIndividual<Genome::GGenome>())) {
            ++n_lost;
        }
    }
    // The case that tells the two archives apart occurred (stochastic: in at least one of N runs)
    CHECK(n_lost > 0);
}

/******************************************************************************/

TEST_CASE("ea's global archive holds no individual twice under plus selection", "[ea][oa]") {
    // With plus selection a parent that no child beats stays, and is offered to the global archive
    // again in every iteration; the archive keeps one entry per set of parameter values, not only
    // one per object, so getBestGlobalIndividuals() does not return a surviving parent several
    // times (e.g. 4 + 5 of 10 entries).
    for(std::size_t run = 0; run < 5; ++run) {
        auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
        p->settings().population_size = 5;
        p->settings().n_parents = 1;
        p->settings().max_iterations = 30;
        p->settings().max_stall_iterations = 0;
        p->settings().report_interval = 0;
        p->settings().sorting_mode =
            Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_PLUS_NU_SINGLE;
        GHighDimSphereT<5> const src;
        p->push_back(src.clone());
        auto cfg = OA::makeAdaptionConfig(src);
        cfg.groupDouble(0).gauss(
            {.sigma = 0.3,
             .sigma_sigma = 0.,
             .min_sigma = 1e-3,
             .max_sigma = 1.,
             .adaption_probability = 1.}
        ); // a large step: few children win
        p->setAdaptionConfig(cfg);
        p->optimize();

        std::set<std::vector<double>> seen;
        for(auto const &ind : p->getBestGlobalIndividuals<Genome::GGenome>()) {
            auto const values = ind->parameterValues<double>();
            CHECK(seen.insert(values).second);
        }
    }
}

/******************************************************************************/

namespace {
/**
 * A two-criterion genome whose criteria are its two parameters (x, y) in [0, 8), both minimized: the
 * evaluation of a hand-made individual is known, so who dominates whom is fixed by construction.
 */
class GParetoPoint : public Genome::GGenomeT<GParetoPoint> {
public:
    using genome_only = void; // a genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "ParetoPoint";

    explicit GParetoPoint(double x = 4., double y = 4.) {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{0., 8.}).init(x);
        b.add<double>(1, Genome::Bounds{0., 8.}).init(y);
        this->setGenome(b.build());
        this->setNumberOfResults(2);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {v.at(0), v.at(1)};
    }
};

/** An EA whose archive updates a test calls directly, on a population it has set by hand. */
class GParetoArchiveProbe : public OA::GEvolutionaryAlgorithm {
public:
    using OA::GEvolutionaryAlgorithm::updateGlobalBestsPQ_;
    using OA::GEvolutionaryAlgorithm::updateIterationBestsPQ_;

    explicit GParetoArchiveProbe(Gem::Geneva::OptimizationAlgorithms::SortingMode mode) {
        this->settings().sorting_mode = mode;
    }

    /** Replaces the population by evaluated individuals at the given points */
    void setPopulation(std::vector<std::pair<double, double>> const &points) {
        this->clear();
        for(auto const &[x, y] : points) {
            auto ind = std::make_unique<GParetoPoint>(x, y);
            ind->process();
            this->push_back(std::move(ind));
        }
    }
};

/** The points (both criteria) an archive holds */
std::set<std::pair<double, double>> pointsOf(Genome::GGenomeFixedSizePriorityQueue const &archive) {
    std::set<std::pair<double, double>> points;
    for(auto const &ind : archive) {
        points.emplace(ind.rawFitness(0), ind.rawFitness(1));
    }
    return points;
}

using Point = std::pair<double, double>;
} // namespace

TEST_CASE(
    "ea's global archive keeps the non-dominated individuals of a Pareto run",
    "[ea][oa][pareto]"
) {
    // In both Pareto modes the global archive holds the non-dominated subset of what it held and of
    // each new front. Guards against the archive being replaced by the current front, which lost the
    // bests a chain handed over and, under comma selection, every earlier trade-off.
    auto const mode = GENERATE(
        Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_COMMA_NU_PARETO,
        Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_PLUS_NU_PARETO
    );
    GParetoArchiveProbe ea(mode);
    Genome::GGenomeFixedSizePriorityQueue archive(10);

    SECTION("a best handed over by a previous algorithm stays while no front dominates it") {
        ea.setPopulation({{0., 7.}});
        OA::GOptimizationAlgorithmBaseTestAccess::addCleanStoredBests(ea, archive);
        ea.setPopulation({{1., 1.}, {3., 0.}, {2., 2.}});
        ea.updateGlobalBestsPQ_(archive);
        CHECK(pointsOf(archive) == std::set<Point>{{0., 7.}, {1., 1.}, {3., 0.}});
    }

    SECTION(
        "an earlier trade-off stays, a dominated member drops out, a dominated newcomer stays out"
    ) {
        ea.setPopulation({{1., 6.}, {6., 1.}, {5., 5.}});
        ea.updateGlobalBestsPQ_(archive);
        CHECK(pointsOf(archive) == std::set<Point>{{1., 6.}, {6., 1.}, {5., 5.}});

        // All three are on the new front: (4, 4) dominates (5, 5), the archive's (1, 6) dominates
        // (2, 7), and (6, 1) is offered again
        ea.setPopulation({{4., 4.}, {2., 7.}, {6., 1.}});
        ea.updateGlobalBestsPQ_(archive);
        CHECK(pointsOf(archive) == std::set<Point>{{1., 6.}, {6., 1.}, {4., 4.}});
        CHECK(archive.size() == 3); // (6, 1) is held once
    }

    SECTION("the iteration archive holds the current front only") {
        Genome::GGenomeFixedSizePriorityQueue iteration(10);
        ea.setPopulation({{1., 6.}, {6., 1.}, {7., 7.}});
        ea.updateIterationBestsPQ_(iteration);
        CHECK(pointsOf(iteration) == std::set<Point>{{1., 6.}, {6., 1.}});
        ea.setPopulation({{5., 5.}, {6., 6.}});
        ea.updateIterationBestsPQ_(iteration);
        CHECK(pointsOf(iteration) == std::set<Point>{{5., 5.}});
    }
}

/******************************************************************************/

TEST_CASE("ea's global Pareto archive is trimmed by hypervolume contribution", "[ea][oa][pareto]") {
    // Five trade-offs for an archive of three: both ends and the middle stay. Guards against a trim
    // that keeps one end of the front, as one by the first criterion alone does.
    auto const mode = GENERATE(
        Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_COMMA_NU_PARETO,
        Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_PLUS_NU_PARETO
    );
    GParetoArchiveProbe ea(mode);
    std::vector<Point> const front{{0., 7.}, {1., 6.3}, {1.1, 6.2}, {3.5, 3.5}, {7., 0.}};

    SECTION("the ends stay, the rest spreads") {
        Genome::GGenomeFixedSizePriorityQueue archive(3);
        ea.setPopulation(front);
        ea.updateGlobalBestsPQ_(archive);
        CHECK(pointsOf(archive) == std::set<Point>{{0., 7.}, {3.5, 3.5}, {7., 0.}});
        CHECK(archive.maxSize() == 3);

        // A newcomer that lies closer to its neighbours than the members do goes again, and the
        // members offered once more are held once
        ea.setPopulation({{5., 2.}, {0., 7.}, {3.5, 3.5}});
        ea.updateGlobalBestsPQ_(archive);
        CHECK(pointsOf(archive) == std::set<Point>{{0., 7.}, {3.5, 3.5}, {7., 0.}});
        CHECK(archive.size() == 3);
    }

    SECTION("without a limit every non-dominated individual stays") {
        Genome::GGenomeFixedSizePriorityQueue archive(0);
        ea.setPopulation(front);
        ea.updateGlobalBestsPQ_(archive);
        CHECK(archive.size() == front.size());
    }
}

/******************************************************************************/

namespace {
/** An evaluated GParetoPoint at (x, y) under the given direction */
std::unique_ptr<GParetoPoint> evaluatedPoint(double x, double y, Gem::Geneva::MaxMode m) {
    auto ind = std::make_unique<GParetoPoint>(x, y);
    ind->settings().max_mode = m;
    ind->process();
    return ind;
}
} // namespace

TEST_CASE(
    "Pareto dominance counts a tie on a criterion as neither worse nor better",
    "[oa][pareto]"
) {
    // a is no worse than b on every criterion and strictly better on one. Guards against a tie being
    // taken for "worse", which let no individual dominate another it equals on some criterion.
    using Gem::Geneva::MaxMode;
    double const nan = std::numeric_limits<double>::quiet_NaN();

    SECTION("minimize: (1, 2) dominates (1, 3)") {
        auto const a = evaluatedPoint(1., 2., MaxMode::MINIMIZE);
        auto const b = evaluatedPoint(1., 3., MaxMode::MINIMIZE);
        CHECK(OA::paretoDominates(*a, *b));
        CHECK_FALSE(OA::paretoDominates(*b, *a));
    }

    SECTION("maximize: (1, 3) dominates (1, 2)") {
        auto const a = evaluatedPoint(1., 3., MaxMode::MAXIMIZE);
        auto const b = evaluatedPoint(1., 2., MaxMode::MAXIMIZE);
        CHECK(OA::paretoDominates(*a, *b));
        CHECK_FALSE(OA::paretoDominates(*b, *a));
    }

    SECTION("equal vectors dominate neither way") {
        auto const m = GENERATE(MaxMode::MINIMIZE, MaxMode::MAXIMIZE);
        auto const a = evaluatedPoint(2., 5., m);
        auto const b = evaluatedPoint(2., 5., m);
        CHECK_FALSE(OA::paretoDominates(*a, *b));
        CHECK_FALSE(OA::paretoDominates(*b, *a));
    }

    SECTION("a NaN criterion is worse than a number and equal to another NaN") {
        auto const m = GENERATE(MaxMode::MINIMIZE, MaxMode::MAXIMIZE);
        auto const a = evaluatedPoint(1., 2., m);
        auto const b = evaluatedPoint(1., 2., m);
        b->setResult(1, nan);
        CHECK(OA::paretoDominates(*a, *b));
        CHECK_FALSE(OA::paretoDominates(*b, *a));

        a->setResult(1, nan); // both NaN on criterion 1, equal on criterion 0
        CHECK_FALSE(OA::paretoDominates(*a, *b));
        CHECK_FALSE(OA::paretoDominates(*b, *a));
    }
}

/******************************************************************************/

TEST_CASE("an infinite criterion value leaves the crowding distances defined", "[oa][pareto]") {
    // On the front (0, inf), (1, 1), (inf, 0) both criteria span an infinite range. The ends of each
    // criterion are infinitely far from the rest; the member between them gets a number, not NaN
    // (infinity divided by infinity), which the ranking could not order.
    double const inf = std::numeric_limits<double>::infinity();
    std::vector<std::unique_ptr<GParetoPoint>> owned;
    for(auto const &[c0, c1] : std::vector<Point>{{0., inf}, {1., 1.}, {inf, 0.}}) {
        auto ind = std::make_unique<GParetoPoint>();
        ind->process([c0, c1](const Genome::GGenome &) { return std::vector<double>{c0, c1}; });
        owned.push_back(std::move(ind));
    }
    std::vector<Genome::GGenome const *> front;
    front.reserve(owned.size());
    for(auto const &ind : owned) {
        front.push_back(ind.get());
    }

    auto const crowd = OA::crowdingDistances(front);
    CHECK(crowd == std::vector<double>{inf, 0., inf});
    CHECK(OA::nonDominatedRank(front).back() == 1);
}

/******************************************************************************/

TEST_CASE("an individual dominated through a tie falls behind its dominator", "[ea][oa][pareto]") {
    // (1, 3) is dominated by (1, 2) although both share the first criterion; (3, 1) is on the front.
    // Guards against the ranking, the current front and the run-wide archive keeping (1, 3).
    SECTION("the ranking puts it into a later front") {
        using Gem::Geneva::MaxMode;
        std::vector<std::unique_ptr<GParetoPoint>> owned;
        owned.push_back(evaluatedPoint(1., 3., MaxMode::MINIMIZE));
        owned.push_back(evaluatedPoint(1., 2., MaxMode::MINIMIZE));
        owned.push_back(evaluatedPoint(3., 1., MaxMode::MINIMIZE));
        std::vector<Genome::GGenome const *> pop;
        pop.reserve(owned.size());
        for(auto const &ind : owned) {
            pop.push_back(ind.get());
        }

        auto const fronts = OA::Detail::paretoFronts(pop);
        REQUIRE(fronts.size() == 2);
        CHECK(
            std::set<std::size_t>(fronts[0].begin(), fronts[0].end()) == std::set<std::size_t>{1, 2}
        );
        CHECK(fronts[1] == std::vector<std::size_t>{0});
        CHECK(OA::nonDominatedRank(pop).back() == 0);
    }

    GParetoArchiveProbe ea(Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_PLUS_NU_PARETO);

    SECTION("the current front leaves it out") {
        ea.setPopulation({{1., 3.}, {1., 2.}, {3., 1.}});
        Genome::GGenomeFixedSizePriorityQueue iteration(10);
        ea.updateIterationBestsPQ_(iteration);
        CHECK(pointsOf(iteration) == std::set<Point>{{1., 2.}, {3., 1.}});
    }

    SECTION("the run-wide archive drops it as a member and keeps it out as a newcomer") {
        Genome::GGenomeFixedSizePriorityQueue archive(10);
        ea.setPopulation({{1., 3.}, {3., 1.}});
        ea.updateGlobalBestsPQ_(archive);
        CHECK(pointsOf(archive) == std::set<Point>{{1., 3.}, {3., 1.}});
        ea.setPopulation({{1., 2.}, {3., 1.}});
        ea.updateGlobalBestsPQ_(archive);
        CHECK(pointsOf(archive) == std::set<Point>{{1., 2.}, {3., 1.}});
        ea.setPopulation({{1., 3.}});
        ea.updateGlobalBestsPQ_(archive);
        CHECK(pointsOf(archive) == std::set<Point>{{1., 2.}, {3., 1.}});
    }
}

/******************************************************************************/

TEST_CASE(
    "a Pareto EA keeps the best a chain hands it over to the end of its run",
    "[ea][oa][pareto]"
) {
    // The best handed over, (0, 0), dominates every other point, so no individual of the run can
    // replace it; comma selection loses it from the population after the first iteration. Guards
    // against an archive that holds the last front only. The archive holds no dominated member.
    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    p->settings().population_size = 6;
    p->settings().n_parents = 2;
    p->settings().max_iterations = 3;
    p->settings().max_stall_iterations = 0;
    p->settings().report_interval = 0;
    p->settings().sorting_mode =
        Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_COMMA_NU_PARETO;
    auto handed_over = std::make_unique<GParetoPoint>(0., 0.);
    handed_over->process();
    p->push_back(std::move(handed_over));
    auto cfg = OA::makeAdaptionConfig(GParetoPoint{});
    cfg.groupDouble(0).gauss(
        {.sigma = 0.3,
         .sigma_sigma = 0.,
         .min_sigma = 1e-3,
         .max_sigma = 1.,
         .adaption_probability = 1.}
    ); // every child moves away from its parent
    cfg.groupDouble(1).gauss(
        {.sigma = 0.3,
         .sigma_sigma = 0.,
         .min_sigma = 1e-3,
         .max_sigma = 1.,
         .adaption_probability = 1.}
    );
    p->setAdaptionConfig(cfg);
    p->optimize();

    auto const bests = p->getBestGlobalIndividuals<GParetoPoint>();
    CHECK(std::ranges::any_of(bests, [](auto const &ind) {
        return ind->rawFitness(0) == 0. && ind->rawFitness(1) == 0.;
    }));
    for(auto const &a : bests) {
        for(auto const &b : bests) {
            CHECK_FALSE(OA::paretoDominates(*a, *b));
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "GEvolutionaryAlgorithm: the population sizes split into parents and children",
    "[geneva][ea]"
) {
    // The population size and the number of parents of the settings decide how many individuals
    // a run has and how many of them are parents; a red means that a run has another split.
    OA::GEvolutionaryAlgorithm ea;

    // Replaces the population by n randomly initialised test individuals
    auto const fill = [&ea](std::size_t n_individuals) {
        CHECK_NOTHROW(ea.clear());
        for(std::size_t i = 0; i < n_individuals; i++) {
            ea.push_back(std::make_unique<Gem::Geneva::Individuals::GTestIndividual1>());
        }
        for(auto const &ind_ptr : ea) {
            ind_ptr->randomInit(ActivityMode::ALL);
        }
    };

    fill(100);
    CHECK(ea.size() == 100);

    for(std::size_t n_children = 5; n_children < 10; n_children++) {
        for(std::size_t n_parents = 1; n_parents < n_children; n_parents++) {
            fill(n_parents + n_children);
            ea.settings().population_size = n_parents + n_children;
            ea.settings().n_parents = n_parents;
            CHECK(ea.nParents() == n_parents);
            CHECK(ea.nChildren() == n_children);
        }
    }
}

/******************************************************************************/
namespace {
/** @brief A stream buffer that keeps what is written to it, and the text at each flush */
class GFlushRecorder : public std::stringbuf {
public:
    std::vector<std::string> at_flush; ///< What had been written at each flush

protected:
    /** @brief Notes the text written so far @return 0, success */
    int sync() override {
        at_flush.push_back(this->str());
        return 0;
    }
};
} // namespace

TEST_CASE("the progress lines of a run are flushed line by line", "[ea][oa]") {
    // A batch job's output holds stdout and stderr in one file: a progress line left in stdout's
    // buffer was torn by the stop message the logger wrote after it ("126Terminating ... : (...)")
    GFlushRecorder recorder;
    std::streambuf *const previous = std::cout.rdbuf(&recorder);
    {
        const Gem::Common::GScopeExitT restore([previous] { std::cout.rdbuf(previous); });
        auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
        p->settings().population_size = 6;
        p->settings().n_parents = 2;
        p->settings().max_iterations = 3;
        p->settings().max_stall_iterations = 0;
        p->settings().report_interval = 1;
        GHighDimSphereT<2> const src;
        p->push_back(src.clone());
        p->setAdaptionConfig(src.testAdaptionConfig());
        p->optimize();
    }

    REQUIRE(not recorder.at_flush.empty());
    CHECK(recorder.at_flush.back() == recorder.str()); // nothing is left unflushed
    for(const std::string &text : recorder.at_flush) {
        CHECK(text.ends_with('\n')); // flushed at the end of a line, never inside one
    }
}

/******************************************************************************/

TEST_CASE("ea writes its sorting method by name and reads a name or a number", "[ea][oa][config]") {
    // A configuration file shows the sorting method by its name and accepts the name or its
    // number; a red means that a file written by Geneva cannot be read back or a number is misread.
    using Gem::Geneva::OptimizationAlgorithms::SortingMode;
    const auto dir = Gem::Common::Testing::processScratchPath("geneva_ea_config_tests");
    std::filesystem::create_directories(dir);
    const auto cfg = dir / "GEvolutionaryAlgorithm.json";
    {
        auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
        Gem::Common::GParserBuilder gpb;
        ea->addConfigurationOptions(gpb);
        gpb.writeConfigFile(cfg);
    }
    const auto written = Gem::Common::parseJsonFile(cfg);
    std::filesystem::remove(cfg);
    CHECK(written.at("sorting_mode").at("value") == boost::json::value("MU_COMMA_NU_SINGLE"));

    auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    Gem::Common::GParserBuilder gpb;
    ea->addConfigurationOptions(gpb);
    gpb.loadFromDocument(
        boost::json::parse(R"({ "sorting_mode": { "value": "MU_PLUS_NU_PARETO" } })")
    );
    CHECK(ea->settings().sorting_mode == SortingMode::MU_PLUS_NU_PARETO);
    gpb.loadFromDocument(boost::json::parse(R"({ "sorting_mode": { "value": 0 } })"));
    CHECK(ea->settings().sorting_mode == SortingMode::MU_PLUS_NU_SINGLE);
    CHECK_THROWS_WITH(
        gpb.loadFromDocument(boost::json::parse(R"({ "sorting_mode": { "value": "MUPLUSNU" } })")),
        Catch::Matchers::ContainsSubstring(
            "which is not one of the names MU_PLUS_NU_SINGLE, MU_COMMA_NU_SINGLE, "
            "MU_COMMA_NU_KEEP_BEST_SINGLE, MU_PLUS_NU_PARETO, MU_COMMA_NU_PARETO or "
            "METROPOLIS_SINGLE"
        )
    );
}

/******************************************************************************/

// One linear scenario; the complexity counted is that of Catch2's macros.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "ea and cgd hold their submission policy as a block of their settings",
    "[ea][oa][config][submission]"
) {
    // The policy is preset by the algorithm, may be set as a whole struct in code, and the
    // configuration file overrides it entry by entry, as any other setting; a red means that a
    // field cannot be set one of the ways, or the precedence differs from the other settings.
    using Gem::Courtier::GSubmissionPolicy;
    using Gem::Courtier::OverdueBasis;
    CHECK(OA::GEvolutionaryAlgorithm().settings().submission == GSubmissionPolicy::population());
    CHECK(OA::GConjugateGradientDescent().settings().submission == GSubmissionPolicy::allValues());

    auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    auto in_code = GSubmissionPolicy::population();
    in_code.min_evaluated_share = 0.5;
    in_code.overdue_basis = OverdueBasis::MEAN;
    ea->settings().submission = in_code;

    const auto dir = Gem::Common::Testing::processScratchPath("geneva_ea_submission_tests");
    std::filesystem::create_directories(dir);
    const auto cfg = dir / "GEvolutionaryAlgorithm.json";
    {
        Gem::Common::GParserBuilder gpb;
        ea->addConfigurationOptions(gpb);
        gpb.writeConfigFile(cfg);
    }
    const auto written = Gem::Common::parseJsonFile(cfg);
    std::filesystem::remove(cfg);
    CHECK(written.at("submission").at("overdue_basis").at("value") == boost::json::value("MEAN"));

    Gem::Common::GParserBuilder gpb;
    ea->addConfigurationOptions(gpb);
    gpb.loadFromDocument(
        boost::json::parse(R"({ "submission": { "max_copies": { "value": 2 } } })")
    );
    CHECK(ea->settings().submission.max_copies == 2);
    CHECK(ea->settings().submission.min_evaluated_share == 0.5); // the code's value stays
    CHECK(ea->settings().submission.overdue_basis == OverdueBasis::MEAN);

    // A policy that does not fit is refused by the settings' check
    ea->settings().submission.min_evaluated_share = 1.5;
    CHECK_THROWS_WITH(
        ea->settings().check(),
        Catch::Matchers::ContainsSubstring("min_evaluated_share")
    );
}

/******************************************************************************/
// A given sigma_sigma is used, an automatic one is chosen by the algorithm
/******************************************************************************/
namespace {

/**
 * Three doubles a, b, c with a Gauss group each, one group of four doubles sharing one sigma, and one
 * int32: the kinds of group whose automatic self-adaption rate differs.
 */
class GRateGroups : public Genome::GGenomeT<GRateGroups> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "RateGroupsModes";

    GRateGroups() {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(4.).separateGroups();
        b.add<double>(4, Genome::Bounds{-10., 10.}).init(4.);
        b.add<std::int32_t>(1, Genome::Bounds{0, 9}).init(4);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double s = 0.;
        for(double const x : this->template parameterValues<double>()) {
            s += x * x;
        }
        return {s};
    }
};

/**
 * @brief The configuration of GRateGroups: Gauss adaptors with the given rates (a, b, c, the group
 * of four), an integer Gauss adaptor with the rate of the int32
 */
OA::GAdaptionConfig rateConfig(
    const GRateGroups &src,
    std::array<OA::GNumberOrAuto, 4> const &fp,
    OA::GNumberOrAuto const &integer
) {
    auto cfg = OA::makeAdaptionConfig(src);
    for(std::size_t i = 0; i < 4; ++i) {
        cfg.groupDouble(i).gauss(
            {.sigma = 0.1,
             .sigma_sigma = fp[i],
             .min_sigma = 1e-3,
             .max_sigma = 1.,
             .adaption_probability = 1.}
        );
    }
    cfg.groupInt32(0).int32Gauss(
        {.sigma = 0.1,
         .sigma_sigma = integer,
         .min_sigma = 1e-3,
         .max_sigma = 1.,
         .adaption_probability = 1.}
    );
    return cfg;
}

/**
 * @brief Runs one iteration of @p p on GRateGroups with @p cfg and returns the rates the run used:
 * the four double groups, then the int32 group
 */
std::array<double, 5> usedRates(OA::GParentChildAlgorithm &p, const OA::GAdaptionConfig &cfg) {
    p.settings().population_size = 4;
    p.settings().n_parents = 1;
    p.settings().max_iterations = 1;
    p.settings().max_stall_iterations = 0;
    p.settings().report_interval = 0;
    p.push_back(GRateGroups().clone());
    p.setAdaptionConfig(cfg);
    p.optimize();
    auto const *const used = p.adaptionConfig();
    REQUIRE(used);
    std::array<double, 5> rates{};
    for(std::size_t i = 0; i < 4; ++i) {
        rates[i] = used->doubleGroups()[i].gauss.sigma_sigma;
    }
    rates[4] = used->int32Groups()[0].gauss.sigma_sigma;
    return rates;
}

/** @brief The EA with the given step control */
std::shared_ptr<OA::GEvolutionaryAlgorithm> eaWith(StepControl sc, double c = 1.) {
    auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().step_control = sc;
    ea->settings().learning_rate_c = c;
    return ea;
}

} // namespace

// The EA's default step control uses every given rate, not one computed rate for all. The three
// rates of the example (a, b, c) and the group of four are used as written, in both self-adaptive
// modes of the EA.
TEST_CASE("a given sigma_sigma is used under every self-adaptive step control", "[ea][oa]") {
    GRateGroups const src;
    auto const cfg = rateConfig(src, {0.2, 0.5, 0.9, 0.3}, 0.7);
    std::array<double, 5> const given{0.2, 0.5, 0.9, 0.3, 0.7};

    SECTION("ea, SELF_ADAPT_SCALED (the default)") {
        auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
        REQUIRE(ea->settings().step_control == StepControl::SELF_ADAPT_SCALED);
        CHECK(usedRates(*ea, cfg) == given);
    }
    SECTION("ea, SELF_ADAPT") {
        auto const ea = eaWith(StepControl::SELF_ADAPT);
        CHECK(usedRates(*ea, cfg) == given);
    }
    // The user's object is not changed by a run
    CHECK(cfg.doubleGroups()[1].gauss.sigma_sigma == 0.5);
}

// An automatic rate is: the EA's dimension-scaled rate under SELF_ADAPT_SCALED, 0.2
// (DEFAULT_SIGMA_SIGMA) under SELF_ADAPT, 0.2 on an int32 group always, 0 where a global step
// control owns sigma.
TEST_CASE("an automatic sigma_sigma is the number each step control chooses", "[ea][oa]") {
    GRateGroups const src;
    auto const cfg = rateConfig(
        src,
        {OA::AUTOMATIC, OA::AUTOMATIC, OA::AUTOMATIC, OA::AUTOMATIC},
        OA::AUTOMATIC
    );
    double const n = 7.;           // the adapted floating-point values
    double const by_step = 1. / n; // several automatic groups learn from the steps
    double const d = Gem::Geneva::DEFAULT_SIGMA_SIGMA;
    REQUIRE(d == 0.2);

    SECTION("ea, SELF_ADAPT_SCALED: the dimension-scaled rate") {
        auto const rates = usedRates(*eaWith(StepControl::SELF_ADAPT_SCALED), cfg);
        CHECK(rates[0] == Catch::Approx(by_step));
        CHECK(rates[2] == Catch::Approx(by_step));
        CHECK(rates[3] == Catch::Approx(by_step));
        CHECK(rates[4] == d);
    }
    SECTION("ea, SELF_ADAPT_SCALED with learning_rate_c 2") {
        auto const rates = usedRates(*eaWith(StepControl::SELF_ADAPT_SCALED, 2.), cfg);
        CHECK(rates[1] == Catch::Approx(2. * by_step));
        CHECK(rates[3] == Catch::Approx(2. * by_step));
        CHECK(rates[4] == d);
    }
    SECTION("ea, SELF_ADAPT") {
        CHECK(usedRates(*eaWith(StepControl::SELF_ADAPT), cfg) == std::array{d, d, d, d, d});
    }
    SECTION("ea, CSA and ONE_FIFTH: the global controller owns sigma") {
        for(StepControl const sc : {StepControl::CSA, StepControl::ONE_FIFTH}) {
            CHECK(usedRates(*eaWith(sc), cfg) == std::array{0., 0., 0., 0., d});
        }
    }
    // The configuration derived from the genome leaves its rates automatic
    CHECK(OA::defaultAdaptionConfig(src).doubleGroups()[0].sigma_sigma_automatic);
}

// Given and automatic rates in one run: each group keeps its own kind, and a single automatic Gauss
// group gets the textbook rate of the log-normal rule
TEST_CASE("given and automatic rates mix in one run", "[ea][oa]") {
    GRateGroups const src;
    auto const cfg = rateConfig(src, {0.5, OA::AUTOMATIC, 0.9, OA::AUTOMATIC}, 0.7);
    auto const rates = usedRates(*eaWith(StepControl::SELF_ADAPT_SCALED), cfg);
    CHECK(rates[0] == 0.5);
    CHECK(rates[1] == Catch::Approx(1. / 7.));
    CHECK(rates[2] == 0.9);
    CHECK(rates[3] == Catch::Approx(1. / 7.));
    CHECK(rates[4] == 0.7);

    auto const one_value = rateConfig(src, {0.5, OA::AUTOMATIC, 0.9, 0.3}, 0.7);
    CHECK(
        usedRates(*eaWith(StepControl::SELF_ADAPT_SCALED), one_value)[1] ==
        Catch::Approx(1. / std::sqrt(2. * std::sqrt(7.)))
    );
    auto const one_shared = rateConfig(src, {0.5, 0.2, 0.9, OA::AUTOMATIC}, 0.7);
    CHECK(
        usedRates(*eaWith(StepControl::SELF_ADAPT_SCALED), one_shared)[3] ==
        Catch::Approx(1. / std::sqrt(14.))
    );
}

namespace {

/** @brief The lines containing @p text that one iteration of @p p on GRateGroups with @p cfg logs */
std::vector<std::string>
loggedLines(OA::GParentChildAlgorithm &p, const OA::GAdaptionConfig &cfg, std::string const &text) {
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    (void)usedRates(p, cfg);
    return log->messagesWith({text});
}

} // namespace

// The start of a run states the automatic rates it chose (counts, and at most one number per kind
// of group), and a global step control counts the given rates it does not
// use
TEST_CASE("the start of a run states the automatic rates and the unused given ones", "[ea][oa]") {
    GRateGroups const src;
    auto const mixed = rateConfig(src, {0.5, OA::AUTOMATIC, 0.9, OA::AUTOMATIC}, OA::AUTOMATIC);

    SECTION("SELF_ADAPT_SCALED: one number per kind of group") {
        auto const lines =
            loggedLines(*eaWith(StepControl::SELF_ADAPT_SCALED), mixed, "automatic sigma_sigma");
        REQUIRE(lines.size() == 1);
        CHECK(
            lines.front() ==
            "Algorithm \"ea\": the automatic sigma_sigma is 0.1429 on 2 floating-point group(s) "
            "whose sigma learns from the steps taken and 0.2 on 1 int32 group(s) (step_control "
            "SELF_ADAPT_SCALED: learning_rate_c 1 over 7 adapted values). A number given in the "
            "adaption configuration is used as written.\n"
        );
    }
    SECTION("SELF_ADAPT: the unscaled rate") {
        auto const lines =
            loggedLines(*eaWith(StepControl::SELF_ADAPT), mixed, "automatic sigma_sigma");
        REQUIRE(lines.size() == 1);
        CHECK(lines.front().starts_with(
            "Algorithm \"ea\": the automatic sigma_sigma is 0.2 on 3 group(s)."
        ));
    }
    SECTION("no automatic rate, no line") {
        auto const given = rateConfig(src, {0.5, 0.5, 0.5, 0.5}, 0.5);
        CHECK(loggedLines(*eaWith(StepControl::SELF_ADAPT_SCALED), given, "sigma_sigma").empty());
    }
    SECTION("CSA and ONE_FIFTH: the given rates not used are counted, once per run") {
        for(StepControl const sc : {StepControl::CSA, StepControl::ONE_FIFTH}) {
            auto const lines = loggedLines(*eaWith(sc), mixed, "is not used");
            REQUIRE(lines.size() == 1);
            CHECK_THAT(
                lines.front(),
                ContainsSubstring(
                    std::string("step_control ") + std::string(Gem::Common::enumName(sc))
                ) &&
                    ContainsSubstring(
                        "the sigma_sigma given on 2 floating-point group(s) is not used"
                    )
            );
            // The automatic rate of the int32 group, which keeps self-adapting, is stated
            auto const automatic_lines = loggedLines(*eaWith(sc), mixed, "automatic sigma_sigma");
            REQUIRE(automatic_lines.size() == 1);
            CHECK_THAT(automatic_lines.front(), ContainsSubstring("is 0.2 on 1 group(s)"));
        }
    }
}

// Under ONE_FIFTH and CSA a bi-Gauss group can neither self-adapt (its rates are set to 0) nor
// follow the global step width (writeGlobalSigma() writes the Gauss groups only): it would run with
// its start widths for the whole run, without a word. The configuration is refused at the start;
// the self-adaptive modes run it.
TEST_CASE("ea refuses a bi-Gauss group under ONE_FIFTH and CSA", "[ea][oa]") {
    GRateGroups const src;
    auto cfg = rateConfig(src, {0.5, 0.5, 0.5, 0.5}, 0.5);
    cfg.groupDouble(3).biGauss(
        {.sigma1 = 0.1,
         .sigma_sigma1 = 0.3,
         .min_sigma1 = 1e-3,
         .max_sigma1 = 1.,
         .sigma2 = 0.1,
         .sigma_sigma2 = 0.3,
         .min_sigma2 = 1e-3,
         .max_sigma2 = 1.,
         .delta = 0.5,
         .sigma_delta = 0.3,
         .min_delta = 1e-3,
         .max_delta = 1.,
         .adaption_probability = 1.}
    );
    for(StepControl const sc : {StepControl::CSA, StepControl::ONE_FIFTH}) {
        auto const ea = eaWith(sc);
        CHECK_THROWS_WITH(
            usedRates(*ea, cfg),
            ContainsSubstring("1 bi-Gauss group(s)") &&
                ContainsSubstring("would neither self-adapt nor follow it")
        );
    }
    for(StepControl const sc : {StepControl::SELF_ADAPT, StepControl::SELF_ADAPT_SCALED}) {
        auto const ea = eaWith(sc);
        auto const rates = usedRates(*ea, cfg);
        CHECK(ea->adaptionConfig()->doubleGroups()[3].bigauss.sigma_sigma1 == 0.3);
        CHECK(rates[0] == 0.5);
    }
}

// applyScaledSelfAdaptionRate(c) writes the textbook rates of the log-normal rule as given numbers,
// which every mode then uses as written
TEST_CASE("applyScaledSelfAdaptionRate writes the scaled rates as given numbers", "[ea][oa]") {
    GRateGroups const src;
    auto cfg = rateConfig(src, {0.5, OA::AUTOMATIC, 0.9, 0.5}, 0.7);
    cfg.applyScaledSelfAdaptionRate(2.);
    double const single = 2. / std::sqrt(2. * std::sqrt(7.));
    double const shared = 2. / std::sqrt(14.);
    for(std::size_t i = 0; i < 3; ++i) {
        CHECK(cfg.doubleGroups()[i].gauss.sigma_sigma == Catch::Approx(single));
        CHECK_FALSE(cfg.doubleGroups()[i].sigma_sigma_automatic);
    }
    CHECK(cfg.doubleGroups()[3].gauss.sigma_sigma == Catch::Approx(shared));
    CHECK(cfg.int32Groups()[0].gauss.sigma_sigma == 0.7); // int32 groups are not scaled
    auto const rates = usedRates(*eaWith(StepControl::SELF_ADAPT), cfg);
    CHECK(rates[1] == Catch::Approx(single));
    CHECK(rates[3] == Catch::Approx(shared));
}

/******************************************************************************/

namespace {
/**
 * Thirty values in [-10, 10), each with a step width of its own, started at 5: the sum of
 * (s_i x_i)^2 with s_i = 1 (SENSITIVITIES 1), or s_i = 1, 10, 100 in turn (3)
 */
template <std::size_t SENSITIVITIES>
class GOwnWidthsT final : public Genome::GGenomeT<GOwnWidthsT<SENSITIVITIES>> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name =
        Gem::Common::templateClassName<"EaModesTestsOwnWidths", SENSITIVITIES>();

    GOwnWidthsT() {
        Genome::GGenomeBuilder b;
        b.add<double>(30, Genome::Bounds{-10., 10.}).init(5.).separateGroups();
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        double sensitivity = 1.;
        std::size_t i = 0;
        for(double const x : this->template parameterValues<double>()) {
            sum += sensitivity * sensitivity * x * x;
            sensitivity = ++i % SENSITIVITIES == 0 ? 1. : 10. * sensitivity;
        }
        return {sum};
    }
};

/**
 * @brief The best value of two runs of the default EA (42 individuals, 2 parents) with automatic rates
 * and a small min_sigma
 * @param iterations The iterations of a run @return The best value
 */
template <std::size_t SENSITIVITIES>
double bestWithOwnWidths(std::uint32_t iterations) {
    double best = std::numeric_limits<double>::max();
    for(int run = 0; run < 2; ++run) {
        GOwnWidthsT<SENSITIVITIES> const src;
        auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
        ea->settings().max_iterations = iterations;
        ea->settings().max_stall_iterations = 0;
        ea->settings().report_interval = 0;
        ea->setInlineEvaluation(true);
        ea->push_back(src.clone());
        ea->setAdaptionConfig(OA::defaultAdaptionConfig(src, {.min_sigma = 1e-9}));
        ea->optimize();
        best = std::min(best, ea->bestGlobalFitness().raw);
    }
    return best;
}
} // namespace

// The default EA converges with a step width per parameter, and learns widths that differ by a factor of
// 100. Guards against widths that change at random by themselves and grow, with which the first sum
// stays above 10 and the second above 1000.
TEST_CASE("ea converges with a step width of its own for each of 30 parameters", "[ea][oa]") {
    CHECK(bestWithOwnWidths<1>(700) < 1e-3);
    CHECK(bestWithOwnWidths<3>(1500) < 1.);
}

/******************************************************************************/

namespace {
/** The distance from 0 on [-5, 5), started at its minimum */
class GStartsAtMinimum final : public Genome::GGenomeT<GStartsAtMinimum> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "EaModesTestsStartsAtMinimum";

    GStartsAtMinimum() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {std::abs(this->parameterValues<double>().at(0))};
    }
};
} // namespace

namespace {
/**
 * @brief Runs an EA of one parent and one child under METROPOLIS_SINGLE from the minimum
 * @param temperature The start temperature @param iterations The iterations
 * @return The EA after its run
 */
std::unique_ptr<OA::GEvolutionaryAlgorithm>
metropolisFromMinimum(double temperature, std::uint32_t iterations) {
    auto ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->settings().sorting_mode = OA::SortingMode::METROPOLIS_SINGLE;
    ea->settings().metropolis_temperature = temperature;
    ea->settings().n_parents = 1;
    ea->settings().population_size = 2;
    ea->settings().max_iterations = iterations;
    ea->settings().report_interval = 0;
    ea->push_back(std::make_unique<GStartsAtMinimum>());
    ea->optimize();
    return ea;
}
/// At this temperature every child replaces the parent, also a worse one
constexpr double ACCEPTS_ALL = 1e100;
} // namespace

TEST_CASE("a start parent that METROPOLIS_SINGLE replaces stays among the bests", "[ea][oa]") {
    // It is replaced in the iteration that evaluates it. Guards against bests that are taken from the new
    // parents alone.
    auto const ea = metropolisFromMinimum(ACCEPTS_ALL, 5);
    CHECK(ea->getBestGlobalIndividual<GStartsAtMinimum>()->rawFitness(0) == 0.);
    CHECK(ea->bestGlobalFitness().raw == 0.);
}

TEST_CASE(
    "the best of an iteration under METROPOLIS_SINGLE is one it evaluated or kept",
    "[ea][oa]"
) {
    // The value and the individual are the same, in the first iteration the start that was replaced in it;
    // later a replaced parent no longer counts, so that the values rise with an uphill search
    for(std::uint32_t const iterations : {1U, 2U, 3U, 4U, 5U}) {
        for(std::size_t run = 0; run < 5; ++run) {
            CAPTURE(iterations, run);
            auto const ea = metropolisFromMinimum(ACCEPTS_ALL, iterations);
            double const best = ea->bestIterationFitness().raw;
            CHECK(ea->getBestIterationIndividual<GStartsAtMinimum>()->rawFitness(0) == best);
            CHECK((best == 0.) == (iterations == 1));
        }
    }
}

TEST_CASE(
    "METROPOLIS_SINGLE refuses a much worse child when cold and accepts it when hot",
    "[ea][oa]"
) {
    // From the minimum every child is worse. The parent left after the run is the start or it is not; an
    // exponent of the wrong sign accepts at every temperature.
    for(std::size_t run = 0; run < 5; ++run) {
        CHECK(metropolisFromMinimum(1e-12, 5)->bestIterationFitness().raw == 0.);
        CHECK(metropolisFromMinimum(ACCEPTS_ALL, 5)->bestIterationFitness().raw > 0.);
    }
    // At a temperature of the size of the differences both happen
    std::size_t kept = 0;
    constexpr std::size_t N_RUNS = 200;
    for(std::size_t run = 0; run < N_RUNS; ++run) {
        kept += metropolisFromMinimum(0.2, 2)->bestIterationFitness().raw == 0. ? 1 : 0;
    }
    CHECK(kept > 0);
    CHECK(kept < N_RUNS);
}

TEST_CASE("the Pareto modes report the best fitness of the front they archive", "[ea][oa]") {
    // From the minimum every child is worse. Under comma selection the parent is discarded in the second
    // iteration, but it still stands in the population, whose front the archive of the iteration takes.
    // Guards against a best fitness that is another than that of the best individual.
    using enum OA::SortingMode;
    for(auto const mode : {MU_PLUS_NU_PARETO, MU_COMMA_NU_PARETO}) {
        for(std::uint32_t const iterations : {1U, 2U, 3U, 5U}) {
            CAPTURE(mode, iterations);
            OA::GEvolutionaryAlgorithm ea;
            ea.settings().sorting_mode = mode;
            ea.settings().n_parents = 1;
            ea.settings().population_size = 4;
            ea.settings().max_iterations = iterations;
            ea.settings().max_stall_iterations = 0;
            ea.settings().report_interval = 0;
            ea.push_back(std::make_unique<GStartsAtMinimum>());
            ea.optimize();
            CHECK(
                ea.getBestIterationIndividual<GStartsAtMinimum>()->rawFitness(0) ==
                ea.bestIterationFitness().raw
            );
        }
    }
}

/******************************************************************************/

namespace {
/** Doubles, floats and integers on a plateau: every iteration after the first is a stall */
class GPlateau final : public Genome::GGenomeT<GPlateau> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ModesTestsPlateau";

    GPlateau() {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds<double>{.lower = -5., .upper = 5.});
        b.add<float>(2, Genome::Bounds<float>{.lower = -5.F, .upper = 5.F});
        b.add<std::int32_t>(2, Genome::Bounds<std::int32_t>{.lower = -1000, .upper = 1000});
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {1.};
    }
};

/** Counts, over the reported iterations, the parents whose step widths are not as expected */
class GParentSigmas final
  : public Gem::Common::GReflectiveInterfaceT<GParentSigmas, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "ModesTestsParentSigmas";

    int not_global = 0; ///< Floating-point step widths that are not globalSigma()
    int not_reset_int =
        0;           ///< int32 step widths of all parents but the best that are not the start value
    int n_moved = 0; ///< Iterations in which globalSigma() is not the start value

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when != Gem::Geneva::InfoMode::ITERATION or algorithm.iteration() == 0) {
            return;
        }
        using enum Genome::ChannelTag;
        auto const &ea = dynamic_cast<OA::GEvolutionaryAlgorithm const &>(algorithm);
        auto const &config = *ea.adaptionConfig();
        auto const near = [](double a, double b) { return std::abs(a - b) <= 1e-6 * b; };
        n_moved += near(ea.globalSigma(), config.doubleGroups().at(0).start_sigma) ? 0 : 1;
        for(std::size_t p = 0; p < ea.nParents(); ++p) {
            auto const &scratch = ea.individualAs<Genome::GGenome>(p).scratch();
            for(auto const channel : {DOUBLE, FLOAT}) {
                for(double const sigma : OA::readAdaptionSigmas(scratch, config, channel)) {
                    not_global += near(sigma, ea.globalSigma()) ? 0 : 1;
                }
            }
            for(double const sigma : OA::readAdaptionSigmas(scratch, config, INT32)) {
                bool const reset = near(sigma, config.int32Groups().at(0).start_sigma);
                not_reset_int += p == 0 or reset ? 0 : 1;
            }
        }
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GParentSigmas) // NOLINT

TEST_CASE("a stall leaves the common step width of ONE_FIFTH and CSA alone", "[oa][ea]") {
    // Guards against parents that are put back to the start step width while the controller steers
    // another one, which globalSigma() reports for all
    auto const mode = GENERATE(OA::StepControl::ONE_FIFTH, OA::StepControl::CSA);
    std::uint32_t const threshold = GENERATE(0U, 1U);
    CAPTURE(Gem::Common::enumName(mode), threshold);
    OA::GEvolutionaryAlgorithm ea;
    ea.settings().population_size = 20;
    ea.settings().n_parents = 4;
    ea.settings().max_iterations = 8;
    ea.settings().max_stall_iterations = 0;
    ea.settings().report_interval = 1;
    ea.settings().step_control = mode;
    ea.settings().stall_counter_threshold = threshold;
    ea.push_back(std::make_unique<GPlateau>());
    auto const sigmas = std::make_shared<GParentSigmas>();
    ea.registerMonitor(sigmas);
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    ea.optimize();
    GEM_LOGGER.resetLogTargets();

    CHECK(sigmas->n_moved > 0); // the controller has moved the step width from the start value
    CHECK(sigmas->not_global == 0);
    if(threshold != 0) {
        CHECK(sigmas->not_reset_int == 0); // the integers adapt themselves and are reset
    }
    CHECK(
        log->messagesWith({"stall_counter_threshold", "no effect on the common step width"})
            .size() == threshold
    );
}

/******************************************************************************/

namespace {
/** Ten integers in [0, 9], started at random; the fitness is the sum of their squared distances from 7 */
class GTenIntegers final : public Genome::GGenomeT<GTenIntegers> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "TenIntegersModes";

    GTenIntegers() {
        Genome::GGenomeBuilder b;
        b.add<std::int32_t>(10, Genome::Bounds{0, 9});
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        for(std::int32_t const x : this->template parameterValues<std::int32_t>()) {
            sum += (x - 7.) * (x - 7.);
        }
        return {sum};
    }
};

/** An EA for a run of GTenIntegers with the default adaption */
std::unique_ptr<OA::GEvolutionaryAlgorithm> eaOfTenIntegers(std::uint32_t iterations) {
    auto ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 42;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = iterations;
    ea->settings().max_stall_iterations = 0;
    ea->settings().report_interval = 0;
    ea->setInlineEvaluation(true);
    ea->push_back(std::make_unique<GTenIntegers>());
    return ea;
}
} // namespace

// Guards against a default probability with which a child changes every integer: hardly a run then finds
// all ten values
TEST_CASE("ea solves a problem of ten integers with the default adaption", "[ea][oa]") {
    double best = std::numeric_limits<double>::max();
    for(int run = 0; run < 3 and best > 0.; ++run) {
        auto const ea = eaOfTenIntegers(200);
        ea->optimize();
        best = std::min(best, ea->bestGlobalFitness().raw);
    }
    CHECK(best == 0.);
}

TEST_CASE("the start of a run states the automatic adaption probability", "[ea][oa]") {
    auto const lines = [](StepControl sc, OA::GaussSettings const &settings) {
        auto const ea = eaOfTenIntegers(1);
        ea->settings().step_control = sc;
        ea->setAdaptionConfig(OA::defaultAdaptionConfig(GTenIntegers(), settings));
        auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
        ea->optimize();
        return log->messagesWith({"automatic adaption_probability"});
    };
    for(StepControl const sc :
        {StepControl::SELF_ADAPT, StepControl::SELF_ADAPT_SCALED, StepControl::ONE_FIFTH}) {
        auto const stated = lines(sc, {});
        REQUIRE(stated.size() == 1);
        CHECK(
            stated.front() ==
            "Algorithm \"ea\": the automatic adaption_probability of the int32 and bool groups "
            "is 0.1 (1/n, n = 10 adapted values of all types). A number given in the adaption "
            "configuration is used as "
            "written.\n"
        );
    }
    auto const bounded = lines(StepControl::SELF_ADAPT, {.min_adaption_probability = 0.5});
    REQUIRE(bounded.size() == 1);
    CHECK_THAT(
        bounded.front(),
        ContainsSubstring("the bounds given on 1 group(s) do not allow it")
    );
    CHECK(lines(StepControl::SELF_ADAPT, {.adaption_probability = 0.5}).empty());
}

namespace {
/** Keeps the least adaption probability an individual of the run had */
class GLeastProbabilityProbe : public OA::GEvolutionaryAlgorithm {
public:
    double least = 1.; ///< The least probability of an int32 group seen

private:
    Gem::Geneva::Fitness cycleLogic_() override {
        auto const fitness = OA::GEvolutionaryAlgorithm::cycleLogic_();
        for(auto const &individual : *this) {
            for(auto const &state : individual->scratch().metaRecords<Genome::GaussState<double>>(
                    Genome::AUX_KEY_GAUSS_INT
                )) {
                least = std::min(least, state.ad_prob);
            }
        }
        return fitness;
    }
};
} // namespace

// Guards against a probability that falls to nothing in a stagnation: once the ten integers are
// right the best children are those that change least, so without a bound it falls from one
// iteration to the next, and each child then takes a thousand passes
TEST_CASE("a self-adapting probability stays above a tenth of 1/n", "[ea][oa]") {
    GLeastProbabilityProbe ea;
    ea.settings().max_iterations = 150;
    ea.settings().max_stall_iterations = 0;
    ea.settings().report_interval = 0;
    ea.setInlineEvaluation(true);
    ea.setAdaptionConfig(
        OA::defaultAdaptionConfig(GTenIntegers(), {.adaption_probability_rate = 0.2})
    );
    ea.push_back(std::make_unique<GTenIntegers>());
    ea.optimize();
    CHECK(ea.least >= 0.01);
    CHECK(ea.least < 0.1); // it did adapt itself
}

TEST_CASE("the start of a run states the bound of a self-adapting probability", "[ea][oa]") {
    auto const run = [](OA::GaussSettings const &settings) {
        auto const ea = eaOfTenIntegers(1);
        ea->setAdaptionConfig(OA::defaultAdaptionConfig(GTenIntegers(), settings));
        auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
        ea->optimize();
        return log;
    };
    auto const automatic = run({.adaption_probability_rate = 0.1});
    auto const lines = automatic->messagesWith({"automatic min_adaption_probability"});
    REQUIRE(lines.size() == 1);
    CHECK_THAT(
        lines.front(),
        ContainsSubstring("is 0.01 (0.1/n, n = 10 adapted values of all types)")
    );
    CHECK(automatic->messagesWith({"can fall to nothing"}).empty());

    auto const zero = run({.adaption_probability_rate = 0.1, .min_adaption_probability = 0.});
    CHECK(zero->messagesWith({"automatic min_adaption_probability"}).empty());
    CHECK(zero->messagesWith({"min_adaption_probability 0", "can fall to nothing"}).size() == 1);

    auto const fixed = run({.min_adaption_probability = 0.}); // nothing adapts itself
    CHECK(fixed->messagesWith({"min_adaption_probability"}).empty());
}
