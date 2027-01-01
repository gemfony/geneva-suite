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
 * @brief Tests of the final rating of the meta-EA: after the last meta-iteration the settings in the
 * archive of the bests are rated anew, ordered by these ratings alone, and the best one is rated once
 * more for the value that is reported; and when it is left out or cut short. The umbrella follows a
 * script, so every value is known.
 */

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/GExceptions.hpp"
#include "common/GFileExchangeRun.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GStopRequest.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"

#include "GStopCase.hpp"

using namespace Gem::Geneva;

namespace {

namespace Fs = std::filesystem;

/** @brief What a test asks of the umbrellas, and what they saw */
struct Script {
    std::size_t factor = 3;                    ///< Their finalRatingFactor()
    std::chrono::milliseconds pause{0};        ///< What an evaluation of the search takes
    std::size_t bad_rating = 0;                ///< The final rating that fails (from 1; 0: none)
    bool stops = false;                        ///< Whether it fails since a stop was requested
    std::atomic<std::size_t> n_ratings{0};     ///< The final ratings begun
    std::atomic<std::uint32_t> iteration{999}; ///< The meta-iteration the last of them had
};
Script g_script; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/**
 * @brief An umbrella whose setting x is 1, 2 or 3 in the start individuals; any other x, that of a
 * child, is much worse in every rating
 */
class GScriptedUmbrella
  : public Genome::GGenomeT<GScriptedUmbrella>
  , public OA::GMetaUmbrellaI {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "MetaTestsScriptedUmbrella";

    /** @brief The constructor @param x The setting @param n_results The number of criteria */
    explicit GScriptedUmbrella(double x = 9., std::size_t n_results = 1) {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{0., 10.}).init(x);
        this->setGenome(b.build());
        this->setNumberOfResults(n_results);
    }

    [[nodiscard]] std::size_t maxConcurrentEvaluations() const override {
        return 1; // so that the ratings come in the order of the archive
    }
    [[nodiscard]] double iterationCost(std::uint32_t /* meta_iteration */) const override {
        return 1.;
    }
    [[nodiscard]] std::vector<std::pair<std::string, double>> knobs() const override {
        return {{"x", this->x_()}};
    }
    [[nodiscard]] std::size_t finalRatingFactor() const override {
        return g_script.factor;
    }
    [[nodiscard]] std::vector<double> finalRating() const override {
        std::size_t const n = ++g_script.n_ratings;
        g_script.iteration = this->assignedIteration();
        if(n == g_script.bad_rating) {
            if(g_script.stops) {
                Gem::Common::requestStop();
                OA::throwSubRunInterrupted(class_name);
            }
            throw Gem::Common::GException("the rating fails, as the test asks");
        }
        // The setting that looked best is the worst of the three; the fourth rating is the second one
        // of the winner
        return this->results_(n > 3 ? std::array{61., 58., 62.} : std::array{60., 50., 55.});
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        std::this_thread::sleep_for(g_script.pause);
        return this->results_({10., 20., 30.});
    }

private:
    [[nodiscard]] double x_() const {
        return this->parameterValues<double>().at(0);
    }
    /** @brief The value of this setting @param values Those of 1, 2 and 3 @return The results */
    [[nodiscard]] std::vector<double> results_(std::array<double, 3> const &values) const {
        double value = 1000. + this->x_();
        for(std::size_t i = 0; i < values.size(); ++i) {
            if(std::abs(this->x_() - static_cast<double>(i + 1)) < 1e-9) {
                value = values.at(i);
            }
        }
        std::vector<double> results(
            this->numberOfResults(),
            -value
        ); // the second criterion, if any
        results.front() = value;
        return results;
    }
};

/** @brief The start of a test: a fresh script */
void resetScript() {
    g_script.factor = 3;
    g_script.pause = std::chrono::milliseconds(0);
    g_script.bad_rating = 0;
    g_script.stops = false;
    g_script.n_ratings = 0;
    g_script.iteration = 999;
}

/**
 * @brief A meta-EA of the settings @p xs as parents and two children, whose archive holds as many
 * settings as there are parents, of two meta-iterations: 3 + 2 + 2 evaluations with three parents
 * @param xs The settings @param n_results The number of criteria
 * @return It
 */
