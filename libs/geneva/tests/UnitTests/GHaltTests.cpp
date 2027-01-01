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
 * text, a chain keeps one for each algorithm, and a run resumed from a checkpoint has one of its
 * own. The criteria a program registers, with an algorithm or with GOptimizer: what they see, when
 * they are asked, and what their two actions end. A stop request holds for the whole process, so
 * its cases are in GFailedEvaluationExerciser.cpp.
 */

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "common/GHmsDuration.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GHalt.hpp"
#include "geneva/oa/GHaltCriteria.hpp"
#include "geneva/oa/GHaltCriterion.hpp"
#include "geneva/oa/GHaltCriterionT.hpp"
#include "geneva/oa/GHesseError.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GSearchDistributionAlgorithm.hpp"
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

/** Does something in every iteration, after its evaluations and before the halt criteria are asked */
class GActingMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GActingMonitor, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "HaltTestsActingMonitor";

    std::function<void()> action; ///< What it does

private:
    void observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &) override {
        if(when == Gem::Geneva::InfoMode::ITERATION) {
            action();
        }
    }
};

/** @brief Has an algorithm do something in every iteration @param alg It @param action What */
void doInIterations(OA::GOptimizationAlgorithmBase &alg, std::function<void()> action) {
    auto const monitor = std::make_shared<GActingMonitor>();
    monitor->action = std::move(action);
    alg.settings().report_interval = 1;
    alg.registerMonitor(monitor);
}

/** @brief Modifies a file, as if an hour from now @param file It; made if there is none */
void touchLater(std::filesystem::path const &file) {
    Gem::Common::touchTime(file);
    std::filesystem::last_write_time(
        file,
        std::filesystem::file_time_type::clock::now() + std::chrono::hours(1)
    );
}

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

/**
 * @brief The final checkpoint in a directory
 * @param directory It
 * @return Its path, empty if there is none
 */
std::filesystem::path finalCheckpointIn(std::filesystem::path const &directory) {
    for(auto const &entry : std::filesystem::directory_iterator(directory)) {
        if(entry.path().filename().string().contains("-final-")) {
            return entry.path();
        }
    }
    return {};
}

/** Does what a test asks for in a function, which its copies share */
class GTestCriterion : public OA::GHaltCriterion {
public:
    using function_type = std::function<std::optional<OA::Halt>(OA::HaltContext const &)>;

    explicit GTestCriterion(function_type f, std::string name = "mine")
      : GHaltCriterion(std::move(name), HaltKind::LIMIT)
      , f_(std::move(f)) {
    }

private:
    [[nodiscard]] std::optional<OA::Halt> check_(OA::HaltContext const &now) override {
        return f_(now);
    }
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override {
        return std::make_unique<GTestCriterion>(*this);
    }

    function_type f_;
};

/** Forgets that its copies need its own type */
class GWithoutClone final : public GTestCriterion {
public:
    using GTestCriterion::GTestCriterion;
};

/** Reached after a number of calls, which it counts itself */
class GCallLimit final : public OA::GHaltCriterion {
public:
    explicit GCallLimit(int limit)
      : GHaltCriterion("calls", HaltKind::LIMIT)
      , limit_(limit) {
    }
    /** @brief The calls since the start of the run @return Their number */
    [[nodiscard]] int calls() const noexcept {
        return calls_;
    }
    /** @brief The starts it was told of @return Their number */
    [[nodiscard]] int starts() const noexcept {
        return starts_;
    }

private:
    [[nodiscard]] std::optional<OA::Halt> check_(OA::HaltContext const & /*now*/) override {
        if(++calls_ < limit_) {
            return std::nullopt;
        }
        return endAlgorithm(std::format("it was asked {} times", calls_));
    }
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override {
        return std::make_unique<GCallLimit>(*this);
    }
    void startRun_() override {
        calls_ = 0;
        ++starts_;
    }

    int limit_;
    int calls_ = 0;
    int starts_ = 0;
};

/** Made for the algorithms with a search distribution: reached when its width is small */
class GNarrowSearch final : public OA::GHaltCriterionT<OA::GSearchDistributionAlgorithm> {
public:
    explicit GNarrowSearch(double sigma)
      : GHaltCriterionT("narrow_search", HaltKind::STANDSTILL)
      , sigma_(sigma) {
    }

private:
    [[nodiscard]] std::optional<OA::Halt> checkAlgorithm_(
        OA::GSearchDistributionAlgorithm const &algorithm,
        OA::HaltContext const & /*now*/
    ) override {
        if(algorithm.sigma() > sigma_) {
            return std::nullopt;
        }
        return endAlgorithm(std::format("sigma is down to {:g}", algorithm.sigma()));
    }
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override {
        return std::make_unique<GNarrowSearch>(*this);
    }

    double sigma_;
};

/**
 * @brief A criterion that is reached once the running algorithm has done a number of iterations
 * @param iterations The number @param action What it ends @param name Its name @return The
 * criterion
 */
std::shared_ptr<GTestCriterion>
afterIterations(std::uint32_t iterations, HaltAction action, std::string const &name) {
    return std::make_shared<GTestCriterion>(
        [=](OA::HaltContext const &now) -> std::optional<OA::Halt> {
            if(now.algorithm.iteration() < iterations) {
                return std::nullopt;
            }
            return OA::Halt{.action = action, .reason = "the test asks for it"};
        },
        name
    );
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
        // What the user stops is the whole run, what a limit ends the algorithm
        bool const stopped = kind == HaltKind::STOPPED;
        CHECK(halt.action == (stopped ? HaltAction::END_RUN : HaltAction::END_ALGORITHM));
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
        auto const alg = quiet<OA::GEvolutionaryAlgorithm>(0); // it does not end by itself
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
        touchLater(file);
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
    // Guards against an END_RUN that ends one algorithm only, and against a result or a halt read
    // from an algorithm that did not run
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
    // The time limit of the algorithm ends the wait of one that needs every value, within the
    // iteration
    bool const with_checkpoints = GENERATE(false, true);
    CAPTURE(with_checkpoints);
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-within");
    auto const cgd = quiet<OA::GConjugateGradientDescent>(0);
    cgd->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(1)};
    cgd->settings().checkpoint_interval = with_checkpoints ? 1000 : 0;
    cgd->settings().checkpoint_directory = scratch.path();
    auto const second = quiet<OA::GNelderMead>(3);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(cgd);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());
    bool over = false;
    auto const f = [&over](OA::HaltContext const &now) -> std::optional<OA::Halt> {
        if(over) {
            return OA::Halt{.action = HaltAction::END_RUN, .reason = "it ends"};
        }
        if(now.algorithm.iteration() == 1) { // the next iteration breaks off
            std::this_thread::sleep_for(std::chrono::milliseconds(1100));
            over = true;
        }
        return std::nullopt;
    };
    go.registerHaltCriterion(std::make_shared<GTestCriterion>(f, "run"));
    go.optimize();
    CHECK(cgd->haltedWithinIteration().has_value());
    CHECK(nameOf(go.lastHalt()) == "run");
    CHECK(second->nEvaluations() == 0);
    CHECK(go.getBestGlobalIndividual<GSphere>()->is_processed());
}

/******************************************************************************/

