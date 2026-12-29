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
 * The contract every registered optimization algorithm keeps on the path a user takes: started by
 * its mnemonic through GOptimizer, with the settings a user gets by default and no adaption
 * configuration in the program (an adapting algorithm derives the default), it minimizes and
 * maximizes a small bowl and returns a well-formed result. A newly registered algorithm enters the
 * test by being registered. Runs are short: they show that the machinery runs, not that it
 * converges; where a result is checked against the known optimum, the best of a few runs counts,
 * because every search is stochastic. The same holds for the configuration file the tree ships for
 * each algorithm (the generated reference of the defaults): with it, every algorithm optimizes a
 * parabola of four dimensions within a short budget. The error estimation searches nothing: it hands
 * the start on unchanged, and its contract is the estimate at the start (the curvature of the bowl
 * and of the parabola is 2 in every direction, so every error is 1 with the error definition 1).
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "GOptimizationAlgorithmBaseTestAccess.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GOAFactoryT.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace {

/******************************************************************************/
/**
 * A bowl like the quick start's, f(x, y) = (x - 1)^2 + (y + 2)^2 on [-5, 5)^2, started at (4, 4) (f = 45).
 * Maximized, it reports -f, so the optimum is the same point.
 */
class GContractBowl final : public Genome::GGenomeT<GContractBowl> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GContractBowl";

    explicit GContractBowl(Gem::Geneva::MaxMode mode = Gem::Geneva::MaxMode::MINIMIZE)
      : sign_(mode == Gem::Geneva::MaxMode::MAXIMIZE ? -1. : 1.) {
        Genome::GGenomeBuilder builder;
        builder.add<double>(2, Genome::Bounds{-5., 5.}).init(4.);
        this->setGenome(builder.build());
        this->settings().max_mode = mode;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const [x, y] = this->parameterValues<double, 2>();
        return {sign_ * ((x - 1.) * (x - 1.) + (y + 2.) * (y + 2.))};
    }

private:
    double sign_; // the bowl is not part of a checkpoint or of the wire in this test
};

/** @brief What one run by mnemonic returned */
struct ContractResult {
    double x = 0.;
    double y = 0.;
    double f = 0.;
    /// The parameter errors, if the algorithm was the error estimation
    std::vector<double> errors;
};

/**
 * @brief The parameter errors the algorithm of a chain's first place estimated, if it is the error
 * estimation, with every error valid
 * @param go The optimizer after its run
 * @return The errors; empty for another algorithm
 */
std::vector<double> estimatedErrors(Gem::Geneva::GOptimizer &go) {
    const auto errors =
        std::dynamic_pointer_cast<OA::GErrorEstimation>(go.getRegisteredAlgorithms().at(0));
    if(not errors) {
        return {};
    }
    REQUIRE(errors->errorEstimate().valid);
    REQUIRE(errors->errorEstimate().covariance_valid);
    return errors->errorEstimate().parameter_errors;
}

/**
 * One run of the algorithm with this mnemonic, through GOptimizer as a user starts it: its
 * settings file (written with the defaults into a directory of the test's own), the iterations
 * capped for a short run, no adaption configuration.
 */
ContractResult runByMnemonic(std::string const &mnemonic, Gem::Geneva::MaxMode mode) {
    namespace Fs = std::filesystem;
    const Fs::path settings =
        Gem::Common::Testing::processScratchPath("geneva-algorithm-contract") /
        (mnemonic + ".json");
    Fs::create_directories(settings.parent_path());
    Fs::remove(settings); // written anew: a file of an earlier run may hold keys of another version

    Gem::Geneva::GOptimizer go;
    go.push_back(std::make_unique<GContractBowl>(mode));
    go.addAlgorithm(mnemonic, OA::GAlgorithmFiles{{"settings", settings}});
    go.getRegisteredAlgorithms().at(0)->settings().max_iterations = 200;

    auto const best = go.optimize().getBestGlobalIndividual<GContractBowl>();
    REQUIRE(best);
    REQUIRE_FALSE(best->hasMultipleFitnessCriteria());
    auto const [x, y] = best->parameterValues<double, 2>();
    return {.x = x, .y = y, .f = best->rawFitness(0), .errors = estimatedErrors(go)};
}

