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
 * A run resumed from a checkpoint goes on with the run state of its algorithm: the state is part of the
 * checkpoint, and the setup of the resumed run keeps it. A new run builds it afresh (initRunState_()).
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include "GAdaptionFiles.hpp"
#include "GArchiveNumbers.hpp"
#include "GOptimizationAlgorithmBaseTestAccess.hpp"
#include "GPositionInjector.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GFaultInjector.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

namespace Fs = std::filesystem;
namespace Individuals = Gem::Geneva::Individuals;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::Tests::collectNumbers;
using Gem::Geneva::Tests::findMember;

namespace {

/******************************************************************************/
/** @brief Thrown by GSetupProbeT when the setup of a run is complete. */
struct SetupDone {};

/**
 * @brief An algorithm whose run ends right after its setup (population, personalities, init()). Its
 * first iteration keeps a copy of the algorithm as it stands then.
 *
 * @tparam oa_type The algorithm under test
 */
template <typename oa_type>
class GSetupProbeT final : public oa_type {
public:
    std::optional<oa_type> after_setup; ///< The algorithm as its setup left it

private:
    /** @brief Keeps the algorithm and ends the run. @return Never returns */
    Gem::Geneva::Fitness cycleLogic_() override {
        after_setup.emplace(static_cast<oa_type const &>(*this));
        // NOLINTNEXTLINE(bugprone-std-exception-baseclass): a signal that ends the run, which no error handler may take
        throw SetupDone{};
    }
};

/**
 * @brief Runs a probe up to the end of its setup.
 * @param probe The probe
 * @param offset The iteration to start with
 * @return The algorithm as its setup left it
 */
template <typename oa_type>
oa_type setupOf(GSetupProbeT<oa_type> &probe, std::uint32_t offset) {
    probe.settings().report_interval = 0;
    REQUIRE_THROWS_AS(probe.optimize(offset), SetupDone);
    REQUIRE(probe.after_setup);
    return probe.after_setup.value();
}

/**
 * @brief A member of an algorithm as the checkpoint codec (JSON) writes it.
 * @param alg The algorithm
 * @param key The member's name in the member list
 * @return The member's JSON text
 */
template <typename oa_type>
std::string member(oa_type const &alg, std::string const &key) {
    auto const doc = boost::json::parse(alg.toString(Gem::Common::SerializationMode::JSON));
    auto const *found = findMember(doc, key);
    REQUIRE(found != nullptr);
    return boost::json::serialize(*found);
}

/**
 * @brief The numbers a member of an algorithm holds, in the order the codec writes them.
 * @param alg The algorithm
 * @param key The member's name in the member list
 * @return The numbers
 */
template <typename oa_type>
std::vector<double> numbers(oa_type const &alg, std::string const &key) {
    std::vector<double> result;
    collectNumbers(boost::json::parse(member(alg, key)), result);
    return result;
}

/** @brief Appends the numbers of every member named key inside a JSON value */
void collectNamed(
    boost::json::value const &v,
    std::string const &key,
    std::vector<double> &numbers
) {
    if(v.is_object()) {
        for(auto const &[name, e] : v.as_object()) {
            if(name == key) {
                collectNumbers(e, numbers);
            }
            else {
                collectNamed(e, key, numbers);
            }
        }
    }
    else if(v.is_array()) {
        for(auto const &e : v.as_array()) {
            collectNamed(e, key, numbers);
        }
    }
}

/**
 * @brief The numbers of the members named key inside a member of an algorithm, in the order the codec
 * writes them.
 * @param alg The algorithm
 * @param container The member's name in the member list
 * @param key The name of the inner members
 * @return The numbers
 */
template <typename oa_type>
std::vector<double>
numbersNamed(oa_type const &alg, std::string const &container, std::string const &key) {
    std::vector<double> result;
    collectNamed(boost::json::parse(member(alg, container)), key, result);
    return result;
}

/** Two integers of four values each: a population holds many equal individuals */
class GFewValues : public Gem::Geneva::Genome::GGenomeT<GFewValues> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ResumeTestsFewValues";
    GFewValues() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<std::int32_t>(2, Gem::Geneva::Genome::Bounds{0, 3}).init(2);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<std::int32_t>();
        return {static_cast<double>((4 * v[0]) + v[1])};
    }
};

/** @brief An individual that names a data file, in whatever encoding its path has. */
class GNamedData : public Gem::Geneva::Genome::GGenomeT<GNamedData> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

public:
    static constexpr std::string_view class_name = "ResumeTestsNamedData";
    GNamedData() = default;
    explicit GNamedData(std::string data_file)
      : data_file_(std::move(data_file)) {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(1, Gem::Geneva::Genome::Bounds{-5., 5.}).init(1.);
        this->setGenome(b.build());
    }
    [[nodiscard]] std::string const &dataFile() const {
        return data_file_;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>().at(0);
        return {x * x};
    }

private:
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::makeMember("data_file_", self.data_file_));
    }

    std::string data_file_;
};

/** Two double parameters, each a group of its own */
class GTwoGroups : public Gem::Geneva::Genome::GGenomeT<GTwoGroups> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ResumeTestsTwoGroups";
    GTwoGroups() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(1, Gem::Geneva::Genome::Bounds{-5., 5.}).init(1.);
        b.add<double>(1, Gem::Geneva::Genome::Bounds{-5., 5.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {(v[0] * v[0]) + (v[1] * v[1])};
    }
};