TEST_CASE("the termination file ends a chain as a whole", "[oa][goptimizer][halt]") {
    // Guards against a later algorithm that starts although the user has ended the run
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-chain");
    auto const file = scratch.path() / "stop";
    auto const second = quiet<OA::GNelderMead>(3);
    auto const run = [&](auto const &first) {
        first->settings().termination_file = file;
        Gem::Geneva::GOptimizer go;
        go.addAlgorithm(first);
        go.addAlgorithm(second);
        go.push_back(std::make_unique<GSphere>());
        go.optimize();
        CHECK(first->evaluatedAnything());
        REQUIRE(go.lastHalt().has_value());
        CHECK(go.lastHalt()->name == "termination_file");
        CHECK(go.lastHalt()->action == HaltAction::END_RUN);
        CHECK(go.lastHalt()->kind == HaltKind::STOPPED);
        CHECK_FALSE(second->lastHalt().has_value());
        CHECK(second->nEvaluations() == 0);
        CHECK(go.earlyEnds().empty());
        CHECK(go.getBestGlobalIndividual<GSphere>()->is_processed());
    };
    SECTION("between two iterations") {
        auto const sepcma = quiet<OA::GSepCmaEvolutionStrategy>(0);
        doInIterations(*sepcma, [file] { touchLater(file); });
        run(sepcma);
        CHECK_FALSE(sepcma->haltedWithinIteration().has_value());
    }
    SECTION("within a wait") {
        auto const cgd = quiet<OA::GConjugateGradientDescent>(0);
        cgd->registerHaltCriterion(
            std::make_shared<GTestCriterion>(
                [file](OA::HaltContext const &now) -> std::optional<OA::Halt> {
                    if(now.algorithm.iteration() == 1) { // the wait of the next iteration sees it
                        touchLater(file);
                    }
                    return std::nullopt;
                }
            )
        );
        run(cgd);
        CHECK(cgd->haltedWithinIteration().has_value());
    }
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
    // Guards against totals that start anew with every algorithm, and against a best that is worse
    // than the one an earlier algorithm found
    auto const first = quiet<OA::GSepCmaEvolutionStrategy>(4);
    auto const second = quiet<OA::GNelderMead>(3);
    std::vector<OA::RunStatus> seen;
    auto const record = std::make_shared<GTestCriterion>(
        [&seen](OA::HaltContext const &now) -> std::optional<OA::Halt> {
            seen.push_back(now.run);
            CHECK(now.elapsed.count() > 0.);
            CHECK(now.run.elapsed >= now.elapsed);
            CHECK(now.run.best.transformed <= now.algorithm.bestGlobalFitness().transformed);
            return std::nullopt;
        }
    );
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());
    go.registerHaltCriterion(record);
    go.optimize();

    REQUIRE(seen.size() == 7);
    CHECK(seen[3].iterations == 4);
    CHECK(seen[3].evaluations == first->nEvaluations());
    CHECK(seen[3].position == 0);
    CHECK(seen[3].has_next);
    CHECK_FALSE(seen[3].previous_halt.has_value());
    CHECK(seen[6].iterations == 7);
    CHECK(seen[6].evaluations == first->nEvaluations() + second->nEvaluations());
    CHECK(seen[6].position == 1);
    CHECK_FALSE(seen[6].has_next);
    CHECK(nameOf(seen[6].previous_halt) == "max_iterations");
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
    CHECK_FALSE(seen.back().previous_halt.has_value());
}

/******************************************************************************/

TEST_CASE("an exception of a criterion leaves optimize()", "[oa][goptimizer][halt]") {
    auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(3);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(alg);
    go.push_back(std::make_unique<GSphere>());
    go.registerHaltCriterion(
        std::make_shared<GTestCriterion>([](OA::HaltContext const &) -> std::optional<OA::Halt> {
            throw std::runtime_error("the criterion failed");
        })
    );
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
    CHECK_THROWS(alg->registerHaltCriterion(nullptr));
    CHECK_THROWS(Gem::Geneva::GOptimizer().registerHaltCriterion(nullptr));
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
    // The checkpoint comes from the second algorithm of a chain: a budget counts what the first one
    // used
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
            std::make_shared<GTestCriterion>(
                [&seen, used](OA::HaltContext const &now) -> std::optional<OA::Halt> {
                    seen.push_back(now.run);
                    if(now.run.evaluations <= used) {
                        return std::nullopt;
                    }
                    return OA::Halt{.reason = "the budget is used up"};
                },
                "budget"
            )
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

/******************************************************************************/

TEST_CASE("a halt names the type of its criterion", "[oa][goptimizer][halt]") {
    // One criterion of the run halts both algorithms; each keeps its own halt
    auto const first = quiet<OA::GSepCmaEvolutionStrategy>(0);
    auto const second = quiet<OA::GNelderMead>(1);
    auto const calls = std::make_shared<GCallLimit>(3);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());
    go.registerHaltCriterion(calls);
    go.optimize();

    OA::Halt const halt = first->lastHalt().value_or(OA::Halt{});
    CHECK(halt.name == "calls");
    CHECK(halt.kind == HaltKind::LIMIT);
    CHECK(halt.why() == "it was asked 3 times");
    CHECK(halt.criterion == calls);
    CHECK(dynamic_cast<GCallLimit const *>(halt.criterion.get()) != nullptr);
    // A limit of the settings comes from the ready-made class
    CHECK(
        dynamic_cast<OA::GIterationCriterion const *>(
            second->lastHalt().value_or(halt).criterion.get()
        ) != nullptr
    );
}

/******************************************************************************/

TEST_CASE("the counters of a criterion begin with a run", "[oa][goptimizer][halt]") {
    auto const calls = std::make_shared<GCallLimit>(1000);
    SECTION("one of the run counts through the chain") {
        Gem::Geneva::GOptimizer go;
        go.addAlgorithm(quiet<OA::GSepCmaEvolutionStrategy>(4));
        go.addAlgorithm(quiet<OA::GNelderMead>(3));
        go.push_back(std::make_unique<GSphere>());
        go.registerHaltCriterion(calls);
        for(int run = 1; run <= 2; ++run) {
            go.optimize();
            CHECK(calls->calls() == 7);
            CHECK(calls->starts() == run);
        }
    }
    SECTION("one of an algorithm with its run, and the minima cost it no iteration") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(6);
        alg->settings().min_iterations = 5;
        alg->registerHaltCriterion(calls);
        for(int run = 1; run <= 2; ++run) {
            haltOf(*alg);
            alg->resetToOptimizationStart();
            CHECK(calls->calls() == 6);
            CHECK(calls->starts() == run);
        }
    }
    SECTION("a copy of the algorithm has criteria of its own") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(6);
        alg->registerHaltCriterion(calls);
        alg->registerHaltCriterion(
            OA::allOf({std::make_shared<GCallLimit>(2)}, HaltAction::END_ALGORITHM)
        );
        auto const copy = alg->clone<OA::GSepCmaEvolutionStrategy>();
        CHECK(haltOf(*copy).name == "all_of(calls)");
        CHECK(calls->calls() == 0);

        alg->registerHaltCriterion(
            std::make_shared<GWithoutClone>([](OA::HaltContext const &) -> std::optional<OA::Halt> {
                return std::nullopt;
            })
        );
        CHECK_THROWS_WITH(
            alg->clone<OA::GSepCmaEvolutionStrategy>(),
            ContainsSubstring("needs a clone_() of its own")
        );
    }
}

/******************************************************************************/

TEST_CASE(
    "a criterion made for an algorithm reads it and refuses others",
    "[oa][goptimizer][halt]"
) {
    auto const narrow = std::make_shared<GNarrowSearch>(1e-3);
    auto const cma = quiet<OA::GSepCmaEvolutionStrategy>(0);
    cma->registerHaltCriterion(narrow);
    auto const halt = haltOf(*cma);
    CHECK(halt.name == "narrow_search");
    CHECK(cma->sigma() <= 1e-3);

    auto const simplex = quiet<OA::GNelderMead>(1);
    CHECK_THROWS_WITH(
        simplex->registerHaltCriterion(narrow),
        ContainsSubstring("GSearchDistributionAlgorithm, not for nm")
    );
    CHECK_FALSE(simplex->hasHaltCriteria());

    // Nor is it let in as a part of a combination
    auto const both =
        OA::allOf({std::make_shared<OA::GStallCriterion>(1), narrow}, HaltAction::END_RUN);
    CHECK_THROWS_WITH(simplex->registerHaltCriterion(both), ContainsSubstring("not for nm"));
    CHECK_NOTHROW(cma->registerHaltCriterion(both));
}