/**
 * A parabola of four dimensions, f(x) = (x0 - 1)^2 + (x1 + 2)^2 + (x2 - 0.5)^2 + (x3 + 1)^2 on
 * [-5, 5)^4, started at (4, 4, 4, 4) (f = 82.25)
 */
class GContractParabola final : public Genome::GGenomeT<GContractParabola> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GContractParabola";
    static constexpr std::array<double, 4> OPTIMUM{1., -2., 0.5, -1.};

    GContractParabola() {
        Genome::GGenomeBuilder builder;
        builder.add<double>(OPTIMUM.size(), Genome::Bounds{-5., 5.}).init(4.);
        this->setGenome(builder.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        double f = 0.;
        for(std::size_t k = 0; k < OPTIMUM.size(); ++k) {
            f += (x[k] - OPTIMUM[k]) * (x[k] - OPTIMUM[k]);
        }
        return {f};
    }
};

/**
 * One run of the algorithm with this mnemonic through GOptimizer, with the configuration file the
 * tree ships for it (docs/config-reference/config/, the defaults a user's program writes), its
 * iterations capped for a short run (a conjugate-gradient descent with its shipped step needs a few
 * hundred iterations on this parabola: its line search starts from a short step and only shortens it)
 * @return The best value of the parabola found and, for the error estimation, its errors
 */
std::pair<double, std::vector<double>> runShippedDefaults(
    std::string const &mnemonic,
    std::filesystem::path const &shipped,
    std::uint32_t iterations
) {
    namespace Fs = std::filesystem;
    const Fs::path settings =
        Gem::Common::Testing::processScratchPath("geneva-shipped-defaults") / shipped.filename();
    Fs::create_directories(settings.parent_path());
    Fs::copy_file(shipped, settings, Fs::copy_options::overwrite_existing);

    Gem::Geneva::GOptimizer go;
    go.push_back(std::make_unique<GContractParabola>());
    go.addAlgorithm(mnemonic, OA::GAlgorithmFiles{{"settings", settings}});
    go.getRegisteredAlgorithms().at(0)->settings().max_iterations = iterations;

    auto const best = go.optimize().getBestGlobalIndividual<GContractParabola>();
    REQUIRE(best);
    return {best->rawFitness(0), estimatedErrors(go)};
}

/**
 * @brief Checks that every error is 1 (curvature 2, error definition 1), within the error of the
 * second differences
 * @param errors The errors
 * @param n The number of parameters
 */