/** A constant function of two parameters */
class GNoSlope : public Gem::Geneva::Genome::GGenomeT<GNoSlope> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ResumeTestsNoSlope";
    GNoSlope() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(2, Gem::Geneva::Genome::Bounds{-5., 5.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {1.};
    }
};

/** @brief The individual of the tests: a line fit, two floating point parameters */
Individuals::GLineFitIndividual lineFit() {
    return Individuals::GLineFitIndividual({{0., 0.}, {1., 1.}, {2., 2.}});
}

/**
 * @brief Runs an algorithm a few iterations on the line fit and writes its final checkpoint.
 * @param alg The algorithm, configured by the caller @param start The start individual
 * @return The final checkpoint, in a directory that the next call empties
 */
template <typename oa_type>
Fs::path runToCheckpoint(
    oa_type &alg,
    std::unique_ptr<Gem::Geneva::Genome::GGenome> start = lineFit().clone()
) {
    Fs::path const cp_dir = Gem::Common::Testing::scratchPath("geneva-resume-test");
    alg.push_back(std::move(start));
    alg.settings().max_iterations = 4;
    alg.settings().max_stall_iterations = 0;
    alg.settings().report_interval = 0;
    alg.settings().checkpoint_interval = 1000; // the first iteration and the final one
    alg.settings().checkpoint_directory = cp_dir.string();
    alg.settings().checkpoint_base_name = "resume.cp";
    alg.optimize();

    for(auto const &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            return entry.path();
        }
    }
    FAIL("no final checkpoint was written");
    return {};
}

/**
 * @brief Resumes a probe from a checkpoint up to the end of its setup.
 * @param cp The checkpoint
 * @param configure Gives the probe the job settings a run needs (an adaption config)
 * @return The algorithm as the setup of the resumed run left it
 */
template <typename oa_type>
oa_type resumedSetupOf(
    Fs::path const &cp,
    std::type_identity_t<std::function<void(oa_type &)>> const &configure = [](oa_type &) {}
) {
    GSetupProbeT<oa_type> probe;
    probe.loadCheckpoint(cp);
    configure(probe);
    return setupOf(probe, probe.iteration() + 1);
}

/**
 * @brief Checks that an algorithm, its run state included, survives both codecs unchanged.
 * @param alg The algorithm
 */
template <typename oa_type>
void checkRoundTrips(oa_type const &alg) {
    using Gem::Common::SerializationMode;
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        oa_type restored;
        REQUIRE_NOTHROW(restored.fromString(alg.toString(mode), mode));
        Gem::Common::Testing::GEqualityPrinter const gep(
            "run-state-roundtrip",
            1e-7,
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, alg));
    }
}

/**
 * @brief Starts a new run on a probe that holds the state of an earlier run, up to the end of its
 * setup.
 * @param earlier The algorithm of the earlier run
 * @param configure Gives the probe the job settings a run needs (an adaption config)
 * @return The algorithm as the setup of the new run left it
 */
template <typename oa_type>
oa_type newSetupOf(
    oa_type const &earlier,
    std::type_identity_t<std::function<void(oa_type &)>> const &configure = [](oa_type &) {}
) {
    GSetupProbeT<oa_type> probe;
    probe.load(earlier);
    configure(probe);
    return setupOf(probe, 0);
}

/** @brief Counts the evaluations of the process; it injects no fault */
class GEvaluationCounter final : public Gem::Geneva::GFaultInjector {
public:
    /** @brief Counts one evaluation @return No fault */
    Fault evaluate(
        Gem::Geneva::Genome::GGenome const & /*item*/,
        Gem::Hap::GRandomBase & /*gr*/
    ) override {
        count_.fetch_add(1);
        return Fault::NONE;
    }

    /** @brief @return The evaluations counted so far */
    [[nodiscard]] std::size_t count() const {
        return count_.load();
    }

private:
    std::atomic<std::size_t> count_{0}; ///< The evaluations counted so far
};

/** @brief Registers an evaluation counter for its lifetime */
class GCountingScope {
public:
    GCountingScope() {
        Gem::Geneva::GFaultInjectorRegistry::set(std::make_unique<GEvaluationCounter>());
    }
    ~GCountingScope() {
        Gem::Geneva::GFaultInjectorRegistry::clear();
    }
    GCountingScope(GCountingScope const &) = delete;
    GCountingScope &operator=(GCountingScope const &) = delete;

    /** @brief @return The evaluations counted so far */
    [[nodiscard]] static std::size_t count() {
        auto const counter = std::dynamic_pointer_cast<GEvaluationCounter const>(
            Gem::Geneva::GFaultInjectorRegistry::get()
        );
        REQUIRE(counter != nullptr);
        return counter->count();
    }
};

/**
 * @brief Resumes an algorithm from a checkpoint for one iteration.
 * @param cp The checkpoint
 * @param configure Gives the algorithm the job settings a run needs (an adaption config)
 * @param evaluations Receives the number of evaluations of that iteration
 * @return The algorithm after the iteration
 */
template <typename oa_type>
oa_type oneMoreIteration(
    Fs::path const &cp,
    std::type_identity_t<std::function<void(oa_type &)>> const &configure,
    std::size_t &evaluations
) {
    oa_type alg;
    alg.loadCheckpoint(cp);
    configure(alg);
    alg.settings().checkpoint_interval = 0;
    alg.settings().report_interval = 0;
    alg.settings().max_iterations = alg.iteration() + 2; // one iteration
    GCountingScope const counting;
    alg.optimize(alg.iteration() + 1);
    evaluations = GCountingScope::count();
    return alg;
}