/******************************************************************************/

TEST_CASE("GOptimizer asks a criterion only in the algorithms it fits", "[oa][goptimizer][halt]") {
    // Guards against a cast to the wrong type of algorithm, and against a criterion that silently
    // does nothing
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const reset([] { GEM_LOGGER.resetLogTargets(); });
    auto const calls = std::make_shared<GCallLimit>(1000);
    bool const is_combined = GENERATE(false, true);
    CAPTURE(is_combined);
    std::shared_ptr<OA::GHaltCriterion> narrow = std::make_shared<GNarrowSearch>(1e-3);
    if(is_combined) {
        narrow = OA::allOf(
            {std::make_shared<OA::GQualityCriterion>(1000.), narrow},
            HaltAction::END_ALGORITHM
        );
    }
    auto const simplex = quiet<OA::GNelderMead>(3);
    Gem::Geneva::GOptimizer go;
    go.push_back(std::make_unique<GSphere>());
    go.registerHaltCriterion(calls);
    go.registerHaltCriterion(narrow);
    go.addAlgorithm(simplex);

    SECTION("a chain with such an algorithm") {
        auto const search = quiet<OA::GSepCmaEvolutionStrategy>(0);
        go.addAlgorithm(search);
        go.optimize();
        CHECK(nameOf(simplex->lastHalt()) == "max_iterations");
        CHECK(nameOf(search->lastHalt()) == narrow->name());
        CHECK(calls->calls() == static_cast<int>(go.iteration()));
        CHECK(log->messagesWith({"it is never asked"}).empty());
    }
    SECTION("a chain without one is a warning") {
        go.optimize();
        CHECK(nameOf(go.lastHalt()) == "max_iterations");
        CHECK(
            log->messagesWith({narrow->name(), "GSearchDistributionAlgorithm", "it is never asked"})
                .size() == 1
        );
    }
}

/******************************************************************************/

TEST_CASE("an algorithm keeps the criteria of its own", "[oa][halt]") {
    // They are no registered criteria: removing those leaves them, and a copy has them
    auto const cma = quiet<OA::GCmaEvolutionStrategy>(0);
    CHECK_FALSE(cma->hasHaltCriteria());
    cma->registerHaltCriterion(afterIterations(100000, HaltAction::END_ALGORITHM, "never"));
    cma->resetHaltCriteria();
    auto const copy = cma->clone<OA::GCmaEvolutionStrategy>();
    auto const halt = haltOf(*cma);
    CHECK(halt.name == "tol_x");
    CHECK(dynamic_cast<OA::GCmaEvolutionStrategy::GTolX const *>(halt.criterion.get()) != nullptr);
    auto const of_copy = haltOf(*copy);
    CHECK(of_copy.name == "tol_x");
    CHECK(of_copy.criterion != halt.criterion);
}

/******************************************************************************/

TEST_CASE("a program combines a criterion of an algorithm with others", "[oa][goptimizer][halt]") {
    // A search that has converged hands over; one that has converged at a good value ends the run.
    // With GOptimizer the criterion stays when the chain of -a takes the place of the program's
    using Converged = OA::GCmaEvolutionStrategy::GTolX;
    auto const converged_well = [](double threshold) {
        return OA::allOf(
            {std::make_shared<Converged>(), std::make_shared<OA::GQualityCriterion>(threshold)},
            HaltAction::END_RUN
        );
    };
    SECTION("registered with the algorithm") {
        bool const is_good = GENERATE(false, true);
        CAPTURE(is_good);
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(0);
        auto const simplex = quiet<OA::GNelderMead>(3);
        cma->registerHaltCriterion(converged_well(is_good ? 1e-10 : -1.));
        Gem::Geneva::GOptimizer go;
        go.addAlgorithm(cma);
        go.addAlgorithm(simplex);
        go.push_back(std::make_unique<GSphere>());
        go.optimize();
        CHECK(nameOf(cma->lastHalt()) == (is_good ? "all_of(tol_x, quality_threshold)" : "tol_x"));
        CHECK((simplex->nEvaluations() == 0) == is_good);
    }
    SECTION("registered with GOptimizer, under a chain of -a") {
        Gem::Geneva::GOptimizationDescription description;
        Gem::Common::GParserBuilder gpb;
        description.addOptions(gpb);
        Gem::Common::Testing::GCommandLine command_line({"-a", "cmaes,nm"});
        (void)gpb.parseCommandLine(command_line.argc(), command_line.argv());
        Gem::Geneva::GOptimizer go(description);
        go.addAlgorithm(quiet<OA::GNelderMead>(3));
        go.push_back(std::make_unique<GSphere>());
        go.registerHaltCriterion(converged_well(1e-10));
        go.optimize();
        auto const chain = go.getRegisteredAlgorithms();
        REQUIRE(chain.size() == 2);
        CHECK(chain.front()->algorithmMnemonic() == "cmaes");
        CHECK(nameOf(go.lastHalt()) == "all_of(tol_x, quality_threshold)");
        CHECK_FALSE(chain.back()->lastHalt().has_value());
    }
}

/******************************************************************************/

TEST_CASE("the settings are read whenever the halt criteria are asked", "[oa][halt]") {
    // Guards against criteria that are made from the settings once, when the run starts
    auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
    alg->registerHaltCriterion(
        std::make_shared<GTestCriterion>(
            [&s = alg->settings()](OA::HaltContext const &now) -> std::optional<OA::Halt> {
                if(now.algorithm.iteration() == 3) {
                    s.max_iterations = 5;
                }
                return std::nullopt;
            }
        )
    );
    CHECK(haltOf(*alg).name == "max_iterations");
    CHECK(alg->iteration() == 5);
}

/******************************************************************************/

TEST_CASE("the criteria for a stall and a quality", "[oa][halt]") {
    SECTION("stall") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->registerHaltCriterion(std::make_shared<OA::GStallCriterion>(4, HaltAction::END_RUN));
        auto const halt = haltOf(*alg, GPlain());
        CHECK(halt.name == "max_stall_iterations");
        CHECK(halt.kind == HaltKind::STANDSTILL);
        CHECK(halt.action == HaltAction::END_RUN);
        CHECK(alg->stallCounter() == 4);
    }
    SECTION("a limit of 0 switches them off, as in the settings") {
        auto const alg = quiet<OA::GNelderMead>(30); // it does not end by itself
        auto const off = [] { return std::make_shared<OA::GStallCriterion>(0); };
        alg->registerHaltCriterion(off());
        for(auto const scope : {OA::HaltScope::ALGORITHM, OA::HaltScope::RUN}) {
            for(std::shared_ptr<OA::GHaltCriterion> const &criterion :
                std::vector<std::shared_ptr<OA::GHaltCriterion>>{
                    std::make_shared<OA::GIterationCriterion>(0, scope),
                    std::make_shared<OA::GEvaluationCriterion>(0, scope),
                    std::make_shared<OA::GDurationCriterion>(std::chrono::seconds(0), scope)
                }) {
                alg->registerHaltCriterion(criterion);
            }
        }
        alg->registerHaltCriterion(
            OA::allOf({off(), std::make_shared<OA::GQualityCriterion>(1000.)}, HaltAction::END_RUN)
        );
        CHECK(haltOf(*alg, GPlain()).name == "max_iterations");
        CHECK(alg->iteration() == 30);
    }
    SECTION("quality") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->registerHaltCriterion(std::make_shared<OA::GQualityCriterion>(1.));
        auto const halt = haltOf(*alg);
        CHECK(halt.name == "quality_threshold");
        CHECK(halt.kind == HaltKind::GOAL_REACHED);
        CHECK(halt.action == HaltAction::END_ALGORITHM);
        CHECK(alg->bestGlobalFitness().raw <= 1.);
        CHECK_THROWS(OA::GQualityCriterion(std::numeric_limits<double>::quiet_NaN()));
    }
    SECTION("quality when maximizing") {
        GSphere start;
        start.settings().max_mode = Gem::Geneva::MaxMode::MAXIMIZE;
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->registerHaltCriterion(std::make_shared<OA::GQualityCriterion>(30.));
        CHECK(haltOf(*alg, start).name == "quality_threshold");
        CHECK(alg->bestGlobalFitness().raw >= 30.);
    }
}

