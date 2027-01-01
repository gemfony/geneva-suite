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

#include <boost/json.hpp>

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GExceptions.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GLogger.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GSettings.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GHalt.hpp"
#include "geneva/oa/GHaltCriteria.hpp"
#include "geneva/oa/GHaltCriterion.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPopulationTools.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;
using OA::HaltAction;
using OA::HaltKind;

namespace {

/**
 * Two doubles and an integer, the same value everywhere: 1 for the first evaluations of a test, another one
 * (2) for all later ones. It keeps the points it evaluated.
 */
class GStandstill final : public Genome::GGenomeT<GStandstill> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "RestartTestsStandstill";

    /** What the individuals of a test share */
    struct Script {
        std::mutex mutex;
        std::size_t n_good = 1'000'000; ///< The evaluations with the value 1
        double later = 2.;              ///< The value of all behind them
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
        script().later = 2.;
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
        return {s.points.size() <= s.n_good ? 1. : s.later};
    }
};

/** Two criteria: (1, 2) for the first evaluations of a test (GStandstill::begin()), (2, 1) for the rest */
class GTradeOff final : public Genome::GGenomeT<GTradeOff> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "RestartTestsTradeOff";

    GTradeOff() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.});
        this->setGenome(b.build());
        this->setNumberOfResults(2);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto &s = GStandstill::script();
        std::scoped_lock const lock(s.mutex);
        s.points.emplace_back(this->parameterValues<double>(), 0);
        return s.points.size() <= s.n_good ? std::vector{1., 2.} : std::vector{2., 1.};
    }
};

/** The settings of GDraws: nothing of its own but the submission */
struct GDrawsSettings : OA::GOptimizationAlgorithmSettings {
    Gem::Courtier::GSubmissionPolicy submission = Gem::Courtier::GSubmissionPolicy::allValues();

    static auto keys() {
        return std::tuple_cat(
            OA::GOptimizationAlgorithmSettings::keys(),
            std::make_tuple(Gem::Common::settingBlock("submission", &GDrawsSettings::submission))
        );
    }
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const {
        OA::GOptimizationAlgorithmSettings::check();
    }
    bool operator==(const GDrawsSettings &) const = default;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/**
 * An algorithm of a user, which knows nothing of restarts: it draws 4 points, and in later iterations so
 * many of them anew as a test asks for
 */
class GDraws final : public OA::GOptimizationAlgorithmT<GDraws> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::makeMember("settings_", self.settings_));
    }

public:
    static constexpr std::string_view class_name = "RestartTestsDraws";
    static constexpr std::string_view oa_algorithm_name = "Draws";
    static constexpr std::string_view oa_mnemonic = "draws";
    using personality_traits_type = OA::GPositionPersonalityTraits;
    using settings_type = GDrawsSettings;

    [[nodiscard]] settings_type &settings() override {
        return settings_;
    }
    [[nodiscard]] const settings_type &settings() const override {
        return settings_;
    }

    std::uint64_t first_announced = 4; ///< What it announces for the first iteration of an attempt
    std::size_t n_later = 4;           ///< The points it draws in a later iteration

private:
    Gem::Geneva::Fitness cycleLogic_() override {
        std::size_t const n_drawn = this->inFirstIteration() ? this->size() : n_later;
        for(auto &ind : this->population() | std::views::take(n_drawn)) {
            ind->randomInit(Gem::Geneva::ActivityMode::ALL);
        }
        this->evaluatePopulation_();
        return OA::bestFitness(this->population());
    }
    void evaluatePopulation_() override {
        this->workOnPopulation(0, this->size());
    }
    void adjustPopulation_() override {
        this->resizePopulation_(4, OA::SlotFill::CLONE);
    }
    [[nodiscard]] std::size_t configuredPopulationSize_() const override {
        return 4;
    }
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override {
        return this->inFirstIteration() ? first_announced : n_later;
    }

    settings_type settings_;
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

/** Counts its calls, and is reached at a number of them: once, or from then on */
class GCountingCriterion final : public OA::GHaltCriterion {
public:
    GCountingCriterion(HaltKind kind, int limit, bool once = false)
      : GHaltCriterion("counting", kind)
      , limit_(limit)
      , once_(once) {
    }