/**
 * @brief Resumes an algorithm from a checkpoint for one iteration in which the evaluations of the
 * individuals at some positions fail.
 * @param cp The checkpoint
 * @param positions The positions
 * @return The algorithm after the iteration
 */
template <typename oa_type>
oa_type iterationWithFailures(Fs::path const &cp, std::set<std::size_t> const &positions) {
    oa_type alg;
    alg.loadCheckpoint(cp);
    alg.settings().checkpoint_interval = 0;
    alg.settings().report_interval = 0;
    alg.settings().max_iterations = alg.iteration() + 2; // one iteration
    auto injector = std::make_unique<Gem::Tests::GPositionInjector>(positions, alg.iteration() + 1);
    auto *const watch = injector.get();
    Gem::Geneva::GFaultInjectorRegistry::set(std::move(injector));
    Gem::Common::GScopeExitT const cleared([] { Gem::Geneva::GFaultInjectorRegistry::clear(); });
    alg.optimize(alg.iteration() + 1);
    CHECK(watch->allFailed()); // the case was really met
    CHECK_FALSE(alg.earlyEnd().has_value());
    return alg;
}

/**
 * @brief The floating point parameters of every individual of an algorithm.
 * @param alg The algorithm
 * @return One vector per individual
 */
template <typename oa_type>
std::vector<std::vector<double>> positions(oa_type const &alg) {
    std::vector<std::vector<double>> result;
    for(auto const &ind : alg) {
        result.push_back(ind->internalFpValues());
    }
    return result;
}

/// A best fitness before any evaluation
constexpr double UNSET = std::numeric_limits<double>::max();

/**
 * @brief An algorithm that counts how often the setup builds its run state. Like an algorithm a user
 * adds, it does not ask whether its run was resumed.
 *
 * @tparam oa_type The algorithm it extends
 */
template <typename oa_type>
class GRunStateCounterT final : public oa_type {
public:
    std::size_t fresh_starts = 0; ///< How often the setup built the run state

protected:
    /** @brief Counts and builds the run state of the algorithm it extends */
    void initRunState_() override {
        ++fresh_starts;
        oa_type::initRunState_();
    }
};

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE("A resumed Standard PSO 2011 goes on with its velocities and bests", "[oa][resume]") {
    OA::GStandardPSO2011 run;
    run.settings().swarm_size = 5;
    auto const cp = runToCheckpoint(run);

    auto const resumed = resumedSetupOf<OA::GStandardPSO2011>(cp);
    for(auto const *key : {"velocities_", "global_best_fitness_"}) {
        INFO(key);
        CHECK(member(resumed, key) == member(run, key));
    }
    // The points of the bests; a copy of an individual has an id of its own
    CHECK(
        numbersNamed(resumed, "personal_bests_", "dv_") ==
        numbersNamed(run, "personal_bests_", "dv_")
    );
    // The state survives both codecs (the resumed algorithm, whose best-of-iteration record -- compared,
    // but not serialized -- is still empty)
    checkRoundTrips(resumed);

    // A swarm of another size cannot go on with this state
    OA::GStandardPSO2011 other_size;
    other_size.loadCheckpoint(cp);
    Fs::remove_all(cp.parent_path());
    other_size.settings().swarm_size = 6;
    CHECK_THROWS_WITH(
        other_size.optimize(other_size.iteration() + 1),
        Catch::Matchers::ContainsSubstring("does not fit the population")
    );

    // A new run starts without personal bests
    auto const started = newSetupOf(run);
    CHECK(numbers(started, "personal_bests_").empty());
    CHECK(numbers(started, "global_best_fitness_") == std::vector<double>{UNSET});
    CHECK(member(started, "velocities_") != member(run, "velocities_"));
}

/******************************************************************************/

TEST_CASE("sep-CMA-ES keeps its distribution without mu evaluated offspring", "[oa][repair]") {
    // The update of the distribution needs mu different samples. Guards against one made from
    // copies, which pulls the mean to the copied point and shrinks the variances.
    OA::GSepCmaEvolutionStrategy run;
    run.settings().lambda = 6;
    run.settings().mu = 3;
    auto const cp = runToCheckpoint(run);
    auto const keys = {"m_", "sigma_", "C_", "p_sigma_", "p_c_"};

    auto const two = iterationWithFailures<OA::GSepCmaEvolutionStrategy>(cp, {0, 1, 3, 5});
    for(auto const *key : keys) {
        INFO(key);
        CHECK(member(two, key) == member(run, key));
    }
    auto const three = iterationWithFailures<OA::GSepCmaEvolutionStrategy>(cp, {0, 1, 3});
    Fs::remove_all(cp.parent_path());
    for(auto const *key : keys) {
        INFO(key);
        CHECK(member(three, key) != member(run, key));
    }
}

TEST_CASE("a particle of PSO 2011 that fails goes to its own best", "[oa][repair]") {
    // Guards against a particle that takes the point of another one, which would become its personal
    // best as well when it is better
    OA::GStandardPSO2011 run;
    run.settings().swarm_size = 6;
    auto const cp = runToCheckpoint(run);
    auto const after = iterationWithFailures<OA::GStandardPSO2011>(cp, {1, 4});
    Fs::remove_all(cp.parent_path());

    // Two parameters per individual
    auto const before = numbersNamed(run, "personal_bests_", "dv_");
    auto const now = numbersNamed(after, "personal_bests_", "dv_");
    auto const held = numbersNamed(after, "population_", "dv_"); // in another order
    REQUIRE(before.size() == 12);
    REQUIRE(now.size() == 12);
    REQUIRE(held.size() == 12);
    for(std::size_t const i : {1UZ, 4UZ}) {
        CAPTURE(i);
        auto const best = std::span(before).subspan(2 * i, 2);
        CHECK(std::ranges::equal(best, std::span(now).subspan(2 * i, 2)));
        CHECK_FALSE(std::ranges::search(held, best).empty());
    }
}

