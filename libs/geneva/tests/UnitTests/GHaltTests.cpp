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
 * Tests of the halt of an algorithm's run: every built-in criterion gives a Halt with its name, its kind and its
 * text, a chain keeps one for each algorithm, and a run resumed from a checkpoint has one of its own. The
 * criteria a program registers, with an algorithm or with GOptimizer: what they see, when they are asked, and
 * what their two actions end. A stop request holds for the whole process, so its cases are in
 * GFailedEvaluationExerciser.cpp.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "common/GHmsDuration.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;
using OA::HaltAction;
using OA::HaltKind;

namespace {

/** The squares of two doubles in [-5, 5), or the same value everywhere */
template <bool IS_FLAT>
class GHaltProblemT : public Genome::GGenomeT<GHaltProblemT<IS_FLAT>> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = IS_FLAT ? "HaltTestsPlain" : "HaltTestsSphere";

    GHaltProblemT() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->template parameterValues<double>();
        return {IS_FLAT ? 1. : (x[0] * x[0]) + (x[1] * x[1])};
    }
};
using GSphere = GHaltProblemT<false>;
using GPlain = GHaltProblemT<true>;

/** Notes whether an algorithm had a halt while its run went on */
class GHaltWatcher final
  : public Gem::Common::GReflectiveInterfaceT<GHaltWatcher, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "HaltTestsWatcher";

    int n_with = 0;    ///< The calls during the run that found a halt
    int n_without = 0; ///< Those that found none

private:
    void observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &alg) override {
        if(when != Gem::Geneva::InfoMode::END) {
            ++(alg.lastHalt() ? n_with : n_without);
        }
    }
};

/** @brief An algorithm without a limit but on iterations @param iterations It (0: none) */
template <typename algorithm_type>
std::shared_ptr<algorithm_type> quiet(std::uint32_t iterations) {
    auto alg = std::make_shared<algorithm_type>();
    alg->settings().max_iterations = iterations;
    alg->settings().max_stall_iterations = 0;
    alg->settings().report_interval = 0;
    alg->settings().emit_termination_reason = false;
    return alg;
}

/** @brief The name of a halt, empty if there is none @param halt It @return The name */
std::string nameOf(std::optional<OA::Halt> const &halt) {
    return halt ? halt->name : "";
}

/** @brief The final checkpoint in a directory @param directory It @return Its path, empty if there is none */
std::filesystem::path finalCheckpointIn(std::filesystem::path const &directory) {
    for(auto const &entry : std::filesystem::directory_iterator(directory)) {
        if(entry.path().filename().string().contains("-final-")) {
            return entry.path();
        }
    }
    return {};
}

/**
 * @brief A criterion that is reached once the running algorithm has done a number of iterations
 * @param iterations The number @param action What it ends @param name Its name @return The criterion
 */
OA::HaltCriterion
afterIterations(std::uint32_t iterations, HaltAction action, std::string const &name) {
    return [=](OA::HaltContext const &now) -> std::optional<OA::Halt> {
        if(now.algorithm.iteration() < iterations) {
            return std::nullopt;
        }
        return OA::Halt{.action = action, .name = name, .reason = "the test asks for it."};
    };
}

/** @brief The halt of a run from one start @param alg The algorithm @param start The problem @return It */
OA::Halt haltOf(OA::GOptimizationAlgorithmBase &alg, Genome::GGenome const &start = GSphere()) {
    alg.push_back(start.clone());
    alg.optimize();
    OA::Halt const halt = alg.lastHalt().value_or(OA::Halt{});
    CHECK_FALSE(halt.name.empty());
    CHECK_FALSE(halt.why().empty());
    return halt;
}
} // namespace

/******************************************************************************/

