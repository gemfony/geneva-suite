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
 * What the conjugate gradient descent reports as its best, for steepest descent, the conjugate
 * directions of Polak and Ribiere and L-BFGS, each with forward and with central differences: every
 * point it evaluates counts, also the trials of its line searches, whose value the starting point need
 * not reach again on a function with noise, and those of an iteration that breaks off. The archive, the
 * best known fitness, a checkpoint and the quality threshold agree on it, no point takes two places in
 * the archive, and the path of the descent is the recorded one. A red means that a run loses the best
 * point it evaluated, or that the bookkeeping changes the descent. The last cases ask the same of the
 * trials of Nelder-Mead, which count in the iteration they are evaluated in.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <tuple>
#include <vector>

#include "common/GReflectiveInterfaceT.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GNelderMead.hpp"

using namespace Gem::Geneva;

namespace {

using point_type = std::vector<double>;

/// What is added to the value of a point when it is evaluated for the first, second, ... time
constexpr std::array NOISE{0., 0.3, 0.1, 0.2};
/// The curvatures of the function
constexpr std::array CURVATURES{1., 10., 3.};
constexpr double WORST = std::numeric_limits<double>::max();

// The state is global: the algorithm evaluates clones of the function, which no test can reach.
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
bool noisy = false;                      ///< Whether NOISE is added
std::size_t fail_from = 0;               ///< The evaluation from which on all fail (0: none)
std::size_t n_evaluated = 0;             ///< The evaluations so far
double coordinate_sum = 0.;              ///< The weighted sum of the coordinates of all points
double best_evaluated = WORST;           ///< The lowest value handed out so far
std::map<point_type, std::size_t> times; ///< How often each point was evaluated
std::vector<std::array<double, 2>>
    known_bests; ///< After each iteration: of the archive, the record
std::vector<std::array<double, 2>> iteration_bests; ///< The same for the iteration alone
std::mutex state_mutex;                             ///< Guards the state above
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

/** A quadratic function of three parameters that keeps count of what it hands out */
class GCountedFunction : public Genome::GGenomeT<GCountedFunction> {
public:
    using genome_only = void; // no members beside the genome
    static constexpr std::string_view class_name = "GCountedFunction";

    GCountedFunction() {
        Genome::GGenomeBuilder b;
        for(const double x : {8., 1., -5.}) {
            b.add<double>(Genome::Bounds{-10., 10.}).init(x);
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        double value = 0.;
        for(std::size_t i = 0; i < x.size(); ++i) {
            value += 0.5 * CURVATURES.at(i) * x[i] * x[i];
        }
        std::scoped_lock const lock(state_mutex);
        for(std::size_t i = 0; i < x.size(); ++i) {
            coordinate_sum += static_cast<double>(i + 1) * x[i];
        }
        if(++n_evaluated >= fail_from and fail_from != 0) {
            return {std::numeric_limits<double>::quiet_NaN()};
        }
        value += noisy ? NOISE.at(times[x]++ % NOISE.size()) : 0.;
        best_evaluated = std::min(best_evaluated, value);
        return {value};
    }
};

/// Registers GCountedFunction for checkpoints
bool const g_counted_function_registrant =
    Gem::Weft::registerArchivable<GCountedFunction>(GCountedFunction::class_name);

/** @brief The best value in an algorithm's archive @param algorithm The algorithm @return It */
double archivedBest(OA::GOptimizationAlgorithmBase const &algorithm) {
    double best = WORST;
    algorithm.visitBestGlobalIndividuals([&best](Genome::GGenome const &ind) {
        best = std::min(best, ind.rawFitness(0));
        return true;
    });
    return best;
}

/** @brief The best value in an algorithm's archive of the iteration @param algorithm It @return It */
double iterationArchiveBest(OA::GOptimizationAlgorithmBase const &algorithm) {
    double best = WORST;
    algorithm.visitBestIterationIndividuals([&best](Genome::GGenome const &ind) {
        best = std::min(best, ind.rawFitness(0));
        return true;
    });
    return best;
}

/** Notes after every iteration what the archive and the record of the run hold as the best */
class GBestsRecorder final
  : public Gem::Common::GReflectiveInterfaceT<GBestsRecorder, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief The recorder holds no configuration @return An empty list */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GBestsRecorder";

private:
    void observe_(InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when == InfoMode::ITERATION) {
            known_bests.push_back({archivedBest(algorithm), algorithm.bestGlobalFitness().raw});
            iteration_bests.push_back(
                {iterationArchiveBest(algorithm), algorithm.bestIterationFitness().raw}
            );
        }
    }
};