TEST_CASE("the archive of ACOR takes no copy for a failed ant", "[oa][repair]") {
    // Guards against a point that enters the archive once for each failed ant whose slot holds a
    // copy of it, which narrows the kernels the next ants are sampled from
    OA::GAntColonyOptimization run;
    run.settings().archive_size = 8;
    run.settings().n_ants = 6;
    auto const cp = runToCheckpoint(run);
    // Only an ant good enough for the archive would enter it twice, so several iterations are tried
    for(std::size_t attempt = 0; attempt < 10; ++attempt) {
        auto const after = iterationWithFailures<OA::GAntColonyOptimization>(cp, {0, 1, 2, 3, 4});
        auto const fitness = numbersNamed(after, "archive_", "fitness");
        CHECK(fitness.size() == 8);
        CHECK(std::set<double>(fitness.begin(), fitness.end()).size() == 8);
    }
    Fs::remove_all(cp.parent_path());
}

/******************************************************************************/

TEST_CASE(
    "A resumed generalized simulated annealing goes on with its chain clocks",
    "[oa][resume]"
) {
    OA::GGeneralizedSimulatedAnnealing run;
    run.settings().n_chains = 3;
    auto const cp = runToCheckpoint(run);

    auto const resumed = resumedSetupOf<OA::GGeneralizedSimulatedAnnealing>(cp);
    for(auto const *key : {"chain_step_", "chain_best_energy_", "chain_stall_"}) {
        INFO(key);
        CHECK(member(resumed, key) == member(run, key));
    }
    checkRoundTrips(resumed);

    // Another number of chains cannot go on with these clocks
    OA::GGeneralizedSimulatedAnnealing other_size;
    other_size.loadCheckpoint(cp);
    Fs::remove_all(cp.parent_path());
    other_size.settings().n_chains = 4;
    CHECK_THROWS_WITH(
        other_size.optimize(other_size.iteration() + 1),
        Catch::Matchers::ContainsSubstring("does not fit the population")
    );

    // A new run starts every clock at the first step
    auto const started = newSetupOf(run);
    CHECK(numbers(started, "chain_step_") == std::vector<double>(3, 1.));
    CHECK(numbers(started, "chain_best_energy_") == std::vector<double>(3, UNSET));
    CHECK(numbers(started, "chain_stall_") == std::vector<double>(3, 0.));
}

/******************************************************************************/

TEST_CASE("A resumed ant colony optimization goes on with its archive", "[oa][resume]") {
    OA::GAntColonyOptimization run;
    run.settings().archive_size = 5;
    run.settings().n_ants = 2;
    auto const cp = runToCheckpoint(run);
    auto const saved = numbersNamed(run, "archive_", "fitness");
    REQUIRE(saved.size() == 5);

    auto const resumed = resumedSetupOf<OA::GAntColonyOptimization>(cp);
    CHECK(member(resumed, "archive_") == member(run, "archive_"));
    checkRoundTrips(resumed);

    // The first iteration of the resumed run samples two ants from the archive and merges them, so
    // no rank of the archive gets worse (re-seeding it from the population would lose its best)
    std::size_t evaluations = 0;
    auto const one_more =
        oneMoreIteration<OA::GAntColonyOptimization>(cp, [](auto &) {}, evaluations);
    auto const merged = numbersNamed(one_more, "archive_", "fitness");
    REQUIRE(merged.size() == saved.size());
    for(std::size_t rank = 0; rank < saved.size(); ++rank) {
        INFO("rank " << rank);
        CHECK(merged[rank] <= saved[rank]);
    }

    // Another archive size cannot go on with this archive
    OA::GAntColonyOptimization other_size;
    other_size.loadCheckpoint(cp);
    Fs::remove_all(cp.parent_path());
    other_size.settings().archive_size = 6;
    CHECK_THROWS_WITH(
        other_size.optimize(other_size.iteration() + 1),
        Catch::Matchers::ContainsSubstring("does not fit the population")
    );

    // A new run starts with an empty archive, which its first iteration fills from the seeds
    auto const started = newSetupOf(run);
    CHECK(numbersNamed(started, "archive_", "fitness").empty());
}

/******************************************************************************/

