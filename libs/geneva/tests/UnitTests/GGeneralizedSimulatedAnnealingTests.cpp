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
 * by sampling, not via per-parameter adaptors).
 */

#include <catch2/catch_approx.hpp>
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
#include <utility>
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
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name =
        Gem::Common::templateClassName<"GRastriginGSAT", N_DIM>();

    GRastriginGSAT() {
        Genome::GGenomeBuilder b;
        b.add<double>(N_DIM, Genome::Bounds{-5.12, 5.12})
            .init(3.0); // structure only; GSA needs no adaptor
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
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
        auto const pop = std::make_unique<OA::GGeneralizedSimulatedAnnealing>();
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

TEST_CASE(
    "Generalized Simulated Annealing runs as classical annealing at qv 1 and qa 1",
    "[oa][gsa-short]"
) {
    // The limits q_v = q_a = 1 are accepted by a run, which runs the iterations it was given and
    // searches: the four chains bring the 5-dim sphere from its start f = 45 below BAR. Best of
    // three with early out.
    constexpr std::uint32_t ITER = 100;
    constexpr double BAR = 10.;
    auto const run = [] {
        auto const pop = std::make_unique<OA::GGeneralizedSimulatedAnnealing>();
        pop->settings().qv = 1.;
        pop->settings().qa = 1.;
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
    for(int rerun = 1; rerun < 3 && f >= BAR; ++rerun) {
        f = (std::min)(f, run());
    }
    INFO("best-of-3 sphere f=" << f);
    CHECK(f < BAR);
}

/******************************************************************************/

TEST_CASE("Generalized Simulated Annealing optimizes a 5-dim flat sphere", "[gsa]") {
    // Convergence quality: the full budget brings the sphere from the f = 5 * 9 = 45 start below
    // 0.01. A red means that the annealing no longer refines near the optimum. Best of three runs
    // with early out, as the search is stochastic.
    auto const run = [] {
        auto const pop = std::make_unique<OA::GGeneralizedSimulatedAnnealing>();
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
        auto const pop = std::make_unique<OA::GGeneralizedSimulatedAnnealing>();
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
        auto const pop = std::make_unique<OA::GGeneralizedSimulatedAnnealing>();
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
    // A generous budget (24 chains x 12000 steps) is needed for this multimodal landscape; with a
    // third of it the achieved value clusters at the bound. Soft bound: the 3.0 start sits at
    // f ~ 5*(9 - 10*cos(6pi)) + 50 = 50 (a high local plateau); a good run should drop well into
    // the low-lying basins, escaping the lattice of local minima. One full run:
    auto const run = [] {
        auto const pop = std::make_unique<OA::GGeneralizedSimulatedAnnealing>();
        pop->settings().n_chains = 24;
        pop->settings().max_iterations = 12000;
        pop->settings().max_stall_iterations = 0; // run the full budget
        pop->settings().reannealing_threshold =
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
    // Best-of-3 with early-out (a good first run does exactly one optimization) keeps the 10.0
    // bound and drives the chance of a miss to about 1e-6; an annealing that cannot reach a good
    // basin fails all three.
    double f = run();
    for(int rerun = 1; rerun < 3 && f >= 10.0; ++rerun) {
        f = (std::min)(f, run());
    }
    INFO("best-of-3 Rastrigin f=" << f);
    CHECK(f < 10.0);
}

/******************************************************************************/

TEST_CASE("Generalized Simulated Annealing parameter validation", "[oa][gsa-short]") {
    // checkSettings() accepts values inside every range, the limits q_v = q_a = 1 included, and refuses
    // each value outside, naming the key -- a cooling timescale below 1 as well, which is not clamped
    // to the strict schedule; the cooling schedule and its factor alpha as well. A red means that a
    // value which does not fit reaches a run, or that a fitting one is refused.
    using Catch::Matchers::ContainsSubstring;
    auto gsa = std::make_unique<OA::GGeneralizedSimulatedAnnealing>();
    CHECK_NOTHROW(gsa->checkSettings()); // the defaults
    gsa->settings().n_chains = 4;
    gsa->settings().qv = 2.0;
    gsa->settings().qa = -3.0;
    gsa->settings().t0 = 5.0;
    gsa->settings().reannealing_threshold = 50;
    gsa->settings().cooling_timescale = 250.;
    CHECK_NOTHROW(gsa->checkSettings());
    gsa->settings().qv = 1.0; // the limits of classical simulated annealing
    gsa->settings().qa = 1.0;
    gsa->settings().cooling = OA::CoolingSchedule::GEOMETRIC;
    gsa->settings().alpha = 0.5;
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
    refused([](auto &s) { s.qv = 0.5; }, "qv is 0.5; it must lie in [1, 3[");
    refused([](auto &s) { s.qv = 3.0; }, "qv is 3; it must lie in [1, 3[");
    refused([](auto &s) { s.t0 = -1.0; }, "t0 is -1; it must be >= 0");
    refused([](auto &s) { s.alpha = 0.; }, "alpha is 0; it must lie in ]0, 1[");
    refused([](auto &s) { s.alpha = 1.; }, "alpha is 1; it must lie in ]0, 1[");
    refused(
        [](auto &s) { s.cooling = static_cast<OA::CoolingSchedule>(7); },
        "cooling is <invalid value 7>; it is one of TSALLIS or GEOMETRIC"
    );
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
            auto personality = std::make_unique<OA::GPositionPersonalityTraits>();
            personality->setPopulationPosition(i);
            this->population().at(i)->setPersonality(std::move(personality));
        }
    }

    /** @brief Moves slot pos to the internal value x and gives it the result energy, under mode */
    void place(
        std::size_t pos,
        double x,
        double energy,
        Gem::Geneva::MaxMode mode = Gem::Geneva::MaxMode::MINIMIZE
    ) {
        this->population().at(pos)->settings().max_mode = mode;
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
    // The infinity of the worst side; that of the best side is an evaluation error.
    using Gem::Geneva::MaxMode;
    double const inf = std::numeric_limits<double>::infinity();
    for(auto const &[mode, energy] :
        {std::pair{MaxMode::MINIMIZE, inf}, std::pair{MaxMode::MAXIMIZE, -inf}}) {
        GSteppedGSA gsa;
        gsa.place(OA::GSA_CURRENT, 0.25, energy, mode);
        gsa.place(OA::GSA_PROPOSAL, 0.5, energy, mode);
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

namespace Gem::Geneva::OptimizationAlgorithms {
/**
 * The tests' access to the formulas of GGeneralizedSimulatedAnnealing: the schedule, the jumps and the
 * acceptance at a given start temperature, without a run.
 */
struct GGeneralizedSimulatedAnnealingTestAccess {
    /** Gives @p gsa the start temperature @p t0 and @p n_fp floating point parameters, as init() does */
    static void prepare(GGeneralizedSimulatedAnnealing &gsa, double t0, std::size_t n_fp) {
        gsa.t0_effective_ = t0;
        gsa.n_fp_parms_ = n_fp;
    }
    /** @return The visiting temperature of @p gsa at step @p t */
    static double visitingTemperature(GGeneralizedSimulatedAnnealing const &gsa, std::uint32_t t) {
        return gsa.visitingTemperature(t);
    }
    /** @return The cooling clock of chain @p c of @p gsa */
    static std::uint32_t chainStep(GGeneralizedSimulatedAnnealing const &gsa, std::size_t c) {
        return gsa.chain_step_.at(c);
    }
    /** @return One visiting jump of @p gsa at the visiting temperature @p tqv */
    static std::vector<double> visitingJump(GGeneralizedSimulatedAnnealing &gsa, double tqv) {
        return gsa.drawVisitingJump(tqv);
    }
    /** @return The probability with which @p gsa accepts an uphill move */
    static double
    acceptanceProbability(GGeneralizedSimulatedAnnealing const &gsa, double delta_e, double tqa) {
        return gsa.acceptanceProbability(delta_e, tqa);
    }
};
} /* namespace Gem::Geneva::OptimizationAlgorithms */

namespace {
using GSAAccess = OA::GGeneralizedSimulatedAnnealingTestAccess;
} // namespace

TEST_CASE("Generalized Simulated Annealing cools logarithmically at qv 1", "[oa][gsa-short]") {
    // At q_v = 1 the schedule is the limit of the power law, T(1) ln 2 / ln(1 + t_eff), with the
    // stretched clock as at every q_v; a q_v close to 1 gives nearly the same. Guards against the
    // quotient of the power law, 0 / 0 at q_v = 1, reaching a run as NaN.
    constexpr double T0 = 2.;
    OA::GGeneralizedSimulatedAnnealing gsa;
    GSAAccess::prepare(gsa, T0, 1);
    for(double const timescale : {1., 3.}) {
        gsa.settings().cooling_timescale = timescale;
        for(std::uint32_t const t : {1U, 2U, 10U, 1000U}) {
            double const t_eff = 1. + ((static_cast<double>(t) - 1.) / timescale);
            INFO("timescale " << timescale << " step " << t);
            gsa.settings().qv = 1.;
            double const limit = GSAAccess::visitingTemperature(gsa, t);
            CHECK(limit == Catch::Approx(T0 * std::numbers::ln2 / std::log(1. + t_eff)));
            gsa.settings().qv = 1. + 1.e-9;
            CHECK(GSAAccess::visitingTemperature(gsa, t) == Catch::Approx(limit).epsilon(1.e-6));
            // q_v = 2 is the 1/t schedule of fast annealing
            gsa.settings().qv = 2.;
            CHECK(GSAAccess::visitingTemperature(gsa, t) == Catch::Approx(T0 / t_eff));
        }
    }
}

/******************************************************************************/

TEST_CASE("Generalized Simulated Annealing cools geometrically by alpha", "[oa][gsa-short]") {
    // The GEOMETRIC schedule is T(1) alpha^(t_eff - 1) on the stretched clock, whatever q_v. Guards
    // against the setting being ignored (the power law at every step but the first).
    constexpr double T0 = 2.;
    constexpr double ALPHA = 0.9;
    OA::GGeneralizedSimulatedAnnealing gsa;
    GSAAccess::prepare(gsa, T0, 1);
    gsa.settings().cooling = OA::CoolingSchedule::GEOMETRIC;
    gsa.settings().alpha = ALPHA;
    for(double const qv : {1., 2.62}) {
        gsa.settings().qv = qv;
        for(double const timescale : {1., 3.}) {
            gsa.settings().cooling_timescale = timescale;
            for(std::uint32_t const t : {1U, 2U, 10U, 100U}) {
                double const t_eff = 1. + ((static_cast<double>(t) - 1.) / timescale);
                INFO("q_v " << qv << " timescale " << timescale << " step " << t);
                CHECK(
                    GSAAccess::visitingTemperature(gsa, t) ==
                    Catch::Approx(T0 * std::pow(ALPHA, t_eff - 1.))
                );
            }
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "Generalized Simulated Annealing restarts the geometric schedule of a reannealed chain",
    "[oa][gsa-short]"
) {
    // A chain that does not improve for reannealing_threshold steps goes back to step 1, so the
    // GEOMETRIC schedule restarts at T(1), as the Tsallis schedule does.
    GSteppedGSA gsa;
    gsa.settings().cooling = OA::CoolingSchedule::GEOMETRIC;
    gsa.settings().reannealing_threshold = 1;
    GSAAccess::prepare(gsa, 1., 1);
    gsa.place(OA::GSA_CURRENT, 0.25, 0.);
    gsa.place(OA::GSA_PROPOSAL, 0.5, 0.);
    gsa.applyAcceptance(); // the first energy improves on the chain's best: the clock advances
    CHECK(GSAAccess::chainStep(gsa, 0) == 2);
    CHECK(GSAAccess::visitingTemperature(gsa, 2) < 1.);
    gsa.place(OA::GSA_PROPOSAL, 0.5, 0.);
    gsa.applyAcceptance(); // no improvement: the chain reanneals
    CHECK(GSAAccess::chainStep(gsa, 0) == 1);
    CHECK(GSAAccess::visitingTemperature(gsa, 1) == 1.);
}

/******************************************************************************/

TEST_CASE("Generalized Simulated Annealing accepts by Metropolis at qa 1", "[oa][gsa-short]") {
    // At q_a = 1 an uphill move is accepted with exp(-Delta E / T), the limit of the generalized rule;
    // a q_a close to 1 on either side gives nearly the same. Guards against the generalized rule at
    // q_a = 1 accepting every uphill move (its bracket is 1 there, its exponent infinite).
    OA::GGeneralizedSimulatedAnnealing gsa;
    constexpr std::array<std::pair<double, double>, 4> MOVES{
        {{1., 1.}, {2., 0.5}, {0.01, 3.}, {50., 1.}}
    };
    for(auto const &[delta_e, tqa] : MOVES) {
        INFO("Delta E " << delta_e << " T " << tqa);
        gsa.settings().qa = 1.;
        double const metropolis = std::exp(-delta_e / tqa);
        CHECK(GSAAccess::acceptanceProbability(gsa, delta_e, tqa) == Catch::Approx(metropolis));
        for(double const qa : {1. - 1.e-9, 1. + 1.e-9}) {
            gsa.settings().qa = qa;
            CHECK(
                GSAAccess::acceptanceProbability(gsa, delta_e, tqa) ==
                Catch::Approx(metropolis).epsilon(1.e-6).margin(1.e-12)
            );
        }
    }
}

/******************************************************************************/

TEST_CASE("Generalized Simulated Annealing jumps by a Gaussian at qv 1", "[oa][gsa-short]") {
    // At q_v = 1 a jump at visiting temperature 1 is a standard Gaussian: variance 1 (20000 draws: a
    // standard error of 0.01) and no draw beyond 6.5 (chance about 2e-6 for all of them together). At
    // the default q_v the heavy tail reaches beyond 6.5 in a few per cent of the draws.
    constexpr std::size_t N_DRAWS = 20000;
    constexpr double FAR = 6.5;
    OA::GGeneralizedSimulatedAnnealing gsa;
    GSAAccess::prepare(gsa, 1., 1);
    auto const draw = [&gsa] {
        double sum_sq = 0.;
        double largest = 0.;
        for(std::size_t i = 0; i < N_DRAWS; ++i) {
            double const dx = GSAAccess::visitingJump(gsa, 1.).at(0);
            sum_sq += dx * dx;
            largest = (std::max)(largest, std::fabs(dx));
        }
        return std::pair{sum_sq / static_cast<double>(N_DRAWS), largest};
    };
    gsa.settings().qv = 1.;
    auto const [variance, largest] = draw();
    INFO("q_v 1: variance " << variance << " largest " << largest);
    CHECK(variance > 0.95);
    CHECK(variance < 1.05);
    CHECK(largest < FAR);
    gsa.settings().qv = OA::GGeneralizedSimulatedAnnealingSettings{}.qv;
    CHECK(draw().second > FAR);
}