/******************************************************************************/

TEST_CASE("allOf needs all its parts in the same iteration and asks each one", "[oa][halt]") {
    auto const calls = std::make_shared<GCallLimit>(3);
    auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
    alg->registerHaltCriterion(
        OA::allOf(
            {std::make_shared<OA::GStallCriterion>(5, HaltAction::END_ALGORITHM), calls},
            HaltAction::END_RUN
        )
    );
    auto const halt = haltOf(*alg, GPlain());
    CHECK(halt.name == "all_of(max_stall_iterations, calls)");
    CHECK(halt.kind == HaltKind::STANDSTILL);  // of the first part
    CHECK(halt.action == HaltAction::END_RUN); // of the combination
    CHECK_THAT(halt.why(), ContainsSubstring("5 iteration(s), and it was asked "));
    CHECK(alg->stallCounter() == 5);
    CHECK(
        calls->calls() == static_cast<int>(alg->iteration())
    ); // also while the stall was not reached
    CHECK(calls->starts() == 1);

    CHECK_THROWS(OA::allOf({}, HaltAction::END_RUN));
    CHECK_THROWS(OA::allOf({calls, nullptr}, HaltAction::END_RUN));
}

/******************************************************************************/

TEST_CASE(
    "criteria registered or removed in a run count from the next one",
    "[oa][goptimizer][halt]"
) {
    // Guards against a list that changes while it is read, or that is cut to an old length at the
    // end
    auto const first = quiet<OA::GSepCmaEvolutionStrategy>(4);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.push_back(std::make_unique<GSphere>());
    int n_asked = 0;
    auto const change =
        [&go, &n_asked, alg = first.get()](OA::HaltContext const &) -> std::optional<OA::Halt> {
        if(++n_asked == 2) {
            alg->resetHaltCriteria();
            go.resetHaltCriteria();
            for(int i = 0; i < 100; ++i) {
                alg->registerHaltCriterion(afterIterations(1, HaltAction::END_ALGORITHM, "new"));
            }
        }
        return std::nullopt;
    };
    first->registerHaltCriterion(std::make_shared<GTestCriterion>(change));
    go.registerHaltCriterion(std::make_shared<GTestCriterion>(change));
    go.optimize();
    CHECK(nameOf(go.lastHalt()) == "max_iterations");
    CHECK(n_asked == 8);
    CHECK(first->hasHaltCriteria()); // the new ones are kept
    CHECK_FALSE(go.hasHaltCriteria());
    go.optimize();
    CHECK(nameOf(go.lastHalt()) == "new");
    CHECK(n_asked == 8);
}

/******************************************************************************/

TEST_CASE("anyOf needs one of its parts and asks each one", "[oa][halt]") {
    auto const calls = std::make_shared<GCallLimit>(3);
    auto const later = std::make_shared<GCallLimit>(5);
    auto const alg = quiet<OA::GNelderMead>(0);
    alg->registerHaltCriterion(
        OA::anyOf(
            {std::make_shared<OA::GStallCriterion>(100, HaltAction::END_ALGORITHM), calls, later},
            HaltAction::END_RUN
        )
    );
    auto const halt = haltOf(*alg, GPlain());
    CHECK(halt.name == "any_of(max_stall_iterations, calls, calls)");
    CHECK(halt.kind == HaltKind::LIMIT); // of the part that was reached, not of the first one
    CHECK(halt.action == HaltAction::END_RUN);
    CHECK(halt.why() == "it was asked 3 times");
    CHECK(later->calls() == 3);

    CHECK_THROWS(OA::anyOf({}, HaltAction::END_RUN));
    CHECK_THROWS(OA::anyOf({calls, nullptr}, HaltAction::END_RUN));
}

/******************************************************************************/

TEST_CASE("notReached is reached while its part is not", "[oa][halt]") {
    // A search that has done enough iterations, but whose best is not good enough
    auto const run = [](std::shared_ptr<OA::GHaltCriterion> const &unwanted) {
        auto const alg = quiet<OA::GNelderMead>(9);
        alg->registerHaltCriterion(
            OA::allOf(
                {std::make_shared<OA::GIterationCriterion>(4, OA::HaltScope::ALGORITHM),
                 OA::notReached(unwanted)},
                HaltAction::END_RUN
            )
        );
        return haltOf(*alg);
    };
    auto const missed = run(std::make_shared<OA::GQualityCriterion>(-1.));
    CHECK(missed.name == "all_of(max_iterations, not(quality_threshold))");
    CHECK(missed.kind == HaltKind::LIMIT);
    CHECK(
        missed.why() ==
        "the limit of 4 iteration(s) is reached, and quality_threshold is not reached"
    );
    CHECK(run(std::make_shared<OA::GQualityCriterion>(1000.)).name == "max_iterations");
    // A part that is switched off is never reached
    CHECK(run(std::make_shared<OA::GStallCriterion>(0)).name.starts_with("all_of"));
    // One with a counter is asked every time
    auto const calls = std::make_shared<GCallLimit>(1000);
    run(calls);
    CHECK(calls->calls() == 4);
    CHECK_THROWS(OA::notReached(nullptr));
}

/******************************************************************************/

TEST_CASE(
    "ready-made limits count for the algorithm or for the whole run",
    "[oa][goptimizer][halt]"
) {
    // Guards against a limit of the run that starts anew with every algorithm
    auto const first = quiet<OA::GNelderMead>(5);
    auto const second = quiet<OA::GEvolutionaryAlgorithm>(0);
    second->settings().population_size = 10;
    second->settings().n_parents = 2;
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());
    auto const halt_with = [&](std::shared_ptr<OA::GHaltCriterion> const &criterion) {
        go.registerHaltCriterion(criterion);
        go.optimize();
        go.resetHaltCriteria();
        CHECK(first->lastHalt().value_or(OA::Halt{}).name == "max_iterations");
        return go.lastHalt().value_or(OA::Halt{});
    };
    using enum OA::HaltScope;
    SECTION("iterations") {
        CHECK(
            halt_with(std::make_shared<OA::GIterationCriterion>(8, RUN)).name ==
            "max_run_iterations"
        );
        CHECK(second->iteration() == 3);
        CHECK(
            halt_with(std::make_shared<OA::GIterationCriterion>(8, ALGORITHM)).name ==
            "max_iterations"
        );
        CHECK(second->iteration() == 8);
    }
    SECTION("evaluations, which are not exceeded") {
        auto const of_run = halt_with(std::make_shared<OA::GEvaluationCriterion>(100, RUN));
        CHECK(of_run.name == "max_run_evaluations");
        CHECK_THAT(of_run.why(), ContainsSubstring("of 100 evaluations of the whole run"));
        auto const used = first->nEvaluations() + second->nEvaluations();
        CHECK(used <= 100);
        CHECK(used > 100 - 8); // the next iteration's 8 children did not fit
        CHECK(
            halt_with(std::make_shared<OA::GEvaluationCriterion>(100, ALGORITHM)).name ==
            "max_evaluations"
        );
        CHECK(second->nEvaluations() <= 100);
        CHECK(second->nEvaluations() > 100 - 8);
    }
    SECTION("duration") {
        auto const limit = std::chrono::milliseconds(300);
        CHECK(
            halt_with(std::make_shared<OA::GDurationCriterion>(limit, RUN)).name ==
            "max_run_duration"
        );
        auto const of_algorithm =
            halt_with(std::make_shared<OA::GDurationCriterion>(limit, ALGORITHM));
        CHECK(of_algorithm.name == "max_duration");
        CHECK(of_algorithm.why() == "the time limit of 0.3 s has passed");
        CHECK_THROWS(OA::GDurationCriterion(std::chrono::seconds(-1), RUN));
    }
}

