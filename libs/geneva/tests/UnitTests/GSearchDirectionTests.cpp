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
 * Every algorithm that searches goes the right way when it minimizes and when it maximizes, shown on the
 * run state it keeps, not on its result: the bests a run reports are found by the base, so a swarm that
 * follows the worst of its neighborhoods, say, still reports the best point it met. The state is read from
 * the final checkpoint. The parameter scan and the error estimation search nothing.
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include "GArchiveNumbers.hpp"
#include "GOptimizationAlgorithmBaseTestAccess.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GOAFactoryT.hpp"

namespace Fs = std::filesystem;
namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::MaxMode;
using Gem::Geneva::Tests::collectNumbers;
using Gem::Geneva::Tests::findMember;

namespace {

/** The sum of two doubles in [-5, 5), started in the middle; only its direction differs */
class GSlope final : public Genome::GGenomeT<GSlope> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "SearchDirectionTestsSlope";

    explicit GSlope(MaxMode mode = MaxMode::MINIMIZE) {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
        this->settings().max_mode = mode;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const [x, y] = this->parameterValues<double, 2>();
        return {x + y};
    }
};

/** Where an algorithm keeps what it searches from */
struct SearchState {
    std::string mnemonic;
    /// The member of its archive that holds positions; empty: the individuals of its population
    std::string positions;
    std::string values;            ///< The member inside it that holds the numbers; empty: itself
    std::size_t n_individuals = 0; ///< The first individuals that count, each stride-th
    std::size_t stride = 1;
    std::string best;       ///< The member that holds the best value known; empty: there is none
    std::string best_value; ///< The member inside it that holds the number; empty: itself
    bool negated = false;   ///< Whether it is negated when the problem is maximized
};

/** @brief The numbers of every member of a name inside a value @param v The value @param name The name */
std::vector<double> numbersOf(boost::json::value const &v, std::string const &name) {
    std::vector<double> numbers;
    if(name.empty()) {
        collectNumbers(v, numbers);
    }
    else if(v.is_array()) {
        for(auto const &element : v.as_array()) {
            numbers.append_range(numbersOf(element, name));
        }
    }
    else if(v.is_object()) {
        for(auto const &[key, member] : v.as_object()) {
            numbers.append_range(numbersOf(member, key == name ? std::string() : name));
        }
    }
    return numbers;
}

/** @brief A member of an archive by its name @param doc The archive @param name The name @return It */
boost::json::value const &memberOf(boost::json::value const &doc, std::string const &name) {
    auto const *const member = findMember(doc, name);
    REQUIRE(member != nullptr);
    return *member;
}

/** Two criteria that pull in opposite directions */
class GOpposedSlopes final : public Genome::GGenomeT<GOpposedSlopes> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "SearchDirectionTestsOpposedSlopes";

    GOpposedSlopes() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
        this->setNumberOfResults(2);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const [x, y] = this->parameterValues<double, 2>();
        return {x + y, -x - y};
    }
};

/**
 * @brief An algorithm with its default settings, but quiet
 * @param mnemonic The algorithm @return It
 */
std::shared_ptr<OA::GOptimizationAlgorithmBase> quietAlgorithm(std::string const &mnemonic) {
    auto const providers = Gem::Geneva::oaFactoryStore()->values();
    auto const provider =
        std::ranges::find_if(providers, [&](auto const &p) { return p->mnemonic() == mnemonic; });
    REQUIRE(provider != providers.end());
    auto const factory =
        std::dynamic_pointer_cast<OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>>(*provider);
    REQUIRE(factory);
    auto algorithm = factory->provideFrom(mnemonic + ".json"); // in the scratch directory
    algorithm->settings().report_interval = 0;
    algorithm->settings().emit_termination_reason = false;
    return algorithm;
}

/**
 * @brief A run of an algorithm on the slope, as its final checkpoint holds it
 * @param mnemonic The algorithm @param mode The direction @return The algorithm
 */
std::shared_ptr<OA::GOptimizationAlgorithmBase>
finalState(std::string const &mnemonic, MaxMode mode) {
    auto const algorithm = quietAlgorithm(mnemonic);
    Fs::remove_all("checkpoints");
    auto &settings = algorithm->settings();
    settings.max_iterations = 60;
    settings.max_stall_iterations = 0;
    settings.checkpoint_interval = 1000;
    settings.checkpoint_directory = "checkpoints";
    algorithm->push_back(std::make_unique<GSlope>(mode));
    algorithm->optimize();

    auto state = quietAlgorithm(mnemonic);
    for(auto const &entry : Fs::directory_iterator("checkpoints")) {
        if(entry.path().filename().string().contains("-final-")) {
            state->loadCheckpoint(entry.path());
            return state;
        }
    }
    FAIL("no final checkpoint was written");
    return state;
}

/**
 * @brief The coordinates an algorithm searches from
 * @param row Where they are @param state Its state
 * @param doc The archive of the state @return They
 */