TEST_CASE(
    "A resumed evolutionary algorithm goes on with its global step size and evolution path",
    "[oa][resume]"
) {
    auto const adaption_config = Gem::Tests::lineFitAdaption(lineFit());
    auto const configure = [&adaption_config](OA::GEvolutionaryAlgorithm &alg) {
        alg.setAdaptionConfig(adaption_config);
    };
    OA::GEvolutionaryAlgorithm run;
    run.settings().population_size = 8;
    run.settings().n_parents = 2;
    run.settings().step_control = OA::StepControl::CSA;
    configure(run);
    auto const cp = runToCheckpoint(run);
    REQUIRE(numbers(run, "p_sigma_") != std::vector<double>{0.}); // the controller has moved

    auto const resumed = resumedSetupOf<OA::GEvolutionaryAlgorithm>(cp, configure);
    Fs::remove_all(cp.parent_path());
    CHECK(resumed.globalSigma() == run.globalSigma());
    CHECK(member(resumed, "p_sigma_") == member(run, "p_sigma_"));
    checkRoundTrips(resumed);

    // A new run starts from the seed sigma of the adaption config, as a new algorithm does
    OA::GEvolutionaryAlgorithm brand_new;
    brand_new.settings().population_size = 8;
    brand_new.settings().n_parents = 2;
    brand_new.settings().step_control = OA::StepControl::CSA;
    brand_new.push_back(lineFit().clone());
    auto const started = newSetupOf(run, configure);
    CHECK(numbers(started, "p_sigma_") == std::vector<double>{0.});
    CHECK(started.globalSigma() == newSetupOf(brand_new, configure).globalSigma());
}

/******************************************************************************/

TEST_CASE(
    "The first iteration of a resumed evolutionary algorithm evaluates only the children",
    "[oa][resume]"
) {
    auto const adaption_config = Gem::Tests::lineFitAdaption(lineFit());
    auto const configure = [&adaption_config](OA::GEvolutionaryAlgorithm &alg) {
        alg.setAdaptionConfig(adaption_config);
    };
    OA::GEvolutionaryAlgorithm run;
    run.settings().population_size = 8;
    run.settings().n_parents = 2;
    configure(run);
    auto const cp = runToCheckpoint(run);

    // The parents of the checkpoint were evaluated in the run that wrote it
    std::size_t evaluations = 0;
    oneMoreIteration<OA::GEvolutionaryAlgorithm>(cp, configure, evaluations);
    Fs::remove_all(cp.parent_path());
    CHECK(evaluations == 6);
}

/******************************************************************************/

TEST_CASE("A resumed swarm goes on with its neighborhood bests", "[oa][resume]") {
    OA::GSwarmAlgorithm run;
    run.settings().n_neighborhoods = 2;
    run.settings().n_neighborhood_members = 3;
    auto const cp = runToCheckpoint(run);
    OA::GSwarmAlgorithm saved;
    saved.loadCheckpoint(cp);

    std::size_t evaluations = 0;
    auto resumed = oneMoreIteration<OA::GSwarmAlgorithm>(cp, [](auto &) {}, evaluations);
    Fs::remove_all(cp.parent_path());

    // No neighborhood best gets worse (starting them anew from this iteration would lose them)
    for(std::size_t n = 0; n < 2; ++n) {
        INFO("neighborhood " << n);
        CHECK(
            resumed.getBestNeighborhoodIndividual<Gem::Geneva::Genome::GGenome>(n)
                ->transformedFitness(0) <=
            saved.getBestNeighborhoodIndividual<Gem::Geneva::Genome::GGenome>(n)
                ->transformedFitness(0)
        );
    }

    // The particles move on in the first iteration of the resumed run
    auto const before = positions(saved);
    auto const after = positions(resumed);
    CHECK(std::ranges::count_if(after, [&before](auto const &p) {
              return std::ranges::find(before, p) == before.end();
          }) > 0);
}

/******************************************************************************/

TEST_CASE(
    "A resumed conjugate gradient descent goes on with its difference-quotient children",
    "[oa][resume]"
) {
    OA::GConjugateGradientDescent run;
    run.settings().n_starting_points = 1;
    auto const cp = runToCheckpoint(run);
    OA::GConjugateGradientDescent saved;
    saved.loadCheckpoint(cp);

    // The first iteration of the resumed run steps from the evaluated children of the checkpoint
    auto const resumed = resumedSetupOf<OA::GConjugateGradientDescent>(cp);
    CHECK(positions(resumed) == positions(saved));

    // Another number of starting points cannot go on with this population
    OA::GConjugateGradientDescent other_size;
    other_size.loadCheckpoint(cp);
    Fs::remove_all(cp.parent_path());
    other_size.settings().n_starting_points = 2;
    CHECK_THROWS_WITH(
        other_size.optimize(other_size.iteration() + 1),
        Catch::Matchers::ContainsSubstring("does not fit the population")
    );
}

/******************************************************************************/

TEST_CASE("A resumed Nelder-Mead goes on with its simplices", "[oa][resume]") {
    OA::GNelderMead run;
    run.settings().n_simplices = 2;
    auto const cp = runToCheckpoint(run);
    OA::GNelderMead saved;
    saved.loadCheckpoint(cp);

    // The simplices and the pending trials of the checkpoint, which the first iteration of the
    // resumed run decides on
    auto const resumed = resumedSetupOf<OA::GNelderMead>(cp);
    CHECK(positions(resumed) == positions(saved));
    CHECK(member(resumed, "trials_pending_") == member(saved, "trials_pending_"));
    CHECK(member(resumed, "trials_pending_") != "[]");
    checkRoundTrips(resumed);

    // Another number of simplices cannot go on with this population
    OA::GNelderMead other_size;
    other_size.loadCheckpoint(cp);
    Fs::remove_all(cp.parent_path());
    other_size.settings().n_simplices = 3;
    CHECK_THROWS_WITH(
        other_size.optimize(other_size.iteration() + 1),
        Catch::Matchers::ContainsSubstring("does not fit the population")
    );

    // A new run builds its simplices afresh and proposes its first trials in its second iteration
    auto const started = newSetupOf(run);
    CHECK(member(started, "trials_pending_") == "[]");
    CHECK(positions(started) != positions(saved));
}