std::shared_ptr<OA::GMetaEvolutionaryAlgorithm>
scriptedMetaEA(std::vector<double> const &xs = {1., 2., 3.}, std::size_t n_results = 1) {
    auto meta = std::make_shared<OA::GMetaEvolutionaryAlgorithm>();
    auto &s = meta->settings();
    s.population_size = xs.size() + 2;
    s.n_parents = xs.size();
    s.n_record_best_individuals = xs.size();
    s.max_iterations = 2;
    s.max_stall_iterations = 0;
    s.report_interval = 0;
    s.sorting_mode = OA::SortingMode::MU_PLUS_NU_SINGLE;
    for(double const x : xs) {
        meta->push_back(std::make_unique<GScriptedUmbrella>(x, n_results));
    }
    return meta;
}

/** @brief The settings and values in the archive, best first */
std::vector<std::pair<double, double>> archiveOf(OA::GMetaEvolutionaryAlgorithm const &meta) {
    std::vector<std::pair<double, double>> entries;
    meta.visitBestGlobalIndividuals([&entries](Genome::GGenome const &ind) {
        // Rounded: the value of a bounded parameter comes back from its internal coordinate
        entries.emplace_back(
            std::round(ind.parameterValues<double>().at(0) * 1e6) / 1e6,
            ind.rawFitness(0)
        );
    });
    return entries;
}

using entries_type = std::vector<std::pair<double, double>>;
entries_type const SEARCHED{{1., 10.}, {2., 20.}, {3., 30.}}; ///< The archive as the search left it
entries_type const RATED{{2., 50.}, {3., 55.}, {1., 60.}};    ///< The archive after the rating

/** @brief Keeps the log of a test in a target of its own */
class GLogOfTest {
public:
    GLogOfTest() {
        GEM_LOGGER.addLogTarget(log_);
    }
    /** @brief How many messages contain @p part */
    [[nodiscard]] std::size_t count(std::string_view part) const {
        return log_->messagesWith({part}).size();
    }

private:
    std::shared_ptr<Gem::Common::Testing::GCapturedLog> log_ =
        std::make_shared<Gem::Common::Testing::GCapturedLog>();
    Gem::Common::GScopeExitT<void (*)()> reset_{[] { GEM_LOGGER.resetLogTargets(); }};
};

} // namespace

/******************************************************************************/

TEST_CASE("Meta-EA: the best settings are rated again after the search", "[geneva][meta]") {
    // Guards against a run that reports the best of many noisy ratings and chooses the luckiest
    // setting. The last population, which holds the three settings with their old ratings, does not
    // displace the new ones
    resetScript();
    GLogOfTest const log;
    auto const meta = scriptedMetaEA();
    meta->optimize();
    CHECK(archiveOf(*meta) == RATED);
    CHECK(meta->bestGlobalFitness() == Fitness{58., 58.}); // the second rating of the winner
    CHECK(g_script.n_ratings == 4);
    CHECK(g_script.iteration == 1); // the last meta-iteration, whose budget they get
    CHECK(meta->nEvaluations() == 7 + 4);
    CHECK(
        log.count("has the value 58 in an independent rating (50 in the one it was chosen by") == 1
    );

    SECTION("a second run of the same object rates its own bests") {
        g_script.n_ratings = 0;
        meta->optimize();
        CHECK(archiveOf(*meta) == RATED);
        CHECK(meta->bestGlobalFitness() == Fitness{58., 58.});
    }
}

TEST_CASE("Meta-EA: a setting found twice is rated once", "[geneva][meta]") {
    // The archive keeps a setting once per value it got in the search
    resetScript();
    auto const meta = scriptedMetaEA({1., 2., 3.});
    meta->settings().n_record_best_individuals = 4;
    auto evaluated = std::make_unique<GScriptedUmbrella>(1.);
    evaluated->process([](Genome::GGenome const &) { return std::vector<double>{5.}; });
    meta->push_back(std::move(evaluated));
    meta->settings().population_size = 6;
    meta->settings().n_parents = 4;
    meta->optimize();
    CHECK(archiveOf(*meta) == RATED);
    CHECK(g_script.n_ratings == 4);
}

TEST_CASE("Meta-EA: the final rating is left out", "[geneva][meta]") {
    resetScript();
    GLogOfTest const log;
    std::size_t said = 1;
    auto const meta = scriptedMetaEA();
    SECTION("with the factor 0, without a word") {
        g_script.factor = 0;
        said = 0;
    }
    SECTION("where the limit on evaluations leaves room for less than all of it") {
        meta->settings().max_evaluations = 10;
    }
    SECTION("where it would end beyond max_duration") {
        // Four ratings of 20 ms times the factor: more than a day
        g_script.pause = std::chrono::milliseconds(20);
        g_script.factor = 1'000'000'000;
        meta->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::hours(1)};
    }
    meta->optimize();
    CHECK(archiveOf(*meta) == SEARCHED);
    CHECK(meta->bestGlobalFitness() == Fitness{10., 10.});
    CHECK(g_script.n_ratings == 0);
    CHECK(meta->nEvaluations() == 7);
    CHECK(log.count("are not rated again") == said);
}

