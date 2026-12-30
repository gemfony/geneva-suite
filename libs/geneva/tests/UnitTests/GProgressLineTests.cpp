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
 * The progress line of a run (GOptimizationAlgorithmBase::progressLine()): its forms, which of them a run
 * chooses, and the statement of an algorithm that none of its iterations is worse than the best so far,
 * on which the short form rests.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GLogger.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GCapturedStream.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "geneva/GFaultInjector.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GIndividualProcessingResult.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"
#include "geneva/oa/GPostProcessorT.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE

#include "GPositionInjector.hpp"
#include "GSphereTestIndividual.hpp"

namespace Fs = std::filesystem;
namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::EvaluationPolicy;
using Gem::Geneva::Fitness;
using Gem::Geneva::InfoMode;
using Gem::Geneva::MaxMode;
using OA::SortingMode;
using GBowl = Gem::Geneva::Tests::GFlatSphereT<2>; // starts at (3, 3)

namespace {

/// The transformed fitness that GOwnTransformation gives every individual
constexpr double OWN_TRANSFORMED = 1234.;

/** What an iteration reported */
struct Reported {
    std::string mnemonic;
    std::uint32_t iteration = 0;
    std::string line;
    Fitness current;
    Fitness known;
};

/** Records the progress line of every iteration with the values it is made from */
class GLineRecorder final
  : public Gem::Common::GReflectiveInterfaceT<GLineRecorder, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "ProgressLineTestsRecorder";
    inline static std::vector<Reported> reported; ///< In the order of the iterations

private:
    void observe_(InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when == InfoMode::ITERATION) {
            reported.push_back(
                {.mnemonic = algorithm.algorithmMnemonic(),
                 .iteration = algorithm.iteration(),
                 .line = algorithm.progressLine(),
                 .current = algorithm.bestIterationFitness(),
                 .known = algorithm.bestGlobalFitness()}
            );
        }
    }
};

/** A post-processor that stores a transformed fitness of its own, whatever the evaluation policy */
class GOwnTransformation final
  : public Gem::Common::GReflectiveInterfaceT<
        GOwnTransformation,
        Gem::Geneva::GPostProcessorBaseT<Genome::GGenome>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "ProgressLineTestsOwnTransformation";

protected:
    bool raw_processing_(Genome::GGenome &p) override {
        p.markAsProcessedWith(
            {Genome::GIndividualProcessingResult(p.rawFitness(), OWN_TRANSFORMED)}
        );
        return true;
    }
};

/** What a line shows */
struct Form {
    bool transformed = false; ///< Pairs of the raw and the transformed fitness
    bool both_bests = true;   ///< The best of the iteration beside the best so far
};

/** @brief The line of an iteration in a form, stated anew @param r It @param form The form @return It */
std::string expectedLine(Reported const &r, Form form) {
    if(form.transformed and form.both_bests) {
        return std::format(
            "{}: ({:g}, {:g}) // best past: ({:g}, {:g})",
            r.iteration,
            r.current.raw,
            r.current.transformed,
            r.known.raw,
            r.known.transformed
        );
    }
    if(form.transformed) {
        return std::format("{}: ({:g}, {:g})", r.iteration, r.known.raw, r.known.transformed);
    }
    if(form.both_bests) {
        return std::format("{}: {:g} // best past: {:g}", r.iteration, r.current.raw, r.known.raw);
    }
    return std::format("{}: {:g}", r.iteration, r.known.raw);
}

/**
 * @brief Checks every reported iteration: its line has the form, and the form leaves out no difference
 * @param reported The iterations @param form The form
 */
void checkLines(std::vector<Reported> const &reported, Form form) {
    REQUIRE_FALSE(reported.empty());
    for(auto const &r : reported) {
        CAPTURE(r.mnemonic, r.iteration, r.line);
        CHECK(r.line == expectedLine(r, form));
        CHECK((form.transformed or r.current.raw == r.current.transformed));
        CHECK((form.both_bests or r.current.transformed == r.known.transformed));
    }
}

/** @brief Runs an algorithm under the recorder @param alg It @return What its iterations reported */
std::vector<Reported> reportsOf(OA::GOptimizationAlgorithmBase &alg) {
    GLineRecorder::reported.clear();
    alg.settings().report_interval = 1;
    alg.settings().emit_termination_reason = false;
    alg.registerMonitor(std::make_shared<GLineRecorder>());
    alg.optimize();
    return std::exchange(GLineRecorder::reported, {});
}

/** @brief Sets a small EA @param ea It @param mode The sorting mode @param iterations Its iterations */
void setSmall(OA::GEvolutionaryAlgorithm &ea, SortingMode mode, std::uint32_t iterations = 8) {
    ea.settings().population_size = 8;
    ea.settings().n_parents = 2;
    ea.settings().sorting_mode = mode;
    ea.settings().max_iterations = iterations;
    ea.settings().max_stall_iterations = 0;
}