    int calls = 0; ///< The calls since it began

private:
    [[nodiscard]] std::optional<OA::Halt> check_(OA::HaltContext const & /*now*/) override {
        ++calls;
        bool const is_reached = once_ ? calls == limit_ : calls >= limit_;
        return is_reached ? std::optional(endAlgorithm("it has counted")) : std::nullopt;
    }
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override {
        return std::make_unique<GCountingCriterion>(*this);
    }
    void startRun_() override {
        calls = 0;
    }

    int limit_;
    bool once_;
};

/**
 * Evaluates whole submissions, and of the last one some items; it then touches a file and gives the others
 * back without a result. It notes who submits and who is forgotten
 */
class GPartialConsumer final : public Gem::Courtier::GBaseConsumerT<Genome::GGenome> {
public:
    /** @brief Evaluates everything */
    GPartialConsumer() = default;
    /** @param n_whole The whole submissions @param n_last The items of the last one @param file The file */
    GPartialConsumer(int n_whole, std::size_t n_last, std::filesystem::path file)
      : n_whole_(n_whole)
      , n_last_(n_last)
      , file_(std::move(file)) {
    }

    void forgetSubmitter(Gem::Courtier::SUBMISSION_UUID_TYPE const &submitter) noexcept override {
        forgotten.insert(submitter);
    }

    std::set<Gem::Courtier::SUBMISSION_UUID_TYPE> submitters; ///< Those that submitted
    std::set<Gem::Courtier::SUBMISSION_UUID_TYPE> forgotten;  ///< Those that were forgotten

private:
    void dispatch_(
        std::span<item_ptr> items,
        Gem::Courtier::GSubmissionPolicy const &policy,
        std::span<Gem::Courtier::GSlotReport> /*reports*/
    ) override {
        submitters.insert(policy.submitter);
        bool const is_last = file_ && n_whole_-- <= 0;
        std::size_t n_done = 0;
        for(auto &item : items) {
            if(item->is_due_for_processing() && (not is_last || n_done < n_last_)) {
                item->process();
                ++n_done;
            }
        }
        if(is_last) {
            Gem::Common::touchTime(*file_);
            std::filesystem::last_write_time(
                *file_,
                std::filesystem::file_time_type::clock::now() + std::chrono::hours(1)
            );
        }
    }

    int n_whole_ = 0;
    std::size_t n_last_ = 0;
    std::optional<std::filesystem::path> file_; ///< Not set: every submission is whole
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
 * @brief An algorithm whose attempts end after 4 iterations on a plateau, the first and 3 stalls (a
 * descent may find earlier that it has nothing left to try)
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
    if constexpr(requires { s.population_growth; }) {
        s.population_growth = growth;
    }
    if constexpr(requires { s.n_parents; }) {
        s.population_size = 10;
        s.n_parents = 3;
    }
    else if constexpr(requires { s.lambda; }) {
        s.lambda = 6; // and the start in the first iteration
    }
    else if constexpr(requires { s.n_neighborhoods; }) {
        s.n_neighborhoods = 2;
        s.n_neighborhood_members = 3;
    }
    else if constexpr(requires { s.swarm_size; }) {
        s.swarm_size = 6;
    }
    else if constexpr(requires { s.archive_size; }) {
        s.archive_size = 6;
        s.n_ants = 2;
    }
    return alg;
}

/** @brief Runs an algorithm on the plateau @param alg It @return The attempts it made */
std::vector<OA::Attempt> attemptsOf(OA::GOptimizationAlgorithmBase &alg) {
    alg.push_back(std::make_unique<GStandstill>());
    alg.optimize();
    return alg.attempts();
}

/**
 * @brief Notes the state of an algorithm where its first attempt is ready to begin, and where every
 * later one is. It is no criterion of a standstill, and never reached
 */
class GStateAtStart final : public OA::GHaltCriterion {
public:
    explicit GStateAtStart(OA::GOptimizationAlgorithmBase const &alg)
      : GHaltCriterion("state_at_start", HaltKind::LIMIT)
      , alg_(&alg) {
    }