TEST_CASE("Meta-EA: the final rating keeps the limits of the whole run", "[geneva][meta]") {
    resetScript();
    GLogOfTest const log;
    g_script.pause = std::chrono::milliseconds(20);
    g_script.factor = 1'000'000'000;
    auto const meta = scriptedMetaEA();
    GOptimizer go;
    for(double const x : {1., 2., 3.}) {
        go.push_back(std::make_unique<GScriptedUmbrella>(x));
    }
    meta->resetToOptimizationStart();
    go.addAlgorithm(meta);
    go.setMaxRunDuration(Gem::Common::GHmsDuration{std::chrono::hours(1)});
    go.optimize();
    CHECK(g_script.n_ratings == 0);
    CHECK(archiveOf(*meta) == SEARCHED);
    CHECK(log.count("s are left for the whole run") == 1);
}

TEST_CASE("Meta-EA: a Pareto front is not rated again", "[geneva][meta]") {
    resetScript();
    GLogOfTest const log;
    auto const meta = scriptedMetaEA({1., 2., 3.}, 2);
    meta->settings().sorting_mode = OA::SortingMode::MU_PLUS_NU_PARETO;
    meta->optimize();
    CHECK(g_script.n_ratings == 0);
    CHECK(log.count("a PARETO sorting mode has no single best") == 1);
}

TEST_CASE("Meta-EA: a final rating that fails changes nothing", "[geneva][meta]") {
    resetScript();
    GLogOfTest const log;
    SECTION("within the ratings of the archive") {
        g_script.bad_rating = 2;
    }
    SECTION("in the second rating of the best") {
        g_script.bad_rating = 4;
    }
    auto const meta = scriptedMetaEA();
    REQUIRE_NOTHROW(meta->optimize());
    CHECK(archiveOf(*meta) == SEARCHED);
    CHECK(meta->bestGlobalFitness() == Fitness{10., 10.});
    CHECK(log.count("the rating fails, as the test asks") == 1);
}

TEST_CASE(
    "Meta-EA: a stop request during the final rating changes nothing",
    "[.meta-stop-rating]"
) {
    if(not Gem::Tests::inProcessOfItsOwn("[.meta-stop-rating]")) {
        return;
    }
    // A run in each process: the request stays. The second rating of the best is the harder case, as
    // every setting of the archive has its rating by then
    resetScript();
    GLogOfTest const log;
    g_script.bad_rating = 4;
    g_script.stops = true;
    auto const meta = scriptedMetaEA();
    REQUIRE_NOTHROW(meta->optimize());
    CHECK(g_script.n_ratings == 4);
    CHECK(archiveOf(*meta) == SEARCHED);
    CHECK(meta->bestGlobalFitness() == Fitness{10., 10.});
    CHECK(log.count("was cut short") == 1);

    // After a stop no rating begins
    g_script.n_ratings = 0;
    scriptedMetaEA()->optimize();
    CHECK(g_script.n_ratings == 0);
}

TEST_CASE("Meta-EA: a checkpoint holds the ratings of the search", "[geneva][meta]") {
    // The final checkpoint is written before the rating, so a run resumed from it goes on with the
    // search and is rated once, at its own end
    resetScript();
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-final-rating");
    auto const meta = scriptedMetaEA();
    meta->settings().checkpoint_interval = 1000;
    meta->settings().checkpoint_directory = dir.path() / "checkpoints";
    meta->optimize();
    CHECK(archiveOf(*meta) == RATED);

    auto const resumed = scriptedMetaEA();
    resumed->loadCheckpoint(Fs::directory_iterator(dir.path() / "checkpoints")->path());
    CHECK(archiveOf(*resumed) == SEARCHED);
    CHECK(resumed->bestGlobalFitness() == Fitness{10., 10.});
    resumed->settings().max_iterations = 3;
    g_script.n_ratings = 0;
    resumed->optimize();
    CHECK(g_script.n_ratings == 4);
    CHECK(archiveOf(*resumed) == RATED);
    CHECK(resumed->bestGlobalFitness() == Fitness{58., 58.});
}