/** @brief Whether a mode of the EA keeps its best parent @param mode The mode @return It */
bool keepsBest(SortingMode mode) {
    return mode == SortingMode::MU_PLUS_NU_SINGLE or
           mode == SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE;
}

} // namespace

GEM_REGISTER_ARCHIVABLE(GLineRecorder)      // NOLINT
GEM_REGISTER_ARCHIVABLE(GOwnTransformation) // NOLINT

/******************************************************************************/

TEST_CASE(
    "The progress line shows the transformed fitness only where the policy transforms",
    "[oa][progress-line]"
) {
    // WORST_CASE_FOR_INVALID gives a violation the worst case as raw and as transformed fitness, so
    // SIGMOID alone makes the two differ, with or without a constraint
    auto const policy = GENERATE(
        EvaluationPolicy::SIMPLE,
        EvaluationPolicy::WORST_CASE_FOR_INVALID,
        EvaluationPolicy::SIGMOID
    );
    bool const constrained = GENERATE(false, true);
    bool const start_valid = GENERATE(false, true);
    auto const max_mode = GENERATE(MaxMode::MINIMIZE, MaxMode::MAXIMIZE);
    auto const mode = GENERATE(SortingMode::MU_COMMA_NU_SINGLE, SortingMode::MU_PLUS_NU_SINGLE);
    CAPTURE(policy, constrained, start_valid, max_mode, mode);

    auto start = std::make_unique<GBowl>();
    start->settings().eval_policy = policy;
    start->settings().max_mode = max_mode;
    if(constrained) {
        start->addConstraint(Gem::Geneva::Individuals::GSphereConstraint(start_valid ? 4.5 : 0.1));
    }
    OA::GEvolutionaryAlgorithm ea;
    setSmall(ea, mode);
    ea.push_back(std::move(start));
    checkLines(
        reportsOf(ea),
        {.transformed = policy == EvaluationPolicy::SIGMOID, .both_bests = not keepsBest(mode)}
    );
}

/******************************************************************************/

TEST_CASE(
    "The progress line keeps a transformed fitness that the problem sets itself",
    "[oa][progress-line]"
) {
    OA::GEvolutionaryAlgorithm ea;
    setSmall(ea, SortingMode::MU_COMMA_NU_SINGLE, 3);

    SECTION("in a post-processor") {
        auto start = std::make_unique<GBowl>();
        auto own = std::make_unique<GOwnTransformation>();
        own->allowPostProcessingFor("ea");
        start->registerPostProcessor(std::move(own));
        ea.push_back(std::move(start));
        auto const reported = reportsOf(ea);
        checkLines(reported, {.transformed = true});
        CHECK(reported.back().line.contains("1234)"));
    }
    SECTION("in a post-processor that does not run under the algorithm") {
        auto start = std::make_unique<GBowl>();
        auto own = std::make_unique<GOwnTransformation>();
        own->allowPostProcessingFor("swarm");
        start->registerPostProcessor(std::move(own));
        ea.push_back(std::move(start));
        checkLines(reportsOf(ea), {.transformed = false});
    }
    SECTION("in an individual that arrives evaluated") {
        auto start = std::make_unique<GBowl>();
        // No child gets a value below 0, so the start stays the best of the first iteration
        start->markAsProcessedWith({Genome::GIndividualProcessingResult(18., -1.)});
        ea.push_back(std::move(start));
        auto const reported = reportsOf(ea);
        checkLines(reported, {.transformed = true});
        CHECK(reported.front().line.contains("(18, -1)"));
    }
}

/******************************************************************************/

TEST_CASE("The console and GStandardMonitor write the same progress line", "[oa][progress-line]") {
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const restore([] { GEM_LOGGER.resetLogTargets(); });

    OA::GEvolutionaryAlgorithm ea;
    setSmall(ea, GENERATE(SortingMode::MU_COMMA_NU_SINGLE, SortingMode::MU_PLUS_NU_SINGLE), 3);
    ea.push_back(std::make_unique<GBowl>());
    ea.registerMonitor(std::make_shared<Gem::Geneva::GStandardMonitor>());
    Gem::Common::Testing::GCapturedStream const console(std::cout);
    auto const reported = reportsOf(ea);
    REQUIRE(reported.size() == 3);
    for(auto const &r : reported) {
        CHECK(console.text().contains("\n" + r.line + "\n"));
        CHECK(log->messagesWith({r.line + "\n"}).size() == 1);
    }
}

/******************************************************************************/

