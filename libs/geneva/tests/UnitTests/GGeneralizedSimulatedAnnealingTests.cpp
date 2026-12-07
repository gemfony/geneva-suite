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
 * Convergence checks for the from-scratch Generalized (Dual) Simulated Annealing (GSA; Tsallis/Stariolo,
 * Xiang et al. 1997) algorithm on flat-genome individuals. GSA is an FP-only, archive-free global
 * optimizer that runs P independent Markov chains with a heavy-tailed Tsallis visiting distribution, a
 * generalized acceptance rule and a power-law cooling schedule. It needs no adaption config (it mutates
 * by sampling, not via per-parameter adaptors). This is distinct from the classic geometric-cooling
 * Metropolis GSimulatedAnnealing.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

#include "common/GTemplateClassName.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

#include "GSphereTestIndividual.hpp"

#include "GOptimizationAlgorithmBaseTestAccess.hpp"

using Gem::Tests::populationOf;

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::Tests::bestSphere;
using Gem::Geneva::Tests::GFlatSphereT;

namespace {

/******************************************************************************/
/**
 * A flat-genome Rastrigin individual: a configurable number of constrained doubles in [-5.12, 5.12),
 * started at 3.0. fitness = 10 n + sum_i ( x_i^2 - 10 cos(2 pi x_i) ). The global optimum is the origin
 * with f = 0; the landscape is highly multimodal (a regular lattice of local minima), so it stresses the
 * heavy-tailed visiting jumps and generalized acceptance that let GSA escape local optima.
 */
template <std::size_t N_DIM>
class GRastriginGSAT : public Genome::GGenomeT<GRastriginGSAT<N_DIM>> {
public:
    using genome_only =
        void; // b2: genome-only flat leaf -- opt into GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name =
        Gem::Common::templateClassName<"GRastriginGSAT", N_DIM>();