/******************************************************************************/

TEST_CASE("a limit on the evaluations of the whole run is kept", "[oa][goptimizer][halt]") {
    // Two parameters: 6 offspring, and the start beside them in the first iteration
    auto const first = quiet<OA::GSepCmaEvolutionStrategy>(3);
    auto const second = quiet<OA::GSepCmaEvolutionStrategy>(0);
    auto const third = quiet<OA::GNelderMead>(3);
    Gem::Geneva::GOptimizer go;
    for(std::shared_ptr<OA::GOptimizationAlgorithmBase> const &alg :
        std::vector<std::shared_ptr<OA::GOptimizationAlgorithmBase>>{first, second, third}) {
        go.addAlgorithm(alg);
    }
    go.push_back(std::make_unique<GSphere>());
    CHECK(go.maxRunEvaluations() == 0);

    SECTION("the narrower limit counts") {
        go.setMaxRunEvaluations(50);
        first->settings().max_evaluations = 15; // 7 + 6, and no further 6
        go.optimize();
        CHECK(nameOf(first->lastHalt()) == "max_evaluations");
        CHECK(first->nEvaluations() == 13);
        auto const halt = second->lastHalt().value_or(OA::Halt{});
        CHECK(halt.name == "max_run_evaluations");
        CHECK(halt.action == HaltAction::END_ALGORITHM); // one evaluation is left
        CHECK(second->nEvaluations() == 36);
    }
    SECTION("evaluations that are used up end the run") {
        go.setMaxRunEvaluations(49); // 7 + 6 + 6, and five times 6
        go.optimize();
        CHECK(second->nEvaluations() == 30);
        auto const halt = go.lastHalt().value_or(OA::Halt{});
        CHECK(halt.name == "max_run_evaluations");
        CHECK(halt.action == HaltAction::END_RUN);
        CHECK_FALSE(third->lastHalt().has_value());
    }
    SECTION("what the next iteration would need says nothing about the next algorithm") {
        // The first one has done its iterations; 40 evaluations more would not fit, the others do
        first->settings().lambda = 40;
        second->settings().max_iterations = 2;
        go.setMaxRunEvaluations(121 + 30);
        go.optimize();
        CHECK(first->nEvaluations() == 121);
        CHECK(nameOf(first->lastHalt()) == "max_iterations");
        CHECK(second->nEvaluations() == 12);
        CHECK(nameOf(go.lastHalt()) == "max_iterations");
        CHECK(third->nEvaluations() > 0);
    }
    SECTION("an algorithm that does not fit is passed over") {
        auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        Gem::Common::GScopeExitT const reset([] { GEM_LOGGER.resetLogTargets(); });
        go.setMaxRunEvaluations(30); // the first one takes 19
        second->settings().lambda = 12;
        second->settings().min_iterations = 5;
        third->settings().max_iterations = 1;
        std::string before_third;
        third->registerHaltCriterion(
            std::make_shared<GTestCriterion>(
                [&before_third](OA::HaltContext const &now) -> std::optional<OA::Halt> {
                    before_third = nameOf(now.run.previous_halt);
                    return std::nullopt;
                }
            )
        );
        go.optimize();
        CHECK(second->nEvaluations() == 0);
        CHECK(nameOf(second->lastHalt()) == "max_run_evaluations");
        CHECK(log->messagesWith({"sepcma (position 1", "passed over"}).size() == 1);
        CHECK(third->iteration() == 1);
        CHECK(before_third == "max_iterations"); // of the algorithm before that ran
        CHECK(nameOf(go.lastHalt()) == "max_iterations");
        CHECK(go.iteration() == 4);
        CHECK(go.earlyEnds().empty());
    }
    SECTION("the results come from the last algorithm that ran") {
        go.setMaxRunEvaluations(26);
        second->settings().lambda = 12;
        Gem::Geneva::GOptimizer chain;
        chain.addAlgorithm(first);
        chain.addAlgorithm(second);
        chain.push_back(std::make_unique<GSphere>());
        chain.setMaxRunEvaluations(26);
        chain.optimize();
        CHECK(second->nEvaluations() == 0);
        CHECK(nameOf(chain.lastHalt()) == "max_iterations");
        CHECK(
            chain.getBestGlobalIndividual<GSphere>()->rawFitness(0) ==
            first->bestGlobalFitness().raw
        );
        CHECK_NOTHROW(chain.getBestIterationIndividual<GSphere>());
        CHECK_FALSE(chain.getBestIterationIndividuals<GSphere>().empty());
    }
    SECTION("work that is done is reported as such") {
        auto const errors = quiet<OA::GErrorEstimation>(0);
        errors->settings().result_file.reset();
        Gem::Geneva::GOptimizer chain;
        chain.addAlgorithm(errors);
        chain.push_back(std::make_unique<GSphere>());
        // Room for the most that two parameters can need, once
        chain.setMaxRunEvaluations(1 + (4 * OA::GHesseError::MAX_STEP_ROUNDS) + 4 + 4);
        chain.optimize();
        CHECK(nameOf(chain.lastHalt()) == "errors_estimated");
    }
    SECTION("without room for the first iteration at all the run is refused") {
        go.setMaxRunEvaluations(5);
        first->settings().max_evaluations = 1000; // the narrower one counts here as well
        CHECK_THROWS_WITH(go.optimize(), ContainsSubstring("max_run_evaluations 5"));
        go.setMaxRunEvaluations(1000);
        first->settings().max_evaluations = 5;
        CHECK_THROWS_WITH(go.optimize(), ContainsSubstring("max_evaluations 5"));
    }
    SECTION("the termination file ends the run also where its evaluations are used up") {
        Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-file-and-limit");
        auto const file = scratch.path() / "stop";
        first->settings().termination_file = file;
        doInIterations(*first, [file] { touchLater(file); });
        go.setMaxRunEvaluations(7);
        go.optimize();
        CHECK(first->iteration() == 1);
        CHECK(nameOf(go.lastHalt()) == "termination_file");
        CHECK_FALSE(second->lastHalt().has_value());
    }
    SECTION("an algorithm that cannot say what it needs is not refused") {
        auto const errors = quiet<OA::GErrorEstimation>(0);
        errors->settings().result_file.reset();
        errors->settings().mode = OA::ErrorEstimationMode::MINOS;
        Gem::Geneva::GOptimizer chain;
        chain.addAlgorithm(first);
        chain.addAlgorithm(errors);
        chain.push_back(std::make_unique<GSphere>());
        chain.setMaxRunEvaluations(1000);
        CHECK_NOTHROW(chain.optimize());
        CHECK(errors->nEvaluations() > 0);
    }
}