/******************************************************************************/

TEST_CASE("A resumed random parameter scan goes on with its count", "[oa][resume]") {
    OA::GParameterScan run;
    run.settings().parameter_options = "s(1000)";
    auto const cp = runToCheckpoint(run);
    REQUIRE(run.nPointsEvaluated() > 0);

    auto const resumed = resumedSetupOf<OA::GParameterScan>(cp);
    Fs::remove_all(cp.parent_path());
    CHECK(resumed.nPointsEvaluated() == run.nPointsEvaluated());

    // A new run counts from zero
    CHECK(newSetupOf(run).nPointsEvaluated() == 0);
}

/******************************************************************************/

TEST_CASE("A parameter scan that has ended does not run again when it is resumed", "[oa][resume]") {
    // The mark of the end belongs to the run state. A scan that a limit ended goes on with its next point.
    for(std::string const options : {"d(0,-1,1,4),d(1,-1,1,5)", "s(20)"}) {
        for(std::size_t const batch : {5, 10}) { // 20 points: in four iterations, or in two
            CAPTURE(options, batch);
            OA::GParameterScan run;
            run.settings().parameter_options = options;
            run.settings().scan_mode = OA::ScanMode::GRID;
            run.settings().population_size = batch;
            auto const cp = runToCheckpoint(run);
            REQUIRE(run.nEvaluations() == 20);

            OA::GParameterScan resumed;
            resumed.loadCheckpoint(cp);
            resumed.settings().checkpoint_interval = 0;
            resumed.settings().report_interval = 0;
            resumed.settings().max_iterations = 100;
            resumed.optimize(resumed.iteration() + 1);
            CHECK(resumed.nEvaluations() == 20);
            CHECK(resumed.iteration() == run.iteration());

            // A new run of the same object scans again
            resumed.optimize();
            CHECK(resumed.nEvaluations() == 20);
        }

        CAPTURE(options);
        OA::GParameterScan cut;
        cut.settings().parameter_options = options;
        cut.settings().scan_mode = OA::ScanMode::GRID;
        cut.settings().population_size = 3; // 12 of the 20 points in the four iterations allowed
        auto const cp = runToCheckpoint(cut);
        REQUIRE(cut.nEvaluations() == 12);
        OA::GParameterScan resumed;
        resumed.loadCheckpoint(cp);
        Fs::remove_all(cp.parent_path());
        resumed.settings().checkpoint_interval = 0;
        resumed.settings().report_interval = 0;
        resumed.settings().max_iterations = 100;
        resumed.optimize(resumed.iteration() + 1);
        CHECK(resumed.nEvaluations() == 20);
    }
}

/******************************************************************************/

TEST_CASE("The setup of a resumed run leaves the order of its population", "[oa][resume]") {
    // Two integers of few values, so that the population holds the same individual many times. A new run
    // leaves out start individuals that repeat another; guards against a resumed one that does so
    auto const values_of = [](OA::GEvolutionaryAlgorithm const &alg) {
        std::vector<std::vector<std::int32_t>> values;
        for(auto const &ind : alg) {
            values.push_back(ind->parameterValues<std::int32_t>());
        }
        return values;
    };
    for(int run_number = 0; run_number < 5; ++run_number) {
        OA::GEvolutionaryAlgorithm run;
        run.settings().population_size = 20;
        run.settings().n_parents = 2;
        auto const cp = runToCheckpoint(run, std::make_unique<GFewValues>());
        OA::GEvolutionaryAlgorithm saved;
        saved.loadCheckpoint(cp);
        auto const resumed = resumedSetupOf<OA::GEvolutionaryAlgorithm>(cp);
        Fs::remove_all(cp.parent_path());
        CHECK(values_of(resumed) == values_of(saved));
    }
}

/******************************************************************************/

TEST_CASE(
    "The global step size of a new run fits the groups it steers from the start",
    "[oa][ea]"
) {
    // Two double parameters: the start sigma of the first lies below the min_sigma of the second
    auto const global_sigma = [](bool second_is_adapted) {
        OA::GEvolutionaryAlgorithm ea;
        ea.settings().population_size = 8;
        ea.settings().n_parents = 2;
        ea.settings().step_control = OA::StepControl::ONE_FIFTH;
        OA::GAdaptionConfig cfg(GTwoGroups{});
        cfg.groupDouble(0).gauss({.sigma = 0.02});
        cfg.groupDouble(1).gauss({.sigma = 0.2, .min_sigma = 0.1});
        if(not second_is_adapted) {
            cfg.groupDouble(1).adaptionMode(Gem::Geneva::AdaptionMode::NEVER);
        }
        ea.push_back(std::make_unique<GTwoGroups>());
        return newSetupOf(
                   ea,
                   [&cfg](OA::GEvolutionaryAlgorithm &alg) { alg.setAdaptionConfig(cfg); }
        ).globalSigma();
    };
    CHECK(global_sigma(true) == 0.1);   // not the 0.02 that the second group would lift
    CHECK(global_sigma(false) == 0.02); // a group that is not adapted sets no limit
}

/******************************************************************************/

