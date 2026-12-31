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
 * Tests of the restarts of an algorithm (the settings restarts): what a new attempt follows and what it
 * does not, that all attempts share the limits of the run, and what belongs to an attempt and what to
 * the run. The objectives are flat, so that every iteration but the first of an attempt is a stall and
 * the course of a run is known beforehand.
 */

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GLogger.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GHalt.hpp"
#include "geneva/oa/GHaltCriteria.hpp"
#include "geneva/oa/GHaltCriterion.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;
using OA::HaltAction;
using OA::HaltKind;

namespace {

/**
 * Two doubles and an integer, the same value everywhere: 1 for the first evaluations of a test, 2 for all
 * later ones. It keeps the points it evaluated.
 */
class GStandstill final : public Genome::GGenomeT<GStandstill> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "RestartTestsStandstill";

    /** What the individuals of a test share */
    struct Script {
        std::mutex mutex;
        std::size_t n_good = 1'000'000; ///< The evaluations with the value 1
        std::vector<std::pair<std::vector<double>, std::int32_t>> points; ///< Those evaluated
    };
    /** @brief The script of the running test @return It */
    static Script &script() {
        static Script the_script;
        return the_script;
    }
    /** @brief Begins a test @param n_good The evaluations with the value 1 */
    static void begin(std::size_t n_good = 1'000'000) {
        script().n_good = n_good;
        script().points.clear();
    }

    GStandstill() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(-4.).initRange(2., 2.5);
        b.add<std::int32_t>(1, Genome::Bounds<std::int32_t>{0, 1'000'000}).init(7);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        Script &s = script();
        std::scoped_lock const lock(s.mutex);
        s.points.emplace_back(
            this->parameterValues<double>(),
            this->parameterValues<std::int32_t>().front()
        );
        return {s.points.size() <= s.n_good ? 1. : 2.};
    }
};

/** Notes what a monitor sees in each iteration */
class GRestartWatcher final
  : public Gem::Common::GReflectiveInterfaceT<GRestartWatcher, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "RestartTestsWatcher";

    int n_starts = 0;                    ///< The runs it saw begin
    int n_iterations = 0;                ///< The iterations
    int n_progress = 0;                  ///< Those that improved the run
    std::set<std::size_t> parent_counts; ///< The numbers of parents of an ea

private:
    void observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &alg) override {
        if(when == Gem::Geneva::InfoMode::INIT) {
            ++n_starts;
        }
        if(when != Gem::Geneva::InfoMode::ITERATION) {
            return;
        }
        ++n_iterations;
        n_progress += alg.progress() ? 1 : 0;
        if(auto const *ea = dynamic_cast<OA::GParentChildAlgorithm const *>(&alg)) {
            parent_counts.insert(ea->nParents());
        }
    }
};

/** Counts its calls, and is reached after a number of them */
class GCountingCriterion final : public OA::GHaltCriterion {
public:
    GCountingCriterion(HaltKind kind, int limit)
      : GHaltCriterion("counting", kind)
      , limit_(limit) {
    }

    int calls = 0; ///< The calls since it began

private:
    [[nodiscard]] std::optional<OA::Halt> check_(OA::HaltContext const & /*now*/) override {
        return ++calls < limit_ ? std::nullopt : std::optional(endAlgorithm("it has counted"));
    }
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override {
        return std::make_unique<GCountingCriterion>(*this);
    }
    void startRun_() override {
        calls = 0;
    }

    int limit_;
};

/** Is never reached, and hands what it sees to a function */
class GSeeingCriterion final : public OA::GHaltCriterion {
public:
    explicit GSeeingCriterion(std::function<void(OA::HaltContext const &)> f)
      : GHaltCriterion("seeing", HaltKind::STANDSTILL)
      , f_(std::move(f)) {
    }

private:
    [[nodiscard]] std::optional<OA::Halt> check_(OA::HaltContext const &now) override {
        f_(now);
        return std::nullopt;
    }
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override {
        return std::make_unique<GSeeingCriterion>(*this);
    }

    std::function<void(OA::HaltContext const &)> f_;
};

/**
 * @brief An algorithm whose attempts end after 4 iterations on a plateau, the first and 3 stalls
 * @param restarts The setting max_restarts @param growth The setting population_growth @return It
 */