/******************************************************************************/

namespace {
/** A sphere whose evaluation takes a tenth of a second */
class GSlowHaltSphere : public Genome::GGenomeT<GSlowHaltSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "HaltTestsSlowSphere";

    GSlowHaltSphere() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        auto const x = this->parameterValues<double>();
        return {(x[0] * x[0]) + (x[1] * x[1])};
    }
};
} // namespace

TEST_CASE("a limit on the time of the whole run ends an iteration", "[oa][goptimizer][halt]") {
    // Thousands of evaluations at once: more than fit into the time on any machine. The scan drops
    // the iteration, the other one fills the open slots. Guards against a run that waits for all of
    // them
    std::shared_ptr<OA::GOptimizationAlgorithmBase> first;
    if(GENERATE(false, true)) {
        auto const scan = quiet<OA::GParameterScan>(0);
        scan->settings().parameter_options = "s(5000)";
        scan->settings().population_size = 5000;
        first = scan;
    }
    else {
        auto const search = quiet<OA::GSepCmaEvolutionStrategy>(0);
        search->settings().lambda = 5000;
        first = search;
    }
    CAPTURE(first->algorithmMnemonic());
    auto const second = quiet<OA::GNelderMead>(3);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSlowHaltSphere>());
    CHECK_THROWS(go.setMaxRunDuration(Gem::Common::GHmsDuration{std::chrono::seconds(-1)}));
    go.setMaxRunDuration(Gem::Common::GHmsDuration{std::chrono::milliseconds(300)});
    first->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::hours(1)};
    go.optimize();
    CHECK(first->haltedWithinIteration().has_value());
    auto const halt = go.lastHalt().value_or(OA::Halt{});
    CHECK(halt.name == "max_run_duration");
    CHECK(halt.action == HaltAction::END_RUN);
    CHECK(second->nEvaluations() == 0);
    CHECK(go.getBestGlobalIndividual<GSlowHaltSphere>()->is_processed());
}

/******************************************************************************/

TEST_CASE(
    "the limits of the whole run are options and hold for a resumed run",
    "[oa][goptimizer][halt]"
) {
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-run-limits");
    auto const started = quiet<OA::GSepCmaEvolutionStrategy>(3);
    started->settings().checkpoint_interval = 1000;
    started->settings().checkpoint_directory = scratch.path();
    haltOf(*started);
    REQUIRE(started->nEvaluations() == 19);

    Gem::Geneva::GOptimizationDescription description;
    Gem::Common::GParserBuilder gpb;
    description.addOptions(gpb);
    Gem::Common::Testing::GCommandLine command_line(
        {"--checkpoint",
         finalCheckpointIn(scratch.path()).string(),
         "--max_run_evaluations",
         "40",
         "--max_run_duration",
         "00:10:00"}
    );
    (void)gpb.parseCommandLine(command_line.argc(), command_line.argv());
    Gem::Geneva::GOptimizer go(description);
    CHECK(go.maxRunEvaluations() == 40);
    CHECK(go.maxRunDuration() == Gem::Common::GHmsDuration{std::chrono::minutes(10)});
    auto const resumed = quiet<OA::GSepCmaEvolutionStrategy>(0);
    go.addAlgorithm(resumed);
    go.optimize();
    CHECK(nameOf(go.lastHalt()) == "max_run_evaluations");
    CHECK(resumed->nEvaluations() == 37); // with the 19 before the checkpoint
}

/******************************************************************************/

namespace {
/** @brief A GOptimizer that goes on from the final checkpoint in a directory */
std::unique_ptr<Gem::Geneva::GOptimizer> resumedFrom(std::filesystem::path const &directory) {
    Gem::Geneva::GOptimizationDescription description;
    Gem::Common::GParserBuilder gpb;
    description.addOptions(gpb);
    Gem::Common::Testing::GCommandLine command_line(
        {"--checkpoint", finalCheckpointIn(directory).string()}
    );
    (void)gpb.parseCommandLine(command_line.argc(), command_line.argv());
    return std::make_unique<Gem::Geneva::GOptimizer>(description);
}
} // namespace

TEST_CASE(
    "a resumed run keeps its minima beyond a limit on evaluations",
    "[oa][goptimizer][halt]"
) {
    // As the run without a break does: it goes on until its minima have passed and ends with its
    // result. Guards against an exception because the limit leaves its first iteration no room
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-resume-no-room");
    auto const started = quiet<OA::GSepCmaEvolutionStrategy>(3);
    started->settings().checkpoint_interval = 1000;
    started->settings().checkpoint_directory = scratch.path();
    haltOf(*started);
    auto const go = resumedFrom(scratch.path());
    auto const resumed = quiet<OA::GSepCmaEvolutionStrategy>(0);
    std::uint32_t const at_least = GENERATE(0, 10);
    std::uint64_t const limit = GENERATE(19, 22); // used up, or too few for the 6 of an iteration
    bool const of_run = GENERATE(true, false);
    resumed->settings().min_iterations = at_least;
    go->addAlgorithm(resumed);
    if(of_run) {
        go->setMaxRunEvaluations(limit);
    }
    else {
        resumed->settings().max_evaluations = limit;
    }
    REQUIRE_NOTHROW(go->optimize());
    CHECK(nameOf(go->lastHalt()) == (of_run ? "max_run_evaluations" : "max_evaluations"));
    CHECK(resumed->iteration() == (at_least == 0 ? 3 : 10));
    CHECK(resumed->nEvaluations() == (at_least == 0 ? 19 : 19 + (7 * 6)));
    CHECK(go->getBestGlobalIndividual<GSphere>()->is_processed());
}

/******************************************************************************/

TEST_CASE(
    "the algorithms behind a resumed one count what the earlier chain used",
    "[oa][goptimizer][halt]"
) {
    // The checkpoint comes from the second algorithm of a chain: 19 evaluations before it, 18 of
    // its own
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-resumed-chain");
    auto const before = quiet<OA::GSepCmaEvolutionStrategy>(3);
    auto const written = quiet<OA::GSepCmaEvolutionStrategy>(3);
    written->settings().checkpoint_interval = 1000;
    written->settings().checkpoint_directory = scratch.path();
    {
        Gem::Geneva::GOptimizer go;
        go.addAlgorithm(before);
        go.addAlgorithm(written);
        go.push_back(std::make_unique<GSphere>());
        go.optimize();
    }
    REQUIRE(before->nEvaluations() == 19);
    REQUIRE(written->nEvaluations() == 18);

    auto const go = resumedFrom(scratch.path());
    auto const resumed = quiet<OA::GSepCmaEvolutionStrategy>(4);
    auto const last = quiet<OA::GSepCmaEvolutionStrategy>(0);
    go->addAlgorithm(resumed);
    go->addAlgorithm(last);
    go->setMaxRunEvaluations(60);
    go->optimize();
    CHECK(resumed->nEvaluations() == 24);
    CHECK(last->nEvaluations() == 12); // 19 + 24 + 12, and no further 6
}

/******************************************************************************/

TEST_CASE("an algorithm that did not run has no halt of an earlier run", "[oa][goptimizer][halt]") {
    auto const first = quiet<OA::GNelderMead>(2);
    auto const second = quiet<OA::GNelderMead>(2);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());
    go.optimize();
    REQUIRE(nameOf(second->lastHalt()) == "max_iterations");
    go.registerHaltCriterion(afterIterations(1, HaltAction::END_RUN, "run"));
    go.optimize();
    CHECK(nameOf(go.lastHalt()) == "run");
    CHECK_FALSE(second->lastHalt().has_value());
}

/******************************************************************************/