TEST_CASE("every limit of the settings gives a halt with its name", "[oa][halt]") {
    // Guards against a criterion that ends a run without saying so, or that is taken for another one
    auto const check = [](OA::Halt const &halt, std::string const &name, HaltKind kind) {
        CHECK(halt.name == name);
        CHECK(halt.kind == kind);
        CHECK(halt.action == HaltAction::END_ALGORITHM);
    };
    SECTION("iterations") {
        auto const halt = haltOf(*quiet<OA::GSepCmaEvolutionStrategy>(3));
        check(halt, "max_iterations", HaltKind::LIMIT);
        CHECK_THAT(halt.why(), ContainsSubstring("3"));
    }
    SECTION("evaluations") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().max_evaluations = 20;
        auto const halt = haltOf(*alg);
        check(halt, "max_evaluations", HaltKind::LIMIT);
        CHECK_THAT(halt.why(), ContainsSubstring("the limit of 20 evaluations"));
    }
    SECTION("stalls") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().max_stall_iterations = 4;
        check(haltOf(*alg, GPlain()), "max_stall_iterations", HaltKind::STANDSTILL);
    }
    SECTION("duration") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(1)};
        check(haltOf(*alg), "max_duration", HaltKind::LIMIT);
    }
    SECTION("quality") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().quality_threshold = 1.;
        check(haltOf(*alg), "quality_threshold", HaltKind::GOAL_REACHED);
    }
    SECTION("termination file") {
        Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt");
        auto const file = scratch.path() / "stop";
        Gem::Common::touchTime(file);
        // As if it were modified after the start of the run
        std::filesystem::last_write_time(
            file,
            std::filesystem::file_time_type::clock::now() + std::chrono::hours(1)
        );
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().termination_file = file;
        auto const halt = haltOf(*alg);
        check(halt, "termination_file", HaltKind::STOPPED);
        CHECK_THAT(halt.why(), ContainsSubstring(file.string()));

        // It also ends the wait for a submission of an algorithm that needs every value
        auto const cgd = quiet<OA::GConjugateGradientDescent>(0);
        cgd->settings().termination_file = file;
        check(haltOf(*cgd), "termination_file", HaltKind::STOPPED);
    }
}

/******************************************************************************/

TEST_CASE("an algorithm with a criterion of its own gives its halt", "[oa][halt]") {
    SECTION("gradient descent on a plain has no descent") {
        auto const halt = haltOf(*quiet<OA::GConjugateGradientDescent>(0), GPlain());
        CHECK(halt.name == "no_descent");
        CHECK(halt.kind == HaltKind::STANDSTILL);
    }
    SECTION("CMA-ES has converged") {
        auto const halt = haltOf(*quiet<OA::GCmaEvolutionStrategy>(0));
        CHECK(halt.name == "tol_x");
        CHECK(halt.kind == HaltKind::STANDSTILL);
    }
    SECTION("a scan is complete") {
        auto const scan = quiet<OA::GParameterScan>(0);
        scan->settings().parameter_options = "s(20)";
        auto const halt = haltOf(*scan);
        CHECK(halt.name == "scan_complete");
        CHECK(halt.kind == HaltKind::WORK_DONE);
    }
    SECTION("the errors have been estimated") {
        auto const errors = quiet<OA::GErrorEstimation>(0);
        errors->settings().result_file.reset();
        auto const halt = haltOf(*errors);
        CHECK(halt.name == "errors_estimated");
        CHECK(halt.kind == HaltKind::WORK_DONE);
    }
}

/******************************************************************************/

TEST_CASE("the halt belongs to the last run and to its end", "[oa][halt]") {
    SECTION("there is none before a run and while one goes on") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(2);
        alg->settings().report_interval = 1;
        auto const watcher = std::make_shared<GHaltWatcher>();
        alg->registerMonitor(watcher);
        CHECK_FALSE(alg->lastHalt().has_value());
        for(int run = 0; run < 2; ++run) { // the second one forgets the halt of the first
            haltOf(*alg);
            alg->resetToOptimizationStart();
        }
        CHECK(watcher->n_with == 0);
        CHECK(watcher->n_without > 0);
    }
    SECTION("of several criteria the first in their order counts") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(1);
        alg->settings().quality_threshold = 1000.;
        CHECK(haltOf(*alg).name == "max_iterations");
    }
    SECTION("a checkpoint does not hold it") {
        Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-resume");
        auto const first = quiet<OA::GSepCmaEvolutionStrategy>(5);
        first->settings().checkpoint_interval = 1000;
        first->settings().checkpoint_directory = scratch.path();
        haltOf(*first);
        auto const checkpoint = finalCheckpointIn(scratch.path());
        REQUIRE_FALSE(checkpoint.empty());

        auto const resumed = quiet<OA::GSepCmaEvolutionStrategy>(5);
        resumed->loadCheckpoint(checkpoint);
        CHECK_FALSE(resumed->lastHalt().has_value());
        resumed->optimize(resumed->iteration() + 1); // it ends at once, by the same limit
        CHECK(nameOf(resumed->lastHalt()) == "max_iterations");
    }
}