    std::vector<std::string> states; ///< In JSON, as a checkpoint holds it

private:
    [[nodiscard]] std::optional<OA::Halt> check_(OA::HaltContext const & /*now*/) override {
        return std::nullopt;
    }
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override {
        return std::make_unique<GStateAtStart>(*this);
    }
    void note() {
        states.push_back(alg_->toString(Gem::Common::SerializationMode::JSON));
    }
    void startRun_() override {
        note();
    }
    void startAttempt_() override {
        note();
    }

    OA::GOptimizationAlgorithmBase const *alg_;
};

/**
 * @brief Writes each value of a JSON document with its path, without what belongs to the run and with a
 * mark in place of every random number
 * @param v The value @param path Its path @param lines Takes the lines
 */
void listState(
    boost::json::value const &v,
    std::string const &path,
    std::vector<std::string> &lines
) {
    static std::set<std::string_view> const OF_THE_RUN{
        "iteration_",
        "assigned_iteration_",
        "submission_uuid_hi",
        "submission_uuid_lo",
        "start_iteration_",
        "n_evaluations_",
        "best_global_individuals_pq_",
        "best_known_primary_fitness_",
        "best_current_primary_fitness_",
        "attempts_",
        "attempt_number_",
        "attempt_start_iteration_",
        "attempt_start_evaluations_",
        "halted_"
    };
    if(v.is_object()) {
        for(auto const &[name, inner] : v.as_object()) {
            if(not OF_THE_RUN.contains(std::string_view(name)) &&
               not std::string_view(name).ends_with("processing_time_")) {
                listState(inner, path + "/" + std::string(name), lines);
            }
        }
    }
    else if(v.is_array()) {
        for(auto const &inner : v.as_array()) {
            listState(inner, path + "/", lines);
        }
    }
    else {
        // A double stands as a string, the values of the parameters in lists
        bool const is_random = path.contains("/velocities_") || path.contains("/m_") ||
                               (path.contains("/population_") && path.ends_with('/'));
        lines.push_back(path + " = " + (is_random ? "random" : boost::json::serialize(v)));
    }
}

/** @brief Loads the final checkpoint in a directory @param alg Takes it @param dir The directory */
void loadFinal(OA::GOptimizationAlgorithmBase &alg, std::filesystem::path const &dir) {
    for(auto const &entry : std::filesystem::directory_iterator(dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            alg.loadCheckpoint(entry.path());
        }
    }
    REQUIRE(alg.resumedFromCheckpoint());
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

TEMPLATE_TEST_CASE(
    "every algorithm that searches begins anew and grows if its individuals learn",
    "[oa][restart]",
    OA::GSwarmAlgorithm,
    OA::GStandardPSO2011,
    OA::GAntColonyOptimization,
    OA::GConjugateGradientDescent,
    OA::GNelderMead,
    OA::GGeneralizedSimulatedAnnealing
) {
    GStandstill::begin();
    auto const alg = restarting<TestType>(2);
    constexpr bool GROWS = std::derived_from<
        std::remove_cvref_t<decltype(alg->settings())>,
        OA::GGrowingPopulationSettings>;
    auto const attempts = attemptsOf(*alg);
    REQUIRE(attempts.size() == 3);
    std::uint32_t iterations = 0;
    std::uint64_t evaluations = 0;
    for(std::size_t k = 0; k < attempts.size(); ++k) {
        CAPTURE(k);
        OA::Attempt const &a = attempts[k];
        CHECK(a.iterations <= 4);
        CHECK(a.iterations > 0);
        CHECK(a.population_size == (GROWS ? 6U << k : attempts[0].population_size));
        CHECK(a.halt.value_or(OA::Halt{}).kind == HaltKind::STANDSTILL);
        iterations += a.iterations;
        evaluations += a.evaluations;
    }
    CHECK(alg->iteration() == iterations);
    CHECK(alg->nEvaluations() == evaluations);
    CHECK(GStandstill::script().points.size() == evaluations);

    // A limit lets the second attempt begin if its first iteration fits, and not with one less. (The
    // gradient descent states no more than an upper bound)
    if constexpr(not std::same_as<TestType, OA::GConjugateGradientDescent>) {
        std::uint64_t const needed = attempts[0].evaluations + attempts[1].population_size;
        bool const fits = GENERATE(false, true);
        CAPTURE(fits);
        auto const limited = restarting<TestType>(2);
        limited->settings().max_evaluations = fits ? needed : needed - 1;
        CHECK(attemptsOf(*limited).size() == (fits ? 2 : 1));
        CHECK(limited->nEvaluations() == (fits ? needed : attempts[0].evaluations));
    }
}

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "an attempt begins with the state of a new run",
    "[oa][restart]",
    OA::GCmaEvolutionStrategy,
    OA::GSepCmaEvolutionStrategy,
    OA::GEvolutionaryAlgorithm,
    OA::GSwarmAlgorithm,
    OA::GStandardPSO2011,
    OA::GAntColonyOptimization,
    OA::GConjugateGradientDescent,
    OA::GNelderMead,
    OA::GGeneralizedSimulatedAnnealing
) {
    // Nothing of the attempt before is left in the members, in the population or in what an
    // algorithm notes in its individuals
    GStandstill::begin();
    auto const alg = restarting<TestType>(1, 1.);
    if constexpr(std::same_as<TestType, OA::GEvolutionaryAlgorithm>) {
        alg->settings().sorting_mode =
            GENERATE(OA::SortingMode::MU_PLUS_NU_SINGLE, OA::SortingMode::METROPOLIS_SINGLE);
        alg->settings().step_control =
            GENERATE(OA::StepControl::SELF_ADAPT_SCALED, OA::StepControl::CSA);
    }
    auto const at_start = std::make_shared<GStateAtStart>(*alg);
    alg->registerHaltCriterion(at_start);
    REQUIRE(attemptsOf(*alg).size() == 2);
    REQUIRE(at_start->states.size() == 2);
    std::vector<std::vector<std::string>> lines(2);
    for(std::size_t k = 0; k < 2; ++k) {
        listState(boost::json::parse(at_start->states[k]), "", lines[k]);
    }
    CHECK(lines[0].size() > 50);
    std::vector<std::string> only_first;
    std::vector<std::string> only_second;
    std::ranges::for_each(lines, [](auto &l) { std::ranges::sort(l); });
    std::ranges::set_difference(lines[0], lines[1], std::back_inserter(only_first));
    std::ranges::set_difference(lines[1], lines[0], std::back_inserter(only_second));
    CAPTURE(only_first, only_second);
    CHECK(only_first.empty());
    CHECK(only_second.empty());
}