template <typename algorithm_type>
std::shared_ptr<algorithm_type> restarting(std::uint32_t restarts, double growth = 2.) {
    auto alg = std::make_shared<algorithm_type>();
    auto &s = alg->settings();
    s.max_iterations = 0;
    s.max_stall_iterations = 3;
    s.report_interval = 0;
    s.emit_termination_reason = false;
    s.max_restarts = restarts;
    s.population_growth = growth;
    if constexpr(std::derived_from<algorithm_type, OA::GEvolutionaryAlgorithm>) {
        s.population_size = 10;
        s.n_parents = 3;
    }
    else {
        s.lambda = 6; // and the start in the first iteration
    }
    return alg;
}

/** @brief Runs an algorithm on the plateau @param alg It @return The attempts it made */
std::vector<OA::Attempt> attemptsOf(OA::GOptimizationAlgorithmBase &alg) {
    alg.push_back(std::make_unique<GStandstill>());
    alg.optimize();
    return alg.attempts();
}

/** @brief The name of the halt of the last run @param alg An algorithm @return It */
std::string haltName(OA::GOptimizationAlgorithmBase const &alg) {
    return alg.lastHalt().value_or(OA::Halt{}).name;
}

} // namespace

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "after a standstill a new attempt begins with a grown population",
    "[oa][restart]",
    OA::GCmaEvolutionStrategy,
    OA::GSepCmaEvolutionStrategy,
    OA::GEvolutionaryAlgorithm
) {
    GStandstill::begin();
    auto const alg = restarting<TestType>(2);
    std::size_t const size = std::derived_from<TestType, OA::GEvolutionaryAlgorithm> ? 10 : 6;
    auto const before = alg->settings();
    for(int run = 0; run < 2; ++run) { // the second one begins with the first size again
        auto const attempts = attemptsOf(*alg);
        REQUIRE(attempts.size() == 3); // the first and max_restarts
        std::uint64_t evaluations = 0;
        for(std::size_t k = 0; k < attempts.size(); ++k) {
            CAPTURE(run, k);
            OA::Attempt const &a = attempts[k];
            CHECK(a.number == k + 1);
            CHECK(a.iterations == 4);
            CHECK(a.population_size == size << k);
            CHECK(a.best.raw == 1.);
            REQUIRE(a.halt.has_value());
            CHECK(a.halt.value_or(OA::Halt{}).name == "max_stall_iterations");
            if(size == 6) {
                CHECK(a.evaluations == 4 * a.population_size + 1);
            }
            else { // all, then the children; one that no adaption changed is not evaluated
                CHECK(a.evaluations > a.population_size);
                CHECK(a.evaluations <= a.population_size + (21 * a.population_size / 10));
            }
            evaluations += a.evaluations;
        }
        CHECK(alg->iteration() == 12);
        CHECK(alg->nEvaluations() == evaluations);
        CHECK(haltName(*alg) == "max_stall_iterations");
        CHECK(alg->settings() == before);
        alg->resetToOptimizationStart();
        CHECK(alg->attempts().empty());
    }
}

/******************************************************************************/

TEST_CASE("the population grows by the factor and is rounded down", "[oa][restart]") {
    GStandstill::begin();
    auto const growth = GENERATE(1., 1.5);
    CAPTURE(growth);
    bool const stays = growth == 1.;
    SECTION("sepcma, with a given number of parents") {
        auto const alg = restarting<OA::GSepCmaEvolutionStrategy>(2, growth);
        alg->settings().lambda = 7;
        alg->settings().mu = 7; // all of them: the parents may not grow beyond the offspring
        auto const attempts = attemptsOf(*alg);
        REQUIRE(attempts.size() == 3);
        CHECK(attempts[1].population_size == (stays ? 7U : 10U));
        CHECK(attempts[2].population_size == (stays ? 7U : 15U));
    }
    SECTION("ea: the parents grow in proportion") {
        auto const alg = restarting<OA::GEvolutionaryAlgorithm>(2, growth);
        alg->settings().sorting_mode = GENERATE(
            OA::SortingMode::MU_PLUS_NU_SINGLE,
            OA::SortingMode::MU_COMMA_NU_SINGLE,
            OA::SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE,
            OA::SortingMode::METROPOLIS_SINGLE
        );
        alg->settings().step_control =
            GENERATE(OA::StepControl::SELF_ADAPT_SCALED, OA::StepControl::CSA);
        alg->settings().report_interval = 1;
        auto const watcher = std::make_shared<GRestartWatcher>();
        alg->registerMonitor(watcher);
        auto const attempts = attemptsOf(*alg);
        REQUIRE(attempts.size() == 3);
        CHECK(attempts[1].population_size == (stays ? 10U : 15U));
        CHECK(attempts[2].population_size == (stays ? 10U : 22U));
        CHECK(
            watcher->parent_counts ==
            (stays ? std::set<std::size_t>{3} : std::set<std::size_t>{3, 4, 6})
        );
        CHECK(watcher->n_starts == 1); // one run
        CHECK(watcher->n_iterations == 12);
    }
}