std::vector<double> positionsOf(
    SearchState const &row,
    OA::GOptimizationAlgorithmBase const &state,
    boost::json::value const &doc
) {
    if(not row.positions.empty()) {
        return numbersOf(memberOf(doc, row.positions), row.values);
    }
    std::vector<double> positions;
    auto const &population = Gem::Tests::populationOf(state);
    REQUIRE(population.size() >= row.n_individuals * row.stride);
    for(std::size_t i = 0; i < row.n_individuals; ++i) {
        positions.append_range(population[i * row.stride]->internalFpValues());
    }
    return positions;
}

/**
 * @brief One run: how far its search went the right way; checks the best value it keeps as well
 * @param row Where the algorithm keeps its state @param mode The direction
 * @return The mean coordinate, positive on the right side
 */
double progressOf(SearchState const &row, MaxMode mode) {
    bool const maximize = mode == MaxMode::MAXIMIZE;
    auto const state = finalState(row.mnemonic, mode);
    auto const doc = boost::json::parse(state->toString(Gem::Common::SerializationMode::JSON));
    if(not row.best.empty()) {
        auto const values = numbersOf(memberOf(doc, row.best), row.best_value);
        REQUIRE_FALSE(values.empty());
        double const best = state->bestGlobalFitness().raw;
        CHECK(values.front() == (row.negated and maximize ? -best : best)); // the first is the best
    }
    auto const positions = positionsOf(row, *state, doc);
    REQUIRE_FALSE(positions.empty());
    double const mean =
        std::reduce(positions.begin(), positions.end()) / static_cast<double>(positions.size());
    return maximize ? mean : -mean;
}

} // namespace

/******************************************************************************/
TEST_CASE(
    "the state of every algorithm follows the direction of the search",
    "[contract][direction]"
) {
    std::vector<SearchState> const table{
        {.mnemonic = "acor",
         .positions = "archive_",
         .values = "parms",
         .best = "archive_",
         .best_value = "fitness",
         .negated = true},
        {.mnemonic = "cmaes", .positions = "m_"},             // the mean
        {.mnemonic = "cgd", .n_individuals = 1},              // the starting point
        {.mnemonic = "ea", .n_individuals = 2},               // the parents
        {.mnemonic = "gsa", .n_individuals = 4, .stride = 2}, // the current points of the chains
        {.mnemonic = "nm", .n_individuals = 3},               // the vertices
        {.mnemonic = "sepcma", .positions = "m_"},            // the mean
        {.mnemonic = "spso2011",
         .positions = "personal_bests_",
         .values = "dv_",
         .best = "global_best_fitness_",
         .negated = true},
        {.mnemonic = "swarm",
         .positions = "neighborhood_bests_cnt_",
         .values = "dv_",
         .best = "global_best_ptr_",
         .best_value = "raw_fitness_"},
    };
    // A new algorithm needs its line here
    std::set<std::string> known{"errors", "ps"};
    for(auto const &row : table) {
        known.insert(row.mnemonic);
    }
    for(auto const &mnemonic : Gem::Geneva::oaFactoryStore()->keys()) {
        INFO(mnemonic);
        CHECK(known.contains(mnemonic));
    }

    const Gem::Common::Testing::GScratchDirectory scratch("geneva-search-direction");
    for(auto const &row : table) {
        for(MaxMode const mode : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
            CAPTURE(row.mnemonic, mode == MaxMode::MAXIMIZE);
            // Every position is a coordinate in [-0.5, 0.5); a search that goes the wrong way ends at the
            // other side, one without a direction in the middle. The search is random: best of three.
            double farthest = -1.;
            for(std::size_t attempt = 0; attempt < 3 and farthest < 0.25; ++attempt) {
                farthest = std::max(farthest, progressOf(row, mode));
            }
            CHECK(farthest >= 0.25);
        }
    }
}

/******************************************************************************/
TEST_CASE("an algorithm says that it uses the first of several criteria alone", "[contract]") {
    // Guards against a run on several criteria that is silently one on the first
    const Gem::Common::Testing::GScratchDirectory scratch("geneva-first-criterion");
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    std::size_t n_before = 0;
    auto const new_warnings = [&](OA::GOptimizationAlgorithmBase &algorithm, bool two_criteria) {
        algorithm.settings().max_iterations = 2;
        if(two_criteria) {
            algorithm.push_back(std::make_unique<GOpposedSlopes>());
        }
        else {
            algorithm.push_back(std::make_unique<GSlope>());
        }
        algorithm.optimize();
        std::size_t const n = log->messagesWith({"optimizes the first one only"}).size();
        return n - std::exchange(n_before, n);
    };
    for(auto const &mnemonic : Gem::Geneva::oaFactoryStore()->keys()) {
        CAPTURE(mnemonic);
        CHECK(new_warnings(*quietAlgorithm(mnemonic), true) == 1);
        CHECK(log->messagesWith({"2 fitness criteria, but the algorithm " + mnemonic}).size() == 1);
        CHECK(new_warnings(*quietAlgorithm(mnemonic), false) == 0);
    }
    for(auto const mode :
        {OA::SortingMode::MU_PLUS_NU_PARETO, OA::SortingMode::MU_COMMA_NU_PARETO}) {
        OA::GEvolutionaryAlgorithm ea; // uses both
        ea.settings().sorting_mode = mode;
        ea.settings().report_interval = 0;
        CHECK(new_warnings(ea, true) == 0);
    }
}