/// Registers GBestsRecorder, since a checkpoint holds the monitors of its algorithm
bool const g_bests_recorder_registrant =
    Gem::Weft::registerArchivable<GBestsRecorder>(GBestsRecorder::class_name);

/** One way to descend */
struct Descent {
    OA::DirectionRule method;
    bool central;
};

/** @brief Every way to descend that the cases run @return A generator of them */
auto everyDescent() {
    using gm = OA::DirectionRule;
    return GENERATE(
        Descent{gm::STEEPEST_DESCENT, false},
        Descent{gm::STEEPEST_DESCENT, true},
        Descent{gm::CONJUGATE_PR_PLUS, false},
        Descent{gm::CONJUGATE_PR_PLUS, true},
        Descent{gm::LBFGS, false},
        Descent{gm::LBFGS, true}
    );
}

/**
 * @brief Sets the counts of the function to zero
 * @param with_noise Whether the function carries noise
 */
void resetCounts(bool with_noise) {
    noisy = with_noise;
    fail_from = 0;
    n_evaluated = 0;
    coordinate_sum = 0.;
    best_evaluated = WORST;
    times.clear();
    known_bests.clear();
    iteration_bests.clear();
}

/**
 * @brief A descent that is ready to run, with the counts of the function at zero
 * @param descent The rule and the kind of difference @param iterations The iterations at most
 * @param with_noise Whether the function carries noise
 * @return The algorithm
 */
std::unique_ptr<OA::GConjugateGradientDescent>
descentOf(Descent const &descent, std::uint32_t iterations, bool with_noise) {
    resetCounts(with_noise);
    auto cgd = std::make_unique<OA::GConjugateGradientDescent>();
    cgd->settings().finite_step = 0.001; // the recorded paths were taken with it
    cgd->settings().direction_rule = descent.method;
    cgd->settings().central_differences = descent.central;
    cgd->settings().max_iterations = iterations;
    cgd->settings().max_stall_iterations = 0;
    cgd->settings().report_interval = 1; // a monitor is called in reported iterations only
    cgd->registerMonitor(std::make_shared<GBestsRecorder>());
    cgd->push_back(std::make_unique<GCountedFunction>());
    return cgd;
}

/**
 * @brief A simplex that is ready to run, with the counts of the function at zero
 * @param iterations The iterations at most @param with_noise Whether the function carries noise
 * @return The algorithm
 */
std::unique_ptr<OA::GNelderMead> simplexOf(std::uint32_t iterations, bool with_noise) {
    resetCounts(with_noise);
    auto nm = std::make_unique<OA::GNelderMead>();
    nm->settings().max_iterations = iterations;
    nm->settings().max_stall_iterations = 0;
    nm->settings().report_interval = 1;
    nm->registerMonitor(std::make_shared<GBestsRecorder>());
    nm->push_back(std::make_unique<GCountedFunction>());
    return nm;
}

} // namespace

/******************************************************************************/

TEST_CASE(
    "CGD takes its periodic restarts from the iterations of the attempt",
    "[oa][cgd][restart]"
) {
    // The direction begins anew with the gradient after as many iterations as there are parameters. An
    // attempt that begins with a later iteration takes the same path
    Descent const descent{.method = OA::DirectionRule::CONJUGATE_PR_PLUS, .central = false};
    auto const run_from = [&descent](std::uint32_t offset) {
        auto const cgd = descentOf(descent, offset + 12, false);
        cgd->optimize(offset);
        return std::tuple(cgd->iteration() - offset, n_evaluated, best_evaluated);
    };
    CHECK(run_from(1) == run_from(0));
}