/******************************************************************************/

TEST_CASE("an algorithm of a user restarts without code of its own", "[oa][restart]") {
    GStandstill::begin();
    auto const alg = restarting<GDraws>(9);
    alg->settings().max_evaluations = 40; // 16 in an attempt
    SECTION("within the limits") {
        auto const attempts = attemptsOf(*alg);
        REQUIRE(attempts.size() == 3);
        CHECK(attempts[1].evaluations == 16);
        CHECK(attempts[2].evaluations == 8);
        CHECK(alg->nEvaluations() == 40);
    }
    SECTION("with a first iteration that evaluates the whole population, and the others a part") {
        alg->n_later = 2; // 10 in an attempt, 4 of them in its first iteration
        bool const fits = GENERATE(false, true);
        alg->settings().max_evaluations = fits ? 14 : 13;
        CHECK(attemptsOf(*alg).size() == (fits ? 2 : 1));
        CHECK(alg->nEvaluations() == (fits ? 14 : 10));
        // One that does not fit is not even laid out: a limit of the program would not take it back
        CHECK(haltName(*alg) == (fits ? "max_evaluations" : "max_stall_iterations"));
    }
    SECTION(
        "one whose first iteration needs more than it said ends by the limit, with its result"
    ) {
        alg->first_announced = 30; // more than the first attempt leaves
        Gem::Geneva::GOptimizer go;
        go.addAlgorithm(alg);
        go.push_back(std::make_unique<GStandstill>());
        SECTION("of the algorithm") {
            go.optimize();
            CHECK(haltName(*alg) == "max_evaluations");
        }
        SECTION("of the run") {
            alg->settings().max_evaluations = 0;
            go.setMaxRunEvaluations(40);
            go.optimize();
            CHECK(haltName(*alg) == "max_run_evaluations");
        }
        REQUIRE(alg->attempts().size() == 1);
        CHECK(alg->attempts()[0].iterations == 4);
        CHECK(alg->nEvaluations() == 16);
        CHECK(go.getBestGlobalIndividual<GStandstill>()->rawFitness(0) == 1.);
    }
}