TEST_CASE("a broken-off iteration counts as evaluations of the run", "[oa][goptimizer][halt]") {
    // Its time limit ends the wait for the second batch of a scan, which goes back to the state
    // before it, for its checkpoint. Its evaluations were requested all the same
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-dropped");
    auto const scan = quiet<OA::GParameterScan>(0);
    scan->settings().parameter_options = "s(100)";
    scan->settings().population_size = 10;
    scan->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(1)};
    scan->settings().checkpoint_interval = 1000;
    scan->settings().checkpoint_directory = scratch.path();
    auto const second = quiet<OA::GNelderMead>(1);
    std::uint64_t seen = 0;
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(scan);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());
    go.registerHaltCriterion(
        std::make_shared<GTestCriterion>(
            [&](OA::HaltContext const &now) -> std::optional<OA::Halt> {
                seen = now.run.evaluations;
                if(now.run.position == 0 and now.algorithm.iteration() == 1) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
                }
                return std::nullopt;
            }
        )
    );
    go.optimize();
    REQUIRE(scan->haltedWithinIteration().has_value());
    CHECK(scan->nEvaluations() == 20);
    CHECK(seen == 20 + second->nEvaluations());

    // A resumed run evaluates that batch: the checkpoint does not count it
    OA::GParameterScan resumed;
    resumed.loadCheckpoint(finalCheckpointIn(scratch.path()));
    CHECK(resumed.nEvaluations() == 10);
}

/******************************************************************************/

TEST_CASE("the time limit of the run waits for min_duration and is the widest", "[oa][halt]") {
    // Both limits have passed when the wait is asked for its reason; a scan drops the iteration, so
    // that the reason of the wait is all there is
    auto const scan = quiet<OA::GParameterScan>(0);
    scan->settings().parameter_options = "s(5000)";
    scan->settings().population_size = 5000;
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(scan);
    go.push_back(std::make_unique<GSlowHaltSphere>());
    auto const start = std::chrono::steady_clock::now();
    SECTION("over the time limit of the algorithm") {
        Gem::Common::GHmsDuration const limit{std::chrono::milliseconds(200)};
        scan->settings().max_duration = limit;
        go.setMaxRunDuration(limit);
        go.optimize();
        CHECK(nameOf(go.lastHalt()) == "max_run_duration");
        CHECK(go.lastHalt().value_or(OA::Halt{}).action == HaltAction::END_RUN);
    }
    SECTION("not before min_duration") {
        scan->settings().min_duration = Gem::Common::GHmsDuration{std::chrono::milliseconds(700)};
        go.setMaxRunDuration(Gem::Common::GHmsDuration{std::chrono::milliseconds(100)});
        go.optimize();
        CHECK(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(700));
        CHECK(nameOf(go.lastHalt()) == "max_run_duration");
    }
}

/******************************************************************************/

TEST_CASE("a quality of the run includes what was handed on", "[oa][goptimizer][halt]") {
    // The scan evaluates random points alone, none of them near the value the first algorithm found
    bool const of_run = GENERATE(false, true);
    CAPTURE(of_run);
    auto const first = quiet<OA::GSepCmaEvolutionStrategy>(60);
    auto const scan = quiet<OA::GParameterScan>(3);
    scan->settings().parameter_options = "s(1000)";
    scan->settings().population_size = 5;
    scan->registerHaltCriterion(
        std::make_shared<OA::GQualityCriterion>(
            1e-6,
            of_run ? OA::HaltScope::RUN : OA::HaltScope::ALGORITHM
        )
    );
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(scan);
    go.push_back(std::make_unique<GSphere>());
    go.optimize();
    REQUIRE(first->bestGlobalFitness().raw < 1e-6);
    CHECK(nameOf(scan->lastHalt()) == (of_run ? "quality_threshold" : "max_iterations"));
}

/******************************************************************************/

TEST_CASE("a halt has a reason and the kind of what it was reached by", "[oa][halt]") {
    SECTION("a criterion that gives no reason") {
        auto const alg = quiet<OA::GNelderMead>(5);
        alg->registerHaltCriterion(
            std::make_shared<GTestCriterion>(
                [](OA::HaltContext const &) -> std::optional<OA::Halt> { return OA::Halt{}; }
            )
        );
        CHECK(haltOf(*alg).why() == "the criterion mine is reached");
    }
    SECTION("a combination that begins with another one") {
        auto const alg = quiet<OA::GNelderMead>(5);
        using enum OA::HaltScope;
        alg->registerHaltCriterion(
            OA::allOf(
                {OA::anyOf(
                     {std::make_shared<OA::GIterationCriterion>(1000, ALGORITHM),
                      std::make_shared<OA::GQualityCriterion>(1000.)},
                     HaltAction::END_ALGORITHM
                 ),
                 std::make_shared<OA::GIterationCriterion>(2, ALGORITHM)},
                HaltAction::END_ALGORITHM
            )
        );
        CHECK(haltOf(*alg).kind == HaltKind::GOAL_REACHED);
        CHECK(alg->iteration() == 2);
    }
}

/******************************************************************************/

TEST_CASE("one criterion object has one place", "[oa][goptimizer][halt]") {
    // Guards against counters that run at double speed
    auto const calls = std::make_shared<GCallLimit>(1000);
    auto const first = quiet<OA::GNelderMead>(3);
    auto const second = quiet<OA::GNelderMead>(3);
    first->registerHaltCriterion(calls);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GSphere>());
    SECTION("twice with one algorithm") {
        first->registerHaltCriterion(calls);
        first->push_back(std::make_unique<GSphere>());
        CHECK_THROWS_WITH(first->optimize(), ContainsSubstring("calls is registered twice"));
        first->resetToOptimizationStart();
    }
    SECTION("with two algorithms") {
        second->registerHaltCriterion(calls);
    }
    SECTION("with an algorithm and the run") {
        go.registerHaltCriterion(calls);
    }
    SECTION("as a part of a part") {
        go.registerHaltCriterion(OA::allOf({OA::notReached(calls)}, HaltAction::END_ALGORITHM));
    }
    CHECK_THROWS_WITH(go.optimize(), ContainsSubstring("calls is registered twice"));
    CHECK(first->nEvaluations() == 0); // before the first algorithm begins
}

/******************************************************************************/

TEST_CASE("a run that nothing ends begins with a warning", "[oa][goptimizer][halt]") {
    auto const warnings_of = [](std::shared_ptr<OA::GOptimizationAlgorithmBase> const &alg,
                                std::function<void(Gem::Geneva::GOptimizer &)> const &set_up = {}) {
        auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        Gem::Common::GScopeExitT const reset([] { GEM_LOGGER.resetLogTargets(); });
        doInIterations(*alg, [&s = alg->settings()] { s.max_iterations = 2; });
        Gem::Geneva::GOptimizer go;
        go.addAlgorithm(alg);
        go.push_back(std::make_unique<GSphere>());
        if(set_up) {
            set_up(go);
        }
        go.optimize();
        return log->messagesWith({"Nothing but a stop request can end", alg->algorithmMnemonic()})
            .size();
    };
    using GO = Gem::Geneva::GOptimizer;
    CHECK(warnings_of(quiet<OA::GNelderMead>(0)) == 1);
    CHECK(warnings_of(quiet<OA::GNelderMead>(0), [](GO &go) { // it is switched off
              go.registerHaltCriterion(std::make_shared<OA::GStallCriterion>(0));
          }) == 1);
    CHECK(warnings_of(quiet<OA::GNelderMead>(5)) == 0);
    auto const with_file = quiet<OA::GNelderMead>(0);
    with_file->settings().termination_file = "no-such-file";
    CHECK(warnings_of(with_file) == 0);
    CHECK(warnings_of(quiet<OA::GSepCmaEvolutionStrategy>(0)) == 0); // it ends by itself
    CHECK(warnings_of(quiet<OA::GNelderMead>(0), [](GO &go) {
              go.setMaxRunEvaluations(1000);
          }) == 0);
    CHECK(warnings_of(quiet<OA::GNelderMead>(0), [](GO &go) {
              go.setMaxRunDuration(Gem::Common::GHmsDuration{std::chrono::hours(1)});
          }) == 0);
    CHECK(
        warnings_of(
            quiet<OA::GNelderMead>(0),
            [](GO &go) { // a combination counts, whatever its parts
                go.registerHaltCriterion(
                    OA::allOf({std::make_shared<OA::GStallCriterion>(0)}, HaltAction::END_RUN)
                );
            }
        ) == 0
    );
}