/******************************************************************************/

TEST_CASE("the best CGD reports is the best it evaluated", "[oa][cgd][trials]") {
    // With noise the starting point has another value than the trial it moved to
    auto const descent = everyDescent();
    for(bool const with_noise : {false, true}) {
        CAPTURE(static_cast<int>(descent.method), descent.central, with_noise);
        auto const cgd = descentOf(descent, 6, with_noise);
        cgd->optimize();
        CHECK(cgd->getBestGlobalIndividual<GCountedFunction>()->rawFitness(0) == best_evaluated);
        CHECK(cgd->bestGlobalFitness().raw == best_evaluated);
        REQUIRE(known_bests.size() == 6);
        for(auto const &[archive, record] : known_bests) {
            CHECK(archive == record);
        }
        // The best of the iteration as an individual is as good as the fitness the run reports for it
        for(auto const &[archive, record] : iteration_bests) {
            CHECK(archive == record);
        }
    }
}

TEST_CASE("CGD hands on the best trial of an iteration that breaks off", "[oa][cgd][trials]") {
    // Every evaluation from a given one on fails, for each evaluation of the iterations 1 to 3: the
    // run ends early within a line search or in the difference quotients after it.
    auto const descent = everyDescent();
    auto const evaluations_of = [&](std::uint32_t iterations) {
        descentOf(descent, iterations, true)->optimize();
        return n_evaluated;
    };
    std::size_t const first = evaluations_of(1) + 1;
    std::size_t const last = evaluations_of(4);
    REQUIRE(last > first);
    for(std::size_t from = first; from <= last; ++from) {
        CAPTURE(static_cast<int>(descent.method), descent.central, from);
        auto const cgd = descentOf(descent, 10, true);
        fail_from = from;
        REQUIRE_NOTHROW(cgd->optimize());
        REQUIRE(cgd->earlyEnd().has_value());
        CHECK(cgd->getBestGlobalIndividual<GCountedFunction>()->rawFitness(0) == best_evaluated);
        // Its population holds it as well
        double best_held = WORST;
        for(auto const &ind : *cgd) {
            REQUIRE(ind->is_processed());
            CHECK(ind->scratch().empty());
            best_held = std::min(best_held, ind->rawFitness(0));
        }
        CHECK(best_held == best_evaluated);
    }
}

TEST_CASE("a point takes one place in the archive of CGD", "[oa][cgd][trials]") {
    // The accepted trial and the starting point that moved to it
    auto const descent = everyDescent();
    CAPTURE(static_cast<int>(descent.method), descent.central);
    auto const cgd = descentOf(descent, 5, false);
    cgd->settings().n_record_best_individuals = 40;
    cgd->optimize();
    std::set<point_type> points;
    auto const bests = cgd->getBestGlobalIndividuals<GCountedFunction>();
    REQUIRE(bests.size() == 40);
    for(auto const &ind : bests) {
        points.insert(ind->parameterValues<double>());
        CHECK(ind->scratch().empty());
    }
    CHECK(points.size() == bests.size());
}

TEST_CASE("a checkpoint and a resumed run of CGD hold the best trial", "[oa][cgd][trials]") {
    auto const descent = everyDescent();
    CAPTURE(static_cast<int>(descent.method), descent.central);
    auto const cgd = descentOf(descent, 3, true);
    std::filesystem::path const dir =
        Gem::Common::Testing::processScratchPath("cgd-trials-checkpoints");
    std::filesystem::remove_all(dir);
    cgd->settings().checkpoint_interval = 1000; // the first iteration and the final one
    cgd->settings().checkpoint_directory = dir.string();
    cgd->optimize();
    double const best = best_evaluated;

    OA::GConjugateGradientDescent resumed;
    for(auto const &entry : std::filesystem::directory_iterator(dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            resumed.loadCheckpoint(entry.path());
        }
    }
    std::filesystem::remove_all(dir);
    REQUIRE_FALSE(resumed.empty());
    CHECK(archivedBest(resumed) == best);
    CHECK(resumed.bestGlobalFitness().raw == best);
    resumed.settings().checkpoint_interval = 0;
    resumed.settings().max_iterations = 5;
    resumed.optimize(resumed.iteration() + 1);
    CHECK(archivedBest(resumed) == best_evaluated);
    CHECK(resumed.bestGlobalFitness().raw == best_evaluated);
}