/******************************************************************************/

TEST_CASE("the restart of the simplices of nm is another one", "[oa][restart]") {
    // nm rebuilds its simplices around their best vertices within an attempt, after the stalls of this
    // attempt: here in the last iteration of each one, which then evaluates the two new vertices, each
    // a whole edge (1) beside the best one. Without it the simplex has shrunk on the plateau. The
    // points of one iteration are evaluated in any order
    auto const last_distances = [](std::uint32_t threshold) {
        GStandstill::begin();
        auto const alg = restarting<OA::GNelderMead>(2);
        alg->settings().max_stall_iterations = 5;
        alg->settings().restart_threshold = threshold;
        auto const attempts = attemptsOf(*alg);
        REQUIRE(attempts.size() == 3);
        std::vector<double> distances;
        std::uint64_t n_evaluated = 0;
        for(auto const &a : attempts) {
            CHECK(a.iterations == 6);
            n_evaluated += a.evaluations;
            auto const &x = GStandstill::script().points.at(n_evaluated - 2).first;
            auto const &y = GStandstill::script().points.at(n_evaluated - 1).first;
            distances.push_back((std::max)(std::abs(x[0] - y[0]), std::abs(x[1] - y[1])));
        }
        return distances;
    };
    CHECK(std::ranges::all_of(last_distances(4), [](double d) { return d > 0.99; }));
    CHECK(std::ranges::all_of(last_distances(0), [](double d) { return d < 0.9; }));
}

/******************************************************************************/

TEST_CASE("the front of a Pareto mode is that of all attempts", "[oa][pareto][restart]") {
    // A standstill is one of the first criterion, here in every iteration but the first of an
    // attempt. The second attempt finds only what the first criterion calls worse
    GStandstill::begin();
    auto const alg = restarting<OA::GEvolutionaryAlgorithm>(1);
    alg->settings().sorting_mode =
        GENERATE(OA::SortingMode::MU_PLUS_NU_PARETO, OA::SortingMode::MU_COMMA_NU_PARETO);
    alg->registerHaltCriterion(std::make_shared<GSeeingCriterion>([](OA::HaltContext const &now) {
        if(now.algorithm.iteration() == 4) { // the end of the first attempt
            GStandstill::script().n_good = GStandstill::script().points.size();
        }
    }));
    alg->push_back(std::make_unique<GTradeOff>());
    alg->optimize();
    REQUIRE(alg->attempts().size() == 2);
    CHECK(alg->attempts()[0].best.raw == 1.);
    CHECK(alg->attempts()[1].best.raw == 2.);
    std::set<double> first_values;
    for(auto const &ind : alg->getBestGlobalIndividuals<Genome::GGenome>()) {
        first_values.insert(ind->rawFitness(0));
    }
    CHECK(first_values == std::set<double>{1., 2.});
}

/******************************************************************************/