/******************************************************************************/

TEST_CASE("without restarts a run is one attempt", "[oa][restart]") {
    GStandstill::begin();
    CHECK(OA::GOptimizationAlgorithmSettings{}.max_restarts == 0);
    auto const alg = restarting<OA::GSepCmaEvolutionStrategy>(0);
    CHECK(alg->attempts().empty());
    auto const attempts = attemptsOf(*alg);
    REQUIRE(attempts.size() == 1);
    CHECK(attempts[0].iterations == alg->iteration());
    CHECK(attempts[0].evaluations == alg->nEvaluations());
    CHECK(attempts[0].population_size == 6);
}

/******************************************************************************/

TEST_CASE("only a standstill leads to a restart", "[oa][goptimizer][restart]") {
    GStandstill::begin();
    auto const alg = restarting<OA::GSepCmaEvolutionStrategy>(5);
    auto &s = alg->settings();
    std::string expected;
    SECTION("not a limit") {
        s.max_iterations = 2;
        expected = "max_iterations";
    }
    SECTION("not a limit reached in the iteration of the standstill") {
        s.max_iterations = 4;
        expected = "max_iterations";
    }
    SECTION("not a quality") {
        s.quality_threshold = 1.;
        expected = "quality_threshold";
    }
    SECTION("not a quality that waited for the minima as the standstill did") {
        s.quality_threshold = 1.;
        s.min_iterations = 4;
        expected = "max_stall_iterations"; // which is asked first
    }
    SECTION("not a time that has passed when the attempt would begin") {
        s.max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(1)};
        alg->registerHaltCriterion( // asked behind the settings, which have found the standstill
            std::make_shared<GSeeingCriterion>([](OA::HaltContext const &now) {
                if(now.algorithm.iteration() == 4) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
                }
            })
        );
        expected = "max_stall_iterations";
    }
    SECTION("not a limit of the program behind the standstill") {
        alg->registerHaltCriterion(std::make_shared<GCountingCriterion>(HaltKind::LIMIT, 4));
        expected = "max_stall_iterations";
    }
    SECTION("not a standstill that is to end the run") {
        alg->registerHaltCriterion(std::make_shared<OA::GStallCriterion>(2, HaltAction::END_RUN));
        expected = "max_stall_iterations";
        CHECK(attemptsOf(*alg).size() == 1);
        CHECK(alg->iteration() == 3);
        return;
    }
    CHECK(attemptsOf(*alg).size() == 1);
    CHECK(haltName(*alg) == expected);
}

/******************************************************************************/

TEST_CASE("the attempts share the limits of the run", "[oa][goptimizer][restart]") {
    // 7 + 3 * 6 = 25 evaluations in the first attempt; the second one begins with 13
    GStandstill::begin();
    auto const alg = restarting<OA::GSepCmaEvolutionStrategy>(9);
    bool const fits = GENERATE(false, true);
    std::uint64_t const limit = fits ? 38 : 37;
    CAPTURE(fits);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(alg);
    go.push_back(std::make_unique<GStandstill>());

    std::string name = "max_evaluations";
    SECTION("that of the algorithm") {
        alg->settings().max_evaluations = limit;
    }
    SECTION("that of the whole run") {
        go.setMaxRunEvaluations(limit);
        name = "max_run_evaluations";
    }
    SECTION("one of the program") {
        alg->registerHaltCriterion(
            std::make_shared<OA::GEvaluationCriterion>(limit, OA::HaltScope::ALGORITHM)
        );
    }
    go.optimize();
    if(fits) {
        REQUIRE(alg->attempts().size() == 2);
        CHECK(alg->attempts()[1].iterations == 1);
        CHECK(alg->nEvaluations() == 38);
        CHECK(haltName(*alg) == name);
    }
    else {
        CHECK(alg->attempts().size() == 1);
        CHECK(alg->nEvaluations() == 25);
        CHECK(haltName(*alg) == "max_stall_iterations");
    }
}

/******************************************************************************/