TEST_CASE("Each algorithm of a chain has the form of its own line", "[oa][progress-line]") {
    GLineRecorder::reported.clear();
    auto const plus = std::make_shared<OA::GEvolutionaryAlgorithm>();
    setSmall(*plus, SortingMode::MU_PLUS_NU_SINGLE, 3);
    auto const swarm = std::make_shared<OA::GSwarmAlgorithm>();
    swarm->settings().max_iterations = 3;
    auto const errors = std::make_shared<OA::GErrorEstimation>();
    errors->settings().result_file.reset();
    Gem::Geneva::GOptimizer go;
    for(auto const &alg :
        std::vector<std::shared_ptr<OA::GOptimizationAlgorithmBase>>{plus, swarm, errors}) {
        alg->settings().report_interval = 1;
        go.addAlgorithm(alg);
    }
    go.registerMonitor(std::make_shared<GLineRecorder>());
    go.push_back(std::make_unique<GBowl>());
    go.optimize();

    std::set<std::string> seen;
    for(auto const &r : std::exchange(GLineRecorder::reported, {})) {
        seen.insert(r.mnemonic);
        checkLines({r}, {.both_bests = r.mnemonic == "swarm"});
    }
    CHECK(seen == std::set<std::string>{"ea", "swarm", "errors"});
}

/******************************************************************************/

TEST_CASE(
    "No iteration of an algorithm that says so is worse than the best so far",
    "[oa][progress-line]"
) {
    // What could lose the best: a growing population, the action on stalls, children without a value,
    // whose slots are filled with copies, and starts that arrive evaluated
    auto const mode =
        GENERATE(SortingMode::MU_PLUS_NU_SINGLE, SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE);
    std::size_t const n_parents = GENERATE(1UZ, 3UZ);
    bool const meta = GENERATE(false, true);
    auto const policy = GENERATE(EvaluationPolicy::SIMPLE, EvaluationPolicy::SIGMOID);
    CAPTURE(mode, n_parents, meta, policy);

    std::unique_ptr<OA::GEvolutionaryAlgorithm> ea;
    if(meta) {
        ea = std::make_unique<OA::GMetaEvolutionaryAlgorithm>();
    }
    else {
        ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    }
    setSmall(*ea, mode, 25);
    ea->settings().n_parents = n_parents;
    ea->settings().growth_rate = 1;
    ea->settings().max_population_size = 14;
    ea->settings().stall_counter_threshold = 1;
    for(bool const evaluated : {true, false}) {
        auto start = std::make_unique<GBowl>();
        start->settings().eval_policy = policy;
        if(evaluated) {
            start->process();
        }
        ea->push_back(std::move(start));
    }
    Gem::Geneva::GFaultInjectorRegistry::set(
        std::make_unique<Gem::Tests::GPositionInjector>(std::set<std::size_t>{4, 5, 6, 7}, 3)
    );
    Gem::Common::GScopeExitT const cleared([] { Gem::Geneva::GFaultInjectorRegistry::clear(); });

    auto const reported = reportsOf(*ea);
    CHECK(reported.size() == 25);
    checkLines(reported, {.transformed = policy == EvaluationPolicy::SIGMOID, .both_bests = false});
}

/******************************************************************************/

TEST_CASE(
    "A resumed run shows both bests unless its first parent is the best so far",
    "[oa][progress-line][checkpoint]"
) {
    // A run with comma selection may have lost its best when it is resumed with plus selection
    bool const lost = GENERATE(false, true);
    CAPTURE(lost);
    Gem::Common::Testing::GScratchDirectory const dir("geneva-progress-line");
    {
        OA::GEvolutionaryAlgorithm ea;
        setSmall(ea, lost ? SortingMode::MU_COMMA_NU_SINGLE : SortingMode::MU_PLUS_NU_SINGLE, 2);
        ea.settings().report_interval = 0;
        ea.settings().checkpoint_interval = 1;
        ea.settings().checkpoint_directory = dir.path();
        auto start = std::make_unique<GBowl>();
        if(lost) {
            // Better than any child can be
            start->markAsProcessedWith({Genome::GIndividualProcessingResult(-1., -1.)});
        }
        ea.push_back(std::move(start));
        ea.optimize();
        CHECK((ea.bestGlobalFitness().raw == ea.bestIterationFitness().raw) != lost);
    }
    Fs::path checkpoint;
    for(auto const &entry : Fs::directory_iterator(dir.path())) {
        if(entry.path().filename().string().starts_with("checkpoint-ea-final-")) {
            checkpoint = entry.path();
        }
    }
    REQUIRE_FALSE(checkpoint.empty());

    OA::GEvolutionaryAlgorithm resumed;
    resumed.loadCheckpoint(checkpoint);
    resumed.settings().sorting_mode = SortingMode::MU_PLUS_NU_SINGLE;
    resumed.settings().max_iterations = 5;
    resumed.settings().max_stall_iterations = 0;
    auto const reported = reportsOf(resumed);
    CHECK(reported.size() == 3);
    checkLines(reported, {.both_bests = lost});
}
