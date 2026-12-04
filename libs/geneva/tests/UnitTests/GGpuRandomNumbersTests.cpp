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

/*
 * Tests of the key gpu_random_numbers of GOptimizer.json and its option --gpu_random_numbers: where
 * Geneva's random numbers come from, by the role of the process.
 *
 * Hap's GPU switch is process-wide and a source that started on the CPU stays there, so each test
 * case runs in its own process: CMakeLists.txt registers one ctest entry per tag. The case that needs
 * a GPU source is registered only where hap has the CUDA backend and configure found a CUDA device.
 */

#include <chrono>
#include <cstddef>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <boost/json/parse.hpp>

#include <catch2/catch_test_macros.hpp>

#include "common/GParserBuilder.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "hap/GRandomFactory.hpp"

using Gem::Courtier::processRole;
using Gem::Geneva::GOptimizationDescription;

namespace {

/**
 * Geneva's description after the configuration file and the command line were read, as the launcher
 * reads them.
 */
struct GParsedDescription {
    GOptimizationDescription geneva;
    Gem::Common::GParserBuilder gpb;

    /**
     * @brief Reads @p config, then @p args (the program's name first)
     *
     * @param config The configuration file's content
     * @param args The command line
     */
    GParsedDescription(std::string const &config, std::vector<std::string> args) {
        geneva.addConfiguration(gpb);
        gpb.loadFromDocument(boost::json::parse(config));
        geneva.addEarlyOptions(gpb);
        geneva.addOptions(gpb);
        std::vector<char *> argv;
        argv.reserve(args.size());
        for(auto &a : args) {
            argv.push_back(a.data());
        }
        argv.push_back(nullptr);
        (void)gpb.parseCommandLine(static_cast<int>(args.size()), argv.data());
    }
};

/**
 * Draws containers from the factory, and hands them back, until @p done holds or ten seconds have
 * passed; at least @p n_min of them.
 *
 * @param done The condition to wait for
 * @param n_min How many containers to draw at least
 * @return Whether the condition held in time
 */
template <typename pred_type>
bool drawUntil(pred_type done, std::size_t n_min = 1) {
    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for(std::size_t i = 0; i < n_min || (not done() && std::chrono::steady_clock::now() < deadline);
        ++i) {
        if(auto p = Gem::Hap::randomFactory()->getNewRandomContainer()) {
            Gem::Hap::randomFactory()->returnUsedPackage(std::move(p));
        }
    }
    return done();
}

/** @brief Draws enough containers that every producer has started and refilled several times */
void drawMany() {
    std::ignore = drawUntil([] { return true; }, 4 * Gem::Hap::GRandomFactory::getBufferSize());
}

} // namespace

TEST_CASE("The key is read from the file and the option overrides it", "[option-parsed]") {
    CHECK_FALSE(GParsedDescription("{}", {"p"}).geneva.gpuRandomNumbers());
    CHECK(GParsedDescription("{}", {"p", "--gpu_random_numbers"}).geneva.gpuRandomNumbers());
    const auto *const on = R"({ "gpu_random_numbers": { "value": true } })";
    CHECK(GParsedDescription(on, {"p"}).geneva.gpuRandomNumbers());
    CHECK_FALSE(
        GParsedDescription(on, {"p", "--gpu_random_numbers=false"}).geneva.gpuRandomNumbers()
    );
}

TEST_CASE("A submitter that does not choose the GPU draws on the CPU", "[submitter-default]") {
    GParsedDescription parsed("{}", {"p"});
    parsed.geneva.configure(processRole::SUBMITTER);
    CHECK_FALSE(Gem::Hap::usesGpuRandomNumbers());
    drawMany();
    CHECK(Gem::Hap::nGpuRandomSources() == 0);
}

TEST_CASE("A client stays on the CPU although the option is given", "[client-stays-on-cpu]") {
    GParsedDescription parsed("{}", {"p", "--gpu_random_numbers"});
    parsed.geneva.configure(processRole::CLIENT);
    CHECK_FALSE(Gem::Hap::usesGpuRandomNumbers());
    drawMany();
    CHECK(Gem::Hap::nGpuRandomSources() == 0);
}

TEST_CASE("A submitter that chooses the GPU draws on it", "[submitter-chooses-gpu]") {
    GParsedDescription parsed("{}", {"p", "--gpu_random_numbers"});
    parsed.geneva.configure(processRole::SUBMITTER);
    CHECK(Gem::Hap::usesGpuRandomNumbers());
    CHECK(drawUntil([] { return Gem::Hap::nGpuRandomSources() > 0; }));
}