void checkUnitErrors(const std::vector<double> &errors, std::size_t n) {
    REQUIRE(errors.size() == n);
    for(double const e : errors) {
        CHECK(std::abs(e - 1.) < 1e-4);
    }
}

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE(
    "every registered algorithm started by mnemonic minimizes and maximizes the bowl",
    "[contract]"
) {
    // A red names the algorithm (CAPTURE): its result is malformed, no better than the start, or
    // misses the optimum in all three runs.
    // The band around the optimum (1, -2) that a search must reach in one of three runs. A uniform
    // random point lies in it with a probability of 0.09 %, so the random start population of an
    // algorithm whose search steps do nothing (42 points for the EA) reaches it in about 4 % of the
    // runs. Measured over 20 runs of each algorithm: every one ends inside it except the random
    // parameter scan (3 of 20 runs between 0.1 and 0.13); the gradient descent ends 0.11 from the
    // optimum (its finite-difference step).
    constexpr double NEAR = 0.15;
    using Gem::Geneva::MaxMode;
    auto const providers = Gem::Geneva::oaFactoryStore()->values();
    REQUIRE(providers.size() >= 9);

    for(auto const &provider : providers) {
        std::string const mnemonic = provider->mnemonic();
        for(MaxMode const mode : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
            CAPTURE(mnemonic, mode == MaxMode::MAXIMIZE);
            double const sign = mode == MaxMode::MAXIMIZE ? -1. : 1.;
            if(mnemonic == OA::GErrorEstimation::oa_mnemonic) {
                // The start (4, 4) is handed on unchanged, with the errors of the bowl there
                ContractResult const r = runByMnemonic(mnemonic, mode);
                CHECK(std::abs(r.x - 4.) < 1e-12);
                CHECK(std::abs(r.y - 4.) < 1e-12);
                CHECK(std::abs(r.f - (sign * 45.)) < 1e-9);
                checkUnitErrors(r.errors, 2);
                continue;
            }

            bool near_optimum = false;
            for(std::size_t attempt = 0; attempt < 3 and not near_optimum; ++attempt) {
                ContractResult const r = runByMnemonic(mnemonic, mode);
                // Well-formed: a finite value that belongs to the point, inside the bounds
                REQUIRE(std::isfinite(r.f));
                CHECK(r.x >= -5.);
                CHECK(r.x < 5.);
                CHECK(r.y >= -5.);
                CHECK(r.y < 5.);
                CHECK(
                    std::abs(r.f - sign * ((r.x - 1.) * (r.x - 1.) + (r.y + 2.) * (r.y + 2.))) <
                    1e-9
                );
                // Better than the start (f = 45) in the direction asked for
                CHECK(sign * r.f < 45.);
                near_optimum = std::abs(r.x - 1.) < NEAR and std::abs(r.y + 2.) < NEAR;
            }
            CHECK(near_optimum);
        }
    }
}

/******************************************************************************/

TEST_CASE("The defaults of the algorithm base are what an algorithm author gets", "[contract]") {
    // An algorithm that overrides none of the optional hooks of the base gets these behaviours; a
    // red means that a default changed under every algorithm that relies on it.
    using Access = OA::GOptimizationAlgorithmBaseTestAccess;
    OA::GStandardPSO2011 swarm;
    // Nothing is stated about the evaluations of the next iteration: a limit on them is refused
    CHECK_FALSE(Access::baseNextIterationEvaluations(swarm).has_value());
    // A stall changes nothing, and the stall counter returns to 0
    CHECK_NOTHROW(Access::baseActOnStalls(swarm));
    Access::setStallCounter(swarm, 4);
    CHECK(swarm.stallCounter() == 4);
    Access::resetStallCounter(swarm);
    CHECK(swarm.stallCounter() == 0);
    // An algorithm that does not adapt has no adaption configuration
    const OA::GOptimizationAlgorithmBase &base = swarm;
    CHECK(base.OA::GOptimizationAlgorithmBase::adaptionConfig() == nullptr);
}

/******************************************************************************/

TEST_CASE(
    "every algorithm optimizes a parabola of four dimensions with the configuration file the tree "
    "ships for it",
    "[contract]"
) {
    namespace Fs = std::filesystem;
    auto const providers = Gem::Geneva::oaFactoryStore()->values();
    REQUIRE(providers.size() >= 9);

    for(auto const &provider : providers) {
        std::string const mnemonic = provider->mnemonic();
        auto const factory =
            std::dynamic_pointer_cast<OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>>(provider);
        REQUIRE(factory);
        Fs::path const shipped =
            Fs::path(GENEVA_CONFIG_REFERENCE_DIR) / factory->configFile().filename();
        CAPTURE(mnemonic, shipped.string());
        REQUIRE(Fs::exists(shipped));

        // A parameter scan with its defaults draws DEFAULT_PAR_SCAN_POINTS random points within the
        // bounds and does not search beyond them; the best of 10000 points in four dimensions lies
        // at a value of a few tenths. Every other algorithm searches and comes close to the optimum.
        double const band = mnemonic == "ps" ? 1. : 1e-2;
        if(mnemonic == OA::GErrorEstimation::oa_mnemonic) {
            // The start (f = 82.25) is handed on unchanged, with the errors of the parabola there
            auto const [start, errors] = runShippedDefaults(mnemonic, shipped, 400);
            CHECK(std::abs(start - 82.25) < 1e-9);
            checkUnitErrors(errors, GContractParabola::OPTIMUM.size());
            continue;
        }
        double best = std::numeric_limits<double>::max();
        for(std::size_t attempt = 0; attempt < 3 and not(best < band); ++attempt) {
            best = std::min(best, runShippedDefaults(mnemonic, shipped, 400).first);
        }
        CAPTURE(best, band);
        CHECK(best < band);
    }
}