TEST_CASE("the growth ends at 1024 times the first population", "[oa][restart]") {
    // Without an end a run that no limit holds would double its population until the memory is full
    GStandstill::begin();
    auto const alg = restarting<OA::GSepCmaEvolutionStrategy>(3, 40.);
    alg->settings().lambda = 4;
    auto const attempts = attemptsOf(*alg);
    REQUIRE(attempts.size() == 4);
    CHECK(attempts[1].population_size == 160);
    CHECK(attempts[2].population_size == 4096);
    CHECK(attempts[3].population_size == 4096);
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

TEST_CASE(
    "a criterion is asked once in an iteration and its limit is kept",
    "[oa][halt][restart]"
) {
    // Every fourth iteration ends an attempt. A limit reached in the same iteration ends the run, also
    // one that says so only once, or as a part of a combination behind the standstill
    GStandstill::begin();
    int const limit = GENERATE(4, 5, 8);
    bool const once = GENERATE(false, true);
    bool const as_part = GENERATE(false, true);
    CAPTURE(limit, once, as_part);
    auto const alg = restarting<OA::GSepCmaEvolutionStrategy>(20, 1.);
    auto const counting = std::make_shared<GCountingCriterion>(HaltKind::LIMIT, limit, once);
    if(as_part) {
        alg->settings().max_stall_iterations = 0;
        alg->registerHaltCriterion(
            OA::anyOf(
                {std::make_shared<OA::GStallCriterion>(3), counting},
                HaltAction::END_ALGORITHM
            )
        );
    }
    else {
        alg->registerHaltCriterion(counting);
    }
    attemptsOf(*alg);
    CHECK(alg->iteration() == static_cast<std::uint32_t>(limit));
    CHECK(counting->calls == limit);
}

/******************************************************************************/

TEST_CASE("a limit registered before a standstill sees the next attempt", "[oa][halt][restart]") {
    // 25 evaluations in the first attempt; the second one begins with 13
    GStandstill::begin();
    auto const alg = restarting<OA::GSepCmaEvolutionStrategy>(9);
    alg->settings().max_stall_iterations = 0;
    alg->registerHaltCriterion(
        std::make_shared<OA::GEvaluationCriterion>(37, OA::HaltScope::ALGORITHM)
    );
    alg->registerHaltCriterion(std::make_shared<OA::GStallCriterion>(3));
    CHECK(attemptsOf(*alg).size() == 1);
    CHECK(alg->nEvaluations() == 25);
}

/******************************************************************************/

TEST_CASE("every attempt is a submitter of its own", "[oa][restart]") {
    // So that no late result of an attempt joins the next one
    GStandstill::begin();
    auto const consumer = std::make_shared<GPartialConsumer>();
    auto &registry = Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance();
    registry.setConsumer(consumer);
    Gem::Common::GScopeExitT const clear([&registry] { registry.clear(); });
    auto const alg = restarting<OA::GEvolutionaryAlgorithm>(2);
    std::vector<std::size_t> n_forgotten; // at the end of each iteration
    alg->registerHaltCriterion(
        std::make_shared<GSeeingCriterion>([&](OA::HaltContext const & /*now*/) {
            n_forgotten.push_back(consumer->forgotten.size());
        })
    );
    CHECK(attemptsOf(*alg).size() == 3);
    CHECK(consumer->submitters.size() == 3);
    CHECK(consumer->forgotten == consumer->submitters);
    REQUIRE(n_forgotten.size() == 12);
    CHECK(n_forgotten[3] == 0);
    CHECK(n_forgotten[4] == 1);
    CHECK(n_forgotten[8] == 2);
}

/******************************************************************************/

TEST_CASE("the archive takes the whole last population of an attempt", "[oa][restart]") {
    // Within a run an ea offers its parents alone; the last children of an attempt count as those at the end
    // of a run do
    GStandstill::begin();
    auto const alg = restarting<OA::GEvolutionaryAlgorithm>(1);
    alg->settings().n_record_best_individuals = 0; // all of them
    std::vector<std::size_t> n_points;
    alg->registerHaltCriterion(
        std::make_shared<GSeeingCriterion>([&n_points](OA::HaltContext const & /*now*/) {
            n_points.push_back(GStandstill::script().points.size());
        })
    );
    REQUIRE(attemptsOf(*alg).size() == 2);
    std::set<std::vector<double>> archived;
    for(auto const &ind : alg->getBestGlobalIndividuals<GStandstill>()) {
        archived.insert(ind->parameterValues<double>());
    }
    auto const &points = GStandstill::script().points;
    for(std::size_t k = n_points.at(2); k < n_points.at(3);
        ++k) { // the last iteration of the first
        CHECK(archived.contains(points.at(k).first));
    }
}

/******************************************************************************/

TEST_CASE(
    "GOptimizer leaves nothing of the attempts for the next run",
    "[oa][goptimizer][restart]"
) {
    GStandstill::begin();
    auto const first = restarting<OA::GEvolutionaryAlgorithm>(1);
    auto const second = restarting<OA::GEvolutionaryAlgorithm>(1);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GStandstill>());
    go.optimize();
    CHECK(second->attempts().size() == 2);
    CHECK(first->attempts().at(1).population_size == 20);
    CHECK(first->configuredPopulationSize() == 10); // what GOptimizer fills the next run up to
    first->registerHaltCriterion(std::make_shared<OA::GStallCriterion>(1, HaltAction::END_RUN));
    go.optimize();
    CHECK(first->attempts().size() == 1);
    CHECK(second->attempts().empty()); // it did not run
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

TEST_CASE("restarts are refused where there is nothing to begin anew", "[oa][restart]") {
    SECTION("by the algorithms that work off a plan, and by the meta-EA") {
        std::set<std::string> refusing;
        for(auto const &provider : Gem::Geneva::oaFactoryStore()->values()) {
            auto const made = provider->provide();
            made->settings().max_restarts = 1;
            try {
                made->checkSettings();
            }
            catch(Gem::Common::GException const &e) {
                refusing.insert(made->algorithmMnemonic());
                CHECK_THAT(e.what(), ContainsSubstring("cannot begin anew, because"));
            }
        }
        CHECK(refusing == std::set<std::string>{"errors", "ps"});
        OA::GMetaEvolutionaryAlgorithm meta;
        meta.settings().max_restarts = 1;
        CHECK_THROWS_WITH(meta.checkSettings(), ContainsSubstring("cannot begin anew"));
    }
    SECTION("with a population that shrinks or grows by itself") {
        auto const alg = restarting<OA::GSepCmaEvolutionStrategy>(1);
        alg->settings().population_growth = 0.5;
        CHECK_THROWS_WITH(alg->checkSettings(), ContainsSubstring("it must be at least 1"));
        auto const ea = restarting<OA::GEvolutionaryAlgorithm>(1);
        ea->settings().growth_rate = 2;
        ea->settings().max_population_size = 30;
        CHECK_THROWS_WITH(ea->checkSettings(), ContainsSubstring("grows within an attempt"));
    }
}

/******************************************************************************/

TEST_CASE("a run whose restarts can never happen begins with a warning", "[oa][restart]") {
    GStandstill::begin();
    auto const warnings_of = [](std::shared_ptr<OA::GOptimizationAlgorithmBase> const &alg,
                                std::shared_ptr<OA::GHaltCriterion> const &criterion = nullptr) {
        auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        Gem::Common::GScopeExitT const reset([] { GEM_LOGGER.resetLogTargets(); });
        alg->settings().max_stall_iterations = 0;
        alg->settings().max_iterations = 2;
        if(criterion) {
            alg->registerHaltCriterion(criterion);
        }
        attemptsOf(*alg);
        return log->messagesWith({"will never begin anew", alg->algorithmMnemonic()}).size();
    };
    using EA = OA::GEvolutionaryAlgorithm;
    auto const stall = [](std::uint32_t n) { return std::make_shared<OA::GStallCriterion>(n); };
    CHECK(warnings_of(restarting<EA>(1)) == 1);
    CHECK(warnings_of(restarting<EA>(1), stall(0)) == 1); // it is switched off
    CHECK(
        warnings_of(
            restarting<EA>(1),
            std::make_shared<OA::GIterationCriterion>(5, OA::HaltScope::ALGORITHM)
        ) == 1
    );
    CHECK(warnings_of(restarting<EA>(1), stall(9)) == 0);
    CHECK(
        warnings_of(
            restarting<EA>(1),
            OA::anyOf(
                {std::make_shared<OA::GIterationCriterion>(5, OA::HaltScope::ALGORITHM), stall(9)},
                HaltAction::END_ALGORITHM
            )
        ) == 0
    );
    CHECK(warnings_of(restarting<EA>(0)) == 0);
    // These find a standstill by criteria of their own
    CHECK(warnings_of(restarting<OA::GCmaEvolutionStrategy>(1)) == 0);
    CHECK(warnings_of(restarting<OA::GConjugateGradientDescent>(1)) == 0);
}

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "a resumed run goes on with its attempt",
    "[oa][resume][restart]",
    OA::GCmaEvolutionStrategy,
    OA::GSepCmaEvolutionStrategy,
    OA::GEvolutionaryAlgorithm,
    OA::GSwarmAlgorithm,
    OA::GStandardPSO2011,
    OA::GAntColonyOptimization,
    OA::GNelderMead,
    OA::GGeneralizedSimulatedAnnealing
) {
    // The limit ends the run in the second attempt, after 1 or 2 of its 4 iterations, or where the
    // first one stands still; the resumed one makes the attempts the run would have made without it
    std::uint32_t const stop = GENERATE(4, 5, 6);
    CAPTURE(stop);
    GStandstill::begin();
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-restart-resume");
    auto const first = restarting<TestType>(2);
    first->settings().max_iterations = stop;
    first->settings().checkpoint_interval = 1000;
    first->settings().checkpoint_directory = scratch.path();
    auto const before = attemptsOf(*first);
    REQUIRE(before.size() == (stop == 4 ? 1U : 2U));

    auto const resumed = restarting<TestType>(2);
    loadFinal(*resumed, scratch.path());
    if(GENERATE(true, false)) {
        resumed->optimize();
        CHECK(resumed->iteration() == 12);
    }
    else { // counted from 0 again: the attempt goes on all the same
        resumed->optimize(0);
        CHECK(resumed->iteration() == 12 - stop);
    }
    auto const &attempts = resumed->attempts();
    REQUIRE(attempts.size() == 3);
    std::uint64_t evaluations = 0;
    for(std::size_t k = 0; k < attempts.size(); ++k) {
        CAPTURE(k);
        CHECK(attempts[k].number == k + 1);
        CHECK(attempts[k].iterations == 4);
        CHECK(attempts[k].halt.value_or(OA::Halt{}).name == "max_stall_iterations");
        if constexpr(requires { resumed->settings().population_growth; }) {
            CHECK(attempts[k].population_size == before[0].population_size << k);
        }
        evaluations += attempts[k].evaluations;
    }
    CHECK(resumed->nEvaluations() == evaluations);
    if(stop != 4) {
        CHECK(attempts[0] == before[0]); // what the checkpoint holds of it
    }
}

