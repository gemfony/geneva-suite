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
 * because every search is stochastic.
 */

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "common/testing/GStandardTests.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GFactoryStore.hpp"

namespace Genome = Gem::Geneva::Genome;

namespace {

/******************************************************************************/
/**
 * The quick start's bowl, f(x, y) = (x - 1)^2 + (y + 2)^2 on [-5, 5)^2, started at (4, 4) (f = 45).
 * Maximized, it reports -f, so the optimum is the same point.
 */
class ContractBowl final : public Genome::GGenomeT<ContractBowl> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "ContractBowl";

    explicit ContractBowl(Gem::Geneva::maxMode mode = Gem::Geneva::maxMode::MINIMIZE)
      : sign_(mode == Gem::Geneva::maxMode::MAXIMIZE ? -1. : 1.) {
        Genome::GGenomeBuilder builder;
        builder.addDoubles(2, Genome::Bounds{-5., 5.}).init(4.);
        this->setGenome(builder.build());
        this->settings().max_mode = mode;
    }
    ContractBowl(const ContractBowl &) = default;

protected:
    std::vector<double> evaluate() override {
        auto const [x, y] = this->parameters<double, 2>();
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
};

/**
 * One run of the algorithm with this mnemonic, through GOptimizer as a user starts it: its
 * settings file (written with the defaults into a directory of the test's own), the iterations
 * capped for a short run, no adaption configuration.
 */
ContractResult runByMnemonic(std::string const &mnemonic, Gem::Geneva::maxMode mode) {
    namespace fs = std::filesystem;
    const fs::path settings =
        Gem::Common::Testing::processScratchPath("geneva-algorithm-contract") /
        (mnemonic + ".json");
    fs::create_directories(settings.parent_path());
    fs::remove(settings); // written anew: a file of an earlier run may hold keys of another version

    Gem::Geneva::GOptimizer go;
    go.push_back(std::make_shared<ContractBowl>(mode));
    go.addAlgorithm(mnemonic, settings);
    go.getRegisteredAlgorithms().at(0)->settings().max_iterations = 200;

    auto const best = go.optimize().getBestGlobalIndividual<ContractBowl>();
    REQUIRE(best);
    REQUIRE_FALSE(best->hasMultipleFitnessCriteria());
    auto const [x, y] = best->parameters<double, 2>();
    return {.x = x, .y = y, .f = best->raw_fitness(0)};
}

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE(
    "every registered algorithm started by mnemonic minimizes and maximizes the bowl",
    "[contract]"
) {
    using Gem::Geneva::maxMode;
    auto const providers = oaFactoryStore()->values();
    REQUIRE(providers.size() >= 10);

    for(auto const &provider : providers) {
        std::string const mnemonic = provider->getMnemonic();
        for(maxMode const mode : {maxMode::MINIMIZE, maxMode::MAXIMIZE}) {
            CAPTURE(mnemonic, mode == maxMode::MAXIMIZE);
            double const sign = mode == maxMode::MAXIMIZE ? -1. : 1.;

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
                near_optimum = std::abs(r.x - 1.) < 0.5 and std::abs(r.y + 2.) < 0.5;
            }
            // A parameter scan samples the space without searching it: it is not expected to come
            // near the optimum with its default settings, only to run and return a well-formed result.
            if(mnemonic != "ps") {
                CHECK(near_optimum);
            }
        }
    }
}