/******************************************************************************/

TEST_CASE("every algorithm of a chain keeps its halt", "[oa][goptimizer][halt]") {
    // A quality threshold that is reached ends its algorithm only: the chain goes on with the next one
    Gem::Geneva::GOptimizer go;
    CHECK_THROWS(go.lastHalt()); // no run yet
    auto const quality = quiet<OA::GSepCmaEvolutionStrategy>(0);
    quality->settings().quality_threshold = 1.;
    auto const simplex = quiet<OA::GNelderMead>(7);
    auto const errors = quiet<OA::GErrorEstimation>(0);
    errors->settings().result_file.reset();
    go.addAlgorithm(quality);
    go.addAlgorithm(simplex);
    go.addAlgorithm(errors);
    go.push_back(std::make_unique<GSphere>());
    go.optimize();

    CHECK(nameOf(quality->lastHalt()) == "quality_threshold");
    CHECK(nameOf(simplex->lastHalt()) == "max_iterations");
    CHECK(simplex->iteration() == 7);
    CHECK(nameOf(go.lastHalt()) == "errors_estimated");
}

/******************************************************************************/

TEST_CASE("a registered criterion ends the algorithm or the run", "[oa][goptimizer][halt]") {
    // Guards against an END_RUN that ends one algorithm only, and against a result or a halt read from an
    // algorithm that did not run
    bool const with_run = GENERATE(false, true);
    auto const action = GENERATE(HaltAction::END_ALGORITHM, HaltAction::END_RUN);
    CAPTURE(with_run, action);
    auto const first = quiet<OA::GSepCmaEvolutionStrategy>(20);
    auto const second = quiet<OA::GNelderMead>(20);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());
    if(with_run) {
        go.registerHaltCriterion(afterIterations(3, action, "mine"));
    }
    else {
        first->registerHaltCriterion(afterIterations(3, action, "mine"));
    }
    go.optimize();

    CHECK(nameOf(first->lastHalt()) == "mine");
    CHECK(first->iteration() == 3);
    CHECK(first->hasHaltCriteria() != with_run); // it keeps its own ones, not those of the run
    if(action == HaltAction::END_RUN) {
        CHECK(second->nEvaluations() == 0);
        CHECK_FALSE(second->lastHalt().has_value());
        CHECK(nameOf(go.lastHalt()) == "mine");
        CHECK(go.iteration() == 3);
    }
    else {
        CHECK(second->iteration() == (with_run ? 3 : 20));
        CHECK(nameOf(go.lastHalt()) == (with_run ? "mine" : "max_iterations"));
    }
    CHECK(go.getBestGlobalIndividual<GSphere>()->rawFitness(0) <= first->bestGlobalFitness().raw);
}

/******************************************************************************/

TEST_CASE("the widest action of the halts reached together counts", "[oa][goptimizer][halt]") {
    // Guards against a limit of the settings that hides the END_RUN of a registered criterion
    auto const first = quiet<OA::GSepCmaEvolutionStrategy>(3);
    auto const second = quiet<OA::GNelderMead>(3);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());

    SECTION("END_RUN over a limit of the settings") {
        go.registerHaltCriterion(afterIterations(3, HaltAction::END_RUN, "run"));
        go.optimize();
        CHECK(nameOf(first->lastHalt()) == "run");
        CHECK(second->nEvaluations() == 0);
    }
    SECTION("the limit of the settings over a registered END_ALGORITHM") {
        go.registerHaltCriterion(afterIterations(3, HaltAction::END_ALGORITHM, "algorithm"));
        go.optimize();
        CHECK(nameOf(first->lastHalt()) == "max_iterations");
        CHECK(nameOf(second->lastHalt()) == "max_iterations");
    }
    SECTION("END_RUN of the run over END_ALGORITHM of the algorithm") {
        first->registerHaltCriterion(afterIterations(2, HaltAction::END_ALGORITHM, "algorithm"));
        go.registerHaltCriterion(afterIterations(2, HaltAction::END_RUN, "run"));
        go.registerHaltCriterion(afterIterations(2, HaltAction::END_RUN, "late"));
        go.optimize();
        CHECK(nameOf(first->lastHalt()) == "run");
        CHECK(second->nEvaluations() == 0);
    }
    SECTION("of equal ones the first: the algorithm's before those of the run") {
        go.registerHaltCriterion(afterIterations(2, HaltAction::END_ALGORITHM, "run"));
        first->registerHaltCriterion(afterIterations(2, HaltAction::END_ALGORITHM, "algorithm"));
        go.optimize();
        CHECK(nameOf(first->lastHalt()) == "algorithm");
        CHECK(nameOf(second->lastHalt()) == "run");
    }
}