TEST_CASE("The setup builds the run state of a new run and not of a resumed one", "[oa][resume]") {
    // A new run builds it (the counting algorithm writes no checkpoint: its type is not registered)
    GRunStateCounterT<OA::GStandardPSO2011> fresh;
    fresh.settings().swarm_size = 5;
    fresh.push_back(lineFit().clone());
    fresh.settings().max_iterations = 2;
    fresh.settings().report_interval = 0;
    fresh.settings().checkpoint_interval = 0;
    fresh.optimize();
    CHECK(fresh.fresh_starts == 1);

    // A resumed run goes on with the run state of its checkpoint
    OA::GStandardPSO2011 run;
    run.settings().swarm_size = 5;
    auto const cp = runToCheckpoint(run);
    GRunStateCounterT<OA::GStandardPSO2011> resumed;
    resumed.loadCheckpoint(cp);
    Fs::remove_all(cp.parent_path());
    resumed.settings().checkpoint_interval = 0;
    resumed.settings().report_interval = 0;
    resumed.settings().max_iterations = resumed.iteration() + 2; // one iteration
    resumed.optimize(resumed.iteration() + 1);
    CHECK(resumed.fresh_starts == 0);

    // The next run of the same algorithm is a new one
    resumed.settings().max_iterations = 2;
    resumed.optimize();
    CHECK(resumed.fresh_starts == 1);
}

/******************************************************************************/
// Every algorithm holds its submission policy as a block of its settings, preset by the kind of
// algorithm: one that waits for every value (or takes no late results) by the all-values preset, one
// that may go on without its slowest results and takes them later by the population preset, a scan
// by the grid preset (a point without a result is a gap). Guards
// against an algorithm whose policy cannot be set, or whose batches close early and lose results.
TEST_CASE("Every algorithm holds its submission policy preset by its kind", "[oa][submission]") {
    using Gem::Courtier::GSubmissionPolicy;
    CHECK(OA::GEvolutionaryAlgorithm().settings().submission == GSubmissionPolicy::population());
    CHECK(OA::GSwarmAlgorithm().settings().submission == GSubmissionPolicy::population());
    CHECK(OA::GParameterScan().settings().submission == GSubmissionPolicy::grid());
    CHECK(OA::GConjugateGradientDescent().settings().submission == GSubmissionPolicy::allValues());
    CHECK(OA::GErrorEstimation().settings().submission == GSubmissionPolicy::allValues());
    CHECK(OA::GNelderMead().settings().submission == GSubmissionPolicy::allValues());
    CHECK(
        OA::GGeneralizedSimulatedAnnealing().settings().submission == GSubmissionPolicy::allValues()
    );
    CHECK(OA::GStandardPSO2011().settings().submission == GSubmissionPolicy::allValues());
    CHECK(OA::GSepCmaEvolutionStrategy().settings().submission == GSubmissionPolicy::allValues());
    CHECK(OA::GAntColonyOptimization().settings().submission == GSubmissionPolicy::allValues());

    OA::GNelderMead nm;
    nm.settings().submission.min_evaluated_share = 0.5; // without late returns kept
    CHECK_THROWS_WITH(
        nm.settings().check(),
        Catch::Matchers::ContainsSubstring("keep_late_returns")
    );

    // An algorithm that takes no late result refuses a batch that may close early, also when the
    // policy keeps late returns (they would never be taken)
    OA::GStandardPSO2011 pso;
    pso.settings().submission = GSubmissionPolicy::population();
    CHECK_THROWS_WITH(
        pso.settings().check(),
        Catch::Matchers::ContainsSubstring("takes no late results")
    );
    OA::GSepCmaEvolutionStrategy sep;
    sep.settings().submission = GSubmissionPolicy::population();
    CHECK_THROWS_WITH(
        sep.settings().check(),
        Catch::Matchers::ContainsSubstring("takes no late results")
    );
}

/******************************************************************************/
// The submission policy belongs to the job, not to the checkpoint: how slow and failed evaluations
// are treated depends on where the job runs. Guards against a resumed run that silently goes on with
// the policy of the run that wrote the checkpoint.
TEST_CASE("A resumed run keeps the submission policy of its job", "[oa][resume][submission]") {
    OA::GNelderMead run;
    auto const cp = runToCheckpoint(run);
    OA::GNelderMead resumed;
    resumed.settings().submission.max_failed_retries = 7;
    resumed.settings().submission.max_copies = 1;
    resumed.loadCheckpoint(cp);
    Fs::remove_all(cp.parent_path());
    CHECK(resumed.settings().submission.max_failed_retries == 7);
    CHECK(resumed.settings().submission.max_copies == 1);
}

/******************************************************************************/
// An algorithm used without GOptimizer is resumed with loadCheckpoint(path) and optimize(). Guards
// against a resumed run that counts from 0 again and makes all its iterations a second time, and
// against a checkpoint of the iteration before the first one.
TEST_CASE("a checkpoint keeps a file name that is no UTF-8", "[oa][resume]") {
    // The checkpoint is JSON, which is UTF-8. Guards against a run whose last state cannot be read
    // because an individual names a file in Latin-1
    std::string const latin_1 = "M\xfcller.dat";
    OA::GEvolutionaryAlgorithm run;
    auto const cp = runToCheckpoint(run, std::make_unique<GNamedData>(latin_1));
    OA::GEvolutionaryAlgorithm resumed;
    REQUIRE_NOTHROW(resumed.loadCheckpoint(cp));
    CHECK(resumed.getBestGlobalIndividual<GNamedData>()->dataFile() == latin_1);
}