/******************************************************************************/

TEST_CASE("an algorithm that has done all its work ends before its minima", "[oa][halt]") {
    // Guards against a scan that begins again behind its last point, and against a limit on
    // evaluations that it then breaks
    auto const scan = quiet<OA::GParameterScan>(0);
    scan->settings().parameter_options = "d(0, -4., 4., 3)";
    scan->settings().scan_mode = OA::ScanMode::GRID;
    scan->settings().population_size = 3;
    scan->settings().min_iterations = 5;
    scan->settings().max_evaluations = GENERATE(0, 1000);
    auto const halt = haltOf(*scan);
    CHECK(halt.name == "scan_complete");
    CHECK(halt.kind == HaltKind::WORK_DONE);
    CHECK(scan->iteration() == 1);
    CHECK(scan->nEvaluations() == 3);

    auto const errors = quiet<OA::GErrorEstimation>(0);
    errors->settings().min_iterations = 5;
    CHECK(haltOf(*errors).name == "errors_estimated");
    CHECK(errors->iteration() == 1);
}

/******************************************************************************/

namespace {
/** Evaluates a number of submissions; at the next one it touches a file and returns nothing */
class GSilentConsumer final : public Gem::Courtier::GBaseConsumerT<Genome::GGenome> {
public:
    GSilentConsumer(int n_answered, std::filesystem::path file)
      : n_answered_(n_answered)
      , file_(std::move(file)) {
    }

private:
    void dispatch_(
        std::span<item_ptr> items,
        Gem::Courtier::GSubmissionPolicy const & /*policy*/,
        std::span<Gem::Courtier::GSlotReport> /*reports*/
    ) override {
        if(n_answered_-- <= 0) {
            touchLater(file_);
            return;
        }
        for(auto &item : items) {
            if(item->is_due_for_processing()) {
                item->process();
            }
        }
    }

    int n_answered_;
    std::filesystem::path file_;
};
} // namespace

TEMPLATE_TEST_CASE(
    "a strategy that a halt finds with all its samples out writes its final checkpoint",
    "[oa][halt][resume]",
    OA::GCmaEvolutionStrategy,
    OA::GSepCmaEvolutionStrategy
) {
    // Guards against the loss of the iterations since the last numbered checkpoint
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-samples-out");
    auto &registry = Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance();
    registry.setConsumer(std::make_shared<GSilentConsumer>(3, scratch.path() / "stop"));
    Gem::Common::GScopeExitT const clear([&registry] { registry.clear(); });
    auto const alg = quiet<TestType>(0);
    alg->settings().termination_file = scratch.path() / "stop";
    alg->settings().checkpoint_interval = 1000;
    alg->settings().checkpoint_directory = scratch.path() / "checkpoints";
    alg->settings().emit_termination_reason = true;
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const reset([] { GEM_LOGGER.resetLogTargets(); });
    CHECK(haltOf(*alg).name == "termination_file");
    // The log says why, as at the end of any other run
    CHECK(log->messagesWith({"run because", "was modified after the start"}).size() == 1);
    CHECK(alg->iteration() == 3);
    CHECK(alg->nEvaluations() == 25); // the 6 of the dropped iteration were requested

    auto const file = finalCheckpointIn(scratch.path() / "checkpoints");
    REQUIRE_FALSE(file.empty());
    auto const resumed = quiet<TestType>(0);
    resumed->loadCheckpoint(file);
    CHECK(resumed->iteration() == 2); // the last iteration that ran
    CHECK(resumed->nEvaluations() == 19);
    CHECK(resumed->sigma() == alg->sigma());
}

/******************************************************************************/

TEST_CASE(
    "a restart that a halt breaks off begins anew when resumed",
    "[oa][halt][resume][restart]"
) {
    // The halt finds the first samples of the second attempt out. Guards against a run without a
    // final checkpoint, which would lose what happened since the last numbered one
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-restart");
    auto const configured = [] {
        auto alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().max_stall_iterations = 2;
        alg->settings().max_restarts = 1;
        return alg;
    };
    auto const alg = configured();
    {
        auto &registry = Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance();
        registry.setConsumer(std::make_shared<GSilentConsumer>(3, scratch.path() / "stop"));
        Gem::Common::GScopeExitT const clear([&registry] { registry.clear(); });
        alg->settings().termination_file = scratch.path() / "stop";
        alg->settings().checkpoint_interval = 1000;
        alg->settings().checkpoint_directory = scratch.path() / "checkpoints";
        CHECK(haltOf(*alg, GPlain()).name == "termination_file");
    }
    CHECK(alg->nEvaluations() == 32); // 19 of the first attempt, then 13 that were requested
    auto const file = finalCheckpointIn(scratch.path() / "checkpoints");
    REQUIRE_FALSE(file.empty());

    auto const resumed = configured();
    resumed->loadCheckpoint(file);
    CHECK(resumed->iteration() == 2); // the last one of the first attempt
    CHECK(resumed->nEvaluations() == 19);
    resumed->optimize();
    REQUIRE(resumed->attempts().size() == 2);
    CHECK(resumed->attempts()[0].iterations == 3);
    CHECK(resumed->attempts()[0].evaluations == 19);
    CHECK(resumed->attempts()[1].number == 2);
    CHECK(resumed->attempts()[1].iterations == 3);
    CHECK(resumed->attempts()[1].population_size == 2 * resumed->attempts()[0].population_size);
}

/******************************************************************************/

TEST_CASE("a final checkpoint of the name of the last one stays", "[oa][halt][resume]") {
    // An algorithm goes on from its own final checkpoint and finds nothing better: the new file has
    // the name of the last one. Guards against its removal as the file it replaces
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-same-name");
    auto const alg = quiet<OA::GNelderMead>(3);
    alg->settings().checkpoint_interval = 1000;
    alg->settings().checkpoint_directory = scratch.path();
    haltOf(*alg, GPlain());
    auto const file = finalCheckpointIn(scratch.path());
    REQUIRE_FALSE(file.empty());
    alg->loadCheckpoint(file);
    alg->settings().max_iterations = 5;
    alg->optimize();
    CHECK(alg->iteration() == 5);
    CHECK(finalCheckpointIn(scratch.path()) == file);
}

/******************************************************************************/

TEST_CASE("a descent that has ended does nothing more when it is resumed", "[oa][halt][resume]") {
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-descent-ended");
    auto const alg = quiet<OA::GConjugateGradientDescent>(0);
    alg->settings().checkpoint_interval = 1000;
    alg->settings().checkpoint_directory = scratch.path();
    REQUIRE(haltOf(*alg, GPlain()).name == "no_descent");
    auto const resumed = quiet<OA::GConjugateGradientDescent>(0);
    resumed->loadCheckpoint(finalCheckpointIn(scratch.path()));
    resumed->optimize();
    CHECK(nameOf(resumed->lastHalt()) == "no_descent");
    CHECK(resumed->iteration() == alg->iteration());
}