/******************************************************************************/

TEST_CASE("a checkpoint saved after a run goes on with its last attempt", "[oa][resume][restart]") {
    // The list of a run that is over holds the last attempt as ended
    GStandstill::begin();
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-restart-after");
    auto const first = restarting<OA::GSepCmaEvolutionStrategy>(1);
    first->settings().max_iterations = 6;
    CHECK(attemptsOf(*first).size() == 2);
    auto const file = scratch.path() / "checkpoint";
    first->saveCheckpoint(file);
    auto const resumed = restarting<OA::GSepCmaEvolutionStrategy>(1);
    resumed->loadCheckpoint(file);
    resumed->optimize();
    REQUIRE(resumed->attempts().size() == 2);
    CHECK(resumed->attempts()[0] == first->attempts()[0]);
    CHECK(resumed->attempts()[1].number == 2);
}

/******************************************************************************/

TEST_CASE("what a broken-off attempt evaluated counts for it", "[oa][resume][restart]") {
    // nm needs every value: a halt that finds 3 of the 7 first points of the second attempt evaluated
    // drops the iteration. One of them is better than all of the first attempt. With checkpoints the
    // final one holds the state before the attempt
    GStandstill::begin();
    std::uint64_t const in_first = attemptsOf(*restarting<OA::GNelderMead>(0)).at(0).evaluations;
    GStandstill::begin(in_first);
    GStandstill::script().later = 0.5;
    int const interval = GENERATE(0, 1000);
    CAPTURE(interval);
    Gem::Common::Testing::GScratchDirectory const scratch("geneva-restart-partial");
    auto &registry = Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance();
    registry.setConsumer(std::make_shared<GPartialConsumer>(4, 3, scratch.path() / "stop"));
    Gem::Common::GScopeExitT const clear([&registry] { registry.clear(); });
    auto const alg = restarting<OA::GNelderMead>(3);
    alg->settings().termination_file = scratch.path() / "stop";
    alg->settings().checkpoint_interval = interval;
    alg->settings().checkpoint_directory = scratch.path() / "checkpoints";
    auto const attempts = attemptsOf(*alg);
    CHECK(alg->bestGlobalFitness().raw == 0.5);
    REQUIRE(attempts.size() == 2);
    CHECK(attempts[0].evaluations == in_first);
    CHECK(attempts[0].best.raw == 1.);
    CHECK(attempts[0].halt.value_or(OA::Halt{}).name == "max_stall_iterations");
    CHECK(attempts[1].evaluations == 7);
    CHECK(attempts[1].iterations == 0);
    CHECK(attempts[1].best.raw == 0.5);
    CHECK(attempts[1].halt.value_or(OA::Halt{}).name == "termination_file");
}