TEST_CASE("a trial that reaches the quality threshold ends a run of CGD", "[oa][cgd][trials]") {
    auto const descent = everyDescent();
    CAPTURE(static_cast<int>(descent.method), descent.central);
    descentOf(descent, 2, true)->optimize();
    double const reached = best_evaluated; // by a trial; the point it led to has 0.3 more
    auto const cgd = descentOf(descent, 100, true);
    cgd->settings().quality_threshold = reached;
    cgd->optimize();
    CHECK(cgd->iteration() == 2);
}

TEST_CASE("what counts for the best does not change the path of CGD", "[oa][cgd][trials]") {
    // The evaluations of five iterations and the weighted sum of the coordinates of all points
    // evaluated in them, recorded with a descent that offered only its population to the archive
    struct Recorded {
        Descent descent;
        bool with_noise;
        std::size_t evaluations;
        double sum;
    };
    using gm = OA::DirectionRule;
    for(auto const &recorded : std::to_array<Recorded>(
            {{{gm::STEEPEST_DESCENT, false}, false, 46, 64.9120094215},
             {{gm::STEEPEST_DESCENT, false}, true, 50, 24.8501199877},
             {{gm::STEEPEST_DESCENT, true}, false, 61, 72.7459015381},
             {{gm::STEEPEST_DESCENT, true}, true, 61, 63.5024122195},
             {{gm::CONJUGATE_PR_PLUS, false}, false, 46, -27.4622149404},
             {{gm::CONJUGATE_PR_PLUS, false}, true, 50, 24.8501199877},
             {{gm::CONJUGATE_PR_PLUS, true}, false, 61, -27.7280525429},
             {{gm::CONJUGATE_PR_PLUS, true}, true, 61, -20.2750570718},
             {{gm::LBFGS, false}, false, 48, -7.3189503727},
             {{gm::LBFGS, false}, true, 50, 170.42724998},
             {{gm::LBFGS, true}, false, 61, -4.44492632156},
             {{gm::LBFGS, true}, true, 62, -19.9948254958}}
        )) {
        CAPTURE(
            static_cast<int>(recorded.descent.method),
            recorded.descent.central,
            recorded.with_noise
        );
        descentOf(recorded.descent, 5, recorded.with_noise)->optimize();
        CHECK(n_evaluated == recorded.evaluations);
        // Rounding may differ between compilers and processors
        CHECK(std::abs(coordinate_sum - recorded.sum) < 1e-5);
    }
}

TEST_CASE("a trial of Nelder-Mead counts in its own iteration", "[oa][nm][trials]") {
    constexpr std::uint32_t ITERATIONS = 20;
    simplexOf(ITERATIONS, false)->optimize();
    REQUIRE(known_bests.size() == ITERATIONS);
    for(auto const &[archive, record] : known_bests) {
        CHECK(archive == record);
    }
    // The threshold set to the best of an iteration ends the run in that iteration
    auto const bests = known_bests;
    for(std::uint32_t i = 1; i < ITERATIONS; ++i) {
        double const reached = bests[i][0]; // by the archive, which holds every trial
        if(reached == bests[i - 1][0]) {
            continue; // no better trial in this iteration
        }
        CAPTURE(i, reached);
        auto const nm = simplexOf(ITERATIONS + 5, false);
        nm->settings().quality_threshold = reached;
        nm->optimize();
        CHECK(nm->iteration() == i + 1);
    }
}

TEST_CASE("what counts for the best does not move the simplex of Nelder-Mead", "[oa][nm][trials]") {
    // As for the descent: the evaluations of 30 iterations without restarts and the weighted sum of
    // the coordinates, recorded with a simplex that counted its vertices only
    simplexOf(30, false)->optimize();
    CHECK(n_evaluated == 124);
    CHECK(std::abs(coordinate_sum - 104.080423891) < 1e-5);
}