/******************************************************************************/

TEST_CASE("END_RUN counts when a halt breaks off an iteration", "[oa][goptimizer][halt]") {
    // The termination file ends the wait of an algorithm that needs every value, within the iteration
    bool const with_checkpoints = GENERATE(false, true);
    CAPTURE(with_checkpoints);
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-within");
    auto const file = scratch.path() / "stop";
    auto const cgd = quiet<OA::GConjugateGradientDescent>(0);
    cgd->settings().termination_file = file;
    cgd->settings().checkpoint_interval = with_checkpoints ? 1000 : 0;
    cgd->settings().checkpoint_directory = scratch.path();
    auto const second = quiet<OA::GNelderMead>(3);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(cgd);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());
    go.registerHaltCriterion([&file](OA::HaltContext const &now) -> std::optional<OA::Halt> {
        if(std::filesystem::exists(file)) {
            return OA::Halt{.action = HaltAction::END_RUN, .name = "run", .reason = "it ends."};
        }
        if(now.algorithm.iteration() == 1) { // the next iteration breaks off
            Gem::Common::touchTime(file);
            std::filesystem::last_write_time(
                file,
                std::filesystem::file_time_type::clock::now() + std::chrono::hours(1)
            );
        }
        return std::nullopt;
    });
    go.optimize();
    CHECK(cgd->haltedWithinIteration().has_value());
    CHECK(nameOf(go.lastHalt()) == "run");
    CHECK(second->nEvaluations() == 0);
    CHECK(go.getBestGlobalIndividual<GSphere>()->is_processed());
}

/******************************************************************************/

TEST_CASE("a registered criterion waits for the minima", "[oa][halt]") {
    auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
    alg->settings().min_iterations = 5;
    alg->registerHaltCriterion(afterIterations(1, HaltAction::END_RUN, "mine"));
    CHECK(haltOf(*alg).name == "mine");
    CHECK(alg->iteration() == 5);
}

/******************************************************************************/

TEST_CASE("a criterion sees the algorithm and the whole run", "[oa][goptimizer][halt]") {
    // Guards against totals that start anew with every algorithm, and against a best that is worse than the one
    // an earlier algorithm found
    auto const first = quiet<OA::GSepCmaEvolutionStrategy>(4);
    auto const second = quiet<OA::GNelderMead>(3);
    std::vector<OA::RunStatus> seen;
    int n_in_criterion = 0;
    auto const record = [&seen,
                         &n_in_criterion,
                         n = 0](OA::HaltContext const &now) mutable -> std::optional<OA::Halt> {
        seen.push_back(now.run);
        n_in_criterion = ++n;
        CHECK(now.elapsed.count() > 0.);
        CHECK(now.run.elapsed >= now.elapsed);
        CHECK(now.run.best.transformed <= now.algorithm.bestGlobalFitness().transformed);
        return std::nullopt;
    };
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());
    go.registerHaltCriterion(record);
    go.optimize();

    REQUIRE(seen.size() == 7);
    CHECK(n_in_criterion == 7); // one object for all algorithms: what it keeps goes on
    CHECK(seen[3].iterations == 4);
    CHECK(seen[3].evaluations == first->nEvaluations());
    CHECK(seen[3].position == 0);
    CHECK(seen[3].has_next);
    CHECK(seen[6].iterations == 7);
    CHECK(seen[6].evaluations == first->nEvaluations() + second->nEvaluations());
    CHECK(seen[6].position == 1);
    CHECK_FALSE(seen[6].has_next);
    for(std::size_t i = 1; i < seen.size(); ++i) {
        CHECK(seen[i].best.transformed <= seen[i - 1].best.transformed);
    }

    // The same algorithm by itself is a run of its own
    seen.clear();
    second->resetToOptimizationStart();
    second->registerHaltCriterion(record);
    haltOf(*second);
    REQUIRE(seen.size() == 3);
    CHECK(seen.back().iterations == 3);
    CHECK(seen.back().evaluations == second->nEvaluations());
    CHECK(seen.back().position == 0);
    CHECK_FALSE(seen.back().has_next);
}