    GRastriginGSAT() {
        Genome::GGenomeBuilder b;
        b.add<double>(N_DIM, Genome::Bounds{-5.12, 5.12})
            .init(3.0); // structure only; GSA needs no adaptor
        this->setGenome(b.build());
    }

protected:
    std::vector<double> evaluate() override {
        auto const v = this->template parameterValues<double>();
        double s = 10. * static_cast<double>(v.size());
        for(double const x : v) {
            s += x * x - 10. * std::cos(2. * std::numbers::pi * x);
        }
        return {s};
    }
};

/** @brief Rastrigin value of the best individual, also asserting the constraints held. */
template <std::size_t N_DIM>
double bestRastrigin(const GRastriginGSAT<N_DIM> &best) {
    auto const v = best.template parameterValues<double>();
    double s = 10. * static_cast<double>(v.size());
    for(double const x : v) {
        s += x * x - 10. * std::cos(2. * std::numbers::pi * x);
        CHECK(x >= -5.12);
        CHECK(x < 5.12);
    }
    return s;
}

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE(
    "Generalized Simulated Annealing runs briefly and improves on its start before it halts",
    "[oa][gsa-short]"
) {
    // The short GSA check of the per-commit gate (the convergence cases below are [gsa], size XL):
    // four chains run exactly the iterations they were given (stalls do not end the run) and search.
    // The bar separates a search from blind sampling: 4 chains x 100 iterations draw 400 points, and
    // 400 uniform points of [-5, 5)^5 reach f < 0.5 in about 0.4 % of the runs. Measured over 40
    // single runs: median 0.02, largest 1.2, one in ten above 0.49. Best of five with early out.
    constexpr std::uint32_t ITER = 100;
    constexpr double BAR = 0.5;
    auto const run = [] {
        auto const pop = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
        pop->settings().n_chains = 4;
        pop->settings().max_iterations = ITER;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 100000;
        pop->push_back(GFlatSphereT<5>().clone());
        pop->optimize();
        CHECK(pop->iteration() == ITER);
        auto best = pop->getBestGlobalIndividual<GFlatSphereT<5>>();
        REQUIRE(best);
        return bestSphere(*best);
    };
    double f = run();
    for(int rerun = 1; rerun < 5 && f >= BAR; ++rerun) {
        f = (std::min)(f, run());
    }
    INFO("best-of-5 sphere f=" << f);
    CHECK(f < BAR);
}

/******************************************************************************/

TEST_CASE("Generalized Simulated Annealing optimizes a 5-dim flat sphere", "[gsa]") {
    // Convergence quality: the full budget brings the sphere from the f = 5 * 9 = 45 start below
    // 0.01. A red means that the annealing no longer refines near the optimum. Best of three runs
    // with early out, as the search is stochastic.
    auto const run = [] {
        auto const pop = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
        pop->settings().n_chains = 8;
        pop->settings().max_iterations = 3000;
        pop->settings().max_stall_iterations = 0; // run the full budget
        pop->settings().report_interval = 100000;
        pop->push_back(GFlatSphereT<5>().clone());
        pop->optimize();
        auto best = pop->getBestGlobalIndividual<GFlatSphereT<5>>();
        REQUIRE(best);
        return bestSphere(*best);
    };
    double f = run();
    for(int rerun = 1; rerun < 3 && f >= 1.e-2; ++rerun) {
        f = (std::min)(f, run());
    }
    INFO("best-of-3 sphere f=" << f);
    CHECK(f < 1.e-2);
}

/******************************************************************************/

TEST_CASE("Generalized Simulated Annealing optimizes a 10-dim flat sphere", "[gsa]") {
    // Convergence quality in ten dimensions: from the f = 10 * 9 = 90 start below 5. Archive-free
    // annealing keeps a heavy tail (median near 0.1, single runs up to about 2), so the bar has a
    // margin and the best of three runs with early out counts. A red means that the chains no longer
    // reach the basin of the optimum.
    auto const run = [] {
        auto const pop = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
        pop->settings().n_chains = 10;
        pop->settings().max_iterations = 4000;
        pop->settings().max_stall_iterations = 0; // run the full budget
        pop->settings().report_interval = 100000;
        pop->push_back(GFlatSphereT<10>().clone());
        pop->optimize();
        auto best = pop->getBestGlobalIndividual<GFlatSphereT<10>>();
        REQUIRE(best);
        return bestSphere(*best);
    };
    double f = run();
    for(int rerun = 1; rerun < 3 && f >= 5.0; ++rerun) {
        f = (std::min)(f, run());
    }
    INFO("best-of-3 sphere f=" << f);
    CHECK(f < 5.0);
}

/******************************************************************************/

TEST_CASE("Generalized Simulated Annealing: cooling timescale rescues a high-dim run", "[gsa]") {
    // On a high-dimensional sphere the strict Tsallis schedule (timescale 1) cools so fast that the
    // chains freeze within the first ~100 steps, long before they can refine all coordinates. Stretching
    // the schedule with a larger cooling timescale keeps the jumps useful across the whole budget. This
    // test pins that the stretched schedule converges where the strict one stalls.
    constexpr std::size_t N = 25;
    constexpr std::uint32_t ITER = 8000;

    auto const run = [](double timescale) {
        auto const pop = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
        pop->settings().n_chains = 16;
        pop->settings().cooling_timescale = timescale;
        pop->settings().max_iterations = ITER;
        pop->settings().max_stall_iterations = 0; // run the full budget
        pop->settings().report_interval = 100000;
        pop->push_back(GFlatSphereT<N>().clone());
        pop->optimize();
        return bestSphere(*pop->getBestGlobalIndividual<GFlatSphereT<N>>());
    };

    // Best of three stretched runs (early out once below 5) against the median of three strict ones:
    // the comparison holds for the schedules, not for one pair of runs.
    double stretched = run(300.);
    for(int rerun = 1; rerun < 3 && stretched >= 5.0; ++rerun) {
        stretched = (std::min)(stretched, run(300.));
    }
    std::array<double, 3> strict{run(1.0), run(1.0), run(1.0)};
    std::ranges::sort(strict);
    INFO("best-of-3 stretched f=" << stretched << "  median strict f=" << strict[1]);

    CHECK(stretched < 5.0);       // the stretched schedule converges deep (start f = 25 * 9 = 225)
    CHECK(stretched < strict[1]); // and beats the prematurely frozen strict schedule
}

/******************************************************************************/

TEST_CASE(
    "Generalized Simulated Annealing reaches a good value on a multimodal Rastrigin",
    "[gsa]"
) {
    // A generous budget (24 chains x 12000 steps) is needed for this multimodal landscape: with the
    // earlier 12 x 4000 the achieved value clustered right at the bound and the < 10.0 check flaked ~50%.
    // Soft bound: the 3.0 start sits at f ~ 5*(9 - 10*cos(6pi)) + 50 = 50 (a high local plateau); a good
    // run should drop well into the low-lying basins, escaping the lattice of local minima. One full run:
    auto const run = [] {
        auto const pop = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
        pop->settings().n_chains = 24;
        pop->settings().max_iterations = 12000;
        pop->settings().max_stall_iterations = 0; // run the full budget
        pop->settings().reannealing_steps =
            400; // periodically re-open the cooling clock to escape local optima
        pop->settings().report_interval = 100000;
        pop->push_back(GRastriginGSAT<5>().clone());
        pop->optimize();
        auto best = pop->getBestGlobalIndividual<GRastriginGSAT<5>>();
        REQUIRE(best);
        return bestRastrigin<5>(*best);
    };
    // Achieved fitness is quantized on the Rastrigin lattice (steps of ~0.995); at this budget the
    // distribution is median ~3 / max ~6, but a rare unlucky run stays trapped one lattice level too high
    // and crosses the 10.0 bound (measured single-run P(f >= 10) ~1%; worst of 75 direct runs was 9.95).
    // Best-of-3 with early-out (a good first run does exactly one optimization) keeps the author's soft
    // 10.0 "reaches a good value" bound while driving the seed flake to ~1e-6 -- an EA/SA that could NOT
    // reach a good basin would fail all three. Mirrors the best-of-seeds guards used elsewhere.
    double f = run();
    for(int rerun = 1; rerun < 3 && f >= 10.0; ++rerun) {
        f = (std::min)(f, run());
    }
    INFO("best-of-3 Rastrigin f=" << f);
    CHECK(f < 10.0);
}

/******************************************************************************/

TEST_CASE("Generalized Simulated Annealing parameter validation", "[oa][gsa-short]") {
    // checkSettings() accepts values inside every range and refuses each value outside, naming the
    // key -- a cooling timescale below 1 as well, which is not clamped to the strict schedule. A red
    // means that a value which does not fit reaches a run, or that a fitting one is refused.
    using Catch::Matchers::ContainsSubstring;
    auto gsa = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
    CHECK_NOTHROW(gsa->checkSettings()); // the defaults
    gsa->settings().n_chains = 4;
    gsa->settings().qv = 2.0;
    gsa->settings().qa = -3.0;
    gsa->settings().t0 = 5.0;
    gsa->settings().reannealing_steps = 50;
    gsa->settings().cooling_timescale = 250.;
    CHECK_NOTHROW(gsa->checkSettings());

    const auto refused = [&gsa](auto change, std::string const &what) {
        const auto kept = gsa->settings();
        change(gsa->settings());
        CHECK_THROWS_WITH(gsa->checkSettings(), ContainsSubstring(what));
        gsa->settings() = kept;
        CHECK_NOTHROW(gsa->checkSettings());
    };
    refused([](auto &s) { s.cooling_timescale = 0.1; }, "cooling_timescale is 0.1");
    refused([](auto &s) { s.n_chains = 0; }, "n_chains is 0; it must be at least 1");
    refused([](auto &s) { s.qv = 1.0; }, "qv is 1; it must lie in ]1, 3[");
    refused([](auto &s) { s.qv = 3.0; }, "qv is 3; it must lie in ]1, 3[");
    refused([](auto &s) { s.qa = 1.0; }, "qa is 1; it must not be 1");
    refused([](auto &s) { s.t0 = -1.0; }, "t0 is -1; it must be >= 0");
}

/******************************************************************************/

namespace {
/** @brief Opens the acceptance step of one chain, laid out by a run of one iteration. */
class GSteppedGSA : public OA::GGeneralizedSimulatedAnnealing {
public:
    using OA::GGeneralizedSimulatedAnnealing::applyAcceptance;