/******************************************************************************/

TEST_CASE("every algorithm brings its population to the size its settings name", "[contract]") {
    // From one start individual. The sizes are those the settings of each algorithm say, written out
    // here; an algorithm that is added needs its line.
    struct Sized {
        std::string mnemonic;
        std::string settings;
        std::size_t size;
    };
    const std::vector<Sized> all{
        {"acor", R"("archive_size": { "value": 7 }, "n_ants": { "value": 5 })", 7},
        // Per starting point: itself, and one probe per parameter (two)
        {"cgd", R"("n_starting_points": { "value": 3 })", 9},
        {"cmaes", R"("lambda": { "value": 8 })", 8},
        {"ea", R"("population": { "size": { "value": 9 }, "n_parents": { "value": 3 } })", 9},
        // Per chain: its current point and its proposal
        {"gsa", R"("n_chains": { "value": 4 })", 8},
        // Per simplex: three vertices in two dimensions and four trials
        {"nm", R"("n_simplices": { "value": 2 })", 14},
        {"ps", R"("population": { "size": { "value": 6 } })", 6},
        {"sepcma", R"("lambda": { "value": 8 })", 8},
        {"spso2011", R"("swarm_size": { "value": 11 })", 11},
        {"swarm", R"("neighborhoods": { "count": { "value": 3 }, "members": { "value": 4 } })", 12}
    };
    std::set<std::string> covered{std::string(OA::GErrorEstimation::oa_mnemonic)};
    const auto file = Gem::Common::Testing::scratchPath("contract-population.json");
    for(auto const &[mnemonic, settings, size] : all) {
        CAPTURE(mnemonic);
        covered.insert(mnemonic);
        std::ofstream(file) << R"({ "max_iterations": { "value": 2 }, )" << settings << " }";
        std::shared_ptr<OA::GOptimizationAlgorithmBase> algorithm;
        for(auto const &provider : Gem::Geneva::oaFactoryStore()->values()) {
            if(provider->mnemonic() == mnemonic) {
                auto const factory =
                    std::dynamic_pointer_cast<OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>>(
                        provider
                    );
                REQUIRE(factory);
                auto const own = factory->clone();
                own->setConfigFile(file);
                algorithm = own->get();
            }
        }
        REQUIRE(algorithm);
        algorithm->push_back(std::make_unique<GContractBowl>());
        algorithm->optimize();
        CHECK(algorithm->configuredPopulationSize() == size);
        CHECK(OA::GOptimizationAlgorithmBaseTestAccess::population(*algorithm).size() == size);
    }
    for(auto const &mnemonic : Gem::Geneva::oaFactoryStore()->keys()) {
        INFO("An algorithm without a line above: " << mnemonic);
        CHECK(covered.contains(mnemonic));
    }
}

/******************************************************************************/

TEST_CASE("a copied algorithm knows whether it had halted", "[contract]") {
    // halted() decides whether a final checkpoint is written
    OA::GStandardPSO2011 swarm;
    swarm.settings().max_iterations = 1;
    REQUIRE(swarm.halted()); // no run goes on
    OA::GStandardPSO2011 running;
    OA::GOptimizationAlgorithmBaseTestAccess::setHalted(running, false);
    REQUIRE_FALSE(running.halted());

    OA::GStandardPSO2011 const copy(running);
    CHECK_FALSE(copy.halted());
    swarm.load(running);
    CHECK_FALSE(swarm.halted());
    CHECK(swarm == running);
    OA::GOptimizationAlgorithmBaseTestAccess::setHalted(running, true);
    CHECK_FALSE(swarm == running);
}