/******************************************************************************/

TEST_CASE("an exception of a criterion leaves optimize()", "[oa][goptimizer][halt]") {
    auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(3);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(alg);
    go.push_back(std::make_unique<GSphere>());
    go.registerHaltCriterion([](OA::HaltContext const &) -> std::optional<OA::Halt> {
        throw std::runtime_error("the criterion failed");
    });
    CHECK_THROWS_WITH(go.optimize(), ContainsSubstring("the criterion failed"));
    CHECK(alg->empty());
    CHECK_FALSE(alg->hasHaltCriteria());

    CHECK(go.hasHaltCriteria());
    go.resetHaltCriteria();
    CHECK_FALSE(go.hasHaltCriteria());
    go.optimize(); // the run after it is a normal one
    CHECK(nameOf(go.lastHalt()) == "max_iterations");
}

/******************************************************************************/

TEST_CASE(
    "halt criteria are registered and removed and copied with their algorithm",
    "[oa][goptimizer][halt]"
) {
    auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(10);
    CHECK_THROWS(alg->registerHaltCriterion({}));
    CHECK_THROWS(Gem::Geneva::GOptimizer().registerHaltCriterion({}));
    CHECK_FALSE(alg->hasHaltCriteria());
    alg->registerHaltCriterion(afterIterations(2, HaltAction::END_ALGORITHM, "mine"));

    auto const copy = alg->clone<OA::GSepCmaEvolutionStrategy>();
    CHECK(haltOf(*copy).name == "mine");
    alg->resetHaltCriteria();
    CHECK_FALSE(alg->hasHaltCriteria());
    CHECK(haltOf(*alg).name == "max_iterations");
}

/******************************************************************************/

TEST_CASE("a resumed run has the criteria registered again", "[oa][goptimizer][halt]") {
    // The checkpoint comes from the second algorithm of a chain: a budget counts what the first one used
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-resumed-criteria");
    auto const first = quiet<OA::GNelderMead>(5);
    auto const second = quiet<OA::GSepCmaEvolutionStrategy>(5);
    second->settings().checkpoint_interval = 1000;
    second->settings().checkpoint_directory = scratch.path();
    {
        Gem::Geneva::GOptimizer go;
        go.addAlgorithm(first);
        go.addAlgorithm(second);
        go.push_back(std::make_unique<GSphere>());
        go.registerHaltCriterion(afterIterations(1000, HaltAction::END_RUN, "never"));
        go.optimize();
    }
    auto const used = first->nEvaluations() + second->nEvaluations();
    auto const checkpoint = finalCheckpointIn(scratch.path());
    REQUIRE_FALSE(checkpoint.empty());

    auto const resumed = quiet<OA::GSepCmaEvolutionStrategy>(8);
    std::vector<OA::RunStatus> seen;
    bool const is_registered = GENERATE(false, true);
    CAPTURE(is_registered);
    if(is_registered) { // before the load, which leaves it in place
        resumed->registerHaltCriterion(
            [&seen, used](OA::HaltContext const &now) -> std::optional<OA::Halt> {
                seen.push_back(now.run);
                if(now.run.evaluations <= used) {
                    return std::nullopt;
                }
                return OA::Halt{.name = "budget", .reason = "the budget is used up."};
            }
        );
    }
    resumed->loadCheckpoint(checkpoint);
    resumed->optimize();
    if(is_registered) {
        CHECK(nameOf(resumed->lastHalt()) == "budget");
        REQUIRE(seen.size() == 2); // before its first iteration and after it
        CHECK(seen.front().evaluations == used);
        CHECK(seen.front().iterations >= 10);
        CHECK(resumed->iteration() == 6);
    }
    else {
        CHECK(nameOf(resumed->lastHalt()) == "max_iterations");
        CHECK(resumed->iteration() == 8);
    }
}