TEST_CASE("the iterations of all attempts count together", "[oa][restart]") {
    GStandstill::begin();
    auto const alg = restarting<OA::GEvolutionaryAlgorithm>(9);
    alg->settings().max_iterations = 6;
    auto const attempts = attemptsOf(*alg);
    REQUIRE(attempts.size() == 2);
    CHECK(attempts[1].iterations == 2);
    CHECK(alg->iteration() == 6);
    CHECK(haltName(*alg) == "max_iterations");
}

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "the best of an earlier attempt stays the result",
    "[oa][goptimizer][restart]",
    OA::GCmaEvolutionStrategy,
    OA::GEvolutionaryAlgorithm
) {
    // The first iteration alone finds the value 1
    GStandstill::begin(6);
    auto const alg = restarting<TestType>(2);
    alg->settings().report_interval = 1;
    auto const watcher = std::make_shared<GRestartWatcher>();
    alg->registerMonitor(watcher);
    std::vector<std::pair<std::uint32_t, double>> seen; // the attempt and its best
    alg->registerHaltCriterion(
        std::make_shared<GSeeingCriterion>([&seen](OA::HaltContext const &now) {
            seen.emplace_back(now.attempt.number, now.attempt.best.raw);
            CHECK(now.run.best.raw == 1.);
            CHECK(now.algorithm.bestGlobalFitness().raw == 1.);
        })
    );
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(alg);
    go.push_back(std::make_unique<GStandstill>());
    go.optimize();

    REQUIRE(alg->attempts().size() == 3);
    CHECK(alg->attempts()[0].best.raw == 1.);
    CHECK(alg->attempts()[1].best.raw == 2.);
    CHECK(alg->attempts()[2].best.raw == 2.);
    CHECK(alg->bestGlobalFitness().raw == 1.);
    CHECK(go.getBestGlobalIndividual<GStandstill>()->rawFitness(0) == 1.);
    CHECK(watcher->n_progress == 1); // a better value of a later attempt is none of the run
    CHECK(seen.front() == std::pair(std::uint32_t{1}, 1.));
    CHECK(seen.back() == std::pair(std::uint32_t{3}, 2.));
}

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "a new attempt starts inside the initialization ranges",
    "[oa][restart]",
    OA::GCmaEvolutionStrategy,
    OA::GSepCmaEvolutionStrategy,
    OA::GEvolutionaryAlgorithm
) {
    // The individual given stands at -4, outside the range [2, 2.5) of the random starts
    constexpr bool IS_EA = std::derived_from<TestType, OA::GEvolutionaryAlgorithm>;
    GStandstill::begin();
    auto const alg = restarting<TestType>(1);
    if constexpr(not IS_EA) {
        alg->settings().initial_sigma = 1e-6; // the samples stay at the start
    }
    auto const attempts = attemptsOf(*alg);
    REQUIRE(attempts.size() == 2);
    auto const &points = GStandstill::script().points;
    REQUIRE(points.size() == alg->nEvaluations());

    auto const is_drawn = [](auto const &point) {
        return std::ranges::all_of(point.first, [](double x) { return x > 1.9 && x < 2.6; });
    };
    auto const second = points.begin() + static_cast<std::ptrdiff_t>(attempts[0].evaluations);
    if constexpr(IS_EA) {
        // The parents are drawn; the children are made from them
        CHECK(std::ranges::count_if(second, points.end(), is_drawn) >= 6);
    }
    else {
        CHECK(std::ranges::none_of(points.begin(), second, is_drawn));
        CHECK(std::ranges::all_of(second, points.end(), is_drawn));
        // They leave an integer as it is, in every attempt
        CHECK(std::ranges::all_of(points, [](auto const &point) { return point.second == 7; }));
    }
    CHECK(std::ranges::none_of(second, points.end(), [](auto const &point) {
        return point.first == std::vector<double>{-4., -4.};
    }));
}

/******************************************************************************/

TEST_CASE("the algorithm behind goes on after the last attempt", "[oa][goptimizer][restart]") {
    GStandstill::begin();
    auto const first = restarting<OA::GSepCmaEvolutionStrategy>(1);
    auto const second = std::make_shared<OA::GNelderMead>();
    second->settings().max_iterations = 2;
    second->settings().report_interval = 0;
    std::uint32_t iterations = 0;
    std::string previous;
    second->registerHaltCriterion(
        std::make_shared<GSeeingCriterion>([&](OA::HaltContext const &now) {
            iterations = now.run.iterations;
            previous = now.run.previous_halt.value_or(OA::Halt{}).name;
        })
    );
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GStandstill>());
    go.optimize();
    CHECK(first->attempts().size() == 2);
    CHECK(second->attempts().size() == 1);
    CHECK(iterations == 10);
    CHECK(previous == "max_stall_iterations");
}