    GSteppedGSA() {
        this->settings().n_chains = 1;
        this->settings().max_iterations = 1;
        this->settings().report_interval = 0;
        this->push_back(GFlatSphereT<1>().clone());
        this->optimize();
        // The end of a run takes the personalities away; an accepted proposal records its position in one
        for(std::size_t i = 0; i < this->size(); ++i) {
            auto const personality = std::make_shared<OA::GPositionPersonalityTraits>();
            personality->setPopulationPosition(i);
            this->population().at(i)->setPersonality(personality);
        }
    }

    /** @brief Moves slot pos to the internal value x and gives it the result energy */
    void place(std::size_t pos, double x, double energy) {
        this->population().at(pos)->setInternalFpValues(
            std::vector<double>{x},
            Gem::Geneva::ActivityMode::ADAPTED
        );
        this->population().at(pos)->process([energy](const Genome::GGenome &) {
            return std::vector<double>{energy};
        });
    }
};
} // namespace

TEST_CASE("Generalized Simulated Annealing accepts a proposal that ties at infinity", "[oa]") {
    // A proposal as good as the current point is always accepted (Delta E <= 0). Guards against the
    // difference of two equal infinities, NaN, failing that test and the uphill draw as well.
    for(double const energy :
        {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()}) {
        GSteppedGSA gsa;
        gsa.place(OA::GSA_CURRENT, 0.25, energy);
        gsa.place(OA::GSA_PROPOSAL, 0.5, energy);
        auto const proposal = populationOf(gsa)
                                  .at(OA::GSA_PROPOSAL)
                                  ->internalFpValues(Gem::Geneva::ActivityMode::ADAPTED);
        gsa.applyAcceptance();
        CHECK(
            populationOf(gsa)
                .at(OA::GSA_CURRENT)
                ->internalFpValues(Gem::Geneva::ActivityMode::ADAPTED) == proposal
        );
    }
}

/******************************************************************************/