TEST_CASE("optimize() after loadCheckpoint() goes on after its iteration", "[oa][resume]") {
    auto const check = []<typename oa_type>(std::type_identity<oa_type>) {
        CAPTURE(oa_type::class_name);
        oa_type run;
        auto const cp = runToCheckpoint(run); // iterations 0 to 3
        auto const job = [&cp](std::uint32_t max_iterations) {
            auto resumed = std::make_unique<oa_type>();
            resumed->settings().max_iterations = max_iterations;
            resumed->settings().max_stall_iterations = 0;
            resumed->settings().report_interval = 0;
            resumed->settings().checkpoint_interval = 1000;
            resumed->settings().checkpoint_directory = cp.parent_path() / "resumed";
            resumed->loadCheckpoint(cp);
            return resumed;
        };

        // Under the limit the run ended by, nothing is left to do, and the checkpoint says so
        auto const ended = job(4);
        ended->optimize();
        CHECK(ended->nEvaluations() == run.nEvaluations());
        CHECK(ended->iteration() == 4);
        oa_type reloaded;
        for(auto const &entry : Fs::directory_iterator(cp.parent_path() / "resumed")) {
            reloaded.loadCheckpoint(entry.path());
        }
        CHECK(reloaded.iteration() == 3);

        // Under a higher one it makes the iterations that are left
        auto const longer = job(6);
        longer->optimize();
        CHECK(longer->startIteration() == 4);
        CHECK(longer->iteration() == 6);

        // A run told to count from 0 that halts at once writes no checkpoint
        Fs::remove_all(cp.parent_path() / "resumed");
        auto const from_0 = job(6);
        from_0->settings().quality_threshold = 1e9;
        from_0->optimize(0);
        CHECK_FALSE(Fs::exists(cp.parent_path() / "resumed"));

        // The run after it is a new one
        from_0->settings().quality_threshold.reset();
        from_0->settings().max_iterations = 1;
        from_0->optimize();
        CHECK(from_0->startIteration() == 0);
        CHECK(from_0->iteration() == 1);
        Fs::remove_all(cp.parent_path());
    };
    check(std::type_identity<OA::GEvolutionaryAlgorithm>{});
    check(std::type_identity<OA::GNelderMead>{});
    check(std::type_identity<OA::GSwarmAlgorithm>{});
}

TEST_CASE("CGD goes on from a checkpoint loaded after a run that ended by itself", "[oa][resume]") {
    // Guards against the end of the earlier run of the object, on a function without a slope, being
    // taken for that of the run the checkpoint holds.
    OA::GConjugateGradientDescent interrupted;
    auto const cp = runToCheckpoint(interrupted); // iterations 0 to 3
    REQUIRE(interrupted.iteration() == 4);

    OA::GConjugateGradientDescent cgd;
    cgd.settings().max_iterations = 100;
    cgd.settings().max_stall_iterations = 0;
    cgd.settings().report_interval = 0;
    cgd.push_back(std::make_unique<GNoSlope>());
    cgd.optimize();
    REQUIRE(cgd.iteration() == 2);

    cgd.loadCheckpoint(cp);
    cgd.settings().max_iterations = 6;
    cgd.optimize();
    CHECK(cgd.startIteration() == 4);
    CHECK(cgd.iteration() == 6);
    CHECK(cgd.nEvaluations() > interrupted.nEvaluations());
}

/******************************************************************************/

namespace {
/** @brief Four integers in [0, 9]; the fitness is their sum */
class GFourIntegers : public Gem::Geneva::Genome::GGenomeT<GFourIntegers> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GFourIntegersResume";

    GFourIntegers() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<std::int32_t>(4, Gem::Geneva::Genome::Bounds{0, 9});
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {std::ranges::fold_left(this->parameterValues<std::int32_t>(), 0., std::plus{})};
    }
};
} // namespace

TEST_CASE("A resumed run goes on with the probability its integers had reached", "[oa][resume]") {
    // The probability starts at 1/4 and adapts itself; a resumed run must not start at 1/4 again
    auto const adapting = [](OA::GEvolutionaryAlgorithm &ea) {
        ea.setAdaptionConfig(
            OA::defaultAdaptionConfig(GFourIntegers(), {.adaption_probability_rate = 0.3})
        );
    };
    auto const probabilities = [](OA::GEvolutionaryAlgorithm &ea) {
        std::vector<double> found;
        for(auto const &slot : Gem::Tests::populationOf(ea)) {
            found.push_back(slot->scratch()
                                .metaRecords<Gem::Geneva::Genome::GaussState<double>>(
                                    Gem::Geneva::Genome::AUX_KEY_GAUSS_INT
                                )
                                .front()
                                .ad_prob);
        }
        return found;
    };
    OA::GEvolutionaryAlgorithm run;
    adapting(run);
    auto const cp = runToCheckpoint(run, std::make_unique<GFourIntegers>());
    CHECK(run.adaptionConfig()->int32Groups().front().start_ad_prob == 0.25);
    OA::GEvolutionaryAlgorithm loaded; // what the checkpoint holds
    loaded.loadCheckpoint(cp);
    GSetupProbeT<OA::GEvolutionaryAlgorithm> resumed; // read itself: a copy has no adaption state
    resumed.loadCheckpoint(cp);
    adapting(resumed);
    static_cast<void>(setupOf(resumed, resumed.iteration() + 1));
    CHECK(resumed.adaptionConfig()->int32Groups().front().start_ad_prob == 0.25);
    CHECK(probabilities(resumed) == probabilities(loaded));
    CHECK(std::ranges::any_of(probabilities(resumed), [](double p) { return p != 0.25; }));
}