/******************************************************************************/

TEST_CASE("a criterion of a standstill begins anew with an attempt", "[oa][restart]") {
    GStandstill::begin();
    auto const alg = restarting<OA::GSepCmaEvolutionStrategy>(2);
    SECTION("by itself or as a part") {
        alg->settings().max_stall_iterations = 0;
        std::shared_ptr<OA::GHaltCriterion> criterion =
            std::make_shared<GCountingCriterion>(HaltKind::STANDSTILL, 5);
        if(GENERATE(false, true)) {
            criterion = OA::allOf({criterion}, HaltAction::END_ALGORITHM);
        }
        alg->registerHaltCriterion(criterion);
        auto const attempts = attemptsOf(*alg);
        REQUIRE(attempts.size() == 3);
        CHECK(attempts[1].iterations == 5);
        CHECK(attempts[2].iterations == 5);
    }
    SECTION("one of a limit counts through all attempts, each iteration once") {
        auto const calls = std::make_shared<GCountingCriterion>(HaltKind::LIMIT, 1000);
        alg->registerHaltCriterion(calls);
        CHECK(attemptsOf(*alg).size() == 3);
        CHECK(calls->calls == 12);
    }
}

/******************************************************************************/

TEST_CASE("the log has one line for a restart", "[oa][restart]") {
    GStandstill::begin();
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const reset([] { GEM_LOGGER.resetLogTargets(); });
    auto const n_lines = [&log](std::uint32_t restarts) {
        auto const alg = restarting<OA::GEvolutionaryAlgorithm>(restarts);
        alg->settings().emit_termination_reason = true;
        std::size_t const before = log->messagesWith({""}).size();
        attemptsOf(*alg);
        return log->messagesWith({""}).size() - before;
    };
    std::size_t const without = n_lines(0);
    CHECK(n_lines(2) == without + 2);
    CHECK(log->messagesWith({"Attempt 1 of the algorithm ea", "population of 20"}).size() == 1);
}

/******************************************************************************/

TEST_CASE("restarts are refused where they are not supported", "[oa][restart]") {
    auto const alg = restarting<OA::GSepCmaEvolutionStrategy>(1);
    SECTION("by the algorithms that cannot begin anew") {
        std::set<std::string> accepting;
        for(auto const &provider : Gem::Geneva::oaFactoryStore()->values()) {
            auto const made = provider->provide();
            made->settings().max_restarts = 1;
            try {
                made->checkSettings();
                accepting.insert(made->algorithmMnemonic());
            }
            catch(Gem::Common::GException const &e) {
                CHECK_THAT(e.what(), ContainsSubstring("cannot be restarted"));
            }
        }
        CHECK(accepting == std::set<std::string>{"cmaes", "ea", "sepcma"});
        OA::GMetaEvolutionaryAlgorithm meta;
        meta.settings().max_restarts = 1;
        CHECK_THROWS_WITH(meta.checkSettings(), ContainsSubstring("cannot be restarted"));
    }
    SECTION("with checkpoints") {
        alg->settings().checkpoint_interval = 1;
        CHECK_THROWS_WITH(attemptsOf(*alg), ContainsSubstring("does not hold the attempts"));
    }
    SECTION("in a resumed run") {
        Gem::Common::Testing::GScratchDirectory const scratch("geneva-restart-resume");
        auto const writes = restarting<OA::GSepCmaEvolutionStrategy>(0);
        writes->push_back(std::make_unique<GStandstill>());
        writes->optimize();
        auto const file = scratch.path() / "checkpoint";
        writes->saveCheckpoint(file);
        alg->loadCheckpoint(file);
        CHECK(alg->settings().max_restarts == 1); // the wish of this job
        CHECK_THROWS_WITH(alg->optimize(), ContainsSubstring("resumed from a checkpoint"));
    }
    SECTION("with a population that shrinks or grows by itself") {
        alg->settings().population_growth = 0.5;
        CHECK_THROWS_WITH(alg->checkSettings(), ContainsSubstring("it must be at least 1"));
        auto const ea = restarting<OA::GEvolutionaryAlgorithm>(1);
        ea->settings().growth_rate = 2;
        ea->settings().max_population_size = 30;
        CHECK_THROWS_WITH(ea->checkSettings(), ContainsSubstring("grows within an attempt"));
    }
}
